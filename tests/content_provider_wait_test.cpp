// FileContentProvider::Wait on a thread that is not the Pump thread: it must
// not return until the request's callback has finished, because the caller
// reads what the callback wrote (IContentProvider::ReadFile does exactly that
// from the loader and task threads). Reads a file written to a temp folder,
// so it needs no install.

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "whiteout/flakes/content_ref.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

using whiteout::flakes::ContentRef;
using whiteout::flakes::io::FileContentProvider;
using whiteout::flakes::io::kInvalidRequestId;
using whiteout::flakes::io::RequestId;
using whiteout::flakes::io::RequestResult;

namespace {

struct TempFile {
    fs::path dir = fs::temp_directory_path() / "wdx_content_provider_wait_test";
    TempFile() {
        fs::create_directories(dir);
        std::ofstream(dir / "probe.txt", std::ios::binary) << "probe";
    }
    ~TempFile() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

} // namespace

TEST_CASE("Wait off the Pump thread returns only after the callback", "[provider]") {
    TempFile file;
    FileContentProvider p;
    p.SetBasePath(file.dir);
    p.Pump(); // this thread is the Pump thread

    std::atomic<bool> callbackDone{false};
    const RequestId id = p.Request(ContentRef::FromPath("probe.txt"), [&](RequestResult&& r) {
        // Wake every waiter mid-callback, as an unrelated completion or
        // cancel would; a Wait that already counts this id as done returns.
        p.Cancel(~RequestId{0});
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(r.ok);
        callbackDone = true;
    });
    REQUIRE(id != kInvalidRequestId);

    std::atomic<bool> waiting{false};
    std::atomic<bool> returned{false};
    bool doneAtReturn = false;
    std::thread waiter([&] {
        waiting = true;
        p.Wait(id);
        doneAtReturn = callbackDone.load();
        returned = true;
    });
    while (!waiting)
        std::this_thread::yield();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!returned && std::chrono::steady_clock::now() < deadline) {
        p.Pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(returned);
    waiter.join();
    CHECK(doneAtReturn);
}

TEST_CASE("A sync read on the Pump thread still completes", "[provider]") {
    TempFile file;
    FileContentProvider p;
    p.SetBasePath(file.dir);
    const auto bytes = p.ReadFile(ContentRef::FromPath("probe.txt"));
    REQUIRE(bytes.has_value());
    CHECK(bytes->size() == 5);
}

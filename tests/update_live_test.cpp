// ============================================================================
// The updater against GitHub itself (tools/editor/platform/app_update.h).
// Hidden, as it needs the network:
//   update_release_test "[.network]"
// asks for the releases as Help ▸ Check for Updates does, and says what came
// back. Copied out of the build tree (an exe in one is never updated) it goes
// on to download the release, check it and stage it in `.update/` beside
// itself, which is every step but the install. WDX_UPDATE_NIGHTLY=1 takes the
// nightly channel.
// ============================================================================

#include "platform/app_update.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <thread>

using namespace whiteout::flakes;
using namespace whiteout::flakes::update;

namespace {

/// The status once @p busy no longer holds, or after @p seconds.
template <typename Busy> Status Await(i32 seconds, Busy busy) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    Status status = Updater::Instance().Snapshot();
    while (busy(status.phase) && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        status = Updater::Instance().Snapshot();
    }
    return status;
}

} // namespace

TEST_CASE("Off Windows, the launch's check says whether a release is out", "[.network]") {
    if (kInstalls)
        SKIP("this platform downloads what it finds");
    const char* nightly = std::getenv("WDX_UPDATE_NIGHTLY");
    Updater::Instance().Startup(/*check=*/true, nightly && *nightly);
    const Status status = Await(60, [](Phase phase) { return phase == Phase::Checking; });
    INFO("detail: " << status.detail);
    REQUIRE((status.phase == Phase::UpToDate || status.phase == Phase::Available));
    if (status.phase == Phase::Available)
        WARN("checked: " << status.version << " is out, " << status.page);
    else
        WARN("checked: nothing newer with this platform's package");
}

TEST_CASE("GitHub answers the check, and a release it offers downloads", "[.network]") {
    if (!kInstalls)
        SKIP("this platform opens the releases page");
    const char* nightly = std::getenv("WDX_UPDATE_NIGHTLY");
    Updater::Instance().Check(nightly && *nightly);
    Status status = Await(60, [](Phase phase) { return phase == Phase::Checking; });
    INFO("detail: " << status.detail);
    REQUIRE((status.phase == Phase::UpToDate || status.phase == Phase::Available));
    if (status.phase == Phase::UpToDate) {
        WARN("checked: nothing newer on the channel");
        return;
    }
    WARN("checked: " << status.version << " is available, " << status.total << " bytes");
    if (status.problem != Problem::None) {
        WARN("not installable here (problem " << static_cast<i32>(status.problem) << "): " << status.detail);
        return;
    }
    Updater::Instance().Download();
    status = Await(1800, [](Phase phase) { return phase == Phase::Downloading || phase == Phase::Unpacking; });
    INFO("detail: " << status.detail);
    REQUIRE(status.phase == Phase::Ready);
    WARN("downloaded, checked and staged " << status.version);
}

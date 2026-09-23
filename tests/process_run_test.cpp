// The export's process runner (M2_CORN_EMITTER_PLAN.md P1a): what a console
// tool returns, what it printed, and the timeout that kills it. Headless: the
// runner never opens a window, which is half of what it is for.

#include <catch2/catch_test_macros.hpp>

#include "export/corn_effect_build.h"
#include "export/process_run.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using whiteout::flakes::FindCornSyrup;
using whiteout::flakes::ProcessResult;
using whiteout::flakes::QuoteCommandLine;
using whiteout::flakes::RunProcess;

namespace {

fs::path Cmd() {
    if (const char* v = std::getenv("COMSPEC"); v && *v)
        return fs::path(v);
    return fs::path("C:/Windows/System32/cmd.exe");
}

/// The cornsyrup.exe the tests run: `WDX_TEST_CORNSYRUP`, else the usual install.
fs::path CornSyrupPath() {
    if (const char* v = std::getenv("WDX_TEST_CORNSYRUP"); v && *v)
        return fs::path(v);
    return fs::path("C:/Tools/CornSyrup Mill/cornsyrup.exe");
}

} // namespace

TEST_CASE("an argument is quoted the way the C runtime splits it back", "[process]") {
    CHECK(QuoteCommandLine({"build", "a.cfxb"}) == "build a.cfxb");
    CHECK(QuoteCommandLine({"C:/Tools/CornSyrup Mill/x.cfxb"}) == "\"C:/Tools/CornSyrup Mill/x.cfxb\"");
    CHECK(QuoteCommandLine({""}) == "\"\"");
    CHECK(QuoteCommandLine({"say \"hi\""}) == "\"say \\\"hi\\\"\"");
    // Backslashes are literal unless a quote follows, and the closing quote
    // needs the trailing ones doubled.
    CHECK(QuoteCommandLine({"C:\\a b\\"}) == "\"C:\\a b\\\\\"");
    CHECK(QuoteCommandLine({"C:\\ab\\"}) == "C:\\ab\\");
}

#ifdef _WIN32

TEST_CASE("a tool's exit code comes back", "[process]") {
    const ProcessResult r = RunProcess(Cmd(), {"/c", "exit 3"}, {}, 10000);
    REQUIRE(r.Started());
    CHECK_FALSE(r.timedOut);
    CHECK(r.exitCode == 3);
    CHECK_FALSE(r.Succeeded());
}

TEST_CASE("a tool's output comes back, each stream on its own", "[process]") {
    const ProcessResult r = RunProcess(Cmd(), {"/c", "echo out& echo err 1>&2"}, {}, 10000);
    REQUIRE(r.Succeeded());
    CHECK(r.out.find("out") != std::string::npos);
    CHECK(r.out.find("err") == std::string::npos);
    CHECK(r.err.find("err") != std::string::npos);
}

TEST_CASE("a tool past its timeout is killed", "[process]") {
    const ProcessResult r =
        RunProcess(Cmd(), {"/c", "ping -n 30 127.0.0.1 > NUL"}, {}, 200);
    REQUIRE(r.Started());
    CHECK(r.timedOut);
    CHECK_FALSE(r.Succeeded());
}

TEST_CASE("a tool runs in the folder it is given", "[process]") {
    const fs::path dir = fs::temp_directory_path();
    const ProcessResult r = RunProcess(Cmd(), {"/c", "cd"}, dir, 10000);
    REQUIRE(r.Succeeded());
    std::string printed = r.out;
    while (!printed.empty() && (printed.back() == '\r' || printed.back() == '\n'))
        printed.pop_back();
    std::error_code ec;
    CHECK(fs::equivalent(fs::path(printed), dir, ec));
}

TEST_CASE("a tool that does not exist does not start", "[process]") {
    const ProcessResult r = RunProcess("C:/no/such/tool.exe", {}, {}, 1000);
    CHECK_FALSE(r.Started());
    CHECK_FALSE(r.startError.empty());
}

TEST_CASE("cornsyrup is found where it is and validated by its help", "[process][corn]") {
    std::error_code ec;
    if (!fs::is_regular_file(CornSyrupPath(), ec))
        SKIP("no cornsyrup.exe at " + CornSyrupPath().string());
    const auto tool = FindCornSyrup(CornSyrupPath());
    REQUIRE(tool);
    CHECK(tool->exe == CornSyrupPath());
    CHECK_FALSE(tool->identity.empty());
    // A tool that is not cornsyrup is refused: what comes back, if anything,
    // is one found on PATH.
    const auto other = FindCornSyrup(fs::path("C:/Windows/System32/where.exe"));
    CHECK((!other || other->exe != fs::path("C:/Windows/System32/where.exe")));
}

#endif

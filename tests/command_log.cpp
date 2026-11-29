// The command log (MAINTAINABILITY_REDESIGN_PLAN.md M6). With WDX_COMMAND_LOG
// naming a folder, every command a test runs is written there, a line a run,
// in a file of the test binary and its process. scripts/command-log.py runs
// the suite with it and holds two runs against each other.
//
// Compiled into each test that runs commands (WDX_COMMAND_SOURCES).

#define _CRT_SECURE_NO_WARNINGS // std::getenv

#include "edit/commands/command_registry.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

namespace commands = whiteout::flakes::edit::commands;
namespace json = commands::json;

std::ofstream g_log;

void Write(std::string_view name, const json::Value& args, const commands::CommandResult& result) {
    json::Value line = json::Value::object();
    line.set("command", json::Value::string(std::string(name)));
    line.set("args", args);
    line.set("ok", json::Value::boolean(result.ok));
    line.set("text", json::Value::string(result.text));
    line.set("data", result.data);
    line.set("error", json::Value::string(result.error));
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    g_log << json::Write(line) << '\n' << std::flush;
}

const struct Start {
    Start() {
        const char* folder = std::getenv("WDX_COMMAND_LOG");
        if (!folder || !*folder)
            return;
#ifdef _WIN32
        const int process = _getpid();
#else
        const int process = getpid();
#endif
        g_log.open(std::filesystem::path(folder) / (WDX_TEST_NAME "." + std::to_string(process) + ".jsonl"),
                   std::ios::binary | std::ios::app);
        if (g_log)
            commands::SetCommandObserver(&Write);
    }
} kStart;

} // namespace

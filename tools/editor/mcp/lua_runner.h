#pragma once

// ============================================================================
// script_run's runtime (MCP_SERVER_PLAN.md N8): a fresh Lua 5.4 state for each
// call, sandboxed by what the build compiles and what the prelude leaves, its
// memory and time capped, its commands run through the `Invoke` every tool
// call uses. Device-free: a session, a request, a cancel flag.
//
// No exceptions, and no destructor jumped over: each binding does its C++ work
// in a scope where allocation cannot fail and raises nothing, answering a
// status the prelude raises from; only the count hook raises, and it holds no
// C++ object. The script runs on a thread under `lua_resume`, so its errors
// come back as a status.
// ============================================================================

#include "edit/edit_session.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes::mcp {

namespace json = ::whiteout::models::gltf::json;

struct ScriptRequest {
    std::string code;
    json::Value args = json::Value::object();
    u32 timeoutMs = 2000;
    u32 memoryMb = 64;
    i64 seed = 1;
    /// Compile, and report the syntax errors only.
    bool checkOnly = false;
    /// The prelude and the modules `require` reads: resources/mcp/lua.
    std::filesystem::path luaDir;
};

/// One command a script ran, for the result and the log's child rows.
struct ScriptCall {
    std::string name;
    json::Value args;
    bool ok = true;
    std::string text;
    f64 ms = 0.0;
};

enum class ScriptStop : u8 { None, Time, Memory, Cancelled };

struct ScriptOutcome {
    bool ok = false;
    /// The script's return value.
    json::Value result;
    std::vector<std::string> log;
    u32 logDropped = 0;
    /// The first `kScriptCallRows` commands it ran, and how many in all.
    std::vector<ScriptCall> calls;
    u32 callCount = 0;
    f64 ms = 0.0;
    /// Why it was stopped, when it was.
    ScriptStop stop = ScriptStop::None;
    bool syntax = false;
    std::string message;
    i32 line = 0;
    std::string traceback;
};

inline constexpr u32 kScriptCallRows = 200;
inline constexpr u32 kScriptLogLines = 200;
inline constexpr usize kScriptLogBytes = 16 * 1024;

using ScriptProgress = std::function<void(f64 done, f64 total, const std::string& text)>;

/// @p request run against @p session, on the calling thread. The caller holds
/// the journal group; every command the script runs commits into it.
ScriptOutcome RunScript(edit::EditSession& session, const ScriptRequest& request, const std::atomic<bool>* cancel,
                        const ScriptProgress& progress);

/// A script as one journal group, as `edit_batch` runs its ops: what it did,
/// how many entries the group kept, and the document counted either side.
struct ScriptRun {
    ScriptOutcome outcome;
    usize steps = 0;
    bool rolledBack = false;
    json::Value before;
    json::Value after;
};

/// @p request in one group named @p label. A dry run reports and aborts; an
/// error aborts when @p atomic, and keeps what ran before it when not; a stop
/// (time, memory, Stop) always aborts.
ScriptRun RunScriptGrouped(edit::EditSession& session, const ScriptRequest& request, bool atomic, bool dryRun,
                           const std::string& label, const std::atomic<bool>* cancel, const ScriptProgress& progress);

/// `whiteout://manual/lua-api`: one line per registry command -- its name, its
/// summary, its arguments with their types and enums -- so it cannot drift.
std::string LuaApiText();

} // namespace whiteout::flakes::mcp

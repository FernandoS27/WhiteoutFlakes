// script_run (MCP_SERVER_PLAN.md N8, L1): a Lua script as one tool call and one
// journal group. Its commands are the registry's, run by `Invoke` as every
// tool's are; each becomes a child row of the call in the MCP Log. The
// runtime is lua_runner's; this is the tool around it: the limits, the group,
// the progress, the answer.

#include "mcp/lua_runner.h"
#include "mcp/tools.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "settings_ini.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace whiteout::flakes::mcp {

namespace {

constexpr usize kMaxCode = 256 * 1024;
/// Windows ghosts a window that pumps no messages for 5 s; the hidden stdio
/// instance has no window and no user.
constexpr u32 kLiveBudgetMs = 4000;
constexpr u32 kHiddenBudgetMs = 120000;

ToolOutcome Done(ToolResult result) {
    ToolOutcome outcome;
    outcome.result = std::move(result);
    return outcome;
}

std::string Excerpt(const json::Value& value, usize limit) {
    std::string text = json::Write(value);
    if (text.size() > limit)
        text = text.substr(0, limit - 3) + "...";
    return text;
}

const char* StopName(ScriptStop stop) {
    switch (stop) {
    case ScriptStop::Time:
        return "time";
    case ScriptStop::Memory:
        return "memory";
    case ScriptStop::Cancelled:
        return "stop";
    default:
        return "";
    }
}

/// What the script returned, in a few words.
std::string ReturnedSummary(const json::Value& result) {
    if (result.isNull())
        return "returned nothing";
    if (result.isObject())
        return "returned a table of " + std::to_string(result.size()) + " key(s)";
    if (result.isArray())
        return "returned a list of " + std::to_string(result.size());
    std::string text = json::Write(result);
    if (text.size() > 80)
        text = text.substr(0, 77) + "...";
    return "returned " + text;
}

} // namespace

ToolOutcome RunScriptTool(ToolContext& context) {
    const json::Value& args = context.args;
    edit::EditSession* session = context.app.Edit().Session();
    if (!session)
        return Done(ErrorResult("No document is open in Edit Mode. doc_new makes one; doc_open opens a file."));
    ScriptRequest request;
    request.code = args.stringOf("code");
    if (request.code.empty() || request.code.size() > kMaxCode)
        return Done(ErrorResult("code is the Lua chunk: 1 to 262144 bytes."));
    if (const json::Value* given = args.find("args"); given && !given->isNull())
        request.args = *given;
    const u32 most = context.host.Hidden() ? kHiddenBudgetMs : kLiveBudgetMs;
    request.timeoutMs = std::clamp<u32>(args.u32Of("timeout_ms", 2000), 1u, most);
    request.memoryMb = std::clamp<u32>(args.u32Of("memory_mb", 64), 1u, 512u);
    request.seed = static_cast<i64>(args.numberOf("seed", 1.0));
    request.checkOnly = args.boolOf("check_only", false);
    request.luaDir = AssetDir() / "mcp" / "lua";
    const std::string named = args.stringOf("label");
    const std::string label = "MCP: script " + (named.empty() ? std::string("script") : named);
    const bool atomic = args.boolOf("atomic", true);
    const bool dryRun = args.boolOf("dry_run", false);

    session->Settle();
    CallSlot& slot = context.slot;
    McpHost& host = context.host;
    const ScriptRun run = RunScriptGrouped(*session, request, atomic, dryRun, label, &slot.cancelled,
                                           [&](f64 done, f64 total, const std::string& text) {
                                               host.Progress(slot, done, total, text);
                                           });
    const ScriptOutcome& out = run.outcome;
    for (const ScriptCall& call : out.calls)
        slot.children.push_back({call.name, Excerpt(call.args, 160), call.text, static_cast<f32>(call.ms), !call.ok});

    json::Value data = json::Value::object();
    data.set("ok", json::Value::boolean(out.ok));
    data.set("result", out.result);
    json::Value log = json::Value::array();
    for (const std::string& line : out.log)
        log.push(json::Value::string(line));
    data.set("log", std::move(log));
    if (out.logDropped)
        data.set("log_dropped", json::Value::number(out.logDropped));
    json::Value calls = json::Value::array();
    for (const ScriptCall& call : out.calls) {
        json::Value row = json::Value::object();
        row.set("name", json::Value::string(call.name));
        row.set("ok", json::Value::boolean(call.ok));
        row.set("text", json::Value::string(call.text));
        row.set("ms", json::Value::number(std::round(call.ms * 10.0) / 10.0));
        calls.push(std::move(row));
    }
    data.set("calls", std::move(calls));
    data.set("call_count", json::Value::number(out.callCount));
    data.set("steps", json::Value::number(static_cast<f64>(dryRun || run.rolledBack ? 0 : run.steps)));
    data.set("before", run.before);
    data.set("after", run.after);
    data.set("ms", json::Value::number(std::round(out.ms)));
    if (!out.ok) {
        json::Value error = json::Value::object();
        error.set("message", json::Value::string(out.message));
        if (out.line > 0)
            error.set("line", json::Value::number(out.line));
        if (!out.traceback.empty())
            error.set("traceback", json::Value::string(out.traceback));
        if (out.stop != ScriptStop::None)
            error.set("stopped", json::Value::string(StopName(out.stop)));
        error.set("rolled_back", json::Value::boolean(run.rolledBack));
        data.set("error", std::move(error));
    }

    const std::string commands = std::to_string(out.callCount) + " command(s)";
    std::string text;
    if (request.checkOnly) {
        text = out.ok ? "The script compiles; nothing ran." : "It does not compile: " + out.message;
    } else if (out.ok) {
        text = commands + ", " +
               (dryRun        ? std::string("a dry run: nothing kept")
                : run.steps   ? "one undo step of " + std::to_string(run.steps) + " edit(s)"
                              : std::string("nothing to undo")) +
               ", " + ReturnedSummary(out.result) + ".";
        if (run.steps && !dryRun) {
            text += " Undo: \"" + label + "\".";
            data.set("undo_label", json::Value::string(label));
        }
    } else {
        text = "The script failed" + (out.line > 0 ? " at line " + std::to_string(out.line) : std::string()) + ": " +
               out.message + ". " + commands + " ran; " +
               (run.rolledBack ? "everything was rolled back."
                : run.steps    ? "what ran before it is kept."
                               : "nothing was changed.");
    }
    ToolResult result = TextResult(std::move(text), std::move(data));
    result.isError = !out.ok;
    return Done(std::move(result));
}

} // namespace whiteout::flakes::mcp

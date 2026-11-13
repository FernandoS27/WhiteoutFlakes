#include "mcp/lua_runner.h"

#include "edit/commands/command_registry.h"
#include "mcp/command_batch.h"
#include "mcp/routers.h"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace whiteout::flakes::mcp {

namespace {

namespace commands = ::whiteout::flakes::edit::commands;
using Clock = std::chrono::steady_clock;

/// Instructions between the hook's looks at the clock, the cancel flag and the cap.
constexpr int kHookInterval = 10000;
/// Past this, a JSON integer is no longer exact.
constexpr f64 kExact = 9007199254740992.0;
/// Deeper than this is a table that holds itself.
constexpr int kMaxDepth = 100;

/// The memory a script may hold. Outside a binding a request past the cap is
/// refused and Lua raises its own error; inside one it is granted, so no push
/// of a binding's can raise, and the next hook stops the script instead.
struct Budget {
    usize used = 0;
    usize cap = 0;
    bool inBinding = false;
    bool overCap = false;
};

void* Allocate(void* ud, void* block, size_t oldSize, size_t newSize) {
    Budget& budget = *static_cast<Budget*>(ud);
    // A null block's old size names the kind of object, not bytes held.
    const usize held = block ? oldSize : 0;
    if (newSize == 0) {
        std::free(block);
        budget.used -= held;
        return nullptr;
    }
    if (newSize > held && budget.used + (newSize - held) > budget.cap) {
        budget.overCap = true;
        if (!budget.inBinding)
            return nullptr;
    }
    void* moved = std::realloc(block, newSize);
    if (moved)
        budget.used = budget.used - held + newSize;
    return moved;
}

class BindingScope {
public:
    explicit BindingScope(Budget& budget) : budget_(budget), was_(budget.inBinding) {
        budget_.inBinding = true;
    }
    ~BindingScope() {
        budget_.inBinding = was_;
    }
    BindingScope(const BindingScope&) = delete;
    BindingScope& operator=(const BindingScope&) = delete;

private:
    Budget& budget_;
    bool was_;
};

struct Runner {
    edit::EditSession& session;
    const ScriptRequest& request;
    const std::atomic<bool>* cancel = nullptr;
    const ScriptProgress& progress;
    std::string prelude;
    Budget budget;
    Clock::time_point start;
    Clock::time_point deadline;
    ScriptStop stop = ScriptStop::None;
    bool syntaxError = false;
    int nullRef = LUA_NOREF;
    int shapesRef = LUA_NOREF;
    usize logBytes = 0;
    ScriptOutcome out;

    void Call(lua_State* L);
    void Print(lua_State* L);
    void Progress(lua_State* L);
    void Module(lua_State* L);
};

Runner& RunnerOf(lua_State* L) {
    return **static_cast<Runner**>(lua_getextraspace(L));
}

const char* StopText(ScriptStop stop) {
    switch (stop) {
    case ScriptStop::Time:
        return "the script ran past its time budget";
    case ScriptStop::Memory:
        return "the script ran past its memory cap";
    default:
        return "the script was stopped";
    }
}

/// Every `kHookInterval` instructions: the deadline, Stop and the cap. Once one
/// trips, a yieldable thread yields and is never resumed; one that cannot (a
/// sort comparator, a gsub callback) raises, and raises again on every
/// instruction after, so no pcall can hold it.
void Hook(lua_State* L, lua_Debug*) {
    Runner& r = RunnerOf(L);
    if (r.stop == ScriptStop::None) {
        if (r.budget.overCap)
            r.stop = ScriptStop::Memory;
        else if (r.cancel && r.cancel->load())
            r.stop = ScriptStop::Cancelled;
        else if (Clock::now() >= r.deadline)
            r.stop = ScriptStop::Time;
        else
            return;
    }
    if (lua_isyieldable(L)) {
        lua_yield(L, 0);
        return;
    }
    lua_sethook(L, Hook, LUA_MASKCOUNT, 1);
    luaL_error(L, "%s", StopText(r.stop));
}

int Panic(lua_State* L) {
    const char* message = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "?";
    std::fprintf(stderr, "[mcp] Lua panic outside a protected call: %s\n", message);
    std::abort();
}

// ---- Lua and JSON ----------------------------------------------------------------------

/// A member's schema below @p schema: its property @p key, in it or in one of
/// its oneOf alternatives.
const json::Value* PropertySchema(const json::Value* schema, const std::string& key) {
    if (!schema)
        return nullptr;
    if (const json::Value* props = schema->find("properties"))
        if (const json::Value* found = props->find(key))
            return found;
    const json::Value& alternatives = schema->arrayOf("oneOf");
    for (usize i = 0; i < alternatives.size(); ++i)
        if (const json::Value* found = PropertySchema(&alternatives.at(i), key))
            return found;
    return nullptr;
}

const json::Value* ItemSchema(const json::Value* schema) {
    if (!schema)
        return nullptr;
    if (const json::Value* items = schema->find("items"))
        return items;
    const json::Value& alternatives = schema->arrayOf("oneOf");
    for (usize i = 0; i < alternatives.size(); ++i)
        if (const json::Value* items = ItemSchema(&alternatives.at(i)))
            return items;
    return nullptr;
}

/// "array", "object" or empty: what @p schema says an empty table is.
std::string SchemaShape(const json::Value* schema) {
    if (!schema)
        return {};
    const std::string& type = schema->stringOf("type");
    if (type == "array" || type == "object")
        return type;
    const json::Value& alternatives = schema->arrayOf("oneOf");
    for (usize i = 0; i < alternatives.size(); ++i)
        if (std::string shape = SchemaShape(&alternatives.at(i)); !shape.empty())
            return shape;
    return {};
}

/// @p value pushed as Lua. False when the stack cannot grow or the value is
/// past kMaxDepth. In a binding scope: nothing raises.
bool PushJson(lua_State* L, const Runner& r, const json::Value& value, int depth) {
    if (depth > kMaxDepth || !lua_checkstack(L, 4))
        return false;
    if (value.isNull()) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, r.nullRef);
    } else if (value.isBool()) {
        lua_pushboolean(L, value.asBool());
    } else if (value.isNumber()) {
        const f64 n = value.asNumber();
        if (n == std::floor(n) && std::abs(n) <= kExact)
            lua_pushinteger(L, static_cast<lua_Integer>(n));
        else
            lua_pushnumber(L, n);
    } else if (value.isString()) {
        lua_pushlstring(L, value.asString().data(), value.asString().size());
    } else if (value.isArray()) {
        lua_createtable(L, static_cast<int>(value.size()), 0);
        for (usize i = 0; i < value.size(); ++i) {
            if (!PushJson(L, r, value.at(i), depth + 1))
                return false;
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
    } else {
        lua_createtable(L, 0, static_cast<int>(value.size()));
        for (usize i = 0; i < value.size(); ++i) {
            const json::Member& member = value.memberAt(i);
            // A null member reads as absent.
            if (member.value.isNull())
                continue;
            lua_pushlstring(L, member.key.data(), member.key.size());
            if (!PushJson(L, r, member.value, depth + 1))
                return false;
            lua_rawset(L, -3);
        }
    }
    // An empty array or object keeps its shape on the way back.
    if ((value.isArray() || value.isObject()) && value.size() == 0) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, r.shapesRef);
        lua_pushvalue(L, -2);
        lua_pushstring(L, value.isArray() ? "array" : "object");
        lua_rawset(L, -3);
        lua_pop(L, 1);
    }
    return true;
}

/// The Lua value at @p index as JSON, read raw: no __index, __pairs or
/// __tostring runs. @p schema, when known, says what an empty table is.
bool ReadJson(lua_State* L, const Runner& r, int index, const json::Value* schema, const std::string& path,
              json::Value& out, std::string& error, int depth) {
    index = lua_absindex(L, index);
    const std::string at = path.empty() ? std::string("the value") : path;
    switch (lua_type(L, index)) {
    case LUA_TNIL:
        out = json::Value{};
        return true;
    case LUA_TBOOLEAN:
        out = json::Value::boolean(lua_toboolean(L, index) != 0);
        return true;
    case LUA_TNUMBER:
        if (lua_isinteger(L, index)) {
            const lua_Integer n = lua_tointegerx(L, index, nullptr);
            if (static_cast<f64>(n) > kExact || static_cast<f64>(n) < -kExact) {
                error = "an integer past 2^53 at " + at + " is not exact in JSON";
                return false;
            }
            out = json::Value::number(static_cast<f64>(n));
        } else {
            const f64 n = lua_tonumberx(L, index, nullptr);
            if (!std::isfinite(n)) {
                error = "not a JSON number at " + at + " (NaN or infinity)";
                return false;
            }
            out = json::Value::number(n);
        }
        return true;
    case LUA_TSTRING: {
        size_t size = 0;
        const char* text = lua_tolstring(L, index, &size);
        out = json::Value::string(std::string(text, size));
        return true;
    }
    case LUA_TTABLE:
        break;
    default:
        error = std::string("a ") + lua_typename(L, lua_type(L, index)) + " at " + at + " cannot be JSON";
        return false;
    }
    if (depth > kMaxDepth || !lua_checkstack(L, 6)) {
        error = "too deeply nested at " + at + " (a table that holds itself?)";
        return false;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, r.nullRef);
    const bool isNull = lua_rawequal(L, -1, index) != 0;
    lua_pop(L, 1);
    if (isNull) {
        out = json::Value{};
        return true;
    }
    usize count = 0;
    usize numbered = 0;
    usize named = 0;
    lua_Integer highest = 0;
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        ++count;
        if (lua_type(L, -2) == LUA_TSTRING) {
            ++named;
        } else if (lua_isinteger(L, -2)) {
            const lua_Integer k = lua_tointegerx(L, -2, nullptr);
            if (k >= 1) {
                ++numbered;
                highest = std::max(highest, k);
            }
        }
        lua_pop(L, 1);
    }
    if (count == 0) {
        // A proxy that holds nothing pretends to be what its metamethods say:
        // refused, rather than read as empty.
        if (lua_getmetatable(L, index)) {
            lua_pushstring(L, "__index");
            lua_rawget(L, -2);
            const bool proxy = !lua_isnil(L, -1);
            lua_pop(L, 1);
            lua_pushstring(L, "__pairs");
            lua_rawget(L, -2);
            const bool pairs = !lua_isnil(L, -1);
            lua_pop(L, 2);
            if (proxy || pairs) {
                error = "a proxy at " + at + " holds nothing itself: pass a plain table";
                return false;
            }
        }
        std::string shape;
        lua_rawgeti(L, LUA_REGISTRYINDEX, r.shapesRef);
        lua_pushvalue(L, index);
        lua_rawget(L, -2);
        if (lua_type(L, -1) == LUA_TSTRING)
            shape = lua_tostring(L, -1);
        lua_pop(L, 2);
        if (shape.empty())
            shape = SchemaShape(schema);
        out = shape == "array" ? json::Value::array() : json::Value::object();
        return true;
    }
    if (numbered == count && static_cast<usize>(highest) == count) {
        out = json::Value::array();
        for (usize i = 1; i <= count; ++i) {
            lua_rawgeti(L, index, static_cast<lua_Integer>(i));
            json::Value element;
            const bool read = ReadJson(L, r, -1, ItemSchema(schema), path + "[" + std::to_string(i - 1) + "]",
                                       element, error, depth + 1);
            lua_pop(L, 1);
            if (!read)
                return false;
            out.push(std::move(element));
        }
        return true;
    }
    if (named != count) {
        error = "mixed keys at " + at + ": a table is an array (keys 1..n) or an object (string keys)";
        return false;
    }
    // Sorted, so one table writes one object.
    std::vector<std::string> keys;
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        size_t size = 0;
        const char* key = lua_tolstring(L, -2, &size);
        keys.emplace_back(key, size);
        lua_pop(L, 1);
    }
    std::sort(keys.begin(), keys.end());
    out = json::Value::object();
    for (const std::string& key : keys) {
        lua_pushlstring(L, key.data(), key.size());
        lua_rawget(L, index);
        json::Value member;
        const bool read = ReadJson(L, r, -1, PropertySchema(schema, key), path.empty() ? key : path + "." + key,
                                   member, error, depth + 1);
        lua_pop(L, 1);
        if (!read)
            return false;
        out.set(key, std::move(member));
    }
    return true;
}

// ---- The bindings: plain values in, a status out, never a raise ------------------------

/// Tools a script cannot reach: what would undo, switch or save the document
/// under its open group, what a script already does, and what needs later frames.
bool Refused(std::string_view tool) {
    static constexpr std::string_view kRefused[] = {"history",     "doc_new",     "doc_open",   "doc_save",
                                                    "edit_batch",  "command_run", "render",     "script_run",
                                                    "job_status",  "skin_auto",   "asset_find", "texture_import"};
    return std::find(std::begin(kRefused), std::end(kRefused), tool) != std::end(kRefused);
}

void Runner::Call(lua_State* L) {
    const auto fail = [&](const std::string& message) {
        lua_pushboolean(L, 0);
        lua_pushlstring(L, message.data(), message.size());
    };
    if (lua_type(L, 1) != LUA_TSTRING || lua_type(L, 2) != LUA_TSTRING) {
        fail("cmd and tool are called by name");
        return;
    }
    const std::string kind = lua_tostring(L, 1);
    const std::string name = lua_tostring(L, 2);
    const std::string called = kind + "." + name;
    if (!lua_isnoneornil(L, 3) && lua_type(L, 3) != LUA_TTABLE) {
        fail(called + " takes a table of its arguments");
        return;
    }
    // The schema an empty table's shape is read from.
    const commands::CommandSpec* spec = nullptr;
    if (kind == "cmd") {
        spec = commands::Registry().Get(name);
        if (!spec) {
            fail(called + ": no such command; command_find lists them, and whiteout://manual/lua-api");
            return;
        }
    } else {
        if (Refused(name)) {
            fail(called + " is not available in a script: return, and call it as a tool");
            return;
        }
        if (const DirectTool* direct = FindDirectTool(name)) {
            spec = commands::Registry().Get(direct->command);
        } else if (const Router* router = FindRouter(name); router && lua_type(L, 3) == LUA_TTABLE) {
            lua_pushstring(L, "op");
            lua_rawget(L, 3);
            const std::string op = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : std::string();
            lua_pop(L, 1);
            for (const RouterOp& o : router->ops)
                if (o.op == op)
                    spec = commands::Registry().Get(o.command);
        }
    }
    json::Value args = json::Value::object();
    std::string error;
    if (lua_type(L, 3) == LUA_TTABLE &&
        !ReadJson(L, *this, 3, spec ? &spec->schema : nullptr, std::string(), args, error, 0)) {
        fail(called + ": " + error);
        return;
    }
    const Clock::time_point began = Clock::now();
    commands::CommandResult ran;
    if (kind == "cmd") {
        ran = Invoke(session, *spec, args);
    } else {
        json::Value commandArgs;
        std::string label;
        const commands::CommandSpec* routed = CommandOf(name, args, commandArgs, label, error);
        ran = routed ? Invoke(session, *routed, commandArgs)
                     : commands::CommandResult::Fail(error.empty() ? "no such tool" : error);
    }
    const f64 ms = std::chrono::duration<f64, std::milli>(Clock::now() - began).count();
    ++out.callCount;
    if (out.calls.size() < kScriptCallRows) {
        ScriptCall call;
        call.name = kind == "tool" && args.find("op") ? called + " " + args.stringOf("op") : called;
        call.args = args;
        call.ok = ran.ok;
        call.text = ran.ok ? ran.text : ran.error;
        call.ms = ms;
        out.calls.push_back(std::move(call));
    }
    if (!ran.ok) {
        fail(called + ": " + ran.error);
        return;
    }
    json::Value result = ran.data.isObject() ? ran.data : json::Value::object();
    if (!result.find("summary"))
        result.set("summary", json::Value::string(ran.text));
    lua_pushboolean(L, 1);
    if (!PushJson(L, *this, result, 0)) {
        lua_settop(L, 3);
        fail(called + ": its result is too deep for a script");
    }
}

void Runner::Print(lua_State* L) {
    if (lua_type(L, 1) != LUA_TSTRING)
        return;
    size_t size = 0;
    const char* text = lua_tolstring(L, 1, &size);
    if (out.log.size() >= kScriptLogLines || logBytes + size > kScriptLogBytes) {
        ++out.logDropped;
        return;
    }
    logBytes += size;
    out.log.emplace_back(text, size);
}

void Runner::Progress(lua_State* L) {
    if (!progress)
        return;
    const f64 done = lua_type(L, 1) == LUA_TNUMBER ? lua_tonumberx(L, 1, nullptr) : 0.0;
    const f64 total = lua_type(L, 2) == LUA_TNUMBER ? lua_tonumberx(L, 2, nullptr) : 0.0;
    const std::string text = lua_type(L, 3) == LUA_TSTRING ? lua_tostring(L, 3) : std::string();
    progress(done, total, text);
}

/// `require`'s source: a shipped module, by a name of [a-z_]. Never a path.
void Runner::Module(lua_State* L) {
    const std::string name = lua_type(L, 1) == LUA_TSTRING ? lua_tostring(L, 1) : std::string();
    const bool plain = !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || c == '_';
    });
    std::ifstream in(request.luaDir / (name + ".lua"), std::ios::binary);
    if (!plain || name == "prelude" || !in) {
        lua_pushnil(L);
        lua_pushstring(L, ("no shipped module '" + name + "'").c_str());
        return;
    }
    std::ostringstream text;
    text << in.rdbuf();
    const std::string source = text.str();
    lua_pushlstring(L, source.data(), source.size());
    lua_pushnil(L);
}

int BindCall(lua_State* L) {
    Runner& r = RunnerOf(L);
    {
        BindingScope scope(r.budget);
        r.Call(L);
    }
    return 2;
}

int BindPrint(lua_State* L) {
    Runner& r = RunnerOf(L);
    {
        BindingScope scope(r.budget);
        r.Print(L);
    }
    return 0;
}

int BindProgress(lua_State* L) {
    Runner& r = RunnerOf(L);
    {
        BindingScope scope(r.budget);
        r.Progress(L);
    }
    return 0;
}

int BindClock(lua_State* L) {
    Runner& r = RunnerOf(L);
    lua_pushnumber(L, std::chrono::duration<f64>(Clock::now() - r.start).count());
    return 1;
}

int BindModule(lua_State* L) {
    Runner& r = RunnerOf(L);
    {
        BindingScope scope(r.budget);
        r.Module(L);
    }
    return 2;
}

/// The state made ready, inside lua_pcall: the libraries the build has, the
/// prelude over the bindings, `args`, and the script's thread. C locals only:
/// a memory error here unwinds no C++ frame.
int Setup(lua_State* L) {
    Runner& r = RunnerOf(L);
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(L, 5);
    lua_pushnil(L);
    lua_setglobal(L, "dofile");
    lua_pushnil(L);
    lua_setglobal(L, "loadfile");
    lua_getglobal(L, LUA_STRLIBNAME);
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);
    // wf.null, and the shapes an empty table keeps, by weak key.
    lua_newtable(L);
    r.nullRef = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "k");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    r.shapesRef = luaL_ref(L, LUA_REGISTRYINDEX);
    if (luaL_loadbufferx(L, r.prelude.data(), r.prelude.size(), "=prelude", "t") != LUA_OK)
        return lua_error(L);
    lua_createtable(L, 0, 5);
    lua_pushcfunction(L, BindCall);
    lua_setfield(L, -2, "call");
    lua_pushcfunction(L, BindPrint);
    lua_setfield(L, -2, "print");
    lua_pushcfunction(L, BindProgress);
    lua_setfield(L, -2, "progress");
    lua_pushcfunction(L, BindClock);
    lua_setfield(L, -2, "clock");
    lua_pushcfunction(L, BindModule);
    lua_setfield(L, -2, "module");
    lua_rawgeti(L, LUA_REGISTRYINDEX, r.shapesRef);
    lua_rawgeti(L, LUA_REGISTRYINDEX, r.nullRef);
    lua_pushinteger(L, static_cast<lua_Integer>(r.request.seed));
    lua_call(L, 4, 0);
    if (!PushJson(L, r, r.request.args, 0))
        return luaL_error(L, "args is too deep");
    lua_setglobal(L, "args");
    if (luaL_loadbufferx(L, r.request.code.data(), r.request.code.size(), "=script", "t") != LUA_OK) {
        r.syntaxError = true;
        return lua_error(L);
    }
    lua_State* thread = lua_newthread(L);
    lua_pushvalue(L, -2);
    lua_xmove(L, thread, 1);
    return 1;
}

i32 LineOf(const std::string& message) {
    const std::string tag = "script:";
    const usize at = message.find(tag);
    if (at == std::string::npos)
        return 0;
    return std::atoi(message.c_str() + at + tag.size());
}

} // namespace

ScriptOutcome RunScript(edit::EditSession& session, const ScriptRequest& request, const std::atomic<bool>* cancel,
                        const ScriptProgress& progress) {
    Runner r{session, request, cancel, progress};
    r.start = Clock::now();
    r.deadline = r.start + std::chrono::milliseconds(request.timeoutMs);
    r.budget.cap = static_cast<usize>(request.memoryMb) * 1024u * 1024u;
    const auto finish = [&]() -> ScriptOutcome {
        r.out.ms = std::chrono::duration<f64, std::milli>(Clock::now() - r.start).count();
        return std::move(r.out);
    };
    {
        std::ifstream in(request.luaDir / "prelude.lua", std::ios::binary);
        if (!in) {
            r.out.message = "the Lua prelude is missing beside the editor (mcp/lua/prelude.lua)";
            return finish();
        }
        std::ostringstream text;
        text << in.rdbuf();
        r.prelude = text.str();
    }
    lua_State* L = lua_newstate(Allocate, &r.budget);
    if (!L) {
        r.out.message = "no memory for a Lua state";
        return finish();
    }
    lua_atpanic(L, Panic);
    *static_cast<Runner**>(lua_getextraspace(L)) = &r;
    // Setup cannot fail on memory: its cap is checked once it is done.
    r.budget.inBinding = true;
    lua_pushcfunction(L, Setup);
    const int setup = lua_pcall(L, 0, 1, 0);
    r.budget.inBinding = false;
    if (setup != LUA_OK || r.budget.overCap) {
        {
            BindingScope scope(r.budget);
            r.out.syntax = r.syntaxError;
            r.out.message = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : StopText(ScriptStop::Memory);
            r.out.line = LineOf(r.out.message);
        }
        lua_close(L);
        return finish();
    }
    if (request.checkOnly) {
        r.out.ok = true;
        lua_close(L);
        return finish();
    }
    lua_State* thread = lua_tothread(L, -1);
    lua_sethook(thread, Hook, LUA_MASKCOUNT, kHookInterval);
    int results = 0;
    const int status = lua_resume(thread, L, 0, &results);
    {
        BindingScope scope(r.budget);
        if (r.budget.overCap && r.stop == ScriptStop::None)
            r.stop = ScriptStop::Memory;
        if (status == LUA_OK && r.stop == ScriptStop::None) {
            std::string error;
            if (results > 0 && !ReadJson(thread, r, -results, nullptr, "return", r.out.result, error, 0))
                r.out.message = "the script's return value: " + error;
            else
                r.out.ok = true;
        } else if (status == LUA_YIELD || r.stop != ScriptStop::None) {
            r.out.stop = r.stop == ScriptStop::None ? ScriptStop::Cancelled : r.stop;
            r.out.message = StopText(r.out.stop);
        } else {
            r.out.message = lua_type(thread, -1) == LUA_TSTRING ? lua_tostring(thread, -1)
                                                                : "the script raised a value that is not a message";
            r.out.line = LineOf(r.out.message);
            luaL_traceback(L, thread, nullptr, 0);
            if (lua_type(L, -1) == LUA_TSTRING)
                r.out.traceback = lua_tostring(L, -1);
        }
    }
    lua_close(L);
    return finish();
}

ScriptRun RunScriptGrouped(edit::EditSession& session, const ScriptRequest& request, bool atomic, bool dryRun,
                           const std::string& label, const std::atomic<bool>* cancel, const ScriptProgress& progress) {
    ScriptRun run;
    run.before = DocumentCounts(session);
    session.BeginGroup(label);
    run.outcome = RunScript(session, request, cancel, progress);
    run.steps = session.GroupSize();
    run.after = DocumentCounts(session);
    const ScriptOutcome& out = run.outcome;
    const bool keep = !dryRun && (out.ok || (!atomic && out.stop == ScriptStop::None && !out.syntax));
    if (keep) {
        session.EndGroup();
    } else {
        session.AbortGroup();
        run.rolledBack = run.steps > 0;
        if (!dryRun)
            run.after = DocumentCounts(session);
    }
    return run;
}

std::string LuaApiText() {
    std::string out = "# The commands a script reaches as cmd.<name>{...}\n\n"
                      "Each line: the command, its arguments (required ones marked *), and what it does. "
                      "command_find {name} gives one command's whole schema.\n\n";
    for (const commands::CommandSpec& spec : commands::Registry().All()) {
        std::string line = "- `cmd." + spec.name + "{";
        const json::Value* props = spec.schema.find("properties");
        const json::Value& required = spec.schema.arrayOf("required");
        for (usize i = 0; props && i < props->size(); ++i) {
            const json::Member& member = props->memberAt(i);
            bool needed = false;
            for (usize k = 0; k < required.size(); ++k)
                needed |= required.at(k).asString() == member.key;
            std::string type = member.value.stringOf("type");
            const json::Value& values = member.value.arrayOf("enum");
            if (values.size() > 0) {
                type.clear();
                for (usize k = 0; k < values.size(); ++k)
                    type += (k ? "|" : "") + values.at(k).asString();
            }
            line += (i ? ", " : "") + member.key + (needed ? "*" : "") + (type.empty() ? "" : ": " + type);
        }
        line += "}`: " + spec.summary + "\n";
        out += line;
    }
    return out;
}

} // namespace whiteout::flakes::mcp

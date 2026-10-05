// ============================================================================
// script_run's runtime (MCP_SERVER_PLAN.md N8, MCP_NEXT_PLAN.md Phase 6):
// G-L1 the sandbox, G-L2 the limits, G-L3 one undo step, G-L4 the conversions,
// G-L5 reads that see writes, G-L6 no destructor jumped over, and G-L7 one
// script, one answer. Headless, over the physics warrior and a new model.
// ============================================================================

#include "edit/model_create.h"
#include "mcp/lua_runner.h"

#include "physics_warrior.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <new>
#include <string>
#include <thread>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace json = ::whiteout::models::gltf::json;

// G-L6: every C++ allocation counted, so an error path that jumped over a
// destructor shows as a count that does not come back.
namespace {
std::atomic<long long> gLive{0};
}

void* operator new(std::size_t size) {
    void* p = std::malloc(size ? size : 1);
    if (!p)
        std::abort();
    ++gLive;
    return p;
}
void operator delete(void* p) noexcept {
    if (p) {
        --gLive;
        std::free(p);
    }
}
void operator delete(void* p, std::size_t) noexcept {
    operator delete(p);
}
void* operator new[](std::size_t size) {
    return operator new(size);
}
void operator delete[](void* p) noexcept {
    operator delete(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    operator delete(p);
}

namespace {

edit::EditSession Warrior() {
    return edit::EditSession(physics_fixture::MakeWarrior().document, wem::ProfileId::Wc3Reforged);
}

edit::EditSession Blank() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

mcp::ScriptRequest Request(std::string code, u32 timeoutMs = 2000) {
    mcp::ScriptRequest request;
    request.code = std::move(code);
    request.timeoutMs = timeoutMs;
    request.luaDir = WDX_MCP_LUA_DIR;
    return request;
}

mcp::ScriptOutcome Run(edit::EditSession& session, std::string code, u32 timeoutMs = 2000) {
    return mcp::RunScript(session, Request(std::move(code), timeoutMs), nullptr, {});
}

json::Value Parse(const char* text) {
    json::ParseResult parsed = json::Parse(text);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

/// The script's return value, which must have run.
json::Value Returned(edit::EditSession& session, std::string code) {
    const mcp::ScriptOutcome out = Run(session, std::move(code));
    INFO(out.message << "\n" << out.traceback);
    REQUIRE(out.ok);
    return out.result;
}

} // namespace

TEST_CASE("G-L1: the sandbox holds", "[mcp][lua]") {
    edit::EditSession session = Blank();
    const json::Value gone = Returned(session, R"(
        return {io == nil, os == nil, debug == nil, package == nil, coroutine == nil, string.dump == nil,
                dofile == nil, loadfile == nil})");
    REQUIRE(gone.size() == 8);
    for (usize i = 0; i < gone.size(); ++i) {
        INFO(i);
        CHECK(gone.at(i).asBool());
    }
    CHECK(Returned(session, R"(return load("\27LuaT\0") == nil)").asBool());
    CHECK_FALSE(Returned(session, R"(return (pcall(setmetatable, {}, {__gc = function() end})))").asBool());
    // A __gc added after setmetatable never runs: nothing marked the table.
    const mcp::ScriptOutcome late = Run(session, R"(
        local mt = {}
        local t = setmetatable({}, mt)
        mt.__gc = function() print("collected") end
        t = nil
        collectgarbage()
        return true)");
    CHECK(late.ok);
    CHECK(late.log.empty());
    CHECK_FALSE(Returned(session, R"(return (pcall(require, "os")))").asBool());
    CHECK_FALSE(Returned(session, R"(return (pcall(require, "../prelude")))").asBool());
    CHECK_FALSE(Returned(session, R"(return (pcall(require, "prelude")))").asBool());
    CHECK_FALSE(Returned(session, R"(return (pcall(collectgarbage, "stop")))").asBool());
    CHECK(Returned(session, R"(return type(require("wf_math").cross))").asString() == "function");
}

TEST_CASE("G-L2: time, memory and Stop end a script, whatever it catches", "[mcp][lua]") {
    edit::EditSession session = Blank();
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    for (const char* code : {"while true do end", "while true do pcall(function() while true do end end) end",
                             "table.sort({3, 2, 1, 5, 4, 6, 8, 7}, function(a, b) while true do end end)",
                             "cmd.clip_add{name = 'Walk'} while true do end"}) {
        INFO(code);
        const mcp::ScriptRun run = mcp::RunScriptGrouped(session, Request(code, 150), true, false, "MCP: script t",
                                                         nullptr, {});
        CHECK_FALSE(run.outcome.ok);
        CHECK(run.outcome.stop == mcp::ScriptStop::Time);
        CHECK(run.outcome.message.find("time budget") != std::string::npos);
        CHECK(wem::ReflectBytes(session.Document()) == before);
    }
    mcp::ScriptRequest big = Request("local s = string.rep('x', 1e9) return #s");
    big.memoryMb = 16;
    const mcp::ScriptOutcome memory = mcp::RunScript(session, big, nullptr, {});
    CHECK_FALSE(memory.ok);
    CHECK(memory.stop == mcp::ScriptStop::Memory);
    // pcall cannot hold the cap either.
    big.code = "local ok = pcall(string.rep, 'x', 1e9) return ok";
    CHECK(mcp::RunScript(session, big, nullptr, {}).stop == mcp::ScriptStop::Memory);

    // Stop mid-run: what the script wrote is rolled back.
    std::atomic<bool> cancel{false};
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        cancel = true;
    });
    const mcp::ScriptRun stopped = mcp::RunScriptGrouped(
        session, Request("cmd.clip_add{name = 'Walk'} while true do end", 5000), true, false, "MCP: script t", &cancel, {});
    stopper.join();
    CHECK(stopped.outcome.stop == mcp::ScriptStop::Cancelled);
    CHECK(stopped.rolledBack);
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("G-L3: a script is one undo step, or none", "[mcp][lua]") {
    edit::EditSession session = Blank();
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    // A new model starts with its Stand.
    const f64 had = static_cast<f64>(session.Document().clips.size());
    const char* three = R"(
        cmd.clip_add{name = "Spell"}
        cmd.clip_add{name = "Walk"}
        cmd.clip_add{name = "Attack"}
        return #cmd.scene_query{kind = "clips"}.items)";
    const mcp::ScriptRun run = mcp::RunScriptGrouped(session, Request(three), true, false, "MCP: script three", nullptr, {});
    INFO(run.outcome.message);
    REQUIRE(run.outcome.ok);
    CHECK(run.outcome.result.asNumber() == had + 3);
    CHECK(run.outcome.callCount == 4);
    CHECK(session.UndoLabel() == "MCP: script three");
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    REQUIRE(session.Undo());

    // An error after two writes: nothing kept, or both with atomic off.
    const char* failing = R"(
        cmd.clip_add{name = "Spell"}
        cmd.clip_add{name = "Walk"}
        cmd.clip_rename{clip = "nobody", name = "x"})";
    const mcp::ScriptRun atomic = mcp::RunScriptGrouped(session, Request(failing), true, false, "MCP: script f", nullptr, {});
    CHECK_FALSE(atomic.outcome.ok);
    CHECK(atomic.outcome.line == 4);
    CHECK(atomic.outcome.message.find("cmd.clip_rename") != std::string::npos);
    CHECK(atomic.rolledBack);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    const mcp::ScriptRun kept = mcp::RunScriptGrouped(session, Request(failing), false, false, "MCP: script f", nullptr, {});
    CHECK_FALSE(kept.outcome.ok);
    CHECK_FALSE(kept.rolledBack);
    CHECK(kept.after.numberOf("clips") == had + 2);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // A dry run reports what it would do, and keeps nothing.
    const mcp::ScriptRun dry = mcp::RunScriptGrouped(session, Request(three), true, true, "MCP: script dry", nullptr, {});
    CHECK(dry.outcome.ok);
    CHECK(dry.after.numberOf("clips") == had + 3);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    // A read leaves no step.
    const mcp::ScriptRun read =
        mcp::RunScriptGrouped(session, Request("return cmd.document_status{}"), true, false, "MCP: script r", nullptr, {});
    CHECK(read.outcome.ok);
    CHECK(read.steps == 0);
}

TEST_CASE("G-L4: Lua and JSON convert both ways, or say where they cannot", "[mcp][lua]") {
    edit::EditSession session = Blank();
    mcp::ScriptRequest request = Request("return args");
    request.args = Parse(R"({"big":9007199254740992,"float":0.1,"neg":-3,"nested":{"a":[1,[2,3],{"b":"c"}],"e":[],"o":{}},
                            "holes":[1,null,3]})");
    const mcp::ScriptOutcome echoed = mcp::RunScript(session, request, nullptr, {});
    INFO(echoed.message);
    REQUIRE(echoed.ok);
    // Objects come back with their keys sorted.
    CHECK(json::Write(echoed.result) == json::Write(Parse(R"({"big":9007199254740992,"float":0.1,"holes":[1,null,3],
        "neg":-3,"nested":{"a":[1,[2,3],{"b":"c"}],"e":[],"o":{}}})")));
    CHECK(echoed.result.find("big")->asNumber() == 9007199254740992.0);
    request.code = "return {#args.holes, args.holes[2] == wf.null, math.type(args.big), math.type(args.float)}";
    const json::Value kinds = mcp::RunScript(session, request, nullptr, {}).result;
    CHECK(json::Write(kinds) == R"([3,true,"integer","float"])");
    CHECK(json::Write(Returned(session, "return {wf.array{}, wf.object{}, {}}")) == "[[],{},{}]");

    struct Refusal {
        const char* code;
        const char* says;
    };
    for (const Refusal& r : {Refusal{"return {1, x = 2}", "mixed keys at return"},
                             Refusal{"return {n = 0/0}", "not a JSON number at return.n"},
                             Refusal{"return {f = print}", "function at return.f"},
                             Refusal{"return {p = setmetatable({}, {__index = function() return 1 end})}", "proxy at return.p"},
                             Refusal{"return {i = math.maxinteger}", "past 2^53 at return.i"}}) {
        INFO(r.code);
        const mcp::ScriptOutcome out = Run(session, r.code);
        CHECK_FALSE(out.ok);
        CHECK(out.message.find(r.says) != std::string::npos);
    }
    // The command's schema shapes an empty table: an array where it says one.
    Run(session, "cmd.clip_add{name = 'Hold'}");
    const mcp::ScriptOutcome shaped = Run(session, R"(
        local mesh = cmd.mesh_create{primitive = "box"}.mesh
        cmd.key_set{clip = "Hold", node = cmd.scene_query{kind = "nodes"}.items[1].handle, ms = 0, translate = {0, 0, 1}}
        return cmd.key_erase{clip = "Hold", node = cmd.scene_query{kind = "nodes"}.items[1].handle, ms = {}}.summary)");
    INFO(shaped.message);
    CHECK(shaped.ok);
    // Arguments that cannot be JSON name their path.
    const mcp::ScriptOutcome bad = Run(session, "cmd.clip_add{name = print}");
    CHECK_FALSE(bad.ok);
    CHECK(bad.message.find("cmd.clip_add: a function at name") != std::string::npos);
    CHECK(bad.line == 1);
}

TEST_CASE("G-L5: a read sees the writes before it", "[mcp][lua]") {
    edit::EditSession session = Warrior();
    const json::Value turned = Returned(session, R"(
        local before = cmd.pose_query{clip = "Stand", ms = 500, nodes = {"head"}}
        cmd.pose_key{clip = "Stand", ms = 500, bones = {head = {rotate = {0, 0, 40}}}}
        local after = cmd.pose_query{clip = "Stand", ms = 500, nodes = {"head"}}
        local a, b = before.samples[1].nodes[1].rotation_deg, after.samples[1].nodes[1].rotation_deg
        return wf.math.distance(a, b))");
    CHECK(turned.asNumber() > 10.0);

    edit::EditSession blank = Blank();
    const json::Value moved = Returned(blank, R"(
        local mesh = cmd.mesh_create{primitive = "box"}.mesh
        local low = cmd.mesh_info{mesh = mesh}.meshes[1].bounds.min[3]
        cmd.transform{target = "faces", mesh = mesh, where = {position = {axis = "z", above = -1000}}, translate = {0, 0, 10}}
        return cmd.mesh_info{mesh = mesh}.meshes[1].bounds.min[3] - low)");
    CHECK(moved.asNumber() == Catch::Approx(10.0).margin(1e-3));
}

TEST_CASE("G-L6: no error path leaves a C++ object behind", "[mcp][lua]") {
    edit::EditSession session = Blank();
    std::atomic<bool> stop{true};
    mcp::ScriptRequest capped = Request("local s = string.rep('x', 1e8) return #s");
    capped.memoryMb = 4;
    const auto paths = [&] {
        Run(session, "cmd.clip_add{name = 3}");                     // a schema error
        Run(session, "cmd.clip_rename{clip = 'nobody', name = 'x'}"); // a command's failure
        Run(session, "cmd.clip_add{name = print}");                 // a conversion error
        Run(session, "error({})");                                  // a raised table
        Run(session, "while true do end", 0);                       // the budget
        mcp::RunScript(session, capped, nullptr, {});               // the cap
        mcp::RunScript(session, Request("while true do end"), &stop, {}); // Stop
        Run(session, "return (");                                   // a syntax error
    };
    paths();
    const long long live = gLive.load();
    for (int i = 0; i < 1000; ++i)
        paths();
    CHECK(gLive.load() == live);
}

TEST_CASE("G-L7: one script, one answer", "[mcp][lua]") {
    edit::EditSession session = Warrior();
    const char* code = R"(
        local seen = {}
        for name, _ in pairs({stand = 1, walk = 2, attack = 3, death = 4, spell = 5}) do seen[#seen + 1] = name end
        local q = cmd.pose_query{clip = "Walk", frames = 4, nodes = {"chest"}}
        return {order = seen, random = {math.random(), math.random(1, 100)}, pose = q.samples[2].nodes[1].rotation_deg})";
    const json::Value first = Returned(session, code);
    const json::Value second = Returned(session, code);
    CHECK(json::Write(first) == json::Write(second));
    mcp::ScriptRequest seeded = Request("return math.random(1, 1000000)");
    seeded.seed = 7;
    const f64 a = mcp::RunScript(session, seeded, nullptr, {}).result.asNumber();
    CHECK(mcp::RunScript(session, seeded, nullptr, {}).result.asNumber() == a);
    // The API page lists every command.
    CHECK(mcp::LuaApiText().find("cmd.pose_key{") != std::string::npos);
    // check_only compiles and runs nothing.
    mcp::ScriptRequest check = Request("cmd.clip_add{name = 'X'} return (");
    check.checkOnly = true;
    const mcp::ScriptOutcome syntax = mcp::RunScript(session, check, nullptr, {});
    CHECK(syntax.syntax);
    CHECK(syntax.line == 1);
}

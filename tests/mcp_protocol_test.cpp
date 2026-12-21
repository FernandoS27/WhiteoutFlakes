// ============================================================================
// The MCP methods in both eras (MCP_SERVER_PLAN.md G-M0 item 1): the legacy
// handshake, 2026-07-28's discover and per-request `_meta`, the error codes, and
// a tool call's two failure shapes. No device and no transport: the server is
// driven with a fake tool table and a backend that records what reached it.
// ============================================================================

#include "mcp/mcp_server.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::mcp;

namespace {

struct FakeBackend : ToolBackend {
    std::vector<std::string> called;
    std::vector<std::string> cancelled;
    f64 waitSeconds = -1.0;
    ToolResult CallTool(const ToolDef& tool, json::Value arguments, CallInfo& info) override {
        waitSeconds = info.waitSeconds;
        called.push_back(tool.name + " " + json::Write(arguments) + (info.modern ? " modern" : " legacy"));
        return TextResult("ran " + tool.name);
    }
    void Cancel(Transport, const json::Value& requestId) override {
        cancelled.push_back(json::Write(requestId));
    }
    bool ReadResource(std::string_view uri, std::string& mimeType, std::string& text) override {
        if (uri != "whiteout://manual/overview")
            return false;
        mimeType = "text/markdown";
        text = "# Overview";
        return true;
    }
};

ToolDef Tool(std::string name, const char* schema) {
    ToolDef t;
    t.name = std::move(name);
    t.description = "a test tool";
    t.inputSchema = *json::Parse(schema).value;
    return t;
}

std::vector<ToolDef> Tools() {
    return {Tool("echo", R"({"type":"object","properties":{},"additionalProperties":false})"),
            Tool("sized", R"({"type":"object","properties":{"size":{"type":"integer","minimum":512,"maximum":1568}},
                             "required":["size"],"additionalProperties":false})")};
}

std::vector<ResourceDef> Resources() {
    ResourceDef r;
    r.uri = "whiteout://manual/overview";
    r.name = "overview";
    return {r};
}

// A reference: a pointer `find` returns must point into the reply, not a copy.
const json::Value& Body(const Reply& reply) {
    return reply.body;
}

std::string Modern(const std::string& method, const std::string& params = "{}") {
    std::string p = params;
    const std::string meta = R"("_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28",
        "io.modelcontextprotocol/clientInfo":{"name":"probe","version":"1"},
        "io.modelcontextprotocol/clientCapabilities":{}})";
    p.insert(1, p.size() > 2 ? meta + "," : meta);
    return R"({"jsonrpc":"2.0","id":7,"method":")" + method + R"(","params":)" + p + "}";
}

std::string Legacy(const std::string& method, const std::string& params = "{}") {
    return R"({"jsonrpc":"2.0","id":3,"method":")" + method + R"(","params":)" + params + "}";
}

} // namespace

TEST_CASE("initialize answers a legacy client in its own revision", "[mcp][protocol]") {
    FakeBackend backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    const Reply reply = server.Handle(
        Legacy("initialize", R"({"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"cc","version":"2"}})"),
        context);
    const json::Value* result = Body(reply).find("result");
    REQUIRE(result);
    CHECK(result->stringOf("protocolVersion") == "2025-06-18");
    CHECK(result->find("serverInfo")->stringOf("name") == "whiteoutflakes");
    CHECK(result->find("capabilities")->find("tools"));
    CHECK(context.clientName == "cc");
    // A version it does not speak is answered with its newest.
    const Reply old = server.Handle(Legacy("initialize", R"({"protocolVersion":"2024-11-05"})"), context);
    CHECK(Body(old).find("result")->stringOf("protocolVersion") == "2025-11-25");
    // The legacy notification gets no reply at all.
    const Reply note = server.Handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})", context);
    CHECK_FALSE(note.hasBody);
}

TEST_CASE("server/discover and every 2026 result carry what the revision requires", "[mcp][protocol]") {
    FakeBackend backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    const Reply discover = server.Handle(Modern("server/discover"), context);
    const json::Value* result = Body(discover).find("result");
    REQUIRE(result);
    CHECK(result->stringOf("resultType") == "complete");
    const json::Value& versions = result->arrayOf("supportedVersions");
    REQUIRE(versions.size() == 3);
    CHECK(versions.at(0).asString() == "2026-07-28");
    CHECK(result->find("_meta")->find("io.modelcontextprotocol/serverInfo")->stringOf("name") == "whiteoutflakes");
    CHECK(context.clientName == "probe");

    for (const char* method : {"ping", "tools/list", "resources/list", "resources/templates/list"}) {
        INFO(method);
        const json::Value body = Body(server.Handle(Modern(method), context));
        REQUIRE(body.find("result"));
        CHECK(body.find("result")->stringOf("resultType") == "complete");
    }
    // The lists are cacheable results.
    const json::Value list = Body(server.Handle(Modern("tools/list"), context));
    CHECK(list.find("result")->find("ttlMs"));
    CHECK(list.find("result")->stringOf("cacheScope") == "private");
    const json::Value call = Body(server.Handle(Modern("tools/call", R"({"name":"echo","arguments":{}})"), context));
    CHECK(call.find("result")->stringOf("resultType") == "complete");
    REQUIRE(backend.called.size() == 1);
    CHECK(backend.called[0] == "echo {} modern");
}

TEST_CASE("A 2026 request in a version the server lacks is refused with the list", "[mcp][protocol]") {
    FakeBackend backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    const Reply reply = server.Handle(
        R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"1900-01-01"}}})",
        context);
    CHECK(reply.httpStatus == 400);
    const json::Value* error = Body(reply).find("error");
    REQUIRE(error);
    CHECK(error->numberOf("code") == -32022);
    CHECK(error->find("data")->stringOf("requested") == "1900-01-01");
    CHECK(error->find("data")->arrayOf("supported").size() == 3);
}

TEST_CASE("tools/list keeps its order and pages past 100 tools", "[mcp][protocol]") {
    std::vector<ToolDef> many;
    for (int i = 0; i < 150; ++i)
        many.push_back(Tool("tool_" + std::to_string(i), R"({"type":"object"})"));
    FakeBackend backend;
    McpServer server({}, many, {}, backend);
    RequestContext context;
    const json::Value first = Body(server.Handle(Legacy("tools/list"), context));
    const json::Value again = Body(server.Handle(Legacy("tools/list"), context));
    CHECK(json::Write(first) == json::Write(again));
    const json::Value* result = first.find("result");
    REQUIRE(result->arrayOf("tools").size() == 100);
    CHECK(result->arrayOf("tools").at(0).stringOf("name") == "tool_0");
    REQUIRE(result->stringOf("nextCursor") == "100");
    const json::Value second = Body(server.Handle(Legacy("tools/list", R"({"cursor":"100"})"), context));
    CHECK(second.find("result")->arrayOf("tools").size() == 50);
    CHECK_FALSE(second.find("result")->find("nextCursor"));
    const json::Value bad = Body(server.Handle(Legacy("tools/list", R"({"cursor":"x"})"), context));
    CHECK(bad.find("error")->numberOf("code") == -32602);
}

TEST_CASE("response_format is every tool's, kept from the run, and shapes the result", "[mcp][protocol]") {
    struct Structured : FakeBackend {
        ToolResult CallTool(const ToolDef& tool, json::Value arguments, CallInfo& info) override {
            FakeBackend::CallTool(tool, std::move(arguments), info);
            json::Value data = json::Value::object();
            data.set("faces", json::Value::number(6));
            return TextResult("Made a box.", std::move(data));
        }
    };
    Structured backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    // Listed on every tool, even one whose schema forbids anything else.
    const json::Value listed = Body(server.Handle(Legacy("tools/list"), context));
    const json::Value& echo = listed.find("result")->arrayOf("tools").at(0);
    CHECK(echo.find("inputSchema")->find("properties")->find("response_format") != nullptr);
    // Concise: the sentence, and the numbers with the sentence beside them.
    const json::Value concise =
        Body(server.Handle(Legacy("tools/call", R"({"name":"echo","arguments":{}})"), context));
    const json::Value* result = concise.find("result");
    REQUIRE(result != nullptr);
    CHECK(result->arrayOf("content").size() == 1);
    CHECK(result->find("structuredContent")->stringOf("summary") == "Made a box.");
    // Detailed: the numbers in the text too; the run never saw the argument.
    const json::Value detailed = Body(
        server.Handle(Legacy("tools/call", R"({"name":"echo","arguments":{"response_format":"detailed"}})"), context));
    const json::Value& content = detailed.find("result")->arrayOf("content");
    REQUIRE(content.size() == 2);
    CHECK(content.at(1).stringOf("text").find("\"faces\":6") != std::string::npos);
    CHECK(backend.called.back() == "echo {} legacy");
}

TEST_CASE("?ext=<area> lists that area's commands, and only those run", "[mcp][protocol]") {
    std::vector<ToolDef> extended;
    for (const char* area : {"pose", "anim", "pose", "mesh"}) {
        extended.push_back(Tool(std::string("cmd_") + area + std::to_string(extended.size()), R"({"type":"object"})"));
        extended.back().area = area;
    }
    FakeBackend backend;
    McpServer server({}, Tools(), {}, backend, extended);
    const auto names = [&](RequestContext& context) {
        std::vector<std::string> out;
        const json::Value listed = Body(server.Handle(Legacy("tools/list"), context));
        const json::Value& tools = listed.find("result")->arrayOf("tools");
        for (usize i = 0; i < tools.size(); ++i)
            out.push_back(tools.at(i).stringOf("name"));
        return out;
    };
    RequestContext pose;
    ParseExt("pose", pose);
    CHECK(names(pose) == std::vector<std::string>{"echo", "sized", "cmd_pose0", "cmd_pose2"});
    RequestContext two;
    ParseExt("mesh,anim", two);
    CHECK(names(two) == std::vector<std::string>{"echo", "sized", "cmd_anim1", "cmd_mesh3"});
    RequestContext all;
    ParseExt("all", all);
    CHECK(names(all).size() == 6);
    RequestContext none;
    ParseExt("", none);
    CHECK(names(none).size() == 2);
    // A tool another area holds is unknown to this list.
    CHECK(Body(server.Handle(Legacy("tools/call", R"({"name":"cmd_mesh3","arguments":{}})"), pose)).find("error"));
    CHECK(Body(server.Handle(Legacy("tools/call", R"({"name":"cmd_pose2","arguments":{}})"), pose)).find("result"));
}

TEST_CASE("wait_s is a writing tool's, and the run gets it apart from its arguments", "[mcp][protocol]") {
    std::vector<ToolDef> tools = Tools();
    tools[1].mutates = true;
    FakeBackend backend;
    McpServer server({}, tools, {}, backend);
    RequestContext context;
    const json::Value listed = Body(server.Handle(Legacy("tools/list"), context));
    const json::Value& list = listed.find("result")->arrayOf("tools");
    CHECK_FALSE(list.at(0).find("inputSchema")->find("properties")->find("wait_s"));
    CHECK(list.at(1).find("inputSchema")->find("properties")->find("wait_s"));
    // Stripped before the run: its own schema forbids anything it does not name.
    const json::Value ran =
        Body(server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{"size":600,"wait_s":30}})"), context));
    CHECK_FALSE(ran.find("result")->boolOf("isError"));
    CHECK(backend.called.back() == "sized {\"size\":600} legacy");
    CHECK(backend.waitSeconds == 30.0);
    server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{"size":600}})"), context);
    CHECK(backend.waitSeconds < 0.0);
    // Past the most it may ask, or on a tool that never waits: a bad argument.
    const json::Value tooLong =
        Body(server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{"size":600,"wait_s":500}})"), context));
    CHECK(tooLong.find("result")->boolOf("isError"));
    const json::Value reader =
        Body(server.Handle(Legacy("tools/call", R"({"name":"echo","arguments":{"wait_s":5}})"), context));
    CHECK(reader.find("result")->boolOf("isError"));
}

TEST_CASE("Malformed frames get the JSON-RPC codes", "[mcp][protocol]") {
    FakeBackend backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    CHECK(Body(server.Handle("{not json", context)).find("error")->numberOf("code") == -32700);
    // Batching left the protocol in 2025-06-18.
    CHECK(Body(server.Handle(R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])", context)).find("error")->numberOf("code") ==
          -32600);
    CHECK(Body(server.Handle(R"({"jsonrpc":"1.0","id":1,"method":"ping"})", context)).find("error")->numberOf("code") ==
          -32600);
    const Reply unknown = server.Handle(Legacy("nope/nothing"), context);
    CHECK(Body(unknown).find("error")->numberOf("code") == -32601);
    CHECK(unknown.httpStatus == 200);
    // A 2026 client is told the method does not exist with a 404.
    CHECK(server.Handle(Modern("nope/nothing"), context).httpStatus == 404);
    CHECK(Body(server.Handle(Legacy("ping"), context)).find("result"));
}

TEST_CASE("An unknown tool is a protocol error; a bad argument is a result", "[mcp][protocol]") {
    FakeBackend backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    const json::Value unknown = Body(server.Handle(Legacy("tools/call", R"({"name":"nope","arguments":{}})"), context));
    CHECK(unknown.find("error")->numberOf("code") == -32602);

    const json::Value bad = Body(server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{"size":9000}})"), context));
    const json::Value* result = bad.find("result");
    REQUIRE(result);
    CHECK(result->boolOf("isError"));
    const std::string text = result->arrayOf("content").at(0).stringOf("text");
    CHECK(text.find("args.size") != std::string::npos);
    CHECK(text.find("512 to 1568") != std::string::npos);
    const json::Value missing = Body(server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{}})"), context));
    CHECK(missing.find("result")->arrayOf("content").at(0).stringOf("text").find("required") != std::string::npos);
    const json::Value extra =
        Body(server.Handle(Legacy("tools/call", R"({"name":"echo","arguments":{"surprise":1}})"), context));
    CHECK(extra.find("result")->boolOf("isError"));
    CHECK(backend.called.empty());

    const json::Value good = Body(server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{"size":600}})"), context));
    CHECK_FALSE(good.find("result")->boolOf("isError"));
    CHECK(backend.called.size() == 1);
}

TEST_CASE("Cancellation reaches the backend and resources answer per era", "[mcp][protocol]") {
    FakeBackend backend;
    McpServer server({}, Tools(), Resources(), backend);
    RequestContext context;
    const Reply cancel = server.Handle(
        R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":"abc","reason":"bored"}})", context);
    CHECK_FALSE(cancel.hasBody);
    REQUIRE(backend.cancelled.size() == 1);
    CHECK(backend.cancelled[0] == "\"abc\"");

    const json::Value read = Body(server.Handle(Legacy("resources/read", R"({"uri":"whiteout://manual/overview"})"), context));
    CHECK(read.find("result")->arrayOf("contents").at(0).stringOf("text") == "# Overview");
    const json::Value legacyMissing =
        Body(server.Handle(Legacy("resources/read", R"({"uri":"whiteout://manual/none"})"), context));
    CHECK(legacyMissing.find("error")->numberOf("code") == -32002);
    const json::Value modernMissing =
        Body(server.Handle(Modern("resources/read", R"({"uri":"whiteout://manual/none"})"), context));
    CHECK(modernMissing.find("error")->numberOf("code") == -32602);
}

TEST_CASE("document and revision pin a call, and the run gets them apart from its arguments", "[mcp][protocol]") {
    struct Pinned : FakeBackend {
        std::string document;
        i64 revision = -2;
        ToolResult CallTool(const ToolDef& tool, json::Value arguments, CallInfo& info) override {
            document = info.document;
            revision = info.revision;
            return FakeBackend::CallTool(tool, std::move(arguments), info);
        }
    };
    std::vector<ToolDef> tools = Tools();
    tools[1].mutates = true;
    tools.push_back(Tool("doc_open", R"({"type":"object","properties":{},"additionalProperties":false})"));
    Pinned backend;
    McpServer server({}, tools, {}, backend);
    RequestContext context;
    const json::Value listed = Body(server.Handle(Legacy("tools/list"), context));
    const json::Value& list = listed.find("result")->arrayOf("tools");
    const auto has = [&](usize tool, const char* key) {
        return list.at(tool).find("inputSchema")->find("properties")->find(key) != nullptr;
    };
    // A reader names the document; a writer its revision too; doc_open picks one.
    CHECK(has(0, "document"));
    CHECK_FALSE(has(0, "revision"));
    CHECK(has(1, "document"));
    CHECK(has(1, "revision"));
    CHECK_FALSE(has(2, "document"));
    const json::Value ran = Body(server.Handle(
        Legacy("tools/call", R"({"name":"sized","arguments":{"size":600,"document":"doc4","revision":12}})"), context));
    CHECK_FALSE(ran.find("result")->boolOf("isError"));
    CHECK(backend.called.back() == "sized {\"size\":600} legacy");
    CHECK(backend.document == "doc4");
    CHECK(backend.revision == 12);
    server.Handle(Legacy("tools/call", R"({"name":"sized","arguments":{"size":600}})"), context);
    CHECK(backend.document.empty());
    CHECK(backend.revision == -1);
    // A reader has no revision to give.
    const json::Value reader =
        Body(server.Handle(Legacy("tools/call", R"({"name":"echo","arguments":{"revision":3}})"), context));
    CHECK(reader.find("result")->boolOf("isError"));
}

TEST_CASE("A call meant for another tab, or past an edit it has not seen, is refused", "[mcp][protocol]") {
    PinState now;
    now.active = "doc3";
    now.activeTitle = "House";
    now.revision = 7;
    now.pinnedTitle = "Barn";
    CHECK_FALSE(PinRefusal(now, "", -1));
    CHECK_FALSE(PinRefusal(now, "doc3", 7));
    CHECK_FALSE(PinRefusal(now, "doc3", -1));
    const std::optional<std::string> tab = PinRefusal(now, "doc5", 7);
    REQUIRE(tab);
    CHECK(tab->find("the user switched tabs") != std::string::npos);
    CHECK(tab->find(R"(doc_open {"document": "doc5"})") != std::string::npos);
    now.pinnedTitle.clear();
    const std::optional<std::string> closed = PinRefusal(now, "doc5", -1);
    REQUIRE(closed);
    CHECK(closed->find("no longer open") != std::string::npos);
    const std::optional<std::string> stale = PinRefusal(now, "doc3", 5);
    REQUIRE(stale);
    CHECK(stale->find("revision 7, not 5") != std::string::npos);
    const std::optional<std::string> none = PinRefusal(PinState{}, "doc1", -1);
    REQUIRE(none);
    CHECK(none->find("no document is open") != std::string::npos);
}

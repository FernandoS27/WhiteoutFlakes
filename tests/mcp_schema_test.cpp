// ============================================================================
// The curated tools' metadata (MCP_SERVER_PLAN.md G-M0 item 2): every schema
// parses and keeps to the checker's subset, every name is one the Claude API
// accepts, and nothing the model reads is past Claude Code's 2,048 characters.
// The checker's own behaviour is pinned here too, since what it enforces is
// what a client is told.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "mcp/routers.h"
#include "mcp/schema_check.h"
#include "mcp/tool_defs.h"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <regex>
#include <set>
#include <sstream>

using namespace whiteout::flakes;
using namespace whiteout::flakes::mcp;

TEST_CASE("Every curated tool parses and keeps to the subset", "[mcp][schema]") {
    std::vector<std::string> errors;
    const std::vector<ToolDef> tools = BuildCuratedTools(&errors);
    for (const std::string& e : errors)
        UNSCOPED_INFO(e);
    CHECK(errors.empty());
    REQUIRE(tools.size() >= 3);
    const std::regex name("^[a-zA-Z0-9_-]{1,64}$");
    std::set<std::string> seen;
    for (const ToolDef& tool : tools) {
        INFO(tool.name);
        CHECK(std::regex_match(tool.name, name));
        CHECK(seen.insert(tool.name).second);
        CHECK(!tool.description.empty());
        CHECK(tool.description.size() <= 2048);
        CHECK(tool.inputSchema.stringOf("type") == "object");
        CHECK(CheckSchemaSubset(tool.inputSchema).empty());
        if (!tool.outputSchema.isNull())
            CHECK(CheckSchemaSubset(tool.outputSchema).empty());
        // A read-only tool is never also destructive.
        CHECK_FALSE((tool.annotations.readOnly && tool.annotations.destructive));
    }
}

namespace {

struct NoBackend : ToolBackend {
    ToolResult CallTool(const ToolDef& tool, json::Value, CallInfo&) override {
        return TextResult("ran " + tool.name);
    }
    void Cancel(Transport, const json::Value&) override {}
    bool ReadResource(std::string_view, std::string&, std::string&) override {
        return false;
    }
};

/// Every tool tools/list names, following nextCursor; @p pages counts the pages.
std::vector<json::Value> ListAll(const McpServer& server, RequestContext& context, u32& pages) {
    std::vector<json::Value> tools;
    std::string cursor;
    pages = 0;
    for (;;) {
        const std::string params = cursor.empty() ? "{}" : R"({"cursor":")" + cursor + "\"}";
        const Reply reply =
            server.Handle(R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":)" + params + "}", context);
        const json::Value* result = reply.body.find("result");
        REQUIRE(result != nullptr);
        const json::Value* page = result->find("tools");
        REQUIRE(page != nullptr);
        CHECK(page->size() <= 100);
        for (usize i = 0; i < page->size(); ++i)
            tools.push_back(page->at(i));
        ++pages;
        cursor = result->stringOf("nextCursor");
        if (cursor.empty() || pages > 20)
            break;
    }
    return tools;
}

} // namespace

TEST_CASE("ext lists commands as tools, paged; the default and each area fit VS Code", "[mcp][schema]") {
    std::vector<std::string> errors;
    const std::vector<ToolDef> curated = BuildCuratedTools(&errors);
    const std::vector<ToolDef> extended = BuildExtendedTools();
    REQUIRE(extended.size() == whiteout::flakes::edit::commands::Registry().All().size());
    NoBackend backend;
    McpServer server({}, curated, {}, backend, extended);
    // VS Code turns on at most 128 tools across all its servers: the default
    // list leaves most of that to the others.
    RequestContext plain;
    u32 pages = 0;
    CHECK(ListAll(server, plain, pages).size() == curated.size());
    CHECK(curated.size() <= 48);
    // Any one area fits beside the curated tools; ext=all is for clients
    // without a cap, and MCP.md says so.
    std::set<std::string> areas;
    for (const ToolDef& tool : extended) {
        INFO(tool.name);
        CHECK(!tool.area.empty());
        areas.insert(tool.area);
    }
    for (const std::string& area : areas) {
        RequestContext one;
        ParseExt(area, one);
        const std::vector<json::Value> listed = ListAll(server, one, pages);
        INFO(area << ": " << listed.size());
        CHECK(listed.size() <= 128);
        CHECK(listed.size() > curated.size());
    }
    RequestContext all;
    ParseExt("all", all);
    const std::vector<json::Value> listed = ListAll(server, all, pages);
    CHECK(listed.size() == curated.size() + extended.size());
    CHECK(pages == (listed.size() + 99) / 100);
    // Every tool that changes the document waits for the user, for wait_s.
    for (usize i = 0; i < listed.size(); ++i) {
        const ToolDef& tool = i < curated.size() ? curated[i] : extended[i - curated.size()];
        INFO(tool.name);
        REQUIRE(listed[i].stringOf("name") == tool.name);
        CHECK((listed[i].find("inputSchema")->find("properties")->find("wait_s") != nullptr) == tool.mutates);
    }
    const std::regex name("^[a-zA-Z0-9_-]{1,64}$");
    std::set<std::string> seen;
    for (const json::Value& tool : listed) {
        INFO(tool.stringOf("name"));
        CHECK(std::regex_match(tool.stringOf("name"), name));
        CHECK(seen.insert(tool.stringOf("name")).second);
        CHECK(CheckSchemaSubset(*tool.find("inputSchema")).empty());
    }
    // A cmd_ tool runs only for a list that named it.
    const std::string call = R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"cmd_clip_add",)"
                             R"("arguments":{"name":"Walk","duration_ms":1000}}})";
    CHECK(server.Handle(call, plain).body.find("error") != nullptr);
    RequestContext pose;
    ParseExt("pose", pose);
    CHECK(server.Handle(call, pose).body.find("error") != nullptr);
    const Reply ran = server.Handle(call, all);
    REQUIRE(ran.body.find("result") != nullptr);
    CHECK_FALSE(ran.body.find("result")->boolOf("isError"));
}

TEST_CASE("The server's instructions fit Claude Code's limit", "[mcp][schema]") {
    std::ifstream file(WDX_MCP_INSTRUCTIONS, std::ios::binary);
    REQUIRE(file);
    std::ostringstream text;
    text << file.rdbuf();
    CHECK(!text.str().empty());
    CHECK(text.str().size() <= 2048);
}

TEST_CASE("Every curated tool has a runner in the host", "[mcp][schema]") {
    // The host's table is the app's, which no test stands up: read where it
    // is written. A tool defined and not named there answers "not available
    // in this build" to every call.
    std::ifstream file(WDX_MCP_HOST_SOURCE, std::ios::binary);
    REQUIRE(file);
    std::ostringstream text;
    text << file.rdbuf();
    const std::string host = text.str();
    std::vector<std::string> errors;
    for (const ToolDef& tool : BuildCuratedTools(&errors)) {
        INFO(tool.name);
        CHECK(host.find("{\"" + tool.name + "\", Run") != std::string::npos);
    }
    // A tool that fronts a job needs a runner of its own: the registry's
    // refuses a job, and tells the caller to use a tool named after the command.
    const auto fronts = [&](std::string_view tool, std::string_view command) {
        const whiteout::flakes::edit::commands::CommandSpec* spec =
            whiteout::flakes::edit::commands::Registry().Get(command);
        if (spec == nullptr || !spec->hints.job)
            return;
        INFO(tool << " runs " << command);
        CHECK(host.find("{\"" + std::string(tool) + "\", RunCommandTool}") == std::string::npos);
    };
    for (const Router& router : Routers())
        for (const RouterOp& op : router.ops)
            fronts(router.tool, op.command);
    for (const DirectTool& direct : DirectTools())
        fronts(direct.tool, direct.command);
}

TEST_CASE("A router takes what each of its ops takes for a name they share", "[mcp][schema]") {
    std::vector<std::string> errors;
    const std::vector<ToolDef> tools = BuildCuratedTools(&errors);
    const ToolDef* scene = nullptr;
    for (const ToolDef& tool : tools)
        if (tool.name == "scene_edit")
            scene = &tool;
    REQUIRE(scene != nullptr);
    // A retopology's method and a fracture's are one name with other values:
    // the union lists neither, and each command checks its own.
    for (const char* call : {R"({"op":"retopo","method":"layout"})", R"({"op":"fracture","meshes":"m","method":"slices"})"}) {
        INFO(call);
        CHECK_FALSE(ValidateAgainst(scene->inputSchema, *json::Parse(call).value));
    }
    CHECK(ValidateAgainst(scene->inputSchema, *json::Parse(R"({"op":"shatter"})").value));
}

TEST_CASE("The checker names the field, the value and what was allowed", "[mcp][schema]") {
    const json::Value schema = *json::Parse(R"({
      "type":"object",
      "properties":{
        "mode":{"type":"string","enum":["set","add"]},
        "views":{"type":"array","maxItems":2,"items":{"oneOf":[
          {"type":"string","enum":["front","back"]},
          {"type":"object","properties":{"eye":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},
           "required":["eye"],"additionalProperties":false}]}}
      },
      "additionalProperties":false})").value;
    CHECK(CheckSchemaSubset(schema).empty());
    CHECK_FALSE(ValidateAgainst(schema, *json::Parse(R"({"views":["front",{"eye":[1,2,3]}]})").value));

    auto error = ValidateAgainst(schema, *json::Parse(R"({"mode":"toggle"})").value);
    REQUIRE(error);
    CHECK(error->path == "args.mode");
    CHECK(error->message.find("\"set\"") != std::string::npos);

    error = ValidateAgainst(schema, *json::Parse(R"({"views":["side"]})").value);
    REQUIRE(error);
    CHECK(error->path == "args.views[0]");

    error = ValidateAgainst(schema, *json::Parse(R"({"views":[{"eye":[1,2]}]})").value);
    REQUIRE(error);
    CHECK(error->message.find("at least 3") != std::string::npos);

    error = ValidateAgainst(schema, *json::Parse(R"({"colour":1})").value);
    REQUIRE(error);
    CHECK(error->message.find("known: mode, views") != std::string::npos);

    // Anything outside the subset is refused, so the checker and the client
    // never read two different schemas.
    CHECK_FALSE(CheckSchemaSubset(*json::Parse(R"({"type":"object","patternProperties":{}})").value).empty());
    CHECK_FALSE(CheckSchemaSubset(*json::Parse(R"({"type":"widget"})").value).empty());
}

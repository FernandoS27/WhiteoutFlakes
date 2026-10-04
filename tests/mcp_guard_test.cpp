// ============================================================================
// HttpGuard's matrix (MCP_SERVER_PLAN.md G-M0 item 3, R§8): loopback Host and
// Origin, the bearer token, the protocol version, Accept, and 2026-07-28's
// mirrored headers. Pure functions, so no socket is opened.
// ============================================================================

#include "mcp/http_guard.h"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <map>
#include <string>

using namespace whiteout::flakes;
using namespace whiteout::flakes::mcp;

namespace {

constexpr u16 kPort = 13390;
const std::string kToken = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

struct Headers {
    std::map<std::string, std::string> values{
        {"host", "127.0.0.1:13390"},
        {"authorization", "Bearer " + kToken},
        {"accept", "application/json, text/event-stream"},
    };
    Headers& Set(std::string key, std::string value) {
        for (char& c : key)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        values[key] = std::move(value);
        return *this;
    }
    Headers& Drop(std::string key) {
        for (char& c : key)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        values.erase(key);
        return *this;
    }
    HeaderLookup Lookup() const {
        return [this](std::string_view name) -> std::optional<std::string> {
            std::string key(name);
            for (char& c : key)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const auto it = values.find(key);
            if (it == values.end())
                return std::nullopt;
            return it->second;
        };
    }
};

GuardVerdict Check(const Headers& headers) {
    return CheckRequest(headers.Lookup(), GuardConfig{kPort, kToken});
}

} // namespace

TEST_CASE("A loopback request with the token passes", "[mcp][guard]") {
    CHECK(Check(Headers{}).Passed());
    CHECK(Check(Headers{}.Set("Host", "localhost:13390")).Passed());
    CHECK(Check(Headers{}.Set("Origin", "http://localhost:6274")).Passed());
    CHECK(Check(Headers{}.Set("Authorization", "bearer " + kToken)).Passed());
    CHECK(Check(Headers{}.Set("Accept", "*/*")).Passed());
    CHECK(Check(Headers{}.Set("MCP-Protocol-Version", "2025-06-18")).Passed());
}

TEST_CASE("DNS rebinding and foreign origins get 403", "[mcp][guard]") {
    CHECK(Check(Headers{}.Set("Host", "evil.example:13390")).status == 403);
    CHECK(Check(Headers{}.Set("Host", "127.0.0.1:1")).status == 403);
    CHECK(Check(Headers{}.Drop("Host")).status == 403);
    CHECK(Check(Headers{}.Set("Origin", "http://evil.example")).status == 403);
    CHECK(Check(Headers{}.Set("Origin", "null")).status == 403);
    CHECK(Check(Headers{}.Set("Origin", "http://127.0.0.1.evil.example")).status == 403);
}

TEST_CASE("A missing or wrong token gets 401", "[mcp][guard]") {
    CHECK(Check(Headers{}.Drop("Authorization")).status == 401);
    CHECK(Check(Headers{}.Set("Authorization", "Bearer nope")).status == 401);
    CHECK(Check(Headers{}.Set("Authorization", "Basic " + kToken)).status == 401);
    CHECK(Check(Headers{}.Set("Authorization", "Bearer " + kToken + "0")).status == 401);
}

TEST_CASE("Version and Accept are checked", "[mcp][guard]") {
    const GuardVerdict version = Check(Headers{}.Set("MCP-Protocol-Version", "2099-01-01"));
    CHECK(version.status == 400);
    CHECK(version.body.find("error")->numberOf("code") == -32022);
    CHECK(Check(Headers{}.Drop("Accept")).status == 406);
    CHECK(Check(Headers{}.Set("Accept", "application/json")).status == 406);
}

TEST_CASE("2026 requests mirror their method and name into headers", "[mcp][guard]") {
    const Message call = ParseMessage(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"render",
        "_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28"}}})");
    Headers good;
    good.Set("MCP-Protocol-Version", "2026-07-28").Set("Mcp-Method", "tools/call").Set("Mcp-Name", "render");
    CHECK(CheckMirroredHeaders(good.Lookup(), call).Passed());
    // The base64 sentinel decodes before the comparison.
    Headers encoded = good;
    encoded.Set("Mcp-Name", "=?base64?cmVuZGVy?=");
    CHECK(CheckMirroredHeaders(encoded.Lookup(), call).Passed());

    Headers wrongName = good;
    wrongName.Set("Mcp-Name", "scene_query");
    const GuardVerdict mismatch = CheckMirroredHeaders(wrongName.Lookup(), call);
    CHECK(mismatch.status == 400);
    CHECK(mismatch.body.find("error")->numberOf("code") == -32020);
    Headers noMethod = good;
    noMethod.Drop("Mcp-Method");
    CHECK(CheckMirroredHeaders(noMethod.Lookup(), call).status == 400);
    Headers otherVersion = good;
    otherVersion.Set("MCP-Protocol-Version", "2025-11-25");
    CHECK(CheckMirroredHeaders(otherVersion.Lookup(), call).status == 400);

    // A legacy request carries none of them and passes.
    const Message legacy = ParseMessage(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"render"}})");
    CHECK(CheckMirroredHeaders(Headers{}.Lookup(), legacy).Passed());
}

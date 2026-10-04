#include "mcp/http_guard.h"

#include "mcp/mcp_server.h"

#include <whiteout/models/gltf/parser.h>

#include <algorithm>
#include <cctype>
#include <vector>

namespace whiteout::flakes::mcp {

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string Trim(std::string_view s) {
    const usize a = s.find_first_not_of(" \t");
    if (a == std::string_view::npos)
        return {};
    const usize b = s.find_last_not_of(" \t");
    return std::string(s.substr(a, b - a + 1));
}

bool IsLoopbackHost(std::string_view host) {
    return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

/// `scheme://host[:port]` with a loopback host.
bool IsLoopbackOrigin(std::string_view origin) {
    const std::string lower = Lower(origin);
    std::string_view rest = lower;
    if (rest.rfind("http://", 0) == 0)
        rest.remove_prefix(7);
    else if (rest.rfind("https://", 0) == 0)
        rest.remove_prefix(8);
    else
        return false;
    if (const usize slash = rest.find('/'); slash != std::string_view::npos)
        rest = rest.substr(0, slash);
    std::string_view host = rest;
    if (host.size() && host.front() == '[') {
        const usize close = host.find(']');
        if (close == std::string_view::npos)
            return false;
        host = host.substr(0, close + 1);
    } else if (const usize colon = host.find(':'); colon != std::string_view::npos) {
        host = host.substr(0, colon);
    }
    return IsLoopbackHost(host);
}

/// Equal in time independent of where the strings differ.
bool SameSecret(std::string_view a, std::string_view b) {
    unsigned diff = a.size() == b.size() ? 0u : 1u;
    for (usize i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned>(static_cast<unsigned char>(a[i]) ^
                                      static_cast<unsigned char>(i < b.size() ? b[i] : 0));
    return diff == 0;
}

bool AcceptsBoth(std::string_view accept) {
    bool json = false;
    bool sse = false;
    usize start = 0;
    while (start <= accept.size()) {
        usize comma = accept.find(',', start);
        if (comma == std::string_view::npos)
            comma = accept.size();
        std::string item = Lower(Trim(accept.substr(start, comma - start)));
        if (const usize semi = item.find(';'); semi != std::string::npos)
            item = Trim(item.substr(0, semi));
        json |= item == "application/json" || item == "application/*" || item == "*/*";
        sse |= item == "text/event-stream" || item == "text/*" || item == "*/*";
        start = comma + 1;
    }
    return json && sse;
}

GuardVerdict Reject(i32 status, std::string reason, json::Value body = {}) {
    GuardVerdict v;
    v.status = status;
    v.reason = std::move(reason);
    v.body = std::move(body);
    return v;
}

GuardVerdict Mismatch(const Message& message, std::string reason) {
    json::Value body = MakeError(message.id, rpc::kHeaderMismatch, "Header mismatch: " + reason);
    return Reject(400, std::move(reason), std::move(body));
}

} // namespace

std::optional<std::string> DecodeHeaderValue(std::string_view value) {
    constexpr std::string_view kPrefix = "=?base64?";
    constexpr std::string_view kSuffix = "?=";
    if (value.size() < kPrefix.size() + kSuffix.size() || value.substr(0, kPrefix.size()) != kPrefix ||
        value.substr(value.size() - kSuffix.size()) != kSuffix)
        return std::string(value);
    std::vector<u8> bytes;
    if (!::whiteout::models::gltf::DecodeBase64(
            value.substr(kPrefix.size(), value.size() - kPrefix.size() - kSuffix.size()), bytes))
        return std::nullopt;
    return std::string(bytes.begin(), bytes.end());
}

GuardVerdict CheckRequest(const HeaderLookup& header, const GuardConfig& config) {
    const std::string port = std::to_string(config.port);
    const std::string host = Lower(Trim(header("Host").value_or("")));
    if (host != "127.0.0.1:" + port && host != "localhost:" + port)
        return Reject(403, "Host '" + host + "' is not this server's loopback address");
    if (const std::optional<std::string> origin = header("Origin"); origin && !IsLoopbackOrigin(Trim(*origin)))
        return Reject(403, "Origin '" + *origin + "' is not loopback");

    if (!config.token.empty()) {
        const std::string auth = Trim(header("Authorization").value_or(""));
        const std::string scheme = Lower(auth.substr(0, (std::min)(auth.size(), usize{7})));
        if (scheme != "bearer " || !SameSecret(Trim(std::string_view(auth).substr(7)), config.token))
            return Reject(401, "missing or wrong bearer token");
    }

    if (const std::optional<std::string> version = header("MCP-Protocol-Version");
        version && !IsSupportedVersion(Trim(*version))) {
        json::Value supported = json::Value::array();
        supported.push(json::Value::string(std::string(kModernVersion)));
        for (std::string_view v : kLegacyVersions)
            supported.push(json::Value::string(std::string(v)));
        json::Value data = json::Value::object();
        data.set("supported", std::move(supported));
        data.set("requested", json::Value::string(Trim(*version)));
        return Reject(400, "unsupported MCP-Protocol-Version " + *version,
                      MakeError({}, rpc::kUnsupportedProtocolVersion, "Unsupported protocol version", std::move(data)));
    }

    if (!AcceptsBoth(header("Accept").value_or("")))
        return Reject(406, "Accept must list application/json and text/event-stream");
    return {};
}

GuardVerdict CheckMirroredHeaders(const HeaderLookup& header, const Message& message) {
    if (message.kind != MessageKind::Request)
        return {};
    const std::optional<std::string> headerVersion = header("MCP-Protocol-Version");
    std::string bodyVersion;
    if (const json::Value* v = MetaOf(message, kMetaProtocolVersion))
        bodyVersion = v->asString();
    const bool modern = !bodyVersion.empty() || (headerVersion && Trim(*headerVersion) == kModernVersion);
    if (!modern)
        return {};

    if (!headerVersion)
        return Mismatch(message, "the MCP-Protocol-Version header is missing");
    if (Trim(*headerVersion) != bodyVersion)
        return Mismatch(message, "MCP-Protocol-Version header '" + Trim(*headerVersion) +
                                     "' does not match the body's '" + bodyVersion + "'");

    const std::optional<std::string> method = header("Mcp-Method");
    if (!method)
        return Mismatch(message, "the Mcp-Method header is missing");
    if (Trim(*method) != message.method)
        return Mismatch(message, "Mcp-Method header '" + Trim(*method) + "' does not match body value '" +
                                     message.method + "'");

    std::string bodyName;
    if (message.method == "tools/call" || message.method == "prompts/get")
        bodyName = message.params.stringOf("name");
    else if (message.method == "resources/read")
        bodyName = message.params.stringOf("uri");
    else
        return {};
    const std::optional<std::string> name = header("Mcp-Name");
    if (!name)
        return Mismatch(message, "the Mcp-Name header is missing");
    const std::optional<std::string> decoded = DecodeHeaderValue(Trim(*name));
    if (!decoded)
        return Mismatch(message, "the Mcp-Name header's base64 is malformed");
    if (*decoded != bodyName)
        return Mismatch(message, "Mcp-Name header value '" + *decoded + "' does not match body value '" + bodyName + "'");
    return {};
}

} // namespace whiteout::flakes::mcp

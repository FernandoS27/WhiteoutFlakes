#include "mcp/mcp_server.h"

#include "mcp/schema_check.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <span>

namespace whiteout::flakes::mcp {

namespace {

constexpr usize kPageSize = 100;
/// How long a client may cache a list or a read (2026-07-28's CacheableResult).
/// The tool table never changes while the process runs.
constexpr f64 kListTtlMs = 3600000.0;

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

json::Value SupportedVersions() {
    json::Value list = json::Value::array();
    list.push(Str(kModernVersion));
    for (std::string_view v : kLegacyVersions)
        list.push(Str(v));
    return list;
}

/// Every tool's `response_format`, which the server reads and keeps from the
/// run: a client may show the model only the text, or only structuredContent.
void AddResponseFormat(ToolDef& tool) {
    json::Value properties = tool.inputSchema.find("properties") ? *tool.inputSchema.find("properties")
                                                                 : json::Value::object();
    if (properties.find("response_format"))
        return;
    json::Value format = json::Value::object();
    format.set("type", Str("string"));
    json::Value values = json::Value::array();
    values.push(Str("concise"));
    values.push(Str("detailed"));
    format.set("enum", std::move(values));
    format.set("default", Str("concise"));
    format.set("description", Str("concise: a sentence, the numbers in structuredContent. detailed: the numbers in "
                                  "the text as JSON too, for a client that shows only text."));
    properties.set("response_format", std::move(format));
    tool.inputSchema.set("properties", std::move(properties));
}

/// A `mutates` tool's `wait_s`: how long it waits for the user's gesture.
void AddWait(ToolDef& tool) {
    if (!tool.mutates)
        return;
    json::Value properties = tool.inputSchema.find("properties") ? *tool.inputSchema.find("properties")
                                                                 : json::Value::object();
    if (properties.find("wait_s"))
        return;
    json::Value wait = json::Value::object();
    wait.set("type", Str("number"));
    wait.set("minimum", json::Value::number(0));
    wait.set("maximum", json::Value::number(120));
    wait.set("default", json::Value::number(10));
    wait.set("description", Str("Seconds to wait while the user holds a drag or a tool open before giving up. "
                                "Past the client's own timeout only when the call carries a progressToken."));
    properties.set("wait_s", std::move(wait));
    tool.inputSchema.set("properties", std::move(properties));
}

/// The tools that make, pick or list documents, or read no document at all:
/// no `document` to pin them to.
constexpr std::string_view kUnpinned[] = {"doc_new",     "doc_open",   "editor_status", "command_find",
                                          "docs_search", "job_status", "asset_find"};

/// `document` on every tool that works on the active document, and `revision`
/// on those that change it: a call made for another tab, or past an edit the
/// agent has not seen, is refused before it runs.
void AddPin(ToolDef& tool) {
    if (std::find(std::begin(kUnpinned), std::end(kUnpinned), tool.name) != std::end(kUnpinned))
        return;
    json::Value properties = tool.inputSchema.find("properties") ? *tool.inputSchema.find("properties")
                                                                 : json::Value::object();
    if (properties.find("document") || properties.find("revision"))
        return;
    json::Value document = json::Value::object();
    document.set("type", Str("string"));
    document.set("description", Str("The document this call is for (doc_new, doc_open and editor_status give it): "
                                    "refused, nothing changed, when another tab is active."));
    properties.set("document", std::move(document));
    if (tool.mutates) {
        json::Value revision = json::Value::object();
        revision.set("type", Str("integer"));
        revision.set("minimum", json::Value::number(0));
        revision.set("description", Str("The revision your last call returned: refused, nothing changed, when the "
                                        "document has been edited or undone since."));
        properties.set("revision", std::move(revision));
    }
    tool.inputSchema.set("properties", std::move(properties));
    tool.pinned = true;
}

/// Where a list resumes: the index the previous page stopped at.
bool ParseCursor(const json::Value& params, usize& start) {
    start = 0;
    const json::Value* cursor = params.find("cursor");
    if (!cursor || cursor->isNull())
        return true;
    const std::string& text = cursor->asString();
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        return false;
    start = static_cast<usize>(std::strtoull(text.c_str(), nullptr, 10));
    return true;
}

} // namespace

void ParseExt(std::string_view value, RequestContext& context) {
    context.areas.clear();
    context.extended = false;
    if (value.empty())
        return;
    context.extended = true;
    if (value == "all")
        return;
    while (!value.empty()) {
        const usize comma = value.find(',');
        const std::string_view area = value.substr(0, comma);
        if (!area.empty())
            context.areas.emplace_back(area);
        value = comma == std::string_view::npos ? std::string_view() : value.substr(comma + 1);
    }
    context.extended = !context.areas.empty();
}

bool IsSupportedVersion(std::string_view version) {
    if (version == kModernVersion)
        return true;
    for (std::string_view v : kLegacyVersions)
        if (version == v)
            return true;
    return false;
}

ToolResult TextResult(std::string text, json::Value structured) {
    ToolResult result;
    json::Value block = json::Value::object();
    block.set("type", Str("text"));
    block.set("text", json::Value::string(std::move(text)));
    result.content.push(std::move(block));
    result.structured = std::move(structured);
    return result;
}

std::optional<std::string> PinRefusal(const PinState& now, const std::string& document, i64 revision) {
    if (!document.empty() && document != now.active) {
        if (now.active.empty())
            return "Nothing changed: no document is open, so " + document + " is not either. doc_open opens a file.";
        const std::string active = "'" + now.activeTitle + "' (" + now.active + ")";
        if (now.pinnedTitle.empty())
            return "Nothing changed: " + document + " is no longer open; the active document is " + active + ".";
        return "Nothing changed: the active document is " + active + ", not '" + now.pinnedTitle + "' (" + document +
               "); the user switched tabs. doc_open {\"document\": \"" + document +
               "\"} brings it back to the front, if the user is not working in the other.";
    }
    if (revision >= 0 && now.revision >= 0 && revision != now.revision)
        return "Nothing changed: " + (now.active.empty() ? std::string("the document") : now.active) +
               " is at revision " + std::to_string(now.revision) + ", not " + std::to_string(revision) +
               ": it was edited or undone since (by the user, or another client). history list shows the steps; "
               "call again with revision " + std::to_string(now.revision) + " to go ahead.";
    return std::nullopt;
}

ToolResult ErrorResult(std::string text) {
    ToolResult result = TextResult(std::move(text));
    result.isError = true;
    return result;
}

McpServer::McpServer(ServerIdentity identity, std::vector<ToolDef> tools, std::vector<ResourceDef> resources,
                     ToolBackend& backend, std::vector<ToolDef> extended)
    : identity_(std::move(identity)), tools_(std::move(tools)), extended_(std::move(extended)),
      resources_(std::move(resources)), backend_(backend) {
    for (ToolDef& tool : tools_) {
        AddResponseFormat(tool);
        AddWait(tool);
        AddPin(tool);
    }
    for (ToolDef& tool : extended_) {
        AddResponseFormat(tool);
        AddWait(tool);
        AddPin(tool);
    }
}

bool McpServer::Lists(const ToolDef& extended, const RequestContext& context) const {
    return context.extended &&
           (context.areas.empty() ||
            std::find(context.areas.begin(), context.areas.end(), extended.area) != context.areas.end());
}

const ToolDef* McpServer::FindTool(std::string_view name, const RequestContext& context) const {
    for (const ToolDef& tool : tools_)
        if (tool.name == name)
            return &tool;
    for (const ToolDef& tool : extended_)
        if (tool.name == name && Lists(tool, context))
            return &tool;
    return nullptr;
}

const ToolDef* McpServer::FindTool(std::string_view name, bool extended) const {
    for (const ToolDef& tool : tools_)
        if (tool.name == name)
            return &tool;
    for (const ToolDef& tool : extended ? std::span<const ToolDef>(extended_) : std::span<const ToolDef>())
        if (tool.name == name)
            return &tool;
    return nullptr;
}

json::Value McpServer::ServerInfo() const {
    json::Value info = json::Value::object();
    info.set("name", Str(identity_.name));
    info.set("title", Str(identity_.title));
    info.set("version", Str(identity_.version));
    return info;
}

json::Value McpServer::Capabilities() const {
    json::Value tools = json::Value::object();
    tools.set("listChanged", json::Value::boolean(false));
    json::Value caps = json::Value::object();
    caps.set("tools", std::move(tools));
    caps.set("resources", json::Value::object());
    return caps;
}

json::Value McpServer::ToolJson(const ToolDef& tool, Transport transport) const {
    json::Value out = json::Value::object();
    out.set("name", Str(tool.name));
    if (!tool.title.empty())
        out.set("title", Str(tool.title));
    out.set("description", Str(tool.description));
    out.set("inputSchema", tool.inputSchema);
    if (!tool.outputSchema.isNull())
        out.set("outputSchema", tool.outputSchema);
    json::Value annotations = json::Value::object();
    if (!tool.title.empty())
        annotations.set("title", Str(tool.title));
    annotations.set("readOnlyHint", json::Value::boolean(tool.annotations.readOnly));
    annotations.set("destructiveHint", json::Value::boolean(tool.annotations.destructive));
    annotations.set("idempotentHint", json::Value::boolean(tool.annotations.idempotent));
    annotations.set("openWorldHint", json::Value::boolean(tool.annotations.openWorld));
    out.set("annotations", std::move(annotations));
    json::Value meta = json::Value::object();
    if (tool.alwaysLoad)
        meta.set("anthropic/alwaysLoad", json::Value::boolean(true));
    if (tool.maxResultChars)
        meta.set("anthropic/maxResultSizeChars", json::Value::number(tool.maxResultChars));
    // Over HTTP the user is beside the editor; a client a script started over
    // stdio has nobody to ask (C7).
    if (tool.requiresUserInteraction && transport == Transport::Http)
        meta.set("anthropic/requiresUserInteraction", json::Value::boolean(true));
    if (meta.size())
        out.set("_meta", std::move(meta));
    return out;
}

Reply McpServer::Handle(std::string_view body, RequestContext& context) const {
    const Message message = ParseMessage(body);
    Reply reply;
    if (message.kind == MessageKind::Invalid) {
        reply.body = MakeError(message.id, message.errorCode, message.error);
        reply.httpStatus = 400;
        return reply;
    }
    if (message.kind == MessageKind::Response) {
        reply.hasBody = false;
        return reply;
    }

    // The era is the request's own: a version in `_meta` is the stateless
    // revision; its absence is a legacy client after `initialize`.
    std::string version;
    if (const json::Value* v = MetaOf(message, kMetaProtocolVersion))
        version = v->asString();
    const bool modern = !version.empty();
    if (modern && version != kModernVersion) {
        if (message.kind == MessageKind::Notification) {
            reply.hasBody = false;
            reply.httpStatus = 400;
            return reply;
        }
        json::Value data = json::Value::object();
        data.set("supported", SupportedVersions());
        data.set("requested", Str(version));
        reply.body = MakeError(message.id, rpc::kUnsupportedProtocolVersion, "Unsupported protocol version",
                               std::move(data));
        reply.httpStatus = 400;
        return reply;
    }
    if (modern)
        if (const json::Value* info = MetaOf(message, kMetaClientInfo); info && !info->stringOf("name").empty())
            context.clientName = info->stringOf("name");

    if (message.kind == MessageKind::Notification) {
        reply.hasBody = false;
        reply.httpStatus = 202;
        if (message.method == "notifications/cancelled")
            if (const json::Value* id = message.params.find("requestId"))
                backend_.Cancel(context.transport, *id);
        return reply;
    }

    // Wraps a result with what the era requires of it.
    const auto complete = [&](json::Value result, bool cacheable) {
        if (modern) {
            result.set("resultType", Str("complete"));
            json::Value meta = result.find("_meta") ? *result.find("_meta") : json::Value::object();
            meta.set(kMetaServerInfo, ServerInfo());
            result.set("_meta", std::move(meta));
            if (cacheable) {
                result.set("ttlMs", json::Value::number(kListTtlMs));
                result.set("cacheScope", Str("private"));
            }
        }
        reply.body = MakeResult(message.id, std::move(result));
        return reply;
    };
    const auto fail = [&](i32 code, std::string text, i32 status) {
        reply.body = MakeError(message.id, code, text);
        reply.httpStatus = modern ? status : 200;
        return reply;
    };
    const std::string& method = message.method;
    const json::Value& params = message.params;

    if (method == "initialize") {
        // A legacy handshake whatever else the request carries: a dual-era
        // server selects legacy semantics from `initialize` alone.
        std::string asked = params.stringOf("protocolVersion");
        bool known = false;
        for (std::string_view v : kLegacyVersions)
            known |= asked == v;
        if (const json::Value* info = params.find("clientInfo"); info && !info->stringOf("name").empty())
            context.clientName = info->stringOf("name");
        json::Value result = json::Value::object();
        result.set("protocolVersion", Str(known ? asked : std::string(kLegacyVersions[0])));
        result.set("capabilities", Capabilities());
        result.set("serverInfo", ServerInfo());
        if (!identity_.instructions.empty())
            result.set("instructions", Str(identity_.instructions));
        reply.body = MakeResult(message.id, std::move(result));
        return reply;
    }
    if (method == "ping")
        return complete(json::Value::object(), false);
    if (method == "server/discover") {
        json::Value result = json::Value::object();
        result.set("supportedVersions", SupportedVersions());
        result.set("capabilities", Capabilities());
        json::Value meta = json::Value::object();
        meta.set(kMetaServerInfo, ServerInfo());
        result.set("_meta", std::move(meta));
        if (!identity_.instructions.empty())
            result.set("instructions", Str(identity_.instructions));
        if (modern) {
            result.set("resultType", Str("complete"));
            result.set("ttlMs", json::Value::number(kListTtlMs));
            result.set("cacheScope", Str("private"));
        }
        reply.body = MakeResult(message.id, std::move(result));
        return reply;
    }
    if (method == "tools/list") {
        // The curated tools, then, for a list that asked, its commands.
        std::vector<const ToolDef*> listed;
        for (const ToolDef& tool : tools_)
            listed.push_back(&tool);
        for (const ToolDef& tool : extended_)
            if (Lists(tool, context))
                listed.push_back(&tool);
        const usize total = listed.size();
        usize start = 0;
        if (!ParseCursor(params, start) || start > total)
            return fail(rpc::kInvalidParams, "Invalid cursor", 200);
        json::Value list = json::Value::array();
        const usize end = (std::min)(total, start + kPageSize);
        for (usize i = start; i < end; ++i)
            list.push(ToolJson(*listed[i], context.transport));
        json::Value result = json::Value::object();
        result.set("tools", std::move(list));
        if (end < total)
            result.set("nextCursor", Str(std::to_string(end)));
        return complete(std::move(result), true);
    }
    if (method == "tools/call") {
        const std::string& name = params.stringOf("name");
        const ToolDef* tool = FindTool(name, context);
        if (!tool)
            return fail(rpc::kInvalidParams, "Unknown tool: '" + name + "'. tools/list names every tool.", 200);
        json::Value arguments = json::Value::object();
        if (const json::Value* args = params.find("arguments"); args && !args->isNull())
            arguments = *args;
        // A bad argument is a result the model reads and corrects, not a
        // protocol error (2025-11-25).
        if (std::optional<SchemaError> error = ValidateAgainst(tool->inputSchema, arguments)) {
            ToolResult bad = ErrorResult("Invalid arguments for " + name + ": " + error->path + " " + error->message +
                                         ". The tool's inputSchema lists every argument.");
            json::Value result = json::Value::object();
            result.set("content", std::move(bad.content));
            result.set("isError", json::Value::boolean(true));
            return complete(std::move(result), false);
        }
        // The server's own arguments: the run's schema knows neither.
        const bool detailed = arguments.stringOf("response_format") == "detailed";
        const json::Value* wait = arguments.find("wait_s");
        const f64 waitSeconds = wait ? wait->asNumber(-1.0) : -1.0;
        CallInfo info;
        if (tool->pinned) {
            info.document = arguments.stringOf("document");
            if (const json::Value* revision = arguments.find("revision"))
                info.revision = revision->asI64(-1);
        }
        const auto serverOwn = [&](const std::string& key) {
            return key == "response_format" || key == "wait_s" ||
                   (tool->pinned && (key == "document" || key == "revision"));
        };
        bool strip = false;
        for (usize i = 0; i < arguments.size(); ++i)
            strip = strip || serverOwn(arguments.memberAt(i).key);
        if (strip) {
            json::Value rest = json::Value::object();
            for (usize i = 0; i < arguments.size(); ++i)
                if (!serverOwn(arguments.memberAt(i).key))
                    rest.set(arguments.memberAt(i).key, arguments.memberAt(i).value);
            arguments = std::move(rest);
        }
        info.waitSeconds = waitSeconds;
        info.context = &context;
        info.requestId = message.id;
        if (const json::Value* token = MetaOf(message, "progressToken"))
            info.progressToken = *token;
        info.clientName = context.clientName;
        info.modern = modern;
        ToolResult ran = backend_.CallTool(*tool, std::move(arguments), info);
        // The sentence rides in structuredContent as well, and `detailed` puts
        // the numbers in the text: whichever part a client shows has both.
        if (ran.structured.isObject()) {
            const std::string sentence = ran.content.size() ? ran.content.at(0).stringOf("text") : std::string();
            if (!sentence.empty() && !ran.structured.find("summary"))
                ran.structured.set("summary", Str(sentence));
            if (detailed) {
                json::Value block = json::Value::object();
                block.set("type", Str("text"));
                block.set("text", json::Value::string(json::Write(ran.structured)));
                ran.content.push(std::move(block));
            }
        }
        json::Value result = json::Value::object();
        result.set("content", std::move(ran.content));
        if (!ran.structured.isNull())
            result.set("structuredContent", std::move(ran.structured));
        result.set("isError", json::Value::boolean(ran.isError));
        return complete(std::move(result), false);
    }
    if (method == "resources/list") {
        usize start = 0;
        if (!ParseCursor(params, start) || start > resources_.size())
            return fail(rpc::kInvalidParams, "Invalid cursor", 200);
        json::Value list = json::Value::array();
        const usize end = (std::min)(resources_.size(), start + kPageSize);
        for (usize i = start; i < end; ++i) {
            const ResourceDef& r = resources_[i];
            json::Value item = json::Value::object();
            item.set("uri", Str(r.uri));
            item.set("name", Str(r.name));
            if (!r.title.empty())
                item.set("title", Str(r.title));
            if (!r.description.empty())
                item.set("description", Str(r.description));
            item.set("mimeType", Str(r.mimeType));
            list.push(std::move(item));
        }
        json::Value result = json::Value::object();
        result.set("resources", std::move(list));
        if (end < resources_.size())
            result.set("nextCursor", Str(std::to_string(end)));
        return complete(std::move(result), true);
    }
    if (method == "resources/templates/list") {
        json::Value result = json::Value::object();
        result.set("resourceTemplates", json::Value::array());
        return complete(std::move(result), true);
    }
    if (method == "resources/read") {
        const std::string& uri = params.stringOf("uri");
        std::string mime;
        std::string text;
        if (uri.empty() || !backend_.ReadResource(uri, mime, text)) {
            reply.body = MakeError(message.id, modern ? rpc::kInvalidParams : rpc::kResourceNotFoundLegacy,
                                   "Resource not found: '" + uri + "'. resources/list names every resource.");
            return reply;
        }
        json::Value content = json::Value::object();
        content.set("uri", Str(uri));
        content.set("mimeType", Str(mime));
        content.set("text", json::Value::string(std::move(text)));
        json::Value contents = json::Value::array();
        contents.push(std::move(content));
        json::Value result = json::Value::object();
        result.set("contents", std::move(contents));
        return complete(std::move(result), true);
    }
    return fail(rpc::kMethodNotFound, "Method not found: " + method, 404);
}

} // namespace whiteout::flakes::mcp

#include "mcp/json_rpc.h"

namespace whiteout::flakes::mcp {

namespace {

constexpr u32 kMaxDepth = 96;

Message Invalid(i32 code, std::string why, json::Value id = {}) {
    Message m;
    m.errorCode = code;
    m.error = std::move(why);
    m.id = std::move(id);
    return m;
}

bool IsValidId(const json::Value& id) {
    return id.isString() || id.isNumber();
}

} // namespace

Message ParseMessage(std::string_view body) {
    json::ParseResult parsed = json::Parse(body, kMaxDepth);
    if (!parsed.ok())
        return Invalid(rpc::kParseError, "Parse error: " + parsed.error);
    json::Value& root = *parsed.value;
    if (root.isArray())
        return Invalid(rpc::kInvalidRequest, "Batch requests are not supported");
    if (!root.isObject())
        return Invalid(rpc::kInvalidRequest, "A message must be a JSON object");
    if (root.stringOf("jsonrpc") != "2.0")
        return Invalid(rpc::kInvalidRequest, "jsonrpc must be \"2.0\"");

    const json::Value* id = root.find("id");
    const json::Value* method = root.find("method");
    if (!method) {
        if (id && (root.find("result") || root.find("error"))) {
            Message m;
            m.kind = MessageKind::Response;
            m.id = *id;
            return m;
        }
        return Invalid(rpc::kInvalidRequest, "A request needs a method", id ? *id : json::Value{});
    }
    if (!method->isString() || method->asString().empty())
        return Invalid(rpc::kInvalidRequest, "method must be a non-empty string", id ? *id : json::Value{});
    if (id && !IsValidId(*id))
        return Invalid(rpc::kInvalidRequest, "id must be a string or a number");

    Message m;
    m.kind = id ? MessageKind::Request : MessageKind::Notification;
    m.method = method->asString();
    if (id)
        m.id = *id;
    if (const json::Value* params = root.find("params")) {
        if (!params->isObject() && !params->isNull())
            return Invalid(rpc::kInvalidParams, "params must be an object", m.id);
        m.params = *params;
    }
    return m;
}

json::Value MakeResult(const json::Value& id, json::Value result) {
    json::Value out = json::Value::object();
    out.set("jsonrpc", json::Value::string("2.0"));
    out.set("id", id);
    out.set("result", std::move(result));
    return out;
}

json::Value MakeError(const json::Value& id, i32 code, std::string_view message, json::Value data) {
    json::Value error = json::Value::object();
    error.set("code", json::Value::number(code));
    error.set("message", json::Value::string(std::string(message)));
    if (!data.isNull())
        error.set("data", std::move(data));
    json::Value out = json::Value::object();
    out.set("jsonrpc", json::Value::string("2.0"));
    out.set("id", id);
    out.set("error", std::move(error));
    return out;
}

json::Value MakeNotification(std::string_view method, json::Value params) {
    json::Value out = json::Value::object();
    out.set("jsonrpc", json::Value::string("2.0"));
    out.set("method", json::Value::string(std::string(method)));
    out.set("params", std::move(params));
    return out;
}

const json::Value* MetaOf(const Message& message, std::string_view key) {
    const json::Value* meta = message.params.find("_meta");
    return meta ? meta->find(key) : nullptr;
}

} // namespace whiteout::flakes::mcp

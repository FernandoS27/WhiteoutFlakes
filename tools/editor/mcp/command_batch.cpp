#include "mcp/command_batch.h"

#include "mcp/routers.h"
#include "mcp/schema_check.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace whiteout::flakes::mcp {

namespace wem = ::whiteout::models::wem;

namespace {

json::Value Str(std::string_view s) {
    return json::Value::string(std::string(s));
}

json::Value WithoutOp(const json::Value& args) {
    json::Value out = json::Value::object();
    for (usize i = 0; i < args.size(); ++i)
        if (args.memberAt(i).key != "op")
            out.set(args.memberAt(i).key, args.memberAt(i).value);
    return out;
}

/// `"$id.path"` replaced by an earlier op's result at that path, everywhere in
/// @p value. False, with @p error, for a reference to nothing.
bool Resolve(json::Value& value, const std::vector<std::pair<std::string, json::Value>>& results, std::string& error) {
    if (value.isString()) {
        const std::string text = value.asString();
        if (text.size() < 2 || text[0] != '$')
            return true;
        const usize dot = text.find('.');
        const std::string id = text.substr(1, dot == std::string::npos ? std::string::npos : dot - 1);
        const auto found = std::find_if(results.begin(), results.end(), [&](const auto& r) { return r.first == id; });
        if (found == results.end()) {
            error = "'" + text + "' names no earlier op with id '" + id + "'";
            return false;
        }
        const json::Value* at = &found->second;
        usize start = dot == std::string::npos ? text.size() : dot + 1;
        while (start < text.size()) {
            usize end = text.find('.', start);
            if (end == std::string::npos)
                end = text.size();
            const std::string part = text.substr(start, end - start);
            const bool index = !part.empty() && std::all_of(part.begin(), part.end(), [](char c) {
                return std::isdigit(static_cast<unsigned char>(c)) != 0;
            });
            const json::Value* next = nullptr;
            if (index && at->isArray()) {
                const usize i = static_cast<usize>(std::strtoul(part.c_str(), nullptr, 10));
                next = i < at->size() ? &at->at(i) : nullptr;
            } else {
                next = at->find(part);
            }
            if (!next || next->isNull()) {
                error = "'" + text + "': op '" + id + "' has nothing at '" + part + "'";
                return false;
            }
            at = next;
            start = end + 1;
        }
        value = *at;
        return true;
    }
    if (value.isArray() || value.isObject()) {
        json::Value out = value.isArray() ? json::Value::array() : json::Value::object();
        for (usize i = 0; i < value.size(); ++i) {
            json::Value item = value.isArray() ? value.at(i) : value.memberAt(i).value;
            if (!Resolve(item, results, error))
                return false;
            if (value.isArray())
                out.push(std::move(item));
            else
                out.set(value.memberAt(i).key, std::move(item));
        }
        value = std::move(out);
    }
    return true;
}

} // namespace

commands::CommandResult Invoke(edit::EditSession& session, const commands::CommandSpec& spec, const json::Value& args,
                               bool curated) {
    if (std::optional<SchemaError> error = ValidateAgainst(spec.schema, args))
        return commands::CommandResult::Fail(spec.name + ": " + error->path + " " + error->message + ".");
    // Inline, a solve stalls the editor for its whole run.
    if (!curated && commands::RunsAsJob(spec, args))
        return commands::CommandResult::Fail(spec.name + " " + args.stringOf("mode") +
                                             (args.stringOf("mode").empty() ? "" : " ") + "runs as a job; call the " +
                                             spec.name + " tool.");
    commands::CommandContext context{session};
    return spec.run(context, args);
}

json::Value MergeUnder(const json::Value& preset, const json::Value& args) {
    if (!preset.isObject() || !args.isObject())
        return args;
    json::Value out = args;
    for (usize i = 0; i < preset.size(); ++i) {
        const json::Member& member = preset.memberAt(i);
        const json::Value* given = args.find(member.key);
        if (!given)
            out.set(member.key, member.value);
        else if (given->isObject() && member.value.isObject())
            out.set(member.key, MergeUnder(member.value, *given));
    }
    return out;
}

const commands::CommandSpec* CommandOf(std::string_view tool, const json::Value& args, json::Value& commandArgs,
                                       std::string& label, std::string& error) {
    if (const Router* router = FindRouter(tool)) {
        const std::string& op = args.stringOf("op");
        for (const RouterOp& r : router->ops)
            if (r.op == op) {
                commandArgs = WithoutOp(args);
                if (!r.preset.empty())
                    if (json::ParseResult preset = json::Parse(r.preset); preset.ok())
                        commandArgs = MergeUnder(*preset.value, commandArgs);
                label = "MCP: " + std::string(tool) + " " + op;
                return commands::Registry().Get(r.command);
            }
        std::string ops;
        for (const RouterOp& r : router->ops)
            ops += (ops.empty() ? "" : ", ") + std::string(r.op);
        error = std::string(tool) + ": op '" + op + "' is not one of: " + ops + ".";
        return nullptr;
    }
    if (const DirectTool* direct = FindDirectTool(tool)) {
        commandArgs = args;
        label = "MCP: " + std::string(tool);
        return commands::Registry().Get(direct->command);
    }
    std::string tools;
    for (const Router& router : Routers())
        tools += std::string(router.tool) + ", ";
    for (const DirectTool& direct : DirectTools())
        tools += std::string(direct.tool) + ", ";
    error = "'" + std::string(tool) + "' is not an editing tool edit_batch can run; use " + tools +
            "or a registry command by \"command\".";
    return nullptr;
}

commands::CommandResult RunGrouped(edit::EditSession& session, const commands::CommandSpec& spec,
                                   const json::Value& args, const std::string& label, usize* steps, bool curated) {
    const bool writes = !spec.hints.readOnly;
    if (writes)
        session.BeginGroup(label);
    commands::CommandResult ran = Invoke(session, spec, args, curated);
    const usize kept = writes ? session.GroupSize() : 0;
    if (writes) {
        if (ran.ok)
            session.EndGroup();
        else
            session.AbortGroup();
    }
    if (steps)
        *steps = ran.ok ? kept : 0;
    return ran;
}

json::Value DocumentCounts(const edit::EditSession& session) {
    const wem::Document& document = session.Document();
    json::Value out = json::Value::object();
    u64 vertices = 0;
    u64 faces = 0;
    u32 nodes = 0;
    u32 meshes = 0;
    u32 materials = 0;
    if (session.ModelIndex() < document.models.size()) {
        const wem::Model& model = document.models[session.ModelIndex()];
        nodes = model.nodes.size();
        meshes = static_cast<u32>(model.meshes.size());
        materials = static_cast<u32>(model.materialSlots.size());
        for (const wem::Mesh& mesh : model.meshes) {
            vertices += mesh.vertexCount();
            faces += mesh.faceCount();
        }
    }
    out.set("nodes", json::Value::number(nodes));
    out.set("meshes", json::Value::number(meshes));
    out.set("materials", json::Value::number(materials));
    out.set("textures", json::Value::number(static_cast<f64>(document.textures.size())));
    out.set("clips", json::Value::number(static_cast<f64>(document.clips.size())));
    out.set("vertices", json::Value::number(static_cast<f64>(vertices)));
    out.set("faces", json::Value::number(static_cast<f64>(faces)));
    return out;
}

BatchOutcome RunBatch(edit::EditSession& session, const json::Value& ops, bool atomic, bool dryRun,
                      const std::string& label) {
    BatchOutcome outcome;
    outcome.before = DocumentCounts(session);
    session.BeginGroup(label);
    std::vector<std::pair<std::string, json::Value>> results;
    for (usize i = 0; i < ops.size(); ++i) {
        const json::Value& op = ops.at(i);
        json::Value args = op.find("args") ? *op.find("args") : json::Value::object();
        std::string why;
        const commands::CommandSpec* spec = nullptr;
        json::Value commandArgs;
        if (Resolve(args, results, why)) {
            if (const std::string& command = op.stringOf("command"); !command.empty()) {
                spec = commands::Registry().Get(command);
                commandArgs = args;
                if (!spec)
                    why = "no command is called '" + command + "'";
            } else {
                std::string ignored;
                spec = CommandOf(op.stringOf("tool"), args, commandArgs, ignored, why);
            }
        }
        commands::CommandResult ran = spec ? Invoke(session, *spec, commandArgs) : commands::CommandResult::Fail(why);
        json::Value row = json::Value::object();
        row.set("op", json::Value::number(static_cast<f64>(i)));
        if (!op.stringOf("id").empty())
            row.set("id", Str(op.stringOf("id")));
        row.set("ok", json::Value::boolean(ran.ok));
        if (ran.ok) {
            ++outcome.ran;
            row.set("text", Str(ran.text));
            row.set("result", ran.data);
            if (!op.stringOf("id").empty())
                results.emplace_back(op.stringOf("id"), ran.data);
        } else {
            ++outcome.failed;
            row.set("error", Str(ran.error));
        }
        outcome.ops.push(std::move(row));
        if (!ran.ok && atomic) {
            session.AbortGroup();
            outcome.error = "op " + std::to_string(i) + " failed: " + ran.error;
            outcome.after = DocumentCounts(session);
            return outcome;
        }
    }
    outcome.after = DocumentCounts(session);
    if (dryRun) {
        session.AbortGroup();
    } else {
        session.EndGroup();
        outcome.applied = true;
    }
    return outcome;
}

} // namespace whiteout::flakes::mcp

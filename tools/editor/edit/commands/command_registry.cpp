#include "edit/commands/command_registry.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace whiteout::flakes::edit::commands {

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::vector<std::string> Words(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
        }
    }
    if (!word.empty())
        words.push_back(std::move(word));
    return words;
}

CommandObserver g_observer = nullptr;

/// Where in @p value a number is that a float does not hold (`1e999` is JSON),
/// or empty: one such amount takes a whole mesh with it.
std::string NotFinite(const json::Value& value, const std::string& where) {
    if (value.isNumber())
        return std::abs(value.asNumber()) <= static_cast<f64>(std::numeric_limits<f32>::max())
                   ? std::string()
                   : where;
    if (!value.isArray() && !value.isObject())
        return {};
    for (usize i = 0; i < value.size(); ++i) {
        const std::string found =
            value.isArray() ? NotFinite(value.at(i), where + "[" + std::to_string(i) + "]")
                            : NotFinite(value.memberAt(i).value,
                                        where.empty() ? value.memberAt(i).key
                                                      : where + "." + value.memberAt(i).key);
        if (!found.empty())
            return found;
    }
    return {};
}

} // namespace

void SetCommandObserver(CommandObserver observer) {
    g_observer = observer;
}

namespace {
TextureLookupFn g_textureLookup;
FaceBonesFn g_faceBones;
}

void SetTextureLookup(TextureLookupFn lookup) {
    g_textureLookup = std::move(lookup);
}

const TextureLookupFn& TextureLookupHook() {
    return g_textureLookup;
}

void SetFaceBones(FaceBonesFn bones) {
    g_faceBones = std::move(bones);
}

const FaceBonesFn& FaceBonesHook() {
    return g_faceBones;
}

CommandResult CommandRunner::operator()(CommandContext& context, const json::Value& args) const {
    const std::string bad = NotFinite(args, {});
    CommandResult result = bad.empty() ? function(context, args)
                                       : CommandResult::Fail(bad + " must be a finite number");
    if (g_observer)
        g_observer(name, args, result);
    return result;
}

void CommandRegistry::Add(std::string name, std::string summary, std::string_view schema, CommandHints hints,
                          CommandRun run) {
    json::ParseResult parsed = json::Parse(schema);
    if (!parsed.ok()) {
        errors_.push_back(name + ": schema is not JSON: " + parsed.error);
        return;
    }
    CommandSpec spec;
    spec.name = std::move(name);
    spec.summary = std::move(summary);
    spec.schema = std::move(*parsed.value);
    spec.hints = hints;
    spec.run = {run, spec.name};
    spec.area = area_;
    commands_.push_back(std::move(spec));
}

bool RunsAsJob(const CommandSpec& spec, const json::Value& args) {
    if (!spec.hints.job)
        return false;
    if (spec.hints.jobModes.empty())
        return true;
    // An absent mode is the schema's default.
    std::string mode = args.stringOf("mode");
    if (mode.empty())
        if (const json::Value* properties = spec.schema.find("properties"))
            if (const json::Value* property = properties->find("mode"))
                mode = property->stringOf("default");
    return std::find(spec.hints.jobModes.begin(), spec.hints.jobModes.end(), mode) != spec.hints.jobModes.end();
}

const CommandSpec* CommandRegistry::Get(std::string_view name) const {
    for (const CommandSpec& spec : commands_)
        if (spec.name == name)
            return &spec;
    return nullptr;
}

std::vector<const CommandSpec*> CommandRegistry::Find(std::string_view query, usize limit) const {
    const std::vector<std::string> words = Words(query);
    std::vector<std::pair<i32, const CommandSpec*>> scored;
    for (const CommandSpec& spec : commands_) {
        const std::string name = Lower(spec.name);
        const std::string summary = Lower(spec.summary);
        i32 score = 0;
        for (const std::string& w : words) {
            if (name.find(w) != std::string::npos)
                score += 3;
            if (summary.find(w) != std::string::npos)
                score += 1;
        }
        if (words.empty() || score > 0)
            scored.emplace_back(score, &spec);
    }
    // Stable: equal scores keep the registry's order.
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<const CommandSpec*> out;
    for (usize i = 0; i < scored.size() && i < limit; ++i)
        out.push_back(scored[i].second);
    return out;
}

const CommandRegistry& Registry() {
    static const CommandRegistry registry = [] {
        // New domains go last: clients cache the list's order.
        CommandRegistry r;
        r.SetArea("selection");
        RegisterSelectionCommands(r);
        r.SetArea("node");
        RegisterNodeCommands(r);
        r.SetArea("material");
        RegisterMaterialCommands(r);
        r.SetArea("anim");
        RegisterAnimCommands(r);
        r.SetArea("mesh");
        RegisterMeshCommands(r);
        r.SetArea("check");
        RegisterCheckCommands(r);
        r.SetArea("uv");
        RegisterUvCommands(r);
        r.SetArea("rig");
        RegisterRigCommands(r);
        r.SetArea("skin");
        RegisterSkinCommands(r);
        r.SetArea("pose");
        RegisterPoseCommands(r);
        r.SetArea("effect");
        RegisterEffectCommands(r);
        r.SetArea("record");
        RegisterRecordCommands(r);
        RegisterSceneCommands(r);
        r.SetArea("physics");
        RegisterPhysicsCommands(r);
        r.SetArea("stage");
        RegisterStageCommands(r);
        r.SetArea("profile");
        RegisterProfileCommands(r);
        r.SetArea("repose");
        RegisterReposeCommands(r);
        r.SetArea("scene");
        RegisterSceneEditCommands(r);
        r.SetArea("normals");
        RegisterNormalsCommands(r);
        r.SetArea("tvanim");
        RegisterTvAnimCommands(r);
        r.SetArea("soft");
        RegisterSoftCommands(r);
        r.SetArea("group");
        RegisterGroupCommands(r);
        r.SetArea("anim");
        RegisterCurveCommands(r);
        return r;
    }();
    return registry;
}

json::Value HandleList(const EditSession& session, HandleKind kind, const std::vector<u32>& indices) {
    const HandleTable& handles = session.Handles();
    json::Value list = json::Value::array();
    for (const u32 i : indices)
        list.push(json::Value::string(handles.HandleOf(kind, i)));
    return list;
}

} // namespace whiteout::flakes::edit::commands

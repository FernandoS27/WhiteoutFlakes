// The Effects workspace as commands (EDIT_MODE_EFFECTS_PLAN.md §1.1 item 15):
// each over the function its gizmo or panel calls, so an agent and the user
// make the same edit. The stage, its clock and its lenses need the renderer,
// and stay out of here.

#include "edit/commands/command_args.h"
#include "edit/commands/reflect_json.h"
#include "edit/scene_edits.h"

#include "edit/anim_channels.h"
#include "edit/effect_edits.h"
#include "edit/effect_field_edit.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_life.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_stage_doc.h"
#include "edit/material_edits.h"
#include "edit/sc2_effect_fields.h"

#include <array>
#include <tuple>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::edit::commands {

namespace {

const char* KindName(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Wc3ParticleEmitter2:
        return "particle_emitter_2";
    case wem::NodeKind::Wc3RibbonEmitter:
        return "ribbon_emitter";
    case wem::NodeKind::Wc3CornEmitter:
        return "popcorn_emitter";
    case wem::NodeKind::Wc3ParticleEmitter1:
        return "particle_emitter";
    case wem::NodeKind::Sc2ParticleEmitter:
        return "sc2_particle_emitter";
    case wem::NodeKind::Sc2RibbonEmitter:
        return "sc2_ribbon_emitter";
    case wem::NodeKind::ForceField:
        return "force_field";
    case wem::NodeKind::VertexWarp:
        return "vertex_warp";
    default:
        return "?";
    }
}

/// One effect: its kind and parent, the animations it emits in, and its
/// tracks with keys — the keyed chip's count, which a whole-track edit scales.
json::Value EffectSummary(const EditSession& session, u32 node) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = *session.Nodes();
    const wem::Node& self = tree.nodes[node];
    json::Value out = json::Value::object();
    out.set("handle", Str(session.Handles().HandleOf(HandleKind::Node, node)));
    out.set("kind", Str(KindName(self.kind)));
    out.set("parent", self.parent == wem::kInvalidNode
                          ? json::Value{}
                          : Str(session.Handles().HandleOf(HandleKind::Node, self.parent)));
    json::Value emits = json::Value::array();
    const std::vector<u8> in = EmitsIn(document, model, node);
    for (u32 c = 0; c < in.size(); ++c)
        if (in[c])
            emits.push(Str(document.clips[c].name));
    out.set("emits_in", std::move(emits));
    json::Value keyed = json::Value::array();
    for (const TrackRow& row : NodeTracks(document, model, node)) {
        if (row.channel == kNoChannel)
            continue;
        const ChannelKeying keying = ClipsKeying(document, model, row.channel);
        if (!keying.Keyed())
            continue;
        json::Value track = json::Value::object();
        track.set("track", Str(row.nameKey));
        // A wave's field, and a spline point's number: what tells two Amplitudes apart.
        if (row.ofKey && *row.ofKey)
            track.set("of", Str(row.ofKey));
        if (!row.label.empty())
            track.set("point", Str(row.label));
        track.set("animations", Num(static_cast<f64>(keying.animations.size())));
        track.set("loops", Num(static_cast<f64>(keying.loops.size())));
        track.set("keys", Num(static_cast<f64>(keying.Keys())));
        keyed.push(std::move(track));
    }
    out.set("keyed", std::move(keyed));
    return out;
}

CommandResult EffectQuery(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> only = args.OptionalHandle(HandleKind::Node, "node");
    if (!args.Ok())
        return args.Failed();
    if (!session.Nodes())
        return CommandResult::Fail("The document holds no model.");
    const std::vector<u32> effects = EffectNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
    json::Value list = json::Value::array();
    usize listed = 0;
    for (const u32 n : effects)
        if (!only || *only == n) {
            list.push(EffectSummary(session, n));
            ++listed;
        }
    if (only && listed == 0)
        return CommandResult::Fail("That node is not an effect " + std::string(wem::ToString(session.DrawnProfile())) +
                                   " draws (an emitter, a ribbon, a force field or a vertex warp).");
    CommandResult result;
    result.data.set("effects", std::move(list));
    result.text = std::to_string(listed) + " effect(s).";
    return result;
}

/// The node's field named by `field`, or why there is none.
const EffectField* FieldOf(const EditSession& session, u32 node, const std::string& name, std::string& error) {
    const wem::NodeKind kind = session.Nodes()->nodes[node].kind;
    if (const EffectField* field = FindEffectField(kind, name))
        return field;
    std::string names;
    for (const EffectField& field : EffectFields())
        if (field.kind == kind)
            names += (names.empty() ? "" : ", ") + std::string(field.name);
    error = names.empty() ? "That node has no field these commands edit (a particle emitter 2's do)."
                          : "'" + name + "' is not one of its fields: " + names + ".";
    return nullptr;
}

/// How many of the agent's units one stored unit is: a `PREM`'s angles and a
/// `PAR_`'s spreads are radians, shown in degrees as every angle is (a
/// `PRE2`'s, and StarCraft II's yaw and pitch, are degrees already).
f32 Shown(const EffectField& field) {
    const std::string_view name = field.name;
    const bool spread = field.kind == wem::NodeKind::Sc2ParticleEmitter &&
                        (name == "spread_horizontal" || name == "spread_vertical");
    const bool radians = (field.kind == wem::NodeKind::Wc3ParticleEmitter1 &&
                          InDegrees(wem::Wc3ParticleEmitter1Payload{}, field.name)) ||
                         spread;
    return radians ? static_cast<f32>(kDegreesPerRadian) : 1.0f;
}

std::string Number(f32 value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
    return text;
}

std::string KeyedCount(const EffectFieldEdit& edit) {
    return std::to_string(edit.Keying().Keys()) + " keys in " + std::to_string(edit.Keying().animations.size()) +
           " animation(s)";
}

/// One of the three below: the node, its field, and the number `key` gives.
struct FieldArgs {
    u32 node = 0;
    const EffectField* field = nullptr;
    f32 number = 0.0f;
};

std::optional<FieldArgs> ReadFieldArgs(EditSession& session, const json::Value& json, const char* key,
                                       CommandResult& failed) {
    Args args(json, session);
    FieldArgs out;
    out.node = args.Handle(HandleKind::Node, "node");
    const std::string name = args.String("field");
    out.number = args.Number(key, 0.0f);
    if (!args.Ok()) {
        failed = args.Failed();
        return std::nullopt;
    }
    if (!args.Has(key) || !std::isfinite(out.number)) {
        failed = CommandResult::Fail(std::string(key) + " must be a finite number.");
        return std::nullopt;
    }
    std::string error;
    out.field = FieldOf(session, out.node, name, error);
    if (!out.field) {
        failed = CommandResult::Fail(error);
        return std::nullopt;
    }
    // A PARC is another emission point of its source's system: it reads its
    // own rate and squirt, and nothing these commands edit.
    if (const auto* copy = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[out.node].payload);
        copy && copy->isCopy()) {
        failed = CommandResult::Fail("That node is a copy of another particle system, which reads only its own "
                                     "emission rate and squirt; edit its source's " + name + ".");
        return std::nullopt;
    }
    // A factor has no unit.
    if (std::string_view(key) != "factor")
        out.number /= Shown(*out.field);
    return out;
}

CommandResult EffectSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    CommandResult failed;
    const std::optional<FieldArgs> in = ReadFieldArgs(session, json, "value", failed);
    if (!in)
        return failed;
    const EffectField& field = *in->field;
    if (in->number < field.min || in->number > field.max)
        return CommandResult::Fail(std::string(field.name) + " takes " + Number(field.min * Shown(field)) +
                                   (field.max < 1e29f ? " to " + Number(field.max * Shown(field)) : " or more") + ".");
    wem::Node& node = session.Nodes()->nodes[in->node];
    EffectFieldEdit edit(session, in->node, field, *field.ref(node));
    // A rest value under keys is a number the picture never shows (§5.2).
    if (edit.Keyed())
        return CommandResult::Fail(std::string(field.name) + " is keyed (" + KeyedCount(edit) +
                                   "); effect_scale_track or effect_offset_track edits it as a whole track.");
    edit.Set(in->number);
    edit.Commit();
    CommandResult result;
    result.data = EffectSummary(session, in->node);
    result.data.set("value", Num(*field.ref(node) * Shown(field)));
    result.text = "Set " + std::string(field.name) + " of '" + session.Handles().HandleOf(HandleKind::Node, in->node) +
                  "' to " + Number(*field.ref(node) * Shown(field)) + ".";
    return result;
}

CommandResult EffectTrack(CommandContext& context, const json::Value& json, bool scale) {
    EditSession& session = context.session;
    CommandResult failed;
    const std::optional<FieldArgs> in = ReadFieldArgs(session, json, scale ? "factor" : "offset", failed);
    if (!in)
        return failed;
    const EffectField& field = *in->field;
    wem::Node& node = session.Nodes()->nodes[in->node];
    EffectFieldEdit edit(session, in->node, field, *field.ref(node));
    if (!edit.Keyed())
        return CommandResult::Fail(std::string(field.name) + " has no keys; effect_set writes it.");
    if (scale)
        edit.Scale(in->number);
    else
        edit.Offset(in->number);
    edit.Commit();
    CommandResult result;
    result.data = EffectSummary(session, in->node);
    result.data.set("keys", Num(static_cast<f64>(edit.Keying().Keys())));
    result.data.set("animations", Num(static_cast<f64>(edit.Keying().animations.size())));
    result.text = std::string(scale ? "Scaled " : "Offset ") + field.name + "'s track by " +
                  (scale ? "x" : "") + Number(scale ? in->number : in->number * Shown(field)) + ": " +
                  KeyedCount(edit) + ", and its rest value.";
    return result;
}

CommandResult EffectPlace(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const f32 scale = args.Number("scale", 1.0f);
    const std::optional<Quaternion> rotate = args.Rotation("rotate");
    if (!args.Ok())
        return args.Failed();
    if (!IsEffectKind(session.Nodes()->nodes[node].kind))
        return CommandResult::Fail("That node is not an effect.");
    if (!std::isfinite(scale) || scale <= 0.0f)
        return CommandResult::Fail("scale must be a finite number above 0.");
    // As the Scale ring and Aim write it: through Turn Frame, one entry (§5.5).
    // The turn is a world one, brought into the node's basis as Aim's drag is.
    Quaternion turn{0, 0, 0, 1};
    if (rotate)
        turn = AimTurn(session.Document(), session.ModelIndex(), node, PoseTime{},
                       Matrix44f::rotation(*rotate).transpose());
    ScenePlaceEdit edit = BeginPlacementCapture(session.Document(), session.ModelIndex(), {node});
    PlaceEffectFrom(session.Document(), edit, node, turn, scale);
    EndPlacementCapture(edit, session.Document());
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.text = "Placed '" + session.Handles().HandleOf(HandleKind::Node, node) + "': scaled by " + Number(scale) +
                  (rotate ? ", turned." : ".") +
                  (wem::IsStarCraft(session.Document().defaultProfile)
                       ? " Where no clip keys its scale or rotation, the rest took it."
                       : " A Warcraft III node has no rest scale or turn, so it is written as keys.");
    return result;
}

/// A `PARC` of a `PAR_` on another bone (EDIT_MODE_SC2_PROFILE_PLAN.md S5.5),
/// as the form's Add emission point makes it.
CommandResult EffectAddEmissionPoint(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const u32 bone = args.Handle(HandleKind::Node, "bone");
    if (!args.Ok())
        return args.Failed();
    if (session.DrawnProfile() != wem::ProfileId::Sc2)
        return CommandResult::Fail("Emission points are StarCraft II's: no Heroes file is known to read one.");
    NodeAddEdit add = AddEmissionPoint(*session.Nodes(), node, bone);
    if (add.empty())
        return CommandResult::Fail("That node is no particle system of its own, or the bone is not a node.");
    const u32 made = add.node;
    session.Commit(std::move(add));
    CommandResult result;
    result.data = EffectSummary(session, made);
    result.text = "Added emission point '" + session.Handles().HandleOf(HandleKind::Node, made) + "' of '" +
                  session.Handles().HandleOf(HandleKind::Node, node) + "'.";
    return result;
}

/// A spline ribbon's curve in one edit (EDIT_MODE_SC2_EFFECTS_PLAN.md X8c):
/// its four control points' records, its two factors, and its end bone.
CommandResult EffectSplineRibbon(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::optional<u32> end = args.OptionalHandle(HandleKind::Node, "end_bone");
    const std::optional<Vector3f> start = args.Vec3("start");
    const std::optional<Vector3f> startTangent = args.Vec3("start_tangent");
    const std::optional<Vector3f> endTangent = args.Vec3("end_tangent");
    const std::optional<Vector3f> endPoint = args.Vec3("end");
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    NodeProps props = CaptureNodeProps(tree, node);
    auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&props.payload);
    if (!ribbon || ribbon->splinePoints.empty())
        return CommandResult::Fail("That node is no StarCraft II spline ribbon: a trail has no curve to set.");
    if (end && *end == node)
        return CommandResult::Fail("The curve's end rides another node, never the ribbon's own.");
    wem::Sc2RibbonSplinePoint& point = ribbon->splinePoints.front();
    if (start)
        point.emissionOffset = *start;
    if (startTangent)
        point.emissionVector = *startTangent;
    if (endTangent)
        point.endTangent = *endTangent;
    if (endPoint)
        point.endOffset = *endPoint;
    if (args.Has("start_factor"))
        point.velocityBaseFactor.initValue = args.Number("start_factor", point.velocityBaseFactor.initValue);
    if (args.Has("end_factor"))
        point.velocityEndFactor.initValue = args.Number("end_factor", point.velocityEndFactor.initValue);
    if (end)
        point.node = *end;
    if (NodePropsEdit edit = SetNodeProps(tree, node, std::move(props)); !edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.text = "Set the curve of '" + session.Handles().HandleOf(HandleKind::Node, node) + "'.";
    return result;
}

/// A `PAR_`'s shape in one entry (EDIT_MODE_SC2_EFFECTS_PLAN.md X2): its
/// kind, extents, radii, shell and inner values, a spline's bounds.
CommandResult EffectShape(CommandContext& context, const json::Value& json) {
    using K = wem::Sc2EmitterShape;
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::optional<K> kind =
        args.Has("shape") ? std::optional<K>(args.Enum<K>("shape",
                                                          {{"point", K::Point},
                                                           {"plane", K::Plane},
                                                           {"sphere", K::Sphere},
                                                           {"box", K::Box},
                                                           {"cylinder", K::Cylinder},
                                                           {"disc", K::Disc},
                                                           {"spline", K::Spline},
                                                           {"mesh", K::Mesh}},
                                                          K::Point))
                          : std::nullopt;
    if (!args.Ok())
        return args.Failed();
    if (!std::holds_alternative<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload))
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    // The numbers by their fields; a keyed one is refused as effect_set refuses it.
    static constexpr std::pair<const char*, const char*> kNumbers[] = {
        {"width", "shape_outer_x"},       {"length", "shape_outer_y"},       {"height", "shape_outer_z"},
        {"inner_width", "shape_inner_x"}, {"inner_length", "shape_inner_y"}, {"inner_height", "shape_inner_z"},
        {"radius", "outer_radius"},       {"inner_radius", "inner_radius"},  {"lower_bound", "lower_bound"},
        {"upper_bound", "upper_bound"}};
    std::vector<std::pair<const EffectField*, f32>> numbers;
    for (const auto& [key, name] : kNumbers) {
        if (!args.Has(key))
            continue;
        const EffectField* field = FindEffectField(wem::NodeKind::Sc2ParticleEmitter, name);
        const f32 value = args.Number(key, 0.0f);
        if (!field || !std::isfinite(value) || value < field->min)
            return CommandResult::Fail(std::string(key) + " takes a number of " + Number(field ? field->min : 0.0f) +
                                       " or more.");
        EffectFieldEdit probe(session, node, *field, *field->ref(session.Nodes()->nodes[node]));
        if (probe.Keyed())
            return CommandResult::Fail(std::string(key) + " is keyed (" + KeyedCount(probe) +
                                       "); effect_scale_track scales " + name + "'s component alone.");
        numbers.emplace_back(field, value);
    }
    const bool group = !session.GroupOpen();
    if (group)
        session.BeginGroup("effect_shape");
    wem::NodeTree& tree = *session.Nodes();
    NodeProps props = CaptureNodeProps(tree, node);
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(props.payload);
    // A new kind keeps every extent: one it does not read comes back with it.
    if (kind)
        p.emitterShape = *kind;
    if (args.Has("shell"))
        p.flags = args.Bool("shell", false) ? p.flags | kSc2ShapeCutout : p.flags & ~kSc2ShapeCutout;
    if (NodePropsEdit edit = SetNodeProps(tree, node, std::move(props)); !edit.empty())
        session.Commit(std::move(edit));
    for (const auto& [field, value] : numbers) {
        EffectFieldEdit edit(session, node, *field, *field->ref(tree.nodes[node]));
        edit.Set(value);
        edit.Commit();
    }
    if (group)
        session.EndGroup();
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.text = "Set the shape of '" + session.Handles().HandleOf(HandleKind::Node, node) + "'.";
    return result;
}

/// A mesh emitter's sources (X3, D§3.5): the sections it emits from, set,
/// added to or taken from, as Pick sections does; one entry.
CommandResult EffectMeshSources(CommandContext& context, const json::Value& json) {
    enum class Op { Set, Add, Remove };
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const Op op = args.Enum<Op>("op", {{"set", Op::Set}, {"add", Op::Add}, {"remove", Op::Remove}}, Op::Set);
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!std::holds_alternative<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload))
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    std::vector<u32> named;
    if (const json::Value* list = args.Raw("sections"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i) {
            const json::Value& item = list->at(i);
            const json::Value* mesh = item.find("mesh");
            const json::Value* section = item.find("section");
            if (!mesh || !section || !mesh->isNumber() || !section->isNumber())
                return CommandResult::Fail("Each section is {\"mesh\": index, \"section\": index}.");
            const u32 m = static_cast<u32>(mesh->asNumber()), s = static_cast<u32>(section->asNumber());
            if (m >= model.meshes.size() || s >= model.meshes[m].sections.size())
                return CommandResult::Fail("Mesh " + std::to_string(m) + " has no section " + std::to_string(s) + ".");
            named.push_back(wem::Sc2ShapeSection(m, s));
        }
    NodeProps props = CaptureNodeProps(tree, node);
    std::vector<u32>& entries = std::get<wem::Sc2ParticleEmitterPayload>(props.payload).shapeSections;
    if (op == Op::Set)
        entries = named;
    for (const u32 entry : named) {
        const auto at = std::find(entries.begin(), entries.end(), entry);
        if (op == Op::Add && at == entries.end())
            entries.push_back(entry);
        if (op == Op::Remove && at != entries.end())
            entries.erase(at);
    }
    const usize count = entries.size();
    if (NodePropsEdit edit = SetNodeProps(tree, node, std::move(props)); !edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.text = "'" + session.Handles().HandleOf(HandleKind::Node, node) + "' emits from " + std::to_string(count) +
                  " section" + (count == 1 ? "." : "s.");
    return result;
}

/// Models (X5, D§7.1): a system's model particles -- the list (set, added to,
/// taken from), Use Model, Swap Y & Z, the random spin axis -- in one entry,
/// under the game's rule that Use Model needs a model.
CommandResult EffectModels(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!par)
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    if (par->isCopy())
        return CommandResult::Fail("An emission point draws its source's models: edit the source.");
    const auto strings = [&](const char* key, std::vector<std::string>& out) {
        if (const json::Value* list = args.Raw(key); list && list->isArray())
            for (usize i = 0; i < list->size(); ++i)
                if (list->at(i).isString())
                    out.push_back(list->at(i).asString());
    };
    edit::Sc2ModelsRequest request;
    std::vector<std::string> paths;
    for (const wem::AssetKey& key : par->models)
        paths.push_back(key.path);
    if (args.Has("models")) {
        paths.clear();
        strings("models", paths);
    }
    std::vector<std::string> added, removed;
    strings("add", added);
    strings("remove", removed);
    for (const std::string& path : added)
        if (std::find(paths.begin(), paths.end(), path) == paths.end())
            paths.push_back(path);
    for (const std::string& path : removed)
        paths.erase(std::remove(paths.begin(), paths.end(), path), paths.end());
    request.paths = paths;
    if (args.Has("use_model"))
        request.useModel = args.Bool("use_model", false);
    if (args.Has("swap_yz"))
        request.swapYZ = args.Bool("swap_yz", false);
    if (args.Has("random_axis"))
        request.randomAxis = args.Bool("random_axis", false);
    NodeProps props = CaptureNodeProps(tree, node);
    const edit::Sc2ModelsNote note =
        edit::ApplySc2Models(std::get<wem::Sc2ParticleEmitterPayload>(props.payload), request);
    if (NodePropsEdit e = SetNodeProps(tree, node, std::move(props)); !e.empty())
        session.Commit(std::move(e));
    const auto& now = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload);
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.text = "'" + session.Handles().HandleOf(HandleKind::Node, node) + "' draws " +
                  std::to_string(now.models.size()) + " model" + (now.models.size() == 1 ? "" : "s") + ", Use Model " +
                  ((now.flags & edit::kSc2ModelParticles) ? "on." : "off.");
    if (note == edit::Sc2ModelsNote::TurnedOff)
        result.text += " Use Model went off with the last model: the game divides by zero without one.";
    if (note == edit::Sc2ModelsNote::Refused)
        result.text += " Use Model stays off: the game divides by zero without a model.";
    return result;
}

/// Life (X6, D§8): one lane of a StarCraft II particle's life -- its three
/// keys, Mid and the mid time (the lanes named in `with` taking it too), the
/// hold and the smoothing -- in one entry, as the Life lanes write them.
CommandResult EffectLife(CommandContext& context, const json::Value& json) {
    using S = wem::Sc2Smoothing;
    static constexpr std::pair<std::string_view, u32> kLanes[] = {
        {"size", 0}, {"colour", 1}, {"alpha", 2}, {"rotation", 3}};
    static constexpr std::pair<std::string_view, S> kModes[] = {{"linear", S::Linear},
                                                                {"smooth", S::LinearSmooth},
                                                                {"bezier", S::Bezier},
                                                                {"linear_hold", S::LinearWithHold},
                                                                {"bezier_hold", S::BezierWithHold}};
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const u32 lane = args.Enum<u32>("lane", std::span(kLanes), 0);
    const std::optional<S> mode =
        args.Has("smoothing") ? std::optional<S>(args.Enum<S>("smoothing", std::span(kModes), S::Linear)) : std::nullopt;
    std::vector<u32> with;
    if (const json::Value* list = args.Raw("with"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i) {
            const auto at = std::find_if(std::begin(kLanes), std::end(kLanes), [&](const auto& l) {
                return list->at(i).isString() && l.first == list->at(i).asString();
            });
            if (at == std::end(kLanes))
                return CommandResult::Fail("with names lanes: size, colour, alpha, rotation.");
            with.push_back(at->second);
        }
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!par)
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    if (par->isCopy())
        return CommandResult::Fail("An emission point lives its source's life: edit the source.");
    const std::string name(kLanes[lane].first);
    if (mode && lane == 2)
        return CommandResult::Fail("Alpha runs the colour's smoothing: set it on colour.");
    const json::Value* keys = args.Raw("keys");
    if (keys && Sc2LifeKeysKeyed(session.Document(), session.ModelIndex(), node, lane))
        return CommandResult::Fail(name + "'s keys are keyed: their rest values never show; edit the track.");
    // The keys: three numbers (size in the record's units, alpha 0 to 1,
    // rotation in degrees), or for colour three [r, g, b] of 0 to 1.
    std::array<Vector3f, 3> colours{};
    std::array<f32, 3> values{};
    if (keys) {
        if (!keys->isArray() || keys->size() != 3)
            return CommandResult::Fail("keys is three values: birth, middle, death.");
        for (usize k = 0; k < 3; ++k) {
            const json::Value& key = keys->at(k);
            if (lane == 1) {
                if (!key.isArray() || key.size() != 3)
                    return CommandResult::Fail("A colour key is [r, g, b], each 0 to 1.");
                for (usize c = 0; c < 3; ++c) {
                    const f64 v = key.at(c).isNumber() ? key.at(c).asNumber() : -1.0;
                    if (!(v >= 0.0 && v <= 1.0))
                        return CommandResult::Fail("A colour key is [r, g, b], each 0 to 1.");
                    (&colours[k].x)[c] = static_cast<f32>(v);
                }
                continue;
            }
            const f64 v = key.isNumber() ? key.asNumber() : std::nan("");
            if (!std::isfinite(v) || (lane == 0 && v < 0.0) || (lane == 2 && (v < 0.0 || v > 1.0)))
                return CommandResult::Fail(lane == 2   ? "An alpha key is 0 to 1."
                                           : lane == 0 ? "A size key is 0 or more."
                                                       : "A rotation key is a number of degrees.");
            values[k] = static_cast<f32>(lane == 3 ? v * (3.14159265358979323846 / 180.0) : v);
        }
    }
    const bool timed = args.Has("mid_time");
    const f32 midTime = args.Number("mid_time", 0.5f);
    if (timed && !(midTime >= 0.0f && midTime <= kMidOffAbove))
        return CommandResult::Fail("mid_time is 0 to " + Number(kMidOffAbove) + "; mid false turns Mid off.");
    if (timed && args.Has("mid") && !args.Bool("mid", true))
        return CommandResult::Fail("mid_time turns Mid on; mid false turns it off.");
    NodeProps props = CaptureNodeProps(tree, node);
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(props.payload);
    if (keys)
        for (usize k = 0; k < 3; ++k) {
            wem::Sc2Property<Vector4f>& stop = k == 0 ? p.colorStart : k == 1 ? p.colorMid : p.colorEnd;
            if (lane == 0)
                (&p.sizeAnimation.initValue.x)[k] = values[k];
            else if (lane == 3)
                (&p.rotationAnimation.initValue.x)[k] = values[k];
            else if (lane == 2)
                stop.initValue.w = values[k];
            else
                stop.initValue = Vector4f{colours[k].x, colours[k].y, colours[k].z, stop.initValue.w};
        }
    if (args.Has("mid") && !timed)
        Sc2LaneMid(p, lane) = ToggleMid(session, node, lane, Sc2LaneMid(p, lane), args.Bool("mid", true));
    if (timed) {
        Sc2LaneMid(p, lane) = midTime;
        for (const u32 other : with)
            Sc2LaneMid(p, other) = midTime;
    }
    if (mode)
        Sc2LaneSmoothing(p, lane) = *mode;
    if (args.Has("hold")) {
        const f32 mid = std::clamp(Sc2LaneMid(p, lane), 0.0f, 1.0f);
        const f32 hold = args.Number("hold", 0.0f);
        if (!(hold >= 0.0f && hold <= std::min(mid, 1.0f - mid) + 1e-6f))
            return CommandResult::Fail("hold is the half width either side of the mid time: 0 to " +
                                       Number(std::min(mid, 1.0f - mid)) + " here.");
        Sc2LaneHold(p, lane) = hold;
    }
    const f32 mid = Sc2LaneMid(p, lane), hold = Sc2LaneHold(p, lane);
    const S smoothing = Sc2LaneSmoothing(p, lane);
    if (NodePropsEdit e = SetNodeProps(tree, node, std::move(props)); !e.empty())
        session.Commit(std::move(e));
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.data.set("mid", MidIsOff(mid) ? json::Value{} : Num(mid));
    result.data.set("hold", Num(hold));
    result.data.set("smoothing", Str(kModes[std::min<usize>(static_cast<usize>(smoothing), 4)].first));
    result.text = "'" + session.Handles().HandleOf(HandleKind::Node, node) + "' " + name + ": " +
                  std::string(kModes[std::min<usize>(static_cast<usize>(smoothing), 4)].first) +
                  (MidIsOff(mid) ? ", Mid off" : ", Mid at " + Number(mid)) +
                  (Sc2HoldMode(smoothing) && !MidIsOff(mid) ? ", held " + Number(hold) + " either side." : ".");
    // Bezier converts every middle key at Size's mid time (D§8.1).
    if (smoothing == S::Bezier && lane != 0 && std::abs(mid - p.sizeMidTime) > 1e-6f)
        result.text += " Bezier reads Size's mid time, " + Number(p.sizeMidTime) + ", not this one.";
    return result;
}

/// A wave (X1's pop-over as a verb, D§9): a StarCraft II particle system's or
/// trail's variation curve for one field, its amplitude and frequency, and
/// the system's phase; one entry.
CommandResult EffectWave(CommandContext& context, const json::Value& json) {
    using C = wem::Sc2WaveCurve;
    static constexpr std::pair<std::string_view, C> kCurves[] = {
        {"none", C::None},     {"sine", C::Sine},     {"cosine", C::Cosine}, {"sawtooth", C::Sawtooth},
        {"square", C::Square}, {"random", C::Random}, {"noise", C::Noise}};
    using PE = wem::Sc2ParticleEmitterPayload;
    using RE = wem::Sc2RibbonEmitterPayload;
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::string field = args.String("field");
    const std::optional<C> curve =
        args.Has("curve") ? std::optional<C>(args.Enum<C>("curve", std::span(kCurves), C::None)) : std::nullopt;
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    NodeProps props = CaptureNodeProps(tree, node);
    // The field's group, and the properties its amplitude, frequency and the
    // phase key on: the record's group order, two properties a group.
    wem::Sc2Variation* wave = nullptr;
    wem::Sc2Property<f32>* phase = nullptr;
    u32 amplitudeProperty = kNoProperty, phaseProperty = kNoProperty;
    std::string names;
    const auto bare = [](const char* key) { return std::string_view(key).substr(std::string_view(key).rfind('.') + 1); };
    if (auto* p = std::get_if<PE>(&props.payload)) {
        if (p->isCopy())
            return CommandResult::Fail("An emission point waves as its source does: edit the source.");
        static constexpr wem::Sc2Variation PE::*kOrder[] = {&PE::pitch, &PE::yaw,      &PE::speed,
                                                            &PE::size,  &PE::alpha,    &PE::color,
                                                            &PE::rotation, &PE::horizontal, &PE::vertical};
        for (const Sc2WaveTarget<PE>& target : Sc2ParticleWaveTargets()) {
            names += (names.empty() ? "" : ", ") + std::string(bare(target.field));
            if (bare(target.field) != field)
                continue;
            wave = &(p->*target.group);
            const usize at = static_cast<usize>(std::find(std::begin(kOrder), std::end(kOrder), target.group) - kOrder);
            amplitudeProperty = static_cast<u32>(wem::Sc2ParticleProperty::PitchAmplitude) + 2 * static_cast<u32>(at);
        }
        phase = &p->phaseShift;
        phaseProperty = static_cast<u32>(wem::Sc2ParticleProperty::PhaseShift);
    } else if (auto* r = std::get_if<RE>(&props.payload)) {
        static constexpr wem::Sc2Variation RE::*kOrder[] = {&RE::yaw, &RE::pitch, &RE::speed, &RE::size, &RE::alpha};
        for (const Sc2WaveTarget<RE>& target : Sc2RibbonWaveTargets()) {
            names += (names.empty() ? "" : ", ") + std::string(bare(target.field));
            if (bare(target.field) != field)
                continue;
            wave = &(r->*target.group);
            const usize at = static_cast<usize>(std::find(std::begin(kOrder), std::end(kOrder), target.group) - kOrder);
            amplitudeProperty = static_cast<u32>(wem::Sc2RibbonProperty::YawAmplitude) + 2 * static_cast<u32>(at);
        }
        phase = &r->overlay;
        phaseProperty = static_cast<u32>(wem::Sc2RibbonProperty::Overlay);
    } else {
        return CommandResult::Fail("That node is no StarCraft II particle system or trail.");
    }
    if (!wave)
        return CommandResult::Fail("field '" + field + "' has no wave; one of: " + names + ".");
    // A keyed number is the track's, as effect_set refuses it.
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto keyed = [&](u32 property) {
        const u32 channel = PropertyChannel(model, node, property);
        return channel != kNoChannel && ClipsKeying(session.Document(), session.ModelIndex(), channel).Keyed();
    };
    const std::pair<const char*, u32> numbers[] = {
        {"amplitude", amplitudeProperty}, {"frequency", amplitudeProperty + 1}, {"phase", phaseProperty}};
    for (const auto& [key, property] : numbers) {
        if (!args.Has(key))
            continue;
        if (!std::isfinite(args.Number(key, 0.0f)))
            return CommandResult::Fail(std::string(key) + " must be a finite number.");
        if (keyed(property))
            return CommandResult::Fail(std::string(key) + " is keyed: effect_scale_track or the timeline edits it.");
    }
    if (curve)
        wave->type = *curve;
    if (args.Has("amplitude"))
        wave->amplitude.initValue = args.Number("amplitude", 0.0f);
    if (args.Has("frequency"))
        wave->frequency.initValue = args.Number("frequency", 0.0f);
    if (args.Has("phase"))
        phase->initValue = args.Number("phase", 0.0f);
    const wem::Sc2Variation now = *wave;
    if (NodePropsEdit e = SetNodeProps(tree, node, std::move(props)); !e.empty())
        session.Commit(std::move(e));
    // The period the frequency gives (D§9.1): radians a second for sine and
    // cosine, cycles for saw and square, a table cell a unit for the noises.
    const f32 f = std::abs(now.frequency.initValue);
    const bool radians = now.type == C::Sine || now.type == C::Cosine;
    const std::string period = now.type == C::None || f < 1e-6f
                                   ? ""
                                   : (now.type == C::Random || now.type == C::Noise ? ", a feature every "
                                                                                    : ", a cycle every ") +
                                         Number(radians ? 6.2831853f / f : 1.0f / f) + " s";
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.data.set("curve", Str(kCurves[std::min<usize>(static_cast<usize>(now.type), 6)].first));
    result.data.set("amplitude", Num(now.amplitude.initValue));
    result.data.set("frequency", Num(now.frequency.initValue));
    result.text = "'" + session.Handles().HandleOf(HandleKind::Node, node) + "' " + field + " wave: " +
                  std::string(kCurves[std::min<usize>(static_cast<usize>(now.type), 6)].first) + ", amplitude " +
                  Number(now.amplitude.initValue) + ", frequency " + Number(now.frequency.initValue) + period + ".";
    return result;
}

/// The flipbook (X6, D§8.5): a StarCraft II particle system's grid, its walk
/// (Start, Mid and End, 1-based, as the Art Tools show them), the walk's mid
/// time and the random start; play maps the material's first filled layer
/// to the particle flipbook (a material edit). One entry.
CommandResult EffectFlipbook(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!par)
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    if (par->isCopy())
        return CommandResult::Fail("An emission point draws its source's flipbook: edit the source.");
    if (args.Has("play") && !args.Bool("play", true))
        return CommandResult::Fail("play maps the material's layer to the flipbook; the material's UV mapping "
                                   "takes it back (material_set).");
    NodeProps props = CaptureNodeProps(tree, node);
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(props.payload);
    // The grid, cut as the Art Tools cut it: a column or row a fraction.
    for (const auto& [key, count, fraction] :
         {std::tuple{"columns", &p.flipbookColumns, &p.flipbookColumnFraction},
          std::tuple{"rows", &p.flipbookRows, &p.flipbookRowFraction}}) {
        if (!args.Has(key))
            continue;
        const f32 v = args.Number(key, 0.0f);
        if (!(v >= 0.0f && v <= 255.0f) || v != std::floor(v))
            return CommandResult::Fail(std::string(key) + " is a whole number, 0 to 255; 0 takes the grid away.");
        *count = static_cast<u16>(v);
        *fraction = *count ? 1.0f / static_cast<f32>(*count) : 0.0f;
    }
    const u32 cells = static_cast<u32>(p.flipbookColumns) * p.flipbookRows;
    Sc2FlipbookWalk walk = Sc2WalkOf(p);
    for (const auto& [key, cell] : {std::pair{"start", &walk.start}, std::pair{"mid", &walk.mid},
                                    std::pair{"end", &walk.end}}) {
        if (!args.Has(key))
            continue;
        const f32 v = args.Number(key, 0.0f);
        if (!(v >= 1.0f && v <= static_cast<f32>(std::max(cells, 1u))) || v != std::floor(v))
            return CommandResult::Fail(std::string(key) + " is a cell, 1 to " + std::to_string(std::max(cells, 1u)) +
                                       ", counted along the rows.");
        *cell = static_cast<u32>(v) - 1;
    }
    if (args.Has("start") || args.Has("mid") || args.Has("end"))
        SetSc2Walk(p, walk);
    if (args.Has("mid_time")) {
        const f32 t = args.Number("mid_time", 0.5f);
        if (!(t >= 0.0f && t <= 1.0f))
            return CommandResult::Fail("mid_time is 0 to 1: when the walk passes Mid.");
        p.flipbookMidTime = t;
    }
    if (args.Has("random_start"))
        p.flags = args.Bool("random_start", false) ? p.flags | 0x10000u : p.flags & ~0x10000u;
    const bool group = !session.GroupOpen();
    if (group)
        session.BeginGroup("effect_flipbook");
    if (NodePropsEdit e = SetNodeProps(tree, node, std::move(props)); !e.empty())
        session.Commit(std::move(e));
    const auto& now = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload);
    Sc2FlipbookStatus status = Sc2FlipbookOf(session.Document(), session.ModelIndex(), session.Profile(), now);
    std::string note;
    if (args.Bool("play", false) && !status.mapped) {
        if (const std::optional<wem::native::M3Material> block =
                Sc2FlipbookBlock(session.Document(), session.ModelIndex(), session.Profile(), now)) {
            std::string why;
            if (MaterialValueEdit e = SetM3MaterialBlock(session.Document(), session.ModelIndex(), session.Profile(),
                                                         status.material, *block, &why);
                !e.empty())
                session.Commit(std::move(e));
            else
                note = " The material refused the mapping" + (why.empty() ? std::string(".") : ": " + why + ".");
        } else {
            note = " The material fills no layer to map.";
        }
        status = Sc2FlipbookOf(session.Document(), session.ModelIndex(), session.Profile(), now);
    }
    if (group)
        session.EndGroup();
    const Sc2FlipbookWalk shown = Sc2WalkOf(now);
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.data.set("plays", json::Value::boolean(status.Plays()));
    result.data.set("mapped", json::Value::boolean(status.mapped));
    result.data.set("columns", Num(now.flipbookColumns));
    result.data.set("rows", Num(now.flipbookRows));
    result.text = "'" + session.Handles().HandleOf(HandleKind::Node, node) + "' walks cells " +
                  std::to_string(shown.start + 1) + ", " + std::to_string(shown.mid + 1) + ", " +
                  std::to_string(shown.end + 1) + " of " + std::to_string(now.flipbookColumns) + "x" +
                  std::to_string(now.flipbookRows) + "; " +
                  (status.Plays()  ? "the material plays it."
                   : !status.grid ? "with no grid nothing plays."
                                  : "the material maps no layer to the flipbook, so nothing plays (play maps it).") +
                  note;
    return result;
}

/// The family (X7, D§10): a StarCraft II system's trail or collision child,
/// set or removed, the trail's flag with it; one entry. What still keeps the
/// link from firing is said.
CommandResult EffectLink(CommandContext& context, const json::Value& json) {
    static constexpr std::pair<std::string_view, Sc2Link> kLinks[] = {{"trail", Sc2Link::Trail},
                                                                     {"collision", Sc2Link::Collision}};
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const Sc2Link link = args.Enum<Sc2Link>("link", std::span(kLinks), Sc2Link::Trail);
    const std::optional<u32> child = args.OptionalHandle(HandleKind::Node, "child");
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!par)
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    if (par->isCopy())
        return CommandResult::Fail("An emission point has its source's family: edit the source.");
    const u32 to = child ? *child : wem::kInvalidNode;
    if (child && !Sc2LinkTarget(tree, node, to))
        return CommandResult::Fail("child must be another StarCraft II particle system, not an emission point.");
    NodeProps props = CaptureNodeProps(tree, node);
    ApplySc2Link(tree, node, std::get<wem::Sc2ParticleEmitterPayload>(props.payload), link, to, args.Bool("flag", true));
    if (NodePropsEdit e = SetNodeProps(tree, node, std::move(props)); !e.empty())
        session.Commit(std::move(e));
    const std::string self = "'" + session.Handles().HandleOf(HandleKind::Node, node) + "'";
    CommandResult result;
    result.data = EffectSummary(session, node);
    if (!child)
        result.text = self + (link == Sc2Link::Trail ? " leaves no trail." : " spawns nothing on a collision.");
    else
        result.text = self + (link == Sc2Link::Trail ? " trails with '" : " spawns '") +
                      session.Handles().HandleOf(HandleKind::Node, to) +
                      (link == Sc2Link::Trail ? "'." : "' on a collision.");
    const u8 problems = Sc2LinkProblems(tree, node, link);
    if (problems & kSc2LinkNoFlag)
        result.text += " Its Spawn Trailing Particles flag is off, so no trail fires.";
    if (problems & kSc2LinkFlagOnly)
        result.text += " Its Spawn Trailing Particles flag is on with no system to trail with.";
    if (problems & kSc2LinkChildLocal)
        result.text += " The child simulates in local space; the game spawns only into a world-space child.";
    if (problems & kSc2LinkNoCollision)
        result.text += " It collides with no terrain, so the child never spawns here.";
    return result;
}

/// Paint (X3, D§3.5): the red of every source vertex within @p radius of a
/// point moved, with the brush's linear falloff, as one stroke.
CommandResult EffectPaintWeight(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::optional<Vector3f> centre = args.Vec3("centre");
    const f32 radius = args.Number("radius", 0.0f);
    const f32 strength = std::clamp(args.Number("strength", 1.0f), 0.0f, 1.0f);
    const f32 value = std::clamp(args.Number("value", 0.0f), 0.0f, 255.0f);
    const WeightPaint mode = args.Enum<WeightPaint>(
        "mode", {{"add", WeightPaint::Add}, {"subtract", WeightPaint::Subtract}, {"set", WeightPaint::Set},
                 {"smooth", WeightPaint::Smooth}},
        WeightPaint::Set);
    if (!args.Ok())
        return args.Failed();
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[node].payload);
    if (!p || p->shapeSections.empty())
        return CommandResult::Fail("That node emits from no mesh: effect_mesh_sources picks its sections.");
    if (!centre || !(radius > 0.0f))
        return CommandResult::Fail("centre takes [x, y, z] in the model's space at rest, and radius a length above 0.");
    // On a copy first, where asked: each source becomes a hidden copy of itself.
    if (args.Bool("on_copy", false)) {
        const std::vector<u32> entries = p->shapeSections;
        for (const u32 entry : entries)
            PaintOnCopy(session, node, entry);
        p = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[node].payload);
    }
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<SourceFace> faces = SourceFaces(model, p->shapeSections);
    WeightStroke stroke(session, node);
    u32 painted = 0;
    for (const u32 m : stroke.Meshes()) {
        // The source's vertices, each once, by its distance at rest.
        std::vector<u32> vertices;
        std::vector<f32> weights;
        const std::span<const Vector3f> rest =
            model.meshes[m].attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (const SourceFace& face : faces)
            for (const u32 v : face.vertex)
                if (face.mesh == m && v < rest.size() &&
                    std::find(vertices.begin(), vertices.end(), v) == vertices.end()) {
                    const f32 d = (rest[v] - *centre).length();
                    if (d <= radius) {
                        vertices.push_back(v);
                        weights.push_back(strength * (1.0f - d / radius));
                    }
                }
        painted += static_cast<u32>(vertices.size());
        if (!vertices.empty())
            stroke.Dab(m, vertices, weights, mode, value);
    }
    if (painted == 0) {
        stroke.Cancel();
        return CommandResult::Fail("No source vertex stands within that radius.");
    }
    stroke.Commit();
    CommandResult result;
    result.data = EffectSummary(session, node);
    result.data.set("vertices", Num(static_cast<f64>(painted)));
    result.text = "Painted " + std::to_string(painted) + " vertices of '" +
                  session.Handles().HandleOf(HandleKind::Node, node) + "'.";
    return result;
}

/// A spline shape's points (X2, D§3.4): one moved, as Shape's handles move it,
/// or the panel's four.
CommandResult EffectSplinePoint(CommandContext& context, const json::Value& json) {
    enum class Op { Move, Add, Delete, Join, Reverse };
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const Op op = args.Enum<Op>("op",
                                {{"move", Op::Move},
                                 {"add_segment", Op::Add},
                                 {"delete_segment", Op::Delete},
                                 {"join", Op::Join},
                                 {"reverse", Op::Reverse}},
                                Op::Move);
    const std::optional<Vector3f> position = args.Vec3("position");
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const auto* shape = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!shape)
        return CommandResult::Fail("That node is no StarCraft II particle system.");
    std::vector<Vector3f> points;
    for (const wem::Sc2Property<Vector3f>& point : shape->splinePoints)
        points.push_back(point.initValue);
    const std::string name = session.Handles().HandleOf(HandleKind::Node, node);
    CommandResult result;
    if (op == Op::Move) {
        const f32 index = args.Number("point", -1.0f);
        if (index < 0.0f || index >= static_cast<f32>(points.size()) || index != std::floor(index))
            return CommandResult::Fail("point takes an index below " + std::to_string(points.size()) + ".");
        if (!position)
            return CommandResult::Fail("position takes [x, y, z], the record's units in the emitter's frame.");
        const u32 point = static_cast<u32>(index);
        const f32 tolerance = SplineJoinTolerance(points);
        // Joined carries the other segment's end; Smooth mirrors the handle
        // across the joint, by default where the curve is smooth there.
        std::vector<u32> moved = args.Bool("joined", true) ? SplineJoinedPoints(points, point, tolerance)
                                                           : std::vector<u32>{point};
        std::vector<Vector3f> at;
        for (const u32 i : moved)
            at.push_back(*position + (points[i] - points[point]));
        if (args.Bool("smooth", SplineSmoothAt(points, point, tolerance)))
            if (const std::optional<SplineNeighbour> n = SplineNeighbourOf(points, point, tolerance)) {
                moved.push_back(n->point);
                at.push_back(SplineMirrored(points, *n, *position));
            }
        SplinePointsDrag drag(session, node, moved);
        drag.Set(at);
        drag.Commit();
        result.text = "Moved point " + std::to_string(point) + " of '" + name + "'" +
                      (moved.size() > 1 ? ", and " + std::to_string(moved.size() - 1) + " it carries" : "") +
                      (drag.Keyed() ? ", its whole track with it" : "") + ".";
    } else {
        if (op != Op::Add && SplinePointsKeyed(session.Document(), session.ModelIndex(), node))
            return CommandResult::Fail("A spline point of '" + name +
                                       "' is keyed: reordering its points would leave a track on another.");
        const u32 segment = static_cast<u32>(std::max(args.Number("segment", 0.0f), 0.0f));
        NodeProps props = CaptureNodeProps(tree, node);
        auto& p = std::get<wem::Sc2ParticleEmitterPayload>(props.payload);
        const bool changed = op == Op::Add      ? AddSplineSegment(p)
                             : op == Op::Delete ? DeleteSplineSegment(p, segment)
                             : op == Op::Join   ? JoinSplineSegments(p, segment)
                                                : ReverseSpline(p);
        if (!changed)
            return CommandResult::Fail("Nothing to change: '" + name + "' has " + std::to_string(points.size() / 4) +
                                       " segments.");
        if (NodePropsEdit edit = SetNodeProps(tree, node, std::move(props)); !edit.empty())
            session.Commit(std::move(edit));
        result.text = "Changed the spline of '" + name + "': " + std::to_string(p.splinePoints.size() / 4) +
                      " segments.";
    }
    result.data = EffectSummary(session, node);
    return result;
}

} // namespace

void RegisterEffectCommands(CommandRegistry& r) {
    r.Add("effect_query",
          "List the model's effects (particle emitters, ribbons, PopcornFX emitters; under StarCraft II particle "
          "systems, ribbons, force fields and vertex warps): kind, parent, the animations "
          "each emits in, and its keyed tracks with how many animations and keys key them.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"One effect's handle; every effect when omitted."}},
            "additionalProperties":false})",
          {.readOnly = true, .idempotent = true}, EffectQuery);
    r.Add("effect_set",
          "Set one number of an effect, as its gizmo or form row does. A particle emitter 2: speed, variation, "
          "latitude (degrees), gravity, emission_rate, width, length, lifespan, middle_time (0..1), start_size, "
          "middle_size, end_size, tail_length. A ribbon: height_above, height_below, lifespan, gravity. A particle "
          "emitter: latitude and longitude (degrees), speed, gravity, lifespan, emission_rate. A StarCraft II "
          "particle system: emission_rate, speed, speed_random, yaw and pitch (degrees), spread_horizontal and "
          "spread_vertical (degrees), lifespan, lifespan_random, outer_radius, inner_radius, shape_outer_x/y/z, "
          "gravity, drag, kill_radius (compared with the squared distance), noise_amplitude, noise_edge, bounce, "
          "friction; its ribbon: speed, yaw, pitch, lifespan, max_length, inner_radius, span, gravity, drag, "
          "divisions, size_middle, size_end, size_mid_time, twist_end, yaw_amplitude, yaw_frequency, "
          "pitch_amplitude, pitch_frequency, overlay (the waves' phase), noise_amplitude, noise_edge, and a spline's "
          "emission_offset_x/y/z, emission_vector_x/y/z, end_tangent_x/y/z, end_offset_x/y/z, velocity_base_factor, "
          "velocity_end_factor, end_yaw, end_pitch (degrees), spline_yaw_amplitude, spline_pitch_amplitude; a force "
          "field: strength, width, "
          "height, length; a vertex warp: radius, height, "
          "strength, warp_angular, warp_axial, warp_radial. A keyed field is refused: effect_scale_track or "
          "effect_offset_track edits it.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The effect's handle."},
            "field":{"type":"string","description":"The field: its name, or the form's key (edit.field.speed)."},
            "value":{"type":"number"}},
            "required":["node","field","value"],"additionalProperties":false})",
          {.idempotent = true}, EffectSet);
    r.Add("effect_scale_track",
          "Multiply a keyed effect field's whole track by factor: every key in every animation and global loop, its "
          "tangents, the rest value and the channel's initial value. No animation is cut or re-windowed.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The effect's handle."},
            "field":{"type":"string","description":"A keyed field: speed, variation, gravity, emission_rate, width, length; a ribbon's height_above, height_below."},
            "factor":{"type":"number"}},
            "required":["node","field","factor"],"additionalProperties":false})",
          {}, [](CommandContext& c, const json::Value& j) { return EffectTrack(c, j, true); });
    r.Add("effect_offset_track",
          "Add offset to a keyed effect field's whole track: every key in every animation and global loop, the rest "
          "value and the channel's initial value. How a keyed latitude moves.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The effect's handle."},
            "field":{"type":"string","description":"A keyed field, latitude among them."},
            "offset":{"type":"number"}},
            "required":["node","field","offset"],"additionalProperties":false})",
          {}, [](CommandContext& c, const json::Value& j) { return EffectTrack(c, j, false); });
    r.Add("effect_place",
          "Scale and turn an effect's node, as its Scale ring and Aim do. Every key of its scale and rotation tracks "
          "is multiplied. Where no clip keys one, a Warcraft III node gains a one-key track on the model's frames "
          "loop, having no rest scale or turn, and a StarCraft II node takes it at rest.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The effect's handle."},
            "scale":{"type":"number","description":"A factor on its scale, 1 for none."},
            "rotate":{"description":"A turn in the world: [x, y, z] Euler degrees, {\"euler_deg\": [..]} or {\"quat\": [x, y, z, w]}."}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectPlace);
    r.Add("effect_shape",
          "Set a StarCraft II particle system's shape, as Shape's handles do: point, plane, sphere, box, cylinder, "
          "disc, spline or mesh (a new shape keeps every extent), its width, length and height, its radius, its "
          "shell and the inner values the sphere, box, cylinder, disc and spline read, a spline's bounds. The "
          "record's units. What is omitted stays; a keyed number is refused, for effect_scale_track.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "shape":{"type":"string","enum":["point","plane","sphere","box","cylinder","disc","spline","mesh"]},
            "width":{"type":"number"},"length":{"type":"number"},"height":{"type":"number"},
            "radius":{"type":"number"},
            "shell":{"type":"boolean","description":"The inner shape on: particles start between it and the outer."},
            "inner_width":{"type":"number"},"inner_length":{"type":"number"},"inner_height":{"type":"number"},
            "inner_radius":{"type":"number"},
            "lower_bound":{"type":"number"},"upper_bound":{"type":"number"}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectShape);
    r.Add("effect_mesh_sources",
          "Pick a StarCraft II mesh emitter's sources, as Shape's Pick sections does: the sections it emits from, "
          "each {mesh, section}, set (op set, the default), added to, or taken from.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "op":{"type":"string","enum":["set","add","remove"]},
            "sections":{"type":"array","items":{"type":"object","properties":{
              "mesh":{"type":"integer"},"section":{"type":"integer"}},"required":["mesh","section"]}}},
            "required":["node","sections"],"additionalProperties":false})",
          {}, EffectMeshSources);
    r.Add("effect_models",
          "A StarCraft II particle system's model particles: its models (archive paths, one picked at random per "
          "particle), set with models, or changed by add and remove; use_model (Use Model), swap_yz (Swap Y & Z, a "
          "quarter turn about Z first) and random_axis (each model spins about a random axis). Use Model needs a "
          "model: the last one going turns it off. One entry.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "models":{"type":"array","items":{"type":"string"}},
            "add":{"type":"array","items":{"type":"string"}},
            "remove":{"type":"array","items":{"type":"string"}},
            "use_model":{"type":"boolean"},
            "swap_yz":{"type":"boolean"},
            "random_axis":{"type":"boolean"}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectModels);
    r.Add("effect_life",
          "Set one lane of a StarCraft II particle system's life, as the Life lanes do: lane size, colour, alpha or "
          "rotation; keys, birth, middle and death (size in the record's units, alpha 0 to 1, rotation degrees, "
          "colour three [r, g, b] of 0 to 1); mid true or false (Mid off writes 0.996, which the game reads as mid "
          "equal to end; on gives back the lane's last); mid_time, which turns Mid on, and with, the lanes that "
          "take the same time; hold, the half width either side of mid; smoothing linear, smooth, bezier, "
          "linear_hold or bezier_hold (alpha runs colour's; Bezier reads size's mid time). One entry.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "lane":{"type":"string","enum":["size","colour","alpha","rotation"]},
            "keys":{"type":"array","description":"Three: birth, middle, death."},
            "mid":{"type":"boolean"},
            "mid_time":{"type":"number","description":"0 to 0.9959."},
            "with":{"type":"array","items":{"type":"string","enum":["size","colour","alpha","rotation"]}},
            "hold":{"type":"number"},
            "smoothing":{"type":"string","enum":["linear","smooth","bezier","linear_hold","bezier_hold"]}},
            "required":["node","lane"],"additionalProperties":false})",
          {}, EffectLife);
    r.Add("effect_wave",
          "Set a wave of a StarCraft II particle system or trail, as a field's ~ pop-over does: field (a particle "
          "system's yaw, pitch, speed, size, alpha, rotation, spread_horizontal, spread_vertical; a trail's yaw, "
          "pitch, speed, size, alpha), its curve (none, sine, cosine, sawtooth, square, random, noise), amplitude "
          "and frequency in the record's units (radians for the angles; sine and cosine run frequency radians a "
          "second, sawtooth and square cycles, the noises a feature every 1/frequency s), and phase, the system's "
          "own, which every wave shares. A keyed number is refused. One entry.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "field":{"type":"string"},
            "curve":{"type":"string","enum":["none","sine","cosine","sawtooth","square","random","noise"]},
            "amplitude":{"type":"number"},
            "frequency":{"type":"number"},
            "phase":{"type":"number"}},
            "required":["node","field"],"additionalProperties":false})",
          {}, EffectWave);
    r.Add("effect_flipbook",
          "Set a StarCraft II particle system's flipbook, as its pane does: columns and rows (each cut 1/count; 0 "
          "takes the grid away), start, mid and end (cells from 1, along the rows), mid_time (when the walk passes "
          "mid, 0 to 1) and random_start. The cells play only when the material maps a filled layer to the "
          "particle flipbook: play true maps its first, a material edit. One entry; the result says whether it "
          "plays.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "columns":{"type":"integer"},"rows":{"type":"integer"},
            "start":{"type":"integer"},"mid":{"type":"integer"},"end":{"type":"integer"},
            "mid_time":{"type":"number"},
            "random_start":{"type":"boolean"},
            "play":{"type":"boolean"}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectFlipbook);
    r.Add("effect_link",
          "Set a StarCraft II particle system's family, as its list rows do: link trail (the system its particles "
          "leave trails with) or collision (the one a collision spawns) to child, another system that is not an "
          "emission point; with no child the link goes. flag (default true) sets the trail's Spawn Trailing "
          "Particles flag with its link, which the game needs beside it. The result says what still keeps the "
          "link from firing. One entry.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "link":{"type":"string","enum":["trail","collision"]},
            "child":{"type":"string","description":"The child's handle; omitted, the link goes."},
            "flag":{"type":"boolean"}},
            "required":["node","link"],"additionalProperties":false})",
          {}, EffectLink);
    r.Add("effect_paint_weight",
          "Paint a StarCraft II mesh emitter's weight, as Shape's Paint does: the red of the source's vertex colour "
          "within radius of centre (the model's space, at rest), with a linear falloff, moved up (add), down "
          "(subtract), to value (set, 0 to 255) or toward its neighbours (smooth). Red biases where particles land; "
          "a source with no colour gets white first. on_copy paints hidden copies of the sources instead.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "centre":{"type":"array","items":{"type":"number"}},
            "radius":{"type":"number"},
            "strength":{"type":"number","description":"0 to 1, default 1."},
            "mode":{"type":"string","enum":["add","subtract","set","smooth"]},
            "value":{"type":"number","description":"set: the red, 0 to 255."},
            "on_copy":{"type":"boolean"}},
            "required":["node","centre","radius"],"additionalProperties":false})",
          {}, EffectPaintWeight);
    r.Add("effect_spline_point",
          "Edit a StarCraft II particle system's spline shape: move a point (op move, the record's units in the "
          "emitter's frame; joined carries the other segment's end, smooth mirrors the tangent across the joint, "
          "and a keyed point's whole track moves with it), or add a segment continuing the last, delete or join a "
          "segment, or reverse the curve.",
          R"({"type":"object","properties":{
            "node":{"type":"string"},
            "op":{"type":"string","enum":["move","add_segment","delete_segment","join","reverse"]},
            "point":{"type":"integer","description":"move: the point, four a segment."},
            "position":{"type":"array","items":{"type":"number"}},
            "joined":{"type":"boolean","description":"move: default true."},
            "smooth":{"type":"boolean","description":"move: default where the curve is smooth at that joint."},
            "segment":{"type":"integer","description":"delete_segment, join (with the next)."}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectSplinePoint);
    r.Add("effect_spline_ribbon",
          "Set a StarCraft II spline ribbon's curve, as Curve's handles do: its four control points as the record "
          "holds them (start and start_tangent in the emitter's frame, end and end_tangent in the end bone's, "
          "before their turns and factors), the two factors, and the bone its end rides. What is omitted stays.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The spline ribbon's handle."},
            "start":{"type":"array","items":{"type":"number"},"description":"[x, y, z]: C0, the curve's start."},
            "start_tangent":{"type":"array","items":{"type":"number"},"description":"[x, y, z]: C1, before the start turn and factor."},
            "end_tangent":{"type":"array","items":{"type":"number"},"description":"[x, y, z]: C2, before the end turn and factor."},
            "end":{"type":"array","items":{"type":"number"},"description":"[x, y, z]: C3, the curve's end, before the end turn."},
            "start_factor":{"type":"number"},
            "end_factor":{"type":"number"},
            "end_bone":{"type":"string","description":"The node the end rides; never the ribbon's own."}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectSplineRibbon);
    r.Add("effect_add_emission_point",
          "Add an emission point to a StarCraft II particle system: a copy (PARC) on another bone that emits at its "
          "own rate and squirt amount, with everything else the system's. The game numbers it after the system's "
          "other copies. StarCraft II only.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The particle system's handle (not a copy)."},
            "bone":{"type":"string","description":"The bone or helper it emits from."}},
            "required":["node","bone"],"additionalProperties":false})",
          {}, EffectAddEmissionPoint);
}

} // namespace whiteout::flakes::edit::commands

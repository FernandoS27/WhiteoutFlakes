// The Effects workspace as commands (EDIT_MODE_EFFECTS_PLAN.md §1.1 item 15):
// each over the function its gizmo or panel calls, so an agent and the user
// make the same edit. The stage, its clock and its lenses need the renderer,
// and stay out of here.

#include "edit/commands/command_args.h"
#include "edit/commands/reflect_json.h"

#include "edit/anim_channels.h"
#include "edit/effect_edits.h"
#include "edit/effect_field_edit.h"
#include "edit/effect_stage_doc.h"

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
                  (rotate ? ", turned." : ".") + " A Warcraft III node has no rest scale or turn, so it is written as keys.";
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
          "gravity, drag; its ribbon: speed, yaw, pitch, lifespan, max_length, inner_radius, span, gravity, drag, "
          "end_tangent_x/y/z; a force field: strength, width, height, length; a vertex warp: radius, height, "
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
          "Scale and turn an effect's node, as its Scale ring and Aim do. A Warcraft III node has no rest scale or "
          "turn, so every key of its scale and rotation tracks is multiplied, or a one-key track is added on the "
          "model's frames loop.",
          R"({"type":"object","properties":{
            "node":{"type":"string","description":"The effect's handle."},
            "scale":{"type":"number","description":"A factor on its scale, 1 for none."},
            "rotate":{"description":"A turn in the world: [x, y, z] Euler degrees, {\"euler_deg\": [..]} or {\"quat\": [x, y, z, w]}."}},
            "required":["node"],"additionalProperties":false})",
          {}, EffectPlace);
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

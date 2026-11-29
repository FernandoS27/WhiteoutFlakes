// Physics commands, force field: see physics_commands.cpp.

#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/physics_command_frame.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_units.h"
#include "edit/handle_table.h"
#include "edit/node_edits.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_simulate.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/nodes/fields.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::FrameArgs;
using physics_frame::ClipArg;
using physics_frame::Outcome;
using physics_frame::Run;
using physics_frame::Schema;

namespace {

CommandResult ForceAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ForceKind kind = args.Enum("kind",
                                          {{"directional", wem::ForceKind::Directional},
                                           {"radial", wem::ForceKind::Radial},
                                           {"drag", wem::ForceKind::Drag},
                                           {"vortex", wem::ForceKind::Vortex}},
                                          wem::ForceKind::Radial);
    const wem::ForceVolume volume = args.Enum("volume",
                                              {{"sphere", wem::ForceVolume::Sphere},
                                               {"cylinder", wem::ForceVolume::Cylinder},
                                               {"box", wem::ForceVolume::Box},
                                               {"hemisphere", wem::ForceVolume::Hemisphere},
                                               {"cone", wem::ForceVolume::Cone}},
                                              wem::ForceVolume::Sphere);
    const std::optional<u32> bone = args.OptionalHandle(HandleKind::Node, "bone");
    const f32 g = OneG(session.Document());
    const f32 strength = args.Number("strength_g", 1.0f) * g;
    if (!args.Ok())
        return args.Failed();
    wem::ForceFieldPayload field = NewForceField(kind, volume, strength, EditSize(session.Document(), 1.0f));
    std::string error;
    if (const json::Value* given = json.find("fields"); given && !given->isNull())
        if (!JsonPatch(field, *given, error))
            return CommandResult::Fail("fields." + error);
    // Its frame, stated in the bone's (the model's with none).
    Matrix44f frame = Matrix44f::identity();
    if (!FrameArgs(session, json, frame, error))
        return CommandResult::Fail(error);
    if (json.find("translate") || json.find("rotate"))
        field.transform = frame;
    return Run(context, json, "Added a force field at the model's root.", [&](wem::Document& d, u32 m) {
        Outcome out;
        u32 made = wem::kInvalidNode;
        out.added = AddForceField(d, m, bone.value_or(wem::kInvalidNode), field, &made);
        if (made != wem::kInvalidNode)
            out.data.set("node", Str(session.Handles().HandleOf(HandleKind::Node, made)));
        return out;
    });
}

std::optional<u32> FieldArg(EditSession& session, const json::Value& json, std::string& error) {
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    if (!ForceFieldOf(session.Document().models[session.ModelIndex()], node)) {
        error = "node is no force field";
        return std::nullopt;
    }
    return node;
}

CommandResult ForceSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> node = FieldArg(session, json, error);
    if (!node)
        return CommandResult::Fail(error);
    ForceState state{*node, *ForceFieldOf(session.Document().models[session.ModelIndex()], *node)};
    const json::Value* given = json.find("fields");
    if (!given || !JsonPatch(state.field, *given, error))
        return CommandResult::Fail(given ? "fields." + error : "fields is required: the field's own, as record_get "
                                                               "reads a force field node's forceField.");
    return Run(context, json, "Set the force field.", [&](wem::Document& d, u32 m) {
        Outcome out;
        const ForceState one[] = {state};
        out.physics = SetForceFields(d, m, one);
        return out;
    });
}

CommandResult ForceRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> node = FieldArg(session, json, error);
    if (!node)
        return CommandResult::Fail(error);
    return Run(context, json, "Removed the force field.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.removed = RemoveNodes(d, m, {*node});
        return out;
    });
}

CommandResult ForceSpans(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> node = FieldArg(session, json, error);
    if (!node)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    const std::string verb = args.String("verb", "on");
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    if (!args.Ok())
        return args.Failed();
    const u32 end = static_cast<u32>(std::lround(session.Document().clips[clip].duration * 1000.0f));
    const u32 endMs = std::min(static_cast<u32>(std::max(0.0f, args.Number("end_ms", static_cast<f32>(end)))), end);
    if (verb != "on" && verb != "off" && verb != "pulse" && verb != "clear")
        return CommandResult::Fail("verb is on, off, pulse or clear.");
    return Run(context, json, "The field's spans in the clip: " + verb + ".", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SpanEdit(d, m, {clip}, [&] {
            if (verb == "clear") {
                ClearFieldSpans(d, m, clip, *node);
                return;
            }
            std::vector<FieldSpan> spans = KeyedFieldSpans(d, m, clip, *node);
            spans = verb == "on"    ? FieldOnFrom(std::move(spans), ms, endMs)
                    : verb == "off" ? FieldOffFrom(std::move(spans), ms)
                                    : FieldPulse(std::move(spans), ms, endMs);
            WriteFieldSpans(d, m, clip, *node, std::move(spans));
        });
        return out;
    });
}

CommandResult ForceWorld(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    const wem::BakeWorldForce::Kind kind = args.Enum(
        "force", {{"wind", wem::BakeWorldForce::Kind::Wind}, {"blast", wem::BakeWorldForce::Kind::Blast}},
        wem::BakeWorldForce::Kind::Wind);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    if (!args.Ok())
        return args.Failed();
    return Run(context, json, "Added a world force to the clip's bake.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SpanEdit(d, m, {clip}, [&] { AddWorldForce(d, clip, kind, ms); }, /*detach=*/false);
        return out;
    });
}

} // namespace

void RegisterPhysicsForceCommands(CommandRegistry& r) {
    r.Add("physics_force_add",
          "A force field node at the model's root, tied to no bone: kind and volume, strength in g, placed by "
          "translate and rotate (in bone's frame, the model's with none); fields patches the rest.",
          Schema(R"("kind":{"type":"string","enum":["directional","radial","drag","vortex"]},
                 "volume":{"type":"string","enum":["sphere","cylinder","box","hemisphere","cone"]},
                 "strength_g":{"type":"number"},"bone":{"type":"string"},
                 "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
                 "rotate":{"description":"Degrees, Euler XYZ, or {\"quat\": [..]}."},
                 "fields":{"type":"object","description":"The field's own fields, as record_get reads forceField."})"),
          {}, ForceAdd);
    r.Add("physics_force_set", "Set a force field's own fields.",
          Schema(R"("node":{"type":"string"},"fields":{"type":"object"})", R"("node","fields")"), {}, ForceSet);
    r.Add("physics_force_remove", "Remove a force field node.",
          Schema(R"("node":{"type":"string"})", R"("node")"), {.destructive = true}, ForceRemove);
    r.Add("physics_force_spans",
          "When a field pushes in a clip: on from ms (to end_ms), off from ms, a pulse, or clear (its rest plays).",
          Schema(R"("node":{"type":"string"},"clip":{"type":"string"},"verb":{"type":"string","enum":["on","off","pulse","clear"]},
                 "ms":{"type":"number","minimum":0},"end_ms":{"type":"number","minimum":0})",
                 R"("node","clip","verb")"),
          {}, ForceSpans);
    r.Add("physics_force_world", "Add a wind (a second of it) or a blast to a clip's bake at ms.",
          Schema(R"("clip":{"type":"string"},"force":{"type":"string","enum":["wind","blast"]},"ms":{"type":"number","minimum":0})",
                 R"("clip","force")"),
          {}, ForceWorld);
}

} // namespace whiteout::flakes::edit::commands

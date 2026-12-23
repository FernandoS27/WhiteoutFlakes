// Clips and keys as commands (MCP_SERVER_PLAN.md M1.5): the Animations
// workspace's edits, each one journal entry. A key is written through
// `WriteKey` between `CaptureClips` and `DiffClips` (F13), as a drag is.

#include "edit/commands/command_args.h"

#include "edit/anim_events.h"
#include "edit/commands/reflect_json.h"
#include "edit/key_clipboard.h"
#include "edit/texture_set_view.h"

#include "edit/anim_channels.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/anim_mirror.h"
#include "edit/anim_pose.h"
#include "edit/anim_sample.h"
#include "edit/key_reduce_tool.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/anim/transition.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace whiteout::flakes::edit::commands {

namespace {

namespace geom = ::whiteout::models::wem::geom;

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

u32 Ms(f32 seconds) {
    return static_cast<u32>(std::lround(static_cast<f64>(seconds) * 1000.0));
}

json::Value ClipSummary(const EditSession& session, u32 clip) {
    const wem::Clip& c = session.Document().clips[clip];
    json::Value out = json::Value::object();
    out.set("handle", Str(session.Handles().HandleOf(HandleKind::Clip, clip)));
    out.set("duration_ms", Num(Ms(c.duration)));
    out.set("looping", json::Value::boolean(c.looping));
    out.set("global", json::Value::boolean(wem::IsGlobalLoop(c)));
    return out;
}

/// The clip a key command names, which must be one of the edited model's.
u32 ModelClip(Args& args, const EditSession& session) {
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    if (clip != wem::kInvalidIndex && session.Document().clips[clip].model != session.ModelIndex()) {
        args.Fail("clip '" + session.Handles().HandleOf(HandleKind::Clip, clip) + "' drives another model");
        return wem::kInvalidIndex;
    }
    return clip;
}

const char* RefusalText(KeyRefusal refusal) {
    switch (refusal) {
    case KeyRefusal::NoAnimation:
        return "there is no clip to key";
    case KeyRefusal::OnGlobalLoop:
        return "that channel's keys live in a global loop; key it in that loop";
    case KeyRefusal::OnAnimations:
        return "the animations key that channel; a global loop cannot";
    case KeyRefusal::Camera:
        return "a camera turns toward its target and can only be moved";
    default:
        return "";
    }
}

CommandResult ClipAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    NewClip spec;
    spec.name = args.String("name");
    spec.duration = args.Number("duration_ms", 1000.0f) / 1000.0f;
    spec.looping = args.Bool("looping", true);
    spec.globalLoop = args.Bool("global", false);
    if (spec.name.empty())
        return CommandResult::Fail("name is required. Warcraft III plays sequences by name: Stand, Walk, Attack, "
                                   "Death, Spell, Birth...; variants add a suffix (Stand 2, Attack Slam).");
    ClipAddEdit add = AddClip(session.Document(), session.ModelIndex(), spec);
    if (add.empty())
        return CommandResult::Fail("The clip could not be added.");
    session.Commit(std::move(add));
    const u32 clip = static_cast<u32>(session.Document().clips.size() - 1);
    CommandResult result;
    result.data = ClipSummary(session, clip);
    result.text = "Added clip '" + session.Handles().HandleOf(HandleKind::Clip, clip) + "' (" +
                  std::to_string(Ms(spec.duration)) + " ms).";
    return result;
}

CommandResult ClipRename(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const std::string name = args.String("name");
    if (!args.Ok())
        return args.Failed();
    const bool taken = ClipNameTaken(session.Document(), session.ModelIndex(), clip, name);
    AnimEdit edit = SetClipName(session.Document(), session.ModelIndex(), clip, name);
    if (edit.empty())
        return CommandResult::Fail("The clip is already called that.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = ClipSummary(session, clip);
    result.text = "Renamed the clip to '" + name + "'." + (taken ? " Another clip has that name too." : "");
    return result;
}

CommandResult ClipDuration(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const f32 seconds = args.Number("duration_ms", 0.0f) / 1000.0f;
    const bool stretch = args.Bool("stretch", true);
    const DurationMode mode = args.Enum(
        "mode", {{"stretch", DurationMode::Stretch}, {"extend", DurationMode::Extend}, {"repeat", DurationMode::Repeat}},
        stretch ? DurationMode::Stretch : DurationMode::Extend);
    const bool trim = args.Bool("trim", true);
    if (!args.Ok())
        return args.Failed();
    if (seconds <= 0.0f)
        return CommandResult::Fail("duration_ms " + std::to_string(seconds * 1000.0f) + " must be above 0.");
    const u32 was = Ms(session.Document().clips[clip].duration);
    const DurationEffect effect = PreviewDuration(session.Document(), session.ModelIndex(), clip, seconds, mode, trim);
    AnimEdit edit = SetClipDuration(session.Document(), session.ModelIndex(), clip, seconds, mode, trim);
    const bool repeated = mode == DurationMode::Repeat && was > 0 && Ms(seconds) > was;
    CommandResult result;
    if (!edit.empty())
        session.Commit(std::move(edit));
    const u32 past = KeysPastEnd(session.Document().clips[clip]);
    result.data = ClipSummary(session, clip);
    result.data.set("keys_erased", Num(effect.erased));
    result.data.set("keys_merged", Num(effect.merged));
    result.data.set("keys_past_end", Num(past));
    result.text = "The clip lasts " + std::to_string(Ms(seconds)) + " ms" +
                  (mode == DurationMode::Stretch ? ", its keys stretched with it"
                   : repeated                    ? ", its keys played again from every " + std::to_string(was) + " ms"
                   : effect.erased               ? ", the keys past its end erased"
                                                 : ", its keys where they were") +
                  "; " + std::to_string(effect.erased) + " key(s) erased, " + std::to_string(effect.merged) +
                  " merged." + (past ? " " + std::to_string(past) + " key(s) past the end never play." : "");
    return result;
}

CommandResult ClipLoop(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const bool looping = args.Bool("looping", true);
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = SetClipLooping(session.Document(), session.ModelIndex(), clip, looping);
    if (!edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.data = ClipSummary(session, clip);
    result.text = looping ? "The clip loops." : "The clip plays once.";
    return result;
}

/// StarCraft II's sequence fields (S6.4): each given one set, the rest kept.
CommandResult ClipSc2(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    if (!args.Ok())
        return args.Failed();
    Sc2SequenceFields fields = Sc2FieldsOf(session.Document().clips[clip]);
    fields.alwaysGlobal = args.Bool("always_global", fields.alwaysGlobal);
    fields.globalInPreviewer = args.Bool("global_in_previewer", fields.globalInPreviewer);
    fields.blendInMs = static_cast<u32>(args.Number("blend_ms", static_cast<f32>(fields.blendInMs)));
    fields.blendOutMs = static_cast<u32>(args.Number("blend_out_ms", static_cast<f32>(fields.blendOutMs)));
    fields.frequency = static_cast<u32>(args.Number("frequency", static_cast<f32>(fields.frequency)));
    fields.replayStart = static_cast<u32>(args.Number("replay_start", static_cast<f32>(fields.replayStart)));
    fields.replayEnd = static_cast<u32>(args.Number("replay_end", static_cast<f32>(fields.replayEnd)));
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = SetClipSc2Fields(session.Document(), session.ModelIndex(), clip, fields);
    const bool changed = !edit.empty();
    if (changed)
        session.Commit(std::move(edit));
    CommandResult result;
    result.data = ClipSummary(session, clip);
    result.text = changed ? "Set the clip's StarCraft II sequence fields." : "Nothing changed.";
    return result;
}

/// Warcraft III's one blend time, set on every animation of the model.
CommandResult ModelBlend(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const f32 ms = args.Number("ms", static_cast<f32>(wem::kDefaultClipBlendMs));
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = SetModelBlend(session.Document(), session.ModelIndex(), static_cast<u32>(std::lround(ms)));
    const bool changed = !edit.empty();
    if (changed)
        session.Commit(std::move(edit));
    CommandResult result;
    result.data = json::Value::object();
    result.data.set("blend_ms", Num(wem::ModelBlendIn(session.Document(), session.ModelIndex())));
    result.text = changed ? "Every animation blends in over " + std::to_string(std::lround(ms)) + " ms."
                          : "Nothing changed.";
    return result;
}

CommandResult ClipDuplicate(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const std::string name = args.String("name");
    if (!args.Ok())
        return args.Failed();
    if (name.empty())
        return CommandResult::Fail("name is required for the copy.");
    ClipAddEdit add = DuplicateClip(session.Document(), session.ModelIndex(), clip, name);
    if (add.empty())
        return CommandResult::Fail("A global loop cannot be duplicated: its channels would run on a second clock.");
    session.Commit(std::move(add));
    const u32 copy = static_cast<u32>(session.Document().clips.size() - 1);
    CommandResult result;
    result.data = ClipSummary(session, copy);
    result.text = "Duplicated the clip as '" + session.Handles().HandleOf(HandleKind::Clip, copy) + "'.";
    return result;
}

CommandResult ClipSwap(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 with = args.Handle(HandleKind::Clip, "with");
    if (!args.Ok())
        return args.Failed();
    const std::string a = session.Handles().HandleOf(HandleKind::Clip, clip);
    const std::string b = session.Handles().HandleOf(HandleKind::Clip, with);
    AnimEdit edit = SwapClips(session.Document(), session.ModelIndex(), clip, with);
    if (edit.empty())
        return CommandResult::Fail("Refused: swap two different clips of this model, both animations or both global "
                                   "loops.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "'" + a + "' and '" + b + "' swapped what they play; each kept its name. What names a clip by "
                  "slot stays with the slot: an animation set's tags, a test pose's base, a bake's Comes from.";
    return result;
}

CommandResult ClipMove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 to = static_cast<u32>(args.Number("to", 0.0f));
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    // Named before the move, while the handles still match the document.
    const std::string name = session.Handles().HandleOf(HandleKind::Clip, clip);
    // Among its kind: the animations, or the global loops.
    const bool loop = wem::IsGlobalLoop(document.clips[clip]);
    const TimelineClips listed = ListTimelineClips(document, session.ModelIndex());
    std::vector<u32> kind = loop ? listed.globalLoops : listed.animations;
    std::erase(kind, clip);
    const usize place = std::min<usize>(to, kind.size());
    kind.insert(kind.begin() + static_cast<std::ptrdiff_t>(place), clip);
    std::vector<u32> order = loop ? listed.animations : kind;
    const std::vector<u32>& tail = loop ? kind : listed.globalLoops;
    order.insert(order.end(), tail.begin(), tail.end());
    ClipOrderEdit edit = ReorderClips(document, session.ModelIndex(), order);
    CommandResult result;
    if (edit.empty()) {
        result.data = ClipSummary(session, clip);
        result.text = "'" + name + "' is already at place " + std::to_string(place) + ".";
        return result;
    }
    const u32 moved = edit.remap[clip];
    session.Commit(std::move(edit));
    result.data = ClipSummary(session, moved);
    result.data.set("place", Num(static_cast<f64>(place)));
    result.text = "Moved '" + name + "' to place " + std::to_string(place) + " of " + std::to_string(kind.size()) +
                  (loop ? " global loops" : " animations") + "; every export writes them in this order.";
    return result;
}

CommandResult ClipReverse(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = ReverseClip(session.Document(), session.ModelIndex(), clip);
    if (!edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.data = ClipSummary(session, clip);
    result.text = edit.empty() ? "Nothing to reverse." : "Reversed the clip.";
    return result;
}

CommandResult ClipRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    if (!args.Ok())
        return args.Failed();
    const std::string name = session.Handles().HandleOf(HandleKind::Clip, clip);
    ClipRemoveEdit remove = RemoveClip(session.Document(), session.ModelIndex(), clip);
    if (remove.empty())
        return CommandResult::Fail("The clip could not be removed.");
    session.Commit(std::move(remove));
    CommandResult result;
    result.text = "Removed clip '" + name + "'; the channels it keyed stay.";
    return result;
}

CommandResult KeySet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    const std::optional<Vector3f> translate = args.Vec3("translate");
    const std::optional<Quaternion> rotate = args.Rotation("rotate");
    const std::optional<Vector3f> scale = args.Vec3("scale");
    if (!args.Ok())
        return args.Failed();
    if (!translate && !rotate && !scale)
        return CommandResult::Fail("Give translate, rotate or scale.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Clip& c = document.clips[clip];
    if (ms > Ms(c.duration))
        return CommandResult::Fail("ms " + std::to_string(ms) + " is past the clip's end (" +
                                   std::to_string(Ms(c.duration)) + " ms); clip_duration lengthens it.");

    struct Write {
        u8 kind;
        std::vector<u8> value;
        geom::AttrType type;
    };
    std::vector<Write> writes;
    if (translate)
        writes.push_back({kTrsTranslation, Bytes(*translate), geom::AttrType::F32x3});
    if (rotate)
        writes.push_back({kTrsRotation, Bytes(*rotate), geom::AttrType::Quat});
    if (scale)
        writes.push_back({kTrsScale, Bytes(*scale), geom::AttrType::F32x3});
    std::vector<u32> clips{clip};
    for (const Write& w : writes) {
        const KeyGate gate = CanKey(document, model, clip, node, w.kind);
        if (!gate.ok())
            return CommandResult::Fail(std::string("Cannot key that: ") + RefusalText(gate.refusal) + ".");
        for (const u32 other : ClipsForTrack(document, model, clip, TrsTarget(node, w.kind), w.type))
            if (std::find(clips.begin(), clips.end(), other) == clips.end())
                clips.push_back(other);
    }
    // What the track shows now, which a first key away from 0 holds at 0.
    PoseTime when;
    when.clip = clip;
    when.ms = ms;
    const NodePose pose = PoseNodes(document, model, when, {}, /*constrain=*/false);
    const AnimCapture capture = CaptureClips(document, model, clips);
    for (const Write& w : writes) {
        const std::vector<u8> before = w.kind == kTrsRotation ? Bytes(pose.r[node])
                                       : w.kind == kTrsScale  ? Bytes(pose.s[node])
                                                              : Bytes(pose.t[node]);
        WriteKey(document, model, clip, node, w.kind, ms, w.value, before);
    }
    AnimEdit edit = DiffClips(document, model, capture);
    CommandResult result;
    if (!edit.empty())
        session.Commit(std::move(edit));
    result.text = "Keyed '" + session.Handles().HandleOf(HandleKind::Node, node) + "' at " + std::to_string(ms) +
                  " ms of '" + session.Handles().HandleOf(HandleKind::Clip, clip) + "'.";
    result.data.set("node", Str(session.Handles().HandleOf(HandleKind::Node, node)));
    result.data.set("ms", Num(ms));
    return result;
}

/// The keys a command names: a node's channels (`translate`, `rotate`,
/// `scale`; all three by default) at the given times, or everywhere.
std::vector<KeyRef> NamedKeys(Args& args, const EditSession& session, u32 clip, u32 node) {
    std::vector<KeyRef> keys;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    std::vector<u8> kinds;
    if (const json::Value* list = args.Raw("channels"); list && list->isArray()) {
        for (usize i = 0; i < list->size(); ++i) {
            const std::string& name = list->at(i).asString();
            kinds.push_back(name == "rotate" ? kTrsRotation : name == "scale" ? kTrsScale : kTrsTranslation);
        }
    } else {
        kinds = {kTrsTranslation, kTrsRotation, kTrsScale};
    }
    std::vector<u32> times;
    if (const json::Value* list = args.Raw("ms"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i)
            times.push_back(list->at(i).asU32());
    for (const u8 kind : kinds) {
        const wem::AnimChannel* channel = TrsChannel(model, node, kind);
        if (!channel)
            continue;
        for (const wem::SubTrackContainer& container : document.clips[clip].containers)
            if (const wem::SubTrack* track = container.find(channel->id))
                for (const f32 t : track->times) {
                    const u32 at = Ms(t);
                    if (times.empty() || std::find(times.begin(), times.end(), at) != times.end())
                        keys.push_back({channel->id, at});
                }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

CommandResult KeyErase(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok())
        return args.Failed();
    const std::vector<KeyRef> keys = NamedKeys(args, session, clip, node);
    if (keys.empty())
        return CommandResult::Fail("No key of that node matches in that clip (ms and channels narrow it); "
                                   "scene_query {kind: tracks, clip, fields: [node, channel, times_ms]} lists them.");
    AnimEdit edit = EraseKeys(session.Document(), session.ModelIndex(), clip, keys);
    if (!edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Erased " + std::to_string(keys.size()) + " key(s).";
    return result;
}

CommandResult KeysSmooth(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok())
        return args.Failed();
    const std::vector<KeyRef> keys = NamedKeys(args, session, clip, node);
    if (keys.empty())
        return CommandResult::Fail("No key of that node matches in that clip (ms and channels narrow it); "
                                   "scene_query {kind: tracks, clip, fields: [node, channel, times_ms]} lists them.");
    AnimEdit edit = SmoothKeys(session.Document(), session.ModelIndex(), clip, std::span<const KeyRef>(keys));
    if (!edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.text = edit.empty() ? "Those keys are smooth already." : "Smoothed " + std::to_string(keys.size()) + " key(s).";
    return result;
}

CommandResult KeyInterpolation(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = args.Has("clip") ? ModelClip(args, session) : wem::kInvalidIndex;
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::string channelName = args.String("channel", "rotate");
    const Controller to = args.Enum("interpolation",
                                    {{"step", Controller::Step},
                                     {"linear", Controller::Linear},
                                     {"hermite", Controller::Hermite},
                                     {"tcb", Controller::Tcb},
                                     {"bezier", Controller::Bezier}},
                                    Controller::Linear);
    if (!args.Ok())
        return args.Failed();
    const u8 kind = channelName == "translate" ? kTrsTranslation : channelName == "scale" ? kTrsScale : kTrsRotation;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::AnimChannel* channel = TrsChannel(model, node, kind);
    if (!channel)
        return CommandResult::Fail("That node's " + channelName + " is not animated; key_set it first.");
    AnimEdit edit = clip == wem::kInvalidIndex
                        ? SetController(session.Document(), session.ModelIndex(), channel->id, to)
                        : SetTrackController(session.Document(), session.ModelIndex(), channel->id, clip, to);
    if (edit.empty())
        return CommandResult::Fail("That interpolation is refused for this channel (Warcraft III rotations take "
                                   "no Bezier), or it is already set, or the clip does not key it.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = clip == wem::kInvalidIndex ? "Set the interpolation in every clip that keys it."
                                             : "Set the interpolation in that clip.";
    return result;
}

// ---- Any animated channel (MCP_NEXT_PLAN.md 5.2) ------------------------------------------

/// The track "target" names, as scene_query {kind: tracks} lists it: {node,
/// channel}, {material, layer?, profile?, channel}, {mesh, section?, channel}
/// or {physics: id, channel}. A listed kind (or target) and sub are taken too.
std::optional<TrackRow> TrackArg(Args& args, const EditSession& session) {
    const json::Value* given = args.Raw("target");
    if (!given || !given->isObject()) {
        args.Fail("target is required: {node, channel}, {material, layer, channel}, {mesh, section, channel} or "
                  "{physics, channel}, as scene_query {kind: tracks} lists them");
        return std::nullopt;
    }
    Args in(*given, session);
    wem::TrackTarget target;
    if (in.Has("node")) {
        target.node = in.Handle(HandleKind::Node, "node");
    } else if (in.Has("material")) {
        target.kind = wem::TrackTarget::Kind::MaterialLayer;
        target.material.slot = in.Handle(HandleKind::Material, "material");
        target.material.profile = in.Enum("profile",
                                          {{"wc3_reforged", wem::ProfileId::Wc3Reforged},
                                           {"wc3_definitive", wem::ProfileId::Wc3Definitive},
                                           {"wc3_classic", wem::ProfileId::Wc3Classic}},
                                          session.Profile());
        target.sub = static_cast<u32>(in.Number("layer", 0.0f));
    } else if (in.Has("mesh")) {
        target.kind = wem::TrackTarget::Kind::Section;
        target.mesh = in.Handle(HandleKind::Mesh, "mesh");
        target.sub = static_cast<u32>(in.Number("section", 0.0f));
    } else if (in.Has("physics")) {
        target.kind = wem::TrackTarget::Kind::Physics;
        target.sub = static_cast<u32>(in.Number("physics", 0.0f));
    } else {
        in.Fail("target names a node, a material, a mesh or a physics record");
    }
    std::string why;
    const json::Value* kind = given->find("kind") ? given->find("kind") : given->find("target");
    if (kind && in.Ok() && !reflect_json::EnumFromJson(*kind, target.kind, why))
        in.Fail("target.kind " + why);
    if (const json::Value* sub = given->find("sub"); sub && sub->isNumber())
        target.sub = sub->asU32();
    const json::Value* channel = given->find("channel");
    if (!channel)
        in.Fail("target.channel is required: translation, rotation, scale, visibility, alpha, color, ...");
    else if (in.Ok() && !reflect_json::EnumFromJson(*channel, target.channel, why))
        in.Fail("target.channel " + why);
    if (!in.Ok()) {
        args.Fail(in.Error());
        return std::nullopt;
    }
    if (IsEventsTarget(target)) {
        args.Fail("events are event_add's, event_move's and event_remove's");
        return std::nullopt;
    }
    std::optional<TrackRow> row = RowOf(session.Document(), session.ModelIndex(), target);
    if (!row)
        args.Fail("that target has no such track: a node keys the channels its kind has, a material layer its "
                  "colour, alpha and texture, a section its colour and alpha");
    return row;
}

/// The value type a track's keys hold: its channel's, else what it would be made.
geom::AttrType TypeOf(const EditSession& session, const TrackRow& row) {
    const wem::AnimChannel* channel = FindChannel(session.Document().models[session.ModelIndex()], row.target);
    return channel ? channel->valueType : row.type;
}

/// @p key's value as @p type's bytes: a number, an array of the type's
/// numbers, degrees or a quaternion for a rotation, a boolean.
std::optional<std::vector<u8>> ValueArg(Args& args, std::string_view key, geom::AttrType type) {
    if (type == geom::AttrType::Quat) {
        const std::optional<Quaternion> q = args.Rotation(key);
        if (!q)
            args.Fail(std::string(key) + " takes a rotation: [x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}");
        return q ? std::optional<std::vector<u8>>(Bytes(*q)) : std::nullopt;
    }
    const json::Value* v = args.Raw(key);
    const u32 lanes = geom::AttrTypeComponents(type);
    std::vector<f64> numbers;
    if (v && v->isNumber())
        numbers.push_back(v->asNumber());
    else if (v && v->isBool())
        numbers.push_back(v->asBool() ? 1.0 : 0.0);
    else if (v && v->isArray())
        for (usize i = 0; i < v->size(); ++i)
            if (v->at(i).isNumber())
                numbers.push_back(v->at(i).asNumber());
    if (numbers.size() != lanes) {
        args.Fail(std::string(key) + " takes " + (lanes == 1 ? std::string("a number") : std::to_string(lanes) + " numbers") +
                  " for this track");
        return std::nullopt;
    }
    std::vector<u8> out(geom::AttrTypeSize(type));
    const u32 lane = static_cast<u32>(out.size()) / lanes;
    for (u32 k = 0; k < lanes; ++k) {
        const f64 n = numbers[k];
        u8* at = out.data() + k * lane;
        switch (type) {
        case geom::AttrType::U8x4:
        case geom::AttrType::Bool:
            *at = static_cast<u8>(std::clamp(std::lround(n), 0l, 255l));
            break;
        case geom::AttrType::U16: {
            const u16 x = static_cast<u16>(std::clamp<f64>(std::round(n), 0.0, 65535.0));
            std::memcpy(at, &x, sizeof(x));
            break;
        }
        case geom::AttrType::U32:
        case geom::AttrType::U32x4: {
            const u32 x = static_cast<u32>(std::clamp<f64>(std::round(n), 0.0, 4294967295.0));
            std::memcpy(at, &x, sizeof(x));
            break;
        }
        case geom::AttrType::I32: {
            const i32 x = static_cast<i32>(std::clamp<f64>(std::round(n), -2147483648.0, 2147483647.0));
            std::memcpy(at, &x, sizeof(x));
            break;
        }
        default: {
            const f32 x = static_cast<f32>(n);
            std::memcpy(at, &x, sizeof(x));
            break;
        }
        }
    }
    return out;
}

/// `value` as a key of @p row holds it. A layer's texture is named as
/// everything else names one, by its handle; a number is its index in the
/// table, which has to hold it.
std::optional<std::vector<u8>> TrackValueArg(Args& args, const EditSession& session, const TrackRow& row,
                                             geom::AttrType type) {
    const bool texture = IsTextureTrack(row.target, type);
    if (const json::Value* named = args.Raw("value"); texture && named && named->isString()) {
        const u32 handle = args.Handle(HandleKind::Texture, "value");
        return args.Ok() ? std::optional<std::vector<u8>>(Bytes(handle)) : std::nullopt;
    }
    std::optional<std::vector<u8>> value = ValueArg(args, "value", type);
    if (value && texture) {
        u32 index = 0;
        std::memcpy(&index, value->data(), sizeof(index));
        const usize textures = session.Document().textures.size();
        if (index >= textures)
            args.Fail("value " + std::to_string(index) + " is past the document's " + std::to_string(textures) +
                      " texture(s); a texture's handle names it");
    }
    return value;
}

/// The keys a key command names in @p clip: one track's (target), or a node's
/// channels (node, channels), at the times ms lists or all of them.
std::vector<KeyRef> KeysArg(Args& args, const EditSession& session, u32 clip) {
    std::vector<KeyRef> keys;
    if (!args.Has("target")) {
        const u32 node = args.Handle(HandleKind::Node, "node");
        if (!args.Ok())
            return keys;
        keys = NamedKeys(args, session, clip, node);
    } else if (const std::optional<TrackRow> row = TrackArg(args, session)) {
        const wem::AnimChannel* channel = FindChannel(session.Document().models[session.ModelIndex()], row->target);
        std::vector<u32> times;
        if (const json::Value* list = args.Raw("ms"); list && list->isArray())
            for (usize i = 0; i < list->size(); ++i)
                times.push_back(list->at(i).asU32());
        if (channel)
            for (const u32 ms : KeyTimes(session.Document(), clip, channel->id))
                if (times.empty() || std::find(times.begin(), times.end(), ms) != times.end())
                    keys.push_back({channel->id, ms});
    }
    if (args.Ok() && keys.empty())
        args.Fail("No key matches in that clip (ms narrows it); scene_query {kind: tracks, clip, fields: [node, "
                  "target, sub, channel, times_ms]} lists them");
    return keys;
}

/// Every component of each key, as a curve window's whole-key selection.
std::vector<CurveKeyRef> WholeKeys(const EditSession& session, std::span<const KeyRef> keys) {
    std::vector<CurveKeyRef> refs;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const KeyRef& key : keys) {
        const wem::AnimChannel* channel = model.animChannels.find(key.channel);
        const u32 components = channel ? CurveComponents(channel->valueType) : 1u;
        refs.push_back({key, static_cast<u8>((1u << components) - 1u)});
    }
    return refs;
}

CommandResult Committed(EditSession& session, AnimEdit edit, std::string done, std::string why) {
    if (!session.Commit(std::move(edit)))
        return CommandResult::Fail(std::move(why));
    CommandResult result;
    result.text = std::move(done);
    return result;
}

Controller ControllerArg(Args& args, std::string_view key) {
    return args.Enum(key,
                     {{"step", Controller::Step},
                      {"linear", Controller::Linear},
                      {"hermite", Controller::Hermite},
                      {"tcb", Controller::Tcb},
                      {"bezier", Controller::Bezier}},
                     Controller::None);
}

CommandResult TrackKey(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    const std::optional<TrackRow> row = TrackArg(args, session);
    if (!args.Ok())
        return args.Failed();
    const geom::AttrType type = TypeOf(session, *row);
    wem::Document& document = session.Document();
    const std::optional<std::vector<u8>> value = TrackValueArg(args, session, *row, type);
    if (!args.Ok())
        return args.Failed();
    const u32 model = session.ModelIndex();
    if (ms > Ms(document.clips[clip].duration))
        return CommandResult::Fail("ms " + std::to_string(ms) + " is past the clip's end (" +
                                   std::to_string(Ms(document.clips[clip].duration)) + " ms).");
    const KeyGate gate = CanKeyTrack(document, model, clip, row->target);
    if (!gate.ok())
        return CommandResult::Fail(std::string("Cannot key that: ") + RefusalText(gate.refusal) + ".");
    const wem::AnimChannel* channel = FindChannel(document.models[model], row->target);
    const std::vector<u8> before = channel ? SampleChannel(document, model, *channel, PoseTime{clip, ms, static_cast<i32>(ms)})
                                           : RestValue(document, model, *row);
    const AnimCapture capture = CaptureClips(document, model, ClipsForTrack(document, model, clip, row->target, type));
    WriteTrackKey(document, model, clip, row->target, type, ms, *value, before, args.Bool("on_curve", false));
    return Committed(session, DiffClips(document, model, capture),
                     "Keyed the track at " + std::to_string(ms) + " ms of '" +
                         session.Handles().HandleOf(HandleKind::Clip, clip) + "'.",
                     "Nothing changed: the track holds that value there already.");
}

CommandResult TrackErase(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const std::vector<KeyRef> keys = args.Ok() ? KeysArg(args, session, clip) : std::vector<KeyRef>{};
    if (!args.Ok())
        return args.Failed();
    return Committed(session, EraseKeys(session.Document(), session.ModelIndex(), clip, keys),
                     "Erased " + std::to_string(keys.size()) + " key(s).", "Nothing was erased.");
}

CommandResult TrackAnimate(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const Controller to = ControllerArg(args, "controller");
    const std::optional<TrackRow> row = TrackArg(args, session);
    if (!args.Ok())
        return args.Failed();
    if (to == Controller::None)
        return CommandResult::Fail("controller is required: step, linear, hermite, tcb or bezier.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const geom::AttrType type = TypeOf(session, *row);
    if (!ControllerAllowed(to, row->target, type))
        return CommandResult::Fail("That interpolation is refused for this track (a rotation takes no Bezier; a flag "
                                   "or an index only steps; a soft body's track takes no tangents).");
    AnimEdit edit = AnimateTrack(document, model, clip, row->target, type, to);
    if (edit.empty())
        if (const wem::AnimChannel* channel = FindChannel(document.models[model], row->target))
            edit = PickController(document, model, channel->id, clip, to);
    return Committed(session, std::move(edit), "The track is animated, its keys interpolated that way.",
                     "Nothing changed: the track is animated that way already, or its clock is another clip's.");
}

CommandResult TrackDefault(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string named = args.String("name_contains");
    const bool replace = args.Bool("replace", false);
    const std::optional<TrackRow> row = TrackArg(args, session);
    if (!args.Ok())
        return args.Failed();
    const geom::AttrType type = TypeOf(session, *row);
    const std::optional<std::vector<u8>> value = TrackValueArg(args, session, *row, type);
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> clips = AnimationsNamed(document, model, named);
    if (clips.empty())
        return CommandResult::Fail(named.empty() ? "The model has no animation."
                                                 : "No animation's name contains '" + named + "'.");
    const KeyGate gate = CanKeyTrack(document, model, clips.front(), row->target);
    if (!gate.ok())
        return CommandResult::Fail(std::string("Cannot key that: ") + RefusalText(gate.refusal) + ".");
    const wem::TrackTarget targets[] = {row->target};
    const DefaultEffect effect = PreviewTrackDefault(document, model, clips, targets, replace);
    if (effect.set == 0)
        return CommandResult::Fail("Every animation named animates the track already and keeps its keys; "
                                   "replace: true replaces them.");
    const u32 kept = replace ? 0u : effect.animated;
    return Committed(session, SetTrackDefault(document, model, clips, targets, type, *value, replace),
                     "The track holds the value through " + std::to_string(effect.set) + " animation(s)" +
                         (kept != 0 ? "; " + std::to_string(kept) + " animate it and keep their keys (replace: true "
                                                                     "replaces them)"
                                    : std::string()) +
                         ".",
                     "Nothing changed: those animations hold that value already.");
}

CommandResult TrackClear(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const bool one = args.Has("clip");
    const bool named = args.Has("name_contains");
    const u32 clip = one ? ModelClip(args, session) : wem::kInvalidIndex;
    const std::string token = args.String("name_contains");
    const std::optional<TrackRow> row = TrackArg(args, session);
    if (!args.Ok())
        return args.Failed();
    if (one && named)
        return CommandResult::Fail("clip and name_contains each say where: give one, or neither for every clip.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> clips = one     ? std::vector<u32>{clip}
                                   : named ? AnimationsNamed(document, model, token)
                                           : ListTimelineClips(document, model).all();
    if (named && clips.empty())
        return CommandResult::Fail("No animation's name contains '" + token + "'.");
    const wem::TrackTarget targets[] = {row->target};
    const ClearEffect effect = PreviewClearTracks(document, model, clips, targets);
    if (effect.keys == 0)
        return CommandResult::Fail("The track has no key there.");
    return Committed(session, ClearTracks(document, model, clips, targets),
                     "Erased the track's " + std::to_string(effect.keys) + " key(s) in " +
                         std::to_string(effect.clips) + " clip(s).",
                     "Nothing was erased.");
}

CommandResult KeyTangents(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    const std::optional<TrackRow> row = TrackArg(args, session);
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::AnimChannel* channel = FindChannel(document.models[model], row->target);
    if (!channel)
        return CommandResult::Fail("Nothing keys that track.");
    const std::optional<std::vector<u8>> in = ValueArg(args, "in", channel->valueType);
    const std::optional<std::vector<u8>> out = ValueArg(args, "out", channel->valueType);
    if (!args.Ok())
        return args.Failed();
    const AnimCapture capture = CaptureClips(document, model, {clip});
    if (!WriteKeyTangents(document, model, clip, KeyRef{channel->id, ms}, *in, *out))
        return CommandResult::Fail("No tangents there: a key's tangents are a Hermite or Bezier track's, and a "
                                   "rotation's are not set by hand (track_animate sets the interpolation).");
    return Committed(session, DiffClips(document, model, capture), "Set the key's tangents.",
                     "Nothing changed: the key has those tangents.");
}

CommandResult KeyTcb(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    const Vector3f tcb{args.Number("tension", 0.0f), args.Number("continuity", 0.0f), args.Number("bias", 0.0f)};
    const std::optional<TrackRow> row = TrackArg(args, session);
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::AnimChannel* channel = FindChannel(document.models[model], row->target);
    if (!channel)
        return CommandResult::Fail("Nothing keys that track.");
    const AnimCapture capture = CaptureClips(document, model, {clip});
    if (!WriteKeyTcb(document, model, clip, KeyRef{channel->id, ms}, tcb))
        return CommandResult::Fail("No TCB key there: the track is not TCB (track_animate sets it), or no key is at "
                                   "that time.");
    return Committed(session, DiffClips(document, model, capture), "Set the key's tension, continuity and bias.",
                     "Nothing changed: the key has those already.");
}

CommandResult KeysMove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const i32 by = static_cast<i32>(std::lround(args.Number("by_ms", 0.0f)));
    const bool copy = args.Bool("copy", false);
    const std::vector<KeyRef> keys = args.Ok() ? KeysArg(args, session, clip) : std::vector<KeyRef>{};
    if (!args.Ok())
        return args.Failed();
    if (by == 0)
        return CommandResult::Fail("by_ms is the move, in ms: not 0.");
    return Committed(session, MoveKeys(session.Document(), session.ModelIndex(), clip, keys, by, copy),
                     (copy ? "Copied " : "Moved ") + std::to_string(keys.size()) + " key(s) by " + std::to_string(by) +
                         " ms; a key landing on another replaces it.",
                     "Nothing moved: the keys are at the clip's edge.");
}

CommandResult KeysCopy(CommandContext& context, const json::Value& json) {
    const EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    std::vector<KeyRef> keys;
    std::vector<EventRef> events;
    if (args.Ok() && args.Has("nodes")) {
        const bool withEvents = args.Bool("events", false);
        for (const u32 node : args.Handles(HandleKind::Node, "nodes")) {
            const std::vector<KeyRef> own = NamedKeys(args, session, clip, node);
            keys.insert(keys.end(), own.begin(), own.end());
            if (withEvents)
                for (const u32 ms : EventTimes(session.Document(), clip, node))
                    events.push_back({node, ms});
        }
    } else if (args.Ok()) {
        keys = KeysArg(args, session, clip);
    }
    if (!args.Ok())
        return args.Failed();
    KeyClipboard copied = CopyKeysToClipboard(session.Document(), session.ModelIndex(), clip, keys, events,
                                              session.Serial());
    if (copied.empty())
        return CommandResult::Fail("Nothing was copied: no key of those matches in that clip. scene_query {kind: "
                                   "tracks, clip, fields: [node, channel, times_ms]} lists them.");
    CommandResult result;
    result.text = "Copied " + std::to_string(copied.Count()) + " key(s) of " + std::to_string(copied.tracks.size()) +
                  " track(s). keys_paste puts them in this document or another one.";
    result.data.set("keys", Num(copied.Count()));
    result.data.set("tracks", Num(copied.tracks.size()));
    SharedKeyClipboard() = std::move(copied);
    return result;
}

CommandResult KeysPaste(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    const std::vector<u32> nodes = args.Has("nodes") ? args.Handles(HandleKind::Node, "nodes") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    KeyPasteOutcome pasted = PasteKeys(session.Document(), session.ModelIndex(), clip, ms, SharedKeyClipboard(),
                                       {session.Serial(), nodes, {}, 0});
    switch (pasted.refusal) {
    case KeyPasteRefusal::None:
        break;
    case KeyPasteRefusal::Empty:
        return CommandResult::Fail("Nothing to paste: keys_copy puts keys on the clipboard first.");
    case KeyPasteRefusal::NoClip:
        return CommandResult::Fail("There is no such clip in this model.");
    case KeyPasteRefusal::Rig:
        return CommandResult::Fail("Not pasted: the clipboard's model and this one store their bones another way. "
                                   "The Workshop's Anim Transfer carries motion between such models.");
    case KeyPasteRefusal::NoTrack:
        return CommandResult::Fail("Not pasted: no node here has the name of the one copied, or it is of another "
                                   "kind. Name the nodes to paste one node's keys onto.");
    case KeyPasteRefusal::Clock:
        return CommandResult::Fail("Not pasted: a track plays either in a global loop or in the animations, and these "
                                   "play in the other one.");
    case KeyPasteRefusal::Past:
        return CommandResult::Fail("Not pasted: every key lands past the clip's end; paste earlier, or lengthen it "
                                   "with clip_edit.");
    }
    const u32 count = pasted.Count();
    std::string done = "Pasted " + std::to_string(count) + " key(s) from " + std::to_string(ms) + " ms.";
    if (pasted.past != 0)
        done += " " + std::to_string(pasted.past) + " fell past the clip's end and were left out.";
    if (pasted.unplaced != 0)
        done += " " + std::to_string(pasted.unplaced) + " had no track here to go on.";
    CommandResult result = Committed(session, std::move(pasted.edit), std::move(done),
                                     "Nothing changed: those keys are there already.");
    if (result.ok) {
        result.data.set("keys", Num(count));
        result.data.set("past_end", Num(pasted.past));
        result.data.set("unplaced", Num(pasted.unplaced));
    }
    return result;
}

CommandResult KeysScale(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const bool values = args.String("what", "time") == "value";
    const f32 factor = args.Number("factor", 1.0f);
    const i32 pivot = static_cast<i32>(std::lround(args.Number("pivot_ms", 0.0f)));
    const std::vector<KeyRef> keys = args.Ok() ? KeysArg(args, session, clip) : std::vector<KeyRef>{};
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const AnimCapture capture = CaptureClips(document, model, {clip});
    std::vector<KeyMove> moves;
    if (values)
        ScaleKeyValues(document, model, clip, WholeKeys(session, keys), factor);
    else
        moves = ScaleKeyTimes(document, model, clip, keys, pivot, factor);
    AnimEdit edit = DiffClips(document, model, capture);
    if (!edit.empty())
        edit.moved = std::move(moves);
    return Committed(session, std::move(edit),
                     (values ? "Scaled the keys' values by " : "Scaled the keys' times about the pivot by ") +
                         std::to_string(factor) + ".",
                     "Nothing changed.");
}

CommandResult KeysShape(CommandContext& context, const json::Value& json, bool flat) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const std::vector<KeyRef> keys = args.Ok() ? KeysArg(args, session, clip) : std::vector<KeyRef>{};
    if (!args.Ok())
        return args.Failed();
    const std::vector<CurveKeyRef> refs = WholeKeys(session, keys);
    AnimEdit edit = flat ? FlattenKeys(session.Document(), session.ModelIndex(), clip, refs)
                         : LinearizeKeys(session.Document(), session.ModelIndex(), clip, refs);
    return Committed(session, std::move(edit), flat ? "Flattened the keys' tangents." : "Pointed the keys' tangents at their neighbours.",
                     "Nothing changed: only a Hermite or Bezier track's keys have tangents, and these are so already.");
}

// ---- Clips and events (5.3) --------------------------------------------------------------

u32 OtherClip(Args& args, const EditSession& session, std::string_view key) {
    const u32 clip = args.Handle(HandleKind::Clip, key);
    if (clip != wem::kInvalidIndex && session.Document().clips[clip].model != session.ModelIndex())
        args.Fail(std::string(key) + " '" + session.Handles().HandleOf(HandleKind::Clip, clip) + "' drives another model");
    return clip;
}

CommandResult ClipFromPose(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    NewClip spec;
    spec.name = args.String("name");
    spec.duration = args.Number("duration_ms", 1000.0f) / 1000.0f;
    spec.looping = args.Bool("looping", true);
    const u32 from = OtherClip(args, session, "from_clip");
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    if (!args.Ok())
        return args.Failed();
    if (spec.name.empty())
        return CommandResult::Fail("name is required.");
    if (!IsPoseSource(session.Document(), session.ModelIndex(), from))
        return CommandResult::Fail("from_clip must be one of the model's animations, not a global loop.");
    ClipAddEdit add = AddClipFromPose(session.Document(), session.ModelIndex(), spec, from, ms);
    if (add.empty())
        return CommandResult::Fail("The clip could not be added.");
    session.Commit(std::move(add));
    const u32 clip = static_cast<u32>(session.Document().clips.size() - 1);
    CommandResult result;
    result.data = ClipSummary(session, clip);
    result.text = "Added clip '" + session.Handles().HandleOf(HandleKind::Clip, clip) + "', keyed at 0 with the pose at " +
                  std::to_string(ms) + " ms of '" + session.Handles().HandleOf(HandleKind::Clip, from) + "'.";
    return result;
}

CommandResult ClipCopyPose(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 from = OtherClip(args, session, "from_clip");
    const u32 fromMs = static_cast<u32>(args.Number("from_ms", 0.0f));
    // One place, `clip` at `ms`, or each of `to`'s.
    const json::Value* list = args.Raw("to");
    const bool many = list && list->isArray();
    std::vector<KeyPlace> places;
    for (usize i = 0; many && i < list->size(); ++i) {
        Args place(list->at(i), session);
        const u32 clip = ModelClip(place, session);
        if (!place.Ok())
            args.Fail("to: " + place.Error());
        places.push_back({clip, static_cast<u32>(place.Number("ms", 0.0f))});
    }
    if (!many)
        places.push_back({ModelClip(args, session), static_cast<u32>(args.Number("ms", 0.0f))});
    const wem::Model& owner = session.Document().models[session.ModelIndex()];
    std::vector<u32> nodes;
    if (args.Has("nodes")) {
        nodes = args.Handles(HandleKind::Node, "nodes");
    } else {
        for (u32 n = 0; n < owner.nodes.size(); ++n)
            nodes.push_back(n);
    }
    u8 filter = 0;
    if (const json::Value* list = args.Raw("channels"); list && list->isArray()) {
        for (usize i = 0; i < list->size(); ++i) {
            const std::string& name = list->at(i).asString();
            filter |= name == "rotate" ? kTrsRotation : name == "scale" ? kTrsScale : kTrsTranslation;
        }
    } else {
        filter = kTrsAll;
    }
    const bool mirror = args.Bool("mirror", false);
    const MirrorAxis axis = args.Enum("axis", {{"x", MirrorAxis::X}, {"y", MirrorAxis::Y}, {"z", MirrorAxis::Z}},
                                      MirrorAxis::Y);
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const NodePose source = PoseNodes(document, model, SourceTime(document, model, from, fromMs));
    const std::optional<MirrorAxis> mirrored = mirror ? std::optional<MirrorAxis>(axis) : std::nullopt;
    const std::string done = std::string(mirror ? "Mirrored" : "Copied") + " the pose at " + std::to_string(fromMs) + " ms onto ";
    const char* why = "Nothing changed: no named node is animated in from_clip, or the pose is there already.";
    if (many)
        return Committed(session, CopyKeysTo(document, model, places, nodes, filter, source, mirrored, from),
                         done + std::to_string(places.size()) + " places.", why);
    const auto [clip, ms] = places.front();
    const NodePose now = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
    return Committed(session, CreateKeys(document, model, clip, nodes, filter, ms, source, now, mirrored, from),
                     done + std::to_string(ms) + " ms.", why);
}

CommandResult ClipMirror(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const MirrorAxis axis = args.Enum("axis", {{"x", MirrorAxis::X}, {"y", MirrorAxis::Y}, {"z", MirrorAxis::Z}},
                                      MirrorAxis::Y);
    if (!args.Ok())
        return args.Failed();
    const u32 clips[] = {clip};
    return Committed(session, MirrorClips(session.Document(), session.ModelIndex(), clips, axis),
                     "Mirrored the clip: each side's keys are the other's, reflected.",
                     "Nothing changed: no keyed node has a mirror partner.");
}

CommandResult ClipReduce(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> clips;
    if (args.Has("clips")) {
        clips = args.Handles(HandleKind::Clip, "clips");
    } else {
        for (u32 c = 0; c < session.Document().clips.size(); ++c)
            if (session.Document().clips[c].model == session.ModelIndex())
                clips.push_back(c);
    }
    const f32 percent = args.Number("percent", 0.1f);
    if (!args.Ok())
        return args.Failed();
    const u32 model = session.ModelIndex();
    auto reduced = std::make_shared<wem::Document>(session.Document());
    KeyReduceRun run;
    run.height = wem::ModelHeight(reduced->models[model]);
    wem::KeyReduceOptions options;
    options.tolerance = std::max(percent, 0.001f) * 0.01f * run.height;
    options.clips = clips;
    run.report = wem::ReduceKeys(*reduced, model, options);
    run.clips = clips;
    run.reduced = std::move(reduced);
    if (run.report.keysAfter >= run.report.keysBefore)
        return CommandResult::Fail("Nothing to reduce at that tolerance.");
    const u64 before = run.report.keysBefore;
    const u64 after = run.report.keysAfter;
    CommandResult result = Committed(session, ApplyKeyReduction(session.Document(), model, run),
                                     "Reduced the keys from " + std::to_string(before) + " to " +
                                         std::to_string(after) + ", within " + std::to_string(percent) +
                                         "% of the model's height.",
                                     "Nothing to reduce at that tolerance.");
    if (result.ok) {
        result.data.set("keys_before", Num(static_cast<f64>(before)));
        result.data.set("keys_after", Num(static_cast<f64>(after)));
    }
    return result;
}

std::vector<EventRef> EventsArg(Args& args, const EditSession& session, u32 clip, u32 node) {
    std::vector<EventRef> events;
    std::vector<u32> times;
    if (const json::Value* list = args.Raw("ms"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i)
            times.push_back(list->at(i).asU32());
    else if (list && list->isNumber())
        times.push_back(list->asU32());
    for (const u32 ms : EventTimes(session.Document(), clip, node))
        if (times.empty() || std::find(times.begin(), times.end(), ms) != times.end())
            events.push_back({node, ms});
    if (events.empty())
        args.Fail("No event of that node matches in that clip (ms narrows it).");
    return events;
}

CommandResult EventAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    if (!args.Ok())
        return args.Failed();
    const KeyGate gate = CanKeyEvents(session.Document(), session.ModelIndex(), clip, node);
    if (!gate.ok())
        return CommandResult::Fail(std::string("Cannot fire it there: ") + RefusalText(gate.refusal) + ".");
    return Committed(session, AddEvent(session.Document(), session.ModelIndex(), clip, node, ms),
                     "The event fires at " + std::to_string(ms) + " ms.",
                     "Nothing changed: an event of that node is at that time already.");
}

/// The event form's fields (S6.5): a firing's name, option string, value and
/// extra parameter, each given one set.
CommandResult EventSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    if (!args.Ok())
        return args.Failed();
    const EventRef event{node, ms};
    std::optional<EventFields> fields = EventFieldsOf(session.Document(), clip, event);
    if (!fields)
        return CommandResult::Fail("That node does not fire at that time of the clip.");
    if (args.Has("name"))
        fields->name = args.String("name");
    if (args.Has("option"))
        fields->option = args.String("option");
    fields->value = static_cast<u32>(args.Number("value", static_cast<f32>(fields->value)));
    fields->extra = static_cast<u32>(args.Number("extra", static_cast<f32>(fields->extra)));
    if (!args.Ok())
        return args.Failed();
    return Committed(session, SetEventFields(session.Document(), session.ModelIndex(), clip, event, *fields),
                     "Set the event's fields.", "Nothing changed.");
}

CommandResult EventMove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const i32 by = static_cast<i32>(std::lround(args.Number("by_ms", 0.0f)));
    const std::vector<EventRef> events = args.Ok() ? EventsArg(args, session, clip, node) : std::vector<EventRef>{};
    if (!args.Ok())
        return args.Failed();
    return Committed(session, MoveEvents(session.Document(), session.ModelIndex(), clip, events, by),
                     "Moved " + std::to_string(events.size()) + " event(s) by " + std::to_string(by) + " ms.",
                     "Nothing moved: by_ms is 0, or the events are at the clip's edge.");
}

CommandResult EventRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ModelClip(args, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::vector<EventRef> events = args.Ok() ? EventsArg(args, session, clip, node) : std::vector<EventRef>{};
    if (!args.Ok())
        return args.Failed();
    return Committed(session, EraseEvents(session.Document(), session.ModelIndex(), clip, events),
                     "Removed " + std::to_string(events.size()) + " event(s).", "Nothing was removed.");
}

} // namespace

void RegisterAnimCommands(CommandRegistry& r) {
    r.Add("clip_add", "Add an animation (sequence) or a global loop: empty, no keys.",
          R"({"type":"object","properties":{"name":{"type":"string","minLength":1},
            "duration_ms":{"type":"integer","minimum":1,"maximum":600000,"default":1000},
            "looping":{"type":"boolean","default":true},"global":{"type":"boolean","default":false}},
            "required":["name"],"additionalProperties":false})",
          {}, ClipAdd);
    r.Add("clip_rename", "Rename a clip.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"name":{"type":"string","minLength":1}},
            "required":["clip","name"],"additionalProperties":false})",
          {false, false, true, false}, ClipRename);
    r.Add("clip_duration",
          "Set a clip's length. mode stretch scales every key with it; extend keeps the keys' times, and a shorter clip "
          "trims the keys past its end (trim false keeps them, never played); repeat plays the clip again past its "
          "old end, as often as the new length holds. mode defaults to what stretch says.",
          R"({"type":"object","properties":{"clip":{"type":"string"},
            "duration_ms":{"type":"integer","minimum":1,"maximum":600000},"stretch":{"type":"boolean","default":true},
            "mode":{"type":"string","enum":["stretch","extend","repeat"]},
            "trim":{"type":"boolean","default":true}},
            "required":["clip","duration_ms"],"additionalProperties":false})",
          {false, false, true, false}, ClipDuration);
    r.Add("clip_loop", "Make a clip loop or play once.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"looping":{"type":"boolean"}},
            "required":["clip","looping"],"additionalProperties":false})",
          {false, false, true, false}, ClipLoop);
    r.Add("clip_sc2",
          "Set a clip's StarCraft II sequence fields, as the .m3 export writes them: always_global (SEQS 0x2: "
          "started with the model, timed off the world clock), global_in_previewer (SEQS 0x8), blend_ms (the "
          "blend in, SEQS blendTime), blend_out_ms (the preview's fade out; the .m3 has no field for it), "
          "frequency, replay_start and replay_end. Fields left out keep their value.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"always_global":{"type":"boolean"},
            "global_in_previewer":{"type":"boolean"},"blend_ms":{"type":"number","minimum":0},
            "blend_out_ms":{"type":"number","minimum":0},"frequency":{"type":"number","minimum":0},
            "replay_start":{"type":"number","minimum":0},"replay_end":{"type":"number","minimum":0}},
            "required":["clip"],"additionalProperties":false})",
          {false, false, true, false}, ClipSc2);
    r.Add("model_blend",
          "Set the time every switch between the model's animations blends over, in ms: Warcraft III's one "
          ".mdx BlendTime, set on every animation. 0 switches at once.",
          R"({"type":"object","properties":{"ms":{"type":"number","minimum":0,"maximum":60000}},
            "required":["ms"],"additionalProperties":false})",
          {false, false, true, false}, ModelBlend);
    r.Add("clip_duplicate", "Copy a clip, keys and events, under a new name.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"name":{"type":"string","minLength":1}},
            "required":["clip","name"],"additionalProperties":false})",
          {}, ClipDuplicate);
    r.Add("clip_swap", "Swap what two clips play -- keys, events, length, settings -- each keeping its name.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"with":{"type":"string"}},
            "required":["clip","with"],"additionalProperties":false})",
          {}, ClipSwap);
    r.Add("clip_move",
          "Put a clip at a place among the model's animations, or among its global loops for a loop, 0 the "
          "first: the order every export writes them in (the .mdx SEQS and global sequences). A place past the "
          "end is the last.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"to":{"type":"integer","minimum":0}},
            "required":["clip","to"],"additionalProperties":false})",
          {false, false, true, false}, ClipMove);
    r.Add("clip_reverse", "Play a clip backwards: every key at duration minus its time.",
          R"({"type":"object","properties":{"clip":{"type":"string"}},
            "required":["clip"],"additionalProperties":false})",
          {}, ClipReverse);
    r.Add("clip_remove", "Remove a clip; the channels it keyed stay.",
          R"({"type":"object","properties":{"clip":{"type":"string"}},
            "required":["clip"],"additionalProperties":false})",
          {false, true, false, false}, ClipRemove);
    r.Add("key_set", "Key a node's translate, rotate or scale at a time of a clip. The values are the node's "
                     "animation channels: in its parent's frame, about its pivot.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},
            "ms":{"type":"integer","minimum":0},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}."},
            "scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},
            "required":["clip","node","ms"],"additionalProperties":false})",
          {false, false, true, false}, KeySet);
    r.Add("key_erase", "Erase a node's keys in a clip: some channels, some times, or all.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},
            "ms":{"type":"array","items":{"type":"integer","minimum":0}},
            "channels":{"type":"array","items":{"type":"string","enum":["translate","rotate","scale"]}}},
            "required":["clip","node"],"additionalProperties":false})",
          {false, true, true, false}, KeyErase);
    r.Add("keys_smooth", "Smooth a node's keys in a clip (auto tangents).",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},
            "ms":{"type":"array","items":{"type":"integer","minimum":0}},
            "channels":{"type":"array","items":{"type":"string","enum":["translate","rotate","scale"]}}},
            "required":["clip","node"],"additionalProperties":false})",
          {false, false, true, false}, KeysSmooth);
    r.Add("key_interpolation", "Set a node channel's interpolation in every clip that keys it, or in one clip.",
          R"({"type":"object","properties":{"node":{"type":"string"},
            "clip":{"type":"string","description":"Only this clip's keys; every clip's when absent."},
            "channel":{"type":"string","enum":["translate","rotate","scale"],"default":"rotate"},
            "interpolation":{"type":"string","enum":["step","linear","hermite","tcb","bezier"]}},
            "required":["node","interpolation"],"additionalProperties":false})",
          {false, false, true, false}, KeyInterpolation);

    // Any animated channel, clips from poses, and events (MCP_NEXT_PLAN.md 5.2, 5.3).
    const std::string target =
        R"("target":{"type":"object","description":"The track, as scene_query {kind: tracks} lists it: {node, channel}, {material, layer?, profile?, channel}, {mesh, section?, channel} or {physics: id, channel}. channel: translation, rotation, scale, visibility, alpha, color, intensity, uvTranslate, textureIndex, ..."})";
    const std::string pick = target + R"(,"node":{"type":"string","description":"Instead of target: a node's translate, rotate and scale tracks (channels narrows them)."},
            "channels":{"type":"array","items":{"type":"string","enum":["translate","rotate","scale"]}},
            "ms":{"type":"array","items":{"type":"integer","minimum":0},"description":"The keys' times; all of them when absent."})";
    r.Add("track_key",
          "Key any animated track at a time of a clip: a node's visibility, a material layer's alpha or colour, a "
          "light's intensity, a section's alpha, ... The value is the track's: a number, an array, a rotation.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"ms":{"type":"integer","minimum":0},)" + target +
              R"(,"value":{"description":"A number, an array of the track's numbers, a boolean, a rotation ([x,y,z] degrees, {\"quat\":[..]}), or a texture's handle for a layer's textureIndex."},
              "on_curve":{"type":"boolean","default":false,"description":"Insert on the curve as it runs (an exact split) instead of a smooth key."}},
              "required":["clip","ms","target","value"],"additionalProperties":false})",
          {.idempotent = true}, TrackKey);
    r.Add("track_erase", "Erase a track's keys in a clip (or a node's TRS keys): at the times ms lists, or all.",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + pick +
              R"(},"required":["clip"],"additionalProperties":false})",
          {.destructive = true, .idempotent = true}, TrackErase);
    r.Add("track_animate",
          "Animate a track with an interpolation (step, linear, hermite, tcb, bezier): a new track is keyed at 0 with "
          "its rest; a keyed one has its keys converted in every clip (StarCraft II: in this clip).",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + target +
              R"(,"controller":{"type":"string","enum":["step","linear","hermite","tcb","bezier"]}},"required":["clip","target","controller"],"additionalProperties":false})",
          {.idempotent = true}, TrackAnimate);
    r.Add("track_default",
          "Hold one value on a track through every animation, or those whose name contains a word: one key at 0 "
          "in each. Hidden everywhere, then shown in every Alternate, is two calls.",
          R"({"type":"object","properties":{)" + target +
              R"(,"value":{"description":"As track_key's."},
              "name_contains":{"type":"string","description":"Only the animations whose name contains this, case ignored; every animation when absent."},
              "replace":{"type":"boolean","default":false,"description":"Also where an animation's keys change the value: they are replaced by the one key. Off, such an animation is left as it is."}},
              "required":["target","value"],"additionalProperties":false})",
          {.destructive = true, .idempotent = true}, TrackDefault);
    r.Add("track_clear",
          "Erase every key of a track: in every clip, global loops included, which leaves it animated nowhere and "
          "playing its rest; in the animations whose name contains a word; or in one clip.",
          R"({"type":"object","properties":{)" + target +
              R"(,"clip":{"type":"string","description":"Only this clip."},
              "name_contains":{"type":"string","description":"Only the animations whose name contains this, case ignored. Not with clip."}},
              "required":["target"],"additionalProperties":false})",
          {.destructive = true, .idempotent = true}, TrackClear);
    r.Add("key_tangents", "Set a Hermite or Bezier key's in and out tangents (whole values of the track's type).",
          R"({"type":"object","properties":{"clip":{"type":"string"},"ms":{"type":"integer","minimum":0},)" + target +
              R"(,"in":{},"out":{}},"required":["clip","ms","target","in","out"],"additionalProperties":false})",
          {.idempotent = true}, KeyTangents);
    r.Add("key_tcb", "Set a TCB key's tension, continuity and bias, each -1 to 1.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"ms":{"type":"integer","minimum":0},)" + target +
              R"(,"tension":{"type":"number","minimum":-1,"maximum":1},"continuity":{"type":"number","minimum":-1,"maximum":1},
              "bias":{"type":"number","minimum":-1,"maximum":1}},"required":["clip","ms","target"],"additionalProperties":false})",
          {.idempotent = true}, KeyTcb);
    r.Add("keys_move", "Move (or copy) keys of a track or a node by by_ms within their clip; a key landing on another replaces it.",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + pick +
              R"(,"by_ms":{"type":"integer"},"copy":{"type":"boolean","default":false}},"required":["clip","by_ms"],"additionalProperties":false})",
          {}, KeysMove);
    r.Add("keys_copy", "Copy keys onto the keys' clipboard, with their tangents: those of nodes, of one node, or of one "
                       "track (target), all of them or those at ms. The model does not change.",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + pick +
              R"(,"nodes":{"description":"Node handles, in place of node."},
              "events":{"type":"boolean","default":false,"description":"With nodes: their events too."}},
              "required":["clip"],"additionalProperties":false})",
          {true, false, true, false}, KeysCopy);
    r.Add("keys_paste", "Paste the clipboard's keys into a clip, the earliest at ms, in this document or another one. A "
                        "key they land on is replaced and the ones between stay. One node's keys go on each of nodes; "
                        "those of several go on their own nodes, found by name in another model.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"ms":{"type":"integer","minimum":0,"default":0},
              "nodes":{"description":"Node handles to put one node's keys on; the copied node when absent."}},
              "required":["clip"],"additionalProperties":false})",
          {}, KeysPaste);
    r.Add("keys_scale", "Scale keys' times about pivot_ms (what: time) or their values (what: value) by a factor.",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + pick +
              R"(,"what":{"type":"string","enum":["time","value"],"default":"time"},"factor":{"type":"number"},
              "pivot_ms":{"type":"integer","minimum":0,"default":0}},"required":["clip","factor"],"additionalProperties":false})",
          {}, KeysScale);
    r.Add("keys_flatten", "Flatten Hermite or Bezier keys' tangents: each key eases in and out.",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + pick +
              R"(},"required":["clip"],"additionalProperties":false})",
          {.idempotent = true}, [](CommandContext& c, const json::Value& j) { return KeysShape(c, j, true); });
    r.Add("keys_linearize", "Point Hermite or Bezier keys' tangents at their neighbours.",
          R"({"type":"object","properties":{"clip":{"type":"string"},)" + pick +
              R"(},"required":["clip"],"additionalProperties":false})",
          {.idempotent = true}, [](CommandContext& c, const json::Value& j) { return KeysShape(c, j, false); });
    r.Add("clip_from_pose", "Add a clip keyed at 0 with the pose another clip has at a time.",
          R"({"type":"object","properties":{"name":{"type":"string","minLength":1},"from_clip":{"type":"string"},
            "ms":{"type":"integer","minimum":0},"duration_ms":{"type":"integer","minimum":1,"maximum":600000,"default":1000},
            "looping":{"type":"boolean","default":true}},"required":["name","from_clip","ms"],"additionalProperties":false})",
          {}, ClipFromPose);
    r.Add("clip_copy_pose",
          "Key a clip at ms with the pose another (or the same) clip has at from_ms: all nodes or the named ones, "
          "mirrored onto the other side when asked. A global loop gives the channels it runs, an animation the rest. "
          "`to` keys several places at once, in any number of clips, as one undo step.",
          R"({"type":"object","properties":{"from_clip":{"type":"string"},"from_ms":{"type":"integer","minimum":0},
            "clip":{"type":"string"},"ms":{"type":"integer","minimum":0},
            "to":{"type":"array","minItems":1,"maxItems":4096,"items":{"type":"object","properties":{
              "clip":{"type":"string"},"ms":{"type":"integer","minimum":0}},"required":["clip","ms"],
              "additionalProperties":false},"description":"In place of clip and ms. A time past a clip's end is its end."},
            "nodes":{"description":"Node handles; all when absent."},
            "channels":{"type":"array","items":{"type":"string","enum":["translate","rotate","scale"]}},
            "mirror":{"type":"boolean","default":false},"axis":{"type":"string","enum":["x","y","z"],"default":"y"}},
            "required":["from_clip","from_ms"],"additionalProperties":false})",
          {}, ClipCopyPose);
    r.Add("clip_mirror", "Mirror a whole clip across an axis: each side plays what the other did.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"axis":{"type":"string","enum":["x","y","z"],"default":"y"}},
            "required":["clip"],"additionalProperties":false})",
          {}, ClipMirror);
    r.Add("clip_reduce",
          "Reduce clips' keys to the fewest that stay within percent of the model's height (0.1 by default).",
          R"({"type":"object","properties":{"clips":{"description":"Clip handles; all of the model's when absent."},
            "percent":{"type":"number","minimum":0.001,"maximum":10,"default":0.1}},"additionalProperties":false})",
          {}, ClipReduce);
    r.Add("event_add", "Fire an event node at a time of a clip (Warcraft III: a sound, a splat, a spawn).",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},"ms":{"type":"integer","minimum":0}},
            "required":["clip","node","ms"],"additionalProperties":false})",
          {.idempotent = true}, EventAdd);
    r.Add("event_set",
          "Set what an event's firing at ms of a clip hands the game: its name, and on a StarCraft II event its "
          "option string, value and extra parameter. Fields left out keep their value.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},
            "ms":{"type":"integer","minimum":0},"name":{"type":"string"},"option":{"type":"string"},
            "value":{"type":"integer","minimum":0},"extra":{"type":"integer","minimum":0}},
            "required":["clip","node","ms"],"additionalProperties":false})",
          {.idempotent = true}, EventSet);
    r.Add("event_move", "Move an event node's firings in a clip by by_ms (ms narrows which).",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},
            "ms":{"type":"array","items":{"type":"integer","minimum":0}},"by_ms":{"type":"integer"}},
            "required":["clip","node","by_ms"],"additionalProperties":false})",
          {}, EventMove);
    r.Add("event_remove", "Remove an event node's firings in a clip (ms narrows which).",
          R"({"type":"object","properties":{"clip":{"type":"string"},"node":{"type":"string"},
            "ms":{"type":"array","items":{"type":"integer","minimum":0}}},
            "required":["clip","node"],"additionalProperties":false})",
          {.destructive = true, .idempotent = true}, EventRemove);
}

} // namespace whiteout::flakes::edit::commands

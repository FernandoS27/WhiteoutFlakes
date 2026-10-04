// Clips and keys as commands (MCP_SERVER_PLAN.md M1.5): the Animations
// workspace's edits, each one journal entry. A key is written through
// `WriteKey` between `CaptureClips` and `DiffClips` (F13), as a drag is.

#include "edit/commands/command_args.h"

#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <cmath>
#include <cstring>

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
    if (!args.Ok())
        return args.Failed();
    if (seconds <= 0.0f)
        return CommandResult::Fail("duration_ms " + std::to_string(seconds * 1000.0f) + " must be above 0.");
    const DurationEffect effect = PreviewDuration(session.Document(), session.ModelIndex(), clip, seconds, stretch);
    AnimEdit edit = SetClipDuration(session.Document(), session.ModelIndex(), clip, seconds, stretch);
    CommandResult result;
    if (!edit.empty())
        session.Commit(std::move(edit));
    result.data = ClipSummary(session, clip);
    result.data.set("keys_erased", Num(effect.erased));
    result.data.set("keys_merged", Num(effect.merged));
    result.text = "The clip lasts " + std::to_string(Ms(seconds)) + " ms" +
                  (stretch ? ", its keys stretched with it" : ", its keys where they were") + "; " +
                  std::to_string(effect.erased) + " key(s) erased, " + std::to_string(effect.merged) + " merged.";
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
    AnimEdit edit = SetController(session.Document(), session.ModelIndex(), channel->id, to);
    if (edit.empty())
        return CommandResult::Fail("That interpolation is refused for this channel (Warcraft III rotations take "
                                   "no Bezier), or it is already set.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Set the interpolation in every clip that keys it.";
    return result;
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
    r.Add("clip_duration", "Set a clip's length; stretch scales every key with it, otherwise keys keep their times.",
          R"({"type":"object","properties":{"clip":{"type":"string"},
            "duration_ms":{"type":"integer","minimum":1,"maximum":600000},"stretch":{"type":"boolean","default":true}},
            "required":["clip","duration_ms"],"additionalProperties":false})",
          {false, false, true, false}, ClipDuration);
    r.Add("clip_loop", "Make a clip loop or play once.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"looping":{"type":"boolean"}},
            "required":["clip","looping"],"additionalProperties":false})",
          {false, false, true, false}, ClipLoop);
    r.Add("clip_duplicate", "Copy a clip, keys and events, under a new name.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"name":{"type":"string","minLength":1}},
            "required":["clip","name"],"additionalProperties":false})",
          {}, ClipDuplicate);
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
    r.Add("key_interpolation", "Set a node channel's interpolation in every clip that keys it.",
          R"({"type":"object","properties":{"node":{"type":"string"},
            "channel":{"type":"string","enum":["translate","rotate","scale"],"default":"rotate"},
            "interpolation":{"type":"string","enum":["step","linear","hermite","tcb","bezier"]}},
            "required":["node","interpolation"],"additionalProperties":false})",
          {false, false, true, false}, KeyInterpolation);
}

} // namespace whiteout::flakes::edit::commands

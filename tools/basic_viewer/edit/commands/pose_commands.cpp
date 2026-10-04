// Animation by pose (MCP_SERVER_PLAN.md M4.1): `pose_key` (a whole pose per
// call, local or world), `ik_reach` (Auto IK's solve to a point, planted over a
// range), `pose_query` (world positions and turns, foot slide, the loop seam),
// the cycle helpers under `clip_edit`, and the animation half of `validate`.

#include "edit/anim_cycle.h"
#include "edit/anim_channels.h"
#include "edit/auto_ik.h"
#include "edit/commands/command_args.h"
#include "edit/euler.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr usize kIssueRows = 50;
constexpr u32 kFrameMs = 33;

const char* KeyRefusalText(KeyRefusal refusal) {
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

Vector3f Position(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

u32 DurationMs(const wem::Clip& clip) {
    return static_cast<u32>(std::lround(clip.duration * 1000.0f));
}

/// The clip a call names, refused unless it is this model's.
std::optional<u32> ClipOf(Args& args, const EditSession& session) {
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    if (!args.Ok())
        return std::nullopt;
    if (session.Document().clips[clip].model != session.ModelIndex()) {
        args.Fail("clip '" + std::string(session.Handles().HandleOf(HandleKind::Clip, clip)) +
                  "' animates another model of the document");
        return std::nullopt;
    }
    return clip;
}

NodePose PoseAt(const EditSession& session, u32 clip, u32 ms) {
    PoseTime when;
    when.clip = clip;
    when.ms = ms;
    return PoseNodes(session.Document(), session.ModelIndex(), when);
}

json::Value NodeRow(const EditSession& session, const NodePose& pose, u32 node) {
    json::Value row = json::Value::object();
    row.set("node", Str(session.Handles().HandleOf(HandleKind::Node, node)));
    row.set("position", Vec(Position(pose.frame[node])));
    row.set("rotation_deg", Vec(EulerDegFromQuaternion(WorldRotation(*session.Nodes(), pose, node))));
    return row;
}

CommandResult PoseKey(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const bool world = args.String("space", "local") == "world";
    const bool mirror = args.Bool("mirror", false);
    const json::Value* bones = args.Raw("bones");
    if (!args.Ok())
        return args.Failed();
    if (!bones || !bones->isObject() || bones->size() == 0)
        return CommandResult::Fail("bones is required: {\"<handle>\": {\"rotate\": [x, y, z]}, ...}.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = *session.Nodes();
    if (ms > DurationMs(document.clips[*clip]))
        return CommandResult::Fail("ms " + std::to_string(ms) + " is past the clip's end (" +
                                   std::to_string(DurationMs(document.clips[*clip])) +
                                   " ms); clip_edit duration lengthens it.");
    NodePose pose = PoseAt(session, *clip, ms);
    std::vector<std::pair<u32, u8>> keyed;
    for (usize i = 0; i < bones->size(); ++i) {
        const json::Member& member = bones->memberAt(i);
        const HandleTable::Lookup found = session.Handles().Resolve(HandleKind::Node, member.key);
        if (!found.Found())
            return CommandResult::Fail(found.error);
        const u32 node = found.index;
        Args values(member.value, session);
        const std::optional<Quaternion> rotate = values.Rotation("rotate");
        const std::optional<Vector3f> translate = values.Vec3("translate");
        const std::optional<Vector3f> scale = values.Vec3("scale");
        if (!values.Ok())
            return CommandResult::Fail(member.key + ": " + values.Error());
        const u32 parent = tree.nodes[node].parent;
        const Quaternion above = parent == wem::kInvalidNode ? Quaternion{0, 0, 0, 1} : WorldRotation(tree, pose, parent);
        u8 kinds = 0;
        if (rotate) {
            // A world turn is the parent's turn and then the channel's.
            pose.r[node] = world ? above.inverse() * *rotate : *rotate;
            kinds |= kTrsRotation;
        }
        if (translate) {
            // A world point moves the channel by the parent's view of the step.
            pose.t[node] = world ? pose.t[node] + above.inverse().rotate_vector(*translate - Position(pose.frame[node]))
                                 : *translate;
            kinds |= kTrsTranslation;
        }
        if (scale) {
            pose.s[node] = *scale;
            kinds |= kTrsScale;
        }
        if (!kinds)
            return CommandResult::Fail(member.key + ": give rotate, translate or scale.");
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
            if (kinds & kind) {
                const KeyGate gate = CanKey(document, model, *clip, node, kind);
                if (!gate.ok())
                    return CommandResult::Fail(member.key + " cannot be keyed: " + KeyRefusalText(gate.refusal) +
                                               ".");
            }
        keyed.emplace_back(node, kinds);
    }
    for (const auto& [node, kinds] : keyed) {
        const u32 one[] = {node};
        AnimEdit edit = SetKeys(document, model, *clip, one, kinds, ms, pose);
        if (!edit.empty())
            session.Commit(std::move(edit));
    }
    if (mirror) {
        std::vector<u32> nodes;
        for (const auto& [node, kinds] : keyed)
            nodes.push_back(node);
        AnimEdit mirrored = MirrorPoseAt(document, model, *clip, ms, nodes);
        if (!mirrored.empty())
            session.Commit(std::move(mirrored));
    }
    const NodePose after = PoseAt(session, *clip, ms);
    CommandResult result;
    json::Value rows = json::Value::array();
    for (const auto& [node, kinds] : keyed)
        rows.push(NodeRow(session, after, node));
    result.data.set("nodes", std::move(rows));
    result.text = "Keyed " + std::to_string(keyed.size()) + " bone(s) at " + std::to_string(ms) + " ms of '" +
                  std::string(session.Handles().HandleOf(HandleKind::Clip, *clip)) + "'" +
                  (mirror ? ", and their mirrors" : "") + ". nodes gives where each now stands, in world space.";
    return result;
}

CommandResult IkReach(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 end = args.Handle(HandleKind::Node, "end");
    std::optional<Vector3f> target = args.Vec3("target");
    const u32 chain = static_cast<u32>(std::clamp(args.Number("chain_length", 0.0f), 0.0f, 8.0f));
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const json::Value* plant = args.Raw("plant");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 duration = DurationMs(document.clips[*clip]);
    std::vector<u32> times;
    if (plant && plant->isObject()) {
        const u32 from = std::min(plant->u32Of("from_ms", 0), duration);
        const u32 to = std::min(plant->u32Of("to_ms", duration), duration);
        for (u32 t = from; t <= to; t += kFrameMs)
            times.push_back(t);
        if (times.empty() || times.back() != to)
            times.push_back(to);
        // A plant holds where the end stood at the start of the range.
        if (!target)
            target = Position(PoseAt(session, *clip, from).frame[end]);
    } else {
        times.push_back(std::min(ms, duration));
    }
    if (!target)
        return CommandResult::Fail("target is required: the world point the end reaches for (or a plant range).");
    f32 worst = 0.0f;
    for (const u32 t : times) {
        PoseTime when;
        when.clip = *clip;
        when.ms = t;
        const u32 one[] = {end};
        const AutoIkDrag drag =
            PlanAutoIk(document, model, one, end, TransformTool::Move, chain, when, /*atPress=*/true);
        if (drag.action == AutoIkAction::Fk || drag.action == AutoIkAction::Body)
            return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, end)) +
                                       "' ends no limb or chain the IK can turn. Label the rig (node_edit rig_detect "
                                       "or rig_set), or pass chain_length.");
        KeyDrag keys = BeginKeyDrag(document, model, *clip);
        const Vector3f now = Position(PoseNodes(document, model, when).frame[end]);
        if (!ApplyAutoIk(document, model, keys, drag, Matrix44f::translation(*target - now))) {
            CancelKeyDrag(document, model, keys);
            return CommandResult::Fail("The solve refused at " + std::to_string(t) +
                                       " ms: the chain cannot bend toward that point.");
        }
        AnimEdit edit = DiffClips(document, model, keys.before);
        if (!edit.empty())
            session.Commit(std::move(edit));
        worst = (std::max)(worst, (Position(PoseNodes(document, model, when).frame[end]) - *target).length());
    }
    CommandResult result;
    result.data.set("miss", Num(worst));
    result.data.set("keys", Num(static_cast<f64>(times.size())));
    result.text = "Reached for " + std::to_string(times.size()) + " time(s); the end lands within " +
                  std::to_string(worst) + " of the target" +
                  (worst > 1.0f ? " -- it is out of the limb's reach; move the body closer first." : ".");
    return result;
}

CommandResult PoseQuery(CommandContext& context, const json::Value& json) {
    const EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    std::vector<u32> nodes = args.Has("nodes") ? args.Handles(HandleKind::Node, "nodes") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    const wem::Document& document = session.Document();
    const u32 duration = DurationMs(document.clips[*clip]);
    std::vector<u32> times;
    if (const json::Value* ms = args.Raw("ms"); ms && !ms->isNull()) {
        if (ms->isArray())
            for (usize i = 0; i < ms->size(); ++i)
                times.push_back(std::min(ms->at(i).asU32(), duration));
        else
            times.push_back(std::min(ms->asU32(), duration));
    } else {
        const u32 frames = static_cast<u32>(std::clamp(args.Number("frames", 2.0f), 1.0f, 64.0f));
        for (u32 i = 0; i < frames; ++i)
            times.push_back(frames == 1 ? 0 : duration * i / (frames - 1));
    }
    CommandResult result;
    json::Value samples = json::Value::array();
    if (!nodes.empty()) {
        for (const u32 t : times) {
            const NodePose pose = PoseAt(session, *clip, t);
            json::Value sample = json::Value::object();
            sample.set("ms", Num(t));
            json::Value rows = json::Value::array();
            for (const u32 n : nodes)
                rows.push(NodeRow(session, pose, n));
            sample.set("nodes", std::move(rows));
            samples.push(std::move(sample));
        }
    }
    result.data.set("samples", std::move(samples));
    std::string text = std::to_string(times.size()) + " time(s) of '" +
                       std::string(session.Handles().HandleOf(HandleKind::Clip, *clip)) + "' (" +
                       std::to_string(duration) + " ms).";
    // Foot slide: how far the node travels in the ground plane while planted.
    if (const json::Value* slide = args.Raw("foot_slide"); slide && slide->isObject()) {
        const HandleTable::Lookup foot = session.Handles().Resolve(HandleKind::Node, slide->stringOf("node"));
        if (!foot.Found())
            return CommandResult::Fail("foot_slide.node: " + foot.error);
        const u32 from = std::min(slide->u32Of("from_ms", 0), duration);
        const u32 to = std::min(slide->u32Of("to_ms", duration), duration);
        std::vector<Vector3f> path;
        for (u32 t = from; t <= to; t += kFrameMs)
            path.push_back(Position(PoseAt(session, *clip, t).frame[foot.index]));
        f32 low = path.empty() ? 0.0f : path.front().z;
        for (const Vector3f& p : path)
            low = (std::min)(low, p.z);
        const f32 height = slide->f32Of("height", 2.0f);
        f32 travel = 0.0f;
        u32 planted = 0;
        const Vector3f* anchor = nullptr;
        for (const Vector3f& p : path) {
            if (p.z > low + height)
                continue;
            ++planted;
            if (!anchor)
                anchor = &p;
            travel = (std::max)(travel, std::hypot(p.x - anchor->x, p.y - anchor->y));
        }
        json::Value out = json::Value::object();
        out.set("slide", Num(travel));
        out.set("planted_frames", Num(planted));
        out.set("frames", Num(static_cast<f64>(path.size())));
        result.data.set("foot_slide", std::move(out));
        text += " Foot slide: " + std::to_string(travel) + " over " + std::to_string(planted) + " planted frame(s).";
    }
    if (args.Bool("loop_seam", false)) {
        const LoopSeam seam = MeasureSeam(document, session.ModelIndex(), *clip);
        json::Value out = json::Value::object();
        out.set("degrees", Num(seam.degrees));
        out.set("distance", Num(seam.distance));
        if (seam.node != wem::kInvalidNode)
            out.set("node", Str(session.Handles().HandleOf(HandleKind::Node, seam.node)));
        result.data.set("loop_seam", std::move(out));
        text += " Loop seam: " + std::to_string(seam.degrees) + " deg, " + std::to_string(seam.distance) + " units.";
    }
    result.text = text;
    return result;
}

CommandResult ClipSeamless(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 blend = static_cast<u32>(std::max(0.0f, args.Number("blend_ms", 100.0f)));
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = MakeSeamless(session.Document(), session.ModelIndex(), *clip, blend);
    if (!edit.empty())
        session.Commit(std::move(edit));
    const LoopSeam seam = MeasureSeam(session.Document(), session.ModelIndex(), *clip);
    CommandResult result;
    result.data.set("seam_degrees", Num(seam.degrees));
    result.data.set("seam_distance", Num(seam.distance));
    result.text = "The last pose is the first now; the seam is " + std::to_string(seam.degrees) + " deg.";
    return result;
}

CommandResult ClipMirrorPose(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const std::vector<u32> nodes = args.Has("nodes") ? args.Handles(HandleKind::Node, "nodes") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = MirrorPoseAt(session.Document(), session.ModelIndex(), *clip, ms, nodes);
    CommandResult result;
    result.text = edit.empty() ? "Nothing to mirror: no bone there keys anything, or none has a mirror."
                               : "Mirrored the pose at " + std::to_string(ms) + " ms onto the other side.";
    if (!edit.empty())
        session.Commit(std::move(edit));
    return result;
}

CommandResult ClipOffsetHalf(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const wem::RigSide side =
        args.Enum("side", {{"left", wem::RigSide::Left}, {"right", wem::RigSide::Right}}, wem::RigSide::Right);
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = OffsetHalfCycle(session.Document(), session.ModelIndex(), *clip, side);
    CommandResult result;
    result.text = edit.empty() ? "Nothing moved: no bone on that side keys anything in the clip."
                               : std::string("The ") + (side == wem::RigSide::Left ? "left" : "right") +
                                     " side runs half a cycle later now.";
    if (!edit.empty())
        session.Commit(std::move(edit));
    return result;
}

CommandResult ValidateAnim(CommandContext& context, const json::Value&) {
    const EditSession& session = context.session;
    const wem::Document& document = session.Document();
    // Warcraft III plays a sequence by the first word of its name.
    static constexpr const char* kNames[] = {"stand", "walk",    "attack",    "spell", "death",   "decay",
                                             "birth", "portrait", "dissipate", "morph", "sleep",   "cinematic",
                                             "victory", "work",  "talk",      "swim",  "channel"};
    CommandResult result;
    json::Value issues = json::Value::array();
    u32 errors = 0;
    u32 warnings = 0;
    const auto add = [&](bool error, const char* code, const std::string& message, const std::string& where) {
        (error ? errors : warnings) += 1;
        if (issues.size() >= kIssueRows)
            return;
        json::Value row = json::Value::object();
        row.set("severity", Str(error ? "error" : "warning"));
        row.set("code", Str(code));
        row.set("message", Str(message));
        row.set("where", Str(where));
        issues.push(std::move(row));
    };
    u32 sequences = 0;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != session.ModelIndex())
            continue;
        const std::string handle(session.Handles().HandleOf(HandleKind::Clip, c));
        const bool global = wem::hasFlag(clip.flags, wem::ClipFlags::WorldClocked);
        if (!global)
            ++sequences;
        if (clip.duration <= 0.0f)
            add(true, "ZeroDuration", "the clip lasts no time at all.", handle);
        u32 past = 0;
        u32 keys = 0;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                for (const f32 t : track.times) {
                    ++keys;
                    past += t > clip.duration + 1e-4f ? 1u : 0u;
                }
        if (keys == 0 && clip.events.empty())
            add(false, "EmptyClip", "no key and no event: it plays the rest pose.", handle);
        if (past)
            add(false, "KeysPastEnd",
                std::to_string(past) + " key(s) after the clip's end never play; clip_edit duration, or erase them.",
                handle);
        if (!global) {
            std::string first;
            for (const char ch : clip.name) {
                if (ch == ' ' || ch == '-' || ch == '_')
                    break;
                first += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            if (std::find(std::begin(kNames), std::end(kNames), first) == std::end(kNames))
                add(false, "SequenceName",
                    "Warcraft III plays sequences by name, and '" + clip.name +
                        "' starts with no word it plays (Stand, Walk, Attack, Spell, Death, Birth, Portrait, ...).",
                    handle);
        }
        if (clip.looping && keys) {
            const LoopSeam seam = MeasureSeam(document, session.ModelIndex(), c);
            if (seam.degrees > 2.0f || seam.distance > 0.5f)
                add(false, "LoopSeam",
                    "the loop jumps " + std::to_string(seam.degrees) + " deg / " + std::to_string(seam.distance) +
                        " units from its last frame to its first: clip_edit seamless.",
                    handle);
        }
    }
    if (sequences > 255)
        add(true, "SequenceCap",
            std::to_string(sequences) + " sequences: Warcraft III reads the count as one byte and loses the rest.",
            "");
    result.data.set("ok", json::Value::boolean(errors == 0));
    result.data.set("errors", Num(errors));
    result.data.set("warnings", Num(warnings));
    result.data.set("issues", std::move(issues));
    result.text = "anim: " + std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s).";
    return result;
}

} // namespace

void RegisterPoseCommands(CommandRegistry& r) {
    r.Add("pose_key", "Key a pose: several bones' rotate (degrees), translate and scale at one time of a clip, in "
                      "their parent's frame (local) or in world space; mirror keys the other side too.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "bones":{"type":"object","description":"{\"<node handle>\": {\"rotate\": [x,y,z] degrees or {quat}, \"translate\": [x,y,z], \"scale\": [x,y,z]}}"},
            "space":{"type":"string","enum":["local","world"],"default":"local"},
            "mirror":{"type":"boolean","default":false}},
            "required":["clip","bones"],"additionalProperties":false})",
          {}, PoseKey);
    r.Add("ik_reach", "Plant a hand or foot at a world point with Auto IK, keying the limb; with plant {from_ms, "
                      "to_ms} every frame of the range holds it there.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "end":{"type":"string","description":"The limb's End: a hand, a foot."},
            "target":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "chain_length":{"type":"integer","minimum":0,"maximum":8},
            "plant":{"type":"object","properties":{"from_ms":{"type":"number"},"to_ms":{"type":"number"}},"additionalProperties":false}},
            "required":["clip","end"],"additionalProperties":false})",
          {}, IkReach);
    r.Add("pose_query", "World positions and rotations (degrees) of nodes over a clip's times; foot_slide {node, "
                        "from_ms, to_ms, height} and loop_seam measure what a walk needs.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},
            "ms":{"description":"A time or a list of times, ms."},
            "frames":{"type":"integer","minimum":1,"maximum":64},
            "nodes":{"description":"Node handles."},
            "foot_slide":{"type":"object","properties":{"node":{"type":"string"},"from_ms":{"type":"number"},"to_ms":{"type":"number"},"height":{"type":"number"}},"additionalProperties":false},
            "loop_seam":{"type":"boolean"}},
            "required":["clip"],"additionalProperties":false})",
          {true, false, true, false}, PoseQuery);
    r.Add("clip_seamless", "Make a clip loop: its last pose set to its first, the keys just before the end eased "
                           "toward it.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"blend_ms":{"type":"number","minimum":0,"default":100}},
            "required":["clip"],"additionalProperties":false})",
          {}, ClipSeamless);
    r.Add("clip_mirror_pose", "Write the pose at a time onto the other side (left to right, right to left).",
          R"({"type":"object","properties":{"clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "nodes":{"description":"Node handles; every bone when absent."}},
            "required":["clip"],"additionalProperties":false})",
          {}, ClipMirrorPose);
    r.Add("clip_offset_half", "Run one side's keyed bones half a cycle later, wrapping: one leg's step becomes the "
                              "other's.",
          R"({"type":"object","properties":{"clip":{"type":"string"},"side":{"type":"string","enum":["left","right"],"default":"right"}},
            "required":["clip"],"additionalProperties":false})",
          {}, ClipOffsetHalf);
    r.Add("validate_anim", "Animation checks: empty clips, keys past the end, loop seams, sequence names Warcraft III "
                           "plays, the 255-sequence cap.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false},
          ValidateAnim);
}

} // namespace whiteout::flakes::edit::commands

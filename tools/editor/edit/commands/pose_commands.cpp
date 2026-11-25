// Animation by pose (MCP_SERVER_PLAN.md M4.1): `pose_key` (a whole pose per
// call, local or world), `ik_reach` (Auto IK's solve to a point, planted over a
// range), `pose_query` (world positions and turns, foot slide, the loop seam),
// the cycle helpers under `clip_edit`, and the animation half of `validate`.

#include "edit/anim_cycle.h"
#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_tween.h"
#include "edit/auto_ik.h"
#include "edit/foot_pivots.h"
#include "edit/ik_hold.h"
#include "edit/commands/command_args.h"
#include "edit/euler.h"
#include "edit/pose_library.h"
#include "edit/pose_metrics.h"

#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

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

/// @p ms of @p clip, the global loops read at the same time, as the trails
/// read them.
PoseTime TimeAt(u32 clip, u32 ms) {
    return PoseTime{clip, ms, static_cast<i32>(ms)};
}

NodePose PoseAt(const EditSession& session, u32 clip, u32 ms) {
    return PoseNodes(session.Document(), session.ModelIndex(), TimeAt(clip, ms));
}

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

/// One bone of a `pose_key` call, read and gated before anything is written.
struct BoneKey {
    u32 node = wem::kInvalidNode;
    std::optional<Quaternion> rotate;
    std::optional<Vector3f> translate;
    std::optional<Vector3f> scale;
    u8 kinds = 0;
};

/// @p bone keyed in world space through the gizmo's solve (`SolveFrameOf`),
/// which a Link's carrier, a don't-inherit flag and a scaled parent all pass
/// through. Scale stays the node's own. One entry, on the curve as `SetKeys`
/// keys it.
AnimEdit KeyWorld(wem::Document& document, u32 model, u32 clip, u32 ms, const BoneKey& bone) {
    const PoseTime when = TimeAt(clip, ms);
    std::vector<u32> clips{clip};
    for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
        if (bone.kinds & kind) {
            const std::vector<u32> more =
                ClipsForTrack(document, model, clip, TrsTarget(bone.node, kind),
                              kind == kTrsRotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3);
            clips.insert(clips.end(), more.begin(), more.end());
        }
    const AnimCapture capture = CaptureClips(document, model, clips);
    if (bone.rotate) {
        const NodePose pose = PoseNodes(document, model, when);
        const Quaternion now = wem::FromMatrix(pose.frame[bone.node]).rotation.normalized();
        KeyTurn(document, model, clip, bone.node, when, pose,
                TurnAboutPoint((*bone.rotate * now.inverse()).normalized(), Position(pose.frame[bone.node])),
                /*onCurve=*/true);
    }
    if (bone.translate) {
        const NodePose pose = PoseNodes(document, model, when);
        KeyStep(document, model, clip, bone.node, when, pose, *bone.translate - Position(pose.frame[bone.node]),
                /*onCurve=*/true);
    }
    if (bone.scale) {
        const NodePose pose = PoseNodes(document, model, when);
        WriteKey(document, model, clip, bone.node, kTrsScale, ms, Bytes(*bone.scale), Bytes(pose.s[bone.node]),
                 /*onCurve=*/true);
    }
    return DiffClips(document, model, capture);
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
    const std::string pivotName = args.String("pivot", "");
    const json::Value* bones = args.Raw("bones");
    if (!args.Ok())
        return args.Failed();
    if (!bones || !bones->isObject() || bones->size() == 0)
        return CommandResult::Fail("bones is required: {\"<handle>\": {\"rotate\": [x, y, z]}, ...}.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (ms > DurationMs(document.clips[*clip]))
        return CommandResult::Fail("ms " + std::to_string(ms) + " is past the clip's end (" +
                                   std::to_string(DurationMs(document.clips[*clip])) +
                                   " ms); clip_edit duration lengthens it.");
    // Every bone is read and gated before the first key is written, so a
    // refusal leaves the clip as it was.
    std::vector<BoneKey> keyed;
    for (usize i = 0; i < bones->size(); ++i) {
        const json::Member& member = bones->memberAt(i);
        const HandleTable::Lookup found = session.Handles().Resolve(HandleKind::Node, member.key);
        if (!found.Found())
            return CommandResult::Fail(found.error);
        BoneKey bone;
        bone.node = found.index;
        Args values(member.value, session);
        bone.rotate = values.Rotation("rotate");
        bone.translate = values.Vec3("translate");
        bone.scale = values.Vec3("scale");
        if (!values.Ok())
            return CommandResult::Fail(member.key + ": " + values.Error());
        bone.kinds = (bone.rotate ? kTrsRotation : 0) | (bone.translate ? kTrsTranslation : 0) |
                     (bone.scale ? kTrsScale : 0);
        if (!bone.kinds)
            return CommandResult::Fail(member.key + ": give rotate, translate or scale.");
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
            if (bone.kinds & kind) {
                const KeyGate gate = CanKey(document, model, *clip, bone.node, kind);
                if (!gate.ok())
                    return CommandResult::Fail(member.key + " cannot be keyed: " + KeyRefusalText(gate.refusal) +
                                               ".");
            }
        keyed.push_back(bone);
    }
    // A foot rolled about its heel, ball or toe tip (EDIT_MODE_ANIMATION_NEXT_PLAN.md
    // K6): its new world turn about that point, the leg solved to follow.
    if (!pivotName.empty()) {
        const FootPivot which = pivotName == "heel"   ? FootPivot::Heel
                                : pivotName == "ball" ? FootPivot::Ball
                                                      : FootPivot::Toe;
        if (keyed.size() != 1 || !keyed[0].rotate || keyed[0].translate || keyed[0].scale || mirror)
            return CommandResult::Fail("pivot rolls one foot: give one bone, its rotate alone (read in world "
                                       "space), without mirror.");
        const u32 end = keyed[0].node;
        const std::optional<FootPivots> pivots = FootPivotsOf(document, model, end);
        if (!pivots)
            return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, end)) +
                                       "' has no sole to roll on: no vertex is weighted half or more to it.");
        const PoseTime when = TimeAt(*clip, ms);
        const NodePose press = PoseNodes(document, model, when);
        const Vector3f pivot = PivotAt(*session.Nodes(), press.frame, end, pivots->at(which));
        const Quaternion now = wem::FromMatrix(press.frame[end]).rotation.normalized();
        AutoIkDrag drag;
        drag.when = when;
        if (!PlanFootRoll(*session.Nodes(), drag, end, pivot, which == FootPivot::Ball))
            return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, end)) +
                                       "' ends no limb the rig names: label the leg first.");
        const KeyDrag keys = BeginKeyDrag(document, model, *clip);
        bool reached = true;
        if (!ApplyAutoIk(document, model, keys, drag,
                         TurnAboutPoint((*keyed[0].rotate * now.inverse()).normalized(), pivot), 0, &reached)) {
            CancelKeyDrag(document, model, keys);
            return CommandResult::Fail("The leg cannot follow that roll.");
        }
        if (AnimEdit edit = DiffClips(document, model, keys.before); !edit.empty())
            session.Commit(std::move(edit));
        const NodePose after = PoseAt(session, *clip, ms);
        CommandResult result;
        json::Value rows = json::Value::array();
        rows.push(NodeRow(session, after, end));
        result.data.set("nodes", std::move(rows));
        result.data.set("reached", json::Value::boolean(reached));
        result.text =
            "Rolled the foot about its " + pivotName + (reached ? "." : "; the leg stops short of the roll.");
        return result;
    }
    // Parents first (a tree numbers them so), each bone sampled after the keys
    // above it: a world goal is met where the parent now stands.
    std::sort(keyed.begin(), keyed.end(), [](const BoneKey& a, const BoneKey& b) { return a.node < b.node; });
    for (const BoneKey& bone : keyed) {
        AnimEdit edit;
        if (world) {
            edit = KeyWorld(document, model, *clip, ms, bone);
        } else {
            NodePose pose = PoseAt(session, *clip, ms);
            if (bone.rotate)
                pose.r[bone.node] = *bone.rotate;
            if (bone.translate)
                pose.t[bone.node] = *bone.translate;
            if (bone.scale)
                pose.s[bone.node] = *bone.scale;
            const u32 one[] = {bone.node};
            edit = SetKeys(document, model, *clip, one, bone.kinds, ms, pose);
        }
        if (!edit.empty())
            session.Commit(std::move(edit));
    }
    if (mirror) {
        std::vector<u32> nodes;
        for (const BoneKey& bone : keyed)
            nodes.push_back(bone.node);
        AnimEdit mirrored = MirrorPoseAt(document, model, *clip, ms, nodes);
        if (!mirrored.empty())
            session.Commit(std::move(mirrored));
    }
    const NodePose after = PoseAt(session, *clip, ms);
    CommandResult result;
    json::Value rows = json::Value::array();
    for (const BoneKey& bone : keyed)
        rows.push(NodeRow(session, after, bone.node));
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
    // Where the knee or elbow points, and the End's world rotation (8.1).
    const std::optional<Vector3f> pole = args.Vec3("pole");
    const std::optional<Quaternion> orientation = args.Rotation("orientation");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 duration = DurationMs(document.clips[*clip]);
    std::vector<u32> times;
    if (plant && plant->isObject()) {
        // A plant is Hold in Place (EDIT_MODE_ANIMATION_NEXT_PLAN.md K4): where
        // the end stood at the start of the range, or the target, held over it
        // as one entry.
        HoldOptions hold;
        hold.anchorMs = std::min(plant->u32Of("from_ms", 0), duration);
        hold.place = target;
        hold.turn = orientation;
        hold.pole = pole;
        hold.chainLength = chain;
        HoldReport held;
        AnimEdit edit = HoldEnds(document, model, *clip, std::span<const u32>(&end, 1), *hold.anchorMs,
                                 std::min(plant->u32Of("to_ms", duration), duration), hold, &held);
        if (!held.refused.empty())
            return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, end)) +
                                       "' ends no limb or chain the IK can turn. Label the rig (node_edit rig_detect "
                                       "or rig_set), or pass chain_length.");
        if (!edit.empty())
            session.Commit(std::move(edit));
        json::Value stretches = json::Value::array();
        for (const auto& [a, b] : held.outOfReach) {
            json::Value row = json::Value::object();
            row.set("from_ms", Num(a));
            row.set("to_ms", Num(b));
            stretches.push(std::move(row));
        }
        CommandResult result;
        result.data.set("action", Str("hold"));
        result.data.set("reached", json::Value::boolean(held.outOfReach.empty()));
        result.data.set("miss", Approx(held.worstMove));
        result.data.set("turn_deg", Approx(held.worstTurnDeg));
        result.data.set("out_of_reach", std::move(stretches));
        result.data.set("keys", Num(held.keys));
        result.text = "Held the end over the range with " + std::to_string(held.keys) + " key time(s); it strays " +
                      std::to_string(held.worstMove) + " at most" +
                      (held.outOfReach.empty() ? "." : ", and is out of the limb's reach in places: see out_of_reach.");
        return result;
    } else {
        times.push_back(std::min(ms, duration));
    }
    if (!target)
        return CommandResult::Fail("target is required: the world point the end reaches for (or a plant range).");
    f32 worst = 0.0f;
    bool allReached = true;
    const char* action = "reach";
    std::vector<u32> keyed;
    json::Value misses = json::Value::array();
    for (const u32 t : times) {
        const PoseTime when = TimeAt(*clip, t);
        const u32 one[] = {end};
        AutoIkDrag drag = PlanAutoIk(document, model, one, end, TransformTool::Move, chain, when, /*atPress=*/true);
        drag.pole = pole;
        drag.endOrientation = orientation;
        if (drag.action == AutoIkAction::Fk || drag.action == AutoIkAction::Body)
            return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, end)) +
                                       "' ends no limb or chain the IK can turn. Label the rig (node_edit rig_detect "
                                       "or rig_set), or pass chain_length.");
        // A limb's upper joints only swing the knee about the hip-to-foot line.
        if (drag.action == AutoIkAction::Swivel)
            return CommandResult::Fail(
                "'" + std::string(session.Handles().HandleOf(HandleKind::Node, end)) +
                "' is inside a limb, and moving it only swings the knee or elbow; reach with the limb's end, '" +
                std::string(session.Handles().HandleOf(HandleKind::Node, drag.limbs.front().end)) + "'.");
        action = drag.action == AutoIkAction::ChainReach ? "chain_reach" : "reach";
        for (const u32 n : AutoIkNodes(*session.Nodes(), drag))
            if (std::find(keyed.begin(), keyed.end(), n) == keyed.end())
                keyed.push_back(n);
        KeyDrag keys = BeginKeyDrag(document, model, *clip);
        const Vector3f now = Position(PoseNodes(document, model, when).frame[end]);
        bool reached = true;
        if (!ApplyAutoIk(document, model, keys, drag, Matrix44f::translation(*target - now), 0, &reached)) {
            CancelKeyDrag(document, model, keys);
            return CommandResult::Fail("The solve refused at " + std::to_string(t) +
                                       " ms: the chain cannot bend toward that point.");
        }
        AnimEdit edit = DiffClips(document, model, keys.before);
        if (!edit.empty())
            session.Commit(std::move(edit));
        const f32 miss = (Position(PoseNodes(document, model, when).frame[end]) - *target).length();
        // A chain has no limb solve to ask: within a twentieth of a unit is reached.
        reached = reached && (drag.action != AutoIkAction::ChainReach || miss < 0.05f);
        allReached = allReached && reached;
        worst = (std::max)(worst, miss);
        json::Value row = json::Value::object();
        row.set("ms", Num(t));
        row.set("miss", Approx(miss));
        row.set("reached", json::Value::boolean(reached));
        misses.push(std::move(row));
    }
    const NodePose last = PoseNodes(document, model, TimeAt(*clip, times.back()));
    CommandResult result;
    result.data.set("action", Str(action));
    result.data.set("joints", HandleList(session, HandleKind::Node, keyed));
    result.data.set("reached", json::Value::boolean(allReached));
    result.data.set("clamped", json::Value::boolean(!allReached));
    result.data.set("miss", Approx(worst));
    result.data.set("misses", std::move(misses));
    result.data.set("keys", Num(static_cast<f64>(times.size())));
    result.data.set("end_rotation_deg", Vec(EulerDegFromQuaternion(WorldRotation(*session.Nodes(), last, end))));
    result.text = "Reached for " + std::to_string(times.size()) + " time(s), keying " + std::to_string(keyed.size()) +
                  " joint(s); the end lands within " + std::to_string(worst) + " of the target" +
                  (worst > 1.0f ? " -- it is out of the limb's reach; move the body closer first."
                   : !allReached ? ", the solve clamped short of it."
                                 : ".");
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
    // The metrics (8.2): each node's bend and twist from rest, a limb End's
    // reach, how far inside the body; distances between pairs.
    std::vector<std::string> metrics;
    if (const json::Value* list = args.Raw("metrics"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i)
            metrics.push_back(list->at(i).asString());
    const auto wants = [&](std::string_view m) { return std::find(metrics.begin(), metrics.end(), m) != metrics.end(); };
    std::vector<std::pair<u32, u32>> pairs;
    if (const json::Value* list = args.Raw("pairs"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i) {
            const HandleTable::Lookup a = session.Handles().Resolve(HandleKind::Node, list->at(i).at(0).asString());
            const HandleTable::Lookup b = session.Handles().Resolve(HandleKind::Node, list->at(i).at(1).asString());
            if (!a.Found() || !b.Found())
                return CommandResult::Fail("pairs[" + std::to_string(i) + "]: " + (a.Found() ? b.error : a.error));
            pairs.emplace_back(a.index, b.index);
        }
    const wem::Model& model = document.models[session.ModelIndex()];
    const NodePose rest = PoseNodes(document, session.ModelIndex(), PoseTime{});
    std::vector<u32> children;
    if (wants("bend") || wants("twist"))
        for (const u32 n : nodes)
            children.push_back(BoneChild(model, n));
    CommandResult result;
    json::Value samples = json::Value::array();
    if (!nodes.empty() || !pairs.empty()) {
        for (const u32 t : times) {
            const NodePose pose = PoseAt(session, *clip, t);
            json::Value sample = json::Value::object();
            sample.set("ms", Num(t));
            const std::vector<Triangle> body = wants("inside") ? BodySurface(model, pose) : std::vector<Triangle>{};
            json::Value rows = json::Value::array();
            for (usize k = 0; k < nodes.size(); ++k) {
                const u32 n = nodes[k];
                json::Value row = NodeRow(session, pose, n);
                if (!children.empty())
                    if (const std::optional<JointTurn> turn = JointBendTwist(model, rest, pose, n, children[k])) {
                        if (wants("bend"))
                            row.set("bend_deg", Approx(turn->bendDeg));
                        if (wants("twist"))
                            row.set("twist_deg", Approx(turn->twistDeg));
                    }
                if (wants("reach"))
                    if (const std::optional<f32> reach = LimbReach(model.nodes, pose, n))
                        row.set("reach", Approx(*reach));
                if (wants("inside") && !body.empty())
                    row.set("inside", Approx(SignedDistance(body, Position(pose.frame[n]))));
                rows.push(std::move(row));
            }
            sample.set("nodes", std::move(rows));
            if (!pairs.empty()) {
                json::Value distances = json::Value::array();
                for (const auto& [a, b] : pairs) {
                    json::Value d = json::Value::object();
                    d.set("a", Str(session.Handles().HandleOf(HandleKind::Node, a)));
                    d.set("b", Str(session.Handles().HandleOf(HandleKind::Node, b)));
                    d.set("distance", Approx((Position(pose.frame[a]) - Position(pose.frame[b])).length()));
                    distances.push(std::move(d));
                }
                sample.set("distances", std::move(distances));
            }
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
        out.set("distance", Approx(seam.distance));
        if (seam.node != wem::kInvalidNode)
            out.set("node", Str(session.Handles().HandleOf(HandleKind::Node, seam.node)));
        result.data.set("loop_seam", std::move(out));
        text += " Loop seam: " + std::to_string(seam.degrees) + " deg, " + std::to_string(seam.distance) + " units.";
    }
    result.text = text;
    return result;
}


// ---- prop_hold (MCP_NEXT_PLAN.md 8.5) ----------------------------------------------------

/// The times @p node or a node above it is keyed in @p clip.
std::vector<u32> MovingKeyTimes(const wem::Document& document, u32 model, u32 clip, u32 node) {
    std::vector<u32> times;
    const wem::Model& owner = document.models[model];
    for (u32 n = node; n < owner.nodes.size(); n = owner.nodes.nodes[n].parent)
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
            if (const wem::AnimChannel* channel = TrsChannel(owner, n, kind))
                for (const u32 t : KeyTimes(document, clip, channel->id))
                    times.push_back(t);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

/// How far @p outer turns past @p inner about @p axis, radians: their first
/// axes (or second, where the first runs along it) across the axis.
f32 TwistAbout(const Matrix44f& outer, const Matrix44f& inner, const Vector3f& axis) {
    const auto across = [&](const Matrix44f& m, int r) {
        Vector3f v{m.data[r][0], m.data[r][1], m.data[r][2]};
        v = v - axis * v.dot(axis);
        return v;
    };
    const int r = std::abs(Vector3f{inner.data[0][0], inner.data[0][1], inner.data[0][2]}.normalized().dot(axis)) > 0.9f
                      ? 1
                      : 0;
    const Vector3f a = across(inner, r);
    const Vector3f b = across(outer, r);
    return std::atan2(axis.dot(::whiteout::cross(a, b)), a.dot(b));
}

Quaternion AxisAngle(const Vector3f& axis, f32 radians) {
    const f32 s = std::sin(radians * 0.5f);
    return Quaternion{axis.x * s, axis.y * s, axis.z * s, std::cos(radians * 0.5f)};
}

CommandResult PropHold(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 prop = args.Handle(HandleKind::Node, "prop");
    const std::vector<u32> hands = args.Handles(HandleKind::Node, "hands");
    const u32 gripMs = static_cast<u32>(std::max(0.0f, args.Number("grip_ms", 0.0f)));
    const u32 fromMs = static_cast<u32>(std::max(0.0f, args.Number("from_ms", 0.0f)));
    const u32 toMs = static_cast<u32>(std::max(0.0f, args.Number("to_ms", 4.0e9f)));
    const std::optional<Vector3f> pole = args.Vec3("pole");
    const std::vector<u32> named = args.Has("twist_bones") ? args.Handles(HandleKind::Node, "twist_bones")
                                                           : std::vector<u32>{};
    std::vector<f32> shares;
    if (const json::Value* given = args.Raw("twist_shares"); given && given->isArray())
        for (usize i = 0; i < given->size(); ++i)
            shares.push_back(given->at(i).asF32());
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    const auto under = [&](u32 node, u32 top) {
        for (u32 n = node; n < tree.size(); n = tree.nodes[n].parent)
            if (n == top)
                return true;
        return false;
    };
    struct Hand {
        u32 end = 0;
        wem::Limb limb;
        Matrix44f grip;
        std::vector<u32> twists;
        bool carries = false;
    };
    const NodePose rest = PoseNodes(document, model, PoseTime{});
    std::vector<Hand> held;
    for (const u32 end : hands) {
        const std::optional<wem::Limb> limb = wem::LimbOf(tree, end);
        if (!limb || limb->end != end)
            return CommandResult::Fail("'" + session.Handles().HandleOf(HandleKind::Node, end) +
                                       "' ends no limb; hands are the limbs' ends (rig_set labels them).");
        Hand hand;
        hand.end = end;
        hand.limb = *limb;
        // A hand the prop hangs from or rides carries it: it is left as it is.
        hand.carries = under(prop, end) || under(prop, limb->lower) || tree.nodes[prop].rig.ridesWith == end;
        // Named twist bones are taken as given; by default, the limb's Twist riders.
        for (const u32 bone : named.empty() ? limb->riders : named)
            if (bone < tree.size() && (!named.empty() || tree.nodes[bone].rig.role == wem::RigRole::Twist) &&
                under(bone, limb->lower) && !under(bone, end))
                hand.twists.push_back(bone);
        // Elbow first, so the shares grow toward the wrist.
        std::sort(hand.twists.begin(), hand.twists.end(), [&](u32 a, u32 b) {
            const Vector3f elbow = Position(rest.frame[limb->lower]);
            return (Position(rest.frame[a]) - elbow).length() < (Position(rest.frame[b]) - elbow).length();
        });
        held.push_back(std::move(hand));
    }
    // Each hand's grip: its frame in the prop's, given or at grip_ms (row
    // vectors: the hand's world is the grip times the prop's).
    const json::Value* grips = args.Raw("grips");
    const NodePose at = PoseAt(session, *clip, gripMs);
    for (Hand& hand : held) {
        const std::string& name = session.Handles().HandleOf(HandleKind::Node, hand.end);
        const json::Value* given = grips ? grips->find(name) : nullptr;
        if (!given) {
            hand.grip = at.frame[hand.end] * Matrix44f::inverse(at.frame[prop]);
            continue;
        }
        Args grip(*given, session);
        wem::Transform frame;
        frame.translation = grip.Vec3("at").value_or(Vector3f{0, 0, 0});
        frame.rotation = grip.Rotation("rotate").value_or(Quaternion{0, 0, 0, 1});
        if (!grip.Ok())
            return CommandResult::Fail("grips." + name + ": " + grip.Failed().error);
        hand.grip = wem::ToMatrix(frame);
    }
    std::vector<u32> times;
    if (const json::Value* list = args.Raw("ms"); list && list->isArray()) {
        for (usize i = 0; i < list->size(); ++i)
            times.push_back(std::min(list->at(i).asU32(), DurationMs(document.clips[*clip])));
    } else {
        // Wherever the prop or an arm is keyed: either moving parts the hold.
        times = MovingKeyTimes(document, model, *clip, prop);
        for (const Hand& hand : held)
            if (!hand.carries)
                for (const u32 t : MovingKeyTimes(document, model, *clip, hand.end))
                    times.push_back(t);
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
        std::erase_if(times, [&](u32 t) { return t < fromMs || t > toMs; });
    }
    if (times.empty())
        times.push_back(gripMs);
    json::Value rows = json::Value::array();
    f32 worst = 0.0f;
    for (const u32 t : times) {
        const PoseTime when = TimeAt(*clip, t);
        for (const Hand& hand : held) {
            if (hand.carries)
                continue;
            const Matrix44f target = hand.grip * PoseNodes(document, model, when).frame[prop];
            const Vector3f goal = Position(target);
            const Quaternion turn = wem::FromMatrix(target).rotation.normalized();
            const u32 one[] = {hand.end};
            bool reached = true;
            const auto reach = [&] {
                AutoIkDrag drag =
                    PlanAutoIk(document, model, one, hand.end, TransformTool::Move, 0, when, /*atPress=*/true);
                if (drag.action != AutoIkAction::Reach)
                    return false;
                drag.pole = pole;
                drag.endOrientation = turn;
                KeyDrag keys = BeginKeyDrag(document, model, *clip);
                const Vector3f from = Position(PoseNodes(document, model, when).frame[hand.end]);
                reached = true;
                if (!ApplyAutoIk(document, model, keys, drag, Matrix44f::translation(goal - from), 0, &reached))
                    CancelKeyDrag(document, model, keys);
                else if (AnimEdit edit = DiffClips(document, model, keys.before); !edit.empty())
                    session.Commit(std::move(edit));
                return true;
            };
            if (!reach())
                return CommandResult::Fail("'" + session.Handles().HandleOf(HandleKind::Node, hand.end) +
                                           "' cannot reach: label the arm's rig first.");
            f32 forearm = 0.0f;
            // The forearm's twist spread over its twist bones; the hand turned
            // back to its grip if they carried it.
            if (!hand.twists.empty()) {
                const AnimCapture capture = CaptureClips(document, model, {*clip});
                NodePose pose = PoseNodes(document, model, when);
                const Vector3f axis =
                    (Position(pose.frame[hand.end]) - Position(pose.frame[hand.limb.lower])).normalized();
                const Vector3f restAxis =
                    (Position(rest.frame[hand.end]) - Position(rest.frame[hand.limb.lower])).normalized();
                // Each node's twist past the forearm, from rest: a chained
                // twist bone carries the one before it, so each turns by what it lacks.
                const auto twistOf = [&](const NodePose& p, u32 node) {
                    const f32 a = TwistAbout(p.frame[node], p.frame[hand.limb.lower], axis) -
                                  TwistAbout(rest.frame[node], rest.frame[hand.limb.lower], restAxis);
                    return std::remainder(a, 2.0f * 3.14159265f);
                };
                const f32 twist = twistOf(pose, hand.end);
                forearm = twist * 180.0f / 3.14159265f;
                for (usize i = 0; i < hand.twists.size(); ++i) {
                    // Given, else the rig's own share, else spread to 0.8 down the forearm.
                    const u32 bone = hand.twists[i];
                    const f32 rigShare = tree.nodes[bone].rig.twistShare;
                    const f32 share = i < shares.size() ? shares[i]
                                      : rigShare > 0.0f ? rigShare
                                                        : 0.8f * static_cast<f32>(i + 1) / static_cast<f32>(hand.twists.size());
                    pose = PoseNodes(document, model, when);
                    KeyTurn(document, model, *clip, bone, when, pose,
                            TurnAboutPoint(AxisAngle(axis, share * twist - twistOf(pose, bone)),
                                           Position(pose.frame[bone])));
                }
                pose = PoseNodes(document, model, when);
                const Quaternion now = WorldRotation(tree, pose, hand.end);
                const Quaternion back = turn * Quaternion{-now.x, -now.y, -now.z, now.w};
                if (std::abs(back.w) < 0.99999f)
                    KeyTurn(document, model, *clip, hand.end, when, pose,
                            TurnAboutPoint(back.normalized(), Position(pose.frame[hand.end])));
                if (AnimEdit edit = DiffClips(document, model, capture); !edit.empty())
                    session.Commit(std::move(edit));
                // A twist bone off the forearm's line moved the wrist: reach again.
                reach();
            }
            const NodePose done = PoseNodes(document, model, when);
            const f32 miss = (Position(done.frame[hand.end]) - goal).length();
            const f32 dot = std::min(1.0f, std::abs(WorldRotation(tree, done, hand.end).dot(turn)));
            worst = (std::max)(worst, miss);
            json::Value row = json::Value::object();
            row.set("ms", Num(t));
            row.set("hand", Str(session.Handles().HandleOf(HandleKind::Node, hand.end)));
            row.set("miss", Approx(miss));
            row.set("turn_miss_deg", Approx(2.0f * std::acos(dot) * 180.0f / 3.14159265f));
            row.set("reached", json::Value::boolean(reached));
            if (!hand.twists.empty())
                row.set("forearm_twist_deg", Approx(forearm));
            if (const std::optional<JointTurn> wrist =
                    JointBendTwist(document.models[model], rest, done, hand.end, BoneChild(document.models[model], hand.end))) {
                row.set("wrist_bend_deg", Approx(wrist->bendDeg));
                row.set("wrist_twist_deg", Approx(wrist->twistDeg));
            }
            rows.push(std::move(row));
        }
    }
    CommandResult result;
    result.data.set("holds", std::move(rows));
    result.data.set("miss", Approx(worst));
    json::Value carried = json::Value::array();
    for (const Hand& hand : held)
        if (hand.carries)
            carried.push(Str(session.Handles().HandleOf(HandleKind::Node, hand.end)));
    result.data.set("carrying", std::move(carried));
    result.text = "Held the prop at " + std::to_string(times.size()) + " time(s); every hand within " +
                  std::to_string(worst) + " of its grip" +
                  (worst > 1.0f ? " -- the prop goes where an arm cannot follow; see holds for when." : ".");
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

CommandResult IkHold(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const std::vector<u32> ends = args.Handles(HandleKind::Node, "ends");
    const u32 from = static_cast<u32>(std::max(0.0f, args.Number("from_ms", 0.0f)));
    const u32 to = static_cast<u32>(std::max(0.0f, args.Number("to_ms", 0.0f)));
    HoldOptions hold;
    if (args.Has("anchor_ms"))
        hold.anchorMs = static_cast<u32>(std::max(0.0f, args.Number("anchor_ms", 0.0f)));
    hold.easeMs = static_cast<u32>(std::max(0.0f, args.Number("ease_ms", 0.0f)));
    if (!args.Ok())
        return args.Failed();
    HoldReport held;
    AnimEdit edit = HoldEnds(session.Document(), session.ModelIndex(), *clip, ends, from, to, hold, &held);
    if (edit.empty() && held.refused.size() == ends.size())
        return CommandResult::Fail("None of the ends closes a limb or a chain the IK can turn: label the rig "
                                   "(node_edit rig_detect or rig_set).");
    if (!edit.empty())
        session.Commit(std::move(edit));
    json::Value stretches = json::Value::array();
    for (const auto& [a, b] : held.outOfReach) {
        json::Value row = json::Value::object();
        row.set("from_ms", Num(a));
        row.set("to_ms", Num(b));
        stretches.push(std::move(row));
    }
    CommandResult result;
    result.data.set("move", Approx(held.worstMove));
    result.data.set("turn_deg", Approx(held.worstTurnDeg));
    result.data.set("out_of_reach", std::move(stretches));
    result.data.set("keys", Num(held.keys));
    result.data.set("refused", HandleList(session, HandleKind::Node, held.refused));
    result.text = "Held " + std::to_string(ends.size() - held.refused.size()) + " end(s) from " +
                  std::to_string(from) + " to " + std::to_string(to) + " ms with " + std::to_string(held.keys) +
                  " key time(s); the worst drift is " + std::to_string(held.worstMove) +
                  (held.outOfReach.empty() ? "." : ", and the limb cannot reach the place in places: see out_of_reach.");
    return result;
}

CommandResult PoseTween(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    const f32 amount = args.Number("amount", 0.5f);
    const u8 filter = args.Enum<u8>("channels",
                                    {{"all", kTrsAll},
                                     {"translate", kTrsTranslation},
                                     {"rotate", kTrsRotation},
                                     {"scale", kTrsScale}},
                                    kTrsAll);
    if (!args.Ok())
        return args.Failed();
    if (amount < -0.5f || amount > 1.5f)
        return CommandResult::Fail("amount runs from -0.5 to 1.5: a share of the way from the key before to the key after");
    TweenCount count;
    AnimEdit edit = TweenKeys(session.Document(), session.ModelIndex(), *clip, nodes, filter, ms, amount, &count);
    if (!edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.data.set("written", Num(count.written));
    result.data.set("skipped", Num(count.skipped));
    result.data.set("refused", Num(count.refused));
    result.text = "Tweened " + std::to_string(count.written) + " channel(s) at " + std::to_string(ms) + " ms" +
                  (count.skipped ? "; " + std::to_string(count.skipped) + " had no key on one side" : "") +
                  (count.refused ? "; " + std::to_string(count.refused) + " are keyed on another clock" : "") + ".";
    return result;
}

// ---- The pose library (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3) ------------------

/// The saved pose a call names, refused by name when there is none.
std::optional<u32> PoseNamed(Args& args, const EditSession& session) {
    const std::string name = args.String("pose", "");
    if (!args.Ok())
        return std::nullopt;
    const std::optional<u32> pose = FindPose(session.Document(), session.ModelIndex(), name);
    if (!pose)
        args.Fail("no saved pose is named '" + name + "'; scene_query kind poses lists them");
    return pose;
}

CommandResult PoseSave(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const std::string name = args.String("name", "");
    std::vector<u32> nodes = args.Has("nodes") ? args.Handles(HandleKind::Node, "nodes") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    if (name.empty())
        return CommandResult::Fail("a saved pose needs a name");
    if (nodes.empty())
        for (u32 n = 0; n < session.Nodes()->size(); ++n)
            nodes.push_back(n);
    const bool replaced = FindPose(session.Document(), session.ModelIndex(), name).has_value();
    PoseLibraryEdit edit =
        SavePose(session.Document(), session.ModelIndex(), name, nodes, PoseAt(session, *clip, ms));
    if (edit.empty())
        return CommandResult::Fail("nothing to save: none of the nodes is the model's");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = std::string(replaced ? "Replaced" : "Saved") + " the pose '" + name + "': " +
                  std::to_string(nodes.size()) + " node(s) at " + std::to_string(ms) + " ms.";
    return result;
}

CommandResult PoseApply(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> clip = ClipOf(args, session);
    const std::optional<u32> pose = PoseNamed(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const std::vector<u32> nodes = args.Has("nodes") ? args.Handles(HandleKind::Node, "nodes") : std::vector<u32>{};
    const f32 amount = args.Number("amount", 1.0f);
    const bool mirror = args.Bool("mirror", false);
    if (!args.Ok())
        return args.Failed();
    if (amount < 0.0f || amount > 1.5f)
        return CommandResult::Fail("amount runs from 0 (what the clip shows) to 1 (the pose), and to 1.5 past it");
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::SavedPose saved = model.poses[*pose];
    const std::optional<MirrorAxis> axis = mirror ? std::optional<MirrorAxis>(MirrorAxis::Y) : std::nullopt;
    const std::vector<u32> targets = PoseTargets(model, saved, nodes, axis);
    AnimEdit edit = ApplyPose(session.Document(), session.ModelIndex(), *clip, ms, saved, nodes, amount, axis);
    if (!edit.empty())
        session.Commit(std::move(edit));
    CommandResult result;
    result.data.set("nodes", HandleList(session, HandleKind::Node, targets));
    result.text = targets.empty() ? "Nothing keyed: the pose holds none of those nodes" +
                                        std::string(mirror ? ", or none of them has a mirror." : ".")
                                  : "Keyed '" + saved.name + "' on " + std::to_string(targets.size()) +
                                        " node(s) at " + std::to_string(ms) + " ms.";
    return result;
}

CommandResult PoseRename(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> pose = PoseNamed(args, session);
    const std::string name = args.String("name", "");
    if (!args.Ok())
        return args.Failed();
    PoseLibraryEdit edit = RenamePose(session.Document(), session.ModelIndex(), *pose, name);
    if (edit.empty())
        return CommandResult::Fail(name.empty() ? "a saved pose needs a name"
                                                : "another saved pose is already named '" + name + "'");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Renamed the pose to '" + name + "'.";
    return result;
}

CommandResult PoseDelete(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> pose = PoseNamed(args, session);
    if (!args.Ok())
        return args.Failed();
    const std::string name = session.Document().models[session.ModelIndex()].poses[*pose].name;
    session.Commit(DeletePose(session.Document(), session.ModelIndex(), *pose));
    CommandResult result;
    result.text = "Deleted the pose '" + name + "'.";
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
        const u32 past = KeysPastEnd(clip);
        u32 keys = 0;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                keys += static_cast<u32>(track.times.size());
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
            "mirror":{"type":"boolean","default":false},
            "pivot":{"type":"string","enum":["heel","ball","toe"],"description":"Roll one foot (its world rotate) about its heel, ball or toe tip; the leg follows with Auto IK."}},
            "required":["clip","bones"],"additionalProperties":false})",
          {}, PoseKey);
    r.Add("ik_reach", "Plant a hand or foot at a world point with Auto IK, keying the limb; with plant {from_ms, "
                      "to_ms} every frame of the range holds it there.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "end":{"type":"string","description":"The limb's End: a hand, a foot."},
            "target":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "chain_length":{"type":"integer","minimum":0,"maximum":8},
            "plant":{"type":"object","properties":{"from_ms":{"type":"number"},"to_ms":{"type":"number"}},"additionalProperties":false},
            "pole":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"A world point the knee or elbow swings toward."},
            "orientation":{"description":"The End's world rotation: [x,y,z] degrees, {euler_deg} or {quat}."}},
            "required":["clip","end"],"additionalProperties":false})",
          {}, IkReach);
    r.Add("prop_hold", "Keep two hands on a prop through a clip: at each key of the prop, each arm reaches for its "
                       "grip with Auto IK, the forearm's twist spread over its twist bones.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},
            "prop":{"type":"string","description":"The node the prop is skinned to."},
            "hands":{"type":"array","items":{"type":"string"},"minItems":1,"description":"Limb Ends; one the prop hangs from carries it and is left."},
            "grip_ms":{"type":"number","minimum":0,"description":"Where the hands hold it: their frames in the prop's at this time."},
            "grips":{"type":"object","description":"Per hand, {at, rotate} in the prop's frame, in place of grip_ms.","additionalProperties":{"type":"object"}},
            "ms":{"type":"array","items":{"type":"number"},"description":"The times to solve; by default every key of the prop or an arm."},
            "from_ms":{"type":"number","minimum":0,"description":"With to_ms, the default times kept to a range: the swing, not the windup."},
            "to_ms":{"type":"number","minimum":0},
            "pole":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "twist_bones":{"type":"array","items":{"type":"string"}},
            "twist_shares":{"type":"array","items":{"type":"number"}}},
            "required":["clip","prop","hands"],"additionalProperties":false})",
          {}, PropHold);
    r.Add("pose_query", "World positions and rotations (degrees) of nodes over a clip's times; foot_slide {node, "
                        "from_ms, to_ms, height} and loop_seam measure what a walk needs.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},
            "ms":{"description":"A time or a list of times, ms."},
            "frames":{"type":"integer","minimum":1,"maximum":64},
            "nodes":{"description":"Node handles."},
            "foot_slide":{"type":"object","properties":{"node":{"type":"string"},"from_ms":{"type":"number"},"to_ms":{"type":"number"},"height":{"type":"number"}},"additionalProperties":false},
            "loop_seam":{"type":"boolean"},
            "metrics":{"type":"array","items":{"enum":["bend","twist","reach","inside","distance"]},"description":"Per node: bend_deg and twist_deg from rest, a limb End's reach (1 straight), inside (signed distance to the body, negative within)."},
            "pairs":{"type":"array","items":{"type":"array","items":{"type":"string"},"minItems":2,"maxItems":2},"description":"Node pairs whose distance each sample reports."}},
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
    r.Add("ik_hold", "Hold hands or feet where they stand at one time over a range of a clip: the limbs above them "
                     "solved to stay, eased in and out over ease_ms, as one entry.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ends":{"description":"Limb ends: node handles."},
            "from_ms":{"type":"number","minimum":0},"to_ms":{"type":"number","minimum":0},
            "anchor_ms":{"type":"number","minimum":0,"description":"Where the place is taken; the range's start by default."},
            "ease_ms":{"type":"number","minimum":0,"default":0}},
            "required":["clip","ends","from_ms","to_ms"],"additionalProperties":false})",
          {}, IkHold);
    r.Add("pose_tween", "Key a breakdown: each node part of the way from its key before a time to its key after, "
                        "0.5 halfway; a rotation turns the shorter way, and -0.5 to 1.5 overshoots either key.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "nodes":{"description":"Node handles."},
            "amount":{"type":"number","minimum":-0.5,"maximum":1.5,"default":0.5},
            "channels":{"type":"string","enum":["all","translate","rotate","scale"],"default":"all"}},
            "required":["clip","nodes"],"additionalProperties":false})",
          {}, PoseTween);
    r.Add("pose_save", "Save the pose at a time of a clip by name in the model's pose library: the nodes given, or "
                       "every node; a pose of that name is replaced.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "name":{"type":"string","minLength":1},
            "nodes":{"description":"Node handles; every node when absent."}},
            "required":["clip","name"],"additionalProperties":false})",
          {}, PoseSave);
    r.Add("pose_apply", "Key a saved pose at a time of a clip: every node it holds, or those given; amount 0 is what "
                        "the clip shows and 1 the pose; mirror keys it onto the other side.",
          R"({"type":"object","properties":{
            "clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "pose":{"type":"string","description":"The saved pose's name."},
            "nodes":{"description":"Node handles the pose is keyed on (after mirroring); all it holds when absent."},
            "amount":{"type":"number","minimum":0,"maximum":1.5,"default":1},
            "mirror":{"type":"boolean","default":false}},
            "required":["clip","pose"],"additionalProperties":false})",
          {}, PoseApply);
    r.Add("pose_rename", "Rename a saved pose.",
          R"({"type":"object","properties":{"pose":{"type":"string"},"name":{"type":"string","minLength":1}},
            "required":["pose","name"],"additionalProperties":false})",
          {}, PoseRename);
    r.Add("pose_delete", "Delete a saved pose.",
          R"({"type":"object","properties":{"pose":{"type":"string"}},
            "required":["pose"],"additionalProperties":false})",
          {}, PoseDelete);
    r.Add("validate_anim", "Animation checks: empty clips, keys past the end, loop seams, sequence names Warcraft III "
                           "plays, the 255-sequence cap.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false},
          ValidateAnim);
}

} // namespace whiteout::flakes::edit::commands

#include "edit/auto_ik.h"

#include "edit/skin_motion.h"
#include "edit/tpose_edits.h"

#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/record.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::edit {

namespace {

using wem::RigRole;
constexpr u32 kNone = wem::kInvalidNode;
constexpr f32 kPi = 3.14159265358979323846f;

/// Every figure faces +X in the Blizzard space: the side a knee bends to.
const Vector3f kForward{1, 0, 0};

/// How far a rider's offset to its host may stray from where it sits at rest
/// and still be carried (`RidesAt`): a share of the rig's height, and degrees.
constexpr f32 kCarryMove = 0.25f;
constexpr f32 kCarryTurnDeg = 45.0f;

// The tree, as the rig reads it: the library's, since the limb walk went
// down with it (EDIT_MODE_TPOSE_PLAN.md T0).
using wem::IsJoint;
using wem::IsRoot;
using wem::ParentOf;
using wem::RoleOf;

/// A node that may translate: a figure's top. A root, or a child of the stage
/// HD rigs hang their figures from (`root_bind_jnt`), which detection leaves
/// with no role: a root the record calls nothing is only where they stand.
bool MayStep(const wem::NodeTree& tree, u32 node) {
    const u32 parent = ParentOf(tree, node);
    if (!IsJoint(tree, node))
        return false;
    return parent == kNone || (ParentOf(tree, parent) == kNone && RoleOf(tree, parent) == RigRole::None);
}

/// Whether @p node is @p ancestor or under it.
bool Under(const wem::NodeTree& tree, u32 node, u32 ancestor) {
    for (u32 steps = 0; node != kNone && steps <= tree.size(); ++steps) {
        if (node == ancestor)
            return true;
        node = ParentOf(tree, node);
    }
    return false;
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Quaternion WorldRotation(const Matrix44f& frame) {
    return wem::FromMatrix(frame).rotation.normalized();
}

/// Where @p node stands at rest: its pivot in a pivot rig, its composed bind
/// in an explicit one — the frame `PoseNodes` gives it with nothing keyed.
Vector3f RestPoint(const wem::NodeTree& tree, u32 node) {
    return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[node].pivot
                                                         : tree.worldBind(node).translation;
}

bool Contains(const std::vector<u32>& list, u32 value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

/// Whether @p node is one of @p limb's joints, or rides between them.
bool LimbHas(const Limb& limb, u32 node) {
    if (node == kNone)
        return false;
    return node == limb.upper || node == limb.lower || node == limb.end || node == limb.hock ||
           Contains(limb.riders, node);
}

// ---- The limb solve, from whatever pose the document shows now ---------------------

LimbPress PressOf(const NodePose& pose, const Limb& limb) {
    LimbPress press;
    press.upper = OriginOf(pose.frame[limb.upper]);
    press.lower = OriginOf(pose.frame[limb.lower]);
    press.end = OriginOf(pose.frame[limb.end]);
    if (limb.hock != kNone)
        press.hock = OriginOf(pose.frame[limb.hock]);
    press.endWorld = WorldRotation(pose.frame[limb.end]);
    return press;
}

/// The hinge the Lower bends about (the plan's §3 step 2): its Bend joint when
/// it has one, carried by the Upper; otherwise the press's plane, the rest's,
/// or square to the limb and forward. A straight press bends the way the
/// fallback says, so a joint whose axis points the other way is turned round
/// with its limits.
LimbSetup SetupOf(const wem::NodeTree& tree, const NodePose& pose, const Limb& limb,
                  const LimbPress& press) {
    LimbPress rest;
    rest.upper = RestPoint(tree, limb.upper);
    rest.lower = RestPoint(tree, limb.lower);
    rest.end = RestPoint(tree, limb.end);
    const bool leg = tree.nodes[limb.end].rig.limb == wem::RigLimb::Leg;
    const Vector3f fallback = FallbackHinge(press, rest, kForward, leg);
    LimbSetup setup;
    setup.hinge = fallback;
    const Vector3f joint = JointHingeAxis(tree, pose, limb.lower);
    if (joint.length_squared() < 1e-12f)
        return setup;
    setup.hinge = joint;
    setup.bendDeg = JointBendDeg(tree, pose, limb.lower);
    const wem::Joint& record = *tree.nodes[limb.lower].skin.joint;
    setup.bendLimitsDeg = std::pair{record.low, record.high};
    const Vector3f u = press.lower - press.upper;
    const Vector3f v = press.end - press.lower;
    const bool straight = ::whiteout::cross(u, v).length() <= 1e-3f * u.length() * v.length();
    if (straight && setup.hinge.dot(fallback) < 0.0f) {
        setup.hinge = setup.hinge * -1.0f;
        setup.bendDeg = -setup.bendDeg;
        setup.bendLimitsDeg = std::pair{-record.high, -record.low};
    }
    return setup;
}

/// Where a drag's turns land: keys on @ref clip at @ref when, or — with
/// @ref tpose — the model's stored T-pose, as corrections. One solve, two
/// places to write it.
struct IkTarget {
    wem::Document& document;
    u32 model;
    u32 clip;
    PoseTime when;
    bool tpose;
};

NodePose PoseAt(const IkTarget& at) {
    return at.tpose ? PoseTPose(at.document, at.model) : PoseNodes(at.document, at.model, at.when);
}

void TurnAt(const IkTarget& at, u32 node, const NodePose& pose, const Matrix44f& delta) {
    if (at.tpose)
        TurnTPoseJoint(at.document.models[at.model], node, pose, WorldRotation(delta));
    else
        KeyTurn(at.document, at.model, at.clip, node, at.when, pose, delta);
}

/// A T-pose turns only: the re-bind it becomes takes no translation, and no
/// plan for it steps.
void StepAt(const IkTarget& at, u32 node, const NodePose& pose, const Vector3f& step) {
    if (!at.tpose)
        KeyStep(at.document, at.model, at.clip, node, at.when, pose, step);
}

/// @p limb solved from the pose @p at stands it in to @p goal, and written:
/// the Upper, then the Lower where that left it, then the End.
bool SolveAndWriteLimb(const IkTarget& at, const Limb& limb, const IkGoal& goal) {
    const wem::NodeTree& tree = at.document.models[at.model].nodes;
    const NodePose now = PoseAt(at);
    const LimbPress press = PressOf(now, limb);
    const LimbSolve solve = SolveLimb(press, SetupOf(tree, now, limb, press), goal);
    if (!solve.ok)
        return false;
    TurnAt(at, limb.upper, now, TurnAboutPoint(solve.upperDelta, press.upper));
    const NodePose turned = PoseAt(at);
    TurnAt(at, limb.lower, turned, TurnAboutPoint(solve.lowerDelta, OriginOf(turned.frame[limb.lower])));
    if (goal.holdOrientation) {
        const NodePose bent = PoseAt(at);
        TurnAt(at, limb.end, bent, TurnAboutPoint(solve.endDelta, OriginOf(bent.frame[limb.end])));
    }
    return true;
}

/// The knee swung about the hip-to-foot line toward @p target, the foot held.
bool SwivelAndWriteLimb(const IkTarget& at, const Limb& limb, const Vector3f& target) {
    const NodePose now = PoseAt(at);
    const LimbPress press = PressOf(now, limb);
    const Vector3f line = press.end - press.upper;
    if (line.length() < 1e-6f)
        return false;
    const Vector3f axis = line.normalized();
    const auto across = [&](const Vector3f& p) {
        const Vector3f d = p - press.upper;
        return d - axis * d.dot(axis);
    };
    const Vector3f from = across(press.lower);
    const Vector3f to = across(target);
    // A knee on the line has no side to swing from.
    if (from.length() < 1e-5f * line.length() || to.length() < 1e-5f * line.length())
        return false;
    const f32 angle = std::atan2(axis.dot(::whiteout::cross(from, to)), from.dot(to));
    const LimbSolve solve = SwivelLimb(press, angle);
    if (!solve.ok)
        return false;
    TurnAt(at, limb.upper, now, TurnAboutPoint(solve.upperDelta, press.upper));
    const NodePose swung = PoseAt(at);
    TurnAt(at, limb.end, swung, TurnAboutPoint(solve.endDelta, OriginOf(swung.frame[limb.end])));
    return true;
}

/// A chain of any length reaching @p goal with its tip: a limb's solve at two
/// joints, FABRIK above and below. The tip rides; it has no End to hold.
bool ReachAndWriteChain(const IkTarget& at, const std::vector<u32>& chain, u32 tip, const Vector3f& goal) {
    const NodePose now = PoseAt(at);
    IkGoal aim;
    aim.position = goal;
    aim.holdOrientation = false;
    if (chain.size() == 2) {
        Limb limb;
        limb.upper = chain[0];
        limb.lower = chain[1];
        limb.end = tip;
        const LimbPress press = PressOf(now, limb);
        LimbSetup setup;
        setup.hinge = FallbackHinge(press, press, kForward, true);
        const LimbSolve solve = SolveLimb(press, setup, aim);
        if (!solve.ok)
            return false;
        TurnAt(at, chain[0], now, TurnAboutPoint(solve.upperDelta, press.upper));
        const NodePose turned = PoseAt(at);
        TurnAt(at, chain[1], turned, TurnAboutPoint(solve.lowerDelta, OriginOf(turned.frame[chain[1]])));
        return true;
    }
    std::vector<Vector3f> points;
    for (const u32 node : chain)
        points.push_back(OriginOf(now.frame[node]));
    points.push_back(OriginOf(now.frame[tip]));
    const ChainSolve solve = SolveChain(points, WorldRotation(now.frame[tip]), aim);
    if (!solve.ok)
        return false;
    for (usize i = 0; i < chain.size(); ++i) {
        const NodePose pose = i == 0 ? now : PoseAt(at);
        TurnAt(at, chain[i], pose, TurnAboutPoint(solve.deltas[i], OriginOf(pose.frame[chain[i]])));
    }
    return true;
}

/// Each rider root carried with its host (§4): turned and stepped so it keeps
/// the frame it had against the host at @p press. Hosts first, so a face rides
/// a rider who rides a mount.
void CarryRiders(const IkTarget& at, const std::vector<u32>& riders, const NodePose& press) {
    const wem::NodeTree& tree = at.document.models[at.model].nodes;
    for (const u32 rider : riders) {
        const u32 host = tree.nodes[rider].rig.ridesWith;
        if (host >= tree.size())
            continue;
        const NodePose now = PoseAt(at);
        const Matrix44f& was = press.frame[host];
        const Matrix44f& is = now.frame[host];
        bool moved = false;
        for (i32 r = 0; r < 4 && !moved; ++r)
            for (i32 c = 0; c < 4 && !moved; ++c)
                moved = std::abs(was.data[r][c] - is.data[r][c]) >
                        1e-5f * std::max(1.0f, std::abs(was.data[r][c]));
        if (!moved)
            continue;
        // What the host did, as a world delta: the rider's frame goes through
        // the same, its origin to where the delta takes it.
        const Matrix44f delta = Matrix44f::inverse(was) * is;
        const Vector3f from = OriginOf(now.frame[rider]);
        const Vector3f to = ::whiteout::transform_point(from, delta);
        TurnAt(at, rider, now, TurnAboutPoint(wem::FromMatrix(delta).rotation.normalized(), from));
        const NodePose turned = PoseAt(at);
        StepAt(at, rider, turned, to - from);
    }
}

/// The key times of @p node's channels in @p kinds, and of every ancestor's —
/// everything that moves it — in whole milliseconds.
std::vector<u32> MovingTimes(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kinds) {
    std::vector<u32> times;
    if (clip >= document.clips.size())
        return times;
    const wem::Model& source = document.models[model];
    for (u32 at = node; at != kNone; at = ParentOf(source.nodes, at)) {
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            if ((kinds & kind) == 0)
                continue;
            const wem::AnimChannel* channel = TrsChannel(source, at, kind);
            const wem::SubTrack* track = channel ? FindSubTrack(document.clips[clip], channel->id) : nullptr;
            if (track == nullptr)
                continue;
            for (const f32 t : track->times)
                times.push_back(Milliseconds(t));
        }
    }
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

/// The rig's height at rest: its joints' extent up +Z.
f32 RigHeight(const wem::NodeTree& tree) {
    f32 low = 0.0f;
    f32 high = 0.0f;
    bool any = false;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (!IsJoint(tree, n))
            continue;
        const f32 z = RestPoint(tree, n).z;
        low = any ? std::min(low, z) : z;
        high = any ? std::max(high, z) : z;
        any = true;
    }
    return std::max(high - low, 1e-3f);
}

/// Whether @p rider really rides its host at @p when (§4): its offset to the
/// host is within 45° and a quarter of the rig's height of the offset it has
/// at rest, in the saddle.
///
/// Measured on the HD Knight, against the design's own test (the offset holding
/// across the keys around the playhead), which fails both ways: a rider leaning
/// into a swing turns 46° against the horse within a second of Attack and still
/// rides, and a dead rider lies still on the ground through Decay and does
/// not. Against the saddle the clips part cleanly — never past 30° in Walk,
/// Attack or Victory, 62° to 67° in Death and both Decays — so a knight thrown
/// off is not dragged back, and one leaning in the saddle is not left behind.
bool RidesAt(const wem::Document& document, u32 model, u32 rider, const PoseTime& when, f32 height,
             const NodePose& rest) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const u32 host = tree.nodes[rider].rig.ridesWith;
    const NodePose now = PoseNodes(document, model, when);
    const Matrix44f was = rest.frame[rider] * Matrix44f::inverse(rest.frame[host]);
    const Matrix44f is = now.frame[rider] * Matrix44f::inverse(now.frame[host]);
    if ((OriginOf(is) - OriginOf(was)).length() >= kCarryMove * height)
        return false;
    const Quaternion a = wem::FromMatrix(was).rotation.normalized();
    const Quaternion b = wem::FromMatrix(is).rotation.normalized();
    const f32 dot = std::min(1.0f, std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
    return 2.0f * std::acos(dot) * 180.0f / kPi < kCarryTurnDeg;
}

/// Every rider root that rides at @p when, hosts first.
std::vector<u32> RidersOf(const wem::Document& document, u32 model, const PoseTime& when) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const f32 height = RigHeight(tree);
    const NodePose rest = PoseNodes(document, model, PoseTime{});
    std::vector<u32> riders;
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 host = tree.nodes[n].rig.ridesWith;
        if (MayStep(tree, n) && host < tree.size() && host != n &&
            RidesAt(document, model, n, when, height, rest))
            riders.push_back(n);
    }
    // Hosts first: a rider whose host hangs under another rider waits for it.
    const auto depth = [&](u32 rider) {
        u32 hops = 0;
        for (u32 at = rider; at != kNone && hops <= tree.size(); ++hops) {
            const u32 host = tree.nodes[at].rig.ridesWith;
            if (host >= tree.size())
                break;
            u32 top = host;
            while (ParentOf(tree, top) != kNone)
                top = ParentOf(tree, top);
            if (!Contains(riders, top))
                break;
            at = top;
        }
        return hops;
    };
    std::stable_sort(riders.begin(), riders.end(), [&](u32 a, u32 b) { return depth(a) < depth(b); });
    return riders;
}

/// One time of the drag, from the pose @p at stands it in there: the action,
/// then the holds, then the riders.
bool ApplyAt(const IkTarget& at, const AutoIkDrag& drag, const Matrix44f& delta) {
    const NodePose press = PoseAt(at);
    const Vector3f step = OriginOf(delta);
    // The T-pose's Mirror: the partner limbs take the step seen across the
    // figure's plane.
    const Vector3f across{step.x, -step.y, step.z};
    switch (drag.action) {
    case AutoIkAction::Reach:
        for (const std::vector<Limb>* limbs : {&drag.limbs, &drag.mirrored}) {
            for (const Limb& limb : *limbs) {
                IkGoal goal;
                goal.position = OriginOf(press.frame[limb.end]) + (limbs == &drag.limbs ? step : across);
                goal.orientation = WorldRotation(press.frame[limb.end]);
                // A partner out of reach stops short; only the limb dragged refuses.
                if (!SolveAndWriteLimb(at, limb, goal) && limbs == &drag.limbs)
                    return false;
            }
        }
        break;
    case AutoIkAction::Swivel:
        if (drag.limbs.empty() ||
            !SwivelAndWriteLimb(at, drag.limbs.front(), OriginOf(press.frame[drag.limbs.front().lower]) + step))
            return false;
        for (const Limb& limb : drag.mirrored)
            SwivelAndWriteLimb(at, limb, OriginOf(press.frame[limb.lower]) + across);
        break;
    case AutoIkAction::Body:
        for (const u32 body : drag.bodies) {
            if (drag.turn) {
                TurnAt(at, body, press,
                       TurnAboutPoint(wem::FromMatrix(delta).rotation.normalized(), OriginOf(press.frame[body])));
            } else {
                StepAt(at, body, press, step);
            }
        }
        break;
    case AutoIkAction::ChainReach:
        if (drag.chain.empty() ||
            !ReachAndWriteChain(at, drag.chain, drag.tip, OriginOf(press.frame[drag.tip]) + step))
            return false;
        break;
    case AutoIkAction::Fk:
        return false;
    }
    // What holds goes back to where it stood; an End out of reach lifts off,
    // and nothing is stretched to reach it.
    for (const Limb& limb : drag.holds) {
        IkGoal goal;
        goal.position = OriginOf(press.frame[limb.end]);
        goal.orientation = WorldRotation(press.frame[limb.end]);
        SolveAndWriteLimb(at, limb, goal);
    }
    CarryRiders(at, drag.riders, press);
    return true;
}

/// Plants (§6): a planted End below what moves holds — never the node being
/// dragged, and never a limb the drag itself turns. Found at @p press.
void AddPlants(const wem::NodeTree& tree, AutoIkDrag& drag, const NodePose& press) {
    const std::vector<u32> moved = drag.action == AutoIkAction::Body ? drag.bodies : drag.chain;
    if (moved.empty())
        return;
    for (u32 end = 0; end < tree.size(); ++end) {
        if (RoleOf(tree, end) != RigRole::End)
            continue;
        const std::optional<Limb> limb = LimbOf(tree, end);
        if (!limb || LimbHas(*limb, drag.tip))
            continue;
        bool clash = false;
        for (const u32 node : drag.chain)
            clash = clash || LimbHas(*limb, node);
        for (const Limb& held : drag.holds)
            clash = clash || held.end == end;
        if (clash)
            continue;
        bool below = false;
        for (const u32 node : moved)
            below = below || Under(tree, limb->upper, node);
        if (below && Planted(tree, end, press))
            drag.holds.push_back(*limb);
    }
}

/// The kinds of key @p drag writes on @p node, for the pins Blend writes first.
u8 KindsWritten(const AutoIkDrag& drag, u32 node) {
    if (Contains(drag.riders, node))
        return kTrsTranslation | kTrsRotation;
    if (Contains(drag.bodies, node))
        return drag.turn ? kTrsRotation : kTrsTranslation;
    return kTrsRotation;
}

} // namespace

// ---- The keying -------------------------------------------------------------------

Matrix44f TurnAboutPoint(const Quaternion& q, const Vector3f& origin) {
    const Matrix44f column = Matrix44f::rotation(q);
    Matrix44f linear = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            linear.data[r][c] = column.data[c][r];
    return Matrix44f::translation(-origin) * linear * Matrix44f::translation(origin);
}

void KeyTurn(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Matrix44f& delta) {
    const NodeSolveFrame at = SolveFrameOf(document.models[model].nodes, pose, node);
    const std::vector<u8> value = SolveKey(at, KeyTool::Rotate, delta, Vector3f{1, 1, 1});
    std::vector<u8> before(sizeof(Quaternion));
    std::memcpy(before.data(), &at.r, sizeof(Quaternion));
    WriteKey(document, model, clip, node, kTrsRotation, when.ms, value, before);
}

void KeyStep(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Vector3f& step) {
    const NodeSolveFrame at = SolveFrameOf(document.models[model].nodes, pose, node);
    const std::vector<u8> value =
        SolveKey(at, KeyTool::Move, Matrix44f::translation(step), Vector3f{1, 1, 1});
    std::vector<u8> before(sizeof(Vector3f));
    std::memcpy(before.data(), &at.t, sizeof(Vector3f));
    WriteKey(document, model, clip, node, kTrsTranslation, when.ms, value, before);
}

// ---- The rig, read for a drag -----------------------------------------------------

std::vector<u32> FigureOf(const wem::NodeTree& tree, u32 body) {
    if (!MayStep(tree, body) || RoleOf(tree, body) != RigRole::Body)
        return {body};
    const u32 rides = tree.nodes[body].rig.ridesWith;
    std::vector<u32> figure;
    for (u32 n = 0; n < tree.size(); ++n)
        if (MayStep(tree, n) && RoleOf(tree, n) == RigRole::Body && tree.nodes[n].rig.ridesWith == rides)
            figure.push_back(n);
    return figure;
}

AutoIkAction ActionOf(const wem::NodeTree& tree, u32 node, TransformTool tool) {
    if (!IsJoint(tree, node))
        return AutoIkAction::Fk;
    const RigRole role = RoleOf(tree, node);
    const bool body = role == RigRole::Body && MayStep(tree, node);
    if (tool == TransformTool::Rotate)
        return body ? AutoIkAction::Body : AutoIkAction::Fk;
    if (tool != TransformTool::Move)
        return AutoIkAction::Fk;
    if (body)
        return AutoIkAction::Body;
    if ((role == RigRole::End || role == RigRole::Upper || role == RigRole::Lower ||
         role == RigRole::Hock) &&
        LimbOf(tree, node))
        return role == RigRole::End ? AutoIkAction::Reach : AutoIkAction::Swivel;
    // Anything else reaches with the chain above it. A figure's top has none,
    // and a top may move: it is what the figure hangs from.
    return MayStep(tree, node) ? AutoIkAction::Fk : AutoIkAction::ChainReach;
}

bool Planted(const wem::NodeTree& tree, u32 end, const NodePose& pose) {
    if (end >= tree.size() || end >= pose.frame.size())
        return false;
    const wem::NodeRig& rig = tree.nodes[end].rig;
    wem::RigPlant plant = rig.plant;
    if (plant == wem::RigPlant::ByRole)
        plant = rig.limb == wem::RigLimb::Leg ? wem::RigPlant::OnGround : wem::RigPlant::Free;
    if (plant == wem::RigPlant::Always)
        return true;
    if (plant == wem::RigPlant::Free)
        return false;
    // On the ground: no higher above the grid than at rest, give or take 5% of
    // the height the figure stands at — its hip, the top of the limb.
    const std::optional<Limb> limb = LimbOf(tree, end);
    const f32 hip = limb ? RestPoint(tree, limb->upper).z : RestPoint(tree, end).z;
    return OriginOf(pose.frame[end]).z <= RestPoint(tree, end).z + 0.05f * std::max(hip, 0.0f);
}

AutoIkDrag PlanAutoIk(const wem::Document& document, u32 model, std::span<const u32> nodes,
                      u32 primary, TransformTool tool, u32 chainLength, const PoseTime& when,
                      bool atPress) {
    AutoIkDrag drag;
    drag.when = when;
    if (model >= document.models.size() || (tool != TransformTool::Move && tool != TransformTool::Rotate))
        return drag;
    const wem::NodeTree& tree = document.models[model].nodes;
    chainLength = std::clamp(chainLength, kChainLengthMin, kChainLengthMax);

    // P9: one node reads the table; several are sorted into Ends, Bodies and
    // anything else.
    std::vector<u32> ends;
    std::vector<u32> bodies;
    bool other = false;
    for (const u32 node : nodes) {
        if (RoleOf(tree, node) == RigRole::End && LimbOf(tree, node))
            ends.push_back(node);
        else if (RoleOf(tree, node) == RigRole::Body && MayStep(tree, node))
            bodies.push_back(node);
        else
            other = true;
    }
    if (nodes.size() <= 1 || (ends.size() + bodies.size() == 1 && !other)) {
        const u32 node = nodes.empty() ? primary : nodes.front();
        drag.action = ActionOf(tree, node, tool);
        switch (drag.action) {
        case AutoIkAction::Reach:
        case AutoIkAction::Swivel:
            drag.limbs.push_back(*LimbOf(tree, node));
            drag.tip = node;
            break;
        case AutoIkAction::Body:
            drag.bodies = FigureOf(tree, node);
            drag.turn = tool == TransformTool::Rotate;
            break;
        case AutoIkAction::ChainReach:
            drag.chain = ChainAbove(tree, node, chainLength);
            drag.tip = node;
            break;
        case AutoIkAction::Fk:
            break;
        }
    } else if (!other && bodies.empty() && tool == TransformTool::Move) {
        drag.action = AutoIkAction::Reach;
        for (const u32 end : ends)
            drag.limbs.push_back(*LimbOf(tree, end));
    } else if (!other && !bodies.empty() && !ends.empty()) {
        drag.action = AutoIkAction::Body;
        drag.turn = tool == TransformTool::Rotate;
        for (const u32 body : bodies)
            for (const u32 root : FigureOf(tree, body))
                if (!Contains(drag.bodies, root))
                    drag.bodies.push_back(root);
        for (const u32 end : ends)
            drag.holds.push_back(*LimbOf(tree, end));
    } else {
        drag.action = AutoIkAction::Fk;
    }
    if (drag.action == AutoIkAction::Fk || !atPress)
        return drag;

    AddPlants(tree, drag, PoseNodes(document, model, when));
    drag.riders = RidersOf(document, model, when);
    return drag;
}

std::vector<u32> AutoIkNodes(const wem::NodeTree& tree, const AutoIkDrag& drag) {
    std::vector<u32> nodes;
    const auto add = [&](u32 node) {
        if (node < tree.size() && !Contains(nodes, node))
            nodes.push_back(node);
    };
    for (const Limb& limb : drag.limbs) {
        add(limb.upper);
        add(limb.lower);
        add(limb.end);
    }
    for (const std::vector<Limb>* limbs : {&drag.holds, &drag.mirrored}) {
        for (const Limb& limb : *limbs) {
            add(limb.upper);
            add(limb.lower);
            add(limb.end);
        }
    }
    for (const u32 node : drag.bodies)
        add(node);
    for (const u32 node : drag.chain)
        add(node);
    for (const u32 node : drag.riders)
        add(node);
    return nodes;
}

bool ApplyAutoIk(wem::Document& document, u32 model, const KeyDrag& keys, const AutoIkDrag& drag,
                 const Matrix44f& delta, u32 blendMs) {
    ResetKeyDrag(document, model, keys);
    if (model >= document.models.size() || drag.action == AutoIkAction::Fk)
        return false;
    bool ok = true;
    if (blendMs == 0 || drag.when.clip >= document.clips.size()) {
        ok = ApplyAt(IkTarget{document, model, keys.clip, drag.when, false}, drag, delta);
    } else {
        // Blend (§7): every key time in the window, each solved on its own
        // from the clip as it stood there, the drag scaled by a cosine that is
        // 1 at the playhead and 0 at the window's edges. Every node the drag
        // writes is pinned at every one of those times first, with the value
        // it already shows, so a key written at one time never bends the curve
        // through another.
        const wem::NodeTree& tree = document.models[model].nodes;
        const std::vector<u32> nodes = AutoIkNodes(tree, drag);
        std::vector<u32> times;
        for (const u32 node : nodes)
            for (const u32 t : MovingTimes(document, model, drag.when.clip, node, kTrsAll))
                if (t + blendMs > drag.when.ms && t < drag.when.ms + blendMs)
                    times.push_back(t);
        times.push_back(drag.when.ms);
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
        for (const u32 t : times) {
            const PoseTime when{drag.when.clip, t, static_cast<i32>(t)};
            const NodePose pose = PoseNodes(document, model, when);
            for (const u32 node : nodes) {
                const NodeSolveFrame at = SolveFrameOf(tree, pose, node);
                const u8 kinds = KindsWritten(drag, node);
                if (kinds & kTrsRotation) {
                    std::vector<u8> value(sizeof(Quaternion));
                    std::memcpy(value.data(), &at.r, sizeof(Quaternion));
                    WriteKey(document, model, keys.clip, node, kTrsRotation, t, value, value);
                }
                if (kinds & kTrsTranslation) {
                    std::vector<u8> value(sizeof(Vector3f));
                    std::memcpy(value.data(), &at.t, sizeof(Vector3f));
                    WriteKey(document, model, keys.clip, node, kTrsTranslation, t, value, value);
                }
            }
        }
        const Quaternion turn = wem::FromMatrix(delta).rotation.normalized();
        const Vector3f step = OriginOf(delta);
        for (const u32 t : times) {
            const f32 weight = BlendWeight(t, drag.when.ms, blendMs);
            Matrix44f scaled = Matrix44f::translation(step * weight);
            // A Body's turn is about each Body root's own pivot, so only its
            // rotation is read: scaled as a slerp from none.
            if (drag.turn)
                scaled = TurnAboutPoint(Quaternion::slerp(Quaternion::identity(), turn, weight),
                                        Vector3f{0, 0, 0});
            const PoseTime when{drag.when.clip, t, static_cast<i32>(t)};
            ok = ApplyAt(IkTarget{document, model, keys.clip, when, false}, drag, scaled) && ok;
        }
    }
    if (!ok)
        ResetKeyDrag(document, model, keys);
    return ok;
}

// ---- The T-pose's drags ----------------------------------------------------------

TPoseIkDrag PlanTPoseIk(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                        TransformTool tool, u32 chainLength, bool mirrored, bool atPress) {
    TPoseIkDrag drag;
    if (model >= document.models.size() || document.models[model].tPose >= document.models[model].testPoses.size())
        return drag;
    drag.plan = PlanAutoIk(document, model, nodes, primary, tool, chainLength, PoseTime{}, false);
    // A Body moved would be a translation, which a re-bind does not take; a
    // chain with nothing above it to turn is refused, as Auto IK refuses it.
    if ((drag.plan.action == AutoIkAction::Body && !drag.plan.turn) ||
        (drag.plan.action == AutoIkAction::ChainReach && drag.plan.chain.empty()))
        drag.plan = AutoIkDrag{};
    if (drag.plan.action == AutoIkAction::Fk)
        return drag;
    const wem::NodeTree& tree = document.models[model].nodes;
    if (mirrored && (drag.plan.action == AutoIkAction::Reach || drag.plan.action == AutoIkAction::Swivel)) {
        const std::vector<wem::skinning::BoneMirror> mirror =
            wem::skinning::BuildBoneMirror(tree, wem::skinning::MirrorAxis::Y);
        for (const Limb& limb : drag.plan.limbs) {
            const u32 partner = limb.end < mirror.size() ? mirror[limb.end].node : kNone;
            if (partner >= tree.size() || partner == limb.end)
                continue;
            const std::optional<Limb> other = LimbOf(tree, partner);
            // Not one the drag already moves: two hands picked together each
            // take the drag as it is.
            if (other && std::none_of(drag.plan.limbs.begin(), drag.plan.limbs.end(),
                                      [&](const Limb& one) { return one.end == other->end; }))
                drag.plan.mirrored.push_back(*other);
        }
    }
    if (!atPress)
        return drag;
    AddPlants(tree, drag.plan, PoseTPose(document, model));
    const wem::Model& owner = document.models[model];
    for (const u32 node : AutoIkNodes(tree, drag.plan)) {
        drag.nodes.push_back(node);
        drag.turns.push_back(TPoseTurnOf(owner, node));
        const u32 slot = owner.tPose;
        const std::vector<wem::TPoseSource>& sources = owner.nodes.nodes[node].skin.poseSources;
        drag.sources.push_back(slot < sources.size() ? sources[slot] : wem::TPoseSource::None);
    }
    return drag;
}

bool ApplyTPoseIk(wem::Document& document, u32 model, const TPoseIkDrag& drag, const Matrix44f& delta) {
    if (model >= document.models.size() || !drag.active())
        return false;
    // Every frame from the press, as a key drag replays from its base.
    wem::Model& owner = document.models[model];
    for (usize i = 0; i < drag.nodes.size(); ++i)
        WriteTPoseCorrection(owner, drag.nodes[i], drag.turns[i], drag.sources[i]);
    if (ApplyAt(IkTarget{document, model, kNone, PoseTime{}, true}, drag.plan, delta))
        return true;
    for (usize i = 0; i < drag.nodes.size(); ++i)
        WriteTPoseCorrection(owner, drag.nodes[i], drag.turns[i], drag.sources[i]);
    return false;
}

} // namespace whiteout::flakes::edit

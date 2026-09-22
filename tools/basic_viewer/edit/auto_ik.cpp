#include "edit/auto_ik.h"

#include "edit/skin_motion.h"

#include <whiteout/models/wem/rigging/record.h>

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

u32 ParentOf(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return kNone;
    const u32 parent = tree.nodes[node].parent;
    return parent < tree.size() && parent != node ? parent : kNone;
}

RigRole RoleOf(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() ? tree.nodes[node].rig.role : RigRole::None;
}

bool IsJoint(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() && (tree.nodes[node].kind == wem::NodeKind::Bone ||
                                  tree.nodes[node].kind == wem::NodeKind::Helper);
}

bool IsRoot(const wem::NodeTree& tree, u32 node) {
    return IsJoint(tree, node) && ParentOf(tree, node) == kNone;
}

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

/// @p limb solved from the document's pose at @p when to @p goal, and keyed:
/// the Upper, then the Lower where that left it, then the End.
bool SolveAndKeyLimb(wem::Document& document, u32 model, u32 clip, const Limb& limb,
                     const PoseTime& when, const IkGoal& goal) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const NodePose now = PoseNodes(document, model, when);
    const LimbPress press = PressOf(now, limb);
    const LimbSolve solve = SolveLimb(press, SetupOf(tree, now, limb, press), goal);
    if (!solve.ok)
        return false;
    KeyTurn(document, model, clip, limb.upper, when, now, TurnAboutPoint(solve.upperDelta, press.upper));
    const NodePose turned = PoseNodes(document, model, when);
    KeyTurn(document, model, clip, limb.lower, when, turned,
            TurnAboutPoint(solve.lowerDelta, OriginOf(turned.frame[limb.lower])));
    if (goal.holdOrientation) {
        const NodePose bent = PoseNodes(document, model, when);
        KeyTurn(document, model, clip, limb.end, when, bent,
                TurnAboutPoint(solve.endDelta, OriginOf(bent.frame[limb.end])));
    }
    return true;
}

/// The knee swung about the hip-to-foot line toward @p target, the foot held.
bool SwivelAndKeyLimb(wem::Document& document, u32 model, u32 clip, const Limb& limb,
                      const PoseTime& when, const Vector3f& target) {
    const NodePose now = PoseNodes(document, model, when);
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
    KeyTurn(document, model, clip, limb.upper, when, now, TurnAboutPoint(solve.upperDelta, press.upper));
    const NodePose swung = PoseNodes(document, model, when);
    KeyTurn(document, model, clip, limb.end, when, swung,
            TurnAboutPoint(solve.endDelta, OriginOf(swung.frame[limb.end])));
    return true;
}

/// A chain of any length reaching @p goal with its tip: a limb's solve at two
/// joints, FABRIK above and below. The tip rides; it has no End to hold.
bool ReachAndKeyChain(wem::Document& document, u32 model, u32 clip, const std::vector<u32>& chain,
                      u32 tip, const PoseTime& when, const Vector3f& goal) {
    const NodePose now = PoseNodes(document, model, when);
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
        KeyTurn(document, model, clip, chain[0], when, now, TurnAboutPoint(solve.upperDelta, press.upper));
        const NodePose turned = PoseNodes(document, model, when);
        KeyTurn(document, model, clip, chain[1], when, turned,
                TurnAboutPoint(solve.lowerDelta, OriginOf(turned.frame[chain[1]])));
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
        const NodePose at = i == 0 ? now : PoseNodes(document, model, when);
        KeyTurn(document, model, clip, chain[i], when, at,
                TurnAboutPoint(solve.deltas[i], OriginOf(at.frame[chain[i]])));
    }
    return true;
}

/// Each rider root carried with its host (§4): turned and stepped so it keeps
/// the frame it had against the host at @p press. Hosts first, so a face rides
/// a rider who rides a mount.
void CarryRiders(wem::Document& document, u32 model, u32 clip, const std::vector<u32>& riders,
                 const PoseTime& when, const NodePose& press) {
    const wem::NodeTree& tree = document.models[model].nodes;
    for (const u32 rider : riders) {
        const u32 host = tree.nodes[rider].rig.ridesWith;
        if (host >= tree.size())
            continue;
        const NodePose now = PoseNodes(document, model, when);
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
        KeyTurn(document, model, clip, rider, when, now,
                TurnAboutPoint(wem::FromMatrix(delta).rotation.normalized(), from));
        const NodePose turned = PoseNodes(document, model, when);
        KeyStep(document, model, clip, rider, when, turned, to - from);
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

/// One time of the drag, from the document's pose there: the action, then the
/// holds, then the riders.
bool ApplyAt(wem::Document& document, u32 model, u32 clip, const AutoIkDrag& drag,
             const PoseTime& when, const Matrix44f& delta) {
    const NodePose press = PoseNodes(document, model, when);
    const Vector3f step = OriginOf(delta);
    switch (drag.action) {
    case AutoIkAction::Reach:
        for (const Limb& limb : drag.limbs) {
            IkGoal goal;
            goal.position = OriginOf(press.frame[limb.end]) + step;
            goal.orientation = WorldRotation(press.frame[limb.end]);
            if (!SolveAndKeyLimb(document, model, clip, limb, when, goal))
                return false;
        }
        break;
    case AutoIkAction::Swivel:
        if (drag.limbs.empty() ||
            !SwivelAndKeyLimb(document, model, clip, drag.limbs.front(), when,
                              OriginOf(press.frame[drag.limbs.front().lower]) + step))
            return false;
        break;
    case AutoIkAction::Body:
        for (const u32 body : drag.bodies) {
            if (drag.turn) {
                KeyTurn(document, model, clip, body, when, press,
                        TurnAboutPoint(wem::FromMatrix(delta).rotation.normalized(),
                                       OriginOf(press.frame[body])));
            } else {
                KeyStep(document, model, clip, body, when, press, step);
            }
        }
        break;
    case AutoIkAction::ChainReach:
        if (drag.chain.empty() ||
            !ReachAndKeyChain(document, model, clip, drag.chain, drag.tip, when,
                              OriginOf(press.frame[drag.tip]) + step))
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
        SolveAndKeyLimb(document, model, clip, limb, when, goal);
    }
    CarryRiders(document, model, clip, drag.riders, when, press);
    return true;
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

std::optional<Limb> LimbOf(const wem::NodeTree& tree, u32 node) {
    if (!IsJoint(tree, node))
        return std::nullopt;
    const RigRole role = RoleOf(tree, node);
    u32 end = kNone;
    if (role == RigRole::End) {
        end = node;
    } else if (role == RigRole::Upper || role == RigRole::Lower || role == RigRole::Hock) {
        // Down to the End through nothing but the limb's own joints.
        for (const u32 below : tree.subtree(node)) {
            if (below == node || RoleOf(tree, below) != RigRole::End)
                continue;
            bool through = true;
            for (u32 at = ParentOf(tree, below); at != node && at != kNone && through;
                 at = ParentOf(tree, at)) {
                const RigRole r = RoleOf(tree, at);
                through = r == RigRole::Lower || r == RigRole::Hock || r == RigRole::Twist;
            }
            if (through) {
                end = below;
                break;
            }
        }
    }
    if (end == kNone)
        return std::nullopt;

    // Up from the End: Twist bones and Hocks ride, then the Lower and the Upper.
    Limb limb;
    limb.end = end;
    std::vector<u32> hocks;
    u32 at = ParentOf(tree, end);
    while (at != kNone && (RoleOf(tree, at) == RigRole::Twist || RoleOf(tree, at) == RigRole::Hock)) {
        if (RoleOf(tree, at) == RigRole::Hock)
            hocks.push_back(at);
        else
            limb.riders.push_back(at);
        at = ParentOf(tree, at);
    }
    if (RoleOf(tree, at) != RigRole::Lower)
        return std::nullopt;
    limb.lower = at;
    at = ParentOf(tree, at);
    while (at != kNone && RoleOf(tree, at) == RigRole::Twist) {
        limb.riders.push_back(at);
        at = ParentOf(tree, at);
    }
    if (RoleOf(tree, at) != RigRole::Upper)
        return std::nullopt;
    limb.upper = at;
    if (!hocks.empty()) {
        limb.hock = hocks.back(); // the one nearest the Lower
        hocks.pop_back();
        limb.riders.insert(limb.riders.end(), hocks.begin(), hocks.end());
    }
    if (node != limb.upper && node != limb.lower && node != limb.end && node != limb.hock &&
        !Contains(limb.riders, node))
        return std::nullopt;
    return limb;
}

std::vector<u32> ChainAbove(const wem::NodeTree& tree, u32 tip, u32 length) {
    std::vector<u32> chain;
    for (u32 at = ParentOf(tree, tip); at != kNone && chain.size() < length; at = ParentOf(tree, at)) {
        // A root turned would swing everything under it: that is the Body's
        // move, or the stage's, never a reach.
        if (!IsJoint(tree, at) || RoleOf(tree, at) == RigRole::Body || IsRoot(tree, at))
            break;
        if (RoleOf(tree, at) == RigRole::Twist)
            continue;
        chain.push_back(at);
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
}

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

    // Plants (§6): a planted End below what moves holds — never the node being
    // dragged, and never a limb the drag itself turns.
    const NodePose press = PoseNodes(document, model, when);
    const std::vector<u32> moved = drag.action == AutoIkAction::Body ? drag.bodies : drag.chain;
    if (!moved.empty()) {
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
    for (const Limb& limb : drag.holds) {
        add(limb.upper);
        add(limb.lower);
        add(limb.end);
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
        ok = ApplyAt(document, model, keys.clip, drag, drag.when, delta);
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
            ok = ApplyAt(document, model, keys.clip, drag, when, scaled) && ok;
        }
    }
    if (!ok)
        ResetKeyDrag(document, model, keys);
    return ok;
}

} // namespace whiteout::flakes::edit

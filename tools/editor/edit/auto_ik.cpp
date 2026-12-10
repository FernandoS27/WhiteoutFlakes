#include "edit/auto_ik.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_keys.h"
#include "edit/foot_pivots.h"
#include "edit/ik_goals.h"
#include "edit/node_limbs.h"
#include "edit/skin_motion.h"
#include "edit/repose_edits.h"
#include "edit/repose_ik.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/rigging/followers.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/record.h>
#include <whiteout/models/wem/rigging/tpose.h>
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
    return wem::LimbPressOf(pose.frame, limb);
}

/// The hinge the Lower bends about (the plan's §3 step 2), the one a limb
/// stage solves with too (EDIT_MODE_ANIMATION_NEXT_PLAN.md K1).
LimbSetup SetupOf(const wem::NodeTree& tree, const NodePose& pose, const Limb& limb,
                  const LimbPress& press) {
    return wem::LimbSetupOf(tree, pose.frame, limb, press);
}

/// Where a drag's turns land: keys on @ref clip at @ref when, or — with
/// @ref repose — the model's pending repose, as its deltas. One solve, two
/// places to write it.
struct IkTarget {
    wem::Document& document;
    u32 model;
    u32 clip;
    PoseTime when;
    bool repose;
};

NodePose PoseAt(const IkTarget& at) {
    return at.repose ? PoseRepose(at.document, at.model) : PoseNodes(at.document, at.model, at.when);
}

void TurnAt(const IkTarget& at, u32 node, const NodePose& pose, const Matrix44f& delta) {
    if (at.repose)
        TurnReposeJoint(at.document.models[at.model], node, pose, WorldRotation(delta));
    else
        KeyTurn(at.document, at.model, at.clip, node, at.when, pose, delta);
}

/// The one translation a solve writes: a Body's step. Into the pending
/// repose it is the translation half of the Body's own delta, since the
/// re-bind now takes one (§5.1).
void StepAt(const IkTarget& at, u32 node, const NodePose& pose, const Vector3f& step) {
    if (at.repose) {
        wem::Model& owner = at.document.models[at.model];
        StepReposeJoint(owner, node, pose, ReposeDeltaOf(owner, node), step);
    } else {
        KeyStep(at.document, at.model, at.clip, node, at.when, pose, step);
    }
}

/// @p limb solved from the pose @p at stands it in to @p goal, and written:
/// the Upper, then the Lower where that left it, then the End. Then its
/// forearm's twist bones each take their share of @p shares
/// (EDIT_MODE_ANIMATION_NEXT_PLAN.md K5), and the End goes back to the goal's
/// rotation where one it rides turned it.
bool SolveAndWriteLimb(const IkTarget& at, const Limb& limb, const IkGoal& goal, bool* reached = nullptr,
                       std::span<const f32> shares = {}) {
    const wem::NodeTree& tree = at.document.models[at.model].nodes;
    const NodePose now = PoseAt(at);
    const LimbPress press = PressOf(now, limb);
    const LimbSolve solve = SolveLimb(press, SetupOf(tree, now, limb, press), goal);
    if (!solve.ok)
        return false;
    if (reached)
        *reached = *reached && solve.reached;
    TurnAt(at, limb.upper, now, TurnAboutPoint(solve.upperDelta, press.upper));
    const NodePose turned = PoseAt(at);
    TurnAt(at, limb.lower, turned, TurnAboutPoint(solve.lowerDelta, OriginOf(turned.frame[limb.lower])));
    if (!goal.holdOrientation)
        return true;
    const NodePose bent = PoseAt(at);
    TurnAt(at, limb.end, bent, TurnAboutPoint(solve.endDelta, OriginOf(bent.frame[limb.end])));
    if (shares.empty())
        return true;
    // Only the bones with a share: a rig whose clips never turn its twist
    // bones keys exactly what it did before followers.
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    const f32 endTwist = wem::ForearmTwist(PoseAt(at).frame, rest, limb, limb.end);
    bool twisted = false;
    for (const u32 twist : wem::ForearmTwists(tree, limb, rest)) {
        const f32 share = twist < shares.size() ? shares[twist] : 0.0f;
        if (share == 0.0f)
            continue;
        const NodePose pose = PoseAt(at);
        TurnAt(at, twist, pose,
               TurnAboutPoint(wem::TwistFollowTurn(pose.frame, rest, limb, twist, share, endTwist),
                              OriginOf(pose.frame[twist])));
        twisted = true;
    }
    if (twisted) {
        const NodePose after = PoseAt(at);
        const Quaternion back = (goal.orientation * WorldRotation(after.frame[limb.end]).inverse()).normalized();
        if (std::abs(back.w) < 0.9999999f)
            TurnAt(at, limb.end, after, TurnAboutPoint(back, OriginOf(after.frame[limb.end])));
    }
    return true;
}

/// The knee swung about the hip-to-foot line toward @p target, the foot held.
bool SwivelAndWriteLimb(const IkTarget& at, const Limb& limb, const Vector3f& target) {
    const NodePose now = PoseAt(at);
    const LimbPress press = PressOf(now, limb);
    const std::optional<f32> angle = wem::PoleSwivel(press, target);
    // A knee on the line has no side to swing from.
    if (!angle)
        return false;
    const LimbSolve solve = SwivelLimb(press, *angle);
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

} // namespace

namespace {

/// Whether @p rider really rides its host at @p now (§4): its offset to the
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
bool RidesAt(const wem::NodeTree& tree, u32 rider, const NodePose& now, f32 height, const NodePose& rest) {
    const u32 host = tree.nodes[rider].rig.ridesWith;
    const Matrix44f was = rest.frame[rider] * Matrix44f::inverse(rest.frame[host]);
    const Matrix44f is = now.frame[rider] * Matrix44f::inverse(now.frame[host]);
    if ((OriginOf(is) - OriginOf(was)).length() >= kCarryMove * height)
        return false;
    const Quaternion a = wem::FromMatrix(was).rotation.normalized();
    const Quaternion b = wem::FromMatrix(is).rotation.normalized();
    const f32 dot = std::min(1.0f, std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
    return 2.0f * std::acos(dot) * 180.0f / kPi < kCarryTurnDeg;
}

/// Every rider root that rides in @p now — a clip's pose, or the pending
/// repose — hosts first.
std::vector<u32> RidersOf(const wem::Document& document, u32 model, const NodePose& now) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const f32 height = RigHeight(tree);
    const NodePose rest = PoseNodes(document, model, PoseTime{});
    std::vector<u32> riders;
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 host = tree.nodes[n].rig.ridesWith;
        if (MayStep(tree, n) && host < tree.size() && host != n && RidesAt(tree, n, now, height, rest))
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
bool ApplyAt(const IkTarget& at, const AutoIkDrag& drag, const Matrix44f& delta, bool* reached = nullptr) {
    const NodePose press = PoseAt(at);
    const Vector3f step = OriginOf(delta);
    // Reposing's Mirror: the partner limbs take the step seen across the
    // figure's plane.
    const Vector3f across = step - drag.across * (2.0f * step.dot(drag.across));
    switch (drag.action) {
    case AutoIkAction::Reach:
        for (const std::vector<Limb>* limbs : {&drag.limbs, &drag.mirrored}) {
            const bool dragged = limbs == &drag.limbs;
            for (const Limb& limb : *limbs) {
                IkGoal goal;
                goal.position = OriginOf(press.frame[limb.end]) + (dragged ? step : across);
                goal.orientation = dragged && drag.endOrientation ? *drag.endOrientation
                                                                  : WorldRotation(press.frame[limb.end]);
                // A foot roll (K6): the End's whole frame turned about the
                // pivot, and the limb reaches for where that leaves the ankle.
                if (dragged && drag.pivot) {
                    const Matrix44f rolled = press.frame[limb.end] * delta;
                    goal.position = OriginOf(rolled);
                    goal.orientation = WorldRotation(rolled);
                }
                // A partner out of reach stops short; only the limb dragged refuses.
                if (!SolveAndWriteLimb(at, limb, goal, dragged ? reached : nullptr, drag.twistShares) && dragged)
                    return false;
                if (dragged && drag.pole)
                    SwivelAndWriteLimb(at, limb, *drag.pole);
                // At the ball the toes stay flat: the Toe keeps its world turn.
                if (dragged && drag.pivot && drag.holdToes) {
                    const wem::NodeTree& tree = at.document.models[at.model].nodes;
                    if (const u32 toe = ToeOf(tree, limb.end); toe != kNone) {
                        const NodePose now = PoseAt(at);
                        const Quaternion back =
                            (WorldRotation(press.frame[toe]) * WorldRotation(now.frame[toe]).inverse()).normalized();
                        TurnAt(at, toe, now, TurnAboutPoint(back, OriginOf(now.frame[toe])));
                    }
                }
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
        SolveAndWriteLimb(at, limb, goal, nullptr, drag.twistShares);
    }
    CarryRiders(at, drag.riders, press);
    // A held head keeps looking where it looked (K7): its world turn back.
    for (const u32 head : drag.turnHolds) {
        const NodePose now = PoseAt(at);
        if (head >= now.frame.size())
            continue;
        const Quaternion back = (WorldRotation(press.frame[head]) * WorldRotation(now.frame[head]).inverse()).normalized();
        if (std::abs(back.w) < 0.9999999f)
            TurnAt(at, head, now, TurnAboutPoint(back, OriginOf(now.frame[head])));
    }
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
    // A Head planted Always keeps its world turn while what it hangs from
    // moves (EDIT_MODE_ANIMATION_NEXT_PLAN.md K7). By role it is free.
    for (u32 head = 0; head < tree.size(); ++head) {
        if (RoleOf(tree, head) != RigRole::Head || tree.nodes[head].rig.plant != wem::RigPlant::Always ||
            Contains(drag.turnHolds, head) || Contains(drag.chain, head) || head == drag.tip)
            continue;
        bool below = false;
        for (const u32 node : moved)
            below = below || (node != head && Under(tree, head, node));
        if (below)
            drag.turnHolds.push_back(head);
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
             const NodePose& pose, const Matrix44f& delta, bool onCurve) {
    const NodeSolveFrame at = SolveFrameOf(document.models[model].nodes, pose, node);
    const std::vector<u8> value = SolveKey(at, KeyTool::Rotate, delta, Vector3f{1, 1, 1});
    std::vector<u8> before(sizeof(Quaternion));
    std::memcpy(before.data(), &at.r, sizeof(Quaternion));
    WriteKey(document, model, clip, node, kTrsRotation, when.ms, value, before, onCurve);
}

void KeyStep(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Vector3f& step, bool onCurve) {
    const NodeSolveFrame at = SolveFrameOf(document.models[model].nodes, pose, node);
    const std::vector<u8> value =
        SolveKey(at, KeyTool::Move, Matrix44f::translation(step), Vector3f{1, 1, 1});
    std::vector<u8> before(sizeof(Vector3f));
    std::memcpy(before.data(), &at.t, sizeof(Vector3f));
    WriteKey(document, model, clip, node, kTrsTranslation, when.ms, value, before, onCurve);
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

u32 IkStandIn(const wem::NodeTree& tree, u32 node, TransformTool tool) {
    if (node >= tree.size())
        return node;
    u32 stand = kNone;
    if (tree.nodes[node].kind == wem::NodeKind::Attachment) {
        // An attachment marks where a limb ends: on the End, or on a Twist
        // riding the End's side of the Lower, as the HD hands' do.
        u32 joint = ParentOf(tree, node);
        for (u32 steps = 0; joint != kNone && !IsJoint(tree, joint) && steps <= tree.size(); ++steps)
            joint = ParentOf(tree, joint);
        for (u32 end = 0; joint != kNone && end < tree.size() && stand == kNone; ++end) {
            const std::optional<Limb> limb = RoleOf(tree, end) == RigRole::End ? LimbOf(tree, end) : std::nullopt;
            if (limb && (joint == end || (Contains(limb->riders, joint) && Under(tree, joint, limb->lower))))
                stand = end;
        }
    } else if (IsJoint(tree, node)) {
        // A pelvis between the Body and the legs (the two-handed footman's
        // Helper_Pelvis): moved alone, it carries the feet through the floor.
        const RigRole role = RoleOf(tree, node);
        const u32 body = ParentOf(tree, node);
        const bool ownGesture = role == RigRole::Body || role == RigRole::Upper || role == RigRole::Lower ||
                                role == RigRole::Hock || role == RigRole::End;
        if (!ownGesture && body != kNone && RoleOf(tree, body) == RigRole::Body && MayStep(tree, body)) {
            for (u32 end = 0; end < tree.size() && stand == kNone; ++end) {
                const std::optional<Limb> limb = RoleOf(tree, end) == RigRole::End ? LimbOf(tree, end) : std::nullopt;
                if (limb && tree.nodes[end].rig.limb == wem::RigLimb::Leg && Under(tree, limb->upper, node))
                    stand = body;
            }
        }
    }
    return stand != kNone && ActionOf(tree, stand, tool) != AutoIkAction::Fk ? stand : node;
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

namespace {

/// §4's table over the rig record, with no IK stage asked.
AutoIkDrag PlanRig(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                   TransformTool tool, u32 chainLength, const PoseTime& when, bool atPress, bool mirrored) {
    AutoIkDrag drag;
    drag.when = when;
    if (model >= document.models.size() || (tool != TransformTool::Move && tool != TransformTool::Rotate))
        return drag;
    const wem::NodeTree& tree = document.models[model].nodes;
    chainLength = std::clamp(chainLength, kChainLengthMin, kChainLengthMax);
    std::vector<u32> pressed;
    for (const u32 node : nodes)
        if (const u32 at = IkStandIn(tree, node, tool); !Contains(pressed, at))
            pressed.push_back(at);
    primary = IkStandIn(tree, primary, tool);

    // P9: one node reads the table; several are sorted into Ends, Bodies and
    // anything else.
    std::vector<u32> ends;
    std::vector<u32> bodies;
    std::vector<u32> heads;
    bool other = false;
    for (const u32 node : pressed) {
        if (RoleOf(tree, node) == RigRole::End && LimbOf(tree, node))
            ends.push_back(node);
        else if (RoleOf(tree, node) == RigRole::Body && MayStep(tree, node))
            bodies.push_back(node);
        else if (RoleOf(tree, node) == RigRole::Head)
            heads.push_back(node);
        else
            other = true;
    }
    // A Head picked with a Body holds its turn as an End picked with one holds
    // its place (K7); with no Body it is any other node.
    if (!heads.empty() && bodies.empty())
        other = true;
    if (pressed.size() <= 1 || (ends.size() + bodies.size() == 1 && heads.empty() && !other)) {
        const u32 node = pressed.empty() ? primary : pressed.front();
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
    } else if (!other && !bodies.empty() && (!ends.empty() || !heads.empty())) {
        drag.action = AutoIkAction::Body;
        drag.turn = tool == TransformTool::Rotate;
        for (const u32 body : bodies)
            for (const u32 root : FigureOf(tree, body))
                if (!Contains(drag.bodies, root))
                    drag.bodies.push_back(root);
        for (const u32 end : ends)
            drag.holds.push_back(*LimbOf(tree, end));
        drag.turnHolds = heads;
    } else {
        drag.action = AutoIkAction::Fk;
    }
    if (drag.action == AutoIkAction::Fk || !atPress)
        return drag;

    const NodePose press = PoseNodes(document, model, when);
    AddPlants(tree, drag, press);
    drag.riders = RidersOf(document, model, press);
    if (mirrored)
        AddMirroredLimbs(document, model, drag, press);
    return drag;
}

/// The plan for a press @p handle takes (EDIT_MODE_LIMB_IK_DESIGN.md §4.2):
/// the End's Reach or the Lower's swivel on the stage's own limb, a goal
/// pressed as its End and a pole as its Lower; a chain stage's reach with its
/// tip. The rig's plan where it names the same limb, plants and riders found.
AutoIkDrag PlanIk(const wem::Document& document, u32 model, const IkHandle& handle, TransformTool tool,
                  u32 chainLength, const PoseTime& when, bool atPress, bool mirrored) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::PoseStage& stage = document.models[model].poseStages[handle.stage];
    const bool knee = handle.part == IkPart::Lower || handle.part == IkPart::Pole;
    AutoIkDrag drag;
    if (stage.kind == wem::StageKind::LimbIk) {
        Limb limb = wem::IkLimbOf(tree, stage);
        if (const std::optional<Limb> named = LimbOf(tree, limb.end);
            named && named->upper == limb.upper && named->lower == limb.lower)
            limb = *named;
        const u32 stand = knee ? limb.lower : limb.end;
        if (tool == TransformTool::Move) {
            const u32 one[] = {stand};
            drag = PlanRig(document, model, one, stand, tool, chainLength, when, atPress, mirrored);
        }
        const AutoIkAction want = knee ? AutoIkAction::Swivel : AutoIkAction::Reach;
        if (drag.action != want || drag.limbs.empty() || drag.limbs.front().end != limb.end) {
            drag = AutoIkDrag{};
            drag.when = when;
            drag.action = want;
            drag.limbs = {limb};
            drag.tip = stand;
        }
        // Rotate turns the End's whole frame about where it stands.
        if (tool == TransformTool::Rotate)
            drag.pivot = OriginOf(PoseNodes(document, model, when).frame[limb.end]);
    } else if (SolvesOwnDrags(stage.kind)) {
        // Every joint the solve turns, the End too (`ApplyKeptHandle`).
        drag.when = when;
        drag.action = AutoIkAction::ChainReach;
        drag.chain = stage.driven;
        drag.tip = handle.held;
        if (tool == TransformTool::Rotate)
            drag.pivot = OriginOf(PoseNodes(document, model, when).frame[handle.end]);
    } else {
        drag.when = when;
        drag.action = AutoIkAction::ChainReach;
        drag.chain.assign(stage.driven.begin(), stage.driven.end() - 1);
        drag.tip = stage.driven.back();
    }
    drag.ik = handle;
    return drag;
}

/// The handle one node pressed on a chain under IK takes. At weight 0 a press
/// on the End or the Lower is the rig's plan, as it always was; one on the
/// goal or the pole drags the bones as the End or the Lower would.
std::optional<IkHandle> HandleFor(const wem::Document& document, u32 model, std::span<const u32> nodes,
                                  u32 primary, TransformTool tool, const PoseTime& when) {
    if (model >= document.models.size() || nodes.size() > 1)
        return std::nullopt;
    const u32 node = IkStandIn(document.models[model].nodes, nodes.empty() ? primary : nodes.front(), tool);
    const IkHandle handle = IkHandleOf(document, model, node, tool, when);
    const bool own = handle.part == IkPart::End || handle.part == IkPart::Lower || handle.part == IkPart::Between;
    if (handle.stage == wem::kInvalidIndex || (handle.weight <= 0.0f && own))
        return std::nullopt;
    return handle;
}

} // namespace

bool TakesIkHandle(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                   TransformTool tool, const PoseTime& when) {
    return HandleFor(document, model, nodes, primary, tool, when).has_value();
}

AutoIkDrag PlanAutoIk(const wem::Document& document, u32 model, std::span<const u32> nodes,
                      u32 primary, TransformTool tool, u32 chainLength, const PoseTime& when,
                      bool atPress, bool mirrored) {
    if (const std::optional<IkHandle> handle = HandleFor(document, model, nodes, primary, tool, when))
        return PlanIk(document, model, *handle, tool, chainLength, when, atPress, mirrored);
    return PlanRig(document, model, nodes, primary, tool, chainLength, when, atPress, mirrored);
}

void AttachIkHandle(const wem::Document& document, u32 model, AutoIkDrag& drag, u32 end, TransformTool tool) {
    const IkHandle handle = IkHandleOf(document, model, end, tool, drag.when);
    if (handle.stage != wem::kInvalidIndex && handle.part == IkPart::End && handle.weight > 0.0f &&
        drag.action == AutoIkAction::Reach)
        drag.ik = handle;
}

/// Each of @p drag's limbs' partner across the figure (`BuildBoneMirror` on
/// Y), into `mirrored`: Reposing's and Animations' Mirror read one list.
static void AddPartnerLimbs(const wem::NodeTree& tree, AutoIkDrag& drag) {
    const std::vector<wem::skinning::BoneMirror> mirror =
        wem::skinning::BuildBoneMirror(tree, wem::skinning::MirrorAxis::Y);
    for (const Limb& limb : drag.limbs) {
        const u32 partner = limb.end < mirror.size() ? mirror[limb.end].node : kNone;
        if (partner >= tree.size() || partner == limb.end)
            continue;
        const std::optional<Limb> other = LimbOf(tree, partner);
        // Not one the drag already moves: two hands picked together each take
        // the drag as it is.
        if (other && std::none_of(drag.limbs.begin(), drag.limbs.end(),
                                  [&](const Limb& one) { return one.end == other->end; }) &&
            std::none_of(drag.mirrored.begin(), drag.mirrored.end(),
                         [&](const Limb& one) { return one.end == other->end; }))
            drag.mirrored.push_back(*other);
    }
}

void AddMirroredLimbs(const wem::Document& document, u32 model, AutoIkDrag& drag, const NodePose& press) {
    if (model >= document.models.size() ||
        (drag.action != AutoIkAction::Reach && drag.action != AutoIkAction::Swivel))
        return;
    AddPartnerLimbs(document.models[model].nodes, drag);
    if (!drag.mirrored.empty())
        drag.across = MirrorNormalAt(document, model, press);
}

Vector3f MirrorNormalAt(const wem::Document& document, u32 model, const NodePose& pose) {
    if (model >= document.models.size() || pose.frame.size() < document.models[model].nodes.size())
        return Vector3f{0, 1, 0};
    std::vector<wem::Transform> at;
    at.reserve(pose.frame.size());
    for (const Matrix44f& frame : pose.frame)
        at.push_back(wem::FromMatrix(frame));
    const wem::RigDirections posed = wem::DirectionsOf(document.models[model], at);
    if (posed.hips.length_squared() > 0.0f)
        return posed.hips.normalized();
    if (posed.shoulders.length_squared() > 0.0f)
        return posed.shoulders.normalized();
    return Vector3f{0, 1, 0};
}

Matrix44f MirroredDelta(const Matrix44f& delta, const Vector3f& across) {
    // A step reflected; a turn about the reflected axis, the other way round,
    // which for a quaternion is its vector part reflected and negated.
    const Vector3f step = OriginOf(delta);
    const Vector3f reflected = step - across * (2.0f * step.dot(across));
    const Quaternion turn = WorldRotation(delta);
    const Vector3f axis{turn.x, turn.y, turn.z};
    const Vector3f mirrored = across * (2.0f * axis.dot(across)) - axis;
    const Quaternion back = Quaternion{mirrored.x, mirrored.y, mirrored.z, turn.w}.normalized();
    return TurnAboutPoint(back, Vector3f{0, 0, 0}) * Matrix44f::translation(reflected);
}

bool PlanFootRoll(const wem::NodeTree& tree, AutoIkDrag& drag, u32 end, const Vector3f& pivot, bool holdToes) {
    const std::optional<Limb> limb = LimbOf(tree, end);
    if (!limb || limb->end != end)
        return false;
    drag.action = AutoIkAction::Reach;
    drag.limbs = {*limb};
    drag.tip = end;
    drag.pivot = pivot;
    drag.holdToes = holdToes;
    return true;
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
    for (const u32 node : drag.turnHolds)
        add(node);
    // The twist bones that take a share (K5), and a rolled foot's Toe (K6).
    if (!drag.twistShares.empty()) {
        const std::vector<Matrix44f> rest = wem::RestFrames(tree);
        for (const std::vector<Limb>* limbs : {&drag.limbs, &drag.holds, &drag.mirrored})
            for (const Limb& limb : *limbs)
                for (const u32 twist : wem::ForearmTwists(tree, limb, rest))
                    if (twist < drag.twistShares.size() && drag.twistShares[twist] != 0.0f)
                        add(twist);
    }
    if (drag.pivot && drag.holdToes)
        for (const Limb& limb : drag.limbs)
            add(ToeOf(tree, limb.end));
    if (drag.ik && drag.ik->keysControls)
        for (const u32 control : drag.ik->controls)
            add(control);
    return nodes;
}

namespace {

/// @p place, a goal for @p stage's limb, pulled in to where soft reach runs
/// out (EDIT_MODE_LIMB_IK_DESIGN.md §4.3): `AskedReach`'s cap from the Upper,
/// measured on the chain's own keys at @p when. Past it the hand moves no
/// further, and a goal left there would stand ahead of the hand.
Vector3f CappedReach(wem::Document& document, u32 model, u32 index, const PoseTime& when, const Vector3f& place) {
    const wem::PoseStage& stage = document.models[model].poseStages[index];
    if (stage.kind != wem::StageKind::LimbIk || stage.driven.size() != 3)
        return place;
    const u32 one[] = {index};
    const StagesOff off(document, model, one);
    const NodePose own = PoseNodes(document, model, when);
    const Vector3f upper = OriginOf(own.frame[stage.driven[0]]);
    const Vector3f lower = OriginOf(own.frame[stage.driven[1]]);
    const Vector3f end = OriginOf(own.frame[stage.driven[2]]);
    const f32 length = (lower - upper).length() + (end - lower).length();
    const f32 cap = wem::AskedReach(length, (end - upper).length(), length);
    const Vector3f out = place - upper;
    return out.length() > cap ? upper + out.normalized() * cap : place;
}

/// @p frame standing at @p place, and turned to @p turn where given.
void Stand(Matrix44f& frame, const Vector3f& place, const std::optional<Quaternion>& turn = std::nullopt) {
    if (turn) {
        wem::Transform at;
        at.rotation = turn->normalized();
        frame = wem::ToMatrix(at);
    }
    frame.data[3][0] = place.x;
    frame.data[3][1] = place.y;
    frame.data[3][2] = place.z;
}

/// @p stage's line of sight as @p frame has its End: its `axis`, a unit world
/// direction.
Vector3f SightAt(const wem::PoseStage& stage, const Matrix44f& frame) {
    Vector3f sight{0, 0, 0};
    for (int r = 0; r < 3; ++r)
        sight = sight + Vector3f{frame.data[r][0], frame.data[r][1], frame.data[r][2]} *
                            (r == 0 ? stage.axis.x : r == 1 ? stage.axis.y : stage.axis.z);
    return sight.length() > 1e-9f ? sight.normalized() : kForward;
}

/// `ApplyIkHandle` for a chain that plays under its solve
/// (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5, §6.3). At weight 1 the one control is
/// keyed, and a control past what its chain reaches where its joint stands
/// (Q5). Below it the pose the drag leaves is the stage's own solve over what
/// is shown, every control on its joint but the one dragged: the chain's keys
/// take that pose, and above weight 0 every control is keyed on it, so both
/// sides show it. Under Rotate the End's turn goes to the goal that gives it
/// one, or to a looked-at target, put out on the new line of sight.
bool ApplyKeptHandle(wem::Document& document, u32 model, const KeyDrag& keys, const AutoIkDrag& drag,
                     const wem::PoseStage& stage, const Matrix44f& delta, bool* reached) {
    const IkHandle& ik = *drag.ik;
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::IkTraits& traits = *wem::IkTraitsOf(stage.kind);
    const u32 end = stage.driven.back();
    const u32 clip = keys.clip;
    const u32 ms = drag.when.ms;
    const Vector3f step = OriginOf(delta);
    const bool turning = drag.pivot.has_value();
    const Quaternion turn = WorldRotation(delta);
    const NodePose shown = PoseNodes(document, model, drag.when);
    f32 length = 0.0f;
    for (usize i = 0; i + 1 < stage.driven.size(); ++i)
        length += (OriginOf(shown.frame[stage.driven[i + 1]]) - OriginOf(shown.frame[stage.driven[i]])).length();
    const Vector3f head = OriginOf(shown.frame[end]);
    // A looked-at target keeps how far out it stands.
    const f32 away = (OriginOf(shown.frame[ik.goal]) - head).length();
    // A curve's point holds no joint: it moves from where it stands itself.
    const Vector3f grabbed =
        OriginOf(shown.frame[ik.part == IkPart::Goal || (traits.reaches && !traits.holdsJoints) ? ik.control : ik.held]);

    if (ik.weight >= 1.0f) {
        if (turning && !traits.reaches) {
            KeyControlAt(document, model, clip, ik.goal, ms,
                         head + Rotate(turn, SightAt(stage, shown.frame[end])) * away, std::nullopt);
            return true;
        }
        if (turning) {
            KeyControlAt(document, model, clip, ik.goal, ms, std::nullopt,
                         wem::GoalRotationFromEnd(tree, ik.goal, end,
                                                  (turn * WorldRotation(shown.frame[end])).normalized()));
            return true;
        }
        const Vector3f place = OriginOf(shown.frame[ik.control]) + step;
        KeyControlAt(document, model, clip, ik.control, ms, place, std::nullopt);
        // A curve's point holds no joint, so none can fall short of it.
        if (!traits.reaches || !traits.holdsJoints)
            return true;
        const Vector3f landed = OriginOf(PoseNodes(document, model, drag.when).frame[ik.held]);
        const bool fell = (landed - place).length() > 1e-4f * length;
        if (fell)
            KeyControlAt(document, model, clip, ik.control, ms, landed, std::nullopt);
        if (reached)
            *reached = *reached && !fell;
        return true;
    }

    // The controls where they stand on what is shown, and the drag.
    std::vector<Matrix44f> frames = shown.frame;
    const wem::IkControls on = wem::IkControlsFor(tree, frames, stage);
    if (on.goal)
        Stand(frames[ik.goal], *on.goal, on.goalTurn);
    const std::vector<u32> inner = wem::IkInnerOf(tree, stage);
    for (usize k = 0; k < inner.size() && k < on.inner.size(); ++k)
        Stand(frames[inner[k]], on.inner[k]);
    Vector3f asked = grabbed + step;
    if (turning && !traits.reaches)
        asked = head + Rotate(turn, SightAt(stage, shown.frame[end])) * away;
    if (turning && traits.reaches)
        Stand(frames[ik.goal], OriginOf(frames[ik.goal]),
              wem::GoalRotationFromEnd(tree, ik.goal, end, (turn * WorldRotation(shown.frame[end])).normalized()));
    else
        Stand(frames[ik.control], asked);
    const wem::IkTurns turns = wem::SolveIk(tree, frames, stage, wem::IkAskAt(tree, frames, stage));
    if (!turns.ok)
        return false;
    // The pose it leaves: each joint turned by its own turn and those above it,
    // where a Rope that stretched puts it.
    NodePose left = shown;
    Quaternion carried{0, 0, 0, 1};
    const bool placed = turns.places.size() == stage.driven.size();
    for (usize j = 0; j < stage.driven.size() && j < turns.deltas.size(); ++j) {
        carried = (turns.deltas[j] * carried).normalized();
        const u32 joint = stage.driven[j];
        Stand(left.frame[joint], placed ? turns.places[j] : OriginOf(shown.frame[joint]),
              carried * WorldRotation(shown.frame[joint]));
    }
    const u32 one[] = {ik.stage};
    NodePose own;
    {
        const StagesOff off(document, model, one);
        KeyIkChainAt(document, model, ik.stage, clip, ms, left);
        own = PoseNodes(document, model, drag.when);
    }
    if (reached && traits.reaches && traits.holdsJoints && !turning)
        *reached = *reached && (OriginOf(own.frame[ik.held]) - asked).length() <= 1e-4f * length;
    if (!ik.keysControls)
        return true;
    if (traits.reaches) {
        KeyIkControlsAt(document, model, ik.stage, clip, ms, own);
        // A curve's points where the solve read them: a fit to the pose it
        // left stands them elsewhere, on nearly the same curve.
        if (!traits.holdsJoints)
            for (const u32 control : ik.controls)
                KeyControlAt(document, model, clip, control, ms, OriginOf(frames[control]), std::nullopt);
    } else {
        KeyControlAt(document, model, clip, ik.goal, ms,
                     OriginOf(own.frame[end]) + SightAt(stage, own.frame[end]) * away, std::nullopt);
    }
    return true;
}

/// `ApplyAutoIk` under an IK stage: the chain solved below weight 1 with the
/// stage off, the joint grabbed sent where the drawn one goes; then above 0
/// the goal keyed where the End goes, or the pole where the knee swings.
bool ApplyIkHandle(wem::Document& document, u32 model, const KeyDrag& keys, const AutoIkDrag& drag,
                   const Matrix44f& delta, u32 blendMs, bool* reached) {
    const IkHandle& ik = *drag.ik;
    if (ik.stage >= document.models[model].poseStages.size())
        return false;
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::PoseStage stage = document.models[model].poseStages[ik.stage];
    if (SolvesOwnDrags(stage.kind))
        return ApplyKeptHandle(document, model, keys, drag, stage, delta, reached);
    const u32 end = stage.driven.back();
    const bool swivel = drag.action == AutoIkAction::Swivel && !drag.limbs.empty();
    const u32 grabbed = swivel ? drag.limbs.front().lower : drag.tip;
    const Vector3f step = OriginOf(delta);
    // Both sides as they stand at the press, read before anything is written.
    const NodePose shown = PoseNodes(document, model, drag.when);
    const NodePose solved = PoseAtIkWeight(document, model, ik.stage, drag.when, 1.0f);
    if (ik.keysBones) {
        AutoIkDrag bones = drag;
        bones.ik.reset();
        const u32 one[] = {ik.stage};
        const StagesOff off(document, model, one);
        Matrix44f moved = delta;
        if (blendMs == 0 && !bones.pivot && bones.mirrored.empty() && grabbed < tree.size()) {
            const NodePose own = PoseNodes(document, model, drag.when);
            moved = Matrix44f::translation(step + OriginOf(shown.frame[grabbed]) - OriginOf(own.frame[grabbed]));
        }
        if (!ApplyAutoIk(document, model, keys, bones, moved, blendMs, reached))
            return false;
    }
    if (!ik.keysControls)
        return true;
    const u32 clip = keys.clip;
    const u32 ms = drag.when.ms;
    if (ik.part == IkPart::End || ik.part == IkPart::Goal) {
        const Matrix44f& was = shown.frame[end];
        const Matrix44f to = drag.pivot ? was * delta : was * Matrix44f::translation(step);
        // The goal keeps how far it stood past its End: a limb at full stretch
        // has it ahead of the hand.
        const Vector3f ahead = OriginOf(solved.frame[ik.goal]) - OriginOf(solved.frame[end]);
        const Vector3f place = CappedReach(document, model, ik.stage, drag.when, OriginOf(to) + ahead);
        std::optional<Quaternion> turn;
        if ((drag.pivot || drag.endOrientation) && wem::IkGoalTurnsEnd(stage))
            turn = wem::GoalRotationFromEnd(tree, ik.goal, end,
                                            drag.endOrientation ? *drag.endOrientation : WorldRotation(to));
        KeyControlAt(document, model, clip, ik.goal, ms, place, turn);
        if (drag.pole && ik.pole != kNone)
            KeyControlAt(document, model, clip, ik.pole, ms, *drag.pole, std::nullopt);
        // Reached as the chain's own solve says it: the End within 1e-4 of
        // the chain's length of where it was sent.
        if (reached && !ik.keysBones) {
            f32 length = 0.0f;
            for (usize i = 0; i + 1 < stage.driven.size(); ++i)
                length += (OriginOf(solved.frame[stage.driven[i + 1]]) - OriginOf(solved.frame[stage.driven[i]])).length();
            const Vector3f landed = OriginOf(PoseNodes(document, model, drag.when).frame[end]);
            *reached = *reached && (landed - OriginOf(to)).length() <= length * 1e-4f;
        }
        return true;
    }
    if (ik.pole == kNone)
        return true;
    // The pole: dragged as itself, or swung about the top-to-End line by the
    // angle the knee swings toward the pointer, as Auto IK swings the knee.
    const Vector3f top = OriginOf(solved.frame[stage.driven.front()]);
    const Vector3f was = OriginOf(solved.frame[ik.pole]);
    Vector3f place = was + step;
    if (ik.part == IkPart::Lower) {
        const Limb limb = wem::IkLimbOf(tree, stage);
        const std::optional<f32> angle =
            wem::PoleSwivel(PressOf(solved, limb), OriginOf(shown.frame[limb.lower]) + step);
        const Vector3f line = OriginOf(solved.frame[end]) - top;
        if (!angle || line.length() < 1e-6f)
            return true;
        place = top + Rotate(Quaternion::from_axis_angle(line.normalized(), *angle), was - top);
    }
    KeyControlAt(document, model, clip, ik.pole, ms, place, std::nullopt);
    return true;
}

} // namespace

bool ApplyAutoIk(wem::Document& document, u32 model, const KeyDrag& keys, const AutoIkDrag& drag,
                 const Matrix44f& delta, u32 blendMs, bool* reached) {
    ResetKeyDrag(document, model, keys);
    if (model >= document.models.size() || drag.action == AutoIkAction::Fk)
        return false;
    if (drag.ik)
        return ApplyIkHandle(document, model, keys, drag, delta, blendMs, reached);
    bool ok = true;
    if (blendMs == 0 || drag.when.clip >= document.clips.size()) {
        ok = ApplyAt(IkTarget{document, model, keys.clip, drag.when, false}, drag, delta, reached);
    } else {
        // Blend (§7): every key time in the window, each solved on its own
        // from the clip as it stood there, the drag scaled by a cosine that is
        // 1 at the playhead and 0 at the window's edges. Every node the drag
        // writes is pinned at every one of those times first, with the value
        // it already shows, so a key written at one time never bends the curve
        // through another.
        const wem::NodeTree& tree = document.models[model].nodes;
        // Whole (P4): every key time of every node the drag writes.
        const bool whole = blendMs == kBlendWhole;
        const auto timesOf = [&](const AutoIkDrag& of) {
            std::vector<u32> times;
            for (const u32 node : AutoIkNodes(tree, of))
                for (const u32 t : MovingTimes(document, model, drag.when.clip, node, kTrsAll))
                    if (whole || (t + blendMs > drag.when.ms && t < drag.when.ms + blendMs))
                        times.push_back(t);
            times.push_back(drag.when.ms);
            std::sort(times.begin(), times.end());
            times.erase(std::unique(times.begin(), times.end()), times.end());
            return times;
        };
        // Plants are found at each time too: on a walk the feet take turns,
        // and a foot down there holds there though it was up at the press. The
        // limbs any time plants are pinned with the rest.
        const auto plantsAt = [&](AutoIkDrag& into, u32 t) {
            if (t != drag.when.ms)
                AddPlants(tree, into, PoseNodes(document, model, PoseTime{drag.when.clip, t, static_cast<i32>(t)}));
        };
        AutoIkDrag widened = drag;
        for (const u32 t : timesOf(drag))
            plantsAt(widened, t);
        const std::vector<u32> times = timesOf(widened);
        const std::vector<u32> nodes = AutoIkNodes(tree, widened);
        for (const u32 t : times) {
            const PoseTime when{drag.when.clip, t, static_cast<i32>(t)};
            const NodePose pose = PoseNodes(document, model, when);
            for (const u32 node : nodes) {
                const NodeSolveFrame at = SolveFrameOf(tree, pose, node);
                const u8 kinds = KindsWritten(widened, node);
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
        // A foot roll's pivot rides the foot: in its frame at the press, then
        // wherever each key time stands it.
        const u32 rolled = drag.pivot && !drag.limbs.empty() ? drag.limbs.front().end : kNone;
        Vector3f pivotInFoot{0, 0, 0};
        if (rolled != kNone)
            pivotInFoot = ::whiteout::transform_point(
                *drag.pivot, Matrix44f::inverse(PoseNodes(document, model, drag.when).frame[rolled]));
        for (const u32 t : times) {
            const f32 weight = BlendWeight(t, drag.when.ms, blendMs);
            Matrix44f scaled = Matrix44f::translation(step * weight);
            // A Body's turn is about each Body root's own pivot, so only its
            // rotation is read: scaled as a slerp from none.
            if (drag.turn)
                scaled = TurnAboutPoint(Quaternion::slerp(Quaternion::identity(), turn, weight),
                                        Vector3f{0, 0, 0});
            const PoseTime when{drag.when.clip, t, static_cast<i32>(t)};
            if (rolled != kNone)
                scaled = TurnAboutPoint(
                    Quaternion::slerp(Quaternion::identity(), turn, weight),
                    ::whiteout::transform_point(pivotInFoot, PoseNodes(document, model, when).frame[rolled]));
            // The press's plants hold at every time, so a foot it planted keeps
            // the animation's path; this time's are added.
            AutoIkDrag here = drag;
            plantsAt(here, t);
            ok = ApplyAt(IkTarget{document, model, keys.clip, when, false}, here, scaled,
                         t == drag.when.ms ? reached : nullptr) && ok;
        }
    }
    if (!ok)
        ResetKeyDrag(document, model, keys);
    return ok;
}

// ---- Reposing's drags (EDIT_MODE_REPOSING_DESIGN.md §4) ----------------------------

bool InChain(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size() || !IsJoint(tree, node))
        return false;
    switch (RoleOf(tree, node)) {
    case RigRole::Body:
    case RigRole::Spine:
    case RigRole::Neck:
    case RigRole::Head:
    case RigRole::Clavicle:
    case RigRole::Upper:
    case RigRole::Lower:
    case RigRole::Hock:
    case RigRole::End:
    case RigRole::Toe:
        return true;
    case RigRole::Pad:
    case RigRole::Prop:
    // An IK goal or pole moves itself: it is what a limb reaches for.
    case RigRole::Goal:
    case RigRole::Pole:
        return false;
    case RigRole::None:
    case RigRole::Twist:
    // A finger is a run of joints like any other (EDIT_MODE_TPOSE_NEXT_PLAN.md N1).
    case RigRole::Digit:
        break;
    }
    // A run of joints the record names no part of — a finger, a plume, a tail:
    // a link with more of the run under it, or the one joint its parent goes
    // on with. A joint alone beside its siblings (a visor, a vambrace on a
    // forearm's twist) is in no chain.
    const auto link = [&](u32 n) {
        const wem::Node& one = tree.nodes[n];
        return IsLimbKind(one.kind) && one.rig.role != RigRole::Pad && one.rig.role != RigRole::Prop &&
               !wem::IsAuthoringRole(one.rig.role);
    };
    for (const u32 child : tree.children(node))
        if (link(child))
            return true;
    const u32 parent = ParentOf(tree, node);
    if (parent == kNone)
        return false;
    for (const u32 sibling : tree.children(parent))
        if (sibling != node && link(sibling))
            return false;
    return true;
}

ReposeAction ReposeDrag::action() const {
    if (free)
        return ReposeAction::Free;
    if (turn)
        return ReposeAction::Turn;
    switch (plan.action) {
    case AutoIkAction::Reach:
        return ReposeAction::Reach;
    case AutoIkAction::Swivel:
        return ReposeAction::Swivel;
    case AutoIkAction::Body:
        return ReposeAction::Body;
    case AutoIkAction::ChainReach:
        return ReposeAction::Chain;
    case AutoIkAction::Fk:
        break;
    }
    return ReposeAction::Free;
}

ReposeDrag PlanReposeIk(const wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                        TransformTool tool, u32 chainLength, bool autoIk, bool mirrored, bool atPress) {
    ReposeDrag drag;
    if (model >= document.models.size() || (tool != TransformTool::Move && tool != TransformTool::Rotate))
        return drag;
    const wem::NodeTree& tree = document.models[model].nodes;
    // The topmost selected nodes: one under another would move twice, once by
    // its own step and once by its parent's (the rest drag's `dragRoots_`).
    // One the pose never holds is no press at all. Asked every frame, so one
    // walk up a node, not one per other node picked.
    std::vector<u32> tops;
    const std::span<const u32> given = nodes.empty() ? std::span<const u32>(&primary, 1) : nodes;
    // With Auto IK on, a press on what stands for a joint is that joint's.
    std::vector<u32> standIns;
    for (const u32 node : given)
        if (const u32 at = autoIk ? IkStandIn(tree, node, tool) : node; !Contains(standIns, at))
            standIns.push_back(at);
    if (autoIk)
        primary = IkStandIn(tree, primary, tool);
    const std::span<const u32> picked = standIns;
    std::vector<u8> chosen(tree.size(), 0);
    for (const u32 node : picked)
        if (node < tree.size())
            chosen[node] = 1;
    for (const u32 node : picked) {
        if (node >= tree.size() || chosen[node] != 1 || !ReposeHolds(document.models[model], node))
            continue;
        bool under = false;
        u32 steps = 0;
        for (u32 at = ParentOf(tree, node); at != kNone && !under && steps++ < tree.size(); at = ParentOf(tree, at))
            under = chosen[at] != 0;
        chosen[node] = 2; // once
        if (!under)
            tops.push_back(node);
    }
    if (tops.empty())
        return drag;

    const bool solves = autoIk && std::all_of(tops.begin(), tops.end(), [&](u32 n) { return InChain(tree, n); });
    if (solves) {
        // What the plan reads: the topmost nodes and every End or Body picked
        // under them (P9's holds), never what only rides one — the fingers a
        // subtree pick takes along with a hand would make it no reach at all.
        std::vector<u32> planned = tops;
        for (const u32 node : picked) {
            const RigRole role = RoleOf(tree, node);
            if ((role == RigRole::End || role == RigRole::Body) && !Contains(planned, node))
                planned.push_back(node);
        }
        drag.plan = PlanAutoIk(document, model, planned, primary, tool, chainLength, PoseTime{}, false);
        // A chain with nothing above it has nothing to turn: it moves itself.
        if (drag.plan.action == AutoIkAction::ChainReach && drag.plan.chain.empty())
            drag.plan = AutoIkDrag{};
    }
    if (drag.plan.action == AutoIkAction::Fk) {
        drag.free = tool == TransformTool::Move;
        drag.turn = tool == TransformTool::Rotate;
        drag.movers = tops;
        drag.partners.assign(tops.size(), kNone);
        // Partners at the press alone: the plate asks every frame.
        if (mirrored && atPress) {
            const std::vector<wem::skinning::BoneMirror> mirror =
                wem::skinning::BuildBoneMirror(tree, wem::skinning::MirrorAxis::Y);
            for (usize i = 0; i < tops.size(); ++i) {
                const u32 partner = tops[i] < mirror.size() ? mirror[tops[i]].node : kNone;
                // A partner the drag already moves, itself or under a mover,
                // takes the drag as it is; one above a mover would carry that
                // mover a second time.
                bool moved = false;
                for (const u32 mover : tops)
                    moved = moved || (partner < tree.size() &&
                                      (Under(tree, partner, mover) || Under(tree, mover, partner)));
                if (partner < tree.size() && partner != tops[i] && !moved &&
                    ReposeHolds(document.models[model], partner))
                    drag.partners[i] = partner;
            }
        }
    } else if (mirrored && atPress &&
               (drag.plan.action == AutoIkAction::Reach || drag.plan.action == AutoIkAction::Swivel)) {
        AddPartnerLimbs(tree, drag.plan);
    }
    if (!atPress)
        return drag;

    drag.press = PoseRepose(document, model);
    std::vector<u32> written;
    if (drag.free || drag.turn) {
        written = drag.movers;
        for (const u32 partner : drag.partners)
            if (partner != kNone && !Contains(written, partner))
                written.push_back(partner);
        if (std::any_of(drag.partners.begin(), drag.partners.end(), [](u32 p) { return p != kNone; }))
            drag.across = MirrorNormalOf(document, model);
    } else {
        // A Body that moves takes its riders with it, as a keyed drag does.
        AddPlants(tree, drag.plan, drag.press);
        drag.plan.riders = RidersOf(document, model, drag.press);
        written = AutoIkNodes(tree, drag.plan);
        // A chain may grow mid-drag (PageUp), so the press takes its longest.
        if (drag.plan.action == AutoIkAction::ChainReach)
            for (const u32 node : ChainAbove(tree, drag.plan.tip, kChainLengthMax))
                if (!Contains(written, node))
                    written.push_back(node);
        if (!drag.plan.mirrored.empty())
            drag.plan.across = MirrorNormalOf(document, model);
    }
    const wem::Model& owner = document.models[model];
    for (const u32 node : written) {
        drag.nodes.push_back(node);
        drag.deltas.push_back(ReposeDeltaOf(owner, node));
        drag.sources.push_back(ReposeSourceOf(owner, node));
    }
    return drag;
}

bool ApplyReposeIk(wem::Document& document, u32 model, const ReposeDrag& drag, const Matrix44f& delta) {
    if (model >= document.models.size() || !drag.active())
        return false;
    wem::Model& owner = document.models[model];
    // Every frame from the press, as a key drag replays from its base.
    const auto restore = [&] {
        for (usize i = 0; i < drag.nodes.size(); ++i)
            WriteReposeDelta(owner, drag.nodes[i], drag.deltas[i], drag.sources[i]);
    };
    restore();
    if (drag.free || drag.turn) {
        const Vector3f step = OriginOf(delta);
        const Vector3f reflected = step - drag.across * (2.0f * step.dot(drag.across));
        const Quaternion turn = WorldRotation(delta);
        // A turn's axis is a pseudovector: reflected, it comes back negated.
        const Vector3f axis{turn.x, turn.y, turn.z};
        const Vector3f mirrored = drag.across * (2.0f * axis.dot(drag.across)) - axis;
        const Quaternion reflectedTurn{mirrored.x, mirrored.y, mirrored.z, turn.w};
        for (usize i = 0; i < drag.movers.size(); ++i) {
            const u32 node = drag.movers[i];
            if (drag.turn) {
                TurnReposeJoint(owner, node, drag.press, turn);
                if (drag.partners[i] != kNone)
                    TurnReposeJoint(owner, drag.partners[i], drag.press, reflectedTurn);
                continue;
            }
            StepReposeJoint(owner, node, drag.press, ReposeDeltaOf(owner, node), step);
            if (drag.partners[i] != kNone)
                StepReposeJoint(owner, drag.partners[i], drag.press, ReposeDeltaOf(owner, drag.partners[i]),
                                reflected);
        }
        return true;
    }
    if (ApplyAt(IkTarget{document, model, kNone, PoseTime{}, true}, drag.plan, delta))
        return true;
    restore();
    return false;
}

ReposeGesture BeginReposeGesture(wem::Document& document, u32 model, std::span<const u32> nodes, u32 primary,
                                 TransformTool tool, u32 chainLength, bool autoIk, bool mirrored) {
    ReposeGesture gesture;
    if (model >= document.models.size())
        return gesture;
    gesture.drag = PlanReposeIk(document, model, nodes, primary, tool, chainLength, autoIk, mirrored, true);
    if (!gesture.drag.active())
        return gesture;
    wem::Model& owner = document.models[model];
    if (ReposeSlotOf(owner) == wem::kInvalidIndex) {
        // Making the slot sizes every node's lists, so every node goes in the
        // capture with the pose list — `StoreTPose`'s rule, for its reason.
        CaptureSkinPoses(gesture.capture, owner);
        CaptureSkinAllNodes(gesture.capture, owner);
        AddReposeSlot(owner);
    } else {
        CaptureSkinNodes(gesture.capture, owner, gesture.drag.nodes);
    }
    return gesture;
}

SkinSetupEdit EndReposeGesture(wem::Document& document, u32 model, ReposeGesture& gesture) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    SkinSetupEdit entry = MakeSkinSetupEdit(owner, std::move(gesture.capture));
    // Every delta where the press found it is no gesture, whatever a frame of
    // it wrote on the way — a source, or the slot a first press made. Where to
    // the rounding: an identity turn read through a parent's frame and back is
    // not the same bits.
    const auto same = [](const wem::PoseDelta& a, const wem::PoseDelta& b) {
        const Quaternion d = a.rotation.conjugate() * b.rotation;
        return Vector3f{d.x, d.y, d.z}.length() < 2e-6f &&
               (a.translation - b.translation).length() <= 1e-6f * (1.0f + b.translation.length());
    };
    bool moved = false;
    for (usize i = 0; i < gesture.drag.nodes.size() && !moved; ++i)
        moved = !same(ReposeDeltaOf(owner, gesture.drag.nodes[i]), gesture.drag.deltas[i]);
    if (!moved && !entry.empty()) {
        Undo(document, entry, model);
        return {};
    }
    return entry;
}

} // namespace whiteout::flakes::edit

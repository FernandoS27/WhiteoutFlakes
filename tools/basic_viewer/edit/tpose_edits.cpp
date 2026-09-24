#include "edit/tpose_edits.h"

#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

/// Where the T-pose is kept, or `kInvalidIndex`. The model's own answer when it
/// has one; otherwise the slot the name already claims, so a pose saved under
/// that name by hand is adopted rather than duplicated.
u32 SlotOf(const wem::Model& model) {
    if (model.tPose < model.testPoses.size())
        return model.tPose;
    const auto at = std::find_if(model.testPoses.begin(), model.testPoses.end(),
                                 [](const wem::TestPose& one) { return one.name == kTPoseName; });
    return at == model.testPoses.end() ? wem::kInvalidIndex
                                       : static_cast<u32>(at - model.testPoses.begin());
}

} // namespace

SkinSetupEdit StoreTPose(wem::Model& model, const wem::TPoseResult& result) {
    if (result.joints.empty())
        return {};

    SkinSetupCapture capture;
    // Storing one resizes every node's lists, so every node is captured along
    // with the list itself — `SaveTestPose`'s rule, for the same reason.
    CaptureSkinPoses(capture, model);
    CaptureSkinAllNodes(capture, model);

    u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex) {
        slot = static_cast<u32>(model.testPoses.size());
        wem::TestPose pose;
        pose.name = kTPoseName;
        // Rest is the base: a T-pose is what the rig SHOULD rest in, so a clip
        // frame underneath it would be a pose of a pose.
        pose.clip = wem::kInvalidIndex;
        model.testPoses.push_back(pose);
    }
    model.tPose = slot;

    std::vector<const wem::TPoseJoint*> turn(model.nodes.size(), nullptr);
    for (const wem::TPoseJoint& joint : result.joints)
        if (joint.node < model.nodes.size())
            turn[joint.node] = &joint;

    for (u32 n = 0; n < model.nodes.size(); ++n) {
        wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        skin.poseDeltas.resize(model.testPoses.size());
        skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
        // A joint the solve did not reach is the identity here, not a gap: a
        // node whose list is short reads as a node added since (§11.5).
        skin.poseDeltas[slot] = wem::PoseDelta{};
        skin.poseSources[slot] = wem::TPoseSource::None;
        if (turn[n] == nullptr)
            continue;
        skin.poseDeltas[slot].rotation = turn[n]->turn;
        skin.poseSources[slot] = turn[n]->source;
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

bool WriteTPoseCorrection(wem::Model& model, u32 node, const Quaternion& turn) {
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return false;
    wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    skin.poseDeltas.resize(model.testPoses.size());
    skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    skin.poseDeltas[slot].rotation = turn;
    skin.poseSources[slot] = wem::TPoseSource::You;
    return true;
}

Quaternion TPoseTurnOf(const wem::Model& model, u32 node) {
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return Quaternion::identity();
    const wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    return slot < skin.poseDeltas.size() ? skin.poseDeltas[slot].rotation
                                         : Quaternion::identity();
}

SkinSetupEdit ResetTPoseJoint(wem::Model& model, u32 node) {
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, std::span<const u32>(&node, 1));
    wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    skin.poseDeltas.resize(model.testPoses.size());
    skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    skin.poseDeltas[slot] = wem::PoseDelta{};
    skin.poseSources[slot] = wem::TPoseSource::None;
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit LockTPoseJoint(wem::Model& model, u32 node) {
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, std::span<const u32>(&node, 1));
    wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    skin.poseDeltas.resize(model.testPoses.size());
    skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    skin.poseSources[slot] = wem::TPoseSource::You;
    return MakeSkinSetupEdit(model, std::move(capture));
}

std::vector<u32> TPoseLimbDrag::Nodes() const {
    std::vector<u32> nodes;
    for (const std::optional<Side>* side : {&own, &mirror}) {
        if (side->has_value()) {
            nodes.push_back((*side)->limb.upper);
            nodes.push_back((*side)->limb.lower);
            nodes.push_back((*side)->limb.end);
        }
    }
    return nodes;
}

namespace {

std::optional<TPoseLimbDrag::Side> PressSide(const wem::Model& model,
                                             const std::vector<wem::Transform>& pose, u32 end) {
    const wem::NodeTree& tree = model.nodes;
    if (end >= tree.size() || tree.nodes[end].rig.role != wem::RigRole::End)
        return std::nullopt;
    const std::optional<wem::Limb> limb = wem::LimbOf(tree, end);
    if (!limb)
        return std::nullopt;
    TPoseLimbDrag::Side side;
    side.limb = *limb;
    side.press.upper = pose[limb->upper].translation;
    side.press.lower = pose[limb->lower].translation;
    side.press.end = pose[end].translation;
    if (limb->hock != wem::kInvalidNode)
        side.press.hock = pose[limb->hock].translation;
    side.foot = tree.nodes[end].rig.limb == wem::RigLimb::Leg;
    // The plane the limb bends in where it stands; a knee toward +X, an elbow
    // away from it, when it stands straight.
    side.setup.hinge = wem::FallbackHinge(side.press, side.press, Vector3f{1, 0, 0}, side.foot);
    if (side.setup.hinge.length_squared() < 1e-12f)
        return std::nullopt;
    side.rows = {TPoseTurnOf(model, limb->upper), TPoseTurnOf(model, limb->lower),
                 TPoseTurnOf(model, end)};
    return side;
}

/// The shortest turn from direction @p from onto direction @p to.
Quaternion Arc(const Vector3f& from, const Vector3f& to) {
    const Vector3f a = from.normalized(), b = to.normalized();
    const Vector3f axis = ::whiteout::cross(a, b);
    const f32 sine = axis.length();
    const f32 cosine = std::clamp(a.dot(b), -1.0f, 1.0f);
    if (sine < 1e-7f) {
        if (cosine > 0.0f)
            return Quaternion::identity();
        const Vector3f seed = std::fabs(a.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
        return Quaternion::from_axis_angle(::whiteout::cross(a, seed).normalized(), 3.14159265358979323846f);
    }
    return Quaternion::from_axis_angle(axis * (1.0f / sine), std::atan2(sine, cosine));
}

/// @p solve written onto @p side: each joint's stored turn becomes what puts
/// it where the solve says, given what its parent's turn now does —
/// `D(k) * r(k) * D(parent)^-1`, D being the solve's composite at k.
void WriteSolve(wem::Model& model, const TPoseLimbDrag::Side& side, const wem::LimbSolve& solve) {
    const Quaternion dUpper = solve.upperDelta;
    const Quaternion dLower = solve.lowerDelta * dUpper;
    const Quaternion dEnd = solve.endDelta * dLower;
    WriteTPoseCorrection(model, side.limb.upper, (dUpper * side.rows[0]).normalized());
    WriteTPoseCorrection(model, side.limb.lower,
                         (dLower * side.rows[1] * dUpper.conjugate()).normalized());
    WriteTPoseCorrection(model, side.limb.end, (dEnd * side.rows[2] * dLower.conjugate()).normalized());
}

/// @p side sent to @p goal.
bool WriteSide(wem::Model& model, const TPoseLimbDrag::Side& side, const Vector3f& goal) {
    wem::IkGoal target;
    target.position = goal;
    target.holdOrientation = side.foot;
    const wem::LimbSolve solve = wem::SolveLimb(side.press, side.setup, target);
    if (!solve.ok)
        return false;
    WriteSolve(model, side, solve);
    return true;
}

/// @p side laid straight along the line from its Upper to its End: built, not
/// solved, because soft reach eases toward straight and never arrives — on two
/// equal bones it stops a degree short.
bool StraightenSide(wem::Model& model, const TPoseLimbDrag::Side& side) {
    const Vector3f u = side.press.lower - side.press.upper;
    const Vector3f v = side.press.end - side.press.lower;
    const Vector3f line = side.press.end - side.press.upper;
    if (u.length() < 1e-6f || v.length() < 1e-6f || line.length() < 1e-6f)
        return false;
    wem::LimbSolve solve;
    // The Upper's bone onto the line; the Lower's, whatever the Upper did to
    // it, onto the same line. A foot keeps the rotation it stood in.
    solve.upperDelta = Arc(u, line);
    const Quaternion lowerTotal = Arc(v, line);
    solve.lowerDelta = (lowerTotal * solve.upperDelta.conjugate()).normalized();
    if (side.foot)
        solve.endDelta = lowerTotal.conjugate();
    solve.ok = true;
    WriteSolve(model, side, solve);
    return true;
}

} // namespace

bool CanDragTPoseEnd(const wem::Model& model, u32 node) {
    return SlotOf(model) != wem::kInvalidIndex && node < model.nodes.size() &&
           model.nodes.nodes[node].rig.role == wem::RigRole::End && wem::LimbOf(model.nodes, node).has_value();
}

TPoseLimbDrag BeginTPoseLimbDrag(const wem::Model& model, u32 end, bool mirrored) {
    TPoseLimbDrag drag;
    if (SlotOf(model) == wem::kInvalidIndex)
        return drag;
    const std::vector<wem::Transform> pose = wem::TPoseRest(model, StoredTPose(model));
    drag.own = PressSide(model, pose, end);
    if (drag.own && mirrored) {
        const std::vector<wem::skinning::BoneMirror> mirror =
            wem::skinning::BuildBoneMirror(model.nodes, wem::skinning::MirrorAxis::Y);
        const u32 partner = end < mirror.size() ? mirror[end].node : wem::kInvalidNode;
        if (partner != end && partner < model.nodes.size() &&
            model.nodes.nodes[partner].rig.limb == model.nodes.nodes[end].rig.limb)
            drag.mirror = PressSide(model, pose, partner);
    }
    return drag;
}

bool ApplyTPoseLimbDrag(wem::Model& model, const TPoseLimbDrag& drag, const Vector3f& goal) {
    if (!drag.own || !WriteSide(model, *drag.own, goal))
        return false;
    if (drag.mirror) {
        // The same move, seen across the figure's plane.
        const Vector3f moved = goal - drag.own->press.end;
        WriteSide(model, *drag.mirror, drag.mirror->press.end + Vector3f{moved.x, -moved.y, moved.z});
    }
    return true;
}

std::vector<u32> TPoseLimbJoints(const wem::Model& model, std::span<const u32> nodes) {
    std::vector<u32> joints;
    for (const u32 node : nodes) {
        if (node >= model.nodes.size())
            continue;
        if (const std::optional<wem::Limb> limb = wem::LimbOf(model.nodes, node)) {
            for (const u32 joint : {limb->upper, limb->lower, limb->end})
                if (std::find(joints.begin(), joints.end(), joint) == joints.end())
                    joints.push_back(joint);
        }
    }
    return joints;
}

SkinSetupEdit ZeroTPoseJoints(wem::Model& model, std::span<const u32> nodes) {
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex)
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, nodes);
    for (const u32 node : nodes) {
        if (node >= model.nodes.size())
            continue;
        wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
        skin.poseDeltas.resize(model.testPoses.size());
        skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
        skin.poseDeltas[slot] = wem::PoseDelta{};
        skin.poseSources[slot] = wem::TPoseSource::None;
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit MirrorTPoseLimbs(wem::Model& model, std::span<const u32> nodes) {
    if (SlotOf(model) == wem::kInvalidIndex)
        return {};
    const std::vector<wem::skinning::BoneMirror> mirror =
        wem::skinning::BuildBoneMirror(model.nodes, wem::skinning::MirrorAxis::Y);
    const std::vector<u32> joints = TPoseLimbJoints(model, nodes);
    // Read every partner's turn before any is written, so two limbs picked
    // together each take the other's as it was.
    std::vector<std::pair<u32, Quaternion>> writes;
    for (const u32 joint : joints) {
        const u32 partner = joint < mirror.size() ? mirror[joint].node : wem::kInvalidNode;
        if (partner >= model.nodes.size() || partner == joint)
            continue;
        const Quaternion q = TPoseTurnOf(model, partner);
        // Seen from the other side of the figure's plane (`MirroredTurn`).
        writes.emplace_back(joint, Quaternion{-q.x, q.y, -q.z, q.w});
    }
    if (writes.empty())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, joints);
    for (const auto& [joint, turn] : writes)
        WriteTPoseCorrection(model, joint, turn);
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit StraightenTPoseLimbs(wem::Model& model, std::span<const u32> nodes) {
    if (SlotOf(model) == wem::kInvalidIndex)
        return {};
    std::vector<u32> ends;
    for (const u32 node : nodes)
        if (node < model.nodes.size())
            if (const std::optional<wem::Limb> limb = wem::LimbOf(model.nodes, node))
                if (std::find(ends.begin(), ends.end(), limb->end) == ends.end())
                    ends.push_back(limb->end);
    if (ends.empty())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, TPoseLimbJoints(model, ends));
    for (const u32 end : ends) {
        // Pressed where the pose stands NOW, each one after the last.
        const TPoseLimbDrag drag = BeginTPoseLimbDrag(model, end, false);
        if (drag.active())
            StraightenSide(model, *drag.own);
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit CorrectTPose(wem::Model& model, u32 node, const Quaternion& turn) {
    if (SlotOf(model) == wem::kInvalidIndex || node >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, std::span<const u32>(&node, 1));
    WriteTPoseCorrection(model, node, turn);
    return MakeSkinSetupEdit(model, std::move(capture));
}

wem::TPoseResult StoredTPose(const wem::Model& model) {
    wem::TPoseResult result;
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex)
        return result;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        if (slot >= skin.poseDeltas.size())
            continue;
        const Quaternion turn = skin.poseDeltas[slot].rotation;
        if (std::fabs(turn.w) > 0.9999999f)
            continue;
        wem::TPoseJoint joint;
        joint.node = n;
        joint.turn = turn.normalized();
        joint.turnDeg = 2.0f * std::acos(std::clamp(std::fabs(joint.turn.w), 0.0f, 1.0f)) *
                        180.0f / 3.14159265358979323846f;
        joint.source =
            slot < skin.poseSources.size() ? skin.poseSources[slot] : wem::TPoseSource::None;
        result.joints.push_back(joint);
    }
    return result;
}


// ---- Make this the rest pose (§5) ------------------------------------------------

namespace {

void Step(wem::Document& document, const RebindEdit& edit, u32 model, bool after) {
    if (model >= document.models.size())
        return;
    document.models[model] = after ? edit.after : edit.before;
    for (const auto& [index, clip] : after ? edit.clipsAfter : edit.clipsBefore)
        if (index < document.clips.size())
            document.clips[index] = clip;
}

} // namespace

void Undo(wem::Document& document, const RebindEdit& edit, u32 model) {
    // The extents last: they are read off the model, so putting them back
    // before it would measure the model that is on its way out.
    Step(document, edit, model, false);
    Undo(document, edit.extents, model);
}

void Redo(wem::Document& document, const RebindEdit& edit, u32 model) {
    Step(document, edit, model, true);
    Redo(document, edit.extents, model);
}

RebindOutcome MakeRestPose(wem::Document& document, u32 model,
                           std::span<const wem::Transform> rest,
                           const wem::RebindOptions& options) {
    RebindOutcome out;
    if (model >= document.models.size())
        return out;

    RebindEdit edit;
    // Read before anything moves: `Rebind` recomputes each mesh's bounds as it
    // goes, so an extent read afterwards would restore the half-way state.
    edit.extents.before = ReadExtents(document, model);
    edit.before = document.models[model];
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            edit.clipsBefore.emplace_back(c, document.clips[c]);

    out.result = wem::Rebind(document, model, rest, options);
    if (!out.result.ok || out.result.nodesMoved == 0) {
        // Nothing moved, or the re-bind refused: no entry, and the document is
        // as it was because `Rebind` checks before it writes.
        return out;
    }

    edit.after = document.models[model];
    for (const auto& [index, _] : edit.clipsBefore)
        edit.clipsAfter.emplace_back(index, document.clips[index]);
    // The last act, inside the same entry: every bound is a union over the
    // clips, and a re-bind moved all of them.
    RecomputeExtents(document, model);
    edit.extents.after = ReadExtents(document, model);
    out.edit = std::move(edit);
    return out;
}
} // namespace whiteout::flakes::edit

#include "edit/repose_edits.h"

#include "edit/pose_stage_edits.h"
#include "edit/rig_repose.h"
#include "edit/skin_edits.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::edit {

u32 ReposeSlotOf(const wem::Model& model) {
    if (model.tPose < model.testPoses.size())
        return model.tPose;
    for (const char* name : {kReposeName, "T-Pose"}) {
        const auto at = std::find_if(model.testPoses.begin(), model.testPoses.end(),
                                     [name](const wem::TestPose& one) { return one.name == name; });
        if (at != model.testPoses.end())
            return static_cast<u32>(at - model.testPoses.begin());
    }
    return wem::kInvalidIndex;
}

u32 AddReposeSlot(wem::Model& model) {
    u32 slot = ReposeSlotOf(model);
    if (slot == wem::kInvalidIndex) {
        slot = static_cast<u32>(model.testPoses.size());
        wem::TestPose pose;
        pose.name = kReposeName;
        pose.clip = wem::kInvalidIndex;
        model.testPoses.push_back(pose);
    }
    model.tPose = slot;
    // A node whose list is short reads as one added since (§11.5), so every
    // node is sized, and the new slot is the identity on each.
    for (wem::Node& node : model.nodes.nodes) {
        node.skin.poseDeltas.resize(model.testPoses.size());
        node.skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    }
    return slot;
}

bool ReposeHolds(const wem::Model& model, u32 node) {
    return node < model.nodes.size() && !(model.nodes.rig == wem::RigConvention::PivotRelative &&
                                          model.nodes.nodes[node].kind == wem::NodeKind::Camera);
}

bool WriteReposeDelta(wem::Model& model, u32 node, const wem::PoseDelta& delta, wem::TPoseSource source) {
    const u32 slot = ReposeSlotOf(model);
    // A delta saved before the pose refused its node is read until it is gone.
    if (slot == wem::kInvalidIndex || node >= model.nodes.size() ||
        (!ReposeHolds(model, node) && !(delta == wem::PoseDelta{})))
        return false;
    wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    skin.poseDeltas.resize(model.testPoses.size());
    skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    skin.poseDeltas[slot] = delta;
    skin.poseSources[slot] = source;
    return true;
}

wem::PoseDelta ReposeDeltaOf(const wem::Model& model, u32 node) {
    const u32 slot = ReposeSlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return {};
    const wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    return slot < skin.poseDeltas.size() ? skin.poseDeltas[slot] : wem::PoseDelta{};
}

wem::TPoseSource ReposeSourceOf(const wem::Model& model, u32 node) {
    const u32 slot = ReposeSlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return wem::TPoseSource::None;
    const wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    return slot < skin.poseSources.size() ? skin.poseSources[slot] : wem::TPoseSource::None;
}

std::vector<wem::PoseDelta> ReposeDeltas(const wem::Model& model) {
    std::vector<wem::PoseDelta> out(model.nodes.size());
    for (u32 n = 0; n < out.size(); ++n)
        out[n] = ReposeDeltaOf(model, n);
    return out;
}

NodePose PoseRepose(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    // At rest: a global loop read at its first frame would be made the rest
    // of every node it keys, a press that no gesture asked for.
    PoseTime rest;
    rest.globals = false;
    rest.bind = true;
    return PoseNodes(document, model, rest, TestPoseDeltas(owner, ReposeSlotOf(owner)));
}

bool TurnReposeJoint(wem::Model& model, u32 node, const NodePose& posed, const Quaternion& turn) {
    if (ReposeSlotOf(model) == wem::kInvalidIndex || node >= model.nodes.size() || node >= posed.frame.size())
        return false;
    // The node stands at `P * delta`, P its parent's posed frame: turned by
    // `turn` in the world it is `turn * P * delta = P * delta'`.
    const u32 parent = model.nodes.nodes[node].parent;
    const Quaternion above = parent < posed.frame.size() && parent != node
                                 ? wem::FromMatrix(posed.frame[parent]).rotation.normalized()
                                 : Quaternion::identity();
    wem::PoseDelta delta = ReposeDeltaOf(model, node);
    delta.rotation = (above.conjugate() * turn * above * delta.rotation).normalized();
    return WriteReposeDelta(model, node, delta);
}

bool StepReposeJoint(wem::Model& model, u32 node, const NodePose& press, const wem::PoseDelta& base,
                     const Vector3f& step) {
    if (ReposeSlotOf(model) == wem::kInvalidIndex || node >= model.nodes.size() || node >= press.frame.size())
        return false;
    // A delta's translation is added to the node's own, so it reaches the
    // world through the same basis a translation key does.
    wem::PoseDelta delta = base;
    delta.translation =
        base.translation + StepInBasis(SolveFrameOf(model.nodes, press, node), Matrix44f::translation(step));
    return WriteReposeDelta(model, node, delta);
}

namespace {

/// @p m's 3x3, with no translation.
Matrix44f LinearOf(const Matrix44f& m) {
    Matrix44f out = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            out.data[r][c] = m.data[r][c];
    return out;
}

} // namespace

const char* RigReposeRefusal(const wem::Model& model) {
    // Only on a pivot rig is a node's skin the pivot form the move keeps.
    return model.nodes.rig == wem::RigConvention::PivotRelative ? nullptr : "edit.rigging.repose_pivot";
}

const char* TPoseRigRefusal(const wem::Model& model) {
    return model.nodes.rig == wem::RigConvention::PivotRelative ? nullptr : "edit.rig.pivot_only";
}

RigReposeMove BeginRigReposeMove(const wem::Model& model, const NodePose& press, std::span<const u32> nodes) {
    RigReposeMove move;
    const wem::NodeTree& tree = model.nodes;
    if (RigReposeRefusal(model) || press.skin.size() != tree.size())
        return move;
    std::vector<u32> held;
    for (const u32 node : nodes)
        if (node < tree.size() && ReposeHolds(model, node))
            held.push_back(node);
    move.rest = BeginRigMove(tree, held);
    for (const u32 node : move.rest.moved) {
        const Matrix44f& skin = press.skin[node];
        const u32 parent = tree.nodes[node].parent;
        const Matrix44f above = parent < tree.size() && parent != node ? press.skin[parent] : Matrix44f::identity();
        move.inverseLinear.push_back(Matrix44f::inverse(LinearOf(skin)));
        move.turn.push_back(LinearOf(skin * Matrix44f::inverse(above)));
        move.base.push_back(ReposeDeltaOf(model, node));
        move.sources.push_back(ReposeSourceOf(model, node));
    }
    CaptureSkinNodes(move.capture, model, move.rest.moved);
    return move;
}

void ApplyRigReposeMove(wem::Model& model, const RigReposeMove& move, const Vector3f& step) {
    const RigMove& rest = move.rest;
    if (rest.empty() || move.turn.size() != rest.moved.size())
        return;
    // No slot is a pose at the rest, where every turn is the identity and no
    // delta has anything to take up.
    const bool posed = ReposeSlotOf(model) != wem::kInvalidIndex;
    std::vector<Matrix44f> targets(rest.moved.size());
    for (usize i = 0; i < rest.moved.size(); ++i) {
        const Vector3f shift = whiteout::transform_point(step, move.inverseLinear[i]);
        targets[i] = rest.movedWorld[i] * Matrix44f::translation(shift);
        if (!posed)
            continue;
        wem::PoseDelta delta = move.base[i];
        delta.translation = move.base[i].translation + whiteout::transform_point(shift, move.turn[i]) - shift;
        WriteReposeDelta(model, rest.moved[i], delta, delta == move.base[i] ? move.sources[i] : wem::TPoseSource::You);
    }
    ApplyRigMove(model.nodes, rest, targets);
}

SkinSetupEdit ResetReposeJoint(wem::Model& model, u32 node) {
    if (ReposeSlotOf(model) == wem::kInvalidIndex || node >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, std::span<const u32>(&node, 1));
    WriteReposeDelta(model, node, wem::PoseDelta{}, wem::TPoseSource::None);
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit LockReposeJoint(wem::Model& model, u32 node) {
    if (ReposeSlotOf(model) == wem::kInvalidIndex || node >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, std::span<const u32>(&node, 1));
    WriteReposeDelta(model, node, ReposeDeltaOf(model, node), wem::TPoseSource::You);
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit ZeroReposeJoints(wem::Model& model, std::span<const u32> nodes) {
    if (ReposeSlotOf(model) == wem::kInvalidIndex)
        return {};
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, model, nodes);
    for (const u32 node : nodes)
        WriteReposeDelta(model, node, wem::PoseDelta{}, wem::TPoseSource::None);
    return MakeSkinSetupEdit(model, std::move(capture));
}

std::vector<wem::Transform> RestOfPose(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    const NodePose posed = PoseRepose(document, model);
    std::vector<wem::Transform> rest(owner.nodes.size());
    for (u32 n = 0; n < rest.size() && n < posed.frame.size(); ++n) {
        const Matrix44f& frame = posed.frame[n];
        rest[n].translation = Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
        rest[n].rotation = wem::FromMatrix(frame).rotation.normalized();
    }
    return rest;
}

Vector3f MirrorNormalOf(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return Vector3f{0, 1, 0};
    const wem::RigDirections posed = wem::DirectionsOf(document.models[model], RestOfPose(document, model));
    if (posed.hips.length_squared() > 0.0f)
        return posed.hips.normalized();
    if (posed.shoulders.length_squared() > 0.0f)
        return posed.shoulders.normalized();
    return Vector3f{0, 1, 0};
}

ClipFrameTaken TakeClipFrame(wem::Document& document, u32 model, u32 clip, u32 ms) {
    ClipFrameTaken out;
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model)
        return out;
    const NodePose frame =
        PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)}, {}, /*constrain=*/false);
    wem::Model& owner = document.models[model];
    if (frame.r.size() != owner.nodes.size())
        return out;
    const bool pivoted = owner.nodes.rig == wem::RigConvention::PivotRelative;
    SkinSetupCapture capture;
    // The whole pose is replaced, so every node goes in; the pose list too,
    // since making the slot, or adopting one by name, writes `Model::tPose`.
    CaptureSkinPoses(capture, owner);
    CaptureSkinAllNodes(capture, owner);
    AddReposeSlot(owner);
    for (u32 n = 0; n < owner.nodes.size(); ++n) {
        // A pivot rig rests at the identity; an explicit one at its local,
        // which a delta is laid over as `delta * local` and a step added to.
        const wem::Transform rest = pivoted ? wem::Transform{} : owner.nodes.nodes[n].local;
        const Vector3f& s = frame.s[n];
        if (std::fabs(s.x - rest.scale.x) > 1e-4f || std::fabs(s.y - rest.scale.y) > 1e-4f ||
            std::fabs(s.z - rest.scale.z) > 1e-4f)
            out.scaled.push_back(n);
        const wem::PoseDelta delta{
            pivoted ? frame.r[n].normalized() : (frame.r[n] * rest.rotation.conjugate()).normalized(),
            pivoted ? frame.t[n] : frame.t[n] - rest.translation};
        const bool still = std::fabs(std::fabs(delta.rotation.w) - 1.0f) < 1e-7f && delta.translation.length() == 0.0f;
        WriteReposeDelta(owner, n, still ? wem::PoseDelta{} : delta,
                         still ? wem::TPoseSource::None : wem::TPoseSource::Clips);
    }
    out.edit = MakeSkinSetupEdit(owner, std::move(capture));
    return out;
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

RebindOutcome MakeRestPose(wem::Document& document, u32 model, std::span<const wem::Transform> rest,
                           const wem::RebindOptions& options, u32 slot) {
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

    // The IK controls come along to their limbs (EDIT_MODE_LIMB_IK_DESIGN.md §5.2).
    std::vector<wem::Transform> moved(rest.begin(), rest.end());
    IkControlRestsAt(document.models[model], moved);
    out.result = wem::Rebind(document, model, moved, options);
    if (!out.result.ok || out.result.nodesMoved == 0) {
        // Nothing moved, or the re-bind refused: no entry, and the document is
        // as it was because `Rebind` checks before it writes.
        return out;
    }

    // The rest IS the pose now: left standing, it would be applied a second
    // time over the rest it became (§5.4).
    wem::Model& owner = document.models[model];
    if (slot < owner.testPoses.size()) {
        for (wem::Node& node : owner.nodes.nodes) {
            node.skin.poseDeltas.resize(owner.testPoses.size());
            node.skin.poseSources.resize(owner.testPoses.size(), wem::TPoseSource::None);
            node.skin.poseDeltas[slot] = wem::PoseDelta{};
            node.skin.poseSources[slot] = wem::TPoseSource::None;
        }
    }

    edit.after = owner;
    for (const auto& [index, _] : edit.clipsBefore)
        edit.clipsAfter.emplace_back(index, document.clips[index]);
    // The last act, inside the same entry: every bound is a union over the
    // clips, and a re-bind moved all of them.
    RecomputeExtents(document, model);
    edit.extents.after = ReadExtents(document, model);
    out.edit = std::move(edit);
    return out;
}

wem::Document ReposeScratch(const wem::Document& document, u32 model) {
    wem::Document scratch;
    if (model >= document.models.size())
        return scratch;
    scratch.profiles = document.profiles;
    scratch.defaultProfile = document.defaultProfile;
    scratch.space = document.space;
    scratch.models.push_back(document.models[model]);
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        scratch.clips.push_back(clip);
        scratch.clips.back().model = 0;
    }
    return scratch;
}

wem::RebindResult DryRunRebind(const wem::Document& document, u32 model, std::span<const wem::Transform> rest,
                               const wem::RebindOptions& options) {
    wem::Document scratch = ReposeScratch(document, model);
    if (scratch.models.empty()) {
        wem::RebindResult refused;
        refused.diagnostics.error(wem::DiagCode::Unspecified, "no such model");
        return refused;
    }
    return wem::Rebind(scratch, 0, rest, options);
}

} // namespace whiteout::flakes::edit

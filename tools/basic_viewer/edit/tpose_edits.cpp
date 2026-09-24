#include "edit/tpose_edits.h"

#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cmath>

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
    // Stored as the test pose it is: each turn in its parent's space.
    const std::vector<Quaternion> delta = wem::TPoseDeltaTurns(model.nodes, result);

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
        skin.poseDeltas[slot].rotation = delta[n];
        skin.poseSources[slot] = turn[n]->source;
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

bool WriteTPoseCorrection(wem::Model& model, u32 node, const Quaternion& turn, wem::TPoseSource source) {
    const u32 slot = SlotOf(model);
    if (slot == wem::kInvalidIndex || node >= model.nodes.size())
        return false;
    wem::NodeSkinSetup& skin = model.nodes.nodes[node].skin;
    skin.poseDeltas.resize(model.testPoses.size());
    skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    skin.poseDeltas[slot].rotation = turn;
    skin.poseSources[slot] = source;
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

NodePose PoseTPose(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    return PoseNodes(document, model, PoseTime{}, TestPoseDeltas(owner, SlotOf(owner)));
}

bool TurnTPoseJoint(wem::Model& model, u32 node, const NodePose& posed, const Quaternion& turn) {
    if (SlotOf(model) == wem::kInvalidIndex || node >= model.nodes.size() || node >= posed.frame.size())
        return false;
    // The node stands at `P * delta`, P its parent's posed frame: turned by
    // `turn` in the world it is `turn * P * delta = P * delta'`.
    const u32 parent = model.nodes.nodes[node].parent;
    const Quaternion above = parent < posed.frame.size() && parent != node
                                 ? wem::FromMatrix(posed.frame[parent]).rotation.normalized()
                                 : Quaternion::identity();
    return WriteTPoseCorrection(model, node,
                                (above.conjugate() * turn * above * TPoseTurnOf(model, node)).normalized());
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

namespace {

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

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @p limb laid straight along the line from its Upper to its End: built, not
/// solved, because soft reach eases toward straight and never arrives — on two
/// equal bones it stops a degree short. A foot keeps the rotation it stood in.
void StraightenLimb(wem::Document& document, u32 model, const wem::Limb& limb) {
    wem::Model& owner = document.models[model];
    const NodePose press = PoseTPose(document, model);
    const Vector3f upper = OriginOf(press.frame[limb.upper]);
    const Vector3f line = OriginOf(press.frame[limb.end]) - upper;
    const Vector3f u = OriginOf(press.frame[limb.lower]) - upper;
    if (u.length() < 1e-6f || line.length() < 1e-6f)
        return;
    TurnTPoseJoint(owner, limb.upper, press, Arc(u, line));
    // The Lower's bone, wherever the Upper's turn left it, onto the same line.
    const NodePose turned = PoseTPose(document, model);
    const Vector3f v = OriginOf(turned.frame[limb.end]) - OriginOf(turned.frame[limb.lower]);
    if (v.length() < 1e-6f)
        return;
    TurnTPoseJoint(owner, limb.lower, turned, Arc(v, line));
    if (owner.nodes.nodes[limb.end].rig.limb != wem::RigLimb::Leg)
        return;
    const NodePose bent = PoseTPose(document, model);
    const Quaternion was = wem::FromMatrix(press.frame[limb.end]).rotation.normalized();
    const Quaternion is = wem::FromMatrix(bent.frame[limb.end]).rotation.normalized();
    TurnTPoseJoint(owner, limb.end, bent, (was * is.conjugate()).normalized());
}

} // namespace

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
    // Reflected as the rows they are, in the model's space: a delta lives in
    // its parent's space, and the two sides' parents need not mirror.
    wem::TPoseResult rows = StoredTPose(model);
    const auto rowOf = [&](u32 node) {
        for (const wem::TPoseJoint& joint : rows.joints)
            if (joint.node == node)
                return joint.turn;
        return Quaternion::identity();
    };
    // Every partner read before any is written, so two limbs picked together
    // each take the other's as it was.
    std::vector<std::pair<u32, Quaternion>> writes;
    for (const u32 joint : TPoseLimbJoints(model, nodes)) {
        const u32 partner = joint < mirror.size() ? mirror[joint].node : wem::kInvalidNode;
        if (partner >= model.nodes.size() || partner == joint)
            continue;
        const Quaternion q = rowOf(partner);
        writes.emplace_back(joint, Quaternion{-q.x, q.y, -q.z, q.w});
    }
    if (writes.empty())
        return {};
    for (const auto& [joint, turn] : writes) {
        std::erase_if(rows.joints, [&](const wem::TPoseJoint& row) { return row.node == joint; });
        wem::TPoseJoint row;
        row.node = joint;
        row.turn = turn;
        row.source = wem::TPoseSource::You;
        rows.joints.push_back(row);
    }
    return StoreTPose(model, rows);
}

SkinSetupEdit StraightenTPoseLimbs(wem::Document& document, u32 model, std::span<const u32> nodes) {
    if (model >= document.models.size() || SlotOf(document.models[model]) == wem::kInvalidIndex)
        return {};
    wem::Model& owner = document.models[model];
    std::vector<wem::Limb> limbs;
    for (const u32 node : nodes)
        if (node < owner.nodes.size())
            if (const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, node))
                if (std::none_of(limbs.begin(), limbs.end(),
                                 [&](const wem::Limb& one) { return one.end == limb->end; }))
                    limbs.push_back(*limb);
    if (limbs.empty())
        return {};
    std::vector<u32> ends;
    for (const wem::Limb& limb : limbs)
        ends.push_back(limb.end);
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, owner, TPoseLimbJoints(owner, ends));
    // Pressed where the pose stands NOW, each one after the last.
    for (const wem::Limb& limb : limbs)
        StraightenLimb(document, model, limb);
    return MakeSkinSetupEdit(owner, std::move(capture));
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
    return wem::TPoseFromDeltas(model, SlotOf(model));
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

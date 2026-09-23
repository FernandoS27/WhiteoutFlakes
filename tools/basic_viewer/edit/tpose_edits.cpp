#include "edit/tpose_edits.h"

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

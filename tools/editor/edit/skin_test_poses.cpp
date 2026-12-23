// The test poses a model keeps to look at its weights in: saved, renamed, deleted
// and read.

#include "edit/skin_edits.h"

#include "edit/skin_state.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes::edit {

// ---- Saved test poses (§11.5) ----------------------------------------------------

SkinSetupEdit SaveTestPose(wem::Model& model, const std::string& name, u32 clip, f32 timeMs,
                           std::span<const NodeDelta> deltas) {
    if (name.empty())
        return {};
    SkinSetupCapture capture;
    // Saving one resizes EVERY node's `poseDeltas`, so every node is captured
    // along with the list (§13.1).
    CaptureSkinPoses(capture, model);
    CaptureSkinAllNodes(capture, model);

    wem::TestPose made;
    made.name = name;
    made.clip = clip;
    made.timeMs = timeMs;
    const auto at = std::find_if(model.testPoses.begin(), model.testPoses.end(),
                                 [&](const wem::TestPose& one) { return one.name == name; });
    u32 slot = 0;
    if (at != model.testPoses.end()) {
        slot = static_cast<u32>(at - model.testPoses.begin());
        *at = made;
    } else {
        slot = static_cast<u32>(model.testPoses.size());
        model.testPoses.push_back(made);
    }
    // Every node gets an entry, the identity where it was not moved: a node
    // whose list is short would otherwise read as a node added since. The
    // sources follow it one for one, and a pose saved by hand has none.
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        skin.poseDeltas.resize(model.testPoses.size());
        const NodeDelta* moved = FindDelta(deltas, n);
        skin.poseDeltas[slot] =
            moved ? wem::PoseDelta{moved->rotation, moved->translation} : wem::PoseDelta{};
        if (!skin.poseSources.empty()) {
            skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
            skin.poseSources[slot] = wem::TPoseSource::None;
        }
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit RenameTestPose(wem::Model& model, u32 pose, const std::string& name) {
    if (pose >= model.testPoses.size() || name.empty() || model.testPoses[pose].name == name)
        return {};
    SkinSetupCapture capture;
    CaptureSkinPoses(capture, model);
    model.testPoses[pose].name = name;
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit DeleteTestPose(wem::Model& model, u32 pose) {
    if (pose >= model.testPoses.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinPoses(capture, model);
    CaptureSkinAllNodes(capture, model);
    model.testPoses.erase(model.testPoses.begin() + pose);
    // The T-pose is an index into that list, so it shifts with it and goes when
    // it is the one deleted.
    if (model.tPose == pose)
        model.tPose = wem::kInvalidIndex;
    else if (model.tPose != wem::kInvalidIndex && model.tPose > pose)
        --model.tPose;
    // The entry goes from every node with it: the lists are parallel, and a
    // node left one long would read the next pose's delta (§11.5).
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        if (pose < skin.poseDeltas.size())
            skin.poseDeltas.erase(skin.poseDeltas.begin() + pose);
        if (skin.poseDeltas.size() > model.testPoses.size())
            skin.poseDeltas.resize(model.testPoses.size());
        if (pose < skin.poseSources.size())
            skin.poseSources.erase(skin.poseSources.begin() + pose);
        if (skin.poseSources.size() > skin.poseDeltas.size())
            skin.poseSources.resize(skin.poseDeltas.size());
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

std::vector<NodeDelta> TestPoseDeltas(const wem::Model& model, u32 pose) {
    std::vector<NodeDelta> out;
    if (pose >= model.testPoses.size())
        return out;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const std::vector<wem::PoseDelta>& held = model.nodes.nodes[n].skin.poseDeltas;
        if (pose >= held.size())
            continue;
        // The identity is not a hand move: a pose that leaves a bone alone must
        // leave `deltas` empty for it, or every bone would read as posed.
        SetDelta(out, {n, held[pose].rotation, held[pose].translation});
    }
    return out;
}

} // namespace whiteout::flakes::edit

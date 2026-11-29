#include "edit/skin_setup_edit.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;

namespace {

std::optional<geom::AttrLayer> LayerOf(const wem::Mesh& mesh, const std::string& name) {
    const geom::AttrLayer* layer = mesh.attributes.layer(name, geom::Domain::Vertex);
    if (layer == nullptr)
        return std::nullopt;
    return *layer;
}

bool SameLayer(const std::optional<geom::AttrLayer>& a, const std::optional<geom::AttrLayer>& b) {
    if (a.has_value() != b.has_value())
        return false;
    if (!a.has_value())
        return true;
    return a->name == b->name && a->domain == b->domain && a->type == b->type &&
           a->storage == b->storage && a->data == b->data;
}

void RestoreLayer(wem::Mesh& mesh, const SkinLayerChange& change,
                  const std::optional<geom::AttrLayer>& target) {
    if (!target.has_value()) {
        mesh.attributes.remove(change.layer, geom::Domain::Vertex);
        return;
    }
    geom::AttrLayer& layer =
        mesh.attributes.create(target->name, target->domain, target->type, target->storage);
    layer.data = target->data;
}

void StepSetup(wem::Document& document, const SkinSetupEdit& edit, u32 model, bool after) {
    if (model >= document.models.size())
        return;
    wem::Model& mdl = document.models[model];

    // The pose list first: a node's `poseDeltas` is parallel to it, and putting
    // the records back against a list of the other length would leave the two
    // disagreeing for as long as the restore ran.
    const std::optional<std::vector<wem::TestPose>>& poses =
        after ? edit.posesAfter : edit.posesBefore;
    if (poses.has_value()) {
        mdl.testPoses = *poses;
        mdl.tPose = after ? edit.tPoseAfter : edit.tPoseBefore;
    }

    const std::vector<std::pair<u32, wem::NodeSkinSetup>>& nodes =
        after ? edit.nodesAfter : edit.nodesBefore;
    for (const auto& [node, setup] : nodes) {
        if (node >= mdl.nodes.size())
            continue;
        mdl.nodes.nodes[node].skin = setup;
    }

    for (const SkinLayerChange& change : edit.layers) {
        if (change.mesh >= mdl.meshes.size())
            continue;
        RestoreLayer(mdl.meshes[change.mesh], change, after ? change.after : change.before);
    }
}

} // namespace

void CaptureSkinNodes(SkinSetupCapture& capture, const wem::Model& model,
                      std::span<const u32> nodes) {
    for (const u32 node : nodes) {
        if (node >= model.nodes.size())
            continue;
        const auto held = std::find_if(capture.nodes.begin(), capture.nodes.end(),
                                       [&](const auto& pair) { return pair.first == node; });
        if (held != capture.nodes.end())
            continue;
        capture.nodes.emplace_back(node, model.nodes.nodes[node].skin);
    }
}

void CaptureSkinAllNodes(SkinSetupCapture& capture, const wem::Model& model) {
    std::vector<u32> all(model.nodes.size());
    for (u32 node = 0; node < all.size(); ++node)
        all[node] = node;
    CaptureSkinNodes(capture, model, all);
}

void CaptureSkinPoses(SkinSetupCapture& capture, const wem::Model& model) {
    if (!capture.poses.has_value()) {
        capture.poses = model.testPoses;
        capture.tPose = model.tPose;
    }
}

void CaptureSkinLayer(SkinSetupCapture& capture, const wem::Model& model, u32 mesh,
                      const std::string& layer) {
    if (mesh >= model.meshes.size())
        return;
    const auto held = std::find_if(capture.layers.begin(), capture.layers.end(),
                                   [&](const SkinSetupCapture::Layer& entry) {
                                       return entry.mesh == mesh && entry.layer == layer;
                                   });
    if (held != capture.layers.end())
        return;
    SkinSetupCapture::Layer entry;
    entry.mesh = mesh;
    entry.layer = layer;
    entry.before = LayerOf(model.meshes[mesh], layer);
    capture.layers.push_back(std::move(entry));
}

SkinSetupEdit MakeSkinSetupEdit(const wem::Model& model, SkinSetupCapture capture) {
    SkinSetupEdit edit;
    for (auto& [node, before] : capture.nodes) {
        if (node >= model.nodes.size())
            continue;
        const wem::NodeSkinSetup& now = model.nodes.nodes[node].skin;
        if (before == now)
            continue;
        edit.nodesBefore.emplace_back(node, std::move(before));
        edit.nodesAfter.emplace_back(node, now);
    }

    if (capture.poses.has_value() &&
        (*capture.poses != model.testPoses || capture.tPose != model.tPose)) {
        edit.posesBefore = std::move(capture.poses);
        edit.posesAfter = model.testPoses;
        edit.tPoseBefore = capture.tPose;
        edit.tPoseAfter = model.tPose;
    }

    for (SkinSetupCapture::Layer& entry : capture.layers) {
        if (entry.mesh >= model.meshes.size())
            continue;
        std::optional<geom::AttrLayer> now = LayerOf(model.meshes[entry.mesh], entry.layer);
        if (SameLayer(entry.before, now))
            continue;
        SkinLayerChange change;
        change.mesh = entry.mesh;
        change.layer = std::move(entry.layer);
        change.before = std::move(entry.before);
        change.after = std::move(now);
        edit.layers.push_back(std::move(change));
    }
    return edit;
}

void Undo(wem::Document& document, const SkinSetupEdit& edit, u32 model) {
    StepSetup(document, edit, model, false);
}

void Redo(wem::Document& document, const SkinSetupEdit& edit, u32 model) {
    StepSetup(document, edit, model, true);
}

std::vector<u32> NodesOf(const SkinSetupEdit& edit) {
    std::vector<u32> nodes;
    nodes.reserve(edit.nodesBefore.size());
    for (const auto& [node, setup] : edit.nodesBefore)
        nodes.push_back(node);
    return nodes;
}

} // namespace whiteout::flakes::edit

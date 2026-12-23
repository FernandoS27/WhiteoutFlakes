#pragma once

// ============================================================================
// The Workshop's scene tools as journal entries (wem/scene_ops.h): the Scene
// Rescaler's rescale and the Scene Merger's merge, as images of the whole
// document, and a merged group placed, as images of what the placement wrote.
//
// Images rather than inverses for `RebindEdit`'s reason: a rescale and a
// placement rewrite vertices, pivots and keys at once, and running them
// backwards would not come back byte-identical in float32. The undo and redo
// are inline, as `AnimTransferEdit`'s are, so every target that links the
// journal need not link the tools.
// ============================================================================

#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/scene_ops.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::models::wem::skinning {
struct BoneReducePlan;
}

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The whole document either side: a rescale, or a merge.
struct SceneImageEdit {
    std::shared_ptr<const wem::Document> before;
    std::shared_ptr<const wem::Document> after;
    u32 model = 0;
    /// What it added, which its undo takes away again: a merge's nodes, meshes,
    /// slots and textures, and a loop (a merge's, or the frame loop a rescale
    /// keyed a PopcornFX emitter's scale on).
    bool addsNodes = false;
    bool addsMeshes = false;
    bool addsMaterials = false;
    bool addsClips = false;
    /// Make Portrait Camera's swap: two nodes trade numbers.
    bool renumbersNodes = false;

    bool empty() const {
        return !before || !after;
    }
};

inline void Undo(wem::Document& document, const SceneImageEdit& edit, u32) {
    if (edit.before)
        document = *edit.before;
}

inline void Redo(wem::Document& document, const SceneImageEdit& edit, u32) {
    if (edit.after)
        document = *edit.after;
}

/// The meshes @p edit reshapes: every one of a rescale's, a merge's own.
inline std::vector<u32> MeshesOf(const SceneImageEdit& edit) {
    std::vector<u32> meshes;
    if (!edit.before || !edit.after || edit.model >= edit.after->models.size())
        return meshes;
    const u32 count = static_cast<u32>(edit.after->models[edit.model].meshes.size());
    const u32 first = edit.addsMeshes && edit.model < edit.before->models.size()
                          ? static_cast<u32>(edit.before->models[edit.model].meshes.size())
                          : 0u;
    for (u32 m = first; m < count; ++m)
        meshes.push_back(m);
    return meshes;
}

/// A group placed: its nodes, the meshes riding it, the channel table and the
/// clips the keys are in, either side; and the clips it appended (a frame loop).
struct ScenePlaceEdit {
    u32 model = 0;
    std::vector<std::pair<u32, wem::Node>> nodesBefore;
    std::vector<std::pair<u32, wem::Node>> nodesAfter;
    std::vector<MeshGeometryEdit::Change> meshes;
    wem::AnimChannelTable channelsBefore;
    wem::AnimChannelTable channelsAfter;
    std::vector<std::pair<u32, wem::Clip>> clipsBefore;
    std::vector<std::pair<u32, wem::Clip>> clipsAfter;
    /// The document's clip count before; every clip in `appended` came after it.
    u32 clipCount = 0;
    std::vector<wem::Clip> appended;
    /// On an explicit rig a scale restates the game stages and the bodies
    /// riding the group too: the model's, either side.
    bool records = false;
    std::vector<wem::PoseStage> stagesBefore;
    std::vector<wem::PoseStage> stagesAfter;
    wem::PhysicsSet physicsBefore;
    wem::PhysicsSet physicsAfter;

    bool empty() const {
        return nodesBefore.empty();
    }
};

inline void Undo(wem::Document& document, const ScenePlaceEdit& edit, u32) {
    if (edit.model >= document.models.size())
        return;
    wem::Model& model = document.models[edit.model];
    for (const auto& [index, node] : edit.nodesBefore)
        if (index < model.nodes.size())
            model.nodes.nodes[index] = node;
    for (const MeshGeometryEdit::Change& change : edit.meshes)
        if (change.mesh < model.meshes.size() && change.before)
            model.meshes[change.mesh] = *change.before;
    model.animChannels = edit.channelsBefore;
    if (edit.records) {
        model.poseStages = edit.stagesBefore;
        model.physics = edit.physicsBefore;
    }
    if (document.clips.size() > edit.clipCount)
        document.clips.resize(edit.clipCount);
    for (const auto& [index, clip] : edit.clipsBefore)
        if (index < document.clips.size())
            document.clips[index] = clip;
}

inline void Redo(wem::Document& document, const ScenePlaceEdit& edit, u32) {
    if (edit.model >= document.models.size())
        return;
    wem::Model& model = document.models[edit.model];
    for (const auto& [index, node] : edit.nodesAfter)
        if (index < model.nodes.size())
            model.nodes.nodes[index] = node;
    for (const MeshGeometryEdit::Change& change : edit.meshes)
        if (change.mesh < model.meshes.size() && change.after)
            model.meshes[change.mesh] = *change.after;
    model.animChannels = edit.channelsAfter;
    if (edit.records) {
        model.poseStages = edit.stagesAfter;
        model.physics = edit.physicsAfter;
    }
    for (const auto& [index, clip] : edit.clipsAfter)
        if (index < document.clips.size())
            document.clips[index] = clip;
    document.clips.insert(document.clips.end(), edit.appended.begin(), edit.appended.end());
}

/// The meshes @p edit reshapes, ascending.
inline std::vector<u32> MeshesOf(const ScenePlaceEdit& edit) {
    std::vector<u32> meshes;
    for (const MeshGeometryEdit::Change& change : edit.meshes)
        meshes.push_back(change.mesh);
    return meshes;
}

// ---- The commands ---------------------------------------------------------------

/// Every length of @p document restated at @p factor (`wem::RescaleScene`), as
/// one entry; empty when refused or when the factor is 1.
SceneImageEdit RescaleSceneEdit(wem::Document& document, u32 model, f32 factor,
                                wem::SceneRescaleResult* result = nullptr);

/// Model @p from of @p donor merged into @p model (`wem::MergeModel`), as one
/// entry; empty when refused.
SceneImageEdit MergeSceneEdit(wem::Document& document, u32 model, wem::Document donor, u32 from,
                              const wem::MergeOptions& options, wem::MergeResult* result = nullptr);

/// @p plan applied (`wem::skinning::PlanBoneReduction`, the Reduce Bones
/// tool): its vertices weighted anew, then its bones taken out with their
/// channels, as one entry; empty when it drops none.
SceneImageEdit ReduceBonesEdit(wem::Document& document, u32 model, const wem::skinning::BoneReducePlan& plan);

/// The before of a placement of @p nodes (ascending) in @p model: the nodes,
/// the meshes riding them, the channel table, and the clips it can write.
ScenePlaceEdit BeginPlacementCapture(const wem::Document& document, u32 model, const std::vector<u32>& nodes);

/// @p edit's after, read from @p document as the placement left it.
void EndPlacementCapture(ScenePlaceEdit& edit, const wem::Document& document);

/// @p root's subtree, and what rides it, placed (`wem::PlaceNodes`), as one
/// entry; empty when nothing moved.
ScenePlaceEdit PlaceGroupEdit(wem::Document& document, u32 model, u32 root, const wem::Placement& placement,
                              wem::PlaceResult* result = nullptr);

// ---- Groups -------------------------------------------------------------------------

/// What a group is in the model as it stands: its root's subtree, and the
/// meshes with a vertex riding it.
struct SceneGroup {
    u32 root = wem::kInvalidNode;
    std::vector<u32> nodes;
    std::vector<u32> meshes;
};

/// The group rooted at the node named @p name, or an empty one (`root`
/// invalid) when no node answers to it.
SceneGroup FindGroup(const wem::Model& model, const std::string& name);

/// Whether placing @p group moves anything that is seen: a mesh on its bones,
/// or a light, an emitter or the like. A model merged onto this one's own bones
/// leaves a group with neither.
bool GroupPlacesAnything(const wem::Model& model, const SceneGroup& group);

/// The groups @p names name in a model, made again only when the model moved:
/// the panel and the overlay read them every frame.
class SceneGroupCache {
public:
    const std::vector<SceneGroup>& Of(const wem::Model& model, u64 session, u32 generation,
                                      const std::vector<std::string>& names);

private:
    std::vector<SceneGroup> groups_;
    std::vector<std::string> names_;
    u64 session_ = 0;
    u32 generation_ = ~0u;
};

/// The meshes with a vertex riding one of @p nodes (ascending).
std::vector<u32> MeshesRiding(const wem::Model& model, const std::vector<u32>& nodes);

/// Where @p node stands, the point a group rooted there turns and scales
/// about: its pivot on a pivot rig, its bind's origin on an explicit one,
/// whose pivots say nothing.
Vector3f GroupOrigin(const wem::NodeTree& tree, u32 node);

/// The placement that turns about and scales from @p origin, then moves:
/// `p -> origin + move + turn(scale * (p - origin))`.
wem::Placement PlacementAbout(const Vector3f& origin, const Vector3f& move, const Quaternion& turn, f32 scale);

} // namespace whiteout::flakes::edit

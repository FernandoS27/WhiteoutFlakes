#include "edit/edit_step.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

template <class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

} // namespace

bool Empty(const EditStep& edit) {
    return std::visit([](const auto& step) { return step.empty(); }, edit.kind);
}

void UndoEdit(wem::Document& document, const EditStep& edit, u32 model) {
    std::visit([&](const auto& step) { Undo(document, step, model); }, edit.kind);
}

void RedoEdit(wem::Document& document, const EditStep& edit, u32 model) {
    std::visit([&](const auto& step) { Redo(document, step, model); }, edit.kind);
}

void UndoEdit(wem::NodeTree& tree, const EditStep& edit) {
    std::visit(
        [&](const auto& step) {
            if constexpr (requires { Undo(tree, step); })
                Undo(tree, step);
        },
        edit.kind);
}

void RedoEdit(wem::NodeTree& tree, const EditStep& edit) {
    std::visit(
        [&](const auto& step) {
            if constexpr (requires { Redo(tree, step); })
                Redo(tree, step);
        },
        edit.kind);
}

bool DrawsNothing(const EditStep& edit) {
    if (const auto* rest = std::get_if<NodeRestEdit>(&edit.kind))
        return rest->drawsNothing;
    return std::holds_alternative<PortraitCameraEdit>(edit.kind) || ReadsNothing(edit) || BlendsOnly(edit);
}

bool BlendsOnly(const EditStep& edit) {
    const auto* anim = std::get_if<AnimEdit>(&edit.kind);
    return anim != nullptr && anim->blendsOnly;
}

bool ReadsNothing(const EditStep& edit) {
    // Live Symmetry turned on or off alone.
    if (const auto* geometry = std::get_if<MeshGeometryEdit>(&edit.kind))
        return geometry->changes.empty();
    return std::holds_alternative<PoseLibraryEdit>(edit.kind) || std::holds_alternative<NodeGroupEdit>(edit.kind) ||
           std::holds_alternative<ReferenceEdit>(edit.kind);
}

bool PhysicsDrawsNothing(const EditStep& edit) {
    const auto* physics = std::get_if<PhysicsEdit>(&edit.kind);
    return physics != nullptr && physics->bodiesOnly;
}

bool RenumbersNodes(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return true; },
                          [](const NodeLinkEdit& link) { return !link.remap.empty(); },
                          [](const MaterialAddEdit&) { return false; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return false; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return false; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return false; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return false; },
                          [](const ClipRemoveEdit&) { return false; },
                          [](const ClipOrderEdit&) { return false; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const MeshRemoveEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          // A move to Warcraft III may restate the rig with helpers.
                          [](const ProfileEdit& profile) { return profile.renumbersNodes; },
                          [](const RigEdit&) { return false; },
                          [](const DisplayEdit&) { return false; },
                          [](const LodExportEdit&) { return false; },
                          [](const MeshGeometryEdit&) { return false; },
                          // A re-bind turns the rig: no node, mesh, material or clip
                          // changes its number, which is what lets `MeshGeometryEdit`
                          // ride inside one.
                          [](const RebindEdit&) { return false; },
                          [](const UvSetEdit&) { return false; },
                          [](const UvEdit&) { return false; },
                          [](const AnimTransferEdit&) { return false; },
                          [](const TrackSetEdit&) { return false; },
                          [](const StageEdit&) { return false; },
                          [](const PoseLibraryEdit&) { return false; },
                          [](const PhysicsEdit&) { return false; },
                          // Make Portrait Camera trades two cameras' numbers.
                          [](const SceneImageEdit& scene) { return scene.renumbersNodes; },
                          [](const ScenePlaceEdit&) { return false; },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                          [](const NodeGroupEdit&) { return false; },
                          [](const ReferenceEdit&) { return false; },
                      },
                      edit.kind);
}

bool RenumbersMaterials(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return false; },
                          [](const NodeLinkEdit&) { return false; },
                          [](const MaterialAddEdit&) { return true; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return true; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return true; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return true; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return false; },
                          [](const ClipRemoveEdit&) { return false; },
                          [](const ClipOrderEdit&) { return false; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const MeshRemoveEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          // Make Active changes which set every material index the panels
                          // hold names, and Add and Delete add or take channels the curve
                          // rows name.
                          [](const ProfileEdit&) { return true; },
                          [](const RigEdit&) { return false; },
                          [](const DisplayEdit&) { return false; },
                          [](const LodExportEdit&) { return false; },
                          [](const MeshGeometryEdit&) { return false; },
                          [](const RebindEdit&) { return false; },
                          // A Transfer appends textures, and an undo pops them: an index
                          // past the table's old end means something else afterwards.
                          [](const UvSetEdit& sets) { return !sets.textures.empty(); },
                          [](const UvEdit&) { return false; },
                          [](const AnimTransferEdit&) { return false; },
                          [](const TrackSetEdit&) { return false; },
                          [](const StageEdit&) { return false; },
                          [](const PoseLibraryEdit&) { return false; },
                          [](const PhysicsEdit&) { return false; },
                          // A merge appends slots and textures, and its undo pops them.
                          [](const SceneImageEdit& scene) { return scene.addsMaterials; },
                          [](const ScenePlaceEdit&) { return false; },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                          [](const NodeGroupEdit&) { return false; },
                          [](const ReferenceEdit&) { return false; },
                      },
                      edit.kind);
}

bool RenumbersClips(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return false; },
                          [](const NodeLinkEdit&) { return false; },
                          [](const MaterialAddEdit&) { return false; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return false; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return false; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return false; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return true; },
                          [](const ClipRemoveEdit&) { return true; },
                          [](const ClipOrderEdit&) { return true; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const MeshRemoveEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          [](const ProfileEdit&) { return false; },
                          [](const RigEdit&) { return false; },
                          [](const DisplayEdit&) { return false; },
                          [](const LodExportEdit&) { return false; },
                          [](const MeshGeometryEdit&) { return false; },
                          [](const RebindEdit&) { return false; },
                          [](const UvSetEdit&) { return false; },
                          [](const UvEdit&) { return false; },
                          // A transfer appends animations, or replaces one where it stood.
                          [](const AnimTransferEdit&) { return true; },
                          [](const TrackSetEdit&) { return false; },
                          [](const StageEdit&) { return false; },
                          [](const PoseLibraryEdit&) { return false; },
                          [](const PhysicsEdit&) { return false; },
                          // A merge's loops, a frame loop a rescale or a placement made.
                          [](const SceneImageEdit& scene) { return scene.addsClips; },
                          [](const ScenePlaceEdit& place) { return !place.appended.empty(); },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                          [](const NodeGroupEdit&) { return false; },
                          [](const ReferenceEdit&) { return false; },
                      },
                      edit.kind);
}

bool RenumbersMeshes(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return false; },
                          [](const NodeLinkEdit&) { return false; },
                          [](const MaterialAddEdit&) { return false; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return false; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return false; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return false; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return false; },
                          [](const ClipRemoveEdit&) { return false; },
                          [](const ClipOrderEdit&) { return false; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return true; },
                          [](const MeshRemoveEdit&) { return true; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          [](const ProfileEdit&) { return false; },
                          [](const RigEdit&) { return false; },
                          [](const DisplayEdit&) { return false; },
                          [](const LodExportEdit&) { return false; },
                          [](const MeshGeometryEdit&) { return false; },
                          [](const RebindEdit&) { return false; },
                          [](const UvSetEdit&) { return false; },
                          [](const UvEdit&) { return false; },
                          [](const AnimTransferEdit&) { return false; },
                          [](const TrackSetEdit&) { return false; },
                          [](const StageEdit&) { return false; },
                          [](const PoseLibraryEdit&) { return false; },
                          [](const PhysicsEdit&) { return false; },
                          // A merge appends meshes; its undo takes them away.
                          [](const SceneImageEdit& scene) { return scene.addsMeshes; },
                          [](const ScenePlaceEdit&) { return false; },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                          [](const NodeGroupEdit&) { return false; },
                          [](const ReferenceEdit&) { return false; },
                      },
                      edit.kind);
}

std::vector<u32> SkinMeshesOf(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return std::vector<u32>{}; },
                          [](const NodePropsEdit&) { return std::vector<u32>{}; },
                          [](const NodeAddEdit&) { return std::vector<u32>{}; },
                          [](const NodeCopyEdit&) { return std::vector<u32>{}; },
                          [](const NodeRemoveEdit&) { return std::vector<u32>{}; },
                          [](const NodeLinkEdit&) { return std::vector<u32>{}; },
                          [](const MaterialAddEdit&) { return std::vector<u32>{}; },
                          [](const MaterialBindEdit&) { return std::vector<u32>{}; },
                          [](const MaterialRenameEdit&) { return std::vector<u32>{}; },
                          [](const MaterialValueEdit&) { return std::vector<u32>{}; },
                          [](const MaterialRemoveEdit&) { return std::vector<u32>{}; },
                          [](const SectionMaterialEdit&) { return std::vector<u32>{}; },
                          [](const TextureAddEdit&) { return std::vector<u32>{}; },
                          [](const TextureValueEdit&) { return std::vector<u32>{}; },
                          [](const TextureRemoveEdit&) { return std::vector<u32>{}; },
                          [](const AnimEdit&) { return std::vector<u32>{}; },
                          [](const ClipAddEdit&) { return std::vector<u32>{}; },
                          [](const ClipRemoveEdit&) { return std::vector<u32>{}; },
                          [](const ClipOrderEdit&) { return std::vector<u32>{}; },
                          [](const ExtentEdit&) { return std::vector<u32>{}; },
                          [](const MeshPropsEdit&) { return std::vector<u32>{}; },
                          // A merge rewrites the binding of the mesh that
                          // absorbed the others, and renumbers the rest: the
                          // rebuild that renumbering forces is the only honest
                          // picture, so nothing is sent live.
                          [](const MeshMergeEdit&) { return std::vector<u32>{}; },
                          [](const MeshRemoveEdit&) { return std::vector<u32>{}; },
                          [](const SkinEdit& skin) { return MeshesOf(skin); },
                          // The saved setup holds locks, envelopes, joints and
                          // test poses -- none of them a weight. A classic PIN is
                          // not a weight either, but it moves the classic file's
                          // groups, which Written as ▸ Classic sends (§12.6).
                          [](const SkinSetupEdit& setup) {
                              std::vector<u32> meshes;
                              for (const SkinLayerChange& layer : setup.layers)
                                  if (layer.layer == wem::geom::names::kClassicBones)
                                      meshes.push_back(layer.mesh);
                              std::sort(meshes.begin(), meshes.end());
                              meshes.erase(std::unique(meshes.begin(), meshes.end()),
                                           meshes.end());
                              return meshes;
                          },
                          [](const NewPartEdit& part) { return MeshesOf(part.skin); },
                          [](const ProfileEdit&) { return std::vector<u32>{}; },
                          [](const RigEdit&) { return std::vector<u32>{}; },
                          [](const DisplayEdit&) { return std::vector<u32>{}; },
                          [](const LodExportEdit&) { return std::vector<u32>{}; },
                          // The reshaped meshes have other vertices once the rebuild
                          // lands, and live skin sent before it would reach an actor
                          // with the old count (plan C51): the rebuild carries it.
                          [](const MeshGeometryEdit&) { return std::vector<u32>{}; },
                          // Every vertex of the model moved, so the rebuild carries the
                          // skin rather than a live send racing it.
                          [](const RebindEdit&) { return std::vector<u32>{}; },
                          [](const UvSetEdit&) { return std::vector<u32>{}; },
                          [](const UvEdit&) { return std::vector<u32>{}; },
                          [](const AnimTransferEdit&) { return std::vector<u32>{}; },
                          [](const TrackSetEdit&) { return std::vector<u32>{}; },
                          [](const StageEdit&) { return std::vector<u32>{}; },
                          [](const PoseLibraryEdit&) { return std::vector<u32>{}; },
                          [](const PhysicsEdit&) { return std::vector<u32>{}; },
                          // The rebuild carries them: every vertex they reach moved.
                          [](const SceneImageEdit&) { return std::vector<u32>{}; },
                          [](const ScenePlaceEdit&) { return std::vector<u32>{}; },
                          [](const PortraitCameraEdit&) { return std::vector<u32>{}; },
                          [](const ProfileMaskEdit&) { return std::vector<u32>{}; },
                          [](const EffectValueEdit&) { return std::vector<u32>{}; },
                          [](const NodeGroupEdit&) { return std::vector<u32>{}; },
                          [](const ReferenceEdit&) { return std::vector<u32>{}; },
                      },
                      edit.kind);
}

std::vector<u32> ReshapesMeshes(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return std::vector<u32>{}; },
                          [](const NodePropsEdit&) { return std::vector<u32>{}; },
                          [](const NodeAddEdit&) { return std::vector<u32>{}; },
                          [](const NodeCopyEdit&) { return std::vector<u32>{}; },
                          [](const NodeRemoveEdit&) { return std::vector<u32>{}; },
                          [](const NodeLinkEdit&) { return std::vector<u32>{}; },
                          [](const MaterialAddEdit&) { return std::vector<u32>{}; },
                          [](const MaterialBindEdit&) { return std::vector<u32>{}; },
                          [](const MaterialRenameEdit&) { return std::vector<u32>{}; },
                          [](const MaterialValueEdit&) { return std::vector<u32>{}; },
                          [](const MaterialRemoveEdit&) { return std::vector<u32>{}; },
                          [](const SectionMaterialEdit&) { return std::vector<u32>{}; },
                          [](const TextureAddEdit&) { return std::vector<u32>{}; },
                          [](const TextureValueEdit&) { return std::vector<u32>{}; },
                          [](const TextureRemoveEdit&) { return std::vector<u32>{}; },
                          [](const AnimEdit&) { return std::vector<u32>{}; },
                          [](const ClipAddEdit&) { return std::vector<u32>{}; },
                          [](const ClipRemoveEdit&) { return std::vector<u32>{}; },
                          [](const ClipOrderEdit&) { return std::vector<u32>{}; },
                          [](const ExtentEdit&) { return std::vector<u32>{}; },
                          [](const MeshPropsEdit&) { return std::vector<u32>{}; },
                          [](const MeshMergeEdit&) { return std::vector<u32>{}; },
                          [](const MeshRemoveEdit&) { return std::vector<u32>{}; },
                          [](const SkinEdit&) { return std::vector<u32>{}; },
                          [](const SkinSetupEdit&) { return std::vector<u32>{}; },
                          [](const NewPartEdit&) { return std::vector<u32>{}; },
                          [](const ProfileEdit&) { return std::vector<u32>{}; },
                          // A rig edit moves nodes, never a mesh's vertices.
                          [](const RigEdit&) { return std::vector<u32>{}; },
                          [](const DisplayEdit&) { return std::vector<u32>{}; },
                          [](const LodExportEdit&) { return std::vector<u32>{}; },
                          [](const MeshGeometryEdit& geometry) { return MeshesOf(geometry); },
                          [](const RebindEdit& rebind) {
                              std::vector<u32> meshes;
                              for (u32 m = 0; m < rebind.after.meshes.size(); ++m)
                                  meshes.push_back(m);
                              return meshes;
                          },
                          // Adding or deleting a set re-splits every drawn vertex of the
                          // meshes it touched, so the picture has to come back.
                          [](const UvSetEdit& sets) { return MeshesOf(sets); },
                          [](const UvEdit& uv) { return MeshesOf(uv); },
                          [](const AnimTransferEdit&) { return std::vector<u32>{}; },
                          [](const TrackSetEdit&) { return std::vector<u32>{}; },
                          [](const StageEdit&) { return std::vector<u32>{}; },
                          [](const PoseLibraryEdit&) { return std::vector<u32>{}; },
                          // *Make cloth* adds a cage to a mesh.
                          [](const PhysicsEdit& physics) {
                              std::vector<u32> meshes;
                              for (u32 m = 0; physics.after.keepsMeshes && m < physics.after.meshes.size(); ++m)
                                  meshes.push_back(m);
                              return meshes;
                          },
                          [](const SceneImageEdit& scene) { return MeshesOf(scene); },
                          [](const ScenePlaceEdit& place) { return MeshesOf(place); },
                          [](const PortraitCameraEdit&) { return std::vector<u32>{}; },
                          [](const ProfileMaskEdit&) { return std::vector<u32>{}; },
                          [](const EffectValueEdit&) { return std::vector<u32>{}; },
                          [](const NodeGroupEdit&) { return std::vector<u32>{}; },
                          [](const ReferenceEdit&) { return std::vector<u32>{}; },
                      },
                      edit.kind);
}

// ---- What a step touched (MCP_NEXT_PLAN.md 7.2) ------------------------------------------

namespace {

void AddUnique(std::vector<u32>& list, u32 value) {
    if (std::find(list.begin(), list.end(), value) == list.end())
        list.push_back(value);
}

void AddKeys(StepTouch& touch, const AnimEdit& edit) {
    for (const ClipChange& clip : edit.clips) {
        AddUnique(touch.clips, clip.clip);
        for (const ContainerChange& container : clip.containers) {
            for (const wem::SubTrack& track : container.before) {
                AddUnique(touch.channels, track.channel);
                touch.keysBefore += static_cast<u32>(track.times.size());
            }
            for (const wem::SubTrack& track : container.after) {
                AddUnique(touch.channels, track.channel);
                touch.keysAfter += static_cast<u32>(track.times.size());
            }
        }
    }
    for (const wem::AnimChannel& channel : edit.appended)
        AddUnique(touch.channels, channel.id);
}

/// The nodes @p channels animate, through @p model's table.
void AddChannelNodes(StepTouch& touch, const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return;
    for (const u32 id : touch.channels)
        if (const wem::AnimChannel* channel = document.models[model].animChannels.find(id))
            if (channel->target.kind == wem::TrackTarget::Kind::Node)
                AddUnique(touch.nodes, channel->target.node);
}

/// The clips two captures hold differently, compared whole.
void AddChangedClips(StepTouch& touch, const std::vector<wem::Clip>& before, const std::vector<wem::Clip>& after) {
    for (usize i = 0; i < before.size() && i < after.size(); ++i)
        if (!wem::SameReflected(before[i], after[i]))
            AddUnique(touch.clips, static_cast<u32>(i));
}

} // namespace

StepTouch Summarize(const EditStep& step, const wem::Document& document, u32 model) {
    StepTouch touch;
    std::visit(
        Overloaded{
            [&](const NodeRestEdit& e) {
                touch.kind = "rest pose";
                for (const NodeRestState& s : e.after)
                    AddUnique(touch.nodes, s.node);
            },
            [&](const NodePropsEdit& e) {
                touch.kind = "node properties";
                AddUnique(touch.nodes, e.node);
            },
            [&](const NodeAddEdit& e) {
                touch.kind = "node added";
                AddUnique(touch.nodes, e.node);
            },
            [&](const NodeCopyEdit& e) {
                touch.kind = "nodes copied";
                for (u32 i = 0; i < e.nodes.size(); ++i)
                    AddUnique(touch.nodes, e.first + i);
            },
            [&](const NodeRemoveEdit& e) {
                touch.kind = "nodes removed";
                touch.nodes = e.removed;
            },
            [&](const NodeLinkEdit& e) {
                touch.kind = "nodes linked";
                touch.nodes = e.nodes;
            },
            [&](const MaterialAddEdit&) { touch.kind = "material added"; },
            [&](const MaterialBindEdit&) { touch.kind = "material bound"; },
            [&](const MaterialRenameEdit&) { touch.kind = "material renamed"; },
            [&](const MaterialValueEdit&) { touch.kind = "material"; },
            [&](const MaterialRemoveEdit&) { touch.kind = "materials removed"; },
            [&](const SectionMaterialEdit& e) {
                touch.kind = "materials assigned";
                for (const SectionMaterialEdit::Change& c : e.changes)
                    AddUnique(touch.meshes, c.section.mesh);
            },
            [&](const TextureAddEdit&) { touch.kind = "texture added"; },
            [&](const TextureValueEdit&) { touch.kind = "texture"; },
            [&](const TextureRemoveEdit&) { touch.kind = "textures removed"; },
            [&](const AnimEdit& e) {
                AddKeys(touch, e);
                // A rename, a loop flag, a speed: the clip's own fields alone.
                touch.kind = touch.keysBefore || touch.keysAfter || !e.appended.empty() ? "keys" : "clip fields";
                AddChannelNodes(touch, document, model);
            },
            [&](const ClipAddEdit&) { touch.kind = "clip added"; },
            [&](const ClipRemoveEdit& e) {
                touch.kind = "clip removed";
                AddUnique(touch.clips, e.index);
            },
            [&](const ClipOrderEdit& e) {
                touch.kind = "clips reordered";
                for (u32 c = 0; c < e.remap.size(); ++c)
                    if (e.remap[c] != c)
                        AddUnique(touch.clips, e.remap[c]);
            },
            [&](const ExtentEdit&) { touch.kind = "extents"; },
            [&](const MeshPropsEdit& e) {
                touch.kind = "mesh properties";
                for (const MeshPropsEdit::Change& c : e.changes)
                    AddUnique(touch.meshes, c.mesh);
            },
            [&](const MeshMergeEdit& e) {
                touch.kind = "meshes merged";
                touch.meshes = e.meshes;
            },
            [&](const MeshRemoveEdit& e) {
                touch.kind = "meshes removed";
                touch.meshes = e.meshes;
            },
            [&](const SkinEdit& e) {
                touch.kind = "skin";
                for (const SkinMeshChange& c : e.meshes)
                    AddUnique(touch.meshes, c.mesh);
            },
            [&](const SkinSetupEdit&) { touch.kind = "skin setup"; },
            [&](const NewPartEdit& e) {
                touch.kind = "new part";
                AddUnique(touch.nodes, e.node.node);
                for (const SkinMeshChange& c : e.skin.meshes)
                    AddUnique(touch.meshes, c.mesh);
            },
            [&](const ProfileEdit&) {
                touch.kind = "profile";
                touch.whole = true;
            },
            [&](const RigEdit& e) {
                touch.kind = "rig labels";
                for (const auto& [node, rig] : e.after)
                    AddUnique(touch.nodes, node);
            },
            [&](const DisplayEdit& e) {
                touch.kind = "bone display";
                for (const auto& [node, display] : e.after)
                    AddUnique(touch.nodes, node);
            },
            [&](const LodExportEdit&) { touch.kind = "levels of detail"; },
            [&](const MeshGeometryEdit& e) {
                touch.kind = "geometry";
                for (const MeshGeometryEdit::Change& c : e.changes)
                    AddUnique(touch.meshes, c.mesh);
            },
            [&](const RebindEdit&) {
                touch.kind = "rebind";
                touch.whole = true;
            },
            [&](const UvSetEdit& e) {
                touch.kind = "UV sets";
                for (const UvSetEdit::MeshChange& c : e.meshes)
                    AddUnique(touch.meshes, c.mesh);
            },
            [&](const UvEdit& e) {
                touch.kind = "UVs";
                for (const MeshGeometryEdit::Change& c : e.changes)
                    AddUnique(touch.meshes, c.mesh);
            },
            [&](const AnimTransferEdit&) { touch.kind = "animation transfer"; },
            [&](const TrackSetEdit&) { touch.kind = "track sets"; },
            [&](const PoseLibraryEdit&) { touch.kind = "saved poses"; },
            [&](const StageEdit& e) {
                touch.kind = "pose stages";
                if (e.before.keepsClips && e.after.keepsClips)
                    AddChangedClips(touch, e.before.clips, e.after.clips);
            },
            [&](const PhysicsEdit& e) {
                touch.kind = "physics";
                if (e.before.keepsClips && e.after.keepsClips)
                    for (usize i = 0; i < e.before.clips.size() && i < e.after.clips.size(); ++i)
                        if (!wem::SameReflected(e.before.clips[i].second, e.after.clips[i].second))
                            AddUnique(touch.clips, e.after.clips[i].first);
            },
            [&](const SceneImageEdit&) {
                touch.kind = "scene";
                touch.whole = true;
            },
            [&](const ScenePlaceEdit&) { touch.kind = "group placed"; },
            [&](const PortraitCameraEdit&) { touch.kind = "portrait camera"; },
            [&](const ProfileMaskEdit& e) {
                touch.kind = "profile masks";
                for (const ProfileMaskEdit::NodeMask& n : e.nodes)
                    AddUnique(touch.nodes, n.node);
                for (const ProfileMaskEdit::SectionMask& s : e.sections)
                    AddUnique(touch.meshes, s.mesh);
            },
            [&](const EffectValueEdit& e) {
                touch.kind = "effect";
                if (!e.props.empty())
                    AddUnique(touch.nodes, e.props.node);
                AddKeys(touch, e.keys);
                for (const ChannelInit& init : e.inits)
                    AddUnique(touch.channels, init.channel);
                AddChannelNodes(touch, document, model);
            },
            [&](const NodeGroupEdit& e) {
                touch.kind = "node groups";
                for (usize n = 0; n < e.before.members.size() && n < e.after.members.size(); ++n)
                    if (e.before.members[n] != e.after.members[n])
                        AddUnique(touch.nodes, static_cast<u32>(n));
            },
            [&](const ReferenceEdit&) { touch.kind = "reference planes"; },
        },
        step.kind);
    std::sort(touch.clips.begin(), touch.clips.end());
    std::sort(touch.nodes.begin(), touch.nodes.end());
    std::sort(touch.meshes.begin(), touch.meshes.end());
    return touch;
}

} // namespace whiteout::flakes::edit

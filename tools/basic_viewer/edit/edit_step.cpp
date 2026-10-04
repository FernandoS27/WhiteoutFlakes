#include "edit/edit_step.h"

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
    return std::visit([](const auto& step) { return step.empty(); }, edit);
}

void UndoEdit(wem::Document& document, const EditStep& edit, u32 model) {
    std::visit([&](const auto& step) { Undo(document, step, model); }, edit);
}

void RedoEdit(wem::Document& document, const EditStep& edit, u32 model) {
    std::visit([&](const auto& step) { Redo(document, step, model); }, edit);
}

void UndoEdit(wem::NodeTree& tree, const EditStep& edit) {
    std::visit(
        [&](const auto& step) {
            if constexpr (requires { Undo(tree, step); })
                Undo(tree, step);
        },
        edit);
}

void RedoEdit(wem::NodeTree& tree, const EditStep& edit) {
    std::visit(
        [&](const auto& step) {
            if constexpr (requires { Redo(tree, step); })
                Redo(tree, step);
        },
        edit);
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
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const MeshRemoveEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          [](const ProfileEdit&) { return false; },
                          [](const RigEdit&) { return false; },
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
                          [](const PhysicsEdit&) { return false; },
                          // Make Portrait Camera trades two cameras' numbers.
                          [](const SceneImageEdit& scene) { return scene.renumbersNodes; },
                          [](const ScenePlaceEdit&) { return false; },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                      },
                      edit);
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
                          [](const PhysicsEdit&) { return false; },
                          // A merge appends slots and textures, and its undo pops them.
                          [](const SceneImageEdit& scene) { return scene.addsMaterials; },
                          [](const ScenePlaceEdit&) { return false; },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                      },
                      edit);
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
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const MeshRemoveEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          [](const ProfileEdit&) { return false; },
                          [](const RigEdit&) { return false; },
                          [](const LodExportEdit&) { return false; },
                          [](const MeshGeometryEdit&) { return false; },
                          [](const RebindEdit&) { return false; },
                          [](const UvSetEdit&) { return false; },
                          [](const UvEdit&) { return false; },
                          // A transfer appends animations, or replaces one where it stood.
                          [](const AnimTransferEdit&) { return true; },
                          [](const TrackSetEdit&) { return false; },
                          [](const StageEdit&) { return false; },
                          [](const PhysicsEdit&) { return false; },
                          // A merge's loops, a frame loop a rescale or a placement made.
                          [](const SceneImageEdit& scene) { return scene.addsClips; },
                          [](const ScenePlaceEdit& place) { return !place.appended.empty(); },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                      },
                      edit);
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
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return true; },
                          [](const MeshRemoveEdit&) { return true; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                          [](const ProfileEdit&) { return false; },
                          [](const RigEdit&) { return false; },
                          [](const LodExportEdit&) { return false; },
                          [](const MeshGeometryEdit&) { return false; },
                          [](const RebindEdit&) { return false; },
                          [](const UvSetEdit&) { return false; },
                          [](const UvEdit&) { return false; },
                          [](const AnimTransferEdit&) { return false; },
                          [](const TrackSetEdit&) { return false; },
                          [](const StageEdit&) { return false; },
                          [](const PhysicsEdit&) { return false; },
                          // A merge appends meshes; its undo takes them away.
                          [](const SceneImageEdit& scene) { return scene.addsMeshes; },
                          [](const ScenePlaceEdit&) { return false; },
                          [](const PortraitCameraEdit&) { return false; },
                          [](const ProfileMaskEdit&) { return false; },
                          [](const EffectValueEdit&) { return false; },
                      },
                      edit);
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
                          [](const PhysicsEdit&) { return std::vector<u32>{}; },
                          // The rebuild carries them: every vertex they reach moved.
                          [](const SceneImageEdit&) { return std::vector<u32>{}; },
                          [](const ScenePlaceEdit&) { return std::vector<u32>{}; },
                          [](const PortraitCameraEdit&) { return std::vector<u32>{}; },
                          [](const ProfileMaskEdit&) { return std::vector<u32>{}; },
                          [](const EffectValueEdit&) { return std::vector<u32>{}; },
                      },
                      edit);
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
                      },
                      edit);
}

} // namespace whiteout::flakes::edit

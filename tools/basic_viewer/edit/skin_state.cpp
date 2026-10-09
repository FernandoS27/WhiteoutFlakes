#include "edit/skin_state.h"

#include <utility>

namespace whiteout::flakes::edit {

namespace {
const IndexSelection kNoVertices;
} // namespace

bool SkinSelection::Empty() const {
    for (const IndexSelection& mesh : meshes)
        if (!mesh.Empty())
            return false;
    return true;
}

usize SkinSelection::VertexCount() const {
    usize count = 0;
    for (const IndexSelection& mesh : meshes)
        count += mesh.Count();
    return count;
}

u32 SkinSelection::MeshCount() const {
    u32 count = 0;
    for (const IndexSelection& mesh : meshes)
        count += mesh.Empty() ? 0u : 1u;
    return count;
}

void SkinSelection::Clear() {
    for (IndexSelection& mesh : meshes)
        mesh.Clear();
    primaryMesh = wem::kInvalidIndex;
    primaryVertex = wem::kInvalidIndex;
}

void SkinSelection::Resize(u32 count) {
    meshes.resize(count);
    if (primaryMesh != wem::kInvalidIndex && primaryMesh >= count) {
        primaryMesh = wem::kInvalidIndex;
        primaryVertex = wem::kInvalidIndex;
    }
}

const IndexSelection& SkinSelection::Of(u32 mesh) const {
    return mesh < meshes.size() ? meshes[mesh] : kNoVertices;
}

IndexSelection& SkinSelection::Of(u32 mesh) {
    if (mesh >= meshes.size())
        meshes.resize(mesh + 1);
    return meshes[mesh];
}

bool SkinSelection::Contains(u32 mesh, u32 vertex) const {
    return Of(mesh).Contains(vertex);
}

void SkinSelection::RemapMeshes(const std::vector<u32>& remap, u32 count) {
    std::vector<IndexSelection> moved(count);
    for (u32 mesh = 0; mesh < meshes.size() && mesh < remap.size(); ++mesh) {
        const u32 to = remap[mesh];
        // A merge appends the absorbed mesh's vertices to the survivor's, so
        // its selection would name the wrong ones; only a mesh that kept its
        // vertices keeps its selection.
        if (to != wem::kInvalidIndex && to < count && to == mesh)
            moved[to] = meshes[mesh];
    }
    meshes = std::move(moved);
    const u32 primary = primaryMesh < remap.size() ? remap[primaryMesh] : wem::kInvalidIndex;
    if (primary == wem::kInvalidIndex || primary != primaryMesh) {
        primaryMesh = wem::kInvalidIndex;
        primaryVertex = wem::kInvalidIndex;
    }
}

} // namespace whiteout::flakes::edit

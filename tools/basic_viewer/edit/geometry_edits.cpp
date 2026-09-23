#include "edit/geometry_edits.h"

namespace whiteout::flakes::edit {

namespace {

void Write(wem::Document& document, const MeshGeometryEdit& edit, u32 model, bool forward) {
    if (model >= document.models.size())
        return;
    std::vector<wem::Mesh>& meshes = document.models[model].meshes;
    // Backwards, the added meshes go first and in reverse: each is the last
    // one, so removing them in that order never moves another index (§3.16).
    if (!forward) {
        for (auto change = edit.changes.rbegin(); change != edit.changes.rend(); ++change) {
            if (!change->before && change->after && change->mesh + 1 == meshes.size())
                meshes.pop_back();
        }
    }
    for (const MeshGeometryEdit::Change& change : edit.changes) {
        const std::shared_ptr<const wem::Mesh>& mesh = forward ? change.after : change.before;
        if (!mesh)
            continue;
        if (change.mesh < meshes.size()) {
            meshes[change.mesh] = *mesh;
        } else if (forward && !change.before && change.mesh == meshes.size()) {
            meshes.push_back(*mesh); // the mesh this entry added, put back
        }
    }
}

} // namespace

void Undo(wem::Document& document, const MeshGeometryEdit& edit, u32 model) {
    Write(document, edit, model, false);
}

void Redo(wem::Document& document, const MeshGeometryEdit& edit, u32 model) {
    Write(document, edit, model, true);
}

std::vector<u32> MeshesOf(const MeshGeometryEdit& edit) {
    std::vector<u32> meshes;
    meshes.reserve(edit.changes.size());
    for (const MeshGeometryEdit::Change& change : edit.changes)
        meshes.push_back(change.mesh);
    return meshes;
}

} // namespace whiteout::flakes::edit

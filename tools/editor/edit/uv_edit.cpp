#include "edit/uv_edit.h"

namespace whiteout::flakes::edit {

namespace {

/// The snapshots put back, `before` for an undo and `after` for a redo. The
/// selection is the session's to restore, with the counters (`FollowGeometry`).
void step(wem::Document& document, const UvEdit& edit, u32 model, bool undo) {
    if (model >= document.models.size())
        return;
    wem::Model& target = document.models[model];
    for (const MeshGeometryEdit::Change& change : edit.changes) {
        const std::shared_ptr<const wem::Mesh>& value = undo ? change.before : change.after;
        if (change.mesh < target.meshes.size() && value)
            target.meshes[change.mesh] = *value;
    }
}

} // namespace

void Undo(wem::Document& document, const UvEdit& edit, u32 model) {
    step(document, edit, model, true);
}

void Redo(wem::Document& document, const UvEdit& edit, u32 model) {
    step(document, edit, model, false);
}

std::vector<u32> MeshesOf(const UvEdit& edit) {
    std::vector<u32> out;
    out.reserve(edit.changes.size());
    for (const MeshGeometryEdit::Change& change : edit.changes)
        out.push_back(change.mesh);
    return out;
}

} // namespace whiteout::flakes::edit

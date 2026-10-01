#pragma once

// ============================================================================
// The UV workspace's selection and its journal entry (EDIT_MODE_UV_DESIGN.md
// §11.1). Device-free, and it includes neither the session nor the commands,
// so the journal's variant and the session can both include it -- the shape
// `element_selection.h` and `geometry_edits.h` have for the element levels.
// ============================================================================

#include "edit/geometry_edits.h"
#include "edit/index_selection.h"
#include "whiteout/flakes/types.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// The level the UV window picks and moves at (§10.2). The same four the
/// element levels have, in UV space: a wedge is a UV vertex, an island is what
/// Linked reaches.
enum class UvLevel : u8 { Vertex, Edge, Face, Island };

/// One mesh's UV selection, in its prepared view's numbering. Corners rather
/// than vertices, because a UV vertex is a wedge: the corners of one vertex
/// that agree, which a seam splits into two.
struct UvSelection {
    IndexSelection corners; ///< Halfedge ids: every corner of each selected wedge.
    IndexSelection edges;   ///< Halfedge ids: one per UV edge, its island's side.
    IndexSelection faces;   ///< Faces; at the Island level, whole islands.

    /// What @p level selects in. The Island level selects faces, whole.
    IndexSelection& At(UvLevel level) {
        return level == UvLevel::Vertex ? corners : level == UvLevel::Edge ? edges : faces;
    }
    const IndexSelection& At(UvLevel level) const {
        return const_cast<UvSelection*>(this)->At(level);
    }
    void Clear() {
        corners.Clear();
        edges.Clear();
        faces.Clear();
    }
};

/// Every mesh's, and the primary. Journalled as a UV edit's before and
/// after, and otherwise as the node selection is; the session moves its
/// selection serial for every other change.
struct UvSelections {
    std::vector<UvSelection> meshes;
    u32 primaryMesh = ::whiteout::models::wem::kInvalidIndex;
    u32 primaryElement = ::whiteout::models::wem::kInvalidIndex;

    UvSelection& Of(u32 mesh) {
        if (mesh >= meshes.size())
            meshes.resize(static_cast<usize>(mesh) + 1);
        return meshes[mesh];
    }
    const UvSelection* Find(u32 mesh) const {
        return mesh < meshes.size() ? &meshes[mesh] : nullptr;
    }
    bool EmptyAt(UvLevel level) const {
        for (const UvSelection& s : meshes)
            if (!s.At(level).Empty())
                return false;
        return true;
    }
    /// The selection is in one kind at a time, the level's
    /// (EDIT_MODE_UV_AUDIT.md S4): a Replace at any level clears every kind,
    /// so nothing left at another level comes back when the level changes.
    /// The level stays in the signature to match `ElementSelections`.
    void ClearAt(UvLevel) {
        for (UvSelection& s : meshes)
            s.Clear();
        primaryElement = ::whiteout::models::wem::kInvalidIndex;
    }
    /// A set switch keeps the faces and drops the corners and edges (§9.1):
    /// a face is a face in every set, a wedge is one set's.
    void KeepFacesOnly() {
        for (UvSelection& s : meshes) {
            s.corners.Clear();
            s.edges.Clear();
        }
        primaryElement = ::whiteout::models::wem::kInvalidIndex;
    }
};

/// One UV command, as one entry: the meshes as snapshots, as a geometry step's
/// are (§11.1), so a drag costs one mesh copy and every command is exact.
struct UvEdit {
    std::vector<MeshGeometryEdit::Change> changes; ///< Ascending by mesh.
    u32 set = 0;
    UvSelections selectionBefore;
    UvSelections selectionAfter;

    bool empty() const {
        return changes.empty();
    }
};

void Undo(wem::Document& document, const UvEdit& edit, u32 model);
void Redo(wem::Document& document, const UvEdit& edit, u32 model);

/// The meshes @p edit reshapes, ascending.
std::vector<u32> MeshesOf(const UvEdit& edit);

} // namespace whiteout::flakes::edit

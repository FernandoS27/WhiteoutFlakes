#pragma once

// ============================================================================
// The polygons hidden inside a mesh (H, Isolate) at the element levels, kept
// through everything that numbers its faces again: an edit, its preview, Undo
// and Redo, a merge and a deleted mesh brought back.
//
// The set is the document's, so a level, a workspace or a tab left and come
// back to has it still. It is in the numbering of the mesh's prepared view, and
// follows it by where the faces are: a tool keeps no map from the old faces to
// the new ones, and most of a mesh is the same faces in the same places after
// it. View state, so no step of the journal's.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;
struct PreparedMesh;

/// In `EditSession::State`.
struct HiddenFaces {
    /// One state of a mesh, and per face slot of it whether that is hidden. No
    /// list is none of them.
    struct Source {
        std::shared_ptr<const wem::Mesh> of;
        std::vector<u8> faces;
    };
    struct Row {
        /// Per face slot of the mesh's view as it stands; empty with none hidden.
        std::vector<u8> faces;
        /// What `faces` is read from while a preview is open, so a cancelled one
        /// leaves nothing behind: the mesh as last settled. Several after a
        /// merge, until the first read. Empty: nothing was ever hidden here.
        std::vector<Source> from;
        /// `from` is of other meshes too, and says nothing of a face it lacks.
        bool placesOnly = false;
        /// `from` is of the state `faces` is of.
        bool settled = false;
        // The view `faces` was read at.
        u32 topology = ~0u;
        u32 positions = ~0u;
        const wem::Mesh* copy = nullptr;
        /// What the merges that made this mesh made it of, for their undo.
        std::vector<Source> parts;
        /// The states before, which an undo or a redo brings back as they were.
        std::vector<std::pair<std::weak_ptr<const wem::Mesh>, std::vector<u8>>> before;
    };
    std::vector<Row> meshes; ///< Per document mesh; may be shorter than the list.
    std::vector<Source> gone; ///< Of deleted meshes, for the undo.
    u32 serial = 0;           ///< Moves when any row's `faces` does.

    std::span<const u8> Of(u32 mesh) const {
        return mesh < meshes.size() ? std::span<const u8>(meshes[mesh].faces) : std::span<const u8>();
    }
    bool Any() const;
};

/// Hides @p faces, per face slot of @p view, in @p mesh, in place of what was
/// hidden there.
void SetHiddenFaces(EditSession& session, u32 mesh, const PreparedMesh& view, std::vector<u8> faces);
/// Shows every face again; false when none was hidden.
bool ShowHiddenFaces(EditSession& session);
/// The rows brought to the views as they stand: once a frame, after the views.
/// A mesh whose view is behind its document waits.
void FollowHiddenFaces(EditSession& session);
/// The mesh list renumbered: old mesh to new in @p through, @p count of them
/// now. @p changed is what a merge made, or the mesh its undo gave back;
/// @p restored, that the new ones are deleted meshes brought back.
void FollowHiddenMeshes(HiddenFaces& hidden, std::span<const u32> through, u32 count, u32 changed, bool restored);

/// Per face slot of @p to, whether it is hidden, given what was in the states
/// it comes from. A face in the place of one of theirs is as that one was. Of
/// the rest, one that keeps a side of theirs is what those are, and one that
/// keeps none is hidden only where it lies on hidden faces: what a tool makes
/// is there to be seen. With @p placesOnly the rest are shown. Empty for none.
std::vector<u8> CarryHiddenFaces(std::span<const HiddenFaces::Source> from, const wem::Mesh& to,
                                 bool placesOnly = false);

} // namespace whiteout::flakes::edit

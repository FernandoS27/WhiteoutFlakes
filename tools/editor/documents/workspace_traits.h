#pragma once

// ============================================================================
// What never changes about a workspace while it is up
// (MAINTAINABILITY_REDESIGN.md §4.2): a row each, beside the enum. What reads
// state -- a pose chosen, a tool up -- is the workspace's host's to answer
// (edit/host/workspace_host.h).
// ============================================================================

#include "documents/workspace.h"

#include <array>

namespace whiteout::flakes {

/// Which numbering of a mesh the actor on screen has to be readable in
/// (edit/drawn_file.h). A first edit swaps the file's mesh for the copy it was
/// prepared as and its undo swaps them back, and the picture is both's.
enum class DrawnAs : u8 {
    Document, ///< The document's, whichever it holds.
    Either,   ///< That, or the copy's: the levels edit the copy.
    Exactly,  ///< Drawn from the document's own mesh: its vertices are written one by one.
};

struct WorkspaceTraits {
    Workspace workspace;
    /// Pins the actor at its bind unless its host says otherwise, holds its
    /// cloth, and entering pauses and rewinds the clock.
    bool restsModel;
    /// The actor plays the pose stages baked into its tracks: everywhere but
    /// where the editor poses the model itself or rests it.
    bool bakesStages;
    /// Looks at the model, so a preview level stays up; every other workspace
    /// edits the document, and so draws it (EDIT_MODE_MESH_DESIGN.md §8.3).
    bool keepsLodPreview;
    /// Leaving is one of EDIT_MODE_DESIGN.md §10's rebuild moments.
    bool leavingRebuilds;
    /// The view shows something else than the model, whose rebuilds wait for
    /// the way out (EDIT_MODE_EFFECTS_PLAN.md C1).
    bool holdsRebuilds;
    /// The pose feed shows a body edit, so a rebuild the actor is behind by
    /// bodies alone for waits for the way out while its rigid stage does.
    bool bodiesWait;
    DrawnAs drawn;
};

/// In the enum's order.
inline constexpr std::array<WorkspaceTraits, kWorkspaceCount> kWorkspaceTraits{{
    //                     rests  bakes  lod    leave  holds  bodies drawn
    {Workspace::Preview,    false, true,  true,  false, false, false, DrawnAs::Document},
    {Workspace::Nodes,      true,  false, false, true,  false, false, DrawnAs::Document},
    // Materials animate, and an edit is judged in motion
    // (EDIT_MODE_MATERIALS_DESIGN.md §2.2); Profiles judges a set the same way.
    {Workspace::Materials,  false, true,  false, true,  false, false, DrawnAs::Document},
    {Workspace::Animations, false, false, false, true,  false, false, DrawnAs::Document},
    // At rest a pivot rig is drawn at its stored positions, which is what the
    // pick is cast against (EDIT_MODE_MESH_DESIGN.md §2.2); UV and Normals pick
    // on the same cast.
    {Workspace::Mesh,       true,  false, true,  true,  false, false, DrawnAs::Either},
    // Skin opens at Rest, where every skin matrix of a pivot rig is the
    // identity and the posed cast is the stored positions; the pose strip moves
    // it from there (EDIT_MODE_SKIN_DESIGN.md §2.2, §11.1).
    {Workspace::Skin,       true,  false, false, true,  false, false, DrawnAs::Exactly},
    {Workspace::Profiles,   false, true,  false, true,  false, false, DrawnAs::Document},
    {Workspace::Uv,         true,  false, false, true,  false, false, DrawnAs::Either},
    // The Workshop plays: its preview is a donor animation in motion.
    {Workspace::Workshop,   false, true,  false, true,  false, false, DrawnAs::Document},
    // Physics fits and previews from rest (WEM_PHYSICS_DESIGN.md §9).
    {Workspace::Physics,    true,  false, false, true,  false, true,  DrawnAs::Document},
    {Workspace::Effects,    false, true,  false, true,  true,  false, DrawnAs::Document},
    {Workspace::Normals,    true,  false, false, true,  false, false, DrawnAs::Either},
}};

static_assert(
    [] {
        for (u32 i = 0; i < kWorkspaceCount; ++i)
            if (static_cast<u32>(kWorkspaceTraits[i].workspace) != i)
                return false;
        return true;
    }(),
    "kWorkspaceTraits: a row a workspace, in the enum's order");

constexpr const WorkspaceTraits& TraitsOf(Workspace workspace) {
    return kWorkspaceTraits[static_cast<u32>(workspace)];
}

} // namespace whiteout::flakes

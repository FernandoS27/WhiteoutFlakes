#pragma once

// ============================================================================
// Rigging with the pending repose shown (EDIT_MODE_RIGGING_DESIGN.md §1): a
// joint moved where the pose stands it, the posed mesh and children kept.
//
// Apart from repose_edits.h so the Nodes overlay, which holds one, does not
// reach the re-bind and the extents with it; defined in repose_edits.cpp,
// beside the deltas it writes.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/node_edits.h"
#include "edit/skin_setup_edit.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/**
 * @brief A Rigging move with the pending repose shown
 *        (EDIT_MODE_RIGGING_DESIGN.md §1): each joint moved where the pose
 *        stands it, every posed vertex and every posed child left where it is.
 *
 * On a pivot rig a node skins `x → (x − p)·R + p + t` under its parent. Its
 * rest pivot moves by `Δp = step·L⁻¹`, L its skin matrix's linear part, so the
 * posed joint `p·M` moves by the step; its delta's translation by `Δp·R − Δp`,
 * so `M` itself, and the mesh and the children it carries, do not move.
 */
struct RigReposeMove {
    RigMove rest;
    std::vector<Matrix44f> inverseLinear; ///< Per moved node: L⁻¹ at the press.
    std::vector<Matrix44f> turn;          ///< Per moved node: R, its own linear part.
    std::vector<wem::PoseDelta> base;     ///< Per moved node: its delta at the press.
    std::vector<wem::TPoseSource> sources;
    /// The pose list and the moved nodes' deltas at the press, for the entry.
    SkinSetupCapture capture;
};

/// Why a Rigging move cannot run under the pending repose of @p model, as a
/// catalog key, or null: a rig whose rest the repose does not hold.
const char* RigReposeRefusal(const wem::Model& model);

/// Why Reposing, its Make Rest and Take clip frame, and the T-pose cannot run
/// on @p model, as a catalog key, or null. Each writes a pivot rig's rest and
/// keys its offsets; an `ExplicitBind` rig keeps a whole bind in every bone
/// and every key (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
const char* PivotRigRefusal(const wem::Model& model);

/// @p nodes taken at the press, posed as @p press (`PoseRepose`'s).
RigReposeMove BeginRigReposeMove(const wem::Model& model, const NodePose& press, std::span<const u32> nodes);

/// One frame of it: every moved joint by the world @p step (document space),
/// replayed from the press.
void ApplyRigReposeMove(wem::Model& model, const RigReposeMove& move, const Vector3f& step);

} // namespace whiteout::flakes::edit

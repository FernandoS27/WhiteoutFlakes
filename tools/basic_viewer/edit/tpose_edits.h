#pragma once

// ============================================================================
// The T-Pose tool's writes (EDIT_MODE_TPOSE_DESIGN.md §7; EDIT_MODE_REPOSING_
// DESIGN.md §6.1): the solve stored as the pending repose, and the solver's
// verbs on a limb.
//
// It is a `SkinSetupEdit` and not an edit of its own: the repose IS one of
// `Model::testPoses` with a delta on every node (`repose_edits.h`), which is the
// shape that edit already restores. The one thing this adds is the source
// beside each delta, so a re-solve can leave alone what a person moved (§3.1).
// ============================================================================

#include "edit/repose_edits.h"
#include "settings_ini.h"

#include <whiteout/models/wem/optimize.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// What a conversion to WEM optimizes, from the user's @p choice. @p import is
/// Edit Mode's entry, the one conversion that keeps what the T-pose solve reads
/// (`wem::TPoseNodes`, EDIT_MODE_REPOSING_PLAN.md Q8) when nodes are reduced
/// and the choice asks. None when nothing is chosen.
std::optional<wem::OptimizeOptions> OptimizeOptionsOf(const ConversionOptimize& choice, bool import);

/// @p result stored on @p model as the pending repose. Every node not marked
/// yours is rewritten from the solve — the identity and `None` where it did
/// not reach — and a node that is yours is left whole, translation included.
/// A clip frame's node is left whole too unless a rule turned it, and then
/// keeps the frame's move. Empty when the result names no limb and no turn,
/// or when it stores what is already there.
SkinSetupEdit StoreTPose(wem::Model& model, const wem::TPoseResult& result);

/// The T-Pose tool's Solve: @p model solved under @p rules onto @p twin's
/// directions (null for the canon's) from its pending repose — keeping what is
/// yours, starting from a clip frame — and stored. @p solved gets the rows.
SkinSetupEdit SolveAndStoreTPose(wem::Document& document, u32 model, const wem::TPoseRules& rules,
                                 const wem::RigDirections* twin, wem::TPoseResult& solved);

// ---- The wheel's Repose ▸ (R§4.4) -------------------------------------------------
// Each is one entry over the selection, marked yours, so a click and a drag
// are the same write.

/// Every limb a selected node belongs to takes its mirror partner's turns and
/// moves, reflected across the figure's plane (Mirror from the other side).
SkinSetupEdit MirrorTPoseLimbs(wem::Document& document, u32 model, std::span<const u32> nodes);
/// Every limb a selected node belongs to straightened along the line it
/// stands on now, its End sent to the limb's full reach; a foot keeps the
/// rotation it stood in (Straighten).
SkinSetupEdit StraightenTPoseLimbs(wem::Document& document, u32 model, std::span<const u32> nodes);
/// The Upper, Lower, Hock and End of every limb a selected node belongs to, so
/// a verb acts on the limb whichever of its joints was picked.
std::vector<u32> TPoseLimbJoints(const wem::Model& model, std::span<const u32> nodes);

/// @p model's pending repose read back as the solve would hand it over — the
/// turns, as rows, what Mirror reflects. Empty when the model has none.
wem::TPoseResult StoredTPose(const wem::Model& model);

} // namespace whiteout::flakes::edit

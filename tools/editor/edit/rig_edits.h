#pragma once

// ============================================================================
// The rig record's edits (EDIT_MODE_AUTO_IK_DESIGN.md §3.3; EDIT_MODE_AUTO_IK_PLAN.md
// A2): a correction from the node wheel, and Detect again.
//
// Whole records before and after, as `SkinSetupEdit` keeps the skin setup: a
// node's `rig` is a few bytes, and Detect again rewrites whichever records it
// rewrites. A correction marks the field yours, so Detect again keeps it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/record.h>

#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct RigEdit {
    std::vector<std::pair<u32, wem::NodeRig>> before;
    std::vector<std::pair<u32, wem::NodeRig>> after; ///< Parallel.

    bool empty() const {
        return before.empty();
    }
};

void Undo(wem::NodeTree& tree, const RigEdit& edit);
void Redo(wem::NodeTree& tree, const RigEdit& edit);
void Undo(wem::Document& document, const RigEdit& edit, u32 model);
void Redo(wem::Document& document, const RigEdit& edit, u32 model);

/// Which part of a record a correction sets. Role, side and limb share one
/// source, so setting any of them makes all three yours (the plan's P2).
enum class RigField : u8 { Role, Side, Limb, Plant, RidesWith };

/// @p field of every node in @p nodes set to @p value (the enum's value, or a
/// node index for `RidesWith`, `kInvalidNode` for "not riding"), marked yours,
/// and the entry for it. Empty when nothing changed. A node never rides itself.
RigEdit SetRig(wem::Model& model, std::span<const u32> nodes, RigField field, u32 value);

/// Each Twist bone of @p nodes takes @p share of its End's turn (K5): above 0
/// that share, below 0 none, 0 what the model's animations show.
RigEdit SetTwistShare(wem::Model& model, std::span<const u32> nodes, f32 share);

/// Detect again (§3.4): every field the user did not set is detected afresh,
/// with the clips' poses as the editor draws them. One entry over every record
/// it changed; empty when detection agrees with what is there.
RigEdit DetectAgain(wem::Document& document, u32 model);

} // namespace whiteout::flakes::edit

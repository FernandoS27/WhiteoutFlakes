#pragma once

// ============================================================================
// The one bone picker (EDIT_MODE_SKIN_UX_DESIGN.md §6.4): the recent bones,
// a filter that has the keyboard the moment the popup opens, and the bone tree
// under it. Replace's target, the weight table's Add bone, and a bone row's
// Replace it with and Mirror twin all choose a bone through this, so there is
// one way to find a bone in a rig of a hundred and not four flat lists.
//
// Drawn INSIDE a popup its caller has opened: it is the popup's body.
// ============================================================================

#include "edit/edit_session.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

class SkinOverlay;

class BonePicker {
public:
    explicit BonePicker(SkinOverlay& overlay) : overlay_(overlay) {}

    /// The body of an open popup. Returns the Bone chosen this frame, or
    /// `kInvalidNode`. @p exclude is shown but cannot be chosen — the bone a
    /// Replace is FROM, say. Enter takes the first Bone the filter left.
    u32 Build(const edit::EditSession& session, u32 exclude);

private:
    SkinOverlay& overlay_;
    char filter_[64] = {};
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The sizes the editor states in Warcraft III units -- a preview's radius, the
// smallest shape it makes, a fracture's defaults, a physics floor -- restated
// in the units the document is in (EDIT_MODE_SC2_PROFILE_PLAN.md S3.7, D10).
// WEM keeps geometry in the units it was authored in, so a StarCraft II model
// is a hundredth of a Warcraft III one's size in its own numbers.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::models::wem {
struct Document;
class NodeTree;
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit {

/// @p wc3Size in @p document's units: divided by the scene scale of the
/// profile its content was authored in, as `BuildWemSource`'s `worldScale` is.
f32 EditSize(const ::whiteout::models::wem::Document& document, f32 wc3Size);

/// The rig's height at rest: its joints' extent up +Z. What a tolerance that
/// should not depend on the model's scale is a share of.
f32 RigHeight(const ::whiteout::models::wem::NodeTree& tree);

} // namespace whiteout::flakes::edit

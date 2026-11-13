#pragma once

// ============================================================================
// `--material-preview-check <model>` — gate G14 of the Materials workspace
// (EDIT_MODE_MATERIALS_PLAN.md P5): every material the model's Warcraft III
// sets bind, rendered through the workspace's own preview pool in a hidden
// window and read back. For each one, in each set:
//
//  * the sample covers pixels the clear colour does not;
//  * Opaque and Additive give it different pictures over white;
//  * both skipped for a material authored invisible (every layer at alpha 0,
//    none keyed), which is right to draw nothing;
//  * the pool leaves the main view's debug view, display flags and background
//    as it found them — an ORM view is up while it renders — and the sample is
//    the same picture whatever the main view's debug view is.
//
// It prints the catching-up rebuild times against §9.6's budget. Exit 0 when
// every arm holds, 1 when one does not, 2 when there is nothing to check.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

class ViewerApp;

i32 RunMaterialPreviewCheck(ViewerApp& app);

} // namespace whiteout::flakes

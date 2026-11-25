#pragma once

// ============================================================================
// A forearm's twist bones' shares of the hand's turn, as the drags and holds
// key them (EDIT_MODE_ANIMATION_NEXT_PLAN.md K5, Q4): a bone's own
// `twistShare` above 0; none below 0; and at 0, the share the model's own
// clips show, measured. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// Per node of @p model, the share of its End's twist it takes: 0 for a node
/// that is no forearm twist bone, or whose clips show no steady share.
/// Samples every animation, so a caller asks once per gesture or call.
std::vector<f32> TwistSharesOf(const ::whiteout::models::wem::Document& document, u32 model);

/// The same for the session's model, kept until the next commit.
const std::vector<f32>& TwistShares(EditSession& session);

} // namespace whiteout::flakes::edit

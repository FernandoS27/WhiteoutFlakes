#pragma once

// The backdrop the Effects preview picks by itself (effect_stage.h).

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::models::wem {
struct Document;
struct Node;
} // namespace whiteout::models::wem

namespace whiteout::flakes {

namespace edit {
enum class EffectBackdrop : u8;
}

/// The backdrop Auto picks for what an effect's particles do to the pixels
/// under them (§3.7): light added wants dark, a darkening wants grey, an
/// opacity wants something to be judged against.
edit::EffectBackdrop AutoBackdrop(const ::whiteout::models::wem::Document& document, u32 model,
                                  ::whiteout::models::wem::ProfileId profile, const ::whiteout::models::wem::Node& node);

} // namespace whiteout::flakes

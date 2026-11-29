#pragma once

// ============================================================================
// The mix (WEM_ANIMATION_RUNTIME_DESIGN.md §7.4): clips played beside the
// timeline's, each at a weight and an offset, so split body and blends can be
// checked before any game plays them. Session state, not document data: the
// timeline keeps it, and a Warcraft III target sees none of it unless it is
// baked into one clip.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/timeline_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// @p play's clip in @p document now: its index while that still names it,
/// else the first of @p model's clips with its name; `kInvalidIndex` when gone.
u32 MixClipOf(const wem::Document& document, u32 model, const MixPlay& play);

/// The timeline's mix at @p ms as the `Animator` plays it: the extra plays,
/// the newest first, and the timeline's clip last, so a newer play wins a
/// priority tie; every global loop at @p globalMs.
wem::Mix TimelineMix(const wem::Document& document, u32 model, const TimelineState& timeline,
                     u32 ms, i32 globalMs);

/// *Bake mix as clip*: the timeline's mix over its clip's length, from its
/// playhead at 0, as a new clip named @p name read by the main profile's rule.
/// One undo entry; @p report receives what it cost.
ClipAddEdit BakeMixClip(wem::Document& document, u32 model, const TimelineState& timeline,
                        const std::string& name, wem::Diagnostics* report = nullptr);

} // namespace whiteout::flakes::edit

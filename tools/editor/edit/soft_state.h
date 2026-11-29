#pragma once

// ============================================================================
// The Workshop's Soft Body tool's state for one document
// (EDIT_MODE_SOFTBODY_DESIGN.md §4): what Make is asked for next, the softness
// brush, and the readouts and the view's points, each made again when the
// document moves under it.
//
// A session slot (`EditSession::State<SoftState>()`), so nothing here is in the
// session's or the Workshop's header. Which body the panel is on and what the
// view shows are `WorkshopState::Soft`'s.
// ============================================================================

#include "edit/soft_edits.h"
#include "edit/session_key.h"
#include "edit/soft_preview.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/soft_lumps.h>

#include <vector>

namespace whiteout::flakes::edit {

struct SoftState {
    /// What Make is asked for; the proposal (§6.2) fills its detail when the
    /// chosen points change, until the user sets one.
    SoftMakeOptions form;
    bool detailByHand = false;
    /// The form's profile defaults given (`SoftCopiesEveryBone`), once.
    bool formSeeded = false;

    /// *Paint softness* (§5.2): Skin's four ways, a radius in pixels. A body
    /// starts soft all over, so the brush starts by taking softness away.
    SoftBrushMode brushMode = SoftBrushMode::Subtract;
    f32 brushValue = 1.0f;
    f32 brushStrength = 0.5f;
    f32 brushPixels = 40.0f;

    /// The body the panel is on, counted: for the session, generation and
    /// body `readFor` names.
    SoftReadout readout;
    u64 readFor = ~0ull;
    /// The chosen points, counted, with what Make would make of them.
    SoftReadout chosen;
    u64 chosenFor = ~0ull;

    /// The view's points of the body shown: welded, with their softness and
    /// how many bones each rides.
    wem::SoftPoints points;
    KeyMark pointsFor;
    /// The parts found in or against the body's solid (§5.4), and where each
    /// one's points in it are, in document space.
    std::vector<wem::SoftInside> inside;
    std::vector<std::vector<Vector3f>> insideAt;
    /// The sites of the body's Drip (§8.6), as the view and the panel show them.
    std::vector<SoftSite> sites;
    KeyMark sitesFor;

    /// The bodies stepped at the strip's playhead (§10): what the view draws.
    SoftPreview preview;
    /// A setting of an effect held in the hand: the panel's slider, or the
    /// place's handles in the view.
    SoftEffectHold hold;
    /// *Follows within* over the clip shown (§6.6), for `followsFor`: measured
    /// a sample a frame, and negative until the last one is in. The mean miss
    /// over the largest move, and `followsWorst` the worst point's.
    f32 follows = -1.0f;
    u64 followsFor = ~0ull;
    u32 followsNext = 0;
    f32 followsWorst = 0.0f;
    f32 followsLargest = 0.0f;
    f32 followsMissed = 0.0f; ///< The samples' mean misses, summed.
    u32 followsAsked = 0;     ///< The samples an effect asked in.
    bool followsMoved = false; ///< Any effect asked for anything in it.

    /// *Fold small weights…* as its dialog shows it before it is taken.
    f32 foldUnder = 0.10f;
    wem::SoftFoldPlan foldPlan;
    f32 foldShift = 0.0f;
    u64 foldFor = ~0ull;
};

} // namespace whiteout::flakes::edit

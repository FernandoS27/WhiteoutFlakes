#pragma once

// ============================================================================
// The Workshop's Extents tool: the bounds the model states -- its own, each
// animation's and each geoset's -- shown in the viewport beside what measuring
// the buffer again gives (extent_edits.h). The measure runs on a copy of the
// buffer, off the UI thread, whenever the tool is up and its last one was not
// of the buffer as it stands; the buffer changes only on Recompute, as one
// undo step.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/bounds.h>

#include <memory>
#include <string>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct ModelExtents;

/// One measure, and the buffer it was made of.
struct ExtentsMeasure {
    std::shared_ptr<const ModelExtents> extents;
    /// Whether Recompute would change anything, bit for bit.
    bool differs = false;
    u64 session = 0;    ///< `EditSession::Serial`.
    u32 revision = ~0u; ///< `EditSession::Revision`.
};

/// The tool's per-document state: which boxes the viewport draws, and the
/// last measure.
struct ExtentsToolState {
    bool showModel = true;
    /// The box of the animation the viewport plays.
    bool showAnimation = true;
    bool showGeosets = false;
    /// The measured box beside a stated one it differs from.
    bool showMeasured = true;
    ExtentsMeasure measure;
    /// What the last Recompute said.
    std::string status;
};

/// Whether @p measure is of @p session at @p revision.
bool CurrentMeasure(const ExtentsMeasure& measure, u64 session, u32 revision);

/// How far @p stated is from @p measured: the furthest any of its six sides
/// sits from the measured one.
f32 ExtentGap(const wem::Extent& stated, const wem::Extent& measured);

/// @p extent's longest side, 0 for one that bounds nothing.
f32 LongestSide(const wem::Extent& extent);

/// Whether a gap is worth marking on a model @p size long: past half a
/// hundredth of it. A shipped box sits a few hundredths of a unit off ours
/// (extent_edits.h), which is the two measures' rounding and not a stale box.
bool GapMatters(f32 gap, f32 size);

} // namespace whiteout::flakes::edit

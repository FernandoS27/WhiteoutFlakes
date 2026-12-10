#pragma once

// ============================================================================
// The Workshop's Fit Curves tool (SC2_CURVE_LIFT_DESIGN.md §8.1): linear keys
// lifted to curves that play the same within a tolerance, and the way back.
// The fit runs on a copy of the edit buffer, off the UI thread, whenever the
// tool is up and its last run was not for the buffer and the options as they
// stand. The viewport shows the copy; the buffer changes only on Apply.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/curve_fit.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct AnimEdit;
struct CurveFitSettings;
struct IkRebuildReport;

/// One run's result, and what it was run for.
struct CurveFitRun {
    std::shared_ptr<const wem::Document> fitted;
    wem::CurveFitReport report;
    std::vector<u32> clips;      ///< The clips it fitted: document indices.
    f32 height = 0.0f;           ///< `ModelHeight`, what the tolerance is a share of.
    std::optional<f32> thinned;  ///< `ThinnedAt` over the scope, model units.
    u64 session = 0;             ///< `EditSession::Serial`.
    u32 revision = ~0u;          ///< `EditSession::Revision`.
    u32 serial = 0;              ///< `CurveFitState::serial`.
};

/// The tool's per-document state: its scope, whether the viewport shows the
/// fit, and the last run.
struct CurveFitState {
    bool allClips = true;
    std::vector<u32> picked; ///< Document clip indices, when not all.
    /// Only the selected nodes' channels; the rest stay as they are.
    bool selectedNodes = false;
    bool showFitted = true;
    /// Moves with every option and scope change; a run is for one.
    u32 serial = 1;
    /// The selection the scope was last read from, when it follows it.
    u32 selectionSerial = ~0u;
    bool running = false;
    CurveFitRun result;
    std::string status;
};

/// Whether @p run is for @p session at @p revision with options @p serial.
bool CurrentRun(const CurveFitRun& run, u64 session, u32 revision, u32 serial);

/// Whether @p model's clips read by Warcraft III's rule, where a channel holds
/// one controller: a lift or a bake covers every clip (§5.10).
bool LiftsEveryClip(const wem::Document& document, u32 model);

/// The clips a run covers: every one of @p model's, or the picked ones that
/// are still its; every one under `LiftsEveryClip`.
std::vector<u32> CurveFitClips(const CurveFitState& state, const wem::Document& document, u32 model);

/// The channels of @p nodes, or none at all where they have none: a scope.
std::vector<u32> NodeChannels(const wem::Document& document, u32 model, const std::vector<u32>& nodes);

/// The library's options for @p settings over @p state's scope.
wem::CurveFitOptions CurveFitOptionsOf(const CurveFitSettings& settings, const CurveFitState& state,
                                       const wem::Document& document, u32 model, const std::vector<u32>& nodes);

/// @p run's clips written into @p document, whose revision it was made at: one
/// `AnimEdit`, which undoes to every key and every controller.
AnimEdit ApplyCurveFit(wem::Document& document, u32 model, const CurveFitRun& run);

/// Fit Curves after a rebuild (SC2_CURVE_LIFT_DESIGN.md §8.3): each rebuilt
/// limb's Upper, Lower and End, and its stage's controls, lifted whole in
/// every animation at @p settings. Empty when no track pays.
AnimEdit FitRebuiltLimbs(wem::Document& document, u32 model, const IkRebuildReport& report,
                         const CurveFitSettings& settings);

/// The lift's inverse over @p clips and @p channels (empty: all): each smooth
/// track restated as lines on the frame grid and thinned at 0.1% of the
/// height (§3.5), as one `AnimEdit`. @p keys gets the keys before and after.
AnimEdit BakeToLinear(wem::Document& document, u32 model, const std::vector<u32>& clips,
                      const std::vector<u32>& channels, std::pair<u64, u64>* keys = nullptr);

/// The Workshop's Fit Curves options (§8.1): a way of working, saved as
/// `[Edit] CurveFit*`.
struct CurveFitSettings {
    f32 percent = 0.5f;        ///< ε as a share of the model's height, in percent (D8).
    bool bezier = false;       ///< Positions and scales written as Bezier.
    bool onlyWherePays = true; ///< §5.7.
    f32 worthPercent = 75.0f;  ///< Stored values over linear keys a lift may reach.
    bool refine = false;       ///< §5.6.
};

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// The Workshop's Reduce Keys tool (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1): what
// it previews and what it measured. The reduction runs on a copy of the edit
// buffer, off the UI thread, whenever the tool is up and its last run was not
// for the buffer and the options as they stand. The viewport shows the copy;
// the buffer changes only on Apply, as one undo step.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/key_reduce.h>

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct AnimEdit;
struct KeyReduceSettings;

/// One run's result, and what it was run for.
struct KeyReduceRun {
    std::shared_ptr<const wem::Document> reduced;
    wem::KeyReduceReport report;
    std::vector<u32> clips; ///< The clips it reduced: document indices.
    f32 height = 0.0f;      ///< `ModelHeight`, what the tolerance is a share of.
    u64 session = 0;        ///< `EditSession::Serial`.
    u32 revision = ~0u;     ///< `EditSession::Revision`.
    u32 serial = 0;         ///< `KeyReduceState::serial`.
};

/// The tool's per-document state: its scope, whether the viewport shows the
/// reduction, and the last run.
struct KeyReduceState {
    bool allClips = true;
    std::vector<u32> picked; ///< Document clip indices, when not all.
    /// Only the selected nodes' channels; the rest keep every key.
    bool selectedNodes = false;
    bool showReduced = true;
    /// Moves with every option and scope change; a run is for one.
    u32 serial = 1;
    /// The selection the scope was last read from, when it follows it.
    u32 selectionSerial = ~0u;
    bool running = false;
    KeyReduceRun result;
    std::string status;
};

/// Whether @p run is for @p session at @p revision with options @p serial.
bool CurrentRun(const KeyReduceRun& run, u64 session, u32 revision, u32 serial);

/// The library's options for @p settings over @p state's scope: @p clips of
/// @p model, and @p nodes' channels when the scope is the selection.
wem::KeyReduceOptions KeyReduceOptionsOf(const KeyReduceSettings& settings, const KeyReduceState& state,
                                         const wem::Document& document, u32 model,
                                         const std::vector<u32>& nodes);

/// The clips a run covers: every one of @p model's, or the picked ones that
/// are still its.
std::vector<u32> KeyReduceClips(const KeyReduceState& state, const wem::Document& document, u32 model);

/// @p run's clips written into @p document, whose revision it was made at: one
/// `AnimEdit`, which undoes to every key.
AnimEdit ApplyKeyReduction(wem::Document& document, u32 model, const KeyReduceRun& run);

/// The ink a node wears for having used @p share of its ε: green at none,
/// amber at half, red at all of it.
u32 KeyErrorRgba(f32 share);

/// The Workshop's Reduce Keys options (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1):
/// a way of working, so the next tab opens where the last one left them.
struct KeyReduceSettings {
    f32 percent = 0.1f; ///< ε as a share of the model's height, in percent.
    u32 search = 0;     ///< `wem::KeyReduceOptions::Search`.
    u32 measure = 0;    ///< `wem::KeyReduceOptions::Measure`.
    bool align = false;
    bool refit = true;
};

} // namespace whiteout::flakes::edit

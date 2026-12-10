#pragma once

// ============================================================================
// Every shot the viewer takes, listed (MAINTAINABILITY_REDESIGN.md §4.14). Each
// scenario file under harness/shots/ ends with the names its code takes, each
// with what scripts/ui-shots.ps1 runs it with; `--ui-shot-list` prints them and
// the script runs what is printed. The pixels in a row's arguments are measured
// on the script's main model (Kael'thas) at 1280 and stay tied to it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string_view>

namespace whiteout::flakes::shots {

/// One shot: the name `--ui-shot-panel` is given, and what its run needs beside
/// it. A shot that says something beside the pointer needs a pointer to say it
/// beside, so the step shots carry one.
struct ShotInstance {
    /// Its name in a digest when one panel has several instances; else the panel's.
    std::string_view id = {};
    std::string_view name;
    /// The flags it needs, as a command line takes them, split at spaces.
    /// `$WALKS` is scripts/shot-walks.
    std::string_view args = {};
    /// What it opens, several split at `|`; `$NAME` is a root the script is
    /// given (`$SAMPLES` resources/samples). Empty is `$MAIN`, the main model.
    std::string_view model = {};
    /// The WDX_* variables its scenario reads, `NAME=value` a line.
    std::string_view env = {};
    /// Why two runs of one viewer do not agree on it: digested, never compared.
    std::string_view byEye = {};
};

struct ShotHost;

/// A scenario file's shots.
struct ShotScenario {
    std::string_view name;
    std::span<const ShotInstance> instances;
    /// Puts the UI in the state a name it lists shows, for a scenario that is
    /// not a member of ViewerUI; null while ViewerUI's chain opens its names.
    bool (*open)(const ShotHost& host, std::string_view panel) = nullptr;
    /// The half that waits for the model to be on the GPU; true when it did
    /// something, so the harness settles again.
    bool (*afterSettle)(const ShotHost& host, std::string_view panel) = nullptr;
};

extern const ShotScenario kShellShots;
extern const ShotScenario kEffectsShots;
extern const ShotScenario kNodesShots;
extern const ShotScenario kMaterialsShots;
extern const ShotScenario kMeshShots;
extern const ShotScenario kSkinShots;
extern const ShotScenario kProfilesShots;
extern const ShotScenario kPhysicsShots;
extern const ShotScenario kUvShots;
extern const ShotScenario kAnimationsShots;
extern const ShotScenario kNormalsShots;
extern const ShotScenario kWorkshopShots;
extern const ShotScenario kPreviewShots;
extern const ShotScenario kFitCurvesShots;

/// Every scenario, in the order the shell tries them.
std::span<const ShotScenario* const> ShotScenarios();

/// Whether some scenario lists @p name: what `--ui-shot-panel` may be given.
bool IsListedShot(std::string_view name);

/// @p panel opened by the scenario that lists it, where that scenario opens its
/// own names; nothing where ViewerUI's chain opens them.
std::optional<bool> OpenListed(const ShotHost& host, std::string_view panel);
/// The same for the half after the settle.
std::optional<bool> AfterSettleListed(const ShotHost& host, std::string_view panel);

/// `--ui-shot-list`: every instance on stdout, a JSON object a line. Exit 0.
i32 PrintShotList();

} // namespace whiteout::flakes::shots

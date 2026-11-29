#pragma once

// The Physics workspace's side of EditService (physics_host.cpp): the preview, which
// it owns -- the pose feed reads it, and the workspace switch stops it
// (host/physics_preview.h) -- and Simulate's recorder, the bake, the Test's report
// and its line about the game.

#include "edit/anim_sample.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/host/physics_preview.h"
#include "edit/physics_game_line.h"
#include "edit/physics_simulate.h"
#include "edit/physics_test.h"
#include "edit/session_key.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/switches.h>

#include <future>
#include <optional>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

struct PhysicsHost {
    PhysicsPreview preview;
    /// Simulate's recording, and what it was last asked for at.
    edit::SimulateRecorder recorder;
    u64 simulateSession = 0;
    u32 simulateRevision = ~0u;
    u32 simulateClip = ~0u;
    std::vector<wem::BodySwitch> simulateSwitches;
    edit::BakeWorker baker;
    EditService::BakeStatus lastBake;
    /// The Test's Report (EDIT_MODE_PHYSICS_MODES_PLAN.md P12): a run on a copy
    /// of the document, and the last answer, each with the session and edit
    /// generation it measured.
    std::future<edit::TestMeasure> reportRun;
    u64 reportRunSession = 0;
    u32 reportRunGeneration = ~0u;
    std::optional<edit::TestMeasure> report;
    u64 reportSession = 0;
    u32 reportGeneration = ~0u;
    /// *In the game* (P12): a run, and the last answer, each with the session,
    /// generation and profile it read.
    struct GameLineKey {
        u64 session = 0;
        u32 generation = ~0u;
        wem::ProfileId profile = wem::ProfileId::Count;
        bool operator==(const GameLineKey&) const = default;
    };
    std::future<edit::GameLine> gameLineRun;
    GameLineKey gameLineRunKey;
    std::optional<edit::GameLine> gameLine;
    GameLineKey gameLineKey;
};

} // namespace whiteout::flakes

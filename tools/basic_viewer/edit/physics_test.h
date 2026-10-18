#pragma once

// ============================================================================
// The Physics workspace's Test (EDIT_MODE_PHYSICS_REDESIGN.md §14) as a run of
// its own: the solver, the cloths, the clock and what the first step seeded,
// stepped as the preview steps them. The preview is one run (`EditService`)
// and `physics_sim test` another, so the numbers an agent reads are the
// picture the user sees (MCP_NEXT_PLAN.md 4.1). Device-free.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "export/cloth_host.h"
#include "export/pose_stage_physics.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/stages.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// Per state of @p states, whether its cloth draws at @p seconds of @p clip, as
/// @p scope reads its *Active* (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9.4).
std::vector<u8> ClothActiveAt(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                              wem::SwitchScope scope, std::span<const ClothState> states, bool chained = false);

/// One Test run, from rest.
struct PhysicsTestRun {
    std::unique_ptr<StagePhysics> solver;
    /// The pose the run left; empty before it moved anything.
    NodePose pose;
    /// The run's own clock, its count (Random tilt's draw), whether its seed
    /// pose has been dropped and tilted, and the floor it was built on.
    f32 time = 0.0f;
    u32 runs = 0;
    bool seeded = false;
    bool floor = true;
    /// Where the model stood at the run's start, when a blast was asked for,
    /// and what the world pushed with last.
    TestBounds bounds;
    std::optional<f32> blastAt;
    std::vector<WorldForce> world;
    /// Every body's state last step: what an Inherit body reads of an
    /// ancestor listed after it (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §4.5).
    std::vector<wem::BodySwitch> switches;
    /// What the constraints read of the steps before (`wem::SimulatedStages`).
    wem::SimulatedSteps staged;
    /// The cloths, built at the run's first step, and whether each draws now.
    std::unique_ptr<ClothHost> cloth;
    bool clothBuilt = false;
    std::vector<u8> clothActive;
    /// The air the cloths were blown by last step, and the blasts since the
    /// pose feed last took them: what the actor's own cloth is handed.
    ClothWorld clothWorld;
    std::vector<ClothWorld::Blast> clothBlasts;

    /// Back to rest: the next step starts a new run.
    void Reset();
    /// One tick of @p dt, which @p test's speed scales. False, the pose left as
    /// it was, when nothing steps: no rig starts and no cloth hangs.
    bool Step(const wem::Document& document, u32 model, const PhysicsTestOptions& test, f32 dt);
};

/// What a Test run did, measured as `physics_sim test` reports it. Lengths are
/// shares of the figure's height, so a footman and a giant read alike.
struct TestMeasure {
    /// This build carries a rigid-body solver (Snowball); without one nothing
    /// but the cloths moves.
    bool solver = true;
    /// Anything stepped at all.
    bool moved = false;
    f32 seconds = 0.0f;
    /// The height the shares are of, model units.
    f32 height = 1.0f;
    /// The first time after which no body moved more than 0.2% of the height
    /// for a second; none when it never settled.
    std::optional<f32> settledAt;
    /// The widest any joint's two halves opened, and the widest at the end.
    f32 worstGap = 0.0f;
    u32 worstGapJoint = 0;
    f32 restGap = 0.0f;
    /// The furthest any joint went past its limits, radians, and which.
    f32 worstExcess = 0.0f;
    u32 worstExcessJoint = 0;
    /// Body pairs no joint joins whose first shapes meet at the end.
    std::vector<std::pair<u32, u32>> overlaps;
    /// Bodies whose node ended below the floor.
    std::vector<u32> belowFloor;
    /// No position went non-finite.
    bool finite = true;
    /// Each cloth's worst edge, stretched over its rest length (1 is none).
    f32 clothStretch = 1.0f;
};

/// @p test run for @p seconds (at most 30) at 60 Hz from rest, and measured.
/// With @p poses, the run's pose at each of @p at (seconds, ascending) is kept
/// too: what `physics_sim test` draws is the run it measured.
TestMeasure MeasureTest(const wem::Document& document, u32 model, const PhysicsTestOptions& test, f32 seconds,
                        std::span<const f32> at = {}, std::vector<NodePose>* poses = nullptr);

} // namespace whiteout::flakes::edit

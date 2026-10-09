#pragma once

// ============================================================================
// What `EditService` holds behind its header (edit_document.h): the physics
// preview, the pose feed's stages, Simulate's and Fracture's recorders and the
// bake workers. Included by the files that implement the service, and by
// nothing else -- which is the point: these are the types that used to ride
// on every includer of the service.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/physics_simulate.h"
#include "edit/physics_test.h"
#include "export/pose_stage_physics.h"
#include "settings_ini.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/physics/switches.h>

#include <memory>
#include <vector>

namespace whiteout::flakes {

/// The Physics workspace's preview: a Test run of its own (the agent's
/// `physics_sim test` is another), for the session and edit generation it
/// was started on. Simulate shows its recording through the same pose and
/// cloths.
struct EditService::PhysicsPreview : edit::PhysicsTestRun {
    bool playing = false;
    u64 session = 0;
    u32 generation = ~0u;
    /// The rest with its constraints on, as Nodes shows it; empty when
    /// nothing constrains it.
    edit::NodePose rest;
    /// The session and generation the cloths were built for, by Simulate.
    u64 clothFor = ~0ull;
    /// The geosets the cloths' faces draw, posed: what the actor's host
    /// deforms point into until the next frame.
    struct ClothGeoset {
        i32 geoset = -1;
        std::vector<Vector3f> positions;
        std::vector<Vector3f> normals;
    };
    std::vector<ClothGeoset> clothDraw;
    /// Per geoset of a cloth's faces, its vertices' WEM vertices and the
    /// corners their normals come from, as the edit actor was built.
    struct ClothMap {
        u32 mesh = 0;
        i32 geoset = -1;
        std::vector<u32> vertices;
        std::vector<wem::geom::HalfedgeId> corners;
    };
    std::vector<ClothMap> clothMaps;
    u64 clothMapsFor = ~0ull;
};

struct EditService::Impl {
    ConversionOptimize optimize;
    /// The pose feed's physics (WEM_ANIMATION_RUNTIME_DESIGN.md §5.2): one
    /// runner for the session, clip and edit generation it was made for, so
    /// every edit, undo and clip change starts it again.
    std::unique_ptr<::whiteout::models::wem::StageRunner> stages;
    u64 stagesSession = 0;
    u32 stagesGeneration = ~0u;
    u32 stagesClip = ~0u;
    /// What the host lends the stages: Snowball for a ragdoll.
    std::unique_ptr<StagePhysics> physics;
    ::whiteout::models::wem::StageHooks stageHooks;
    PhysicsPreview preview;
    /// Simulate's recording, and what it was last asked for at.
    edit::SimulateRecorder recorder;
    /// The Fracture's: a recording of its draft, never of the document; and
    /// the session it was last asked for.
    edit::SimulateRecorder fractureRecorder;
    u64 fractureRecordedSession = 0;
    /// Create's bake, run on the draft before it is committed (§11.4).
    edit::BakeWorker fractureBaker;
    u64 simulateSession = 0;
    u32 simulateRevision = ~0u;
    u32 simulateClip = ~0u;
    std::vector<wem::BodySwitch> simulateSwitches;
    edit::BakeWorker baker;
    BakeStatus lastBake;
};

} // namespace whiteout::flakes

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
#include "edit/physics_game_line.h"
#include "edit/physics_simulate.h"
#include "edit/physics_test.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_import.h"
#include "settings_ini.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/physics/switches.h>

#include <future>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes {

/// The Soft Body tool's bodies stepped where its strip's playhead is (soft
/// design §10): the session's preview made this edit's and stepped on @p skin.
/// A clip whose bake keyed a bone in place is stepped on what that bake read:
/// @p source then holds that pose, and @p skin names it. With @p swing what
/// swings is solved over the clip as well, on the preview's worker, and the
/// answer is at the playhead of the run it has (with @p wait, of the one asked
/// for); without, the step alone, which is all a handle is drawn from.
std::span<const wem::Transform> StepSoftTool(DocumentState& state, std::span<const Matrix44f>& skin,
                                             std::vector<Matrix44f>& source, bool swing, bool wait = false);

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
    /// Simulate's soft bodies at the step it shows: each lump's departure, body
    /// after body, as the soft pass over the recording left it. Empty when
    /// none moves there, and outside the recording.
    std::vector<wem::Transform> softDepartures;
};

struct EditService::Impl {
    ConversionOptimize optimize;
    /// A shipped StarCraft II or Heroes `.m3`'s own set (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).
    Sc2EntryChoices sc2Entry;
    /// A full rebuild converted off the frame (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
    /// §4.7): the session, edit generation and request it was staged at, its
    /// staged copy, and the conversion out on its worker. One at a time; a
    /// rebuild made at once in the meantime voids it.
    struct OffFrameBuild {
        u64 session = 0;
        u32 generation = 0;
        u32 request = 0;
        bool forced = false;
        bool voided = false;
        f32 stagedMs = 0.0f;
        std::shared_ptr<io::WemDocument> staged;
        std::future<io::WemSourceResult> built;
    };
    std::optional<OffFrameBuild> offFrame;
    /// Off-frame builds dropped in a row because the document moved on under
    /// them: past two, the rebuild is made at once.
    u32 offFrameDropped = 0;
    /// The test ground as last installed in the render settings, so a frame
    /// that keeps it installs nothing (S7.4).
    bool groundInstalled = false;
    f32 groundHeight = 0.0f;
    f32 groundTilt = 0.0f;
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
    /// The soft bodies' geosets as their lumps pose them: the deformer, for
    /// the session and edit `builtFor` names; each soft geoset's
    /// vertices as the edit actor was built; and this frame's positions, which
    /// the actor's host deforms point into until the next.
    struct SoftPreview {
        u64 builtFor = ~0ull;
        /// The build a rebuild was last asked for: an actor staged before the
        /// body was made cannot move its geosets.
        u64 askedFor = ~0ull;
        std::unique_ptr<wem::SoftDeformer> deformer;
        struct Map {
            u32 mesh = 0;
            i32 geoset = -1;
            std::vector<u32> vertices;
            std::vector<wem::geom::HalfedgeId> corners;
        };
        std::vector<Map> maps;
        struct Geoset {
            std::vector<Vector3f> positions;
            std::vector<Vector3f> normals;
        };
        std::vector<Geoset> draw;
        /// Per mesh of the model, its vertices and its corner normals this
        /// frame; empty where no point is soft, and when nothing was fed.
        std::vector<std::vector<Vector3f>> positions;
        std::vector<std::vector<Vector3f>> normals;
        /// Each body's lumps this frame, body after body: the body's id and
        /// where its lumps start, then each lump's anchor where its carrier
        /// has it and where the effects put it.
        /// Whether the clip `keysFor` names holds a lump's baked track.
        u64 keysFor = ~0ull;
        bool keys = false;
        /// Each clip's sequence in the actor, for the edit `sequencesFor`
        /// names: asked a frame where the actor plays by itself.
        u64 sequencesFor = ~0ull;
        std::vector<u32> clipSequence;
        std::vector<u32> lumpBody;
        std::vector<u32> lumpStart;
        std::vector<Vector3f> lumpCarried;
        std::vector<Vector3f> lumpPosed;
    } soft;
};

} // namespace whiteout::flakes

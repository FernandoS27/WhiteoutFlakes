#pragma once

// ============================================================================
// FrameTicker — per-frame scene-update orchestration.
//
// The application calls Tick(dt) once per frame BEFORE RenderFrame. Tick walks
// the scene's actors and advances their animation, attachments, particles,
// PE1 children, and ribbons. GPU upload work (staged textures/geometry) lives
// on RenderService::RenderFrame; FrameTicker is pure scene-update logic plus
// bone-palette CB writes.
//
// FrameTicker reaches the renderer's other subsystems through the public
// RenderService accessors (Scene, Replaceables, Particles, Splats, Spn,
// Loader, Pipeline) — no friend declarations.
// ============================================================================

#include "whiteout/flakes/types.h"

#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/pose_stage.h"

#include <functional>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::animation {
struct ActorEvalContext;
}

namespace whiteout::flakes::io::wow {
class AnimationDataTable;
}

namespace whiteout::flakes::renderer {

class RenderService;
class SceneManager;

namespace model {
struct Actor;
struct FrameState;
struct ModelRenderState;
}

#if WDX_ENABLE_M2
/// @brief @p actor's WoW render state this frame: its own, with the model it
///        is attached to folded in (FoldModelRenderState). @p find looks an
///        actor up by handle; the parent's must already be current.
void UpdateWowRenderState(model::Actor& actor,
                          const std::function<const model::Actor*(u32)>& find);

/// @brief What reaches a WoW model's particles, ribbons and lights of its
///        render state: alpha times fade (M2_FLAGS_RE.md §3.2).
void ApplyWowRenderStateToEffects(model::FrameState& fs, const model::ModelRenderState& state);

/// @brief 12.1's entity LOD for one `.m2` actor this frame (M2_FLAGS_RE.md
///        §3.18a): Actor::autoLod and Actor::requestedLod, from the eye in
///        world space and `camF` (profiles::wow::M2LodCameraFactor). @p find
///        looks an actor up by handle; a parent's LOD must already be current.
void UpdateWowLod(model::Actor& actor, const Vector3f& eye, f32 cameraFactor,
                  const std::function<const model::Actor*(u32)>& find);

/// @brief 12.1's unit-path ground alignment for one `.m2` actor this frame
///        (M2_FLAGS_RE.md §3.1): its smoothed ground normal and model-space
///        tilt, from the scene's ground query. Run before its world is read.
void UpdateWowGroundTilt(model::Actor& actor, const ClipRef& clip,
                         const animation::ActorEvalContext& ctx,
                         const io::wow::AnimationDataTable& animationData);
#endif

/// @brief One actor's clips and clocks @p backMs before now, and the pose
///        request over them (EDIT_MODE_SC2_EFFECTS_PLAN.md X8). Every clock moves
///        back before the windowing: the local time, each clip's elapsed time and
///        the global time. At 0 it is the request the ticker always built; the
///        ribbon forecast poses at each step of its window. What the ticker alone
///        adds -- WoW's tilt, render state, LOD, wind and ground snap, and the
///        overrides -- it adds after, and re-reads the world and LOD there.
struct ActorPose {
    /// What `request.clips` views: moving the pose keeps the view, copying it
    /// would not.
    std::vector<ClipRef> clips;
    /// The ticker's own clip, its sequence and time, which WoW's tilt reads
    /// even while the playlist blends.
    ClipRef primary;
    /// The local time `ApplyFrameState` is handed.
    i32 localTimeMs = 0;
    PoseRequest request;

    ActorPose() = default;
    ActorPose(ActorPose&&) = default;
    ActorPose& operator=(ActorPose&&) = default;
    ActorPose(const ActorPose&) = delete;
    ActorPose& operator=(const ActorPose&) = delete;
};

/// @brief @p actor posed @p backMs before now. @p ancestorClock is the clock a
///        child derives its time from (the ticker hands it down the tree).
ActorPose PoseRequestAt(const model::Actor& actor, i32 backMs, const animation::ActorEvalContext& ctx,
                        i32 ancestorClock);

class FrameTicker {
public:
    explicit FrameTicker(RenderService& rs) : rs_(rs) {}

    // Called once per frame from the application loop. Ticks the default scene
    // (the legacy single-scene path).
    void Tick(f32 dt);

    struct TickOptions {
        /// No sound from the events it fires.
        bool silent = false;
        /// Skip the bone palettes: a run of ticks writes them on its last one.
        bool palettes = true;
    };

    // Ticks a SPECIFIC scene: publishes it as the active scene, then runs the
    // per-frame update (actors, animation, particles, PE1, ribbons) against it.
    // RenderService::TickScenes calls this for every scene each frame.
    void Tick(SceneManager& scene, f32 dt);
    void Tick(SceneManager& scene, f32 dt, const TickOptions& options);

    // Externally-driven actors (Max plugin) bypass Tick and use
    // Actor::EvaluateAndApply directly.

    // Upload @p actor's bone palette from its current pose, once a tick: the
    // tick's own pass, and a viewport's catch-up for an actor its cull shows
    // that the tick's cull had left unanimated.
    void UploadPalette(model::Actor& actor);

private:
    TickOptions options_;
    // This frame's WoW vegetation pushers (EvaluateActorTree).
    std::vector<animation::VegetationPusher> pushers_;

    void UpdateAttachments();
    void EvaluateActorTree(f32 dt);
    // The light and the screen fade a StarCraft II model's events leave the
    // scene, from what each actor's evaluation kept.
    void GatherSceneEvents(SceneManager& scene);
#if WDX_ENABLE_M2
    // 12.1's `Physics_Update` after every model has run its stages: the scene's
    // world steps once, and each `.phys` rig is written back into its palette.
    void StepWowPhysics(f32 dt);
#endif
    // @p parentBones is the caller's freshly evaluated bone matrices, which a
    // Skinned child poses from. Empty at the root and for a parent that
    // evaluated nothing.
    void EvaluateActorTreeRec(model::Actor& actor, const animation::ActorEvalContext& ctx,
                              i32 ancestorClock, std::span<const Matrix44f> parentBones = {});
    void HideSubtreeRec(model::Actor& actor);
    void UpdateAnimation();
    void UpdateParticles(f32 dt);
    // Turn the particle service's child-model output (Birth / Transform /
    // Death) into actor spawns, transform writes and destroys.
    void DriveChildModels();
#if WDX_ENABLE_D3
    // Drains the child-model requests the Diablo III keyframed-attachment
    // pools raised during EvaluateActorTree. Separate for the same reason
    // DriveChildModels is: the pools tick inside the walk over the actor map
    // and cannot spawn into it.
    void DriveD3Attachments();
#endif
#if WDX_ENABLE_D4
    // The same for the actors Diablo IV effects add (D4ActorEffects).
    void DriveD4EffectActors();
#endif
    void UpdateRibbons(f32 dt);

    RenderService& rs_;
    // This tick's step for the bone-wind phase, whole milliseconds on the
    // scene's clock (12.1's `(int)(tickSec * 1000)`).
    i32 windDtMs_ = 0;
};

} // namespace whiteout::flakes::renderer

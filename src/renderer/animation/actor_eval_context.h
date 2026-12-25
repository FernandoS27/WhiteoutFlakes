#pragma once

// ============================================================================
// ActorEvalContext — bundle of renderer-wide state needed to drive a single
// Actor's per-frame evaluation. Built by RenderService::MakeActorEvalContext()
// and passed into Actor::EvaluateAndApply() / Actor::ApplyFrameState().
//
// Decouples Actor from RenderService: Actor owns its evaluation logic but
// reads camera position / scene time / external services through this struct
// instead of holding a back-pointer to the renderer.
// ============================================================================

#include "types.h" // Vector3f
#include "whiteout/flakes/types.h"

#include "whiteout/flakes/pose_stage.h"

#include <functional>
#include <span>

namespace whiteout::flakes::renderer {
class SceneManager;
class ISoundEmitter;
} // namespace whiteout::flakes::renderer
namespace whiteout::flakes::renderer::effects {
class Sc2EventPlayer;
class SpnSpawner;
class SplatService;
}
namespace whiteout::flakes::renderer::particle {
class ParticleService;
} // namespace whiteout::flakes::renderer::particle
namespace whiteout::flakes::renderer::ribbon {
class RibbonService;
}
namespace whiteout::flakes::renderer::corn_effects {
class CornEffectsService;
}

namespace whiteout::flakes::renderer::animation {

struct ActorEvalContext {
    Vector3f camPos = {0, 0, 0};
    /// @brief The eye the bone billboards turn to (`Camera::BillboardEye`),
    ///        which an orthographic view puts far behind @ref camPos.
    Vector3f billboardEye = {0, 0, 0};
    /// @brief World-to-view matrix of the scene camera. WoW's bone
    ///        billboards are screen-aligned, so a camera position alone does
    ///        not describe them; see `PoseRequest::view`.
    Matrix44f view = Matrix44f::identity();
    /// @brief The orbit camera's focus, and world-to-clip: Diablo III systems
    ///        test the frustum and stand camera-relative systems in front of
    ///        the camera at a fraction of the focus distance.
    Vector3f camTarget = {0, 0, 0};
    Matrix44f viewProj = Matrix44f::identity();
    i32 sceneAnimationTimeMs = 0;
    bool fireEvents = false;

    /// @brief Run the per-actor pose stages (terrain IK, turret) this frame.
    ///
    /// Off unless the host turns it on, which mirrors StarCraft II gating IK on
    /// a world flag rather than per model. Off means byte-identical output, so
    /// the gates that assert "nothing moved" keep meaning something.
    bool poseStagesEnabled = false;
    /// @brief Real frame delta, for the IK goal's rate limit and the turret's
    ///        slew. Real time, not animation time: a paused actor's feet still
    ///        settle onto the ground.
    i32 frameDtMs = 0;
    /// @brief Subdivide @ref frameDtMs inside the physics stages. On by
    ///        default; see `RenderSettings::PhysicsSubstepping`.
    bool substepPhysics = true;
    /// @brief Host-supplied ground height. Absent ⇒ no terrain IK runs; the
    ///        renderer has no terrain of its own to guess from.
    std::function<bool(const Vector3f& pos, f32 up, f32 down, f32& outZ)> queryGround;
    /// @brief This frame's vegetation pushers, every one (the stage's own actor
    ///        is taken out when its context is built).
    std::span<const VegetationPusher> pushers;
    SceneManager* scene = nullptr;
    particle::ParticleService* particles = nullptr;
    effects::SplatService* splats = nullptr;
    ribbon::RibbonService* ribbons = nullptr;
    corn_effects::CornEffectsService* cornEffects = nullptr;
    effects::SpnSpawner* spnSpawner = nullptr;
    effects::Sc2EventPlayer* sc2Events = nullptr;
    ISoundEmitter* sound = nullptr;
};

} // namespace whiteout::flakes::renderer::animation

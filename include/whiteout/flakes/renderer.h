#pragma once

/// @file renderer.h
/// @brief Public façade for `WhiteoutFlakesLib`.
///
/// `Renderer` is the single owning entry point: it constructs and holds
/// the scene, pipeline, ticker, loader, settings, and optional services
/// (DNC, shadow, …) internally. Consumer-facing operations go through
/// the sub-service views returned from this class, and per-actor
/// mutations through @ref ActorView.
///
/// @par Thread-safety
/// All accessors return small value-typed views that share the same
/// internal `Impl` pointer. The internal renderer is not engineered for
/// concurrent mutation; serialise calls on a single thread.

#include "actor_view.h"
#include "content_provider.h"
#include "display.h"
#include "effect_view.h"
#include "enums.h"
#include "frame_state.h"
#include "model_data.h"
#include "model_source.h"
#include "sound_emitter.h"
#include "types.h"
#include "views.h"

#include <memory>
#include <string_view>

namespace whiteout::flakes {

/// @brief Top-level WhiteoutFlakes renderer.
///
/// Construct one per process / per host. Holds every internal subsystem
/// behind a stable PIMPL pointer; copies are disallowed.
/// @bind methods
class Renderer {
public:
    Renderer();
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    /// @name Sub-service handles
    /// Each call returns a small value-typed view; the underlying impl
    /// is shared with the owning `Renderer`. Views are cheap to copy.
    /// @{
    PipelineView Pipeline();
    SceneView Scene();
    /// @brief View onto the scene's default camera (handle 0).
    CameraView Camera();
    /// @brief Add a camera to the scene's set; returns its handle. Use for
    ///        extra viewports onto the same scene (e.g. an editor's
    ///        top/front/side/perspective layout). Pair with
    ///        PipelineView::RenderViewport(target, handle).
    CameraHandle CreateCamera();
    /// @brief View onto a specific camera in the scene's set. An out-of-range
    ///        handle drives the default camera.
    CameraView CameraAt(CameraHandle);
    SettingsView Settings();
    LoaderView Loader();
    DncView Dnc();
    ShadowView Shadow();
    SplatView Splats();
    ReplaceablesView Replaceables();
    AssetsView Assets();
    /// @brief Play / pause / stop / restart the scene clock, for models and
    ///        effects together.
    PlaybackView Playback();
    /// @}

    /// @brief Per-actor view. Returns an invalid view
    ///        (`IsValid() == false`) for unknown handles.
    ActorView Actor(ActorHandle h);

    /// @brief View onto corn emitter @p emitterId of @p actor: its per-layer
    ///        counts, issues and assets, and the seed, attributes and stop a
    ///        probe drives it with. Returns an invalid view
    ///        (`IsValid() == false`) when the actor has no such emitter.
    EffectView Effect(ActorHandle actor, i32 emitterId);

    /// @brief Replace the sound emitter.
    ///
    /// The default installed at construction is `NullSoundEmitter`.
    /// Hosts that want audio install a cubeb / Win32 / CoreAudio
    /// implementation here. The previous emitter's volume is carried
    /// over to the new one.
    void SwapSoundEmitter(std::unique_ptr<ISoundEmitter>);
    /// @brief The sound emitter installed now, for a host that opens a voice
    ///        line through it (`ISoundEmitter::OpenVoice`).
    /// @bind skip
    ISoundEmitter& SoundEmitter();

    /// @brief Per-frame entry point.
    ///
    /// Drives animation, attachment-graph propagation, particle / PE1 /
    /// ribbon / corn-effects simulation, splat decay, DNC advancement.
    /// Hosts that drive their own actor evaluation (e.g. the Max plugin,
    /// which receives time scrubs from the host timeline) can skip
    /// `Tick` and call @ref ActorView::EvaluateAndApply manually.
    /// @param dt Elapsed time since the last tick, in seconds.
    void Tick(f32 dt);

private:
    std::unique_ptr<detail::RendererImpl> impl_;
};

} // namespace whiteout::flakes

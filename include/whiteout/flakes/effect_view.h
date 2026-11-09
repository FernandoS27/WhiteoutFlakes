#pragma once

/// @file effect_view.h
/// @brief Per-emitter handle onto a corn effect, returned by `Renderer::Effect()`.

#include "types.h"

#include <string>

namespace whiteout::flakes {

namespace detail {
class RendererImpl;
}

/// @brief Opaque handle identifying one actor in the scene.
using ActorHandle = u32;

/// @brief How bad a corn runtime issue is. Mirrors `cornflakes::Severity`.
/// @bind
enum class EffectIssueSeverity : u8 {
    Info = 0,
    Warning = 1,
    Error = 2,
    Fatal = 3,
};

/// @brief Which part of the corn runtime raised an issue. Mirrors
///        `cornflakes::Category`.
/// @bind
enum class EffectIssueCategory : u8 {
    Asset = 0,
    Binding = 1,
    Schema = 2,
    Vm = 3,
    Sampler = 4,
    Sim = 5,
    Events = 6,
    Render = 7,
    Scheduler = 8,
    Service = 9,
    Diagnostics = 10,
    Core = 11,
};

/// @brief What a file an effect names is.
/// @bind
enum class EffectAssetKind : u8 {
    Texture = 0,     ///< A renderer's map, or a texture sampler's image.
    Model = 1,       ///< A Mesh renderer's model, or a shape sampler's `.pkmm`.
    VectorField = 2, ///< A turbulence sampler's `.pkvf`.
};

/// @brief Whether a file an effect names was found.
/// @bind
enum class EffectAssetState : u8 {
    /// Not read yet. Files are read as the effect first needs them, so ask
    /// after it has run a few frames.
    Unknown = 0,
    Resolved = 1,
    Missing = 2, ///< Not found, or found and not readable.
};

/// @brief An axis-aligned box in world (game) units.
/// @bind value_object
struct EffectBounds {
    bool valid = false; ///< False when there was nothing to bound.
    f32 minX = 0.0f;
    f32 minY = 0.0f;
    f32 minZ = 0.0f;
    f32 maxX = 0.0f;
    f32 maxY = 0.0f;
    f32 maxZ = 0.0f;
};

/// @brief Value-typed view onto one corn emitter: what it has alive, what the
///        runtime complained about, and the controls a probe drives it with.
///
/// Constructed by `Renderer::Effect(actor, emitterId)`. Cheap to copy; under
/// the hood it is `{ RendererImpl*, ActorHandle, emitterId }`, like
/// @ref ActorView. It reads the **active** scene's corn service, so a host
/// running several scenes publishes the effect's scene first.
///
/// An effect is more than its live instance. Stopped, paused or switched off
/// by its guide, the live instance retires to a dying list and simulates what
/// it already emitted until that is gone. Counts and bounds add the live and
/// the dying instances together, so the tail shows in them.
///
/// The controls only set state; the next simulated frame acts on it.
/// @bind no_default_ctor, methods
class EffectView {
public:
    /// @brief `true` if the actor still has this emitter.
    bool IsValid() const;
    /// @brief The actor this view was constructed with.
    ActorHandle Actor() const {
        return actor_;
    }
    /// @brief The emitter this view was constructed with; `0` is the sole
    ///        emitter `LoaderView::SpawnEffect` stages.
    i32 EmitterId() const {
        return emitterId_;
    }

    /// @name Counting
    /// A layer is indexed as the effect's plan orders them. Every count reads
    /// `0` before the effect first spawns.
    /// @{
    u32 LayerCount() const;
    /// @brief The layer's name as the effect spells it. Empty for a baked
    ///        `.pkb`, which keeps no layer names: there a layer is known by its
    ///        index alone.
    std::string LayerName(u32 layer) const;
    /// @brief Particles alive in the layer, live and dying instances together.
    u32 AliveCount(u32 layer) const;
    /// @brief Particles the layer has spawned, summed over the instances that
    ///        exist now: it starts from zero when a new instance spawns, and a
    ///        dying instance's share leaves the sum when that instance is freed.
    u64 SpawnedTotal(u32 layer) const;
    /// @brief The live instance's pool capacity for the layer; `0` with no
    ///        live instance.
    u32 PoolSize(u32 layer) const;
    /// @brief Where the layer's particles are, in game units: their positions
    ///        only, live and dying instances together. Invalid for a layer
    ///        with nothing alive, and for one that neither draws nor names its
    ///        position field as PopcornFX's baker does (`…__Position`).
    EffectBounds LayerBounds(u32 layer) const;
    /// @brief The live instance's drawn particles, padded by each one's size,
    ///        in game units. What `ActorView::EffectBounds` returns.
    EffectBounds Bounds() const;
    /// @brief Seconds the live instance has emitted for; `0` with no live
    ///        instance. Use it to line samples up with the effect's start.
    f32 EffectAge() const;
    /// @brief A live instance exists and is still emitting.
    bool IsRunning() const;
    /// @brief The effect spawned, and since then every instance it had has
    ///        ended: it ran out on its own, or was stopped and lived out. Stays
    ///        `true` until a @ref Restart.
    bool IsFinished() const;
    /// @}

    /// @name Driving
    /// @{
    /// @brief The seed every instance spawns with from now on, so a restart
    ///        replays the same effect. Takes effect at the next spawn.
    void SetFixedSeed(u32 seed);
    /// @brief Go back to a fresh seed per instance.
    void ClearFixedSeed();
    /// @brief Drop the live and dying instances, and forget a stop or a natural
    ///        end, so the next frame spawns the effect anew. Unlike
    ///        `PlaybackView::ResyncEffects`, the new instance takes the current
    ///        seed.
    void Restart();
    /// @brief Stop emitting, as the game stops an effect: what already exists
    ///        lives out, and nothing spawns again until a @ref Restart.
    void Stop();
    /// @brief Hold an attribute at a value over everything the host would
    ///        send it.
    /// @param name The attribute as the effect spells it, `Game.Scale`.
    /// @return `false` if the effect declares no such attribute. An effect's
    ///         attributes are known once it has spawned, so set them then and
    ///         @ref Restart to run from the first frame with them.
    bool SetAttribute(const std::string& name, f32 x, f32 y, f32 z, f32 w);
    /// @brief Drop every attribute held by @ref SetAttribute.
    void ClearAttributes();
    /// @brief The attributes the effect declares, as @ref SetAttribute takes
    ///        them.
    u32 AttributeCount() const;
    std::string AttributeName(u32 i) const;
    /// @}

    /// @name Issues
    /// What the runtime reported while spawning and simulating the effect.
    /// An issue that recurs is kept once, with how often it came back and the
    /// effect age it first came at; the log keeps the first 256 distinct ones.
    /// @{
    u32 IssueCount() const;
    EffectIssueSeverity IssueSeverity(u32 i) const;
    EffectIssueCategory IssueCategory(u32 i) const;
    u32 IssueCode(u32 i) const;
    std::string IssueMessage(u32 i) const;
    /// @brief How many times the issue was reported; `1` for once.
    u32 IssueRepeats(u32 i) const;
    f32 IssueFirstAge(u32 i) const;
    void ClearIssues();
    /// @}

    /// @name Assets
    /// Every file the effect names: its renderers' textures and models, which
    /// are what the draw reads, then its samplers' images, meshes and vector
    /// fields. Empty until the effect has loaded.
    /// @{
    u32 AssetCount() const;
    std::string AssetPath(u32 i) const;
    EffectAssetKind AssetKind(u32 i) const;
    EffectAssetState AssetState(u32 i) const;
    /// @}

    /// @name State
    /// @{
    /// @brief A hash of every particle's state, for "did this change make the
    ///        effect behave differently". Reads the live instance, else the
    ///        newest dying one; `0` with neither.
    u64 DigestCombined() const;
    /// @brief The same for one layer.
    u64 DigestLayer(u32 layer) const;
    /// @brief One particle as a JSON object: `layer`, `slot`, `dead`,
    ///        `lifeRatio`, `selfId`, and `fields`, each named field's
    ///        components (the layer's externals: `Position`, `Color`, the
    ///        attributes…). Reads the live instance, else the newest dying one;
    ///        `{}` for a slot past that instance's pool.
    std::string InspectParticle(u32 layer, u32 slot) const;
    /// @}

private:
    EffectView(detail::RendererImpl* impl, ActorHandle actor, i32 emitterId)
        : impl_(impl), actor_(actor), emitterId_(emitterId) {}
    detail::RendererImpl* impl_;
    ActorHandle actor_;
    i32 emitterId_;
    friend class Renderer;
};

} // namespace whiteout::flakes

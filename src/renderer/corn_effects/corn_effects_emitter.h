#pragma once

#include "renderer/assets/asset_claim.h"
#include "renderer/corn_effects/corn_effects_gfx_backend.h"
#include "renderer/corn_effects/corn_guide.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <cornflakes/interface/core/spread.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::cornflakes {
struct EffectAssetModel;
class EffectRuntime;
class ExpandingArena;
class IArena;
class IMeshResourceProvider;
class ITextureResourceProvider;
class IVectorFieldProvider;
struct Mat4x3;
} // namespace whiteout::cornflakes

namespace whiteout::flakes::renderer::assets {
class AssetManager;
} // namespace whiteout::flakes::renderer::assets

namespace whiteout::flakes::renderer::corn_effects {

class CornEffectsService;

enum SimFlag : u32 {
    SimFlag_OwningAgentIsVisible = 0x00000001u,
    SimFlag_OwningAgentBecameVisible = 0x00000002u,
    SimFlag_RenderAttempted = 0x00000010u,
    SimFlag_UpdatedByAnim = 0x00000020u,
    SimFlag_Paused = 0x00000040u,
    SimFlag_SystemDead = 0x00001000u,
    SimFlag_KilledByEffect = 0x00002000u,
    // Ours, not the game's: a host's stop (EffectView::Stop), which retires
    // the live instance as the guide's switch-off does, until a restart.
    SimFlag_HostStopped = 0x00010000u,
};

inline constexpr std::size_t kDefaultRenderPoolSize = 256;

/// Every file an effect names: what its renderers draw with (the textures and
/// the models of its Mesh renderers), then what its samplers read.
struct EffectAssetPaths {
    std::vector<std::string> textures;
    std::vector<std::string> models;
    std::vector<std::string> samplerTextures;
    std::vector<std::string> samplerMeshes;
    std::vector<std::string> vectorFields;
};

class CornEffectsEmitter {
public:
    CornEffectsEmitter(assets::AssetManager& assets, std::string pkbPath,
                       std::string animVisibilityGuide, i32 replaceableId, bool cornEffectsScaling);
    ~CornEffectsEmitter();

    CornEffectsEmitter(const CornEffectsEmitter&) = delete;
    CornEffectsEmitter& operator=(const CornEffectsEmitter&) = delete;
    CornEffectsEmitter(CornEffectsEmitter&&) = delete;
    CornEffectsEmitter& operator=(CornEffectsEmitter&&) = delete;

    void SetModelToWorld(const Matrix44f& m) {
        if (!triggered_ || triggerFollows_ || !latched_)
            modelToWorld_ = m;
    }
    /// Fired by its host (CornEmitterInit::triggered): it spawns only on a
    /// trigger, and with @p follows false keeps the place it fired at.
    void SetTriggered(bool follows) {
        triggered_ = true;
        triggerFollows_ = follows;
    }
    /// A triggered emitter's event count: each new non-zero one plays the
    /// effect again from its first frame, what it already emitted living out.
    void SetTrigger(u32 count);
    /// Spawn again once everything it emitted has died out.
    void SetReplayWhenDone(bool replay) {
        replayWhenDone_ = replay;
    }
    void SetScale(f32 s) {
        hostScale_ = s;
    }
    /// The simulation's frame against the world, for an effect that is not
    /// Warcraft III's: its axes (@p simAxesToWorld, a rotation) and its units
    /// (@p worldUnitsPerSimUnit). Diablo II Resurrected's run Y-up in the game's
    /// own units, and draw through d2r_fx.slang. Before the first spawn.
    void SetSimFrame(const Matrix44f& simAxesToWorld, f32 worldUnitsPerSimUnit);
    bool HasSimFrame() const {
        return simFrame_.has_value();
    }
    /// A point the simulation holds, in world units.
    Vector3f SimToWorldPoint(const Vector3f& sim) const;
    void SetEmissionRateMultiplier(f32 v) {
        emissionRateMultiplier_ = v;
    }
    void SetLifeSpanMultiplier(f32 v) {
        lifeSpanMultiplier_ = v;
    }
    void SetSpeedMultiplier(f32 v) {
        speedMultiplier_ = v;
    }
    void SetColor(const Vector4f& rgba) {
        color_ = rgba;
    }
    void SetWeatherParams(const Vector3f& position, const Vector2f& size, f32 emissionRate);
    void SetReplaceableId(i32 id) {
        replaceableId_ = id;
    }
    void SetReplaceableColor(const Vector4f& rgba) {
        replaceableColor_ = rgba;
    }
    void SetOwningAgentVisibility(bool visible);
    void SetCurrentAnimationName(const char* name);

    // True while the guide enables this emitter because the playing sequence
    // named it (`always=off` and a matching on-token). The game never replays
    // an effect for a sequence that repeats; a host that force-loops a
    // non-looping one (Actor::ignoreNonLooping) is showing the sequence played
    // again. The host pushes the actor's sequence-cycle counter through
    // SyncSequenceCycle() every frame, and on a forced loop's new cycle the
    // effect re-arms the way the game's guide does when it switches off and
    // on: the instance retires to live out and a fresh one spawns.
    bool IsSequenceScoped() const {
        return sequenceScoped_;
    }
    void SyncSequenceCycle(i32 cycle, bool forcedLoop);

    void Update(f32 dt, bool paused);
    // The same in three parts. The first and the last are the window's thread's:
    // they start and end instances, which reads files and the graphics device.
    // Between them every step is run once, on any thread, side by side with any
    // other's: what one writes is its instance's own.
    void BeginUpdate(bool paused);
    std::size_t StepCount() const {
        return steps_.size();
    }
    // How long step @p i is likely to take when @p threads share it: the
    // particles stepped one after the other.
    std::size_t StepParticles(std::size_t i, std::size_t threads = 1) const;
    // @p spread: how a large step shares its particles out. Never from a thread
    // that is itself running one of a spread's parts.
    void RunStep(std::size_t i, f32 dt, const ::whiteout::cornflakes::Spread& spread = {});
    void EndUpdate(f32 dt);

    void MarkRenderAttempted() {
        simFlags_ |= SimFlag_RenderAttempted;
    }

    bool Alive() const;
    i32 TotalAlive() const;
    const std::string& PkbPath() const {
        return pkbPath_;
    }
    /// Whether an emitter made from these constructor arguments would be this
    /// one: the guide and the scaling flag cannot change after it is made.
    bool Matches(const std::string& pkbPath, const std::string& guide, i32 replaceableId, bool scaling) const {
        return pkbPath == pkbPath_ && guide == animVisibilityGuide_ && replaceableId == replaceableId_ &&
               scaling == cornEffectsScaling_;
    }
    /// The seed every instance spawns with from now on, in place of the
    /// process-wide counter's: a restart replays the same effect. None restores
    /// the counter.
    void SetFixedSeed(std::optional<u32> seed) {
        fixedSeed_ = seed;
    }
    ::whiteout::cornflakes::EffectRuntime* LiveRuntime() const {
        return live_.runtime.get();
    }
    // Instances stopped by the guide or a pause, living out their particles.
    std::size_t DyingCount() const {
        return dying_.size();
    }
    // The live instance's vertex pivot: its position in sim units and its
    // draw-time scale (CornEffectsGfxBackend::SetInstancePivot).
    Vector4f LivePivot() const;
    /// The box @p lo..@p hi a simulation holds, around its corners in the world.
    void SimBoxToWorld(const Vector3f& lo, const Vector3f& hi, Vector3f& outMin, Vector3f& outMax) const;
    // The live instance's backend, then every dying one's: each carries its
    // own pending batch.
    template <class F>
    void ForEachBackend(F&& f) {
        if (live_.backend)
            f(*live_.backend);
        for (auto& b : dying_)
            if (b.backend)
                f(*b.backend);
    }

    void SetBackendInit(const std::optional<CornEffectsGfxBackend::Init>& init) {
        backendInit_ = init;
    }
    void SetFrameInputs(const CornEffectsFrameInputs& f) {
        frameInputs_ = f;
    }
    // Sampler-resource hooks, consulted once at bind time. Owned by the
    // service, which outlives every emitter it holds.
    void SetResourceProviders(::whiteout::cornflakes::IMeshResourceProvider* mesh,
                              ::whiteout::cornflakes::ITextureResourceProvider* texture,
                              ::whiteout::cornflakes::IVectorFieldProvider* vectorField) {
        meshProvider_ = mesh;
        textureProvider_ = texture;
        vectorFieldProvider_ = vectorField;
    }

    // ---- What a host's probe reads and drives (EffectView) ----

    // Stop emitting as the guide's switch-off does: the next Update retires
    // the live instance to live out, and nothing spawns until Restart.
    void Stop() {
        simFlags_ |= SimFlag_HostStopped;
    }
    // Drop every instance and forget a stop or a natural end: the next Update
    // spawns anew, under the current seed (ResetRuntime keeps the old one).
    void Restart();
    bool IsRunning() const {
        return live_.runtime != nullptr && ShouldBeSpawning();
    }
    bool IsFinished() const {
        return spawned_ && !live_.runtime && dying_.empty();
    }
    f32 LiveEffectAge() const {
        return live_.runtime ? live_.effectAge : 0.0f;
    }
    // The live instance, else the newest dying one. They share one asset
    // model, so either names the layers.
    const ::whiteout::cornflakes::EffectRuntime* NewestRuntime() const;
    std::size_t LayerCount() const;
    std::string_view LayerName(std::size_t layer) const;
    // Live and dying instances together.
    u32 AliveCount(std::size_t layer) const;
    u64 SpawnedTotal(std::size_t layer) const;
    // The live instance's pool capacity; 0 without one.
    u32 LivePoolSize(std::size_t layer) const;
    // The layer's particle positions in game units, live and dying together,
    // each instance scaled about the emitter as it is drawn. False when the
    // layer has nothing alive.
    bool LayerBounds(std::size_t layer, Vector3f& outMin, Vector3f& outMax) const;

    // Held over what PushAttributes sends, so a host's value outlives the tick.
    // @p name is spelled as the effect declares it, without the `__a_` prefix;
    // false when no layer declares it.
    bool SetAttributeOverride(std::string_view name, const std::array<f32, 4>& value);
    void ClearAttributeOverrides();
    // What the host's game sends (Diablo II Resurrected's `MonsterState`):
    // held from before the first spawn, so the effect's first tick reads it.
    void SetHostAttribute(std::string_view name, const std::array<f32, 4>& value);
    // Every attribute the layers declare, without the `__a_` prefix, in order.
    std::vector<std::string> DeclaredAttributes() const;

    // A runtime issue, copied out of the bag that reported it: the spawn's and
    // every tick's bags are locals, and the message is a view into them.
    struct IssueRecord {
        ::whiteout::cornflakes::Severity severity = ::whiteout::cornflakes::Severity::Info;
        ::whiteout::cornflakes::Category category = ::whiteout::cornflakes::Category::Core;
        u32 code = 0;
        std::string message;
        u32 repeats = 0;
        f32 firstAge = 0.0f;
    };
    const std::vector<IssueRecord>& Issues() const {
        return issues_;
    }
    void ClearIssues() {
        issues_.clear();
    }

    // cornflakes' state digest of NewestRuntime(); 0 with none.
    u64 DigestCombined() const;
    u64 DigestLayer(std::size_t layer) const;
    // See EffectView::InspectParticle.
    std::string InspectParticle(std::size_t layer, std::size_t slot) const;

private:
    // One PopcornFX instance: its runtime, its draw batch, and what it was
    // spawned with. The game keeps one live and a list of dying ones per node.
    struct RuntimeBundle {
        std::unique_ptr<::whiteout::cornflakes::ExpandingArena> bindArena;
        // What it last drew, until its next step.
        std::unique_ptr<::whiteout::cornflakes::ExpandingArena> frameArena;
        std::unique_ptr<::whiteout::cornflakes::EffectRuntime> runtime;
        std::unique_ptr<CornEffectsGfxBackend> backend;
        // Seed for the instance's particle RNG, fixed at spawn. Derived from the
        // effect id (a spawn-order counter) rather than an address, so a given
        // effect simulates the same way on every run — an address-derived seed
        // moves with ASLR and made playback differ from launch to launch.
        u32 rngSeed = 0;
        f32 effectAge = 0.0f;
        // Ticked since its start, so the node's values go to it: the first tick
        // runs on the defaults the effect declares.
        bool started = false;
        // Consecutive ticks with nothing alive (in a drawing layer, once
        // dying): how an instance is seen to finish.
        u8 emptyTicks = 0;
        // Retired while drawn: the game keeps drawing it after the owner hides
        // (`pkInstance` +179, set when it joins the dying list).
        bool forceVisible = false;
    };

    // The slot's parsed model once the host has fetched it; null until then.
    const ::whiteout::cornflakes::EffectAssetModel* PollAssetModel();
    bool TrySpawn();
    void ParseAnimVisibilityGuide();
    void PushAttributes(::whiteout::cornflakes::EffectRuntime& rt);
    void ResetRuntime();
    // Stop emitting and join the dying list (`InternalUpdate`'s 0x1040 path).
    void RetireLive(bool drawn);
    // One instance's share of an update.
    struct Step {
        RuntimeBundle* bundle = nullptr;
        bool running = false;
        f32 quadScale = 1.0f;
        bool drawn = false;
        f32 age = 0.0f; ///< The effect's, as the step begins.
        ::whiteout::cornflakes::IssueBag issues;
    };
    void RecordIssues(const ::whiteout::cornflakes::IssueBag& bag, f32 effectAge);

    bool ShouldBeSpawning() const {
        return (simFlags_ & (SimFlag_Paused | SimFlag_SystemDead | SimFlag_HostStopped)) == 0;
    }
    f32 GetCornFxScale() const {
        return cornEffectsScaling_ ? hostScale_ : 1.0f;
    }
    // The node's scale applied at draw time, about the emitter
    // (`pkParticleHideTask` writes it into the vertex pivot's w). Under
    // popcornScaling the live instance gets 1 and the script reads
    // `Game.Scale` instead; a dying one always gets the node's scale.
    f32 GetQuadScale() const {
        return cornEffectsScaling_ ? 1.0f : hostScale_;
    }

    static ::whiteout::cornflakes::Mat4x3 ToCornflakesL2W(const Matrix44f& m);

    assets::AssetManager& assets_;
    assets::AssetClaim asset_;
    u32 lastAssetGen_ = 0;        // observed slot generation; bump triggers re-spawn
    std::string pkbPath_;
    std::string animVisibilityGuide_;
    bool cornEffectsScaling_ = false;
    i32 replaceableId_ = 0;
    std::optional<u32> fixedSeed_;
    const ::whiteout::cornflakes::EffectAssetModel* assetModel_ = nullptr;

    CornGuide guide_;
    bool sequenceScoped_ = false;
    // -1 = unsynced (first sync just records the count without resetting).
    i32 lastSeenCycle_ = -1;
    std::string currentAnimName_;

    Matrix44f modelToWorld_ = Matrix44f::identity();
    bool triggered_ = false;
    bool triggerFollows_ = true;
    bool latched_ = false;     // A fired one that stays put has its place.
    bool pendingFire_ = false; // Spawn on the next update.
    u32 lastTrigger_ = 0;
    bool replayWhenDone_ = false;
    bool replayDrew_ = false; // The live instance has drawn something.
    u8 replayQuiet_ = 0;      // Ticks since it last did.
    f32 hostScale_ = 1.0f;
    Vector4f color_ = {1, 1, 1, 1};
    // The game's default until an owner's colour arrives, sent only for
    // replaceableId 0 or 1 (`SendTeamColorToPopcorn`).
    Vector4f replaceableColor_ = {1, 1, 1, 1};
    f32 emissionRateMultiplier_ = 1.0f;
    f32 lifeSpanMultiplier_ = 1.0f;
    f32 speedMultiplier_ = 1.0f;
    // Zero unless a weather emitter sets them: the game sends the fields as
    // they stand on every instance.
    Vector3f weatherPosition_ = {0, 0, 0};
    Vector2f weatherSize_ = {0, 0};
    f32 weatherEmissionRate_ = 0.0f;

    f32 gameToCornEffectsScale_ = 0.01f;
    struct SimFrame {
        Matrix44f axes;    ///< sim axes to world axes, row vectors
        Matrix44f axesInv;
        f32 worldPerSim = 1.0f;
    };
    std::optional<SimFrame> simFrame_;

    u32 simFlags_ = 0;
    Vector3f position_ = {0, 0, 0};

    RuntimeBundle live_;
    std::vector<RuntimeBundle> dying_;
    std::vector<Step> steps_; ///< Laid out by BeginUpdate, over live_ and dying_.
    // An instance has spawned since construction or the last Restart.
    bool spawned_ = false;

    // A host's attributes, by their `__a_` name, sent after PushAttributes'.
    std::vector<std::pair<std::string, std::array<f32, 4>>> attributeOverrides_;
    std::vector<IssueRecord> issues_;
    // The asset model's paths, read once per model (CornEffectsService::AssetReport).
    const ::whiteout::cornflakes::EffectAssetModel* assetPathsModel_ = nullptr;
    EffectAssetPaths assetPaths_;

    ::whiteout::cornflakes::IMeshResourceProvider* meshProvider_ = nullptr;
    ::whiteout::cornflakes::ITextureResourceProvider* textureProvider_ = nullptr;
    ::whiteout::cornflakes::IVectorFieldProvider* vectorFieldProvider_ = nullptr;

    std::optional<CornEffectsGfxBackend::Init> backendInit_;
    CornEffectsFrameInputs frameInputs_;

    friend class CornEffectsService;
};

} // namespace whiteout::flakes::renderer::corn_effects

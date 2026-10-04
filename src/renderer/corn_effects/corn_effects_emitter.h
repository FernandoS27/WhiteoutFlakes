#pragma once

#include "renderer/corn_effects/corn_effects_gfx_backend.h"
#include "renderer/corn_effects/corn_guide.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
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
};

inline constexpr std::size_t kDefaultRenderPoolSize = 256;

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
        modelToWorld_ = m;
    }
    void SetScale(f32 s) {
        hostScale_ = s;
    }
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
    Vector4f LivePivot() const {
        const f32 s = gameToCornEffectsScale_;
        return {position_.x * s, position_.y * s, position_.z * s, GetQuadScale()};
    }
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
    void SetFrameArena(::whiteout::cornflakes::IArena* arena) {
        frameArena_ = arena;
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

private:
    // One PopcornFX instance: its runtime, its draw batch, and what it was
    // spawned with. The game keeps one live and a list of dying ones per node.
    struct RuntimeBundle {
        std::unique_ptr<::whiteout::cornflakes::ExpandingArena> bindArena;
        std::unique_ptr<::whiteout::cornflakes::EffectRuntime> runtime;
        std::unique_ptr<CornEffectsGfxBackend> backend;
        // Seed for the instance's particle RNG, fixed at spawn. Derived from the
        // effect id (a spawn-order counter) rather than an address, so a given
        // effect simulates the same way on every run — an address-derived seed
        // moves with ASLR and made playback differ from launch to launch.
        u32 rngSeed = 0;
        f32 effectAge = 0.0f;
        // Consecutive ticks with nothing alive (in a drawing layer, once
        // dying): how an instance is seen to finish.
        u8 emptyTicks = 0;
        // Retired while drawn: the game keeps drawing it after the owner hides
        // (`pkInstance` +179, set when it joins the dying list).
        bool forceVisible = false;
    };

    bool TrySpawn();
    void ParseAnimVisibilityGuide();
    void PushAttributes(::whiteout::cornflakes::EffectRuntime& rt);
    void ResetRuntime();
    // Stop emitting and join the dying list (`InternalUpdate`'s 0x1040 path).
    void RetireLive(bool drawn);
    void TickBundle(RuntimeBundle& bundle, bool running, f32 dt, f32 quadScale, bool drawn);

    bool ShouldBeSpawning() const {
        return (simFlags_ & (SimFlag_Paused | SimFlag_SystemDead)) == 0;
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
    std::uint32_t assetSlot_ = 0; // AssetManager::kInvalidSlot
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

    u32 simFlags_ = 0;
    Vector3f position_ = {0, 0, 0};

    RuntimeBundle live_;
    std::vector<RuntimeBundle> dying_;

    ::whiteout::cornflakes::IArena* frameArena_ = nullptr;
    ::whiteout::cornflakes::IMeshResourceProvider* meshProvider_ = nullptr;
    ::whiteout::cornflakes::ITextureResourceProvider* textureProvider_ = nullptr;
    ::whiteout::cornflakes::IVectorFieldProvider* vectorFieldProvider_ = nullptr;

    std::optional<CornEffectsGfxBackend::Init> backendInit_;
    CornEffectsFrameInputs frameInputs_;

    friend class CornEffectsService;
};

} // namespace whiteout::flakes::renderer::corn_effects

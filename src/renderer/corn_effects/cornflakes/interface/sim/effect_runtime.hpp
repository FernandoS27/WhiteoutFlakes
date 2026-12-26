#pragma once

#include <cornflakes/interface/asset/effect_asset_model.hpp>
#include <cornflakes/interface/binding/effect_binder.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/core/spread.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/render/pool_extractor.hpp>
#include <cornflakes/interface/render/render_backend.hpp>
#include <cornflakes/interface/render/render_view.hpp>
#include <cornflakes/interface/sim/layer_frame.hpp>
#include <cornflakes/interface/sim/layer_scripts.hpp>
#include <cornflakes/interface/sim/lod.hpp>
#include <cornflakes/interface/sim/particle_pool.hpp>
#include <cornflakes/interface/sim/proximity_hash.hpp>
#include <cornflakes/interface/sim/spawn_event.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::cornflakes {

class IMeshResourceProvider;
class ITextureResourceProvider;
class IVectorFieldProvider;

struct EffectFrameInputs {
    ViewParams view;
    f32 dt = 1.0F / 60.0F;
    f32 effectAge = 0.0F;
    Mat4x3 emitterL2W = Mat4x3::identity();
    u32 baseRngSeed = 0xC0FFEE00U;

    f32 renderUnitsPerSimUnit = 1.0F;

    bool effectIsRunning = true;
};

using LayerRenderInputMap = RenderInputMap;

/// A slot after a step. A dead one has nothing but its place.
struct ParticleInspection {
    bool valid = false;
    bool dead = true;

    std::size_t layerIndex = 0U;
    std::size_t slotIndex = 0U;

    ConstExternalView externals{};

    f32 simLod = 0.0F;

    u32 rngState = 0U;
    f32 lifeRatio = 0.0F;
    u64 selfId = 0U;
    u64 parentSelfId = 0U;
};

class EffectRuntime {
public:
    // @p yUp: bind for PopcornFX's coordinate frame 0 (EffectBinder::setYUp).
    EffectRuntime(const EffectAssetModel& model, EffectId effectId, IArena& bindArena,
                  IArena& frameArena, IssueBag& issues,
                  IMeshResourceProvider* meshProvider = nullptr,
                  ITextureResourceProvider* textureProvider = nullptr,
                  IVectorFieldProvider* vectorFieldProvider = nullptr, bool yUp = false);

    bool isValid() const noexcept {
        return plan_ != nullptr;
    }

    const EffectExecutionPlan* plan() const noexcept {
        return plan_;
    }

    std::size_t layerCount() const noexcept;

    std::size_t aliveCount(std::size_t layerIdx) const noexcept;

    u64 spawnedTotal(std::size_t layerIdx) const noexcept;

    u32 positionSpread(std::size_t layerIdx, f32 outMin[3], f32 outMax[3]) const noexcept;

    std::size_t poolSize(std::size_t layerIdx) const noexcept;

    ParticleInspection inspectParticle(std::size_t layerIdx, std::size_t slotIdx) const noexcept;

    std::span<const SpawnEvent> spawnQueueEvents(std::size_t layerIdx) const noexcept;

    std::size_t spatialHashCount() const noexcept;

    std::string_view spatialHashName(std::size_t idx) const noexcept;

    std::vector<ProximityEntry> spatialHashEntries(std::size_t idx) const;

    enum class LayerModel : u8 {
        ModelA, ///< One particle at a time.
        ModelB, ///< Packets of 32, where a layer's script allows it.
    };

    void setLayerModel(std::size_t layerIdx, LayerModel model);

    LayerModel layerModel(std::size_t layerIdx) const noexcept;

    /// How many slots a layer counts to begin with; it grows by itself.
    void setPoolSize(std::size_t layerIdx, std::size_t count);

    void setRenderInputMap(std::size_t layerIdx, const LayerRenderInputMap& mapping);

    void setRenderInputMap(std::size_t layerIdx, std::size_t rendererIdx,
                           const LayerRenderInputMap& mapping);

    void setAttribute(std::string_view name, const std::array<f32, 4>& value);

    // Local fix (B3): the scene `scene.intersect` casts rays into; null, the
    // default, misses every ray as before. Not owned.
    void setSceneQuery(const ISceneQuery* query) noexcept {
        sceneQuery_ = query;
    }

    // Local fix (B2): a newborn evolves for the time left in its spawn frame
    // after its birth, as the game does, rather than the whole frame, and its
    // init reads `scene.time` at that birth. On by default; off gives a
    // newborn the whole frame and the frame's end (cornflakes upstream).
    void setNewbornFrameShare(bool on) noexcept {
        newbornFrameShare_ = on;
    }

    // Local fix (B1): `self.kill` on a layer with NeedsEvolveOnDeath evolves
    // the particle once more in the same frame, so its OnDeath fires, as the
    // game does. On by default; off drops it (cornflakes upstream).
    void setEvolveOnDeath(bool on) noexcept {
        evolveOnDeath_ = on;
    }

    // Packets carry every input a renderer's material names (`RenderPacket::named`),
    // for a host that draws those materials itself. Off by default.
    void setNamedStreams(bool on) noexcept {
        namedStreams_ = on;
    }

    void setSpawnerEnabled(bool enabled) noexcept {
        spawnerEnabled_ = enabled;
    }
    bool spawnerEnabled() const noexcept {
        return spawnerEnabled_;
    }

    bool setBackend(IRenderBackend* backend, IssueBag& issues);

    /// @p spread: how a layer's particles are stepped side by side. The layers
    /// themselves stay in order, for one gives birth to particles of a later one.
    bool tick(const EffectFrameInputs& inputs, IssueBag& issues, const Spread& spread = {});

    /// About how many particles are stepped one after the other when @p threads
    /// share a tick: with one, every living particle.
    std::size_t particlesInARow(std::size_t threads) const noexcept;

    void reset() noexcept;

    std::span<const RenderPacket> lastPackets() const noexcept {
        return std::span<const RenderPacket>{lastPackets_.data(), lastPackets_.size()};
    }

private:
    struct Layer {
        explicit Layer(const LayerProgram& layerProgram)
            : program(&layerProgram), scripts(layerProgram), pool(scripts.cellCount()) {}

        const LayerProgram* program;
        LayerScripts scripts;
        ParticlePool pool;

        bool spawner = false; ///< Draws nothing itself.
        bool kicked = false;  ///< Another layer's events give birth to its particles.
        bool usesSimLod = false;
        u16 positionSlot = LayerScripts::kNoSlot;
        LayerModel model = LayerModel::ModelA;

        u32 spawnHead = 0U; ///< Where the search for a free slot starts.
        u64 spawnedTotal = 0U;
        f32 simLod = 0.0F;
        SpawnEventQueue spawnQueue;
        std::vector<LayerAttribute> attributes; ///< One for each of `attributeNames_`.

        std::vector<ProximityHash*> spatialHashes;
        std::vector<ProximityHash*> spatialHashesAlt;

        RenderInputMap inputMap;
        std::vector<RenderInputMap> rendererInputMaps; ///< Those with one of their own.
        std::vector<RenderSources> renderSources;      ///< One a renderer.
    };

    bool ensureBackendPrepared(IssueBag& issues);
    void buildPackets();

    void setupSpatialHashes(Layer& layer);
    static void resolveRenderInputs(Layer& layer);

    bool isKickTarget(LayerId id) const noexcept;

    LayerFrame frameFor(Layer& layer, const EffectFrameInputs& inputs) noexcept;
    void initializeOnFirstTick(const EffectFrameInputs& inputs, IssueBag& issues);
    void stepLayer(std::size_t layerIdx, const EffectFrameInputs& inputs, const Spread& spread,
                   IssueBag& issues);
    void drainPendingSpawns(std::size_t layerIdx, const LayerFrame& frame, u32 baseRngSeed,
                            IssueBag& issues);
    void routeEvents(Layer& layer);

    void updateCameras(const EffectFrameInputs& inputs) noexcept;
    void updateMotion(const EffectFrameInputs& inputs) noexcept;
    void refreshLayerLods() noexcept;

    std::span<const SceneCamera> cameras() const noexcept {
        return std::span<const SceneCamera>{&camera_, 1U};
    }

    IArena& bindArena_;
    IArena& frameArena_;
    const ISceneQuery* sceneQuery_ = nullptr;
    // Local fix: the emitter's last frame, for `dxformdt_*` and `effect.velocity`.
    EffectMotion motion_{};
    Mat4x3 lastL2W_ = Mat4x3::identity();
    bool hasLastL2W_ = false;
    bool yUp_ = false;
    bool newbornFrameShare_ = true;
    bool evolveOnDeath_ = true;
    bool namedStreams_ = false;

    std::optional<EffectExecutionPlan> ownedPlan_;
    const EffectExecutionPlan* plan_ = nullptr;

    std::vector<Layer> layers_;

    std::vector<std::unique_ptr<ProximityHash>> spatialHashesOwned_;
    std::vector<std::unique_ptr<ProximityHash>> spatialHashesOwnedAlt_;
    std::vector<std::string> spatialHashNames_;
    bool spatialReadIsAlt_ = false;

    u64 nextSelfId_ = 1U;

    std::vector<std::string> attributeNames_;

    IRenderBackend* backend_ = nullptr;
    bool backendPrepared_ = false;
    bool initialized_ = false;
    bool spawnerEnabled_ = true;
    bool capReported_ = false;

    f32 sceneTime_ = 0.0F;

    SceneCamera camera_{};
    LodConfig lodConfig_{};

    // The particles that evolve in the step, and those of them it ends.
    std::vector<ParticleRef> running_;
    std::vector<ParticleRef> dying_;
    std::vector<LayerScripts::GroupOutcome> outcomes_;

    std::vector<RenderPacket> lastPackets_;
};

}

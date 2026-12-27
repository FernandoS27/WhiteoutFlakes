#pragma once

#include "renderer/corn_effects/corn_effects_emitter.h"
#include "renderer/corn_effects/corn_effects_gfx_backend.h"
#include "renderer/corn_effects/corn_effects_resource_providers.h"
#include "renderer/corn_effects/d2r_fx_draw.h"
#include "renderer/particle/output/particle_output.h"
#include "renderer/types.h"
#include "whiteout/flakes/effect_view.h"
#include "whiteout/flakes/types.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace whiteout::cornflakes {
struct EffectAssetModel;
}
namespace whiteout::interfaces {
class WorkerPool;
}

namespace whiteout::flakes::renderer::corn_effects {

using ActorId = u32;

struct EmitterKey {
    ActorId model;
    i32 id;
    bool operator==(const EmitterKey& o) const {
        return model == o.model && id == o.id;
    }
    // Ordering, not hashing — same reason as particle::EmitterKey. Corn packs
    // its shared VB/IB by walking this map and then emits priorityPlane 0 for
    // every unit, so every corn draw ties in the transparent queue and
    // resolves purely on the index this walk assigned.
    bool operator<(const EmitterKey& o) const {
        if (model != o.model)
            return model < o.model;
        return id < o.id;
    }
};

// One corn emitter's consolidated draw slice, surfaced for the unified
// transparent queue. The owning model id lets the caller compute a world sort
// position (from the actor) without re-entering the service mutex.
struct CornDrawUnit {
    ActorId model;
    i32 emitterId;
    i32 priorityPlane;
    u32 slice;
    // The lowest `DrawOrder` its renderers draw with, which places it among the
    // effects at its depth.
    i32 drawOrder = 0;
    // Some of it draws into the distortion buffer (DrawCornDistortion).
    bool distorts = false;
};

class CornEffectsService {
public:
    CornEffectsService();
    ~CornEffectsService();

    CornEffectsService(const CornEffectsService&) = delete;
    CornEffectsService& operator=(const CornEffectsService&) = delete;

    void SetGameToCornEffectsScale(f32 s) {
        gameToCornEffectsScale_ = s;
    }
    f32 GameToCornEffectsScale() const {
        return gameToCornEffectsScale_;
    }

    void SetBackendInit(const std::optional<CornEffectsGfxBackend::Init>& init);

    /// @brief Point the sampler-resource providers (.pkmm meshes, .pkvf vector
    ///        fields, texture-sampler texels) at this scene's content source.
    ///        Until this is called those samplers bind with no data and sample
    ///        zero, which is what the engine does for a missing descriptor.
    ///        Applies to emitters spawned afterwards; already-bound runtimes
    ///        keep the resources they resolved at bind time.
    void SetContentProvider(io::IContentProvider* content);

    void SetFrameInputs(const CornEffectsFrameInputs& fi);

    /// @brief Where the effects of a frame run side by side; null, the default,
    ///        for one after the other. It outlives the service.
    void SetWorkers(interfaces::WorkerPool* workers) {
        workers_ = workers;
    }

    /// The ticks since the last simulate add up, and the simulate takes them:
    /// two ticks before one render advance twice, and two renders of one tick
    /// advance once.
    void AddPendingDt(f32 dt) {
        pendingDt_ += dt;
    }
    f32 TakePendingDt() {
        const f32 dt = pendingDt_;
        pendingDt_ = 0.0f;
        return dt;
    }

    // Rewind every live effect to its first frame, keeping the emitters
    // registered. Deliberately not Clear(): registrations are created when a
    // model spawns or an attachment loads, so dropping them would silence the
    // effects permanently rather than restarting them.
    void ResetRuntimes();

    void AddCornEmitter(ActorId model, i32 emitterId, std::unique_ptr<CornEffectsEmitter> emitter);
    void RemoveModel(ActorId model);
    /// @brief Take every emitter of @p model out with its runtime, for a
    ///        respawn under the same handle to adopt through AddCornEmitter.
    ///        Its mesh children are retired: they died with the actor.
    std::vector<std::pair<i32, std::unique_ptr<CornEffectsEmitter>>> DetachModel(ActorId model);
    bool RemoveEmitter(ActorId model, i32 emitterId);
    void Clear();

    CornEffectsEmitter* GetEmitter(ActorId model, i32 emitterId);
    /// Visit one model's emitters, under the service lock: the trace harness
    /// seeds and restarts them.
    void ForModelEmitters(ActorId model, const std::function<void(i32, CornEffectsEmitter&)>& fn);

    // World-space (game-unit) AABB of an emitter's live particle cloud, padded
    // by per-particle billboard size. Returns false when the emitter is missing
    // or has no live particles. Render-packet positions are corn-space, so the
    // bounds are converted by 1/gameToCornEffectsScale before returning.
    /// Every particle the effect last drew, in world units, with the id of its
    /// layer: what ComputeWorldParticleBounds bounds, point by point.
    bool CollectWorldPoints(ActorId model, i32 emitterId, std::vector<std::pair<u32, Vector3f>>& out) const;

    bool ComputeWorldParticleBounds(ActorId model, i32 emitterId, Vector3f& outMin,
                                    Vector3f& outMax) const;

    /// A D2R effect's light this frame, in world units.
    struct D2rEffectLight {
        Vector3f position;
        Vector3f radiance;
        f32 range = 0.0f;
        f32 exponent = 4.0f;
        f32 feetPerUnit = 1.0f; ///< the game's falloff counts its distance in feet
    };
    /// Every light D2R effects' Light renderers hold this frame.
    void CollectD2rLights(std::vector<D2rEffectLight>& out) const;
    /// Those lights as the D2R programs read them (D2rFxLights), @p rigKey the
    /// radiance of the viewer's key, which stands for the game's daylight key.
    void D2rLights(f32 rigKey, D2rFxLights& out) const;
    static void PackD2rLights(std::vector<D2rEffectLight>& lights, f32 rigKey, D2rFxLights& out);

    i32 EmitterCount() const;
    i32 TotalParticleCount() const;
    bool HasEmittersForModel(ActorId model) const;

    void SetOwningAgentVisibilityForModel(ActorId model, bool visible);

    /// @brief Run sim ticks for every emitter, then issue the
    ///        consolidated GPU draws — single VB/IB/CB write per
    ///        frame regardless of emitter count. Replaces the
    ///        previous per-emitter Simulate-+-draw pattern.
    void SimulateAndRender(f32 dt);

    // ---- Split form for the unified transparent queue ----
    // Tick every emitter (fills the per-emitter pending CPU batches), no GPU.
    void Simulate(f32 dt);
    // Consolidate all pending batches into the shared VB/IB + CBs and surface
    // one CornDrawUnit per emitter (sliced into the shared buffers). The caller
    // sorts these among the other transparent producers and calls DrawCornSlice.
    void PrepareInterleavedDraws(std::vector<CornDrawUnit>& out);
    // Bind the shared corn resources and draw one prepared slice. Safe to call
    // interleaved with other producers (re-binds its own VB/IB/CBs each call).
    void DrawCornSlice(u32 slice);
    // Draw the distortion renderers of a prepared slice, which DrawCornSlice
    // leaves out, into the bound buffer of format @p bufferFormat.
    void DrawCornDistortion(u32 slice, gfx::Format bufferFormat);
    // What a prepared slice draws, for the draw trace. The kind histogram
    // counts corn draws but a slice is one whole emitter, so without these a
    // trace cannot tell a full cloud from a single quad — and "corn=N" alone
    // made a 21% light deficit invisible. Zeroes for a slice out of range.
    struct SliceCounts {
        u32 vertices = 0; ///< Four per billboard: the batch's particles x 4.
        u32 indices = 0;
        u32 draws = 0; ///< Sub-draws in the batch: one per (layer, renderer).
    };
    SliceCounts CountsOfSlice(u32 slice) const;

    /// @brief Free the shared GPU resources. Called when the device
    ///        is being torn down so we don't leak handles past it.
    void ReleaseGpuResources();

    /// @brief Trial-bind a parsed @p model just long enough to walk its
    ///        layer programs and return the diffuse texture paths. Used
    ///        by the AssetManager OnApplied hook to discover the
    ///        textures a freshly-loaded .pkb references, so they can
    ///        be Acquired eagerly. The bind arena is ephemeral — the
    ///        emitter does its own real bind later.
    static std::vector<std::string> ExtractDiffuseTexturePaths(
        const ::whiteout::cornflakes::EffectAssetModel& model);

    /// Every file an effect names: its renderers' textures (diffuse, the lit
    /// maps, the AlphaRemap map) and Mesh renderer models, then its samplers'
    /// images, meshes and vector fields.
    static EffectAssetPaths ExtractAssetPaths(const ::whiteout::cornflakes::EffectAssetModel& model);

    /// What a D2R object effect's tracked mesh draws with this frame: the
    /// material its model is drawn with, the maps' textures (Invalid where
    /// none) and the first live particle's inputs. False when it draws none.
    struct TrackedMeshDraw {
        D2rFxMaterial material;
        std::array<gfx::TextureHandle, D2rFxMaterial::MapCount> maps{};
        D2rFxVertex inputs;
        Vector4f color = {1, 1, 1, 1};
        f32 worldPerSim = 1.0f;
        Vector4f displaceST = {1, 1, 0, 0}; ///< VertexDisplacement: the map's scale and offset
        f32 displaceDistance = 0.0f;        ///< and how far it pushes, sim units
    };
    bool TrackedMesh(ActorId model, i32 emitterId, TrackedMeshDraw& out) const;

    /// @brief Run @p f on one emitter under the service lock, for a host that
    ///        reads or drives it (EffectView). False when there is none.
    template <class F>
    bool WithEmitter(ActorId model, i32 emitterId, F&& f) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = emitters_.find({model, emitterId});
        if (it == emitters_.end())
            return false;
        f(*it->second);
        return true;
    }

    /// One file an emitter's effect names, and whether it was found where it
    /// is read: a renderer's file by the AssetManager the draw takes it from,
    /// a sampler's by the provider the simulation binds it through.
    struct AssetStatus {
        std::string path;
        EffectAssetKind kind = EffectAssetKind::Texture;
        EffectAssetState state = EffectAssetState::Unknown;
    };
    /// Empty when the emitter is missing or its effect has not loaded.
    std::vector<AssetStatus> AssetReport(ActorId model, i32 emitterId);

    /// Whether a live effect reads the scene's depth (`SoftParticles`, and
    /// `Distortion` in a frame that @p distorts), which a frame that keeps no
    /// copy of it then makes one for.
    bool WantsSceneDepth(bool distorts) const;

    /// A Mesh renderer's particles become child models (`pkMeshPolicy` makes
    /// one per particle): their births, moves and deaths since the last
    /// drain, which the frame ticker spawns as it does PE1's.
    void SetChildHandleAllocator(particle::ChildOutputChannel::HandleAllocator alloc);
    void DrainChildModelEvents(std::vector<particle::ChildModelEvent>& out);

private:
    bool EnsureSharedConstants();
    void SimulateInternal(f32 dt); // Phase 0+1, caller holds mutex_

    // A frame's quads, one instance's whole in one block. When they are full
    // another block joins them. One buffer grown in place would stop the frame
    // that outgrew it for the old one's end and the new one's making.
    struct QuadBlock {
        gfx::BufferHandle vb = gfx::BufferHandle::Invalid;
        gfx::BufferHandle ib = gfx::BufferHandle::Invalid;
        // Diablo II Resurrected's material inputs, vertex for vertex with vb;
        // made when one of its effects first lands here.
        gfx::BufferHandle d2rVb = gfx::BufferHandle::Invalid;
        u32 vertexCap = 0;
        u32 indexCap = 0;
        u32 vertices = 0; // this frame's
        u32 indices = 0;
        bool used = false;
        u32 idleFrames = 0;
    };
    std::vector<QuadBlock> blocks_;
    // The block with room for that many more, made where none has it;
    // blocks_.size() when it cannot be.
    u32 BlockFor(u32 vertices, u32 indices);
    // Writes what this frame's slices put into block @p index.
    bool FillBlock(u32 index);
    // Starts a frame: every block empty, and one long unused given back.
    void EmptyBlocks();
    static void DestroyBlock(gfx::IGFXDevice& device, QuadBlock& block);

    // One emitter's slice into its block after consolidation. Kept across
    // PrepareInterleavedDraws → DrawCornSlice so draws can run in sorted order.
    struct PreparedSlice {
        CornEffectsGfxBackend* backend;
        u32 block;
        u32 baseVertex;
        u32 baseIndex;
        EmitterKey key;
    };
    std::vector<PreparedSlice> preparedSlices_;

    // Shared core of SimulateAndRender / PrepareInterleavedDraws: pack every
    // pending batch into the shared buffers + CBs, filling preparedSlices_.
    // Returns false if there is nothing to draw. Caller holds mutex_.
    bool ConsolidatePending();
    void CollectD2rLightsLocked(std::vector<D2rEffectLight>& out) const;
    // Draw one prepared slice (binds the shared resources first): what it puts
    // in the scene, or, given the buffer's format, in the distortion buffer.
    // Caller holds mutex_.
    void DrawPreparedSlice(const PreparedSlice& s, gfx::Format distortionFormat = gfx::Format::Unknown);
    // After a tick: the Mesh particles each backend reported, against the
    // children they had. Caller holds mutex_.
    void UpdateMeshChildren();
    // Every child's death, for an emitter going away. Caller holds mutex_.
    void RetireMeshChildren(const EmitterKey& key);

    // (backend, layer, renderer, particle SelfID) -> its child's handle.
    using MeshChildKey = std::tuple<const CornEffectsGfxBackend*, u32, u32, u64>;
    std::map<EmitterKey, std::map<MeshChildKey, u32>> meshChildren_;
    std::vector<particle::ChildModelEvent> childEvents_;
    particle::ChildOutputChannel::HandleAllocator childAlloc_;

    mutable std::mutex mutex_;
    interfaces::WorkerPool* workers_ = nullptr;
    // Owned by the service so their buffers outlive every runtime bound
    // against them — cornflakes keeps spans into the provider's storage.
    CornEffectsMeshProvider meshProvider_{nullptr};
    CornEffectsTextureProvider textureProvider_{nullptr};
    std::map<EmitterKey, std::unique_ptr<CornEffectsEmitter>> emitters_;
    f32 gameToCornEffectsScale_ = 0.01f;
    std::optional<CornEffectsGfxBackend::Init> backendInit_;
    CornEffectsFrameInputs frameInputs_;
    f32 pendingDt_ = 0.0f;

    // Shared GPU resources used by every corn-fx emitter, as blocks_ are — one
    // set instead of N. Owned by the service, lifetime tied to the gfx
    // device passed via backendInit_.
    gfx::BufferHandle sharedVsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle sharedPsCb_ = gfx::BufferHandle::Invalid;
    // A lit or soft draw's own PS bank: its lighting and its fade scale.
    gfx::BufferHandle drawPsCb_ = gfx::BufferHandle::Invalid;
    D2rFxDraw d2rDraw_;
    D2rFxLights d2rLights_; ///< This frame's, for the lit, liquid and decal effects.
};

} // namespace whiteout::flakes::renderer::corn_effects

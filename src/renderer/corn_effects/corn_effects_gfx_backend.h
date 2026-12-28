#pragma once

#include "../gfx/gfx.h"
#include "renderer/assets/asset_claim.h"
#include "renderer/bls/bls_cb_layout.h"
#include "renderer/bls/bls_frame.h"
#include "renderer/bls/bls_mat_params.h"
#include "renderer/corn_effects/corn_effects_vertex.h"
#include "renderer/corn_effects/d2r_fx_material.h"
#include "renderer/corn_effects/depth_order.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <cornflakes/interface/render/render_backend.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::assets {
class AssetManager;
class TextureAssetManager;
class SamplerAssetManager;
} // namespace whiteout::flakes::renderer::assets

namespace whiteout::flakes::renderer::bls {
struct BlsProgram;
class BlsPsoBuilder;
} // namespace whiteout::flakes::renderer::bls

namespace whiteout::flakes::renderer::corn_effects {

// What a `Lit` renderer reads: Warcraft III's HD lighting as this frame's HD
// pass bound it (the ambient / probe term, and the clustered point lights).
// Invalid draws lit renderers unlit.
struct CornLighting {
    bool valid = false;
    bls::MainLight mainLight;
    f32 envFromMipCount = 0.0f;
    f32 envToMipCount = 0.0f;
    f32 envTransitionT = 0.0f;
    gfx::TextureHandle iblFrom = gfx::TextureHandle::Invalid;
    gfx::TextureHandle iblTo = gfx::TextureHandle::Invalid;
    gfx::TextureHandle iblLut = gfx::TextureHandle::Invalid;
    gfx::BufferHandle lights = gfx::BufferHandle::Invalid;
    gfx::BufferHandle lightIndices = gfx::BufferHandle::Invalid;
    gfx::BufferHandle clusters = gfx::BufferHandle::Invalid;
    gfx::BufferHandle clusteredCb = gfx::BufferHandle::Invalid;
};

struct CornEffectsFrameInputs {
    gfx::IGFXCommandList* cmd = nullptr;
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    Matrix44f world = Matrix44f::identity();
    Vector4f viewportRect = {1280, 720, 0, 0};
    f32 effectTime = 0.0f;
    f32 normalStrength = 1.0f; // IRenderProfile::NormalStrength
    f32 cornEffectsScale = 100.0f;
    gfx::Format rtvFormat = gfx::Format::R11G11B10_FLOAT;
    gfx::Format dsvFormat = gfx::Format::D24_UNORM_S8_UINT;
    // Extra MRT slots — populated by the host when drawing inside the
    // HD G-buffer pass (slot 1 = linearDepth, slot 2 = normal). The
    // popcorn shader doesn't emit SV_Target1/2; the gfx layer masks
    // writes on the extras since extraColorWrite stays false here.
    gfx::Format extraRtvFormats[gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments] = {};
    u32 extraRtvCount = 0;
    // The scene's linear view depth in world units, which a `SoftParticles`
    // renderer fades against; Invalid draws them unfaded.
    gfx::TextureHandle sceneDepth = gfx::TextureHandle::Invalid;
    CornLighting lighting;
};

// Slot acquirer hook — corn_fx invokes it once per layer during
// prepare() to get a stable AssetManager slot for that layer's
// diffuse texture. Returning none means "no slot, render white fallback".
// @p linear names data the game loads without an sRGB view
// (`pkMaterialCacheEntry::LoadTexture`'s last flag), whatever the file is called.
using TextureSlotAcquirer = std::function<assets::AssetClaim(std::string_view path, bool linear)>;

class CornEffectsGfxBackend final : public ::whiteout::cornflakes::IRenderBackend {
public:
    struct Init {
        gfx::IGFXDevice* device = nullptr;
        const bls::BlsProgram* program = nullptr;
        bls::BlsPsoBuilder* psoBuilder = nullptr;
        assets::TextureAssetManager* textures = nullptr;
        assets::SamplerAssetManager* samplers = nullptr;
        assets::AssetManager* assets = nullptr;
        TextureSlotAcquirer slotAcquire;
    };

    explicit CornEffectsGfxBackend(const Init& init);
    ~CornEffectsGfxBackend() override;

    CornEffectsGfxBackend(const CornEffectsGfxBackend&) = delete;
    CornEffectsGfxBackend& operator=(const CornEffectsGfxBackend&) = delete;

    void SetFrameInputs(const CornEffectsFrameInputs& inputs) {
        frame_ = inputs;
    }
    // What the game's `pkParticleHideTask` writes into every vertex's pivot:
    // the instance's position in sim units and its draw-time scale, which the
    // popcorn VS applies as lerp(pivot.xyz, position, pivot.w) — the whole
    // effect scaled about its emitter. (0, 0, 0, 1) leaves it as simulated.
    void SetInstancePivot(const Vector4f& pivot) {
        instancePivot_ = pivot;
    }
    const Vector4f& InstancePivot() const {
        return instancePivot_;
    }

    bool prepare(std::span<const ::whiteout::cornflakes::LayerProgram> layers,
                 ::whiteout::cornflakes::IssueBag& issues) override;

    // IRenderBackend::submit. Called by EffectRuntime::tick() — does the
    // CPU per-particle work (depth sort, quad expansion, atlas UVs) and
    // stashes the result in `pending_`. No GPU calls — the owning
    // CornEffectsService merges every emitter's pending_ into one shared
    // VB/IB per frame and issues draws in one consolidated pass.
    void submit(std::span<const ::whiteout::cornflakes::RenderPacket> packets,
                const ::whiteout::cornflakes::ViewParams& view,
                ::whiteout::cornflakes::IssueBag& issues) override;
    void shutdown(::whiteout::cornflakes::IssueBag& issues) override;

    // CPU vert/index/draw bundle produced by `submit`. Lives on the
    // backend so it survives EffectRuntime::tick re-entry; cleared by
    // the service at the start of each frame's batch.
    struct PendingBatch {
        struct Draw {
            u32 indexFirst = 0; // local — service offsets via baseIndex
            u32 indexCount = 0;
            u32 layerIdx = 0;
            u32 rendererIdx = 0; // renderer within the layer (multi-renderer layers)
            u8  blendMode = 0;
            // Classified from the renderer's asset flags in prepare(); the
            // service feeds these to MakePsoRequest instead of one constant.
            u32 vsPerm = 0;
            u32 psPerm = 0;
            i32 drawOrder = 0;
            // Draws into the distortion buffer, never into the scene.
            bool distortion = false;
        };
        // One particle of a Mesh renderer, which the game draws as a model of
        // its own (`pkMeshPolicy`): the service turns these into child actors.
        struct MeshInstance {
            u32 layerIdx = 0;
            u32 rendererIdx = 0;
            u64 selfId = 0;
            Matrix44f transform = Matrix44f::identity();
        };
        std::vector<CornEffectsVertex> verts;
        std::vector<u32> indices; // local 0..verts.size(); service offsets via baseVertex
        std::vector<Draw> draws;
        std::vector<MeshInstance> meshes;
        // A D2R batch's material inputs, index-parallel with `verts`.
        std::vector<D2rFxVertex> d2r;
        // A D2R object effect's tracked mesh: what the model the effect rides
        // draws with this frame, from the renderer's first live particle.
        struct Tracked {
            u32 layerIdx = 0;
            u32 rendererIdx = 0;
            D2rFxVertex inputs;
            Vector4f color = {1, 1, 1, 1}; ///< linear, alpha times the fade
            Vector4f displaceST = {1, 1, 0, 0}; ///< VertexDisplacement's, as D2rMesh
            f32 displaceDistance = 0.0f;
        };
        std::vector<Tracked> tracked;
        // A D2R Mesh renderer's particle: its `.model` at the particle, in sim
        // space (D2rFxDraw adds the pivot and the world).
        struct D2rMesh {
            u32 layerIdx = 0;
            u32 rendererIdx = 0;
            Matrix44f modelToSim = Matrix44f::identity();
            D2rFxVertex inputs;
            Vector4f color = {1, 1, 1, 1}; ///< linear, alpha times the fade
            // VertexDisplacement: the map's scale and offset, and the push.
            Vector4f displaceST = {1, 1, 0, 0};
            f32 displaceDistance = 0.0f;
            // An animated mesh's: seconds since its instance was made.
            f32 animTime = 0.0f;
        };
        std::vector<D2rMesh> d2rMeshes;
        // A D2R Light renderer's particle, in sim space: what the game's light
        // list holds for it (D2R.exe 0x1409AFF50).
        struct D2rLight {
            Vector3f position;
            Vector3f radiance; ///< colour times power / 4 pi
            f32 range = 0.0f;  ///< sim units
            f32 exponent = 4.0f;
        };
        std::vector<D2rLight> d2rLights;
        // A D2R Decal renderer's particle: its box (a unit cube, scaled by
        // `Decal.DecalSize`, its Y against `Decal.Direction`, at the particle)
        // in sim space, as D2R.exe 0x1409AFF50 builds it.
        struct D2rDecal {
            u32 layerIdx = 0;
            u32 rendererIdx = 0;
            Matrix44f boxToSim = Matrix44f::identity();
            Vector4f fade = {0, 0, 0, 0}; ///< edge fade, threshold value, hardness, threshold on
            Vector4f angle = {0, 0, 0, 0}; ///< the kept range of Y . n: low, high cosines, on
            Vector4f emissive = {0, 0, 0, 0}; ///< intensity (the game's units), focus exponent
        };
        std::vector<D2rDecal> d2rDecals;
        bool Empty() const {
            return draws.empty() && d2rMeshes.empty() && d2rDecals.empty();
        }
        void Clear() {
            verts.clear();
            indices.clear();
            draws.clear();
            meshes.clear();
            d2r.clear();
            tracked.clear();
            d2rMeshes.clear();
            d2rLights.clear();
            d2rDecals.clear();
        }
    };
    PendingBatch& Pending() {
        return pending_;
    }
    const PendingBatch& Pending() const {
        return pending_;
    }

    // Service hooks. Texture slot of a layer's renderer for a given draw;
    // the service binds the texture before DrawIndexed because it changes
    // per draw within a batch. A layer may carry several renderers, each
    // with its own diffuse, so the slot is keyed by (layer, renderer).
    std::uint32_t LayerDiffuseSlot(u32 layerIdx, u32 rendererIdx) const;

    // AlphaRemap LUT slot for a draw, or 0 when the renderer has no remap
    // curve. Bound at pixel SRV 1 (t1), which is where the popcorn PS
    // declares t_popcornAlphaLut.
    std::uint32_t LayerAlphaLutSlot(u32 layerIdx, u32 rendererIdx) const;

    // What a draw of (layer, renderer) needs beyond its perm: its lit maps,
    // its soft fade, and the perms to fall back to where the frame offers no
    // lighting or no depth. `vsPerm[lit]`, `psPerm[lit][soft]`.
    struct DrawExtras {
        bool lit = false;
        bool soft = false;
        f32 softnessDistance = 0.0f;
        assets::AssetClaim normalMap;
        assets::AssetClaim ormMap;
        u32 vsPerm[2] = {};
        u32 psPerm[2][2] = {};
    };
    const DrawExtras* Extras(u32 layerIdx, u32 rendererIdx) const;
    // Whether any renderer reads the scene's depth: a soft one to fade, a
    // distortion one, in a frame that @p distorts, to draw nothing behind it.
    bool WantsSceneDepth(bool distorts) const;
    // A Mesh renderer's model, archive-relative; empty for any other.
    std::string_view MeshPath(u32 layerIdx, u32 rendererIdx) const;

    // ---- Diablo II Resurrected: drawn by d2r_fx.slang, not the BLS popcorn program ----
    struct D2rFxState {
        D2rFxMaterial material;
        std::array<assets::AssetClaim, D2rFxMaterial::MapCount> maps;
    };
    /// Draw this batch as D2R's materials. The simulation runs in the game's
    /// own axes and units; @p simToWorld (a rotation times @p worldUnitsPerSimUnit)
    /// takes its points to the world. Before the runtime prepares the backend.
    void SetD2r(const Matrix44f& simToWorld, f32 worldUnitsPerSimUnit) {
        d2r_ = true;
        simToWorld_ = simToWorld;
        worldPerSim_ = worldUnitsPerSimUnit;
    }
    bool IsD2r() const {
        return d2r_;
    }
    const Matrix44f& SimToWorld() const {
        return simToWorld_;
    }
    f32 WorldUnitsPerSimUnit() const {
        return worldPerSim_;
    }
    const D2rFxState* D2rState(u32 layerIdx, u32 rendererIdx) const;

    // Map a packet's blend-mode byte to the matching BLS alpha mode.
    // Called by the service when building MatParams for each draw.
    static bls::GxMatAlpha BlendModeToGxAlpha(u8 blendMode);

private:
    // Per-renderer draw state. A layer carries one or more renderers
    // (e.g. several billboard quads with distinct textures over the same
    // particle data); each emits its own RenderPacket keyed by
    // rendererIndex. State is therefore keyed by (layer, renderer), not
    // by layer alone.
    struct RendererState {
        // The diffuse. Acquired once during
        // prepare(); resolved live at submit() time via TextureOf().
        // When the slot's payload hasn't arrived yet the resolution
        // returns the shared white placeholder — no per-frame retry
        // needed, no missing-list spam.
        // A distortion renderer's map takes its place.
        assets::AssetClaim diffuse;
        // AlphaRemap LUT, sampled at (postVcAlpha, random.x) in the PS. None
        // when this renderer has no remap curve.
        assets::AssetClaim alphaLut;
        bool isDistortion = false;
        bool renderable = false;
        bool isRibbon = false;
        u16 atlasX = 0;
        u16 atlasY = 0;
        // The renderer's UV bits, as the game's batch key sets them; a ribbon
        // reads all three.
        bool flipU = false;
        bool flipV = false;
        bool rotate = false;
        // A quad's or capsule's V flip: the game's billboarder takes one flag,
        // set when both flip bits are, and never flips U or rotates.
        bool flipQuadV = false;
        // Ribbon-only UV knobs. correctDeformation is recorded but not yet
        // honoured — applying it needs the per-vertex uvFactors the BasicUV
        // perm has nowhere to carry.
        bool customTextureU = false;
        // Transparent.SortMode: its SortKey orders its particles, not their depth.
        bool keySorted = false;
        bool correctDeformation = false;
        // How far a lit ribbon's normals bend toward its edges (`NormalBend`).
        f32 normalBend = 0.0f;
        bool isAtlas = false;
        u32 vsPerm = 0;
        u32 psPerm = 0;
        i32 drawOrder = 0;
        // The game remaps alpha only with a `Cursor` input bound
        // (`pkBillboardBatchKey::Configure`), which is also the LUT's row.
        bool cursor = false;
        DrawExtras extras;
        std::string meshPath;
    };

    // Ribbon geometry comes from cornflakes' shared buildRibbonGeometry, which
    // is the same helper the engine-verified GL reference uses. Appends to
    // pending_ after the billboard run, matching the reference's ordering
    // (ribbons are not depth-interleaved with billboards).
    void SubmitRibbons(std::span<const ::whiteout::cornflakes::RenderPacket> packets,
                       const ::whiteout::cornflakes::ViewParams& view);
    // A Mesh renderer's particles into `pending_.meshes`.
    void SubmitMeshes(std::span<const ::whiteout::cornflakes::RenderPacket> packets);
    // D2R: each tracked mesh renderer's first live particle into `pending_.tracked`.
    void SubmitTracked(std::span<const ::whiteout::cornflakes::RenderPacket> packets);

    gfx::IGFXDevice* device_ = nullptr;
    const bls::BlsProgram* program_ = nullptr;
    bls::BlsPsoBuilder* psoBuilder_ = nullptr;
    assets::TextureAssetManager* textures_ = nullptr;
    assets::SamplerAssetManager* samplers_ = nullptr;
    assets::AssetManager* assets_ = nullptr;
    TextureSlotAcquirer slotAcquire_;

    // Indexed [layerIdx][rendererIdx].
    std::vector<std::vector<RendererState>> layerStates_;
    std::vector<std::vector<D2rFxState>> d2rStates_;
    // An animated mesh particle's instance: when it was made (the effect's
    // time), by the particle's id; this submit's and the last one's.
    std::unordered_map<u64, f32> animBirth_;
    std::unordered_map<u64, f32> animBirthNext_;
    f32 effectTime_ = 0.0f;
    bool d2r_ = false;
    Matrix44f simToWorld_ = Matrix44f::identity();
    f32 worldPerSim_ = 1.0f;
    // A D2R Mesh renderer's particles into pending_.d2rMeshes.
    void SubmitD2rMeshes(const ::whiteout::cornflakes::RenderPacket& pkt);
    // D2R Light renderers' particles into pending_.d2rLights.
    void SubmitD2rLights(std::span<const ::whiteout::cornflakes::RenderPacket> packets);
    // D2R Decal renderers' particles into pending_.d2rDecals.
    void SubmitD2rDecals(std::span<const ::whiteout::cornflakes::RenderPacket> packets);
    // The D2R side of prepare(): each renderer's material and its maps' slots.
    void PrepareD2r(std::span<const ::whiteout::cornflakes::LayerProgram> layers);
    PendingBatch pending_;
    DepthOrder depthOrder_;

    CornEffectsFrameInputs frame_;
    Vector4f instancePivot_ = {0.0f, 0.0f, 0.0f, 1.0f};
};

} // namespace whiteout::flakes::renderer::corn_effects

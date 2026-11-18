#pragma once

#include "../gfx/gfx.h"
#include "renderer/bls/bls_cb_layout.h"
#include "renderer/bls/bls_frame.h"
#include "renderer/bls/bls_mat_params.h"
#include "renderer/corn_effects/corn_effects_vertex.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <cornflakes/interface/render/render_backend.hpp>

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
// diffuse texture. Returning 0 means "no slot, render white fallback".
// @p linear names data the game loads without an sRGB view
// (`pkMaterialCacheEntry::LoadTexture`'s last flag), whatever the file is called.
using TextureSlotAcquirer = std::function<std::uint32_t(std::string_view path, bool linear)>;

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
        bool Empty() const {
            return draws.empty();
        }
        void Clear() {
            verts.clear();
            indices.clear();
            draws.clear();
            meshes.clear();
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
        std::uint32_t normalSlot = 0;
        std::uint32_t ormSlot = 0;
        u32 vsPerm[2] = {};
        u32 psPerm[2][2] = {};
    };
    const DrawExtras* Extras(u32 layerIdx, u32 rendererIdx) const;
    // Whether any renderer fades against the scene's depth.
    bool WantsSceneDepth() const;
    // A Mesh renderer's model, archive-relative; empty for any other.
    std::string_view MeshPath(u32 layerIdx, u32 rendererIdx) const;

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
        // AssetManager slot for the diffuse. Acquired once during
        // prepare(); resolved live at submit() time via TextureOf().
        // When the slot's payload hasn't arrived yet the resolution
        // returns the shared white placeholder — no per-frame retry
        // needed, no missing-list spam.
        std::uint32_t diffuseSlot = 0;
        // AlphaRemap LUT, sampled at (postVcAlpha, random.x) in the PS. Zero
        // when this renderer has no remap curve.
        std::uint32_t alphaLutSlot = 0;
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
        bool correctDeformation = false;
        // How far a lit ribbon's normals bend toward its edges (`NormalBend`).
        f32 normalBend = 0.0f;
        bool isAtlas = false;
        u32 vsPerm = 0;
        u32 psPerm = 0;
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

    gfx::IGFXDevice* device_ = nullptr;
    const bls::BlsProgram* program_ = nullptr;
    bls::BlsPsoBuilder* psoBuilder_ = nullptr;
    assets::TextureAssetManager* textures_ = nullptr;
    assets::SamplerAssetManager* samplers_ = nullptr;
    assets::AssetManager* assets_ = nullptr;
    TextureSlotAcquirer slotAcquire_;

    // Indexed [layerIdx][rendererIdx].
    std::vector<std::vector<RendererState>> layerStates_;
    PendingBatch pending_;

    CornEffectsFrameInputs frame_;
    Vector4f instancePivot_ = {0.0f, 0.0f, 0.0f, 1.0f};
};

} // namespace whiteout::flakes::renderer::corn_effects

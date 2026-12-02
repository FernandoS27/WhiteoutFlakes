#include "renderer/corn_effects/corn_effects_gfx_backend.h"

#include "../gfx/gfx.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/bls/bls_draw_helpers.h"
#include "renderer/bls/bls_mat_params.h"
#include "renderer/bls/bls_permuter.h"
#include "renderer/bls/bls_program.h"
#include "renderer/bls/bls_pso_builder.h"
#include "renderer/bls/scoped_cb.h"
#include "renderer/corn_effects/corn_effects_vertex.h"

#include <cornflakes/interface/binding/external_binding.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/render/semantic_slot_reader.hpp>
// Impl-side headers: buildRibbonGeometry is the shared expansion the
// engine-verified GL reference also drives its ribbon path from, and
// classifyCornFxPerm is the same asset-flags -> perm classifier it uses.
#include <cornflakes/render/ribbon_geometry.hpp>
#include <cornflakes/render/shader_perm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>

namespace whiteout::flakes::renderer::corn_effects {

using ::whiteout::flakes::renderer::bls::BlsProgram;
using ::whiteout::flakes::renderer::bls::BlsPsoBuilder;

namespace {

constexpr u32 kVsPermBasicUVWithVC = 10;

constexpr u32 kPsPermBasicUVWithVC = (0 * 3 + 1) * 32 + 0x08;

// A lit quad's normal and tangent: the plane of its two half-axes, which the
// PS turns toward the viewer itself (`orientNormal`), and its U axis.
void QuadFrame(const Vector3f& r, const Vector3f& u, Vector3f& normal, Vector4f& tangent) {
    Vector3f n = ::whiteout::cross(r, u);
    const f32 nl2 = n.x * n.x + n.y * n.y + n.z * n.z;
    n = nl2 > 1e-20f ? Vector3f{n.x / std::sqrt(nl2), n.y / std::sqrt(nl2), n.z / std::sqrt(nl2)}
                     : Vector3f{0.0f, 0.0f, 1.0f};
    const f32 rl2 = r.x * r.x + r.y * r.y + r.z * r.z;
    const Vector3f t = rl2 > 1e-20f ? Vector3f{r.x / std::sqrt(rl2), r.y / std::sqrt(rl2), r.z / std::sqrt(rl2)}
                                    : Vector3f{1.0f, 0.0f, 0.0f};
    normal = n;
    tangent = {t.x, t.y, t.z, 1.0f};
}

} // namespace

// PopcornFX Transparent.Type -> BLS blend state. Mirrors the engine's own
// per-mode glBlendFunc (verified in the cornflakes_gl reference): NoAlphaAdd
// and BlendAdd are distinct from plain Add, and every mode leaves destination
// alpha untouched.
bls::GxMatAlpha CornEffectsGfxBackend::BlendModeToGxAlpha(u8 blendMode) {
    switch (blendMode) {
    case 0: // Add
        return bls::GxMatAlpha::Add;
    case 1: // NoAlphaAdd — colour carries its own intensity, alpha is inert.
        return bls::GxMatAlpha::AddNoAlpha;
    case 2: // Blend
        return bls::GxMatAlpha::BlendKeepDst;
    case 3: // BlendAdd — premultiplied "over": adds AND attenuates the dest.
        return bls::GxMatAlpha::PremulBlend;
    case 4:
        return bls::GxMatAlpha::Opaque;
    case 5:
        return bls::GxMatAlpha::AlphaKey;
    default:
        return bls::GxMatAlpha::BlendKeepDst;
    }
}

CornEffectsGfxBackend::CornEffectsGfxBackend(const Init& init)
    : device_(init.device), program_(init.program), psoBuilder_(init.psoBuilder),
      textures_(init.textures), samplers_(init.samplers), assets_(init.assets),
      slotAcquire_(init.slotAcquire) {}

CornEffectsGfxBackend::~CornEffectsGfxBackend() {
    // Release any AssetManager slots prepare() acquired for diffuse
    // textures. Without this each emitter teardown leaks one slot ref
    // per layer, which would keep texture handles alive past the
    // model's lifetime.
    ReleaseSlots();
    // GPU buffers used to live here; now the owning CornEffectsService
    // shares one VB/IB/CB set across every emitter — nothing to free.
}

void CornEffectsGfxBackend::ReleaseSlots() {
    if (!assets_)
        return;
    for (auto& states : layerStates_) {
        for (auto& ls : states) {
            for (const std::uint32_t slot : {ls.diffuseSlot, ls.alphaLutSlot, ls.extras.normalSlot, ls.extras.ormSlot})
                if (slot != 0)
                    assets_->Release(slot);
        }
    }
    for (auto& states : d2rStates_)
        for (auto& st : states)
            for (const std::uint32_t slot : st.slots)
                if (slot != 0)
                    assets_->Release(slot);
}

const CornEffectsGfxBackend::D2rFxState* CornEffectsGfxBackend::D2rState(u32 layerIdx, u32 rendererIdx) const {
    if (layerIdx >= d2rStates_.size() || rendererIdx >= d2rStates_[layerIdx].size())
        return nullptr;
    return &d2rStates_[layerIdx][rendererIdx];
}

void CornEffectsGfxBackend::PrepareD2r(std::span<const ::whiteout::cornflakes::LayerProgram> layers) {
    d2rStates_.assign(layers.size(), {});
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto& lp = layers[i];
        auto& states = d2rStates_[i];
        states.resize(lp.renderers.size());
        for (std::size_t r = 0; r < lp.renderers.size(); ++r) {
            D2rFxState& st = states[r];
            st.material = ReadD2rFxMaterial(lp.renderers[r]);
            RendererState& ls = layerStates_[i][r];
            // The BLS program draws none of it: no diffuse, LUT or lit maps.
            for (std::uint32_t* slot : {&ls.diffuseSlot, &ls.alphaLutSlot, &ls.extras.normalSlot, &ls.extras.ormSlot}) {
                if (*slot != 0 && assets_)
                    assets_->Release(*slot);
                *slot = 0;
            }
            // A lit or liquid quad carries its normal and tangent, as the game's
            // billboarder builds them for the lit programs.
            ls.extras.lit = st.material.lit || st.material.liquid;
            ls.renderable = st.material.drawn && (lp.renderers[r].cls == ::whiteout::cornflakes::RendererClass::Billboard ||
                                                  lp.renderers[r].cls == ::whiteout::cornflakes::RendererClass::Ribbon);
            if ((!ls.renderable && !st.material.trackedMesh && !st.material.decal &&
                 st.material.meshKind == D2rFxMaterial::MeshKind::None) ||
                !slotAcquire_)
                continue;
            for (u32 m = 0; m < D2rFxMaterial::MapCount; ++m) {
                if (st.material.maps[m].empty())
                    continue;
                // The effect names its maps from the storage's `data` root.
                const std::string& map = st.material.maps[m];
                const std::string key = map.starts_with("data/") ? "data:" + map : map;
                st.slots[m] = slotAcquire_(key, D2rFxMaterial::Linear(m));
            }
        }
    }
}

bool CornEffectsGfxBackend::prepare(std::span<const ::whiteout::cornflakes::LayerProgram> layers,
                                    ::whiteout::cornflakes::IssueBag& /*issues*/) {
    // Release any slots a previous prepare() owned — emitters get
    // re-prepared when their .pkb is re-acquired, and we don't want to
    // leak slot refs across re-prepares.
    ReleaseSlots();
    d2rStates_.clear();
    layerStates_.clear();
    layerStates_.resize(layers.size());

    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto& lp = layers[i];
        auto& states = layerStates_[i];
        states.assign(lp.renderers.size(), RendererState{});

        for (std::size_t r = 0; r < lp.renderers.size(); ++r) {
            auto& st = states[r];
            const auto& rr = lp.renderers[r];
            st.isRibbon = (rr.cls == ::whiteout::cornflakes::RendererClass::Ribbon);
            st.renderable = (rr.cls == ::whiteout::cornflakes::RendererClass::Billboard) ||
                            st.isRibbon;
            st.isDistortion = rr.isDistortion;

            if (st.isDistortion) {
                st.renderable = false;
            }
            if (rr.cls == ::whiteout::cornflakes::RendererClass::Mesh)
                st.meshPath.assign(rr.meshPath);
            for (const auto& in : rr.particleInputs)
                st.cursor = st.cursor || in.additionalFieldName == "Cursor";

            // Acquire a slot for this renderer's diffuse. The slot starts
            // bound to the shared white placeholder; once the host fetches
            // the texture bytes and Apply runs, TextureOf returns the real
            // handle automatically. No per-frame retry needed.
            if (slotAcquire_ && !rr.diffuseTexturePath.empty()) {
                st.diffuseSlot = slotAcquire_(rr.diffuseTexturePath, false);
            }
            // The remap is a curve: `pkMaterialCacheEntry::Initialize` loads
            // its slot 1 with no sRGB view, as it does the normal map.
            if (slotAcquire_ && rr.hasAlphaLut && st.cursor && !rr.alphaRemapMapPath.empty()) {
                st.alphaLutSlot = slotAcquire_(rr.alphaRemapMapPath, true);
            }
            // The game lights a renderer whose `Lit` names a normal map, and
            // binds its specular map beside it (`pkMaterialCacheEntry::Initialize`
            // slots 2 and 3).
            DrawExtras& x = st.extras;
            x.lit = rr.isLit && !rr.litNormalMapPath.empty();
            if (x.lit && slotAcquire_) {
                x.normalSlot = slotAcquire_(rr.litNormalMapPath, true);
                if (!rr.litSpecularMapPath.empty())
                    x.ormSlot = slotAcquire_(rr.litSpecularMapPath, false);
            }
            x.soft = rr.hasSoftParticles && rr.softParticlesDistance > 0.0f;
            x.softnessDistance = rr.softParticlesDistance;
            st.atlasX = rr.atlasSubDivX;
            st.atlasY = rr.atlasSubDivY;
            // `pkBillboardBatchKey::Configure`: TextureUVs' bits count while the
            // feature is on, and FlipUVs sets both flips. The billboard's
            // texcoord job passes `FillTexcoords` one flag, both flips set,
            // which flips V alone (0x141b15470, 0x141bb9750).
            st.flipU = rr.hasFlipUVs || (rr.hasTextureUVs && rr.textureFlipU);
            st.flipV = rr.hasFlipUVs || (rr.hasTextureUVs && rr.textureFlipV);
            st.rotate = rr.hasTextureUVs && rr.textureRotateTexture;
            st.flipQuadV = st.flipU && st.flipV;
            st.customTextureU = rr.hasCustomTextureU;
            st.correctDeformation = rr.hasCorrectDeformation;
            st.normalBend = rr.hasNormalBend ? rr.normalBendingFactor : 0.0f;
            // Atlas cross-fade needs a real grid AND the second frame's UV,
            // which only the billboard path emits (the ribbon helper folds the
            // atlas cell into its own scale/bias and stays on BasicUV).
            st.isAtlas = rr.isAtlas && !st.isRibbon && st.atlasX > 0 && st.atlasY > 0;

            // Classify the shader perm from the asset instead of pinning one
            // constant. Only the dimensions we can actually feed are enabled:
            //  * isBillboard (modeIdx 1) synthesises the quad UV from
            //    SV_VertexID; we expand quads on the CPU and bake uv0, so it
            //    stays off for billboards AND ribbons.
            //  * hasNT / isLit / hasSoftParticles all need per-vertex normals
            //    and tangents we don't produce. SoftParticles additionally
            //    reads worldPos at varying location 7, which only the NT-bearing
            //    modeIdx-1 perms emit.
            ::whiteout::cornflakes::LayerRendererFlags flags{};
            flags.hasUV = true;
            flags.hasVC = true;
            flags.isBillboard = false;
            flags.isAtlas = st.isAtlas;
            flags.writeGBuffer = false;
            // The LUT's V axis is the `random` attribute, and the PS only
            // compiles the remap under HAS_RANDOM_UV — so the two flags move
            // together, and only once we actually have a LUT to bind.
            flags.hasAlphaLut = (st.alphaLutSlot != 0);
            flags.hasRandom = flags.hasAlphaLut;
            // Every lit / soft combination, since the frame may offer neither
            // the lighting nor the depth they read.
            for (u32 lit = 0; lit < 2; ++lit) {
                for (u32 soft = 0; soft < 2; ++soft) {
                    flags.hasNT = lit != 0;
                    flags.isLit = lit != 0;
                    flags.hasSoftParticles = soft != 0;
                    const auto key = ::whiteout::cornflakes::classifyCornFxPerm(
                        flags, ::whiteout::cornflakes::RenderPass::Color);
                    x.vsPerm[lit] = key.vsPerm;
                    x.psPerm[lit][soft] = key.psPerm;
                }
            }
            st.vsPerm = x.vsPerm[x.lit ? 1 : 0];
            st.psPerm = x.psPerm[x.lit ? 1 : 0][x.soft ? 1 : 0];
        }
    }
    if (d2r_)
        PrepareD2r(layers);
    return true;
}

std::uint32_t CornEffectsGfxBackend::LayerDiffuseSlot(u32 layerIdx, u32 rendererIdx) const {
    if (layerIdx >= layerStates_.size())
        return 0;
    const auto& states = layerStates_[layerIdx];
    if (rendererIdx >= states.size())
        return 0;
    return states[rendererIdx].diffuseSlot;
}

const CornEffectsGfxBackend::DrawExtras* CornEffectsGfxBackend::Extras(u32 layerIdx,
                                                                      u32 rendererIdx) const {
    if (layerIdx >= layerStates_.size() || rendererIdx >= layerStates_[layerIdx].size())
        return nullptr;
    return &layerStates_[layerIdx][rendererIdx].extras;
}

bool CornEffectsGfxBackend::WantsSceneDepth() const {
    for (const auto& states : layerStates_)
        for (const auto& st : states)
            if (st.renderable && st.extras.soft)
                return true;
    return false;
}

std::string_view CornEffectsGfxBackend::MeshPath(u32 layerIdx, u32 rendererIdx) const {
    if (layerIdx >= layerStates_.size() || rendererIdx >= layerStates_[layerIdx].size())
        return {};
    return layerStates_[layerIdx][rendererIdx].meshPath;
}

std::uint32_t CornEffectsGfxBackend::LayerAlphaLutSlot(u32 layerIdx, u32 rendererIdx) const {
    if (layerIdx >= layerStates_.size())
        return 0;
    const auto& states = layerStates_[layerIdx];
    if (rendererIdx >= states.size())
        return 0;
    return states[rendererIdx].alphaLutSlot;
}

void CornEffectsGfxBackend::submit(std::span<const ::whiteout::cornflakes::RenderPacket> packets,
                                   const ::whiteout::cornflakes::ViewParams& view,
                                   ::whiteout::cornflakes::IssueBag& /*issues*/) {
    // CPU-only: produces pending_.verts/indices/draws. The owning
    // CornEffectsService aggregates every emitter's batch into one
    // shared VB/IB/CB pair (ConsolidatePending) and issues consolidated
    // draws — single MapBuffer cycle, single CB write, and one
    // DrawIndexed per draw (with baseVertex/firstIndex into the shared
    // buffers).
    pending_.Clear();
    if (!device_ || !program_ || !psoBuilder_) {
        return;
    }
    // The animated instances alive last submit; a clock run back starts them anew.
    animBirth_.swap(animBirthNext_);
    animBirthNext_.clear();
    if (view.effectTime < effectTime_)
        animBirth_.clear();
    effectTime_ = view.effectTime;

    const Matrix44f& v = frame_.view;
    const Vector3f camRight = {v.data[0][0], v.data[1][0], v.data[2][0]};
    const Vector3f camUp = {v.data[0][1], v.data[1][1], v.data[2][1]};
    const Vector3f camForward = {v.data[0][2], v.data[1][2], v.data[2][2]};
    // Camera world position: the view maps eye -> origin, so eye·col_k = -V[3][k]
    // and the basis columns are orthonormal. Used by the AxisAlignedSpheroid path.
    const Vector3f eyePos = {
        -(v.data[3][0] * camRight.x + v.data[3][1] * camUp.x + v.data[3][2] * camForward.x),
        -(v.data[3][0] * camRight.y + v.data[3][1] * camUp.y + v.data[3][2] * camForward.y),
        -(v.data[3][0] * camRight.z + v.data[3][1] * camUp.z + v.data[3][2] * camForward.z),
    };

    ::whiteout::cornflakes::SemanticSlotReader reader;

    struct PacketCache {
        std::span<const ::whiteout::cornflakes::Float3> positions;
        std::span<const f32> sizes;
        // Non-square size (RenderSlot::Size2, semantic Input_Billboard_SizeScale2):
        // .x is the half-extent along the quad's U basis, .y along V. The engine
        // resolves exactly ONE size stream and picks the semantic from the
        // renderer's EnableSize2D property, so when this one is bound the scalar
        // `sizes` slot is EMPTY -- reading only `sizes` gives every particle a
        // zero-size quad and the effect renders nothing.
        const f32* sizes2 = nullptr;
        size_t size2Count = 0;
        std::span<const f32> rotations;
        // Read as f32, NOT via SemanticSlotReader::readEnabled — that
        // reinterprets the slot as u8 while packSlot writes f32 lanes, so it
        // reads the low byte of 1.0f (0x00) and reports everything disabled.
        const f32* enabled = nullptr;
        size_t enabledCount = 0;
        std::span<const ::whiteout::cornflakes::Float3> axes0;
        std::span<const ::whiteout::cornflakes::Float3> axes1;
        const ::whiteout::cornflakes::Float4* colors = nullptr;
        size_t colorCount = 0;
        const f32* texIds = nullptr;
        size_t texIdCount = 0;
        // The AlphaRemap LUT's row, where the renderer binds one.
        const f32* cursors = nullptr;
        size_t cursorCount = 0;
        u32 particleCount = 0;
        u32 layerValue = 0;
        u32 rendererIndex = 0;
        u8 blendMode = 0;
        u8 billboardingMode = 0;
        // D2R: index into d2rStreams.
        i32 d2rStreams = -1;

        // Component 0 of whichever stream won -- "the" size for anything that
        // needs one number.
        f32 sizeX(u32 i, f32 fallback) const {
            if (sizes2 != nullptr && i < size2Count)
                return sizes2[i * 2 + 0];
            return (i < sizes.size()) ? sizes[i] : fallback;
        }
    };
    std::vector<PacketCache> cache;
    cache.reserve(packets.size());
    std::vector<D2rFxStreams> d2rStreams;
    std::vector<u32> packetOf;
    std::vector<u32> partOf;
    std::vector<f32> depthOf;

    for (const auto& pkt : packets) {
        if (pkt.cls != ::whiteout::cornflakes::RendererClass::Billboard)
            continue; // ribbons are handled by SubmitRibbons below
        if (pkt.layer.value >= layerStates_.size())
            continue;
        const auto& layerRenderers = layerStates_[pkt.layer.value];
        if (pkt.rendererIndex >= layerRenderers.size())
            continue;
        const auto& ls = layerRenderers[pkt.rendererIndex];
        if (!ls.renderable)
            continue;
        if (pkt.particleCount == 0)
            continue;

        PacketCache pc{};
        pc.positions = reader.readPosition(pkt);
        pc.sizes = reader.readSize(pkt);
        auto size2Bytes = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Size2)];
        pc.sizes2 = reinterpret_cast<const f32*>(size2Bytes.data());
        pc.size2Count = size2Bytes.size() / (2 * sizeof(f32));
        if (pc.size2Count == 0)
            pc.sizes2 = nullptr;
        pc.rotations = reader.readRotation(pkt);
        pc.axes0 = reader.readAxis(pkt);
        pc.axes1 = reader.readNormalAxis(pkt);
        auto enabledBytes =
            pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Enabled)];
        pc.enabled = reinterpret_cast<const f32*>(enabledBytes.data());
        pc.enabledCount = enabledBytes.size() / sizeof(f32);
        auto colorBytes = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Color)];
        pc.colors = reinterpret_cast<const ::whiteout::cornflakes::Float4*>(colorBytes.data());
        pc.colorCount = colorBytes.size() / sizeof(::whiteout::cornflakes::Float4);
        auto texIdBytes =
            pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::TextureID)];
        pc.texIds = reinterpret_cast<const f32*>(texIdBytes.data());
        pc.texIdCount = texIdBytes.size() / sizeof(f32);
        auto cursorBytes =
            pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Cursor)];
        pc.cursors = reinterpret_cast<const f32*>(cursorBytes.data());
        pc.cursorCount = cursorBytes.size() / sizeof(f32);
        pc.particleCount = pkt.particleCount;
        pc.layerValue = pkt.layer.value;
        pc.rendererIndex = pkt.rendererIndex;
        pc.blendMode = pkt.blendMode;
        pc.billboardingMode = pkt.billboardingMode;
        if (d2r_) {
            const D2rFxState* d2 = D2rState(pkt.layer.value, pkt.rendererIndex);
            pc.d2rStreams = static_cast<i32>(d2rStreams.size());
            d2rStreams.emplace_back(pkt.named, d2 && d2->material.physicalExposure, d2 && d2->material.liquid);
        }

        const u32 packetIdx = static_cast<u32>(cache.size());
        cache.push_back(pc);

        for (u32 p = 0; p < pc.particleCount; ++p) {
            // particleCount is the POOL CAPACITY, not the live count. A
            // particle whose renderer Enabled pin reads 0 keeps real
            // position/size/colour, so this gate — not the dead-particle
            // proxy below — is what culls it.
            if (p < pc.enabledCount && pc.enabled[p] == 0.0f)
                continue;
            const f32 pSize = pc.sizeX(p, 1.0f);
            const f32 pAlpha = (p < pc.colorCount) ? pc.colors[p].w : 1.0f;
            if (pSize == 0.0f && pAlpha == 0.0f)
                continue;

            packetOf.push_back(packetIdx);
            partOf.push_back(p);
            f32 depth = 0.0f;
            if (p < pc.positions.size()) {
                const f32 wx = pc.positions[p].x;
                const f32 wy = pc.positions[p].y;
                const f32 wz = pc.positions[p].z;
                depth = wx * v.data[0][2] + wy * v.data[1][2] + wz * v.data[2][2] + v.data[3][2];
            }
            depthOf.push_back(depth);
        }
    }
    SubmitMeshes(packets);
    if (d2r_) {
        SubmitTracked(packets);
        SubmitD2rLights(packets);
        SubmitD2rDecals(packets);
    }
    if (packetOf.empty()) {
        SubmitRibbons(packets, view);
        return;
    }

    std::vector<u32> order(packetOf.size());
    for (u32 i = 0; i < order.size(); ++i)
        order[i] = i;
    // Back-to-front. Our view is left-handed (look_at_lh_sgcompat puts
    // +zaxis = forward in column 2), so `depth` grows with distance and the
    // farthest particle must come first. The GL reference sorts ascending
    // because its right-handed view makes the same expression negative in
    // front — porting that comparator verbatim inverted the order.
    // Index tie-break: particles spawned together at one point have identical
    // depth, and without it their blend order was whatever std::sort happened
    // to produce.
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
        if (depthOf[a] != depthOf[b])
            return depthOf[a] > depthOf[b];
        return a < b;
    });

    const size_t totalLive = order.size();
    auto& verts   = pending_.verts;
    auto& indices = pending_.indices;
    auto& draws   = pending_.draws;
    verts.reserve(totalLive * 4);
    indices.reserve(totalLive * 6);
    draws.reserve(packets.size());

    u32 runFirst = 0;
    u32 runPacketI = UINT32_MAX;
    auto flushRun = [&](u32 endIndex) {
        if (runPacketI == UINT32_MAX)
            return;
        if (endIndex == runFirst)
            return;
        const auto& pc = cache[runPacketI];
        const auto& rs = layerStates_[pc.layerValue][pc.rendererIndex];
        draws.push_back({runFirst, endIndex - runFirst, pc.layerValue, pc.rendererIndex,
                         pc.blendMode, rs.vsPerm, rs.psPerm});
    };

    for (size_t k = 0; k < order.size(); ++k) {
        const u32 entry = order[k];
        const u32 packetIdx = packetOf[entry];
        const u32 p = partOf[entry];
        const PacketCache& pc = cache[packetIdx];
        const auto& ls = layerStates_[pc.layerValue][pc.rendererIndex];

        if (packetIdx != runPacketI) {
            flushRun(static_cast<u32>(indices.size()));
            runFirst = static_cast<u32>(indices.size());
            runPacketI = packetIdx;
        }

        const Vector3f pos = (p < pc.positions.size())
                                 ? Vector3f{pc.positions[p].x, pc.positions[p].y, pc.positions[p].z}
                                 : Vector3f{0, 0, 0};

        // A billboard's size is always TWO half-extents; the scalar Size stream
        // is the degenerate case where both lanes are the same number. That is
        // the engine's own formulation -- TPlanarBillboarderQuadImpl<0,0>::Align
        // selects one stream plus one second-lane index, and for the scalar
        // stream that index is 0, so it re-reads the same value for both.
        // Note Size2 lives in its OWN slot: it is not the Size slot widened,
        // which is what an earlier EnableSize2D attempt assumed.
        f32 sx = 0.0f, sy = 0.0f;
        {
            const bool wide = pc.sizes2 != nullptr && p < pc.size2Count;
            const f32 rawX = wide          ? pc.sizes2[p * 2 + 0]
                             : (p < pc.sizes.size()) ? pc.sizes[p]
                                                     : 0.0f;
            const f32 rawY = wide ? pc.sizes2[p * 2 + 1] : rawX;
            if (std::isfinite(rawX) && rawX > 0.0f)
                sx = rawX;
            if (std::isfinite(rawY) && rawY > 0.0f)
                sy = rawY;
        }
        // The three AXIAL impls read component 0 and nothing else even when the
        // bound stream is Size2 -- their second extent comes from Axis0's LENGTH.
        // Collapsing here also keeps the invSz round-trips those branches perform
        // exact.
        if (pc.billboardingMode == 2 || pc.billboardingMode == 3 ||
            pc.billboardingMode == 4)
            sy = sx;

        Vector4f color = {1, 1, 1, 1};
        if (p < pc.colorCount) {
            color = {
                std::max(0.0f, pc.colors[p].x),
                std::max(0.0f, pc.colors[p].y),
                std::max(0.0f, pc.colors[p].z),
                std::max(0.0f, pc.colors[p].w),
            };
        }

        // D2R: the particle's material inputs; its colour arrives sRGB-encoded
        // and its fade scales its alpha (the game's vertex program).
        D2rFxVertex d2rInputs;
        if (pc.d2rStreams >= 0) {
            f32 fade = 1.0f;
            d2rInputs = d2rStreams[static_cast<usize>(pc.d2rStreams)].Particle(p, fade);
            const Vector3f lin = D2rFxLinearColor({color.x, color.y, color.z});
            color = {lin.x, lin.y, lin.z, color.w * fade};
        }

        const bool atlas = ls.atlasX > 0 && ls.atlasY > 0;
        const f32 cellU = atlas ? 1.0f / static_cast<f32>(ls.atlasX) : 1.0f;
        const f32 cellV = atlas ? 1.0f / static_cast<f32>(ls.atlasY) : 1.0f;
        const u32 maxFrame = atlas ? u32(ls.atlasX) * ls.atlasY : 1u;
        f32 cellU0 = 0.0f, cellV0 = 0.0f;
        f32 cellU0b = 0.0f, cellV0b = 0.0f;
        f32 atlasCursor = 0.0f;
        if (atlas && maxFrame > 0) {
            const f32 rawId = (p < pc.texIdCount) ? pc.texIds[p] : 0.0f;
            // CLAMP, don't wrap. TextureID curves normally ramp 0 -> frameCount
            // over lifetime and overshoot slightly; a modulo snaps the dying
            // particle back to frame 0, which pops at the end of every
            // explosion. Negative cursors mirror rather than collapsing to 0.
            f32 cursor = std::isfinite(rawId) ? std::fabs(rawId) : 0.0f;
            const f32 maxCursor = static_cast<f32>(maxFrame) - 1.0f;
            if (cursor > maxCursor)
                cursor = maxCursor;
            atlasCursor = cursor;
            const u32 frameA = static_cast<u32>(cursor);
            const u32 frameB = (frameA + 1u < maxFrame) ? (frameA + 1u) : (maxFrame - 1u);
            cellU0 = (frameA % ls.atlasX) * cellU;
            cellV0 = (frameA / ls.atlasX) * cellV;
            cellU0b = (frameB % ls.atlasX) * cellU;
            cellV0b = (frameB / ls.atlasX) * cellV;
        }

        const u8 bbMode = pc.billboardingMode;

        // AxisAlignedCapsule is not a quad: the engine
        // (TAxialBillboarderCapsuleImpl<0>::Align) emits a 6-corner hexagonal
        // sleeve whose two caps extend `rad` past each end of Axis0, giving a
        // pointed streak with a constant-width core. Rendering it as a plain
        // axial quad loses the caps and shortens the streak to |Axis0|.
        if (bbMode == 4 && p < pc.axes0.size()) {
            const Vector3f ax{pc.axes0[p].x, pc.axes0[p].y, pc.axes0[p].z};
            Vector3f c2p{pos.x - eyePos.x, pos.y - eyePos.y, pos.z - eyePos.z};
            const f32 cl2 = c2p.x * c2p.x + c2p.y * c2p.y + c2p.z * c2p.z;
            if (cl2 > 1e-10f) {
                const f32 inv = 1.0f / std::sqrt(cl2);
                c2p = {c2p.x * inv, c2p.y * inv, c2p.z * inv};
            } else {
                c2p = {-camForward.x, -camForward.y, -camForward.z};
            }
            Vector3f side = ::whiteout::cross(ax, c2p);
            const f32 sl2 = side.x * side.x + side.y * side.y + side.z * side.z;
            if (sl2 > 1e-10f) {
                const f32 inv = 1.0f / std::sqrt(sl2);
                side = {side.x * inv, side.y * inv, side.z * inv};
            } else {
                side = camRight; // Axis0 ∥ view direction
            }
            side = {side.x * sx, side.y * sx, side.z * sx};
            const Vector3f up = ::whiteout::cross(c2p, side);
            const Vector3f e0{pos.x + ax.x * 0.5f, pos.y + ax.y * 0.5f, pos.z + ax.z * 0.5f};
            const Vector3f e1{pos.x - ax.x * 0.5f, pos.y - ax.y * 0.5f, pos.z - ax.z * 0.5f};
            const Vector3f cv[6] = {
                {e0.x + side.x, e0.y + side.y, e0.z + side.z},
                {e1.x + side.x, e1.y + side.y, e1.z + side.z},
                {e1.x - side.x, e1.y - side.y, e1.z - side.z},
                {e0.x - side.x, e0.y - side.y, e0.z - side.z},
                {e0.x + up.x, e0.y + up.y, e0.z + up.z},
                {e1.x - up.x, e1.y - up.y, e1.z - up.z},
            };
            // Diagonal-only UV set — the caps sample the sprite's corners.
            static constexpr f32 kCapsuleUV[6][2] = {{1, 1}, {1, 1}, {0, 0},
                                                     {0, 0}, {1, 0}, {0, 1}};
            static constexpr u32 kCapsuleIdx[12] = {0, 1, 2, 2, 3, 0, 3, 4, 0, 1, 5, 2};

            const u32 cb = static_cast<u32>(verts.size());
            const Vector4f cpivot = instancePivot_;
            const f32 caprnd = (ls.alphaLutSlot != 0 && p < pc.cursorCount) ? pc.cursors[p] : 0.0f;
            Vector3f capNormal{0.0f, 0.0f, 1.0f};
            Vector4f capTangent{1.0f, 0.0f, 0.0f, 1.0f};
            if (ls.extras.lit)
                QuadFrame(side, up, capNormal, capTangent);
            for (i32 c = 0; c < 6; ++c) {
                const f32 cu = kCapsuleUV[c][0];
                f32 cvv = kCapsuleUV[c][1];
                if (ls.flipQuadV)
                    cvv = 1.0f - cvv;
                CornEffectsVertex vtx{};
                vtx.position = cv[c];
                vtx.color = color;
                vtx.random = caprnd;
                vtx.uv0 = {cellU0 + cu * cellU, cellV0 + cvv * cellV};
                vtx.pivot = cpivot;
                vtx.modeSlot4 = {cellU0b + cu * cellU, cellV0b + cvv * cellV, 0.0f, 0.0f};
                vtx.modeSlot5 = {atlasCursor, 0.0f, 0.0f, 0.0f};
                vtx.normal = capNormal;
                vtx.tangent = capTangent;
                verts.push_back(vtx);
            }
            for (u32 t = 0; t < 12; ++t)
                indices.push_back(cb + kCapsuleIdx[t]);
            if (d2r_) {
                d2rInputs.misc.y = atlasCursor - std::floor(atlasCursor);
                pending_.d2r.insert(pending_.d2r.end(), 6, d2rInputs);
            }
            continue;
        }

        Vector3f r0, u0;
        const bool wantAxis0 = (bbMode == 2 || bbMode == 3 || bbMode == 4);
        const bool wantBothAxes =
            (bbMode == 5) || (bbMode == 0 && !pc.axes0.empty() && !pc.axes1.empty());

        if (wantBothAxes && p < pc.axes0.size() && p < pc.axes1.size()) {
            if (bbMode == 5) {
                // PlaneAligned (engine CPlanarBillboarderQuad::Align): the quad's
                // WIDTH axis is normalize(Axis0 × Axis1) and its HEIGHT axis is
                // cross(Axis1, width). A blind Y<->Z swap would put the width on
                // Axis0 itself (e.g. a vertical lightning bolt instead of
                // horizontal). r0/u0 are used directly with NO Y<->Z swap,
                // matching the engine-verified cornflakes_gl reference.
                const f32 a0x = pc.axes0[p].x, a0y = pc.axes0[p].y, a0z = pc.axes0[p].z;
                const f32 a1x = pc.axes1[p].x, a1y = pc.axes1[p].y, a1z = pc.axes1[p].z;
                f32 wx = a0y * a1z - a0z * a1y;
                f32 wy = a0z * a1x - a0x * a1z;
                f32 wz = a0x * a1y - a0y * a1x;
                const f32 wl2 = wx * wx + wy * wy + wz * wz;
                if (wl2 > 1e-20f) {
                    const f32 inv = 1.0f / std::sqrt(wl2);
                    wx *= inv;
                    wy *= inv;
                    wz *= inv;
                } else {
                    // Axis0 ∥ Axis1 (or one is zero) — the cross is
                    // degenerate and the quad would collapse to nothing.
                    // Any unit vector perpendicular to Axis1 will do.
                    const f32 a1l2 = a1x * a1x + a1y * a1y + a1z * a1z;
                    if (a1l2 > 1e-20f) {
                        const bool useX = std::fabs(a1z) > 0.9f * std::sqrt(a1l2);
                        const f32 hx = useX ? 1.0f : 0.0f;
                        const f32 hz = useX ? 0.0f : 1.0f;
                        wx = a1y * hz - a1z * 0.0f;
                        wy = a1z * hx - a1x * hz;
                        wz = a1x * 0.0f - a1y * hx;
                        const f32 nl2 = wx * wx + wy * wy + wz * wz;
                        if (nl2 > 1e-20f) {
                            const f32 inv = 1.0f / std::sqrt(nl2);
                            wx *= inv;
                            wy *= inv;
                            wz *= inv;
                        }
                    }
                }
                // Height axis is cross(Axis1, axisU), NOT Axis0 rescaled to
                // |Axis1|. The two agree only when Axis0 ⟂ Axis1; for oblique
                // pairs the rescale sheared the quad into a parallelogram.
                r0 = {wx, wy, wz};
                u0 = {a1y * wz - a1z * wy, a1z * wx - a1x * wz, a1x * wy - a1y * wx};
            } else {
                // ScreenAligned with explicit axes: keep the Y<->Z mapping.
                r0 = {pc.axes0[p].x, pc.axes0[p].z, pc.axes0[p].y};
                u0 = {pc.axes1[p].x, pc.axes1[p].z, pc.axes1[p].y};
            }
        } else if (bbMode == 3 && p < pc.axes0.size()) {
            // AxisAlignedSpheroid: the quad faces the camera around Axis0. Width is
            // perpendicular to both Axis0 and the eye->particle direction; height is
            // Axis0·0.5 plus the in-view "up" so the spheroid leans toward the eye.
            // Engine-faithful (matches the GL reference billboarder).
            const Vector3f ax{pc.axes0[p].x, pc.axes0[p].y, pc.axes0[p].z};
            Vector3f c2p{pos.x - eyePos.x, pos.y - eyePos.y, pos.z - eyePos.z};
            const f32 cl2 = c2p.x * c2p.x + c2p.y * c2p.y + c2p.z * c2p.z;
            if (cl2 > 1e-10f) {
                const f32 inv = 1.0f / std::sqrt(cl2);
                c2p = {c2p.x * inv, c2p.y * inv, c2p.z * inv};
            } else {
                c2p = {-camForward.x, -camForward.y, -camForward.z};
            }
            Vector3f side = ::whiteout::cross(ax, c2p);
            const f32 sl2 = side.x * side.x + side.y * side.y + side.z * side.z;
            if (sl2 > 1e-12f) {
                const f32 inv = 1.0f / std::sqrt(sl2);
                side = {side.x * inv, side.y * inv, side.z * inv};
            } else {
                side = camRight;
            }
            side = {side.x * sx, side.y * sx, side.z * sx};
            const Vector3f up = ::whiteout::cross(c2p, side);
            const Vector3f phd{ax.x * 0.5f + up.x, ax.y * 0.5f + up.y, ax.z * 0.5f + up.z};
            // r0 is negated: TAxialBillboarderSpheroidalImpl<0>::Align writes
            // its corners in the mirror of the shared corner order, so an
            // un-negated side axis samples the sprite flipped horizontally.
            const f32 invSz = (sx != 0.0f) ? (1.0f / sx) : 0.0f;
            r0 = {side.x * -invSz, side.y * -invSz, side.z * -invSz};
            u0 = {phd.x * invSz, phd.y * invSz, phd.z * invSz};
        } else if (wantAxis0 && p < pc.axes0.size()) {
            const f32 ax = pc.axes0[p].x;
            const f32 ay = pc.axes0[p].y;
            const f32 az = pc.axes0[p].z;
            const f32 invSz = (sx != 0.0f) ? (1.0f / sx) : 0.0f;
            // Axis0 is the full quad height (extent |Axis0|), so the half-extent
            // carried in u0 is Axis0·0.5. Omitting the 0.5 doubled the height.
            u0 = {ax * 0.5f * invSz, ay * 0.5f * invSz, az * 0.5f * invSz};
            const f32 alen2 = ax * ax + ay * ay + az * az;
            if (alen2 > 1e-12f) {
                const f32 invLen = 1.0f / std::sqrt(alen2);
                const Vector3f a{ax * invLen, ay * invLen, az * invLen};
                // TAxialBillboarderQuadImpl<0>::Align takes the perpendicular
                // from the PER-PARTICLE view vector. A single packet-wide
                // camForward skews the quad toward the edges of frame — the
                // error is zero at screen centre, so centred previews miss it.
                const Vector3f c2p{pos.x - eyePos.x, pos.y - eyePos.y, pos.z - eyePos.z};
                Vector3f c = ::whiteout::cross(c2p, a);
                const f32 clen2 = c.x * c.x + c.y * c.y + c.z * c.z;
                if (clen2 > 1e-12f) {
                    const f32 inv = 1.0f / std::sqrt(clen2);
                    r0 = {c.x * inv, c.y * inv, c.z * inv};
                } else {
                    r0 = camRight;
                }
            } else {
                r0 = camRight;
            }
        } else {
            r0 = camRight;
            u0 = camUp;
        }

        // The axial billboarders (quad/spheroid/capsule) derive their basis
        // from Axis0 and ignore Rotation entirely; only the screen-facing and
        // plane-aligned ones rotate. PlaneAligned rotates the opposite way —
        // TRotationHelper<1>::RotateAxis uses Nmsub/Madd where AlignAndRotate
        // inlines the mix.
        const bool bbModeRotates = (bbMode != 2 && bbMode != 3 && bbMode != 4);
        const f32 rot = (p < pc.rotations.size()) ? pc.rotations[p] : 0.0f;
        if (rot != 0.0f && bbModeRotates) {
            const f32 ca = std::cos(rot);
            const f32 sa = std::sin(rot);
            const f32 sgn = (bbMode == 5) ? -1.0f : 1.0f;
            const Vector3f rk = r0;
            const Vector3f uk = u0;
            r0 = {ca * rk.x + sgn * sa * uk.x, ca * rk.y + sgn * sa * uk.y,
                  ca * rk.z + sgn * sa * uk.z};
            u0 = {-sgn * sa * rk.x + ca * uk.x, -sgn * sa * rk.y + ca * uk.y,
                  -sgn * sa * rk.z + ca * uk.z};
        }

        const Vector3f r = {r0.x * sx, r0.y * sx, r0.z * sx};
        const Vector3f u = {u0.x * sy, u0.y * sy, u0.z * sy};
        const Vector3f c0v = {pos.x - r.x - u.x, pos.y - r.y - u.y, pos.z - r.z - u.z};
        const Vector3f c1v = {pos.x + r.x - u.x, pos.y + r.y - u.y, pos.z + r.z - u.z};
        const Vector3f c2v = {pos.x + r.x + u.x, pos.y + r.y + u.y, pos.z + r.z + u.z};
        const Vector3f c3v = {pos.x - r.x + u.x, pos.y - r.y + u.y, pos.z - r.z + u.z};

        // v = 0 is the +up corner: the engine's quad puts the image's top row
        // at the top of the billboard, and our BasicUV shader path passes uv0
        // through untouched (popcorn_vs.slang) so nothing downstream flips it.
        static constexpr f32 kCornerUV[4][2] = {
            {0.0f, 1.0f},
            {1.0f, 1.0f},
            {1.0f, 0.0f},
            {0.0f, 0.0f},
        };
        Vector2f uv[4];
        Vector2f uvB[4];
        for (i32 corner = 0; corner < 4; ++corner) {
            const f32 cu = kCornerUV[corner][0];
            f32 cv = kCornerUV[corner][1];
            if (ls.flipQuadV) {
                cv = 1.0f - cv;
            }
            uv[corner].x = cellU0 + cu * cellU;
            uv[corner].y = cellV0 + cv * cellV;
            // Same corner, next atlas cell. The atlas perm's PS lerps A→B by
            // frac(cursor); on the non-atlas perm these lanes are never read.
            uvB[corner].x = cellU0b + cu * cellU;
            uvB[corner].y = cellV0b + cv * cellV;
        }

        const u32 b = static_cast<u32>(verts.size());
        const Vector4f pivot = instancePivot_;
        const Vector4f slot5 = {atlasCursor, 0.0f, 0.0f, 0.0f};
        const Vector3f cvp[4] = {c0v, c1v, c2v, c3v};
        const f32 rnd = (ls.alphaLutSlot != 0 && p < pc.cursorCount) ? pc.cursors[p] : 0.0f;
        Vector3f quadNormal{0.0f, 0.0f, 1.0f};
        Vector4f quadTangent{1.0f, 0.0f, 0.0f, 1.0f};
        if (ls.extras.lit)
            QuadFrame(r, u, quadNormal, quadTangent);
        Vector3f cornerNormal[4] = {quadNormal, quadNormal, quadNormal, quadNormal};
        if (ls.extras.lit && d2r_) {
            // D2R lights its quads from the side they face the eye, each
            // corner's normal leaning out from the centre by NormalBend, as the
            // ribbon builder bends a strip's (buildShadingBasis).
            const Vector3f toEye{eyePos.x - pos.x, eyePos.y - pos.y, eyePos.z - pos.z};
            if (quadNormal.x * toEye.x + quadNormal.y * toEye.y + quadNormal.z * toEye.z < 0.0f)
                quadNormal = {-quadNormal.x, -quadNormal.y, -quadNormal.z};
            const f32 bend = ls.normalBend;
            for (i32 corner = 0; corner < 4; ++corner) {
                Vector3f out{cvp[corner].x - pos.x, cvp[corner].y - pos.y, cvp[corner].z - pos.z};
                const f32 ol = std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z);
                out = ol > 1e-12f ? Vector3f{out.x / ol, out.y / ol, out.z / ol} : Vector3f{0.0f, 0.0f, 0.0f};
                cornerNormal[corner] = {quadNormal.x * (1.0f - bend) + out.x * bend,
                                        quadNormal.y * (1.0f - bend) + out.y * bend,
                                        quadNormal.z * (1.0f - bend) + out.z * bend};
            }
        }
        for (i32 corner = 0; corner < 4; ++corner) {
            CornEffectsVertex vtx{};
            vtx.position = cvp[corner];
            vtx.color = color;
            vtx.uv0 = uv[corner];
            vtx.random = rnd;
            vtx.pivot = pivot;
            vtx.modeSlot4 = {uvB[corner].x, uvB[corner].y, 0.0f, 0.0f};
            vtx.modeSlot5 = slot5;
            vtx.normal = cornerNormal[corner];
            vtx.tangent = quadTangent;
            verts.push_back(vtx);
        }
        indices.push_back((b + 0));
        indices.push_back((b + 1));
        indices.push_back((b + 2));
        indices.push_back((b + 0));
        indices.push_back((b + 2));
        indices.push_back((b + 3));
        if (d2r_) {
            d2rInputs.misc.y = atlasCursor - std::floor(atlasCursor);
            pending_.d2r.insert(pending_.d2r.end(), 4, d2rInputs);
        }
    }
    flushRun(static_cast<u32>(indices.size()));

    SubmitRibbons(packets, view);
    // GPU emission is deferred to CornEffectsService — it walks every
    // emitter's pending_ batch, packs them into one shared VB/IB pair,
    // writes the shared CBs once, then issues all DrawIndexeds with
    // (baseVertex, firstIndex) into the shared buffers.
}

void CornEffectsGfxBackend::SubmitRibbons(
    std::span<const ::whiteout::cornflakes::RenderPacket> packets,
    const ::whiteout::cornflakes::ViewParams& view) {
    bool anyRibbon = false;
    for (const auto& pkt : packets) {
        if (pkt.cls == ::whiteout::cornflakes::RendererClass::Ribbon && pkt.particleCount != 0) {
            anyRibbon = true;
            break;
        }
    }
    if (!anyRibbon)
        return;

    // buildRibbonGeometry returns spans into this arena; we copy straight out
    // into pending_, so it only has to live for the loop.
    ::whiteout::cornflakes::ExpandingArena arena;

    auto& verts = pending_.verts;
    auto& indices = pending_.indices;
    auto& draws = pending_.draws;

    for (const auto& pkt : packets) {
        if (pkt.cls != ::whiteout::cornflakes::RendererClass::Ribbon)
            continue;
        if (pkt.particleCount == 0)
            continue;
        if (pkt.layer.value >= layerStates_.size())
            continue;
        const auto& layerRenderers = layerStates_[pkt.layer.value];
        if (pkt.rendererIndex >= layerRenderers.size())
            continue;
        const auto& ls = layerRenderers[pkt.rendererIndex];
        if (!ls.renderable || !ls.isRibbon)
            continue;

        ::whiteout::cornflakes::RibbonUVConfig uvCfg;
        uvCfg.flipU = ls.flipU;
        uvCfg.flipV = ls.flipV;
        uvCfg.rotate = ls.rotate;
        uvCfg.customTextureU = ls.customTextureU;
        uvCfg.atlasSubDivX = ls.atlasX;
        uvCfg.atlasSubDivY = ls.atlasY;
        // correctDeformation stays off: its uvFactors are per vertex and the
        // BasicUV perm has no attribute for them. Off, they are all ones,
        // exactly where the shader's UV formula collapses to the affine bake
        // below. A lit strip takes its normals, as the game's billboarder
        // builds them (`SRibbonAxisBuilder_And_Normal`).
        uvCfg.needsNormals = ls.extras.lit;
        uvCfg.normalBendingFactor = ls.normalBend;

        const auto out = ::whiteout::cornflakes::buildRibbonGeometry(pkt, view, uvCfg, arena);
        if (out.vertices.empty())
            continue;

        const u32 baseVertex = static_cast<u32>(verts.size());
        const u32 firstIndex = static_cast<u32>(indices.size());

        // D2R: a strip's vertices do not say which particle laid them, so the
        // whole strip takes its first live particle's material inputs.
        D2rFxVertex stripInputs;
        f32 stripFade = 1.0f;
        if (d2r_) {
            const D2rFxState* d2 = D2rState(pkt.layer.value, pkt.rendererIndex);
            const D2rFxStreams streams(pkt.named, d2 && d2->material.physicalExposure, d2 && d2->material.liquid);
            const auto self = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::SelfID)];
            const auto* ids = reinterpret_cast<const u64*>(self.data());
            u32 first = 0;
            while (first < pkt.particleCount && first < self.size() / sizeof(u64) && ids[first] == 0)
                ++first;
            stripInputs = streams.Particle(first, stripFade);
        }

        verts.reserve(verts.size() + out.vertices.size());
        for (const auto& rv : out.vertices) {
            CornEffectsVertex cv{};
            cv.position = {rv.position.x, rv.position.y, rv.position.z};
            cv.color = {rv.color.x, rv.color.y, rv.color.z, rv.color.w};
            // The billboard perms synthesise the quad UV in-shader and apply
            // uvScaleBias there; BasicUV samples uv0 directly, so fold the
            // same affine transform in here. Exact while uvFactors are ones.
            cv.uv0 = {rv.u * rv.uvScaleBias.x + rv.uvScaleBias.z,
                      rv.v * rv.uvScaleBias.y + rv.uvScaleBias.w};
            // Ribbons DO have a real Cursor stream — buildRibbonGeometry
            // carries it per vertex, so the LUT reads the authored curve
            // rather than a synthesised hash.
            cv.random = rv.cursor;
            // popcornBlendPivot is lerp(pivot.xyz, position, pivot.www): the
            // instance's draw-time scale about its emitter, as for billboards.
            cv.pivot = instancePivot_;
            if (ls.extras.lit) {
                cv.normal = {rv.normal.x, rv.normal.y, rv.normal.z};
                cv.tangent = {rv.tangent.x, rv.tangent.y, rv.tangent.z, rv.tangent.w};
            }
            if (d2r_) {
                const Vector3f lin = D2rFxLinearColor({cv.color.x, cv.color.y, cv.color.z});
                cv.color = {lin.x, lin.y, lin.z, cv.color.w * stripFade};
                pending_.d2r.push_back(stripInputs);
            }
            verts.push_back(cv);
        }

        // 4 verts per quad, two triangles sharing the 1-2 edge. Strand-end
        // particles emit an all-zero degenerate quad so the slot alignment
        // buildRibbonGeometry relies on survives; those rasterise to a point.
        const size_t quadCount = out.vertices.size() / 4U;
        indices.reserve(indices.size() + quadCount * 6U);
        for (size_t q = 0; q < quadCount; ++q) {
            const u32 b = baseVertex + static_cast<u32>(q * 4U);
            indices.push_back((b + 0));
            indices.push_back((b + 1));
            indices.push_back((b + 2));
            indices.push_back((b + 1));
            indices.push_back((b + 3));
            indices.push_back((b + 2));
        }

        draws.push_back({firstIndex, static_cast<u32>(indices.size()) - firstIndex,
                         pkt.layer.value, pkt.rendererIndex, pkt.blendMode, ls.vsPerm,
                         ls.psPerm});
    }
}

void CornEffectsGfxBackend::SubmitMeshes(
    std::span<const ::whiteout::cornflakes::RenderPacket> packets) {
    // A Mesh renderer's particles, as the game places its models
    // (`pkMeshPolicy`): scaled per axis, turned by their orientation, at their
    // position, in world units and scaled about the emitter as a quad is.
    const f32 toWorld = frame_.cornEffectsScale;
    const Vector4f pivot = instancePivot_;
    for (const auto& pkt : packets) {
        if (pkt.cls != ::whiteout::cornflakes::RendererClass::Mesh || pkt.particleCount == 0)
            continue;
        if (MeshPath(pkt.layer.value, pkt.rendererIndex).empty())
            continue;
        if (d2r_) {
            // D2R's `.model`s draw with the effect's material, not as child
            // models.
            SubmitD2rMeshes(pkt);
            continue;
        }
        const auto slot = [&](::whiteout::cornflakes::RenderSlot s) {
            return pkt.slots[static_cast<size_t>(s)];
        };
        const auto pos = slot(::whiteout::cornflakes::RenderSlot::Position);
        const auto size = slot(::whiteout::cornflakes::RenderSlot::Size);
        const auto orient = slot(::whiteout::cornflakes::RenderSlot::Orientation);
        const auto enabled = slot(::whiteout::cornflakes::RenderSlot::Enabled);
        const auto self = slot(::whiteout::cornflakes::RenderSlot::SelfID);
        const auto* posF = reinterpret_cast<const f32*>(pos.data());
        const auto* sizeF = reinterpret_cast<const f32*>(size.data());
        const auto* orientF = reinterpret_cast<const f32*>(orient.data());
        const auto* enabledF = reinterpret_cast<const f32*>(enabled.data());
        const auto* selfIds = reinterpret_cast<const u64*>(self.data());
        for (u32 p = 0; p < pkt.particleCount; ++p) {
            if (static_cast<size_t>(p) >= self.size() / sizeof(u64) || selfIds[p] == 0)
                continue;
            if (static_cast<size_t>(p) < enabled.size() / sizeof(f32) && enabledF[p] == 0.0f)
                continue;
            if (static_cast<size_t>(p) >= pos.size() / (3 * sizeof(f32)))
                continue;
            Vector3f at{posF[p * 3 + 0], posF[p * 3 + 1], posF[p * 3 + 2]};
            at = {pivot.x + (at.x - pivot.x) * pivot.w, pivot.y + (at.y - pivot.y) * pivot.w,
                  pivot.z + (at.z - pivot.z) * pivot.w};
            Vector3f scale{1.0f, 1.0f, 1.0f};
            if (static_cast<size_t>(p) < size.size() / (3 * sizeof(f32)))
                scale = {sizeF[p * 3 + 0], sizeF[p * 3 + 1], sizeF[p * 3 + 2]};
            Quaternion q{0.0f, 0.0f, 0.0f, 1.0f};
            if (static_cast<size_t>(p) < orient.size() / (4 * sizeof(f32)))
                q = {orientF[p * 4 + 0], orientF[p * 4 + 1], orientF[p * 4 + 2], orientF[p * 4 + 3]};
            // Row vectors: scale, then the orientation (whose matrix is the
            // column form, hence the transpose), then the position.
            Matrix44f m = Matrix44f::scaling({scale.x * pivot.w, scale.y * pivot.w, scale.z * pivot.w});
            m = m * Matrix44f::rotation(q).transpose();
            m = m * Matrix44f::translation({at.x * toWorld, at.y * toWorld, at.z * toWorld});
            pending_.meshes.push_back({pkt.layer.value, pkt.rendererIndex, selfIds[p], m});
        }
    }
}

void CornEffectsGfxBackend::SubmitD2rMeshes(const ::whiteout::cornflakes::RenderPacket& pkt) {
    const D2rFxState* st = D2rState(pkt.layer.value, pkt.rendererIndex);
    if (!st || st->material.meshKind == D2rFxMaterial::MeshKind::None)
        return;
    const auto slot = [&](::whiteout::cornflakes::RenderSlot s) {
        return pkt.slots[static_cast<size_t>(s)];
    };
    const auto pos = slot(::whiteout::cornflakes::RenderSlot::Position);
    const auto size = slot(::whiteout::cornflakes::RenderSlot::Size);
    const auto orient = slot(::whiteout::cornflakes::RenderSlot::Orientation);
    const auto enabled = slot(::whiteout::cornflakes::RenderSlot::Enabled);
    const auto self = slot(::whiteout::cornflakes::RenderSlot::SelfID);
    const auto colors = slot(::whiteout::cornflakes::RenderSlot::Color);
    const auto* posF = reinterpret_cast<const f32*>(pos.data());
    const auto* sizeF = reinterpret_cast<const f32*>(size.data());
    const auto* orientF = reinterpret_cast<const f32*>(orient.data());
    const auto* enabledF = reinterpret_cast<const f32*>(enabled.data());
    const auto* selfIds = reinterpret_cast<const u64*>(self.data());
    const auto* rgba = reinterpret_cast<const f32*>(colors.data());
    const D2rFxStreams streams(pkt.named, st->material.physicalExposure, st->material.liquid);
    // A particle that holds a model instance (`CreateAnimatedModelInstance`)
    // draws that instead (SubmitTracked), as Tyrael's wings do.
    std::span<const f32> instanceIds;
    for (const auto& named : pkt.named)
        if (named.name == "ModelInstanceTracking.AnimatedModelInstanceIds")
            instanceIds = named.values;
    for (u32 p = 0; p < pkt.particleCount; ++p) {
        if (static_cast<size_t>(p) >= self.size() / sizeof(u64) || selfIds[p] == 0)
            continue;
        if (static_cast<size_t>(p) * 4 < instanceIds.size() && !st->material.animated) {
            // A handle is a positive int; an effect that makes none leaves 0
            // or a float's -0. An animated renderer's handle is an instance of
            // its own mesh (vvCreateAnimatedModelInstance, D2R.exe 0x14098F7F0),
            // which it draws here.
            i32 id = 0;
            std::memcpy(&id, &instanceIds[static_cast<size_t>(p) * 4], sizeof(id));
            if (id > 0)
                continue;
        }
        if (static_cast<size_t>(p) < enabled.size() / sizeof(f32) && enabledF[p] == 0.0f)
            continue;
        if (static_cast<size_t>(p) >= pos.size() / (3 * sizeof(f32)))
            continue;
        Vector3f scale{1.0f, 1.0f, 1.0f};
        if (static_cast<size_t>(p) < size.size() / (3 * sizeof(f32)))
            scale = {sizeF[p * 3 + 0], sizeF[p * 3 + 1], sizeF[p * 3 + 2]};
        Quaternion q{0.0f, 0.0f, 0.0f, 1.0f};
        if (static_cast<size_t>(p) < orient.size() / (4 * sizeof(f32)))
            q = {orientF[p * 4 + 0], orientF[p * 4 + 1], orientF[p * 4 + 2], orientF[p * 4 + 3]};
        PendingBatch::D2rMesh m;
        m.layerIdx = pkt.layer.value;
        m.rendererIdx = pkt.rendererIndex;
        // As SubmitMeshes: scale, the orientation, the position (sim units).
        m.modelToSim = Matrix44f::scaling(scale) * Matrix44f::rotation(q).transpose() *
                       Matrix44f::translation({posF[p * 3 + 0], posF[p * 3 + 1], posF[p * 3 + 2]});
        f32 fade = 1.0f;
        m.inputs = streams.Particle(p, fade);
        if (st->material.displacement)
            streams.Displacement(p, m.displaceST, m.displaceDistance);
        if (st->material.animated) {
            const auto born = animBirth_.find(selfIds[p]);
            const f32 birth = born != animBirth_.end() ? born->second : effectTime_;
            animBirthNext_[selfIds[p]] = birth;
            m.animTime = std::max(effectTime_ - birth, 0.0f);
        }
        if (static_cast<size_t>(p) < colors.size() / (4 * sizeof(f32))) {
            const Vector3f lin = D2rFxLinearColor({rgba[p * 4 + 0], rgba[p * 4 + 1], rgba[p * 4 + 2]});
            m.color = {lin.x, lin.y, lin.z, rgba[p * 4 + 3] * fade};
        } else {
            m.color.w = fade;
        }
        if (m.color.w <= 0.0f && st->material.Blends())
            continue;
        pending_.d2rMeshes.push_back(m);
    }
}

void CornEffectsGfxBackend::SubmitD2rLights(std::span<const ::whiteout::cornflakes::RenderPacket> packets) {
    for (const auto& pkt : packets) {
        if (pkt.cls != ::whiteout::cornflakes::RendererClass::Light || pkt.particleCount == 0)
            continue;
        const D2rFxState* st = D2rState(pkt.layer.value, pkt.rendererIndex);
        if (!st || !st->material.light)
            continue;
        std::span<const f32> color, power, range;
        for (const auto& named : pkt.named) {
            if (named.name == "Light.Color")
                color = named.values;
            else if (named.name == "Light.Power")
                power = named.values;
            else if (named.name == "LightAttenuation.Range")
                range = named.values;
        }
        const auto pos = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Position)];
        const auto self = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::SelfID)];
        const auto enabled = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Enabled)];
        const auto* posF = reinterpret_cast<const f32*>(pos.data());
        const auto* selfIds = reinterpret_cast<const u64*>(self.data());
        const auto* enabledF = reinterpret_cast<const f32*>(enabled.data());
        for (u32 p = 0; p < pkt.particleCount; ++p) {
            const usize i = static_cast<usize>(p) * 4;
            if (static_cast<size_t>(p) >= self.size() / sizeof(u64) || selfIds[p] == 0)
                continue;
            if (static_cast<size_t>(p) < enabled.size() / sizeof(f32) && enabledF[p] == 0.0f)
                continue;
            if (static_cast<size_t>(p) >= pos.size() / (3 * sizeof(f32)) || i + 3 >= color.size() ||
                i >= power.size() || i >= range.size())
                continue;
            // The light record: colour times power / 4 pi, its range and the
            // renderer's steepness times 8.
            const f32 intensity = power[i] * 0.079577468f;
            PendingBatch::D2rLight l;
            l.position = {posF[p * 3 + 0], posF[p * 3 + 1], posF[p * 3 + 2]};
            l.radiance = {color[i] * intensity, color[i + 1] * intensity, color[i + 2] * intensity};
            l.range = range[i];
            l.exponent = st->material.lightExponent;
            if (!(l.range > 0.0f) || !(intensity > 0.0f))
                continue;
            pending_.d2rLights.push_back(l);
        }
    }
}

void CornEffectsGfxBackend::SubmitD2rDecals(std::span<const ::whiteout::cornflakes::RenderPacket> packets) {
    for (const auto& pkt : packets) {
        if (pkt.cls != ::whiteout::cornflakes::RendererClass::Light || pkt.particleCount == 0)
            continue;
        const D2rFxState* st = D2rState(pkt.layer.value, pkt.rendererIndex);
        if (!st || !st->material.decal)
            continue;
        std::span<const f32> size, direction, edge, thresholdValue, thresholdHardness, fadeIn, fadeOut;
        std::span<const f32> emissiveIntensity, emissiveFocus;
        for (const auto& named : pkt.named) {
            if (named.name == "Decal.FadeInAngle")
                fadeIn = named.values;
            else if (named.name == "Decal.FadeOutAngle")
                fadeOut = named.values;
            else if (named.name == "Emissive.Emissive.Intensity")
                emissiveIntensity = named.values;
            else if (named.name == "Emissive.Emissive.Focus")
                emissiveFocus = named.values;
            else if (named.name == "Decal.DecalSize")
                size = named.values;
            else if (named.name == "Decal.Direction")
                direction = named.values;
            else if (named.name == "Decal.EdgeFade")
                edge = named.values;
            else if (named.name == "Decal.ThresholdValue")
                thresholdValue = named.values;
            else if (named.name == "Decal.ThresholdHardness")
                thresholdHardness = named.values;
        }
        const auto lane = [](std::span<const f32> s, usize i, f32 fallback) {
            return i < s.size() && std::isfinite(s[i]) ? s[i] : fallback;
        };
        const auto pos = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Position)];
        const auto self = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::SelfID)];
        const auto enabled = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Enabled)];
        const auto* posF = reinterpret_cast<const f32*>(pos.data());
        const auto* selfIds = reinterpret_cast<const u64*>(self.data());
        const auto* enabledF = reinterpret_cast<const f32*>(enabled.data());
        for (u32 p = 0; p < pkt.particleCount; ++p) {
            const usize i = static_cast<usize>(p) * 4;
            if (static_cast<size_t>(p) >= self.size() / sizeof(u64) || selfIds[p] == 0)
                continue;
            if (static_cast<size_t>(p) < enabled.size() / sizeof(f32) && enabledF[p] == 0.0f)
                continue;
            if (static_cast<size_t>(p) >= pos.size() / (3 * sizeof(f32)))
                continue;
            const Vector3f extent{lane(size, i, 1.0f), lane(size, i + 1, 1.0f), lane(size, i + 2, 1.0f)};
            if (!(extent.x > 0.0f) || !(extent.y > 0.0f) || !(extent.z > 0.0f))
                continue;
            // The box's axes (0x1409AE520): Y against the direction, X level
            // with it, Z = X x Y.
            Vector3f y{-lane(direction, i, 0.0f), -lane(direction, i + 1, -1.0f), -lane(direction, i + 2, 0.0f)};
            const f32 yl = std::sqrt(y.x * y.x + y.y * y.y + y.z * y.z);
            if (!(yl > 1e-6f))
                continue;
            y = {y.x / yl, y.y / yl, y.z / yl};
            Vector3f x{1.0f, 0.0f, 0.0f};
            if (std::sqrt(y.x * y.x + y.z * y.z) >= 0.00001f) {
                x = {y.z * y.y, 0.0f, -y.y * y.x};
                const f32 xl = std::sqrt(x.x * x.x + x.z * x.z);
                x = {x.x / xl, 0.0f, x.z / xl};
            }
            const Vector3f z{x.y * y.z - x.z * y.y, x.z * y.x - x.x * y.z, x.x * y.y - x.y * y.x};
            Matrix44f r = Matrix44f::identity();
            r.data[0][0] = x.x, r.data[0][1] = x.y, r.data[0][2] = x.z;
            r.data[1][0] = y.x, r.data[1][1] = y.y, r.data[1][2] = y.z;
            r.data[2][0] = z.x, r.data[2][1] = z.y, r.data[2][2] = z.z;
            PendingBatch::D2rDecal d;
            d.layerIdx = pkt.layer.value;
            d.rendererIdx = pkt.rendererIndex;
            d.boxToSim = Matrix44f::scaling(extent) * r *
                         Matrix44f::translation({posF[p * 3 + 0], posF[p * 3 + 1], posF[p * 3 + 2]});
            const f32 threshold = lane(thresholdValue, i, 0.0f);
            d.fade = {std::clamp(lane(edge, i, 0.0f), 0.0f, 1.0f), threshold, lane(thresholdHardness, i, 0.0f),
                      threshold > 0.0f ? 1.0f : 0.0f};
            // The record's angle cut (0x1409AFF50): what lies there is kept
            // where cos(FadeOutAngle) < Y . n < cos(FadeInAngle), the angles in
            // degrees, both cosines in signed bytes; none when they match.
            const f32 cosIn = std::cos(lane(fadeIn, i, 0.0f) * 0.017453293f);
            const f32 cosOut = std::cos(lane(fadeOut, i, 0.0f) * 0.017453293f);
            const auto quantise = [](f32 c) {
                return static_cast<f32>(static_cast<i32>(std::clamp(c, -1.0f, 1.0f) * 127.0f)) * 0.007874f;
            };
            if (cosIn != cosOut)
                d.angle = {std::max(quantise(cosOut), -1.0f), std::max(quantise(cosIn), -1.0f), 1.0f, 0.0f};
            // Its emission: the intensity in tens of powers, 10^2 to 10^6, and
            // the focus times eight, each a byte.
            const f32 intensity = lane(emissiveIntensity, i, 0.0f);
            if (st->material.decalEmissive && intensity > 0.0f) {
                const f32 b = std::floor(std::clamp((std::log10(intensity) - 2.0f) * 0.25f, 0.0f, 1.0f) * 255.0f);
                const f32 focus = std::floor(std::clamp(lane(emissiveFocus, i, 0.0f) * 0.125f, 0.0f, 1.0f) * 255.0f);
                d.emissive = {std::pow(10.0f, b * 0.015686f + 2.0f), focus * 0.25098f, 0.0f, 0.0f};
            }
            pending_.d2rDecals.push_back(d);
        }
    }
}

void CornEffectsGfxBackend::SubmitTracked(std::span<const ::whiteout::cornflakes::RenderPacket> packets) {
    for (const auto& pkt : packets) {
        if (pkt.cls != ::whiteout::cornflakes::RendererClass::Mesh || pkt.particleCount == 0)
            continue;
        const D2rFxState* st = D2rState(pkt.layer.value, pkt.rendererIndex);
        if (!st || !st->material.trackedMesh || st->material.animated)
            continue;
        const auto self = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::SelfID)];
        const auto enabled = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Enabled)];
        const auto colors = pkt.slots[static_cast<size_t>(::whiteout::cornflakes::RenderSlot::Color)];
        const auto* ids = reinterpret_cast<const u64*>(self.data());
        const auto* on = reinterpret_cast<const f32*>(enabled.data());
        const auto* rgba = reinterpret_cast<const f32*>(colors.data());
        for (u32 p = 0; p < pkt.particleCount; ++p) {
            if (p >= self.size() / sizeof(u64) || ids[p] == 0)
                continue;
            if (p < enabled.size() / sizeof(f32) && on[p] == 0.0f)
                continue;
            PendingBatch::Tracked t;
            t.layerIdx = pkt.layer.value;
            t.rendererIdx = pkt.rendererIndex;
            f32 fade = 1.0f;
            const D2rFxStreams streams(pkt.named, st->material.physicalExposure);
            t.inputs = streams.Particle(p, fade);
            if (st->material.displacement)
                streams.Displacement(p, t.displaceST, t.displaceDistance);
            if (p < colors.size() / (4 * sizeof(f32))) {
                const Vector3f lin = D2rFxLinearColor({rgba[p * 4 + 0], rgba[p * 4 + 1], rgba[p * 4 + 2]});
                t.color = {lin.x, lin.y, lin.z, rgba[p * 4 + 3] * fade};
            } else {
                t.color.w = fade;
            }
            pending_.tracked.push_back(t);
            break;
        }
    }
}

void CornEffectsGfxBackend::shutdown(::whiteout::cornflakes::IssueBag& /*issues*/) {
    layerStates_.clear();
}

} // namespace whiteout::flakes::renderer::corn_effects

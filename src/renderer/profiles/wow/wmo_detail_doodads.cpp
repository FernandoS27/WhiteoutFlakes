#include "m2_material.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/core/render_detail.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/model/render_model.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "wmo_shading.h"
#include "wow_shadow.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace whiteout::flakes::renderer::profiles::wow {

using whiteout::flakes::renderer::model::GPUGeoset;
namespace wmo = ::whiteout::models::wow::wmo;

namespace {

Vector4f V4(const Vector3f& v, f32 w) {
    return {v.x, v.y, v.z, w};
}

Vector3f Unit(const Vector3f& v) {
    const f32 l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 0.0f ? Vector3f{v.x / l, v.y / l, v.z / l} : v;
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Format 19 and the instance (`PBNT2_iD`), in DetailVSInput's order: HLSL
// semantics bind by position off D3D.
bool DetailInputElements(const core::VertexLayoutCache& layouts, u32 layoutId,
                         std::array<gfx::InputElement, 8>& out) {
    const model::VertexAttribute* pos = nullptr;
    const model::VertexAttribute* uv[3] = {};
    for (const auto& a : layouts.Attributes(layoutId)) {
        if (a.semantic == core::VertexSemantic::Position && a.semanticIndex == 0)
            pos = &a;
        else if (a.semantic == core::VertexSemantic::TexCoord && a.semanticIndex < 3)
            uv[a.semanticIndex] = &a;
    }
    if (!pos || !uv[0] || !uv[1] || !uv[2] || uv[1]->offset != uv[0]->offset + 8)
        return false;
    using Inst = wmo::DetailDoodadInstance;
    out = {{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, uv[0]->offset, 0},
        {"TANGENT", 0, gfx::Format::R32G32_FLOAT, uv[2]->offset, 0},
        {"NORMAL", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, normal), 1},
        {"COLOR", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, color), 1},
        {"BINORMAL", 0, gfx::Format::R32G32B32_FLOAT, offsetof(Inst, position), 1},
        {"BLENDINDICES", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, axis), 1},
        {"BLENDWEIGHT", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, scale), 1},
    }};
    return true;
}

// The VS's upright correction (RE_DETAIL_DOODAD_DRAW §4.2): Aᵀ·Q·A, with A the
// placement's axes in world and Q the least rotation taking its local +Z to
// world +Z, so the grass stands upright in the world under a tilted WMO.
std::array<Vector4f, 3> DetailUpright(const Matrix44f& world) {
    std::array<Vector4f, 3> rows{Vector4f{1.0f, 0.0f, 0.0f, 0.0f}, Vector4f{0.0f, 1.0f, 0.0f, 0.0f},
                                 Vector4f{0.0f, 0.0f, 1.0f, 0.0f}};
    const std::array<Vector3f, 3> axis{Unit(whiteout::transform_normal({1.0f, 0.0f, 0.0f}, world)),
                                       Unit(whiteout::transform_normal({0.0f, 1.0f, 0.0f}, world)),
                                       Unit(whiteout::transform_normal({0.0f, 0.0f, 1.0f}, world))};
    const Vector3f& z = axis[2];
    const f32 a2 = z.y * z.y + z.x * z.x;
    // Also an upside-down placement: 12.1 makes no correction there either.
    if (a2 < 2.3841858e-7f)
        return rows;
    const f32 inv = 1.0f / std::sqrt(a2);
    const Vector3f k{z.y * inv, -z.x * inv, 0.0f};
    const f32 theta = std::acos(std::clamp(z.z, -1.0f, 1.0f));
    const f32 c = std::cos(theta);
    const f32 s = std::sin(theta);
    // Q·v by Rodrigues.
    const auto rotate = [&](const Vector3f& v) {
        const Vector3f kxv{k.y * v.z - k.z * v.y, k.z * v.x - k.x * v.z, k.x * v.y - k.y * v.x};
        const f32 kv = Dot(k, v) * (1.0f - c);
        return Vector3f{v.x * c + kxv.x * s + k.x * kv, v.y * c + kxv.y * s + k.y * kv,
                        v.z * c + kxv.z * s + k.z * kv};
    };
    f32 m[3][3];
    for (u32 j = 0; j < 3; ++j) {
        const Vector3f qa = rotate(axis[j]);
        for (u32 i = 0; i < 3; ++i)
            m[i][j] = Dot(axis[i], qa);
    }
    for (u32 i = 0; i < 3; ++i)
        rows[i] = {m[i][0], m[i][1], m[i][2], 0.0f};
    return rows;
}

// The distance from @p p to @p box, 0 inside.
f32 BoxDistance(const wmo::Box& box, const Vector3f& p) {
    const auto axisGap = [](f32 v, f32 lo, f32 hi) {
        return v < lo ? lo - v : (v > hi ? v - hi : 0.0f);
    };
    const f32 dx = axisGap(p.x, box.minimum.x, box.maximum.x);
    const f32 dy = axisGap(p.y, box.minimum.y, box.maximum.y);
    const f32 dz = axisGap(p.z, box.minimum.z, box.maximum.z);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

gfx::PipelineHandle WmoShading::GetOrBuildDetailPso(const DetailPsoKey& key) {
    if (auto it = detailPsos_.find(key); it != detailPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    std::array<gfx::InputElement, 8> elements;
    if (!gfxDev || vsDetail_ == gfx::ShaderHandle::Invalid ||
        psDetail_ == gfx::ShaderHandle::Invalid ||
        !DetailInputElements(rs_.Pipeline().VertexLayouts(), key.layoutId, elements))
        return gfx::PipelineHandle::Invalid;

    // Two states (RE_DETAIL_DOODAD_DRAW §2.3): Alpha with depth writes for the
    // lit modes, Add without for the additive one; never culled.
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsDetail_;
    desc.ps = psDetail_;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = key.instanceStride;
    desc.inputSlotPerInstance[1] = true;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = WmoBlendDesc(key.mode == 2 ? 3u : 2u);
    desc.depthStencil = M2DepthStencilFor(key.mode == 2 ? M2DepthRow::NoWrite : M2DepthRow::Write);
    desc.rasterizer = M2StateFor(M2Blend::Opaque, kM2TwoSided, false).raster;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    detailPsos_.emplace(key, pso);
    return pso;
}

void WmoShading::DrawDetailDoodads(const render_detail::DrawItem& item,
                                   const core::PassContext& ctx, const WmoSurface& surf,
                                   const GPUGeoset& geo) {
    if (ctx.pass == core::PassSlot::Normals || geo.instanceVb == gfx::BufferHandle::Invalid ||
        geo.instanceCount == 0 || !item.view->textures)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    const WmoSurfaceTable* table = TableOf(*item.view);
    if (!cmd || !table || detailCb_ == gfx::BufferHandle::Invalid)
        return;
    // Texture 0 must be in (`CWorldViewCull_GatherGroupDetailDoodads`).
    const gfx::TextureHandle tex0 = surf.detailTextures[0] >= 0
                                        ? item.view->textures->Get(surf.detailTextures[0])
                                        : gfx::TextureHandle::Invalid;
    if (tex0 == gfx::TextureHandle::Invalid)
        return;

    // The model's distance, d = clamp(fade·radius·dist, 40, dist) yards, faded
    // from 0.8d (`CDetailDoodadModel_CheckReady`), against the group's box.
    const RenderSettings::WowGroundEffect& ground = rs_.Settings().GetWowGroundEffect();
    const f32 v = (static_cast<f32>(ground.fade) * 0.0099999998f * surf.detailRadius) * ground.dist;
    const f32 d = v >= 40.0f ? std::min(v, ground.dist) : 40.0f;
    const f32 k = 1.0f / (d - d * 0.80000001f);
    const Matrix44f& world = item.view->worldTransform;
    const f32 unitsPerYard = UnitsPerYard();
    const Vector3f xAxis = whiteout::transform_normal({1.0f, 0.0f, 0.0f}, world);
    const f32 placementScale = std::sqrt(Dot(xAxis, xAxis)) / unitsPerYard;
    const Vector3f eye = whiteout::transform_point(ctx.cameraPos, Matrix44f::inverse(world));
    if (BoxDistance(surf.detailBounds, eye) * placementScale >= d)
        return;
    // The first n of the (id, hash) order: density/256 of them at the
    // placement's scale over the detail scale (end of `DetailDoodad_DrawBatches`).
    const f32 s = placementScale / surf.detailScale;
    const f32 share = (static_cast<f32>(std::min(ground.density, 256u)) * 0.00390625f) * (s * s);
    const u32 n = std::min(
        geo.instanceCount,
        static_cast<u32>(static_cast<i32>(static_cast<f64>(share) *
                                          static_cast<f64>(static_cast<i32>(geo.instanceCount)))));
    if (n == 0)
        return;

    DetailPsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.instanceStride = geo.instanceStride;
    key.mode = surf.detailMode;
    const gfx::PipelineHandle pso = GetOrBuildDetailPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const bool ramp = surf.detailRamp[0] >= 0 || surf.detailRamp[1] >= 0;
    const u32 shadowMode = rs_.Settings().GetWowShadows().mode;
    const RenderSettings::WowZonePlace& place = rs_.Settings().GetWowZonePlace();
    const WowCloudBlock clouds =
        WowBuildCloudBlock(rs_.Scene().WowZoneState().clouds, shadowMode, ctx.view, unitsPerYard,
                           {place.x, place.y}, [this](const WowCloudLayer& c) {
                               return c.texture != assets::AssetManager::kInvalidSlot &&
                                      rs_.Assets().Loaded(c.texture);
                           });
    if (auto* c = static_cast<DetailCb*>(gfxDev->MapBuffer(detailCb_))) {
        *c = DetailCb{};
        c->world = world.transpose();
        const auto upright = surf.detailUpright
                                 ? DetailUpright(world)
                                 : std::array<Vector4f, 3>{Vector4f{1.0f, 0.0f, 0.0f, 0.0f},
                                                           Vector4f{0.0f, 1.0f, 0.0f, 0.0f},
                                                           Vector4f{0.0f, 0.0f, 1.0f, 0.0f}};
        for (u32 r = 0; r < 3; ++r)
            c->upright[r] = upright[r];
        c->params = {1.0f / placementScale, static_cast<f32>(surf.detailMode), ramp ? 1.0f : 0.0f,
                     passShadows_ ? 1.0f : 0.0f};
        // No player: speed 1, no push; the pusher far off keeps its direction finite.
        c->wind = {rs_.Scene().WowZoneState().detailWindPhase, 1.0f, 0.0f, 2.0f};
        c->pusher = {1.0e6f, 1.0e6f, 0.0f, 0.0f};
        c->fade = {-k, k * d, 0.0f, 0.0f};
        c->ramp = {surf.detailRampScaleBias.x, surf.detailRampScaleBias.y, 0.0f, 0.0f};
        // An exterior group lights by the zone; an interior one by the
        // placement's ambients and the instance colour along a fixed direction
        // (`WorldRender_SetLightingConstants`).
        if (surf.detailExterior) {
            const ModeColors zone = ColorsFor(WmoLightMode::Exterior, *table);
            c->light.sky = V4(zone.sky, 0.0f);
            c->light.horizon = V4(zone.horizon, 0.0f);
            c->light.ground = V4(zone.ground, 0.0f);
            c->light.direction = V4(passSun_.direction, 0.0f);
            c->light.position = V4(passSun_.position, 0.0f);
            c->light.attenuation = passSun_.attenuation;
            c->light.diffuse = V4(zone.direct, 1.0f);
        } else {
            const auto& amb = table->Ambient();
            c->light.sky = V4(amb[0], 0.0f);
            c->light.horizon = V4(amb[1], 0.0f);
            c->light.ground = V4(amb[2], 0.0f);
            c->light.direction = {-0.30822f, -0.30822f, -0.89999998f, 0.0f};
        }
        const bool clusters = rs_.Settings().M2ModelLights();
        c->source = {surf.detailExterior ? 1.0f : 3.0f, clusters ? 1.0f : 0.0f,
                     surf.detailExterior && shadowMode >= 2 ? 1.0f : 0.0f, 0.0f};
        for (u32 r = 0; r < 5; ++r)
            c->cloud[r] = clouds.row[r];
        gfxDev->UnmapBuffer(detailCb_);
    }

    const auto& defaults = rs_.Textures().GetDefaults();
    const auto texture = [&](i32 id, gfx::TextureHandle fallback) {
        const gfx::TextureHandle h =
            id >= 0 ? item.view->textures->Get(id) : gfx::TextureHandle::Invalid;
        return h != gfx::TextureHandle::Invalid ? h : fallback;
    };
    const gfx::SamplerHandle wrap = rs_.Samplers().WrapVariant(assets::kSamplerWrapBitsMask);
    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindVertexBuffer(1, geo.instanceVb, geo.instanceStride);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, detailCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, detailCb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, tex0);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2,
                            texture(surf.detailTextures[1], defaults.White));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 3,
                            texture(surf.detailRamp[0], defaults.White));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 4,
                            texture(surf.detailRamp[1], defaults.White));
    for (u32 i = 0; i < 3; ++i) {
        const gfx::TextureHandle cloud =
            clouds.layer[i] ? rs_.Assets().TextureOf(clouds.layer[i]->texture) : defaults.Black;
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 5 + i, cloud);
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 11,
                            passShadowCascades_ != gfx::TextureHandle::Invalid ? passShadowCascades_
                                                                               : defaults.White);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, wrap);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1, rs_.Samplers().LinearWrap());
    cmd->BindSampler(gfx::ShaderStage::Pixel, 2, wrap);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 3, rs_.Samplers().WrapVariant(0u));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 5, rs_.Samplers().ShadowComparison());
    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw t;
        t.shadingModel = static_cast<u8>(debug::TraceShadingModel::WmoUber);
        t.blendClass = static_cast<u8>(item.key.blend);
        t.streamMask = debug::kStreamBase;
        t.surface = static_cast<i32>(item.key.surface);
        t.filterMode = 2;
        t.psoKey = debug::TracePsoKey({.psPermute = 2u + 8u * surf.detailMode + (ramp ? 24u : 0u),
                                       .vertexLayout = key.layoutId,
                                       .extraRtvCount = key.extraRtvCount});
        t.texIds[0] = surf.detailTextures[0];
        t.texIds[1] = surf.detailTextures[1];
        debug::RecordUnlitDraw(t, *item.view, geo, ctx);
    }
    cmd->DrawIndexedInstanced(static_cast<u32>(geo.indexCount), n);
}

} // namespace whiteout::flakes::renderer::profiles::wow

#include "m2_shading.h"
#include "m2_decal.h"
#include "m2_sort.h"
#include "wow_shadow.h"

#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/core/render_detail.h"
#include "renderer/core/render_profile.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#include "renderer/model/render_model.h"
#include "renderer/physics/ground_plane.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/types.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstddef>

namespace whiteout::flakes::renderer::profiles::wow {

using whiteout::flakes::renderer::model::GPUGeoset;

namespace {

// The texture-transform matrix for one unit, from the actor's per-frame palette.
//
// The palette entry is the 2x4 affine `M2ModelAdapter::EvaluateTextureTransforms`
// wrote (`u' = row0.x*u + row0.y*v + row0.w`, likewise row1 for v). Widening it
// to a 4x4 loses nothing: the shader feeds (u, v, 0, 1) and reads .xy back, so
// the row and column this fills with identity can never reach the output.
Matrix44f TexMatrixFor(const render_detail::RenderableView& view, i32 transformId) {
    Matrix44f m = Matrix44f::identity();
    if (transformId < 0 || !view.texAnimPalette ||
        static_cast<usize>(transformId) >= view.texAnimPalette->size())
        return m;
    const auto& e = (*view.texAnimPalette)[static_cast<usize>(transformId)];
    m.data[0][0] = e.row0[0];
    m.data[0][1] = e.row1[0];
    m.data[1][0] = e.row0[1];
    m.data[1][1] = e.row1[1];
    m.data[3][0] = e.row0[3];
    m.data[3][1] = e.row1[3];
    return m;
}

// The animated half of a surface, or null when the actor's source animates
// nothing (or fewer surfaces than the table holds) — in which case the caller
// keeps the table's bind-pose constant.
const model::RenderModel::SurfaceAnim* SurfaceAnimFor(const render_detail::RenderableView& view,
                                                      u32 surface) {
    if (!view.surfaceAnim || surface >= view.surfaceAnim->size())
        return nullptr;
    return &(*view.surfaceAnim)[surface];
}

// `element.alpha = batch.color.alpha * batch.textureWeight * model.alpha`. The
// first two are the animated surface state (the table's constants until one
// lands); the model's is the actor's visibility times the geoset's alpha.
f32 ElementAlpha(const M2Surface& surf, const model::RenderModel::SurfaceAnim* anim,
                 const render_detail::RenderableView& view, const GPUGeoset& geo) {
    const f32 base = anim ? anim->alpha : surf.elementAlpha;
    return base * ModelAlpha(view, geo);
}

// Built from the buffer's own description rather than hardcoded, but not
// through Subset: the two UV sets bind as ONE float4 element, which no
// per-semantic subset can express. They are 16 contiguous bytes in the
// record, and merging them is what keeps every declared semantic index at
// zero — see m2_combiners.slang's VSInput for why a non-zero one cannot
// survive this toolchain.
//
// Order is load-bearing beyond D3D's name matching: Vulkan, WebGPU and
// Metal derive a non-ATTR semantic's shader location from its position in
// this array, so it has to match VSInput's field order. False for a buffer
// missing any of these, or with its UV sets apart: better no draw than one
// sampling undefined attributes.
//
// Slot 1 is the bone stream — a `BoneVertex`, the same 8-byte record every
// skinned WC3 geoset uploads, so the two share PackBoneVertex and the
// palette CB layout. Always present: M2ModelAdapter emits weights for every
// submesh (synthesising a single identity bone if a model somehow has
// none), which is what lets the sixteen vertex shaders skin
// unconditionally instead of doubling into skinned/unskinned permutations.
bool M2InputElements(const core::VertexLayoutCache& layouts, u32 layoutId,
                     std::array<gfx::InputElement, 5>& out) {
    const model::VertexAttribute* pos = nullptr;
    const model::VertexAttribute* nrm = nullptr;
    const model::VertexAttribute* uv0 = nullptr;
    const model::VertexAttribute* uv1 = nullptr;
    for (const auto& a : layouts.Attributes(layoutId)) {
        if (a.semantic == core::VertexSemantic::Position && a.semanticIndex == 0)
            pos = &a;
        else if (a.semantic == core::VertexSemantic::Normal && a.semanticIndex == 0)
            nrm = &a;
        else if (a.semantic == core::VertexSemantic::TexCoord && a.semanticIndex == 0)
            uv0 = &a;
        else if (a.semantic == core::VertexSemantic::TexCoord && a.semanticIndex == 1)
            uv1 = &a;
    }
    if (!pos || !nrm || !uv0 || !uv1)
        return false;
    if (uv0->format != gfx::Format::R32G32_FLOAT || uv1->format != gfx::Format::R32G32_FLOAT ||
        uv1->offset != uv0->offset + 8)
        return false;
    out = {{
        {"POSITION", 0, pos->format, pos->offset, 0},
        {"NORMAL", 0, nrm->format, nrm->offset, 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, uv0->offset, 0},
        {"BLENDWEIGHT", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(BoneVertex, weights), 1},
        {"BLENDINDICES", 0, gfx::Format::R8G8B8A8_UINT, offsetof(BoneVertex, indices), 1},
    }};
    return true;
}

} // namespace

f32 ModelAlpha(const render_detail::RenderableView& view, const GPUGeoset& geo) {
    return view.parentVisibility * geo.geosetAlpha * view.renderState.alpha2;
}

M2CombinerShading::~M2CombinerShading() {
    // Nothing here: every handle belongs to a device RenderPipeline destroys
    // first. ReleaseGpu is the ordered teardown.
}

void M2CombinerShading::Init() {
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return; // before InitDevice; IsAvailable stays false
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    const gfx::GfxApi api = gfxDev->GetApi();
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                  const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
        switch (api) {
        case gfx::GfxApi::Vulkan:
            return gfxDev->CreateShader(stage, spv, spvN);
        case gfx::GfxApi::WebGPU:
            return gfxDev->CreateShader(stage, wgsl, wgslN);
        case gfx::GfxApi::Metal:
            return gfxDev->CreateShader(stage, mtl, mtlN);
        default:
            return gfxDev->CreateShader(stage, dxbc, dxbcN);
        }
    };
#define WDX_M2_BLOB(name)                                                                          \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)

    usize k = 0;
    usize p = 0;

    // Vertex, in M2VertexShader order.
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_Env));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T2));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_Env));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_Env_T1));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_Env_Env));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_Env_T1));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T1));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T1_T1));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_EdgeFade_T1));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T2));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_Env_T2));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_EdgeFade_T1_T2));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T1_T1_T2));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_EdgeFade_Env));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T2_T1));
    // 12.1's vertex shaders 14 (Diffuse_T1_T2_T3) and 15. The remap sends 15
    // outside the Diffuse_ family, to a shader not pinned, so it borrows 14. Rows
    // 30 and 31 are the only callers and nothing in the corpus selects them.
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T2_T3));
    vs_[k++] = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Diffuse_T1_T2_T3));

    // Pixel, in M2PixelShader order.
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2x));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2xNA));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Opaque));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Mod));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Mod2x));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Add));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Mod2xNA));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_AddNA));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Opaque));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2xNA_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_AddAlpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_AddAlpha_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2xNA_Alpha_Add));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_AddAlpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_AddAlpha_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Alpha_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2xNA_Alpha_3s));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_AddAlpha_Wgt));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Add_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_ModNA_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_AddAlpha_Wgt));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod_Add_Wgt));
    ps_[p++] =
        mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Dual_Crossfade));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Mod2xNA_Alpha_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Masked_Dual_Crossfade));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Opaque_Alpha));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Guild));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Guild_NoBorder));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Guild_Opaque));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Depth));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Illum));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Mod_Mod_Const));
    ps_[p++] = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Combiners_Mod_Mod_Depth));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Debug));
    psNormal_ = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Normal));
    psPrepassOpaque_ = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_PrepassOpaque));
    vsShadow_ = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2Vs_Shadow));
    psShadow_ = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2Ps_Shadow));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2OverlayVS));
    vsDecal_ = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2DecalVS));
    psDecal_ = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2DecalPS));
    vsProjected_ = mk(gfx::ShaderStage::Vertex, WDX_M2_BLOB(M2ProjectedVS));
    psProjected_ = mk(gfx::ShaderStage::Pixel, WDX_M2_BLOB(M2ProjectedPS));
#undef WDX_M2_BLOB

    // One map per draw, so the Vulkan CB ring needs room for a busy frame —
    // the same slot count the other per-draw constant buffers use.
    constexpr u32 kCbRingSlots = 4096;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M2DrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    debugCb_ = gfxDev->CreateBuffer({
        .size = sizeof(core::DebugViewCbData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    decalCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M2DecalCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    projectedCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M2ProjectedCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Written once per pass — the light is fixed and the eye moves once per
    // frame — so this needs no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M2PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    shadowPassCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M2PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 2 * (kWowMaxCascades + 1),
    });
}

void M2CombinerShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    psos_.clear();
    for (auto& [key, pso] : decalPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    decalPsos_.clear();
    for (auto& [key, pso] : projectedPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    projectedPsos_.clear();
    for (auto& [key, pso] : shadowPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    shadowPsos_.clear();
    for (gfx::BufferHandle* b : {&decalCb_, &projectedCb_, &shadowPassCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    vsDecal_ = gfx::ShaderHandle::Invalid;
    psDecal_ = gfx::ShaderHandle::Invalid;
    vsProjected_ = gfx::ShaderHandle::Invalid;
    psProjected_ = gfx::ShaderHandle::Invalid;
    if (passCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(passCb_);
    if (drawCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(drawCb_);
    if (debugCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(debugCb_);
    debugCb_ = gfx::BufferHandle::Invalid;
    psDebug_ = gfx::ShaderHandle::Invalid;
    psNormal_ = gfx::ShaderHandle::Invalid;
    psPrepassOpaque_ = gfx::ShaderHandle::Invalid;
    vsShadow_ = gfx::ShaderHandle::Invalid;
    psShadow_ = gfx::ShaderHandle::Invalid;
    passCb_ = gfx::BufferHandle::Invalid;
    drawCb_ = gfx::BufferHandle::Invalid;
    vs_.fill(gfx::ShaderHandle::Invalid);
    ps_.fill(gfx::ShaderHandle::Invalid);
    initTried_ = false;
}

bool M2CombinerShading::IsAvailable() const {
    // The first of each is enough: all 51 are created in one pass, so a partial
    // set means the shader build itself failed.
    return vs_[0] != gfx::ShaderHandle::Invalid && ps_[0] != gfx::ShaderHandle::Invalid &&
           passCb_ != gfx::BufferHandle::Invalid && drawCb_ != gfx::BufferHandle::Invalid;
}

const M2SurfaceTable* M2CombinerShading::TableOf(const render_detail::RenderableView& view) {
    if (!view.surfaceTable || view.surfaceTable->Product() != core::ProductId::Wow)
        return nullptr;
    return static_cast<const M2SurfaceTable*>(view.surfaceTable);
}

gfx::PipelineHandle M2CombinerShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    std::array<gfx::InputElement, 5> elements;
    if (!M2InputElements(rs_.Pipeline().VertexLayouts(), key.layoutId, elements))
        return gfx::PipelineHandle::Invalid;

    const M2DrawState state =
        M2StateFor(static_cast<M2Blend>(key.blend), key.materialFlags, key.mirrored);

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs_[key.vsIndex];
    desc.ps = key.debug ? psDebug_ : ps_[key.psIndex];
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    // The declared elements stop short of the record's end, so the true stride
    // has to be stated or the backends that bake it into the PSO walk the
    // buffer wrong.
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = state.blend;
    desc.depthStencil = M2DepthStencilFor(static_cast<M2DepthRow>(key.depthRow));
    // The prepass, unblended: an opaque batch runs Model2PrepassOpaque, an
    // alpha-keyed one its combiner's prepass permutation.
    if (key.normals) {
        const gfx::ShaderHandle ps =
            static_cast<M2Blend>(key.blend) == M2Blend::Opaque ? psPrepassOpaque_ : psNormal_;
        if (ps == gfx::ShaderHandle::Invalid)
            return gfx::PipelineHandle::Invalid;
        desc.ps = ps;
        desc.blend = gfx::BlendDesc{};
    }
    desc.rasterizer = state.raster;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

gfx::PipelineHandle M2CombinerShading::GetOrBuildShadowPso(const ShadowPsoKey& key) {
    if (auto it = shadowPsos_.find(key); it != shadowPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    std::array<gfx::InputElement, 5> elements;
    if (!gfxDev || vsShadow_ == gfx::ShaderHandle::Invalid || psShadow_ == gfx::ShaderHandle::Invalid ||
        !M2InputElements(rs_.Pipeline().VertexLayouts(), key.layoutId, elements))
        return gfx::PipelineHandle::Invalid;

    // Depth alone, LEQUAL with write and unclipped, no bias (M2_FLAGS_RE.md §5.1h).
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsShadow_;
    desc.ps = psShadow_;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend.colorWrite = false;
    desc.blend.alphaWrite = false;
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = true;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = static_cast<gfx::CullMode>(key.cull);
    desc.rasterizer.frontCCW = true;
    desc.rasterizer.depthClip = false;
    desc.rtvFormat = gfx::Format::Unknown;
    desc.dsvFormat = gfx::Format::D32_FLOAT;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    shadowPsos_.emplace(key, pso);
    return pso;
}

void M2CombinerShading::DrawShadowCasters(const render_detail::CollectedDrawLists& lists,
                                          const Matrix44f& lightView, const WowCascade& cascade) {
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd || !IsAvailable() || shadowPassCb_ == gfx::BufferHandle::Invalid)
        return;
    if (auto* c = static_cast<M2PassCb*>(gfxDev->MapBuffer(shadowPassCb_))) {
        *c = M2PassCb{};
        c->view = lightView.transpose();
        c->projection = cascade.projection.transpose();
        gfxDev->UnmapBuffer(shadowPassCb_);
    }

    // Each `.m2` view once, with the geosets it draws this frame: a unit casts
    // only the sections its geoset visibility shows.
    std::map<const render_detail::RenderableView*, std::vector<i32>> drawn;
    for (const auto* list : {&lists.lists.opaque, &lists.lists.transparent}) {
        for (const auto& item : *list) {
            if (item.key.model == core::ShadingModelId::M2Combiners && item.view && item.geoIdx >= 0)
                drawn[item.view].push_back(item.geoIdx);
        }
    }

    const auto& defaults = rs_.Textures().GetDefaults();
    for (const auto& [viewPtr, geos] : drawn) {
        const render_detail::RenderableView& view = *viewPtr;
        const M2SurfaceTable* table = TableOf(view);
        if (!table || !table->CastsShadows() || !view.geosets)
            continue;
        if (view.model && view.model->hasCasterBox &&
            !WowCascadeTouches(cascade, view.model->casterMin, view.model->casterMax))
            continue;
        // model+932 and the fade F = model+936 · model+880; the entity's own
        // shadow fade is 1 near the area of interest, which every viewer actor is.
        const f32 modelAlpha = view.parentVisibility * view.renderState.alpha2;
        const f32 fade = view.renderState.fade;
        if (modelAlpha < 0.001f || fade < 0.001f)
            continue;
        const bool fading = WowCasterFading(fade);

        for (const M2ShadowCaster& caster : table->ShadowCasters()) {
            const i32 geosetId = static_cast<i32>(caster.lod) * kM2LodGeosetStride + caster.section;
            i32 geoIdx = -1;
            for (const i32 g : geos) {
                if ((*view.geosets)[static_cast<usize>(g)].geosetId == geosetId) {
                    geoIdx = g;
                    break;
                }
            }
            if (geoIdx < 0)
                continue;
            const GPUGeoset& geo = (*view.geosets)[static_cast<usize>(geoIdx)];

            // The colour batch's animated colour alpha and weight, or its constants.
            const M2Surface* surf = caster.surface >= 0 ? table->Surface(static_cast<u32>(caster.surface))
                                                        : nullptr;
            const auto* anim = surf ? SurfaceAnimFor(view, static_cast<u32>(caster.surface)) : nullptr;
            const f32 batchAlpha = anim ? anim->alpha : (surf ? surf->elementAlpha : 1.0f);
            if (!WowCasterCasts(modelAlpha * batchAlpha, caster.flags2))
                continue;

            gfx::BufferHandle paletteCb = geo.bonePaletteCb;
            if (view.skinning && view.skinning->UsesPerActorPalette())
                paletteCb = view.skinning->ActorPaletteCb();
            if (geo.boneVb == gfx::BufferHandle::Invalid || paletteCb == gfx::BufferHandle::Invalid)
                continue;

            const ShadowPsoKey key{geo.layoutId, geo.baseStride,
                                   static_cast<u8>(WowCasterCull(caster.flags2, view.mirrored))};
            const gfx::PipelineHandle pso = GetOrBuildShadowPso(key);
            if (pso == gfx::PipelineHandle::Invalid)
                continue;

            const bool alphaTest = WowCasterAlphaTest(caster.flags2);
            if (auto* c = static_cast<M2DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
                *c = M2DrawCb{};
                c->world = view.worldTransform.transpose();
                c->params = {fade, alphaTest ? 1.0f : 0.0f, fading ? 1.0f : 0.0f, 0.0f};
                c->vertexMode = {static_cast<f32>(caster.windMode), 0.0f, 0.0f, 0.0f};
                gfxDev->UnmapBuffer(drawCb_);
            }

            cmd->BindPipeline(pso);
            cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
            cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
            cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, shadowPassCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, shadowPassCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
            // The caster's texture, wrapped by its own flags; every unit bound for
            // the reason Draw gives.
            gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
            u32 wrap = assets::kSamplerWrapBitsMask;
            if (caster.textureId >= 0 && view.textures) {
                tex = view.textures->Get(caster.textureId);
                if (tex != gfx::TextureHandle::Invalid)
                    wrap = view.textures->WrapFlags(caster.textureId) & assets::kSamplerWrapBitsMask;
            }
            for (u32 u = 0; u < kM2MaxTextureUnits + 2; ++u) {
                const gfx::TextureHandle t =
                    (u == 0 && tex != gfx::TextureHandle::Invalid) ? tex : defaults.White;
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, u, t);
                if (u < kM2MaxTextureUnits)
                    cmd->BindSampler(gfx::ShaderStage::Pixel, u,
                                     rs_.Samplers().WrapVariant(u == 0 ? wrap : assets::kSamplerWrapBitsMask));
            }
            cmd->DrawIndexed(geo.indexCount);
        }
    }
}

gfx::PipelineHandle M2CombinerShading::GetOrBuildDecalPso(const DecalPsoKey& key) {
    if (auto it = decalPsos_.find(key); it != decalPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || vsDecal_ == gfx::ShaderHandle::Invalid || psDecal_ == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;

    // The box's back faces, no depth test, and the stencil choosing receivers.
    const M2DecalStencil stencil = M2DecalStencilFor(key.paintsModels);
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsDecal_;
    desc.ps = psDecal_;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = M2BlendDesc(static_cast<M2Blend>(key.blend));
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.depthStencil.stencilTest = true;
    desc.depthStencil.stencilReadMask = stencil.readMask;
    desc.depthStencil.stencilWriteMask = 0;
    desc.depthStencil.stencilCompare = stencil.compare;
    desc.rasterizer.cull = gfx::CullMode::Front;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    desc.extraColorWrite = false;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    decalPsos_.emplace(key, pso);
    return pso;
}

void M2CombinerShading::DrawDecal(const render_detail::DrawItem& item, const M2Surface& surf,
                                  const M2SurfaceTable& table, const GPUGeoset& geo,
                                  const core::PassContext& ctx) {
    // No copy, no decal: 12.1's pass exists only while there is one.
    if (!surf.projectorValid || passDepthCopy_ == gfx::TextureHandle::Invalid ||
        decalCb_ == gfx::BufferHandle::Invalid || !item.view->model)
        return;
    const render_detail::RenderableView& view = *item.view;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev->GetImmediateContext();

    // The record's colour and alpha each frame (`sub_141911570`); an alpha
    // byte of 0 skips the decal.
    const auto* anim = SurfaceAnimFor(view, item.key.surface);
    const f32 A =
        std::clamp(ElementAlpha(surf, anim, view, geo) * view.renderState.fade, 0.0f, 1.0f);
    if (static_cast<u32>(A * 255.0f) == 0)
        return;
    const Vector3f track = anim ? anim->color : surf.elementColor;
    const model::ModelRenderState& rs = view.renderState;
    const Vector3f rgb{std::clamp(rs.diffuse.x * track.x + rs.emissive.x, 0.0f, 1.0f),
                       std::clamp(rs.diffuse.y * track.y + rs.emissive.y, 0.0f, 1.0f),
                       std::clamp(rs.diffuse.z * track.z + rs.emissive.z, 0.0f, 1.0f)};

    // The box from the first four vertices as skinned this frame, and the map
    // from three of them about the camera, in yards.
    std::span<const Matrix44f> nodes;
    if (view.skinning)
        nodes = view.skinning->NodeMatrices();
    std::array<Vector3f, 4> pm;
    for (u32 i = 0; i < 4; ++i)
        pm[i] = SkinM2DecalVertex(surf.projector[i], nodes);
    const M2DecalBox box = BuildM2DecalBox(pm, view.projectionPad);

    const f32 s = view.worldScale > 0.0f ? view.worldScale : 1.0f;
    std::array<Vector3f, 3> rel;
    std::array<Vector2f, 3> uv;
    for (u32 i = 0; i < 3; ++i) {
        const Vector3f w = whiteout::transform_point(pm[i], view.worldTransform);
        rel[i] = {(w.x - passCameraPos_.x) / s, (w.y - passCameraPos_.y) / s,
                  (w.z - passCameraPos_.z) / s};
        uv[i] = surf.projector[i].uv;
    }
    auto& kept = view.model->decalPlanes;
    if (kept.size() <= item.key.surface)
        kept.resize(std::max<usize>(table.Count(), item.key.surface + 1),
                    {Vector4f{0.0f, 0.0f, 0.0f, 0.0f}, Vector4f{0.0f, 0.0f, 0.0f, 0.0f}});
    M2DecalPlanes planes{kept[item.key.surface][0], kept[item.key.surface][1]};
    SolveM2DecalPlanes(rel, uv, passCameraPos_, s, planes);
    kept[item.key.surface] = {planes.u, planes.v};

    DecalPsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    const M2Blend blend = M2DecalBlend(surf.blend);
    key.blend = static_cast<u8>(blend);
    key.paintsModels = table.DecalsPaintModels();
    const gfx::PipelineHandle pso = GetOrBuildDecalPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // Lit unless the material says otherwise, for the blends 12.1 lights.
    const bool lit = (surf.materialFlags & kM2Unlit) == 0 && surf.blend != M2Blend::Mod &&
                     surf.blend != M2Blend::Mod2x;
    if (auto* c = static_cast<M2DecalCb*>(gfxDev->MapBuffer(decalCb_))) {
        Matrix44f local = Matrix44f::identity();
        local.data[0][0] = box.rasterSize.x;
        local.data[1][1] = box.rasterSize.y;
        local.data[2][2] = box.rasterSize.z;
        local.data[3][0] = box.rasterCentre.x;
        local.data[3][1] = box.rasterCentre.y;
        local.data[3][2] = box.rasterCentre.z;
        const Matrix44f viewProj = passView_ * passProj_;
        c->boxToWorld = (local * view.worldTransform).transpose();
        c->viewProj = viewProj.transpose();
        c->invViewProj = Matrix44f::inverse(viewProj).transpose();
        c->worldToModel = Matrix44f::inverse(view.worldTransform).transpose();
        c->texMtx0 = TexMatrixFor(view, surf.transformId[0]).transpose();
        c->texMtx1 = TexMatrixFor(view, surf.transformId[1]).transpose();
        c->viewToWorld = Matrix44f::inverse(passView_).transpose();
        c->cameraPos = {passCameraPos_.x, passCameraPos_.y, passCameraPos_.z, 0.0f};
        c->viewAxis = DepthCopyViewAxis(passView_, passProj_, passCameraPos_);
        const f32 w = static_cast<f32>(std::max(ctx.viewportWidth, 1));
        const f32 h = static_cast<f32>(std::max(ctx.viewportHeight, 1));
        c->viewport = {w, h, 1.0f / w, 1.0f / h};
        c->clipSize = {box.clipSize.x, box.clipSize.y, box.clipSize.z, 0.0f};
        c->planeU = planes.u;
        c->planeV = planes.v;
        c->color = {rgb.x, rgb.y, rgb.z, A};
        // The texture product's gain is the texture count, 4 for three.
        const f32 gain = surf.textureCount >= 3 ? 4.0f : static_cast<f32>(surf.textureCount);
        c->params = {gain, blend == M2Blend::Add ? 1.0f : 0.0f, lit ? 1.0f : 0.0f, 0.0f};
        // The world's CM2Lighting: the zone's sun, no model's ambient.
        c->light = LightBlockFor(passLighting_, {0.0f, 0.0f, 0.0f});
        c->fogMode =
            M2DecalFog(blend, WowFogStrength(rs_.Scene().WowZoneLight().fog, table.AfraFogScale()));
        c->fog = FogFor(ctx);
        gfxDev->UnmapBuffer(decalCb_);
    }

    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, decalCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, decalCb_);
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 u = 0; u < 3; ++u) {
        gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
        u32 wrap = assets::kSamplerWrapBitsMask;
        if (u < surf.textureCount && surf.textureId[u] >= 0 && view.textures) {
            tex = view.textures->Get(surf.textureId[u]);
            if (tex != gfx::TextureHandle::Invalid)
                wrap = view.textures->WrapFlags(surf.textureId[u]) & assets::kSamplerWrapBitsMask;
        }
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, u,
                                tex != gfx::TextureHandle::Invalid ? tex : defaults.White);
        cmd->BindSampler(gfx::ShaderStage::Pixel, u, rs_.Samplers().WrapVariant(wrap));
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 3, passDepthCopy_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 4,
                            passNormals_ != gfx::TextureHandle::Invalid ? passNormals_
                                                                        : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 5, LightBufferOrBlack());
    cmd->SetStencilRef(M2DecalStencilFor(key.paintsModels).ref);

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M2Decal);
        d.blendClass = key.blend;
        d.streamMask = debug::kStreamBase;
        d.matFlags = surf.materialFlags;
        d.filterMode = static_cast<i32>(surf.blend);
        d.texAnimId = surf.transformId[0];
        d.psoKey = debug::TracePsoKey({.psPermute = key.paintsModels ? 1u : 0u,
                                       .matAlpha = key.blend,
                                       .disables = surf.materialFlags});
        for (u32 u = 0; u < 3 && u < debug::kTraceTexSlots; ++u)
            d.texIds[u] = surf.textureId[u];
        debug::RecordUnlitDraw(d, view, geo, ctx);
    }
    cmd->Draw(36, 0);
    // Its stencil read must not leak into the next pass's plain draws.
    cmd->SetStencilRef(0);
}

gfx::PipelineHandle M2CombinerShading::GetOrBuildProjectedPso(const ProjectedPsoKey& key) {
    if (auto it = projectedPsos_.find(key); it != projectedPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || vsProjected_ == gfx::ShaderHandle::Invalid ||
        psProjected_ == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;

    // The batch's own material state, drawn over the receiver.
    const M2DrawState state = M2StateFor(static_cast<M2Blend>(key.blend), key.materialFlags);
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsProjected_;
    desc.ps = psProjected_;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = state.blend;
    desc.depthStencil = state.depth;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    desc.extraColorWrite = false;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    projectedPsos_.emplace(key, pso);
    return pso;
}

void M2CombinerShading::DrawProjected(const render_detail::DrawItem& item, const M2Surface& surf,
                                      const GPUGeoset& geo, const core::PassContext& ctx) {
    // The ground is the grid's, and like the terrain it stands for it is
    // there only when shown and seen only from above.
    const render_detail::RenderableView& view = *item.view;
    const f32 s = view.worldScale > 0.0f ? view.worldScale : 1.0f;
    const f32 groundZ = physics::kGroundZ * s;
    if (!surf.projectorValid || !view.model || projectedCb_ == gfx::BufferHandle::Invalid ||
        !rs_.Settings().ShowGrid() || passCameraPos_.z <= groundZ)
        return;
    const M2ProjectedProgram program =
        M2ProjectedProgramFor(surf.textureCount, surf.blend, surf.materialFlags);
    if (program.kind == M2ProjectedKind::None)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev->GetImmediateContext();

    // The projector over the section as skinned this frame, in yards.
    std::span<const Matrix44f> nodes;
    if (view.skinning)
        nodes = view.skinning->NodeMatrices();
    std::vector<Vector3f> points(surf.projectorHull.size());
    for (usize i = 0; i < points.size(); ++i) {
        const Vector3f w = whiteout::transform_point(SkinM2DecalVertex(surf.projectorHull[i], nodes),
                                                     view.worldTransform);
        points[i] = {w.x / s, w.y / s, w.z / s};
    }
    const std::optional<M2Projector> projector = BuildM2Projector(points, view.projectionPad);
    if (!projector)
        return;
    const f32 farClip =
        LinearDepthFromDevice(MakeDepthCopyConstants(passView_, passProj_, passCameraPos_, false,
                                                     0.0f, 1, 1),
                              1.0f) /
        s;
    const std::optional<f32> fade =
        M2ProjectorFade(passCameraPos_.x / s, passCameraPos_.y / s, *projector, farClip);
    if (!fade)
        return;

    std::array<Vector3f, 3> rel;
    std::array<Vector2f, 3> uv;
    for (u32 i = 0; i < 3; ++i) {
        rel[i] = {points[i].x - passCameraPos_.x / s, points[i].y - passCameraPos_.y / s,
                  points[i].z - passCameraPos_.z / s};
        uv[i] = surf.projectorHull[i].uv;
    }
    auto& kept = view.model->decalPlanes;
    if (kept.size() <= item.key.surface)
        kept.resize(item.key.surface + 1,
                    {Vector4f{0.0f, 0.0f, 0.0f, 0.0f}, Vector4f{0.0f, 0.0f, 0.0f, 0.0f}});
    M2DecalPlanes planes{kept[item.key.surface][0], kept[item.key.surface][1]};
    SolveM2DecalPlanes(rel, uv, passCameraPos_, s, planes);
    kept[item.key.surface] = {planes.u, planes.v};

    ProjectedPsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.blend = static_cast<u8>(surf.blend);
    key.materialFlags = surf.materialFlags;
    const gfx::PipelineHandle pso = GetOrBuildProjectedPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // The batch's own alpha and the distance fade scale what the program returns.
    const auto* anim = SurfaceAnimFor(view, item.key.surface);
    const Vector3f track = anim ? anim->color : surf.elementColor;
    const model::ModelRenderState& rs = view.renderState;
    const f32 alpha = ElementAlpha(surf, anim, view, geo) * rs.fade * *fade;
    const M2BatchColor pc = M2ProjectedColorFor(program.lit, track, rs.diffuse, rs.emissive);
    if (auto* c = static_cast<M2ProjectedCb*>(gfxDev->MapBuffer(projectedCb_))) {
        c->viewProj = (passView_ * passProj_).transpose();
        c->texMtx0 = TexMatrixFor(view, surf.transformId[0]).transpose();
        c->texMtx1 = TexMatrixFor(view, surf.transformId[1]).transpose();
        const Vector4f rect = M2ProjectorReceiverRect(*projector);
        c->rect = {rect.x * s, rect.y * s, rect.z * s, rect.w * s};
        c->ground = {groundZ, 0.0f, 0.0f, 0.0f};
        c->planeU = planes.u;
        c->planeV = planes.v;
        c->planeW = {0.0f, 0.0f, projector->zScale / s, -projector->min.z * projector->zScale};
        c->color = {pc.in.x, pc.in.y, pc.in.z, alpha};
        c->params = {static_cast<f32>(program.kind), program.lit ? 1.0f : 0.0f,
                     static_cast<f32>(M2ShaderBlend(surf.blend)), 0.0f};
        // The receivers' light: the world's sun, with the model's ambient add.
        c->light = LightBlockFor(passLighting_, pc.ambientAdd);
        const bool fogged = (surf.materialFlags & kM2Unfogged) == 0;
        c->fogMode = {fogged ? static_cast<f32>(M2FogModeFor(surf.blend)) : 0.0f, 0.0f,
                      WowFogStrength(rs_.Scene().WowZoneLight().fog,
                                     TableOf(view)->AfraFogScale()),
                      0.0f};
        c->fog = FogFor(ctx);
        gfxDev->UnmapBuffer(projectedCb_);
    }

    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, projectedCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, projectedCb_);
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 u = 0; u < 3; ++u) {
        gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
        u32 wrap = assets::kSamplerWrapBitsMask;
        if (u < surf.textureCount && surf.textureId[u] >= 0 && view.textures) {
            tex = view.textures->Get(surf.textureId[u]);
            if (tex != gfx::TextureHandle::Invalid)
                wrap = view.textures->WrapFlags(surf.textureId[u]) & assets::kSamplerWrapBitsMask;
        }
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, u,
                                tex != gfx::TextureHandle::Invalid ? tex : defaults.White);
        cmd->BindSampler(gfx::ShaderStage::Pixel, u, rs_.Samplers().WrapVariant(wrap));
    }

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M2Projected);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.matFlags = surf.materialFlags;
        d.filterMode = static_cast<i32>(surf.blend);
        d.texAnimId = surf.transformId[0];
        d.psoKey = debug::TracePsoKey({.psPermute = static_cast<u32>(program.kind) * 2u +
                                                    (program.lit ? 1u : 0u),
                                       .matAlpha = key.blend,
                                       .disables = surf.materialFlags});
        for (u32 u = 0; u < 3 && u < debug::kTraceTexSlots; ++u)
            d.texIds[u] = surf.textureId[u];
        debug::RecordUnlitDraw(d, view, geo, ctx);
    }
    cmd->Draw(6, 0);
}

bool M2CombinerShading::BeginPass(const core::PassContext& ctx,
                                  const render_detail::CollectedDrawLists& lists) {
    Init();
    if (!IsAvailable())
        return false;

    passView_ = ctx.view;
    passProj_ = ctx.projection;
    passCameraPos_ = ctx.cameraPos;
    passDepthCopy_ = ctx.depthCopy;
    passSoftDepth_ = ctx.softDepth;
    passNormals_ = ctx.normals;
    passLightBuffer_ = ctx.lightBuffer;
    passShadowMask_ = ctx.shadowMask;
    passShadowCascades_ = ctx.shadowCascades;
    passShadows_ = ctx.shadowRows != nullptr;
    passDebug_ = ctx.debug;
    passDebugTarget_ = ctx.debugTarget;
    (void)lists;
    // In the world a model's lighting callback adds the zone's sun and nothing
    // else (`CWorld_UpdateLighting` skips SelectLights), so every model's
    // CM2Lighting is this one.
    passLighting_ = M2WorldLighting(rs_.Scene().WowZoneLight(), UnitsPerYard());

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (auto* c = static_cast<M2PassCb*>(gfxDev->MapBuffer(passCb_))) {
        c->view = passView_.transpose();
        c->projection = passProj_.transpose();
        c->cameraPosWS = {passCameraPos_.x, passCameraPos_.y, passCameraPos_.z, 0.0f};
        c->fog = FogFor(ctx);
        c->interiorFog = FogFor(ctx, true);
        c->viewAxis = DepthCopyViewAxis(passView_, passProj_, passCameraPos_);
        // The forward clusters' lights: the scene's, as many as a cluster holds.
        std::vector<WowPointLight> lights;
        if (rs_.Settings().M2ModelLights())
            lights = CollectWowPointLights(rs_.Scene().Actors().All());
        const usize n = std::min<usize>(lights.size(), kWowClusterLights);
        c->clusterCount = {static_cast<f32>(n), 0.0f, 0.0f, 0.0f};
        for (usize i = 0; i < n; ++i) {
            const WowLightRows r = WowLightRowsOf(lights[i]);
            c->clusterPos[i] = r.posStart;
            c->clusterColor[i] = r.colorInv;
            c->clusterOuter[i] = r.outer;
            c->clusterShape[i] = r.shape;
            c->clusterAxis[i] = r.axis;
            c->clusterCone[i] = r.cone;
        }
        for (usize r = 0; r < 47; ++r)
            c->shadowRows[r] = ctx.shadowRows ? ctx.shadowRows[r] : Vector4f{0.0f, 0.0f, 0.0f, 0.0f};
        // k: the zone's SSAOSettings field 7, 0 without a row.
        c->aoParams = {rs_.Scene().WowZoneLight().ssaoK, 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(passCb_);
    }
    return true;
}

M2CombinerShading::LightBlockCb M2CombinerShading::LightBlockFor(const M2LocalLighting& lighting,
                                                                 const Vector3f& ambientAdd) {
    const auto v4 = [](const Vector3f& v, f32 w) { return Vector4f{v.x, v.y, v.z, w}; };
    LightBlockCb b;
    b.sky = v4({lighting.sky.x + ambientAdd.x, lighting.sky.y + ambientAdd.y,
                lighting.sky.z + ambientAdd.z}, 0.0f);
    b.horizon = v4({lighting.horizon.x + ambientAdd.x, lighting.horizon.y + ambientAdd.y,
                    lighting.horizon.z + ambientAdd.z}, 0.0f);
    b.ground = v4({lighting.ground.x + ambientAdd.x, lighting.ground.y + ambientAdd.y,
                   lighting.ground.z + ambientAdd.z}, 0.0f);
    b.direction = v4(lighting.direction, 0.0f);
    b.position = v4(lighting.position, 0.0f);
    b.attenuation = lighting.attenuation;
    b.diffuse = v4(lighting.diffuse, 0.0f);
    return b;
}

M2CombinerShading::FogCb M2CombinerShading::FogFor(const core::PassContext& ctx, bool interior) const {
    FogCb f;
    WowFogRecords records = MakeWowFogRecords(rs_.Scene().WowZoneLight(), kWowFarClip);
    if (interior) {
        records.count = 1;
        records.rec[0] = MakeWowInteriorFogRecord(rs_.Scene().WowZoneLight(), kWowFarClip);
    }
    for (u32 r = 0; r < records.count; ++r)
        for (u32 i = 0; i < 14; ++i)
            f.reg[r * 14 + i] = records.rec[r].reg[i];
    f.count = {static_cast<f32>(records.count), 0.0f, 0.0f, 0.0f};
    f.frame = {ctx.cameraPos.x, ctx.cameraPos.y, ctx.cameraPos.z, 1.0f / UnitsPerYard()};
    return f;
}

f32 M2CombinerShading::UnitsPerYard() const {
    return rs_.Pipeline().ActiveProfile().WorldScale();
}

gfx::TextureHandle M2CombinerShading::LightBufferOrBlack() const {
    // 12.1 binds a 1x1 black texture when there is no light buffer.
    return passLightBuffer_ != gfx::TextureHandle::Invalid ? passLightBuffer_
                                                           : rs_.Textures().GetDefaults().Black;
}

void M2CombinerShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];

    const M2SurfaceTable* table = TableOf(*item.view);
    const M2Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (!surf)
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;
    if (ctx.pass == core::PassSlot::Decals) {
        DrawDecal(item, *surf, *table, geo, ctx);
        return;
    }
    const bool normals = ctx.pass == core::PassSlot::Normals;
    // 12.1 never draws a projector batch as geometry.
    if (surf->projection == M2Projection::Projected) {
        if (!normals && passDebug_.drawSurfaces)
            DrawProjected(item, *surf, geo, ctx);
        return;
    }

    const auto* anim = SurfaceAnimFor(*item.view, item.key.surface);
    const f32 elementAlpha = ElementAlpha(*surf, anim, *item.view, geo);
    const M2DrawState state = M2StateFor(surf->blend, surf->materialFlags);
    // 12.1's opaque lists (`CM2Scene_BeginDraw`): at most AlphaKey, at full
    // alpha, not fading. Only they read the light buffer.
    const bool opaqueList = M2InOpaqueList(surf->blend, elementAlpha, item.view->renderState.fade);
    const bool depthTwin = item.depthFill == bls::DepthFill::Depth;
    // 12.1's prepass draws its own batches alone, and never a depth twin.
    if (normals && (depthTwin || !M2InPrepass(surf->blend, elementAlpha, surf->materialFlags,
                                              surf->materialLayer)))
        return;
    // Element 0x20: an opaque batch's colour draw once the prepass has laid the
    // depth, which its normals stand for here.
    const bool overPrepass = ctx.pass == core::PassSlot::OpaqueColor && !depthTwin &&
                             passNormals_ != gfx::TextureHandle::Invalid &&
                             elementAlpha >= kM2OpaqueModelAlpha;

    PsoKey key;
    key.rtv = normals ? RenderPipeline::kNormalBufferFormat : rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    // An MRT scene pass binds a three-attachment G-buffer and the PSO must
    // declare the same count or Vulkan and WebGPU reject the bind, even though
    // these shaders write SV_Target0 alone.
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = normals ? 0 : rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.vsIndex = static_cast<u8>(surf->vertexShader);
    key.psIndex = static_cast<u8>(surf->pixelShader);
    // The depth half of a twin pair forces the blend opaque and nothing else —
    // SetupMaterial swaps only the blend preset and still hands the shader the
    // material's own shader blend, so an alpha-keyed surface keeps punching its
    // holes while it lays depth down. `state` below is therefore built from the
    // material's own blend, not this one.
    key.blend = static_cast<u8>(depthTwin ? M2Blend::Opaque : surf->blend);
    key.materialFlags = surf->materialFlags;
    key.mirrored = item.view->mirrored;
    // A debug view swaps the combiner for the entry that runs it at fixed
    // light; the depth half of a twin pair writes no colour and keeps its own.
    key.debug = !normals && passDebug_.debugSurfaces && !depthTwin &&
                psDebug_ != gfx::ShaderHandle::Invalid;
    const M2DepthRow row = M2DepthRowFor(normals, overPrepass, surf->materialFlags);
    key.depthRow = static_cast<u8>(row);
    key.normals = normals;

    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // Path A hands every geoset the actor's one palette; Path B gives each its
    // own. Which one this actor is on was decided at load, and the vertex
    // buffer's bone indices were rewritten to match — see
    // DecidePaletteLayoutAndRewrite. Checked before anything is written,
    // because the sixteen vertex shaders skin unconditionally: without both the
    // stream and the palette there is no unskinned draw to fall back to.
    gfx::BufferHandle paletteCb = geo.bonePaletteCb;
    if (item.view->skinning && item.view->skinning->UsesPerActorPalette())
        paletteCb = item.view->skinning->ActorPaletteCb();
    if (geo.boneVb == gfx::BufferHandle::Invalid || paletteCb == gfx::BufferHandle::Invalid)
        return;

    const Vector3f track = anim ? anim->color : surf->elementColor;
    const f32* weights = anim ? anim->unitWeights : surf->unitWeights;

    if (auto* c = static_cast<M2DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        // 12.1's two slots, filled per vertex shader.
        const M2TextureSlots slots = M2TextureSlotsFor(surf->vertexShader);
        const auto slotMatrix = [&](i32 unit) {
            return TexMatrixFor(*item.view, unit >= 0 ? surf->transformId[unit] : -1).transpose();
        };
        c->texMtx0 = slotMatrix(slots.slot0);
        c->texMtx1 = slotMatrix(slots.slot1);
        const model::ModelRenderState& rs = item.view->renderState;
        const M2BatchColor bc = M2BatchColorFor(surf->blend, state.lit, track, geo.geosetColor,
                                                rs.diffuse, rs.emissive, elementAlpha, rs.fade,
                                                ctx.pass == core::PassSlot::TransparentScene);
        c->elementColor = {bc.in.x, bc.in.y, bc.in.z, bc.alpha};
        c->unitWeights = M2ShaderWeights(*surf, weights);
        // The premultiply (4) keys on the blend actually bound, so the depth half
        // of a twin pair, which forces the preset opaque, writes plain colour.
        const u8 shaderBlend = (depthTwin && state.shaderBlend == 4) ? 0 : state.shaderBlend;
        c->params = {static_cast<f32>(shaderBlend), static_cast<f32>(state.fog),
                     state.lit ? 1.0f : 0.0f,
                     static_cast<f32>(M2EnvModeFor(surf->vertexShader))};
        // An interior WMO doodad lights by its own light instead of the zone's;
        // a unit's ambients take the character ambient multiplier.
        M2LocalLighting lighting = passLighting_;
        if (const auto& own = table->DoodadLight()) {
            M2LightInfo light = *own;
            light.direction = whiteout::transform_normal(light.direction, item.view->worldTransform);
            M2Lighting doodad;
            doodad.AddLight(light);
            lighting = doodad.Resolve({0.0f, 0.0f, 0.0f});
        } else if (item.view->wowUnit) {
            lighting = M2UnitLighting(passLighting_, rs_.Scene().WowZoneLight().characterAmbient);
        }
        c->light = LightBlockFor(lighting, bc.ambientAdd);
        // .x the bone-wind mode (M2Surface::windMode), 0 on every other model.
        // .y where the point lights come from: the light buffer for an opaque
        // list while the prepass makes one, the clusters for material 0x8000.
        // .z the combiner, which the prepass normal runs for its alpha test.
        const M2LightSource source = M2LightSourceFor(opaqueList, surf->materialFlags,
                                                      rs_.Settings().WowDepthEffects());
        // .w the shadow's source; the mask only where the frame made one.
        M2ShadowSource shadow = M2ShadowSourceFor(passShadows_, surf->materialFlags, source);
        if (shadow == M2ShadowSource::Mask && passShadowMask_ == gfx::TextureHandle::Invalid)
            shadow = M2ShadowSource::None;
        c->vertexMode = {static_cast<f32>(surf->windMode), static_cast<f32>(source),
                         static_cast<f32>(key.psIndex), static_cast<f32>(shadow)};
        const f32 s = (item.view->worldScale > 0.0f) ? item.view->worldScale : 1.0f;
        // Material 0x1000 against the depth copy, once there is one; the
        // DBOC scale is per yard.
        const bool soft = surf->softEdge && !depthTwin &&
                          passSoftDepth_ != gfx::TextureHandle::Invalid;
        c->soft = {soft ? 1.0f : 0.0f, surf->softScale / s, surf->softExponent,
                   WowFogStrength(rs_.Scene().WowZoneLight().fog, table->AfraFogScale())};
        c->edgeFade = {surf->edgeFade.x, surf->edgeFade.y, surf->edgeFade.z, 0.0f};
        for (u32 t = 0; t < 3; ++t)
            c->tabard[t] = M2UnpackColor(kM2DefaultTabardColors[t]);
        c->fogSource = {table->InteriorFog() ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(drawCb_);
    }

    // Not in a view that leaves the surfaces to the overlay: See-Through's face
    // pass draws into a target of its own (MeshOverlayRenderer::BeginFacePass).
    if (passDebug_.drawSurfaces)
        cmd->BindPipeline(pso);
    if (row == M2DepthRow::Mark)
        cmd->SetStencilRef(table->StencilMark());
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    // Both buffers in both stages: Vulkan and WebGPU build one descriptor set
    // per stage from the shared layout, so a declared binding left unbound in
    // either is a validation error rather than a harmless omission.
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    if (key.debug) {
        if (auto* c = static_cast<core::DebugViewCbData*>(gfxDev->MapBuffer(debugCb_))) {
            *c = core::MakeDebugViewCb(passDebug_, passDebugTarget_, 0, key.psIndex, 4.0f);
            gfxDev->UnmapBuffer(debugCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 3, debugCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 3, debugCb_);
    }
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
    // All four units, every draw — not just the ones this combiner samples.
    // Which of tex0..tex3 survive into a given pixel shader is Slang's dead-code
    // decision, and binding fewer than it kept is a descriptor the runtime never
    // writes: D3D12 draws nothing and Vulkan loses the device. Three redundant
    // binds are cheaper than depending on that being right.
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 u = 0; u < kM2MaxTextureUnits; ++u) {
        gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
        u32 wrap = assets::kSamplerWrapBitsMask;
        if (surf->textureId[u] >= 0 && item.view->textures) {
            tex = item.view->textures->Get(surf->textureId[u]);
            if (tex != gfx::TextureHandle::Invalid)
                wrap = item.view->textures->WrapFlags(surf->textureId[u]) &
                       assets::kSamplerWrapBitsMask;
        }
        if (tex == gfx::TextureHandle::Invalid)
            tex = defaults.White;
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, u, tex);
        cmd->BindSampler(gfx::ShaderStage::Pixel, u, rs_.Samplers().WrapVariant(wrap));
    }
    // The prepass normal samples them for its alpha test, and is no draw of the scene's.
    if (key.normals) {
        cmd->DrawIndexed(geo.indexCount);
        return;
    }

    // The mesh overlay goes after the surface, from the colour half of a twin
    // pair: the colour draw would paint over it at the depth the twin laid.
    auto emitOverlay = [&] {
        auto& overlay = rs_.Pipeline().MeshOverlay();
        if (depthTwin || !overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
            return;
        mesh_overlay::OverlayDraw d;
        d.view = item.view;
        d.geoIdx = item.geoIdx;
        d.vs = vsOverlay_;
        d.cbSlot = 3;
        d.target.rtv = key.rtv;
        d.target.extra[0] = key.extra0;
        d.target.extra[1] = key.extra1;
        d.target.extra[2] = key.extra2;
        d.target.extraCount = key.extraRtvCount;
        d.target.dsv = key.dsv;
        overlay.Emit(cmd, d);
    };
    if (!passDebug_.drawSurfaces) {
        emitOverlay();
        return;
    }

    // The soft edges' depth copy, or something in its slot for the same reason.
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM2MaxTextureUnits,
                            passSoftDepth_ != gfx::TextureHandle::Invalid ? passSoftDepth_
                                                                          : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM2MaxTextureUnits + 1,
                            LightBufferOrBlack());
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM2MaxTextureUnits + 2,
                            passShadowMask_ != gfx::TextureHandle::Invalid ? passShadowMask_
                                                                            : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM2MaxTextureUnits + 3, passShadowCascades_);
    cmd->BindSampler(gfx::ShaderStage::Pixel, kM2MaxTextureUnits, rs_.Samplers().ShadowComparison());

    // G1 hook, after the PSO resolved and the CB was written, so the record
    // covers exactly the draws that were submitted.
    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M2Combiners);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.layer = static_cast<i32>(surf->materialLayer);
        d.matFlags = surf->materialFlags;
        d.filterMode = static_cast<i32>(surf->blend);
        d.texAnimId = surf->transformId[0];
        d.psoKey = debug::TracePsoKey({
            .vsPermute = key.vsIndex,
            .psPermute = key.psIndex,
            .matAlpha = key.blend,
            .disables = key.materialFlags,
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        for (u32 u = 0; u < kM2MaxTextureUnits && u < debug::kTraceTexSlots; ++u)
            d.texIds[u] = surf->textureId[u];
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    }

    cmd->DrawIndexed(geo.indexCount);
    emitOverlay();
}

core::SurfaceClass M2CombinerShading::Classify(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo) const {
    // Reached only for a geoset with no surface range — an `.m2` whose table
    // failed to build. Drawing it opaque beats dropping it silently.
    (void)view;
    (void)geo;
    return {.visible = true, .blend = core::BlendClass::Opaque, .needsDepthFill = false};
}

core::SurfaceClass M2CombinerShading::ClassifySurface(const render_detail::RenderableView& view,
                                                      const GPUGeoset& geo, u32 surface) const {
    const M2SurfaceTable* table = TableOf(view);
    const M2Surface* s = table ? table->Surface(surface) : nullptr;
    if (!s)
        return {.visible = false};

    // The batch's own alpha: ElementAlpha already carries the model's.
    const auto* anim = SurfaceAnimFor(view, surface);
    return M2ClassifySurface(*s, ModelAlpha(view, geo), anim ? anim->alpha : s->elementAlpha,
                             view.renderState.fade);
}

void M2CombinerShading::M2SortKeys(const render_detail::RenderableView& view,
                                   const GPUGeoset& geo, u32 surface,
                                   const render_detail::M2SortInputs& in,
                                   render_detail::M2SortKey& key) const {
    (void)geo;
    const M2SurfaceTable* table = TableOf(view);
    const M2Surface* s = table ? table->Surface(surface) : nullptr;
    if (!s)
        return;
    Matrix44f bone = Matrix44f::identity();
    if (view.skinning) {
        const auto nodes = view.skinning->NodeMatrices();
        if (s->centerBone < nodes.size())
            bone = nodes[s->centerBone];
    }
    M2BatchSortKeys(*s, surface, bone, view.worldTransform, view.worldScale,
                    table->SortsAsOneUnit(), in, key);
}

core::VertexNeeds M2CombinerShading::Needs(u32 surface) const {
    (void)surface;
    // All of these are already in the `.m2` 48-byte record; naming them is what
    // makes the Subset() call in GetOrBuildPso well-defined. `boneWeights` is
    // the one that does not come from that record — the draw binds the separate
    // `BoneVertex` stream for it.
    return core::VertexNeeds{
        .position = true, .normal = true, .uvSets = 2, .boneWeights = true};
}

i32 M2CombinerShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                    const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    // Nothing to do here: `bls::FrameInputs` is WC3's constant block. An `.m2`
    // is lit by the zone's sun (BeginPass) and its point lights reach it
    // through the light buffer.
    return 0;
}

core::EmitMask M2CombinerShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    (void)pass;
    // Colour and depth. WowProfile is single-RTV (LinearShading() == false), so
    // there is no G-buffer to write even in a pass that declares one.
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::wow

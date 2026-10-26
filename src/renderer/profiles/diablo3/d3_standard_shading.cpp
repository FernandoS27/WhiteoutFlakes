#include "renderer/profiles/diablo3/d3_standard_shading.h"

#include "core/render_detail.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/content_ref.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/camera.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/distortion/distortion_service.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#include "renderer/model/render_model.h"
#include "renderer/profiles/diablo3/diablo3_profile.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::renderer::profiles::diablo3 {

using model::GPUGeoset;

namespace {

using BF = gfx::BlendFactor;

constexpr gfx::BlendDesc kD3Opaque = {.enable = false};
constexpr gfx::BlendDesc kD3AlphaBlend = {.enable = true,
                                          .srcColor = BF::SrcAlpha,
                                          .dstColor = BF::InvSrcAlpha,
                                          .srcAlpha = BF::One,
                                          .dstAlpha = BF::InvSrcAlpha};

} // namespace

gfx::BlendFactor D3BlendFactor(u32 engine, gfx::BlendFactor fallback, bool alpha) {
    switch (engine) {
    case 1:
        return BF::Zero;
    case 2:
        return BF::One;
    case 3:
        return BF::SrcColor;
    case 4:
        return BF::InvSrcColor;
    case 5:
        return BF::SrcAlpha;
    case 6:
        return BF::InvSrcAlpha;
    case 7:
        return BF::DstColor;
    case 8:
        return BF::InvDstColor;
    case 9:
        return BF::DstAlpha;
    case 10:
        return BF::InvDstAlpha;
    case 11:
        // D3DRS_BLENDFACTOR, which `sub_73D580` sets to 0x00FFFFFF and never
        // changes: white with a zero alpha.
        return alpha ? BF::Zero : BF::One;
    default:
        return fallback;
    }
}

gfx::CompareOp D3CompareOp(u32 func) {
    switch (func) {
    case 1:
        return gfx::CompareOp::Never;
    case 2:
        return gfx::CompareOp::Less;
    case 3:
        return gfx::CompareOp::Equal;
    case 4:
        return gfx::CompareOp::LessEqual;
    case 5:
        return gfx::CompareOp::Greater;
    case 6:
        return gfx::CompareOp::NotEqual;
    case 7:
        return gfx::CompareOp::GreaterEqual;
    default:
        return gfx::CompareOp::Always;
    }
}

namespace {

// The animated UV transform for a slot, or the table's resting one. Same seam
// `.m3` layers use: the palette entry is a 2x4 affine (`u' = row0.x*u +
// row0.y*v + row0.w`), and widening it to a 4x4 loses nothing because the
// shader feeds (u, v, 0, 1) and reads .xy back.
Matrix44f D3SlotUvMatrix(const render_detail::RenderableView& view, const D3Slot& slot) {
    if (slot.uvTransformId < 0 || !view.texAnimPalette ||
        static_cast<usize>(slot.uvTransformId) >= view.texAnimPalette->size())
        return slot.uvTransform;
    const auto& e = (*view.texAnimPalette)[static_cast<usize>(slot.uvTransformId)];
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = e.row0[0];
    m.data[1][0] = e.row0[1];
    m.data[3][0] = e.row0[3];
    m.data[0][1] = e.row1[0];
    m.data[1][1] = e.row1[1];
    m.data[3][1] = e.row1[3];
    return m;
}

} // namespace

D3StandardShading::~D3StandardShading() {
    // Empty on purpose: every handle belongs to a device RenderPipeline
    // destroys first. ReleaseGpu is the ordered teardown.
}

void D3StandardShading::Init() {
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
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
#define WDX_D3_BLOB(name)                                                                          \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_D3_BLOB(D3StandardVS));
    vsSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_D3_BLOB(D3StandardSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_D3_BLOB(D3StandardPS));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_D3_BLOB(D3StandardDebugPS));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_D3_BLOB(D3OverlayVS));
    vsOverlaySkinned_ = mk(gfx::ShaderStage::Vertex, WDX_D3_BLOB(D3OverlaySkinnedVS));
#undef WDX_D3_BLOB

    // One map per draw -> the CB ring needs room for a busy frame. The draw CB
    // carries the 6 KB light block, so this is ~15 MB of ring on D3D12.
    constexpr u32 kCbRingSlots = 2048;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D3DrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    debugCb_ = gfxDev->CreateBuffer({
        .size = sizeof(core::DebugViewCbData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Written once per pass; no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(D3PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });

}

void D3StandardShading::ReleaseGpu() {
    retail_.ReleaseGpu();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (gfx::BufferHandle* b : {&unitBonesVb_, &identityPaletteCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    unitBonesCount_ = 0;
    for (auto& [key, pso] : psos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    psos_.clear();
    if (drawCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(drawCb_);
    if (passCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(passCb_);

    if (debugCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(debugCb_);
    debugCb_ = gfx::BufferHandle::Invalid;
    psDebug_ = gfx::ShaderHandle::Invalid;
    drawCb_ = gfx::BufferHandle::Invalid;
    passCb_ = gfx::BufferHandle::Invalid;
    vs_ = gfx::ShaderHandle::Invalid;
    vsSkinned_ = gfx::ShaderHandle::Invalid;
    ps_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

bool D3StandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid;
}

const D3SurfaceTable* D3StandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<D3SurfaceTable>(view.surfaceTable);
}

gfx::PipelineHandle D3StandardShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // Elements by hand rather than VertexLayoutCache::Subset, because the two
    // UV sets have to arrive as ONE float4 TEXCOORD0 — declaring TEXCOORD1
    // trips the slangc TEXCOORD10 semantic trap m2_combiners.slang documents.
    // The adapter lays the two sets down contiguously for exactly that reason.
    //
    // Order is load-bearing: Vulkan, WebGPU and Metal derive shader locations
    // from array position, so this array matches the VS input struct's field
    // order exactly.
    const bool retail = key.retailVs != ~0u;
    const auto& layouts = rs_.Pipeline().VertexLayouts();
    const auto attrs = layouts.Attributes(key.layoutId);
    auto find = [&](core::VertexSemantic s, u8 idx) -> const core::VertexAttribute* {
        for (const auto& a : attrs)
            if (a.semantic == s && a.semanticIndex == idx)
                return &a;
        return nullptr;
    };
    const auto* pos = find(core::VertexSemantic::Position, 0);
    const auto* nrm = find(core::VertexSemantic::Normal, 0);
    const auto* uv0 = find(core::VertexSemantic::TexCoord, 0);
    const auto* uv1 = find(core::VertexSemantic::TexCoord, 1);
    const auto* tan = find(core::VertexSemantic::Tangent, 0);
    const auto* col = find(core::VertexSemantic::Color, 0);
    if (!pos || !nrm || !uv0 || !uv1 || !tan || !col)
        return gfx::PipelineHandle::Invalid;
    // The merged float4 only works because the two sets are adjacent, which is
    // the adapter's contract — checked rather than assumed, because a silent
    // disagreement here reads as scrambled texture coordinates.
    if (uv0->format != gfx::Format::R32G32_FLOAT || uv1->format != gfx::Format::R32G32_FLOAT ||
        uv1->offset != uv0->offset + 8)
        return gfx::PipelineHandle::Invalid;

    std::vector<gfx::InputElement> elements;
    elements.push_back({"POSITION", 0, pos->format, pos->offset, 0});
    elements.push_back({"NORMAL", 0, nrm->format, nrm->offset, 0});
    elements.push_back({"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, uv0->offset, 0});
    elements.push_back({"TANGENT", 0, tan->format, tan->offset, 0});
    elements.push_back({"COLOR", 0, col->format, col->offset, 0});
    if (retail) {
        // The engine target's mesh stream: the record above plus the file's
        // binormal bytes, which its vertex source re-encodes the retail bits from.
        const auto* bin = find(core::VertexSemantic::Tangent, 1);
        if (!bin)
            return gfx::PipelineHandle::Invalid;
        elements.push_back({"BINORMAL", 0, bin->format, bin->offset, 0});
    }
    if (key.skinned) {
        // Slot 1 is the bone stream — a `BoneVertex`, the same 8-byte record
        // every skinned WC3 geoset uploads, so the two share PackBoneVertex and
        // the palette CB layout.
        elements.push_back(
            {"BLENDWEIGHT", 0, gfx::Format::R8G8B8A8_UNORM, offsetof(BoneVertex, weights), 1});
        elements.push_back(
            {"BLENDINDICES", 0, gfx::Format::R8G8B8A8_UINT, offsetof(BoneVertex, indices), 1});
    }

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = retail ? retail_.Shader(key.retailVs) : (key.skinned ? vsSkinned_ : vs_);
    desc.ps = retail ? retail_.Shader(key.retailPs) : (key.debug ? psDebug_ : ps_);
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    // The declared elements stop short of the record's end, so the true stride
    // has to be stated or the backends that bake it into the PSO walk the
    // buffer wrong.
    desc.inputSlotStrides[0] = key.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    if (key.blend != 0) {
        desc.blend = kD3AlphaBlend;
        desc.blend.srcColor = D3BlendFactor(key.blendSrc, BF::SrcAlpha);
        desc.blend.dstColor = D3BlendFactor(key.blendDst, BF::InvSrcAlpha);
        // Same enum both channels, but factor 11 is the constant 0x00FFFFFF,
        // whose alpha is zero where its colour is one — so the pair has to be
        // resolved per channel or the eleven `_pma` surface shaders composite
        // against their own alpha and go black.
        desc.blend.srcAlpha = D3BlendFactor(key.blendSrc, BF::One, true);
        desc.blend.dstAlpha = D3BlendFactor(key.blendDst, BF::InvSrcAlpha, true);
    } else {
        desc.blend = kD3Opaque;
    }
    // Two flags, not one: 111 shipped passes write the alpha alone and 73
    // write neither channel. See D3PassState::colorWrite.
    desc.blend.colorWrite = key.colorWrite;
    desc.blend.alphaWrite = key.alphaWrite;
    // `sub_73DA60` sets ZFUNC and then ZENABLE = (func != Always), so a pass
    // asking for Always is asking for the test to be off.
    desc.depthStencil.depthTest = key.depthFunc != 8;
    desc.depthStencil.depthWrite = key.depthWrite;
    desc.depthStencil.depthCompare = D3CompareOp(key.depthFunc);
    // Cull mode is a *pass* property in the original: 713 of the corpus's 1,831
    // passes ask for none, and a two-sided cloth is a CW pass plus a CCW one.
    desc.rasterizer.cull = key.cull == 1   ? gfx::CullMode::None
                           : key.cull == 3 ? gfx::CullMode::Front
                                           : gfx::CullMode::Back;
    desc.rasterizer.fill =
        key.fillMode == 1 ? gfx::FillMode::Wireframe : gfx::FillMode::Solid;
    // `RenderDev_SetDepthBias` (W:0x73D940): the float in depth units, and a
    // slope of 1.5 with it when it is positive. The fallback shader biases in
    // its vertex stage instead.
    if (key.depthBias != 0.0f) {
        desc.rasterizer.depthBias = static_cast<i32>(std::lround(key.depthBias * 16777216.0f));
        desc.rasterizer.slopeScaledDepthBias = key.depthBias > 0.0f ? 1.5f : 0.0f;
    }
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // This shader writes SV_Target0 alone. The attachment count is declared
    // only so a pass that binds more is not rejected; the cleared extra targets
    // must be left alone.
    desc.extraColorWrite = false;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool D3StandardShading::ResolveSkinned(const render_detail::RenderableView& view,
                                       const GPUGeoset& geo,
                                       gfx::BufferHandle& outPalette) const {
    outPalette = gfx::BufferHandle::Invalid;
    // A deformed geoset arrives already posed — the cloth solver put every
    // vertex where it belongs in model space — so skinning it would apply the
    // bones a second time. This is the whole reason the client draws its
    // rebuilt stream unskinned.
    if (geo.deformActive)
        return false;
    if (!geo.hasSkinning || geo.boneVb == gfx::BufferHandle::Invalid)
        return false;
    if (view.skinning && view.skinning->UsesPerActorPalette())
        outPalette = view.skinning->ActorPaletteCb();
    else
        outPalette = geo.bonePaletteCb;
    return outPalette != gfx::BufferHandle::Invalid;
}

bool D3StandardShading::RunsRetail(const io::D3ProgramKey& program, bool skinned) {
    if (!rs_.Settings().D3RetailProgramsEnabled())
        return false;
    D3RetailPrograms::Pair prog;
    if (retail_.Find(program, prog) != D3RetailMiss::None)
        return false;
    // A rigid program over a skinned geoset is the one pairing that falls back.
    return !(skinned && (prog.vs->flags & kD3RetailReadsBones) == 0);
}

bool D3StandardShading::EnsureUnitBones(i32 vertexCount) {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || vertexCount <= 0)
        return false;
    if (identityPaletteCb_ == gfx::BufferHandle::Invalid) {
        // 256 bones of three `dp4` rows, the engine palette's layout.
        std::vector<Vector4f> rows(256 * 3);
        for (usize b = 0; b < 256; ++b) {
            rows[b * 3 + 0] = {1.0f, 0.0f, 0.0f, 0.0f};
            rows[b * 3 + 1] = {0.0f, 1.0f, 0.0f, 0.0f};
            rows[b * 3 + 2] = {0.0f, 0.0f, 1.0f, 0.0f};
        }
        identityPaletteCb_ = gfxDev->CreateBuffer(
            {.size = rows.size() * sizeof(Vector4f), .usage = gfx::BufferUsage::Constant},
            rows.data());
    }
    if (unitBonesCount_ < vertexCount) {
        if (unitBonesVb_ != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(unitBonesVb_);
        const i32 count = (std::max)(vertexCount, (std::max)(4096, unitBonesCount_ * 2));
        const std::vector<BoneVertex> unit(static_cast<usize>(count), BoneVertex{{255, 0, 0, 0}, {0, 0, 0, 0}});
        unitBonesVb_ = gfxDev->CreateBuffer(
            {.size = unit.size() * sizeof(BoneVertex), .usage = gfx::BufferUsage::Vertex},
            unit.data());
        unitBonesCount_ = unitBonesVb_ != gfx::BufferHandle::Invalid ? count : 0;
    }
    return identityPaletteCb_ != gfx::BufferHandle::Invalid &&
           unitBonesVb_ != gfx::BufferHandle::Invalid;
}

bool D3StandardShading::BeginPass(const core::PassContext& ctx,
                                  const render_detail::CollectedDrawLists& lists) {
    (void)lists; // the rig is pass-global; D3 has no per-model light records
    Init();
    if (!IsAvailable())
        return false;
    passView_ = ctx.view;
    passProj_ = ctx.projection;
    passCameraPos_ = ctx.cameraPos;
    passDebug_ = ctx.debug;
    passDebugTarget_ = ctx.debugTarget;

    // The game's units, which the lights are written in (D3ToGameUnits); the
    // world matrix per draw follows the same rule.
    constexpr f32 kScale = Diablo3Profile::kD3UnitsToRendererUnits;
    const D3UnitMatrices game =
        D3ToGameUnits(Matrix44f::identity(), passView_, passProj_, kScale);
    passViewGame_ = game.view;
    passProjGame_ = game.projection;
    passCameraGame_ = {passCameraPos_.x / kScale, passCameraPos_.y / kScale,
                       passCameraPos_.z / kScale};
    passTimeSeconds_ = static_cast<f32>(rs_.Scene().GetAnimationTime()) * 0.001f;
    passLighting_ = rs_.Settings().GetLightingMode();

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (auto* c = static_cast<D3PassCb*>(gfxDev->MapBuffer(passCb_))) {
        c->view = game.view.transpose();
        c->projection = game.projection.transpose();
        c->cameraPosWS = {passCameraPos_.x / kScale, passCameraPos_.y / kScale,
                          passCameraPos_.z / kScale, 0.0f};
        gfxDev->UnmapBuffer(passCb_);
    }
    return true;
}

void D3StandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];

    const D3SurfaceTable* table = TableOf(*item.view);
    const D3Surface* surf = table ? table->Draw(item.key.surface) : nullptr;
    if (!surf || !surf->valid)
        return;

    // A phase-3 pass draws into the distortion buffer and nowhere else; from
    // here down nothing knows the difference but the target.
    const bool distortionPass = ctx.pass == core::PassSlot::Distortion;
    if (distortionPass != surf->pass.distortion)
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    const f32 elementAlpha = geo.geosetAlpha * item.view->parentVisibility;

    PsoKey key;
    const auto* ds = rs_.GetDistortionService();
    key.rtv = !distortionPass ? rs_.Pipeline().SceneTargetFormat()
              : ds            ? ds->BufferFormat()
                              : distortion::DistortionService::kBufferFormat;
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    // One target. The distortion buffer is a side buffer, not the scene, and a
    // G-buffer sidecar bound beside it would be written with an offset vector.
    key.extraRtvCount = distortionPass ? 0 : rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    // The pass's own blend: a fade swaps the Shaders asset (the table's
    // FadedOnly draws) rather than the state. Only a sub-object with no pass at
    // all is blended by its fade, having no translucent program to swap to.
    key.blend = (surf->alphaBlend || (!surf->pass.resolved && elementAlpha < 1.0f)) ? 1u : 0u;
    key.blendSrc = surf->pass.resolved ? surf->pass.blendSrc : 5u;
    key.blendDst = surf->pass.resolved ? surf->pass.blendDst : 6u;
    // A pass that blends and still writes depth is real (436 of 1,412), so this
    // is the pass's own answer where there is one. Without a pass, the old rule
    // stands: blended geometry does not write depth.
    key.depthWrite = surf->pass.resolved ? surf->pass.depthWrite : (key.blend == 0);
    key.depthFunc = surf->pass.resolved ? surf->pass.depthFunc : 4u;
    key.colorWrite = !surf->pass.resolved || surf->pass.colorWrite;
    key.alphaWrite = !surf->pass.resolved || surf->pass.alphaWrite;
    key.fillMode = surf->pass.resolved ? surf->pass.fillMode : 0u;
    key.cull = surf->pass.resolved ? surf->pass.cull : (surf->twoSided ? 1u : 2u);
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    key.skinned = ResolveSkinned(*item.view, geo, paletteCb);
    // A debug view swaps the pixel entry, and shows its channel even on a pass
    // that writes alpha alone or nothing — otherwise those read as holes.
    key.debug = passDebug_.debugSurfaces && !distortionPass &&
                psDebug_ != gfx::ShaderHandle::Invalid;
    if (key.debug) {
        key.colorWrite = true;
        key.alphaWrite = true;
    }
    // The retail programs where the bundles carry them. Debug views stay on
    // this shader, whose decomposition they cannot provide.
    const bool retailDrawn = !key.debug && DrawRetail(item, ctx, geo, *surf, key, elementAlpha);
    // A depth pass whose main pass draws retail, but which cannot itself, is
    // left out: depth from this shader's vertex program would fight it.
    if (!retailDrawn && surf->depthFor && !key.debug && RunsRetail(surf->depthForProgram, key.skinned))
        return;
    const gfx::PipelineHandle pso = retailDrawn ? gfx::PipelineHandle::Invalid : GetOrBuildPso(key);
    if (!retailDrawn && pso == gfx::PipelineHandle::Invalid)
        return;

    constexpr f32 kScale = Diablo3Profile::kD3UnitsToRendererUnits;
    const Matrix44f worldGame =
        D3ToGameUnits(item.view->worldTransform, Matrix44f::identity(), Matrix44f::identity(),
                      kScale)
            .world;

    // The hero light rides the model, at its HP_light.
    const Vector3f hero = whiteout::transform_point(table->HeroLight(), worldGame);
    const auto rig = rigs_.Rig(passLighting_, hero, rs_.Scene().ActiveContentProvider(),
                               surf->pass.sceneLights);

    if (auto* c = static_cast<D3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = worldGame.transpose();
        // The rig, scaled by this draw's MaterialColors, as
        // Render_UploadLightConstants writes it.
        D3UploadLights(c->lights, rig, surf->colors, surf->pass.lightCaps, passViewGame_);
        // .w: how the bound pass consumes the vertex colour and its light.
        // Bit 0 adds the attribute's RGB into the light sum at twice unit
        // weight, bit 1 takes its alpha, bit 2 says the pass is UNLIT and the
        // attribute IS the light. All stay clear when no pass resolved — the
        // attribute means nothing on its own, and the wrong guess either blacks
        // out a prop or blows out a character.
        const u32 vcMode = (surf->pass.vertexColorLights ? 0x1u : 0u) |
                           (surf->pass.vertexAlpha ? 0x2u : 0u) | (surf->unlit ? 0x4u : 0u);
        // .z: flip the normal on a back face — a cull-none pass, or the CCW half
        // of a two-sided pair, which raises TAG_VS_FLIP_NORMAL_BACKFACE.
        const bool flip = surf->twoSided || surf->pass.flipBackface;
        c->params0 = {surf->alphaTestThreshold, surf->shininess, flip ? 1.0f : 0.0f,
                      static_cast<f32>(vcMode)};
        c->params1 = {surf->pass.colorGain, surf->pass.alphaGain,
                      static_cast<f32>(surf->pass.pmaMode),
                      static_cast<f32>(surf->alphaTestFunc)};
        // .y: the `ps_distortion2tex` re-centring, which is a bias on the whole
        // chain rather than a stage of it. See D3PassState::distortionTwoTex.
        // The dye term: the row is the engine's own maths (dye 2..22 onto 21
        // row centres), the enable doubles as the mask-slot gate in the PS.
        const i32 dye = geo.dye;
        const f32 dyeV = (dye >= 2 && dye <= 22)
                             ? (static_cast<f32>(dye - 2) + 0.5f) / 21.0f
                             : 0.0f;
        c->params2 = {surf->pass.resolved ? surf->pass.depthBias : 0.0f,
                      surf->pass.distortionTwoTex ? 1.0f : 0.0f, dyeV,
                      (dye >= 2 && dye <= 22) ? 1.0f : 0.0f};
        // Where the vertex colour and the texture factor enter each channel of
        // a `Legacy.fx` chain. Mirrors d3_standard.slang's kD3Chain* bits.
        const u32 chainBits =
            (surf->pass.colorVcolFirst ? 0x01u : 0u) | (surf->pass.colorVcolLast ? 0x02u : 0u) |
            (surf->pass.alphaVcolFirst ? 0x04u : 0u) | (surf->pass.alphaVcolLast ? 0x08u : 0u) |
            (surf->pass.colorFactorFirst ? 0x10u : 0u) |
            (surf->pass.colorFactorLast ? 0x20u : 0u) |
            (surf->pass.alphaFactorFirst ? 0x40u : 0u) | (surf->pass.alphaFactorLast ? 0x80u : 0u);
        // `2 * edgealphaParams.x`, and `edgealphaParams.x` is
        // `appearanceFX.x * surfaceTag(0x30100)` — both 1.0 unless a Surface
        // asset animates them, which nothing this renderer opens does.
        c->params3 = {static_cast<f32>(surf->chainCount), static_cast<f32>(chainBits),
                      static_cast<f32>(surf->pass.edgeAlpha), 2.0f};
        // The draw's colour. No tint here, so the live half is the fade — which
        // is where the original puts it too: the chain has no material alpha to
        // ride on, and `vs_legacy` closes its edge term on `Factor.w`.
        c->factor = {1.0f, 1.0f, 1.0f, elementAlpha};
        // D3's own normal maps are DXT5nm (texture format 43).
        c->lightParams = {io::D3SpecularPower(surf->colors), surf->pass.irradiance ? 1.0f : 0.0f,
                          1.0f, D3LightRigs::LightTurn(passLighting_)};
        for (u32 i = 0; i < kSlotCount; ++i) {
            // A chain surface puts its stages in the first six slots and leaves
            // the rest empty; the shader reads them through the same
            // `slotUv`/`slotCtl` pair either way, so only the source differs.
            const D3Slot& s = (i < surf->chainCount) ? surf->chain[i] : surf->slots[i];
            const bool chained = i < surf->chainCount;
            c->slotUv[i] = D3SlotUvMatrix(*item.view, s).transpose();
            const bool resolved = (chained || surf->chainCount == 0) && s.textureId >= 0 &&
                                  item.view->textures &&
                                  item.view->textures->Get(s.textureId) !=
                                      gfx::TextureHandle::Invalid;
            c->slotCtl[i][0] =
                s.uvSource | ((s.wrapFlags & assets::kSamplerWrapBitsMask) << 4);
            c->slotCtl[i][1] = chained ? (s.colorOp | (static_cast<u32>(s.alphaOp) << 4)) : 0u;
            c->slotGain[i] = {chained ? s.colorGain : 1.0f, chained ? s.alphaGain : 1.0f,
                              (chained && s.colorClamp) ? 1.0f : 0.0f,
                              (chained && s.alphaClamp) ? 1.0f : 0.0f};
            // A slot whose texture has not landed yet stays *off* rather than
            // sampling the white default. For the normal slot that is the
            // difference between a neutral surface and every pixel facing the
            // viewer; for the others it is the type's documented default, which
            // is what "off" means in the shader. Flips on by itself the frame
            // the texture arrives.
            c->slotCtl[i][2] = resolved ? 1u : 0u;
            // Which channels of the sample the surface takes, where the pass
            // said so. Zero is "it did not", and each slot keeps the default
            // its type implies.
            c->slotCtl[i][3] = s.channels;
        }
        gfxDev->UnmapBuffer(drawCb_);
    }

    // Not in a view that leaves the surfaces to the overlay: See-Through's face
    // pass draws into a target of its own (MeshOverlayRenderer::BeginFacePass).
    if (passDebug_.drawSurfaces && !retailDrawn)
        cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    if (key.skinned) {
        cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, paletteCb);
    }
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    // Both CBs in both stages — Vulkan and WebGPU build one descriptor set per
    // stage from the shared layout, and a declared binding left unbound is a
    // validation error rather than a harmless omission.
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
    if (key.debug) {
        if (auto* c = static_cast<core::DebugViewCbData*>(gfxDev->MapBuffer(debugCb_))) {
            *c = core::MakeDebugViewCb(passDebug_, passDebugTarget_, 0, 0, 5.0f);
            gfxDev->UnmapBuffer(debugCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 3, debugCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 3, debugCb_);
    }

    // After the surface, against the streams, palette and constants above.
    auto emitOverlay = [&] {
        auto& overlay = rs_.Pipeline().MeshOverlay();
        if (!overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
            return;
        mesh_overlay::OverlayDraw d;
        d.view = item.view;
        d.geoIdx = item.geoIdx;
        d.vs = key.skinned ? vsOverlaySkinned_ : vsOverlay_;
        d.cbSlot = 3;
        d.target.rtv = key.rtv;
        d.target.extra[0] = key.extra0;
        d.target.extra[1] = key.extra1;
        d.target.extra[2] = key.extra2;
        d.target.extraCount = key.extraRtvCount;
        d.target.dsv = key.dsv;
        d.target.keepAlpha = true; // the scene's alpha is the bloom mask
        overlay.Emit(cmd, d);
    };
    // A retail draw is done; what is left is the overlay, which positions
    // through this shader's constants bound above.
    if (!passDebug_.drawSurfaces || retailDrawn) {
        emitOverlay();
        return;
    }

    // Every slot, every draw — which of them survive into the compiled PS is
    // Slang's dead-code decision, and binding fewer than it kept is a
    // descriptor the runtime never writes (m2_shading.cpp's lesson).
    const auto& defaults = rs_.Textures().GetDefaults();
    for (u32 u = 0; u < kSlotCount; ++u) {
        const D3Slot& s = (u < surf->chainCount) ? surf->chain[u] : surf->slots[u];
        gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
        // A chain leaves the slots past its own stages unbound: sampling a
        // named slot there would be the surface's own diffuse arriving in a
        // register the chain never asked for.
        if (s.textureId >= 0 && item.view->textures &&
            (u < surf->chainCount || surf->chainCount == 0))
            tex = item.view->textures->Get(s.textureId);
        if (tex == gfx::TextureHandle::Invalid)
            tex = defaults.White;
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, u, tex);
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kDyeRampRegister,
                            core_.Get(io::D3CoreTexture::DyeRamp));
    // The irradiance cube: the pass's type-8 stage where the material has one,
    // else the rig's core cube (`Render_ResolveMaterialTextureStages` case 8).
    {
        gfx::TextureHandle cube = gfx::TextureHandle::Invalid;
        for (const D3StageBinding& b : surf->stages)
            if (b.cube && b.textureId >= 0 && item.view->textures)
                cube = item.view->textures->Get(b.textureId);
        if (cube == gfx::TextureHandle::Invalid)
            cube = core_.Get(D3LightRigs::IrradianceFor(passLighting_));
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kIrradianceRegister, cube);
    }
    // Anisotropic: filter 4 is what most shipped stages ask for. The per-stage
    // filter and bias are the retail programs' to honour.
    const u32 aniso = rs_.Settings().TextureAnisotropy();
    for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
        cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w, aniso));

    // G1 hook, after the PSO resolved and the CB was written.
    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::D3Standard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.matFlags = static_cast<i32>(surf->materialFlags);
        d.filterMode = static_cast<i32>(key.blend);
        for (u32 u = 0; u < kSlotCount && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
            d.texIds[u] = (u < surf->chainCount) ? surf->chain[u].textureId
                          : (surf->chainCount == 0) ? surf->slots[u].textureId
                                                    : -1;
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | (key.skinned ? 0x200u : 0u) |
                         (key.cull == 1 ? 0x400u : 0u) | (key.cull == 3 ? 0x800u : 0u),
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        d.palettePath = key.skinned ? 2 : 0;
        d.paletteSlots = (key.skinned && item.view->skinning)
                             ? item.view->skinning->GeosetPaletteSize(geo.geosetId)
                             : 0;
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    }

    cmd->DrawIndexed(geo.indexCount);
    emitOverlay();
}

bool D3StandardShading::DrawRetail(const render_detail::DrawItem& item,
                                   const core::PassContext& ctx, const GPUGeoset& geo,
                                   const D3Surface& surf, PsoKey key, f32 elementAlpha) {
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return false;

    if (!rs_.Settings().D3RetailProgramsEnabled())
        return false;
    D3RetailPrograms::Pair prog;
    D3RetailMiss miss = surf.pass.resolved ? retail_.Find(surf.program, prog) : D3RetailMiss::NoPass;
    // The geoset has to feed what the program reads: a skinned program on a
    // rigid or cloth-deformed geoset has no bone stream to read, so that pair
    // stays on this shader.
    gfx::BufferHandle paletteCb = gfx::BufferHandle::Invalid;
    const bool skinned = ResolveSkinned(*item.view, geo, paletteCb);
    const bool readsBones =
        miss == D3RetailMiss::None && (prog.vs->flags & kD3RetailReadsBones) != 0;
    // A skinned program over a geoset that is already posed (cloth) or rigid
    // reads every vertex off an identity slot. The reverse — a rigid program
    // over a skinned geoset — would draw the bind pose, so it stays here.
    bool unitBones = false;
    if (miss == D3RetailMiss::None && readsBones && !skinned) {
        unitBones = EnsureUnitBones(geo.vertexCount);
        if (unitBones)
            paletteCb = identityPaletteCb_;
        else
            miss = D3RetailMiss::Bones;
    } else if (miss == D3RetailMiss::None && readsBones != skinned) {
        miss = D3RetailMiss::Bones;
    }
    // A prepass or ghost z-pass draws the depth its main pass then tests
    // against, so it takes the same vertex program as that pass or none.
    if (miss == D3RetailMiss::None && surf.depthFor && !RunsRetail(surf.depthForProgram, skinned))
        miss = D3RetailMiss::MainPass;

    gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    if (miss == D3RetailMiss::None) {
        key.retailVs = prog.vsIndex;
        key.retailPs = prog.psIndex;
        key.skinned = readsBones;
        key.depthBias = surf.pass.depthBias;
        // The program's own blend: a fade swaps Shaders rather than state.
        key.blend = surf.alphaBlend ? 1u : 0u;
        pso = GetOrBuildPso(key);
        if (pso == gfx::PipelineHandle::Invalid)
            miss = D3RetailMiss::Pso;
    }
    if (debug::DrawTraceEnabled())
        TraceRetail(surf, prog, miss);
    if (miss != D3RetailMiss::None)
        return false;

    constexpr f32 kScale = Diablo3Profile::kD3UnitsToRendererUnits;
    const D3UnitMatrices game =
        D3ToGameUnits(item.view->worldTransform, passView_, passProj_, kScale);
    const D3SurfaceTable* table = TableOf(*item.view);
    const Vector3f hero =
        whiteout::transform_point(table ? table->HeroLight() : kD3HeroLightFallback, game.world);
    const auto rig = rigs_.Rig(passLighting_, hero, rs_.Scene().ActiveContentProvider(),
                               surf.pass.sceneLights);

    D3CBLights lights;
    D3UploadLights(lights, rig, surf.colors, surf.pass.lightCaps, passViewGame_);
    if (void* m = gfxDev->MapBuffer(retail_.LightsCb())) {
        std::memcpy(m, &lights, sizeof(lights));
        gfxDev->UnmapBuffer(retail_.LightsCb());
    }

    if (auto* c = static_cast<D3CBMain*>(gfxDev->MapBuffer(retail_.MainCb()))) {
        D3FillNeutralMain(*c);
        // The programs `dp4` each register against the vertex, so a register
        // is a COLUMN of this renderer's row-vector matrices: every matrix
        // goes up transposed, as the engine's own uploads do.
        const Matrix44f worldView = game.world * game.view;
        c->matWorld = game.world.transpose();
        c->matView = game.view.transpose();
        c->matWorldView = worldView.transpose();
        c->matWorldViewProj = (worldView * game.projection).transpose();
        c->matProjection = game.projection.transpose();
        c->matWorldIrrad = (game.world * D3LightRigs::IrradianceTurn(passLighting_)).transpose();
        // matTex[stage]: the bound entry's transform, animated through the
        // palette the adapter fills; a core or target stage keeps the identity.
        for (usize i = 0; i < surf.stages.size() && i < 12; ++i) {
            const D3StageBinding& b = surf.stages[i];
            if (b.textureId < 0)
                continue;
            c->matTex[i] = b.uvTransform.transpose();
            const auto* palette = item.view->texAnimPalette;
            if (b.uvTransformId >= 0 && palette &&
                static_cast<usize>(b.uvTransformId) < palette->size()) {
                const auto& p = (*palette)[static_cast<usize>(b.uvTransformId)];
                Matrix44f m = Matrix44f::identity();
                m.data[0][0] = p.row0[0];
                m.data[1][0] = p.row0[1];
                m.data[3][0] = p.row0[3];
                m.data[0][1] = p.row1[0];
                m.data[1][1] = p.row1[1];
                m.data[3][1] = p.row1[3];
                c->matTex[i] = m.transpose();
            }
        }
        const f32 w = static_cast<f32>((std::max)(ctx.viewportWidth, 1));
        const f32 h = static_cast<f32>((std::max)(ctx.viewportHeight, 1));
        c->windowResolution = {1.0f / w, 1.0f / h, w, h};
        c->targetDimensions = {w, h, 1.0f / w, 1.0f / h};
        c->wpViewPos = {passCameraGame_.x, passCameraGame_.y, passCameraGame_.z, 1.0f};
        // The draw record's colour over the pass's (`Render_SetPassConstantColor`
        // W:0x56ED50): white, its alpha byte the fade.
        c->Factor = {1.0f, 1.0f, 1.0f, std::round(std::clamp(elementAlpha, 0.0f, 1.0f) * 255.0f) / 255.0f};
        c->SpecularPower = {io::D3SpecularPower(surf.colors), 1.0f, 1.0f, 1.0f};
        c->colLight = lights.lightPoints[0].colDiffuse;
        // Soft particles turn the depth buffer back into view distance:
        // d = -x / (z - y), which the projection's own terms solve.
        c->cameraParams = {-game.projection.data[3][2], -game.projection.data[2][2], 0.0f, 0.0f};
        c->alphaTestRef = surf.pass.alphaTestEnable
                              ? Vector4f{surf.alphaTestThreshold, surf.alphaTestThreshold,
                                         surf.alphaTestThreshold, surf.alphaTestThreshold}
                              : Vector4f{0.0f, 0.0f, 0.0f, 0.0f};
        const f32 edge = surf.tags.edgeAlpha;
        c->appearanceFX = surf.tags.AppearanceFx(passTimeSeconds_);
        c->edgealphaParams = {c->appearanceFX.x * edge, surf.tags.edgeGlow, c->appearanceFX.z,
                              c->appearanceFX.w};
        c->normalMapScale = {surf.tags.normalMapScale, surf.tags.normalMapScale,
                             surf.tags.normalMapScale, surf.tags.normalMapScale};
        c->hitFlashColorAdd.w = surf.tags.hitFlashExponent;
        // Time: {t, frac(t / P), 2pi that, 0}; randFloat: {r, 2pi r,
        // frac(t / (P + r)), 2pi that}, P the pass's TAG_VS_TIMER_PERIOD and r
        // the actor's own U[0,1), drawn at its creation (Switch actor+0x274,
        // `Render_DrawRenderRecords` @0x71000F4778) — so instances run apart.
        constexpr f32 kTwoPi = 6.28318530718f;
        const f32 period = surf.pass.timerPeriod > 0.0f ? surf.pass.timerPeriod : 1.0f;
        const f32 tick = passTimeSeconds_ / period - std::floor(passTimeSeconds_ / period);
        c->Time = {passTimeSeconds_, tick, tick * kTwoPi, 0.0f};
        const f32 rnd = static_cast<f32>(item.view->instanceSeed >> 8) * (1.0f / 16777216.0f);
        const f32 cycle = passTimeSeconds_ / (period + rnd) - std::floor(passTimeSeconds_ / (period + rnd));
        c->randFloat = {rnd, rnd * kTwoPi, cycle, cycle * kTwoPi};
        // The dye: `bUseDyeType` is `dye != 0`, the row only from 2.
        const i32 dye = geo.dye;
        const f32 row = dye >= 2 ? (static_cast<f32>(dye - 2) + 0.5f) / 21.0f : 0.0f;
        c->tintRampUV = {row, row, row, row};
        const f32 useDye = dye != 0 ? 1.0f : 0.0f;
        c->bUseDyeType = {useDye, useDye, useDye, useDye};
        gfxDev->UnmapBuffer(retail_.MainCb());
    }

    if (passDebug_.drawSurfaces) {
        cmd->BindPipeline(pso);
        cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
        if (readsBones)
            cmd->BindVertexBuffer(1, unitBones ? unitBonesVb_ : geo.boneVb, sizeof(BoneVertex));
        cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
        for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
            cmd->BindConstantBuffer(stage, 0, retail_.MainCb());
            if (paletteCb != gfx::BufferHandle::Invalid)
                cmd->BindConstantBuffer(stage, 1, paletteCb);
            cmd->BindConstantBuffer(stage, 2, retail_.LightsCb());
        }

        // Textures by the retail register, which is the stage's position:
        // the entry of the stage's type, a core asset where the material has
        // none, black where the engine binds a target this viewer lacks.
        const auto& defaults = rs_.Textures().GetDefaults();
        const u32 aniso = rs_.Settings().TextureAnisotropy();
        for (u32 r = 0; r < 32; ++r) {
            const bool declared = (prog.ps->textures >> r) & 1u;
            const bool cube = (prog.ps->cubeTextures >> r) & 1u;
            if (declared) {
                gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
                if (r < surf.stages.size()) {
                    const D3StageBinding& b = surf.stages[r];
                    if (b.textureId >= 0 && item.view->textures && b.cube == cube)
                        tex = item.view->textures->Get(b.textureId);
                    if (tex == gfx::TextureHandle::Invalid) {
                        if (b.type == io::kD3TextureTypeSceneDepth && !cube)
                            tex = ctx.softDepth;
                        else if (b.type == io::kD3TextureTypeSsao && !cube)
                            tex = defaults.White;
                        else if (b.core != io::D3CoreTexture::None &&
                                 io::D3CoreTextureIsCube(b.core) == cube)
                            tex = core_.Get(b.core == io::D3CoreTexture::Irradiance
                                                ? D3LightRigs::IrradianceFor(passLighting_)
                                                : b.core);
                    }
                }
                if (tex == gfx::TextureHandle::Invalid)
                    tex = cube ? defaults.BlackCube : core_.Get(io::D3CoreTexture::Black);
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, r, tex);
            }
            if ((prog.ps->samplers >> r) & 1u) {
                gfx::SamplerHandle s = rs_.Samplers().WrapVariant(0x3u);
                if (r < surf.stages.size()) {
                    const D3StageBinding& b = surf.stages[r];
                    s = rs_.Samplers().D3Stage(b.wrapBits, b.filter, b.lodBias, aniso);
                }
                cmd->BindSampler(gfx::ShaderStage::Pixel, r, s);
            }
        }

        if (debug::DrawTraceEnabled()) {
            debug::TraceDraw d;
            d.shadingModel = static_cast<u8>(debug::TraceShadingModel::D3Retail);
            d.blendClass = static_cast<u8>(item.key.blend);
            d.streamMask = debug::kStreamBase;
            d.surface = static_cast<i32>(item.key.surface);
            d.matFlags = static_cast<i32>(surf.materialFlags);
            d.filterMode = static_cast<i32>(key.blend);
            for (u32 u = 0; u < surf.stages.size() && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
                d.texIds[u] = surf.stages[u].textureId;
            d.psoKey = debug::TracePsoKey({
                .vsPermute = prog.vsIndex,
                .psPermute = prog.psIndex,
                .vertexLayout = key.layoutId,
                .extraRtvCount = key.extraRtvCount,
            });
            d.palettePath = readsBones ? 2 : 0;
            d.paletteSlots = (readsBones && item.view->skinning)
                                 ? item.view->skinning->GeosetPaletteSize(geo.geosetId)
                                 : 0;
            debug::RecordUnlitDraw(d, *item.view, geo, ctx);
        }
        cmd->DrawIndexed(geo.indexCount);
    }
    return true;
}

void D3StandardShading::TraceRetail(const D3Surface& surf, const D3RetailPrograms::Pair& prog,
                                    D3RetailMiss miss) {
    if (!traced_.insert({surf.shadersSno, surf.passIndex}).second)
        return;
    if (miss == D3RetailMiss::None) {
        // The stages as bound: `type:texture` from the material, `type:c<core>`
        // a core asset, `type:-` nothing (black).
        std::string stages;
        for (usize r = 0; r < 32; ++r) {
            if (!((prog.ps->textures >> r) & 1u))
                continue;
            const D3StageBinding b = r < surf.stages.size() ? surf.stages[r] : D3StageBinding{
                .core = io::D3CoreTexture::None};
            char buf[32];
            if (b.textureId >= 0)
                std::snprintf(buf, sizeof(buf), " t%zu=%d:%d", r, b.type, b.textureId);
            else if (b.core != io::D3CoreTexture::None)
                std::snprintf(buf, sizeof(buf), " t%zu=%d:c%d", r, b.type, static_cast<i32>(b.core));
            else
                std::snprintf(buf, sizeof(buf), " t%zu=%d:-", r, b.type);
            stages += buf;
        }
        std::fprintf(stderr, "[d3] pass %s#%u phase %d ps %08x vs %08x: retail %s + %s;%s\n",
                     surf.shadersName.c_str(), surf.passIndex, surf.pass.renderPhase,
                     surf.program.psHash, surf.program.vsHash,
                     D3RetailPrograms::SlotName(prog.vsIndex).c_str(),
                     D3RetailPrograms::SlotName(prog.psIndex).c_str(), stages.c_str());
    } else
        std::fprintf(stderr, "[d3] pass %s#%u phase %d ps %08x vs %08x: fallback (%s)\n",
                     surf.shadersName.c_str(), surf.passIndex, surf.pass.renderPhase,
                     surf.program.psHash, surf.program.vsHash, D3RetailMissName(miss));
}

core::SurfaceClass D3StandardShading::Classify(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    // Only reached for a geoset with no surface range (table build failed).
    return {.visible = true, .blend = core::BlendClass::Opaque, .needsDepthFill = false};
}

core::SurfaceClass D3StandardShading::ClassifySurface(const render_detail::RenderableView& view,
                                                      const GPUGeoset& geo, u32 surface) const {
    const D3SurfaceTable* table = TableOf(view);
    const D3Surface* s = table ? table->Draw(surface) : nullptr;
    if (!s)
        return {.visible = false};

    core::SurfaceClass c = D3ClassifySurface(*s);

    // `ActorModel_EmitSubObjectDrawCalls` tests `alpha < 1.0` and draws the
    // translucent chain's Shaders instead of the opaque one's, skipping the
    // sub-object outright where that chain resolves nothing. The table carries
    // both halves as draws; this picks the half the alpha asks for. A fully
    // faded sub-object distorts nothing either: `Factor.w` is that same alpha.
    const f32 alpha = geo.geosetAlpha * view.parentVisibility;
    const bool faded = alpha < 1.0f;
    if (alpha <= 0.0f || (s->fade == D3FadeRole::OpaqueOnly && faded) ||
        (s->fade == D3FadeRole::FadedOnly && !faded)) {
        c.visible = false;
        c.needsDistortion = false;
        return c;
    }
    // A sub-object with no pass has no translucent program to swap to, so its
    // fade is a blend.
    if (faded && !s->pass.resolved && c.visible)
        c.blend = core::BlendClass::Transparent;
    return c;
}

core::VertexNeeds D3StandardShading::Needs(u32 surface) const {
    (void)surface;
    // boneWeights unconditionally, even though 91% of sub-objects are rigid:
    // Needs is per *surface index* and the loader asks it before the table is
    // built for every geoset, so a per-surface answer here would be read
    // against an empty table. A rigid sub-object simply has no weights to
    // stage, which the loader already handles by not building the stream.
    return core::VertexNeeds{.position = true,
                             .normal = true,
                             .tangent = true,
                             .uvSets = 2,
                             .boneWeights = true};
}

i32 D3StandardShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                    const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    // The rig is pass-global (BeginPass writes it); nothing reaches pixels
    // through the WC3 light palette.
    return 0;
}

core::EmitMask D3StandardShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    if (pass == core::PassSlot::ShadowMap || pass == core::PassSlot::DepthPrepass)
        return core::EmitMask::Depth;
    // No G-buffer, no MRT: a gamma-LDR frame has no deferred pass to feed.
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::diablo3

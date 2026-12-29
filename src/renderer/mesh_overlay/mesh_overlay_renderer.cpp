#include "renderer/mesh_overlay/mesh_overlay_renderer.h"

#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/bls/bls_frame.h" // PackBoneVertex
#include "renderer/core/render_detail.h"
#include "renderer/core/render_profile.h"
#include "renderer/model/render_model.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/types.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::mesh_overlay {

namespace {

// Of the eye distance. Enough for a one-pixel-wide edge to clear its own
// triangles on a surface seen at a steep angle, too little to lift it off a
// surface in front of it at any depth the viewer frames a model at.
constexpr f32 kDepthPullFraction = 0.0025f;
constexpr f32 kEdgeWidthPx = 1.25f;
constexpr f32 kVertexDotPx = 5.0f;

void Copy4(f32 dst[4], const f32 src[4]) {
    std::memcpy(dst, src, sizeof(f32) * 4);
}

} // namespace

void MeshOverlayRenderer::Init() {
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    switch (gfxDev->GetApi()) {
    case gfx::GfxApi::Vulkan:
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kMeshOverlayPSSpv,
                                   sizeof(kMeshOverlayPSSpv));
        blitVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kBlitVSSpv, sizeof(kBlitVSSpv));
        blitPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kBlitPSSpv, sizeof(kBlitPSSpv));
        break;
    case gfx::GfxApi::WebGPU:
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kMeshOverlayPSWgsl,
                                   sizeof(kMeshOverlayPSWgsl));
        blitVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kBlitVSWgsl, sizeof(kBlitVSWgsl));
        blitPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kBlitPSWgsl, sizeof(kBlitPSWgsl));
        break;
    case gfx::GfxApi::Metal:
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kMeshOverlayPSMtl,
                                   sizeof(kMeshOverlayPSMtl));
        blitVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kBlitVSMtl, sizeof(kBlitVSMtl));
        blitPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kBlitPSMtl, sizeof(kBlitPSMtl));
        break;
    default:
        ps_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kMeshOverlayPS, sizeof(kMeshOverlayPS));
        blitVs_ = gfxDev->CreateShader(gfx::ShaderStage::Vertex, kBlitVS, sizeof(kBlitVS));
        blitPs_ = gfxDev->CreateShader(gfx::ShaderStage::Pixel, kBlitPS, sizeof(kBlitPS));
        break;
    }
    // Up to six draws per geoset per frame, and See-Through's face pass adds
    // up to four more.
    cb_ = gfxDev->CreateBuffer({
        .size = sizeof(core::MeshOverlayCbData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 8192,
    });
}

void MeshOverlayRenderer::ReleaseSlots() {
    if (auto* gfxDev = rs_.Pipeline().Gfx())
        gfxDev->Destroy(zeroSlots_);
    zeroSlots_ = gfx::BufferHandle::Invalid;
}

void MeshOverlayRenderer::Release() {
    ReleaseSlots();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_)
        gfxDev->Destroy(pso);
    psos_.clear();
    for (auto& [key, pso] : composites_)
        gfxDev->Destroy(pso);
    composites_.clear();
    gfxDev->Destroy(ps_);
    gfxDev->Destroy(blitVs_);
    gfxDev->Destroy(blitPs_);
    gfxDev->Destroy(cb_);
    ps_ = gfx::ShaderHandle::Invalid;
    blitVs_ = gfx::ShaderHandle::Invalid;
    blitPs_ = gfx::ShaderHandle::Invalid;
    cb_ = gfx::BufferHandle::Invalid;
    initTried_ = false;
}

void MeshOverlayRenderer::BeginFrame(const core::DebugFrame& frame,
                                     const core::DebugTargetInfo& target, i32 width, i32 height,
                                     const Matrix44f& projection, u32 backgroundRgb) {
    frame_ = frame;
    targetEncodesSrgb_ = target.targetEncodesSrgb;
    halfViewport_[0] = 0.5f * static_cast<f32>(width > 0 ? width : 1);
    halfViewport_[1] = 0.5f * static_cast<f32>(height > 0 ? height : 1);
    depthPull_ = core::MeshOverlayDepthPull(projection, kDepthPullFraction);
    core::MeshOverlayClipToView(projection, clipToView_);
    background_ = backgroundRgb;
    curve_ = rs_.Pipeline().FrameDisplayCurve();
    static_assert(RenderSettings::kOverlayColorUnset == core::kMeshMarkUnset);
    selected_ = rs_.Settings().MeshSelectedColorRaw();
    hovered_ = rs_.Settings().MeshHoveredColorRaw();
    emitted_.clear();
    facePass_ = FacePass::None;
    facePassEmitted_.clear();
    facesDrawn_.clear();
    packed_.clear();
}

bool MeshOverlayRenderer::WantsFacePass() const {
    return frame_.overlay.faces && frame_.overlay.nearest;
}

void MeshOverlayRenderer::BeginFacePass(FacePass pass, const OverlayTarget& target) {
    facePass_ = pass;
    faceTarget_ = target;
    facePassEmitted_.clear();
}

void MeshOverlayRenderer::EndFacePass() {
    if (facePass_ == FacePass::Colour)
        facesDrawn_ = std::move(facePassEmitted_);
    facePass_ = FacePass::None;
    facePassEmitted_.clear();
}

void MeshOverlayRenderer::CompositeFaces(gfx::IGFXCommandList* cmd, gfx::TextureHandle faces,
                                         const OverlayTarget& target) {
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || faces == gfx::TextureHandle::Invalid ||
        blitVs_ == gfx::ShaderHandle::Invalid || blitPs_ == gfx::ShaderHandle::Invalid)
        return;
    PsoKey key;
    key.rtv = target.rtv;
    key.extra0 = target.extra[0];
    key.extra1 = target.extra[1];
    key.extra2 = target.extra[2];
    key.extraCount = target.extraCount;
    key.dsv = target.dsv;
    key.keepAlpha = target.keepAlpha;
    auto it = composites_.find(key);
    if (it == composites_.end()) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = blitVs_;
        desc.ps = blitPs_;
        desc.topology = gfx::PrimitiveTopology::TriangleList;
        // The faces were blended onto clear black, so their colour is
        // premultiplied: over the scene, this is the blend they would have had.
        desc.blend.enable = true;
        desc.blend.srcColor = gfx::BlendFactor::One;
        desc.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
        desc.blend.srcAlpha = gfx::BlendFactor::One;
        desc.blend.dstAlpha = gfx::BlendFactor::InvSrcAlpha;
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rtvFormat = target.rtv;
        desc.extraRtvFormats[0] = target.extra[0];
        desc.extraRtvFormats[1] = target.extra[1];
        desc.extraRtvFormats[2] = target.extra[2];
        desc.extraRtvCount = target.extraCount;
        desc.extraColorWrite = false;
        desc.dsvFormat = target.dsv;
        desc.blend.alphaWrite = !target.keepAlpha;
        it = composites_.emplace(key, gfxDev->CreateGraphicsPipeline(desc)).first;
    }
    if (it->second == gfx::PipelineHandle::Invalid)
        return;
    cmd->BindPipeline(it->second);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, faces);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                     rs_.Samplers().WrapVariant(assets::WrapMode::ClampClamp));
    cmd->Draw(3);
}

bool MeshOverlayRenderer::Wants(core::PassSlot pass) const {
    if (!frame_.overlay.Any())
        return false;
    return pass == core::PassSlot::OpaqueColor || pass == core::PassSlot::TransparentScene ||
           pass == core::PassSlot::GBuffer;
}

u8 MeshOverlayRenderer::MarkOf(const render_detail::RenderableView& view, i32 geoIdx) const {
    if (!view.model || geoIdx < 0 || static_cast<usize>(geoIdx) >= view.model->gpuGeosets.size())
        return 0;
    const auto& marks = view.model->geosetMarks;
    if (marks.empty())
        return 0;
    return core::GeosetMarkOf(marks, view.model->gpuGeosets[static_cast<usize>(geoIdx)].geosetId);
}

bool MeshOverlayRenderer::Marked(const render_detail::RenderableView& view, i32 geoIdx) const {
    if (MarkOf(view, geoIdx) != 0)
        return true;
    if (!view.model || geoIdx < 0 || static_cast<usize>(geoIdx) >= view.model->gpuGeosets.size())
        return false;
    const auto& overlay = view.model->overlay;
    const i32 geosetId = view.model->gpuGeosets[static_cast<usize>(geoIdx)].geosetId;
    // A displayed or hovered geoset draws under marks alone too
    // (EDIT_MODE_MODELLING_DESIGN.md §6.2): otherwise a face hovered on a
    // geoset with nothing selected would never tint.
    if (overlay.DisplayOf(geosetId) != nullptr || overlay.Hovers(geosetId))
        return true;
    const auto it = overlay.states.find(geosetId);
    return it != overlay.states.end() && core::AnyMarkedElement(it->second);
}

bool MeshOverlayRenderer::WantsGeoset(core::PassSlot pass, const render_detail::RenderableView& view,
                                      i32 geoIdx, bool ghost) const {
    if (!Wants(pass))
        return false;
    return !frame_.overlay.MarksOnly() || ghost || Marked(view, geoIdx);
}

gfx::PipelineHandle MeshOverlayRenderer::Pso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = static_cast<gfx::ShaderHandle>(key.vs);
    desc.ps = ps_;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    const bool opaqueFaces = key.pass == static_cast<u32>(core::MeshOverlayPass::Faces) &&
                             !key.markedOnly && !key.translucent;
    if (key.facePass == FacePass::Depth) {
        desc.blend.colorWrite = false;
        desc.blend.alphaWrite = false;
    } else if (!opaqueFaces) {
        desc.blend.enable = true;
        desc.blend.srcColor = gfx::BlendFactor::SrcAlpha;
        desc.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
        desc.blend.srcAlpha = gfx::BlendFactor::One;
        desc.blend.dstAlpha = gfx::BlendFactor::InvSrcAlpha;
    }
    if (key.facePass != FacePass::None) {
        // The face pass's own depth, which only the faces ever write.
        desc.depthStencil.depthTest = true;
        desc.depthStencil.depthWrite = key.facePass == FacePass::Depth;
    } else {
        desc.depthStencil.depthTest = key.occluded;
        desc.depthStencil.depthWrite = key.occluded && opaqueFaces;
    }
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    if (key.once) {
        desc.depthStencil.stencilTest = true;
        desc.depthStencil.stencilCompare = gfx::CompareOp::Equal;
        desc.depthStencil.stencilPass = gfx::StencilOp::IncrementClamp;
    }
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rtvFormat = key.rtv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraCount;
    desc.extraColorWrite = false;
    desc.dsvFormat = key.dsv;
    if (key.keepAlpha)
        desc.blend.alphaWrite = false;

    const gfx::PipelineHandle pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool MeshOverlayRenderer::Prepare(const render_detail::RenderableView& view, i32 geoIdx) {
    auto& rm = *view.model;
    const model::GPUGeoset& geo = rm.gpuGeosets[static_cast<usize>(geoIdx)];
    const model::MeshOverlaySource* source = geo.overlaySource.get();
    if (!source || source->positions.empty())
        return false;

    auto& state = rm.overlay;
    if (state.geosets.size() != rm.gpuGeosets.size())
        state.geosets.resize(rm.gpuGeosets.size());
    auto& g = state.geosets[static_cast<usize>(geoIdx)];
    const u64 revision = state.RevisionOf(geo.geosetId);
    const std::pair<const model::RenderModel*, i32> packKey{&rm, geoIdx};
    if (g.source == source && g.revision == revision &&
        (!geo.deformActive || packed_.contains(packKey)) &&
        g.elements != gfx::BufferHandle::Invalid)
        return true;

    const u32 vertexCount = static_cast<u32>(source->positions.size());

    // A cloth's positions this frame, read back out of the bytes its deform
    // buffer was just filled from.
    std::vector<Vector3f> deformed;
    std::vector<Vector3f> deformedNormals;
    std::span<const Vector3f> positions = source->positions;
    std::span<const Vector3f> normals = source->normals;
    if (geo.deformActive) {
        auto it = rm.deformStaging.find(geo.geosetId);
        if (it != rm.deformStaging.end() && geo.baseStride != 0) {
            for (const auto& a : rs_.Pipeline().VertexLayouts().Attributes(geo.layoutId)) {
                const bool position = a.semantic == core::VertexSemantic::Position;
                if ((!position && a.semantic != core::VertexSemantic::Normal) ||
                    a.semanticIndex != 0 || a.format != gfx::Format::R32G32B32_FLOAT ||
                    a.offset + sizeof(Vector3f) > geo.baseStride)
                    continue;
                const std::vector<Vector3f>& rest = position ? source->positions : source->normals;
                if (rest.size() != vertexCount)
                    continue;
                std::vector<Vector3f>& out = position ? deformed : deformedNormals;
                const usize count =
                    std::min<usize>(it->second.size() / geo.baseStride, vertexCount);
                out.assign(rest.begin(), rest.end());
                for (usize i = 0; i < count; ++i)
                    std::memcpy(&out[i], it->second.data() + i * geo.baseStride + a.offset,
                                sizeof(Vector3f));
                (position ? positions : normals) = out;
            }
        }
    }

    // The bone bytes the vertex buffer was built with: in the record, or packed
    // from the actor's weights exactly as the upload packed its bone stream.
    std::vector<u8> weights;
    std::vector<u8> indices;
    std::span<const u8> weightSpan = source->boneWeights;
    std::span<const u8> indexSpan = source->boneIndices;
    if (weightSpan.empty() && view.skinning) {
        const auto* info = view.skinning->GetGeosetWeights(geo.geosetId);
        if (info && info->vertices.size() == vertexCount) {
            weights.resize(static_cast<usize>(vertexCount) * 4);
            indices.resize(static_cast<usize>(vertexCount) * 4);
            for (u32 v = 0; v < vertexCount; ++v) {
                const auto& inf = info->vertices[v];
                const i32 idx[4] = {inf.boneIdx[0], inf.boneIdx[1], inf.boneIdx[2], inf.boneIdx[3]};
                const f32 wt[4] = {inf.weight[0], inf.weight[1], inf.weight[2], inf.weight[3]};
                BoneVertex bv{};
                bls::PackBoneVertex(bv, idx, wt);
                std::memcpy(weights.data() + v * 4, bv.weights, 4);
                std::memcpy(indices.data() + v * 4, bv.indices, 4);
            }
            weightSpan = weights;
            indexSpan = indices;
        }
    }

    const auto& edges = source->Edges();
    // The host's face of each drawn triangle, applied here at the pack, so an
    // upload draws its polygons as polygons from its first frame.
    const u32 triangleCount = static_cast<u32>(source->indices.size() / 3);
    std::span<const u32> faceIds;
    if (auto it = state.faceIds.find(geo.geosetId); it != state.faceIds.end()) {
        if (it->second.size() == triangleCount)
            faceIds = it->second;
        else if (!it->second.empty())
            // Its faces then draw by triangle number, which is wrong for any
            // polygon: said, since nothing else would show it.
            std::fprintf(stderr, "[overlay] geoset %d: face ids for %zu triangle(s), it draws %u\n",
                         geo.geosetId, it->second.size(), triangleCount);
    }
    std::span<const u32> faceGroups;
    if (auto it = state.faceGroups.find(geo.geosetId);
        it != state.faceGroups.end() && it->second.size() == triangleCount)
        faceGroups = it->second;
    std::span<const f32> softWeights;
    if (auto it = state.softWeights.find(geo.geosetId);
        it != state.softWeights.end() && it->second.size() == vertexCount)
        softWeights = it->second;
    const auto layout = core::MeshOverlayLayoutFor(vertexCount, static_cast<u32>(edges.size()),
                                                   triangleCount, !faceIds.empty(), !faceGroups.empty());
    if (layout.elementCount == 0)
        return false;

    const core::MeshElementStates* states = nullptr;
    if (auto it = state.states.find(geo.geosetId); it != state.states.end())
        states = &it->second;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (g.elements == gfx::BufferHandle::Invalid || g.capacity != layout.elementCount) {
        gfxDev->Destroy(g.elements);
        g.elements = gfxDev->CreateBuffer({
            .size = static_cast<u64>(layout.elementCount) * sizeof(f32) * 4,
            .elementStride = sizeof(f32) * 4,
            .usage = gfx::BufferUsage::ShaderResource | gfx::BufferUsage::CpuWritable,
            .ringSlotsHint = 4,
        });
        g.capacity = g.elements != gfx::BufferHandle::Invalid ? layout.elementCount : 0;
    }
    if (g.elements == gfx::BufferHandle::Invalid)
        return false;

    void* mapped = gfxDev->MapBuffer(g.elements);
    if (!mapped)
        return false;
    core::PackMeshOverlay(
        std::span<f32>(static_cast<f32*>(mapped), static_cast<usize>(layout.elementCount) * 4),
        {.positions = positions,
         .normals = normals,
         .boneWeights = weightSpan,
         .boneIndices = indexSpan,
         .indices = source->indices,
         .edges = edges,
         .faceIds = faceIds,
         .faceGroups = faceGroups,
         .softWeights = softWeights},
        states, layout);
    gfxDev->UnmapBuffer(g.elements);

    g.source = source;
    g.revision = revision;
    g.layout = layout;
    g.markedFaces = states && core::AnyMarkedFace(*states);
    if (geo.deformActive)
        packed_.insert(packKey);
    return true;
}

gfx::BufferHandle MeshOverlayRenderer::SlotTableFor(const render_detail::RenderableView& view,
                                                   i32 geoIdx) {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::BufferHandle::Invalid;
    const auto makeTable = [&](gfx::BufferHandle& handle, const core::WeightSlotTable& table) {
        if (handle == gfx::BufferHandle::Invalid) {
            handle = gfxDev->CreateBuffer({
                .size = sizeof(core::WeightSlotTable),
                .elementStride = sizeof(u32),
                .usage = gfx::BufferUsage::ShaderResource | gfx::BufferUsage::CpuWritable,
                .ringSlotsHint = 2,
            });
        }
        if (handle == gfx::BufferHandle::Invalid)
            return;
        if (void* mapped = gfxDev->MapBuffer(handle)) {
            std::memcpy(mapped, table.slots, sizeof(table.slots));
            gfxDev->UnmapBuffer(handle);
        }
    };

    auto& rm = *view.model;
    auto& overlay = rm.overlay;
    const bool wanted = frame_.overlay.weights && overlay.weightView.On();
    if (wanted && static_cast<usize>(geoIdx) < rm.gpuGeosets.size()) {
        if (!overlay.slotsBuilt)
            rs_.BuildWeightSlots(rm);
        auto& g = overlay.geosets[static_cast<usize>(geoIdx)];
        const i32 geosetId = rm.gpuGeosets[static_cast<usize>(geoIdx)].geosetId;
        const auto perGeoset = overlay.geosetSlots.find(geosetId);
        const core::WeightSlotTable& table =
            perGeoset != overlay.geosetSlots.end() ? perGeoset->second : overlay.actorSlots;
        // The table is small and changes rarely; it is rewritten whenever the
        // view moves rather than tracked per bit.
        const i32 node = overlay.weightView.node;
        if (g.slots == gfx::BufferHandle::Invalid || g.slotRevision != overlay.revision ||
            g.slotNode != node) {
            makeTable(g.slots, table);
            g.slotRevision = overlay.revision;
            g.slotNode = node;
        }
        if (g.slots != gfx::BufferHandle::Invalid)
            return g.slots;
    }
    if (zeroSlots_ == gfx::BufferHandle::Invalid)
        makeTable(zeroSlots_, core::WeightSlotTable{});
    return zeroSlots_;
}

void MeshOverlayRenderer::Emit(gfx::IGFXCommandList* cmd, const OverlayDraw& draw) {
    const auto* view = draw.view;
    if (!cmd || !view || !view->model || draw.geoIdx < 0 || draw.vs == gfx::ShaderHandle::Invalid ||
        !frame_.overlay.Any() || static_cast<usize>(draw.geoIdx) >= view->model->gpuGeosets.size())
        return;
    // Under marks alone, an unmarked geoset draws nothing: skipped before it
    // packs, which in a shaded frame is nearly every geoset.
    const bool marksOnly = frame_.overlay.MarksOnly();
    if (marksOnly && !draw.ghost && !Marked(*view, draw.geoIdx))
        return;
    const bool faceWalk = facePass_ != FacePass::None;
    if (!(faceWalk ? facePassEmitted_ : emitted_).emplace(view->model, draw.geoIdx).second)
        return;
    Init();
    if (ps_ == gfx::ShaderHandle::Invalid || cb_ == gfx::BufferHandle::Invalid)
        return;
    if (!Prepare(*view, draw.geoIdx))
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    const auto& overlay = view->model->overlay;
    const auto& g = overlay.geosets[static_cast<usize>(draw.geoIdx)];
    const i32 geosetId = view->model->gpuGeosets[static_cast<usize>(draw.geoIdx)].geosetId;
    const u8 mark = MarkOf(*view, draw.geoIdx);
    // A modelling level's display of this geoset, and the hover, when either
    // is on it (EDIT_MODE_MODELLING_DESIGN.md §6.2). A see-through geoset is a
    // ghost that is still being edited, so it keeps its display.
    const bool seeThrough = view->model->gpuGeosets[static_cast<usize>(draw.geoIdx)].seeThrough;
    const core::GeosetElementDisplay* display =
        draw.ghost && !seeThrough ? nullptr : overlay.DisplayOf(geosetId);
    const bool hovered = overlay.Hovers(geosetId);
    const u32 hover = hovered ? core::PackMeshHover(overlay.hoverKind, static_cast<u32>(overlay.hoverIds.size()),
                                                    static_cast<u32>(overlay.hoverOutline.size()))
                              : 0u;
    core::MeshOverlayStyle style = frame_.overlay;
    DebugView colourView = frame_.view;
    // Where no wireframe style says otherwise, marked geometry is its faces
    // tinted and its edges in the state colour, both depth-tested.
    bool markedEdgesOnly = false;
    if (marksOnly) {
        style.occluded = true;
        markedEdgesOnly = true;
    }
    // A ghost is See-Through's shaded faces, depth-tested and pulled so it
    // wins against a shown surface at its own depth and still loses to one in
    // front of it: a sheathed sword stays inside the body (§4.3).
    bool pullFaces = false;
    if (draw.ghost) {
        style.faces = true;
        style.translucent = true;
        style.shaded = true;
        style.occluded = true;
        pullFaces = true;
        colourView = DebugView::SeeThrough;
    }
    // Marks and ghosts drawn into an HDR scene the tonemap follows take the
    // values it maps back onto their colours' hue; nothing else moves. Edges
    // and dots laid over the view are drawn into that scene as marks are.
    const bool linearColours = (marksOnly || draw.ghost || style.edgesOver || style.verticesOver) &&
                               frame_.tonemap && core::IsHdrSceneFormat(draw.target.rtv);
    const core::MeshOverlayColors colors =
        linearColours ? core::MeshOverlayColorsFor(colourView, view->teamColor, background_, curve_,
                                                   selected_, hovered_)
                      : core::MeshOverlayColorsFor(colourView, view->teamColor, background_, 0.0f,
                                                   selected_, hovered_);

    cmd->BindShaderResource(gfx::ShaderStage::Vertex, 17, g.elements);
    // Every overlay draw binds a table at t18, so no product ever reads an
    // unbound slot: this actor's on palette Path A, this geoset's on Path B,
    // or one of zeroes (EDIT_MODE_SKIN_DESIGN.md §4.1).
    cmd->BindShaderResource(gfx::ShaderStage::Vertex, 18, SlotTableFor(*view, draw.geoIdx));

    bool weightFaces = false;
    bool weightDots = false;
    bool markedDots = false;
    u32 tint = 0; // what a faces pass of its own tints by, when it is not the marks
    const bool hardEdges = display != nullptr && display->hardEdges;
    // The display's own passes set these: its occlusion (x-ray draws through)
    // and what happens to the diagonals.
    bool displayed = false;
    bool displayOccluded = true;
    u32 diagonals = 0;
    auto issue = [&](core::MeshOverlayPass pass, bool markedOnly, u32 vertexCount) {
        if (vertexCount == 0)
            return;
        PsoKey key;
        key.vs = static_cast<u64>(draw.vs);
        key.pass = static_cast<u32>(pass);
        key.occluded = displayed ? displayOccluded : style.occluded;
        key.markedOnly = markedOnly;
        key.translucent = style.translucent && pass == core::MeshOverlayPass::Faces;
        key.facePass = facePass_;
        key.once = facePass_ == FacePass::Colour && pass == core::MeshOverlayPass::Faces &&
                   !markedOnly && !weightFaces;
        const OverlayTarget& target = faceWalk ? faceTarget_ : draw.target;
        key.rtv = target.rtv;
        key.extra0 = target.extra[0];
        key.extra1 = target.extra[1];
        key.extra2 = target.extra[2];
        key.extraCount = target.extraCount;
        key.dsv = target.dsv;
        key.keepAlpha = target.keepAlpha;
        const gfx::PipelineHandle pso = Pso(key);
        if (pso == gfx::PipelineHandle::Invalid)
            return;

        if (auto* c = static_cast<core::MeshOverlayCbData*>(gfxDev->MapBuffer(cb_))) {
            const bool faces = pass == core::MeshOverlayPass::Faces;
            *c = core::MeshOverlayCbData{};
            c->pass = static_cast<u32>(pass);
            c->flags = (targetEncodesSrgb_ ? core::kMeshOverlayTargetEncodesSrgb : 0u) |
                       (markedOnly && faces && !tint ? core::kMeshOverlayMarkedFacesOnly : 0u) |
                       (faces ? tint : displayed && display->soft ? core::kMeshOverlaySoft : 0u) |
                       (hardEdges && displayed && pass == core::MeshOverlayPass::Edges
                            ? core::kMeshOverlayHardEdges
                            : 0u) |
                       (markedOnly && !faces ? core::kMeshOverlayMarkedEdgesOnly : 0u) |
                       (style.shaded ? core::kMeshOverlayShadeFaces : 0u) |
                       (linearColours ? core::kMeshOverlayColorsLinear : 0u) |
                       (pullFaces && faces ? core::kMeshOverlayPullFaces : 0u) |
                       (weightFaces && faces ? core::kMeshOverlayWeightFaces : 0u) |
                       ((weightDots || markedDots) && pass == core::MeshOverlayPass::Vertices
                            ? core::kMeshOverlayWeightDots
                            : 0u) |
                       (pass == core::MeshOverlayPass::Edges ? diagonals : 0u);
            c->mark = mark;
            // Marked dots are a weight view's under its default Points: the
            // vertices with a state.
            c->weightView = markedDots ? core::PackWeightView(core::WeightView{})
                            : (weightFaces && faces) || weightDots
                                ? core::PackWeightView(view->model->overlay.weightView)
                                : 0u;
            c->vertexBase = g.layout.vertexBase;
            c->edgeBase = g.layout.edgeBase;
            c->faceBase = g.layout.faceBase;
            c->hover = hover;
            if (hover != 0) {
                // The outline's edges after the ids, as many as PackMeshHover counted.
                const usize ids = std::min<usize>(overlay.hoverIds.size(), core::kMeshHoverMax);
                const usize edges = std::min<usize>(overlay.hoverOutline.size(), core::kMeshHoverMax - ids);
                std::memcpy(c->hoverIds, overlay.hoverIds.data(), ids * sizeof(u32));
                if (edges != 0)
                    std::memcpy(c->hoverIds + ids, overlay.hoverOutline.data(), edges * sizeof(u32));
            }
            c->faceIdBase = g.layout.faceIdCount != 0 ? g.layout.faceIdBase : core::kMeshNoFaceIds;
            c->groupBase = g.layout.groupCount != 0 ? g.layout.groupBase : core::kMeshNoFaceIds;
            Copy4(c->diagonalColor, colors.diagonal);
            c->seamColor = core::PackOverlayColor(colors.seam);
            c->halfViewport[0] = halfViewport_[0];
            c->halfViewport[1] = halfViewport_[1];
            c->edgeWidth = kEdgeWidthPx;
            c->vertexSize = kVertexDotPx;
            c->depthPull = depthPull_;
            std::memcpy(c->clipToView, clipToView_, sizeof(clipToView_));
            Copy4(c->faceColor, colors.face);
            // A level's cage is in the neutral wire colour whatever the view,
            // and so are edges laid over a view that draws no surfaces: the
            // wireframe. Over surfaces they are the view's own dark edge.
            const bool wire = displayed || (style.edgesOver && !frame_.drawSurfaces);
            Copy4(c->edgeColor, wire && pass == core::MeshOverlayPass::Edges ? colors.wire : colors.edge);
            Copy4(c->vertexColor, colors.vertex);
            Copy4(c->selectedColor, colors.selected);
            Copy4(c->hoveredColor, colors.hovered);
            gfxDev->UnmapBuffer(cb_);
        }
        cmd->BindPipeline(pso);
        // Against the face pass's clear: a model may have set its own (the
        // `.m2` stencil marks) on its way here.
        if (key.once)
            cmd->SetStencilRef(0);
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, draw.cbSlot, cb_);
        cmd->Draw(vertexCount);
    };

    // A weight view's faces would cover the frame's dots, so it draws them itself.
    const bool weightsUp = style.weights && overlay.weightView.On() && !draw.ghost;
    const bool dots = style.vertices && !weightsUp;
    const bool hoveredFaces = hovered && overlay.hoverKind == core::MeshElementKind::Face;
    // See-Through's face pass draws the faces and the tints laid on them: the
    // depth walk the faces alone, the colour walk all three. The scene's Emit
    // then draws the rest.
    const bool facesDrawn = !faceWalk && facesDrawn_.contains({view->model, draw.geoIdx});
    const bool depthWalk = facePass_ == FacePass::Depth;
    // The group and soft tints first, so a selected or hovered face draws over
    // them: the marked faces' blend and depth.
    if (display != nullptr && !facesDrawn && !depthWalk)
        for (const u32 how : {display->groups && g.layout.groupCount != 0 ? core::kMeshOverlayGroupFaces : 0u,
                              display->soft ? core::kMeshOverlaySoft : 0u})
            if ((tint = how) != 0)
                issue(core::MeshOverlayPass::Faces, true, g.layout.faceCount * 3);
    tint = 0;
    if (style.faces) {
        if (!facesDrawn)
            issue(core::MeshOverlayPass::Faces, false, g.layout.faceCount * 3);
    } else if (g.markedFaces || mark != 0 || hoveredFaces) {
        issue(core::MeshOverlayPass::Faces, true, g.layout.faceCount * 3);
    }
    if (faceWalk) {
        if (weightsUp && !depthWalk) {
            weightFaces = true;
            style.translucent = true;
            issue(core::MeshOverlayPass::Faces, false, g.layout.faceCount * 3);
        }
        return;
    }
    if (display != nullptr && (display->cage || display->dots || display->markedEdges || display->markedDots)) {
        // The level's display replaces the frame's edges and dots for this
        // geoset: every edge but the diagonals (or with them, in their own
        // colour), the dots, and x-ray without the depth test. With either
        // switched off, its marked ones alone.
        displayed = true;
        displayOccluded = !display->xray;
        if (display->cage) {
            diagonals = display->diagonals ? core::kMeshOverlayShowDiagonals
                                           : core::kMeshOverlayHideDiagonals;
            issue(core::MeshOverlayPass::Edges, false, g.layout.edgeCount * 6);
            diagonals = 0;
        } else if (style.edges || display->markedEdges) {
            diagonals = core::kMeshOverlayHideDiagonals;
            displayed = !style.edges;
            issue(core::MeshOverlayPass::Edges, !style.edges, g.layout.edgeCount * 6);
            displayed = true;
            diagonals = 0;
        }
        if (display->dots || dots) {
            issue(core::MeshOverlayPass::Vertices, false, g.layout.vertexCount * 6);
        } else if (display->markedDots) {
            markedDots = true;
            issue(core::MeshOverlayPass::Vertices, false, g.layout.vertexCount * 6);
            markedDots = false;
        }
        displayed = false;
    } else {
        if (style.edges)
            issue(core::MeshOverlayPass::Edges, false, g.layout.edgeCount * 6);
        else if (markedEdgesOnly && Marked(*view, draw.geoIdx))
            issue(core::MeshOverlayPass::Edges, true, g.layout.edgeCount * 6);
        if (dots)
            issue(core::MeshOverlayPass::Vertices, false, g.layout.vertexCount * 6);
    }

    // The weight view, over whatever the geometry mode drew: the faces tinted
    // by what skins them, and a dot per vertex for the element states
    // (EDIT_MODE_SKIN_DESIGN.md §4.4). Its own passes, so a see-through frame
    // keeps its shaded faces underneath.
    if (weightsUp) {
        style.occluded = true;
        if (!facesDrawn) {
            weightFaces = true;
            style.translucent = true;
            issue(core::MeshOverlayPass::Faces, false, g.layout.faceCount * 3);
            weightFaces = false;
        }
        // The dots say what each vertex IS (§4.3); which of them get one is
        // §2.5's Points setting, which the shader reads off the packed view,
        // or every one where the frame draws its vertices.
        if (style.vertices || overlay.weightView.points != core::WeightPoints::None) {
            weightDots = !style.vertices;
            issue(core::MeshOverlayPass::Vertices, false, g.layout.vertexCount * 6);
            weightDots = false;
        }
    }
}

} // namespace whiteout::flakes::renderer::mesh_overlay

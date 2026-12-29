#include "renderer/imgui/imgui_renderer.h"

#if WDX_ENABLE_IMGUI

#include "compiled_shaders.h"
#include "renderer/bls/bls_shader_cache.h"
#include "renderer/imgui/flat_layer_pass.h"
#include "renderer/perf_zone.h"

#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::dear_imgui {

namespace {

// The BLS imgui VS declares a 4-attribute input signature
// (externals/Wc3Shaders/wc3_shaders/types/vs_io.slang::ImGuiVSInput):
//   ATTR0 float3 position
//   ATTR1 float3 _unused1    ← present in the OSGN, ignored by the shader
//   ATTR2 float4 vertColor
//   ATTR3 float2 uv
// ImDrawVert is only 20 bytes (pos2 / uv2 / col_u32), and the input assembler
// widens it: a missing z reads 0, a UNORM byte reads its share of one, and the
// unused attribute reads whatever lies at 0. So a frame's vertices are copied
// as they are, and the shader stays the shipped Blizzard one.
constexpr gfx::InputElement kNativeInput[] = {
    {"ATTR", 0, gfx::Format::R32G32_FLOAT, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 0},
    {"ATTR", 2, gfx::Format::R8G8B8A8_UNORM, 16},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 8},
};
constexpr gfx::InputElement kNativeConvertInput[] = {
    {"POSITION", 0, gfx::Format::R32G32_FLOAT, 0},
    {"COLOR", 0, gfx::Format::R8G8B8A8_UNORM, 16},
    {"TEXCOORD", 0, gfx::Format::R32G32_FLOAT, 8},
};
static_assert(sizeof(ImDrawVert) == 20 && offsetof(ImDrawVert, uv) == 8 && offsetof(ImDrawVert, col) == 16,
              "the native layouts read Dear ImGui's vertex as it is");

/// Where the layouts above have been seen to draw. Metal and WebGPU still get
/// the 48-byte vertex below: neither has been run with them.
bool ReadsNativeVertices(gfx::GfxApi api) {
    return api == gfx::GfxApi::D3D11 || api == gfx::GfxApi::D3D12 || api == gfx::GfxApi::Vulkan;
}

/// The shader's own vertex, written out from Dear ImGui's a frame.
struct EngineImGuiVert {
    f32 position[3];  // ATTR0
    f32 _unused[3];   // ATTR1
    f32 vertColor[4]; // ATTR2
    f32 uv[2];        // ATTR3
};
static_assert(sizeof(EngineImGuiVert) == 48,
              "Vertex layout must match BLS imgui VS input signature");

// ImGuiVSPerDraw at register(b2): 8 float4 of padding then 4 float4
// projection columns. The shader only reads cb2[8] / cb2[9] / cb2[11];
// cb2[10] is reserved for a future Z column.
struct ImGuiVsCb {
    f32 _pad[8 * 4];
    f32 projection[4 * 4]; // 4 columns, column-major
};
static_assert(sizeof(ImGuiVsCb) == 192, "ImGuiVSPerDraw layout drift");

constexpr u32 kVbMinFloor = 4096;
constexpr u32 kIbMinFloor = 8192;
/// Frames in a row a buffer is four times what the interface needs before it
/// is made smaller: about two seconds, past any popup.
constexpr u32 kFramesTooLarge = 120;

} // namespace

struct ImGuiRenderer::Impl {
    gfx::IGFXDevice* device = nullptr;
    bls::BlsShaderCache* shaderCache = nullptr;

    bls::BlsShader* vs = nullptr;
    bls::BlsShader* ps = nullptr;

    gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    // Colour-space-converting twin of `pso` for ImGui::Image draws whose
    // texture's sample space mismatches the RTV's: a UNORM texture holds
    // display bytes but an sRGB RTV expects linear (decode), an sRGB texture
    // arrives linear but a UNORM RTV expects display bytes (encode). Built
    // beside `pso` from the embedded imgui_convert entries; Invalid when they
    // didn't ship, which falls every draw back to the retail passthrough.
    gfx::PipelineHandle psoConvert = gfx::PipelineHandle::Invalid;
    // Every set built, by RTV format: the SD view draws into the UNORM back
    // buffer and HD into the sRGB one, so a frame can need both. The members
    // of the same names are the current format's; the map owns them.
    struct PsoSet {
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
        gfx::PipelineHandle psoConvert = gfx::PipelineHandle::Invalid;
        // The two without blending, for a scene's picture.
        gfx::PipelineHandle psoOpaque = gfx::PipelineHandle::Invalid;
        gfx::PipelineHandle psoConvertOpaque = gfx::PipelineHandle::Invalid;
    };
    std::map<gfx::Format, PsoSet> psoByFormat;
    gfx::PipelineHandle psoOpaque = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle psoConvertOpaque = gfx::PipelineHandle::Invalid;
    std::function<bool(gfx::TextureHandle)> isScenePicture;
    gfx::ShaderHandle convVs = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle convToLinearPs = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle convToDisplayPs = gfx::ShaderHandle::Invalid;
    bool rtvIsSrgb = false;
    // Cached attachment formats — used to rebuild the PSO when SetRtvFormat
    // sees a new colour-target format (macOS / WebGPU swapchains can land
    // on BGRA8 while the rest of the engine targets RGBA8).
    gfx::Format rtvFormat = gfx::Format::Unknown;
    gfx::Format dsvFormat = gfx::Format::Unknown;
    gfx::BufferHandle vsCb = gfx::BufferHandle::Invalid;
    gfx::TextureHandle fontAtlas = gfx::TextureHandle::Invalid;
    gfx::SamplerHandle sampler = gfx::SamplerHandle::Invalid;

    /// A frame's vertices or indices. It grows at once and gives back what a
    /// busy moment took.
    struct Stream {
        gfx::BufferHandle buffer = gfx::BufferHandle::Invalid;
        u32 capacity = 0;
        u32 tooLarge = 0; ///< Frames in a row it has been.
    };
    Stream vb;
    Stream ib;

    /// Draws the hosts' flat layers (flat_layer.h).
    std::unique_ptr<FlatLayerPass> flat;

    /// The buffer holds Dear ImGui's own vertices (ReadsNativeVertices).
    bool nativeVertices = false;
    u32 VertexStride() const {
        return nativeVertices ? sizeof(ImDrawVert) : sizeof(EngineImGuiVert);
    }

    // GPU state (PSO + CB + sampler + VB/IB) ready to bind. Set in the
    // ctor; doesn't depend on whether the host has created an ImGui
    // context yet.
    bool gpuReady = false;

    // The font atlas is built on demand from the active ImGui context the
    // first time Render() runs after one exists. The engine's
    // EnsureImGui() fires during Pipeline().InitDevice(), which a Max-
    // plugin host calls without ever creating an ImGui context — touching
    // ImGui::GetIO() there would crash. Hosts that *do* use ImGui (the
    // viewer) must just make sure ImGui::CreateContext() runs before the
    // first frame is rendered.
    bool fontReady = false;
};

namespace {

bool BuildFontAtlas(ImGuiRenderer::Impl& im) {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    if (!pixels || w <= 0 || h <= 0)
        return false;

    gfx::TextureDesc td;
    td.width = w;
    td.height = h;
    td.mipLevels = 1;
    td.arraySize = 1;
    // The PS sRGB-decode permute reads through an sRGB-typed SRV, which
    // matches how ImGui's default style colours are authored.
    td.format = gfx::Format::R8G8B8A8_UNORM_SRGB;
    td.usage = gfx::TextureUsage::ShaderResource;
    im.fontAtlas = im.device->CreateTexture(td, pixels);
    if (im.fontAtlas == gfx::TextureHandle::Invalid)
        return false;

    // ImGui stores per-draw texture identity as ImTextureID (ImU64 since
    // 1.92); we encode our gfx::TextureHandle (enum class : u64) verbatim
    // and reverse it inside Render().
    io.Fonts->SetTexID(static_cast<ImTextureID>(static_cast<u64>(im.fontAtlas)));
    return true;
}

bool EnsureStream(ImGuiRenderer::Impl& im, ImGuiRenderer::Impl::Stream& stream, u32 count, u32 floor,
                  u32 stride, gfx::BufferUsage usage) {
    const bool made = stream.buffer != gfx::BufferHandle::Invalid;
    const bool tooLarge = stream.capacity > floor && count < stream.capacity / 4;
    stream.tooLarge = tooLarge ? stream.tooLarge + 1 : 0;
    if (made && count <= stream.capacity && stream.tooLarge < kFramesTooLarge)
        return true;
    im.device->Destroy(stream.buffer);
    stream.capacity = std::max(tooLarge ? count * 2u : std::max(count, stream.capacity * 2u), floor);
    stream.tooLarge = 0;
    gfx::BufferDesc bd;
    bd.size = static_cast<u64>(stride) * stream.capacity;
    bd.usage = usage | gfx::BufferUsage::CpuWritable;
    stream.buffer = im.device->CreateBuffer(bd);
    return stream.buffer != gfx::BufferHandle::Invalid;
}

/// Whether every vertex of @p dc is at full alpha, so it hides what is under it.
bool TintIsOpaque(const ImDrawList& list, const ImDrawCmd& dc) {
    const ImDrawIdx* index = list.IdxBuffer.Data + dc.IdxOffset;
    return std::all_of(index, index + dc.ElemCount, [&](ImDrawIdx i) {
        return (list.VtxBuffer.Data[dc.VtxOffset + i].col >> IM_COL32_A_SHIFT) == 0xFFu;
    });
}

} // namespace

ImGuiRenderer::ImGuiRenderer(gfx::IGFXDevice& device, bls::BlsShaderCache& shaderCache,
                             gfx::Format rtvFormat, gfx::Format dsvFormat)
    : impl_(std::make_unique<Impl>()) {
    impl_->device = &device;
    impl_->nativeVertices = ReadsNativeVertices(device.GetApi());
    impl_->shaderCache = &shaderCache;
    impl_->flat = std::make_unique<FlatLayerPass>(device);

    impl_->vs = shaderCache.Acquire(gfx::ShaderStage::Vertex, "imgui");
    impl_->ps = shaderCache.Acquire(gfx::ShaderStage::Pixel, "imgui");
    if (!impl_->vs || impl_->vs->PermuteCount() == 0 || !impl_->ps ||
        impl_->ps->PermuteCount() == 0) {
        std::fprintf(stderr,
                     "[imgui] BLS shaders missing — imgui.bls not packaged? "
                     "vs=%p ps=%p\n",
                     (void*)impl_->vs, (void*)impl_->ps);
        return;
    }

    // Embedded conversion entries for mismatched-colour-space image draws
    // (see Impl::psoConvert). Same per-backend bytecode chooser the
    // post-process / blit paths use; 1-byte stubs mean "not built for this
    // backend" and leave the handles Invalid.
    {
        using namespace whiteout::flakes::Shaders;
        const u8* vsB = kImGuiConvertVS;
        usize vsN = sizeof(kImGuiConvertVS);
        const u8* linB = kImGuiToLinearPS;
        usize linN = sizeof(kImGuiToLinearPS);
        const u8* dspB = kImGuiToDisplayPS;
        usize dspN = sizeof(kImGuiToDisplayPS);
        const gfx::GfxApi api = device.GetApi();
        if (api == gfx::GfxApi::Vulkan) {
            vsB = kImGuiConvertVSSpv;
            vsN = sizeof(kImGuiConvertVSSpv);
            linB = kImGuiToLinearPSSpv;
            linN = sizeof(kImGuiToLinearPSSpv);
            dspB = kImGuiToDisplayPSSpv;
            dspN = sizeof(kImGuiToDisplayPSSpv);
        } else if (api == gfx::GfxApi::WebGPU) {
            vsB = kImGuiConvertVSWgsl;
            vsN = sizeof(kImGuiConvertVSWgsl);
            linB = kImGuiToLinearPSWgsl;
            linN = sizeof(kImGuiToLinearPSWgsl);
            dspB = kImGuiToDisplayPSWgsl;
            dspN = sizeof(kImGuiToDisplayPSWgsl);
        } else if (api == gfx::GfxApi::Metal) {
            vsB = kImGuiConvertVSMtl;
            vsN = sizeof(kImGuiConvertVSMtl);
            linB = kImGuiToLinearPSMtl;
            linN = sizeof(kImGuiToLinearPSMtl);
            dspB = kImGuiToDisplayPSMtl;
            dspN = sizeof(kImGuiToDisplayPSMtl);
        }
        if (vsN > 1 && linN > 1 && dspN > 1) {
            impl_->convVs = device.CreateShader(gfx::ShaderStage::Vertex, vsB, vsN);
            impl_->convToLinearPs = device.CreateShader(gfx::ShaderStage::Pixel, linB, linN);
            impl_->convToDisplayPs = device.CreateShader(gfx::ShaderStage::Pixel, dspB, dspN);
        }
    }

    impl_->dsvFormat = dsvFormat;
    // PSO is built lazily by SetRtvFormat below. Doing it eagerly here
    // would lock in whatever rtvFormat the caller guessed at ctor time —
    // but the actual swapchain backbuffer format isn't known until the
    // first swap chain is created, which happens after EnsureImGui. On
    // macOS / WebGPU / Dawn-D3D12 the swapchain ends up BGRA8 instead of
    // RGBA8 and the eager PSO mismatches the renderpass, silently dropping
    // every UI draw (and the present blit alongside it).

    gfx::BufferDesc cbd;
    cbd.size = sizeof(ImGuiVsCb);
    cbd.usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable;
    // The CB is mapped once per Render() — no need for a huge ring.
    cbd.ringSlotsHint = 64;
    impl_->vsCb = device.CreateBuffer(cbd);

    gfx::SamplerDesc sd;
    sd.minFilter = gfx::Filter::Linear;
    sd.magFilter = gfx::Filter::Linear;
    sd.addressU = gfx::AddressMode::Clamp;
    sd.addressV = gfx::AddressMode::Clamp;
    sd.addressW = gfx::AddressMode::Clamp;
    impl_->sampler = device.CreateSampler(sd);

    impl_->gpuReady = true;

    // Seed the PSO with the format the caller predicted; SetRtvFormat
    // will rebuild it if RenderPipeline updates us with the actual
    // swapchain format before the first draw.
    SetRtvFormat(rtvFormat);

    // ImGui 1.92+ asserts inside ImGui::NewFrame() if the atlas hasn't
    // been built and the backend hasn't opted into
    // ImGuiBackendFlags_RendererHasTextures. Build it now if a context
    // exists; for hosts that don't use ImGui (Max plugin) we just skip
    // and the lazy path in Render() never fires either.
    if (ImGui::GetCurrentContext()) {
        // Each draw's base vertex is its list's plus `VtxOffset`, so a list
        // past 64k vertices splits instead of wrapping its 16-bit indices.
        ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        if (BuildFontAtlas(*impl_)) {
            impl_->fontReady = true;
        } else {
            std::fprintf(stderr, "[imgui] font atlas build FAILED in ctor\n");
        }
    }
}

ImGuiRenderer::~ImGuiRenderer() {
    if (!impl_ || !impl_->device)
        return;
    for (const auto& [format, set] : impl_->psoByFormat) {
        for (const gfx::PipelineHandle pso : {set.pso, set.psoConvert, set.psoOpaque, set.psoConvertOpaque})
            if (pso != gfx::PipelineHandle::Invalid)
                impl_->device->Destroy(pso);
    }
    if (impl_->convVs != gfx::ShaderHandle::Invalid)
        impl_->device->Destroy(impl_->convVs);
    if (impl_->convToLinearPs != gfx::ShaderHandle::Invalid)
        impl_->device->Destroy(impl_->convToLinearPs);
    if (impl_->convToDisplayPs != gfx::ShaderHandle::Invalid)
        impl_->device->Destroy(impl_->convToDisplayPs);
    if (impl_->vsCb != gfx::BufferHandle::Invalid)
        impl_->device->Destroy(impl_->vsCb);
    if (impl_->fontAtlas != gfx::TextureHandle::Invalid)
        impl_->device->Destroy(impl_->fontAtlas);
    if (impl_->sampler != gfx::SamplerHandle::Invalid)
        impl_->device->Destroy(impl_->sampler);
    if (impl_->vb.buffer != gfx::BufferHandle::Invalid)
        impl_->device->Destroy(impl_->vb.buffer);
    if (impl_->ib.buffer != gfx::BufferHandle::Invalid)
        impl_->device->Destroy(impl_->ib.buffer);
    if (impl_->shaderCache) {
        impl_->shaderCache->Release(impl_->vs);
        impl_->shaderCache->Release(impl_->ps);
    }
    // Drop ImGui's reference to the destroyed atlas if a context is still
    // alive (the host owns the context lifetime).
    if (ImGui::GetCurrentContext())
        ImGui::GetIO().Fonts->SetTexID(ImTextureID_Invalid);
}

void ImGuiRenderer::SetScenePictureTest(std::function<bool(gfx::TextureHandle)> isScenePicture) {
    impl_->isScenePicture = std::move(isScenePicture);
}

void ImGuiRenderer::InvalidateFontAtlas() {
    if (!impl_ || !impl_->device || !ImGui::GetCurrentContext())
        return;
    if (impl_->fontAtlas != gfx::TextureHandle::Invalid) {
        // The frames in flight still sample it.
        impl_->device->WaitIdle();
        impl_->device->Destroy(impl_->fontAtlas);
        impl_->fontAtlas = gfx::TextureHandle::Invalid;
    }
    impl_->fontReady = BuildFontAtlas(*impl_);
    if (!impl_->fontReady)
        std::fprintf(stderr, "[imgui] font atlas rebuild FAILED\n");
}

bool ImGuiRenderer::IsReady() const {
    return impl_ && impl_->gpuReady && impl_->pso != gfx::PipelineHandle::Invalid;
}

void ImGuiRenderer::SetRtvFormat(gfx::Format rtvFormat) {
    if (!impl_ || !impl_->device)
        return;
    if (rtvFormat == gfx::Format::Unknown)
        return;
    if (impl_->pso != gfx::PipelineHandle::Invalid && impl_->rtvFormat == rtvFormat)
        return;
    const bool srgbTarget = (rtvFormat == gfx::Format::R8G8B8A8_UNORM_SRGB ||
                             rtvFormat == gfx::Format::B8G8R8A8_UNORM_SRGB);
    if (auto it = impl_->psoByFormat.find(rtvFormat); it != impl_->psoByFormat.end()) {
        impl_->pso = it->second.pso;
        impl_->psoConvert = it->second.psoConvert;
        impl_->psoOpaque = it->second.psoOpaque;
        impl_->psoConvertOpaque = it->second.psoConvertOpaque;
        impl_->rtvIsSrgb = srgbTarget;
        impl_->rtvFormat = rtvFormat;
        return;
    }
    if (!impl_->vs || impl_->vs->PermuteCount() == 0 || !impl_->ps ||
        impl_->ps->PermuteCount() == 0)
        return;
    impl_->pso = gfx::PipelineHandle::Invalid;
    impl_->psoConvert = gfx::PipelineHandle::Invalid;
    impl_->psoOpaque = gfx::PipelineHandle::Invalid;
    impl_->psoConvertOpaque = gfx::PipelineHandle::Invalid;

    // PS permute 0 = HAS_SRGB_DECODE on, permute 1 = passthrough. Pick by the
    // target view: an _SRGB RTV re-encodes linear→sRGB on store, so we decode
    // ImGui's sRGB-authored vertex colours to linear first and let the hardware
    // re-encode (HD: the post-tonemap sRGB swap chain). A plain UNORM RTV is
    // gamma-space — the SD classic path writes gamma values straight out — so
    // decoding there would darken the UI with no re-encode to compensate; pass
    // the colours through unchanged instead.
    u32 psPerm = srgbTarget ? 0u : 1u;
    if (psPerm >= impl_->ps->PermuteCount())
        psPerm = 0u; // single-permute build — fall back to whatever shipped

    static const gfx::InputElement kImGuiInput[] = {
        {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0},
        {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12},
        {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24},
        {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40},
    };

    gfx::GraphicsPipelineDesc pd;
    pd.vs = impl_->vs->Handle(0);
    pd.ps = impl_->ps->Handle(psPerm);
    if (impl_->nativeVertices)
        pd.inputLayout = kNativeInput;
    else
        pd.inputLayout = kImGuiInput;
    pd.topology = gfx::PrimitiveTopology::TriangleList;
    pd.blend.enable = true;
    pd.blend.srcColor = gfx::BlendFactor::SrcAlpha;
    pd.blend.dstColor = gfx::BlendFactor::InvSrcAlpha;
    pd.blend.opColor = gfx::BlendOp::Add;
    pd.blend.srcAlpha = gfx::BlendFactor::One;
    pd.blend.dstAlpha = gfx::BlendFactor::InvSrcAlpha;
    pd.blend.opAlpha = gfx::BlendOp::Add;
    pd.depthStencil.depthTest = false;
    pd.depthStencil.depthWrite = false;
    pd.rasterizer.cull = gfx::CullMode::None;
    pd.rasterizer.frontCCW = true;
    // ImGui drives clip rects via per-command scissors. Without this the
    // d3d12 / vulkan backends ignore SetScissor entirely.
    pd.rasterizer.scissorEnable = true;
    pd.rtvFormat = rtvFormat;
    pd.dsvFormat = impl_->dsvFormat;
    impl_->pso = impl_->device->CreateGraphicsPipeline(pd);
    if (impl_->pso == gfx::PipelineHandle::Invalid) {
        std::fprintf(stderr, "[imgui] PSO creation FAILED (rtvFormat=%d)\n",
                     static_cast<int>(rtvFormat));
        return;
    }
    const auto createOpaque = [&] {
        gfx::GraphicsPipelineDesc opaque = pd;
        opaque.blend = {};
        return impl_->device->CreateGraphicsPipeline(opaque);
    };
    impl_->psoOpaque = createOpaque();

    // Twin PSO for image draws whose texture arrives in the other colour
    // space (see Impl::psoConvert): decode the texel on an sRGB RTV, encode it
    // on a UNORM one. Same fixed-function state, different shader pair — and
    // its own layout over the same 48-byte vertex: the convert VS reads three
    // digit-free semantics (see imgui_convert.slang), skipping the engine
    // vertex's ATTR1 padding by offset.
    static const gfx::InputElement kImGuiConvertInput[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, 0},
        {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, 24},
        {"TEXCOORD", 0, gfx::Format::R32G32_FLOAT, 40},
    };
    if (impl_->convVs != gfx::ShaderHandle::Invalid) {
        const gfx::ShaderHandle convPs =
            srgbTarget ? impl_->convToLinearPs : impl_->convToDisplayPs;
        if (convPs != gfx::ShaderHandle::Invalid) {
            pd.vs = impl_->convVs;
            pd.ps = convPs;
            if (impl_->nativeVertices)
                pd.inputLayout = kNativeConvertInput;
            else
                pd.inputLayout = kImGuiConvertInput;
            impl_->psoConvert = impl_->device->CreateGraphicsPipeline(pd);
            if (impl_->psoConvert == gfx::PipelineHandle::Invalid)
                std::fprintf(stderr, "[imgui] convert PSO creation FAILED (rtvFormat=%d)\n",
                             static_cast<int>(rtvFormat));
            impl_->psoConvertOpaque = createOpaque();
        }
    }

    impl_->psoByFormat[rtvFormat] = {impl_->pso, impl_->psoConvert, impl_->psoOpaque, impl_->psoConvertOpaque};
    impl_->rtvIsSrgb = srgbTarget;
    impl_->rtvFormat = rtvFormat;
}

void ImGuiRenderer::Render(gfx::IGFXCommandList& cmd, i32 viewportW, i32 viewportH) {
    if (!IsReady())
        return;
    if (!ImGui::GetCurrentContext())
        return;

    Impl& im = *impl_;

    // First frame after a context appears: build the font atlas. Done
    // here rather than in the ctor because a Max-plugin host calls
    // EnsureImGui() (via Pipeline().InitDevice) without ever creating an
    // ImGui context; touching io.Fonts there would crash.
    if (!im.fontReady) {
        ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        if (!BuildFontAtlas(im)) {
            std::fprintf(stderr, "[imgui] font atlas build FAILED\n");
            return;
        }
        im.fontReady = true;
    }

    ImDrawData* draw = ImGui::GetDrawData();
    if (!draw || draw->CmdListsCount == 0 || draw->TotalVtxCount == 0 || viewportW <= 0 ||
        viewportH <= 0)
        return;

    if (!EnsureStream(im, im.vb, static_cast<u32>(draw->TotalVtxCount), kVbMinFloor, im.VertexStride(),
                      gfx::BufferUsage::Vertex) ||
        !EnsureStream(im, im.ib, static_cast<u32>(draw->TotalIdxCount), kIbMinFloor, sizeof(ImDrawIdx),
                      gfx::BufferUsage::Index))
        return;

    // The vertices into the mapped buffer, as they are or, where the layout at
    // the top of this file does not draw, written out as EngineImGuiVert.
    // Indices come through as ImDrawIdx with a per-drawlist vertex offset
    // folded in so the merged VB+IB can issue one BindVertexBuffer /
    // BindIndexBuffer for the whole frame.
    auto* vDst = static_cast<u8*>(im.device->MapBuffer(im.vb.buffer));
    auto* iDst = static_cast<ImDrawIdx*>(im.device->MapBuffer(im.ib.buffer));
    if (!vDst || !iDst) {
        if (vDst)
            im.device->UnmapBuffer(im.vb.buffer);
        if (iDst)
            im.device->UnmapBuffer(im.ib.buffer);
        return;
    }
    u32 vtxOffset = 0;
    u32 idxOffset = 0;
    struct ListRange {
        u32 vtxBase;
        u32 idxBase;
        const ImDrawList* list;
    };
    std::vector<ListRange> ranges;
    ranges.reserve(static_cast<usize>(draw->CmdListsCount));

    for (int n = 0; n < draw->CmdListsCount; ++n) {
        const ImDrawList* list = draw->CmdLists[n];
        const ImDrawVert* vSrc = list->VtxBuffer.Data;
        const i32 vCount = list->VtxBuffer.Size;
        if (im.nativeVertices)
            std::memcpy(vDst, vSrc, sizeof(ImDrawVert) * static_cast<usize>(vCount));
        auto* engine = reinterpret_cast<EngineImGuiVert*>(vDst);
        for (i32 i = 0; i < vCount && !im.nativeVertices; ++i) {
            const ImDrawVert& s = vSrc[i];
            const u32 c = s.col;
            // ImU32 is RGBA8 packed (R in low byte) per imconfig.h default.
            // Every field, in order: the memory is write-combined.
            engine[i] = {{s.pos.x, s.pos.y, 0.0f},
                         {0.0f, 0.0f, 0.0f},
                         {((c >> 0) & 0xFFu) / 255.0f, ((c >> 8) & 0xFFu) / 255.0f, ((c >> 16) & 0xFFu) / 255.0f,
                          ((c >> 24) & 0xFFu) / 255.0f},
                         {s.uv.x, s.uv.y}};
        }

        const ImDrawIdx* iSrc = list->IdxBuffer.Data;
        const i32 iCount = list->IdxBuffer.Size;
        std::memcpy(iDst, iSrc, sizeof(ImDrawIdx) * static_cast<usize>(iCount));

        ranges.push_back({vtxOffset, idxOffset, list});
        vDst += static_cast<usize>(im.VertexStride()) * static_cast<usize>(vCount);
        iDst += iCount;
        vtxOffset += static_cast<u32>(vCount);
        idxOffset += static_cast<u32>(iCount);
    }

    im.device->UnmapBuffer(im.vb.buffer);
    im.device->UnmapBuffer(im.ib.buffer);

    // Column-major 2D orthographic. ImGui's DisplayPos / DisplaySize lets a
    // host (multi-viewport, retina, etc.) put the visible UI somewhere
    // other than (0, 0). We bake (-1 - 2*L/W, 1 + 2*T/H) into the
    // translation column so the PS sees correct NDC coords regardless.
    const f32 L = draw->DisplayPos.x;
    const f32 T = draw->DisplayPos.y;
    const f32 W = draw->DisplaySize.x;
    const f32 H = draw->DisplaySize.y;
    if (W <= 0.0f || H <= 0.0f)
        return;
    const f32 fbScaleX = draw->FramebufferScale.x > 0.0f ? draw->FramebufferScale.x : 1.0f;
    const f32 fbScaleY = draw->FramebufferScale.y > 0.0f ? draw->FramebufferScale.y : 1.0f;

    if (void* p = im.device->MapBuffer(im.vsCb)) {
        ImGuiVsCb cb{};
        // col0 (cb2[8])
        cb.projection[0] = 2.0f / W;
        cb.projection[1] = 0.0f;
        cb.projection[2] = 0.0f;
        cb.projection[3] = 0.0f;
        // col1 (cb2[9])
        cb.projection[4] = 0.0f;
        cb.projection[5] = -2.0f / H;
        cb.projection[6] = 0.0f;
        cb.projection[7] = 0.0f;
        // col2 (cb2[10]) — unused by the shader, zero
        cb.projection[8] = 0.0f;
        cb.projection[9] = 0.0f;
        cb.projection[10] = 1.0f;
        cb.projection[11] = 0.0f;
        // col3 (cb2[11]) — translation
        cb.projection[12] = -1.0f - 2.0f * L / W;
        cb.projection[13] = 1.0f + 2.0f * T / H;
        cb.projection[14] = 0.0f;
        cb.projection[15] = 1.0f;
        std::memcpy(p, &cb, sizeof(cb));
        im.device->UnmapBuffer(im.vsCb);
    }

    gfx::TextureHandle lastTex = gfx::TextureHandle::Invalid;
    gfx::PipelineHandle boundPso = im.pso;
    gfx::PipelineHandle blendPso = im.pso;  // the current texture's
    gfx::PipelineHandle opaquePso = im.pso; // the same for a draw with no see-through tint
    const auto bindState = [&] {
        cmd.BindPipeline(im.pso);
        cmd.BindVertexBuffer(0, im.vb.buffer, im.VertexStride());
        cmd.BindIndexBuffer(im.ib.buffer,
                            sizeof(ImDrawIdx) == 2 ? gfx::Format::R16_UINT : gfx::Format::R32_UINT);
        // The retail VS reads the projection at b2; the convert VS (an engine
        // shader with default slot assignment) reads the same buffer at b0. Both
        // stay bound for the whole submit so pipeline swaps need no CB traffic.
        cmd.BindConstantBuffer(gfx::ShaderStage::Vertex, 2, im.vsCb);
        cmd.BindConstantBuffer(gfx::ShaderStage::Vertex, 0, im.vsCb);
        cmd.BindSampler(gfx::ShaderStage::Pixel, 0, im.sampler);
        boundPso = im.pso;
        lastTex = gfx::TextureHandle::Invalid;
    };
    bindState();

    gfx::Viewport vp;
    vp.x = 0.0f;
    vp.y = 0.0f;
    vp.width = static_cast<f32>(viewportW);
    vp.height = static_cast<f32>(viewportH);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    cmd.SetViewport(vp);

    // What a draw callback finds, and what it leaves bound is bound over after.
    FlatTarget target{cmd, *im.flat};
    target.clip[0] = 2.0f / W;
    target.clip[1] = -2.0f / H;
    target.clip[2] = -1.0f - 2.0f * L / W;
    target.clip[3] = 1.0f + 2.0f * T / H;
    target.pixelScale = fbScaleX;
    target.rtv = im.rtvFormat;
    target.dsv = im.dsvFormat;
    target.srgb = im.rtvIsSrgb;
    void*& renderState = ImGui::GetPlatformIO().Renderer_RenderState;
    renderState = &target;

    for (const ListRange& r : ranges) {
        const ImDrawList* list = r.list;
        for (int c = 0; c < list->CmdBuffer.Size; ++c) {
            const ImDrawCmd& dc = list->CmdBuffer[c];
            if (dc.UserCallback == ImDrawCallback_ResetRenderState) {
                bindState();
                continue;
            }
            if (!dc.UserCallback && dc.ElemCount == 0)
                continue;

            // Clip rects are in display units, the scissor in framebuffer
            // pixels: on a Retina Mac one point is two pixels.
            const f32 clipMinX = (dc.ClipRect.x - L) * fbScaleX;
            const f32 clipMinY = (dc.ClipRect.y - T) * fbScaleY;
            const f32 clipMaxX = (dc.ClipRect.z - L) * fbScaleX;
            const f32 clipMaxY = (dc.ClipRect.w - T) * fbScaleY;
            if (clipMaxX <= clipMinX || clipMaxY <= clipMinY)
                continue;

            gfx::Scissor sc;
            sc.x = std::max(0, static_cast<i32>(clipMinX));
            sc.y = std::max(0, static_cast<i32>(clipMinY));
            sc.width = std::min(viewportW, static_cast<i32>(clipMaxX)) - sc.x;
            sc.height = std::min(viewportH, static_cast<i32>(clipMaxY)) - sc.y;
            if (sc.width <= 0 || sc.height <= 0)
                continue;
            cmd.SetScissor(sc);
            if (dc.UserCallback) {
                dc.UserCallback(list, &dc);
                bindState();
                continue;
            }

            const auto tex = static_cast<gfx::TextureHandle>(static_cast<u64>(dc.GetTexID()));
            const gfx::TextureHandle bind =
                (tex != gfx::TextureHandle::Invalid) ? tex : im.fontAtlas;
            if (bind != lastTex) {
                // Normalise the texel's colour space to the RTV's per draw: a
                // sampled texel arrives linear from an sRGB-typed texture and
                // display-referred from a UNORM one, and whichever disagrees
                // with this frame's RTV goes through the convert pipeline
                // instead of the retail passthrough. The font atlas is exempt:
                // its texels are colourless coverage (RGB 1.0, both transfer
                // curves fix 1.0) and the retail pair is its reference
                // handling, so every vector-UI draw stays on retail bytecode.
                const bool wantConvert = im.psoConvert != gfx::PipelineHandle::Invalid &&
                                         bind != im.fontAtlas &&
                                         im.device->IsTextureSrgb(bind) != im.rtvIsSrgb;
                blendPso = wantConvert ? im.psoConvert : im.pso;
                opaquePso = blendPso;
                if (bind != im.fontAtlas && im.isScenePicture && im.isScenePicture(bind)) {
                    const gfx::PipelineHandle opaque = wantConvert ? im.psoConvertOpaque : im.psoOpaque;
                    if (opaque != gfx::PipelineHandle::Invalid)
                        opaquePso = opaque;
                }
                cmd.BindShaderResource(gfx::ShaderStage::Pixel, 0, bind);
                lastTex = bind;
            }
            // A picture that is fading blends still.
            const gfx::PipelineHandle want =
                opaquePso != blendPso && TintIsOpaque(*list, dc) ? opaquePso : blendPso;
            if (want != boundPso) {
                cmd.BindPipeline(want);
                boundPso = want;
            }

            cmd.DrawIndexed(dc.ElemCount, r.idxBase + dc.IdxOffset,
                            static_cast<i32>(r.vtxBase + dc.VtxOffset));
        }
    }

    renderState = nullptr;

    // Restore a full-target scissor so any work the pipeline does after
    // RenderFrame's tonemap + imgui block (none today, but hypothetically a
    // future overlay pass) doesn't inherit the last ImGui clip rect.
    gfx::Scissor full;
    full.x = 0;
    full.y = 0;
    full.width = viewportW;
    full.height = viewportH;
    cmd.SetScissor(full);
}

} // namespace whiteout::flakes::renderer::dear_imgui

#endif // WDX_ENABLE_IMGUI

#include "renderer/profiles/wow/wow_light_buffer.h"

#include "compiled_shaders.h"
#include "renderer/core/surface_vocabulary.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/profiles/wow/wmo_surface_table.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

// 12.1 draws the omni records 32 at a time.
constexpr u32 kBatch = 32;

// Mirrors LightBufferCB in wow_light_buffer.slang.
struct LightBufferConstants {
    Matrix44f invViewProj;
    Matrix44f viewToWorld;
    f32 cameraPos[4] = {};
    f32 cameraForward[4] = {};
    f32 viewport[4] = {};
    f32 count[4] = {};
    f32 lightPos[kBatch][4] = {};
    f32 lightColor[kBatch][4] = {};
    Vector4f lightOuter[kBatch] = {};
    Vector4f lightShape[kBatch] = {};
    Vector4f lightAxis[kBatch] = {};
    Vector4f lightCone[kBatch] = {};
};

// `LightBuffer_BuildOmniFromCM2Light`: the span never below 1e-5.
f32 InvRange(const WowPointLight& light) {
    return 1.0f / std::max(light.attenuationEnd - light.attenuationStart, 1.0e-5f);
}

} // namespace

namespace {

// `Noise1D_HermiteSmooth01`'s table, 0x143838A90.
constexpr u32 kNoiseTable[64] = {
    0x9927148E, 0x08C7AAFD, 0x1F3EE6D5, 0xDA55BBF6, 0x6A4AA075, 0xFF97BDE8, 0x9FBC9BDE, 0x46A18A81,
    0x63E30B6E, 0x5D6C7A76, 0xCA69D388, 0x25B947C3, 0x3FA2AB83, 0xBA7C41A6, 0x0195ACE5, 0xC109CF7E,
    0x717062D9, 0x0205DB8D, 0x54EF8724, 0x3037D4C6, 0x7BCB1BD0, 0xECD8E4B8, 0xDCADCE49, 0xC494A913,
    0x0DAE398F, 0x0EDD5218, 0x85F5FA78, 0x6DAFD258, 0x3B53B2A4, 0xBE50A551, 0x11F42DFC, 0xF1169848,
    0x663DDF86, 0x2F2E445E, 0x176B0736, 0xB64C298B, 0xE75F89E2, 0xE121A7CD, 0xED65C94D, 0x239CEEFE,
    0x04B77D33, 0x402A9A9E, 0xF35B10B3, 0x921C7782, 0x571E4E20, 0x8C067222, 0xFB732C67, 0xBF0AC259,
    0x0CF95C79, 0x68121A28, 0x42193474, 0xF884C0B1, 0x9D15F038, 0x6F3AF260, 0x91EB90B4, 0x61357F1D,
    0x5603325A, 0x932BC5A3, 0x434B0F80, 0x3CE0A8F7, 0x2664D196, 0x4FCC45D7, 0xB5E9B0C8, 0xEA31D600,
};

u32 Ror(u32 v, u32 n) {
    return (v >> n) | (v << (32u - n));
}

// One lattice point's hash.
u32 NoiseHash(i32 k) {
    const u32 v = static_cast<u32>(k);
    const u32 h = v ^ Ror(v, 11) ^ Ror(v, 21);
    return kNoiseTable[h & 63] ^ Ror(kNoiseTable[(h >> 6) & 63], 31) ^
           Ror(kNoiseTable[(h >> 12) & 63], 30) ^ Ror(kNoiseTable[(h >> 18) & 63], 29);
}

f32 BitsToFloat(u32 bits) {
    f32 f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// The index of the largest (and smallest) |channel|, with the client's tie order.
u32 MaxChannel(const Vector3f& c) {
    const f32 r = std::fabs(c.x), g = std::fabs(c.y), b = std::fabs(c.z);
    if (r <= g)
        return g <= b ? 2u : 1u;
    return r <= b ? 2u : 0u;
}

u32 MinChannel(const Vector3f& c) {
    const f32 r = std::fabs(c.x), g = std::fabs(c.y), b = std::fabs(c.z);
    if (r >= g)
        return g > b ? 2u : 1u;
    return r >= b ? 2u : 0u;
}

f32 Channel(const Vector3f& c, u32 i) {
    return i == 0 ? c.x : (i == 1 ? c.y : c.z);
}

} // namespace

f32 WowFlickerNoise(f64 x) {
    // The client's floor: one below the truncation, unless x is not negative.
    i32 i = static_cast<i32>(x) - 1;
    if (-x <= x)
        i = static_cast<i32>(x);
    const f32 f = static_cast<f32>(x - static_cast<f64>(i));
    const u32 a = NoiseHash(i);
    const u32 b = NoiseHash(i + 1);
    const f32 gA = BitsToFloat(((a & 0xFFFFu) + 0x800000u) << 7) - 3.0f;
    const f32 gB = BitsToFloat(((b & 0xFFFFu) + 0x800000u) << 7) - 3.0f;
    const f32 vA = BitsToFloat(((a >> 10) & 0x3FFFC0u) + 0x40400000u) - 3.0f;
    const f32 dV =
        BitsToFloat(((b >> 10) & 0x3FFFC0u) - ((a >> 10) & 0x3FFFC0u) + 0x40400000u) - 3.0f;
    const f32 f2 = f * f;
    const f32 s = ((((f - 2.0f) * f2 + f) * gA + (f2 * f - f2) * gB) + ((3.0f - (f + f)) * f2 * dV + vA)) *
                      0.75f +
                  0.125f;
    return (3.0f - (s + s)) * (s * s);
}

Vector3f WowRgbToHsv(const Vector3f& rgb) {
    const auto out = [](f32 v) { return v < 0.0f || v > 1.0f; };
    if (out(rgb.x) || out(rgb.y) || out(rgb.z))
        return {-1.0f, 0.0f, 0.0f};
    const u32 hi = MaxChannel(rgb);
    const u32 lo = MinChannel(rgb);
    Vector3f hsv{-1.0f, 0.0f, Channel(rgb, hi)};
    if (hsv.z == 0.0f)
        return hsv;
    const f32 range = Channel(rgb, hi) - Channel(rgb, lo);
    hsv.y = range / Channel(rgb, hi);
    if (hsv.y == 0.0f)
        return hsv;
    f32 h = hi == 0 ? (rgb.y - rgb.z) / range
                    : (hi == 1 ? (rgb.z - rgb.x) / range + 2.0f : (rgb.x - rgb.y) / range + 4.0f);
    h *= 60.0f;
    hsv.x = h < 0.0f ? h + 360.0f : h;
    return hsv;
}

Vector3f WowHsvToRgb(const Vector3f& hsv) {
    const f32 h = hsv.x, s = hsv.y, v = hsv.z;
    const bool hueOut = h < 0.0f || h > 360.0f;
    if (hueOut || v < 0.0f || v > 1.0f) {
        // A grey keeps its value; anything else malformed is black.
        if (hueOut && h == -1.0f && s == 0.0f)
            return {v, v, v};
        return {0.0f, 0.0f, 0.0f};
    }
    if (s < 0.0f || s > 1.0f)
        return {0.0f, 0.0f, 0.0f};
    if (s == 0.0f)
        return {v, v, v};
    const f32 sector = h * 0.016666668f;
    const i32 k = std::min(static_cast<i32>(sector), 5);
    const f32 fr = sector - static_cast<f32>(k);
    const f32 p = (1.0f - s) * v;
    const f32 q = (1.0f - fr * s) * v;
    const f32 t = (1.0f - (1.0f - fr) * s) * v;
    switch (k) {
    case 0:
        return {v, t, p};
    case 1:
        return {q, v, p};
    case 2:
        return {p, v, t};
    case 3:
        return {p, q, v};
    case 4:
        return {t, p, v};
    default:
        return {v, p, q};
    }
}

Vector3f WowFlickerLight(const Vector3f& color, const WowLightFlicker& flicker, u32 timeMs,
                         f32 phase) {
    switch (flicker.mode) {
    case 1: {
        const f32 x = (static_cast<f32>(timeMs % 62831u) * 0.001f + phase) * flicker.speed;
        const f32 v = std::sin(x) * flicker.amount * 0.5f;
        return {std::max(color.x + v, 0.0f), std::max(color.y + v, 0.0f),
                std::max(color.z + v, 0.0f)};
    }
    case 2:
    case 3: {
        const f32 x = (static_cast<f32>(timeMs % 60000u) * 0.001f + phase) * flicker.speed;
        Vector3f hsv = WowRgbToHsv(color);
        const f32 n = WowFlickerNoise(static_cast<f64>(x));
        f32 value = 0.0f;
        if (flicker.mode == 2) {
            const f32 lifted = (n - 0.5f) * flicker.amount + hsv.z;
            if (lifted >= 0.0f)
                value = std::min(lifted, 1.0f);
        } else if (n >= 0.5f && flicker.amount >= 0.0f) {
            value = std::min(flicker.amount, 1.0f);
        }
        hsv.z = value;
        return WowHsvToRgb(hsv);
    }
    default:
        return color;
    }
}

std::vector<WowPointLight> CollectWowPointLights(const model::ActorManager::Map& actors) {
    // Only the actors that can carry a light, in handle order: the buffer is a
    // float sum, so its order is fixed.
    std::vector<std::pair<u32, const model::Actor*>> wmos, m2s;
    for (const auto& [h, actor] : actors) {
        const model::Actor* a = actor.get();
        if (!a)
            continue;
        if (a->shadingModel == core::ShadingModelId::WmoUber)
            wmos.emplace_back(h, a);
        else if (a->shadingModel == core::ShadingModelId::M2Combiners && !a->render.activeLights.empty())
            m2s.emplace_back(h, a);
    }
    std::sort(wmos.begin(), wmos.end());
    std::sort(m2s.begin(), m2s.end());

    std::vector<WowPointLight> out;
    // The world's lights ahead of the models' (`LightBuffer_Render`): each
    // WMO placement's for this frame (StepWmoLights).
    for (const auto& [h, a] : wmos) {
        const core::ISurfaceTable* t = a->render.surfaceTable.get();
        if (!t || t->Product() != core::ProductId::Wow || a->parentVisibility <= 0.0f)
            continue;
        const auto& frame = static_cast<const WmoSurfaceTable*>(t)->FrameLights();
        out.insert(out.end(), frame.begin(), frame.end());
    }
    for (const auto& [h, a] : m2s) {
        if (a->parentVisibility <= 0.02f)
            continue;
        // The falloff is the model's scale times its pair, in world units here.
        const Matrix44f& world = a->ScaledWorldTransform();
        const f32 scale = std::sqrt(world.data[0][0] * world.data[0][0] +
                                    world.data[0][1] * world.data[0][1] +
                                    world.data[0][2] * world.data[0][2]);
        for (const auto& L : a->render.activeLights) {
            if (!L.enabled || L.kind != model::FrameState::LightKind::Omni)
                continue;
            WowPointLight p;
            p.position = L.worldPos;
            p.color = L.diffuse;
            p.attenuationStart = L.attenStart * scale;
            p.attenuationEnd = L.attenEnd * scale;
            out.push_back(p);
        }
    }
    return out;
}

Vector3f WowPointLightTerm(const WowPointLight& light, const Vector3f& position,
                           const Vector3f& normal) {
    const Vector3f L{light.position.x - position.x, light.position.y - position.y,
                     light.position.z - position.z};
    const f32 distSq = L.x * L.x + L.y * L.y + L.z * L.z;
    if (distSq <= 0.0f)
        return {0.0f, 0.0f, 0.0f};
    const f32 inv = 1.0f / std::sqrt(distSq);
    const f32 d = distSq * inv;
    Vector3f col = light.color;
    if (light.blend) {
        const f32 t = std::clamp((d - light.blendFar) / (light.blendNear - light.blendFar), 0.0f, 1.0f);
        const f32 s = t * t * (3.0f - 2.0f * t);
        col = {light.outerColor.x + (light.color.x - light.outerColor.x) * s,
               light.outerColor.y + (light.color.y - light.outerColor.y) * s,
               light.outerColor.z + (light.color.z - light.outerColor.z) * s};
    }
    const Vector3f& a = light.axis;
    const f32 reach = light.spot ? std::max(-(a.x * L.x + a.y * L.y + a.z * L.z), 0.0f) : d;
    const f32 att = 1.0f - std::clamp((reach - light.attenuationStart) * InvRange(light), 0.0f, 1.0f);
    const f32 ndl = std::max((L.x * normal.x + L.y * normal.y + L.z * normal.z) * inv, 0.0f);
    const Vector3f c{col.x * att, col.y * att, col.z * att};
    f32 cone = 1.0f;
    if (light.spot) {
        const f32 cosA = std::max(-(a.x * L.x + a.y * L.y + a.z * L.z) * inv, 0.0f);
        const f32 range = 1.0f / std::max(light.cosInner - light.cosOuter, 0.01f);
        cone = cosA < light.cosOuter ? 0.0f
               : light.cosInner >= cosA ? std::pow(std::abs((cosA - light.cosOuter) * range), light.falloff)
                                        : 1.0f;
    }
    return {c.x * c.x * ndl * cone, c.y * c.y * ndl * cone, c.z * c.z * ndl * cone};
}

WowLightRows WowLightRowsOf(const WowPointLight& light) {
    WowLightRows r;
    r.posStart = {light.position.x, light.position.y, light.position.z, light.attenuationStart};
    r.colorInv = {light.color.x, light.color.y, light.color.z, InvRange(light)};
    r.outer = {light.outerColor.x, light.outerColor.y, light.outerColor.z, light.blend ? 1.0f : 0.0f};
    r.shape = {light.blendNear, light.blendFar, light.spot ? 1.0f : 0.0f, light.falloff};
    r.axis = {light.axis.x, light.axis.y, light.axis.z, 0.0f};
    r.cone = {light.cosInner, light.cosOuter, 1.0f / std::max(light.cosInner - light.cosOuter, 0.01f), 0.0f};
    return r;
}

void WowLightBufferService::Init(gfx::IGFXDevice& gfx, gfx::GfxApi api) {
    gfx_ = &gfx;
    using namespace whiteout::flakes::Shaders;
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                  const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
        const u8* b = api == gfx::GfxApi::Vulkan   ? spv
                      : api == gfx::GfxApi::WebGPU ? wgsl
                      : api == gfx::GfxApi::Metal  ? mtl
                                                   : dxbc;
        const usize n = api == gfx::GfxApi::Vulkan   ? spvN
                        : api == gfx::GfxApi::WebGPU ? wgslN
                        : api == gfx::GfxApi::Metal  ? mtlN
                                                     : dxbcN;
        return n > 1 ? gfx_->CreateShader(stage, b, n) : gfx::ShaderHandle::Invalid;
    };
#define WDX_LIGHT_BUFFER_BLOB(name)                                                                \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_LIGHT_BUFFER_BLOB(WowLightBufferVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_LIGHT_BUFFER_BLOB(WowLightBufferPS));
#undef WDX_LIGHT_BUFFER_BLOB
    cb_ = gfx_->CreateBuffer({
        .size = sizeof(LightBufferConstants),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    if (vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid)
        std::fprintf(stderr, "[wow] light buffer disabled: missing shader\n");
}

void WowLightBufferService::Shutdown() {
    if (!gfx_)
        return;
    if (pso_ != gfx::PipelineHandle::Invalid)
        gfx_->Destroy(pso_);
    pso_ = gfx::PipelineHandle::Invalid;
    for (gfx::ShaderHandle* s : {&vs_, &ps_}) {
        if (*s != gfx::ShaderHandle::Invalid)
            gfx_->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    if (cb_ != gfx::BufferHandle::Invalid)
        gfx_->Destroy(cb_);
    cb_ = gfx::BufferHandle::Invalid;
    gfx_ = nullptr;
}

bool WowLightBufferService::Run(gfx::IGFXCommandList* cmd, std::span<const WowPointLight> lights,
                                const WowLightBufferView& view, gfx::TextureHandle dst) {
    if (!cmd || !gfx_ || vs_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        dst == gfx::TextureHandle::Invalid || view.depthCopy == gfx::TextureHandle::Invalid ||
        view.normals == gfx::TextureHandle::Invalid)
        return false;
    if (pso_ == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d{};
        d.vs = vs_;
        d.ps = ps_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        // Every light adds.
        d.blend.enable = true;
        d.blend.srcColor = gfx::BlendFactor::One;
        d.blend.dstColor = gfx::BlendFactor::One;
        d.blend.srcAlpha = gfx::BlendFactor::One;
        d.blend.dstAlpha = gfx::BlendFactor::One;
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        d.rtvFormat = kFormat;
        pso_ = gfx_->CreateGraphicsPipeline(d);
        if (pso_ == gfx::PipelineHandle::Invalid)
            return false;
    }

    LightBufferConstants c;
    c.invViewProj = Matrix44f::inverse(view.view * view.projection).transpose();
    c.viewToWorld = Matrix44f::inverse(view.view).transpose();
    const Vector4f axis = DepthCopyViewAxis(view.view, view.projection, view.cameraPos);
    c.cameraPos[0] = view.cameraPos.x;
    c.cameraPos[1] = view.cameraPos.y;
    c.cameraPos[2] = view.cameraPos.z;
    c.cameraForward[0] = axis.x;
    c.cameraForward[1] = axis.y;
    c.cameraForward[2] = axis.z;
    c.viewport[0] = static_cast<f32>(view.width);
    c.viewport[1] = static_cast<f32>(view.height);

    const f32 black[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    cmd->BeginRenderPass(dst, gfx::TextureHandle::Invalid, black, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height), 0, 1});
    cmd->BindPipeline(pso_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, view.depthCopy);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, view.normals);
    for (usize first = 0; first < lights.size(); first += kBatch) {
        const usize n = std::min<usize>(kBatch, lights.size() - first);
        c.count[0] = static_cast<f32>(n);
        for (usize i = 0; i < n; ++i) {
            const WowPointLight& L = lights[first + i];
            c.lightPos[i][0] = L.position.x;
            c.lightPos[i][1] = L.position.y;
            c.lightPos[i][2] = L.position.z;
            c.lightPos[i][3] = L.attenuationStart;
            c.lightColor[i][0] = L.color.x;
            c.lightColor[i][1] = L.color.y;
            c.lightColor[i][2] = L.color.z;
            c.lightColor[i][3] = InvRange(L);
            const WowLightRows rows = WowLightRowsOf(L);
            c.lightOuter[i] = rows.outer;
            c.lightShape[i] = rows.shape;
            c.lightAxis[i] = rows.axis;
            c.lightCone[i] = rows.cone;
        }
        if (void* p = gfx_->MapBuffer(cb_)) {
            std::memcpy(p, &c, sizeof(c));
            gfx_->UnmapBuffer(cb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, cb_);
        cmd->Draw(3, 0);
    }
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, gfx::TextureHandle::Invalid);
    cmd->EndRenderPass();
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::wow

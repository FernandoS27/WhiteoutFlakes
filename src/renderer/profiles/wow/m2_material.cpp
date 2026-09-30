#include "m2_material.h"

#include <algorithm>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

using BF = gfx::BlendFactor;

// EGxBlend, reached through s_gxBlend = {0, 1, 2, 10, 3, 4, 5, 13}. Separate
// alpha factors matter: Add writes Zero/One so an additive splat cannot erase
// the destination alpha a later blend reads.
constexpr gfx::BlendDesc kBlendTable[static_cast<usize>(M2Blend::Count)] = {
    // Opaque, AlphaKey — blending off; AlphaKey differs only in its alpha test.
    {.enable = false},
    {.enable = false},
    // Alpha — GxBlend_Alpha
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
    // NoAlphaAdd — GxBlend_NoAlphaAdd. Colour already carries its intensity.
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::One,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::One},
    // Add — GxBlend_Add
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::One,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::One},
    // Mod — GxBlend_Mod
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::Zero,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::Zero},
    // Mod2x — GxBlend_Mod2x
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::SrcColor,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::SrcAlpha},
    // BlendAdd — GxBlend_BlendAdd, i.e. premultiplied "over".
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
};

// s_fogModeList. Indexed by M2BLEND, not EGxBlend — the values only line up
// that way, which the wiki does not say.
constexpr M2FogMode kFogTable[static_cast<usize>(M2Blend::Count)] = {
    M2FogMode::FogColor,  // Opaque
    M2FogMode::FogColor,  // AlphaKey
    M2FogMode::FogColor,  // Alpha
    M2FogMode::Black,     // NoAlphaAdd
    M2FogMode::Black,     // Add
    M2FogMode::White,     // Mod
    M2FogMode::HalfWhite, // Mod2x
    M2FogMode::Black,     // BlendAdd
};

} // namespace

M2Blend M2BlendFromRaw(u16 blendingMode) {
    return blendingMode < static_cast<u16>(M2Blend::Count) ? static_cast<M2Blend>(blendingMode)
                                                           : M2Blend::Opaque;
}

gfx::BlendDesc M2BlendDesc(M2Blend mode) {
    return kBlendTable[static_cast<usize>(mode)];
}

u8 M2ShaderBlend(M2Blend mode) {
    // {1, 2, 0, 0, 0, 0, 0, 4}; 12.1 sends AlphaKey to 3, alpha to coverage,
    // only under MSAA.
    switch (mode) {
    case M2Blend::Opaque:
        return 1;
    case M2Blend::AlphaKey:
        return 2;
    case M2Blend::BlendAdd:
        return 4;
    default:
        return 0;
    }
}

Vector4f M2UnpackColor(u32 argb) {
    const auto channel = [argb](u32 shift) {
        return static_cast<f32>((argb >> shift) & 0xFFu) * 0.0039215689f;
    };
    return {channel(16), channel(8), channel(0), channel(24)};
}

M2FogMode M2FogModeFor(M2Blend mode) {
    return kFogTable[static_cast<usize>(mode)];
}

bool M2InOpaqueList(M2Blend mode, f32 elementAlpha, f32 fade) {
    return mode <= M2Blend::AlphaKey && elementAlpha >= 0.99999f && fade >= 1.0f;
}

M2LightSource M2LightSourceFor(bool opaqueList, u16 materialFlags, bool lightBuffer) {
    if (opaqueList && lightBuffer)
        return M2LightSource::LightBuffer;
    return (materialFlags & kM2ClusterLights) ? M2LightSource::Clusters : M2LightSource::None;
}

M2ShadowSource M2ShadowSourceFor(bool sceneShadows, u16 materialFlags, M2LightSource light) {
    if (!sceneShadows || (materialFlags & (kM2Unlit | kM2NoShadows)))
        return M2ShadowSource::None;
    return light == M2LightSource::LightBuffer ? M2ShadowSource::Mask : M2ShadowSource::Cascades;
}

bool M2LightingEnabled(M2Blend mode, u16 materialFlags) {
    if (materialFlags & kM2Unlit)
        return false;
    return mode != M2Blend::Mod && mode != M2Blend::Mod2x;
}

Vector3f M2CombinerInput(M2Blend mode, const Vector3f& batchColor, const Vector3f& geosetColor) {
    if (mode == M2Blend::Mod)
        return {1.0f, 1.0f, 1.0f};
    if (mode == M2Blend::Mod2x)
        return {0.5f, 0.5f, 0.5f};
    return {batchColor.x * geosetColor.x, batchColor.y * geosetColor.y,
            batchColor.z * geosetColor.z};
}

M2BatchColor M2BatchColorFor(M2Blend mode, bool lit, const Vector3f& trackColor,
                             const Vector3f& geosetColor, const Vector3f& diffuse,
                             const Vector3f& emissive, f32 elementAlpha, f32 fade,
                             bool transparentPass) {
    M2BatchColor out;
    const Vector3f c{trackColor.x * diffuse.x, trackColor.y * diffuse.y, trackColor.z * diffuse.z};
    out.in = M2CombinerInput(mode, c, geosetColor);
    // The emissive joins the three ambients on a lit batch, and the colour on
    // an unlit one, which 12.1's vertex shader saturates; Mod and Mod2x write
    // their constants and take neither.
    if (mode != M2Blend::Mod && mode != M2Blend::Mod2x) {
        if (lit)
            out.ambientAdd = emissive;
        else
            out.in = {std::clamp(out.in.x + emissive.x, 0.0f, 1.0f),
                      std::clamp(out.in.y + emissive.y, 0.0f, 1.0f),
                      std::clamp(out.in.z + emissive.z, 0.0f, 1.0f)};
    }
    out.alpha = transparentPass ? elementAlpha * fade : elementAlpha;
    return out;
}

M2DrawState M2StateFor(M2Blend mode, u16 materialFlags, bool mirrored) {
    M2DrawState s;
    s.blend = M2BlendDesc(mode);
    s.shaderBlend = M2ShaderBlend(mode);

    // Always tested. SetupMaterial picks between two GxDSState presets on
    // kM2NoDepthWrite alone — {3,7} and {1,7}, differing in the write bit — and
    // never reads kM2NoDepthTest at all.
    s.depth.depthTest = true;
    s.depth.depthWrite = (materialFlags & kM2NoDepthWrite) == 0;
    s.depth.depthCompare = gfx::CompareOp::LessEqual;

    s.raster.cull = (materialFlags & kM2TwoSided) ? gfx::CullMode::None
                    : mirrored                    ? gfx::CullMode::Front
                                                  : gfx::CullMode::Back;
    s.raster.frontCCW = true;

    s.fog = (materialFlags & kM2Unfogged) ? M2FogMode::Disabled : M2FogModeFor(mode);
    s.lit = M2LightingEnabled(mode, materialFlags);
    return s;
}

bool M2InPrepass(M2Blend mode, f32 elementAlpha, u16 materialFlags, u32 materialLayer) {
    return mode <= M2Blend::AlphaKey && elementAlpha >= 0.99999f &&
           (materialFlags & kM2NoDepthWrite) == 0 && materialLayer == 0;
}

M2DepthRow M2DepthRowFor(bool prepass, bool overPrepass, u16 materialFlags) {
    if (prepass)
        return M2DepthRow::Mark;
    if (materialFlags & kM2NoDepthWrite)
        return M2DepthRow::NoWrite;
    if (materialFlags & kM2ForceDepthTwin)
        return M2DepthRow::Mark;
    return overPrepass ? M2DepthRow::Equal : M2DepthRow::Write;
}

gfx::DepthStencilDesc M2DepthStencilFor(M2DepthRow row) {
    gfx::DepthStencilDesc d;
    d.depthTest = true;
    d.depthWrite = row == M2DepthRow::Write || row == M2DepthRow::Mark;
    d.depthCompare = row == M2DepthRow::Equal ? gfx::CompareOp::Equal : gfx::CompareOp::LessEqual;
    // The model's class mark; the reference is set per draw.
    if (row == M2DepthRow::Mark) {
        d.stencilTest = true;
        d.stencilCompare = gfx::CompareOp::Always;
        d.stencilPass = gfx::StencilOp::Replace;
    }
    return d;
}

} // namespace whiteout::flakes::renderer::profiles::wow

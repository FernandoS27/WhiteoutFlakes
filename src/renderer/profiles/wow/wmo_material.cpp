#include "wmo_material.h"

#include <array>

namespace whiteout::flakes::renderer::profiles::wow {

WmoBatchStates WmoBatchStateFor(u32 materialFlags, u32 blendMode, u32 shader, bool transBatch,
                                u32 groupFlags, bool hasVertexColors, bool unlitList) {
    const u32 cls = blendMode <= 1 ? 1u : 2u;
    const u32 cull = ~(materialFlags << 10) & 0x1000u; // two-sided (0x4) turns it off
    const u32 common = cls | cull | ((shader & 0x1Fu) << 3) | (((blendMode & 0xFu) | 0x1000u) << 8);
    const bool unlit = (materialFlags & 0x1u) != 0;
    const bool window = (materialFlags & 0x20u) != 0;
    const u32 unlitMode = hasVertexColors ? 0x2000u : 0u; // mode 1, or 0 without MOCV

    WmoBatchStates s;
    if (transBatch) {
        // Both lights, lerped by the vertex's interior weight (bit 28), the
        // second the interior ambient (mode 3), with fog on both sides unless
        // the material is unfogged.
        u32 v = unlit ? (common | unlitMode | 0x10000000u)
                      : (common | (window ? 0x10008000u : 0x10004000u));
        v &= 0xF0F1FFFFu;
        const u32 fogged = ~materialFlags & 0x2u;
        v |= (fogged | (fogged << 8) | 0x60u) << 17;
        s.slot1 = v;
        s.slot0 = (v & 0xF1FFFFFFu) | (~(materialFlags << 24) & 0x2000000u);
    } else if ((groupFlags & 0x48u) != 0) {
        u32 v = unlit ? (common | unlitMode) : (common | 0x4000u);
        v = (v & 0xFFF5FFFFu) | 0x40000u;
        if (unlitList)
            v = (v & 0xFFF31FFFu) | ((hasVertexColors ? 27u : 24u) << 13);
        s.slot1 = v;
        s.slot0 = v;
    } else {
        // Interior: the ambient triple, or the window colours; F_UNLIT is not
        // read here.
        u32 v = common | (window ? 0x8000u : 0x6000u);
        v = (v & 0xFFF51FFFu) | ((window ? 44u : 43u) << 13);
        s.slot1 = v;
        s.slot0 = (v & 0xFFF1FFFFu) | 0x20000u;
    }
    return s;
}

bool WmoUnlitListed(u32 rootFileId) {
    constexpr std::array<u32, 4> kList = {454431, 530283, 530285, 530287};
    for (u32 id : kList) {
        if (id == rootFileId)
            return true;
    }
    return false;
}

WmoUvGenerators WmoUvGeneratorsFor(u32 shader) {
    switch (shader) {
    case 3:
    case 5:
    case 24:
        return {{0, 3, 0}};
    case 6:
    case 9:
    case 13:
    case 15:
    case 19:
        return {{0, 1, 0}};
    case 7:
        return {{0, 1, 3}};
    case 8:
        return {{0, 5, 0}};
    case 11:
    case 12:
    case 17:
        return {{0, 99, 1}};
    case 18:
    case 20:
        return {{0, 1, 6}};
    case 22:
        return {{7, 1, 8}};
    default:
        return {{0, 0, 0}};
    }
}

f32 WmoEnvUvMode(u32 shader) {
    return (shader == 11 || shader == 12 || shader == 17) ? 2.0f : 0.0f;
}

u8 WmoAlphaMode(u32 blendMode) {
    switch (blendMode & 0xFu) {
    case 0:
        return 1;
    case 1:
        return 2; // 3, alpha to coverage, only under MSAA
    case 13:
        return 4;
    default:
        return 0;
    }
}

gfx::BlendDesc WmoBlendDesc(u32 blendMode) {
    using BF = gfx::BlendFactor;
    switch (blendMode & 0xFu) {
    case 2: // Alpha
        return {.enable = true,
                .srcColor = BF::SrcAlpha,
                .dstColor = BF::InvSrcAlpha,
                .srcAlpha = BF::One,
                .dstAlpha = BF::InvSrcAlpha};
    case 3: // Add
        return {.enable = true,
                .srcColor = BF::SrcAlpha,
                .dstColor = BF::One,
                .srcAlpha = BF::Zero,
                .dstAlpha = BF::One};
    case 4: // Mod
        return {.enable = true,
                .srcColor = BF::DstColor,
                .dstColor = BF::Zero,
                .srcAlpha = BF::DstAlpha,
                .dstAlpha = BF::Zero};
    case 5: // Mod2x
        return {.enable = true,
                .srcColor = BF::DstColor,
                .dstColor = BF::SrcColor,
                .srcAlpha = BF::DstAlpha,
                .dstAlpha = BF::SrcAlpha};
    case 6: // ModAdd
        return {.enable = true,
                .srcColor = BF::DstColor,
                .dstColor = BF::One,
                .srcAlpha = BF::DstAlpha,
                .dstAlpha = BF::One};
    case 7: // InvSrcAlphaAdd
        return {.enable = true,
                .srcColor = BF::InvSrcAlpha,
                .dstColor = BF::One,
                .srcAlpha = BF::InvSrcAlpha,
                .dstAlpha = BF::One};
    case 8: // InvSrcAlphaOpaque
        return {.enable = true,
                .srcColor = BF::InvSrcAlpha,
                .dstColor = BF::Zero,
                .srcAlpha = BF::InvSrcAlpha,
                .dstAlpha = BF::Zero};
    case 9: // SrcAlphaOpaque
        return {.enable = true,
                .srcColor = BF::SrcAlpha,
                .dstColor = BF::Zero,
                .srcAlpha = BF::SrcAlpha,
                .dstAlpha = BF::Zero};
    case 10: // NoAlphaAdd
        return {.enable = true,
                .srcColor = BF::One,
                .dstColor = BF::One,
                .srcAlpha = BF::Zero,
                .dstAlpha = BF::One};
    case 12: // Screen
        return {.enable = true,
                .srcColor = BF::InvDstColor,
                .dstColor = BF::One,
                .srcAlpha = BF::One,
                .dstAlpha = BF::Zero};
    case 13: // BlendAdd
        return {.enable = true,
                .srcColor = BF::One,
                .dstColor = BF::InvSrcAlpha,
                .srcAlpha = BF::One,
                .dstAlpha = BF::InvSrcAlpha};
    case 14:
        return {.enable = true,
                .srcColor = BF::One,
                .dstColor = BF::One,
                .srcAlpha = BF::One,
                .dstAlpha = BF::One};
    case 15:
        return {.enable = true,
                .srcColor = BF::DstAlpha,
                .dstColor = BF::InvSrcAlpha,
                .srcAlpha = BF::One,
                .dstAlpha = BF::One};
    default:
        // Opaque, AlphaKey; and ConstantAlpha (11), whose device constant the
        // WMO path never sets.
        return {.enable = false};
    }
}

f32 WmoSidnWeight(f32 dayFraction) {
    // {(0.25, 1), (0.29167, 0), (0.75, 0), (0.79167, 1)}, wrapping round midnight.
    constexpr f32 kDawnStart = 0.25f, kDawnEnd = 0.29167f;
    constexpr f32 kDuskStart = 0.75f, kDuskEnd = 0.79167f;
    const f32 t = dayFraction - static_cast<f32>(static_cast<i32>(dayFraction));
    if (t < kDawnStart || t >= kDuskEnd)
        return 1.0f;
    if (t < kDawnEnd)
        return 1.0f - (t - kDawnStart) / (kDawnEnd - kDawnStart);
    if (t < kDuskStart)
        return 0.0f;
    return (t - kDuskStart) / (kDuskEnd - kDuskStart);
}

} // namespace whiteout::flakes::renderer::profiles::wow

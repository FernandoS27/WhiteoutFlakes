#include "sc2_sheet_layer.h"

#include "texture_bakes.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::sc2sheet {

namespace {

// LAYR flag bits (m3::TextureLayerFlag) and the one WhiteoutLib leaves unnamed.
constexpr u32 kLayerWrapU = 0x4;
constexpr u32 kLayerWrapV = 0x8;
constexpr u32 kLayerInvert = 0x10;
constexpr u32 kLayerClamp = 0x20;
constexpr u32 kLayerAddOrMultiply = 0x40 | 0x80;
constexpr u32 kLayerSolid = 0x400;
constexpr u32 kLayerRandomOffset = 0x2000;
constexpr u32 kClassDoodad = 2;

/// `M3ComposeUvTransform` (m3_model_adapter.cpp): about the centre, the
/// offset in source space ahead of the rotation; only angle.z reaches 2D.
void ComposeUv(const Vector2f& offset, const Vector3f& angle, const Vector2f& tiling, Layer& L) {
    const f32 c = std::cos(angle.z);
    const f32 s = std::sin(angle.z);
    const f32 cx = 0.5f + offset.x;
    const f32 cy = 0.5f + offset.y;
    L.r0 = {tiling.x * c, -tiling.x * s, tiling.x * (s * cy - c * cx) + 0.5f};
    L.r1 = {tiling.y * s, tiling.y * c, tiling.y * (-s * cx - c * cy) + 0.5f};
}

/// The parts of a layer its slot does not change: the texture and the UVs.
void ResolveSource(const nat::M3TextureLayer& src, const Sc2CornTextureFetch& fetch, Layer& L) {
    const u32 flags = Bits(src.flags);
    const std::string path = CleanPath(src.texturePath);
    L.solid = (flags & kLayerSolid) != 0;
    L.active = L.solid || !path.empty();
    if (!L.active)
        return;
    L.src = &src;
    if (!L.solid)
        L.image = fetch ? fetch(path) : nullptr;
    L.wrapU = (flags & kLayerWrapU) != 0;
    L.wrapV = (flags & kLayerWrapV) != 0;
    L.mapping = Bits(src.uvMapping);
    L.randomOffset = (flags & kLayerRandomOffset) != 0;
    if (L.mapping != kUvFlipbook) {
        const Vector2f o = src.uvOffset.initValue;
        const Vector3f a = src.uvAngle.initValue;
        Vector2f t = src.uvTiling.initValue;
        t = {t.x != 0.0f ? t.x : 1.0f, t.y != 0.0f ? t.y : 1.0f};
        if (o.x != 0.0f || o.y != 0.0f || a.z != 0.0f || t.x != 1.0f || t.y != 1.0f)
            ComposeUv(o, a, t, L);
    }
    L.flat = L.mapping == 4 || L.mapping == 5 || (L.mapping >= 11 && L.mapping <= 15);
    if (L.flat && L.image != nullptr)
        L.mean = MeanTexel(*L.image);
}

} // namespace

std::string CleanPath(const std::string& raw) {
    const std::size_t nul = raw.find('\0');
    return nul == std::string::npos ? raw : raw.substr(0, nul);
}

const std::optional<nat::M3TextureLayer>& LayerIn(const nat::M3Standard& m, Sc2SheetLayer which) {
    switch (which) {
    case Sc2SheetLayer::Diffuse:
        return m.diffuseLayer;
    case Sc2SheetLayer::Decal:
        return m.decalLayer;
    case Sc2SheetLayer::Emissive1:
        return m.emissiveLayer1;
    case Sc2SheetLayer::Emissive2:
        return m.emissiveLayer2;
    case Sc2SheetLayer::Alpha1:
        return m.alphaLayer1;
    default:
        return m.alphaLayer2;
    }
}

Rgba MeanTexel(const tx::Texture& image) {
    // A grid of samples: a mean needs no more.
    constexpr u32 kGrid = 64;
    Rgba sum{0, 0, 0, 0};
    if (image.width() == 0 || image.height() == 0)
        return {1, 1, 1, 1};
    const u32 w = std::min(kGrid, image.width());
    const u32 h = std::min(kGrid, image.height());
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const Rgba t = SampleBilinear(image,
                                          {(static_cast<f32>(x) + 0.5f) / static_cast<f32>(w),
                                           (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h)},
                                          true, true);
            for (int k = 0; k < 4; ++k)
                sum[k] += t[k];
        }
    for (f32& v : sum)
        v /= static_cast<f32>(w * h);
    return sum;
}

Layer Resolve(const nat::M3Standard& m, Sc2SheetLayer which, const Sc2LayerPose& pose,
              const Sc2CornTextureFetch& fetch, std::vector<std::string>& notes) {
    Layer L;
    const std::optional<nat::M3TextureLayer>& src = LayerIn(m, which);
    if (!src)
        return L;
    ResolveSource(*src, fetch, L);
    if (!L.active)
        return L;
    const u32 flags = Bits(src->flags);
    if (!L.solid && L.image == nullptr)
        notes.push_back("its texture '" + CleanPath(src->texturePath) + "' did not decode; it bakes as white");
    if (L.flat)
        notes.push_back("its planar or screen-mapped layer is drawn as its texture's mean");
    L.mask = which == Sc2SheetLayer::Alpha1 || which == Sc2SheetLayer::Alpha2;
    L.channels = Bits(src->colorType);
    if (L.mask && L.channels == 0)
        L.channels = 2; // a mask samples its alpha unless the author picked a channel
    L.team = which == Sc2SheetLayer::Diffuse && L.channels == 1 && Bits(m.materialClass) != kClassDoodad;
    L.invert = (flags & kLayerInvert) != 0;
    L.clamp = (flags & kLayerClamp) != 0 && (flags & kLayerAddOrMultiply) != 0;
    Pose(L, pose);
    // The fresnel term with the quad facing the camera, where both spellings
    // of the facing ratio give 0 (`M3FresnelTerm`).
    const u32 fresnel = Bits(src->fresnelMode);
    if (fresnel != 0) {
        f32 f = std::pow(0.0001f, src->fresnelExponent);
        if (fresnel == 2)
            f = 1.0f - f;
        // The pair is the term's bias and scale.
        L.fresnel = std::clamp(f * src->fresnelMax + src->fresnelMin, 0.0f, 1.0f);
        notes.push_back("its fresnel layer is baked at a facing view");
    }
    return L;
}

Layer ResolveNormal(const nat::M3Standard& m, const Sc2CornTextureFetch& fetch) {
    Layer L;
    if (m.normalLayer)
        ResolveSource(*m.normalLayer, fetch, L);
    L.active = L.active && L.image != nullptr;
    return L;
}

void Pose(Layer& L, const Sc2LayerPose& pose) {
    if (L.src == nullptr)
        return;
    // A value a clip keys is taken as it is. One nothing keys rests as
    // authored, both unauthored sentinels read as white (`LayerTint`).
    if (pose.colour) {
        L.colour = *pose.colour;
    } else {
        const nat::M3ColorBGRA c = L.src->color.initValue;
        L.colour = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
        if (c.r == 0 && c.g == 0 && c.b == 0 && c.a == 0)
            L.colour = {1, 1, 1, 1};
    }
    L.multiply = pose.multiply ? *pose.multiply
                               : L.src->rgbMultiply.initValue > 0.0f ? L.src->rgbMultiply.initValue : 1.0f;
    L.add = pose.add ? *pose.add : L.src->rgbAdd.initValue;
    if (pose.mapAlpha)
        L.mapAlpha = std::clamp(*pose.mapAlpha, 0.0f, 1.0f);
    else
        L.mapAlpha = L.solid && L.mask ? std::clamp(L.src->mapAlpha.initValue, 0.0f, 1.0f) : 1.0f;
}

Rgba Value(const Layer& L, const Rgba& texel, const Vector3f& team) {
    const Rgba& s = L.solid ? L.colour : texel;
    Rgba v;
    switch (L.channels) {
    case 1:
        v = s;
        break;
    case 2:
        v = {s[3], s[3], s[3], s[3]};
        break;
    case 3:
        v = {s[0], s[0], s[0], s[0]};
        break;
    case 4:
        v = {s[1], s[1], s[1], s[1]};
        break;
    case 5:
        v = {s[2], s[2], s[2], s[2]};
        break;
    case 6: {
        const f32 luminance = s[0] * 0.3f + s[1] * 0.59f + s[2] * 0.11f;
        v = {luminance, luminance, luminance, luminance};
        break;
    }
    default:
        v = {s[0], s[1], s[2], 1.0f};
        break;
    }
    v[3] *= L.mapAlpha;
    if (L.team) {
        const f32 mask = std::clamp(s[3], 0.0f, 1.0f);
        v = {team.x + (v[0] - team.x) * mask, team.y + (v[1] - team.y) * mask, team.z + (v[2] - team.z) * mask, 1.0f};
    }
    for (int k = 0; k < 4; ++k) {
        if (L.invert)
            v[k] = 1.0f - v[k];
        v[k] = v[k] * L.multiply + L.add;
        if (L.clamp)
            v[k] = std::clamp(v[k], 0.0f, 1.0f);
        v[k] *= L.fresnel;
    }
    return v;
}

void ApplyOp(std::array<f32, 3>& base, const Rgba& layer, u32 op, const Vector3f& teamColour) {
    const f32 team[3] = {teamColour.x, teamColour.y, teamColour.z};
    for (int k = 0; k < 3; ++k) {
        switch (op) {
        case 1:
            base[k] = base[k] * layer[k] * 2.0f;
            break;
        case 2:
            base[k] = base[k] + layer[k] * layer[3];
            break;
        case 3:
            base[k] = base[k] + (layer[k] - base[k]) * layer[3];
            break;
        case 4:
            base[k] = base[k] + std::clamp(layer[3], 0.0f, 1.0f) * team[k];
            break;
        case 5:
            base[k] = base[k] + layer[3] * team[k];
            break;
        case 6:
            base[k] = base[k] + layer[k];
            break;
        default:
            base[k] = base[k] * layer[k];
            break;
        }
    }
}

bool ModFamily(u32 op) {
    return op == 0 || op == 1 || op == 3;
}

ColourTerms TermsOf(const nat::M3Standard& m, const std::array<bool, 4>& active) {
    ColourTerms out;
    out.base[0] = active[0];
    out.base[1] = active[1];
    if (active[2])
        (ModFamily(Bits(m.emissiveBlendMode1)) ? out.base : out.add)[2] = true;
    if (active[3])
        (ModFamily(Bits(m.emissiveBlendMode2)) && !out.add[2] ? out.base : out.add)[3] = true;
    return out;
}

TeamSplit Compose(const nat::M3Standard& m, const Layer* const (&layers)[4], const Rgba (&texels)[4],
                  const std::array<bool, 4>& on) {
    const u32 op1 = Bits(m.emissiveBlendMode1);
    const u32 op2 = Bits(m.emissiveBlendMode2);
    const f32 multiplier = m.hdrEmissiveMultiplier > 0.0f ? m.hdrEmissiveMultiplier : 1.0f;
    const auto has = [&](int k) { return on[k] && layers[k]->active; };
    const auto shade = [&](const Vector3f& team) {
        const auto value = [&](int k) { return Value(*layers[k], texels[k], team); };
        std::array<f32, 3> c{0.0f, 0.0f, 0.0f};
        if (has(0)) {
            const Rgba d = value(0);
            c = {d[0], d[1], d[2]};
        }
        if (has(1))
            ApplyOp(c, value(1), 3, team);
        std::array<f32, 3> e{0.0f, 0.0f, 0.0f};
        bool added = false;
        if (has(2)) {
            if (ModFamily(op1)) {
                ApplyOp(c, value(2), op1, team);
            } else {
                ApplyOp(e, value(2), op1, team);
                added = true;
            }
        }
        if (has(3)) {
            if (ModFamily(op2) && !added) {
                ApplyOp(c, value(3), op2, team);
            } else {
                ApplyOp(e, value(3), op2, team);
                added = true;
            }
        }
        if (added)
            for (int k = 0; k < 3; ++k)
                c[k] += e[k] * multiplier;
        return c;
    };
    TeamSplit out;
    out.base = shade({0.0f, 0.0f, 0.0f});
    const std::array<f32, 3> white = shade({1.0f, 1.0f, 1.0f});
    for (int k = 0; k < 3; ++k)
        out.team[k] = white[k] - out.base[k];
    return out;
}

} // namespace whiteout::flakes::sc2sheet

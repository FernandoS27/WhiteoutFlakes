#include "sc2_sheet_layer.h"

#include "texture_bakes.h"

#include <algorithm>
#include <cmath>
#include <numbers>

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
constexpr u32 kLayerFresnelTransform = 0x4000;
constexpr u32 kLayerFresnelNormalize = 0x8000;
constexpr u32 kLayerFresnelSaturate = 0x20000;
constexpr u32 kClassDoodad = 2;
/// Where Warcraft III's default camera is, seen from what it looks at: south,
/// and 56 degrees up.
constexpr f32 kSouth = 0.559f;
constexpr f32 kUp = 0.829f;

/// Whether @p layer says anything: a colour, or a texture.
bool Active(const std::optional<nat::M3TextureLayer>& layer) {
    return layer && ((Bits(layer->flags) & kLayerSolid) != 0 || !CleanPath(layer->texturePath).empty());
}

/// What the environment picture @p image shows on a quad that faces Warcraft
/// III's default camera: a spherical one is read by the reflection's x and z
/// (`BuildCubeFromSphereMap`).
Rgba EnvironmentTexel(const tx::Texture& image) {
    constexpr f32 kSpread = 0.2f; ///< The view it sweeps over, which stays on a cube's top.
    constexpr int kSteps = 4;
    constexpr u32 kTop = 4;
    const bool cube = image.layerCount() > kTop;
    const std::span<const u8> px = image.mipData(0, cube ? kTop : 0);
    const u32 w = image.width();
    const u32 h = image.height();
    if (w == 0 || h == 0 || px.size() < std::size_t{w} * h * 4)
        return {1, 1, 1, 1};
    Rgba sum{0, 0, 0, 0};
    for (int i = -kSteps; i <= kSteps; ++i)
        for (int j = -kSteps; j <= kSteps; ++j) {
            const f32 a = kSpread * static_cast<f32>(i) / static_cast<f32>(kSteps);
            const f32 b = kSpread * static_cast<f32>(j) / static_cast<f32>(kSteps);
            const Vector3f d{a, -kSouth + b * kUp, kUp + b * kSouth};
            const f32 length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            const f32 u = cube ? 0.5f + 0.5f * d.x / d.z : 0.5f + 0.5f * d.x / length;
            const f32 v = cube ? 0.5f - 0.5f * d.y / d.z : 0.5f - 0.5f * d.z / length;
            const u32 x = std::min(static_cast<u32>(std::max(u, 0.0f) * static_cast<f32>(w)), w - 1);
            const u32 y = std::min(static_cast<u32>(std::max(v, 0.0f) * static_cast<f32>(h)), h - 1);
            for (int k = 0; k < 4; ++k)
                sum[k] += px[(std::size_t{y} * w + x) * 4 + k] / 255.0f;
        }
    for (f32& v : sum)
        v /= static_cast<f32>((2 * kSteps + 1) * (2 * kSteps + 1));
    return sum;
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
    if (const std::optional<Sc2UvRows> cell = CellRows(src, src.currentFrame.initValue)) {
        L.r0 = (*cell)[0];
        L.r1 = (*cell)[1];
    } else if (L.mapping != kUvFlipbook) {
        const Vector2f o = src.uvOffset.initValue;
        const Vector3f a = src.uvAngle.initValue;
        const Vector2f t = src.uvTiling.initValue;
        if (o.x != 0.0f || o.y != 0.0f || a.z != 0.0f || t.x != 0.0f || t.y != 0.0f) {
            const Sc2UvRows rows = UvRows(o, a, t);
            L.r0 = rows[0];
            L.r1 = rows[1];
        }
    }
    L.flat = L.mapping == 4 || L.mapping == 5 || (L.mapping >= 11 && L.mapping <= 15);
    if (L.flat && L.image != nullptr)
        L.mean = MeanTexel(*L.image);
}

/// The eye of a layer that leans it (`FresnelRows`, m3_standard_shading.cpp),
/// for a quad that faces Warcraft III's default camera. Which way across the
/// quad is lost: a sheet turns with its quad, and the eye does not.
Vector2f EyeOf(const nat::M3TextureLayer& src) {
    const u32 flags = Bits(src.flags);
    if ((flags & kLayerFresnelTransform) == 0)
        return {0.0f, 1.0f};
    // From the eye, along the quad's right, its up and out of it; turned about
    // its up, then its right.
    const Vector2f& turn = src.fresnelRotation;
    const f32 out = -std::cos(turn.x);
    const f32 right = -std::sin(turn.x);
    const f32 up = -out * std::sin(turn.y);
    const f32 back = out * std::cos(turn.y);
    const Vector3f& mask = src.fresnelMask;
    const Vector3f& lean = src.fresnelTranslation;
    Vector3f v{right * mask.x + lean.x, (up * kUp - back * kSouth) * mask.y + lean.y,
               (up * kSouth + back * kUp) * mask.z + lean.z};
    const f32 length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if ((flags & kLayerFresnelNormalize) != 0 && length > 0.0f)
        v = {v.x / length, v.y / length, v.z / length};
    return {std::hypot(v.x, v.y * kUp + v.z * kSouth), v.y * kSouth - v.z * kUp};
}

/// How it reads its texel, and the light its fresnel does it in.
void Finish(Layer& L, const nat::M3TextureLayer& src, const nat::M3Standard& m, const Sc2CornTextureFetch& fetch) {
    const u32 flags = Bits(src.flags);
    L.channels = Bits(src.colorType);
    L.invert = (flags & kLayerInvert) != 0;
    L.clamp = (flags & kLayerClamp) != 0 && (flags & kLayerAddOrMultiply) != 0;
    L.eye = EyeOf(src);
    Face(L, 1.0f);
    const Layer normal = Turns(L) ? ResolveNormal(m, fetch) : Layer{};
    if (!normal.active)
        return;
    constexpr u32 kGrid = 32;
    f32 sum = 0.0f;
    for (u32 y = 0; y < kGrid; ++y)
        for (u32 x = 0; x < kGrid; ++x) {
            const Vector2f at{(static_cast<f32>(x) + 0.5f) / kGrid, (static_cast<f32>(y) + 0.5f) / kGrid};
            Face(L, FacingOf(SampleBilinear(*normal.image, at, true, true)));
            sum += L.fresnel;
        }
    L.fresnel = sum / (kGrid * kGrid);
}

} // namespace

Sc2UvRows UvRows(const Vector2f& offset, const Vector3f& angle, const Vector2f& tiling) {
    const f32 tx = tiling.x != 0.0f ? tiling.x : 1.0f;
    const f32 ty = tiling.y != 0.0f ? tiling.y : 1.0f;
    const f32 c = std::cos(angle.z);
    const f32 s = std::sin(angle.z);
    const f32 cx = 0.5f + offset.x;
    const f32 cy = 0.5f + offset.y;
    return {{{tx * c, -tx * s, tx * (s * cy - c * cx) + 0.5f}, {ty * s, ty * c, ty * (-s * cx - c * cy) + 0.5f}}};
}

std::optional<Sc2UvRows> CellRows(const nat::M3TextureLayer& layer, u32 frame) {
    const u32 rows = layer.flipbookRows & 0xFFu;
    const u32 columns = layer.flipbookColumns & 0xFFu;
    if (rows == 0 || columns == 0 || Bits(layer.uvMapping) == kUvFlipbook)
        return std::nullopt;
    const f32 su = 1.0f / static_cast<f32>(columns);
    const f32 sv = 1.0f / static_cast<f32>(rows);
    // Only the column wraps.
    return Sc2UvRows{{{su, 0.0f, static_cast<f32>(frame % columns) * su},
                      {0.0f, sv, static_cast<f32>(frame / columns) * sv}}};
}

bool ReadsQuad(const Layer& L) {
    return L.mapping == 0 || L.mapping == 1 || L.mapping == 9 || L.mapping == 10;
}

std::string CleanPath(const std::string& raw) {
    const std::size_t nul = raw.find('\0');
    return nul == std::string::npos ? raw : raw.substr(0, nul);
}

bool EnvironmentShades(const nat::M3Standard& m) {
    const u32 op = Bits(m.layerBlendMode);
    return (op == 0 || op == 2 || op == 3) && Active(m.environmentLayer) && !Active(m.emissiveLayer2);
}

const std::optional<nat::M3TextureLayer>& LayerIn(const nat::M3Standard& m, Sc2SheetLayer which) {
    // A solid colour none authored: white.
    static const std::optional<nat::M3TextureLayer> kUnmasked = [] {
        nat::M3TextureLayer whole;
        whole.flags = static_cast<decltype(whole.flags)>(kLayerSolid);
        return whole;
    }();
    switch (which) {
    case Sc2SheetLayer::Diffuse:
        return m.diffuseLayer;
    case Sc2SheetLayer::Decal:
        return m.decalLayer;
    case Sc2SheetLayer::Emissive1:
        return m.emissiveLayer1;
    case Sc2SheetLayer::Emissive2:
        if (EnvironmentShades(m))
            return Active(m.environmentMaskLayer) ? m.environmentMaskLayer : kUnmasked;
        return m.emissiveLayer2;
    case Sc2SheetLayer::Alpha1:
        return m.alphaLayer1;
    default:
        return m.alphaLayer2;
    }
}

u32 EmissiveOp(const nat::M3Standard& m, Sc2SheetLayer which) {
    if (which == Sc2SheetLayer::Emissive1)
        return Bits(m.emissiveBlendMode1);
    if (!EnvironmentShades(m))
        return Bits(m.emissiveBlendMode2);
    // Its value has its mask in it already.
    constexpr u32 kAdd = 2;
    constexpr u32 kAddNoAlpha = 6;
    return Bits(m.layerBlendMode) == kAdd ? kAddNoAlpha : Bits(m.layerBlendMode);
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
    if (which == Sc2SheetLayer::Emissive2 && EnvironmentShades(m)) {
        Layer env;
        ResolveSource(*m.environmentLayer, fetch, env);
        if (!env.solid && env.image == nullptr) {
            notes.push_back("its environment's texture '" + CleanPath(m.environmentLayer->texturePath) +
                            "' did not decode; it is left out");
            L.active = false;
            return L;
        }
        Finish(env, *m.environmentLayer, m, fetch);
        Pose(env, {});
        const Rgba texel = env.solid ? Rgba{1, 1, 1, 1} : EnvironmentTexel(*env.image);
        if (!env.solid)
            notes.push_back("its environment is one colour: what it reflects to Warcraft III's default camera");
        const f32 constant = m.hdrEnvironmentConstant > 0.0f ? m.hdrEnvironmentConstant : 1.0f;
        L.environment = Value(env, texel, {0.0f, 0.0f, 0.0f});
        for (int k = 0; k < 3; ++k)
            (*L.environment)[k] *= constant;
        L.covers = Bits(m.layerBlendMode) == 3;
    }
    if (!L.solid && L.image == nullptr)
        notes.push_back("its texture '" + CleanPath(src->texturePath) + "' did not decode; it bakes as white");
    if (L.flat)
        notes.push_back("its planar or screen-mapped layer is drawn as its texture's mean");
    L.mask = which == Sc2SheetLayer::Alpha1 || which == Sc2SheetLayer::Alpha2;
    Finish(L, *src, m, fetch);
    if (L.mask && L.channels == 0)
        L.channels = 2; // a mask samples its alpha unless the author picked a channel
    L.team = which == Sc2SheetLayer::Diffuse && L.channels == 1 && Bits(m.materialClass) != kClassDoodad;
    Pose(L, pose);
    if (Turns(L))
        notes.push_back(kFresnelFacing);
    return L;
}

bool Turns(const Layer& L) {
    return L.src != nullptr && Bits(L.src->fresnelMode) != 0;
}

void Face(Layer& L, f32 facing) {
    if (!Turns(L))
        return;
    // `M3FresnelTerm`: the two spellings part where the surface faces away.
    const bool saturates = (Bits(L.src->flags) & kLayerFresnelSaturate) != 0;
    const auto term = [&](f32 dot) {
        f32 f = 1.0f - std::min(saturates ? std::max(dot, 0.0f) : std::fabs(dot), 1.0f);
        f = std::pow(std::max(f, 0.0001f), L.src->fresnelExponent);
        if (Bits(L.src->fresnelMode) == 2)
            f = 1.0f - f;
        // The pair is the term's bias and scale.
        return std::clamp(f * L.src->fresnelMax + L.src->fresnelMin, 0.0f, 1.0f);
    };
    const f32 lean = L.eye.x * std::sqrt(std::max(1.0f - facing * facing, 0.0f));
    if (lean == 0.0f) {
        L.fresnel = term(facing * L.eye.y);
        return;
    }
    // Over the ways the quad may be turned under its eye.
    constexpr u32 kTurns = 8;
    f32 sum = 0.0f;
    for (u32 n = 0; n < kTurns; ++n)
        sum += term(facing * L.eye.y + lean * std::cos((static_cast<f32>(n) + 0.5f) * std::numbers::pi_v<f32> / kTurns));
    L.fresnel = sum / kTurns;
}

f32 FacingOf(const Rgba& normal) {
    // Its x is in the alpha and its y in the green.
    const f32 x = normal[3] * 2.0f - 1.0f;
    const f32 y = normal[1] * 2.0f - 1.0f;
    return std::sqrt(std::max(1.0f - x * x - y * y, 0.0f));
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
    if (L.environment) {
        const Rgba& e = *L.environment;
        if (L.covers)
            return {e[0], e[1], e[2], v[3] * e[3]};
        // A mask that takes all four channels weighs its colour by its alpha.
        const f32 share = (L.channels == 1 ? v[3] : 1.0f) * e[3];
        return {e[0] * v[0] * share, e[1] * v[1] * share, e[2] * v[2] * share, v[3] * e[3]};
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
    const bool mods = ModFamily(EmissiveOp(m, Sc2SheetLayer::Emissive2));
    if (active[3])
        (mods && !out.add[2] ? out.base : out.add)[3] = true;
    if (active[3] && mods && EnvironmentShades(m)) {
        out.base = active;
        out.add = {};
    }
    return out;
}

TeamSplit Compose(const nat::M3Standard& m, const Layer* const (&layers)[4], const Rgba (&texels)[4],
                  const std::array<bool, 4>& on) {
    const u32 op1 = Bits(m.emissiveBlendMode1);
    const u32 op2 = EmissiveOp(m, Sc2SheetLayer::Emissive2);
    const bool environment = EnvironmentShades(m);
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
        if (has(3) && !environment) {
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
        if (has(3) && environment)
            ApplyOp(c, value(3), op2, team);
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

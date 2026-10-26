#include "sc2_corn_sheet.h"

#include "texture_bakes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace whiteout::flakes {

namespace {

namespace nat = ::whiteout::models::wem::native;
namespace tx = ::whiteout::textures;
using Rgba = std::array<f32, 4>;

/// The sheet's longer side at most, and the cells it may hold.
constexpr u32 kMaxSheet = 2048;
constexpr u32 kMaxCells = 256;
constexpr u32 kMinCell = 4;
/// Random UV-offset variants baked for a layer that takes one (§7.2).
constexpr u32 kVariants = 8;

// LAYR flag bits (m3::TextureLayerFlag) and the one WhiteoutLib leaves unnamed.
constexpr u32 kLayerWrapU = 0x4;
constexpr u32 kLayerWrapV = 0x8;
constexpr u32 kLayerInvert = 0x10;
constexpr u32 kLayerClamp = 0x20;
constexpr u32 kLayerSolid = 0x400;
constexpr u32 kLayerFresnelSaturate = 0x20000;
constexpr u32 kLayerRandomOffset = 0x2000;
// MAT_ bits: additionalFlags, then flags.
constexpr u32 kMatVertexColour = 0x4;
constexpr u32 kMatVertexAlpha = 0x8;
constexpr u32 kMatUnshaded = 0x10;
constexpr u32 kMatDisableSoft = 0x40000;
constexpr u32 kMatClampOutput = 0x40000000;
constexpr u32 kClassDoodad = 2;
// UVMappingMode values a particle's layer reads.
constexpr u32 kUvFlipbook = 6;

u32 Bits(auto e) {
    return static_cast<u32>(e);
}

std::string CleanPath(const std::string& raw) {
    std::string out = raw;
    while (!out.empty() && out.back() == '\0')
        out.pop_back();
    const std::size_t nul = out.find('\0');
    return nul == std::string::npos ? out : out.substr(0, nul);
}

/// One resolved layer (`ResolveSurfaceMaterial`'s, for the slots the unlit
/// half reads).
struct Layer {
    const nat::M3TextureLayer* src = nullptr;
    const tx::Texture* image = nullptr;
    bool active = false;
    bool solid = false;
    u32 channels = 0;
    bool team = false;
    Rgba tint{1, 1, 1, 1};
    f32 add = 0.0f;
    f32 mapAlpha = 1.0f;
    bool invert = false;
    bool clamp = false;
    bool wrapU = true;
    bool wrapV = true;
    u32 mapping = 0;
    bool randomOffset = false;
    /// The rest UV transform, `u' = r0·(u, v, 1)`; identity when none.
    std::array<f32, 3> r0{1, 0, 0};
    std::array<f32, 3> r1{0, 1, 0};
    /// The fresnel term at a facing view, which scales the whole value.
    f32 fresnel = 1.0f;
};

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

/// What @p src resolves to in slot @p kind (`m3_surface_table.cpp`).
enum class Slot { Diffuse, Decal, Emissive, Mask };

Layer Resolve(const std::optional<nat::M3TextureLayer>& src, Slot slot, const nat::M3Standard& m,
              const Sc2CornTextureFetch& fetch, std::vector<std::string>& notes) {
    Layer L;
    if (!src)
        return L;
    const u32 flags = Bits(src->flags);
    const std::string path = CleanPath(src->texturePath);
    L.solid = (flags & kLayerSolid) != 0;
    L.active = L.solid || !path.empty();
    if (!L.active)
        return L;
    L.src = &*src;
    if (!L.solid) {
        L.image = fetch ? fetch(path) : nullptr;
        if (L.image == nullptr)
            notes.push_back("its texture '" + path + "' did not decode; it bakes as white");
    }
    L.channels = Bits(src->colorType);
    if (slot == Slot::Mask && L.channels == 0)
        L.channels = 2; // a mask samples its alpha unless the author picked a channel
    L.team = slot == Slot::Diffuse && L.channels == 1 && Bits(m.materialClass) != kClassDoodad;
    // Bind-pose tint, both unauthored sentinels read as white.
    const nat::M3ColorBGRA c = src->color.initValue;
    Rgba colour{c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
    if (c.r == 0 && c.g == 0 && c.b == 0 && c.a == 0)
        colour = {1, 1, 1, 1};
    f32 multiply = src->rgbMultiply.initValue;
    if (multiply <= 0.0f)
        multiply = 1.0f;
    L.tint = L.solid ? Rgba{colour[0] * multiply, colour[1] * multiply, colour[2] * multiply, colour[3] * multiply}
                     : Rgba{multiply, multiply, multiply, multiply};
    L.add = src->rgbAdd.initValue;
    if (L.solid && slot == Slot::Mask)
        L.mapAlpha = std::clamp(src->mapAlpha.initValue, 0.0f, 1.0f);
    L.invert = (flags & kLayerInvert) != 0;
    L.clamp = (flags & kLayerClamp) != 0;
    L.wrapU = (flags & kLayerWrapU) != 0;
    L.wrapV = (flags & kLayerWrapV) != 0;
    L.mapping = Bits(src->uvMapping);
    L.randomOffset = (flags & kLayerRandomOffset) != 0;
    if (L.mapping != kUvFlipbook) {
        const Vector2f o = src->uvOffset.initValue;
        const Vector3f a = src->uvAngle.initValue;
        Vector2f t = src->uvTiling.initValue;
        t = {t.x != 0.0f ? t.x : 1.0f, t.y != 0.0f ? t.y : 1.0f};
        if (o.x != 0.0f || o.y != 0.0f || a.z != 0.0f || t.x != 1.0f || t.y != 1.0f)
            ComposeUv(o, a, t, L);
    }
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
        (void)kLayerFresnelSaturate;
    }
    switch (L.mapping) {
    case 0:
    case 1:
    case 9:
    case 10:
    case kUvFlipbook:
        break;
    case 4:
    case 5:
    case 11:
    case 12:
    case 13:
    case 14:
    case 15:
        notes.push_back("its planar or screen-mapped layer samples the quad's own UV");
        break;
    default:
        break;
    }
    return L;
}

/// `M3LayerValue` on @p texel: the channel select, the solid colour, the map
/// alpha, the team colour, then invert, tint and add, clamp, fresnel.
Rgba Value(const Layer& L, const Rgba& texel, const Vector3f& team) {
    Rgba v;
    switch (L.channels) {
    case 1:
        v = texel;
        break;
    case 2:
        v = {texel[3], texel[3], texel[3], texel[3]};
        break;
    case 3:
        v = {texel[0], texel[0], texel[0], texel[0]};
        break;
    case 4:
        v = {texel[1], texel[1], texel[1], texel[1]};
        break;
    case 5:
        v = {texel[2], texel[2], texel[2], texel[2]};
        break;
    default:
        v = {texel[0], texel[1], texel[2], 1.0f};
        break;
    }
    if (L.solid)
        v = {1, 1, 1, 1};
    v[3] *= L.mapAlpha;
    if (L.team) {
        const f32 mask = std::clamp(texel[3], 0.0f, 1.0f);
        v = {team.x + (v[0] - team.x) * mask, team.y + (v[1] - team.y) * mask, team.z + (v[2] - team.z) * mask, 1.0f};
    }
    for (int k = 0; k < 4; ++k) {
        if (L.invert)
            v[k] = 1.0f - v[k];
        v[k] = v[k] * L.tint[k] + L.add;
        if (L.clamp)
            v[k] = std::clamp(v[k], 0.0f, 1.0f);
        v[k] *= L.fresnel;
    }
    return v;
}

/// `M3ApplyBlendOp` on the rgb. Warcraft III sends one team colour, so the
/// emissive one is the diffuse (as SC2's are for 9 of its 16 players).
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

/// One layer sampled at a quad UV, in cell @p frame of the grid and variant
/// offset @p offset.
Rgba Sample(const Layer& L, f32 u, f32 v, u32 frame, const Sc2CornFlipbook& grid, f32 du, f32 dv) {
    if (!L.active)
        return {1, 1, 1, 1};
    f32 su = u;
    f32 sv = v;
    if (L.mapping == kUvFlipbook) {
        if (grid.columns != 0 && grid.rows != 0) {
            const u32 cx = frame % grid.columns;
            const u32 cy = frame / grid.columns;
            su = u * grid.columnFraction + static_cast<f32>(cx) * grid.columnFraction;
            sv = v * grid.rowFraction + static_cast<f32>(cy) * grid.rowFraction;
        }
    } else if (L.mapping == 0 || L.mapping == 1 || L.mapping == 9 || L.mapping == 10) {
        // An explicit UV, and the particle's random tile where the layer takes one.
        if (L.randomOffset) {
            su += du;
            sv += dv;
        }
    } else if (!((L.mapping >= 4 && L.mapping <= 5) || (L.mapping >= 11 && L.mapping <= 15))) {
        // The environment and tri-planar mappings read nothing on a particle.
        su = 0.0f;
        sv = 0.0f;
    }
    const f32 tu = L.r0[0] * su + L.r0[1] * sv + L.r0[2];
    const f32 tv = L.r1[0] * su + L.r1[1] * sv + L.r1[2];
    if (L.image == nullptr || L.image->width() == 0)
        return {1, 1, 1, 1};
    return SampleBilinear(*L.image, {tu, tv}, L.wrapU, L.wrapV);
}

/// The draw's state, which a particle and a ribbon read alike: the blend
/// (promoted as `M3EffectiveBlend` promotes it under vertex alpha), the vertex
/// colour, the softness and the alpha test. False when PopcornFX has no blend
/// for it (@ref Sc2CornSheet::refusal says why).
bool ReadLook(const nat::M3Standard& m, Sc2CornSheet& s) {
    const u32 extra = Bits(m.additionalFlags);
    const u32 flags = Bits(m.flags);
    s.vertexColour = (extra & kMatVertexColour) != 0;
    s.vertexAlpha = (extra & kMatVertexAlpha) != 0;
    s.clampOutput = (flags & kMatClampOutput) != 0;
    s.priority = m.priority;
    if (m.alphaTestThreshold > 0)
        s.alphaTest = std::max(std::min(static_cast<f32>(m.alphaTestThreshold) / 255.0f, 1.0f), 1.0f / 255.0f);

    // The blend, promoted as `M3EffectiveBlend` promotes it under vertex alpha.
    u8 blend = static_cast<u8>(Bits(m.blendMode));
    if (s.vertexAlpha && blend == 0)
        blend = 1;
    else if (s.vertexAlpha && blend == 2)
        blend = 3;
    s.blend = blend;
    switch (blend) {
    case 0:
    case 1:
        s.transparentType = "AlphaBlend";
        break;
    case 2:
        s.transparentType = "AdditiveNoAlpha";
        break;
    case 3:
        s.transparentType = {};
        break;
    case 7:
        s.transparentType = "PremultipliedAlpha";
        s.premultiplied = true;
        break;
    default:
        s.refusal = "its material multiplies the scene (blend " + std::to_string(blend) +
                    "), which PopcornFX has no blend for";
        return false;
    }
    if (blend == 0)
        s.notes.push_back("its opaque material is drawn alpha blended at full alpha");
    s.softness = ((extra & 3u) == 1u && (flags & kMatDisableSoft) == 0 && Bits(m.blendMode) != 0 &&
                  m.depthBlendFalloff > 0.0f)
                     ? m.depthBlendFalloff
                     : 0.0f;
    if (m.environmentLayer || m.environmentMaskLayer)
        s.notes.push_back("its environment layer is not baked");
    return true;
}

/// One texel's colour at a black team colour, and what a white one adds:
/// `base + team · TeamColor`, channel by channel.
struct TeamSplit {
    std::array<f32, 3> base{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> team{0.0f, 0.0f, 0.0f};
};

/// The colour from the colour layers' texels (diffuse, decal, emissive 1,
/// emissive 2) that @p on takes: the albedo, the decal over it by its alpha,
/// then the emissives, Mod-family into the colour and the Add family
/// accumulated and scaled (psmaterial.fx:240-276).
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

/// Under half a byte's step: black.
constexpr f32 kTeamFloor = 0.5f / 255.0f;

struct SplitSheets {
    tx::Texture pixels;
    std::optional<tx::Texture> team;
};

/// The sheet, and the team sheet where there is one, from the colour at a
/// black team colour (floored at 0), what a white one adds and the alpha,
/// texel by texel: how the team colour takes part, then each sheet divided by
/// its peak past 1, which its renderer's colour takes back.
SplitSheets FinishSheets(const std::vector<f32>& colour, std::vector<f32>& team, const std::vector<f32>& alpha,
                         u32 width, u32 height, Sc2CornSheet& s) {
    f32 peak = 0.0f;
    f32 teamPeak = 0.0f;
    f32 lost = 0.0f;
    for (std::size_t i = 0; i < colour.size(); ++i) {
        peak = std::max(peak, colour[i]);
        lost = std::max(lost, -team[i]);
        team[i] = std::max(team[i], 0.0f);
        teamPeak = std::max(teamPeak, team[i]);
    }
    if (lost > kTeamFloor)
        s.notes.push_back("where its team colour darkens it, it is drawn unchanged");
    s.team = teamPeak < kTeamFloor ? Sc2CornTeam::None : peak < kTeamFloor ? Sc2CornTeam::Whole : Sc2CornTeam::Added;
    const bool whole = s.team == Sc2CornTeam::Whole;
    s.gain = std::max(whole ? teamPeak : peak, 1.0f);
    if (s.team == Sc2CornTeam::Added) {
        s.teamGain = std::max(teamPeak, 1.0f);
        // Added in the base's own coverage: `(A + B·T)·α + dst·(1 − α)` is the
        // base alpha blended plus `B·T·α`. A premultiplied colour is not faded
        // by its alpha, so neither is its team half.
        s.teamType = s.transparentType == "AdditiveNoAlpha" || s.transparentType == "PremultipliedAlpha"
                         ? "AdditiveNoAlpha"
                         : "";
        if (s.transparentType == "AlphaBlend")
            s.notes.push_back("its team colour is added by a second renderer; where it overlaps itself, the team "
                              "colour behind shows through");
    }
    if (std::max(s.gain, s.teamGain) > 1.0f && s.clampOutput)
        s.notes.push_back("its clamped output is drawn unclamped past 1");
    const auto encode = [&](const std::vector<f32>& rgb, f32 gain) {
        tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
        const std::span<u8> px = sheet.data();
        const auto byte = [](f32 x) { return static_cast<u8>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
        for (std::size_t i = 0; i < alpha.size(); ++i) {
            for (int k = 0; k < 3; ++k)
                px[i * 4 + k] = byte(rgb[i * 3 + k] / gain);
            px[i * 4 + 3] = byte(alpha[i]);
        }
        sheet.setSrgb(false);
        return sheet;
    };
    SplitSheets out{encode(whole ? team : colour, s.gain), std::nullopt};
    if (s.team == Sc2CornTeam::Added)
        out.team = encode(team, s.teamGain);
    return out;
}

} // namespace

Sc2CornSheetBake BakeSc2CornSheet(const nat::M3Standard& m, const Sc2CornFlipbook& grid,
                                  const Sc2CornTextureFetch& fetch) {
    Sc2CornSheetBake out;
    Sc2CornSheet& s = out.sheet;
    if (!ReadLook(m, s))
        return out;
    const u8 blend = s.blend;

    std::vector<std::string> notes;
    const Layer diffuse = Resolve(m.diffuseLayer, Slot::Diffuse, m, fetch, notes);
    const Layer decal = Resolve(m.decalLayer, Slot::Decal, m, fetch, notes);
    const Layer emis1 = Resolve(m.emissiveLayer1, Slot::Emissive, m, fetch, notes);
    const Layer emis2 = Resolve(m.emissiveLayer2, Slot::Emissive, m, fetch, notes);
    const Layer mask1 = Resolve(m.alphaLayer1, Slot::Mask, m, fetch, notes);
    const Layer mask2 = Resolve(m.alphaLayer2, Slot::Mask, m, fetch, notes);
    for (const std::string& n : notes)
        if (std::find(s.notes.begin(), s.notes.end(), n) == s.notes.end())
            s.notes.push_back(n);
    const Layer* layers[] = {&diffuse, &decal, &emis1, &emis2, &mask1, &mask2};
    const Layer* const colourLayers[4] = {&diffuse, &decal, &emis1, &emis2};

    // The two dimensions: the grid's cells where a layer walks the flip-book,
    // and the random offsets where a layer takes one.
    const bool flips = std::any_of(std::begin(layers), std::end(layers),
                                   [](const Layer* L) { return L->active && L->mapping == kUvFlipbook; });
    const bool offsets = grid.randomUv && std::any_of(std::begin(layers), std::end(layers), [](const Layer* L) {
                             return L->active && L->randomOffset && L->mapping != kUvFlipbook;
                         });
    if (flips && grid.columns != 0 && grid.rows != 0) {
        s.gridCells = grid.columns * grid.rows;
        s.frameStep = (s.gridCells + kMaxCells - 1) / kMaxCells;
        s.frames = (s.gridCells + s.frameStep - 1) / s.frameStep;
        if (s.frameStep > 1)
            s.notes.push_back("its flip-book of " + std::to_string(s.gridCells) + " cells keeps every " +
                              std::to_string(s.frameStep) + "th");
        if (std::fabs(grid.columnFraction * static_cast<f32>(grid.columns) - 1.0f) > 0.001f ||
            std::fabs(grid.rowFraction * static_cast<f32>(grid.rows) - 1.0f) > 0.001f)
            s.notes.push_back("its flip-book's cells do not tile the texture; a walk past the last cell "
                              "wraps onto the first");
    }
    if (offsets) {
        s.variants = std::max<u32>(1, std::min<u32>(kVariants, kMaxCells / s.frames));
        s.notes.push_back("its random texture offset is drawn from " + std::to_string(s.variants) + " baked offsets");
    }

    // A cell keeps its source's resolution (§7.2): the flip-book layer's cell,
    // else the largest plain layer.
    u32 cw = 32;
    u32 ch = 32;
    for (const Layer* L : layers) {
        if (!L->active || L->image == nullptr)
            continue;
        f32 w = static_cast<f32>(L->image->width());
        f32 h = static_cast<f32>(L->image->height());
        if (L->mapping == kUvFlipbook && grid.columns != 0 && grid.rows != 0) {
            w *= grid.columnFraction;
            h *= grid.rowFraction;
        }
        cw = std::max<u32>(cw, static_cast<u32>(std::lround(w)));
        ch = std::max<u32>(ch, static_cast<u32>(std::lround(h)));
    }
    const u32 cells = s.frames * s.variants;
    s.columns = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(cells))));
    s.rows = (cells + s.columns - 1) / s.columns;
    while ((cw * s.columns > kMaxSheet || ch * s.rows > kMaxSheet) && (cw > kMinCell || ch > kMinCell)) {
        cw = std::max(kMinCell, cw / 2);
        ch = std::max(kMinCell, ch / 2);
    }
    cw = std::max<u32>(kMinCell, (cw + 3u) & ~3u);
    ch = std::max<u32>(kMinCell, (ch + 3u) & ~3u);

    const u32 width = cw * s.columns;
    const u32 height = ch * s.rows;
    std::vector<f32> colour(static_cast<std::size_t>(width) * height * 3, 0.0f);
    std::vector<f32> team(colour.size(), 0.0f);
    std::vector<f32> alpha(static_cast<std::size_t>(width) * height, 0.0f);
    const Vector3f noTeam{0.0f, 0.0f, 0.0f};
    for (u32 cell = 0; cell < cells; ++cell) {
        const u32 frame = (cell / s.variants) * s.frameStep;
        const u32 variant = cell % s.variants;
        // An R2 sequence over the unit square: the offsets the variants stand for.
        const f32 du = variant == 0 ? 0.0f : std::fmod(0.5f + 0.7548777f * static_cast<f32>(variant), 1.0f);
        const f32 dv = variant == 0 ? 0.0f : std::fmod(0.5f + 0.5698403f * static_cast<f32>(variant), 1.0f);
        const u32 ox = (cell % s.columns) * cw;
        const u32 oy = (cell / s.columns) * ch;
        for (u32 y = 0; y < ch; ++y) {
            for (u32 x = 0; x < cw; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cw);
                const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(ch);
                Rgba texels[4];
                for (int k = 0; k < 4; ++k)
                    texels[k] = Sample(*colourLayers[k], u, v, frame, grid, du, dv);
                const TeamSplit c = Compose(m, colourLayers, texels, {true, true, true, true});
                f32 a = 1.0f;
                if (mask1.active)
                    a *= Value(mask1, Sample(mask1, u, v, frame, grid, du, dv), noTeam)[3];
                if (mask2.active)
                    a *= Value(mask2, Sample(mask2, u, v, frame, grid, du, dv), noTeam)[3];
                // An opaque draw keeps full alpha past its test.
                if (blend == 0)
                    a = s.alphaTest > 0.0f && a < s.alphaTest ? 0.0f : 1.0f;
                // Blend 6/7 fade the colour by the masks too (`b_iModAlpha`
                // without `b_useBlendAdd`); 7 fades by the vertex alpha alone.
                const std::size_t i = static_cast<std::size_t>(oy + y) * width + ox + x;
                for (int k = 0; k < 3; ++k) {
                    colour[i * 3 + k] = std::max(c.base[k], 0.0f);
                    team[i * 3 + k] = c.team[k];
                }
                alpha[i] = std::clamp(a, 0.0f, 1.0f);
            }
        }
    }

    SplitSheets sheets = FinishSheets(colour, team, alpha, width, height, s);
    out.pixels = std::move(sheets.pixels);
    out.teamPixels = std::move(sheets.team);
    return out;
}

// ============================================================================
// Ribbons (SC2_RIBBON_CORN_EXPORT_DESIGN.md §8)
// ============================================================================

namespace {

/// The fold's samples along the strip, and across it.
constexpr u32 kFoldAlong = 33;
constexpr u32 kFoldAcross = 32;
/// How far a still layer may part from `A(across)·B(along)` and still fold.
constexpr f32 kFoldTolerance = 0.02f;
constexpr u32 kMinRibbonSide = 8;

/// UV2 and UV3 swap a strip's pair to (along, across) (`Ribbon.fx:229-233`).
bool AlongIsU(const Layer& L) {
    return L.mapping == 9 || L.mapping == 10;
}

/// The mappings that read the strip's own UV; the environment and tri-planar
/// ones read nothing on it.
bool ReadsStrip(const Layer& L) {
    return L.mapping <= 1 || L.mapping == 4 || L.mapping == 5 || L.mapping == kUvFlipbook || L.mapping == 9 ||
           L.mapping == 10 || (L.mapping >= 11 && L.mapping <= 15);
}

// A strip standing for a tube shows the faces of its ring a camera square on
// to face 0 sees (vertex k at 2πk/edges with U = k/edges, `EmitTubeStrip`):
// faces −m..m, as they project.

i32 RingFront(u32 edges) {
    const f32 step = 2.0f * std::numbers::pi_v<f32> / static_cast<f32>(edges);
    i32 m = 0;
    while (static_cast<f32>(m + 1) * step < 0.5f * std::numbers::pi_v<f32> - 1e-4f)
        ++m;
    return m;
}

/// The share of the ring's U the strip shows.
f32 RingSpan(u32 edges) {
    return static_cast<f32>(2 * RingFront(edges) + 1) / static_cast<f32>(edges);
}

/// The ring's U at @p across the strip.
f32 RingAcross(f32 across, u32 edges) {
    const f32 step = 2.0f * std::numbers::pi_v<f32> / static_cast<f32>(edges);
    const i32 m = RingFront(edges);
    const f32 reach = std::sin((static_cast<f32>(m) + 0.5f) * step);
    const f32 x = (2.0f * std::clamp(across, 0.0f, 1.0f) - 1.0f) * reach;
    for (i32 j = -m;; ++j) {
        const f32 a = std::sin((static_cast<f32>(j) - 0.5f) * step);
        const f32 b = std::sin((static_cast<f32>(j) + 0.5f) * step);
        if (x <= b || j == m) {
            const f32 u = (static_cast<f32>(j) + std::clamp((x - a) / (b - a), 0.0f, 1.0f)) / static_cast<f32>(edges);
            return j < 0 ? u + 1.0f : u;
        }
    }
}

/// The ring's U at @p across the strip on the far wall, the faces the near
/// ones hide: m + 1..edges − m − 1, mirrored, skipping those seen edge on.
f32 RingAcrossFar(f32 across, u32 edges) {
    const f32 step = 2.0f * std::numbers::pi_v<f32> / static_cast<f32>(edges);
    const i32 m = RingFront(edges);
    const i32 last = static_cast<i32>(edges) - m - 1;
    const f32 reach = std::sin((static_cast<f32>(m) + 0.5f) * step);
    const f32 x = (2.0f * std::clamp(across, 0.0f, 1.0f) - 1.0f) * reach;
    for (i32 j = m + 1;; ++j) {
        const f32 a = std::sin((static_cast<f32>(j) - 0.5f) * step);
        const f32 b = std::sin((static_cast<f32>(j) + 0.5f) * step);
        if ((x >= b && a - b > 1e-6f) || j >= last)
            return (static_cast<f32>(j) + std::clamp((a - x) / std::max(a - b, 1e-6f), 0.0f, 1.0f)) /
                   static_cast<f32>(edges);
    }
}

/// The wall of a tube a sheet shows; a flat strip has none. The near wall is
/// square on to the face across from the ring's seam (U = 0, where vertex 0
/// closes it), the side its texture is painted for: the hybrid nemesis's
/// tubes are darkest at the seam, and a texture tiled once a face reads the
/// same on any.
struct Ring {
    u32 edges = 0;
    bool far = false;

    f32 At(f32 across) const {
        if (edges == 0)
            return across;
        const f32 u = (far ? RingAcrossFar(across, edges) : RingAcross(across, edges)) +
                      static_cast<f32>(edges / 2) / static_cast<f32>(edges);
        return u - std::floor(u);
    }
};

/// One layer at a point of the strip.
Rgba RibbonSample(const Layer& L, f32 along, f32 across) {
    if (!L.active || L.image == nullptr || L.image->width() == 0)
        return {1, 1, 1, 1};
    f32 su = 0.0f;
    f32 sv = 0.0f;
    if (ReadsStrip(L)) {
        su = AlongIsU(L) ? along : across;
        sv = AlongIsU(L) ? across : along;
    }
    const f32 tu = L.r0[0] * su + L.r0[1] * sv + L.r0[2];
    const f32 tv = L.r1[0] * su + L.r1[1] * sv + L.r1[2];
    return SampleBilinear(*L.image, {tu, tv}, L.wrapU, L.wrapV);
}

/// How far a layer's texture coordinates move per unit along the strip, and
/// per unit across it.
struct Rates {
    f32 alongU = 0.0f, alongV = 0.0f, acrossU = 0.0f, acrossV = 0.0f;
};

Rates RatesOf(const Layer& L) {
    Rates r;
    if (!L.active || !ReadsStrip(L))
        return r;
    const bool swap = AlongIsU(L);
    r.alongU = swap ? L.r0[0] : L.r0[1];
    r.alongV = swap ? L.r1[0] : L.r1[1];
    r.acrossU = swap ? L.r0[1] : L.r0[0];
    r.acrossV = swap ? L.r1[1] : L.r1[0];
    return r;
}

bool Whole(f32 x) {
    return std::fabs(x - std::round(x)) < 1e-3f;
}

/// The strip length a layer repeats over: the least `p` that moves each axis
/// it moves along by whole textures, both wrapping. 0 when it is the same all
/// along; −1 when it never repeats (it clamps, or its turn never comes round).
f32 AlongPeriod(const Layer& L) {
    const Rates r = RatesOf(L);
    const f32 au = std::fabs(r.alongU);
    const f32 av = std::fabs(r.alongV);
    constexpr f32 kStill = 1e-6f;
    if (au < kStill && av < kStill)
        return 0.0f;
    if ((au >= kStill && !L.wrapU) || (av >= kStill && !L.wrapV))
        return -1.0f;
    const f32 base = 1.0f / std::max(au, av);
    for (u32 m = 1; m <= 16; ++m) {
        const f32 p = base * static_cast<f32>(m);
        if (Whole(p * au) && Whole(p * av))
            return p;
    }
    return -1.0f;
}

/// The least strip length every layer of @p layers repeats over: 0 when none
/// varies along, −1 when there is none.
f32 CommonPeriod(const std::vector<const Layer*>& layers) {
    std::vector<f32> periods;
    for (const Layer* L : layers) {
        const f32 p = AlongPeriod(*L);
        if (p < 0.0f)
            return -1.0f;
        if (p > 0.0f)
            periods.push_back(p);
    }
    if (periods.empty())
        return 0.0f;
    const f32 longest = *std::max_element(periods.begin(), periods.end());
    for (u32 k = 1; k <= 64; ++k) {
        const f32 P = longest * static_cast<f32>(k);
        if (std::all_of(periods.begin(), periods.end(), [&](f32 p) { return Whole(P / p); }))
            return P;
    }
    return -1.0f;
}

/// `F(across, along) ≈ A(across)·B(along)`, over the fold's grid.
struct Fold {
    bool separable = false;
    std::vector<f32> across; ///< A at `(i + 0.5) / kFoldAcross`.
    std::vector<f32> along;  ///< B at `j / (kFoldAlong − 1)`.

    f32 AcrossAt(f32 a) const {
        const f32 x = std::clamp(a * static_cast<f32>(kFoldAcross) - 0.5f, 0.0f, static_cast<f32>(kFoldAcross - 1));
        const u32 i = std::min<u32>(static_cast<u32>(x), kFoldAcross - 2);
        const f32 f = x - static_cast<f32>(i);
        return across[i] + (across[i + 1] - across[i]) * f;
    }
};

/// The rank-1 split of @p F, sampled on the fold's grid.
Fold FoldOf(const std::function<f32(f32 along, f32 across)>& F) {
    Fold out;
    std::vector<f32> grid(static_cast<std::size_t>(kFoldAcross) * kFoldAlong);
    f32 peak = 0.0f;
    for (u32 j = 0; j < kFoldAlong; ++j)
        for (u32 i = 0; i < kFoldAcross; ++i) {
            const f32 v = F(static_cast<f32>(j) / static_cast<f32>(kFoldAlong - 1),
                            (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kFoldAcross));
            grid[j * kFoldAcross + i] = v;
            peak = std::max(peak, std::fabs(v));
        }
    out.along.assign(kFoldAlong, 0.0f);
    out.across.assign(kFoldAcross, 0.0f);
    f32 mean = 0.0f;
    for (u32 j = 0; j < kFoldAlong; ++j) {
        for (u32 i = 0; i < kFoldAcross; ++i)
            out.along[j] += grid[j * kFoldAcross + i];
        out.along[j] /= static_cast<f32>(kFoldAcross);
        mean += out.along[j];
    }
    mean /= static_cast<f32>(kFoldAlong);
    if (mean > 1e-6f)
        for (u32 i = 0; i < kFoldAcross; ++i) {
            for (u32 j = 0; j < kFoldAlong; ++j)
                out.across[i] += grid[j * kFoldAcross + i];
            out.across[i] /= static_cast<f32>(kFoldAlong) * mean;
        }
    f32 error = 0.0f;
    for (u32 j = 0; j < kFoldAlong; ++j)
        for (u32 i = 0; i < kFoldAcross; ++i)
            error = std::max(error, std::fabs(grid[j * kFoldAcross + i] - out.across[i] * out.along[j]));
    out.separable = error <= kFoldTolerance * std::max(1.0f, peak);
    return out;
}

/// The colour at a point of the strip from the colour layers @p include takes.
TeamSplit ShadeColour(const nat::M3Standard& m, const Layer (&L)[kSc2RibbonLayers],
                      const std::array<bool, kSc2RibbonLayers>& include, f32 along, f32 across) {
    const Layer* const layers[4] = {&L[0], &L[1], &L[2], &L[3]};
    Rgba texels[4];
    for (int k = 0; k < 4; ++k)
        texels[k] = include[k] ? RibbonSample(L[k], along, across) : Rgba{1, 1, 1, 1};
    return Compose(m, layers, texels, {include[0], include[1], include[2], include[3]});
}

/// What one sheet holds: which layers, and whether the colour and each mask
/// come from their textures or from a fold's across half.
struct SheetPlan {
    std::array<bool, kSc2RibbonLayers> colour{}; ///< the colour layers it shades
    bool masks = true;
    const Fold* colourFold[3] = {nullptr, nullptr, nullptr};
    /// The team half's, beside a folded colour.
    const Fold* teamFold[3] = {nullptr, nullptr, nullptr};
    const Fold* maskFold[2] = {nullptr, nullptr};
};

/// One sheet over one period, as the particle bake shades a cell; across a
/// tube, the wall @p ring names.
Sc2RibbonSheetBake BakeRibbonSheet(const nat::M3Standard& m, const Layer (&L)[kSc2RibbonLayers],
                                   const SheetPlan& plan, Sc2CornSheet look, f32 period, bool repeat, Ring ring) {
    Sc2RibbonSheetBake out;
    Sc2RibbonSheet& sheet = out.sheet;
    sheet.look = std::move(look);
    sheet.period = period;
    sheet.repeat = repeat;
    const Sc2CornSheet& s = sheet.look;
    const auto layer = [&](Sc2RibbonLayer k) -> const Layer& { return L[static_cast<std::size_t>(k)]; };

    // The resolution the textures it samples have along one period and across.
    f32 alongTexels = 0.0f;
    f32 acrossTexels = 0.0f;
    for (std::size_t k = 0; k < kSc2RibbonLayers; ++k) {
        const bool used = k < 4 ? plan.colour[k] && plan.colourFold[0] == nullptr
                                : plan.masks && plan.maskFold[k - 4] == nullptr;
        if (!used || !L[k].active || L[k].image == nullptr)
            continue;
        const Rates r = RatesOf(L[k]);
        const f32 w = static_cast<f32>(L[k].image->width());
        const f32 h = static_cast<f32>(L[k].image->height());
        alongTexels = std::max(alongTexels, (std::fabs(r.alongU) * w + std::fabs(r.alongV) * h) * period);
        acrossTexels = std::max(acrossTexels, std::fabs(r.acrossU) * w + std::fabs(r.acrossV) * h);
    }
    if (ring.edges != 0)
        acrossTexels *= RingSpan(ring.edges);
    for (const Fold* f : plan.maskFold)
        if (f != nullptr)
            acrossTexels = std::max(acrossTexels, static_cast<f32>(kFoldAcross));
    if (plan.colourFold[0] != nullptr)
        acrossTexels = std::max(acrossTexels, static_cast<f32>(kFoldAcross));
    const auto side = [](f32 texels) {
        const u32 n = static_cast<u32>(std::ceil(std::clamp(texels, static_cast<f32>(kMinRibbonSide),
                                                            static_cast<f32>(kMaxSheet))));
        return std::min<u32>(kMaxSheet, (n + 3u) & ~3u);
    };
    const u32 width = side(alongTexels);
    const u32 height = side(acrossTexels);

    std::vector<f32> colour(static_cast<std::size_t>(width) * height * 3, 0.0f);
    std::vector<f32> team(colour.size(), 0.0f);
    std::vector<f32> alpha(static_cast<std::size_t>(width) * height, 0.0f);
    const Vector3f noTeam{0.0f, 0.0f, 0.0f};
    for (u32 y = 0; y < height; ++y) {
        const f32 across = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(height);
        const f32 onRing = ring.At(across);
        for (u32 x = 0; x < width; ++x) {
            const f32 along = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(width) * period;
            TeamSplit c;
            if (plan.colourFold[0] != nullptr) {
                for (int k = 0; k < 3; ++k) {
                    c.base[k] = plan.colourFold[k]->AcrossAt(across);
                    c.team[k] = plan.teamFold[k] != nullptr ? plan.teamFold[k]->AcrossAt(across) : 0.0f;
                }
            } else {
                c = ShadeColour(m, L, plan.colour, along, onRing);
            }
            f32 a = 1.0f;
            if (plan.masks)
                for (u32 k = 0; k < 2; ++k) {
                    const Sc2RibbonLayer slot = k == 0 ? Sc2RibbonLayer::Alpha1 : Sc2RibbonLayer::Alpha2;
                    const Layer& mask = layer(slot);
                    if (!mask.active)
                        continue;
                    a *= plan.maskFold[k] != nullptr ? plan.maskFold[k]->AcrossAt(across)
                                                     : Value(mask, RibbonSample(mask, along, onRing), noTeam)[3];
                }
            if (s.blend == 0)
                a = s.alphaTest > 0.0f && a < s.alphaTest ? 0.0f : 1.0f;
            const std::size_t i = static_cast<std::size_t>(y) * width + x;
            for (int k = 0; k < 3; ++k) {
                colour[i * 3 + k] = std::max(c.base[k], 0.0f);
                team[i * 3 + k] = c.team[k];
            }
            alpha[i] = std::clamp(a, 0.0f, 1.0f);
        }
    }

    SplitSheets sheets = FinishSheets(colour, team, alpha, width, height, sheet.look);
    out.pixels = std::move(sheets.pixels);
    out.teamPixels = std::move(sheets.team);
    return out;
}

} // namespace

std::array<Sc2RibbonLayerScroll, kSc2RibbonLayers> Sc2RibbonLayerScrolls(const nat::M3Standard& m) {
    const std::optional<nat::M3TextureLayer>* sources[kSc2RibbonLayers] = {
        &m.diffuseLayer, &m.decalLayer, &m.emissiveLayer1, &m.emissiveLayer2, &m.alphaLayer1, &m.alphaLayer2};
    std::array<Sc2RibbonLayerScroll, kSc2RibbonLayers> out{};
    for (std::size_t k = 0; k < kSc2RibbonLayers; ++k) {
        const std::optional<nat::M3TextureLayer>& src = *sources[k];
        if (!src)
            continue;
        out[k].active = (Bits(src->flags) & kLayerSolid) != 0 || !CleanPath(src->texturePath).empty();
        const u32 mapping = Bits(src->uvMapping);
        out[k].along = mapping == 9 || mapping == 10 ? 0u : 1u;
        out[k].animId = src->uvOffset.animId;
        out[k].rest = src->uvOffset.initValue;
    }
    return out;
}

namespace {

/// The sheets of one wall: the near one, or a tube's far one.
Sc2RibbonSheetBake BakeWall(const nat::M3Standard& m, const std::array<bool, kSc2RibbonLayers>& scrolling, Ring ring,
                            const Sc2CornTextureFetch& fetch) {
    Sc2RibbonSheetBake out;
    Sc2CornSheet look;
    if (!ReadLook(m, look)) {
        out.sheet.look = std::move(look);
        return out;
    }
    std::vector<std::string> notes;
    const Layer L[kSc2RibbonLayers] = {
        Resolve(m.diffuseLayer, Slot::Diffuse, m, fetch, notes),     Resolve(m.decalLayer, Slot::Decal, m, fetch, notes),
        Resolve(m.emissiveLayer1, Slot::Emissive, m, fetch, notes), Resolve(m.emissiveLayer2, Slot::Emissive, m, fetch, notes),
        Resolve(m.alphaLayer1, Slot::Mask, m, fetch, notes),        Resolve(m.alphaLayer2, Slot::Mask, m, fetch, notes)};
    for (const std::string& n : notes)
        if (std::find(look.notes.begin(), look.notes.end(), n) == look.notes.end())
            look.notes.push_back(n);
    for (const Layer& l : L)
        if (l.active && l.mapping >= 2 && !ReadsStrip(l))
            look.notes.push_back("its environment-mapped layer reads nothing on a strip");

    const auto active = [&](std::size_t k) { return L[k].active; };
    const auto slides = [&](std::size_t k) { return active(k) && scrolling[k]; };
    bool colourSlides = false;
    bool colourStill = false;
    for (std::size_t k = 0; k < 4; ++k) {
        colourSlides = colourSlides || slides(k);
        colourStill = colourStill || (active(k) && !scrolling[k]);
    }
    const bool maskSlides = slides(4) || slides(5);
    const bool scroll = colourSlides || maskSlides;

    SheetPlan plan;
    plan.colour = {true, true, true, true, false, false};
    if (!scroll) {
        std::vector<const Layer*> all;
        for (const Layer& l : L)
            if (l.active)
                all.push_back(&l);
        const f32 P = CommonPeriod(all);
        const bool tiles = P > 0.0f && P < 1.0f - 1e-4f;
        return BakeRibbonSheet(m, L, plan, std::move(look), tiles ? P : 1.0f, tiles, ring);
    }

    // A scroll moves the whole sheet: what holds still keeps only its across
    // half there and gives its along half to the strip's colour (§8.3).
    const auto onRing = [&](f32 across) { return ring.At(across); };
    const auto shade = [&](f32 along, f32 across, std::size_t k) {
        return Value(L[k], RibbonSample(L[k], along, onRing(across)), Vector3f{0.0f, 0.0f, 0.0f});
    };
    Fold maskFolds[2];
    Fold colourFolds[3];
    Fold teamFolds[3];
    std::array<f32, 4> foldAt{1.0f, 1.0f, 1.0f, 1.0f};
    std::vector<std::array<f32, 4>> fold;
    std::vector<std::array<f32, 4>> teamFold;
    const auto fold4 = [&](std::vector<std::array<f32, 4>>& into, u32 lane, const Fold& f) {
        if (into.empty())
            into.assign(kFoldAlong, foldAt);
        for (u32 j = 0; j < kFoldAlong; ++j)
            into[j][lane] *= f.along[j];
    };
    for (u32 k = 0; k < 2; ++k) {
        const std::size_t slot = 4 + k;
        if (!active(slot) || scrolling[slot])
            continue;
        maskFolds[k] = FoldOf([&](f32 along, f32 across) { return shade(along, across, slot)[3]; });
        if (maskFolds[k].separable) {
            plan.maskFold[k] = &maskFolds[k];
            fold4(fold, 3, maskFolds[k]);
            fold4(teamFold, 3, maskFolds[k]);
        } else {
            look.notes.push_back("a still alpha mask slides with its scrolling layers");
        }
    }
    // The still diffuse beside a scrolling emissive: two sheets, the scroll's
    // drawn additively over the still one (§8.3).
    const bool addFamily = !ModFamily(Bits(m.emissiveBlendMode1)) && !ModFamily(Bits(m.emissiveBlendMode2));
    const bool split = colourSlides && colourStill && addFamily && look.blend != 7 &&
                       !slides(static_cast<std::size_t>(Sc2RibbonLayer::Diffuse)) &&
                       !slides(static_cast<std::size_t>(Sc2RibbonLayer::Decal)) &&
                       !(active(2) && !scrolling[2]) && !(active(3) && !scrolling[3]);
    if (!colourSlides) {
        // Every colour layer holds: fold the colour, channel by channel, and
        // its team half apart.
        bool separable = true;
        for (u32 c = 0; c < 3; ++c) {
            colourFolds[c] = FoldOf([&](f32 along, f32 across) {
                return ShadeColour(m, L, plan.colour, along, onRing(across)).base[c];
            });
            teamFolds[c] = FoldOf([&](f32 along, f32 across) {
                return ShadeColour(m, L, plan.colour, along, onRing(across)).team[c];
            });
            separable = separable && colourFolds[c].separable && teamFolds[c].separable;
        }
        if (separable) {
            for (u32 c = 0; c < 3; ++c) {
                plan.colourFold[c] = &colourFolds[c];
                plan.teamFold[c] = &teamFolds[c];
                fold4(fold, c, colourFolds[c]);
                fold4(teamFold, c, teamFolds[c]);
            }
        } else {
            look.notes.push_back("its still colour slides with its scrolling masks");
        }
    } else if (colourStill && !split) {
        look.notes.push_back("its still colour layers slide with its scrolling ones");
    }

    // The period of what slides.
    std::vector<const Layer*> moving;
    for (std::size_t k = 0; k < kSc2RibbonLayers; ++k) {
        if (!active(k))
            continue;
        const bool held = k < 4 ? plan.colourFold[0] != nullptr || (split && k < 2) : plan.maskFold[k - 4] != nullptr;
        if (!held)
            moving.push_back(&L[k]);
    }
    f32 P = CommonPeriod(moving);
    if (P < 0.0f) {
        look.notes.push_back("its scrolling texture does not repeat along the strip; it wraps at the strip's length");
        P = 1.0f;
    } else if (P == 0.0f) {
        P = 1.0f;
    }

    // A sheet that draws the team half alone folds as it does.
    const auto folds = [&](Sc2RibbonSheet& sheet) {
        const bool apart = plan.teamFold[0] != nullptr;
        sheet.fold = apart && sheet.look.team == Sc2CornTeam::Whole ? teamFold : fold;
        if (apart && sheet.look.team == Sc2CornTeam::Added)
            sheet.teamFold = teamFold;
    };
    if (split) {
        SheetPlan still = plan;
        still.colour = {true, true, false, false, false, false};
        std::vector<const Layer*> stillLayers;
        for (std::size_t k = 0; k < 2; ++k)
            if (active(k))
                stillLayers.push_back(&L[k]);
        const f32 Ps = CommonPeriod(stillLayers);
        const bool tiles = Ps > 0.0f && Ps < 1.0f - 1e-4f;
        Sc2CornSheet addLook = look;
        addLook.transparentType = look.blend == 2 ? "AdditiveNoAlpha" : "";
        addLook.notes.clear();
        out = BakeRibbonSheet(m, L, still, std::move(look), tiles ? Ps : 1.0f, tiles, ring);
        SheetPlan add = plan;
        add.colour = {false, false, true, true, false, false};
        Sc2RibbonSheetBake moved = BakeRibbonSheet(m, L, add, std::move(addLook), P, true, ring);
        moved.sheet.scrolls = true;
        folds(moved.sheet);
        folds(out.sheet);
        out.addPixels = std::move(moved.pixels);
        out.addTeamPixels = std::move(moved.teamPixels);
        out.add = std::move(moved.sheet);
        out.sheet.look.notes.push_back("its scrolling emissive is drawn as a second, additive strip");
        return out;
    }
    out = BakeRibbonSheet(m, L, plan, std::move(look), P, true, ring);
    out.sheet.scrolls = true;
    folds(out.sheet);
    return out;
}

} // namespace

Sc2RibbonSheetBake BakeSc2RibbonSheet(const nat::M3Standard& m, const std::array<bool, kSc2RibbonLayers>& scrolling,
                                      u32 ring, const Sc2CornTextureFetch& fetch) {
    Sc2RibbonSheetBake out = BakeWall(m, scrolling, Ring{ring, false}, fetch);
    // The viewer lights a ribbon as its material says (`DrawRibbon`).
    out.sheet.lit = (Bits(m.flags) & kMatUnshaded) == 0;
    if (out.sheet.lit && m.normalLayer && !CleanPath(m.normalLayer->texturePath).empty())
        out.sheet.look.notes.push_back("its normal map is not written; the strip is lit as if flat");
    // A tube is drawn from every side (`DrawRibbon` culls nothing), so what is
    // not opaque shows the far wall through the near one; additive, their sum.
    if (ring != 0 && out.pixels && out.sheet.look.refusal.empty() && out.sheet.look.blend != 0) {
        out.far = std::make_unique<Sc2RibbonSheetBake>(BakeWall(m, scrolling, Ring{ring, true}, fetch));
        out.far->sheet.lit = out.sheet.lit;
        out.far->sheet.look.notes.clear();
        if (out.far->add)
            out.far->add->look.notes.clear();
        out.sheet.look.notes.push_back("its tube's far wall is drawn as a second strip behind the near one");
    }
    return out;
}

} // namespace whiteout::flakes

#include "sc2_corn_sheet.h"

#include "sc2_sheet_layer.h"
#include "texture_bakes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>
#include <utility>

namespace whiteout::flakes {

namespace {

using namespace sc2sheet;

/// The sheet's longer side at most.
constexpr u32 kMaxSheet = 2048;
constexpr u32 kMinCell = 4;
/// What a tiled layer may grow a cell to past its own size.
constexpr f32 kMaxTiled = 1024.0f;
/// Random UV-offset variants baked for a layer that takes one (§7.2).
constexpr u32 kVariants = 8;
/// The alpha maps there are (`CornGeneratedTexture::Sc2AlphaLut`).
constexpr u32 kMaxAlphaSteps = 8;

/// One layer sampled at a quad UV, in cell @p frame of the grid and variant
/// offset @p offset.
Rgba Sample(const Layer& L, f32 u, f32 v, u32 frame, const Sc2CornFlipbook& grid, f32 du, f32 dv) {
    if (!L.active || L.image == nullptr || L.image->width() == 0)
        return {1, 1, 1, 1};
    if (L.flat)
        return L.mean;
    f32 su = u;
    f32 sv = v;
    if (L.mapping == kUvFlipbook) {
        if (grid.columns != 0 && grid.rows != 0) {
            const u32 cx = frame % grid.columns;
            const u32 cy = frame / grid.columns;
            su = u * grid.columnFraction + static_cast<f32>(cx) * grid.columnFraction;
            sv = v * grid.rowFraction + static_cast<f32>(cy) * grid.rowFraction;
        }
    } else if (ReadsQuad(L)) {
        // An explicit UV, and the particle's random tile where the layer takes one.
        if (L.randomOffset) {
            su += du;
            sv += dv;
        }
    } else {
        // The environment and tri-planar mappings read nothing on a particle.
        su = 0.0f;
        sv = 0.0f;
    }
    const f32 tu = L.r0[0] * su + L.r0[1] * sv + L.r0[2];
    const f32 tv = L.r1[0] * su + L.r1[1] * sv + L.r1[2];
    return SampleBilinear(*L.image, {tu, tv}, L.wrapU, L.wrapV);
}

/// The texels of @p L a quad shows along each side: its texture's, times its
/// tiling (§7.2).
std::array<f32, 2> TexelsOf(const Layer& L, const Sc2CornFlipbook& grid) {
    if (!L.active || L.image == nullptr || L.flat)
        return {0.0f, 0.0f};
    const f32 w = static_cast<f32>(L.image->width());
    const f32 h = static_cast<f32>(L.image->height());
    if (L.mapping == kUvFlipbook && grid.columns != 0 && grid.rows != 0)
        return {w * grid.columnFraction, h * grid.rowFraction};
    if (L.mapping != kUvFlipbook && !ReadsQuad(L))
        return {0.0f, 0.0f};
    return {std::min(std::fabs(L.r0[0]) * w + std::fabs(L.r1[0]) * h, std::max(w, kMaxTiled)),
            std::min(std::fabs(L.r0[1]) * w + std::fabs(L.r1[1]) * h, std::max(h, kMaxTiled))};
}

/// The draw's state, which a particle and a ribbon read alike: the blend
/// (promoted as `M3EffectiveBlend` promotes it under vertex alpha), the vertex
/// colour, the softness and the alpha test. False when there is no such blend
/// for it (@ref Sc2CornSheet::refusal says why).
bool ReadLook(const nat::M3Standard& m, bool faded, Sc2CornSheet& s) {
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
    faded = faded || s.vertexAlpha;
    if (faded && blend == 0)
        blend = 1;
    else if (faded && blend == 2)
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
    case 4:
    case 5:
    case 6:
        s.transparentType = "AlphaBlend";
        break;
    case 7:
        s.transparentType = "PremultipliedAlpha";
        s.premultiplied = true;
        break;
    default:
        s.refusal = "its material has an unknown blend (" + std::to_string(blend) + ")";
        return false;
    }
    if (blend == 0)
        s.notes.push_back("its opaque material is drawn alpha blended at full alpha");
    // Add and Mod take no alpha, and SC2 fades by the depth through the alpha.
    s.softness = ((extra & 3u) == 1u && (flags & kMatDisableSoft) == 0 && Bits(m.blendMode) != 0 && blend != 2 &&
                  !s.multiplies() && m.depthBlendFalloff > 0.0f)
                     ? m.depthBlendFalloff
                     : 0.0f;
    if (m.environmentLayer && !sc2sheet::CleanPath(m.environmentLayer->texturePath).empty() && !EnvironmentShades(m))
        s.notes.push_back("its environment layer is not baked");
    return true;
}

/// The look of what is added over the sheet of @p base, in its coverage:
/// `(A + E)·α + dst·(1 − α)` is the base blended plus `E·α`. A premultiplied
/// colour is not faded by its alpha, so neither is what is added to it.
Sc2CornSheet AddedLook(const Sc2CornSheet& base) {
    Sc2CornSheet out = base;
    out.transparentType =
        base.transparentType == "AdditiveNoAlpha" || base.transparentType == "PremultipliedAlpha" ? "AdditiveNoAlpha"
                                                                                                 : "";
    out.lit = false;
    out.notes.clear();
    return out;
}

/// A colour whose channels differ by more is a tint.
constexpr f32 kTintFloor = 0.1f;
/// Under half a byte's step: black.
constexpr f32 kTeamFloor = 0.5f / 255.0f;
/// The least @ref Sc2CornSheet::level of a sheet.
constexpr f32 kLeastLevel = 0.05f;

struct SplitSheets {
    tx::Texture pixels;
    std::optional<tx::Texture> team;
};

/// One sheet's shaded texels: the colour at a black team colour (floored at
/// 0), what a white one adds, and the masks' product as it is.
struct Shades {
    std::vector<f32> colour;
    std::vector<f32> team;
    std::vector<f32> alpha;

    explicit Shades(std::size_t texels) : colour(texels * 3, 0.0f), team(texels * 3, 0.0f), alpha(texels, 0.0f) {}

    void Set(std::size_t i, const TeamSplit& c, f32 a) {
        for (int k = 0; k < 3; ++k) {
            colour[i * 3 + k] = std::max(c.base[k], 0.0f);
            team[i * 3 + k] = c.team[k];
        }
        alpha[i] = std::max(a, 0.0f);
    }
};

/// The alpha as the sheet keeps it: the test cut in where the draw does not
/// weigh the alpha or takes it whole, and what goes past 1 divided out where
/// something fades it afterwards.
void FinishAlpha(Shades& px, Sc2CornSheet& s, bool alphaMoves) {
    const bool weighs = s.transparentType != "AdditiveNoAlpha";
    if (s.blend == 0) {
        // An opaque draw keeps full alpha past its test.
        for (f32& a : px.alpha)
            a = s.alphaTest > 0.0f && a < s.alphaTest ? 0.0f : 1.0f;
    } else if (s.alphaTest > 0.0f && (!weighs || s.premultiplied)) {
        for (std::size_t i = 0; i < px.alpha.size(); ++i) {
            if (px.alpha[i] >= s.alphaTest)
                continue;
            px.alpha[i] = 0.0f;
            for (int k = 0; k < 3; ++k)
                px.colour[i * 3 + k] = px.team[i * 3 + k] = 0.0f;
        }
        s.alphaTest = 0.0f;
    }
    const f32 peak = px.alpha.empty() ? 0.0f : *std::max_element(px.alpha.begin(), px.alpha.end());
    if (weighs && (s.vertexAlpha || alphaMoves) && peak > 1.0f + 0.5f / 255.0f)
        s.alphaSteps = std::min(kMaxAlphaSteps, static_cast<u32>(std::ceil(std::log2(peak))));
    const f32 scale = std::exp2(-static_cast<f32>(s.alphaSteps));
    for (f32& a : px.alpha)
        a = std::min(a * scale, 1.0f);
    // What is only added is its colour times its alpha, however either fades,
    // and the display's curve takes the two as one: of a glow over an alpha
    // blended sheet as well (@ref AddedLook).
    s.alphaInColour = s.transparentType.empty() && s.alphaSteps == 0 && s.alphaTest == 0.0f;
    if (!s.alphaInColour)
        return;
    for (std::size_t i = 0; i < px.alpha.size(); ++i) {
        for (int k = 0; k < 3; ++k) {
            px.colour[i * 3 + k] *= px.alpha[i];
            px.team[i * 3 + k] *= px.alpha[i];
        }
        px.alpha[i] = 1.0f;
    }
}

/// A sheet that multiplies the scene: black, and in its alpha how much it
/// leaves. SC2 multiplies each channel apart; one alpha takes their brightness.
SplitSheets FinishMultiply(const Shades& px, u32 width, u32 height, Sc2CornSheet& s) {
    std::vector<f32> left(px.alpha.size(), 0.0f);
    s.gain = 1.0f;
    f32 tint = 0.0f;
    for (std::size_t i = 0; i < left.size(); ++i) {
        const f32* c = &px.colour[i * 3];
        for (int k = 0; k < 3; ++k)
            left[i] += c[k] * kSc2MultiplyWeights[k];
        if (s.blend == 6)
            left[i] *= px.alpha[i];
        tint = std::max(tint, std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}));
        s.gain = std::max(s.gain, left[i]);
    }
    if (tint > kTintFloor)
        s.notes.push_back("it multiplies the scene by a colour; it darkens it alike in every channel");
    tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> out = sheet.data();
    std::fill(out.begin(), out.end(), u8{0});
    for (std::size_t i = 0; i < left.size(); ++i) {
        // What fails the alpha test leaves the scene whole.
        const f32 x = px.alpha[i] < s.alphaTest ? 1.0f : left[i] / s.gain;
        out[i * 4 + 3] = static_cast<u8>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f));
    }
    sheet.setSrgb(false);
    s.alphaTest = 0.0f;
    return {std::move(sheet), std::nullopt};
}

/// The sheet, and the team sheet where there is one: how the team colour takes
/// part, then each sheet divided by its peak past 1, which its renderer's
/// colour takes back.
SplitSheets FinishSheets(Shades& px, u32 width, u32 height, Sc2CornSheet& s, bool alphaMoves) {
    if (s.multiplies())
        return FinishMultiply(px, width, height, s);
    FinishAlpha(px, s, alphaMoves);
    const std::vector<f32>& colour = px.colour;
    std::vector<f32>& team = px.team;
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
    std::vector<f32> alpha = px.alpha;
    if (s.team == Sc2CornTeam::Added) {
        // Added in the base's own coverage: `(A + B·T)·α + dst·(1 − α)` is the
        // base alpha blended plus `B·T·α`. A premultiplied colour is not faded
        // by its alpha, so neither is its team half.
        s.teamType = s.transparentType == "AdditiveNoAlpha" || s.transparentType == "PremultipliedAlpha"
                         ? "AdditiveNoAlpha"
                         : "";
        s.teamAlphaInColour = s.alphaInColour || (s.teamType.empty() && s.alphaSteps == 0 && s.alphaTest == 0.0f);
        if (s.teamAlphaInColour && !s.alphaInColour) {
            teamPeak = 0.0f;
            for (std::size_t i = 0; i < team.size(); ++i)
                teamPeak = std::max(teamPeak, team[i] *= alpha[i / 3]);
        }
        s.teamGain = std::max(teamPeak, 1.0f);
        if (s.transparentType == "AlphaBlend")
            s.notes.push_back("its team colour is added by a second renderer; where it overlaps itself, the team "
                              "colour behind shows through");
    }
    if (std::max(s.gain, s.teamGain) > 1.0f && s.clampOutput)
        s.notes.push_back("its clamped output is drawn unclamped past 1");
    const auto encode = [&](const std::vector<f32>& rgb, f32 gain, f32& level) {
        f64 light = 0.0;
        f64 weighed = 0.0;
        for (std::size_t i = 0; i < alpha.size(); ++i) {
            const f64 shade = std::max({rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]}) / gain;
            light += shade * alpha[i];
            weighed += shade * shade * alpha[i];
        }
        level = light > 0.0 ? std::clamp(static_cast<f32>(weighed / light), kLeastLevel, 1.0f) : 1.0f;
        tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
        const std::span<u8> px = sheet.data();
        const auto byte = [](f32 x) { return static_cast<u8>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
        for (std::size_t i = 0; i < alpha.size(); ++i) {
            for (int k = 0; k < 3; ++k)
                px[i * 4 + k] = byte(std::pow(rgb[i * 3 + k] / gain, kSc2SheetPower / 2.2f));
            px[i * 4 + 3] = byte(alpha[i]);
        }
        sheet.setSrgb(false);
        return sheet;
    };
    SplitSheets out{encode(whole ? team : colour, s.gain, s.level), std::nullopt};
    if (s.team == Sc2CornTeam::Added) {
        if (s.teamAlphaInColour)
            std::fill(alpha.begin(), alpha.end(), 1.0f);
        out.team = encode(team, s.teamGain, s.teamLevel);
    }
    return out;
}

// Both games shift the scene behind a texel by the way its normal leans on the
// screen. StarCraft II's shift is a tenth of the strength at a unit's distance,
// in halves of the projection; Warcraft III keeps it in eight bits, 0.01375 of
// the screen at most, and lets it fall with the root of the distance instead
// (`sqrt(1000 / z)`). They are matched at Warcraft III's default camera.
constexpr f32 kCameraFar = 1650.0f;
constexpr f32 kCameraTilt = 0.559f; ///< The cosine of its 56 degrees down.
constexpr f32 kPullOfStrength = 0.1f * 0.5f * 2.38f / (kCameraFar / 100.0f) / 0.01375f;
/// The same shift is a smaller part of the screen across it than down it.
constexpr f32 kPullAcross = 9.0f / 16.0f;
/// How much of its shifts a map has in common past which they have a shape.
constexpr f32 kPullShape = 0.2f;

/// A distortion's sheet, from the normals in @p px's colour and its masks. What
/// is past Warcraft III's most comes ever closer to it, the way it points kept.
/// A @p strip runs across the screen as its sheet does, whose u is its length.
tx::Texture FinishPull(const Shades& px, u32 width, u32 height, const Sc2SheetPlan& plan, bool strip,
                       Sc2CornSheet& s) {
    s.distorts = true;
    s.alphaInColour = true;
    s.transparentType = "AlphaBlend";
    const f32 tilt = plan.sky * kCameraTilt;
    const f32 lies = std::sqrt(1.0f - tilt * tilt);
    const u32 cw = width / s.columns;
    const u32 ch = height / s.rows;
    std::vector<Vector2f> pull(px.alpha.size());
    f32 peak = 0.0f;
    f32 whole = 0.0f;
    f32 lost = 0.0f;
    f32 lean[2] = {};
    f32 shape[2][2] = {};
    for (std::size_t i = 0; i < pull.size(); ++i) {
        f32 nx = px.colour[i * 3] * 2.0f - 1.0f;
        f32 ny = px.colour[i * 3 + 1] * 2.0f - 1.0f;
        const f32 nz = std::sqrt(std::max(1.0f - nx * nx - ny * ny, 0.0f));
        if (strip)
            nx = -std::exchange(ny, -nx);
        const f32 reach = plan.strength * kPullOfStrength * px.alpha[i];
        const f32 v[2] = {nx * reach, (ny * lies + nz * tilt) * reach};
        const f32 length = std::hypot(v[0] * kPullAcross, v[1]);
        const f32 held = length <= 0.5f ? length : 1.0f - 0.5f * std::exp(1.0f - 2.0f * length);
        const f32 keep = length > 0.0f ? held / length : 0.0f;
        pull[i] = {v[0] * kPullAcross * keep, v[1] * keep};
        peak = std::max({peak, std::fabs(pull[i].x), std::fabs(pull[i].y)});
        whole += length;
        lost += length - held;
        const f32 r[2] = {(static_cast<f32>(i % width % cw) + 0.5f) / static_cast<f32>(cw) - 0.5f,
                          (static_cast<f32>(i / width % ch) + 0.5f) / static_cast<f32>(ch) - 0.5f};
        const f32 far = std::hypot(r[0], r[1]);
        for (int a = 0; a < 2; ++a) {
            lean[a] += v[a];
            for (int b = 0; b < 2; ++b)
                shape[a][b] += v[a] * r[b] / far;
        }
    }
    if (peak < 1.0f / 255.0f) {
        s.refusal = "it bends the scene by nothing";
        return {};
    }
    // Leaning one way, in or out, or round and round, whichever way the map's
    // green points.
    const f32 most = std::max({std::hypot(lean[0], lean[1]), std::fabs(shape[0][0]) + std::fabs(shape[1][1]),
                               std::fabs(shape[0][1]) + std::fabs(shape[1][0])});
    s.upright = most > kPullShape * whole;
    if (lost > 0.1f * whole)
        s.notes.push_back("its distortion is stronger than Warcraft III's gets; it is held to that");
    s.notes.push_back("it bends the scene behind it, which Warcraft III does in HD alone");
    s.gain = peak * std::sqrt(kCameraFar / 1000.0f);
    tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> out = sheet.data();
    // The game takes 128 for none.
    const auto byte = [&](f32 x) {
        return static_cast<u8>(std::lround(std::clamp(128.0f + 127.5f * x / peak, 0.0f, 255.0f)));
    };
    for (std::size_t i = 0; i < pull.size(); ++i) {
        out[i * 4] = byte(pull[i].x);
        out[i * 4 + 1] = byte(pull[i].y);
        out[i * 4 + 2] = out[i * 4 + 3] = 255;
    }
    sheet.setSrgb(false);
    return sheet;
}

/// A distortion's colour is its normal, StarCraft II's x in the alpha and its y
/// in the green.
TeamSplit NormalIn(const Rgba& texel) {
    TeamSplit out;
    out.base = {texel[3], texel[1], 0.0f};
    return out;
}

/// Whether @p L can say which way a distortion bends.
bool Bends(const Layer& L, Sc2CornSheet& s) {
    if (L.active && L.image != nullptr)
        return true;
    s.refusal = "the map that says which way it bends the scene did not decode";
    return false;
}

} // namespace

Sc2CornSheetBake BakeSc2CornSheet(const nat::M3Standard& m, const Sc2CornFlipbook& grid, const Sc2SheetPlan& plan,
                                  const Sc2CornTextureFetch& fetch) {
    Sc2CornSheetBake out;
    Sc2CornSheet& s = out.sheet;
    if (!ReadLook(m, plan.faded, s))
        return out;
    s.lit = plan.lit;

    std::vector<std::string> notes;
    std::array<Layer, kSc2SheetLayers> resolved;
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
        resolved[k] = Resolve(m, static_cast<Sc2SheetLayer>(k), plan.pose[k], fetch, notes);
    if (plan.distorts && !Bends(resolved[0], s))
        return out;
    // A quad faces the camera and its normal map tilts it texel by texel, for
    // the light and for a fresnel.
    const bool turns = std::any_of(resolved.begin(), resolved.end(), [](const Layer& L) { return L.active && Turns(L); });
    const Layer normal = plan.lit || turns ? ResolveNormal(m, fetch) : Layer{};
    constexpr u32 kFacings = 256;
    std::vector<std::pair<Layer*, std::array<f32, kFacings>>> turned;
    for (Layer& L : resolved)
        if (normal.active && L.active && Turns(L)) {
            turned.emplace_back(&L, std::array<f32, kFacings>{});
            for (u32 n = 0; n < kFacings; ++n) {
                Face(L, static_cast<f32>(n) / (kFacings - 1));
                turned.back().second[n] = L.fresnel;
            }
        }
    for (const std::string& n : notes)
        if (std::find(s.notes.begin(), s.notes.end(), n) == s.notes.end())
            s.notes.push_back(n);
    const Layer* const colourLayers[4] = {&resolved[0], &resolved[1], &resolved[2], &resolved[3]};
    const Layer& mask1 = resolved[4];
    const Layer& mask2 = resolved[5];
    std::vector<const Layer*> layers{&normal};
    for (const Layer& L : resolved)
        layers.push_back(&L);

    // The dimensions: the grid's cells where a layer walks the flip-book,
    // and the random offsets where a layer takes one.
    const bool flips = std::any_of(layers.begin(), layers.end(),
                                   [](const Layer* L) { return L->active && L->mapping == kUvFlipbook; });
    const bool offsets = grid.randomUv && std::any_of(layers.begin(), layers.end(), [](const Layer* L) {
                             return L->active && L->randomOffset && !L->flat && L->mapping != kUvFlipbook;
                         });
    // And the phases its moving textures pass through.
    s.phases = std::max<u32>(1, static_cast<u32>(plan.phases.size()));
    s.lap = plan.lap;
    const u32 room = std::max(1u, kSc2SheetCells / s.phases);
    if (flips && grid.columns != 0 && grid.rows != 0) {
        s.gridCells = grid.columns * grid.rows;
        s.frameStep = (s.gridCells + room - 1) / room;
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
        s.variants = std::max<u32>(1, std::min<u32>(kVariants, room / s.frames));
        s.notes.push_back("its random texture offset is drawn from " + std::to_string(s.variants) + " baked offsets");
    }

    // A cell keeps the resolution its layers show on the quad (§7.2).
    u32 cw = 32;
    u32 ch = 32;
    for (const Layer* L : layers) {
        const std::array<f32, 2> texels = TexelsOf(*L, grid);
        cw = std::max<u32>(cw, static_cast<u32>(std::lround(texels[0])));
        ch = std::max<u32>(ch, static_cast<u32>(std::lround(texels[1])));
    }
    const u32 cells = s.frames * s.variants * s.phases;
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
    Shades base(static_cast<std::size_t>(width) * height);
    std::optional<Shades> add;
    if (plan.split())
        add.emplace(static_cast<std::size_t>(width) * height);
    if (plan.lit && normal.active) {
        out.normalPixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
        out.normalPixels->setSrgb(false);
    }
    const Vector3f noTeam{0.0f, 0.0f, 0.0f};
    for (u32 cell = 0; cell < cells; ++cell) {
        const u32 frame = (cell / s.phases / s.variants) * s.frameStep;
        const u32 variant = cell / s.phases % s.variants;
        if (!plan.phases.empty())
            for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
                if (const std::optional<Sc2UvRows>& rows = plan.phases[cell % s.phases][k]) {
                    resolved[k].r0 = (*rows)[0];
                    resolved[k].r1 = (*rows)[1];
                }
        // An R2 sequence over the unit square: the offsets the variants stand for.
        const f32 du = variant == 0 ? 0.0f : std::fmod(0.5f + 0.7548777f * static_cast<f32>(variant), 1.0f);
        const f32 dv = variant == 0 ? 0.0f : std::fmod(0.5f + 0.5698403f * static_cast<f32>(variant), 1.0f);
        const u32 ox = (cell % s.columns) * cw;
        const u32 oy = (cell / s.columns) * ch;
        for (u32 y = 0; y < ch; ++y) {
            for (u32 x = 0; x < cw; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cw);
                const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(ch);
                const Rgba n = normal.active ? Sample(normal, u, v, frame, grid, du, dv) : Rgba{};
                for (auto& [layer, facings] : turned)
                    layer->fresnel = facings[static_cast<u32>(std::lround(FacingOf(n) * (kFacings - 1)))];
                Rgba texels[4];
                for (int k = 0; k < 4; ++k)
                    texels[k] = Sample(*colourLayers[k], u, v, frame, grid, du, dv);
                f32 a = 1.0f;
                for (const Layer* mask : {&mask1, &mask2})
                    if (mask->active)
                        a *= Value(*mask, Sample(*mask, u, v, frame, grid, du, dv), noTeam)[3];
                // Blend 6/7 fade the colour by the masks too (`b_iModAlpha`
                // without `b_useBlendAdd`); 7 fades by the vertex alpha alone.
                const std::size_t i = static_cast<std::size_t>(oy + y) * width + ox + x;
                base.Set(i, plan.distorts ? NormalIn(texels[0]) : Compose(m, colourLayers, texels, plan.base), a);
                if (add)
                    add->Set(i, Compose(m, colourLayers, texels, plan.add), a);
                if (out.normalPixels) {
                    // StarCraft II keeps x in the alpha and y in the green,
                    // Warcraft III in the red and the green.
                    u8* p = out.normalPixels->data().data() + i * 4;
                    p[0] = static_cast<u8>(std::lround(std::clamp(n[3], 0.0f, 1.0f) * 255.0f));
                    p[1] = static_cast<u8>(std::lround(std::clamp(n[1], 0.0f, 1.0f) * 255.0f));
                    p[2] = p[3] = 255;
                }
            }
        }
    }

    if (plan.distorts) {
        out.pixels = FinishPull(base, width, height, plan, false, s);
        return out;
    }
    if (add) {
        out.add = AddedLook(s);
        SplitSheets sheets = FinishSheets(*add, width, height, *out.add, plan.alphaMoves);
        out.addPixels = std::move(sheets.pixels);
        out.addTeamPixels = std::move(sheets.team);
    }
    SplitSheets sheets = FinishSheets(base, width, height, s, plan.alphaMoves);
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
/// The most keys of a wipe (@ref Sc2RibbonWipe), a fold's to a strip's length.
constexpr u32 kMostWipeKeys = 129;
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
    return L.mapping <= 1 || L.mapping == kUvFlipbook || AlongIsU(L);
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

    /// How the wall faces the camera there: the cosine of its normal, which the
    /// ring's points spread about its axis, to the view.
    f32 Facing(f32 across) const {
        if (edges == 0)
            return 1.0f;
        return std::cos(2.0f * std::numbers::pi_v<f32> * (At(across) - Ring{edges, false}.At(0.5f)));
    }
};

/// The layers of a strip as its wall faces the camera at @p across.
struct Faced {
    Layer L[kSc2SheetLayers];

    Faced(const Layer (&layers)[kSc2SheetLayers], const Ring& ring, f32 across) {
        const f32 facing = ring.Facing(across);
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k) {
            L[k] = layers[k];
            if (ring.edges != 0)
                Face(L[k], facing);
        }
    }
};

/// One layer at a point of the strip.
Rgba RibbonSample(const Layer& L, f32 along, f32 across) {
    if (!L.active || L.image == nullptr || L.image->width() == 0)
        return {1, 1, 1, 1};
    if (L.flat)
        return L.mean;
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

/// How many texels of @p L's own a length of 1 along the strip shows.
f32 AlongTexels(const Layer& L) {
    if (!L.active || L.image == nullptr)
        return 0.0f;
    const Rates r = RatesOf(L);
    return std::fabs(r.alongU) * static_cast<f32>(L.image->width()) +
           std::fabs(r.alongV) * static_cast<f32>(L.image->height());
}

/// How far off a layer's tiling may be drawn to come round with the others'.
constexpr f32 kTilingSlack = 1.0f / 16.0f;

/// The least strip length @p lead repeats over that every layer of @p layers
/// all but repeats over, and what each one's tiling is stretched by for it.
/// Art tiles by 0.33 for a third: beside a 1 that comes round once in a hundred.
std::optional<std::pair<f32, std::vector<f32>>> NearPeriod(const std::vector<const Layer*>& layers,
                                                           const Layer& lead) {
    const f32 base = AlongPeriod(lead);
    if (base <= 0.0f)
        return std::nullopt;
    for (u32 k = 1; k <= 16; ++k) {
        const f32 P = base * static_cast<f32>(k);
        std::vector<f32> stretch;
        for (const Layer* L : layers) {
            const f32 p = AlongPeriod(*L);
            if (p < 0.0f)
                return std::nullopt;
            const f32 turns = p > 0.0f ? P / p : 1.0f;
            const f32 whole = std::max(1.0f, std::round(turns));
            if (std::fabs(whole / turns - 1.0f) > kTilingSlack)
                break;
            stretch.push_back(whole / turns);
        }
        if (stretch.size() == layers.size())
            return std::pair{P, std::move(stretch)};
    }
    return std::nullopt;
}

/// @p L tiled @p by times as often along the strip.
Layer Stretched(Layer L, f32 by) {
    const std::size_t along = AlongIsU(L) ? 0 : 1;
    L.r0[along] *= by;
    L.r1[along] *= by;
    return L;
}

/// `F(across, along) ≈ A(across)·B(along)`, over the fold's grid.
struct Fold {
    bool separable = false;
    /// The split's mean error, of the mean.
    f32 miss = 0.0f;
    std::vector<f32> across; ///< A at `(i + 0.5) / kFoldAcross`.
    std::vector<f32> along;  ///< B at `j / (n − 1)` of its @p n.

    f32 AcrossAt(f32 a) const {
        const f32 x = std::clamp(a * static_cast<f32>(kFoldAcross) - 0.5f, 0.0f, static_cast<f32>(kFoldAcross - 1));
        const u32 i = std::min<u32>(static_cast<u32>(x), kFoldAcross - 2);
        const f32 f = x - static_cast<f32>(i);
        return across[i] + (across[i + 1] - across[i]) * f;
    }
};

/// The rank-1 split of @p F, sampled at @p steps along.
Fold FoldOf(const std::function<f32(f32 along, f32 across)>& F, u32 steps = kFoldAlong) {
    Fold out;
    std::vector<f32> grid(static_cast<std::size_t>(kFoldAcross) * steps);
    f32 peak = 0.0f;
    for (u32 j = 0; j < steps; ++j)
        for (u32 i = 0; i < kFoldAcross; ++i) {
            const f32 v = F(static_cast<f32>(j) / static_cast<f32>(steps - 1),
                            (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kFoldAcross));
            grid[j * kFoldAcross + i] = v;
            peak = std::max(peak, std::fabs(v));
        }
    out.along.assign(steps, 0.0f);
    out.across.assign(kFoldAcross, 0.0f);
    f32 mean = 0.0f;
    for (u32 j = 0; j < steps; ++j) {
        for (u32 i = 0; i < kFoldAcross; ++i)
            out.along[j] += grid[j * kFoldAcross + i];
        out.along[j] /= static_cast<f32>(kFoldAcross);
        mean += out.along[j];
    }
    mean /= static_cast<f32>(steps);
    if (mean > 1e-6f)
        for (u32 i = 0; i < kFoldAcross; ++i) {
            for (u32 j = 0; j < steps; ++j)
                out.across[i] += grid[j * kFoldAcross + i];
            out.across[i] /= static_cast<f32>(steps) * mean;
        }
    f32 error = 0.0f;
    for (u32 j = 0; j < steps; ++j)
        for (u32 i = 0; i < kFoldAcross; ++i) {
            const f32 off = std::fabs(grid[j * kFoldAcross + i] - out.across[i] * out.along[j]);
            error = std::max(error, off);
            out.miss += off;
        }
    out.separable = error <= kFoldTolerance * std::max(1.0f, peak);
    out.miss /= std::max(std::fabs(mean), 1e-6f) * static_cast<f32>(grid.size());
    return out;
}

/// The least repeat of a wipe, in strips: a finer one falls between its points.
constexpr f32 kLeastWipe = 0.25f;
/// The most a wipe that ends may miss its mask by: past it the mask is a shape
/// and no edge.
constexpr f32 kMostWipeMiss = 0.15f;

/// Where @p mask changes along the strip, for a wipe of it: over a repeat, or
/// from one of its clamped edges to the other. None where both its axes run
/// along.
std::optional<Sc2RibbonWipe> WipeOf(const Layer& mask, u32 rate) {
    const Rates r = RatesOf(mask);
    constexpr f32 kStill = 1e-6f;
    const bool onU = std::fabs(r.alongU) >= kStill;
    if (onU == (std::fabs(r.alongV) >= kStill))
        return std::nullopt;
    const f32 along = onU ? r.alongU : r.alongV;
    const f32 across = onU ? r.acrossU : r.acrossV;
    const f32 at = onU ? mask.r0[2] : mask.r1[2];
    Sc2RibbonWipe out;
    out.rate = rate;
    out.repeat = onU ? mask.wrapU : mask.wrapV;
    if (out.repeat) {
        out.span = 1.0f / std::fabs(along);
        return out.span < kLeastWipe ? std::nullopt : std::optional(out);
    }
    const f32 ends[4] = {-at / along, (1.0f - at) / along, (-at - across) / along, (1.0f - at - across) / along};
    out.from = *std::min_element(std::begin(ends), std::end(ends));
    out.span = *std::max_element(std::begin(ends), std::end(ends)) - out.from;
    return out;
}

/// The colour at a point of the strip from the colour layers @p include takes.
TeamSplit ShadeColour(const nat::M3Standard& m, const Layer (&L)[kSc2SheetLayers], const std::array<bool, 4>& include,
                      f32 along, f32 across) {
    const Layer* const layers[4] = {&L[0], &L[1], &L[2], &L[3]};
    Rgba texels[4];
    for (int k = 0; k < 4; ++k)
        texels[k] = include[k] ? RibbonSample(L[k], along, across) : Rgba{1, 1, 1, 1};
    return Compose(m, layers, texels, include);
}

/// What one sheet holds: which layers, and whether the colour and each mask
/// come from their textures or from a fold's across half.
struct StripPlan {
    std::array<bool, 4> colour{}; ///< the colour layers it shades
    const Fold* colourFold[3] = {nullptr, nullptr, nullptr};
    /// The team half's, beside a folded colour.
    const Fold* teamFold[3] = {nullptr, nullptr, nullptr};
    const Fold* maskFold[2] = {nullptr, nullptr};
    /// The normal map of a lit sheet, where it repeats as the sheet does.
    const Layer* normal = nullptr;
    /// Something moves the alpha under the sheet's.
    bool alphaMoves = false;
    /// The phases its layers' flip-books pass through, a row of the sheet each.
    std::span<const Sc2SheetPhase> phases;
    /// The whole plan, of a strip that bends the scene.
    const Sc2SheetPlan* pull = nullptr;
};

/// One sheet over one period, as the particle bake shades a cell; across a
/// tube, the wall @p ring names.
Sc2RibbonSheetBake BakeStrip(const nat::M3Standard& m, const Layer (&L)[kSc2SheetLayers], const StripPlan& plan,
                             Sc2CornSheet look, f32 period, bool repeat, Ring ring) {
    Sc2RibbonSheetBake out;
    Sc2RibbonSheet& sheet = out.sheet;
    sheet.look = std::move(look);
    sheet.period = period;
    sheet.repeat = repeat;

    // The resolution the textures it samples have along one period and across.
    f32 alongTexels = 0.0f;
    f32 acrossTexels = 0.0f;
    const auto shows = [&](const Layer& layer) {
        if (!layer.active || layer.image == nullptr)
            return;
        const Rates r = RatesOf(layer);
        alongTexels = std::max(alongTexels, AlongTexels(layer) * period);
        acrossTexels = std::max(acrossTexels, std::fabs(r.acrossU) * static_cast<f32>(layer.image->width()) +
                                                  std::fabs(r.acrossV) * static_cast<f32>(layer.image->height()));
    };
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
        if (k < 4 ? plan.colour[k] && plan.colourFold[0] == nullptr : plan.maskFold[k - 4] == nullptr)
            shows(L[k]);
    if (plan.normal != nullptr)
        shows(*plan.normal);
    if (ring.edges != 0)
        acrossTexels *= RingSpan(ring.edges);
    // A fresnel falls off across a tube whatever its texture's size, or with none.
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
        if (ring.edges != 0 && L[k].active && (k >= 4 || plan.colour[k]) &&
            static_cast<u32>(L[k].src->fresnelMode) != 0)
            acrossTexels = std::max(acrossTexels, static_cast<f32>(kFoldAcross));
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
    const u32 rows = std::max(1u, static_cast<u32>(plan.phases.size()));
    const u32 tall = std::min(side(acrossTexels), std::max(kMinCell, (kMaxSheet / rows) & ~3u));
    const u32 height = tall * rows;
    sheet.look.rows = sheet.look.phases = rows;

    Shades px(static_cast<std::size_t>(width) * height);
    if (plan.normal != nullptr) {
        out.normalPixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
        out.normalPixels->setSrgb(false);
    }
    const Vector3f noTeam{0.0f, 0.0f, 0.0f};
    Layer at[kSc2SheetLayers];
    std::copy(std::begin(L), std::end(L), at);
    for (u32 y = 0; y < height; ++y) {
        if (!plan.phases.empty() && y % tall == 0)
            for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
                if (const std::optional<Sc2UvRows>& moved = plan.phases[y / tall][k]) {
                    at[k].r0 = (*moved)[0];
                    at[k].r1 = (*moved)[1];
                }
        const f32 across = (static_cast<f32>(y % tall) + 0.5f) / static_cast<f32>(tall);
        const f32 onRing = ring.At(across);
        const Faced row(at, ring, across);
        for (u32 x = 0; x < width; ++x) {
            const f32 along = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(width) * period;
            const std::size_t i = static_cast<std::size_t>(y) * width + x;
            TeamSplit c;
            if (plan.colourFold[0] != nullptr) {
                for (int k = 0; k < 3; ++k) {
                    c.base[k] = plan.colourFold[k]->AcrossAt(across);
                    c.team[k] = plan.teamFold[k] != nullptr ? plan.teamFold[k]->AcrossAt(across) : 0.0f;
                }
            } else if (plan.pull != nullptr) {
                c = NormalIn(RibbonSample(row.L[0], along, onRing));
            } else {
                c = ShadeColour(m, row.L, plan.colour, along, onRing);
            }
            f32 a = 1.0f;
            for (u32 k = 0; k < 2; ++k)
                if (const Layer& mask = row.L[4 + k]; mask.active)
                    a *= plan.maskFold[k] != nullptr ? plan.maskFold[k]->AcrossAt(across)
                                                     : Value(mask, RibbonSample(mask, along, onRing), noTeam)[3];
            px.Set(i, c, a);
            if (out.normalPixels) {
                // The game's U runs along the strip and its V across, SC2's the
                // other way round: x' = −y and y' = −x, green pointing up.
                const Rgba n = RibbonSample(*plan.normal, along, onRing);
                u8* p = out.normalPixels->data().data() + i * 4;
                p[0] = static_cast<u8>(std::lround((1.0f - std::clamp(n[1], 0.0f, 1.0f)) * 255.0f));
                p[1] = static_cast<u8>(std::lround((1.0f - std::clamp(n[3], 0.0f, 1.0f)) * 255.0f));
                p[2] = p[3] = 255;
            }
        }
    }

    if (plan.pull != nullptr) {
        out.pixels = FinishPull(px, width, height, *plan.pull, true, sheet.look);
        return out;
    }
    SplitSheets sheets = FinishSheets(px, width, height, sheet.look, plan.alphaMoves);
    out.pixels = std::move(sheets.pixels);
    out.teamPixels = std::move(sheets.team);
    return out;
}

} // namespace

f32 Sc2RibbonWipe::At(f32 along) const {
    f32 x = (along - from) / span;
    x = (repeat ? x - std::floor(x) : std::clamp(x, 0.0f, 1.0f)) * static_cast<f32>(keys.size() - 1);
    const std::size_t i = std::min(static_cast<std::size_t>(x), keys.size() - 2);
    return keys[i] + (keys[i + 1] - keys[i]) * (x - static_cast<f32>(i));
}

std::array<Sc2RibbonLayerScroll, kSc2SheetLayers> Sc2RibbonLayerScrolls(const nat::M3Standard& m) {
    std::array<Sc2RibbonLayerScroll, kSc2SheetLayers> out{};
    std::vector<std::string> notes;
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k) {
        const Layer L = Resolve(m, static_cast<Sc2SheetLayer>(k), {}, {}, notes);
        if (!L.active || L.flat)
            continue;
        out[k].active = true;
        out[k].along = AlongIsU(L) ? 0u : 1u;
        if (CellRows(*L.src, 0))
            continue; // the frame's cell takes the offset's place
        out[k].animId = L.src->uvOffset.animId;
        out[k].rest = L.src->uvOffset.initValue;
    }
    return out;
}

namespace {

/// The sheets of one wall: the near one, or a tube's far one.
Sc2RibbonSheetBake BakeWall(const nat::M3Standard& m, const Sc2SheetPlan& plan,
                            const std::array<u32, kSc2SheetLayers>& rates, Ring ring,
                            const Sc2CornTextureFetch& fetch) {
    Sc2RibbonSheetBake out;
    Sc2CornSheet look;
    if (!ReadLook(m, plan.faded, look)) {
        out.sheet.look = std::move(look);
        return out;
    }
    look.lit = plan.lit;
    std::vector<std::string> notes;
    Layer L[kSc2SheetLayers];
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
        L[k] = Resolve(m, static_cast<Sc2SheetLayer>(k), plan.pose[k], fetch, notes);
    if (plan.distorts && !Bends(L[0], look)) {
        out.sheet.look = std::move(look);
        return out;
    }
    const Layer normal = plan.lit ? ResolveNormal(m, fetch) : Layer{};
    for (const Layer& l : L)
        if (l.active && !l.flat && !ReadsStrip(l))
            notes.push_back("its environment-mapped layer reads nothing on a strip");
    const auto note = [](Sc2CornSheet& s, const std::string& n) {
        if (std::find(s.notes.begin(), s.notes.end(), n) == s.notes.end())
            s.notes.push_back(n);
    };
    for (const std::string& n : notes)
        if (ring.edges == 0 || n != kFresnelFacing) // a tube's follows its faces
            note(look, n);

    const auto active = [&](std::size_t k) { return L[k].active; };
    // The rate a sheet of the colour layers @p on slides at: its emissives',
    // else its colour's, else its masks' that are not @p wiped.
    const auto leads = [&](const std::array<bool, 4>& on, const std::array<bool, 2>& wiped) {
        std::array<u32, kSc2SheetLayers + 1> weight{};
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            if (active(k) && rates[k] != 0 && (k >= 4 ? !wiped[k - 4] : on[k]))
                weight[rates[k]] += k >= 4 ? 1u : k < 2 ? 8u : 64u;
        const auto most = std::max_element(weight.begin(), weight.end());
        return *most == 0 ? 0u : static_cast<u32>(most - weight.begin());
    };
    // The colour and a mask at a point of the wall.
    const auto shade = [&](const std::array<bool, 4>& on, f32 along, f32 across) {
        return ShadeColour(m, Faced(L, ring, across).L, on, along, ring.At(across));
    };
    const auto masked = [&](std::size_t k, f32 along, f32 across) {
        const Faced at(L, ring, across);
        return Value(at.L[k], RibbonSample(at.L[k], along, ring.At(across)), Vector3f{0.0f, 0.0f, 0.0f})[3];
    };

    // One sheet of the wall, shading the colour layers of @p on.
    const auto bake = [&](const std::array<bool, 4>& on, Sc2CornSheet s) {
        StripPlan strip;
        strip.colour = on;
        strip.alphaMoves = plan.alphaMoves;
        strip.pull = plan.distorts ? &plan : nullptr;
        // A mask that slides by itself and splits into its two halves is no part
        // of the sheet: each point of the strip reads it where it has slid to.
        // So is one that ends, whatever else slides, for a sheet repeats.
        std::array<bool, 2> wiped{};
        Fold wipeFolds[2];
        std::vector<Sc2RibbonWipe> wipes;
        const auto wipe = [&](u32 k, bool repeats) {
            if (!active(4 + k) || wiped[k] || rates[4 + k] == 0)
                return;
            std::optional<Sc2RibbonWipe> w = WipeOf(L[4 + k], rates[4 + k]);
            if (!w || w->repeat != repeats)
                return;
            const u32 steps = std::clamp(static_cast<u32>(std::ceil(w->span * static_cast<f32>(kFoldAlong - 1))) + 1,
                                         kFoldAlong, kMostWipeKeys);
            wipeFolds[k] = FoldOf([&](f32 at, f32 across) { return masked(4 + k, w->from + at * w->span, across); }, steps);
            if (!wipeFolds[k].separable) {
                // Held still, one that uncovers the strip could hide it whole.
                if (repeats || wipeFolds[k].miss > kMostWipeMiss)
                    return;
                note(s, "a sliding mask's uneven edge is straightened");
            }
            wiped[k] = true;
            strip.maskFold[k] = &wipeFolds[k];
            strip.alphaMoves = true;
            w->keys = wipeFolds[k].along;
            wipes.push_back(std::move(*w));
        };
        for (u32 k = 0; k < 2; ++k)
            wipe(k, false);
        u32 rate = leads(on, wiped);
        bool led = false; // by a colour, not by a mask alone
        for (std::size_t k = 0; k < 4; ++k)
            led = led || (on[k] && active(k) && rate != 0 && rates[k] == rate);
        for (u32 k = 0; k < 2; ++k)
            if (!led || rates[4 + k] != rate)
                wipe(k, true);
        rate = leads(on, wiped);
        const auto slides = [&](std::size_t k) {
            return active(k) && rate != 0 && rates[k] == rate && (k < 4 || !wiped[k - 4]);
        };
        bool colourSlides = false;
        bool colourStill = false;
        for (std::size_t k = 0; k < 4; ++k) {
            colourSlides = colourSlides || (on[k] && slides(k));
            colourStill = colourStill || (on[k] && active(k) && !slides(k));
        }
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            if (active(k) && (k >= 4 ? !wiped[k - 4] : on[k]) && rates[k] != 0 && rates[k] != rate) {
                const bool glow = (on[2] && slides(2)) || (on[3] && slides(3));
                note(s, std::string("its layers scroll at several rates; the strip slides at its ") +
                            (glow ? "emissive's" : "leading layer's") + " and the others hold");
                break;
            }
        // A flip-book among them: a row of the sheet for each of its frames.
        bool steps = false;
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            steps = steps || (active(k) && (k >= 4 || on[k]) && !plan.phases.empty() && plan.phases.front()[k]);
        if (rate == 0) {
            std::vector<const Layer*> all;
            for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
                if (active(k) && (k >= 4 ? !wiped[k - 4] : on[k]))
                    all.push_back(&L[k]);
            if (steps)
                strip.phases = plan.phases;
            const f32 P = CommonPeriod(all);
            const bool tiles = P > 0.0f && P < 1.0f - 1e-4f;
            const f32 period = tiles ? P : 1.0f;
            if (s.lit && normal.active) {
                const f32 own = AlongPeriod(normal);
                if (!tiles || own == 0.0f || (own > 0.0f && Whole(period / own)))
                    strip.normal = &normal;
                else
                    note(s, "its normal map tiles apart from its colours; the strip is lit as if flat");
            }
            Sc2RibbonSheetBake made = BakeStrip(m, L, strip, std::move(s), period, tiles, ring);
            made.sheet.wipes = std::move(wipes);
            return made;
        }
        if (steps)
            note(s, "its flip-book holds one frame: another layer of it scrolls");
        if (s.lit && normal.active)
            note(s, "its normal map does not slide with its scroll; the strip is lit as if flat");

        // A scroll moves the whole sheet: what holds still keeps only its across
        // half there and gives its along half to the strip's colour (§8.3).
        Fold maskFolds[2];
        Fold colourFolds[3];
        Fold teamFolds[3];
        std::vector<std::array<f32, 4>> fold;
        std::vector<std::array<f32, 4>> teamFold;
        const auto fold4 = [&](std::vector<std::array<f32, 4>>& into, u32 lane, const Fold& f) {
            if (into.empty())
                into.assign(kFoldAlong, {1.0f, 1.0f, 1.0f, 1.0f});
            for (u32 j = 0; j < kFoldAlong; ++j)
                into[j][lane] *= f.along[j];
        };
        for (u32 k = 0; k < 2; ++k) {
            const Layer& mask = L[4 + k];
            if (!mask.active || slides(4 + k) || wiped[k])
                continue;
            maskFolds[k] = FoldOf([&](f32 along, f32 across) { return masked(4 + k, along, across); });
            if (maskFolds[k].separable) {
                strip.maskFold[k] = &maskFolds[k];
                strip.alphaMoves = true;
                fold4(fold, 3, maskFolds[k]);
                fold4(teamFold, 3, maskFolds[k]);
            } else {
                note(s, "a still alpha mask slides with its scrolling layers");
            }
        }
        if (!colourSlides) {
            // Every colour layer holds: fold the colour, channel by channel, and
            // its team half apart.
            bool separable = !plan.distorts;
            for (u32 c = 0; c < 3; ++c) {
                colourFolds[c] = FoldOf([&](f32 along, f32 across) { return shade(on, along, across).base[c]; });
                teamFolds[c] = FoldOf([&](f32 along, f32 across) { return shade(on, along, across).team[c]; });
                separable = separable && colourFolds[c].separable && teamFolds[c].separable;
            }
            if (separable) {
                for (u32 c = 0; c < 3; ++c) {
                    strip.colourFold[c] = &colourFolds[c];
                    strip.teamFold[c] = &teamFolds[c];
                    fold4(fold, c, colourFolds[c]);
                    fold4(teamFold, c, teamFolds[c]);
                }
            } else {
                note(s, "its still colour slides with its scrolling masks");
            }
        } else if (colourStill) {
            note(s, "its still colour layers slide with its scrolling ones");
        }

        // The period of what slides.
        std::vector<const Layer*> moving;
        std::vector<std::size_t> which;
        std::size_t lead = kSc2SheetLayers;
        f32 texels = 0.0f;
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            if (active(k) && (k < 4 ? on[k] && strip.colourFold[0] == nullptr : strip.maskFold[k - 4] == nullptr)) {
                moving.push_back(&L[k]);
                which.push_back(k);
                texels = std::max(texels, AlongTexels(L[k]));
                if (lead == kSc2SheetLayers && slides(k) && AlongPeriod(L[k]) > 0.0f)
                    lead = k;
            }
        f32 P = CommonPeriod(moving);
        // Layers that come round together late or never leave the strip a sliver
        // of its sheet.
        Layer tiled[kSc2SheetLayers];
        std::copy(std::begin(L), std::end(L), tiled);
        if (lead != kSc2SheetLayers && (P < 0.0f || P * texels > static_cast<f32>(kMaxSheet)))
            if (const auto near = NearPeriod(moving, L[lead]); near && (P < 0.0f || near->first < P)) {
                P = near->first;
                for (std::size_t n = 0; n < which.size(); ++n)
                    tiled[which[n]] = Stretched(L[which[n]], near->second[n]);
                note(s, "its layers' tilings are drawn a few percent off, so that they repeat together");
            }
        if (P < 0.0f)
            note(s, "its scrolling texture does not repeat along the strip; it wraps at the strip's length");
        if (P <= 0.0f)
            P = 1.0f;
        Sc2RibbonSheetBake made = BakeStrip(m, tiled, strip, std::move(s), P, true, ring);
        made.sheet.scroll = rate;
        made.sheet.wipes = std::move(wipes);
        // A sheet that draws the team half alone folds as it does.
        const bool apart = strip.teamFold[0] != nullptr;
        made.sheet.fold = apart && made.sheet.look.team == Sc2CornTeam::Whole ? teamFold : fold;
        if (apart && made.sheet.look.team == Sc2CornTeam::Added)
            made.sheet.teamFold = teamFold;
        return made;
    };

    // The colour in one sheet, or in two: as the plan parts it, or where the
    // emissives added to it do not slide as it does (§8.3, §8.4).
    std::array<bool, 4> first = plan.base;
    std::array<bool, 4> second = plan.add;
    if (!plan.split() && !look.multiplies()) {
        ColourTerms terms = TermsOf(m, {active(0), active(1), active(2), active(3)});
        // Two emissives over no colour part from each other.
        if (!terms.base[0] && !terms.base[1] && !terms.base[2] && !terms.base[3] && terms.add[2] && terms.add[3] &&
            !ModFamily(EmissiveOp(m, Sc2SheetLayer::Emissive2)))
            std::swap(terms.base[2], terms.add[2]);
        // The rates of a term's layers, a bit for each; 0 for nothing there.
        const auto motion = [&](const std::array<bool, 4>& on) {
            u32 all = 0;
            for (std::size_t k = 0; k < 4; ++k)
                all |= !on[k] ? 0u : 1u << rates[k];
            return all;
        };
        const u32 a = motion(terms.base);
        const u32 b = motion(terms.add);
        if (a != 0 && b != 0 && a != b) {
            first = terms.base;
            second = terms.add;
            note(look, b == 1 ? "its still emissive is drawn as a second, additive strip"
                              : "its scrolling emissive is drawn as a second, additive strip");
        }
    }
    if (second != std::array<bool, 4>{}) {
        Sc2RibbonSheetBake added = bake(second, AddedLook(look));
        out = bake(first, std::move(look));
        out.addPixels = std::move(added.pixels);
        out.addTeamPixels = std::move(added.teamPixels);
        out.add = std::move(added.sheet);
        return out;
    }
    return bake(first, std::move(look));
}

} // namespace

Sc2RibbonSheetBake BakeSc2RibbonSheet(const nat::M3Standard& m, const Sc2SheetPlan& plan,
                                      const std::array<u32, kSc2SheetLayers>& rates, u32 ring,
                                      const Sc2CornTextureFetch& fetch) {
    Sc2RibbonSheetBake out = BakeWall(m, plan, rates, Ring{ring, false}, fetch);
    // A tube is drawn from every side (`DrawRibbon` culls nothing), so what is
    // not opaque shows the far wall through the near one; additive, their sum.
    if (ring != 0 && out.pixels && out.sheet.look.refusal.empty() && out.sheet.look.blend != 0 && !plan.distorts) {
        out.far = std::make_unique<Sc2RibbonSheetBake>(BakeWall(m, plan, rates, Ring{ring, true}, fetch));
        out.far->sheet.look.notes.clear();
        if (out.far->add)
            out.far->add->look.notes.clear();
        out.sheet.look.notes.push_back("its tube's far wall is drawn as a second strip behind the near one");
    }
    return out;
}

} // namespace whiteout::flakes

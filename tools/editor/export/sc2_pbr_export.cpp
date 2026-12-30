// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "sc2_pbr_export.h"

#include "color_math.h"
#include "export_text.h"
#include "sc2_layer_rest.h"
#include "sc2_passes.h"
#include "sc2_reforged_look.h"
#include "slot_passes.h"
#include "texture_io.h"

#include "whiteout/flakes/util/texture_image_usage.h"

#include <whiteout/models/wem/anim/m3_uv.h>
#include <whiteout/models/wem/materials/features.h>
#include <whiteout/models/wem/materials/native.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace nat = ::whiteout::models::wem::native;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

/// Whether the specular map's samples are decoded before the bake reads them.
///
/// Yes, and not as a modelling choice: `DetermineImageUsage` gives a
/// `..._spec.dds` no data suffix, so `ApplyTextureSrgbPolicy` promotes it, and
/// the HD render path this export is compared against samples it through an
/// sRGB view. The number the game's own shader multiplies is the decoded one,
/// so that is the number a reflectance has to be derived from.
constexpr bool kSpecularIsDisplayReferred = true;

/// `MaterialFlag::SimulateRoughness` — StarCraft II's own PBR styling (the
/// StarTools guide: the spec map doubles as the envio mask, the gloss rides
/// its alpha as a perceptual roughness), on 1,801 StarCraft II and 4,972
/// Heroes materials. It is what turns `FakeEnergyConservingSpec` on
/// (4.8 0x102B36ED7).
constexpr u32 kSimulateRoughness = 0x800u;

/// The mean linear luminance over the sphere of the probe Reforged reflects:
/// the specular slice of the tileset's `Day_IBL.dds`, never the panorama
/// `exportPbr` names in slot 5. A StarCraft II envio layer adds `cube * tint *
/// mask` in radiance and Reforged adds `probe * F0`, so the F0 that keeps a
/// reflection as bright as it was is the mask times the ratio of the two
/// environments' brightness: StarCraft II's PBR cube averages 0.075,
/// `Reflection_Silver` 0.076, Heroes' shared reflection 0.025.
constexpr f32 kReforgedProbeLuminance = 0.38f;

/// The same rate for a Mod-op envio, by eye. `lit * cube * mask` holds the
/// HDR highlights of `lit`, which no F0 can say (`pbr_bake.h`), and at the
/// probe's own brightness the silver and golden skins came out nearly black.
constexpr f32 kModulatedProbeLuminance = 0.0875f;

/// What lobe width a mip-0 env-map lookup reads as once it is a probe
/// reflection. Sharp, but not a mirror — the source cubes are small and soft.
constexpr f32 kEnvRoughnessCap = 0.30f;

/// The black rim a solved surface wears: Reforged's Fresnel lights every edge,
/// a metal's or not, and `1 - 0.45 (1 - N.V)^2` holds it to StarCraft II's.
constexpr f32 kDarkRim = 0.45f;

/// The container every baked map name ends in.
constexpr std::string_view kDdsExtension = ".dds";

using nat::M3LayerBlendOp;
using nat::M3TextureLayer;
using nat::M3TextureLayerFlag;

const M3TextureLayer* LayerOf(const std::optional<M3TextureLayer>& layer) {
    if (!layer.has_value() || export_text::TrimFixedWidth(layer->texturePath).empty()) {
        return nullptr;
    }
    return &*layer;
}

/// Which component of a layer StarCraft II actually reads.
///
/// `SelectChannels` (psmateriallayer.fx, and `m3_standard.slang` after it)
/// splats one channel across all four for the single-channel modes, so a mask
/// authored in green is read from green and not from red. `RGB` forces alpha to
/// 1, which for the team ops means *the whole surface* — that is the one case
/// with no channel to name, so it comes back absent and the caller uses its
/// constant.
std::optional<tx::Channel> AlphaChannelFor(nat::M3ColorChannelSelect select) {
    switch (select) {
    case nat::M3ColorChannelSelect::Red:
        return tx::Channel::R;
    case nat::M3ColorChannelSelect::Green:
        return tx::Channel::G;
    case nat::M3ColorChannelSelect::Blue:
        return tx::Channel::B;
    case nat::M3ColorChannelSelect::Alpha:
    case nat::M3ColorChannelSelect::RGBA:
        return tx::Channel::A;
    case nat::M3ColorChannelSelect::RGB:
        break;
    }
    return std::nullopt;
}

/// The scalar component of a *mask* layer — gloss, occlusion, the environment
/// mask. Unlike the team mask above, a mask authored as a colour is greyscale
/// and red is as good as any of the three.
tx::Channel ScalarChannelFor(nat::M3ColorChannelSelect select) {
    return AlphaChannelFor(select).value_or(tx::Channel::R);
}

/// The mean linear RGB of a texture's top mip — the flat colour a map
/// collapses to when its target has no texture to give it.
void MeanLinearRgb(const tx::Texture& texture, f32 out[3]) {
    out[0] = out[1] = out[2] = 1.0f;
    const tx::Texture rgba = texture.copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> px = rgba.mipData(0);
    if (px.size() < 4) {
        return;
    }
    f64 sum[3] = {0.0, 0.0, 0.0};
    for (std::size_t i = 0; i < px.size(); i += 4) {
        for (int c = 0; c < 3; ++c) {
            sum[c] += color::SrgbToLinear(px[i + static_cast<std::size_t>(c)] / 255.0f);
        }
    }
    const f64 count = static_cast<f64>(px.size() / 4);
    for (int c = 0; c < 3; ++c) {
        out[c] = static_cast<f32>(sum[c] / count);
    }
}

/// The mean linear luminance of a texture's top mip — what an env map is
/// "worth" when its per-direction detail has to collapse into one scalar.
f32 MeanLinearLuminance(const tx::Texture& texture) {
    const tx::Texture rgba = texture.copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> px = rgba.mipData(0);
    if (px.size() < 4) {
        return 0.0f;
    }
    f64 sum = 0.0;
    const std::size_t count = px.size() / 4;
    for (std::size_t i = 0; i < px.size(); i += 4) {
        sum += 0.2126 * color::SrgbToLinear(px[i] / 255.0f) +
               0.7152 * color::SrgbToLinear(px[i + 1] / 255.0f) +
               0.0722 * color::SrgbToLinear(px[i + 2] / 255.0f);
    }
    return static_cast<f32>(sum / static_cast<f64>(count));
}

/// The linear luminance of a texture's brightest texel.
f32 PeakLinearLuminance(const tx::Texture& texture) {
    const tx::Texture rgba = texture.copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> px = rgba.mipData(0);
    f32 peak = 0.0f;
    for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
        peak = std::max(peak, 0.2126f * color::SrgbToLinear(px[i] / 255.0f) +
                                  0.7152f * color::SrgbToLinear(px[i + 1] / 255.0f) +
                                  0.0722f * color::SrgbToLinear(px[i + 2] / 255.0f));
    }
    return peak;
}

/// M3's layer blend vocabulary onto the bake's decal fold.
std::optional<tx::pbr::DecalOp> DecalOpFor(M3LayerBlendOp op) {
    switch (op) {
    case M3LayerBlendOp::Mod:
        return tx::pbr::DecalOp::Mod;
    case M3LayerBlendOp::Mod2x:
        return tx::pbr::DecalOp::Mod2x;
    case M3LayerBlendOp::Add:
        return tx::pbr::DecalOp::AddScaled;
    case M3LayerBlendOp::AddNoAlpha:
        return tx::pbr::DecalOp::Add;
    case M3LayerBlendOp::Lerp:
        return tx::pbr::DecalOp::Lerp;
    default:
        // The two TeamColor ops are masks, not colour.
        return std::nullopt;
    }
}

bool IsTeamOp(M3LayerBlendOp op) {
    return op == M3LayerBlendOp::TeamColorEmissiveAdd || op == M3LayerBlendOp::TeamColorDiffuseAdd;
}

bool IsAdditiveOp(M3LayerBlendOp op) {
    return op == M3LayerBlendOp::Add || op == M3LayerBlendOp::AddNoAlpha;
}

/// Whether an emissive under @p op is light of its own in the picture: added,
/// or laid over the surface by its alpha, which is its light plus less surface.
bool Glows(M3LayerBlendOp op) {
    return IsAdditiveOp(op) || op == M3LayerBlendOp::Lerp;
}

/// Whether @p op weighs a layer's colour by the layer's alpha.
bool WeighsColour(M3LayerBlendOp op) {
    return op == M3LayerBlendOp::Add || op == M3LayerBlendOp::Lerp;
}

/// @p sourcePath without its NULs and its extension, folders kept.
std::string StemOf(const std::string& sourcePath) {
    std::string base = export_text::TrimFixedWidth(sourcePath);
    const std::size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot > base.find_last_of("/\\") + 1) {
        base = base.substr(0, dot);
    }
    return base;
}

/// `Assets/Textures/Marine_Specular_Blood.dds` -> `.../Marine_Blood_orm.dds`,
/// which is the shape Reforged's own content uses (`..._Diffuse` beside
/// `..._ORM`) and therefore what a modder opening the folder expects. A known
/// role suffix is replaced rather than appended so the name does not read
/// `_specular_orm`.
std::string OrmNameFor(const std::string& sourcePath, const std::string& materialName,
                       u32 materialIndex) {
    std::string base = export_text::TrimFixedWidth(sourcePath);
    if (base.empty()) {
        base = materialName.empty() ? ("material" + std::to_string(materialIndex)) : materialName;
        // A material NAME is not a file name: `15 - Default` and `t Glow A`
        // are shipped spellings.
        for (char& c : base) {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
                c = '_';
            }
        }
    }
    base = StemOf(base);
    // Longest first: `_specular` before `_spec`, or the cut leaves `_ular`.
    static constexpr std::string_view kRoles[] = {"_specular", "_diffuse", "_emissive", "_normal",
                                                  "_emiss",    "_gloss",   "_spec",     "_diff",
                                                  "_norms",    "_norm",    "_nrm",      "_nom"};
    const std::string lowered = export_text::Lower(base);
    for (std::string_view role : kRoles) {
        const std::size_t at = lowered.rfind(role);
        if (at != std::string::npos) {
            // Cut the role out wherever it sits, not only off the end:
            // `Marine_Specular_Blood` is the shipped spelling and
            // `Marine_Specular_Blood_orm` names the wrong map twice.
            base.erase(at, role.size());
            break;
        }
    }
    return base + "_orm" + std::string(kDdsExtension);
}

/// `.../Overlord_Diffuse.dds` -> `.../Overlord_Diffuse<suffix>.dds`: a map this
/// material composed out of that one, which only its own slot may name.
std::string ComposedNameFor(const std::string& sourcePath, u32 materialIndex,
                            std::string_view suffix) {
    std::string base = StemOf(sourcePath);
    if (base.empty()) {
        base = "material" + std::to_string(materialIndex);
    }
    return base + std::string(suffix) + std::string(kDdsExtension);
}

/// The bind-pose tint of a layer, which is what the source's shader multiplies
/// its sample by, and of a solid layer the sample as well: the game reads the
/// colour of no other.
void LayerTintInto(const M3TextureLayer& layer, f32 extraMul, f32 out[3]) {
    std::array<f32, 4> rgb{1.0f, 1.0f, 1.0f, 1.0f};
    if (hasFlag(layer.flags, M3TextureLayerFlag::Color)) {
        rgb = sc2layer::Colour(layer);
    }
    const f32 mul = sc2layer::Multiply(layer) * extraMul;
    for (std::size_t i = 0; i < 3; ++i) {
        out[i] = rgb[i] * mul;
    }
}

bool IsClamped(const M3TextureLayer& layer) {
    return hasFlag(layer.flags, M3TextureLayerFlag::ColorClamp);
}

/// What a layer's alpha is scaled by before an op reads it: the alpha factor,
/// and the multiply, which StarCraft II applies to all four channels.
f32 AlphaScaleOf(const M3TextureLayer& layer) {
    return sc2layer::MapAlpha(layer) * sc2layer::Multiply(layer);
}

/// The alpha a diffuse layer's colour is added by (`b_iDiffuseOp`, 0x102B362F0):
/// a team mask leaves it 1 (`psmateriallayer.fx:215`), past the alpha factor.
tx::pbr::ColorInput::LayerAlpha DiffuseAlphaOf(const M3TextureLayer& layer, bool teamMasked) {
    const bool whole = teamMasked || layer.colorType == nat::M3ColorChannelSelect::RGB;
    return {.whole = whole, .scale = teamMasked ? sc2layer::Multiply(layer) : AlphaScaleOf(layer)};
}

/// The same as a weight, of a layer whose alpha is 1 to begin with.
f32 AlphaWeightOf(const M3TextureLayer& layer) {
    const f32 scale = AlphaScaleOf(layer);
    return IsClamped(layer) ? std::min(scale, 1.0f) : scale;
}

/// The one channel a layer splats over its colour, if its select names one.
std::optional<tx::Channel> SplatOf(const M3TextureLayer& layer) {
    return layer.colorType != nat::M3ColorChannelSelect::RGBA ? AlphaChannelFor(layer.colorType)
                                                              : std::nullopt;
}

/// A layer's colour as a bake input: its texture decoded as sRGB, its channel
/// select, its tint and its add.
tx::pbr::ColorInput ColorInputOf(const M3TextureLayer& layer, const tx::Texture* texture) {
    tx::pbr::ColorInput input;
    input.texture = texture;
    input.srgb = true;
    input.splat = SplatOf(layer);
    LayerTintInto(layer, 1.0f, input.scale);
    input.bias = sc2layer::Add(layer);
    input.clamped = IsClamped(layer);
    return input;
}

/// @p input, which is made of @p layer, as StarCraft II's shader reads it: in
/// gamma space, and inverted where the layer is.
tx::pbr::ColorInput AsShaded(tx::pbr::ColorInput input, const M3TextureLayer& layer) {
    input.srgb = false;
    if (hasFlag(layer.flags, M3TextureLayerFlag::ColorInvert)) {
        input.bias += input.scale[0];
        for (f32& scale : input.scale) {
            scale = -scale;
        }
        if (input.alpha) {
            input.alpha->scale = -input.alpha->scale;
        }
    }
    if (hasFlag(layer.flags, M3TextureLayerFlag::Color)) {
        // A solid layer's colour is in the scale already.
        input.texture = nullptr;
        std::fill(std::begin(input.constant), std::end(input.constant), 1.0f);
    }
    return input;
}

/// The most @p input comes to in a channel, weighed by its alpha or not.
f32 BoundOf(const tx::pbr::ColorInput& input, bool weighed) {
    const auto held = [&](f32 scale) {
        const f32 most = scale + std::max(input.bias, 0.0f);
        return input.clamped ? std::min(most, 1.0f) : most;
    };
    const f32 colour = held(std::max({input.scale[0], input.scale[1], input.scale[2]}));
    return colour * input.gain * (weighed && input.alpha ? held(input.alpha->scale) : 1.0f);
}

/// A layer is active with no texture when it is a solid colour (flag
/// `Color`), which `LayerOf`'s path test misses — 3,466 shipped masks, and
/// rim glows of one colour.
const M3TextureLayer* ActiveLayerOf(const std::optional<M3TextureLayer>& layer) {
    if (!layer.has_value()) {
        return nullptr;
    }
    if (hasFlag(layer->flags, M3TextureLayerFlag::Color)) {
        return &*layer;
    }
    return LayerOf(layer);
}

/// Whether @p layer, an active one or none, adds no colour to speak of. Nova's
/// cloak is lit from a diffuse of (5, 7, 12).
bool IsBlack(const M3TextureLayer* layer) {
    if (layer == nullptr) {
        return true;
    }
    const auto c = layer->color.initValue;
    return hasFlag(layer->flags, M3TextureLayerFlag::Color) &&
           color::Rec709Luminance(color::SrgbToLinear(c.r / 255.0f),
                                  color::SrgbToLinear(c.g / 255.0f),
                                  color::SrgbToLinear(c.b / 255.0f)) < 1.0f / 255.0f;
}

/// The `* alphaFactor`, invert, `* rgbMultiply + rgbAdd` tail every scalar
/// mask shares.
void ApplyMaskTail(const M3TextureLayer& layer, tx::pbr::ScalarInput& mask) {
    mask.scale = sc2layer::MapAlpha(layer);
    mask.invert = hasFlag(layer.flags, M3TextureLayerFlag::ColorInvert);
    mask.postScale = sc2layer::Multiply(layer);
    mask.bias = sc2layer::Add(layer);
}

/// Whether @p layer's colour is anything but its texels as they are.
bool Recolours(const M3TextureLayer& layer) {
    const tx::pbr::ColorInput input = ColorInputOf(layer, nullptr);
    return input.splat.has_value() || input.bias != 0.0f ||
           std::any_of(std::begin(input.scale), std::end(input.scale),
                       [](f32 scale) { return std::abs(scale - 1.0f) > 1.0f / 255.0f; });
}

/// Calls @p each with what @p mask comes to at every texel, tail and all.
template <class Each>
void ForEachValue(const tx::pbr::ScalarInput& mask, Each&& each) {
    const tx::Texture rgba = mask.texture->copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> px = rgba.mipData(0);
    const std::size_t channel = static_cast<std::size_t>(mask.channel);
    const auto read = [&](std::size_t at, bool decoded) {
        const f32 value = static_cast<f32>(px[at]) / 255.0f;
        return decoded ? color::SrgbToLinear(value) : value;
    };
    for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
        f32 texel = read(i + channel, mask.srgb && channel != 3);
        if (mask.luminance) {
            texel = color::Rec709Luminance(read(i, mask.srgb), read(i + 1, mask.srgb),
                                           read(i + 2, mask.srgb)) *
                    (mask.alphaWeighted ? read(i + 3, false) : 1.0f);
        }
        const f32 value = texel * mask.scale;
        each(std::clamp((mask.invert ? 1.0f - value : value) * mask.postScale + mask.bias, 0.0f,
                        1.0f));
    }
}

/// What @p mask comes to on average: what is left of one whose place on the
/// surface cannot be told.
f32 MeanOf(const tx::pbr::ScalarInput& mask) {
    if (mask.texture == nullptr) {
        return mask.constant;
    }
    f64 sum = 0.0;
    std::size_t count = 0;
    ForEachValue(mask, [&](f32 value) {
        sum += value;
        ++count;
    });
    return count != 0 ? static_cast<f32>(sum / static_cast<f64>(count)) : mask.constant;
}

/// Whether @p mask hides a whole line across each axis: the surface ends there,
/// and a mask that slid along that axis would carry the end over the mesh.
std::array<bool, 2> EndsAlong(const tx::pbr::ScalarInput& mask) {
    constexpr f32 kHidden = 0.05f;
    std::vector<f32> columns(mask.texture->width(), 0.0f), rows(mask.texture->height(), 0.0f);
    std::size_t at = 0;
    ForEachValue(mask, [&](f32 value) {
        if (const std::size_t row = at / columns.size(); row < rows.size()) {
            f32& column = columns[at % columns.size()];
            column = std::max(column, value);
            rows[row] = std::max(rows[row], value);
        }
        ++at;
    });
    const auto hides = [](f32 most) { return most < kHidden; };
    return {std::any_of(columns.begin(), columns.end(), hides),
            std::any_of(rows.begin(), rows.end(), hides)};
}

/// Whether @p texture's alpha says anything: a texel of its is not opaque.
bool HasAlpha(const tx::Texture& texture) {
    const tx::Texture rgba = texture.copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> px = rgba.mipData(0);
    for (std::size_t i = 3; i < px.size(); i += 4) {
        if (px[i] < 250) {
            return true;
        }
    }
    return false;
}

/// Whether @p mapping is one of the mesh's own UV sets, and not a projection
/// or a reflection that lands somewhere else each frame.
bool IsMeshUvSet(nat::M3UVMappingMode mapping) {
    const u32 set = static_cast<u32>(mapping);
    return set <= 1 || set == 9 || set == 10;
}

/// How often @p layer's map repeats, where none said is once.
Vector2f TilingOf(const M3TextureLayer& layer) {
    const Vector2f tiling = layer.uvTiling.initValue;
    return {tiling.x != 0.0f ? tiling.x : 1.0f, tiling.y != 0.0f ? tiling.y : 1.0f};
}

/// Where @p layer's map lies at rest.
wem::Matrix3x2f RestOf(const M3TextureLayer& layer) {
    wem::m3_uv::UvValues values;
    values.offset = layer.uvOffset.initValue;
    values.angle = layer.uvAngle.initValue.z;
    values.tiling = TilingOf(layer);
    return wem::m3_uv::MatrixOf(values);
}

/// Where a texel of @p lead's map lies on @p layer's, both at rest on one UV set.
wem::Matrix3x2f PlaceOn(const M3TextureLayer& layer, const M3TextureLayer& lead) {
    const wem::Matrix3x2f to = RestOf(layer);
    const wem::Matrix3x2f from = RestOf(lead);
    const f32 det = from.m[0][0] * from.m[1][1] - from.m[0][1] * from.m[1][0];
    wem::Matrix3x2f place;
    for (int r = 0; r < 2; ++r) {
        place.m[r][0] = (to.m[r][0] * from.m[1][1] - to.m[r][1] * from.m[1][0]) / det;
        place.m[r][1] = (to.m[r][1] * from.m[0][0] - to.m[r][0] * from.m[0][1]) / det;
        place.m[r][2] = to.m[r][2] - place.m[r][0] * from.m[0][2] - place.m[r][1] * from.m[1][2];
    }
    return place;
}

/// Whether one matrix places @p layer's map and @p lead's alike.
bool LiesAs(const M3TextureLayer& layer, const M3TextureLayer& lead) {
    constexpr f32 kNear = 0.005f;
    const wem::Matrix3x2f place = PlaceOn(layer, lead);
    const auto whole = [](f32 v) { return std::abs(v - std::round(v)) < kNear; };
    return std::abs(place.m[0][0] - 1.0f) < kNear && std::abs(place.m[0][1]) < kNear &&
           std::abs(place.m[1][0]) < kNear && std::abs(place.m[1][1] - 1.0f) < kNear &&
           whole(place.m[0][2]) && whole(place.m[1][2]);
}

/// How often a map at @p place repeats over the one it is placed on, by the
/// rows and columns of the matrix. None where that is no whole number.
std::optional<std::array<std::array<int, 2>, 2>> RepeatsOf(const wem::Matrix3x2f& place) {
    std::array<std::array<int, 2>, 2> repeats;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 2; ++c) {
            repeats[r][c] = static_cast<int>(std::lround(place.m[r][c]));
            if (std::abs(place.m[r][c] - static_cast<f32>(repeats[r][c])) > 0.005f) {
                return std::nullopt;
            }
        }
    }
    return repeats;
}

/// The longest length the repeats of all of @p tilings are whole numbers of,
/// as a tiling. None where a map would repeat too often in it to be drawn.
std::optional<f32> SharedTiling(const std::vector<f32>& tilings) {
    constexpr int kMostRepeats = 10;
    f32 least = std::abs(tilings.front());
    for (const f32 tiling : tilings) {
        least = std::min(least, std::abs(tiling));
    }
    for (int k = 1; k <= kMostRepeats; ++k) {
        const f32 shared = least / static_cast<f32>(k);
        if (std::all_of(tilings.begin(), tilings.end(), [&](f32 tiling) {
                const f32 repeats = std::abs(tiling) / shared;
                return repeats < static_cast<f32>(kMostRepeats) + 0.5f &&
                       std::abs(repeats - std::round(repeats)) <= 0.005f;
            })) {
            return shared;
        }
    }
    return std::nullopt;
}

/// @p layer's @p map redrawn to lie as @p lead's does, which a Reforged layer's
/// one matrix then places. None where it does not repeat as often as that.
std::optional<tx::Texture> LayAs(const tx::Texture& map, const M3TextureLayer& layer,
                                 const M3TextureLayer& lead) {
    constexpr u32 kLargest = 2048;
    const wem::Matrix3x2f place = PlaceOn(layer, lead);
    const auto repeats = RepeatsOf(place);
    if (!repeats) {
        return std::nullopt;
    }
    const auto& turn = *repeats;
    const tx::Texture source = map.copyAsFormat(tx::PixelFormat::RGBA8);
    const std::span<const u8> from = source.mipData(0);
    const int w = static_cast<int>(source.width());
    const int h = static_cast<int>(source.height());
    if (w == 0 || h == 0 || from.size() < static_cast<std::size_t>(w) * h * 4) {
        return std::nullopt;
    }
    const auto sized = [&](int column) {
        const int texels = std::max(std::abs(turn[0][column]) * w, std::abs(turn[1][column]) * h);
        return std::clamp(static_cast<u32>(texels), 1u,
                          std::max(kLargest, static_cast<u32>(std::max(w, h))));
    };
    tx::Texture laid = tx::Texture::create2D(tx::PixelFormat::RGBA8, sized(0), sized(1), 1);
    const std::span<u8> to = laid.mipData(0);
    const auto texel = [](int at, int size, bool wraps) {
        return wraps ? ((at % size) + size) % size : std::clamp(at, 0, size - 1);
    };
    const bool wrapU = hasFlag(layer.flags, M3TextureLayerFlag::UVWrapX);
    const bool wrapV = hasFlag(layer.flags, M3TextureLayerFlag::UVWrapY);
    std::size_t out = 0;
    for (u32 y = 0; y < laid.height(); ++y) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(laid.height());
        for (u32 x = 0; x < laid.width(); ++x, out += 4) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(laid.width());
            const f32 s = (static_cast<f32>(turn[0][0]) * u + static_cast<f32>(turn[0][1]) * v +
                           place.m[0][2]) *
                              static_cast<f32>(w) -
                          0.5f;
            const f32 t = (static_cast<f32>(turn[1][0]) * u + static_cast<f32>(turn[1][1]) * v +
                           place.m[1][2]) *
                              static_cast<f32>(h) -
                          0.5f;
            const int s0 = static_cast<int>(std::floor(s));
            const int t0 = static_cast<int>(std::floor(t));
            const f32 fs = s - static_cast<f32>(s0);
            const f32 ft = t - static_cast<f32>(t0);
            const std::size_t column[2] = {static_cast<std::size_t>(texel(s0, w, wrapU)),
                                           static_cast<std::size_t>(texel(s0 + 1, w, wrapU))};
            const std::size_t row[2] = {static_cast<std::size_t>(texel(t0, h, wrapV)),
                                        static_cast<std::size_t>(texel(t0 + 1, h, wrapV))};
            for (std::size_t c = 0; c < 4; ++c) {
                const auto at = [&](int i, int j) {
                    return static_cast<f32>(
                        from[(row[j] * static_cast<std::size_t>(w) + column[i]) * 4 + c]);
                };
                const f32 top = at(0, 0) + (at(1, 0) - at(0, 0)) * fs;
                const f32 bottom = at(0, 1) + (at(1, 1) - at(0, 1)) * fs;
                to[out + c] = static_cast<u8>(std::lround(top + (bottom - top) * ft));
            }
        }
    }
    return laid;
}

/// What @p layer's fresnel leaves of it at @p rim, `1 - |N.V|`: the shader's
/// `saturate(pow(rim, exponent) * scale + bias)`, or one less that power.
f32 FresnelAt(const M3TextureLayer& layer, f32 rim) {
    if (layer.fresnelMode == nat::M3FresnelMode::None) {
        return 1.0f;
    }
    f32 term = std::pow(std::max(rim, 0.0001f), layer.fresnelExponent);
    if (layer.fresnelMode == nat::M3FresnelMode::Inverted) {
        term = 1.0f - term;
    }
    return std::clamp(term * layer.fresnelMax + layer.fresnelMin, 0.0f, 1.0f);
}

/// The surface's opacity as Reforged's layer can state it: @ref facing, plus
/// @ref rim times `(1 - |N.V|)^2`.
struct ViewFade {
    f32 facing = 1.0f;
    f32 rim = 0.0f;
};

/// The @ref ViewFade nearest the product of @p layers' fresnels, over the share
/// of a round surface's picture each angle has, `2 * (1 - rim)`.
ViewFade FitViewFade(const std::vector<const M3TextureLayer*>& layers) {
    constexpr int kSteps = 64;
    f64 w = 0.0, wx = 0.0, wxx = 0.0, wy = 0.0, wxy = 0.0;
    for (int i = 0; i < kSteps; ++i) {
        const f32 rim = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kSteps);
        f32 shown = 1.0f;
        for (const M3TextureLayer* layer : layers) {
            shown *= FresnelAt(*layer, rim);
        }
        const f64 share = 2.0 * (1.0 - rim);
        const f64 x = static_cast<f64>(rim) * rim;
        w += share;
        wx += share * x;
        wxx += share * x * x;
        wy += share * shown;
        wxy += share * x * shown;
    }
    const f64 slope = (w * wxy - wx * wy) / (w * wxx - wx * wx);
    // Reforged's rim only adds: a surface brightest facing the camera keeps
    // its mean.
    if (slope <= 0.0) {
        return {static_cast<f32>(wy / w), 0.0f};
    }
    const f64 rim = std::min(slope, 1.0);
    return {static_cast<f32>(std::max((wy - rim * wx) / w, 0.0)), static_cast<f32>(rim)};
}

/// Whether two bakes are the same map to look at: the size, and each channel a
/// level apart on average at most. By the channel: a cutout of a few lines is
/// all in one.
bool SamePixels(const tx::Texture& a, const tx::Texture& b) {
    if (a.width() != b.width() || a.height() != b.height() || a.format() != b.format()) {
        return false;
    }
    const std::span<const u8> x = a.mipData(0), y = b.mipData(0);
    if (x.size() != y.size() || x.empty()) {
        return false;
    }
    std::array<u64, 4> apart{};
    for (std::size_t i = 0; i < x.size(); ++i) {
        apart[i % 4] += static_cast<u64>(std::abs(static_cast<int>(x[i]) - static_cast<int>(y[i])));
    }
    return std::all_of(apart.begin(), apart.end(), [&](u64 sum) { return sum <= x.size() / 4; });
}

/// The coverage term one alpha-mask layer states, as the engine computes its
/// alpha (`ComputeLayerColorInternal`): channel select, `* alphaFactor`,
/// invert, `* rgbMultiply + rgbAdd`.
tx::pbr::ScalarInput CoverageOf(const M3TextureLayer& layer, ExportTextureCache& cache,
                                const wem::ElementRef& where, wem::Diagnostics& out) {
    tx::pbr::ScalarInput mask;
    mask.constant = 1.0f;
    if (hasFlag(layer.flags, M3TextureLayerFlag::Color)) {
        // A solid-colour layer's alpha is its constant colour's.
        mask.constant = sc2layer::Colour(layer)[3];
    } else if (const std::optional<tx::Channel> channel = AlphaChannelFor(layer.colorType)) {
        mask.texture = cache.Decode(layer.texturePath);
        mask.channel = *channel;
        if (mask.texture == nullptr) {
            out.warn(wem::DiagCode::TextureUnresolved,
                     "the alpha mask '" + export_text::TrimFixedWidth(layer.texturePath) +
                         "' could not be decoded; the surface exports opaque",
                     where, wem::ProfileId::Wc3Reforged);
        }
    }
    // An RGB select forces the alpha to 1 (`SelectChannels`) — and the sweep
    // found zero shipped masks that use it — so the fall-through constant is
    // exactly what the engine reads.
    ApplyMaskTail(layer, mask);
    return mask;
}

/// The envio mask as `ApplyEnv` multiplies it: `cMaskValue.rgb` under Add
/// and Mod — the decoded RGB's luminance for an RGB select, RGB times alpha
/// for RGBA, one channel splatted otherwise — and `.a` under Lerp, where an
/// RGB select is a constant 1. The texture's own colour-space policy decides
/// the decode, the way the renderer binds it (a `_spec` map is sRGB).
tx::pbr::ScalarInput EnvMaskOf(const M3TextureLayer& layer, M3LayerBlendOp op,
                               ExportTextureCache& cache, const wem::ElementRef& where,
                               wem::Diagnostics& out) {
    tx::pbr::ScalarInput mask;
    mask.constant = 1.0f;
    const bool byAlpha = op == M3LayerBlendOp::Lerp;
    if (hasFlag(layer.flags, M3TextureLayerFlag::Color)) {
        const std::array<f32, 4> c = sc2layer::Colour(layer);
        mask.constant = byAlpha ? c[3] : color::Rec709Luminance(c[0], c[1], c[2]);
    } else {
        const std::string path = export_text::TrimFixedWidth(layer.texturePath);
        mask.texture = cache.Decode(layer.texturePath);
        if (mask.texture == nullptr) {
            out.warn(wem::DiagCode::TextureUnresolved,
                     "the envio mask '" + path +
                         "' could not be decoded; the reflection covers the surface",
                     where, wem::ProfileId::Wc3Reforged);
        }
        mask.srgb = !io::IsLinearImageUsage(io::DetermineImageUsage(path));
        switch (layer.colorType) {
        case nat::M3ColorChannelSelect::RGB:
            if (byAlpha) {
                mask.texture = nullptr;
            } else {
                mask.luminance = true;
            }
            break;
        case nat::M3ColorChannelSelect::RGBA:
            mask.channel = tx::Channel::A;
            mask.luminance = !byAlpha;
            mask.alphaWeighted = !byAlpha;
            break;
        default:
            mask.channel = AlphaChannelFor(layer.colorType).value_or(tx::Channel::R);
            break;
        }
    }
    ApplyMaskTail(layer, mask);
    return mask;
}

/// What a glow that is mostly out is held at in a map another shares.
constexpr f32 kLeastGlow = 1.0f / 16.0f;

/// One StarCraft II material's crossing into the Reforged material the derive
/// made for it, stage by stage in the order the stages depend on each other.
class MaterialBake {
public:
    MaterialBake(const nat::M3Standard& standard, const wem::Material& sc2Material,
                 wem::Material& wc3Material, u32 model, u32 index, ExportTextureCache& cache,
                 const tx::pbr::NormalRestatement& normal, const Sc2PbrBakeOptions& options,
                 bool heroes, const std::array<f32, 2>& usualGlows, Sc2PbrBakeResult& result,
                 wem::Diagnostics& out)
        : standard_(standard), sc2Material_(sc2Material), wc3Material_(wc3Material), model_(model),
          index_(index), where_(wem::ElementKind::Material, index), cache_(cache), normal_(normal),
          options_(options), heroes_(heroes), usualGlows_(usualGlows),
          heldGlows_{std::max(usualGlows[0], kLeastGlow), std::max(usualGlows[1], kLeastGlow)},
          result_(result), out_(out),
          emissiveLayers_{&standard.emissiveLayer1, &standard.emissiveLayer2},
          emissiveOps_{standard.emissiveBlendMode1, standard.emissiveBlendMode2} {}

    void Run();

    /// The texture animation of the tile every map is redrawn over, which is one
    /// map's: the feature, how often that map and the tile repeat along each axis
    /// of the mesh's coordinates, where they rest, and along which they stay.
    struct HeldMotion {
        wem::MaterialFeature feature;
        Vector2f repeats;
        Vector2f tile;
        Vector2f rest;
        std::array<bool, 2> still{};
    };
    const std::optional<HeldMotion>& heldMotion() const {
        return heldMotion_;
    }

private:
    struct Sources {
        const tx::Texture* specular = nullptr;
        const tx::Texture* gloss = nullptr;
        const tx::Texture* occlusion = nullptr;
        const tx::Texture* team = nullptr;
        tx::Channel glossChannel = tx::Channel::A;
        tx::Channel occlusionChannel = tx::Channel::R;
        std::optional<tx::Channel> teamChannel;
        bool teamWholeSurface = false;
        std::string ormNameSource;
    };

    void RestateNormal();
    void ResolveOrmSources();
    void ResolveTeamMasks();
    void LayOnGlow();
    void ResolveCoverage();
    void LayOnOneTile(const M3TextureLayer* lead);
    void ResolveViewFade();
    void ResolveRim();
    bool LiesApart(std::size_t slot) const;
    const tx::Texture* GlowMap(std::size_t slot);
    f32 GlowShare(std::size_t slot) const;
    bool AlphaMatters(std::size_t slot) const;
    tx::pbr::ColorInput GlowInput(std::size_t slot);
    f32 HdrEmissive() const;
    bool IsAdditive() const;
    bool IsGlowAlone() const;
    bool HasOrmSource() const;
    bool HasAnythingToBake() const;
    tx::pbr::SpecularReflectance Reflectance();
    void AddEnvioReflectance(tx::pbr::SpecularReflectance& reflectance);
    void ResolveDecal();
    void FoldEmissiveOp();
    tx::pbr::OrmRecipe OrmRecipeFrom(const tx::pbr::SpecularReflectance& reflectance) const;
    bool CanMatchLook() const;
    void MatchLook(const tx::pbr::OrmRecipe& recipe);
    void AddReflection(Sc2LookSource& source) const;
    void AddTeamGlow(Sc2LookSource& source);
    void PlaceTeamGlow(Sc2LookGlow glow);
    bool BakeOrmMap(tx::pbr::OrmRecipe recipe);
    void RewriteBaseColor(const tx::pbr::OrmRecipe& recipe);
    void BakeConstantBase(tx::pbr::BaseColorRecipe base);
    void ThinPaint(tx::Texture& base) const;
    const wem::TextureInput* MaskInput() const;
    u32 OrdinalOf(wem::SurfaceChannel channel, u32 nth) const;
    void HoldStill(wem::SurfaceChannel channel, u32 nth);
    u32 EmissiveOrdinal(std::size_t slot) const;
    void KeepOneMotion();
    void PlaceAsBase();
    void SumAdditiveEmissives();
    void BakeLoneEmissive();
    void CrossRimFresnel();
    void SpendViewFade(tx::pbr::ColorInput& color);
    void CrossViewFade();
    void BakeFlatEmissive(const M3TextureLayer& layer, f32 scale);
    void ScaleEmissive(f32 scale);
    void DropTeamEmissive();

    /// The texture slot @p slot of the derived material holds, repointed at @p texture.
    void SetSlotTexture(wem::PbrSlot slot, u32 texture);

    /// Keeps @p made under @p name, or under a name of this material's own
    /// where another's differs there; the document index it is kept at.
    u32 Keep(std::string name, BakedTexture made);

    const nat::M3Standard& standard_;
    const wem::Material& sc2Material_;
    wem::Material& wc3Material_;
    const u32 model_;
    const u32 index_;
    const wem::ElementRef where_;
    ExportTextureCache& cache_;
    const tx::pbr::NormalRestatement& normal_;
    const Sc2PbrBakeOptions& options_;
    const bool heroes_;
    const std::array<f32, 2> usualGlows_; ///< see UsualSc2Glows
    const std::array<f32, 2> heldGlows_;  ///< the same, of what a map shares with others
    Sc2PbrBakeResult& result_;
    wem::Diagnostics& out_;

    const std::array<const std::optional<M3TextureLayer>*, 2> emissiveLayers_;
    const std::array<M3LayerBlendOp, 2> emissiveOps_;

    wem::PbrDeferredBody* body_ = nullptr;
    Sources sources_;
    const M3TextureLayer* diffuseLayer_ = nullptr;
    const tx::Texture* diffuse_ = nullptr;
    bool diffuseIsTeamMasked_ = false;
    const M3TextureLayer* teamLayer_ = nullptr;
    std::size_t teamSlot_ = 0;
    bool anyTeam_ = false;
    tx::pbr::ScalarInput coverage_[2] = {{nullptr, tx::Channel::A, false, 1.0f},
                                         {nullptr, tx::Channel::A, false, 1.0f}};
    std::array<std::optional<tx::Texture>, 2> laidMasks_; ///< masks redrawn to lie as the paint
    std::array<std::optional<tx::Texture>, 2> laidGlows_;
    std::optional<M3TextureLayer> tile_; ///< what every map is redrawn over, where the paint's will not do
    std::optional<tx::Texture> laidPaint_;
    std::optional<HeldMotion> heldMotion_;
    bool alphaKeyed_ = false;
    bool hasCoverage_ = false;
    std::optional<Vector3f> plainBase_; ///< the colour of a diffuse map that gave way to the glow
    std::vector<const M3TextureLayer*> viewLayers_; ///< each fades the whole surface by the angle
    std::optional<ViewFade> viewFade_;
    f32 fadeGain_ = 1.0f; ///< what of the colour's strength past 1 the fade holds
    const M3TextureLayer* rim_ = nullptr;
    const M3TextureLayer* decalLayer_ = nullptr;
    tx::pbr::ColorInput decal_;
    tx::pbr::DecalOp decalOp_ = tx::pbr::DecalOp::Mod;
    std::optional<std::size_t> foldedSlot_; ///< the emissive that took the decal's place
    f32 litShare_ = 1.0f; ///< what an emissive that multiplies the surface leaves of it
    std::optional<Sc2ReforgedLook> look_; ///< of a surface that is solved, not converted
    bool ormLanded_ = false;
};

void MaterialBake::Run() {
    body_ = wc3Material_.MutableCommon().pbr();
    if (body_ == nullptr) {
        return;
    }
    // A diffuse layer's alpha factor scales its team mask, not the surface.
    if (const wem::TextureInput* base = body_->find(wem::PbrSlot::BaseColor)) {
        wem::TextureInput whole = *base;
        whole.weight = 1.0f;
        body_->set(wem::PbrSlot::BaseColor, whole);
    }
    if (IsGlowAlone()) {
        // StarCraft II's adds the glow and nothing else; lit, Reforged's adds
        // what the surface under it reflects a second time.
        wc3Material_.MutableCommon().flags |= wem::MaterialFlags::Unlit;
    }
    RestateNormal();
    ResolveOrmSources();
    ResolveTeamMasks();
    LayOnGlow();
    ResolveCoverage();
    ResolveViewFade();
    ResolveRim();
    KeepOneMotion();
    const bool solves = CanMatchLook();
    if (!solves && !HasAnythingToBake()) {
        // Nothing an ORM could say that the engine's neutral does not. A gloss
        // layer alone is not a reason: without a specular map the metalness is
        // zero, and a roughness on a surface with no reflectance is a channel
        // nobody reads.
        PlaceAsBase();
        return;
    }
    const tx::pbr::SpecularReflectance reflectance = Reflectance();
    ResolveDecal();
    FoldEmissiveOp();
    const tx::pbr::OrmRecipe recipe = OrmRecipeFrom(reflectance);
    if (solves && litShare_ == 1.0f) {
        MatchLook(recipe);
    }
    ormLanded_ = (look_ || HasOrmSource()) && BakeOrmMap(recipe);
    RewriteBaseColor(recipe);
    SumAdditiveEmissives();
    BakeLoneEmissive();
    CrossRimFresnel();
    CrossViewFade();
    DropTeamEmissive();
    PlaceAsBase();
}

bool MaterialBake::IsAdditive() const {
    return standard_.blendMode == nat::M3BlendMode::Add ||
           standard_.blendMode == nat::M3BlendMode::AlphaAdd;
}

/// Whether the surface adds its emissive to the scene and nothing it reflects.
bool MaterialBake::IsGlowAlone() const {
    return IsAdditive() && IsBlack(ActiveLayerOf(standard_.diffuseLayer)) &&
           ActiveLayerOf(standard_.specularLayer) == nullptr &&
           LayerOf(standard_.environmentLayer) == nullptr;
}

// --- the normal map ------------------------------------------------------
void MaterialBake::RestateNormal() {
    const M3TextureLayer* layer = LayerOf(standard_.normalLayer);
    if (layer == nullptr) {
        return;
    }
    const std::string path = export_text::TrimFixedWidth(layer->texturePath);
    const u32 index = cache_.IndexOf(path);
    if (index == wem::kInvalidIndex || result_.baked.find(index) != result_.baked.end()) {
        return;
    }
    if (const tx::Texture* decoded = cache_.Decode(path)) {
        if (std::optional<tx::Texture> restated = tx::pbr::ConvertNormalXInAlpha(*decoded, normal_)) {
            result_.baked.emplace(index, BakedTexture::Declared(std::move(*restated), tx::PixelFormat::BC5));
        }
    }
}

// --- what the ORM is made of ---------------------------------------------
void MaterialBake::ResolveOrmSources() {
    if (const M3TextureLayer* layer = LayerOf(standard_.specularLayer)) {
        sources_.specular = cache_.Decode(layer->texturePath);
        sources_.ormNameSource = export_text::TrimFixedWidth(layer->texturePath);
    }
    // A gloss layer scales the SPECULARITY, and the shader reads its alpha
    // after the channel-select splat (`psmaterial.fx:579`). A layer whose
    // select is RGB has that alpha forced to 1, so it leaves the exponent
    // alone rather than zeroing it.
    if (const M3TextureLayer* layer = LayerOf(standard_.glossLayer)) {
        if (const std::optional<tx::Channel> channel = AlphaChannelFor(layer->colorType)) {
            sources_.gloss = cache_.Decode(layer->texturePath);
            sources_.glossChannel = *channel;
        }
    }
    if (const M3TextureLayer* layer = LayerOf(standard_.ambientOcclusionLayer)) {
        // The ORM is one map over the base colour's coordinates, the rule the
        // masks and the decal below already follow: an occlusion on another UV
        // set would land on texels it was never painted for.
        // SM_ArmorySpectreCrate's cloak reuses its diffuse over UV 1 as
        // occlusion, and baked, it stained the cloth.
        const M3TextureLayer* paint = LayerOf(standard_.diffuseLayer);
        if (paint != nullptr && layer->uvMapping != paint->uvMapping) {
            out_.warn(wem::DiagCode::LossyKindConversion,
                      "the ambient occlusion samples a different UV set than the diffuse; "
                      "it is not baked into the occlusion map",
                      where_, wem::ProfileId::Wc3Reforged);
        } else if (const std::optional<tx::Channel> channel = AlphaChannelFor(layer->colorType)) {
            // On RGB it is 1 everywhere, as for the gloss above.
            sources_.occlusion = cache_.Decode(layer->texturePath);
            sources_.occlusionChannel = *channel;
        }
    }
}

// --- the team-colour mask, which is two mechanisms -----------------------
//
// The one that matters is not a combine op. `psmateriallayer.fx` tints the
// ALBEDO through the diffuse layer's own alpha where that layer's channel
// select is RGBA and the material no doodad's (`m3_surface_table.cpp`) --
// `lerp(teamColour, texel.rgb, pow(texel.a, exponent))` --
// so the team *weight* is `1 - diffuse.a`, the exponent is engine-set to 1, and
// this is how nearly every unit in both games is coloured. The renderer says so
// in as many words: "the alpha-mask layers times the alpha factor -- NOT the
// diffuse alpha, which is the team-colour mask".
//
// The other is the `TeamColor*Add` op on an emissive layer, and it is the rare
// one: 10,527 of 176,955 shipped standard materials across both games, every
// one of them `TeamColorEmissiveAdd`, 9,905 on emissive 1 and 861 on emissive
// 2, and not one on the decal's `layerBlendMode`.
void MaterialBake::ResolveTeamMasks() {
    diffuseLayer_ = LayerOf(standard_.diffuseLayer);
    // A material with no specular map still names its ORM after a real
    // texture, so a constants-only bake (a whole-surface team glow) lands
    // beside the model's other maps instead of at the root.
    if (sources_.ormNameSource.empty() && diffuseLayer_ != nullptr) {
        sources_.ormNameSource = export_text::TrimFixedWidth(diffuseLayer_->texturePath);
    }
    diffuseIsTeamMasked_ = diffuseLayer_ != nullptr &&
                           diffuseLayer_->colorType == nat::M3ColorChannelSelect::RGBA &&
                           standard_.materialClass != nat::M3MaterialClass::Doodad;
    diffuse_ = diffuseLayer_ != nullptr ? cache_.Decode(diffuseLayer_->texturePath) : nullptr;

    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        if (teamLayer_ == nullptr && IsTeamOp(emissiveOps_[slot])) {
            teamLayer_ = LayerOf(*emissiveLayers_[slot]);
            teamSlot_ = slot;
        }
    }
    if (teamLayer_ != nullptr) {
        sources_.team = cache_.Decode(teamLayer_->texturePath);
        sources_.teamChannel = AlphaChannelFor(teamLayer_->colorType);
        sources_.teamWholeSurface = !sources_.teamChannel.has_value();
    }
    anyTeam_ = sources_.team != nullptr || (diffuseIsTeamMasked_ && diffuse_ != nullptr);
}

// --- the coverage, which never used to cross at all ----------------------
//
// StarCraft II's per-texel coverage is its ALPHA-MASK LAYERS -- `cFinal.a =
// mask1.a * mask2.a * alphaFactor` (psmaterial.fx:380) -- and Reforged reads
// coverage off the base colour's alpha. 104,869 of 176,955 shipped materials
// carry a mask, and without this an alpha-tested export either leaked the team
// mask as the cutout (unbaked diffuse) or erased the cutout (baked opaque).
void MaterialBake::ResolveCoverage() {
    // StarCraft II tests the COMPOSED coverage against a per-material
    // threshold; Warcraft III's Transparent filter tests the written alpha at a
    // fixed 0.75. A keyed surface therefore bakes the test's RESULT (0/255 at
    // the source's own cut-off).
    alphaKeyed_ = standard_.blendMode == nat::M3BlendMode::Opaque && standard_.alphaTestThreshold > 0;
    // Every surface whose blend READS the written alpha takes the composed
    // coverage — with no masks that is a constant 1, and writing THAT is
    // still the fix: StarCraft II's coverage was 1 (`vertColor.a *
    // alphaFactor`; the masks are the only per-texel term), while an unbaked
    // export hands Warcraft III whatever the texture's own alpha holds.
    // Additive and the two modulates ignore it on both engines.
    hasCoverage_ = alphaKeyed_ || standard_.blendMode == nat::M3BlendMode::AlphaBlend ||
                   standard_.blendMode == nat::M3BlendMode::AlphaAdd;
    if (!hasCoverage_) {
        return;
    }
    // With no diffuse map the glow is what the masks have to lie over.
    const M3TextureLayer* glow = nullptr;
    for (const std::optional<M3TextureLayer>* layer : emissiveLayers_) {
        glow = glow != nullptr ? glow : LayerOf(*layer);
    }
    LayOnOneTile(diffuseLayer_ != nullptr ? diffuseLayer_ : glow);
    const std::array<const M3TextureLayer*, 2> masks = {ActiveLayerOf(standard_.alphaLayer1),
                                                       ActiveLayerOf(standard_.alphaLayer2)};
    for (std::size_t i = 0; i < masks.size(); ++i) {
        if (masks[i] == nullptr) {
            continue;
        }
        // The bake samples every source over the base colour's coordinates, so
        // a mask on another UV set cannot be composed from pixels alone --
        // where the two sets land a texel depends on the mesh. 18,792 of ~119k
        // shipped mask layers do this. The fallback is the DIFFUSE's own alpha
        // when the diffuse is not team-masked: a glow texture's alpha usually
        // resembles its mask, and forcing opaque instead turned the Aiur light
        // bridge's translucent beams into a solid white sheet. A team-masked
        // diffuse still goes opaque -- its alpha is the team mask, and leaking
        // THAT as coverage is the original P0 bug.
        //
        // A blended surface has a third answer where the diffuse has no alpha to
        // lend, or the mask no place on the mesh at all: as much of it as the
        // mask shows on average. A hologram's noise lies over the screen.
        if (diffuseLayer_ != nullptr && !hasFlag(masks[i]->flags, M3TextureLayerFlag::Color) &&
            masks[i]->uvMapping != diffuseLayer_->uvMapping) {
            if (!alphaKeyed_ && (diffuseIsTeamMasked_ || diffuse_ == nullptr ||
                                 !HasAlpha(*diffuse_) || !IsMeshUvSet(masks[i]->uvMapping))) {
                coverage_[i].constant = MeanOf(CoverageOf(*masks[i], cache_, where_, out_));
                out_.info(wem::DiagCode::LossyKindConversion,
                          std::string("alpha mask ") + (i == 0 ? "1" : "2") +
                              " does not lie as the diffuse does; its mean stands in for it",
                          where_, wem::ProfileId::Wc3Reforged);
            } else if (!diffuseIsTeamMasked_ && diffuse_ != nullptr) {
                coverage_[i].texture = diffuse_;
                coverage_[i].channel = tx::Channel::A;
                out_.info(wem::DiagCode::LossyKindConversion,
                          std::string("alpha mask ") + (i == 0 ? "1" : "2") +
                              " samples a different UV set than the diffuse; "
                              "the diffuse's own alpha stands in for it",
                          where_, wem::ProfileId::Wc3Reforged);
            } else {
                out_.warn(wem::DiagCode::LossyKindConversion,
                          std::string("alpha mask ") + (i == 0 ? "1" : "2") +
                              " samples a different UV set than the diffuse; "
                              "the cutout cannot be baked and the surface "
                              "exports opaque there",
                          where_, wem::ProfileId::Wc3Reforged);
            }
            continue;
        }
        coverage_[i] = CoverageOf(*masks[i], cache_, where_, out_);
        if (diffuseLayer_ == nullptr && glow != nullptr && coverage_[i].texture != nullptr &&
            masks[i]->uvMapping != glow->uvMapping) {
            const f32 mean = MeanOf(coverage_[i]);
            coverage_[i] = {nullptr, tx::Channel::A, false, mean};
            out_.info(
                wem::DiagCode::LossyKindConversion,
                std::string("alpha mask ") + (i == 0 ? "1" : "2") +
                    " samples a different UV set than the glow it masks; its mean stands in for it",
                where_, wem::ProfileId::Wc3Reforged);
        }
        // With no map to mask, the first mask is what the second has to lie over.
        const M3TextureLayer* lead = diffuseLayer_ != nullptr ? diffuseLayer_ : glow;
        if (lead == nullptr && i == 1 && coverage_[0].texture != nullptr) {
            lead = masks[0];
        }
        lead = tile_ ? &*tile_ : lead;
        if (lead == nullptr || coverage_[i].texture == nullptr ||
            (masks[i]->uvMapping == lead->uvMapping && LiesAs(*masks[i], *lead))) {
            continue;
        }
        if (masks[i]->uvMapping == lead->uvMapping) {
            laidMasks_[i] = LayAs(*coverage_[i].texture, *masks[i], *lead);
        }
        if (laidMasks_[i]) {
            coverage_[i].texture = &*laidMasks_[i];
        } else if (!alphaKeyed_) {
            const f32 mean = MeanOf(coverage_[i]);
            coverage_[i] = {nullptr, tx::Channel::A, false, mean};
            out_.info(wem::DiagCode::LossyKindConversion,
                      std::string("alpha mask ") + (i == 0 ? "1" : "2") +
                          " does not repeat as the map it lies over; its mean stands in for it",
                      where_, wem::ProfileId::Wc3Reforged);
        }
    }
}

// --- maps that repeat apart -----------------------------------------------
//
// One matrix places all of a layer's maps. The void thrasher's ring is painted
// two by three times over under masks that repeat once by four and once by two,
// and their means drew it as a grey sheet. Nor does one matrix move them apart:
// its paint slid off under a mask that stays, and took the mask along. Where
// every map repeats a whole number of times over one tile, each is redrawn over
// that tile, which is what the layer then places. @p lead is the map the masks
// lie over.
void MaterialBake::LayOnOneTile(const M3TextureLayer* lead) {
    if (alphaKeyed_ || lead == nullptr || hasFlag(lead->flags, M3TextureLayerFlag::Color) ||
        !IsMeshUvSet(lead->uvMapping)) {
        return;
    }
    // What the ORM and the normals are made of stays where the paint lies.
    for (const std::optional<M3TextureLayer>* other :
         {&standard_.decalLayer, &standard_.specularLayer, &standard_.glossLayer,
          &standard_.normalLayer, &standard_.ambientOcclusionLayer,
          &standard_.environmentMaskLayer}) {
        if (LayerOf(*other) != nullptr) {
            return;
        }
    }
    struct Placed {
        const M3TextureLayer* layer;
        u32 ordinal;
    };
    std::vector<Placed> maps; // the masks first
    bool apart = false;
    u32 nth = 0;
    for (const std::optional<M3TextureLayer>* mask :
         {&standard_.alphaLayer1, &standard_.alphaLayer2}) {
        const M3TextureLayer* layer = ActiveLayerOf(*mask);
        const u32 ordinal =
            layer != nullptr ? OrdinalOf(wem::SurfaceChannel::Coverage, nth++) : wem::kInvalidIndex;
        if (layer != nullptr && !hasFlag(layer->flags, M3TextureLayerFlag::Color) &&
            layer->uvMapping == lead->uvMapping) {
            maps.push_back({layer, ordinal});
            apart = apart || !RepeatsOf(PlaceOn(*layer, *lead));
        }
    }
    const std::size_t masks = maps.size();
    if (lead == diffuseLayer_) {
        maps.push_back({lead, OrdinalOf(wem::SurfaceChannel::Color, 0)});
    }
    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        const M3TextureLayer* layer = LayerOf(*emissiveLayers_[slot]);
        if (layer != nullptr && !hasFlag(layer->flags, M3TextureLayerFlag::Color)) {
            if (layer->uvMapping != lead->uvMapping) {
                return;
            }
            maps.push_back({layer, OrdinalOf(wem::SurfaceChannel::Emissive, EmissiveOrdinal(slot))});
        }
    }
    const auto motionOf = [&](const Placed& map) -> const wem::MaterialFeature* {
        for (const wem::MaterialFeature& feature : sc2Material_.Common().features) {
            if (feature.layer == map.ordinal && feature.kind() == wem::FeatureKind::UvAnimation) {
                return &feature;
            }
        }
        return nullptr;
    };
    const auto moving = std::find_if(maps.begin(), maps.end(), motionOf);
    const bool parted = masks != 0 && moving != maps.end() &&
                        !std::all_of(maps.begin(), maps.end(), motionOf);
    if (!apart && !parted) {
        return;
    }
    std::vector<f32> across, down;
    for (const Placed& map : maps) {
        if (!hasFlag(map.layer->flags, M3TextureLayerFlag::UVWrapX) ||
            !hasFlag(map.layer->flags, M3TextureLayerFlag::UVWrapY)) {
            return;
        }
        across.push_back(TilingOf(*map.layer).x);
        down.push_back(TilingOf(*map.layer).y);
    }
    const std::optional<f32> x = SharedTiling(across), y = SharedTiling(down);
    if (!x || !y) {
        return;
    }
    M3TextureLayer tile = *lead;
    tile.uvOffset.initValue = {0.0f, 0.0f};
    tile.uvAngle.initValue = {0.0f, 0.0f, 0.0f};
    tile.uvTiling.initValue = {*x, *y};
    if (std::any_of(maps.begin(), maps.end(), [&](const Placed& map) {
            return !RepeatsOf(PlaceOn(*map.layer, tile));
        })) {
        return; // one is turned
    }
    // The tile moves as the first map that moves, the masks before the paint, for
    // they are what shows where the surface is. The derive keeps no mask's
    // motion, so it is the StarCraft II material's.
    if (moving != maps.end()) {
        const wem::Matrix3x2f lies = RestOf(*moving->layer);
        const auto along = [&](int c) {
            return std::max(std::abs(lies.m[0][c]), std::abs(lies.m[1][c]));
        };
        const Vector2f rest = moving->layer->uvOffset.initValue;
        heldMotion_ = HeldMotion{*motionOf(*moving), {along(0), along(1)}, {*x, *y}, rest};
        tile.uvOffset.initValue = rest;
    }
    for (std::size_t i = 0; heldMotion_ && i < maps.size(); ++i) {
        if (motionOf(maps[i]) != nullptr) {
            continue;
        }
        tx::pbr::ScalarInput stays;
        if (i < masks) {
            stays = CoverageOf(*maps[i].layer, cache_, where_, out_);
        } else {
            stays.texture = cache_.Decode(maps[i].layer->texturePath);
            stays.luminance = true;
        }
        const std::optional<tx::Texture> laid =
            stays.texture != nullptr ? LayAs(*stays.texture, *maps[i].layer, tile) : std::nullopt;
        if (laid) {
            stays.texture = &*laid;
            const std::array<bool, 2> ends = EndsAlong(stays);
            heldMotion_->still = {heldMotion_->still[0] || ends[0],
                                  heldMotion_->still[1] || ends[1]};
        }
    }
    tile_ = tile;
    for (auto& [slot, input] : body_->slots) {
        input.uvTransform = RestOf(tile);
    }
    if (diffuseLayer_ != nullptr && diffuse_ != nullptr) {
        laidPaint_ = LayAs(*diffuse_, *diffuseLayer_, tile);
        diffuse_ = laidPaint_ ? &*laidPaint_ : diffuse_;
    }
    out_.info(wem::DiagCode::LossyKindConversion,
              "the maps repeat apart from each other and are redrawn over one tile", where_,
              wem::ProfileId::Wc3Reforged);
}

// --- a glow that lies apart from the paint under it -----------------------
//
// A Reforged layer has one set of coordinates. Where an additive surface's glow
// and its masks share a UV set its diffuse does not lie on, the masks say where
// it shows at all, so the glow's coordinates lead and the diffuse, a tile that
// only colours what they let through, crosses as its mean colour.
void MaterialBake::LayOnGlow() {
    if (standard_.blendMode != nat::M3BlendMode::AlphaAdd || diffuse_ == nullptr) {
        return;
    }
    const M3TextureLayer* glow = nullptr;
    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        const M3TextureLayer* layer = LayerOf(*emissiveLayers_[slot]);
        if (layer == nullptr) {
            continue;
        }
        if (glow != nullptr || !IsAdditiveOp(emissiveOps_[slot])) {
            return;
        }
        glow = layer;
    }
    if (glow == nullptr || glow->uvMapping == diffuseLayer_->uvMapping ||
        !IsMeshUvSet(glow->uvMapping)) {
        return;
    }
    bool masked = false;
    for (const std::optional<M3TextureLayer>* mask :
         {&standard_.alphaLayer1, &standard_.alphaLayer2}) {
        const M3TextureLayer* layer = ActiveLayerOf(*mask);
        if (layer == nullptr || hasFlag(layer->flags, M3TextureLayerFlag::Color)) {
            continue;
        }
        if (layer->uvMapping != glow->uvMapping) {
            return;
        }
        masked = true;
    }
    const wem::TextureInput* lead = body_->find(wem::PbrSlot::Emissive);
    const wem::TextureInput* base = body_->find(wem::PbrSlot::BaseColor);
    if (!masked || lead == nullptr || base == nullptr) {
        return;
    }
    f32 mean[3];
    f32 tint[3];
    MeanLinearRgb(*diffuse_, mean);
    LayerTintInto(*diffuseLayer_, 1.0f, tint);
    plainBase_ = Vector3f{mean[0] * tint[0], mean[1] * tint[1], mean[2] * tint[2]};
    wem::TextureInput placed = *lead;
    placed.weight = base->weight;
    body_->set(wem::PbrSlot::BaseColor, placed);
    diffuseLayer_ = nullptr;
    diffuse_ = nullptr;
    diffuseIsTeamMasked_ = false;
    out_.info(wem::DiagCode::LossyKindConversion,
              "the glow and its masks lie on another UV set than the diffuse, which crosses as its "
              "mean colour",
              where_, wem::ProfileId::Wc3Reforged);
}

// --- one layer, one texture matrix ----------------------------------------
//
// The writer takes a layer's motion from the first of its maps that is keyed,
// and its placement from the first that states one. Both are the base colour's:
// a diffuse that gave way to the glow, or is a plain colour, moves nothing, and
// a glow redrawn to lie as the diffuse stays where it was drawn. A reflection's
// is a turn of the sky, and moved Void Narud's skin. Over a surface that covers
// what is behind it, no other map moves the paint either.
void MaterialBake::KeepOneMotion() {
    if (tile_) {
        std::vector<wem::MaterialFeature>& features = wc3Material_.MutableCommon().features;
        std::erase_if(features, [](const wem::MaterialFeature& feature) {
            return feature.kind() == wem::FeatureKind::UvAnimation;
        });
        if (heldMotion_) {
            features.push_back(heldMotion_->feature);
            features.back().layer = 0; // the layer's placement is every slot's
        }
        return;
    }
    const bool painted = standard_.blendMode == nat::M3BlendMode::Opaque &&
                         diffuseLayer_ != nullptr &&
                         !hasFlag(diffuseLayer_->flags, M3TextureLayerFlag::Color);
    if (const wem::CompositeBody* stack = sc2Material_.Common().composite()) {
        const auto paint = std::find_if(
            stack->layers.begin(), stack->layers.end(), [](const wem::CompositeLayer& layer) {
                return layer.target == wem::SurfaceChannel::Color;
            });
        std::erase_if(wc3Material_.MutableCommon().features, [&](const wem::MaterialFeature& feature) {
            if (feature.kind() != wem::FeatureKind::UvAnimation ||
                feature.layer >= stack->layers.size()) {
                return false;
            }
            const auto moves = stack->layers.begin() + feature.layer;
            return moves->target == wem::SurfaceChannel::Environment || (painted && moves != paint);
        });
    }
    if (diffuseLayer_ == nullptr && ActiveLayerOf(standard_.diffuseLayer) != nullptr) {
        HoldStill(wem::SurfaceChannel::Color, 0);
    }
    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        if (LiesApart(slot)) {
            HoldStill(wem::SurfaceChannel::Emissive, EmissiveOrdinal(slot));
        }
    }
}

/// The ordinal of the @p nth layer that writes @p channel.
u32 MaterialBake::OrdinalOf(wem::SurfaceChannel channel, u32 nth) const {
    const wem::CompositeBody* stack = sc2Material_.Common().composite();
    for (u32 ordinal = 0; stack != nullptr && ordinal < stack->layers.size(); ++ordinal) {
        if (stack->layers[ordinal].target == channel && nth-- == 0) {
            return ordinal;
        }
    }
    return wem::kInvalidIndex;
}

/// Takes the motion off the @p nth layer that writes @p channel.
void MaterialBake::HoldStill(wem::SurfaceChannel channel, u32 nth) {
    const u32 ordinal = OrdinalOf(channel, nth);
    if (ordinal == wem::kInvalidIndex) {
        return;
    }
    std::erase_if(wc3Material_.MutableCommon().features, [&](const wem::MaterialFeature& feature) {
        return feature.layer == ordinal && feature.kind() == wem::FeatureKind::UvAnimation;
    });
}

/// Which of the layers that write the emissive the one of @p slot is.
u32 MaterialBake::EmissiveOrdinal(std::size_t slot) const {
    return slot == 1 && ActiveLayerOf(*emissiveLayers_[0]) != nullptr ? 1u : 0u;
}

void MaterialBake::PlaceAsBase() {
    const wem::TextureInput* base = body_->find(wem::PbrSlot::BaseColor);
    if (base == nullptr || !base->hasTexture()) {
        return;
    }
    const auto place = base->uvTransform;
    for (auto& [slot, input] : body_->slots) {
        input.uvTransform = place;
    }
}

// --- a surface that shows by the angle it is seen at ----------------------
//
// The holograms and the cloaks are drawn by fresnels on their alpha masks, or
// on the one map an additive surface shows: there at the silhouette and gone
// facing the camera, or the other way round. Reforged's rim raises a layer's
// alpha as well as its colour, by `opacity * (1 - |N.V|)^2`, so the layer's
// alpha takes what is left facing the camera and the rim the rest.
void MaterialBake::ResolveViewFade() {
    const auto fades = [](const M3TextureLayer* layer) {
        return layer != nullptr && layer->fresnelMode != nat::M3FresnelMode::None;
    };
    if (hasCoverage_ && !alphaKeyed_) {
        for (const std::optional<M3TextureLayer>* mask :
             {&standard_.alphaLayer1, &standard_.alphaLayer2}) {
            if (const M3TextureLayer* layer = ActiveLayerOf(*mask); fades(layer)) {
                viewLayers_.push_back(layer);
            }
        }
    }
    if (IsAdditive() && LayerOf(standard_.environmentLayer) == nullptr) {
        std::vector<const M3TextureLayer*> shown;
        if (const M3TextureLayer* diffuse = ActiveLayerOf(standard_.diffuseLayer);
            !IsBlack(diffuse)) {
            shown.push_back(diffuse);
        }
        bool twice = false; // the `Add` op weighs a layer's colour by its own faded alpha
        for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
            if (const M3TextureLayer* layer = ActiveLayerOf(*emissiveLayers_[slot]);
                !IsBlack(layer)) {
                shown.push_back(layer);
                twice = WeighsColour(emissiveOps_[slot]);
            }
        }
        if (shown.size() == 1 && fades(shown.front())) {
            viewLayers_.insert(viewLayers_.end(), twice ? 2 : 1, shown.front());
        }
    }
    if (!viewLayers_.empty()) {
        viewFade_ = FitViewFade(viewLayers_);
    }
}

/// The emissive whose fresnel crosses as the layer's rim: an additive one that
/// glows at the silhouette, of one colour or of a map lit all over. The mean of
/// a map of a few lights says nothing of the rest of the surface.
void MaterialBake::ResolveRim() {
    constexpr f32 kLitAllOver = 0.08f;
    if (viewFade_ && viewFade_->rim > 0.0f) {
        return; // a layer has one rim
    }
    for (std::size_t slot = 0; slot < emissiveLayers_.size() && rim_ == nullptr; ++slot) {
        const M3TextureLayer* layer = ActiveLayerOf(*emissiveLayers_[slot]);
        // A negative scale is an inverted ramp, bright facing the camera.
        if (layer == nullptr || layer->fresnelMode != nat::M3FresnelMode::Standard ||
            layer->fresnelMax < 0.0f || !IsAdditiveOp(emissiveOps_[slot]) ||
            std::find(viewLayers_.begin(), viewLayers_.end(), layer) != viewLayers_.end()) {
            continue;
        }
        const tx::Texture* map = hasFlag(layer->flags, M3TextureLayerFlag::Color)
                                     ? nullptr
                                     : cache_.Decode(layer->texturePath);
        if (map == nullptr ||
            MeanLinearLuminance(*map) >= kLitAllOver * PeakLinearLuminance(*map)) {
            rim_ = layer;
        }
    }
}

/// Whether emissive @p slot is on the diffuse's UV set and lies apart from it,
/// or from the tile the maps share.
bool MaterialBake::LiesApart(std::size_t slot) const {
    const M3TextureLayer* layer = LayerOf(*emissiveLayers_[slot]);
    const M3TextureLayer* lead = tile_ ? &*tile_ : diffuseLayer_;
    return layer != nullptr && lead != nullptr && layer->uvMapping == lead->uvMapping &&
           !LiesAs(*layer, *lead);
}

/// Emissive @p slot's map, redrawn where the diffuse's matrix would misplace it.
const tx::Texture* MaterialBake::GlowMap(std::size_t slot) {
    const tx::Texture* map = cache_.Decode((*emissiveLayers_[slot])->texturePath);
    if (map == nullptr || !LiesApart(slot)) {
        return map;
    }
    if (!laidGlows_[slot]) {
        laidGlows_[slot] = LayAs(*map, **emissiveLayers_[slot], tile_ ? *tile_ : *diffuseLayer_);
    }
    return laidGlows_[slot] ? &*laidGlows_[slot] : map;
}

/// Whether the op of emissive @p slot weighs its map by an alpha that is not 1.
bool MaterialBake::AlphaMatters(std::size_t slot) const {
    const M3TextureLayer* layer = LayerOf(*emissiveLayers_[slot]);
    return layer != nullptr && WeighsColour(emissiveOps_[slot]) &&
           (layer->colorType != nat::M3ColorChannelSelect::RGB || AlphaWeightOf(*layer) != 1.0f);
}

/// How strong emissive @p slot's colour is in its map, which looks the same
/// from every side: of its fresnel what is there facing the camera beside a
/// rim that crosses, or the mean; and of a solid colour its alpha, where the op
/// weighs by it. A map's alpha is @ref GlowInput's.
f32 MaterialBake::GlowShare(std::size_t slot) const {
    const M3TextureLayer* layer = ActiveLayerOf(*emissiveLayers_[slot]);
    if (layer == nullptr) {
        return 1.0f;
    }
    const bool weighed = WeighsColour(emissiveOps_[slot]);
    f32 share = 1.0f;
    if (weighed && hasFlag(layer->flags, M3TextureLayerFlag::Color)) {
        share = AlphaScaleOf(*layer);
        if (layer->colorType != nat::M3ColorChannelSelect::RGB) {
            share *= sc2layer::Colour(*layer)[3];
        }
        if (IsClamped(*layer)) {
            share = std::min(share, 1.0f);
        }
    }
    if (layer->fresnelMode == nat::M3FresnelMode::None ||
        std::find(viewLayers_.begin(), viewLayers_.end(), layer) != viewLayers_.end()) {
        return share;
    }
    if (layer == rim_) {
        const f32 facing = std::clamp(layer->fresnelMin, 0.0f, 1.0f);
        return share * (weighed ? facing * facing : facing);
    }
    const std::vector<const M3TextureLayer*> ramps(weighed ? 2 : 1, layer);
    const ViewFade fade = FitViewFade(ramps);
    // The mean of `(1 - |N.V|)^2` over a round surface's picture is a sixth.
    return share * std::min(fade.facing + fade.rim / 6.0f, 1.0f);
}

/// `hdrEmissiveMultiplier`, which scales what the Add family of ops gathers.
f32 MaterialBake::HdrEmissive() const {
    return standard_.hdrEmissiveMultiplier;
}

/// Emissive @p slot's map as the light it is, in units of the emissive gain:
/// one laid over the surface is not under the HDR multiplier the gain holds.
tx::pbr::ColorInput MaterialBake::GlowInput(std::size_t slot) {
    const M3TextureLayer& layer = **emissiveLayers_[slot];
    tx::pbr::ColorInput input = ColorInputOf(layer, GlowMap(slot));
    input.alpha = tx::pbr::ColorInput::LayerAlpha{
        .whole = layer.colorType == nat::M3ColorChannelSelect::RGB, .scale = AlphaScaleOf(layer)};
    input.gain = GlowShare(slot);
    if (emissiveOps_[slot] == M3LayerBlendOp::Lerp && HdrEmissive() > 0.0f) {
        input.gain /= HdrEmissive();
    }
    return input;
}

bool MaterialBake::HasOrmSource() const {
    // The envio decision is repeated here without decoding: the reflectance
    // stage runs after this gate.
    const bool anyEnvio = LayerOf(standard_.environmentLayer) != nullptr &&
                          (standard_.layerBlendMode == M3LayerBlendOp::Add ||
                           standard_.layerBlendMode == M3LayerBlendOp::Lerp ||
                           standard_.layerBlendMode == M3LayerBlendOp::Mod);
    return sources_.specular != nullptr || sources_.occlusion != nullptr || anyTeam_ || anyEnvio;
}

bool MaterialBake::HasAnythingToBake() const {
    // A glow-only material (two additive emissives and nothing else) has no ORM
    // to bake and no coverage — but its summed emissive and its rim fresnel
    // still need the stages below.
    const auto glowing = [&](std::size_t slot) {
        return LayerOf(*emissiveLayers_[slot]) != nullptr && Glows(emissiveOps_[slot]);
    };
    const bool emissivePair = glowing(0) && glowing(1);
    const auto recoloured = [&](std::size_t slot) {
        const M3TextureLayer* layer = ActiveLayerOf(*emissiveLayers_[slot]);
        return layer != nullptr && !IsTeamOp(emissiveOps_[slot]) &&
               (!IsAdditiveOp(emissiveOps_[slot]) ||
                hasFlag(layer->flags, M3TextureLayerFlag::Color) || Recolours(*layer) ||
                layer->fresnelMode != nat::M3FresnelMode::None || AlphaMatters(slot) ||
                LiesApart(slot) || GlowShare(slot) != 1.0f);
    };
    // Reforged's additive blend scales by the written alpha and StarCraft II's
    // plain one does not.
    const bool strayAlpha =
        standard_.blendMode == nat::M3BlendMode::Add && diffuse_ != nullptr && HasAlpha(*diffuse_);
    // The diffuse by its own alpha (@ref DiffuseAlphaOf).
    const auto weighedDiffuse = [&] {
        const tx::pbr::ColorInput::LayerAlpha alpha = DiffuseAlphaOf(*diffuseLayer_, diffuseIsTeamMasked_);
        return alpha.scale != 1.0f || (!alpha.whole && diffuse_ != nullptr && HasAlpha(*diffuse_));
    };
    // No diffuse map: the base colour has to be made, or it is Reforged's white.
    return HasOrmSource() || hasCoverage_ || emissivePair || strayAlpha || viewFade_.has_value() ||
           recoloured(0) || recoloured(1) || diffuseLayer_ == nullptr || Recolours(*diffuseLayer_) ||
           weighedDiffuse();
}

// --- what the surface reflects, as StarCraft II states it ----------------
//
// The material's exponent, its HDR multiplier and the specular layer's own tint
// are all part of the reflectance the shader reaches for, and none of them were
// being read: the bake inferred a roughness from how bright the map was, which
// pinned every StarCraft II surface near 0.88 and left it with no highlight to
// convert. `pbr_bake.h` carries the algebra.
tx::pbr::SpecularReflectance MaterialBake::Reflectance() {
    tx::pbr::SpecularReflectance reflectance;
    reflectance.exponent = standard_.specularExponent;
    reflectance.factor = standard_.hdrSpecularMultiplier;
    const bool simulateRoughness = (static_cast<u32>(standard_.flags) & kSimulateRoughness) != 0;
    reflectance.energyConserving = simulateRoughness;
    // Under the flag the gloss layer below is `1 - roughness` — the engine
    // blurs the reflection by it — not an exponent scale.
    reflectance.simulateRoughness = simulateRoughness;
    reflectance.exponentScale.texture = sources_.gloss;
    reflectance.exponentScale.channel = sources_.glossChannel;
    reflectance.exponentScale.constant = 1.0f;
    // The engine squares the LAYER COLOUR's alpha — after the channel select,
    // the invert flag and the multiply-add — not the raw texel
    // (`MaterialSpecularity`, and `M3LayerValue` in our own renderer).
    if (const M3TextureLayer* layer = LayerOf(standard_.glossLayer)) {
        reflectance.exponentScale.invert = hasFlag(layer->flags, M3TextureLayerFlag::ColorInvert);
        reflectance.exponentScale.postScale = sc2layer::Multiply(*layer);
        reflectance.exponentScale.bias = sc2layer::Add(*layer);
    }
    if (const M3TextureLayer* layer = LayerOf(standard_.specularLayer)) {
        reflectance.specular.texture = sources_.specular;
        reflectance.specular.srgb = kSpecularIsDisplayReferred;
        // `SpecularMode::AlphaOnly` splats the layer's alpha; otherwise the
        // layer's own channel select decides, and RGB — the common case — reads
        // the texture's three channels as they are.
        if (standard_.specularMode == nat::M3SpecularMode::AlphaOnly) {
            reflectance.specular.splat = tx::Channel::A;
        } else if (layer->colorType != nat::M3ColorChannelSelect::RGB &&
                   layer->colorType != nat::M3ColorChannelSelect::RGBA) {
            reflectance.specular.splat = AlphaChannelFor(layer->colorType);
        }
        LayerTintInto(*layer, 1.0f, reflectance.specular.scale);
        reflectance.specular.bias = sc2layer::Add(*layer);
    }
    AddEnvioReflectance(reflectance);
    return reflectance;
}

// --- the envio layer, as reflectance -------------------------------------
//
// `ApplyEnv` adds (or lerps) `cube * tint * mask` into the lit colour;
// Reforged's probe reflection is `F0*lut.x + lut.y` — so a real reflection
// crosses as an F0 bump, per texel through the EnvioMask, in the ratio of the
// two environments' brightness. The op is the material's layerBlendMode (the
// decal's field, psmaterial.fx:332): Add and Lerp cross as that bump, Mod — the
// league skins' `lit * cube * mask` — as a reflection in the albedo's colour
// (`pbr_bake.h`), and every other op draws nothing in the game either. 26,894
// shipped materials carry the layer, 24,491 with a mask.
void MaterialBake::AddEnvioReflectance(tx::pbr::SpecularReflectance& reflectance) {
    const M3TextureLayer* envLayer = LayerOf(standard_.environmentLayer);
    if (envLayer == nullptr) {
        return;
    }
    const M3LayerBlendOp envOp = standard_.layerBlendMode;
    const bool modulated = envOp == M3LayerBlendOp::Mod;
    const bool live = modulated || envOp == M3LayerBlendOp::Add || envOp == M3LayerBlendOp::Lerp;
    const tx::Texture* envTexture = live ? cache_.Decode(envLayer->texturePath) : nullptr;
    if (envTexture == nullptr) {
        return;
    }
    f32 tint[3];
    LayerTintInto(*envLayer, sc2layer::EnvironmentScale(standard_), tint);
    const f32 tintLum = color::Rec709Luminance(tint[0], tint[1], tint[2]);
    reflectance.envReflectance = MeanLinearLuminance(*envTexture) * tintLum /
                                 (modulated ? kModulatedProbeLuminance : kReforgedProbeLuminance);
    f32 hue[3];
    MeanLinearRgb(*envTexture, hue);
    for (int c = 0; c < 3; ++c) {
        hue[c] *= tint[c];
    }
    if (const f32 level = color::Rec709Luminance(hue[0], hue[1], hue[2]); level > 0.0f) {
        for (int c = 0; c < 3; ++c) {
            reflectance.envHue[c] = hue[c] / level;
        }
    }
    // The mask starts as the layer's own alpha (psmaterial.fx:320), so the
    // alpha factor, the multiply and the fresnel each weigh it once more.
    reflectance.envReflectance *= AlphaWeightOf(*envLayer);
    if (envLayer->fresnelMode != nat::M3FresnelMode::None) {
        const ViewFade shown = FitViewFade({envLayer, envLayer});
        reflectance.envReflectance *= std::min(shown.facing + shown.rim / 6.0f, 1.0f);
    }
    reflectance.envRoughnessCap = kEnvRoughnessCap;
    reflectance.envModulates = modulated;
    const std::optional<M3TextureLayer>& maskSlot = standard_.environmentMaskLayer;
    if (maskSlot.has_value() &&
        (LayerOf(maskSlot) != nullptr || hasFlag(maskSlot->flags, M3TextureLayerFlag::Color))) {
        reflectance.envMask = EnvMaskOf(*maskSlot, envOp, cache_, where_, out_);
        // Where it lies on the surface is the mesh's to say.
        if (reflectance.envMask.texture != nullptr && diffuseLayer_ != nullptr &&
            maskSlot->uvMapping != diffuseLayer_->uvMapping) {
            reflectance.envMask = {nullptr, tx::Channel::A, false, MeanOf(reflectance.envMask)};
        }
    }
    if (modulated) {
        out_.info(wem::DiagCode::LossyKindConversion,
                  "a Mod-op envio layer modulates the lit colour by its "
                  "reflection; it crosses as a metal in the albedo's colour",
                  where_, wem::ProfileId::Wc3Reforged);
    }
}

// --- the decal, composited -----------------------------------------------
//
// The slot map holds ONE base colour and `exportPbr` has one slot, so a decal
// crosses as pixels or not at all — the Marine's chest insignia was the
// standing casualty. Folded into the albedo where `CombineLayerColor` folds it:
// before the team lerp and the metal gain, in both bakes, so they split the
// same albedo.
void MaterialBake::ResolveDecal() {
    decalLayer_ = LayerOf(standard_.decalLayer);
    if (decalLayer_ == nullptr || diffuse_ == nullptr) {
        return;
    }
    const std::optional<tx::pbr::DecalOp> op = DecalOpFor(standard_.layerBlendMode);
    const tx::Texture* decalTexture = cache_.Decode(decalLayer_->texturePath);
    if (!op.has_value()) {
        // A TeamColor op on the decal never ships (0 of 176,955).
    } else if (decalTexture == nullptr) {
        out_.warn(wem::DiagCode::TextureUnresolved,
                  "the decal '" + export_text::TrimFixedWidth(decalLayer_->texturePath) +
                      "' could not be decoded; it is not composited",
                  where_, wem::ProfileId::Wc3Reforged);
    } else if (decalLayer_->uvMapping != diffuseLayer_->uvMapping) {
        out_.warn(wem::DiagCode::LossyKindConversion,
                  "the decal samples a different UV set than the diffuse; it "
                  "cannot be composited from pixels alone",
                  where_, wem::ProfileId::Wc3Reforged);
    } else {
        decal_ = ColorInputOf(*decalLayer_, decalTexture);
        decalOp_ = *op;
    }
}

// --- an emissive that acts on the lit surface -----------------------------
//
// `Mod` and `Mod2x` multiply it, and `Lerp` covers it by the layer's alpha
// before its own light is laid on. The slot map has one decal's worth of folds
// into the base colour, so this takes it where no decal does; off the paint's
// own coordinates what a multiply leaves on average stands in for it.
void MaterialBake::FoldEmissiveOp() {
    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        const M3TextureLayer* layer = ActiveLayerOf(*emissiveLayers_[slot]);
        if (layer == nullptr) {
            continue;
        }
        const M3LayerBlendOp op = emissiveOps_[slot];
        const bool covers = op == M3LayerBlendOp::Lerp;
        if (!covers && op != M3LayerBlendOp::Mod && op != M3LayerBlendOp::Mod2x) {
            return; // past one that adds, the next acts on the light added
        }
        const bool solid = hasFlag(layer->flags, M3TextureLayerFlag::Color);
        const tx::Texture* map = solid ? nullptr : GlowMap(slot);
        if (map == nullptr && !solid) {
            continue;
        }
        if (map != nullptr && diffuse_ != nullptr && !decal_.present() &&
            layer->uvMapping == diffuseLayer_->uvMapping &&
            (!LiesApart(slot) || laidGlows_[slot])) {
            decal_ = GlowInput(slot);
            foldedSlot_ = slot;
            decal_.gain = covers ? 0.0f : 1.0f;
            decalOp_ = covers ? tx::pbr::DecalOp::Lerp : *DecalOpFor(op);
            continue;
        }
        if (covers) {
            continue;
        }
        f32 mean[3] = {1.0f, 1.0f, 1.0f};
        if (map != nullptr) {
            MeanLinearRgb(*map, mean);
        }
        f32 tint[3];
        LayerTintInto(*layer, 1.0f, tint);
        for (int c = 0; c < 3; ++c) {
            mean[c] = std::max(mean[c] * tint[c] + sc2layer::Add(*layer), 0.0f);
        }
        litShare_ *= color::Rec709Luminance(mean[0], mean[1], mean[2]) *
                     (op == M3LayerBlendOp::Mod2x ? 2.0f : 1.0f);
        out_.info(wem::DiagCode::LossyKindConversion,
                  "an emissive layer that multiplies the surface off its coordinates; its mean "
                  "stands in for it",
                  where_, wem::ProfileId::Wc3Reforged);
    }
}

tx::pbr::OrmRecipe MaterialBake::OrmRecipeFrom(const tx::pbr::SpecularReflectance& reflectance) const {
    tx::pbr::OrmRecipe recipe;
    recipe.reflectance = reflectance;
    recipe.decal = decal_;
    recipe.decalOp = decalOp_;
    recipe.occlusion.texture = sources_.occlusion;
    recipe.occlusion.channel = sources_.occlusionChannel;
    recipe.occlusion.constant = 1.0f;
    recipe.teamColor[0] = options_.teamColor.x;
    recipe.teamColor[1] = options_.teamColor.y;
    recipe.teamColor[2] = options_.teamColor.z;
    if (diffuseIsTeamMasked_) {
        recipe.teamMask.texture = diffuse_;
        recipe.teamMask.channel = tx::Channel::A;
        recipe.teamMask.invert = true; // team where the albedo is NOT
    }
    // A team layer whose channel select is RGB has its alpha forced to 1 by
    // `SelectChannels`, so the team colour lands on the whole surface. That is
    // a constant, not a map.
    recipe.teamMaskAlt.texture = sources_.teamWholeSurface ? nullptr : sources_.team;
    recipe.teamMaskAlt.channel = sources_.teamChannel.value_or(tx::Channel::A);
    recipe.teamMaskAlt.constant = sources_.teamWholeSurface ? 1.0f : 0.0f;
    // Not a source of the map, and not optional either: the albedo is what the
    // metalness splits (`m = F0 / (F0 + albedo)`) and what sharpens the team
    // mask from the team's share of the *result* into its share of the
    // *modulation*. `pbr_bake.h` carries both derivations.
    if (diffuseLayer_ != nullptr) {
        recipe.baseColor = ColorInputOf(*diffuseLayer_, diffuse_);
        recipe.baseColor.alpha = DiffuseAlphaOf(*diffuseLayer_, diffuseIsTeamMasked_);
        recipe.baseColor.gain = litShare_;
    }
    return recipe;
}

// --- the same surface, solved for the picture ----------------------------
//
// Only what covers what is behind it: a surface that blends mixes in the frame
// buffer, whose light the solver does not see. And only a reflection StarCraft
// II adds: one it multiplies by or lerps to is no light of the surface's own.
bool MaterialBake::CanMatchLook() const {
#if WDX_ENABLE_M3
    const M3LayerBlendOp op = standard_.layerBlendMode;
    const bool replaced = LayerOf(standard_.environmentLayer) != nullptr &&
                          (op == M3LayerBlendOp::Mod || op == M3LayerBlendOp::Lerp);
    return options_.matchLook && standard_.blendMode == nat::M3BlendMode::Opaque &&
           !hasFlag(standard_.flags, nat::M3MaterialFlag::Unshaded) && diffuse_ != nullptr &&
           !hasFlag(diffuseLayer_->flags, M3TextureLayerFlag::Color) && !replaced;
#else
    return false; // StarCraft II's light ships with the `.m3` renderer.
#endif
}

void MaterialBake::MatchLook(const tx::pbr::OrmRecipe& recipe) {
#if WDX_ENABLE_M3
    Sc2LookSource source;
    source.heroes = heroes_;
    source.doubleLambert = hasFlag(standard_.flags, nat::M3MaterialFlag::DoubleLambert);
    source.diffuse = AsShaded(recipe.baseColor, *diffuseLayer_);
    source.teamMasked = diffuseIsTeamMasked_;
    if (decal_.present()) {
        // An emissive folded into its place brings its own reading of it.
        const M3TextureLayer& layer = foldedSlot_ ? **emissiveLayers_[*foldedSlot_] : *decalLayer_;
        source.decal = decal_;
        if (!source.decal.alpha) {
            source.decal.alpha = {.whole = layer.colorType == nat::M3ColorChannelSelect::RGB,
                                  .scale = AlphaScaleOf(layer)};
        }
        source.decal = AsShaded(source.decal, layer);
        source.decalOp = decalOp_;
    }
    if (const M3TextureLayer* layer = ActiveLayerOf(standard_.specularLayer)) {
        source.specular = ColorInputOf(*layer, sources_.specular);
        if (standard_.specularMode == nat::M3SpecularMode::AlphaOnly) {
            source.specular.splat = tx::Channel::A;
        }
        source.specular = AsShaded(source.specular, *layer);
        source.specular.gain = standard_.hdrSpecularMultiplier;
    }
    source.exponent = recipe.reflectance.exponent;
    source.gloss = recipe.reflectance.exponentScale;
    if (const M3TextureLayer* layer = LayerOf(standard_.glossLayer)) {
        source.gloss.scale = sc2layer::MapAlpha(*layer);
    }
    source.simulateRoughness = recipe.reflectance.simulateRoughness;
    AddReflection(source);
    AddTeamGlow(source);
    source.rim = kDarkRim;
    look_.emplace(source);
#else
    (void)recipe;
#endif
}

/// What the environment layer adds under `Add`, the one op that is light.
void MaterialBake::AddReflection(Sc2LookSource& source) const {
    const M3TextureLayer* layer = LayerOf(standard_.environmentLayer);
    if (layer == nullptr || standard_.layerBlendMode != M3LayerBlendOp::Add) {
        return;
    }
    source.reflection = cache_.Decode(layer->texturePath);
    LayerTintInto(*layer, sc2layer::EnvironmentScale(standard_), source.reflectionTint);
    source.reflectionBias = sc2layer::Add(*layer);
    // The mask starts as the layer's own alpha, see AddEnvioReflectance.
    f32 weight = AlphaWeightOf(*layer);
    if (layer->fresnelMode != nat::M3FresnelMode::None) {
        const ViewFade shown = FitViewFade({layer, layer});
        weight *= std::min(shown.facing + shown.rim / 6.0f, 1.0f);
    }
    tx::pbr::ColorInput& mask = source.reflectionMask;
    std::fill(std::begin(mask.constant), std::end(mask.constant), 1.0f);
    if (const M3TextureLayer* by = ActiveLayerOf(standard_.environmentMaskLayer)) {
        const bool solid = hasFlag(by->flags, M3TextureLayerFlag::Color);
        const tx::Texture* map = solid ? nullptr : cache_.Decode(by->texturePath);
        if (solid || map != nullptr) {
            mask = ColorInputOf(*by, map);
            if (by->colorType == nat::M3ColorChannelSelect::RGBA && !solid) {
                mask.alpha = {.whole = false, .scale = AlphaScaleOf(*by)};
            }
            mask = AsShaded(mask, *by);
        }
        if (map != nullptr && by->uvMapping != diffuseLayer_->uvMapping) {
            // Where it lies on the surface is the mesh's to say.
            tx::pbr::ScalarInput mean{map, ScalarChannelFor(by->colorType)};
            ApplyMaskTail(*by, mean);
            mask = {};
            std::fill(std::begin(mask.constant), std::end(mask.constant), MeanOf(mean));
        }
    }
    mask.gain = weight;
}

/// The team colour an emissive adds, and the light of the emissive beside it:
/// Reforged has one emissive map, and the team mask tints it.
void MaterialBake::AddTeamGlow(Sc2LookSource& source) {
    if (teamLayer_ == nullptr) {
        return;
    }
    const auto liesOnPaint = [&](std::size_t slot) {
        return (*emissiveLayers_[slot])->uvMapping == diffuseLayer_->uvMapping &&
               (!LiesApart(slot) || laidGlows_[slot]);
    };
    const f32 strength = HdrEmissive() * GlowShare(teamSlot_) * heldGlows_[teamSlot_];
    tx::pbr::ScalarInput& glow = source.teamGlow;
    ApplyMaskTail(*teamLayer_, glow);
    glow.constant = 1.0f;
    if (!sources_.teamWholeSurface) {
        glow.texture = GlowMap(teamSlot_);
        glow.channel = *sources_.teamChannel;
        if (glow.texture == nullptr || !liesOnPaint(teamSlot_)) {
            glow = {};
            out_.warn(wem::DiagCode::LossyKindConversion,
                      "the team-coloured glow does not lie as the diffuse does; it is left out",
                      where_, wem::ProfileId::Wc3Reforged);
            return;
        }
    }
    glow.postScale *= strength;
    glow.bias *= strength;

    const std::size_t beside = 1 - teamSlot_;
    const M3TextureLayer* other = ActiveLayerOf(*emissiveLayers_[beside]);
    if (other == nullptr || !Glows(emissiveOps_[beside])) {
        return;
    }
    const bool solid = hasFlag(other->flags, M3TextureLayerFlag::Color);
    tx::pbr::ColorInput light = GlowInput(beside);
    if (!solid && (!light.present() || !liesOnPaint(beside))) {
        return;
    }
    if (solid || !WeighsColour(emissiveOps_[beside])) {
        light.alpha.reset(); // a solid colour's is in its share
    }
    source.glow = AsShaded(light, *other);
    source.glow.gain *= HdrEmissive() * heldGlows_[beside];
}

/// The solved glow in the emissive slot, over the paint's own coordinates.
void MaterialBake::PlaceTeamGlow(Sc2LookGlow glow) {
    wem::TextureInput input;
    if (const wem::TextureInput* base = body_->find(wem::PbrSlot::BaseColor)) {
        input = *base;
    }
    input.weight = 1.0f;
    input.colorSpace = wem::ColorSpace::Srgb;
    input.texture =
        Keep(ComposedNameFor(teamLayer_->texturePath, index_, "_glow"),
             BakedTexture(std::move(glow.map), tx::PixelFormat::BC1,
                          {tx::TextureKind::Emissive, tx::TextureKind::TransparencyMask, true}));
    body_->set(wem::PbrSlot::Emissive, input);
    // The map holds each at its usual strength; the fades count from the full.
    std::array<f32, 2>& shares = result_.glows[{model_, index_}];
    shares[teamSlot_] = glow.teamShare / heldGlows_[teamSlot_];
    shares[1 - teamSlot_] = (1.0f - glow.teamShare) / heldGlows_[1 - teamSlot_];
    const f32 full = glow.gain * (shares[0] + shares[1]);
    body_->emissiveFactor = {full, full, full};
    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        if (ActiveLayerOf(*emissiveLayers_[slot]) != nullptr) {
            HoldStill(wem::SurfaceChannel::Emissive, EmissiveOrdinal(slot));
        }
    }
}

void MaterialBake::SetSlotTexture(wem::PbrSlot slot, u32 texture) {
    wem::TextureInput input;
    if (const wem::TextureInput* existing = body_->find(slot)) {
        input = *existing;
    }
    input.texture = texture;
    body_->set(slot, input);
}

u32 MaterialBake::Keep(std::string name, BakedTexture made) {
    u32 index = cache_.Intern(name);
    // Two materials may wear one map with settings of their own.
    if (const auto held = result_.baked.find(index); held != result_.baked.end()) {
        if (SamePixels(held->second.texture, made.texture)) {
            return index;
        }
        name.insert(name.size() - kDdsExtension.size(), "_" + std::to_string(index_));
        index = cache_.Intern(name);
    }
    result_.baked.insert_or_assign(index, std::move(made));
    return index;
}

bool MaterialBake::BakeOrmMap(tx::pbr::OrmRecipe recipe) {
    if (look_) {
        // A solved map follows the paint as much as the gloss.
        for (const tx::Texture* map :
             {diffuse_, sources_.specular, sources_.gloss, sources_.occlusion}) {
            if (map != nullptr) {
                recipe.width = std::max(recipe.width, map->width());
                recipe.height = std::max(recipe.height, map->height());
            }
        }
    }
    std::optional<tx::Texture> orm = tx::pbr::BakeOrm(recipe);
    if (!orm) {
        // The ORM failed; the coverage below may still land, so this is a
        // report, not a stop.
        out_.warn(wem::DiagCode::TextureUnresolved,
                  "no source of the occlusion/roughness/metalness map could be decoded", where_,
                  wem::ProfileId::Wc3Reforged);
        return false;
    }
    if (look_) {
        if (std::optional<Sc2LookGlow> glow = look_->PaintOrm(*orm)) {
            PlaceTeamGlow(std::move(*glow));
        }
    }
    const u32 index = Keep(OrmNameFor(sources_.ormNameSource, sc2Material_.name, index_),
                           BakedTexture::Declared(std::move(*orm), tx::PixelFormat::BC3));
    wem::TextureInput input;
    input.texture = index;
    input.colorSpace = wem::ColorSpace::Linear;
    body_->set(wem::PbrSlot::Orm, input);
    // The map is the whole answer; the derive's constant factors would scale it.
    body_->metallicFactor = 1.0f;
    body_->roughnessFactor = 1.0f;
    return true;
}

// --- and the base colour pays for both of them ---------------------------
//
// Two rewrites in one pass, and neither is optional. The metalness above took
// `F0` out of the diffuse lobe, so the albedo has to go up by exactly that much
// or the model comes back darker than it went in — which is what "we added
// metalness and it got worse" looks like. And the team tint is lightened under
// the *combined* mask, not under the diffuse's own alpha: a material whose team
// colour arrives through the `TeamColor*Add` op has its mask in a different
// texture entirely, and leaving its albedo as StarCraft II authored it — art
// that averages 26/255, because the engine was going to replace it — is what
// makes Warcraft III's modulated tint come out near-black.
void MaterialBake::RewriteBaseColor(const tx::pbr::OrmRecipe& recipe) {
    tx::pbr::BaseColorRecipe base;
    base.baseColor = recipe.baseColor;
    base.teamMask = recipe.teamMask;
    base.teamMaskAlt = recipe.teamMaskAlt;
    std::copy_n(recipe.teamColor, 3, base.teamColor);
    base.reflectance = recipe.reflectance;
    SpendViewFade(base.baseColor);
    if (diffuseLayer_ == nullptr) {
        BakeConstantBase(std::move(base));
        return;
    }
    if (diffuse_ == nullptr && hasCoverage_) {
        out_.warn(wem::DiagCode::TextureUnresolved,
                  "an alpha-reading material's diffuse could not be decoded; its "
                  "coverage cannot be baked",
                  where_, wem::ProfileId::Wc3Reforged);
    }
    if (diffuse_ == nullptr) {
        return;
    }

    const u32 diffuseIndex = cache_.IndexOf(diffuseLayer_->texturePath);
    // A composited decal moves the bake to a per-material texture for the same
    // reason coverage does: the diffuse is shared, and only THIS material wears
    // the insignia.
    if ((hasCoverage_ || recipe.decal.present()) && diffuseIndex != wem::kInvalidIndex) {
        // The composed cutout is this MATERIAL's, not the texture's: an
        // Overlord's opaque Body and blended Sacs share one diffuse, so writing
        // coverage into the shared file would either race the opaque bake
        // (first writer wins) or hand the Body the Sacs' holes. A new texture,
        // and only this material's slot moves.
        base.decal = recipe.decal;
        base.decalOp = recipe.decalOp;
        base.coverage1 = coverage_[0];
        base.coverage2 = coverage_[1];
        if (alphaKeyed_) {
            base.coverageCutoff = static_cast<f32>(standard_.alphaTestThreshold) / 255.0f;
        }
        std::optional<tx::Texture> rewritten = tx::pbr::BakeBaseColor(base);
        if (!rewritten) {
            return;
        }
        if (look_) {
            look_->PaintBase(*rewritten);
        }
        // BC1's alpha is one bit; the composed cutout needs BC3.
        SetSlotTexture(wem::PbrSlot::BaseColor,
                       Keep(ComposedNameFor(diffuseLayer_->texturePath, index_, "_cut"),
                            BakedTexture::Declared(std::move(*rewritten), tx::PixelFormat::BC3)));
    } else if (hasCoverage_) {
        out_.warn(wem::DiagCode::TextureUnresolved,
                  "an alpha-reading material's diffuse has no document entry; "
                  "its coverage cannot be baked",
                  where_, wem::ProfileId::Wc3Reforged);
    } else if (diffuseIndex != wem::kInvalidIndex) {
        if (std::optional<tx::Texture> rewritten = tx::pbr::BakeBaseColor(base)) {
            if (look_) {
                look_->PaintBase(*rewritten);
            }
            const auto held = result_.baked.find(diffuseIndex);
            if (held == result_.baked.end()) {
                result_.baked.emplace(diffuseIndex, BakedTexture::Declared(std::move(*rewritten),
                                                                           tx::PixelFormat::BC1));
            } else if (!SamePixels(held->second.texture, *rewritten)) {
                SetSlotTexture(
                    wem::PbrSlot::BaseColor,
                    Keep(ComposedNameFor(diffuseLayer_->texturePath, index_, "_base"),
                         BakedTexture::Declared(std::move(*rewritten), tx::PixelFormat::BC1)));
            }
        }
    }
}

/// The source's input of the first mask the coverage still reads texels of.
const wem::TextureInput* MaterialBake::MaskInput() const {
    const wem::CompositeBody* stack = sc2Material_.Common().composite();
    if (stack == nullptr) {
        return nullptr;
    }
    const bool second = coverage_[0].texture == nullptr;
    u32 before = second && ActiveLayerOf(standard_.alphaLayer1) != nullptr ? 1 : 0;
    for (const wem::CompositeLayer& layer : stack->layers) {
        if (layer.target == wem::SurfaceChannel::Coverage && before-- == 0) {
            return &layer.input;
        }
    }
    return nullptr;
}

/// Holds back the solid colour @p base has under a glow, where the masks leave
/// little of both. StarCraft II adds that little to the picture as it is shown;
/// in linear light the same share of a full colour is far more of it, and drew
/// the purple under Amon's red specks and not the red.
void MaterialBake::ThinPaint(tx::Texture& base) const {
    constexpr u8 kThin = 128;
    const auto outshines = [&](std::size_t slot) {
        return ActiveLayerOf(*emissiveLayers_[slot]) != nullptr &&
               IsAdditiveOp(emissiveOps_[slot]) && HdrEmissive() > 1.0f;
    };
    if (standard_.blendMode != nat::M3BlendMode::AlphaBlend ||
        !hasFlag(standard_.flags, nat::M3MaterialFlag::Unshaded) ||
        (!outshines(0) && !outshines(1))) {
        return;
    }
    const std::span<u8> px = base.mipData(0);
    u8 most = 0;
    for (std::size_t i = 3; i < px.size(); i += 4) {
        most = std::max(most, px[i]);
    }
    if (most == 0 || most >= kThin) {
        return;
    }
    const f32 covers = static_cast<f32>(most) / 255.0f;
    const f32 share = color::SrgbToLinear(covers) / covers;
    for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
        for (std::size_t c = 0; c < 3; ++c) {
            px[i + c] = color::UnitToByte(
                color::LinearToSrgb(color::SrgbToLinear(px[i + c] / 255.0f) * share));
        }
    }
}

// --- no diffuse map: the base colour StarCraft II starts from ------------
//
// Its albedo is black unless the diffuse layer is a solid colour
// (`m3_standard.slang`), and Reforged's unlit path ADDS the emissive to the
// albedo. Left empty, the slot is Reforged's white, which drew every glow as a
// white sheet; and with no diffuse there was nowhere to put the cutout either.
void MaterialBake::BakeConstantBase(tx::pbr::BaseColorRecipe base) {
    base.baseColor = {};
    if (plainBase_) {
        base.baseColor.constant[0] = plainBase_->x;
        base.baseColor.constant[1] = plainBase_->y;
        base.baseColor.constant[2] = plainBase_->z;
    } else if (standard_.diffuseLayer.has_value() &&
               hasFlag(standard_.diffuseLayer->flags, M3TextureLayerFlag::Color)) {
        const M3TextureLayer& solid = *standard_.diffuseLayer;
        const bool teamMasked = solid.colorType == nat::M3ColorChannelSelect::RGBA &&
                                standard_.materialClass != nat::M3MaterialClass::Doodad;
        const tx::pbr::ColorInput::LayerAlpha alpha = DiffuseAlphaOf(solid, teamMasked);
        f32 weight = (alpha.whole ? 1.0f : sc2layer::Colour(solid)[3]) * alpha.scale + sc2layer::Add(solid);
        if (IsClamped(solid)) {
            weight = std::clamp(weight, 0.0f, 1.0f);
        }
        LayerTintInto(solid, std::max(weight, 0.0f), base.baseColor.constant);
    }
    for (f32& channel : base.baseColor.constant) {
        channel *= litShare_;
    }
    base.coverage1 = coverage_[0];
    base.coverage2 = coverage_[1];
    if (alphaKeyed_) {
        base.coverageCutoff = static_cast<f32>(standard_.alphaTestThreshold) / 255.0f;
    }
    const auto pathOf = [](const std::optional<M3TextureLayer>& layer) {
        return layer ? export_text::TrimFixedWidth(layer->texturePath) : std::string();
    };
    const bool masked = coverage_[0].texture != nullptr || coverage_[1].texture != nullptr;
    // Without a mask there is no grid: the constant goes on a small one.
    tx::Texture grid;
    if (!masked) {
        grid = tx::Texture::create2D(tx::PixelFormat::RGBA8, 4, 4, 1);
        const std::span<u8> pixels = grid.mipData(0);
        for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
            for (std::size_t c = 0; c < 3; ++c)
                pixels[i + c] = static_cast<u8>(std::lround(std::clamp(base.baseColor.constant[c], 0.0f, 1.0f) * 255.0f));
            pixels[i + 3] = 255;
        }
        base.baseColor.texture = &grid;
    }
    std::optional<tx::Texture> made = tx::pbr::BakeBaseColor(base);
    if (!made) {
        return;
    }
    if (masked) {
        ThinPaint(*made);
    }
    // Named after what the surface shows, the cutout or the glow.
    const std::string named = masked ? (coverage_[0].texture != nullptr ? pathOf(standard_.alphaLayer1)
                                                                       : pathOf(standard_.alphaLayer2))
                                     : !pathOf(standard_.emissiveLayer1).empty() ? pathOf(standard_.emissiveLayer1)
                                                                                 : pathOf(standard_.emissiveLayer2);
    const bool opaque = !masked && made->mipData(0)[3] == 255;
    const u32 index = Keep(ComposedNameFor(named, index_, masked ? "_cut" : "_base"),
                           BakedTexture::Declared(std::move(*made), opaque ? tx::PixelFormat::BC1
                                                                           : tx::PixelFormat::BC3));
    // A slot with no map takes the glow's coordinates, which the layer's other
    // maps already follow, or the mask's where the glow is a plain colour.
    const wem::TextureInput* held = body_->find(wem::PbrSlot::BaseColor);
    if (held == nullptr || !held->hasTexture()) {
        const wem::TextureInput* lead = body_->find(wem::PbrSlot::Emissive);
        if (masked && (lead == nullptr || !lead->hasTexture())) {
            if (const wem::TextureInput* mask = MaskInput()) {
                lead = mask;
            }
        }
        if (lead != nullptr) {
            wem::TextureInput placed = held != nullptr ? *held : wem::TextureInput{};
            placed.uvSet = lead->uvSet;
            placed.mapping = lead->mapping;
            placed.wrapU = lead->wrapU;
            placed.wrapV = lead->wrapV;
            placed.uvTransform = lead->uvTransform;
            body_->set(wem::PbrSlot::BaseColor, placed);
        }
    }
    SetSlotTexture(wem::PbrSlot::BaseColor, index);
}

// --- two additive emissives are one map, summed --------------------------
//
// StarCraft II folds both layers into one accumulator before
// `fEmissiveMultiplier`; the slot map holds one, so the second was silently
// gone. A plain (alpha-weighted) add of pixels says it.
void MaterialBake::SumAdditiveEmissives() {
    const M3TextureLayer* emissive1 = LayerOf(*emissiveLayers_[0]);
    const M3TextureLayer* emissive2 = LayerOf(*emissiveLayers_[1]);
    if (emissive1 == nullptr || emissive2 == nullptr || !Glows(emissiveOps_[0]) ||
        !Glows(emissiveOps_[1])) {
        return;
    }
    tx::pbr::ColorInput first = GlowInput(0);
    tx::pbr::ColorInput second = GlowInput(1);
    if (!first.present() || !second.present()) {
        return;
    }
    const std::array<bool, 2> weighed = {WeighsColour(emissiveOps_[0]),
                                         WeighsColour(emissiveOps_[1])};
    const std::array<f32, 2> bounds = {BoundOf(first, weighed[0]), BoundOf(second, weighed[1])};
    const f32 peak = std::max({1.0f, bounds[0], bounds[1]});
    first.gain /= peak;
    second.gain /= peak;
    std::optional<tx::Texture> sum =
        tx::pbr::BakeEmissiveSum(first, weighed[0], second, weighed[1]);
    if (!sum.has_value()) {
        return;
    }
    result_.glows[{model_, index_}] = {bounds[0] * MeanLinearLuminance(*first.texture),
                                       bounds[1] * MeanLinearLuminance(*second.texture)};
    ScaleEmissive(peak);
    SetSlotTexture(wem::PbrSlot::Emissive,
                   Keep(ComposedNameFor(emissive1->texturePath, index_, "_glow"),
                        BakedTexture::Declared(std::move(*sum), tx::PixelFormat::BC1)));
    out_.info(wem::DiagCode::LossyKindConversion, "both emissive layers were summed into one map",
              where_, wem::ProfileId::Wc3Reforged);
}

// One additive emissive alone: Reforged's slot has no channel select, tint or
// solid colour, so each goes into the texels, and what would leave them past 1
// into the gain.
void MaterialBake::BakeLoneEmissive() {
    const M3TextureLayer* lone = nullptr;
    std::size_t loneSlot = 0;
    for (std::size_t slot = 0; slot < emissiveLayers_.size(); ++slot) {
        const M3TextureLayer* layer = ActiveLayerOf(*emissiveLayers_[slot]);
        if (layer == nullptr) {
            continue;
        }
        if (lone != nullptr || !Glows(emissiveOps_[slot])) {
            return;
        }
        lone = layer;
        loneSlot = slot;
    }
    if (lone == nullptr) {
        return;
    }
    const bool covers = emissiveOps_[loneSlot] == M3LayerBlendOp::Lerp;
    if (hasFlag(lone->flags, M3TextureLayerFlag::Color)) {
        // A rim's own colour is the fresnel's to cross.
        if (lone != rim_) {
            BakeFlatEmissive(*lone,
                             sc2layer::Multiply(*lone) * (covers ? 1.0f : HdrEmissive()) * GlowShare(loneSlot));
        }
        return;
    }
    const tx::Texture* map = GlowMap(loneSlot);
    tx::pbr::ColorInput input = GlowInput(loneSlot);
    const bool weighed = AlphaMatters(loneSlot) && map != nullptr &&
                         (input.splat || input.alpha->scale != 1.0f || HasAlpha(*map));
    if (!Recolours(*lone) && !weighed && !laidGlows_[loneSlot] &&
        std::abs(input.gain - 1.0f) <= 1.0f / 255.0f) {
        return;
    }
    const f32 peak = std::max(BoundOf(input, weighed), 1.0f);
    input.gain /= peak;
    std::optional<tx::Texture> made =
        input.present() ? tx::pbr::BakeEmissiveSum(input, weighed, tx::pbr::ColorInput{}, false)
                        : std::nullopt;
    if (!made) {
        return;
    }
    SetSlotTexture(wem::PbrSlot::Emissive,
                   Keep(ComposedNameFor(lone->texturePath, index_, "_glow"),
                        BakedTexture::Declared(std::move(*made), tx::PixelFormat::BC1)));
    ScaleEmissive(peak);
}

void MaterialBake::ScaleEmissive(f32 scale) {
    body_->emissiveFactor = {body_->emissiveFactor.x * scale, body_->emissiveFactor.y * scale,
                             body_->emissiveFactor.z * scale};
}

// --- fresnel: the rim glow crosses, the rest is named --------------------
//
// The MDX layer carries fresnelColor/Opacity/TeamColor and Reforged lerps the
// lit colour toward that flat colour by `opacity * (1-NdotV)^2`. The clean case
// is fresnel on an ADDITIVE emissive — a rim glow (12,226 shipped layers): the
// colour is the map's mean under its tint and gain, the opacity what lays that
// much light on. Inverted mode (centre glow) and fresnel on masks or diffuse
// have no overlay to cross into.
//
// A rim of one colour (a `Color` layer, no map) has no map in the emissive
// slot either, so the glow its ramp keeps facing the camera, `colour * min`,
// goes there as a constant.
//
// The layer keeps the rim of the glow as it mostly is, and `CrossSc2LayerFades`
// keys it where a clip drives it: Amon's is a twentieth of what his birth
// flashes it at.
void MaterialBake::CrossRimFresnel() {
    wem::CommonMaterial& derived = wc3Material_.MutableCommon();
    std::erase_if(derived.features, [](const wem::MaterialFeature& feature) {
        return feature.kind() == wem::FeatureKind::Fresnel;
    });
    const auto wear = [&](const wem::FresnelFeature& fresnel) {
        wem::MaterialFeature feature;
        feature.id = wem::NextFeatureId(derived.features);
        feature.layer = wem::kWholeMaterial;
        feature.payload = fresnel;
        derived.features.push_back(feature);
        return feature.id;
    };
    Sc2RimGlow glow;
    glow.dark = look_ ? kDarkRim : 0.0f;
    const M3TextureLayer* const rim = rim_;
    if (rim != nullptr) {
        glow.emissive = rim == ActiveLayerOf(*emissiveLayers_[0]) ? 0 : 1;
        const f32 rimGain = standard_.hdrEmissiveMultiplier;
        // Of a solid layer the tint is its colour.
        f32 tint[3];
        f32 mean[3] = {1.0f, 1.0f, 1.0f};
        LayerTintInto(*rim, rimGain, tint);
        if (!hasFlag(rim->flags, M3TextureLayerFlag::Color)) {
            if (const tx::Texture* map = cache_.Decode(rim->texturePath)) {
                MeanLinearRgb(*map, mean);
            }
        } else if (rim->fresnelMin > 0.0f) {
            BakeFlatEmissive(*rim, sc2layer::Multiply(*rim) * rimGain * rim->fresnelMin);
        }
        // The term's share at the silhouette once it runs as Reforged's square
        // does: a steep ramp is a thin line, and `Add` weighs the colour by it
        // twice.
        const bool weighed = emissiveOps_[glow.emissive] == M3LayerBlendOp::Add;
        const ViewFade ramp = FitViewFade(std::vector<const M3TextureLayer*>(weighed ? 2 : 1, rim));
        const f32 share = (weighed ? AlphaWeightOf(*rim) : 1.0f) * (ramp.facing + ramp.rim);
        const auto lit = [&](int c) { return color::LinearToSrgb(mean[c]) * tint[c] * share; };
        glow.glow = {lit(0), lit(1), lit(2)};
        if (diffuse_ != nullptr) {
            MeanLinearRgb(*diffuse_, mean);
            LayerTintInto(*diffuseLayer_, 1.0f, tint);
            const auto under = [&](int c) { return color::LinearToSrgb(mean[c]) * tint[c]; };
            glow.paint = {under(0), under(1), under(2)};
        }
    }
    const Sc2RimGlow::Rim usual = glow.at(usualGlows_[glow.emissive]);
    const bool glows = std::max({glow.glow.x, glow.glow.y, glow.glow.z}) > 0.0f;
    if (!glows && glow.dark <= 0.0f) {
        return;
    }
    wem::FresnelFeature fresnel;
    fresnel.color = usual.color;
    fresnel.exponent = 2.0f;
    fresnel.outMin = 0.0f;
    fresnel.outMax = usual.opacity;
    glow.feature = wear(fresnel);
    if (!glows) {
        return;
    }
    result_.rims.insert_or_assign({model_, index_}, glow);
    out_.info(wem::DiagCode::LossyKindConversion,
              "the emissive rim fresnel became the layer's fresnel overlay", where_,
              wem::ProfileId::Wc3Reforged);
}

/// A colour stronger than a texel holds, on a surface the angle thins out: what
/// the fade has room for goes into the fade. A hologram's diffuse is at x10
/// under masks that leave a tenth of it.
void MaterialBake::SpendViewFade(tx::pbr::ColorInput& color) {
    if (!viewFade_) {
        return;
    }
    if (diffuseLayer_ != nullptr) {
        const f32 peak =
            color.clamped ? 1.0f : std::max({color.scale[0], color.scale[1], color.scale[2]});
        const f32 room = 1.0f / std::max(viewFade_->facing + viewFade_->rim, 1.0f / 255.0f);
        fadeGain_ = std::max(std::min(peak, room), 1.0f);
        for (f32& scale : color.scale) {
            scale /= fadeGain_;
        }
        color.bias /= fadeGain_;
    }
    viewFade_->facing *= fadeGain_;
    viewFade_->rim *= fadeGain_;
}

void MaterialBake::CrossViewFade() {
    // Reforged takes a layer of no alpha out before its rim could add any.
    constexpr f32 kLeastAlpha = 0.02f;
    const wem::TextureInput* base = body_->find(wem::PbrSlot::BaseColor);
    if (!viewFade_ || base == nullptr) {
        return;
    }
    ScaleEmissive(1.0f / fadeGain_);
    wem::TextureInput faded = *base;
    faded.weight = std::clamp(viewFade_->facing, kLeastAlpha, 1.0f);
    body_->set(wem::PbrSlot::BaseColor, faded);
    if (viewFade_->rim > 0.0f) {
        // The rim pulls the colour along with the alpha, so its colour is the
        // surface's own.
        const auto meanOf = [&](const wem::TextureInput* input, f32 out[3]) {
            out[0] = out[1] = out[2] = 0.0f;
            if (input == nullptr || !input->hasTexture()) {
                return;
            }
            const auto made = result_.baked.find(input->texture);
            const tx::Texture* map = made != result_.baked.end() ? &made->second.texture
                                                                 : cache_.DecodeAt(input->texture);
            if (map != nullptr) {
                MeanLinearRgb(*map, out);
            }
        };
        f32 paint[3];
        f32 glow[3];
        meanOf(body_->find(wem::PbrSlot::BaseColor), paint);
        meanOf(body_->find(wem::PbrSlot::Emissive), glow);
        const f32 gain[3] = {body_->emissiveFactor.x, body_->emissiveFactor.y,
                             body_->emissiveFactor.z};
        f32 color[3];
        f32 peak = 1.0f;
        for (int c = 0; c < 3; ++c) {
            color[c] = paint[c] + glow[c] * gain[c];
            peak = std::max(peak, color[c]);
        }
        wem::FresnelFeature fresnel;
        fresnel.color = Vector3f{color[0] / peak, color[1] / peak, color[2] / peak};
        fresnel.exponent = 2.0f;
        fresnel.outMin = 0.0f;
        fresnel.outMax = std::min(viewFade_->rim, 1.0f);
        wem::CommonMaterial& derived = wc3Material_.MutableCommon();
        wem::MaterialFeature feature;
        feature.id = wem::NextFeatureId(derived.features);
        feature.layer = wem::kWholeMaterial;
        feature.payload = fresnel;
        derived.features.push_back(feature);
    }
    out_.info(wem::DiagCode::LossyKindConversion,
              "the fresnel on the surface's opacity became the layer's alpha and rim", where_,
              wem::ProfileId::Wc3Reforged);
}

// A one-colour glow, `colour * scale`, as a map: a solid emissive's, or a rim's
// where its ramp bottoms out. StarCraft II adds it in gamma, so the scale goes
// into the texels and only a peak past 1 into the gain: scaled after the decode,
// 0.3 lit the hybrid nemesis's tails four times too bright. A slot holding a map
// keeps it.
void MaterialBake::BakeFlatEmissive(const M3TextureLayer& layer, f32 scale) {
    if (const wem::TextureInput* emissive = body_->find(wem::PbrSlot::Emissive);
        emissive != nullptr && emissive->hasTexture()) {
        return;
    }
    const auto c = layer.color.initValue;
    const f32 glow[3] = {c.r / 255.0f * scale, c.g / 255.0f * scale, c.b / 255.0f * scale};
    const f32 gain = std::max({glow[0], glow[1], glow[2], 1.0f});
    u8 texel[3];
    for (int i = 0; i < 3; ++i) {
        texel[i] = static_cast<u8>(std::lround(std::clamp(glow[i] / gain, 0.0f, 1.0f) * 255.0f));
    }
    tx::Texture grid = tx::Texture::create2D(tx::PixelFormat::RGBA8, 4, 4, 1);
    const std::span<u8> pixels = grid.mipData(0);
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        pixels[i] = texel[0];
        pixels[i + 1] = texel[1];
        pixels[i + 2] = texel[2];
        pixels[i + 3] = 255;
    }
    const std::string source =
        diffuseLayer_ != nullptr ? diffuseLayer_->texturePath : std::string();
    SetSlotTexture(
        wem::PbrSlot::Emissive,
        Keep(ComposedNameFor(source, index_, "_rim"),
             BakedTexture(std::move(grid), tx::PixelFormat::BC1,
                          {tx::TextureKind::Emissive, tx::TextureKind::TransparencyMask, true})));
    body_->emissiveFactor = {gain, gain, gain};
}

// --- the team layer is not an emissive map -------------------------------
//
// It reached the emissive slot because `channelOf` reads the layer it sits in
// and not the op it is combined by, and a mask bound as an emissive map is a
// surface glowing its own coverage. Its content is in the ORM's alpha now.
void MaterialBake::DropTeamEmissive() {
    if (teamLayer_ == nullptr || !ormLanded_) {
        return;
    }
    const u32 teamIndex = cache_.IndexOf(teamLayer_->texturePath);
    const wem::TextureInput* emissive = body_->find(wem::PbrSlot::Emissive);
    if (emissive == nullptr || emissive->texture != teamIndex) {
        return;
    }
    const std::size_t otherSlot = 1 - teamSlot_;
    const M3TextureLayer* other = LayerOf(*emissiveLayers_[otherSlot]);
    const u32 otherIndex = other != nullptr && !IsTeamOp(emissiveOps_[otherSlot])
                               ? cache_.IndexOf(other->texturePath)
                               : wem::kInvalidIndex;
    // Erased, not blanked. A slot holding an input with no texture is not an
    // empty slot to `exportPbr`; it is a slot whose texture index is
    // `kInvalidIndex`, and that maps to 0.
    std::erase_if(body_->slots,
                  [](const auto& entry) { return entry.first == wem::PbrSlot::Emissive; });
    if (otherIndex != wem::kInvalidIndex) {
        wem::TextureInput replacement;
        replacement.texture = otherIndex;
        body_->set(wem::PbrSlot::Emissive, replacement);
    }
    out_.info(wem::DiagCode::LossyKindConversion,
              "the team-colour layer became the ORM's mask, not the emissive map", where_,
              wem::ProfileId::Wc3Reforged);
}

/// Whether @p target is a track a derive copied into the Reforged set that says
/// something else there. StarCraft II states an alpha factor for every layer, a
/// team mask's or an emissive's weight, and Reforged's one layer has one alpha,
/// the surface's: whichever came last faded all of it. What of them fades is
/// `CrossSc2LayerFades`' to carry, and the rest is in the bake. A flipbook's
/// frame is a number of the file's textures there.
bool IsStrayLayerTrack(const wem::TrackTarget& target) {
    return target.kind == wem::TrackTarget::Kind::MaterialLayer &&
           target.sub != wem::kWholeMaterial &&
           target.material.profile == wem::ProfileId::Wc3Reforged &&
           (target.channel == wem::Channel::Alpha || target.channel == wem::Channel::TextureIndex);
}

/// Turns a layer of @p standard StarCraft II adds nothing of black. An inverted
/// RGB select inverts the alpha it forces to 1 as well, and the layer is weighed
/// by it: the void thrasher's ring has clouds for a diffuse nobody sees.
/// @return whether the diffuse is one.
bool BlackenUnseen(nat::M3Standard& standard) {
    const auto blacken = [](std::optional<M3TextureLayer>& layer) {
        if (ActiveLayerOf(layer) == nullptr ||
            !hasFlag(layer->flags, M3TextureLayerFlag::ColorInvert) ||
            layer->colorType != nat::M3ColorChannelSelect::RGB ||
            (1.0f - sc2layer::MapAlpha(*layer)) * sc2layer::Multiply(*layer) +
                    sc2layer::Add(*layer) > 0.0f) {
            return false;
        }
        layer->flags = static_cast<M3TextureLayerFlag>(
            (static_cast<u32>(layer->flags) | static_cast<u32>(M3TextureLayerFlag::Color)) &
            ~static_cast<u32>(M3TextureLayerFlag::ColorInvert));
        layer->color.initValue = {0, 0, 0, 255};
        layer->texturePath.clear();
        return true;
    };
    if (WeighsColour(standard.emissiveBlendMode1)) {
        blacken(standard.emissiveLayer1);
    }
    if (WeighsColour(standard.emissiveBlendMode2)) {
        blacken(standard.emissiveLayer2);
    }
    return blacken(standard.diffuseLayer);
}

/// Gives the tile's texture animation, @p held, its keys in the Reforged material
/// @p material: the StarCraft II map's own. An offset is one of the mesh's
/// coordinates, so it moves the map and the tile it is drawn on alike. A clip
/// that ends on one of the map's repeats inside the tile would jump there, and
/// moves nothing along that axis.
void HoldMotion(wem::Document& document, u32 mi, wem::ProfileId source, u32 material,
                const MaterialBake::HeldMotion& held) {
    constexpr f32 kNear = 0.02f;
    const auto moves = [&](const wem::TrackTarget& target, wem::ProfileId profile) {
        const wem::ProfileMaterialSet& set = *document.models[mi].setFor(profile);
        if (target.kind != wem::TrackTarget::Kind::MaterialFeature ||
            target.material.profile != profile || target.sub != held.feature.id ||
            target.material.slot >= set.slotBindings.size()) {
            return false;
        }
        const std::vector<u32>& byLook = set.slotBindings[target.material.slot].byLook;
        return !byLook.empty() && byLook.front() == material;
    };
    DropSc2Tracks(document, mi, [&](const wem::TrackTarget& target) {
        return moves(target, wem::ProfileId::Wc3Reforged);
    });
    const std::size_t slots = document.models[mi].setFor(source)->slotBindings.size();
    for (u32 slot = 0; slot < slots; ++slot) {
        CloneSlotChannels(document, mi, slot, slot, [&](wem::TrackTarget& target) {
            if (target.channel != wem::Channel::UvTranslate || !moves(target, source)) {
                return false;
            }
            target.material.profile = wem::ProfileId::Wc3Reforged;
            return true;
        });
    }

    std::vector<std::vector<u8>*> keyed;
    std::set<u32> channels;
    for (wem::AnimChannel& channel : document.models[mi].animChannels.channels) {
        if (moves(channel.target, wem::ProfileId::Wc3Reforged) &&
            channel.valueType == wem::geom::AttrType::F32x2) {
            channels.insert(channel.id);
            keyed.push_back(&channel.initValue);
        }
    }
    std::array<bool, 2> still = held.still;
    const auto whole = [](f32 v) { return std::abs(v - std::round(v)) < kNear; };
    for (wem::Clip& clip : document.clips) {
        for (wem::SubTrackContainer& container : clip.containers) {
            for (wem::SubTrack& track : container.subTracks) {
                if (clip.model != mi || channels.count(track.channel) == 0 ||
                    track.values.size() < sizeof(Vector2f)) {
                    continue;
                }
                keyed.push_back(&track.values);
                Vector2f first, last;
                std::memcpy(&first, track.values.data(), sizeof(first));
                std::memcpy(&last, track.values.data() + track.values.size() - sizeof(last),
                            sizeof(last));
                const Vector2f gone = last - first;
                still[0] = still[0] || (whole(gone.x * held.repeats.x) && !whole(gone.x * held.tile.x));
                still[1] = still[1] || (whole(gone.y * held.repeats.y) && !whole(gone.y * held.tile.y));
            }
        }
    }
    for (std::vector<u8>* values : keyed) {
        for (std::size_t at = 0; at + sizeof(Vector2f) <= values->size(); at += sizeof(Vector2f)) {
            Vector2f offset;
            std::memcpy(&offset, values->data() + at, sizeof(offset));
            offset = {still[0] ? held.rest.x : offset.x, still[1] ? held.rest.y : offset.y};
            std::memcpy(values->data() + at, &offset, sizeof(offset));
        }
    }
}

/// Whether @p target moves a map the bake took out of @p set's material.
bool MovesNothing(const wem::ProfileMaterialSet& set, const wem::TrackTarget& target) {
    if (target.kind != wem::TrackTarget::Kind::MaterialFeature ||
        target.material.profile != set.profile || target.material.slot >= set.slotBindings.size() ||
        (target.channel != wem::Channel::UvTranslate && target.channel != wem::Channel::UvRotate &&
         target.channel != wem::Channel::UvScale)) {
        return false;
    }
    const std::vector<u32>& byLook = set.slotBindings[target.material.slot].byLook;
    if (byLook.empty() || byLook.front() >= set.materials.size()) {
        return false;
    }
    const std::vector<wem::MaterialFeature>& features =
        set.materials[byLook.front()].Common().features;
    return std::none_of(features.begin(), features.end(), [&](const wem::MaterialFeature& feature) {
        return feature.id == target.sub && feature.kind() == wem::FeatureKind::UvAnimation;
    });
}

} // namespace

Sc2PbrBakeResult BakeSc2AsReforgedPbr(wem::Document& document, io::IContentProvider* provider,
                                      const tx::pbr::NormalRestatement& normal,
                                      wem::Diagnostics& out, const Sc2PbrBakeOptions& options) {
    Sc2PbrBakeResult result;
    if (provider == nullptr) {
        return result;
    }

    const wem::ProfileId source = document.carries(wem::ProfileId::Sc2) ? wem::ProfileId::Sc2
                                  : document.carries(wem::ProfileId::Heroes)
                                      ? wem::ProfileId::Heroes
                                      : wem::ProfileId::Count;
    if (source == wem::ProfileId::Count) {
        return result;
    }

    // The derive `StageWemDocument` would have run, run here instead: the PBR
    // slots this fills have to exist before there is anything to fill, and a
    // document that already carries the target is left alone by both.
    if (!document.carries(wem::ProfileId::Wc3Reforged)) {
        document.declare(wem::ProfileId::Wc3Reforged);
        const wem::DeriveResult derived =
            wem::DeriveProfile(document, source, wem::ProfileId::Wc3Reforged);
        out.append(derived.diagnostics);
        if (!derived.ok) {
            return result;
        }
    }

    ExportTextureCache cache(document, provider);

    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        const wem::ProfileMaterialSet* sc2 = model.setFor(source);
        wem::ProfileMaterialSet* wc3 = model.setFor(wem::ProfileId::Wc3Reforged);
        if (sc2 == nullptr || wc3 == nullptr) {
            continue;
        }
        // `DeriveProfile` pushes one material per source material in order, so
        // the two arrays are index-parallel. Anything else is a derive that did
        // not run and there is nothing to fill.
        if (sc2->materials.size() != wc3->materials.size()) {
            continue;
        }
        for (std::size_t m = 0; m < sc2->materials.size(); ++m) {
            const u32 index = static_cast<u32>(m);
            if (const nat::M3Standard* standard = Sc2StandardOf(sc2->materials[m])) {
                nat::M3Standard held =
                    options.fadesCross ? AtSc2FadeLevels(document, mi, *sc2, index) : *standard;
                if (BlackenUnseen(held)) {
                    // Nor is its map what the base colour lies as.
                    if (wem::PbrDeferredBody* body = wc3->materials[m].MutableCommon().pbr()) {
                        body->set(wem::PbrSlot::BaseColor, {});
                    }
                }
                MaterialBake bake(held, sc2->materials[m], wc3->materials[m], mi, index, cache,
                                  normal, options, source == wem::ProfileId::Heroes,
                                  options.fadesCross ? UsualSc2Glows(document, mi, *sc2, index)
                                                     : std::array<f32, 2>{1.0f, 1.0f},
                                  result, out);
                bake.Run();
                if (bake.heldMotion()) {
                    HoldMotion(document, mi, source, index, *bake.heldMotion());
                }
            }
        }
        DropSc2Tracks(document, mi, IsStrayLayerTrack);
        DropSc2Tracks(document, mi,
                      [&](const wem::TrackTarget& target) { return MovesNothing(*wc3, target); });
    }

    return result;
}

} // namespace whiteout::flakes

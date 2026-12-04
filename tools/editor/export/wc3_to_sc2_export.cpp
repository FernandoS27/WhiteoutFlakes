// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "wc3_to_sc2_export.h"

#include "color_math.h"
#include "export_texture_set.h"
#include "sc2_pbr_export.h"
#include "sequence_video.h"
#include "texture_bakes.h"
#include "texture_codec.h"
#include "texture_io.h"
#include "wc3_attachment_names.h"

#include "renderer/bls/bls_mat_params.h"
#include "renderer/ibl/env_probe.h"
#include "renderer/profiles/sc2_heroes/sc2_team_colors.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "whiteout/flakes/util/team_glow_data.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/environment_map.h>
#include <whiteout/textures/pbr_bake.h>
#include <whiteout/utils/job_group.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

/// `m3_core::TextureAlphaClass`, which the library keeps private: what a
/// texture's alpha holds, as the fold reads it.
enum class AlphaClass : u8 {
    Unknown = 0,
    Opaque = 1,
    Keyed = 2,
    Gradient = 3,
};

/// An alpha below this is "clear" and above `255 - kClearAlpha` "solid" when a
/// texture is classified; what lies between is a gradient texel.
constexpr u8 kClearAlpha = 8;
constexpr u8 kSolidAlpha = 247;
/// A keyed texture has under this share of gradient texels (the sweep's 2%).
constexpr std::size_t kKeyedGradientShareInverse = 50;

/// The key Warcraft III tests a Transparent layer at, as a byte.
constexpr u8 kAlphaKeyByte = static_cast<u8>(renderer::bls::kAlphaKeyRef * 255.0f + 0.5f);

/// A texel counts as team where the team share passes this.
constexpr f32 kTeamShareThreshold = 0.02f;
/// The palette slot the team solve is for: Red, StarCraft II's first player
/// and what a unit wears until a map names another. Reforged draws a team's
/// hue at the art's brightness; StarCraft II draws the swatch itself, and its
/// red peaks at 0.71 of Warcraft III's. Solved for a full-bright swatch, the
/// Footman's plates sat at 0.71 of the red they could be.
constexpr std::size_t kTeamSolveSwatch = 1;
/// A texel counts as metal where the metalness passes this.
constexpr f32 kMetalThreshold = 0.5f;
/// The roughness median is taken over every 4th texel on both axes.
constexpr u32 kRoughnessSampleMask = 3u;
constexpr std::size_t kRoughnessSampleArea = 16;
/// The metal texels shape the exponent once they are 1% of the sample.
constexpr std::size_t kMetalSharePercent = 100;

/// The ORM a texel reads where the material has none: AO 1, roughness 0.55
/// (exponent ~20), dielectric, no team.
constexpr f32 kOrmFallback[4] = {1.0f, 0.55f, 0.0f, 0.0f};
constexpr f32 kZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};

/// StarCraft II's own roughness-simulating materials park 2 in the specular
/// factor -- the StarTools guide's "~2", none of 637 shipped above 10. The
/// exponent-normalised `(n + 2) / 8` this was put the footman's pauldrons at
/// 11.9 and its shield at 20.3, and the editor blew both out to flat yellow.
constexpr f32 kSimulatedRoughnessSpecularFactor = 2.0f;

/// The panorama a Reforged environment slot names is projected at this face size.
constexpr u32 kPanoramaCubeFaceSize = 256;

/// Toward Reforged's main light, which stands still: the unit light of five of
/// its six tilesets holds this one direction all day (Dungeon's is 8 degrees
/// steeper).
constexpr f32 kReforgedToLight[3] = {-0.508343f, -0.509010f, 0.694619f};

/// Where Reforged's probe stores a world direction when its main light is
/// @p toLight (`sampleHDIBL`): +Z is the light, +X `up x light` and +Y what is
/// left, so the lit side of the probe follows the light around.
std::array<f32, 9> ProbeFromWorld(const f32 toLight[3]) {
    const f32* l = toLight;
    const f32 flat = std::sqrt(l[0] * l[0] + l[1] * l[1]);
    const f32 t[3] = {-l[1] / flat, l[0] / flat, 0.0f};
    const f32 b[3] = {-l[2] * t[1], l[2] * t[0], l[0] * t[1] - l[1] * t[0]};
    return {t[0], t[1], t[2], b[0], b[1], b[2], l[0], l[1], l[2]};
}

/// A texture sequence's flipbook (a normal map's, a see-through colour's or
/// emissive's): at most this many frames, in one column at most this tall
/// (the cells shrink to fit).
constexpr u32 kMaxFlipbookFrames = 32;
constexpr u32 kMaxFlipbookHeight = 4096;

/// Reforged's stock "no emissive" fill; an additive black layer says nothing.
constexpr std::string_view kStockBlackEmissive = "Black32";

/// Where the stock textures the Classic arm synthesizes are named, as
/// Blizzard's own conversions name them.
constexpr const char* kStockTeamGlowPath = "Star2/war3_TeamGlow00.dds";
constexpr const char* kStockTeamColorPath = "Star2/war3_TeamColor00.dds";
/// The emissive multiplier the M3 fold states on a Warcraft III material with a
/// team glow in it (`m3_core.cpp`), over both of its emissive slots.
constexpr f32 kTeamGlowEmissiveMultiplier = 2.25f;
/// The side of the solid the team plate is.
constexpr u32 kStockTeamPlateSize = 8;
constexpr u8 kStockTeamPlateGrey = 128;

/// `Ref_Overhead`'s height: the default Blizzard's tool leaves; no source
/// quantity predicts the placed ones.
constexpr f32 kOverheadRefHeight = 62.0f;

std::string PathOfTexture(const wem::Document& document, u32 index) {
    if (index >= document.textures.size()) {
        return {};
    }
    const wem::TextureRef& ref = document.textures[index];
    if (const auto* path = std::get_if<wem::TexturePath>(&ref.key)) {
        if (!path->value.empty()) {
            return path->value;
        }
    }
    return ref.path;
}

std::string StemOf(const std::string& path) {
    std::string name = path;
    std::replace(name.begin(), name.end(), '\\', '/');
    const std::size_t slash = name.rfind('/');
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    const std::size_t dot = name.rfind('.');
    if (dot != std::string::npos) {
        name = name.substr(0, dot);
    }
    return name.empty() ? "material" : name;
}

/// What a map baked from @p path is named after: a Warcraft III file's tier
/// and path (`ExportTextureStem`), so the tiers' maps of one name never meet.
std::string MapStem(const ExportTextureCache& cache, const std::string& path) {
    const std::string stem = cache.Stem(path);
    return stem.empty() ? StemOf(path) : stem;
}

/// One decoded plane, sampled nearest by normalized coordinates. Absent
/// textures answer their fallback so the loops below stay branch-light.
struct Plane {
    tx::Texture rgba;
    bool present = false;
    /// Why a texture that decoded could not be read as RGBA8.
    std::string problem;

    static Plane From(const tx::Texture* texture) {
        Plane plane;
        if (texture != nullptr) {
            try {
                plane.rgba = texture->copyAsFormat(tx::PixelFormat::RGBA8);
                plane.present = true;
            } catch (const std::exception& e) {
                plane.problem = e.what();
            }
        }
        return plane;
    }

    void sample(f32 u, f32 v, f32 out[4], const f32 fallback[4]) const {
        if (!present) {
            for (int c = 0; c < 4; ++c) {
                out[c] = fallback[c];
            }
            return;
        }
        const u32 w = rgba.width();
        const u32 h = rgba.height();
        const u32 x = std::min(w - 1, static_cast<u32>(u * static_cast<f32>(w)));
        const u32 y = std::min(h - 1, static_cast<u32>(v * static_cast<f32>(h)));
        const std::span<const u8> px = rgba.mipData(0);
        const std::size_t at = (static_cast<std::size_t>(y) * w + x) * 4;
        for (int c = 0; c < 4; ++c) {
            out[c] = px[at + c] / 255.0f;
        }
    }
};

const wem::TextureInput* SlotOf(const wem::PbrDeferredBody& body, wem::PbrSlot slot) {
    const wem::TextureInput* input = body.find(slot);
    return input != nullptr && input->hasTexture() ? input : nullptr;
}

/// The composite layer every arm below appends: @p texture into @p target.
wem::CompositeLayer LayerOf(u32 texture, wem::SurfaceChannel target, wem::CompositeOp op,
                            const wem::TextureInput* like = nullptr) {
    wem::CompositeLayer layer;
    if (like != nullptr) {
        layer.input = *like;
    }
    layer.input.texture = texture;
    layer.target = target;
    layer.op = op;
    return layer;
}

/// The set @p model carries for @p profile, or null.
wem::ProfileMaterialSet* SetFor(wem::Model& model, wem::ProfileId profile) {
    wem::ProfileMaterialSet* found = nullptr;
    for (wem::ProfileMaterialSet& set : model.profileSets) {
        if (set.profile == profile) {
            found = &set;
        }
    }
    return found;
}

// ---------------------------------------------------------------------------
// Reforged
// ---------------------------------------------------------------------------

/// The reflection every HD material names in its sixth slot, resolved once per
/// texture. Reforged never samples that file: the engine binds the tileset's
/// pre-filtered probe (`ps_ibl.slang` sampleIBL, the specular slice at
/// `roughness * mipEnd`), the one the viewer's HD pass loads, so the probe
/// crosses with every level kept -- its chain IS the blur Simulate Roughness
/// reads down by `(1 - gloss) * range`. The photo panorama the slot names put
/// blue sky and grass on the footman's steel. Without the probe the slot's own
/// map stands in: a 2:1 panorama projected into a cube (`tx::env`), a cube
/// passed through, anything else read as a sphere map.
class EnvironmentResolver {
public:
    struct Source {
        u32 texture = wem::kInvalidIndex;
        wem::UVMappingMode mapping = wem::UVMappingMode::EnvCube;
    };

    EnvironmentResolver(const wem::Document& document, ExportTextureCache& cache,
                        Wc3ToSc2Result& result, wem::Diagnostics& out)
        : document_(document), cache_(cache), result_(result), out_(out) {}

    Source Resolve(const wem::TextureInput* slot, std::size_t material) {
        Source source;
        if (slot == nullptr) {
            return source;
        }
        if (const auto known = resolved_.find(slot->texture); known != resolved_.end()) {
            return known->second;
        }
        if (const tx::Texture* probe = cache_.Decode(renderer::ibl::kDayIblPath);
            probe != nullptr && (probe->type() == tx::TextureType::TextureCubeArray ||
                                 probe->type() == tx::TextureType::TextureCube)) {
            // Slice 1 is the specular chain (slice 0 the irradiance), its faces in
            // file order. Reforged reads it in its main light's frame, and that
            // light is fixed in the world; StarCraft II looks a reflection up by
            // the world direction itself (`p_mEnvironmentMapTransform` is the
            // layer's own, the identity here). So the cube is the probe as that
            // light holds it, and a unit reflects what it does in Reforged.
            std::optional<tx::Texture> cube = tx::env::CubeFromCube(
                *probe, probe->arraySize() > 1 ? 1u : 0u, ProbeFromWorld(kReforgedToLight));
            if (cube.has_value()) {
                result_.baked.insert_or_assign(
                    slot->texture,
                    BakedTexture::WithAuthoredChain(std::move(*cube), tx::PixelFormat::BC1));
                source = {slot->texture, wem::UVMappingMode::EnvCube};
                ++probesCrossed;
                resolved_.emplace(slot->texture, source);
                return source;
            }
        }
        const std::string path = PathOfTexture(document_, slot->texture);
        const tx::Texture* decoded = cache_.Decode(path);
        if (decoded == nullptr) {
            out_.warn(wem::DiagCode::TextureUnresolved,
                      "the environment map '" + path + "' would not decode; nothing reflects",
                      wem::ElementRef(wem::ElementKind::Material, material), wem::ProfileId::Sc2);
        } else if (decoded->type() == tx::TextureType::TextureCube) {
            source = {slot->texture, wem::UVMappingMode::EnvCube};
        } else if (decoded->width() == 2 * decoded->height()) {
            if (std::optional<tx::Texture> cube =
                    tx::env::CubeFromPanorama(*decoded, kPanoramaCubeFaceSize)) {
                // No kind filters a cube face by face the way its directions
                // join: `EnvironmentPBR` maps texels as a panorama.
                result_.baked.insert_or_assign(
                    slot->texture, BakedTexture::BoxFiltered(std::move(*cube), tx::PixelFormat::BC1));
                source = {slot->texture, wem::UVMappingMode::EnvCube};
                ++panoramasProjected;
            }
        } else {
            source = {slot->texture, wem::UVMappingMode::EnvSphere};
        }
        resolved_.emplace(slot->texture, source);
        return source;
    }

    int probesCrossed = 0;
    int panoramasProjected = 0;

private:
    const wem::Document& document_;
    ExportTextureCache& cache_;
    Wc3ToSc2Result& result_;
    wem::Diagnostics& out_;
    std::map<u32, Source> resolved_;
};

/// A Reforged surface split into what StarCraft II states separately.
struct SplitSurface {
    /// The diffuse the metal leaves, team share solved into a replace alpha.
    tx::Texture diffuse;
    /// F0 in RGB, gloss in alpha.
    tx::Texture specular;
    bool anyTeam = false;
    bool anyMetal = false;
    /// The roughness median of the METAL texels -- the only ones with a
    /// specular to shape; the whole map when nothing is metal.
    f32 medianRoughness = kOrmFallback[1];
};

/// @p rows in bands run on the texture workers, `band(index, y0, y1)`, one
/// index per band and @p bands of them, so a band gathers into its own slot.
template <typename BandFn>
void ForRowBands(u32 rows, u32 bands, BandFn&& band) {
    ::whiteout::interfaces::WorkerPool& pool = TextureWorkers();
    ::whiteout::utils::JobGroup group;
    for (u32 b = 0; b < bands; ++b) {
        const u32 y0 = static_cast<u32>(static_cast<u64>(rows) * b / bands);
        const u32 y1 = static_cast<u32>(static_cast<u64>(rows) * (b + 1) / bands);
        group.add(1);
        pool.submit({[&band, &group, b, y0, y1] {
            band(b, y0, y1);
            group.done();
        }});
    }
    group.wait();
}

/// Enough bands to keep every worker busy as they finish unevenly.
u32 RowBandsFor(u32 rows) {
    return std::max(1u, std::min(rows, static_cast<u32>(TextureWorkers().threadCount()) * 4));
}

/// One pass over the texels gathers everything: the team share, the roughness
/// medians, and both baked planes.
SplitSurface SplitReforgedSurface(const Plane& base, const Plane& orm, const Plane& team) {
    const u32 width = base.rgba.width();
    const u32 height = base.rgba.height();
    SplitSurface split;
    split.diffuse = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    split.specular = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> teamPx = split.diffuse.mipData(0);
    const std::span<u8> specPx = split.specular.mipData(0);
    const std::span<const u8> basePx = base.rgba.mipData(0);
    const Vector3f& swatch = renderer::profiles::sc2_heroes::kSc2TeamColors[kTeamSolveSwatch].diffuse;
    const f32 swatchPeak = std::max({swatch.x, swatch.y, swatch.z});

    // Joined in band order, the samples are the serial pass's.
    struct Gathered {
        std::vector<f32> roughness;
        std::vector<f32> metalRoughness;
        bool anyTeam = false;
        bool anyMetal = false;
    };
    const u32 bands = RowBandsFor(height);
    std::vector<Gathered> gathered(bands);
    ForRowBands(height, bands, [&](u32 band, u32 y0, u32 y1) {
        // Kept on the band's own stack: neighbouring slots share cache lines.
        Gathered g;
        std::vector<f32>& roughness = g.roughness;
        std::vector<f32>& metalRoughness = g.metalRoughness;
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(height);
            for (u32 x = 0; x < width; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(width);
                const std::size_t at = (static_cast<std::size_t>(y) * width + x) * 4;
                f32 o[4];
                orm.sample(u, v, o, kOrmFallback);
                f32 t[4];
                team.sample(u, v, t, kZero);
                const f32 share = std::max(o[3], t[3]);
                g.anyTeam = g.anyTeam || share > kTeamShareThreshold;
                if (((x | y) & kRoughnessSampleMask) == 0u) {
                    roughness.push_back(o[1]);
                    if (o[2] > kMetalThreshold) {
                        metalRoughness.push_back(o[1]);
                    }
                }

                f32 albedo[3];
                for (int c = 0; c < 3; ++c) {
                    albedo[c] = basePx[at + static_cast<std::size_t>(c)] / 255.0f;
                    // `spec = metalness * albedo` — Reforged's F0 exactly
                    // (`reference_reforged_metalness_is_specular`) — dimmed by
                    // the team share, in linear light as Reforged samples the
                    // albedo: on the encoded byte it dimmed every part-metal
                    // reflection (0.5 of the albedo at metal 0.5, not 0.73).
                    // Reforged tints the albedo before taking
                    // its F0, so a team plate reflects in the TEAM colour;
                    // StarCraft II's reflection is untinted, and a grey one
                    // washed the footman's shield to grey-green. The
                    // highlight loses nothing: retail's team specular replaces
                    // it with the team colour wherever the team shows.
                    specPx[at + static_cast<std::size_t>(c)] = color::UnitToByte(color::LinearToSrgb(
                        o[2] * color::SrgbToLinear(albedo[c]) * (1.0f - share)));
                }
                // The diffuse is what the metal leaves: Reforged lights a metal
                // only through its reflection, and the whole base colour kept as
                // the diffuse lit the footman's steel twice, washed silver. The
                // team's share of the metal is the exception: its reflection is
                // dimmed out above, so it stays in the diffuse for the team
                // select to colour. Split off too, the banshee's red armbands,
                // belt and skirt panels (metal 0.5-0.9) kept 13% of the team.
                // A texel no metal takes from is left out of the round trip
                // through linear light, which could move it a step: its bytes
                // are the source's, and its block can be too (`blocksFrom`).
                const f32 taken = o[2] * (1.0f - share);
                f32 diffuse[3] = {albedo[0], albedo[1], albedo[2]};
                if (taken > 0.0f) {
                    tx::pbr::DiffuseFromMetalness(albedo, taken, true, diffuse);
                }
                g.anyMetal = g.anyMetal || o[2] >= 1.0f / 255.0f;
                // Reforged BLENDS the team hue in and keeps the art's
                // brightness; StarCraft II REPLACES the texel where the
                // diffuse alpha is low. Solving the one for the other makes
                // the share the texel's brightness, so the shading painted
                // under the mask comes through as shades of the team colour
                // instead of one flat plate (`tx::pbr::TeamReplaceFromBlend`).
                // On the encoded values: StarCraft II shades in gamma space,
                // so its lerp weighs the bytes themselves, and a share solved
                // in linear light put a mid-grey plate at 0.21 of the team
                // colour where Reforged shows it at half -- every team plate
                // a dark maroon. The palette's bytes are encoded too, so the
                // swatch's peak is taken as it stands.
                f32 replaced[3];
                const f32 alpha = tx::pbr::TeamReplaceFromBlend(diffuse, share, false, replaced, swatchPeak);
                for (int c = 0; c < 3; ++c) {
                    teamPx[at + static_cast<std::size_t>(c)] = color::UnitToByte(replaced[c]);
                }
                teamPx[at + 3] = color::UnitToByte(alpha);
                // The gloss rides the spec map's alpha, where StarCraft II's
                // own roughness-simulating materials keep it.
                specPx[at + 3] =
                    static_cast<u8>(tx::pbr::GlossFromRoughness(o[1]) * 255.0f + 0.5f);
            }
        }
        gathered[band] = std::move(g);
    });
    std::vector<f32> roughness;
    std::vector<f32> metalRoughness;
    roughness.reserve(static_cast<std::size_t>(width) * height / kRoughnessSampleArea + 1);
    for (const Gathered& g : gathered) {
        roughness.insert(roughness.end(), g.roughness.begin(), g.roughness.end());
        metalRoughness.insert(metalRoughness.end(), g.metalRoughness.begin(), g.metalRoughness.end());
        split.anyTeam = split.anyTeam || g.anyTeam;
        split.anyMetal = split.anyMetal || g.anyMetal;
    }

    std::vector<f32>& shaping =
        metalRoughness.size() * kMetalSharePercent >= roughness.size() ? metalRoughness : roughness;
    if (!shaping.empty()) {
        const std::size_t mid = shaping.size() / 2;
        std::nth_element(shaping.begin(), shaping.begin() + mid, shaping.end());
        split.medianRoughness = shaping[mid];
    }
    return split;
}

/// A Reforged emissive split by its team share: Reforged tints it,
/// `lerp(1, team, share) * emissive` (`hd_ps_material.slang`), and StarCraft II
/// only adds the team colour by a weight (`TeamColorEmissiveAdd`). The weight
/// is the emissive's luminance under the share, exact for a grey emissive.
struct SplitEmissive {
    /// What the team leaves untinted, for a plain add.
    tx::Texture plain;
    /// The team's weight on the red the fold's team glow reads.
    tx::Texture glow;
    bool anyTeam = false;
    bool anyPlain = false;
};

SplitEmissive SplitTeamEmissive(const Plane& emissive, const Plane& orm, const Plane& team) {
    const u32 width = emissive.rgba.width();
    const u32 height = emissive.rgba.height();
    SplitEmissive split;
    split.plain = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    split.glow = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> plainPx = split.plain.mipData(0);
    const std::span<u8> glowPx = split.glow.mipData(0);
    const std::span<const u8> emissivePx = emissive.rgba.mipData(0);
    // Both halves land in one material, which the fold scales by its glow
    // multiplier; StarCraft II shades in gamma space, so the split is taken on
    // the encoded values the engine adds.
    constexpr f32 kUnscale = 1.0f / kTeamGlowEmissiveMultiplier;
    struct Gathered {
        bool anyTeam = false;
        bool anyPlain = false;
    };
    const u32 bands = RowBandsFor(height);
    std::vector<Gathered> gathered(bands);
    ForRowBands(height, bands, [&](u32 band, u32 y0, u32 y1) {
        Gathered g;
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(height);
            for (u32 x = 0; x < width; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(width);
                const std::size_t at = (static_cast<std::size_t>(y) * width + x) * 4;
                f32 o[4];
                orm.sample(u, v, o, kOrmFallback);
                f32 t[4];
                team.sample(u, v, t, kZero);
                const f32 share = std::max(o[3], t[3]);
                f32 e[3];
                for (int c = 0; c < 3; ++c) {
                    e[c] = emissivePx[at + static_cast<std::size_t>(c)] / 255.0f;
                    plainPx[at + static_cast<std::size_t>(c)] =
                        color::UnitToByte(e[c] * (1.0f - share) * kUnscale);
                }
                plainPx[at + 3] = 255;
                const u8 weight =
                    color::UnitToByte(color::Rec709Luminance(e[0], e[1], e[2]) * share * kUnscale);
                glowPx[at + 0] = weight;
                glowPx[at + 1] = weight;
                glowPx[at + 2] = weight;
                glowPx[at + 3] = 255;
                g.anyTeam = g.anyTeam || weight != 0;
                g.anyPlain = g.anyPlain || plainPx[at] != 0 || plainPx[at + 1] != 0 || plainPx[at + 2] != 0;
            }
        }
        gathered[band] = g;
    });
    for (const Gathered& g : gathered) {
        split.anyTeam = split.anyTeam || g.anyTeam;
        split.anyPlain = split.anyPlain || g.anyPlain;
    }
    return split;
}

/// The normal map crosses through a RESTATEMENT, not a copy: Reforged ships
/// BC5 (x in red, y in green), StarCraft II decodes DXT5nm (`psmaterial.fx`
/// DecodeNormal reads .ag) -- retail art (Marine, Zealot) measures R=255, G=y,
/// B=0, A=x, the DXT5nm layout with a white red so the block's colour
/// endpoints spend their bits on green; the war3 mod's own maps left x in red
/// instead. The restatement is a channel MOVE and nothing else: the axes agree
/// between the engines. It has to be a move because re-encoding the BC5 block
/// as BC3 leaves x riding a constant-1 alpha, which lit the whole model from
/// the side -- and that defect is what once smuggled in a swap+invert pair that
/// rotated every normal 90 degrees. The HD footman shield measures the rotation
/// as a washed-out rim (edge energy 16.3 against 18.6 for the move, native at
/// 21.0), and the forward reaper sweep agrees (identity 5.92, rotation 6.07,
/// flat 6.02).
///
/// A source that brings its whole chain keeps it, restated level by level: a
/// level of the result then holds x exactly as the source's level does, and
/// the encoder can write that block as it is (`BakedTexture::blocksFrom`).
tx::Texture NormalAsXInAlpha(const Plane& normal) {
    const u32 nw = normal.rgba.width();
    const u32 nh = normal.rgba.height();
    const u32 levels = normal.rgba.mipCount() == tx::computeMaxMipCount(nw, nh) ? normal.rgba.mipCount() : 1;
    tx::Texture restated = tx::Texture::create2D(tx::PixelFormat::RGBA8, nw, nh, levels);
    for (u32 level = 0; level < levels; ++level) {
        const std::span<const u8> in = normal.rgba.mipData(level);
        const std::span<u8> outPx = restated.mipData(level);
        for (std::size_t i = 0; i + 3 < in.size() && i + 3 < outPx.size(); i += 4) {
            outPx[i + 0] = 255;
            outPx[i + 1] = in[i + 1]; // sc2.y = reforged.y (green stays)
            outPx[i + 2] = 0;
            outPx[i + 3] = in[i + 0]; // sc2.x = reforged.x (red into alpha)
        }
    }
    return restated;
}

/// @p texture as a bake's `blocksFrom`: a copy the bake keeps past the cache
/// it was read through, when it has blocks to give.
std::shared_ptr<const tx::Texture> BlocksOf(const tx::Texture* texture) {
    if (texture == nullptr || (texture->format() != tx::PixelFormat::BC1 && texture->format() != tx::PixelFormat::BC3 &&
                               texture->format() != tx::PixelFormat::BC5)) {
        return nullptr;
    }
    return std::make_shared<const tx::Texture>(*texture);
}

/// Everything one Reforged material's restatement reads and writes.
struct ReforgedRestatement {
    wem::Document& document;
    ExportTextureCache& cache;
    EnvironmentResolver& environments;
    Wc3ToSc2Result& result;
    wem::Diagnostics& out;
    /// The synthetic team under-layer: a pathless replaceable-1 reference is
    /// the exact shape a Classic team stack has, so the material fold's team
    /// branch (the RGBA select) fires for both generations from one rule.
    u32 teamRef = wem::kInvalidIndex;

    u32 TeamUnderRef() {
        if (teamRef == wem::kInvalidIndex) {
            wem::TextureRef ref;
            ref.replaceableId = kReplaceableTeamColor;
            document.textures.push_back(std::move(ref));
            teamRef = static_cast<u32>(document.textures.size() - 1);
        }
        return teamRef;
    }

    /// A map a texture sequence steps through, as a flipbook: its track, the
    /// restated layer and its cells. The track is re-keyed once the ordinals
    /// are retargeted; a `copy` keys a copy of it, for a second layer (the
    /// colour's alpha) stepping through the same cells.
    struct LayerFlipbook {
        u32 channel = 0;
        u32 ordinal = 0;
        u32 cells = 0;
        bool copy = false;
    };
    std::vector<LayerFlipbook> flipbooks;

    /// Rebuild @p target's StarCraft II composite from @p source's PBR slots.
    /// Per layer of the HD stack, the ordinal of the restated layer that draws
    /// its colour; empty when the material was left as the derive made it.
    std::vector<u32> Restate(const wem::Material& source, wem::Material& target, std::size_t m);

    /// @p strip's frames, each made a cell by @p frameOf, in one column of
    /// square cells; none when a frame does not decode. @p what names the map
    /// in a diagnostic ("normal-map").
    std::optional<tx::Texture> Column(const LoopStrip& strip, std::size_t m, std::string_view what,
                                      const std::function<tx::Texture(const Plane&)>& frameOf);

    /// @p channel's strip as a flipbook column, or none: no sequence, or a
    /// frame that does not decode.
    std::optional<tx::Texture> SequenceColumn(const wem::AnimChannel* channel, LoopStrip& strip, std::size_t m,
                                              std::string_view what,
                                              const std::function<tx::Texture(const Plane&)>& frameOf) {
        if (channel != nullptr) {
            strip = StripOf(document, 0, *channel, kMaxFlipbookFrames);
        }
        return strip.textures.empty() ? std::nullopt : Column(strip, m, what, frameOf);
    }
};

/// The global loop's track of kind @p kind stepping one of @p derived's maps
/// through a sequence, on its first HD layer (the one whose maps the surface
/// takes).
const wem::AnimChannel* SequenceOf(const wem::Model& model, const wem::Material& derived, wem::Channel kind) {
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        const wem::TrackTarget& t = channel.target;
        if (t.kind == wem::TrackTarget::Kind::MaterialLayer && t.channel == kind && t.sub == 0 &&
            t.material.profile == wem::ProfileId::Sc2 &&
            wem::Resolve(model, t.material.slot, t.material.profile, t.material.look) == &derived) {
            return &channel;
        }
    }
    return nullptr;
}

/// Whether a track of @p kind on any layer of @p derived exists.
bool KeysLayer(const wem::Model& model, const wem::Material& derived, wem::Channel kind) {
    return std::any_of(model.animChannels.channels.begin(), model.animChannels.channels.end(),
                       [&](const wem::AnimChannel& channel) {
                           const wem::TrackTarget& t = channel.target;
                           return t.kind == wem::TrackTarget::Kind::MaterialLayer && t.channel == kind &&
                                  t.material.profile == wem::ProfileId::Sc2 &&
                                  wem::Resolve(model, t.material.slot, t.material.profile, t.material.look) ==
                                      &derived;
                       });
}

/// Whether @p derived's UVs move: a flipbook's frame replaces the layer's UV
/// transform, so a scrolling map keeps its video.
bool MovesUvs(const wem::Model& model, const wem::Material& derived) {
    const auto& features = derived.Common().features;
    return std::any_of(features.begin(), features.end(),
                       [](const wem::MaterialFeature& f) { return f.kind() == wem::FeatureKind::UvAnimation; }) ||
           KeysLayer(model, derived, wem::Channel::UvTranslate) || KeysLayer(model, derived, wem::Channel::UvRotate) ||
           KeysLayer(model, derived, wem::Channel::UvScale);
}

/// Whether StarCraft II blends or keys @p derived by an alpha: a blend other
/// than opaque, or a static weight under one, which Warcraft III draws faded.
bool SeeThrough(const wem::Material& derived, const wem::TextureInput& base) {
    return derived.Common().blend != wem::BlendMode::Opaque || base.weight < 0.999f;
}

std::optional<tx::Texture> ReforgedRestatement::Column(const LoopStrip& strip, std::size_t m, std::string_view what,
                                                       const std::function<tx::Texture(const Plane&)>& frameOf) {
    std::map<u32, tx::Texture> restated;
    u32 side = 0;
    for (const u32 texture : strip.textures) {
        if (restated.count(texture) != 0) {
            continue;
        }
        const Plane plane = Plane::From(cache.Decode(PathOfTexture(document, texture)));
        if (!plane.present) {
            out.warn(wem::DiagCode::TextureUnresolved,
                     "a frame of the " + std::string(what) + " sequence, '" + PathOfTexture(document, texture) +
                         "', would not decode; the map keeps its first frame",
                     wem::ElementRef(wem::ElementKind::Material, m), wem::ProfileId::Sc2);
            return std::nullopt;
        }
        side = std::max({side, plane.rgba.width(), plane.rgba.height()});
        restated.emplace(texture, frameOf(plane));
    }
    const u32 count = static_cast<u32>(strip.textures.size());
    u32 cell = 1;
    while (cell * 2 <= std::min(side, kMaxFlipbookHeight / count)) {
        cell *= 2;
    }
    std::map<u32, std::vector<f32>> cells;
    for (const auto& [texture, frame] : restated) {
        std::vector<f32>& texels = cells[texture];
        texels.resize(static_cast<std::size_t>(cell) * cell * 4);
        for (u32 y = 0; y < cell; ++y) {
            for (u32 x = 0; x < cell; ++x) {
                const Vector2f uv{(static_cast<f32>(x) + 0.5f) / static_cast<f32>(cell),
                                  (static_cast<f32>(y) + 0.5f) / static_cast<f32>(cell)};
                const std::array<f32, 4> c = SampleBilinear(frame, uv, true, true);
                std::copy(c.begin(), c.end(), texels.begin() + (static_cast<std::size_t>(y) * cell + x) * 4);
            }
        }
    }
    // The UVs cross from a cell's bottom into the next one's top, never into
    // their own: each half leans toward the frame its edge meets, half and
    // half at the edge, so the step there is the water's, not a frame's.
    tx::Texture column = tx::Texture::create2D(tx::PixelFormat::RGBA8, cell, cell * count, 1);
    const std::span<u8> px = column.mipData(0);
    for (u32 i = 0; i < count; ++i) {
        const std::vector<f32>& own = cells.at(strip.textures[i]);
        const std::vector<f32>& before = cells.at(strip.textures[(i + count - 1) % count]);
        const std::vector<f32>& after = cells.at(strip.textures[(i + 1) % count]);
        for (u32 y = 0; y < cell; ++y) {
            const f32 t = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(cell);
            const std::vector<f32>& edge = t < 0.5f ? before : after;
            const f32 lean = std::abs(t - 0.5f);
            for (std::size_t k = 0; k < static_cast<std::size_t>(cell) * 4; ++k) {
                const std::size_t from = static_cast<std::size_t>(y) * cell * 4 + k;
                const f32 c = own[from] + (edge[from] - own[from]) * lean;
                px[(static_cast<std::size_t>(i) * cell * cell * 4) + from] =
                    static_cast<u8>(std::clamp(std::lround(c * 255.0f), 0L, 255L));
            }
        }
    }
    return column;
}

/// The HD layers of @p material's Warcraft III block, in stack order.
std::vector<const wem::native::MdxLayer*> HdLayersOf(const wem::Material& material) {
    std::vector<const wem::native::MdxLayer*> layers;
    if (const auto* block = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        for (const wem::native::MdxLayer& layer : block->layers) {
            if (layer.isHd || !layer.subTextures.empty()) {
                layers.push_back(&layer);
            }
        }
    }
    return layers;
}

/// @p stacked's slots holding @p layer's own textures. A stack of more than
/// one HD layer reads, in the common material, as its LAST layer's maps -- each
/// layer sets the same slots -- so the Definitive water elemental's body read
/// as the water sheen drawn over it.
wem::PbrDeferredBody FirstLayerOf(const wem::PbrDeferredBody& stacked, const wem::native::MdxLayer& layer) {
    constexpr std::pair<wem::native::MdxSlotType, wem::PbrSlot> kSlots[] = {
        {wem::native::MdxSlotType::DiffuseMap, wem::PbrSlot::BaseColor},
        {wem::native::MdxSlotType::NormalMap, wem::PbrSlot::Normal},
        {wem::native::MdxSlotType::ORMMap, wem::PbrSlot::Orm},
        {wem::native::MdxSlotType::EmissiveMap, wem::PbrSlot::Emissive},
        {wem::native::MdxSlotType::TeamColor, wem::PbrSlot::TeamColorMask},
        {wem::native::MdxSlotType::EnvironmentMap, wem::PbrSlot::Environment}};
    wem::PbrDeferredBody first = stacked;
    for (auto& [slot, input] : first.slots) {
        for (const auto& [mdx, pbrSlot] : kSlots) {
            if (pbrSlot != slot) {
                continue;
            }
            for (const wem::native::MdxSubTexture& sub : layer.subTextures) {
                if (sub.slot == mdx) {
                    input.texture = sub.textureId;
                    input.uvSet = layer.coordId;
                }
            }
        }
    }
    return first;
}

std::vector<u32> ReforgedRestatement::Restate(const wem::Material& sourceMaterial, wem::Material& derived,
                                              std::size_t m) {
    const wem::PbrDeferredBody* stacked = sourceMaterial.Common().pbr();
    if (stacked == nullptr) {
        return {};
    }
    // A stack of HD layers: the first is the surface, and each one after it
    // is drawn over it with its colour map alone, on its own UVs (below).
    const std::vector<const wem::native::MdxLayer*> hdLayers = HdLayersOf(sourceMaterial);
    wem::PbrDeferredBody firstLayer;
    const wem::PbrDeferredBody* pbr = stacked;
    if (hdLayers.size() > 1) {
        firstLayer = FirstLayerOf(*stacked, *hdLayers.front());
        pbr = &firstLayer;
    }
    const wem::TextureInput* baseSlot = SlotOf(*pbr, wem::PbrSlot::BaseColor);
    const wem::TextureInput* ormSlot = SlotOf(*pbr, wem::PbrSlot::Orm);
    const wem::TextureInput* normalSlot = SlotOf(*pbr, wem::PbrSlot::Normal);
    const wem::TextureInput* emissiveSlot = SlotOf(*pbr, wem::PbrSlot::Emissive);
    const wem::TextureInput* teamSlot = SlotOf(*pbr, wem::PbrSlot::TeamColorMask);
    const wem::TextureInput* envSlot = SlotOf(*pbr, wem::PbrSlot::Environment);
    if (baseSlot == nullptr) {
        ++result.materialsSkipped;
        return {};
    }
    const std::string basePath = PathOfTexture(document, baseSlot->texture);
    const tx::Texture* baseFile = cache.Decode(basePath);
    const Plane base = Plane::From(baseFile);
    const Plane orm = Plane::From(
        ormSlot != nullptr ? cache.Decode(PathOfTexture(document, ormSlot->texture)) : nullptr);
    const Plane team = Plane::From(
        teamSlot != nullptr ? cache.Decode(PathOfTexture(document, teamSlot->texture)) : nullptr);
    if (!base.present) {
        ++result.materialsSkipped;
        out.warn(wem::DiagCode::LossyKindConversion,
                 "a Reforged material's base colour would not decode" +
                     (base.problem.empty() ? std::string() : " (" + base.problem + ")") +
                     "; its StarCraft II material keeps the derive's plain diffuse",
                 wem::ElementRef(wem::ElementKind::Material, m), wem::ProfileId::Sc2);
        return {};
    }

    SplitSurface split = SplitReforgedSurface(base, orm, team);

    // The median fixes the exponent: the gloss layer scales the material's
    // down per texel, so the material's is the ceiling that lands the median
    // on its own GGX-matched width.
    wem::CompositeBody body;
    body.specularExponent = tx::pbr::GlossCeilingExponent(split.medianRoughness);
    body.specularFactor = Vector4f{kSimulatedRoughnessSpecularFactor, 0, 0, 1};
    // The gloss is a roughness: no fake energy dim, and the reflection
    // blurs by it (the StarTools "Simulate Roughness" guide).
    body.simulateRoughness = true;

    const std::string stem = MapStem(cache, basePath);
    const wem::Model& model = document.models.front();
    const wem::BlendMode blend = derived.Common().blend;
    // Reforged tests and blends by the base colour's alpha (below); an opaque
    // layer under a static weight Warcraft III draws faded, as a blend.
    const bool covered = blend == wem::BlendMode::AlphaKey || blend == wem::BlendMode::Transparent ||
                         blend == wem::BlendMode::AlphaBlend || blend == wem::BlendMode::AdditiveAlpha;
    const bool faded = blend == wem::BlendMode::Opaque && baseSlot->weight < 0.999f;
    // A see-through map steps through its sequence as a flipbook, whose alpha
    // StarCraft II blends by; a map whose UVs move keeps its video.
    const bool flipbookMaps = SeeThrough(derived, *baseSlot) && !MovesUvs(model, derived);
    const auto copyFrame = [](const Plane& plane) { return plane.rgba.copyAsFormat(tx::PixelFormat::RGBA8); };
    u32 coverageTexture = baseSlot->texture;
    u32 baseOrdinal = 0;
    const wem::AnimChannel* colourSequence = nullptr;
    u32 colourCells = 0;
    if (split.anyTeam) {
        const u32 teamTexture = cache.Intern(stem + "_team.dds");
        // The alpha is the weight of a lerp, so its mips keep its mean. The
        // mask kinds preserve coverage instead, which drifted the footman's
        // weight by up to 42/255 five levels down (a redder unit the further
        // away it stood), and `Other` linearizes it with the colour. The
        // occlusion filter is a plain mean on data, which is what this is.
        BakedTexture teamMap(std::move(split.diffuse), tx::PixelFormat::BC3,
                             {tx::TextureKind::Diffuse, tx::TextureKind::AmbientOcclusion, true});
        teamMap.blocksFrom = BlocksOf(baseFile);
        result.baked.insert_or_assign(teamTexture, std::move(teamMap));
        body.layers.push_back(
            LayerOf(TeamUnderRef(), wem::SurfaceChannel::Color, wem::CompositeOp::Set));
        baseOrdinal = static_cast<u32>(body.layers.size());
        body.layers.push_back(LayerOf(teamTexture, wem::SurfaceChannel::Color,
                                      wem::CompositeOp::AlphaBlend, baseSlot));
    } else if (split.anyMetal) {
        // No team, but the metal still leaves its diffuse; the base's own
        // alpha rides along so the coverage can name this map, not a copy
        // of the source.
        const std::span<u8> diffusePx = split.diffuse.mipData(0);
        const std::span<const u8> basePx = base.rgba.mipData(0);
        for (std::size_t at = 3; at < diffusePx.size(); at += 4) {
            diffusePx[at] = basePx[at];
        }
        const u32 diffuseTexture = cache.Intern(stem + "_diff.dds");
        coverageTexture = diffuseTexture;
        BakedTexture diffuseMap(std::move(split.diffuse), tx::PixelFormat::BC3,
                                {tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, true});
        diffuseMap.blocksFrom = BlocksOf(baseFile);
        result.baked.insert_or_assign(diffuseTexture, std::move(diffuseMap));
        baseOrdinal = static_cast<u32>(body.layers.size());
        body.layers.push_back(LayerOf(diffuseTexture, wem::SurfaceChannel::Color,
                                      wem::CompositeOp::Set, baseSlot));
    } else {
        baseOrdinal = static_cast<u32>(body.layers.size());
        LoopStrip strip;
        colourSequence = flipbookMaps ? SequenceOf(model, derived, wem::Channel::TextureIndex) : nullptr;
        std::optional<tx::Texture> column = SequenceColumn(colourSequence, strip, m, "colour", copyFrame);
        if (column) {
            colourCells = static_cast<u32>(strip.textures.size());
            coverageTexture = cache.Intern(FlipbookPath(stem, colourCells));
            out.info(wem::DiagCode::LossyKindConversion,
                     "the colour sequence plays as a flipbook, its alpha with it: " + std::to_string(colourCells) +
                         " frame(s) of " + std::to_string(column->width()) + "x" +
                         std::to_string(column->width()) + " in one column",
                     wem::ElementRef(wem::ElementKind::Material, m), wem::ProfileId::Sc2);
            // A keyed alpha keeps its coverage down the mips; a blended one
            // its mean, as the team alpha above.
            const bool keyed = blend == wem::BlendMode::AlphaKey || blend == wem::BlendMode::Transparent;
            result.baked.insert_or_assign(
                coverageTexture,
                BakedTexture(std::move(*column), tx::PixelFormat::BC3,
                             {tx::TextureKind::Diffuse,
                              keyed ? tx::TextureKind::TransparencyMask : tx::TextureKind::AmbientOcclusion, true}));
            flipbooks.push_back({colourSequence->id, baseOrdinal, colourCells, false});
            wem::CompositeLayer colour =
                LayerOf(coverageTexture, wem::SurfaceChannel::Color, wem::CompositeOp::Set, baseSlot);
            // The static weight rides the alpha layer below, alone: a
            // pathless carrier in the alpha slot drew the Naga Spawning
            // Grounds' pool black in the game's editor.
            if ((covered || faded) && !KeysLayer(model, derived, wem::Channel::Alpha)) {
                colour.input.weight = 1.0f;
            }
            body.layers.push_back(colour);
        } else {
            colourSequence = nullptr;
            body.layers.push_back(LayerOf(baseSlot->texture, wem::SurfaceChannel::Color,
                                          wem::CompositeOp::Set, baseSlot));
        }
    }

    const u32 specTexture = cache.Intern(stem + "_spec.dds");
    // F0 in the base colour's own encoding, which StarCraft II samples as sRGB;
    // the gloss in alpha.
    result.baked.insert_or_assign(
        specTexture, BakedTexture(std::move(split.specular), tx::PixelFormat::BC3,
                                  {tx::TextureKind::Specular, tx::TextureKind::Gloss, true}));
    body.layers.push_back(
        LayerOf(specTexture, wem::SurfaceChannel::Specular, wem::CompositeOp::Set, baseSlot));
    body.layers.push_back(
        LayerOf(specTexture, wem::SurfaceChannel::Gloss, wem::CompositeOp::Set, baseSlot));

    // The reflection: the environment as a cube, masked by the F0 map.
    // That is the StarTools recipe (the spec map doubles as the RGB envio
    // mask, gloss in its alpha) and what 1,219 of the 1,523 shipped
    // roughness-simulating env materials do; the mask being the
    // reflectance, a dielectric (F0 = 0 in Reforged) reflects nothing and
    // a coloured metal reflects in its own colour, as Reforged's
    // `F0 * prefiltered` does.
    if (const EnvironmentResolver::Source env = environments.Resolve(envSlot, m);
        env.texture != wem::kInvalidIndex) {
        wem::CompositeLayer reflection =
            LayerOf(env.texture, wem::SurfaceChannel::Environment, wem::CompositeOp::Add);
        reflection.input.mapping = env.mapping;
        body.layers.push_back(reflection);
        body.layers.push_back(LayerOf(specTexture, wem::SurfaceChannel::Environment,
                                      wem::CompositeOp::Modulate, baseSlot));
        body.environmentFactor = 1.0f;
    }

    const wem::AnimChannel* normalSequence =
        normalSlot != nullptr ? SequenceOf(model, derived, wem::Channel::NormalTextureIndex) : nullptr;
    LoopStrip normalStrip;
    std::optional<tx::Texture> normalColumn = SequenceColumn(
        normalSequence, normalStrip, m, "normal-map", [](const Plane& plane) { return NormalAsXInAlpha(plane); });
    if (normalColumn) {
        const u32 cells = static_cast<u32>(normalStrip.textures.size());
        const u32 columnTexture = cache.Intern(FlipbookPath(stem + "_norm", cells));
        out.info(wem::DiagCode::LossyKindConversion,
                 "the normal-map sequence plays as a flipbook: " + std::to_string(cells) + " frame(s) of " +
                     std::to_string(normalColumn->width()) + "x" + std::to_string(normalColumn->width()) +
                     " in one column",
                 wem::ElementRef(wem::ElementKind::Material, m), wem::ProfileId::Sc2);
        result.baked.insert_or_assign(columnTexture,
                                      BakedTexture::BoxFiltered(std::move(*normalColumn), tx::PixelFormat::BC3));
        flipbooks.push_back({normalSequence->id, static_cast<u32>(body.layers.size()), cells});
        body.layers.push_back(
            LayerOf(columnTexture, wem::SurfaceChannel::Normal, wem::CompositeOp::Set, normalSlot));
    } else if (normalSlot != nullptr) {
        const tx::Texture* normalFile = cache.Decode(PathOfTexture(document, normalSlot->texture));
        const Plane normal = Plane::From(normalFile);
        if (normal.present) {
            tx::Texture restated = NormalAsXInAlpha(normal);
            const u32 normalTexture = cache.Intern(stem + "_norm.dds");
            // The source's own chain where it brought one. Without one:
            // `Normal` unpacks x, y and z from RGB, and this one keeps x in
            // alpha: no kind fits, so it is box-filtered as it always was.
            BakedTexture normalMap = restated.mipCount() > 1
                                         ? BakedTexture::WithAuthoredChain(std::move(restated), tx::PixelFormat::BC3)
                                         : BakedTexture::BoxFiltered(std::move(restated), tx::PixelFormat::BC3);
            normalMap.blocksFrom = BlocksOf(normalFile);
            result.baked.insert_or_assign(normalTexture, std::move(normalMap));
            body.layers.push_back(LayerOf(normalTexture, wem::SurfaceChannel::Normal,
                                          wem::CompositeOp::Set, normalSlot));
        } else {
            body.layers.push_back(LayerOf(normalSlot->texture, wem::SurfaceChannel::Normal,
                                          wem::CompositeOp::Set, normalSlot));
        }
    }
    const std::string emissivePath =
        emissiveSlot != nullptr ? PathOfTexture(document, emissiveSlot->texture) : std::string();
    if (emissiveSlot != nullptr && StemOf(emissivePath) != kStockBlackEmissive) {
        const Plane emissive = split.anyTeam ? Plane::From(cache.Decode(emissivePath)) : Plane();
        SplitEmissive tinted =
            emissive.present ? SplitTeamEmissive(emissive, orm, team) : SplitEmissive();
        if (tinted.anyTeam) {
            // A team glow is a colour pass over a replaceable 2, which the
            // fold homes in an emissive slot as `TeamColorEmissiveAdd`; the
            // path keeps the replaceable from resolving to the stock ramp.
            const u32 glowTexture = cache.Intern(stem + "_teamglow.dds");
            document.textures[glowTexture].replaceableId = kReplaceableTeamGlow;
            result.baked.insert_or_assign(
                glowTexture, BakedTexture(std::move(tinted.glow), tx::PixelFormat::BC1,
                                          {tx::TextureKind::Emissive, tx::TextureKind::Unused, true}));
            body.layers.push_back(LayerOf(glowTexture, wem::SurfaceChannel::Color,
                                          wem::CompositeOp::Add, emissiveSlot));
            if (tinted.anyPlain) {
                const u32 plainTexture = cache.Intern(stem + "_emis.dds");
                result.baked.insert_or_assign(
                    plainTexture,
                    BakedTexture(std::move(tinted.plain), tx::PixelFormat::BC1,
                                 {tx::TextureKind::Emissive, tx::TextureKind::Unused, true}));
                body.layers.push_back(LayerOf(plainTexture, wem::SurfaceChannel::Emissive,
                                              wem::CompositeOp::Add, emissiveSlot));
            }
        } else {
            LoopStrip strip;
            const wem::AnimChannel* sequence =
                flipbookMaps ? SequenceOf(model, derived, wem::Channel::EmissiveTextureIndex) : nullptr;
            std::optional<tx::Texture> column = SequenceColumn(sequence, strip, m, "emissive", copyFrame);
            if (column) {
                const u32 cells = static_cast<u32>(strip.textures.size());
                const u32 columnTexture = cache.Intern(FlipbookPath(MapStem(cache, emissivePath), cells));
                out.info(wem::DiagCode::LossyKindConversion,
                         "the emissive sequence plays as a flipbook: " + std::to_string(cells) + " frame(s) of " +
                             std::to_string(column->width()) + "x" + std::to_string(column->width()) +
                             " in one column",
                         wem::ElementRef(wem::ElementKind::Material, m), wem::ProfileId::Sc2);
                result.baked.insert_or_assign(
                    columnTexture, BakedTexture(std::move(*column), tx::PixelFormat::BC1,
                                                {tx::TextureKind::Emissive, tx::TextureKind::Unused, true}));
                flipbooks.push_back({sequence->id, static_cast<u32>(body.layers.size()), cells, false});
                body.layers.push_back(
                    LayerOf(columnTexture, wem::SurfaceChannel::Emissive, wem::CompositeOp::Add, emissiveSlot));
            } else {
                body.layers.push_back(LayerOf(emissiveSlot->texture, wem::SurfaceChannel::Emissive,
                                              wem::CompositeOp::Add, emissiveSlot));
            }
        }
    }

    // The HD layers over the first: an additive one as StarCraft II draws a
    // second Warcraft III pass, an emissive add (Blizzard's War3 (Mod)
    // Volcano), a blended one as colour blended over the surface. The last
    // one's colour map is the stack's own; one between is its block's.
    std::vector<u32> ordinals{baseOrdinal};
    for (std::size_t i = 1; i < hdLayers.size(); ++i) {
        const wem::native::MdxLayer& layer = *hdLayers[i];
        const wem::TextureInput* top = SlotOf(*stacked, wem::PbrSlot::BaseColor);
        wem::TextureInput input = top != nullptr ? *top : wem::TextureInput{};
        if (i + 1 < hdLayers.size() || top == nullptr) {
            for (const wem::native::MdxSubTexture& sub : layer.subTextures) {
                if (sub.slot == wem::native::MdxSlotType::DiffuseMap) {
                    input.texture = sub.textureId;
                }
            }
        }
        input.uvSet = layer.coordId;
        const bool added = layer.filterMode == wem::native::MdxFilterMode::Additive ||
                           layer.filterMode == wem::native::MdxFilterMode::AddAlpha;
        if ((!added && layer.filterMode != wem::native::MdxFilterMode::Blend) ||
            input.texture >= document.textures.size()) {
            out.info(wem::DiagCode::LayerDropped,
                     "HD layer " + std::to_string(i) + " is drawn " + wem::native::ToString(layer.filterMode) +
                         " or names no texture; no StarCraft II layer over a surface draws it, so it is left out",
                     wem::ElementRef(wem::ElementKind::Material, m), wem::ProfileId::Sc2);
            ordinals.push_back(baseOrdinal);
            continue;
        }
        ordinals.push_back(static_cast<u32>(body.layers.size()));
        body.layers.push_back(LayerOf(input.texture,
                                      added ? wem::SurfaceChannel::Emissive : wem::SurfaceChannel::Color,
                                      added ? wem::CompositeOp::Add : wem::CompositeOp::AlphaBlend, &input));
    }

    // Reforged tests and blends by the base colour's alpha (a Transparent
    // layer keys at 0.75), and so does StarCraft II's mask
    // (`psmainshading.fx` tests `alphaFactor * mask`). The team diffuse's
    // alpha is the team select alone: a cutout baked into it read as team
    // wherever filtering met the cut, and the banshee's hair and ragged
    // cloth came out edged in red.
    // A faded colour flipbook is blended by its own alpha too, and the mask
    // steps through the cells with it.
    if (covered || (colourSequence != nullptr && faded)) {
        if (colourSequence != nullptr) {
            flipbooks.push_back({colourSequence->id, static_cast<u32>(body.layers.size()), colourCells, true});
        }
        body.layers.push_back(LayerOf(coverageTexture, wem::SurfaceChannel::Coverage,
                                      wem::CompositeOp::Set, baseSlot));
    }
    wem::CommonMaterial& common = derived.MutableCommon();
    common.body = std::move(body);
    if (colourSequence != nullptr && faded) {
        common.blend = wem::BlendMode::AlphaBlend;
    }
    // The rim overlay rode the HD layer as a per-layer feature; the rebuilt
    // stack has no such layer, so it is the material's.
    std::erase_if(common.features, [](const wem::MaterialFeature& feature) {
        return feature.kind() == wem::FeatureKind::Fresnel;
    });
    for (const wem::MaterialFeature& feature : sourceMaterial.Common().features) {
        if (const wem::FresnelFeature* fresnel = feature.fresnel()) {
            wem::MaterialFeature rim;
            rim.id = wem::NextFeatureId(common.features);
            rim.layer = wem::kWholeMaterial;
            rim.payload = *fresnel;
            common.features.push_back(rim);
        }
    }
    ++result.materialsRestated;
    return ordinals;
}

/// The tracks and features of @p set's material @p material that named a
/// layer of its Reforged stack, at the restated layer that draws that layer's
/// colour (@p ordinals, by HD layer): its scroll, fade and texture sequence
/// are its colour's. They kept the HD ordinal, which in the new stack is the
/// specular's, so the Definitive water elemental's sheen scrolled its
/// highlights and not itself.
void RetargetLayerOrdinals(wem::Model& model, wem::ProfileMaterialSet& set, u32 material,
                           const std::vector<u32>& ordinals) {
    const auto restated = [&](u32 ordinal) {
        return ordinal < ordinals.size() ? ordinals[ordinal] : ordinals.front();
    };
    for (wem::MaterialFeature& feature : set.materials[material].MutableCommon().features) {
        if (feature.layer != wem::kWholeMaterial) {
            feature.layer = restated(feature.layer);
        }
    }
    for (wem::AnimChannel& channel : model.animChannels.channels) {
        wem::TrackTarget& target = channel.target;
        if (target.kind != wem::TrackTarget::Kind::MaterialLayer || target.material.profile != set.profile ||
            target.sub == wem::kWholeMaterial) {
            continue;
        }
        if (wem::Resolve(model, target.material.slot, set.profile, target.material.look) ==
            &set.materials[material]) {
            target.sub = restated(target.sub);
        }
    }
}

/// The Reforged half: rebuild each PBR material's StarCraft II composite from
/// the inverse bake. See the header for the equations and their provenance.
void RestateReforgedMaterials(wem::Document& document, io::IContentProvider* provider,
                              Wc3ToSc2Result& result, wem::Diagnostics& out) {
    if (document.models.empty()) {
        return;
    }
    wem::Model& model = document.models.front();

    // The HD set, under whichever of its two names the document carries.
    const wem::ProfileId hd = SetFor(model, wem::ProfileId::Wc3Reforged) ? wem::ProfileId::Wc3Reforged
                                                                         : wem::ProfileId::Wc3Definitive;
    const wem::ProfileMaterialSet* reforged = SetFor(model, hd);
    if (reforged == nullptr) {
        return; // a Classic document; nothing to invert.
    }
    const bool anyPbr =
        std::any_of(reforged->materials.begin(), reforged->materials.end(),
                    [](const wem::Material& material) { return material.Common().pbr() != nullptr; });
    if (!anyPbr) {
        return; // the SD half only; the Classic fold owns it.
    }

    if (!document.carries(wem::ProfileId::Sc2)) {
        document.declare(wem::ProfileId::Sc2);
        const wem::DeriveResult derived = wem::DeriveProfile(document, hd, wem::ProfileId::Sc2);
        out.append(derived.diagnostics);
        if (!derived.ok) {
            out.warn(wem::DiagCode::LossyKindConversion,
                     "the StarCraft II set would not derive; the inverse bake was skipped",
                     wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
            return;
        }
    }
    // The derive pushed a set, which reallocates `profileSets` -- the source
    // pointer from before it is dangling. Find both again.
    const wem::ProfileMaterialSet* source = SetFor(model, hd);
    wem::ProfileMaterialSet* target = SetFor(model, wem::ProfileId::Sc2);
    if (source == nullptr) {
        return;
    }
    if (target == nullptr || target->materials.size() != source->materials.size()) {
        out.warn(wem::DiagCode::LossyKindConversion,
                 "the derived StarCraft II set does not align with the Reforged one; the "
                 "inverse bake was skipped",
                 wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
        return;
    }

    ExportTextureCache cache(document, provider);
    EnvironmentResolver environments(document, cache, result, out);
    ReforgedRestatement restatement{document, cache, environments, result, out};
    for (std::size_t m = 0; m < source->materials.size(); ++m) {
        const std::vector<u32> ordinals = restatement.Restate(source->materials[m], target->materials[m], m);
        if (!ordinals.empty()) {
            RetargetLayerOrdinals(model, *target, static_cast<u32>(m), ordinals);
        }
    }
    for (const ReforgedRestatement::LayerFlipbook& flipbook : restatement.flipbooks) {
        const u32 channel = flipbook.copy ? CopyChannel(document, 0, flipbook.channel) : flipbook.channel;
        if (channel != wem::kInvalidIndex) {
            KeyFlipbookFrames(document, 0, channel, flipbook.ordinal, flipbook.cells);
        }
    }

    if (result.materialsRestated != 0) {
        out.info(wem::DiagCode::LossyKindConversion,
                 std::to_string(result.materialsRestated) +
                     " Reforged material(s) restated as specular/gloss (the inverse bake); " +
                     std::to_string(result.materialsSkipped) + " kept the derive's diffuse; " +
                     std::to_string(environments.probesCrossed) +
                     " reflection(s) from the tileset probe, " +
                     std::to_string(environments.panoramasProjected) + " from a projected panorama",
                 wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
    }
}

// ---------------------------------------------------------------------------
// Classic
// ---------------------------------------------------------------------------

/// The 8x8 solid the fold's RGBA select turns entirely into team colour: alpha
/// 0 everywhere is `lerp(team, rgb, pow(0, k)) = team`. Blizzard's own
/// conversions name it `war3_TeamColor00.dds`.
BakedTexture StockTeamTexture() {
    tx::Texture texture = tx::Texture::create2D(tx::PixelFormat::RGBA8, kStockTeamPlateSize,
                                                kStockTeamPlateSize, 1);
    const std::span<u8> px = texture.mipData(0);
    for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
        px[i + 0] = kStockTeamPlateGrey;
        px[i + 1] = kStockTeamPlateGrey;
        px[i + 2] = kStockTeamPlateGrey;
        px[i + 3] = 0;
    }
    // Flat, so every filter gives the same levels; declared like `_team.dds`,
    // whose alpha is the same lerp weight.
    return BakedTexture(std::move(texture), tx::PixelFormat::BC3,
                        {tx::TextureKind::Diffuse, tx::TextureKind::AmbientOcclusion, true});
}

/// What a texture's alpha holds: opaque, keyed (under 2% of texels between the
/// clear and solid bands -- the sweep's own rule), or a gradient.
AlphaClass AlphaClassOf(const tx::Texture& source, const std::string& path,
                        wem::Diagnostics& out) {
    tx::Texture rgba;
    try {
        rgba = source.copyAsFormat(tx::PixelFormat::RGBA8);
    } catch (const std::exception& e) {
        out.warn(wem::DiagCode::TextureUnresolved,
                 "the alpha of '" + path + "' could not be read (" + e.what() +
                     "); the fold treats it as unknown",
                 wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
        return AlphaClass::Unknown;
    }
    const std::span<const u8> px = rgba.mipData(0);
    std::size_t texels = 0, low = 0, high = 0, mid = 0;
    for (std::size_t i = 3; i < px.size(); i += 4) {
        ++texels;
        if (px[i] < kClearAlpha) {
            ++low;
        } else if (px[i] > kSolidAlpha) {
            ++high;
        } else {
            ++mid;
        }
    }
    if (texels == 0) {
        return AlphaClass::Unknown;
    }
    if (high == texels) {
        return AlphaClass::Opaque;
    }
    return mid * kKeyedGradientShareInverse < texels ? AlphaClass::Keyed : AlphaClass::Gradient;
}

/// Whether any Classic material draws the team plate ON ITS OWN -- nothing
/// keyed, blended or modulated over it -- which is the one shape the fold
/// answers with the RGBA select on the plate's own reference and therefore
/// the one that needs the alpha-0 stock (design §5.2 R3). Under a textured
/// pass the plate's reference is never sampled; under an additive one it is a
/// solid-colour carrier.
bool TeamPlateDrawsAlone(const wem::Document& document) {
    if (document.models.empty()) {
        return false;
    }
    const auto isPlate = [&](const wem::TextureInput& input) {
        return input.hasTexture() && input.texture < document.textures.size() &&
               document.textures[input.texture].replaceableId == kReplaceableTeamColor;
    };
    for (const wem::ProfileMaterialSet& set : document.models.front().profileSets) {
        if (set.profile != wem::ProfileId::Wc3Classic) {
            continue;
        }
        for (const wem::Material& material : set.materials) {
            const wem::CompositeBody* body = material.Common().composite();
            if (body == nullptr) {
                continue;
            }
            std::vector<const wem::CompositeLayer*> passes;
            for (const wem::CompositeLayer& layer : body->layers) {
                if (layer.target == wem::SurfaceChannel::Color) {
                    passes.push_back(&layer);
                }
            }
            for (std::size_t i = 0; i < passes.size(); ++i) {
                if (!isPlate(passes[i]->input)) {
                    continue;
                }
                const wem::CompositeLayer* next = i + 1 < passes.size() ? passes[i + 1] : nullptr;
                const bool covered =
                    next != nullptr && !isPlate(next->input) &&
                    (next->op == wem::CompositeOp::AlphaKey ||
                     next->op == wem::CompositeOp::AlphaBlend ||
                     next->op == wem::CompositeOp::Modulate ||
                     next->op == wem::CompositeOp::Modulate2x ||
                     next->op == wem::CompositeOp::Add || next->op == wem::CompositeOp::AddAlpha);
                // A later plate at less than full weight is a carrier too.
                const bool later = i > 0 && passes[i]->input.weight < 0.999f;
                if (!covered && !later) {
                    return true;
                }
            }
        }
    }
    return false;
}

/// Every replaceable the game resolves gets its path (and the team plate its
/// stock, where a material needs one).
///
/// Replaceable 2 is the hero glow the GAME supplies, and Warcraft III's own
/// file is 32x32 -- exporting it like any other texture shipped that
/// resolution as the glow. It gets the ramp we synthesize for the renderer
/// instead, at `kTeamGlowSize`, under the name Blizzard's own conversions use;
/// the replaceable id stays for the material fold to read. Replaceable 1 gets
/// the alpha-0 stock, so a plate with nothing textured over it is a solid team
/// colour (design §5.2 R3); 11 and 31–37 resolve through the tileset the way
/// the renderer resolves them.
void ResolveReplaceables(wem::Document& document, io::IContentProvider* provider,
                         const Wc3ToSc2Options& options, Wc3ToSc2Result& result,
                         wem::Diagnostics& out) {
    bool tablesLoaded = false;
    int resolved = 0;
    const bool plateAlone = TeamPlateDrawsAlone(document);
    for (std::size_t i = 0; i < document.textures.size(); ++i) {
        wem::TextureRef& ref = document.textures[i];
        if (ref.replaceableId == 0 || !ref.path.empty()) {
            continue;
        }
        const bool team = ref.replaceableId == kReplaceableTeamGlow || ref.replaceableId == kReplaceableTeamColor;
        if (team && !options.bake) {
            continue; // both are bakes
        }
        std::string path;
        if (ref.replaceableId == kReplaceableTeamGlow) {
            path = kStockTeamGlowPath;
            // Uncompressed, alone among the bakes: BC1/BC3 keep RGB in a colour
            // block whose endpoints hold five bits of red, and the fold reads
            // THE RED (`m3_core.cpp`, R4), so a ramp this shallow came out in
            // 8-level rings (measured 16/8/0 in the tail, the 5-bit grid
            // exactly). A 512-square glow costs 1 MB. The ramp goes on the RGB
            // and the alpha stays 255 -- an Add-family emissive is `rgb * a`,
            // and a shaped alpha would square it.
            if (std::optional<tx::Texture> glow = WhiteTeamGlow()) {
                result.baked.insert_or_assign(
                    static_cast<u32>(i),
                    BakedTexture(std::move(*glow), tx::PixelFormat::RGBA8,
                                 {tx::TextureKind::Emissive, tx::TextureKind::Unused, true}));
            }
        } else if (ref.replaceableId == kReplaceableTeamColor) {
            if (!plateAlone) {
                continue; // never sampled: the RGBA select reads the texture over it
            }
            path = kStockTeamColorPath;
            result.baked.insert_or_assign(static_cast<u32>(i), StockTeamTexture());
        } else if (ref.replaceableId == kReplaceableCliff ||
                   (ref.replaceableId >= kReplaceableTreeFirst &&
                    ref.replaceableId <= kReplaceableTreeLast)) {
            if (!tablesLoaded && provider != nullptr) {
                LoadGameDataFiles(provider);
                tablesLoaded = true;
            }
            path = ReplaceableCanonicalPath(static_cast<i32>(ref.replaceableId), options.tileset);
        }
        if (path.empty()) {
            continue;
        }
        ref.path = path;
        ref.key = wem::TexturePath{path};
        ++resolved;
    }
    if (resolved != 0) {
        out.info(wem::DiagCode::LossyKindConversion,
                 std::to_string(resolved) + " replaceable texture(s) resolved to the file the "
                                            "game would supply (tileset " +
                     std::string(io::TilesetName(options.tileset)) + ")",
                 wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Sc2);
    }
}

/// A keyed pass over another pass: the fold lerps by its alpha, and a gradient
/// alpha softens what Warcraft III cut at 0.75. Baked binary, the lerp IS the
/// key.
void SharpenKeyedPasses(wem::Document& document, ExportTextureCache& cache,
                        const std::function<AlphaClass(u32)>& classOf, Wc3ToSc2Result& result) {
    wem::Model& model = document.models.front();
    std::map<u32, u32> sharpened; // source texture -> baked texture
    for (wem::ProfileMaterialSet& set : model.profileSets) {
        if (set.profile != wem::ProfileId::Wc3Classic) {
            continue;
        }
        for (wem::Material& material : set.materials) {
            const wem::CompositeBody* peek = material.Common().composite();
            if (peek == nullptr) {
                continue;
            }
            bool anyKeyed = false;
            for (std::size_t i = 1; i < peek->layers.size(); ++i) {
                anyKeyed = anyKeyed || (peek->layers[i].target == wem::SurfaceChannel::Color &&
                                        peek->layers[i].op == wem::CompositeOp::AlphaKey &&
                                        peek->layers[i].input.hasTexture());
            }
            if (!anyKeyed) {
                continue; // `MutableCommon` would mark the native block edited for nothing
            }
            wem::CompositeBody* body = material.MutableCommon().composite();
            for (std::size_t i = 1; i < body->layers.size(); ++i) {
                wem::CompositeLayer& layer = body->layers[i];
                if (layer.target != wem::SurfaceChannel::Color ||
                    layer.op != wem::CompositeOp::AlphaKey || !layer.input.hasTexture()) {
                    continue;
                }
                const u32 source = layer.input.texture;
                if (sharpened.count(source) == 0) {
                    if (classOf(source) != AlphaClass::Gradient) {
                        continue; // opaque or already keyed: nothing to sharpen
                    }
                    const tx::Texture* decoded = cache.Decode(PathOfTexture(document, source));
                    if (decoded == nullptr) {
                        continue;
                    }
                    tx::Texture keyed = decoded->copyAsFormat(tx::PixelFormat::RGBA8);
                    const std::span<u8> px = keyed.mipData(0);
                    for (std::size_t k = 3; k < px.size(); k += 4) {
                        px[k] = px[k] >= kAlphaKeyByte ? u8{255} : u8{0};
                    }
                    const u32 baked =
                        cache.Intern(MapStem(cache, PathOfTexture(document, source)) + "_key.dds");
                    // Binary, and kept binary down the chain: a keyed alpha
                    // box-filtered soft again is what the option exists to
                    // remove.
                    result.baked.insert_or_assign(
                        baked, BakedTexture(std::move(keyed), tx::PixelFormat::BC3,
                                            {tx::TextureKind::Diffuse, tx::TextureKind::BinaryMask,
                                             true}));
                    sharpened.emplace(source, baked);
                }
                layer.input.texture = sharpened[source];
            }
        }
    }
}

/// The Classic arm's texture work: the replaceables, a keyed pass over another
/// pass given a binary alpha when asked, and every texture its alpha class.
void RestateClassicTextures(wem::Document& document, io::IContentProvider* provider,
                            const Wc3ToSc2Options& options, Wc3ToSc2Result& result,
                            wem::Diagnostics& out) {
    ResolveReplaceables(document, provider, options, result, out);
    if (provider == nullptr || document.models.empty()) {
        return;
    }

    ExportTextureCache cache(document, provider);
    const auto classOf = [&](u32 index) {
        if (index >= document.textures.size() || document.textures[index].replaceableId != 0) {
            return AlphaClass::Unknown;
        }
        const std::string path = PathOfTexture(document, index);
        const tx::Texture* texture = cache.Decode(path);
        return texture != nullptr ? AlphaClassOf(*texture, path, out) : AlphaClass::Unknown;
    };

    if (options.sharpenTeamKey && options.bake) {
        SharpenKeyedPasses(document, cache, classOf, result);
    }

    result.textureAlphaClasses.assign(document.textures.size(), 0);
    for (std::size_t i = 0; i < document.textures.size(); ++i) {
        AlphaClass alphaClass = AlphaClass::Unknown;
        if (result.baked.count(static_cast<u32>(i)) != 0) {
            // A baked map is what the bake made it: keyed, or the plate.
            alphaClass = document.textures[i].replaceableId == kReplaceableTeamColor
                             ? AlphaClass::Unknown
                             : AlphaClass::Keyed;
        } else {
            alphaClass = classOf(static_cast<u32>(i));
        }
        result.textureAlphaClasses[i] = static_cast<u8>(alphaClass);
    }
}

/// Attachment points take StarCraft II's names (WC3_TO_SC2_COMPLETION_PLAN.md
/// §4.1). On the WEM node, so the ATT_ and the bone that carries it agree, as
/// they do in Blizzard's own conversions.
void RenameAttachments(wem::Document& document, wem::Diagnostics& diagnostics) {
    for (wem::Model& model : document.models) {
        std::map<std::string, u32> seen;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            wem::Node& node = model.nodes.nodes[n];
            if (node.kind != wem::NodeKind::Attachment) {
                continue;
            }
            const Wc3AttachmentName renamed = Wc3AttachmentNameToSc2(node.name);
            if (!renamed.known) {
                diagnostics.info(wem::DiagCode::LossyKindConversion,
                                 "attachment '" + node.name + "' has no StarCraft II name of "
                                     "its own; written as '" + renamed.name + "'",
                                 wem::ElementRef(wem::ElementKind::Node, n), wem::ProfileId::Sc2);
            }
            if (++seen[renamed.name] == 2) {
                diagnostics.info(wem::DiagCode::LossyKindConversion,
                                 "more than one attachment is named '" + renamed.name +
                                     "'; Warcraft III allows it and so does the file",
                                 wem::ElementRef(wem::ElementKind::Node, n), wem::ProfileId::Sc2);
            }
            node.name = renamed.name;
        }
    }
}

/// Warcraft III names an upgrade's sequences by a bare ordinal (`Stand Upgrade
/// First`), which StarCraft II does not play: the editor holds the model at
/// rest. Blizzard's own War3 conversions write `Stage<ordinal>` (199 building
/// models, not one bare ordinal), and so does this.
std::string StageOrdinals(const std::string& name) {
    static constexpr std::string_view kOrdinals[] = {"first", "second", "third", "fourth", "fifth"};
    std::string out;
    std::size_t at = 0;
    while (at < name.size()) {
        const std::size_t space = name.find(' ', at);
        const std::size_t end = space == std::string::npos ? name.size() : space;
        std::string word = name.substr(at, end - at);
        std::string lower = word;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const std::string_view ordinal : kOrdinals) {
            if (lower == ordinal) {
                word = "Stage" + std::string(1, static_cast<char>(std::toupper(ordinal[0]))) +
                       std::string(ordinal.substr(1));
            }
        }
        out += word;
        if (space != std::string::npos) {
            out += ' ';
        }
        at = end + 1;
    }
    return out;
}

/// Warcraft III's variant numbering is neither contiguous nor ordered — this
/// footman ships Stand 1, 2, 4 and 6 — and StarCraft II's is both. So the clips
/// are regrouped under their real names and renumbered: a lone variant carries
/// the bare name (2,418 of the 2,462 single-variant groups in the shipped
/// corpus do), and several carry `<name> <NN>` counting from 01, always two
/// digits (571 of 571). Least rare first, because `Rarity` is what decides how
/// often Warcraft III picks one. Returns how many were renamed.
int RenumberSequences(wem::Document& document) {
    int renamed = 0;
    std::vector<std::string> order;
    std::map<std::string, std::vector<std::size_t>> variants;
    for (std::size_t i = 0; i < document.clips.size(); ++i) {
        std::string base = StageOrdinals(wem::BaseSequenceName(document.clips[i].name));
        if (base.empty()) {
            continue;
        }
        const auto placed = variants.try_emplace(base);
        if (placed.second) {
            order.push_back(base);
        }
        placed.first->second.push_back(i);
    }
    for (const std::string& base : order) {
        std::vector<std::size_t>& group = variants[base];
        std::stable_sort(group.begin(), group.end(), [&document](std::size_t a, std::size_t b) {
            return document.clips[a].native.value("rarity", 0) <
                   document.clips[b].native.value("rarity", 0);
        });
        for (std::size_t k = 0; k < group.size(); ++k) {
            std::string name = base;
            if (group.size() > 1) {
                const std::string digits = std::to_string(k + 1);
                name += digits.size() < 2 ? " 0" + digits : " " + digits;
            }
            wem::Clip& clip = document.clips[group[k]];
            if (clip.name != name) {
                if (clip.native.text(kWc3ClipName).empty()) {
                    clip.native.setText(kWc3ClipName, clip.name);
                }
                clip.name = std::move(name);
                ++renamed;
            }
        }
    }
    return renamed;
}

/// The references StarCraft II's gameplay reads that Warcraft III models do not
/// state (WC3_TO_SC2_COMPLETION_PLAN.md C3.2). Each is a root helper -- a bone
/// wherever `toM3` meets one -- with the attachment on it: `Ref_Origin` at the
/// origin (523 of 543 paired models that lack one), `Ref_OverHead` at
/// `kOverheadRefHeight`, `Vol_Target` around the collision shapes with
/// `Ref_Target` on it (1,069 of 1,070), and `Ref_Center` at the volume's height
/// (998 of 1,030).
void AddStandardRefs(wem::Model& model, Wc3ToSc2Result& result, wem::Diagnostics& diagnostics) {
    const auto named = [&model](std::string_view wanted) {
        for (const wem::Node& node : model.nodes.nodes) {
            if (node.kind != wem::NodeKind::Attachment || node.name.size() != wanted.size()) {
                continue;
            }
            bool same = true;
            for (std::size_t i = 0; i < wanted.size() && same; ++i) {
                same = std::tolower(static_cast<unsigned char>(node.name[i])) ==
                       std::tolower(static_cast<unsigned char>(wanted[i]));
            }
            if (same) {
                return true;
            }
        }
        return false;
    };
    // Pivot-relative like the rest of the import: the rest is the pivot.
    const auto add = [&model](const std::string& name, wem::NodeKind kind, u32 parent,
                              const Vector3f& at) {
        wem::Node node;
        node.name = name;
        node.kind = kind;
        node.resetPayloadForKind();
        node.parent = parent;
        node.pivot = at;
        node.local.translation =
            parent == wem::kInvalidNode ? at : Vector3f{0.0f, 0.0f, 0.0f};
        node.poses.push_back(node.local);
        return model.nodes.add(std::move(node));
    };
    const auto point = [&](const std::string& bone, const std::string& attachment,
                           const Vector3f& at) {
        const u32 helper = add(bone, wem::NodeKind::Helper, wem::kInvalidNode, at);
        add(attachment, wem::NodeKind::Attachment, helper, at);
    };

    std::string added;
    if (!named("Ref_Origin")) {
        point("Ref_Origin", "Ref_Origin", Vector3f{0.0f, 0.0f, 0.0f});
        added += " Ref_Origin";
    }
    if (!named("Ref_Overhead")) {
        point("Ref_OverHead", "Ref_Overhead", Vector3f{0.0f, 0.0f, kOverheadRefHeight});
        added += " Ref_Overhead";
    }
    const Wc3TargetVolume volume = Wc3TargetVolumeOf(model);
    const u32 target = add("Vol_Target", wem::NodeKind::Helper, wem::kInvalidNode, volume.center);
    result.volTargetNode = target;
    result.volTargetScale = volume.scale;
    if (!named("Ref_Target")) {
        add("Ref_Target", wem::NodeKind::Attachment, target, volume.center);
        added += " Ref_Target";
    }
    if (!named("Ref_Center")) {
        point("Ref_Center", "Ref_Center", Vector3f{0.0f, 0.0f, volume.center.z});
        added += " Ref_Center";
    }
    diagnostics.info(wem::DiagCode::LossyKindConversion,
                     "added StarCraft II's targeting volume" +
                         std::string(volume.fromCollision ? " around the collision shapes"
                                                          : " at its default") +
                         (added.empty() ? std::string() : " and" + added),
                     wem::ElementRef(wem::ElementKind::Node, target), wem::ProfileId::Sc2);
}

} // namespace

std::optional<tx::Texture> WhiteTeamGlow() {
    i32 w = 0;
    i32 h = 0;
    const std::vector<u8> glow = io::DecodeTeamGlow(255, 255, 255, w, h);
    if (w <= 0 || h <= 0 || glow.size() < static_cast<usize>(w) * static_cast<usize>(h) * 4) {
        return std::nullopt;
    }
    tx::Texture texture = tx::Texture::create2D(tx::PixelFormat::RGBA8, static_cast<u32>(w),
                                                static_cast<u32>(h), 1);
    const std::span<u8> px = texture.mipData(0);
    std::copy_n(glow.begin(), px.size(), px.begin());
    return texture;
}

int RenameSequencesForSc2(wem::Document& document, wem::Diagnostics& diagnostics) {
    const int renamed = RenumberSequences(document);
    if (renamed != 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(renamed) +
                             " sequence(s) renamed to the StarCraft II convention "
                             "(a lone variant takes the bare name, several count from 01 "
                             "least-rare-first, an upgrade's ordinal is Stage<ordinal>)",
                         wem::ElementRef(wem::ElementKind::Document, 0),
                         wem::ProfileId::Sc2);
    }
    return renamed;
}

namespace {

/// An `STC_` block's type slot for each property kind RestAsIdle rests.
constexpr u32 kStcFlags = 11; // SDFG: a bone's visibility
constexpr u32 kStcReal = 5;   // SDR3: a float, the emission rate

/// Where @p id is keyed in @p stc: its block type and index.
bool KeyedIn(const ::whiteout::m3::SubTrackContainer& stc, u32 id, u32& type, u32& block) {
    const auto at = std::lower_bound(stc.animIds.begin(), stc.animIds.end(), id);
    if (at == stc.animIds.end() || *at != id)
        return false;
    const u32 ref = stc.animRefs[static_cast<usize>(at - stc.animIds.begin())];
    type = ref >> 16;
    block = ref & 0xFFFFu;
    return true;
}

} // namespace

int RestAsIdle(::whiteout::m3::Model& model) {
    namespace m3 = ::whiteout::m3;
    const auto named = [&model](std::string_view wanted) -> const m3::SubTrackContainer* {
        for (usize i = 0; i < model.sequences.size() && i < model.animationGroups.size(); ++i)
            if (std::string_view(model.sequences[i].name.c_str()) == wanted &&
                !model.animationGroups[i].subtrackIndices.empty())
                return &model.subTrackCollections[model.animationGroups[i].subtrackIndices.front()];
        return nullptr;
    };
    const m3::SubTrackContainer* idle = named("Stand");
    if (idle == nullptr)
        idle = named("Stand 01");
    if (idle == nullptr)
        return 0;
    // Only where every sequence keys it: one that leaves it out plays the rest.
    const auto everywhere = [&model](u32 id) {
        for (usize q = 0; q < model.sequences.size() && q < model.animationGroups.size(); ++q) {
            if ((static_cast<u32>(model.sequences[q].flags) & 0x2u) != 0) // always-global
                continue;
            bool keyed = false;
            for (const u32 c : model.animationGroups[q].subtrackIndices) {
                u32 type = 0;
                u32 block = 0;
                keyed = keyed || KeyedIn(model.subTrackCollections[c], id, type, block);
            }
            if (!keyed)
                return false;
        }
        return true;
    };
    int changed = 0;
    for (m3::Bone& bone : model.bones) {
        u32 type = 0;
        u32 block = 0;
        if (bone.visibility.animId == 0 || !everywhere(bone.visibility.animId) ||
            !KeyedIn(*idle, bone.visibility.animId, type, block) || type != kStcFlags ||
            block >= idle->sdfg.size() || idle->sdfg[block].keys.empty())
            continue;
        const u32 rest = idle->sdfg[block].keys.front().value;
        changed += rest != bone.visibility.initValue;
        bone.visibility.initValue = rest;
    }
    for (m3::ParticleEmitter& emitter : model.particleEmitters) {
        u32 type = 0;
        u32 block = 0;
        if (emitter.emissionRate.animId == 0 || !everywhere(emitter.emissionRate.animId) ||
            !KeyedIn(*idle, emitter.emissionRate.animId, type, block) || type != kStcReal ||
            block >= idle->sdr3.size() || idle->sdr3[block].keys.empty())
            continue;
        const f32 rest = idle->sdr3[block].keys.front();
        changed += rest != emitter.emissionRate.initValue;
        emitter.emissionRate.initValue = rest;
    }
    return changed;
}

Wc3ToSc2Result RestateWc3AsSc2(wem::Document& document, io::IContentProvider* provider,
                               wem::Diagnostics& diagnostics, const Wc3ToSc2Options& options) {
    Wc3ToSc2Result result;
    if (!wem::IsWc3(document.assetSource())) {
        return result;
    }

    RenameSequencesForSc2(document, diagnostics);
    RenameAttachments(document, diagnostics);
    if (options.standardRefs && !document.models.empty()) {
        AddStandardRefs(document.models.front(), result, diagnostics);
    }

    RestateClassicTextures(document, provider, options, result, diagnostics);
    if (options.restateMaterials) {
        RestateReforgedMaterials(document, provider, result, diagnostics);
    }
    return result;
}

namespace {

/// Each of @p baked written under @p folder at its document texture's path,
/// made `.dds` first: a bake is written as a DDS whatever the texture it
/// stands for was called (the tileset probe stands for a `.blp` replaceable).
/// How many were written.
int WriteBakedBeside(wem::Document& document, const std::map<u32, BakedTexture>& baked,
                     const std::filesystem::path& folder, wem::Diagnostics& diagnostics) {
    int written = 0;
    for (const auto& [index, map] : baked) {
        if (index >= document.textures.size()) {
            continue;
        }
        wem::TextureRef& ref = document.textures[index];
        const std::size_t dot = ref.path.find_last_of('.');
        const std::size_t slash = ref.path.find_last_of("/\\");
        const std::string stem =
            dot != std::string::npos && (slash == std::string::npos || dot > slash) ? ref.path.substr(0, dot) : ref.path;
        if (ref.path != stem + ".dds") {
            ref.path = stem + ".dds";
            ref.key = wem::TexturePath{ref.path};
        }
        const EncodedTexture made = EncodeBaked(map);
        if (!made || !WriteFileCreatingDirs(folder / io::FsPathFromUtf8(ref.path), made.bytes)) {
            diagnostics.warn(wem::DiagCode::Unspecified, "the baked map '" + ref.path + "' was not written");
            continue;
        }
        ++written;
    }
    return written;
}

/// @p baked with each map the bake restated in place, at one of the @p shared
/// textures the other game's set reads too, moved to an entry and a file of
/// @p profile's set alone, named with @p suffix. The loose file shadows the
/// game's, so under the source's name it would also be what the other game
/// draws, and the two sets would share one asset slot. A Warcraft III file's
/// map is named by its tier and path, as the export names it. @p classes, per
/// texture, gives each moved one its source's.
std::map<u32, BakedTexture> SeparateFromSource(wem::Document& document, wem::ProfileId profile,
                                               io::IContentProvider* provider, u32 shared,
                                               std::map<u32, BakedTexture> baked, const char* suffix,
                                               std::vector<u8>* classes = nullptr) {
    std::map<u32, BakedTexture> own;
    std::map<u32, u32> moved;
    for (auto& [index, map] : baked) {
        if (index >= shared || index >= document.textures.size()) {
            own.emplace(index, std::move(map));
            continue;
        }
        wem::TextureRef copy = document.textures[index];
        const std::size_t dot = copy.path.find_last_of('.');
        const std::size_t slash = copy.path.find_last_of("/\\");
        const std::string game =
            provider != nullptr ? Wc3GameTextureStem(provider->GameStoredPath(ProductId::Wc3, copy.path)) : std::string();
        copy.path = (!game.empty() ? game
                     : dot != std::string::npos && (slash == std::string::npos || dot > slash) ? copy.path.substr(0, dot)
                                                                                                : copy.path) +
                    suffix + ".dds";
        copy.key = wem::TexturePath{copy.path};
        copy.replaceableId = 0;
        const auto existing = std::find_if(document.textures.begin(), document.textures.end(),
                                           [&](const wem::TextureRef& ref) { return ref.path == copy.path; });
        const u32 to = static_cast<u32>(existing - document.textures.begin());
        if (existing == document.textures.end()) {
            document.textures.push_back(std::move(copy));
        }
        if (classes != nullptr && !classes->empty()) {
            classes->resize(document.textures.size(), 0);
            (*classes)[to] = index < classes->size() ? (*classes)[index] : 0;
        }
        moved.emplace(index, to);
        own.insert_or_assign(to, std::move(map));
    }
    if (moved.empty()) {
        return own;
    }
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr) {
            continue;
        }
        for (wem::Material& material : set->materials) {
            wem::CommonMaterial& common = material.MutableCommon();
            for (u32 ordinal = 0; ordinal < common.ordinalCount(); ++ordinal) {
                if (wem::TextureInput* input = common.inputAt(ordinal)) {
                    if (const auto found = moved.find(input->texture); found != moved.end()) {
                        input->texture = found->second;
                    }
                }
            }
        }
    }
    return own;
}

} // namespace

Sc2SetCrossing CrossMaterialsToSc2(wem::Document& document, wem::ProfileId profile, io::IContentProvider* provider,
                                   const std::filesystem::path& folder, wem::Diagnostics& diagnostics,
                                   const Wc3ToSc2Options& options) {
    Sc2SetCrossing crossing;
    if (!wem::IsStarCraft(profile) || !document.carries(profile) || document.models.empty()) {
        crossing.error = "the document carries no StarCraft set to cross";
        return crossing;
    }
    // The bake reads and writes StarCraft II's set; Heroes' is the same set
    // under its other name.
    const bool heroes = profile == wem::ProfileId::Heroes;
    if (heroes && document.carries(wem::ProfileId::Sc2)) {
        crossing.error = "the document carries StarCraft II beside Heroes";
        return crossing;
    }
    wem::Document scratch = document;
    // Before the bake reads them, as the export does.
    SettleSequenceStills(scratch);
    if (heroes) {
        wem::RenameProfile(scratch, wem::ProfileId::Heroes, wem::ProfileId::Sc2);
    }
    Wc3ToSc2Result result;
    RestateClassicTextures(scratch, provider, options, result, diagnostics);
    if (options.bake) {
        RestateReforgedMaterials(scratch, provider, result, diagnostics);
    } else {
        diagnostics.warn(wem::DiagCode::LossyKindConversion,
                         "with the textures off nothing is baked: the set keeps the source's maps, with no specular "
                         "or gloss rebuilt from Reforged and no team plate or glow");
    }
    if (heroes) {
        wem::RenameProfile(scratch, wem::ProfileId::Sc2, wem::ProfileId::Heroes);
    }
    // The set's own texture sequences; the Warcraft III sets keep theirs.
    const std::map<u32, SequenceVideo> videos =
        options.bake ? CrossTextureSequences(scratch, provider, diagnostics, profile) : std::map<u32, SequenceVideo>{};
    if ((!result.baked.empty() || !videos.empty()) && folder.empty()) {
        crossing.error = "the baked maps have no folder to go in";
        return crossing;
    }
    for (const auto& [index, video] : videos) {
        const std::string& path = scratch.textures[index].path;
        if (WriteFileCreatingDirs(folder / io::FsPathFromUtf8(path), video.bytes)) {
            ++crossing.videos;
        } else {
            diagnostics.warn(wem::DiagCode::Unspecified, "the video '" + path + "' was not written");
        }
    }
    // Before the blocks are made, which name each map by its path. A map
    // baked over one the Warcraft III sets read (the environment probe) is
    // the StarCraft set's own file.
    crossing.written = WriteBakedBeside(
        scratch,
        SeparateFromSource(scratch, profile, provider, static_cast<u32>(document.textures.size()), std::move(result.baked),
                           "_sc2", &result.textureAlphaClasses),
        folder, diagnostics);
    for (u32 m = 0; m < scratch.models.size(); ++m) {
        crossing.blocks += static_cast<int>(wem::M3Converter{}.adoptNativeBlocks(
            scratch, m, profile, diagnostics,
            result.textureAlphaClasses.empty() ? nullptr : &result.textureAlphaClasses));
    }
    StateVideoBlocks(scratch, profile, videos);
    StateFlipbookBlocks(scratch, profile);

    // The graft. A texture the copy appended keeps its number; one it resolved
    // in place (a replaceable given its tileset or stock path) is the Warcraft
    // III set's too, so the StarCraft set's common view takes a copy of it.
    const u32 kept = static_cast<u32>(document.textures.size());
    for (u32 t = kept; t < scratch.textures.size(); ++t) {
        document.textures.push_back(scratch.textures[t]);
    }
    std::map<u32, u32> resolved;
    for (u32 t = 0; t < kept && t < scratch.textures.size(); ++t) {
        if (scratch.textures[t].path != document.textures[t].path) {
            resolved.emplace(t, static_cast<u32>(document.textures.size()));
            wem::TextureRef copy = scratch.textures[t];
            copy.replaceableId = 0;
            document.textures.push_back(std::move(copy));
        }
    }
    for (u32 m = 0; m < document.models.size() && m < scratch.models.size(); ++m) {
        wem::ProfileMaterialSet* into = document.models[m].setFor(profile);
        wem::ProfileMaterialSet* made = scratch.models[m].setFor(profile);
        if (into == nullptr || made == nullptr) {
            continue;
        }
        for (wem::Material& material : made->materials) {
            if (material.nativeKind() == wem::NativeKind::M3 || resolved.empty()) {
                continue; // a block names its textures by path
            }
            wem::CommonMaterial& common = material.MutableCommon();
            for (u32 ordinal = 0; ordinal < common.ordinalCount(); ++ordinal) {
                wem::TextureInput* input = common.inputAt(ordinal);
                if (input != nullptr) {
                    if (const auto found = resolved.find(input->texture); found != resolved.end()) {
                        input->texture = found->second;
                    }
                }
            }
        }
        *into = std::move(*made);
        // A channel the copy dropped (a texture sequence now a video) leaves
        // the clips too, or a later channel reusing its id is keyed twice.
        std::vector<u32> dropped;
        for (const wem::AnimChannel& channel : document.models[m].animChannels.channels) {
            if (scratch.models[m].animChannels.find(channel.id) == nullptr) {
                dropped.push_back(channel.id);
            }
        }
        wem::EraseChannels(document, m, dropped);
        document.models[m].animChannels = std::move(scratch.models[m].animChannels);
    }
    crossing.restated = result.materialsRestated;
    crossing.ok = true;
    return crossing;
}

Wc3SetCrossing CrossMaterialsToWc3(wem::Document& document, wem::ProfileId profile, io::IContentProvider* provider,
                                   const std::filesystem::path& folder, wem::Diagnostics& diagnostics,
                                   bool textures) {
    Wc3SetCrossing crossing;
    if (!wem::IsWc3(profile) || !document.carries(profile) ||
        !(document.carries(wem::ProfileId::Sc2) || document.carries(wem::ProfileId::Heroes))) {
        crossing.error = "the document carries no Warcraft III set to cross from a StarCraft one";
        return crossing;
    }
    // The bake fills Reforged's set; Definitive's is the same set under its
    // other name.
    const bool hd = wem::IsWc3Hd(profile);
    const bool definitive = profile == wem::ProfileId::Wc3Definitive;
    if (definitive && document.carries(wem::ProfileId::Wc3Reforged)) {
        crossing.error = "the document carries Reforged beside Definitive";
        return crossing;
    }
    if (hd && textures && folder.empty()) {
        crossing.error = "the baked maps have no folder to go in";
        return crossing;
    }
    // In the export's order, each pass on the new set alone.
    CrossSc2LayerFades(document, diagnostics, profile);
    if (hd && !textures) {
        diagnostics.warn(wem::DiagCode::LossyKindConversion,
                         "the StarCraft II surface conversion needs to write textures; with them turned off the "
                         "set keeps no roughness, metalness or team colour");
    } else if (hd) {
        if (definitive) {
            wem::RenameProfile(document, wem::ProfileId::Wc3Definitive, wem::ProfileId::Wc3Reforged);
        }
        // The `.mdx` export's restatement of a StarCraft II normal map.
        constexpr tx::pbr::NormalRestatement kNormal{/*swapXY=*/false, /*invertY=*/false};
        const u32 shared = static_cast<u32>(document.textures.size());
        Sc2PbrBakeResult pbr = BakeSc2AsReforgedPbr(document, provider, kNormal, diagnostics);
        if (definitive) {
            wem::RenameProfile(document, wem::ProfileId::Wc3Reforged, wem::ProfileId::Wc3Definitive);
        }
        crossing.written = WriteBakedBeside(
            document, SeparateFromSource(document, profile, provider, shared, std::move(pbr.baked), "_hd"), folder, diagnostics);
    }
    LeaveOutSc2Displacement(document, diagnostics, profile);
    crossing.ok = true;
    return crossing;
}

} // namespace whiteout::flakes

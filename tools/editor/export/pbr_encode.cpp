// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "pbr_encode.h"

#include "color_math.h"
#include "export_text.h"
#include "pbr_surface.h"
#include "reflection_cube.h"
#include "source_game.h"
#include "texture_bakes.h"
#include "texture_rows.h"

#include "io/ow/ow_wem_maps.h"
#include "whiteout/flakes/content_provider.h"
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_paths.h"
#endif

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/pbr_bake.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
using Slot = wem::PbrSlot;
using Channel = wem::SurfaceChannel;

/// Warcraft III tests a cut-out's alpha at a fixed value in both its renderers.
constexpr f32 kWc3AlphaTest = 0.75f;
/// A cut-out that states no value of its own is tested here.
constexpr f32 kDefaultAlphaTest = 0.5f;
/// Reforged's shader reads a roughness as `0.9 g + 0.05`.
constexpr f32 kReforgedRoughScale = 0.9f, kReforgedRoughBias = 0.05f;
/// What StarCraft II's roughness-simulating materials scale their specular by
/// (kSimulatedRoughnessSpecularFactor, wc3_to_sc2_export.cpp).
constexpr f32 kSc2SpecularFactor = 2.0f;
/// Less occlusion than this anywhere is none.
constexpr f32 kNoOcclusion = 0.98f;
/// Less light than a byte's first step is none.
constexpr f32 kNoLight = 1.0f / 12.92f / 255.0f;

using Rgba = std::array<u8, 4>;

u8 Srgb(f32 linear) {
    return color::UnitToByte(color::LinearToSrgb(linear));
}
f32 Luminance(const Vector3f& c) {
    return color::Rec709Luminance(c.x, c.y, c.z);
}
f32 Peak(const Vector3f& c) {
    return std::max({c.x, c.y, c.z});
}

/// How a material meets what is behind it.
struct Coverage {
    bool keyed = false;   ///< Cut where its alpha is under @ref cut.
    bool covered = false; ///< Its alpha is read at all.
    f32 cut = 0.0f;
};

Coverage CoverageOf(const wem::CommonMaterial& common) {
    Coverage out;
    switch (common.blend) {
    case wem::BlendMode::AlphaKey:
    case wem::BlendMode::Transparent:
        out.keyed = out.covered = true;
        out.cut = common.alphaTestThreshold > 0.0f ? common.alphaTestThreshold : kDefaultAlphaTest;
        break;
    case wem::BlendMode::AlphaBlend:
    case wem::BlendMode::AdditiveAlpha:
    case wem::BlendMode::BlendAdd:
    case wem::BlendMode::PremultipliedAlpha:
        out.covered = true;
        break;
    default:
        break;
    }
    return out;
}

/// @p alpha with the value @p cut moved to the one Warcraft III tests at. The
/// bytes either side of the test are 191 and 192, so what is cut and what stays
/// each end on their own.
f32 Wc3Alpha(f32 alpha, const Coverage& coverage) {
    if (!coverage.keyed || coverage.cut >= 1.0f)
        return alpha;
    constexpr f32 kCut = 191.0f / 255.0f, kKept = 192.0f / 255.0f;
    static_assert(kCut < kWc3AlphaTest && kWc3AlphaTest < kKept);
    return alpha < coverage.cut
               ? alpha / coverage.cut * kCut
               : kKept + (alpha - coverage.cut) / (1.0f - coverage.cut) * (1.0f - kKept);
}

bool IsD2r(const wem::Document& document) {
#if WDX_ENABLE_D2R
    return std::any_of(document.textures.begin(), document.textures.end(),
                       [](const wem::TextureRef& ref) { return io::D2rIsCascPath(ref.path); });
#else
    (void)document;
    return false;
#endif
}

/// Whether Reforged's writer would lose any of @p body's maps or factors as
/// they stand: it takes one packed map, and no factor but the emission's.
bool ReforgedNeedsMaps(const wem::PbrDeferredBody& body) {
    for (const Slot slot : {Slot::Roughness, Slot::Metallic, Slot::AmbientOcclusion})
        if (const wem::TextureInput* input = body.find(slot); input != nullptr && input->hasTexture())
            return true;
    return false;
}

/// The file name of @p document's texture @p index without what says it is a
/// colour, for the maps made from it to be named after.
std::string StemFor(const wem::Document& document, u32 index, std::string_view fallback) {
    if (index >= document.textures.size())
        return std::string(fallback);
    std::string stem = BakeStem(document, index);
    const std::string lower = export_text::Lower(stem);
    for (const std::string_view ending :
         {"_basecolor", "_base_color", "_albedo", "_diffuse", "_color", "_diff", "_alb", "_clr"})
        if (lower.size() > ending.size() && lower.ends_with(ending))
            return stem.substr(0, stem.size() - ending.size());
    return stem;
}

/// One target material's body, and what goes with it.
struct Encoded {
    wem::MaterialBody body;
    f32 alphaTest = 0.0f;
};

/// Writes the surfaces of one document for one target.
class Encoder {
public:
    Encoder(wem::Document& document, wem::ProfileId target, std::map<u32, BakedTexture>& baked, u32 cube)
        : document_(document), target_(target), baked_(baked), cube_(cube) {}

    Encoded Write(const PbrSurface& surface, const wem::CommonMaterial& common, const std::string& stem) {
        if (wem::IsWc3Hd(target_))
            return Reforged(surface, common, stem);
        if (target_ == wem::ProfileId::Wc3Classic)
            return Classic(surface, common, stem);
        return StarCraft(surface, common, stem);
    }

private:
    /// An image each texel of which is @p texel at its centre, made on several threads.
    template <typename Texel>
    static tx::Texture Picture(PbrSurface::Size size, Texel&& texel) {
        tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, size.width, size.height, 1);
        const std::span<u8> px = out.mipData(0);
        ForRowBands(size.height, RowBandsFor(size.height), [&](u32, u32 y0, u32 y1) {
            for (u32 y = y0; y < y1; ++y)
                for (u32 x = 0; x < size.width; ++x) {
                    const Rgba c = texel(Vector2f{(static_cast<f32>(x) + 0.5f) / static_cast<f32>(size.width),
                                                  (static_cast<f32>(y) + 0.5f) / static_cast<f32>(size.height)});
                    std::copy(c.begin(), c.end(), px.begin() + (static_cast<usize>(y) * size.width + x) * 4);
                }
        });
        return out;
    }

    /// @p texture under the coordinates every map of @p surface takes.
    static wem::TextureInput Input(const PbrSurface& surface, u32 texture) {
        wem::TextureInput input = surface.layout;
        input.texture = texture;
        return input;
    }

    u32 Add(const std::string& name, BakedTexture bake) {
        return AddBakedTexture(document_, baked_, name, std::move(bake));
    }

    /// The colour map, its alpha the coverage where the material reads one.
    u32 AddColor(const std::string& name, tx::Texture pixels, bool covered) {
        return Add(name, BakedTexture(std::move(pixels), covered ? tx::PixelFormat::BC3 : tx::PixelFormat::BC1,
                                      {tx::TextureKind::Diffuse,
                                       covered ? tx::TextureKind::TransparencyMask : tx::TextureKind::Unused, true}));
    }

    /// The surface's normal map as @p target_ packs it; materials of one share it.
    u32 Normal(const PbrSurface& surface) {
        const auto [it, fresh] = normals_.try_emplace(surface.normalRecipe, wem::kInvalidIndex);
        if (!fresh)
            return it->second;
        const bool starcraft = wem::IsStarCraft(target_);
        tx::Texture pixels = Picture(surface.normalSize, [&](Vector2f at) -> Rgba {
            const Vector2f n = surface.NormalAt(at);
            // StarCraft II keeps x in the alpha; its axes are the same.
            if (starcraft)
                return {255, color::UnitToByte(n.y), 0, color::UnitToByte(n.x)};
            const f32 x = n.x * 2.0f - 1.0f, y = n.y * 2.0f - 1.0f;
            const f32 z = std::sqrt(std::max(0.0f, 1.0f - x * x - y * y));
            return {color::UnitToByte(n.x), color::UnitToByte(n.y), color::UnitToByte(z * 0.5f + 0.5f), 255};
        });
        const std::string name = StemFor(document_, surface.named, "material") + "_normal";
        if (starcraft)
            return it->second = Add(name, BakedTexture::BoxFiltered(std::move(pixels), tx::PixelFormat::BC3));
        pixels.setKind(tx::TextureKind::Normal);
        return it->second = Add(name, BakedTexture::Declared(std::move(pixels), tx::PixelFormat::BC5));
    }

    /// What the surface gives off: its largest value, and the map of it over
    /// that when it is more than a map holds.
    struct Glow {
        u32 texture = wem::kInvalidIndex;
        f32 peak = 0.0f;
    };
    template <typename Weight>
    Glow Emissive(const PbrSurface& surface, const std::string& stem, f32 most, Weight&& weight) {
        Glow out;
        if (!surface.hasEmission)
            return out;
        const u32 bands = RowBandsFor(surface.emissiveSize.height);
        std::vector<f32> peaks(bands, 0.0f);
        const f32 across = static_cast<f32>(surface.emissiveSize.width);
        const f32 down = static_cast<f32>(surface.emissiveSize.height);
        ForRowBands(surface.emissiveSize.height, bands, [&](u32 band, u32 y0, u32 y1) {
            for (u32 y = y0; y < y1; ++y)
                for (u32 x = 0; x < surface.emissiveSize.width; ++x)
                    peaks[band] = std::max(peaks[band],
                                           Peak(surface.EmissionAt({(static_cast<f32>(x) + 0.5f) / across,
                                                                    (static_cast<f32>(y) + 0.5f) / down})));
        });
        out.peak = *std::max_element(peaks.begin(), peaks.end());
        if (out.peak < kNoLight)
            return Glow{};
        const f32 scale = 1.0f / std::clamp(out.peak, 1.0f, most);
        tx::Texture pixels = Picture(surface.emissiveSize, [&](Vector2f at) -> Rgba {
            const Vector3f light = surface.EmissionAt(at) * (scale * weight(at));
            return {Srgb(light.x), Srgb(light.y), Srgb(light.z), 255};
        });
        out.texture = Add(stem + "_emissive",
                          BakedTexture(std::move(pixels), tx::PixelFormat::BC1,
                                       {tx::TextureKind::Emissive, tx::TextureKind::Unused, true}));
        return out;
    }

    /// The colour an unlit surface shows: its own and what it gives off.
    static Vector3f Shown(const PbrSurface& surface, Vector2f at, const PbrTexel& t) {
        return surface.hasEmission ? t.albedo + surface.EmissionAt(at) : t.albedo;
    }

    Encoded Reforged(const PbrSurface& surface, const wem::CommonMaterial& common, const std::string& stem) {
        const Coverage coverage = CoverageOf(common);
        const auto alpha = [&](const PbrTexel& t) {
            return coverage.covered ? color::UnitToByte(Wc3Alpha(t.coverage, coverage)) : u8{255};
        };
        Encoded out;
        out.alphaTest = coverage.keyed ? kWc3AlphaTest : 0.0f;
        wem::PbrDeferredBody body;
        if (wem::hasFlag(common.flags, wem::MaterialFlags::Unlit)) {
            body.set(Slot::BaseColor,
                     Input(surface, AddColor(stem + "_diffuse", Picture(surface.size,
                                                                        [&](Vector2f at) -> Rgba {
                                                                            const PbrTexel t = surface.At(at);
                                                                            const Vector3f c = Shown(surface, at, t);
                                                                            return {Srgb(c.x), Srgb(c.y), Srgb(c.z),
                                                                                    alpha(t)};
                                                                        }),
                                             coverage.covered)));
            out.body = std::move(body);
            return out;
        }

        // F0 = m A and diffuse = (1 - m) A, both held in luminance. The albedo
        // is the diffuse's own colour over 1 - m; the more of the surface is
        // metal the more it is the reflectance's.
        const auto solve = [](const PbrTexel& t) {
            const f32 d = Luminance(t.diffuse), s = Luminance(t.f0);
            const f32 m = d + s > 1e-6f ? s / (d + s) : 0.0f;
            const Vector3f both = t.diffuse + t.f0;
            const Vector3f a = d > 1e-5f ? t.diffuse * ((d + s) / d) * (1.0f - m) + both * m : both;
            return std::pair{a, m};
        };
        body.set(Slot::BaseColor,
                 Input(surface, AddColor(stem + "_diffuse", Picture(surface.size,
                                                                    [&](Vector2f at) -> Rgba {
                                                                        const PbrTexel t = surface.At(at);
                                                                        const Vector3f a = solve(t).first;
                                                                        return {Srgb(a.x), Srgb(a.y), Srgb(a.z),
                                                                                alpha(t)};
                                                                    }),
                                         coverage.covered)));
        if (surface.hasNormal)
            body.set(Slot::Normal, Input(surface, Normal(surface)));
        tx::Texture orm = Picture(surface.size, [&](Vector2f at) -> Rgba {
            const PbrTexel t = surface.At(at);
            // The alpha is where team colour shows: nowhere.
            return {color::UnitToByte(t.occlusion),
                    color::UnitToByte((t.roughness - kReforgedRoughBias) / kReforgedRoughScale),
                    color::UnitToByte(solve(t).second), 0};
        });
        orm.setKind(tx::TextureKind::Multikind);
        orm.setChannelKind(tx::Channel::R, tx::TextureKind::AmbientOcclusion);
        orm.setChannelKind(tx::Channel::G, tx::TextureKind::Roughness);
        orm.setChannelKind(tx::Channel::B, tx::TextureKind::Metalness);
        orm.setChannelKind(tx::Channel::A, tx::TextureKind::AlphaMask);
        body.set(Slot::Orm,
                 Input(surface, Add(stem + "_orm", BakedTexture::Declared(std::move(orm), tx::PixelFormat::BC3))));
        const Glow glow = Emissive(surface, stem, 1e6f, [](Vector2f) { return 1.0f; });
        if (glow.texture != wem::kInvalidIndex) {
            body.set(Slot::Emissive, Input(surface, glow.texture));
            const f32 gain = std::max(glow.peak, 1.0f);
            body.emissiveFactor = {gain, gain, gain};
        }
        out.body = std::move(body);
        return out;
    }

    static wem::CompositeLayer Layer(wem::TextureInput input, Channel target, wem::CompositeOp op) {
        wem::CompositeLayer layer;
        layer.input = input;
        layer.target = target;
        layer.op = op;
        return layer;
    }

    Encoded StarCraft(const PbrSurface& surface, const wem::CommonMaterial& common, const std::string& stem) {
        using Op = wem::CompositeOp;
        const Coverage coverage = CoverageOf(common);
        const bool unlit = wem::hasFlag(common.flags, wem::MaterialFlags::Unlit);
        Encoded out;
        out.alphaTest = coverage.cut;
        wem::CompositeBody body;
        const auto alpha = [&](const PbrTexel& t) {
            return coverage.covered ? color::UnitToByte(t.coverage) : u8{255};
        };
        const u32 colour = AddColor(stem + "_diffuse", Picture(surface.size,
                                                               [&](Vector2f at) -> Rgba {
                                                                   const PbrTexel t = surface.At(at);
                                                                   // A metal with nothing to reflect would be
                                                                   // black: it is painted its own colour.
                                                                   const Vector3f c = unlit ? Shown(surface, at, t)
                                                                                      : cube_ != wem::kInvalidIndex
                                                                                          ? t.diffuse
                                                                                          : t.albedo;
                                                                   return {Srgb(c.x), Srgb(c.y), Srgb(c.z), alpha(t)};
                                                               }),
                                    coverage.covered);
        body.layers.push_back(Layer(Input(surface, colour), Channel::Color, Op::Set));
        const auto cover = [&] {
            if (coverage.covered)
                body.layers.push_back(Layer(Input(surface, colour), Channel::Coverage, Op::Set));
        };
        if (unlit) {
            cover();
            out.body = std::move(body);
            return out;
        }

        // The reflectance as the specular, the roughness as Simulate Roughness
        // reads it.
        const wem::TextureInput specular = Input(
            surface, Add(stem + "_specular", BakedTexture(Picture(surface.size,
                                                                  [&](Vector2f at) -> Rgba {
                                                                      const PbrTexel t = surface.At(at);
                                                                      return {Srgb(t.f0.x), Srgb(t.f0.y), Srgb(t.f0.z),
                                                                              color::UnitToByte(
                                                                                  tx::pbr::GlossFromRoughness(
                                                                                      t.roughness))};
                                                                  }),
                                                          tx::PixelFormat::BC3,
                                                          {tx::TextureKind::Specular, tx::TextureKind::Gloss, true})));
        const Sampled sampled = Sample(surface);
        body.specularExponent = tx::pbr::GlossCeilingExponent(sampled.roughness);
        body.specularFactor = {kSc2SpecularFactor, 0, 0, 1};
        body.simulateRoughness = true;
        body.layers.push_back(Layer(specular, Channel::Specular, Op::Set));
        body.layers.push_back(Layer(specular, Channel::Gloss, Op::Set));
        if (cube_ != wem::kInvalidIndex) {
            // The mask is read as plain numbers, so the specular's sRGB would
            // make a dielectric's 4 % a fifth. Scaled to its peak, or a block
            // of BC1 rounds that away; under the occlusion, which StarCraft II
            // keeps to the diffuse and both games lay on what they reflect.
            const f32 peak = std::max(sampled.reflectance, 1.0f / 255.0f);
            tx::Texture pixels = Picture(surface.size, [&](Vector2f at) -> Rgba {
                const PbrTexel t = surface.At(at);
                const Vector3f mask = t.f0 * (t.occlusion / peak);
                return {color::UnitToByte(mask.x), color::UnitToByte(mask.y), color::UnitToByte(mask.z), 255};
            });
            const u32 mask = Add(stem + "_reflection", BakedTexture(std::move(pixels), tx::PixelFormat::BC1,
                                                                    {tx::TextureKind::Specular,
                                                                     tx::TextureKind::Unused, false}));
            wem::TextureInput reflection;
            reflection.texture = cube_;
            reflection.mapping = wem::UVMappingMode::EnvCube;
            body.layers.push_back(Layer(reflection, Channel::Environment, Op::Add));
            body.layers.push_back(Layer(Input(surface, mask), Channel::Environment, Op::Modulate));
            body.environmentFactor = peak;
        }
        if (surface.hasNormal)
            body.layers.push_back(Layer(Input(surface, Normal(surface)), Channel::Normal, Op::Set));
        if (sampled.occlusion < kNoOcclusion) {
            tx::Texture pixels = Picture(surface.size, [&](Vector2f at) -> Rgba {
                const u8 o = color::UnitToByte(surface.At(at).occlusion);
                return {o, o, o, 255};
            });
            const u32 occlusion = Add(stem + "_ao", BakedTexture(std::move(pixels), tx::PixelFormat::BC1,
                                                                 {tx::TextureKind::AmbientOcclusion,
                                                                  tx::TextureKind::Unused, false}));
            body.layers.push_back(Layer(Input(surface, occlusion), Channel::AmbientOcclusion, Op::Set));
        }
        const Glow glow = Emissive(surface, stem, 1e6f, [](Vector2f) { return 1.0f; });
        if (glow.texture != wem::kInvalidIndex) {
            body.layers.push_back(Layer(Input(surface, glow.texture), Channel::Emissive, Op::Add));
            const f32 gain = std::max(glow.peak, 1.0f);
            body.emissiveFactor = {gain, gain, gain, 1.0f};
        }
        cover();
        out.body = std::move(body);
        return out;
    }

    Encoded Classic(const PbrSurface& surface, const wem::CommonMaterial& common, const std::string& stem) {
        using Op = wem::CompositeOp;
        const Coverage coverage = CoverageOf(common);
        const bool unlit = wem::hasFlag(common.flags, wem::MaterialFlags::Unlit);
        Encoded out;
        out.alphaTest = coverage.keyed ? kWc3AlphaTest : 0.0f;
        wem::CompositeBody body;
        const u32 colour = AddColor(
            stem, Picture(surface.size,
                          [&](Vector2f at) -> Rgba {
                              const PbrTexel t = surface.At(at);
                              const Vector3f c = unlit ? Shown(surface, at, t) : t.albedo * t.occlusion;
                              return {Srgb(c.x), Srgb(c.y), Srgb(c.z),
                                      coverage.covered ? color::UnitToByte(Wc3Alpha(t.coverage, coverage)) : u8{255}};
                          }),
            coverage.covered);
        body.layers.push_back(Layer(Input(surface, colour), Channel::Color, Op::Set));
        if (!unlit) {
            // The layer adds over whatever is there, so nothing of it may be
            // where the surface is not.
            const Glow glow = Emissive(surface, stem, 1.0f, [&](Vector2f at) {
                if (!coverage.covered)
                    return 1.0f;
                const f32 there = surface.At(at).coverage;
                return coverage.keyed ? (there >= coverage.cut ? 1.0f : 0.0f) : there;
            });
            if (glow.texture != wem::kInvalidIndex) {
                body.layers.push_back(Layer(Input(surface, glow.texture), Channel::Emissive, Op::Add));
                body.emissiveFactor = {1.0f, 1.0f, 1.0f, 1.0f};
            }
        }
        out.body = std::move(body);
        return out;
    }

    struct Sampled {
        f32 roughness = 1.0f; ///< The median, by how much each place reflects.
        f32 occlusion = 1.0f; ///< The darkest.
        f32 reflectance = 0.0f; ///< The highest channel, under the occlusion.
    };
    static Sampled Sample(const PbrSurface& surface) {
        constexpr u32 kAcross = 128;
        std::array<f64, 256> reflects{};
        f64 all = 0.0;
        Sampled out;
        for (u32 y = 0; y < kAcross; ++y)
            for (u32 x = 0; x < kAcross; ++x) {
                const PbrTexel t = surface.At({(static_cast<f32>(x) + 0.5f) / kAcross,
                                               (static_cast<f32>(y) + 0.5f) / kAcross});
                const f64 weight = Luminance(t.f0);
                reflects[color::UnitToByte(t.roughness)] += weight;
                all += weight;
                out.occlusion = std::min(out.occlusion, t.occlusion);
                out.reflectance = std::max(out.reflectance, std::max({t.f0.x, t.f0.y, t.f0.z}) * t.occlusion);
            }
        f64 under = 0.0;
        for (u32 i = 0; i < reflects.size(); ++i)
            if ((under += reflects[i]) * 2.0 >= all && all > 0.0) {
                out.roughness = static_cast<f32>(i) / 255.0f;
                break;
            }
        return out;
    }

    wem::Document& document_;
    wem::ProfileId target_;
    std::map<u32, BakedTexture>& baked_;
    u32 cube_;
    std::map<std::string, u32> normals_;
};

/// The materials @p set draws with its default look, each once.
std::set<u32> Drawn(const wem::ProfileMaterialSet& set) {
    std::set<u32> out;
    for (const wem::SlotBinding& binding : set.slotBindings)
        if (binding.bound(set.defaultLook) && binding.byLook[set.defaultLook] < set.materials.size())
            out.insert(binding.byLook[set.defaultLook]);
    return out;
}

/// Whether @p document's own set has materials @p target cannot take as they are.
bool HasSurfacesFor(const wem::Document& document, wem::ProfileId target) {
    if (!(wem::IsWc3(target) || wem::IsStarCraft(target)) || document.defaultProfile != wem::ProfileId::Generic ||
        IsD2r(document))
        return false;
    const bool ofGame = SourceGameOf(document) != SourceGame::Other;
    for (const wem::Model& model : document.models)
        if (const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic))
            for (const wem::Material& material : set->materials)
                if (const wem::PbrDeferredBody* body = material.Common().pbr())
                    // A packed map Reforged reads as it is keeps its author's pixels.
                    if (ofGame || !wem::IsWc3Hd(target) || ReforgedNeedsMaps(*body))
                        return true;
    return false;
}

/// The textures from @p first on that nothing of @p profile's set reads and no
/// bake fills, taken out: what the maps were made of.
void DropIntermediates(wem::Document& document, wem::ProfileId profile, u32 first,
                       std::map<u32, BakedTexture>& baked) {
    const auto inputs = [&](auto&& each) {
        for (wem::Model& model : document.models)
            if (wem::ProfileMaterialSet* set = model.setFor(profile))
                for (wem::Material& material : set->materials) {
                    wem::CommonMaterial& common = material.MutableCommon();
                    for (u32 ordinal = 0; ordinal < common.ordinalCount(); ++ordinal)
                        if (wem::TextureInput* input = common.inputAt(ordinal); input && input->hasTexture())
                            each(*input);
                }
    };
    std::set<u32> kept;
    inputs([&](const wem::TextureInput& input) { kept.insert(input.texture); });
    std::map<u32, u32> moved;
    std::map<u32, BakedTexture> own;
    u32 next = first;
    for (u32 t = first; t < document.textures.size(); ++t) {
        if (!kept.contains(t))
            continue;
        if (t != next)
            document.textures[next] = std::move(document.textures[t]);
        if (const auto found = baked.find(t); found != baked.end())
            own.emplace(next, std::move(found->second));
        moved.emplace(t, next++);
    }
    document.textures.resize(next);
    baked = std::move(own);
    inputs([&](wem::TextureInput& input) {
        if (const auto found = moved.find(input.texture); found != moved.end())
            input.texture = found->second;
    });
}

} // namespace

bool EncodesPbrSurfaces(const wem::Document& document, wem::ProfileId target) {
    return !document.carries(target) && HasSurfacesFor(document, target);
}

u32 EncodePbrSurfaces(wem::Document& document, io::IContentProvider* provider, wem::ProfileId target,
                      const PbrEncodeOptions& options, std::map<u32, BakedTexture>& baked,
                      wem::Diagnostics& diagnostics) {
    if (!HasSurfacesFor(document, target))
        return 0;
    const SourceGame game = SourceGameOf(document);

    // The game's own maps are what the source set goes on naming.
    std::vector<std::vector<wem::Material>> asWere;
    for (const wem::Model& model : document.models)
        if (const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic))
            asWere.push_back(set->materials);
    BakeOverwatchMaps(document, provider, baked,
                      {.reflectance = true,
                       .occlusionApart = true,
                       .rims = target == wem::ProfileId::Wc3Classic ? io::OwRestating::Rims::InColor
                                                                    : io::OwRestating::Rims::WithEdge,
                       .maxSize = options.maxTextureSize},
                      diagnostics);

    if (!document.carries(target)) {
        document.declare(target);
        wem::DeriveResult derived = wem::DeriveProfile(document, wem::ProfileId::Generic, target);
        if (!derived.ok) {
            diagnostics.append(derived.diagnostics);
            return 0;
        }
    }

    u32 cube = wem::kInvalidIndex;
    if (options.reflections && wem::IsStarCraft(target) && game != SourceGame::Other) {
        if (std::optional<BakedTexture> made = ReflectionCube(game, provider))
            cube = AddBakedTexture(document, baked,
                                   game == SourceGame::Overwatch ? "Overwatch_reflection" : "DiabloIV_reflection",
                                   std::move(*made));
        else
            diagnostics.warn(wem::DiagCode::TextureUnresolved,
                             "the game's reflection cube did not read; nothing reflects");
    }

    // How many materials still to be written read each bake.
    std::map<u32, u32> uses;
    const auto count = [&](const wem::Material& material, auto&& each) {
        if (const wem::PbrDeferredBody* body = material.Common().pbr()) {
            std::set<u32> once;
            for (const auto& [slot, input] : body->slots)
                if (input.hasTexture() && once.insert(input.texture).second)
                    each(input.texture);
        }
    };
    for (const wem::Model& model : document.models)
        if (const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic))
            for (const u32 material : Drawn(*set))
                count(set->materials[material], [&](u32 texture) { ++uses[texture]; });

    PbrSurfaceReader reader(document, provider, baked, options.maxTextureSize, diagnostics);
    Encoder encoder(document, target, baked, cube);
    std::map<std::string, Encoded> written;
    u32 made = 0;
    for (wem::Model& model : document.models) {
        const wem::ProfileMaterialSet* source = model.setFor(wem::ProfileId::Generic);
        wem::ProfileMaterialSet* into = model.setFor(target);
        if (source == nullptr || into == nullptr || into->materials.size() != source->materials.size())
            continue;
        for (const u32 m : Drawn(*source)) {
            const wem::Material& material = source->materials[m];
            if (material.Common().pbr() == nullptr)
                continue;
            const std::string recipe = reader.RecipeOf(material, m);
            auto found = written.find(recipe);
            if (found == written.end())
                if (const std::optional<PbrSurface> surface = reader.Read(model, *source, m))
                    found = written
                                .emplace(recipe, encoder.Write(*surface, material.Common(),
                                                               StemFor(document, surface->named,
                                                                       material.name.empty() ? "material"
                                                                                             : material.name)))
                                .first;
            count(material, [&](u32 texture) {
                if (--uses[texture] == 0)
                    baked.erase(texture);
            });
            if (found == written.end())
                continue;
            wem::CommonMaterial& common = into->materials[m].InitCommon();
            common.body = found->second.body;
            common.alphaTestThreshold = found->second.alphaTest;
            // A feature of one layer was of the source's: only what it did to
            // the colour has a place, the first of the new ones.
            std::erase_if(common.features, [](const wem::MaterialFeature& f) {
                return f.layer != wem::kWholeMaterial && f.layer != 0;
            });
            // Every map lies as the colour does, so every one moves with it.
            const std::vector<wem::MaterialFeature> given = common.features;
            for (const wem::MaterialFeature& f : given)
                if (f.layer == 0 && f.uvAnimation() != nullptr && common.composite() != nullptr)
                    for (u32 layer = 1; layer < common.ordinalCount(); ++layer)
                        if (const wem::TextureInput* input = common.inputAt(layer);
                            input && input->mapping != wem::UVMappingMode::EnvCube) {
                            wem::MaterialFeature too = f;
                            too.id = wem::NextFeatureId(common.features);
                            too.layer = layer;
                            common.features.push_back(std::move(too));
                        }
            // StarCraft II shades in the values its maps store.
            if (wem::IsStarCraft(target))
                for (wem::MaterialFeature& f : common.features)
                    if (wem::FresnelFeature* rim = f.fresnel(); rim && f.layer == wem::kWholeMaterial)
                        rim->color = {color::LinearToSrgb(rim->color.x), color::LinearToSrgb(rim->color.y),
                                      color::LinearToSrgb(rim->color.z)};
            ++made;
        }
    }

    usize next = 0;
    for (wem::Model& model : document.models)
        if (wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic))
            set->materials = std::move(asWere[next++]);
    diagnostics.info(wem::DiagCode::LossyKindConversion,
                     std::to_string(made) + " material(s) restated for " + wem::Profile(target).displayName +
                         ", with maps of at most " + std::to_string(options.maxTextureSize) + " pixels a side",
                     wem::ElementRef(wem::ElementKind::Document, 0), target);
    return made;
}

bool CrossPbrMaterials(wem::Document& document, wem::ProfileId profile, io::IContentProvider* provider,
                       const std::filesystem::path& folder, wem::Diagnostics& diagnostics) {
    if (folder.empty() || !document.carries(profile) || !HasSurfacesFor(document, profile))
        return false;
    const u32 first = static_cast<u32>(document.textures.size());
    std::map<u32, BakedTexture> baked;
    if (EncodePbrSurfaces(document, provider, profile, {}, baked, diagnostics) == 0)
        return false;
    // Each set has maps of its own, under names of its own.
    const char* suffix = wem::IsStarCraft(profile) ? "_sc2" : wem::IsWc3Hd(profile) ? "_hd" : "_sd";
    DropIntermediates(document, profile, first, baked);
    for (const auto& [index, map] : baked)
        document.textures[index].path += suffix;
    WriteBakedBeside(document, baked, folder, diagnostics);
    if (wem::IsStarCraft(profile))
        for (u32 m = 0; m < document.models.size(); ++m)
            wem::M3Converter{}.adoptNativeBlocks(document, m, profile, diagnostics);
    return true;
}

} // namespace whiteout::flakes

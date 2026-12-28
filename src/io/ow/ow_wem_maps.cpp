#include "io/ow/ow_wem_maps.h"

#include "io/ow/ow_color_work.h"
#include "io/ow/ow_map_image.h"
#include "io/ow/ow_material.h"
#include "io/ow/ow_texture.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/materials/features.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
using Kind = OwSurfaceDesc::Kind;
using ow_maps::Image;
using ow_maps::Look;
using ow_maps::Rgba;
using ow_maps::TableOf;
using ow_maps::ToLinear;
using ow_maps::ToSrgb;

// ow_material.slang's answers without a map, and the gloss it gives an eye.
constexpr f32 kNoMapReflectance = 0.5f;
constexpr f32 kNoMapGloss = 0.3f;
constexpr f32 kEyeGloss = 0.92f;

/// The light a rim's fresnel gives for a colour of 1: Overwatch lights the tint
/// as it does the rest of the surface, Warcraft III and StarCraft II show it as
/// it is. [my call, by eye]
constexpr f32 kRimLight = 0.5f;
/// A fresnel of less than this at the very edge is none.
constexpr f32 kNoEdge = 0.02f;

u8 Byte(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

/// The files one restatement reads. The last few stay: a material's maps are
/// made of the same ones.
class Files {
public:
    Files(IContentProvider& provider, u32 maxSize) : provider_(provider), maxSize_(maxSize) {}

    /// Null when it does not read.
    std::shared_ptr<const Image> Get(const std::string& path) {
        for (const auto& [name, image] : kept_)
            if (name == path)
                return image;
        std::shared_ptr<const Image> image;
        if (const auto bundle = OwReadTexture(provider_, path))
            if (auto texture = OwDecodeTexture(*bundle); texture && texture->width() != 0 && texture->height() != 0)
                image = std::make_shared<const Image>(std::move(*texture), maxSize_);
        if (kept_.size() == 8)
            kept_.erase(kept_.begin());
        kept_.emplace_back(path, image);
        return image;
    }

private:
    IContentProvider& provider_;
    u32 maxSize_;
    std::vector<std::pair<std::string, std::shared_ptr<const Image>>> kept_;
};

/// @p f gives each texel, called from several threads.
template <class F>
tx::Texture Fill(u32 width, u32 height, F f) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    u8* const texels = out.mipData(0).data();
    const u32 threads = std::clamp(std::thread::hardware_concurrency(), 1u, std::min(height, 8u));
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (u32 t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (u32 y = t; y < height; y += threads) {
                u8* to = texels + static_cast<usize>(y) * width * 4;
                for (u32 x = 0; x < width; ++x, to += 4) {
                    const Rgba v = f(x, y);
                    for (int c = 0; c < 4; ++c)
                        to[c] = Byte(v[c]);
                }
            }
        });
    for (std::thread& thread : pool)
        thread.join();
    return out;
}

/// ow_material.slang's reading of the packed map: how metallic a reflectance
/// is, what the rest reflects head-on, and the roughness of a gloss.
f32 MetalOf(f32 reflectance) {
    const f32 over = std::clamp(2.0f * reflectance - 1.0f, 0.0f, 1.0f);
    return over * over;
}
f32 DielectricOf(f32 reflectance) {
    return (0.02f + 0.06f * std::clamp(reflectance - 0.25f, 0.0f, 1.0f)) * std::clamp(4.0f * reflectance, 0.0f, 1.0f);
}
f32 RoughnessOf(f32 gloss) {
    return (1.0f - gloss) * 0.985f + 0.015f;
}
/// The usual packed map keeps its glossiness in two channels, or in one.
f32 GlossOf(const Rgba& packed) {
    return packed[2] > 0.0f ? (packed[1] + packed[2]) * 0.5f : packed[1];
}

/// A triangle that has its opacity on UVs of its own.
struct OpacityTriangle {
    std::array<Vector2f, 3> color, opacity;
};

/// @p channel of @p map, as @p triangles show it, over the base colour's UVs.
std::vector<f32> LaidOnColor(const Image& map, int channel, std::span<const OpacityTriangle> triangles, u32 w, u32 h) {
    std::vector<f32> out(static_cast<usize>(w) * h, -1.0f);
    const auto wrapped = [](i64 at, u32 size) { return static_cast<u32>(((at % size) + size) % size); };
    for (const OpacityTriangle& t : triangles) {
        const Vector2f a{t.color[0].x * w, t.color[0].y * h}, b{t.color[1].x * w, t.color[1].y * h},
            c{t.color[2].x * w, t.color[2].y * h};
        const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        const f32 left = std::floor(std::min({a.x, b.x, c.x})), right = std::ceil(std::max({a.x, b.x, c.x}));
        const f32 top = std::floor(std::min({a.y, b.y, c.y})), bottom = std::ceil(std::max({a.y, b.y, c.y}));
        if (area == 0.0f || !(right - left <= 2.0f * w) || !(bottom - top <= 2.0f * h))
            continue;
        for (i64 y = static_cast<i64>(top); y < static_cast<i64>(bottom); ++y)
            for (i64 x = static_cast<i64>(left); x < static_cast<i64>(right); ++x) {
                const f32 px = static_cast<f32>(x) + 0.5f - a.x, py = static_cast<f32>(y) + 0.5f - a.y;
                const f32 j = (px * (c.y - a.y) - py * (c.x - a.x)) / area;
                const f32 k = (py * (b.x - a.x) - px * (b.y - a.y)) / area;
                const f32 i = 1.0f - j - k;
                if (i < 0.0f || j < 0.0f || k < 0.0f)
                    continue;
                const Rgba s = map.at({t.opacity[0].x * i + t.opacity[1].x * j + t.opacity[2].x * k,
                                       t.opacity[0].y * i + t.opacity[1].y * j + t.opacity[2].y * k});
                // Where strands share a colour, the more solid one: no holes.
                f32& to = out[static_cast<usize>(wrapped(y, h)) * w + wrapped(x, w)];
                to = std::max(to, s[channel]);
            }
    }
    // The rest goes on from its nearest neighbour, for the mips.
    std::vector<u32> reached;
    for (u32 i = 0; i < out.size(); ++i)
        if (out[i] >= 0.0f)
            reached.push_back(i);
    if (reached.empty())
        std::fill(out.begin(), out.end(), 1.0f);
    for (usize n = 0; n < reached.size(); ++n) {
        const u32 x = reached[n] % w, y = reached[n] / w;
        const u32 around[4] = {y * w + (x + 1) % w, y * w + (x + w - 1) % w, (y + 1) % h * w + x, (y + h - 1) % h * w + x};
        for (const u32 next : around)
            if (out[next] < 0.0f) {
                out[next] = out[reached[n]];
                reached.push_back(next);
            }
    }
    return out;
}

/// A place on a material's surface, and how much surface it stands for.
struct SurfacePoint {
    Vector2f uv;
    f32 area = 0.0f;
};

/// What a material's marks and slots say it is made of; paths are empty for none.
struct Recipe {
    Kind kind = Kind::Standard;
    std::string base;
    std::string normal;
    std::string packed;
    bool league = false; ///< How @ref packed holds what it does: OwSurfaceDesc::Packing.
    std::string occlusion;    ///< On the base colour's UVs.
    bool baseAlphaIsOcclusion = false;
    std::string occlusionApart; ///< On UV set @ref occlusionSet instead.
    u32 occlusionSet = 0;
    std::string opacity;
    int opacityChannel = 0;
    std::span<const OpacityTriangle> opacityTriangles; ///< When it is on UVs of its own.
    std::string addedColor;
    std::string dye; ///< OwDyeText's.
    std::string dyeMask;
    std::array<OwSurfaceDesc::RimTint, 2> rim;
    std::string rimText; ///< OwRimText's.
    std::string rimMask;
    OwRestating::Rims rims = OwRestating::Rims::LeftOut;
    std::string workText; ///< OwColorWorkText's.
    OwColorWork work;
    std::string glowColorText;
    std::optional<Vector3f> glowColor;
    std::string glowMask;
    bool glowIsLinear = false;
    bool glowOnBaseUvs = true;
};

class Restater {
public:
    Restater(wem::Document& document, const OwRestating& restating, IContentProvider& provider, const OwPlaceMap& place,
             wem::Diagnostics& diagnostics)
        : document_(document), restating_(restating), files_(provider, restating.maxSize), place_(place),
          diagnostics_(diagnostics) {}

    /// @p triangles are the material's, when its opacity is on UVs of its own;
    /// @p points are over all of it, when it has rims and they are asked for.
    void Restate(wem::Material& material, const wem::NativeBag& marks, std::span<const OpacityTriangle> triangles,
                 std::span<const SurfacePoint> points) {
        wem::PbrDeferredBody* body = material.MutableCommon().pbr();
        if (!body)
            return;
        Recipe r = RecipeOf(*body, marks);
        r.opacityTriangles = triangles;
        const bool opaque = material.Common().blend == wem::BlendMode::Opaque;
        if (!r.rimMask.empty()) {
            rimmed_ += 1;
            // The overlay would hide what shows through.
            const bool solid = opaque || material.Common().blend == wem::BlendMode::AlphaKey;
            r.rims = restating_.rims == OwRestating::Rims::WithEdge && !solid ? OwRestating::Rims::InColor
                                                                              : restating_.rims;
        }
        if (r.rims == OwRestating::Rims::WithEdge)
            Edge(r, *body, points, material.MutableCommon().features);
        const auto input = [&](wem::PbrSlot slot) {
            const wem::TextureInput* own = body->find(slot);
            const wem::TextureInput* base = body->find(wem::PbrSlot::BaseColor);
            return own ? *own : base ? *base : wem::TextureInput{};
        };
        const auto bind = [&](wem::PbrSlot slot, u32 texture, bool srgb) {
            if (texture == wem::kInvalidIndex)
                return false;
            wem::TextureInput to = input(slot);
            to.texture = texture;
            to.colorSpace = srgb ? wem::ColorSpace::Srgb : wem::ColorSpace::Linear;
            body->set(slot, to);
            return true;
        };
        // Made before the base colour is bound anew: it is the game's they read.
        const wem::TextureInput* packed = body->find(wem::PbrSlot::Orm);
        const u32 orm = packed && r.packed.empty() ? wem::kInvalidIndex : Orm(r);
        const u32 glow = Glow(r, *body);
        const u32 apart = restating_.occlusionApart ? OcclusionApart(r) : wem::kInvalidIndex;
        unoccluded_ += !restating_.occlusionApart && !r.occlusionApart.empty() ? 1u : 0u;
        // The opacity where it is asked for, and no occlusion in its place. The
        // renderer does not look at an opaque map's alpha, so it can wait there.
        if (!r.base.empty() && (!r.opacity.empty() || !r.addedColor.empty() || !r.dye.empty() || r.work ||
                                r.rims != OwRestating::Rims::LeftOut ||
                                (r.baseAlphaIsOcclusion && !(opaque && restating_.forWc3))))
            bind(wem::PbrSlot::BaseColor, Base(r), true);
        // Warcraft III has no colour but a map's, and draws white without one.
        if (restating_.forWc3 && !body->find(wem::PbrSlot::BaseColor) &&
            bind(wem::PbrSlot::BaseColor, Flat(body->baseColorFactor), true))
            body->baseColorFactor = {1.0f, 1.0f, 1.0f, body->baseColorFactor.w};
        bind(wem::PbrSlot::Normal, Normal(r), false);
        if (bind(wem::PbrSlot::Orm, orm, false)) {
            body->roughnessFactor = body->metallicFactor = 1.0f;
        } else if (!r.packed.empty()) {
            // Its red is no occlusion and its blue no metal.
            std::erase_if(body->slots, [](const auto& entry) { return entry.first == wem::PbrSlot::Orm; });
            body->roughnessFactor = RoughnessOf(kNoMapGloss);
            body->metallicFactor = 0.0f;
        }
        bind(wem::PbrSlot::Emissive, glow, true);
        if (apart != wem::kInvalidIndex) {
            wem::TextureInput to;
            to.texture = apart;
            to.uvSet = r.occlusionSet;
            to.colorSpace = wem::ColorSpace::Linear;
            body->set(wem::PbrSlot::AmbientOcclusion, to);
        }
    }

    u32 placed() const {
        return placed_;
    }
    u32 rimmed() const {
        return rimmed_;
    }
    u32 unoccluded() const {
        return unoccluded_;
    }

private:
    std::string PathOf(const wem::PbrDeferredBody& body, wem::PbrSlot slot) const {
        const wem::TextureInput* input = body.find(slot);
        if (!input || input->texture >= document_.textures.size())
            return {};
        // One that is not the game's has been put there since, in the slot's terms.
        const std::string& path = document_.textures[input->texture].path;
        return OwIsTexturePath(path) ? path : std::string();
    }

    Recipe RecipeOf(const wem::PbrDeferredBody& body, const wem::NativeBag& marks) const {
        Recipe r;
        r.kind = static_cast<Kind>(marks.value(ow_marks::kKind));
        r.base = PathOf(body, wem::PbrSlot::BaseColor);
        r.normal = PathOf(body, wem::PbrSlot::Normal);
        r.packed = PathOf(body, wem::PbrSlot::Orm);
        r.league = marks.value(ow_marks::kPacking) == static_cast<i64>(OwSurfaceDesc::Packing::League);
        if (!r.base.empty()) {
            r.opacity = marks.text(ow_marks::kOpacity);
            if (r.opacity.empty() && marks.value(ow_marks::kOpacity) > 1) {
                r.opacity = r.base;
                r.opacityChannel = 3;
            }
            r.addedColor = marks.text(ow_marks::kAddedColor);
            r.dye = marks.text(ow_marks::kDye);
            r.dyeMask = r.dye.empty() ? std::string() : marks.text(ow_marks::kDyeMask);
            r.rimText = marks.text(ow_marks::kRim);
            r.rim = OwRimOfText(r.rimText);
            r.rimMask = r.rimText.empty() ? std::string() : marks.text(ow_marks::kRimMask);
            r.workText = marks.text(ow_marks::kWork);
            r.work = OwColorWorkOfText(r.workText);
        }
        if (const wem::NativeBag::Entry* occlusion = marks.find(ow_marks::kOcclusion)) {
            r.baseAlphaIsOcclusion = !r.base.empty() && occlusion->text.empty();
            // One laid out on another UV set does not go into a map of this one.
            (occlusion->value == 1 ? r.occlusion : r.occlusionApart) = occlusion->text.empty() ? r.base : occlusion->text;
            r.occlusionSet = static_cast<u32>(std::max<i64>(occlusion->value, 1) - 1);
        }
        if (marks.value(ow_marks::kGlowMask) != 0) {
            r.glowMask = PathOf(body, wem::PbrSlot::Emissive);
            r.glowIsLinear = marks.value(ow_marks::kGlowMask) == 2;
            const wem::TextureInput* emissive = body.find(wem::PbrSlot::Emissive);
            r.glowOnBaseUvs = !emissive || emissive->uvSet == 0;
            r.glowColorText = marks.text(ow_marks::kGlowColor);
            if (const OwSurfaceDesc::RimTint tint = OwRimOfText(r.glowColorText)[0]; tint.exponent > 0.0f)
                r.glowColor = tint.color;
        }
        return r;
    }

    /// The map @p recipe makes of @p from, placed once.
    u32 Place(OwMadeMap::Holds holds, const std::string& from, const char* suffix, std::string recipe,
              std::function<std::optional<tx::Texture>()> pixels) {
        recipe = std::string(suffix) + "|" + from + "|" + recipe;
        const auto [at, added] = made_.try_emplace(recipe, wem::kInvalidIndex);
        if (added) {
            OwMadeMap map;
            map.stem = std::filesystem::path(from).stem().string() + suffix;
            map.recipe = recipe;
            map.holds = holds;
            map.pixels = std::move(pixels);
            at->second = place_(map);
            if (at->second != wem::kInvalidIndex)
                ++placed_;
            else
                diagnostics_.warn(wem::DiagCode::TextureUnresolved, "no " + map.stem + " could be made of '" + from + "'");
        }
        return at->second;
    }

    /// A mask's three weights: the game reads it as the colour its format says.
    static Vector3f Weights(const Image& mask, const Rgba& texel) {
        const Rgba seen = ow_maps::Seen(mask, texel);
        return {seen[0], seen[1], seen[2]};
    }

    /// The rims' part no map holds, over what Base puts in the colour: both as
    /// one fresnel, each as strong as it is on the surface as a whole.
    void Edge(const Recipe& r, const wem::PbrDeferredBody& body, std::span<const SurfacePoint> points,
              std::vector<wem::MaterialFeature>& features) {
        const auto mask = files_.Get(r.rimMask);
        const auto packed = r.packed.empty() ? nullptr : files_.Get(r.packed);
        if (!mask || (!r.packed.empty() && !packed))
            return;
        const wem::TextureInput* base = body.find(wem::PbrSlot::BaseColor);
        const Vector2f scale = base ? Vector2f{base->uvTransform.m[0][0], base->uvTransform.m[1][1]} : Vector2f{1, 1};
        f64 area = 0.0;
        std::array<f64, 2> strong{};
        for (const SurfacePoint& point : points) {
            const Vector2f uv{point.uv.x * scale.x, point.uv.y * scale.y};
            const Vector3f there = Weights(*mask, mask->at(uv));
            const f32 gloss = packed ? GlossOf(packed->at(uv)) : kNoMapGloss;
            area += point.area;
            for (usize i = 0; i < r.rim.size(); ++i) {
                const OwRimParts parts = OwRimPartsOf(r.rim[i].exponent * gloss);
                const f32 weight = i == 0 ? there.x : there.y;
                strong[i] += point.area * std::clamp(weight * parts.edge / std::max(1.0f - parts.flat * weight, 1e-3f), 0.0f, 1.0f);
            }
        }
        if (area <= 0.0)
            return;
        // The second is laid over the first.
        const f32 over = static_cast<f32>(strong[1] / area), under = static_cast<f32>(strong[0] / area) * (1.0f - over);
        const f32 all = over + under;
        if (all < kNoEdge)
            return;
        const Vector3f color = (r.rim[0].color * under + r.rim[1].color * over) * (kRimLight / all);
        wem::MaterialFeature feature;
        feature.id = wem::NextFeatureId(features);
        feature.layer = wem::kWholeMaterial;
        wem::FresnelFeature fresnel;
        fresnel.color = color;
        fresnel.exponent = 2.0f;
        fresnel.outMax = all;
        feature.payload = fresnel;
        features.push_back(feature);
    }

    u32 Base(const Recipe& r) {
        const bool rims = r.rims != OwRestating::Rims::LeftOut;
        std::string recipe = r.opacity;
        for (const std::string* part : {&r.addedColor, &r.dye, &r.dyeMask, &r.workText})
            if (!part->empty())
                recipe += "|" + *part;
        if (!r.opacityTriangles.empty())
            recipe += "|laid" + std::to_string(std::hash<std::string_view>{}(
                                    {reinterpret_cast<const char*>(r.opacityTriangles.data()),
                                     r.opacityTriangles.size_bytes()}));
        if (rims)
            recipe += (r.rims == OwRestating::Rims::InColor ? "|rims" : "|rims' flat") + r.rimText + "|" + r.rimMask +
                      "|" + r.packed;
        return Place(OwMadeMap::Holds::Color, r.base, "_color", recipe, [&]() -> std::optional<tx::Texture> {
            const auto base = files_.Get(r.base);
            const auto opacity = r.opacity.empty() ? nullptr : files_.Get(r.opacity);
            const auto added = r.addedColor.empty() ? nullptr : files_.Get(r.addedColor);
            const auto dyeMask = r.dyeMask.empty() ? nullptr : files_.Get(r.dyeMask);
            const auto rimMask = rims ? files_.Get(r.rimMask) : nullptr;
            const auto packed = rimMask && !r.packed.empty() ? files_.Get(r.packed) : nullptr;
            const std::optional<OwColorWorker> worker = WorkerOf(r);
            if (!base || (!r.opacity.empty() && !opacity) || (!r.addedColor.empty() && !added) ||
                (!r.dyeMask.empty() && !dyeMask) || (rims && (!rimMask || (!r.packed.empty() && !packed))) ||
                (worker && !worker->ready()))
                return std::nullopt;
            static const std::vector<f32> kLinear = TableOf(ToLinear);
            static const std::vector<f32> kSrgb = TableOf(ToSrgb);
            const OwHairDesc hair = OwDyeOfText(r.dye);
            const u32 w = std::max({base->width(), opacity ? opacity->width() : 0, rimMask ? rimMask->width() : 0,
                                    worker ? worker->width() : 0});
            const u32 h = std::max({base->height(), opacity ? opacity->height() : 0, rimMask ? rimMask->height() : 0,
                                    worker ? worker->height() : 0});
            const std::vector<f32> laid =
                opacity && !r.opacityTriangles.empty()
                    ? LaidOnColor(*opacity, r.opacityChannel, r.opacityTriangles, w, h)
                    : std::vector<f32>();
            return Fill(w, h, [&](u32 x, u32 y) {
                Rgba v = base->at(x, y, w, h);
                const f32 alpha = v[3];
                v[3] = !laid.empty()            ? laid[static_cast<usize>(y) * w + x]
                       : opacity                ? opacity->at(x, y, w, h)[r.opacityChannel]
                       : r.baseAlphaIsOcclusion || r.work.does == OwColorWork::Does::Room ? 1.0f
                                                : v[3];
                if (!added && !rimMask && !worker && hair.dyeing == OwHairDesc::Dyeing::None)
                    return v;
                Vector3f c{Look(kLinear, v[0]), Look(kLinear, v[1]), Look(kLinear, v[2])};
                if (added) {
                    const Rgba more = added->at(x, y, w, h);
                    c = {c.x + Look(kLinear, more[0]), c.y + Look(kLinear, more[1]), c.z + Look(kLinear, more[2])};
                }
                c = OwDyedColor(hair, c, dyeMask ? Weights(*dyeMask, dyeMask->at(x, y, w, h)) : Vector3f{0, 0, 0});
                f32 gloss = packed ? GlossOf(packed->at(x, y, w, h)) : kNoMapGloss;
                if (worker) {
                    OwWorkedTexel texel{.color = c, .alpha = alpha, .gloss = gloss};
                    worker->Do(PlaceOf(x, y, w, h), texel);
                    c = texel.color;
                    gloss = texel.gloss;
                }
                if (rimMask) {
                    const Vector3f there = Weights(*rimMask, rimMask->at(x, y, w, h));
                    for (usize i = 0; i < r.rim.size(); ++i) {
                        const OwRimParts parts = OwRimPartsOf(r.rim[i].exponent * gloss);
                        const f32 seen = r.rims == OwRestating::Rims::InColor ? parts.mean : parts.flat;
                        c = c + (r.rim[i].color - c) * (seen * (i == 0 ? there.x : there.y));
                    }
                }
                return Rgba{Look(kSrgb, c.x), Look(kSrgb, c.y), Look(kSrgb, c.z), v[3]};
            });
        });
    }

    /// What does the work @p r has; nothing without any.
    std::optional<OwColorWorker> WorkerOf(const Recipe& r) {
        if (!r.work)
            return std::nullopt;
        return std::optional<OwColorWorker>(std::in_place, r.work, [&](const std::string& path) { return files_.Get(path); });
    }

    static Vector2f PlaceOf(u32 x, u32 y, u32 w, u32 h) {
        return {(static_cast<f32>(x) + 0.5f) / w, (static_cast<f32>(y) + 0.5f) / h};
    }

    /// @p linear, of the few colours a material without a map has.
    u32 Flat(const Vector4f& linear) {
        const Rgba colour{ToSrgb(linear.x), ToSrgb(linear.y), ToSrgb(linear.z), 1.0f};
        char named[32];
        std::snprintf(named, sizeof(named), "flat_%02x%02x%02x", static_cast<unsigned>(colour[0] * 255.0f + 0.5f),
                      static_cast<unsigned>(colour[1] * 255.0f + 0.5f), static_cast<unsigned>(colour[2] * 255.0f + 0.5f));
        return Place(OwMadeMap::Holds::Color, named, "_color", {},
                     [colour] { return Fill(4, 4, [&](u32, u32) { return colour; }); });
    }

    u32 Normal(const Recipe& r) {
        if (r.normal.empty())
            return wem::kInvalidIndex;
        return Place(OwMadeMap::Holds::Normal, r.normal, "_normal", {}, [&]() -> std::optional<tx::Texture> {
            const auto map = files_.Get(r.normal);
            if (!map)
                return std::nullopt;
            return Fill(map->width(), map->height(), [&](u32 x, u32 y) {
                const Rgba s = map->at(x, y, map->width(), map->height());
                const f32 flat = 2.0f / (1.0f + 31.875f * s[2]);
                const f32 px = (s[0] - 128.0f / 255.0f) * flat, py = (s[1] - 128.0f / 255.0f) * flat;
                const f32 z = 2.0f / (1.0f + px * px + py * py);
                return Rgba{px * z * 0.5f + 0.5f, py * z * 0.5f + 0.5f, (z - 1.0f) * 0.5f + 0.5f, 1.0f};
            });
        });
    }

    /// Unless the reflectance goes in the alpha, nothing does: Warcraft III has its
    /// team colour's mask there, and this viewer reads one in a glTF's it opens again.
    u32 Orm(const Recipe& r) {
        const std::string& from = r.packed.empty() ? r.occlusion : r.packed;
        const bool eye = r.kind == Kind::Eye;
        if (from.empty())
            return wem::kInvalidIndex;
        const std::string recipe = r.occlusion + (r.baseAlphaIsOcclusion ? "|a" : "|r") + (r.packed.empty() ? "|bare" : "") +
                                   (eye ? "|eye" : "") + (r.league ? "|league|" + r.base : "") + (r.work.shines() ? "|" + r.workText : "") +
                                   (restating_.reflectance ? "|reflectance" : "|squared metal");
        return Place(OwMadeMap::Holds::Orm, from, "_orm", recipe, [&, eye]() -> std::optional<tx::Texture> {
            const auto packed = r.packed.empty() ? nullptr : files_.Get(r.packed);
            const auto occlusion = r.occlusion.empty() ? nullptr : files_.Get(r.occlusion);
            if (!packed && !occlusion)
                return std::nullopt;
            // Its reflectance is with the colour.
            const auto base = r.league && !r.base.empty() ? files_.Get(r.base) : nullptr;
            const Image& size = packed ? *packed : *occlusion;
            const std::optional<OwColorWorker> worker = r.work.shines() ? WorkerOf(r) : std::nullopt;
            if (worker && !worker->ready())
                return std::nullopt;
            const u32 w = std::max(size.width(), worker ? worker->width() : 0);
            const u32 h = std::max(size.height(), worker ? worker->height() : 0);
            const int channel = r.baseAlphaIsOcclusion ? 3 : 0;
            return Fill(w, h, [&](u32 x, u32 y) {
                const Rgba p = packed ? packed->at(x, y, w, h) : Rgba{kNoMapReflectance, kNoMapGloss, 0, 0};
                f32 reflectance = p[0], gloss = eye ? kEyeGloss : GlossOf(p);
                f32 open = occlusion ? occlusion->at(x, y, w, h)[channel] : 1.0f;
                if (r.league) {
                    gloss = p[0];
                    open = (p[1] + p[2]) * 0.5f;
                    reflectance = base ? base->at(x, y, w, h)[3] : kNoMapReflectance;
                }
                if (worker) {
                    OwWorkedTexel texel{.reflectance = reflectance, .gloss = gloss};
                    worker->Do(PlaceOf(x, y, w, h), texel);
                    reflectance = std::clamp(texel.reflectance, 0.0f, 1.0f);
                    gloss = std::clamp(texel.gloss, 0.0f, 1.0f);
                }
                return Rgba{open, RoughnessOf(gloss), MetalOf(reflectance),
                            restating_.reflectance ? DielectricOf(reflectance) / kOwReflectanceRange : 0.0f};
            });
        });
    }

    u32 OcclusionApart(const Recipe& r) {
        if (r.occlusionApart.empty())
            return wem::kInvalidIndex;
        const int channel = r.baseAlphaIsOcclusion ? 3 : 0;
        return Place(OwMadeMap::Holds::Orm, r.occlusionApart, "_occlusion", channel == 3 ? "a" : "r",
                     [&, channel]() -> std::optional<tx::Texture> {
                         const auto map = files_.Get(r.occlusionApart);
                         if (!map)
                             return std::nullopt;
                         return Fill(map->width(), map->height(), [&](u32 x, u32 y) {
                             return Rgba{map->at(x, y, map->width(), map->height())[channel], 1.0f, 0.0f, 0.0f};
                         });
                     });
    }

    /// The light a mask lets out of the base colour. Laid out on other UVs, it
    /// scales the colour's mean, which goes to @p body's factor.
    u32 Glow(const Recipe& r, wem::PbrDeferredBody& body) {
        if (r.glowMask.empty())
            return wem::kInvalidIndex;
        static const std::vector<f32> kLinear = TableOf(ToLinear);
        static const std::vector<f32> kSrgb = TableOf(ToSrgb);
        static const std::vector<f32> kMask = TableOf([](f32 c) { return std::pow(c, 2.2f); });
        const bool over = r.glowOnBaseUvs && !r.base.empty();
        if (!over && r.glowColor)
            body.emissiveFactor = {body.emissiveFactor.x * r.glowColor->x, body.emissiveFactor.y * r.glowColor->y,
                                   body.emissiveFactor.z * r.glowColor->z};
        else if (!over && !r.base.empty())
            if (const auto base = files_.Get(r.base)) {
                Vector3f mean{0, 0, 0};
                const usize step = std::max<usize>(base->texels.size() / 4 / 65536, 1);
                f32 count = 0.0f;
                for (usize i = 0; i + 4 <= base->texels.size(); i += step * 4, count += 1.0f)
                    mean = {mean.x + Look(kLinear, base->texels[i] / 255.0f),
                            mean.y + Look(kLinear, base->texels[i + 1] / 255.0f),
                            mean.z + Look(kLinear, base->texels[i + 2] / 255.0f)};
                body.emissiveFactor = {body.emissiveFactor.x * mean.x / count, body.emissiveFactor.y * mean.y / count,
                                       body.emissiveFactor.z * mean.z / count};
            }
        return Place(OwMadeMap::Holds::Glow, r.glowMask, "_glow",
                     (over ? r.base + "|" + r.workText + "|" + r.glowColorText : "alone") +
                         std::string(r.glowIsLinear ? "|linear" : ""), [&, over]() -> std::optional<tx::Texture> {
            const auto mask = files_.Get(r.glowMask);
            const auto base = over ? files_.Get(r.base) : nullptr;
            const std::optional<OwColorWorker> worker = over ? WorkerOf(r) : std::nullopt;
            if (!mask || (over && !base) || (worker && !worker->ready()))
                return std::nullopt;
            const u32 w = std::max({mask->width(), base ? base->width() : 0, worker ? worker->width() : 0});
            const u32 h = std::max({mask->height(), base ? base->height() : 0, worker ? worker->height() : 0});
            return Fill(w, h, [&](u32 x, u32 y) {
                const f32 shown = mask->at(x, y, w, h)[0];
                f32 open = r.glowIsLinear ? shown : Look(kMask, shown);
                if (open <= 0.0f)
                    return Rgba{0, 0, 0, 1};
                Vector3f c{1.0f, 1.0f, 1.0f};
                if (base) {
                    const Rgba b = base->at(x, y, w, h);
                    c = {Look(kLinear, b[0]), Look(kLinear, b[1]), Look(kLinear, b[2])};
                    if (worker) {
                        OwWorkedTexel texel{.color = c, .alpha = b[3]};
                        worker->Do(PlaceOf(x, y, w, h), texel);
                        c = texel.color;
                        open *= texel.light;
                    }
                    if (r.glowColor)
                        c = c + (*r.glowColor - c) * std::clamp(open, 0.0f, 1.0f);
                }
                return Rgba{Look(kSrgb, c.x * open), Look(kSrgb, c.y * open), Look(kSrgb, c.z * open), 1.0f};
            });
        });
    }

    wem::Document& document_;
    OwRestating restating_;
    Files files_;
    const OwPlaceMap& place_;
    wem::Diagnostics& diagnostics_;
    std::map<std::string, u32> made_; ///< By recipe.
    u32 placed_ = 0;
    u32 rimmed_ = 0;     ///< Materials that have rims.
    u32 unoccluded_ = 0; ///< Whose occlusion is left out, laid out on another UV set.
};

/// Of each material slot of @p model, the triangles with an opacity on UVs of
/// their own.
std::map<u32, std::vector<OpacityTriangle>> OpacityTrianglesOf(const wem::Model& model) {
    namespace geom = wem::geom;
    std::map<u32, std::vector<OpacityTriangle>> out;
    for (const wem::Mesh& mesh : model.meshes) {
        std::set<i64> sets;
        const auto setOf = [&](u32 section) { return mesh.sections[section].native.value(ow_marks::kOpacity); };
        for (u32 s = 0; s < mesh.sections.size(); ++s)
            if (setOf(s) > 1)
                sets.insert(setOf(s));
        for (const i64 set : sets) {
            geom::RenderMeshDesc desc;
            desc.attributes = {{geom::names::uv(0), utils::AttributeClass::UV},
                               {geom::names::uv(static_cast<u32>(set - 1)), utils::AttributeClass::UV}};
            const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
            const auto& vertices = view.vertices;
            // Less when the mesh has lost the set.
            if (vertices.vertex_stride != 2 * sizeof(Vector2f))
                continue;
            for (const geom::RenderRange& range : view.ranges) {
                if (setOf(range.section) != set)
                    continue;
                std::vector<OpacityTriangle>& to = out[range.materialSlot];
                for (u32 i = 0; i + 2 < range.indexCount; i += 3) {
                    OpacityTriangle t;
                    for (u32 c = 0; c < 3; ++c) {
                        Vector2f uvs[2];
                        std::memcpy(uvs, vertices.data.data() + usize(view.indices[range.firstIndex + i + c]) * sizeof(uvs),
                                    sizeof(uvs));
                        t.color[c] = uvs[0];
                        t.opacity[c] = uvs[1];
                    }
                    to.push_back(t);
                }
            }
        }
    }
    return out;
}

/// The middle of every triangle of @p model by its material slot, of those with rims.
std::map<u32, std::vector<SurfacePoint>> RimmedPointsOf(const wem::Model& model) {
    namespace geom = wem::geom;
    std::map<u32, std::vector<SurfacePoint>> out;
    for (const wem::Mesh& mesh : model.meshes) {
        const auto rimmed = [](const wem::MeshSection& section) { return section.native.find(ow_marks::kRim) != nullptr; };
        if (std::none_of(mesh.sections.begin(), mesh.sections.end(), rimmed))
            continue;
        geom::RenderMeshDesc desc;
        desc.attributes = {{geom::names::kPosition, utils::AttributeClass::Position},
                           {geom::names::uv(0), utils::AttributeClass::UV}};
        const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
        struct Corner {
            Vector3f position;
            Vector2f uv;
        };
        if (view.vertices.vertex_stride != sizeof(Corner))
            continue;
        for (const geom::RenderRange& range : view.ranges) {
            if (!rimmed(mesh.sections[range.section]))
                continue;
            std::vector<SurfacePoint>& to = out[range.materialSlot];
            for (u32 i = 0; i + 2 < range.indexCount; i += 3) {
                Corner c[3];
                for (u32 k = 0; k < 3; ++k)
                    std::memcpy(&c[k], view.vertices.data.data() + usize(view.indices[range.firstIndex + i + k]) * sizeof(Corner),
                                sizeof(Corner));
                const Vector3f a = c[1].position - c[0].position, b = c[2].position - c[0].position;
                const Vector3f n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
                to.push_back({{(c[0].uv.x + c[1].uv.x + c[2].uv.x) / 3.0f, (c[0].uv.y + c[1].uv.y + c[2].uv.y) / 3.0f},
                              std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z)});
            }
        }
    }
    return out;
}

} // namespace

bool OwHasMarks(const wem::Document& document) {
    for (const wem::Model& model : document.models)
        for (const wem::Mesh& mesh : model.meshes)
            for (const wem::MeshSection& section : mesh.sections)
                if (section.native.find(ow_marks::kKind))
                    return true;
    return false;
}

u32 RestateOwMaps(wem::Document& document, wem::ProfileId profile, const OwRestating& restating,
                  IContentProvider* provider, const OwPlaceMap& place, wem::Diagnostics& diagnostics) {
    if (!provider || !OwHasMarks(document))
        return 0;
    Restater restater(document, restating, *provider, place, diagnostics);
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (!set)
            continue;
        const auto triangles = OpacityTrianglesOf(model);
        const auto points = restating.rims == OwRestating::Rims::WithEdge ? RimmedPointsOf(model)
                                                                          : std::map<u32, std::vector<SurfacePoint>>();
        std::set<u32> done;
        for (const wem::Mesh& mesh : model.meshes)
            for (const wem::MeshSection& section : mesh.sections) {
                if (!section.native.find(ow_marks::kKind) || section.materialSlot >= set->slotBindings.size() ||
                    !set->slotBindings[section.materialSlot].bound(set->defaultLook))
                    continue;
                const u32 material = set->slotBindings[section.materialSlot].byLook[set->defaultLook];
                if (material >= set->materials.size() || !done.insert(material).second)
                    continue;
                const auto own = triangles.find(section.materialSlot);
                const auto over = points.find(section.materialSlot);
                restater.Restate(set->materials[material], section.native,
                                 own != triangles.end() ? own->second : std::span<const OpacityTriangle>(),
                                 over != points.end() ? over->second : std::span<const SurfacePoint>());
            }
    }
    if (restater.unoccluded() != 0)
        diagnostics.info(wem::DiagCode::FeatureDropped,
                         std::to_string(restater.unoccluded()) +
                             " material(s) have their occlusion on a second UV set, which no slot beside a packed map holds");
    if (restater.rimmed() != 0)
        diagnostics.info(restating.rims == OwRestating::Rims::LeftOut ? wem::DiagCode::FeatureDropped
                                                                      : wem::DiagCode::LossyKindConversion,
                         std::to_string(restater.rimmed()) +
                             (restating.rims == OwRestating::Rims::LeftOut
                                  ? " material(s) turn to another colour at their edges, which is left out"
                              : restating.rims == OwRestating::Rims::InColor
                                  ? " material(s) turn to another colour at their edges: their own has its mean"
                                  : " material(s) turn to another colour at their edges: part of it is in their own, "
                                    "the rest one rim over the whole material"));
    return restater.placed();
}

} // namespace whiteout::flakes::io

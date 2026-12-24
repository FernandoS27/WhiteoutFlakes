#include "io/ow/ow_wem_maps.h"

#include "io/ow/ow_material.h"
#include "io/ow/ow_texture.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/render_view.h>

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
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
using Kind = OwSurfaceDesc::Kind;
using Rgba = std::array<f32, 4>; ///< As stored, 0..1.

// ow_standard.slang's answers without a map, and the gloss it gives an eye.
constexpr f32 kNoMapReflectance = 0.5f;
constexpr f32 kNoMapGloss = 0.3f;
constexpr f32 kEyeGloss = 0.92f;

f32 ToLinear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

f32 ToSrgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

/// @p f over 0..1 in steps a 16th of a byte's.
template <class F>
std::vector<f32> TableOf(F f) {
    std::vector<f32> out(4081);
    for (usize i = 0; i < out.size(); ++i)
        out[i] = f(static_cast<f32>(i) / 4080.0f);
    return out;
}

f32 Look(const std::vector<f32>& table, f32 at) {
    return table[static_cast<usize>(std::clamp(at, 0.0f, 1.0f) * 4080.0f + 0.5f)];
}

u8 Byte(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

/// A map's largest mip as RGBA8.
struct Image {
    tx::Texture texture;
    std::span<const u8> texels;

    explicit Image(tx::Texture&& from) : texture(std::move(from)) {
        texture.format(tx::PixelFormat::RGBA8);
        texels = std::as_const(texture).mipData(0);
    }
    u32 width() const {
        return texture.width();
    }
    u32 height() const {
        return texture.height();
    }
    const u8* texel(i64 x, i64 y) const {
        const i64 w = width(), h = height();
        return texels.data() + static_cast<usize>((((y % h) + h) % h) * w + ((x % w) + w) % w) * 4;
    }
    /// The map at texel (@p x, @p y) of an image @p w by @p h over the same UVs.
    Rgba at(u32 x, u32 y, u32 w, u32 h) const {
        Rgba out;
        if (w == width() && h == height()) {
            const u8* t = texels.data() + (static_cast<usize>(y) * w + x) * 4;
            for (int c = 0; c < 4; ++c)
                out[c] = t[c] / 255.0f;
            return out;
        }
        return at({(static_cast<f32>(x) + 0.5f) / w, (static_cast<f32>(y) + 0.5f) / h});
    }
    Rgba at(const Vector2f& uv) const {
        Rgba out;
        const f32 u = uv.x * width() - 0.5f, v = uv.y * height() - 0.5f;
        const f32 u0 = std::floor(u), v0 = std::floor(v);
        const i64 i = static_cast<i64>(u0), j = static_cast<i64>(v0);
        const u8 *a = texel(i, j), *b = texel(i + 1, j), *c0 = texel(i, j + 1), *d = texel(i + 1, j + 1);
        for (int c = 0; c < 4; ++c) {
            const f32 top = a[c] + (b[c] - a[c]) * (u - u0);
            const f32 bottom = c0[c] + (d[c] - c0[c]) * (u - u0);
            out[c] = (top + (bottom - top) * (v - v0)) / 255.0f;
        }
        return out;
    }
};

/// The files one restatement reads. The last few stay: a material's maps are
/// made of the same ones.
class Files {
public:
    explicit Files(IContentProvider& provider) : provider_(provider) {}

    /// Null when it does not read.
    std::shared_ptr<const Image> Get(const std::string& path) {
        for (const auto& [name, image] : kept_)
            if (name == path)
                return image;
        std::shared_ptr<const Image> image;
        if (const auto bundle = OwReadTexture(provider_, path))
            if (auto texture = OwDecodeTexture(*bundle); texture && texture->width() != 0 && texture->height() != 0)
                image = std::make_shared<const Image>(std::move(*texture));
        if (kept_.size() == 4)
            kept_.erase(kept_.begin());
        kept_.emplace_back(path, image);
        return image;
    }

private:
    IContentProvider& provider_;
    std::vector<std::pair<std::string, std::shared_ptr<const Image>>> kept_;
};

template <class F>
tx::Texture Fill(u32 width, u32 height, F f) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    u8* to = out.mipData(0).data();
    for (u32 y = 0; y < height; ++y)
        for (u32 x = 0; x < width; ++x, to += 4) {
            const Rgba v = f(x, y);
            for (int c = 0; c < 4; ++c)
                to[c] = Byte(v[c]);
        }
    return out;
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

/// What a material's marks and slots say it is made of; paths are empty for none.
struct Recipe {
    Kind kind = Kind::Standard;
    std::string base;
    std::string normal;
    std::string packed;
    std::string occlusion;    ///< On the base colour's UVs.
    bool baseAlphaIsOcclusion = false;
    std::string opacity;
    int opacityChannel = 0;
    std::span<const OpacityTriangle> opacityTriangles; ///< When it is on UVs of its own.
    std::string addedColor;
    std::string dye; ///< OwDyeText's.
    std::string dyeMask;
    std::string glowMask;
    bool glowOnBaseUvs = true;
};

class Restater {
public:
    Restater(wem::Document& document, bool forWc3, IContentProvider& provider, const OwPlaceMap& place,
             wem::Diagnostics& diagnostics)
        : document_(document), forWc3_(forWc3), files_(provider), place_(place),
          diagnostics_(diagnostics) {}

    /// @p triangles are the material's, when its opacity is on UVs of its own.
    void Restate(wem::Material& material, const wem::NativeBag& marks, std::span<const OpacityTriangle> triangles) {
        wem::PbrDeferredBody* body = material.MutableCommon().pbr();
        if (!body)
            return;
        Recipe r = RecipeOf(*body, marks);
        r.opacityTriangles = triangles;
        const bool opaque = material.Common().blend == wem::BlendMode::Opaque;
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
        // The opacity where it is asked for, and no occlusion in its place. The
        // renderer does not look at an opaque map's alpha, so it can wait there.
        if (!r.base.empty() && (!r.opacity.empty() || !r.addedColor.empty() || !r.dye.empty() ||
                                (r.baseAlphaIsOcclusion && !(opaque && forWc3_))))
            bind(wem::PbrSlot::BaseColor, Base(r), true);
        // Warcraft III has no colour but a map's, and draws white without one.
        if (forWc3_ && !body->find(wem::PbrSlot::BaseColor) &&
            bind(wem::PbrSlot::BaseColor, Flat(body->baseColorFactor), true))
            body->baseColorFactor = {1.0f, 1.0f, 1.0f, body->baseColorFactor.w};
        bind(wem::PbrSlot::Normal, Normal(r), false);
        if (bind(wem::PbrSlot::Orm, orm, false)) {
            body->roughnessFactor = body->metallicFactor = 1.0f;
        } else if (!r.packed.empty()) {
            // Its red is no occlusion and its blue no metal.
            std::erase_if(body->slots, [](const auto& entry) { return entry.first == wem::PbrSlot::Orm; });
            body->roughnessFactor = 1.0f - kNoMapGloss;
            body->metallicFactor = 0.0f;
        }
        bind(wem::PbrSlot::Emissive, glow, true);
    }

    u32 placed() const {
        return placed_;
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
        if (!r.base.empty()) {
            r.opacity = marks.text(ow_marks::kOpacity);
            if (r.opacity.empty() && marks.value(ow_marks::kOpacity) > 1) {
                r.opacity = r.base;
                r.opacityChannel = 3;
            }
            r.addedColor = marks.text(ow_marks::kAddedColor);
            r.dye = marks.text(ow_marks::kDye);
            r.dyeMask = r.dye.empty() ? std::string() : marks.text(ow_marks::kDyeMask);
        }
        if (const wem::NativeBag::Entry* occlusion = marks.find(ow_marks::kOcclusion)) {
            r.baseAlphaIsOcclusion = !r.base.empty() && occlusion->text.empty();
            // One laid out on another UV set does not go into a map of this one.
            if (occlusion->value == 1)
                r.occlusion = occlusion->text.empty() ? r.base : occlusion->text;
        }
        if (marks.value(ow_marks::kGlowMask) != 0) {
            r.glowMask = PathOf(body, wem::PbrSlot::Emissive);
            const wem::TextureInput* emissive = body.find(wem::PbrSlot::Emissive);
            r.glowOnBaseUvs = !emissive || emissive->uvSet == 0;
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

    u32 Base(const Recipe& r) {
        std::string recipe = r.opacity;
        for (const std::string* part : {&r.addedColor, &r.dye, &r.dyeMask})
            if (!part->empty())
                recipe += "|" + *part;
        if (!r.opacityTriangles.empty())
            recipe += "|laid" + std::to_string(std::hash<std::string_view>{}(
                                    {reinterpret_cast<const char*>(r.opacityTriangles.data()),
                                     r.opacityTriangles.size_bytes()}));
        return Place(OwMadeMap::Holds::Color, r.base, "_color", recipe, [&]() -> std::optional<tx::Texture> {
            const auto base = files_.Get(r.base);
            const auto opacity = r.opacity.empty() ? nullptr : files_.Get(r.opacity);
            const auto added = r.addedColor.empty() ? nullptr : files_.Get(r.addedColor);
            const auto dyeMask = r.dyeMask.empty() ? nullptr : files_.Get(r.dyeMask);
            if (!base || (!r.opacity.empty() && !opacity) || (!r.addedColor.empty() && !added) ||
                (!r.dyeMask.empty() && !dyeMask))
                return std::nullopt;
            static const std::vector<f32> kLinear = TableOf(ToLinear);
            static const std::vector<f32> kSrgb = TableOf(ToSrgb);
            const OwHairDesc hair = OwDyeOfText(r.dye);
            const u32 w = std::max(base->width(), opacity ? opacity->width() : 0);
            const u32 h = std::max(base->height(), opacity ? opacity->height() : 0);
            const std::vector<f32> laid =
                opacity && !r.opacityTriangles.empty()
                    ? LaidOnColor(*opacity, r.opacityChannel, r.opacityTriangles, w, h)
                    : std::vector<f32>();
            return Fill(w, h, [&](u32 x, u32 y) {
                Rgba v = base->at(x, y, w, h);
                v[3] = !laid.empty()            ? laid[static_cast<usize>(y) * w + x]
                       : opacity                ? opacity->at(x, y, w, h)[r.opacityChannel]
                       : r.baseAlphaIsOcclusion ? 1.0f
                                                : v[3];
                if (!added && hair.dyeing == OwHairDesc::Dyeing::None)
                    return v;
                Vector3f c{Look(kLinear, v[0]), Look(kLinear, v[1]), Look(kLinear, v[2])};
                if (added) {
                    const Rgba more = added->at(x, y, w, h);
                    c = {c.x + Look(kLinear, more[0]), c.y + Look(kLinear, more[1]), c.z + Look(kLinear, more[2])};
                }
                Vector3f mask{0, 0, 0};
                if (dyeMask) {
                    const Rgba m = dyeMask->at(x, y, w, h);
                    mask = dyeMask->texture.isSrgb()
                               ? Vector3f{Look(kLinear, m[0]), Look(kLinear, m[1]), Look(kLinear, m[2])}
                               : Vector3f{m[0], m[1], m[2]};
                }
                c = OwDyedColor(hair, c, mask);
                return Rgba{Look(kSrgb, c.x), Look(kSrgb, c.y), Look(kSrgb, c.z), v[3]};
            });
        });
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
        // Warcraft III's green runs down the image, the game's and glTF's up.
        const f32 up = forWc3_ ? -1.0f : 1.0f;
        return Place(OwMadeMap::Holds::Normal, r.normal, "_normal", forWc3_ ? "down" : "up", [&, up]() -> std::optional<tx::Texture> {
            const auto map = files_.Get(r.normal);
            if (!map)
                return std::nullopt;
            return Fill(map->width(), map->height(), [&](u32 x, u32 y) {
                const Rgba s = map->at(x, y, map->width(), map->height());
                const f32 flat = 2.0f / (1.0f + 31.875f * s[2]);
                const f32 px = (s[0] - 128.0f / 255.0f) * flat, py = (s[1] - 128.0f / 255.0f) * flat;
                const f32 z = 2.0f / (1.0f + px * px + py * py);
                return Rgba{px * z * 0.5f + 0.5f, py * z * up * 0.5f + 0.5f, (z - 1.0f) * 0.5f + 0.5f, 1.0f};
            });
        });
    }

    /// Nothing in the alpha, where Warcraft III has its team colour's mask, also for
    /// glTF: no reader of one looks there, but this viewer when it opens it again.
    u32 Orm(const Recipe& r) {
        const std::string& from = r.packed.empty() ? r.occlusion : r.packed;
        const bool eye = r.kind == Kind::Eye;
        if (from.empty())
            return wem::kInvalidIndex;
        const std::string recipe = r.occlusion + (r.baseAlphaIsOcclusion ? "|a" : "|r") + (r.packed.empty() ? "|bare" : "") +
                                   (eye ? "|eye" : "");
        return Place(OwMadeMap::Holds::Orm, from, "_orm", recipe, [&, eye]() -> std::optional<tx::Texture> {
            const auto packed = r.packed.empty() ? nullptr : files_.Get(r.packed);
            const auto occlusion = r.occlusion.empty() ? nullptr : files_.Get(r.occlusion);
            if (!packed && !occlusion)
                return std::nullopt;
            const Image& size = packed ? *packed : *occlusion;
            const u32 w = size.width(), h = size.height();
            const int channel = r.baseAlphaIsOcclusion ? 3 : 0;
            return Fill(w, h, [&](u32 x, u32 y) {
                const Rgba p = packed ? packed->at(x, y, w, h) : Rgba{kNoMapReflectance, kNoMapGloss, 0, 0};
                return Rgba{occlusion ? occlusion->at(x, y, w, h)[channel] : 1.0f, 1.0f - (eye ? kEyeGloss : p[1]),
                            p[0] * 2.0f - 1.0f, 0.0f};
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
        if (!over && !r.base.empty())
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
        return Place(OwMadeMap::Holds::Glow, r.glowMask, "_glow", over ? r.base : "alone", [&, over]() -> std::optional<tx::Texture> {
            const auto mask = files_.Get(r.glowMask);
            const auto base = over ? files_.Get(r.base) : nullptr;
            if (!mask || (over && !base))
                return std::nullopt;
            const u32 w = std::max(mask->width(), base ? base->width() : 0);
            const u32 h = std::max(mask->height(), base ? base->height() : 0);
            return Fill(w, h, [&](u32 x, u32 y) {
                const f32 open = Look(kMask, mask->at(x, y, w, h)[0]);
                const Rgba b = base && open > 0.0f ? base->at(x, y, w, h) : Rgba{1, 1, 1, 1};
                Rgba v{0, 0, 0, 1};
                if (open > 0.0f)
                    for (int c = 0; c < 3; ++c)
                        v[c] = Look(kSrgb, Look(kLinear, b[c]) * open);
                return v;
            });
        });
    }

    wem::Document& document_;
    bool forWc3_;
    Files files_;
    const OwPlaceMap& place_;
    wem::Diagnostics& diagnostics_;
    std::map<std::string, u32> made_; ///< By recipe.
    u32 placed_ = 0;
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

} // namespace

bool OwHasMarks(const wem::Document& document) {
    for (const wem::Model& model : document.models)
        for (const wem::Mesh& mesh : model.meshes)
            for (const wem::MeshSection& section : mesh.sections)
                if (section.native.find(ow_marks::kKind))
                    return true;
    return false;
}

u32 RestateOwMaps(wem::Document& document, wem::ProfileId profile, bool forWc3, IContentProvider* provider,
                  const OwPlaceMap& place, wem::Diagnostics& diagnostics) {
    if (!provider || !OwHasMarks(document))
        return 0;
    Restater restater(document, forWc3, *provider, place, diagnostics);
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (!set)
            continue;
        const auto triangles = OpacityTrianglesOf(model);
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
                restater.Restate(set->materials[material], section.native,
                                 own != triangles.end() ? own->second : std::span<const OpacityTriangle>());
            }
    }
    return restater.placed();
}

} // namespace whiteout::flakes::io

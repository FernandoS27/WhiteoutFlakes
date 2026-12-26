#include "io/d4/d4_wem_maps.h"

#include "io/d4/d4_texture.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/model_types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <thread>

namespace whiteout::flakes::io::d4_export {

namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;

f32 Saturate(f32 v) {
    return v >= 0.0f ? (v <= 1.0f ? v : 1.0f) : 0.0f;
}

f32 PowExp2(f32 base, f32 power) {
    return base > 0.0f ? std::exp2(std::log2(base) * power) : 0.0f;
}

Vector3f RgbToHsv(const Vector3f& c) {
    constexpr f32 kEpsilon = 1e-10f;
    const Vector4f p = c.y < c.z ? Vector4f{c.z, c.y, -1.0f, 0.6666667f} : Vector4f{c.y, c.z, 0.0f, -0.33333334f};
    const Vector4f q = c.x < p.x ? Vector4f{p.x, p.y, p.w, c.x} : Vector4f{c.x, p.y, p.z, p.x};
    const f32 chroma = q.x - std::min(q.w, q.y);
    return {std::fabs((q.w - q.y) / (6.0f * chroma + kEpsilon) + q.z), chroma / (q.x + kEpsilon), q.x};
}

Vector3f HsvToRgb(const Vector3f& hsv) {
    const f32 h = hsv.x * 6.0f;
    const auto channel = [&](f32 c) { return ((Saturate(c) - 1.0f) * hsv.y + 1.0f) * hsv.z; };
    return {channel(std::fabs(h - 3.0f) - 1.0f), channel(2.0f - std::fabs(h - 2.0f)),
            channel(2.0f - std::fabs(h - 4.0f))};
}

namespace {

const std::array<f32, 256>& SrgbToLinearTable() {
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            const f64 c = i / 255.0;
            t[i] = static_cast<f32>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
        }
        return t;
    }();
    return table;
}

u8 Unorm8(f32 v) {
    return static_cast<u8>(std::lround(Saturate(v) * 255.0f));
}

u8 LinearToSrgb8(f32 v) {
    const f64 c = Saturate(v);
    return Unorm8(static_cast<f32>(c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055));
}

} // namespace

Vector4f Sample(const Map8& map, Vector2f uv, bool clamp) {
    const f32 x = uv.x * static_cast<f32>(map.width) - 0.5f;
    const f32 y = uv.y * static_cast<f32>(map.height) - 0.5f;
    const f32 fx = std::floor(x), fy = std::floor(y);
    const f32 tx = x - fx, ty = y - fy;
    const auto wrap = [clamp](f32 i, u32 size) {
        if (clamp)
            return static_cast<usize>(std::clamp(i, 0.0f, static_cast<f32>(size - 1)));
        const i64 n = static_cast<i64>(i) % static_cast<i64>(size);
        return static_cast<usize>(n < 0 ? n + size : n);
    };
    const usize x0 = wrap(fx, map.width), x1 = wrap(fx + 1.0f, map.width);
    const usize y0 = wrap(fy, map.height), y1 = wrap(fy + 1.0f, map.height);
    const auto& lut = SrgbToLinearTable();
    const auto texel = [&](usize px, usize py, usize c) {
        const u8 byte = map.texels[(py * map.width + px) * 4 + c];
        return map.srgb && c < 3 ? lut[byte] : byte / 255.0f;
    };
    f32 out[4];
    for (usize c = 0; c < 4; ++c) {
        const f32 top = texel(x0, y0, c) + (texel(x1, y0, c) - texel(x0, y0, c)) * tx;
        const f32 bottom = texel(x0, y1, c) + (texel(x1, y1, c) - texel(x0, y1, c)) * tx;
        out[c] = top + (bottom - top) * ty;
    }
    return {out[0], out[1], out[2], out[3]};
}

tx::Texture MakeImage(u32 width, u32 height, bool srgb, const std::function<Vector4f(Vector2f)>& shade) {
    tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> px = image.mipData(0);
    const u32 threads = std::clamp(std::thread::hardware_concurrency(), 1u, std::min(height, 8u));
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (u32 t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (u32 y = t; y < height; y += threads)
                for (u32 x = 0; x < width; ++x) {
                    const Vector4f v = shade({(x + 0.5f) / width, (y + 0.5f) / height});
                    u8* p = &px[(static_cast<usize>(y) * width + x) * 4];
                    p[0] = srgb ? LinearToSrgb8(v.x) : Unorm8(v.x);
                    p[1] = srgb ? LinearToSrgb8(v.y) : Unorm8(v.y);
                    p[2] = srgb ? LinearToSrgb8(v.z) : Unorm8(v.z);
                    p[3] = Unorm8(v.w);
                }
        });
    for (std::thread& thread : pool)
        thread.join();
    if (srgb)
        image.setSrgb(true);
    return image;
}

namespace {

wem::Matrix3x2f UvOf(const d4p::D4MaterialData& data, u32 map) {
    wem::Matrix3x2f m;
    const Vector4f& r0 = data.uv[map * 2];
    const Vector4f& r1 = data.uv[map * 2 + 1];
    m.m[0][0] = r0.x, m.m[0][1] = r0.y, m.m[0][2] = r0.z;
    m.m[1][0] = r1.x, m.m[1][1] = r1.y, m.m[1][2] = r1.z;
    return m;
}

/// The dye region a mask value names, 1..8; 0 for none (d4_standard.slang).
u32 DyeRegion(f32 mask) {
    return mask > 0.0f ? (static_cast<u32>(mask * 255.0f) >> 5) + 1 : 0;
}

} // namespace

const Map8* MapCache::Get(const std::string& path) {
    if (provider_ == nullptr || path.empty())
        return nullptr;
    auto found = maps_.find(path);
    if (found == maps_.end())
        found = maps_.emplace(path, Read(path)).first;
    return found->second ? &*found->second : nullptr;
}

std::optional<Map8> MapCache::Read(const std::string& path) {
    const auto bundle = D4ReadTexture(*provider_, path);
    std::optional<tx::Texture> decoded = bundle ? D4DecodeTexture(*bundle) : std::nullopt;
    if (!decoded)
        return std::nullopt;
    Map8 map;
    map.srgb = decoded->isSrgb();
    decoded->format(tx::PixelFormat::RGBA8);
    map.width = decoded->width();
    map.height = decoded->height();
    if (map.width == 0 || map.height == 0)
        return std::nullopt;
    const std::span<const u8> texels = decoded->mipData(0);
    if (texels.size() < static_cast<usize>(map.width) * map.height * 4)
        return std::nullopt;
    map.texels.assign(texels.begin(), texels.begin() + static_cast<std::ptrdiff_t>(map.width) * map.height * 4);
    return map;
}

bool SameUv(const wem::Matrix3x2f& a, const wem::Matrix3x2f& b) {
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c)
            if (a.m[r][c] != b.m[r][c])
                return false;
    return true;
}

MapRef MapOf(const d4p::D4Surface& s, u32 map) {
    MapRef out;
    const i32 binding = s.data.binding[map >> 2][map & 3];
    if (binding >= 0 && static_cast<u32>(binding) < d4p::kD4Bindings)
        out.texture = s.textures[static_cast<usize>(binding)];
    out.uv = UvOf(s.data, map);
    out.absent = s.data.absent[map];
    return out;
}

const Map8* Composer::MapFor(const MapRef& ref) const {
    return ref.texture >= 0 && static_cast<usize>(ref.texture) < textures.size()
               ? maps.Get(textures[static_cast<usize>(ref.texture)].sharedKey)
               : nullptr;
}

Vector4f Composer::Read(const Map8* map, const MapRef& ref, Vector2f uv0) {
    return map ? Sample(*map, ApplyUv(ref.uv, uv0)) : ref.absent;
}

/// The game's G-buffer metal: three bits.
f32 QuantisedMetal(f32 metal) {
    return std::round(Saturate(metal * 1.2f) * 7.0f) / 7.0f;
}

// ---------------------------------------------------------------------------
// What each program does that no slot says
// ---------------------------------------------------------------------------

namespace {

bool Bound(const d4p::D4Surface& s, u32 map) {
    return MapOf(s, map).texture >= 0;
}

/// Whether a region of the actor's draws detail map @p k (0..2).
bool UsesDetail(const d4p::D4Surface& s, u32 k) {
    if (!Bound(s, d4p::kD4DyeMask))
        return false;
    for (const Vector4f& row : s.data.detail)
        for (const f32 which : {row.x, row.y, row.z, row.w})
            if (static_cast<u32>(std::max(which, 0.0f)) == k + 1)
                return true;
    return false;
}

f32 Lane(const Vector4f& v, u32 k) {
    return k == 0 ? v.x : k == 1 ? v.y : k == 2 ? v.z : v.w;
}

Vector3f Mix(const Vector3f& a, const Vector3f& b, f32 t) {
    return a + (b - a) * t;
}

Vector3f Rgb(const Vector4f& v) {
    return {v.x, v.y, v.z};
}

/// A two-channel map's direction.
Vector3f Direction(const Vector4f& stored) {
    const f32 x = stored.x * 2.0f - 1.0f, y = stored.y * 2.0f - 1.0f;
    return {x, y, std::sqrt(std::max(1.0f - x * x - y * y, 0.0f))};
}

Vector4f Stored(const Vector3f& direction) {
    const Vector3f n = direction.normalized();
    return {n.x * 0.5f + 0.5f, n.y * 0.5f + 0.5f, n.z * 0.5f + 0.5f, 1.0f};
}

struct MapSize {
    u32 width = 0, height = 0;
    void Fit(const Map8* map) {
        if (map) {
            width = std::max(width, map->width);
            height = std::max(height, map->height);
        }
    }
    bool none() const {
        return width == 0 || height == 0;
    }
};

/// A detail map tiles, so a map with it needs more texels than its base; not
/// more than this.
constexpr u32 kDetailedSize = 2048;

/// Texels for @p tiles of @p detail across a map of @p base.
u32 DetailedSide(u32 base, u32 detail, f32 tiles) {
    const u32 wanted = static_cast<u32>(std::min(static_cast<f32>(detail) * std::fabs(tiles), 65536.0f));
    u32 side = base;
    while (side < wanted && side < kDetailedSize)
        side *= 2;
    return side;
}

} // namespace

ComposeWants ActorComposes(const d4p::D4Surface& s, const d4p::D4ActorAppearance& dye) {
    const auto& v = s.data.v;
    ComposeWants out;
    const bool dyed = dye.On() && Bound(s, d4p::kD4DyeMask);
    const bool wet = v[3].w > 0.0f;
    out.glow = Bound(s, d4p::kD4EmissiveMask) && v[0].x > 0.0f && v[0].z > 0.0f;
    out.albedo = dyed || wet || (out.glow && v[0].y != 0.0f);
    out.orm = dyed || wet || v[0].w != 1.0f || v[5].w > 0.5f;
    for (u32 k = 0; k < 3; ++k) {
        if (!UsesDetail(s, k))
            continue;
        out.normal = out.normal || (Lane(v[3], k) != 0.0f && Bound(s, d4p::kD4DetailNormal1 + k));
        out.orm = out.orm || (Lane(v[4], k) != 0.0f && Bound(s, d4p::kD4DetailRough1 + k));
    }
    return out;
}

ComposeWants EnvironmentComposes(const d4p::D4Surface& s) {
    const auto& v = s.data.v;
    ComposeWants out;
    out.glow = Bound(s, d4p::kD4EmissiveMask) && v[0].x > 0.0f;
    out.albedo = v[1].x != 0.0f || v[1].y != 0.0f || v[1].z != 0.0f;
    out.orm = v[0].y != 0.5f || (v[2].y != 0.0f && Bound(s, d4p::kD4Ao));
    return out;
}

bool ReadsSecondUv(const d4p::D4Surface& s) {
    const auto& v = s.data.v;
    switch (s.family) {
    case d4p::D4Family::Actor:
        return v[6].x == 1.0f && Bound(s, d4p::kD4EmissiveMask);
    case d4p::D4Family::Environment:
        return v[2].y != 0.0f && Bound(s, d4p::kD4Ao);
    default:
        return s.family == d4p::D4Family::Layered;
    }
}

/// ActorGbuffer without the terms that depend on the view or the blood: the
/// dye and its roughness, the detail maps, the glow and its colour, the
/// wetness, the AO multiplier and the metal's three bits. Each map is read
/// through its own transform from the albedo's space, in which all are made.
ComposedMaps ComposeActor(const d4p::D4Surface& s, const d4p::D4ActorAppearance& dye, const Composer& composer,
                          const ComposeWants& wants, const UvRaster* raster) {
    struct Source {
        MapRef ref;
        const Map8* map = nullptr;
        Vector4f At(Vector2f uv) const {
            return Composer::Read(map, ref, uv);
        }
    };
    const auto source = [&](u32 map) {
        Source out{MapOf(s, map)};
        out.map = composer.MapFor(out.ref);
        return out;
    };
    const Source albedo = source(d4p::kD4Albedo), normal = source(d4p::kD4Normal);
    const Source rough = source(d4p::kD4Roughness), metal = source(d4p::kD4Metal), ao = source(d4p::kD4Ao);
    const Source mask = source(d4p::kD4DyeMask), ramp = source(d4p::kD4DyeRamp);
    const Source glowMask = source(d4p::kD4EmissiveMask), glowColor = source(d4p::kD4EmissiveColor);
    std::array<Source, 3> detail, detailRough;
    std::array<bool, 3> detailed{};
    for (u32 k = 0; k < 3; ++k) {
        detail[k] = source(d4p::kD4DetailNormal1 + k);
        detailRough[k] = source(d4p::kD4DetailRough1 + k);
        detailed[k] = UsesDetail(s, k);
    }
    const auto& v = s.data.v;
    const Vector4f v0 = v[0], v5 = v[5], v6 = v[6];
    const bool dyed = dye.On();
    const f32 wet = Saturate(v[3].w);
    const wem::Matrix3x2f toUv0 = InverseUv(albedo.ref.uv);
    wem::Matrix3x2f glowAgain; // The program applies slot 11's transform a second time.
    for (int r = 0; r < 2; ++r) {
        const Vector4f& row = s.data.emissiveUvPs[r];
        glowAgain.m[r][0] = row.x, glowAgain.m[r][1] = row.y, glowAgain.m[r][2] = row.z;
    }

    struct Texel {
        Vector3f albedo;
        f32 alpha = 1.0f;
        f32 roughness = 0.0f;
        f32 metal = 0.0f;
        f32 ao = 1.0f;
        f32 glow = 0.0f;
        u32 detail = 0; ///< 1..3
    };
    const auto regionOf = [&](Vector2f uv0) {
        return DyeRegion(mask.At(uv0).x);
    };
    const auto detailOf = [&](u32 region) {
        return region != 0 ? static_cast<u32>(std::max(Lane(s.data.detail[(region - 1) >> 2], (region - 1) & 3), 0.0f)) : 0u;
    };
    const auto shade = [&](Vector2f at) {
        const Vector2f uv0 = ApplyUv(toUv0, at);
        const Vector4f a = albedo.At(uv0);
        const f32 rgh = rough.At(uv0).x;
        const u32 region = regionOf(uv0);
        const Vector4f r = ramp.At(uv0);
        // The dye (v506, v641, v819..v886).
        const f32 rv = r.x;
        const f32 lo = ((rv - v5.x) * 0.5f) / (v5.y - v5.x);
        const f32 g = (((rv - v5.y) * 0.5f) / (v5.z - v5.y) + 0.5f - lo) * rv + lo;
        Vector3f col = Rgb(a);
        f32 roughness = rgh;
        if (dyed && region != 0) {
            const u32 k = region - 1;
            const Vector3f c0 = Rgb(dye.dye[k * 3]), c1 = Rgb(dye.dye[k * 3 + 1]), c2 = Rgb(dye.dye[k * 3 + 2]);
            const f32 t2 = g * 2.0f;
            col = g > 0.5f ? Mix(c1, c2, t2 - 1.0f) : Mix(c0, c1, t2);
            roughness = Saturate(Lane(dye.roughness[k >> 2], k & 3) + rgh);
        }
        const Vector3f base = Mix(Rgb(a), col, v5.w > 0.5f ? r.y : 1.0f);

        Texel t;
        t.detail = detailOf(region);
        if (t.detail >= 1 && t.detail <= 3)
            roughness = Saturate((detailRough[t.detail - 1].At(uv0).x * 2.0f - 1.0f) * Lane(v[4], t.detail - 1) + roughness);

        // The glow (v579..v1079), without the part the view turns up.
        Vector3f lit = base;
        if (glowMask.map || glowMask.ref.absent.x > 0.0f) {
            const f32 m = glowMask.At(v6.x == 1.0f && raster ? raster->At(at).uv1 : uv0).x;
            const f32 width = std::min(v6.z, v6.w);
            t.glow = v6.y > 0.5f ? Saturate(((width - v6.z) + m) / (width * 2.0f)) : m;
            // Laid around the bounds instead of by a UV, its colour is taken for the material's.
            const bool mapped = v[4].w == 1.0f && v[7].x != 1.0f;
            const Vector3f color = mapped ? Rgb(glowColor.map ? Sample(*glowColor.map, ApplyUv(glowAgain, ApplyUv(glowColor.ref.uv, uv0)))
                                                              : glowColor.ref.absent)
                                          : Rgb(s.data.color);
            lit = Mix(base, color, t.glow * v0.y);
        }
        const f32 m = v5.w > 0.5f ? r.z : metal.At(uv0).x;
        const f32 dark = (Saturate(0.8f - m * 0.24f) * -0.65f) * wet + 1.0f;
        t.albedo = lit * dark;
        t.alpha = a.w;
        t.roughness = (wet * (m * 0.084f - 0.28f) + 1.0f) * Saturate(roughness);
        t.metal = QuantisedMetal(m);
        t.ao = v0.w * ao.At(uv0).x;
        return t;
    };

    ComposedMaps out;
    // The albedo at its own size; the ORM at its largest input's.
    if (wants.albedo && albedo.map)
        out.albedo = MakeImage(albedo.map->width, albedo.map->height, true, [&](Vector2f at) {
            const Texel t = shade(at);
            return Vector4f{t.albedo.x, t.albedo.y, t.albedo.z, t.alpha};
        });
    if (wants.glow && glowMask.map) {
        MapSize size;
        size.Fit(glowMask.map);
        size.Fit(albedo.map);
        out.glowScale = v0.z * v0.x;
        out.glow = MakeImage(size.width, size.height, true, [&](Vector2f at) {
            const Texel t = shade(at);
            return Vector4f{t.albedo.x * t.glow, t.albedo.y * t.glow, t.albedo.z * t.glow, 1.0f};
        });
    }
    if (wants.orm) {
        MapSize size;
        for (const Source* map : {&rough, &metal, &ao})
            size.Fit(map->map);
        if (dyed) {
            size.Fit(mask.map);
            size.Fit(ramp.map);
        }
        if (!size.none())
            out.orm = MakeImage(size.width, size.height, false, [&](Vector2f at) {
                const Texel t = shade(at);
                return Vector4f{t.ao, t.roughness, t.metal, 0.0f};
            });
    }
    if (wants.normal && normal.map) {
        MapSize size;
        size.Fit(normal.map);
        for (u32 k = 0; k < 3; ++k)
            if (detailed[k] && detail[k].map) {
                size.width = DetailedSide(size.width, detail[k].map->width, detail[k].ref.uv.m[0][0]);
                size.height = DetailedSide(size.height, detail[k].map->height, detail[k].ref.uv.m[1][1]);
            }
        out.normal = MakeImage(size.width, size.height, false, [&](Vector2f at) {
            const Vector2f uv0 = ApplyUv(toUv0, at);
            const Vector3f n = Direction(normal.At(uv0));
            const u32 which = detailOf(regionOf(uv0));
            if (which < 1 || which > 3)
                return Stored(n);
            // One region has one detail map, so the three steps of v240..v333 are one.
            const Vector3f d = Direction(detail[which - 1].At(uv0));
            const f32 k = Lane(v[3], which - 1);
            return Stored({n.x * d.z + k * d.x * n.z, n.y * d.z + k * d.y * n.z, n.z * d.z});
        });
    }
    return out;
}

/// EnvironmentGbuffer without the world's dye: the tint, the HSV adjust and the
/// brightness, the roughness lerp, the metal's three bits and the glow, in the
/// albedo's space.
ComposedMaps ComposeEnvironment(const d4p::D4Surface& s, const Composer& composer, const ComposeWants& wants,
                                const UvRaster* raster) {
    const MapRef albedo = MapOf(s, d4p::kD4Albedo);
    MapRef rough = MapOf(s, d4p::kD4Roughness);
    MapRef metal = MapOf(s, d4p::kD4Metal);
    MapRef ao = MapOf(s, d4p::kD4Ao);
    const MapRef glow = MapOf(s, d4p::kD4EmissiveMask);
    // Roughness and metal read at the albedo's UV (uvT), AO too unless it takes
    // the second set (Override AO UV Set), by the albedo's transform or its own.
    const f32 aoSet = s.data.v[2].y;
    rough.uv = albedo.uv;
    metal.uv = albedo.uv;
    if (aoSet != 2.0f)
        ao.uv = albedo.uv;
    const Map8* albedoMap = composer.MapFor(albedo);
    const Map8* roughMap = composer.MapFor(rough);
    const Map8* metalMap = composer.MapFor(metal);
    const Map8* aoMap = aoSet == 0.0f || raster ? composer.MapFor(ao) : nullptr;
    const Map8* glowMap = composer.MapFor(glow);
    const Vector4f v0 = s.data.v[0], v1 = s.data.v[1];
    const wem::Matrix3x2f toUv0 = InverseUv(albedo.uv);

    const auto colorAt = [&](Vector2f uv0) {
        const Vector4f a = Composer::Read(albedoMap, albedo, uv0);
        const Vector3f tinted{a.x * s.data.color.x, a.y * s.data.color.y, a.z * s.data.color.z};
        const Vector3f hsv = RgbToHsv(tinted);
        const f32 hue = v1.x + hsv.x;
        const Vector3f adjusted = HsvToRgb({hue - std::floor(hue), Saturate(v1.y + hsv.y), Saturate(hsv.z + v1.z)});
        // The tint is the adjustment's: where the mask is off there is neither.
        const Vector3f c = Mix(Rgb(a), adjusted, (a.w - 1.0f) * v1.w + 1.0f) * v0.z;
        return Vector4f{Saturate(c.x), Saturate(c.y), Saturate(c.z), a.w};
    };

    ComposedMaps out;
    if (wants.albedo && albedoMap)
        out.albedo = MakeImage(albedoMap->width, albedoMap->height, true,
                               [&](Vector2f at) { return colorAt(ApplyUv(toUv0, at)); });
    if (wants.glow && glowMap) {
        MapSize size;
        size.Fit(glowMap);
        size.Fit(albedoMap);
        out.glowScale = v0.x;
        out.glow = MakeImage(size.width, size.height, true, [&](Vector2f at) {
            const Vector2f uv0 = ApplyUv(toUv0, at);
            const Vector4f c = colorAt(uv0);
            const f32 g = Composer::Read(glowMap, glow, uv0).x;
            return Vector4f{c.x * g, c.y * g, c.z * g, 1.0f};
        });
    }
    MapSize size;
    for (const Map8* map : {roughMap, metalMap, aoMap})
        size.Fit(map);
    if (wants.orm && !size.none()) {
        const f32 l2 = v0.y * 2.0f;
        out.orm = MakeImage(size.width, size.height, false, [&](Vector2f at) {
            const Vector2f uv0 = ApplyUv(toUv0, at);
            const f32 rgh = Composer::Read(roughMap, rough, uv0).x;
            const f32 rt = rgh * Saturate(l2);
            const f32 open = aoMap ? Composer::Read(aoMap, ao, aoSet != 0.0f ? raster->At(at).uv1 : uv0).x : 1.0f;
            return Vector4f{open, Saturate(l2 - 1.0f) * (1.0f - rt) + rt,
                            QuantisedMetal(Composer::Read(metalMap, metal, uv0).x), 0.0f};
        });
    }
    return out;
}

// ---------------------------------------------------------------------------
// Layered (d4_layered.slang)
// ---------------------------------------------------------------------------

namespace {

/// d4_layered.slang's maps.
enum LayeredMap : u32 {
    kLBase,
    kLNormal,
    kL1Rough,
    kL1Metal,
    kL1Albedo,
    kL1Normal,
    kL2Albedo,
    kL2Normal,
    kL2Rough,
    kLMask,
    kLPaint,
    kLMaps,
};

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

} // namespace

ComposedMaps ComposeLayered(const d4p::D4Surface& s, const Composer& composer, const UvRaster& raster) {
    std::array<MapRef, kLMaps> refs;
    std::array<const Map8*, kLMaps> maps{};
    for (u32 k = 0; k < kLMaps; ++k) {
        refs[k] = MapOf(s, k);
        maps[k] = composer.MapFor(refs[k]);
    }
    // The program's CBMaterial row r: scalars from row 10, vectors from row 36.
    const auto cb = [&](int r) -> const Vector4f& { return s.data.v[r < 36 ? r - 10 : r - 17]; };
    const auto read = [&](u32 k, Vector2f uv) { return maps[k] ? Sample(*maps[k], uv) : refs[k].absent; };
    const auto smooth = [](f32 t) { return t * t * (3.0f - 2.0f * t); };
    const auto layerUv = [&](f32 which, u32 k, const UvCorner& at, Vector2f uv0, f32 u, f32 v, f32 tiles) {
        const Vector2f uv = which == 0.0f   ? ApplyUv(refs[k].uv, uv0)
                            : which == 1.0f ? ApplyUv(refs[k].uv, at.uv1)
                                            : Vector2f{0.0f, 0.0f};
        return Vector2f{uv.x * u * tiles, uv.y * v * tiles};
    };

    struct Texel {
        Vector3f albedo, normal;
        f32 roughness = 0.0f, metal = 0.0f, ao = 1.0f;
    };
    const auto shade = [&](Vector2f uv0) {
        const UvCorner at = raster.At(uv0);
        const Vector3f N = at.normal, T{at.tangent.x, at.tangent.y, at.tangent.z};
        const Vector3f B = Vector3f{N.y * T.z - N.z * T.y, N.z * T.x - N.x * T.z, N.x * T.y - N.y * T.x} * at.tangent.w;
        const Vector2f uvL1 = layerUv(cb(16).z, kL1Albedo, at, uv0, cb(19).x, cb(19).y, cb(11).w);
        const Vector2f uvL2 = layerUv(cb(20).z, kL2Albedo, at, uv0, cb(19).z, cb(19).w, cb(12).x);

        const f32 paint = read(kLPaint, {uv0.x * cb(10).z, uv0.y * cb(10).z}).x;
        const Vector4f mask = read(kLMask, uv0);
        const f32 m87 = Saturate((mask.x - 0.5f) * 2.0f);
        const f32 vD = cb(22).y > 0.5f ? smooth(m87) * ((paint * 2.0f - 1.0f) * cb(10).y) + uv0.y : uv0.y;
        const Vector3f nb = Direction(read(kLNormal, {uv0.x, vD}));
        const Vector4f alb2 = read(kL2Albedo, uvL2);
        const Vector3f alb1 = Rgb(read(kL1Albedo, uvL1));
        const Vector3f n1 = Direction(read(kL1Normal, uvL1)), n2 = Direction(read(kL2Normal, uvL2));
        const f32 r1 = read(kL1Rough, uvL1).x, r2 = read(kL2Rough, uvL2).x;

        // Layer 2's share, by the base normal's direction and by height (v309).
        const Vector3f nbW = N * nb.z + B * nb.y + T * nb.x;
        const f32 h2 = alb2.w * cb(12).w;
        const f32 toward = Saturate((Saturate(Dot(Rgb(cb(40)), nbW)) + cb(12).y) * 2.0f);
        const f32 height = Saturate(cb(13).x * (h2 * -2.0f + 1.0f) + h2);
        const f32 mask1B = cb(18).w * ((mask.z - 1.0f) + std::floor(cb(24).x) * (mask.z * -2.0f + 1.0f)) + 1.0f;
        const f32 w = Saturate(Saturate(toward - height) * cb(12).z) * mask1B;

        // The layers' normals over the base (v324..v342).
        const f32 over = cb(17).z;
        const Vector3f nt = Vector3f{((n1.x + nb.x) + w * (n2.x - n1.x)) - over * nb.x,
                                     ((n1.y + nb.y) + w * (n2.y - n1.y)) - over * nb.y,
                                     (((n1.z - nb.z) + w * (n2.z - n1.z)) * over) + nb.z}
                                .normalized();
        const Vector3f nW = N * nt.z + B * nt.y + T * nt.x;

        // Edge and cavity colours, then the directional one (v425..v532).
        const f32 edgeW = smooth(Saturate((mask.x - cb(14).x) / (cb(13).y - cb(14).x))) * cb(16).w;
        const f32 cavW = smooth(Saturate(((1.0f - mask.x) - cb(13).w) / (cb(13).z - cb(13).w))) * cb(17).x;
        const Vector3f layered = Mix(alb1, Rgb(alb2), w);
        const Vector3f withCavity = Mix(Mix(layered, Rgb(cb(37)), edgeW), Rgb(cb(38)), cavW);
        Vector3f colored = withCavity;
        if (cb(23).z > 0.5f) {
            const f32 facing = Saturate((Saturate(Dot({cb(20).w, cb(21).x, cb(21).y}, nW)) + cb(10).w) * 2.0f);
            colored = Mix(withCavity, Rgb(cb(36)), Saturate(PowExp2(facing, cb(11).x)) * cb(11).y);
        }
        colored = {Saturate(colored.x), Saturate(colored.y), Saturate(colored.z)};

        // Tint and the HSV adjust, from the untinted colour (v617..v748).
        const Vector3f hsv = RgbToHsv({colored.x * cb(39).x, colored.y * cb(39).y, colored.z * cb(39).z});
        const f32 hue = cb(18).x + hsv.x;
        const Vector3f adjusted =
            HsvToRgb({hue - std::floor(hue), Saturate(cb(18).y + hsv.y), Saturate(hsv.z + cb(18).z)});
        const f32 hsvMask = (read(kLBase, ApplyUv(refs[kLBase].uv, uv0)).w - 1.0f) * cb(28).y + 1.0f;

        // Roughness: edge and cavity terms over the layers' (v564..v774).
        const f32 eR1 = Saturate((mask.x - cb(15).x) / (cb(14).w - cb(15).x));
        const f32 eR = Saturate((mask.x - cb(14).y) / (cb(14).z - cb(14).y));
        const f32 cavR = Saturate((((2.0f - mask.y) - smooth(Saturate(mask.x * 2.0f))) - cb(16).x) / (cb(15).w - cb(16).x));
        const f32 edgeRough =
            Saturate(Saturate(smooth(eR) * cb(15).y + smooth(eR1) * cb(15).z) + smooth(cavR) * cb(16).y);
        const f32 layerRough = cb(11).z * (w * (r2 - r1) + r1);
        const f32 l2 = cb(20).x * 2.0f;
        const f32 rt = Saturate(l2) * ((Saturate(edgeRough + layerRough) - layerRough) * edgeRough + layerRough);
        const f32 metalSrc = cb(17).y > 0.5f ? read(kL1Metal, uvL1).x : cb(10).x;

        Texel t;
        t.albedo = Mix(colored, adjusted, hsvMask) * cb(20).y;
        t.normal = nt;
        t.roughness = Saturate(l2 - 1.0f) * (1.0f - rt) + rt;
        t.metal = QuantisedMetal(Saturate((mask.x < cb(22).w ? 0.0f : 1.0f) + (1.0f - cb(22).z * w) * metalSrc));
        t.ao = Saturate(cb(17).w * (mask.y - 1.0f) + 1.0f);
        return t;
    };

    // The base maps' size, and more for layers that tile over it.
    MapSize size;
    size.Fit(maps[kLNormal]);
    size.Fit(maps[kLMask]);
    if (size.none())
        size = {512, 512};
    const auto tiled = [&](u32 k, f32 u, f32 v, f32 tiles) {
        if (maps[k]) {
            size.width = DetailedSide(size.width, maps[k]->width, refs[k].uv.m[0][0] * u * tiles);
            size.height = DetailedSide(size.height, maps[k]->height, refs[k].uv.m[1][1] * v * tiles);
        }
    };
    tiled(kL1Albedo, cb(19).x, cb(19).y, cb(11).w);
    tiled(kL2Albedo, cb(19).z, cb(19).w, cb(12).x);

    ComposedMaps out;
    out.albedo = MakeImage(size.width, size.height, true, [&](Vector2f at) {
        const Texel t = shade(at);
        return Vector4f{t.albedo.x, t.albedo.y, t.albedo.z, 1.0f};
    });
    out.orm = MakeImage(size.width, size.height, false, [&](Vector2f at) {
        const Texel t = shade(at);
        return Vector4f{t.ao, t.roughness, t.metal, 0.0f};
    });
    out.normal = MakeImage(size.width, size.height, false, [&](Vector2f at) { return Stored(shade(at).normal); });
    return out;
}

} // namespace whiteout::flakes::io::d4_export

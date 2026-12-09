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

namespace whiteout::flakes::io::d4_export {

namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;

namespace {

/// HLSL's saturate, NaN to 0.
f32 Saturate(f32 v) {
    return v >= 0.0f ? (v <= 1.0f ? v : 1.0f) : 0.0f;
}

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

/// Bilinear, wrapping, in linear values: what the sampler hands the program.
Vector4f Sample(const Map8& map, Vector2f uv) {
    const f32 x = uv.x * static_cast<f32>(map.width) - 0.5f;
    const f32 y = uv.y * static_cast<f32>(map.height) - 0.5f;
    const f32 fx = std::floor(x), fy = std::floor(y);
    const f32 tx = x - fx, ty = y - fy;
    const auto wrap = [](f32 i, u32 size) {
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

wem::Matrix3x2f UvOf(const d4p::D4MaterialData& data, u32 map) {
    wem::Matrix3x2f m;
    const Vector4f& r0 = data.uv[map * 2];
    const Vector4f& r1 = data.uv[map * 2 + 1];
    m.m[0][0] = r0.x, m.m[0][1] = r0.y, m.m[0][2] = r0.z;
    m.m[1][0] = r1.x, m.m[1][1] = r1.y, m.m[1][2] = r1.z;
    return m;
}

Vector2f Apply(const wem::Matrix3x2f& m, Vector2f uv) {
    return {m.m[0][0] * uv.x + m.m[0][1] * uv.y + m.m[0][2], m.m[1][0] * uv.x + m.m[1][1] * uv.y + m.m[1][2]};
}

/// The affine inverse; the identity for a singular one.
wem::Matrix3x2f Inverse(const wem::Matrix3x2f& m) {
    const f32 det = m.m[0][0] * m.m[1][1] - m.m[0][1] * m.m[1][0];
    wem::Matrix3x2f out;
    if (std::fabs(det) < 1e-12f)
        return out;
    out.m[0][0] = m.m[1][1] / det;
    out.m[0][1] = -m.m[0][1] / det;
    out.m[1][0] = -m.m[1][0] / det;
    out.m[1][1] = m.m[0][0] / det;
    out.m[0][2] = -(out.m[0][0] * m.m[0][2] + out.m[0][1] * m.m[1][2]);
    out.m[1][2] = -(out.m[1][0] * m.m[0][2] + out.m[1][1] * m.m[1][2]);
    return out;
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
    return map ? Sample(*map, Apply(ref.uv, uv0)) : ref.absent;
}

/// The game's G-buffer metal: three bits.
f32 QuantisedMetal(f32 metal) {
    return std::round(Saturate(metal * 1.2f) * 7.0f) / 7.0f;
}

/// The actor program's albedo and ORM (ActorGbuffer), without the terms that
/// depend on the view or the blood: the dye, the dye's roughness, the
/// wetness, the AO multiplier and the metal's three bits. The detail maps'
/// roughness is left out. Each map is read through its own transform from
/// the albedo's space, in which both are made.
ComposedPair ComposeActor(const d4p::D4Surface& s, const d4p::D4ActorAppearance& dye, const Composer& composer,
                          bool wantAlbedo) {
    const MapRef albedo = MapOf(s, d4p::kD4Albedo);
    const MapRef rough = MapOf(s, d4p::kD4Roughness);
    const MapRef metal = MapOf(s, d4p::kD4Metal);
    const MapRef ao = MapOf(s, d4p::kD4Ao);
    const MapRef mask = MapOf(s, d4p::kD4DyeMask);
    const MapRef ramp = MapOf(s, d4p::kD4DyeRamp);
    const Map8* albedoMap = composer.MapFor(albedo);
    const Map8* roughMap = composer.MapFor(rough);
    const Map8* metalMap = composer.MapFor(metal);
    const Map8* aoMap = composer.MapFor(ao);
    const Map8* maskMap = composer.MapFor(mask);
    const Map8* rampMap = composer.MapFor(ramp);
    const Vector4f v0 = s.data.v[0], v3 = s.data.v[3], v5 = s.data.v[5];
    const bool dyed = dye.On();
    const f32 wet = Saturate(v3.w);
    const wem::Matrix3x2f toUv0 = Inverse(albedo.uv);

    struct Texel {
        Vector3f albedo;
        f32 alpha = 1.0f;
        f32 roughness = 0.0f;
        f32 metal = 0.0f;
        f32 ao = 1.0f;
    };
    const auto shade = [&](Vector2f s01) {
        const Vector2f uv0 = Apply(toUv0, s01);
        const Vector4f a = Composer::Read(albedoMap, albedo, uv0);
        const f32 rgh = Composer::Read(roughMap, rough, uv0).x;
        const f32 metalS = Composer::Read(metalMap, metal, uv0).x;
        const f32 aoS = Composer::Read(aoMap, ao, uv0).x;
        const f32 regionMask = Composer::Read(maskMap, mask, uv0).x;
        const Vector4f r = Composer::Read(rampMap, ramp, uv0);
        // The dye (v506, v641, v819..v886).
        const f32 rv = r.x;
        const f32 lo = ((rv - v5.x) * 0.5f) / (v5.y - v5.x);
        const f32 g = (((rv - v5.y) * 0.5f) / (v5.z - v5.y) + 0.5f - lo) * rv + lo;
        Vector3f col{a.x, a.y, a.z};
        f32 roughness = rgh;
        const u32 region = dyed ? DyeRegion(regionMask) : 0;
        if (region != 0) {
            const u32 k = region - 1;
            const Vector4f& c0 = dye.dye[k * 3];
            const Vector4f& c1 = dye.dye[k * 3 + 1];
            const Vector4f& c2 = dye.dye[k * 3 + 2];
            const f32 t2 = g * 2.0f;
            col = g > 0.5f ? Vector3f{(c2.x - c1.x) * (t2 - 1.0f) + c1.x, (c2.y - c1.y) * (t2 - 1.0f) + c1.y,
                                      (c2.z - c1.z) * (t2 - 1.0f) + c1.z}
                           : Vector3f{(c1.x - c0.x) * t2 + c0.x, (c1.y - c0.y) * t2 + c0.y, (c1.z - c0.z) * t2 + c0.z};
            const Vector4f& offsets = dye.roughness[k >> 2];
            const f32 offset = (k & 3) == 0 ? offsets.x : (k & 3) == 1 ? offsets.y : (k & 3) == 2 ? offsets.z : offsets.w;
            roughness = Saturate(offset + rgh);
        }
        const f32 opacity = v5.w > 0.5f ? r.y : 1.0f;
        const Vector3f base{(col.x - a.x) * opacity + a.x, (col.y - a.y) * opacity + a.y,
                            (col.z - a.z) * opacity + a.z};
        const f32 m = v5.w > 0.5f ? r.z : metalS;
        const f32 dark = (Saturate(0.8f - m * 0.24f) * -0.65f) * wet + 1.0f;
        Texel t;
        t.albedo = {base.x * dark, base.y * dark, base.z * dark};
        t.alpha = a.w;
        t.roughness = (wet * (m * 0.084f - 0.28f) + 1.0f) * Saturate(roughness);
        t.metal = QuantisedMetal(m);
        t.ao = v0.w * aoS;
        return t;
    };

    ComposedPair out;
    // The albedo at its own size; the ORM at its largest input's.
    if (wantAlbedo && albedoMap) {
        tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, albedoMap->width, albedoMap->height, 1);
        std::span<u8> px = image.mipData(0);
        for (u32 y = 0; y < albedoMap->height; ++y)
            for (u32 x = 0; x < albedoMap->width; ++x) {
                const Texel t = shade({(x + 0.5f) / albedoMap->width, (y + 0.5f) / albedoMap->height});
                u8* p = &px[(static_cast<usize>(y) * albedoMap->width + x) * 4];
                p[0] = LinearToSrgb8(t.albedo.x);
                p[1] = LinearToSrgb8(t.albedo.y);
                p[2] = LinearToSrgb8(t.albedo.z);
                p[3] = Unorm8(t.alpha);
            }
        image.setSrgb(true);
        out.albedo = std::move(image);
    }
    u32 w = 0, h = 0;
    for (const Map8* map : {roughMap, metalMap, aoMap, dyed ? maskMap : nullptr, dyed ? rampMap : nullptr})
        if (map) {
            w = std::max(w, map->width);
            h = std::max(h, map->height);
        }
    if (w != 0) {
        tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h, 1);
        std::span<u8> px = image.mipData(0);
        for (u32 y = 0; y < h; ++y)
            for (u32 x = 0; x < w; ++x) {
                const Texel t = shade({(x + 0.5f) / w, (y + 0.5f) / h});
                u8* p = &px[(static_cast<usize>(y) * w + x) * 4];
                p[0] = Unorm8(t.ao);
                p[1] = Unorm8(t.roughness);
                p[2] = Unorm8(t.metal);
                p[3] = 255;
            }
        out.orm = std::move(image);
    }
    return out;
}

/// The environment program's ORM (EnvironmentGbuffer): the roughness lerp,
/// the metal's three bits and the AO, in the albedo's space.
std::optional<tx::Texture> ComposeEnvironmentOrm(const d4p::D4Surface& s, const Composer& composer) {
    const MapRef albedo = MapOf(s, d4p::kD4Albedo);
    MapRef rough = MapOf(s, d4p::kD4Roughness);
    MapRef metal = MapOf(s, d4p::kD4Metal);
    MapRef ao = MapOf(s, d4p::kD4Ao);
    // Roughness and metal read at the albedo's UV (uvT), AO too unless it
    // takes UV1 (Override AO UV Set), which one map cannot share.
    rough.uv = albedo.uv;
    metal.uv = albedo.uv;
    ao.uv = albedo.uv;
    const Map8* roughMap = composer.MapFor(rough);
    const Map8* metalMap = composer.MapFor(metal);
    const Map8* aoMap = s.data.v[2].y == 0.0f ? composer.MapFor(ao) : nullptr;
    u32 w = 0, h = 0;
    for (const Map8* map : {roughMap, metalMap, aoMap})
        if (map) {
            w = std::max(w, map->width);
            h = std::max(h, map->height);
        }
    if (w == 0)
        return std::nullopt;
    const wem::Matrix3x2f toUv0 = Inverse(albedo.uv);
    const f32 l2 = s.data.v[0].y * 2.0f;
    tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, w, h, 1);
    std::span<u8> px = image.mipData(0);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const Vector2f uv0 = Apply(toUv0, {(x + 0.5f) / w, (y + 0.5f) / h});
            const f32 rgh = Composer::Read(roughMap, rough, uv0).x;
            const f32 rt = rgh * Saturate(l2);
            u8* p = &px[(static_cast<usize>(y) * w + x) * 4];
            p[0] = Unorm8(aoMap ? Composer::Read(aoMap, ao, uv0).x : 1.0f);
            p[1] = Unorm8(Saturate(l2 - 1.0f) * (1.0f - rt) + rt);
            p[2] = Unorm8(QuantisedMetal(Composer::Read(metalMap, metal, uv0).x));
            p[3] = 255;
        }
    return image;
}

} // namespace whiteout::flakes::io::d4_export

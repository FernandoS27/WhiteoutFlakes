#include "io/ow/ow_environment.h"

#include "io/ow/ow_paths.h"
#include "io/ow/ow_space.h"
#include "io/ow/ow_texture.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::io {

namespace {

constexpr ow::Guid kMap = 0x08000000E4A1B9C3ull;
/// The mip a fully rough surface reflects is this wide.
constexpr u32 kRoughestWidth = 4;
/// Enough of a cube to gather light from.
constexpr u32 kGatherWidth = 32;

// Where the middle of a texel is seen, as a cube is looked up, unnormalized.
Vector3f CubeDirection(u32 face, f32 u, f32 v) {
    switch (face) {
    case 0:
        return {1.0f, -v, -u};
    case 1:
        return {-1.0f, -v, u};
    case 2:
        return {u, 1.0f, v};
    case 3:
        return {u, -1.0f, -v};
    case 4:
        return {u, -v, 1.0f};
    default:
        return {-u, -v, -1.0f};
    }
}

} // namespace

// The non-linear reconstruction of an L1 probe, which never goes below zero: with
// r = |xyz| / w, light from one side only is r = 1.
Vector3f OwEnvironment::Irradiance::Toward(const Vector3f& n) const {
    f32 out[3];
    for (usize i = 0; i < channels.size(); ++i) {
        const Vector4f& c = channels[i];
        const f32 length = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
        if (c.w <= 0.0f || length <= 0.0f) {
            out[i] = std::max(c.w, 0.0f);
            continue;
        }
        const f32 r = std::min(length / c.w, 1.0f);
        const f32 facing =
            std::clamp((n.x * c.x + n.y * c.y + n.z * c.z) / length * 0.5f + 0.5f, 0.0f, 1.0f);
        const f32 lobe = std::pow(facing, 2.0f * r + 1.0f) * (2.0f * r + 2.0f);
        out[i] = c.w * ((1.0f - lobe) * (1.0f - r) / (1.0f + r) + lobe);
    }
    return {out[0], out[1], out[2]};
}

f32 OwEnvironment::Irradiance::Luminance() const {
    return channels[0].w * 0.2126f + channels[1].w * 0.7152f + channels[2].w * 0.0722f;
}

OwEnvironment::Irradiance OwEnvironment::OverGround(const Vector3f& sky, const Vector3f& ground) {
    // Half of the light comes from a hemisphere, from half way up on the mean.
    const auto channel = [](f32 above, f32 below) {
        return Vector4f{0.0f, 0.0f, (above - below) * 0.25f, (above + below) * 0.5f};
    };
    return {{channel(sky.x, ground.x), channel(sky.y, ground.y), channel(sky.z, ground.z)}};
}

OwEnvironment::Irradiance OwEnvironment::Gather(const textures::Texture& cube) {
    Irradiance out{};
    if (cube.layerCount() < 6 || cube.mipCount() == 0)
        return out;
    const textures::Texture pixels = cube.copyAsFormat(textures::PixelFormat::RGBA32F);
    u32 mip = 0, width = static_cast<u32>(pixels.width());
    while (width > kGatherWidth && mip + 1 < pixels.mipCount()) {
        ++mip;
        width /= 2;
    }
    f32 solid = 0.0f;
    for (u32 face = 0; face < 6; ++face) {
        const std::span<const u8> data = pixels.mipData(mip, face);
        if (data.size() < usize(width) * width * sizeof(f32) * 4)
            return Irradiance{};
        for (u32 y = 0; y < width; ++y) {
            for (u32 x = 0; x < width; ++x) {
                f32 light[4];
                std::memcpy(light, data.data() + (usize(y) * width + x) * sizeof(light),
                            sizeof(light));
                const f32 size = static_cast<f32>(width);
                const Vector3f at =
                    CubeDirection(face, (2.0f * static_cast<f32>(x) + 1.0f) / size - 1.0f,
                                  (2.0f * static_cast<f32>(y) + 1.0f) / size - 1.0f);
                const f32 inverse = 1.0f / std::sqrt(at.x * at.x + at.y * at.y + at.z * at.z);
                const Vector3f n =
                    OwToRenderer({at.x * inverse, at.y * inverse, -at.z * inverse});
                const f32 texel = 4.0f / (size * size) * inverse * inverse * inverse;
                solid += texel;
                for (usize i = 0; i < out.channels.size(); ++i) {
                    Vector4f& c = out.channels[i];
                    const f32 share = light[i] * texel;
                    c = {c.x + n.x * share, c.y + n.y * share, c.z + n.z * share, c.w + share};
                }
            }
        }
    }
    for (Vector4f& c : out.channels)
        c = {c.x / solid, c.y / solid, c.z / solid, c.w / solid};
    return out;
}

OwEnvironment OwReadEnvironment(IContentProvider* provider) {
    OwEnvironment out;
    if (!provider)
        return out;
    const auto read = [&](ow::Guid guid) {
        return guid == 0 ? std::vector<u8>{}
                         : provider->ReadFile(OwAssetPath(guid)).value_or(std::vector<u8>{});
    };
    ow::Parser parser;
    const auto map = parser.parseMap(read(kMap));
    if (!map)
        return out;
    const auto environment = parser.parseEnvironment(read(map->environment));
    if (environment) {
        if (environment->sun.x + environment->sun.y + environment->sun.z > 0.0f)
            out.sun = environment->sun;
        out.tone = environment->tone;
        out.contrast = environment->contrast;
        out.ambient = environment->ambient;
    }
    const std::string path = map->reflections != 0 ? OwAssetPath(map->reflections) : std::string();
    const auto bundle = path.empty() ? std::nullopt : OwReadTexture(*provider, path);
    const auto cube = bundle ? OwDecodeTexture(*bundle) : std::nullopt;
    // The shading looks up a single cube.
    if (cube && cube->layerCount() == 6) {
        out.irradiance = OwEnvironment::Gather(*cube);
        out.reflections = path;
        for (u32 width = static_cast<u32>(cube->width());
             width > kRoughestWidth && out.roughestMip + 1.0f < static_cast<f32>(cube->mipCount());
             width /= 2)
            out.roughestMip += 1.0f;
    }
    // The game takes the luminance off its picture and off the light probe at the
    // camera. Here it is the map's, so that turning a model does not change it.
    if (environment)
        out.exposure =
            environment->exposure * environment->adaptation.exposure(out.irradiance.Luminance());
    return out;
}

} // namespace whiteout::flakes::io

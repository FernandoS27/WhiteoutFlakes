#include "io/ow/ow_environment.h"

#include "io/ow/ow_paths.h"
#include "io/ow/ow_space.h"
#include "io/ow/ow_texture.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/ow/parser.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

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

OwEnvironment::Irradiance OwEnvironment::OverGround(const Vector3f& sky, const Vector3f& ground) {
    Irradiance out{};
    out[0] = {(sky.x + ground.x) * 0.5f, (sky.y + ground.y) * 0.5f, (sky.z + ground.z) * 0.5f};
    out[2] = {(sky.x - ground.x) * 0.5f, (sky.y - ground.y) * 0.5f, (sky.z - ground.z) * 0.5f};
    return out;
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
    // The second order of spherical harmonics, already weighed by the cosine
    // over pi (Ramamoorthi and Hanrahan's constants).
    constexpr f32 kPi = std::numbers::pi_v<f32>;
    constexpr f32 kWeights[9] = {1.0f / (4.0f * kPi),   1.0f / (2.0f * kPi),  1.0f / (2.0f * kPi),
                                 1.0f / (2.0f * kPi),   15.0f / (16.0f * kPi), 15.0f / (16.0f * kPi),
                                 5.0f / (64.0f * kPi), 15.0f / (16.0f * kPi), 15.0f / (64.0f * kPi)};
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
                const f32 basis[9] = {1.0f,      n.y,       n.z,
                                      n.x,       n.x * n.y, n.y * n.z,
                                      3.0f * n.z * n.z - 1.0f, n.x * n.z, n.x * n.x - n.y * n.y};
                solid += texel;
                for (int i = 0; i < 9; ++i) {
                    const f32 w = basis[i] * kWeights[i] * texel;
                    out[i].x += light[0] * w;
                    out[i].y += light[1] * w;
                    out[i].z += light[2] * w;
                }
            }
        }
    }
    const f32 whole = 4.0f * kPi / solid;
    for (Vector3f& c : out)
        c = {c.x * whole, c.y * whole, c.z * whole};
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
    if (const auto environment = parser.parseEnvironment(read(map->environment))) {
        if (environment->sun.x + environment->sun.y + environment->sun.z > 0.0f)
            out.sun = environment->sun;
        out.tone = environment->tone;
        out.exposure = environment->exposure;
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
    return out;
}

} // namespace whiteout::flakes::io

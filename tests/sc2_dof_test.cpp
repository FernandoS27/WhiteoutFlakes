// StarCraft II's depth of field: the shaders against the same arithmetic on
// the CPU, on every backend this computer has, and what a lens says of it.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "gfx/gfx.h"
#include "renderer/camera.h"
#include "renderer/sc2/sc2_dof_service.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::sc2;
using Catch::Matchers::WithinAbs;

namespace {

constexpr i32 kWidth = 64;
constexpr i32 kHeight = 48;
constexpr usize kPixels = static_cast<usize>(kWidth * kHeight);

struct Image {
    i32 w = 0, h = 0;
    std::vector<std::array<f32, 4>> px;

    Image(i32 width, i32 height) : w(width), h(height), px(static_cast<usize>(width * height)) {}
    std::array<f32, 4>& At(i32 x, i32 y) {
        return px[static_cast<usize>(std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1))];
    }
    /// Through a linear, clamped sampler.
    std::array<f32, 4> Sample(f32 u, f32 v) {
        const f32 x = u * static_cast<f32>(w) - 0.5f, y = v * static_cast<f32>(h) - 0.5f;
        const i32 x0 = static_cast<i32>(std::floor(x)), y0 = static_cast<i32>(std::floor(y));
        const f32 tx = x - std::floor(x), ty = y - std::floor(y);
        std::array<f32, 4> out{};
        for (usize c = 0; c < 4; ++c)
            out[c] = std::lerp(std::lerp(At(x0, y0)[c], At(x0 + 1, y0)[c], tx),
                               std::lerp(At(x0, y0 + 1)[c], At(x0 + 1, y0 + 1)[c], tx), ty);
        return out;
    }
};

/// Three walls: one 6 game units off, before the focus, the middle in focus at
/// 10 and the right 20 off, in coarse stripes.
void MakeScene(f32 worldScale, Image& colour, std::vector<f32>& depth) {
    depth.resize(kPixels);
    for (i32 y = 0; y < kHeight; ++y) {
        for (i32 x = 0; x < kWidth; ++x) {
            const f32 d = x < 20 ? 6.0f : x < 42 ? 10.0f : 20.0f;
            depth[static_cast<usize>(y * kWidth + x)] = d * worldScale;
            const auto byte = [](i32 v) { return static_cast<f32>(v & 255) / 255.0f; };
            colour.At(x, y) = {byte((x / 3) * 90 + 20), byte((y / 3) * 110 + 40), byte((x + y) * 37), 1.0f};
        }
    }
}

CameraFocus Lens(f32 worldScale) {
    CameraFocus f;
    f.kind = CameraFocus::Kind::Usual;
    f.distance = 10.0f * worldScale;
    f.farStart = 1.0f * worldScale;
    f.farEnd = 14.0f * worldScale;
    f.nearStart = 0.5f * worldScale;
    f.nearEnd = 5.0f * worldScale;
    f.amount = 1.0f;
    return f;
}

/// 0x102B656D0's grid over @p from; @p weight null for a plain blur.
template <class Weight>
Image Blur(Image& from, f32 spacing, f32 sigma, const Weight& weight, bool centreCounts) {
    Image out(from.w, from.h);
    for (i32 y = 0; y < from.h; ++y) {
        for (i32 x = 0; x < from.w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(from.w);
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(from.h);
            std::array<f32, 4> sum{};
            f32 total = 0.0f;
            for (i32 j = -1; j <= 1; ++j) {
                for (i32 i = -1; i <= 1; ++i) {
                    const f32 su = u + static_cast<f32>(i) * spacing / static_cast<f32>(from.w);
                    const f32 sv = v + static_cast<f32>(j) * spacing / static_cast<f32>(from.h);
                    f32 k = std::exp(-static_cast<f32>(i * i + j * j) / (2.0f * sigma * sigma));
                    if (!centreCounts || i != 0 || j != 0)
                        k *= weight(su, sv);
                    const auto s = from.Sample(su, sv);
                    for (usize c = 0; c < 4; ++c)
                        sum[c] += k * s[c];
                    total += k;
                }
            }
            for (usize c = 0; c < 4; ++c)
                out.At(x, y)[c] = sum[c] / total;
        }
    }
    return out;
}

/// 0x1028315F0 and psdof.fx, in game units.
Image Expected(Image& scene, const std::vector<f32>& depth, const CameraFocus& f, f32 worldScale,
               const std::array<f32, 3>& d) {
    const f32 focus = f.distance / worldScale;
    const auto coc = [&](f32 z) {
        const f32 off = z - focus;
        const f32 far = (off - f.farStart / worldScale) * f.amount / ((f.farEnd - f.farStart) / worldScale);
        const f32 near = (-off - f.nearStart / worldScale) * f.amount / ((f.nearEnd - f.nearStart) / worldScale);
        return std::max({0.0f, far, near});
    };
    Image z(kWidth, kHeight), c(kWidth, kHeight);
    for (usize i = 0; i < kPixels; ++i) {
        z.px[i][0] = depth[i] / worldScale;
        c.px[i][0] = coc(z.px[i][0]);
    }
    const auto quarter = [](Image& from) {
        Image out(from.w / 4, from.h / 4);
        for (i32 y = 0; y < out.h; ++y)
            for (i32 x = 0; x < out.w; ++x)
                for (i32 i = 0; i < 16; ++i)
                    for (usize k = 0; k < 4; ++k)
                        out.At(x, y)[k] += from.At(x * 4 + i % 4, y * 4 + i / 4)[k] / 16.0f;
        return out;
    };
    const auto plain = [](f32, f32) { return 1.0f; };
    Image spread = quarter(c);
    for (i32 i = 0; i < 4; ++i)
        spread = Blur(spread, 1.5f, 6.0f, plain, false);
    const auto byPixel = [&](f32 u, f32 v) { return c.Sample(u, v)[0]; };
    const auto bySpread = [&](f32 u, f32 v) { return spread.Sample(u, v)[0]; };
    Image small = quarter(scene);
    Image once = Blur(small, 0.5f, 4.0f, byPixel, true);
    Image medium = Blur(once, 0.5f, 4.0f, byPixel, true);
    Image large = Blur(once, 1.5f, 6.0f, bySpread, true);
    large = Blur(large, 1.5f, 6.0f, bySpread, true);
    Image behind = quarter(z);
    behind = Blur(behind, 4.0f, 6.0f, plain, false);

    Image out(kWidth, kHeight);
    for (i32 y = 0; y < kHeight; ++y) {
        for (i32 x = 0; x < kWidth; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / kWidth, v = (static_cast<f32>(y) + 0.5f) / kHeight;
            const f32 own = c.At(x, y)[0];
            const f32 at = behind.Sample(u, v)[0] + 0.01f > z.At(x, y)[0]
                               ? own
                               : 2.0f * std::max(spread.Sample(u, v)[0], own) - own;
            const f32 t = std::clamp(at, 0.0f, 1.0f);
            const auto tap = [&](f32 dx, f32 dy) { return scene.Sample(u + dx / kWidth, v + dy / kHeight); };
            const std::array taps = {tap(0.5f, -1.5f), tap(-1.5f, -0.5f), tap(-0.5f, 1.5f), tap(1.5f, 0.5f)};
            const auto m = medium.Sample(u, v), l = large.Sample(u, v);
            for (usize k = 0; k < 3; ++k) {
                const f32 near = (taps[0][k] + taps[1][k] + taps[2][k] + taps[3][k]) * 0.25f;
                const f32 sharp = scene.At(x, y)[k];
                out.At(x, y)[k] = t <= d[0]          ? std::lerp(sharp, near, t / d[0])
                                  : t <= d[0] + d[1] ? std::lerp(near, m[k], (t - d[0]) / d[1])
                                                     : std::lerp(m[k], l[k], (t - d[0] - d[1]) / d[2]);
            }
        }
    }
    return out;
}

std::vector<u8> Draw(gfx::IGFXDevice& device, Image& scene, const std::vector<f32>& depth, const CameraFocus& focus,
                     f32 worldScale, bool draws = true) {
    using U = gfx::TextureUsage;
    std::vector<u8> bytes(kPixels * 4);
    for (usize i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<u8>(std::lround(scene.px[i / 4][i % 4] * 255.0f));
    gfx::TextureDesc d;
    d.width = kWidth;
    d.height = kHeight;
    d.usage = U::ShaderResource;
    d.format = gfx::Format::R32_FLOAT;
    Sc2DofView v;
    v.focus = focus;
    v.worldScale = worldScale;
    v.width = kWidth;
    v.height = kHeight;
    v.linearDepth = device.CreateTexture(d, depth.data());
    d.usage = U::ShaderResource | U::RenderTarget | U::CopySrc;
    d.format = v.format = gfx::Format::R8G8B8A8_UNORM; // what a readback takes
    v.scratch = device.CreateTexture(d);
    const gfx::TextureHandle target = device.CreateTexture(d, bytes.data());
    std::vector<u8> out;
    {
        Sc2DofService dof;
        dof.Init(device, device.GetApi());
        CHECK(dof.Run(device.GetImmediateContext(), v, target) == draws);
        REQUIRE(device.ReadbackTexture(target, kWidth, kHeight, out));
        device.WaitIdle();
        dof.Shutdown();
    }
    for (gfx::TextureHandle t : {v.linearDepth, v.scratch, target})
        device.Destroy(t);
    REQUIRE(out.size() == bytes.size());
    if (!draws)
        CHECK(out == bytes);
    return out;
}

} // namespace

TEST_CASE("StarCraft II's depth of field is the game's arithmetic on every backend", "[gfx][sc2-dof]") {
    struct Backend {
        gfx::GfxApi api;
        bool software;
    };
    bool any = false;
    for (const Backend b : {Backend{gfx::GfxApi::D3D11, true}, Backend{gfx::GfxApi::D3D12, false},
                            Backend{gfx::GfxApi::Vulkan, false}}) {
        const auto device = gfx::CreateDevice(b.api, /*enableValidation=*/false, b.software);
        if (!device) {
            WARN("no device for backend " << static_cast<i32>(b.api));
            continue;
        }
        any = true;
        for (const f32 worldScale : {1.0f, 100.0f}) {
            for (const auto kind : {CameraFocus::Kind::Usual, CameraFocus::Kind::Soft}) {
                INFO("backend " << static_cast<i32>(b.api) << ", scale " << worldScale << ", kind "
                                << static_cast<i32>(kind));
                Image scene(kWidth, kHeight);
                std::vector<f32> depth;
                MakeScene(worldScale, scene, depth);
                CameraFocus focus = Lens(worldScale);
                focus.kind = kind;
                const std::vector<u8> got = Draw(*device, scene, depth, focus, worldScale);
                const std::array<f32, 3> d = kind == CameraFocus::Kind::Soft
                                                 ? std::array{0.125f, 0.125f, 0.75f}
                                                 : std::array{0.5f, 0.25f, 0.25f};
                Image want = Expected(scene, depth, focus, worldScale, d);
                f32 worst = 0.0f, moved = 0.0f;
                for (usize i = 0; i < kPixels; ++i) {
                    for (usize c = 0; c < 3; ++c) {
                        const f32 v = static_cast<f32>(got[i * 4 + c]) / 255.0f;
                        worst = std::max(worst, std::abs(v - want.px[i][c]));
                        moved = std::max(moved, std::abs(v - scene.px[i][c]));
                    }
                }
                CHECK(worst < 0.02f);
                CHECK(moved > 0.2f);
                // The middle of the wall in focus is untouched.
                const usize still = static_cast<usize>(24 * kWidth + 32);
                for (usize c = 0; c < 3; ++c)
                    CHECK_THAT(static_cast<f32>(got[still * 4 + c]) / 255.0f, WithinAbs(scene.px[still][c], 0.005));
            }
        }
    }
    if (!any)
        SKIP("no device");
}

TEST_CASE("A lens without depth of field leaves the scene alone", "[gfx][sc2-dof]") {
    const auto device = gfx::CreateDevice(gfx::GfxApi::D3D11, false, /*software=*/true);
    if (!device)
        SKIP("no Direct3D 11 device");
    Image scene(kWidth, kHeight);
    std::vector<f32> depth;
    MakeScene(1.0f, scene, depth);
    CameraFocus focus = Lens(1.0f);
    focus.amount = 0.0f;
    Draw(*device, scene, depth, focus, 1.0f, false);
    focus = Lens(1.0f);
    focus.kind = CameraFocus::Kind::None;
    Draw(*device, scene, depth, focus, 1.0f, false);
}

TEST_CASE("The depth of field's constants are the lens's, in game units", "[sc2-dof]") {
    Sc2DofView v;
    v.worldScale = 100.0f;
    v.width = 640;
    v.height = 480;
    v.focus = Lens(100.0f);
    Sc2DofConstants c = BuildSc2DofConstants(v);
    CHECK_THAT(c.lens[0], WithinAbs(10.0, 1e-4));
    CHECK_THAT(c.window[0], WithinAbs(1.0 / 13.0, 1e-5));
    CHECK_THAT(c.window[1], WithinAbs(-1.0 / 13.0, 1e-5));
    CHECK_THAT(c.window[2], WithinAbs(1.0 / 4.5, 1e-5));
    CHECK_THAT(c.window[3], WithinAbs(-0.5 / 4.5, 1e-5));
    CHECK(c.size[2] == 160.0f);
    // No near start: the far range serves both sides.
    v.focus.nearStart = 0.0f;
    c = BuildSc2DofConstants(v);
    CHECK(c.window[2] == c.window[0]);
    CHECK(c.window[3] == c.window[1]);
}

TEST_CASE("A horizontal field of view keeps its width at every aspect", "[sc2-dof]") {
    renderer::Camera camera;
    camera.SetFovHorizontal(0.8f);
    for (const f32 aspect : {0.75f, 1.0f, 16.0f / 9.0f}) {
        const Matrix44f p = camera.ProjectionLH(aspect);
        CHECK_THAT(1.0f / p.data[0][0], WithinAbs(std::tan(0.4), 1e-5));
        CHECK_THAT(1.0f / p.data[1][1], WithinAbs(std::tan(0.4) / aspect, 1e-5));
    }
    // The free camera's lens replaces it, and its depth of field goes with the pose.
    camera.SetFocus(Lens(1.0f));
    camera.SetOrbitalMode();
    camera.SetFovDiagonal(1.0f);
    CHECK(camera.Focus().kind == CameraFocus::Kind::None);
    CHECK(camera.DiagonalFovAt(1.5f) == 1.0f);
}

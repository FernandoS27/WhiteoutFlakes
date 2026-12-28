// StarCraft II's ambient occlusion: the shader against the same arithmetic on
// the CPU, on every backend this computer has, and what a light's record says.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "gfx/gfx.h"
#include "renderer/sc2/sc2_ssao_service.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::sc2;
using Catch::Matchers::WithinAbs;

namespace {

constexpr i32 kWidth = 96;
constexpr i32 kHeight = 64;
constexpr usize kPixels = static_cast<usize>(kWidth * kHeight);
constexpr f32 kBare = 1.0e5f;

/// A wall 10 game units off, a slab a hundredth of one in front of its right
/// half, its lower quarter tilted away, and bare sky down the left edge.
struct Prepass {
    std::vector<f32> depth = std::vector<f32>(kPixels);
    std::vector<f32> normal = std::vector<f32>(kPixels * 4);
};

Prepass MakePrepass(f32 worldScale) {
    Prepass p;
    for (i32 y = 0; y < kHeight; ++y) {
        for (i32 x = 0; x < kWidth; ++x) {
            const usize i = static_cast<usize>(y * kWidth + x);
            f32 d = x >= kWidth / 2 ? 9.985f : 10.0f;
            std::array<f32, 3> n = {0.0f, 0.0f, -1.0f};
            if (y >= kHeight * 3 / 4) {
                d += 0.004f * static_cast<f32>(y - kHeight * 3 / 4);
                n = {0.0f, -0.70710678f, -0.70710678f};
            }
            p.depth[i] = x < 6 ? kBare : d * worldScale;
            for (usize c = 0; c < 3; ++c)
                p.normal[i * 4 + c] = n[c] * 0.5f + 0.5f;
        }
    }
    return p;
}

using V3 = std::array<f32, 3>;
f32 Dot(const V3& a, const V3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
V3 Normalized(V3 v) {
    const f32 l = std::sqrt(Dot(v, v));
    return {v[0] / l, v[1] / l, v[2] / l};
}

V3 Noise(i32 x, i32 y) {
    u32 v[3] = {(static_cast<u32>(x) & 255u) * 1664525u + 1013904223u,
                (static_cast<u32>(y) & 255u) * 1664525u + 1013904223u, 24u * 1664525u + 1013904223u};
    const auto mix = [&] {
        v[0] += v[1] * v[2];
        v[1] += v[2] * v[0];
        v[2] += v[0] * v[1];
    };
    mix();
    for (u32& c : v)
        c ^= c >> 16;
    mix();
    V3 n;
    for (usize c = 0; c < 3; ++c)
        n[c] = static_cast<f32>(v[c] >> 8) * (2.0f / 16777216.0f) - 1.0f;
    return Normalized(n);
}

/// The blocking function's table (0x102830860) through a linear, clamped sampler.
f32 Blocker(f32 distance, f32 full, f32 none) {
    const auto entry = [&](i32 i) {
        const f32 d = static_cast<f32>(i) / 255.0f;
        const f32 block = d <= 0.01f ? 0.0f : d < full ? 1.0f : std::max((full - d) / (none - full) + 1.0f, 0.0f);
        return std::floor(block * 255.0f) / 255.0f;
    };
    const f32 x = std::clamp(distance * 256.0f - 0.5f, 0.0f, 255.0f);
    const i32 i = static_cast<i32>(x);
    const f32 t = x - static_cast<f32>(i);
    return entry(i) * (1.0f - t) + entry(std::min(i + 1, 255)) * t;
}

struct Case {
    Sc2SsaoLight light;
    f32 worldScale = 1.0f;
    bool parallel = false;
};

Sc2SsaoView ViewOf(const Case& c) {
    Sc2SsaoView v;
    v.light = c.light;
    v.worldScale = c.worldScale;
    v.width = kWidth;
    v.height = kHeight;
    // The wall is 0.24 game units wide, so a sample reaches several pixels.
    v.lens = {0.012f, 0.008f, c.parallel ? 10.0f * c.worldScale : 0.0f};
    return v;
}

/// psssao.fx for one pixel, unblurred.
f32 Expected(const Case& c, const Prepass& p, i32 px, i32 py) {
    const usize at = static_cast<usize>(py * kWidth + px);
    if (p.depth[at] >= 9.0e4f)
        return 1.0f;
    const Sc2SsaoConstants k = BuildSc2SsaoConstants(ViewOf(c));
    const f32 depth = p.depth[at] / c.worldScale;
    const f32 reach = c.parallel ? 10.0f : depth;
    const V3 position = {((static_cast<f32>(px) + 0.5f) / kWidth * 2.0f - 1.0f) * 0.012f * reach,
                         (1.0f - (static_cast<f32>(py) + 0.5f) / kHeight * 2.0f) * 0.008f * reach, depth};
    V3 normal;
    for (usize i = 0; i < 3; ++i)
        normal[i] = p.normal[at * 4 + i] * 2.0f - 1.0f;
    normal = Normalized(normal);
    const V3 mirror = Noise(px, py);
    const u32 coarse = c.light.separateDetail ? 18u : 24u;
    f32 blocked[2] = {};
    for (u32 i = 0; i < 24; ++i) {
        const bool detail = i >= coarse;
        const V3 s = {k.points[i][0], k.points[i][1], k.points[i][2]};
        const f32 d = 2.0f * Dot(s, mirror);
        V3 to = Normalized({s[0] - d * mirror[0], s[1] - d * mirror[1], s[2] - d * mirror[2]});
        const f32 side = Dot(to, normal) < 0.0f ? -1.0f : 1.0f;
        const f32 radius = 0.15f * (detail ? c.light.detailRadius : c.light.radius);
        const f32 r = side * (detail ? radius : std::min(radius, 0.05f * reach));
        const V3 q = {position[0] + to[0] * r, position[1] + to[1] * r, position[2] + to[2] * r};
        const f32 z = c.parallel ? reach : q[2];
        const f32 u = q[0] / (0.012f * z) * 0.5f + 0.5f, v = 0.5f - q[1] / (0.008f * z) * 0.5f;
        if (u < 0.0f || v < 0.0f || u > 1.0f || v > 1.0f)
            continue;
        const i32 sx = std::min(static_cast<i32>(u * kWidth), kWidth - 1);
        const i32 sy = std::min(static_cast<i32>(v * kHeight), kHeight - 1);
        const f32 distance = q[2] - p.depth[static_cast<usize>(sy * kWidth + sx)] / c.worldScale;
        blocked[detail] += detail ? Blocker(distance, c.light.detailFullOcclusion, c.light.detailNoOcclusion)
                                  : Blocker(distance, c.light.fullOcclusion, c.light.noOcclusion);
    }
    f32 open = std::pow(1.0f - blocked[0] / static_cast<f32>(coarse), c.light.power);
    if (c.light.separateDetail)
        open = std::min(open, std::pow(1.0f - blocked[1] / 6.0f, c.light.detailPower));
    return open;
}

struct Drawn {
    std::vector<u8> raw, blurred;
};

Drawn Draw(gfx::IGFXDevice& device, const Case& c, const Prepass& p) {
    using U = gfx::TextureUsage;
    gfx::TextureDesc d;
    d.width = kWidth;
    d.height = kHeight;
    d.usage = U::ShaderResource;
    d.format = gfx::Format::R32_FLOAT;
    Sc2SsaoView v = ViewOf(c);
    v.linearDepth = device.CreateTexture(d, p.depth.data());
    d.format = gfx::Format::R32G32B32A32_FLOAT;
    v.normals = device.CreateTexture(d, p.normal.data());
    d.usage = U::ShaderResource | U::RenderTarget | U::CopySrc;
    d.format = v.format = gfx::Format::R8G8B8A8_UNORM; // what a readback takes
    v.scratch = {device.CreateTexture(d), device.CreateTexture(d)};
    const gfx::TextureHandle out = device.CreateTexture(d);
    Drawn drawn;
    {
        Sc2SsaoService ssao;
        ssao.Init(device, device.GetApi());
        REQUIRE(ssao.Run(device.GetImmediateContext(), v, out));
        REQUIRE(device.ReadbackTexture(v.scratch[0], kWidth, kHeight, drawn.raw));
        REQUIRE(device.ReadbackTexture(out, kWidth, kHeight, drawn.blurred));
        for (std::vector<u8>* ao : {&drawn.raw, &drawn.blurred}) {
            REQUIRE(ao->size() == kPixels * 4);
            for (usize i = 0; i < kPixels; ++i)
                (*ao)[i] = (*ao)[i * 4];
            ao->resize(kPixels);
        }
        device.WaitIdle();
        ssao.Shutdown();
    }
    for (gfx::TextureHandle t : {v.linearDepth, v.normals, v.scratch[0], v.scratch[1], out})
        device.Destroy(t);
    return drawn;
}

std::vector<Case> Cases() {
    Case usual;
    // The 46 rigs at ten times the radius, without the detail set.
    Case wide;
    wide.light.radius = 1.0f;
    wide.light.noOcclusion = 0.9f;
    wide.light.fullOcclusion = 0.05f;
    wide.light.power = 2.0f;
    wide.light.separateDetail = false;
    Case scaled = usual;
    scaled.worldScale = 100.0f;
    Case parallel = usual;
    parallel.parallel = true;
    return {usual, wide, scaled, parallel};
}

} // namespace

TEST_CASE("StarCraft II's AO is the game's arithmetic on every backend", "[gfx][sc2-ssao]") {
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
        i32 index = 0;
        for (const Case& c : Cases()) {
            INFO("backend " << static_cast<i32>(b.api) << ", case " << index++);
            const Prepass p = MakePrepass(c.worldScale);
            const Drawn drawn = Draw(*device, c, p);
            usize off = 0, dark = 0;
            for (i32 y = 0; y < kHeight; ++y) {
                for (i32 x = 0; x < kWidth; ++x) {
                    const f32 got = drawn.raw[static_cast<usize>(y * kWidth + x)] / 255.0f;
                    off += std::abs(got - Expected(c, p, x, y)) > 0.012f ? 1 : 0;
                    dark += got < 0.95f ? 1 : 0;
                }
            }
            // A sample that lands on the line between two texels may take either.
            CHECK(off <= kPixels / 100);
            CHECK(dark > 100);
            // Bare sky takes none, nor does the wall 0.07 units from the slab,
            // unless the light's samples reach that far.
            CHECK(int{drawn.blurred[static_cast<usize>(10 * kWidth + 2)]} == 255);
            if (0.15f * c.light.radius < 0.07f)
                CHECK(int{drawn.blurred[static_cast<usize>(10 * kWidth + 20)]} == 255);
        }
    }
    if (!any)
        SKIP("no device");
}

TEST_CASE("The AO's blur stays on its surface", "[gfx][sc2-ssao]") {
    const auto device = gfx::CreateDevice(gfx::GfxApi::D3D11, false, /*software=*/true);
    if (!device)
        SKIP("no Direct3D 11 device");
    const Case c = Cases()[0];
    const Prepass p = MakePrepass(c.worldScale);
    const Drawn drawn = Draw(*device, c, p);
    const auto spread = [&](const std::vector<u8>& ao, i32 x) {
        i32 lo = 255, hi = 0;
        for (i32 y = 8; y < 40; ++y) {
            const i32 v = ao[static_cast<usize>(y * kWidth + x)];
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        return hi - lo;
    };
    // Beside the slab the noise goes; on it nothing leaks in from the wall.
    CHECK(spread(drawn.blurred, kWidth / 2 - 2) < spread(drawn.raw, kWidth / 2 - 2));
    CHECK(spread(drawn.raw, kWidth / 2) == 0);
    CHECK(spread(drawn.blurred, kWidth / 2) == 0);
}

TEST_CASE("The AO's constants are the light's, in game units", "[sc2-ssao]") {
    Case c;
    c.worldScale = 100.0f;
    c.parallel = true;
    Sc2SsaoConstants k = BuildSc2SsaoConstants(ViewOf(c));
    CHECK_THAT(k.coarse[0], WithinAbs(0.015, 1e-6));
    CHECK_THAT(k.coarse[2], WithinAbs(0.02, 1e-6));
    CHECK_THAT(k.detail[0], WithinAbs(0.00345, 1e-6));
    CHECK_THAT(k.unproject[2], WithinAbs(10.0, 1e-4));
    CHECK(k.size[2] == 18.0f);
    for (const auto& p : k.points)
        CHECK_THAT(p[0] * p[0] + p[1] * p[1] + p[2] * p[2], WithinAbs(1.0, 1e-5));
    c.light.separateDetail = false;
    k = BuildSc2SsaoConstants(ViewOf(c));
    CHECK(k.size[2] == 24.0f);
}

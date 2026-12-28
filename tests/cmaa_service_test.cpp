// Warcraft III's anti-aliasing, and with it the textures a pixel program
// writes: the four passes over one picture on every backend this computer has.
// They must agree, and with an install so must the game's own four programs.

#include <catch2/catch_test_macros.hpp>

#include "gfx/gfx.h"
#include "io/fetch_content_provider.h"
#include "io/file_content_provider.h"
#include "renderer/bls/bls_shader_cache.h"
#include "renderer/post_process/cmaa_service.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using renderer::post_process::CmaaService;

namespace {

// Odd, so the half-size passes round up.
constexpr i32 kWidth = 97;
constexpr i32 kHeight = 75;
constexpr std::array<const char*, 4> kPrograms = {"ffxcmaaedge0", "ffxcmaaedge1", "ffxcmaaedgecombine",
                                                  "ffxcmaaprocessandapply"};

using Colour = std::array<f32, 3>;

/// One texel of R11G11B10_FLOAT.
u32 Pack(const Colour& c) {
    const auto channel = [](f32 v, u32 mantissa) {
        u32 bits;
        std::memcpy(&bits, &v, 4);
        const i32 e = static_cast<i32>(bits >> 23) - 127 + 15;
        return v <= 0.0f || e <= 0 ? 0u : (static_cast<u32>(e) << mantissa) | ((bits & 0x7FFFFF) >> (23 - mantissa));
    };
    return channel(c[0], 6) | channel(c[1], 6) << 11 | channel(c[2], 5) << 22;
}

Colour Unpack(u32 v) {
    const auto channel = [](u32 bits, u32 mantissa) {
        const u32 e = bits >> mantissa, m = bits & ((1u << mantissa) - 1);
        return e == 0 ? 0.0f : std::ldexp(1.0f + static_cast<f32>(m) / static_cast<f32>(1u << mantissa),
                                          static_cast<i32>(e) - 15);
    };
    return {channel(v & 0x7FF, 6), channel(v >> 11 & 0x7FF, 6), channel(v >> 22, 5)};
}

/// A tilted bright shape past white, thin lines at slopes of their own, and a
/// corner too weak in contrast to count as an edge.
std::vector<u32> Picture() {
    std::vector<u32> out;
    for (i32 y = 0; y < kHeight; ++y) {
        for (i32 x = 0; x < kWidth; ++x) {
            const f32 u = static_cast<f32>(x), v = static_cast<f32>(y);
            Colour c = {0.125f, 0.1875f, 0.25f};
            if (v > 0.23f * u + 12.0f && v < 0.31f * u + 34.0f && u > 9.0f && u < 70.0f)
                c = {1.5f, 0.75f, 0.5f};
            if (std::abs(v - (70.0f - 0.62f * u)) < 0.7f)
                c = {0.25f, 1.0f, 0.5f};
            if (std::abs(u - 84.0f - 0.12f * v) < 0.6f)
                c = {1.0f, 1.0f, 1.0f};
            if (x < 12 && y < 9)
                c = {0.15625f, 0.1875f, 0.25f};
            out.push_back(Pack(c));
        }
    }
    return out;
}

const char* PackOf(gfx::GfxApi api) {
    switch (api) {
    case gfx::GfxApi::D3D12:
        return "d3d12/";
    case gfx::GfxApi::Vulkan:
        return "vulkan/";
    default:
        return "";
    }
}

void PutPrebuilt(io::FetchContentProvider& to, gfx::GfxApi api, const std::string& rel) {
    std::ifstream f(std::string(WDX_SOURCE_DIR) + "/prebuilt/shaders/" + PackOf(api) + rel, std::ios::binary);
    std::vector<u8> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    REQUIRE_FALSE(bytes.empty());
    to.Put(std::string("shaders/") + PackOf(api) + rel, std::move(bytes));
}

/// The picture after the service. Empty without a device that can.
std::vector<u32> Smooth(gfx::IGFXDevice& device, io::FetchContentProvider& programs, i32 runs = 1) {
    if (!CmaaService::Supported(device))
        return {};
    renderer::bls::BlsShaderCache cache(&device, &programs, device.GetApi());
    CmaaService cmaa;
    cmaa.Init(device, cache);
    REQUIRE(cmaa.IsReady());
    const std::vector<u32> picture = Picture();
    gfx::TextureDesc d;
    d.width = kWidth;
    d.height = kHeight;
    d.format = gfx::Format::R11G11B10_FLOAT;
    d.usage = gfx::TextureUsage::ShaderResource | gfx::TextureUsage::RenderTarget | gfx::TextureUsage::CopySrc;
    std::vector<u8> bytes;
    // The last frame's edges are still in the textures of the second.
    for (i32 i = 0; i < runs; ++i) {
        const gfx::TextureHandle scene = device.CreateTexture(d, picture.data());
        REQUIRE(scene != gfx::TextureHandle::Invalid);
        REQUIRE(cmaa.Run(device.GetImmediateContext(), scene, d.format, kWidth, kHeight));
        REQUIRE(device.ReadbackTexture(scene, kWidth, kHeight, bytes));
        device.Destroy(scene);
    }
    REQUIRE(bytes.size() == picture.size() * 4);
    std::vector<u32> out(picture.size());
    std::memcpy(out.data(), bytes.data(), bytes.size());
    device.WaitIdle();
    return out;
}

/// The pixels more than @p step apart.
usize Apart(const std::vector<u32>& a, const std::vector<u32>& b, f32 step = 0.0f) {
    usize apart = 0;
    for (usize i = 0; i < a.size(); ++i) {
        const Colour x = Unpack(a[i]), y = Unpack(b[i]);
        f32 worst = 0.0f;
        for (usize c = 0; c < 3; ++c)
            worst = std::max(worst, std::abs(x[c] - y[c]));
        apart += worst > step ? 1 : 0;
    }
    return apart;
}

std::vector<u32> Prebuilt(gfx::GfxApi api, bool software = false, i32 runs = 1) {
    const auto device = gfx::CreateDevice(api, /*enableValidation=*/false, software);
    if (!device)
        return {};
    io::FetchContentProvider programs;
    PutPrebuilt(programs, api, "vs/sprite.bls");
    for (const char* p : kPrograms)
        PutPrebuilt(programs, api, std::string("ps/") + p + ".bls");
    return Smooth(*device, programs, runs);
}

} // namespace

TEST_CASE("CMAA smooths the steps and leaves the rest alone", "[gfx][cmaa]") {
    const std::vector<u32> before = Picture();
    const std::vector<u32> after = Prebuilt(gfx::GfxApi::D3D11, /*software=*/true);
    if (after.empty())
        SKIP("no Direct3D 11 device");
    usize changed = 0, faraway = 0;
    for (i32 y = 0; y < kHeight; ++y) {
        for (i32 x = 0; x < kWidth; ++x) {
            const usize at = static_cast<usize>(y * kWidth + x);
            if (before[at] == after[at])
                continue;
            ++changed;
            // An odd picture's last corner darkens, under the game's programs too:
            // both of its neighbours are outside.
            bool edge = x == kWidth - 1 && y == kHeight - 1;
            for (i32 j = std::max(0, y - 1); j <= std::min(kHeight - 1, y + 1); ++j) {
                for (i32 i = std::max(0, x - 1); i <= std::min(kWidth - 1, x + 1); ++i)
                    edge = edge || before[static_cast<usize>(j * kWidth + i)] != before[at];
            }
            faraway += edge ? 0 : 1;
        }
    }
    CHECK(changed > 100);
    CHECK(faraway == 0);
}

TEST_CASE("CMAA draws the same picture on every backend", "[gfx][cmaa]") {
    const std::vector<u32> warp = Prebuilt(gfx::GfxApi::D3D11, /*software=*/true);
    if (warp.empty())
        SKIP("no Direct3D 11 device");
    for (gfx::GfxApi api : {gfx::GfxApi::D3D11, gfx::GfxApi::D3D12, gfx::GfxApi::Vulkan}) {
        INFO("backend " << static_cast<i32>(api));
        const std::vector<u32> once = Prebuilt(api);
        if (once.empty()) {
            WARN("backend " << static_cast<i32>(api) << " has no device that can");
            continue;
        }
        // Two edges may smooth one pixel, and which of them writes last is the
        // device's: a few of the 7275 may differ. The step is the five-bit
        // channel's at the brightest value here.
        CHECK(Apart(warp, once, 1.0f / 32.0f) <= 36);
        CHECK(Apart(once, Prebuilt(api, false, 3)) <= 36);
    }
}

TEST_CASE("our CMAA programs draw what the game's do", "[gfx][cmaa][install]") {
    const auto device = gfx::CreateDevice(gfx::GfxApi::D3D11, false, /*software=*/true);
    if (!device)
        SKIP("no Direct3D 11 device");
    io::FileContentProvider install;
    io::FetchContentProvider programs;
    PutPrebuilt(programs, gfx::GfxApi::D3D11, "vs/sprite.bls");
    for (const char* p : kPrograms) {
        const std::string path = std::string("shaders/ps/") + p + ".bls";
        std::optional<std::vector<u8>> bytes = install.ReadFile("war3.w3mod:" + path);
        if (!bytes || bytes->empty())
            SKIP("no Warcraft III install");
        programs.Put(path, std::move(*bytes));
    }
    CHECK(Apart(Prebuilt(gfx::GfxApi::D3D11, true), Smooth(*device, programs)) == 0);
}

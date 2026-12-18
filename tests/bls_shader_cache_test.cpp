// BlsShaderCache creates a permutation's shader on first use, once, and shares
// one shader between permutations with the same bytes. The web viewer's boot
// rests on it: a bundle carries hundreds of permutations and creating them all
// at init cost seconds (WEB_VIEWER_LOAD_TIME_PLAN.md L1).

#include <catch2/catch_test_macros.hpp>

#include "bls/bls_shader_cache.h"
#include "io/fetch_content_provider.h"

#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace whiteout::flakes;
using renderer::bls::BlsShader;
using renderer::bls::BlsShaderCache;

namespace {

// Counts shader creation and destruction; every other call is unreachable here.
class CountingDevice final : public gfx::IGFXDevice {
public:
    u64 created = 0;
    std::map<u64, int> destroyed; // handle -> times destroyed

    gfx::ShaderHandle CreateShader(gfx::ShaderStage, const void*, usize) override {
        return static_cast<gfx::ShaderHandle>(++created);
    }
    void Destroy(gfx::ShaderHandle h) override { ++destroyed[static_cast<u64>(h)]; }
    gfx::GfxApi GetApi() const override { return gfx::GfxApi::WebGPU; }

    gfx::BufferHandle CreateBuffer(const gfx::BufferDesc&, const void*) override { return {}; }
    gfx::TextureHandle CreateTexture(const gfx::TextureDesc&, const void*) override { return {}; }
    gfx::PipelineHandle CreateGraphicsPipeline(const gfx::GraphicsPipelineDesc&) override { return {}; }
    gfx::PipelineHandle CreateComputePipeline(const gfx::ComputePipelineDesc&) override { return {}; }
    gfx::SamplerHandle CreateSampler(const gfx::SamplerDesc&) override { return {}; }
    void Destroy(gfx::BufferHandle) override {}
    void Destroy(gfx::TextureHandle) override {}
    void Destroy(gfx::PipelineHandle) override {}
    void Destroy(gfx::SamplerHandle) override {}
    void UpdateBuffer(gfx::BufferHandle, const void*, usize) override {}
    void* MapBuffer(gfx::BufferHandle) override { return nullptr; }
    void UnmapBuffer(gfx::BufferHandle) override {}
    gfx::SwapChainHandle CreateSwapChain(void*, i32, i32, gfx::Format) override { return {}; }
    void ResizeSwapChain(gfx::SwapChainHandle, i32, i32) override {}
    void DestroySwapChain(gfx::SwapChainHandle) override {}
    void Present(gfx::SwapChainHandle) override {}
    void WaitIdle() override {}
    gfx::TextureHandle GetSwapChainBackBuffer(gfx::SwapChainHandle) override { return {}; }
    gfx::TextureHandle GetSwapChainBackBufferLinear(gfx::SwapChainHandle) override { return {}; }
    gfx::Format GetSwapChainFormat(gfx::SwapChainHandle) const override { return {}; }
    gfx::TextureHandle CreateColorTarget(i32, i32, gfx::Format) override { return {}; }
    gfx::TextureHandle CreateDepthTarget(i32, i32, gfx::Format) override { return {}; }
    bool IsTextureSrgb(gfx::TextureHandle) const override { return false; }
    gfx::IGFXCommandList* GetImmediateContext() override { return nullptr; }
    const char* GetDeviceName() const override { return "counting"; }
    gfx::Format PreferredDepthStencilFormat() const override { return {}; }
};

std::vector<u8> ReadPrebuilt(const char* rel) {
    std::ifstream f(std::string(WDX_SOURCE_DIR) + "/prebuilt/shaders/" + rel, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::string_view BytesOf(const BlsShader& s, usize i) {
    const auto span = s.container.Permute(i).dxbc;
    return {reinterpret_cast<const char*>(span.data()), span.size()};
}

} // namespace

TEST_CASE("bls shader cache creates each shader on first use, once", "[bls]") {
    std::vector<u8> bundle = ReadPrebuilt("webgpu/ps/hd.bls");
    REQUIRE_FALSE(bundle.empty());
    io::FetchContentProvider provider;
    provider.Put("shaders/webgpu/ps/hd.bls", std::move(bundle));
    CountingDevice device;
    BlsShaderCache cache(&device, &provider, gfx::GfxApi::WebGPU);

    BlsShader* hd = cache.Acquire(gfx::ShaderStage::Pixel, "hd");
    REQUIRE(hd);
    const usize count = hd->PermuteCount();
    REQUIRE(count > 1);
    CHECK(device.created == 0);

    // Which permutations carry bytes, and which bytes repeat.
    usize firstCarried = count, empty = count, shared = count, sharedWith = count;
    std::map<std::string_view, usize> firstByBytes;
    for (usize i = 0; i < count; ++i) {
        const std::string_view b = BytesOf(*hd, i);
        if (b.empty()) {
            if (empty == count) empty = i;
            continue;
        }
        if (firstCarried == count) firstCarried = i;
        auto [it, fresh] = firstByBytes.try_emplace(b, i);
        if (!fresh && shared == count) {
            shared = i;
            sharedWith = it->second;
        }
    }
    REQUIRE(firstCarried < count);

    SECTION("a permutation is created once") {
        const gfx::ShaderHandle h = hd->Handle(firstCarried);
        CHECK(h != gfx::ShaderHandle::Invalid);
        CHECK(device.created == 1);
        CHECK(hd->Handle(firstCarried) == h);
        CHECK(device.created == 1);
    }

    SECTION("out of range and empty permutations create nothing") {
        CHECK(hd->Handle(count) == gfx::ShaderHandle::Invalid);
        if (empty < count)
            CHECK(hd->Handle(empty) == gfx::ShaderHandle::Invalid);
        CHECK(device.created == 0);
    }

    SECTION("permutations with the same bytes share one shader") {
        REQUIRE(shared < count); // the bundle has a repeat to share
        const gfx::ShaderHandle h = hd->Handle(sharedWith);
        CHECK(hd->Handle(shared) == h);
        CHECK(device.created == 1);
    }

    SECTION("touching every permutation creates one shader per distinct bytes") {
        for (usize i = 0; i < count; ++i)
            hd->Handle(i);
        CHECK(device.created == firstByBytes.size());
    }

    SECTION("release destroys each created shader once") {
        for (usize i = 0; i < count; i += 3)
            hd->Handle(i);
        const u64 created = device.created;
        REQUIRE(created > 0);

        // A second holder keeps it alive.
        REQUIRE(cache.Acquire(gfx::ShaderStage::Pixel, "hd") == hd);
        cache.Release(hd);
        CHECK(device.destroyed.empty());

        cache.Release(hd);
        CHECK(device.destroyed.size() == created);
        for (const auto& [handle, times] : device.destroyed)
            CHECK(times == 1);
    }
}

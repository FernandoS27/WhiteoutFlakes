// Buffers sharing graphics memory blocks on D3D12 (PERFORMANCE_FIX_DESIGN.md
// 7.2): ranges never overlap and join again, and every buffer holds its own
// bytes through thousands of creations, writes and removals, wherever in a
// block it lies. Without a D3D12 device the device cases skip.

#include "gfx/common/range_allocator.h"
#include "gfx/gfx.h"

#include <d3dcompiler.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <vector>

using namespace whiteout::flakes;
using gfx::BufferUsage;

TEST_CASE("ranges of a block never overlap and join when given back", "[gfx]") {
    constexpr u64 kCapacity = 1 << 20;
    gfx::RangeAllocator ranges(kCapacity);
    CHECK(ranges.Empty());
    CHECK(ranges.Take(kCapacity + 1, 1) == gfx::RangeAllocator::kNone);

    std::mt19937 random(7);
    std::map<u64, u64> taken;
    usize refused = 0;
    for (int step = 0; step < 20000; ++step) {
        if (random() % 5 < 3 || taken.empty()) {
            const u64 size = 1 + random() % 9000;
            const u64 alignment = u64{1} + random() % 200;
            const u64 at = ranges.Take(size, alignment);
            if (at == gfx::RangeAllocator::kNone) {
                ++refused;
                continue;
            }
            REQUIRE(at % alignment == 0);
            REQUIRE(at + size <= kCapacity);
            const auto [it, fresh] = taken.emplace(at, size);
            REQUIRE(fresh);
            if (it != taken.begin())
                REQUIRE(std::prev(it)->first + std::prev(it)->second <= at);
            if (std::next(it) != taken.end())
                REQUIRE(at + size <= std::next(it)->first);
        } else {
            auto it = std::next(taken.begin(), static_cast<i64>(random() % taken.size()));
            ranges.Give(it->first, it->second);
            taken.erase(it);
        }
        REQUIRE_FALSE(ranges.Empty() != taken.empty());
    }
    CHECK(refused > 0);
    for (const auto& [at, size] : taken)
        ranges.Give(at, size);
    CHECK(ranges.Empty());
    CHECK(ranges.Take(kCapacity, 1) == 0);
}

namespace {

std::unique_ptr<gfx::IGFXDevice> Device() {
    return gfx::CreateDevice(gfx::GfxApi::D3D12);
}

/// Ends the commands recorded so far and waits for the card.
void Finish(gfx::IGFXDevice& device) {
    const gfx::TextureHandle target = device.CreateColorTarget(4, 4, gfx::Format::R8G8B8A8_UNORM);
    std::vector<u8> pixels;
    REQUIRE(device.ReadbackTexture(target, 4, 4, pixels));
    device.Destroy(target);
}

std::vector<u8> Bytes(std::mt19937& random, usize size) {
    std::vector<u8> out(size);
    for (u8& byte : out)
        byte = static_cast<u8>(random());
    return out;
}

gfx::ShaderHandle Shader(gfx::IGFXDevice& device, gfx::ShaderStage stage, const char* source) {
    ID3DBlob* code = nullptr;
    REQUIRE(SUCCEEDED(D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, "main",
                                 stage == gfx::ShaderStage::Vertex ? "vs_5_0" : "ps_5_0", 0, 0, &code, nullptr)));
    const auto shader = device.CreateShader(stage, code->GetBufferPointer(), code->GetBufferSize());
    code->Release();
    return shader;
}

} // namespace

TEST_CASE("every buffer of a block keeps its own bytes", "[gfx][d3d12]") {
    const auto device = Device();
    if (!device)
        SKIP("no D3D12 device");
    struct Held {
        gfx::BufferHandle handle;
        std::vector<u8> bytes;
    };
    std::mt19937 random(11);
    std::vector<Held> held;
    const auto create = [&] {
        static constexpr u32 kStrides[] = {0, 4, 12, 20, 48, 80, 176};
        const u32 stride = kStrides[random() % std::size(kStrides)];
        gfx::BufferDesc desc{};
        desc.usage = stride ? BufferUsage::ShaderResource
                            : (random() % 2 ? BufferUsage::Vertex : BufferUsage::Index);
        desc.elementStride = stride;
        // Mostly small, as a model's parts are, and some past a whole block.
        const usize most = random() % 40 == 0 ? 12u << 20 : 40000u;
        desc.size = std::max<usize>(stride ? stride : 4, random() % most / (stride ? stride : 4) * (stride ? stride : 4));
        Held h{gfx::BufferHandle::Invalid, Bytes(random, desc.size)};
        h.handle = device->CreateBuffer(desc, h.bytes.data());
        REQUIRE(h.handle != gfx::BufferHandle::Invalid);
        held.push_back(std::move(h));
    };
    const auto check = [&] {
        auto* cmd = device->GetImmediateContext();
        std::vector<gfx::BufferHandle> read;
        for (const Held& h : held) {
            read.push_back(device->CreateBuffer({.size = h.bytes.size(), .usage = BufferUsage::CpuReadable}, nullptr));
            cmd->CopyBuffer(read.back(), h.handle);
        }
        Finish(*device);
        usize wrong = 0;
        for (usize i = 0; i < held.size(); ++i) {
            const void* p = device->MapBuffer(read[i]);
            REQUIRE(p);
            wrong += std::memcmp(p, held[i].bytes.data(), held[i].bytes.size()) != 0;
            device->UnmapBuffer(read[i]);
            device->Destroy(read[i]);
        }
        CHECK(wrong == 0);
    };

    for (int round = 0; round < 6; ++round) {
        for (int i = 0; i < 150; ++i)
            create();
        // Written again, twice in a row and only in part: the last one stays.
        for (int i = 0; i < 60; ++i) {
            Held& h = held[random() % held.size()];
            for (int twice = 0; twice < 2; ++twice) {
                const std::vector<u8> part = Bytes(random, 1 + random() % h.bytes.size());
                std::memcpy(h.bytes.data(), part.data(), part.size());
                device->UpdateBuffer(h.handle, part.data(), part.size());
            }
        }
        check();
        // Let go of, some before the card is done with them.
        for (int i = 0; i < 100; ++i) {
            const usize at = random() % held.size();
            device->Destroy(held[at].handle);
            held.erase(held.begin() + static_cast<i64>(at));
            if (i % 3 == 0)
                create();
        }
        check();
    }
    for (const Held& h : held)
        device->Destroy(h.handle);
}

TEST_CASE("a shader reads a buffer from its first element", "[gfx][d3d12]") {
    const auto device = Device();
    if (!device)
        SKIP("no D3D12 device");
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = Shader(*device, gfx::ShaderStage::Vertex, R"(
float4 main(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
})");
    desc.ps = Shader(*device, gfx::ShaderStage::Pixel, R"(
StructuredBuffer<float3> rows : register(t0);
float4 main(float4 pos : SV_Position) : SV_Target {
    uint count, stride;
    rows.GetDimensions(count, stride);
    return float4(rows[0].x, rows[1].y, rows[2].z, count == 3 ? 1 : 0);
})");
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rtvFormat = gfx::Format::R8G8B8A8_UNORM;
    desc.dsvFormat = gfx::Format::Unknown;
    const gfx::PipelineHandle pso = device->CreateGraphicsPipeline(desc);
    REQUIRE(pso != gfx::PipelineHandle::Invalid);

    const std::vector<u8> between(1000, 0xFF);
    for (int i = 1; i <= 8; ++i) {
        const f32 r = static_cast<f32>(i) / 8.0f, g = 1.0f - r, b = r * 0.5f;
        const f32 rows[9] = {r, 0, 0, 0, g, 0, 0, 0, b};
        device->CreateBuffer({.size = between.size() + static_cast<usize>(i), .usage = BufferUsage::Vertex},
                             between.data());
        const auto buffer = device->CreateBuffer(
            {.size = sizeof(rows), .elementStride = 12, .usage = BufferUsage::ShaderResource}, rows);
        const auto target = device->CreateColorTarget(4, 4, gfx::Format::R8G8B8A8_UNORM);
        auto* cmd = device->GetImmediateContext();
        const f32 clear[4] = {0, 0, 0, 0};
        cmd->BeginRenderPass(target, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
        cmd->SetViewport({0, 0, 4, 4, 0, 1});
        cmd->SetScissor({0, 0, 4, 4});
        cmd->BindPipeline(pso);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, buffer);
        cmd->Draw(3);
        cmd->EndRenderPass();
        std::vector<u8> pixels;
        REQUIRE(device->ReadbackTexture(target, 4, 4, pixels));
        const auto shows = [](u8 got, f32 want) {
            return std::abs(static_cast<int>(got) - static_cast<int>(want * 255.0f + 0.5f)) <= 1;
        };
        CHECK(shows(pixels[0], r));
        CHECK(shows(pixels[1], g));
        CHECK(shows(pixels[2], b));
        CHECK(pixels[3] == 255);
        device->Destroy(target);
    }
}

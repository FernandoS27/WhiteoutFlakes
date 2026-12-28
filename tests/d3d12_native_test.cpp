// Native programs on D3D12 (gfx/gfx_native.h, D4_ROUTE_B_PLAN.md P11): a
// program reads its own registers, b5 at an offset, t3, s2; a compute program
// writes a volume a pixel program then reads. The programs are compiled here
// from HLSL (DXBC; the root signature is the same for DXIL).
//
// `[install]`: every Diablo IV frame program of the plan's §2, read from the
// install, makes a pipeline on the native root signature. Without a D3D12
// device or an install, the cases skip.

#include <catch2/catch_test_macros.hpp>

#include "gfx/gfx.h"
#include "gfx/gfx_native.h"
#include "io/d4/d4_asset_cache.h"
#include "io/file_content_provider.h"

#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/shader.h>

#include <d3dcompiler.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using whiteout::sno::SnoGroup;

namespace {

std::vector<u8> Compile(const char* source, const char* target) {
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, "main",
                                  target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    std::vector<u8> out;
    if (SUCCEEDED(hr) && code) {
        const auto* p = static_cast<const u8*>(code->GetBufferPointer());
        out.assign(p, p + code->GetBufferSize());
    } else if (errors) {
        UNSCOPED_INFO(static_cast<const char*>(errors->GetBufferPointer()));
    }
    if (code)
        code->Release();
    if (errors)
        errors->Release();
    return out;
}

constexpr const char* kVs = R"(
float4 main(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
})";

constexpr const char* kPs = R"(
cbuffer Scale : register(b5) { float4 scale; };
Texture2D<float4> tex : register(t3);
SamplerState smp : register(s2);
float4 main(float4 pos : SV_Position) : SV_Target {
    return tex.SampleLevel(smp, float2(0.5, 0.5), 0) * scale;
})";

constexpr const char* kCs = R"(
cbuffer K : register(b1) { float4 k; };
Texture3D<float4> src : register(t0);
RWTexture3D<float4> dst : register(u0);
[numthreads(2, 2, 2)] void main(uint3 id : SV_DispatchThreadID) { dst[id] = src[id] * k.x; })";

constexpr const char* kPsVolume = R"(
cbuffer At : register(b0) { int4 at; };
Texture3D<float4> vol : register(t7);
float4 main(float4 pos : SV_Position) : SV_Target { return vol.Load(int4(at.xyz, 0)); })";

// b2 is another buffer in each stage; the vertex stage reads a buffer as t37.
constexpr const char* kVsStaged = R"(
cbuffer K : register(b2) { float4 k; };
Buffer<float4> rows : register(t37);
struct Out { float4 pos : SV_Position; float4 row : ROW; };
Out main(uint id : SV_VertexID) {
    Out o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    o.row = rows[(uint)k.x];
    return o;
})";

// Past the edge s4 repeats and s7 is empty; nothing is bound at t35 or t61.
constexpr const char* kPsStaged = R"(
cbuffer K : register(b2) { float4 k; };
Texture2D<float4> tex : register(t60);
Texture3D<float4> fog : register(t35);
TextureCubeArray<float4> sky : register(t61);
SamplerState repeat : register(s4);
SamplerState edge : register(s7);
float4 main(float4 pos : SV_Position, float4 row : ROW) : SV_Target {
    float4 empty = fog.SampleLevel(repeat, float3(0, 0, 0), 0) +
                   sky.SampleLevel(repeat, float4(1, 0, 0, 0), 0);
    return float4(tex.SampleLevel(repeat, float2(1.5, 0.5), 0).x * k.x,
                  tex.SampleLevel(edge, float2(3.5, 0.5), 0).x + empty.x, row.zw);
})";

// The third of a line's four texels, and the second of the two below them.
constexpr const char* kPsLine = R"(
Texture1D<float4> ramp : register(t63);
SamplerState edge : register(s7);
float4 main(float4 pos : SV_Position, float4 row : ROW) : SV_Target {
    return float4(ramp.SampleLevel(edge, 0.625, 0).xy, ramp.SampleLevel(edge, 0.75, 1).xy);
})";

std::unique_ptr<gfx::IGFXDevice> Device(bool validated = false) {
    auto device = gfx::CreateDevice(gfx::GfxApi::D3D12, validated);
    if (device && !device->NativeDxil())
        device.reset();
    return device;
}

gfx::BufferHandle Constants(gfx::IGFXDevice& device, const void* data, u32 size) {
    return device.CreateBuffer(
        {.size = size, .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable}, data);
}

gfx::GraphicsPipelineDesc ScreenPass(gfx::ShaderHandle vs, gfx::ShaderHandle ps) {
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs;
    desc.ps = ps;
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rtvFormat = gfx::Format::R8G8B8A8_UNORM;
    desc.dsvFormat = gfx::Format::Unknown;
    return desc;
}

// Draws a full-screen triangle into a 4x4 target and reads its first pixel.
std::array<int, 4> DrawPixel(gfx::IGFXDevice& device, gfx::PipelineHandle pso,
                             void (*bind)(gfx::INativeDxilCommands&, void*), void* user) {
    const gfx::TextureHandle target = device.CreateColorTarget(4, 4, gfx::Format::R8G8B8A8_UNORM);
    auto* cmd = device.GetImmediateContext();
    const f32 clear[4] = {0, 0, 0, 0};
    cmd->BeginRenderPass(target, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
    cmd->SetViewport({0, 0, 4, 4, 0, 1});
    cmd->SetScissor({0, 0, 4, 4});
    cmd->BindPipeline(pso);
    bind(*cmd->NativeDxil(), user);
    cmd->Draw(3);
    cmd->EndRenderPass();
    std::vector<u8> rgba;
    REQUIRE(device.ReadbackTexture(target, 4, 4, rgba));
    device.Destroy(target);
    return {rgba[0], rgba[1], rgba[2], rgba[3]};
}

bool Near(const std::array<int, 4>& got, const std::array<int, 4>& want) {
    for (int i = 0; i < 4; ++i)
        if (std::abs(got[i] - want[i]) > 1)
            return false;
    return true;
}

} // namespace

TEST_CASE("A native pipeline reads its own registers", "[gfx][d3d12]") {
    auto device = Device();
    if (!device)
        SKIP("no D3D12 device");
    auto* native = device->NativeDxil();
    const std::vector<u8> vs = Compile(kVs, "vs_5_0"), ps = Compile(kPs, "ps_5_0");
    REQUIRE((!vs.empty() && !ps.empty()));
    const auto vsh = device->CreateShader(gfx::ShaderStage::Vertex, vs.data(), vs.size());
    const auto psh = device->CreateShader(gfx::ShaderStage::Pixel, ps.data(), ps.size());
    const gfx::PipelineHandle pso = native->CreateNativeGraphicsPipeline(ScreenPass(vsh, psh));
    REQUIRE(pso != gfx::PipelineHandle::Invalid);

    gfx::TextureDesc td{};
    td.width = td.height = 1;
    const u8 texel[4] = {255, 128, 64, 255};
    const gfx::TextureHandle tex = device->CreateTexture(td, texel);
    // The scale sits at 256 bytes in: the register reads from its offset.
    std::array<f32, 128> rows{};
    rows[64] = rows[65] = 0.5f;
    rows[66] = rows[67] = 1.0f;
    const gfx::BufferHandle cb = Constants(*device, rows.data(), sizeof(rows));
    const gfx::SamplerHandle smp = device->CreateSampler({.minFilter = gfx::Filter::Point,
                                                          .magFilter = gfx::Filter::Point});
    struct Bound {
        gfx::BufferHandle cb;
        gfx::TextureHandle tex;
        gfx::SamplerHandle smp;
    } bound{cb, tex, smp};
    const auto pixel = DrawPixel(*device, pso, [](gfx::INativeDxilCommands& n, void* u) {
        const auto& b = *static_cast<Bound*>(u);
        n.SetConstants(5, b.cb, 256);
        n.SetTexture(3, b.tex);
        n.SetSampler(2, b.smp);
    }, &bound);
    CHECK(Near(pixel, {128, 64, 64, 255}));

    SECTION("an unbound register reads zero") {
        const auto none = DrawPixel(*device, pso, [](gfx::INativeDxilCommands& n, void*) { n.Reset(); },
                                    nullptr);
        CHECK(Near(none, {0, 0, 0, 0}));
    }

    device->Destroy(pso);
    device->Destroy(tex);
    device->Destroy(cb);
    device->Destroy(smp);
}

TEST_CASE("A staged pipeline reads a picture of one row as a line", "[gfx][d3d12]") {
    // Validated, since the line is a resource copied from another kind of one.
    auto device = Device(true);
    if (!device)
        SKIP("no D3D12 device");
    auto* native = device->NativeDxil();
    const std::vector<u8> vs = Compile(kVsStaged, "vs_5_0"), ps = Compile(kPsLine, "ps_5_0");
    REQUIRE((!vs.empty() && !ps.empty()));
    const gfx::NativeSampler samplers[] = {{7, gfx::NativeAddress::Clamp, gfx::NativeAddress::Clamp}};
    const auto vsh = device->CreateShader(gfx::ShaderStage::Vertex, vs.data(), vs.size());
    const auto psh = device->CreateShader(gfx::ShaderStage::Pixel, ps.data(), ps.size());
    const gfx::PipelineHandle pso =
        native->CreateStagedPipeline(ScreenPass(vsh, psh), native->CreateStagedLayout(samplers));
    REQUIRE(pso != gfx::PipelineHandle::Invalid);

    struct Bound {
        gfx::BufferHandle constants, rows;
        gfx::TextureHandle tex;
    } bound;
    const f32 zeros[8] = {};
    bound.constants = Constants(*device, zeros, sizeof(zeros));
    bound.rows = device->CreateBuffer(
        {.size = sizeof(zeros),
         .elementStride = 16,
         .usage = gfx::BufferUsage::ShaderResource | gfx::BufferUsage::CpuWritable},
        zeros);
    const auto read = [&](i32 height, const u8* texels) {
        gfx::TextureDesc td{};
        td.width = 4;
        td.height = height;
        td.mipLevels = 2;
        bound.tex = device->CreateTexture(td, texels);
        std::array<int, 4> pixel{};
        // Twice: the second time it is there already.
        for (int i = 0; i < 2; ++i)
            pixel = DrawPixel(*device, pso, [](gfx::INativeDxilCommands& n, void* u) {
                const auto& b = *static_cast<Bound*>(u);
                n.SetStageConstants(gfx::ShaderStage::Vertex, 2, b.constants);
                n.SetStagedBuffer(37, b.rows);
                n.SetStagedTexture(63, gfx::NativeShape::Line, b.tex);
            }, &bound);
        device->Destroy(bound.tex);
        return pixel;
    };
    const u8 row[6 * 4] = {0, 0, 0, 0, 0, 0, 0, 0, 200, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 50, 150, 0, 0};
    CHECK(Near(read(1, row), {200, 100, 50, 150}));
    // More rows are no line, and read as nothing.
    const std::vector<u8> rows((4 * 2 + 2) * 4, 255);
    CHECK(Near(read(2, rows.data()), {0, 0, 0, 0}));

    device->Destroy(pso);
    device->Destroy(bound.constants);
    device->Destroy(bound.rows);
}

TEST_CASE("A staged pipeline keeps the two stages' constants apart", "[gfx][d3d12]") {
    auto device = Device();
    if (!device)
        SKIP("no D3D12 device");
    auto* native = device->NativeDxil();
    const std::vector<u8> vs = Compile(kVsStaged, "vs_5_0"), ps = Compile(kPsStaged, "ps_5_0");
    REQUIRE((!vs.empty() && !ps.empty()));
    const gfx::NativeSampler samplers[] = {
        {4, gfx::NativeAddress::Wrap, gfx::NativeAddress::Wrap},
        {7, gfx::NativeAddress::Border, gfx::NativeAddress::Border}};
    const gfx::NativeLayoutHandle layout = native->CreateStagedLayout(samplers);
    REQUIRE(layout != gfx::NativeLayoutHandle::Invalid);
    CHECK(native->CreateStagedPipeline({}, gfx::NativeLayoutHandle::Invalid) ==
          gfx::PipelineHandle::Invalid);
    const auto vsh = device->CreateShader(gfx::ShaderStage::Vertex, vs.data(), vs.size());
    const auto psh = device->CreateShader(gfx::ShaderStage::Pixel, ps.data(), ps.size());
    const gfx::PipelineHandle pso = native->CreateStagedPipeline(ScreenPass(vsh, psh), layout);
    REQUIRE(pso != gfx::PipelineHandle::Invalid);

    gfx::TextureDesc td{};
    td.width = td.height = 1;
    const u8 texel[4] = {255, 255, 255, 255};
    struct Bound {
        gfx::BufferHandle vs, ps, rows;
        gfx::TextureHandle tex;
    } bound;
    const f32 vsRow[4] = {1, 0, 0, 0}, psRow[4] = {0.5f, 0, 0, 0};
    bound.vs = Constants(*device, vsRow, sizeof(vsRow));
    bound.ps = Constants(*device, psRow, sizeof(psRow));
    const f32 rows[8] = {0, 0, 0, 0, 0, 0, 0.25f, 1};
    bound.rows = device->CreateBuffer(
        {.size = sizeof(rows),
         .elementStride = 16,
         .usage = gfx::BufferUsage::ShaderResource | gfx::BufferUsage::CpuWritable},
        rows);
    bound.tex = device->CreateTexture(td, texel);
    const auto bind = [](gfx::INativeDxilCommands& n, void* u) {
        const auto& b = *static_cast<Bound*>(u);
        n.SetStageConstants(gfx::ShaderStage::Vertex, 2, b.vs);
        n.SetStageConstants(gfx::ShaderStage::Pixel, 2, b.ps);
        n.SetStagedBuffer(37, b.rows);
        n.SetStagedTexture(60, gfx::NativeShape::Plane, b.tex);
        n.SetStagedTexture(35, gfx::NativeShape::Volume, gfx::TextureHandle::Invalid);
        // A plane where the program wants cubes is left out.
        n.SetStagedTexture(61, gfx::NativeShape::Cubes, b.tex);
    };
    CHECK(Near(DrawPixel(*device, pso, bind, &bound), {128, 0, 64, 255}));

    SECTION("a buffer reads its last write") {
        const f32 next[8] = {0, 0, 0, 0, 0, 0, 1, 0.5f};
        void* at = device->MapBuffer(bound.rows);
        REQUIRE(at);
        std::memcpy(at, next, sizeof(next));
        device->UnmapBuffer(bound.rows);
        CHECK(Near(DrawPixel(*device, pso, bind, &bound), {128, 0, 255, 128}));
    }

    device->Destroy(pso);
    device->Destroy(bound.tex);
    for (const auto b : {bound.vs, bound.ps, bound.rows})
        device->Destroy(b);
}

TEST_CASE("A native compute program writes a volume another program reads", "[gfx][d3d12]") {
    auto device = Device();
    if (!device)
        SKIP("no D3D12 device");
    auto* native = device->NativeDxil();
    const std::vector<u8> vs = Compile(kVs, "vs_5_0"), ps = Compile(kPsVolume, "ps_5_0"),
                          cs = Compile(kCs, "cs_5_0");
    REQUIRE((!vs.empty() && !ps.empty() && !cs.empty()));
    const auto csh = device->CreateShader(gfx::ShaderStage::Compute, cs.data(), cs.size());
    const gfx::PipelineHandle compute = native->CreateNativeComputePipeline({.cs = csh});
    REQUIRE(compute != gfx::PipelineHandle::Invalid);
    const auto vsh = device->CreateShader(gfx::ShaderStage::Vertex, vs.data(), vs.size());
    const auto psh = device->CreateShader(gfx::ShaderStage::Pixel, ps.data(), ps.size());
    const gfx::PipelineHandle draw = native->CreateNativeGraphicsPipeline(ScreenPass(vsh, psh));
    REQUIRE(draw != gfx::PipelineHandle::Invalid);

    // Texel (x, y, z) holds ((x + 1) / 8, (y + 1) / 8, (z + 1) / 8, 1 / 4).
    std::vector<f32> texels;
    for (int z = 0; z < 2; ++z)
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x)
                texels.insert(texels.end(), {(x + 1) / 8.0f, (y + 1) / 8.0f, (z + 1) / 8.0f, 0.25f});
    gfx::VolumeTextureDesc vd{.width = 2, .height = 2, .depth = 2,
                              .format = gfx::Format::R32G32B32A32_FLOAT};
    const gfx::TextureHandle src = device->CreateVolumeTexture(vd, texels.data());
    vd.storage = true;
    const gfx::TextureHandle dst = device->CreateVolumeTexture(vd, nullptr);
    REQUIRE((src != gfx::TextureHandle::Invalid && dst != gfx::TextureHandle::Invalid));
    const f32 k[4] = {2, 0, 0, 0};
    const gfx::BufferHandle kCb = Constants(*device, k, 256);
    const i32 at[4] = {1, 0, 1, 0};
    const gfx::BufferHandle atCb = Constants(*device, at, 256);

    auto* cmd = device->GetImmediateContext();
    cmd->BindPipeline(compute);
    cmd->NativeDxil()->Reset();
    cmd->NativeDxil()->SetConstants(1, kCb);
    cmd->NativeDxil()->SetTexture(0, src);
    cmd->NativeDxil()->SetStorage(0, dst);
    cmd->Dispatch(1, 1, 1);

    struct Bound {
        gfx::BufferHandle cb;
        gfx::TextureHandle vol;
    } bound{atCb, dst};
    const auto pixel = DrawPixel(*device, draw, [](gfx::INativeDxilCommands& n, void* u) {
        const auto& b = *static_cast<Bound*>(u);
        n.Reset();
        n.SetConstants(0, b.cb);
        n.SetTexture(7, b.vol);
    }, &bound);
    // (1, 0, 1) doubled: (0.5, 0.25, 0.5, 0.5).
    CHECK(Near(pixel, {128, 64, 128, 128}));

    for (auto p : {compute, draw})
        device->Destroy(p);
    for (auto t : {src, dst})
        device->Destroy(t);
    for (auto b : {kCb, atCb})
        device->Destroy(b);
}

namespace {

// An input layout the vertex program's ISG1 accepts, one element after
// another in slot 0; system values are left out.
std::vector<gfx::InputElement> LayoutOf(std::span<const u8> dxbc, std::vector<std::string>& names) {
    const auto rd = [&](size_t at) {
        u32 v = 0;
        if (at + 4 <= dxbc.size())
            std::memcpy(&v, &dxbc[at], 4);
        return v;
    };
    std::vector<gfx::InputElement> out;
    const u32 parts = rd(28);
    for (u32 i = 0; i < parts; ++i) {
        const u32 off = rd(32 + 4 * i);
        if (off + 8 > dxbc.size() || std::memcmp(&dxbc[off], "ISG1", 4) != 0)
            continue;
        const std::span<const u8> p = dxbc.subspan(off + 8, rd(off + 4));
        const auto rp = [&](size_t at) {
            u32 v = 0;
            if (at + 4 <= p.size())
                std::memcpy(&v, &p[at], 4);
            return v;
        };
        const u32 count = rp(0), first = rp(4);
        names.reserve(count);
        u32 offset = 0;
        for (u32 e = 0; e < count; ++e) {
            const size_t at = first + 32 * e;
            if (rp(at + 12) != 0)
                continue; // SV_VertexID, SV_InstanceID
            const u32 type = rp(at + 16), mask = p[at + 24];
            const u32 comps = mask & 8 ? 4 : mask & 4 ? 3 : mask & 2 ? 2 : 1;
            gfx::Format f = gfx::Format::R32G32B32A32_FLOAT;
            if (type == 3)
                f = comps == 1 ? gfx::Format::R32_FLOAT
                    : comps == 2 ? gfx::Format::R32G32_FLOAT
                    : comps == 3 ? gfx::Format::R32G32B32_FLOAT
                                 : gfx::Format::R32G32B32A32_FLOAT;
            else
                f = comps == 1 ? gfx::Format::R32_UINT : gfx::Format::R8G8B8A8_UINT;
            names.emplace_back(reinterpret_cast<const char*>(&p[rp(at + 4)]));
            out.push_back({names.back().c_str(), rp(at + 8), f, offset, 0});
            offset += 16;
        }
    }
    return out;
}

u32 TargetCount(std::span<const u8> dxbc) {
    const auto rd = [&](size_t at) {
        u32 v = 0;
        if (at + 4 <= dxbc.size())
            std::memcpy(&v, &dxbc[at], 4);
        return v;
    };
    for (u32 i = 0, parts = rd(28); i < parts; ++i) {
        const u32 off = rd(32 + 4 * i);
        if (off + 8 <= dxbc.size() && std::memcmp(&dxbc[off], "OSG1", 4) == 0)
            return rd(off + 8);
    }
    return 0;
}

} // namespace

TEST_CASE("Every Diablo IV frame program makes a native pipeline", "[d4][install][d3d12]") {
    auto device = Device();
    if (!device)
        SKIP("no D3D12 device");
    io::FileContentProvider reader;
    const std::string root = reader.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    io::D4AssetCache cache(&reader);
    const auto* game = cache.Game();
    REQUIRE(game);

    // D4_ROUTE_B_PLAN.md §2: the G-buffer, light and post programs, pass 0,
    // the first permutation.
    const char* const kShaders[] = {
        "hero_opaque", "hero_opaque_alphatest", "prop_def_gbuff_basic",
        "gbuffer_light_dir_shadow_cascade", "gbuffer_light_hero_cyl", "gbuffer_light_monster_cyl",
        "gbuffer_light_point", "gbuffer_light_spot", "gbuffer_light_capsule",
        "gbuffer_light_ibl_env_sh", "gbuffer_light_ibl_env", "ibl_splitsum_generate",
        "PostFX ToneMap DisplayMap", "PostFX Build CLUT BT709"};
    auto* native = device->NativeDxil();
    for (const char* name : kShaders) {
        INFO(name);
        const auto* entry = game->find(SnoGroup::Shader, name);
        REQUIRE(entry);
        const auto file = game->parseEntry(*entry);
        REQUIRE(file);
        const auto vs = whiteout::sno::d4::shaderProgram(*file, 0, 0, 0);
        const auto ps = whiteout::sno::d4::shaderProgram(*file, 0, 0, 1);
        const auto cs = whiteout::sno::d4::shaderProgram(*file, 0, 0, 2);
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
        std::vector<gfx::ShaderHandle> shaders;
        if (!cs.empty()) {
            shaders.push_back(device->CreateShader(gfx::ShaderStage::Compute, cs.data(), cs.size()));
            pso = native->CreateNativeComputePipeline({.cs = shaders.back()});
        } else {
            REQUIRE((!vs.empty() && !ps.empty()));
            shaders.push_back(device->CreateShader(gfx::ShaderStage::Vertex, vs.data(), vs.size()));
            shaders.push_back(device->CreateShader(gfx::ShaderStage::Pixel, ps.data(), ps.size()));
            std::vector<std::string> names;
            const auto layout = LayoutOf(vs, names);
            gfx::GraphicsPipelineDesc desc = ScreenPass(shaders[0], shaders[1]);
            desc.inputLayout = layout;
            desc.inputSlotStrides[0] = static_cast<u32>(16 * layout.size());
            desc.dsvFormat = gfx::Format::D24_UNORM_S8_UINT;
            desc.rtvFormat = gfx::Format::R16G16B16A16_FLOAT;
            const u32 targets = TargetCount(ps);
            REQUIRE((targets >= 1 && targets <= gfx::kMaxColorAttachments));
            desc.extraRtvCount = targets - 1;
            for (u32 t = 0; t + 1 < targets; ++t)
                desc.extraRtvFormats[t] = gfx::Format::R16G16B16A16_FLOAT;
            pso = native->CreateNativeGraphicsPipeline(desc);
        }
        CHECK(pso != gfx::PipelineHandle::Invalid);
        device->Destroy(pso);
        for (auto s : shaders)
            device->Destroy(s);
    }
}

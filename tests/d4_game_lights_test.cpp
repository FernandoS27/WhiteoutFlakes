// Route B's lights (D4_ROUTE_B_PLAN.md P13): the game's deferred programs
// light route B's G-buffer of a monster and an item.
//
// `[install]`: the sun alone agrees with route A's forward term (its BRDF, the
// G-buffer's F0, times the AO) pixel by pixel; the ambient and each effect
// light add light; the hero lights reach the hero's pixels and not the
// monster's. The light buffer is read a channel at a time through R32_FLOAT,
// which the readback takes. Without a D3D12 device or an install, the case
// skips.
//
// Our own frame programs (D4_EXACT_SHADERS_PLAN.md P21), from prebuilt/'s
// bundles, light the same G-buffer as the game's and map the same ramp. The
// passes that move the scene (D4GameScreenVectors, D4_VFX_PLAN.md V6) read a
// known picture where known vectors say.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <catch2/catch_test_macros.hpp>

#include "gfx/gfx.h"
#include "gfx/gfx_native.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_texture.h"
#include "io/file_content_provider.h"
#include "renderer/bls/bls_shader_cache.h"
#include "renderer/core/d4_display.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/profiles/diablo4/d4_game_display.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_lights.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_game_screen_vectors.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/textures/texture.h>

#include <d3dcompiler.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace whiteout::flakes;
namespace d4p = whiteout::flakes::renderer::profiles::diablo4;
namespace rm = whiteout::flakes::renderer::model;
namespace fx = whiteout::flakes::renderer::effects;
using GBuffer = d4p::D4GameGBuffer;
using Lights = d4p::D4GameLights;

namespace {

constexpr i32 kSize = 256;
constexpr usize kPixels = static_cast<usize>(kSize) * kSize;
constexpr f32 kPi = 3.14159265f;

std::unique_ptr<gfx::IGFXDevice> Device() {
    auto device = gfx::CreateDevice(gfx::GfxApi::D3D12);
    if (device && !device->NativeDxil())
        device.reset();
    return device;
}

gfx::TextureHandle Upload(gfx::IGFXDevice& device, io::IContentProvider& provider, const std::string& path) {
    const auto bundle = io::D4ReadTexture(provider, path);
    auto decoded = bundle ? io::D4DecodeTexture(*bundle) : std::nullopt;
    if (!decoded)
        return gfx::TextureHandle::Invalid;
    decoded->format(whiteout::textures::PixelFormat::RGBA8);
    gfx::TextureDesc td{};
    td.width = static_cast<i32>(decoded->width());
    td.height = static_cast<i32>(decoded->height());
    td.format = decoded->isSrgb() ? gfx::Format::R8G8B8A8_UNORM_SRGB : gfx::Format::R8G8B8A8_UNORM;
    return device.CreateTexture(td, decoded->mipData(0).data());
}

struct Piece {
    const d4p::D4Surface* surface = nullptr;
    const rm::MeshData* mesh = nullptr;
    gfx::BufferHandle vb = gfx::BufferHandle::Invalid;
    gfx::BufferHandle ib = gfx::BufferHandle::Invalid;
    std::vector<gfx::TextureHandle> textures;
};

struct Actor {
    std::shared_ptr<io::D4ModelAdapter> adapter;
    std::unique_ptr<d4p::D4SurfaceTable> table;
    std::vector<rm::MeshData> meshes;
    std::map<i32, gfx::TextureHandle> textures;
    std::vector<Piece> pieces;
    ModelBounds bounds;

    void Release(gfx::IGFXDevice& device) {
        for (const Piece& p : pieces) {
            device.Destroy(p.vb);
            device.Destroy(p.ib);
        }
        for (const auto& [idx, h] : textures)
            if (h != gfx::TextureHandle::Invalid)
                device.Destroy(h);
    }
};

Actor Open(gfx::IGFXDevice& device, io::FileContentProvider& reader, io::D4AssetCache& cache, const char* path) {
    Actor a;
    a.adapter = io::D4ModelAdapter::Load(ContentRef::FromPath(path), cache);
    REQUIRE(a.adapter);
    a.table = d4p::BuildD4SurfaceTable(*a.adapter);
    REQUIRE(a.table);
    a.meshes = a.adapter->GetMeshes();
    a.bounds = a.adapter->GetBounds();
    const auto list = a.adapter->GetTextures();
    for (const rm::MeshData& mesh : a.meshes) {
        const usize g = static_cast<usize>(mesh.geosetId);
        if (g >= a.adapter->Geosets().size() || a.adapter->Geosets()[g].material < 0)
            continue;
        const d4p::D4Surface* surf = a.table->Surface(static_cast<u32>(g));
        if (!surf || !surf->game)
            continue;
        Piece p;
        p.surface = surf;
        p.mesh = &mesh;
        p.vb = device.CreateBuffer({.size = static_cast<u32>(mesh.baked.data.size()), .usage = gfx::BufferUsage::Vertex},
                                   mesh.baked.data.data());
        p.ib = device.CreateBuffer({.size = static_cast<u32>(mesh.indices.size() * 4),
                                    .usage = gfx::BufferUsage::Index},
                                   mesh.indices.data());
        p.textures.assign(gfx::NativeDxilLimits::kTextures, gfx::TextureHandle::Invalid);
        for (usize t = 0; t < surf->gameTextures.size() && t < p.textures.size(); ++t) {
            const i32 idx = surf->gameTextures[t];
            if (idx < 0 || static_cast<usize>(idx) >= list.size())
                continue;
            auto found = a.textures.find(idx);
            if (found == a.textures.end())
                found = a.textures.emplace(idx, Upload(device, reader, list[static_cast<usize>(idx)].sharedKey)).first;
            p.textures[t] = found->second;
        }
        a.pieces.push_back(std::move(p));
    }
    return a;
}

GBuffer::Surface SurfaceOf(const Actor& a, const Piece& p) {
    GBuffer::Surface s;
    s.game = p.surface->game.get();
    s.textures = p.textures;
    s.look = &a.table->AppearanceOf(*p.surface);
    s.actorStencil = a.table->ActorStencil();
    s.vb = p.vb;
    s.ib = p.ib;
    s.indexCount = static_cast<u32>(p.mesh->indices.size());
    s.vertexCount = static_cast<u32>(p.mesh->baked.VertexCount());
    return s;
}

struct View {
    GBuffer::Frame frame;
    Vector3f eye, centre;
    f32 radius = 0.0f;
};

// The camera along @p dir (unit) from the bounds' centre, the bounds filling the view.
View ViewOn(const ModelBounds& b, const Vector3f& dir) {
    View v;
    v.centre = {(b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f, (b.min.z + b.max.z) * 0.5f};
    const f32 dx = b.max.x - b.min.x, dy = b.max.y - b.min.y, dz = b.max.z - b.min.z;
    v.radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    v.eye = {v.centre.x + 2.5f * v.radius * dir.x, v.centre.y + 2.5f * v.radius * dir.y,
             v.centre.z + 2.5f * v.radius * dir.z};
    v.frame.width = v.frame.height = kSize;
    v.frame.view = Matrix44f::look_at_rh(v.eye, v.centre, {0, 0, 1});
    v.frame.projection = Matrix44f::perspective_fov_rh(0.8f, 1.0f, 0.05f, 100.0f * v.radius);
    return v;
}

std::vector<u8> Compile(const char* source, const char* target) {
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, "main", target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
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

// One channel of t0 into R32_FLOAT: what the light programs load, in floats.
class ChannelReader {
public:
    explicit ChannelReader(gfx::IGFXDevice& device) : device_(device) {
        const std::vector<u8> vs = Compile(kVs, "vs_5_0");
        REQUIRE(!vs.empty());
        vs_ = device.CreateShader(gfx::ShaderStage::Vertex, vs.data(), vs.size());
        for (int c = 0; c < 4; ++c) {
            const std::string src = std::string("Texture2D<float4> t : register(t0);\n"
                                                "float main(float4 p : SV_Position) : SV_Target {\n"
                                                "    return t.Load(int3(p.xy, 0)).") +
                                    "xyzw"[c] + ";\n}\n";
            const std::vector<u8> ps = Compile(src.c_str(), "ps_5_0");
            REQUIRE(!ps.empty());
            ps_[c] = device.CreateShader(gfx::ShaderStage::Pixel, ps.data(), ps.size());
            gfx::GraphicsPipelineDesc desc{};
            desc.vs = vs_;
            desc.ps = ps_[c];
            desc.depthStencil.depthTest = false;
            desc.depthStencil.depthWrite = false;
            desc.rasterizer.cull = gfx::CullMode::None;
            desc.rtvFormat = gfx::Format::R32_FLOAT;
            desc.dsvFormat = gfx::Format::Unknown;
            pso_[c] = device.NativeDxil()->CreateNativeGraphicsPipeline(desc);
            REQUIRE(pso_[c] != gfx::PipelineHandle::Invalid);
        }
        target_ = device.CreateColorTarget(kSize, kSize, gfx::Format::R32_FLOAT);
        REQUIRE(target_ != gfx::TextureHandle::Invalid);
    }
    ~ChannelReader() {
        for (int c = 0; c < 4; ++c) {
            device_.Destroy(pso_[c]);
            device_.Destroy(ps_[c]);
        }
        device_.Destroy(vs_);
        device_.Destroy(target_);
    }

    std::vector<f32> Read(gfx::TextureHandle tex, int c) {
        auto* cmd = device_.GetImmediateContext();
        const f32 clear[4] = {0, 0, 0, 0};
        cmd->BeginRenderPass(target_, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
        cmd->SetViewport({0, 0, static_cast<f32>(kSize), static_cast<f32>(kSize), 0, 1});
        cmd->SetScissor({0, 0, kSize, kSize});
        cmd->BindPipeline(pso_[c]);
        cmd->NativeDxil()->Reset();
        cmd->NativeDxil()->SetTexture(0, tex);
        cmd->Draw(3);
        cmd->NativeDxil()->Reset();
        cmd->EndRenderPass();
        std::vector<u8> bytes;
        REQUIRE(device_.ReadbackTexture(target_, kSize, kSize, bytes));
        REQUIRE(bytes.size() >= kPixels * 4);
        std::vector<f32> out(kPixels);
        std::memcpy(out.data(), bytes.data(), kPixels * 4);
        return out;
    }
    std::vector<Vector3f> Rgb(gfx::TextureHandle tex) {
        const auto r = Read(tex, 0), g = Read(tex, 1), b = Read(tex, 2);
        std::vector<Vector3f> out(kPixels);
        for (usize p = 0; p < kPixels; ++p)
            out[p] = {r[p], g[p], b[p]};
        return out;
    }

private:
    gfx::IGFXDevice& device_;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_[4] = {};
    gfx::PipelineHandle pso_[4] = {};
    gfx::TextureHandle target_ = gfx::TextureHandle::Invalid;
};

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vector3f Unit(const Vector3f& v) {
    const f32 l = std::sqrt(Dot(v, v));
    return l > 0.0f ? Vector3f{v.x / l, v.y / l, v.z / l} : v;
}
// @p v's direction in @p m's frame (row vectors).
Vector3f Rotated(const Vector3f& v, const Matrix44f& m) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2]};
}

// What the light programs decode from the G-buffer, per pixel.
struct Decoded {
    std::vector<f32> depth, model;
    std::vector<Vector3f> n, albedo, rt2;
};

Decoded Decode(ChannelReader& reader, const GBuffer& gb, const Lights& lights) {
    Decoded d;
    d.depth = reader.Read(lights.DepthCopy(), 0);
    d.model = reader.Read(gb.Target(1), 3);
    const auto rt1 = reader.Rgb(gb.Target(1));
    d.rt2 = reader.Rgb(gb.Target(2));
    d.albedo = reader.Rgb(gb.Target(3));
    d.n.resize(kPixels);
    for (usize p = 0; p < kPixels; ++p) {
        // RT1's spheremap.
        const f32 fx = rt1[p].x * 4.0f - 2.0f, fy = rt1[p].y * 4.0f - 2.0f;
        const f32 f = fx * fx + fy * fy;
        const f32 g = std::sqrt(std::max(0.0f, 1.0f - f / 4.0f));
        d.n[p] = {fx * g, fy * g, 1.0f - f / 2.0f};
    }
    return d;
}

// Route A's D4DirectLight (d4_standard.slang), its F0 the G-buffer's, times the AO.
Vector3f SunTerm(const Decoded& d, usize p, const View& v, const Vector3f& l, const Vector3f& radiance) {
    const Matrix44f& P = v.frame.projection;
    const f32 dev = d.depth[p];
    const f32 z = (P.data[3][2] - P.data[3][3] * dev) / (P.data[2][3] * dev - P.data[2][2]);
    const f32 w = z * P.data[2][3] + P.data[3][3];
    const f32 ndcX = (static_cast<f32>(p % kSize) + 0.5f) / kSize * 2.0f - 1.0f;
    const f32 ndcY = 1.0f - (static_cast<f32>(p / kSize) + 0.5f) / kSize * 2.0f;
    const Vector3f pos{(ndcX * w - z * P.data[2][0]) / P.data[0][0], (ndcY * w - z * P.data[2][1]) / P.data[1][1], z};
    const Vector3f view = Unit({-pos.x, -pos.y, -pos.z});
    const Vector3f n = d.n[p];
    const f32 ndotl = std::clamp(Dot(n, l), 0.0f, 1.0f);
    if (ndotl <= 0.0f)
        return {0, 0, 0};
    const Vector3f h = Unit({l.x + view.x, l.y + view.y, l.z + view.z});
    const f32 ndoth = std::clamp(Dot(n, h), 0.0f, 1.0f);
    const f32 vdoth = std::clamp(Dot(view, h), 0.0f, 1.0f);
    const f32 ndotv = std::max(Dot(n, view), 1e-4f);
    const f32 rough = d.rt2[p].x;
    const f32 a = std::max(rough * rough, 0.007921f);
    const f32 a2 = a * a;
    const f32 dd = ndoth * ndoth * (a2 - 1.0f) + 1.0f;
    const f32 D = a2 / std::max(kPi * dd * dd, 1e-6f);
    // round_ni: a dielectric's 16/255 is 0.5 exactly.
    const f32 code = d.rt2[p].y * 7.96875f;
    const f32 metal = std::floor(code) / 7.0f;
    const f32 frac = code - std::floor(code);
    const f32 f0d = frac * frac * 0.170489f;
    const f32 k = a * 0.5f;
    const f32 vis = 1.0f / std::max((ndotl * (1.0f - k) + k) * (ndotv * (1.0f - k) + k), 1e-6f);
    const f32 schlick = std::pow(1.0f - vdoth, 5.0f);
    const f32 ao = d.rt2[p].z;
    const f32 alb[3] = {d.albedo[p].x, d.albedo[p].y, d.albedo[p].z};
    const f32 rad[3] = {radiance.x, radiance.y, radiance.z};
    f32 out[3];
    for (int c = 0; c < 3; ++c) {
        const f32 f0 = f0d + (alb[c] - f0d) * metal;
        const f32 F = f0 + (1.0f - f0) * schlick;
        const f32 spec = D * F * vis * 0.25f;
        const f32 diffuse = alb[c] * (1.0f - metal) / kPi * (1.0f - F);
        out[c] = (spec + diffuse) * rad[c] * ndotl * ao;
    }
    return {out[0], out[1], out[2]};
}

// The light route B drew, over what a dark frame leaves (the emission).
struct Lit {
    std::vector<Vector3f> rgb;
    f64 sum = 0.0;
    f32 peak = 0.0f;
};

Lit LightOver(ChannelReader& reader, const Lights& lights, const std::vector<Vector3f>& dark) {
    Lit l;
    l.rgb = reader.Rgb(lights.LightBuffer());
    for (usize p = 0; p < kPixels; ++p) {
        Vector3f& c = l.rgb[p];
        c = {c.x - dark[p].x, c.y - dark[p].y, c.z - dark[p].z};
        l.sum += static_cast<f64>(c.x) + c.y + c.z;
        l.peak = std::max({l.peak, std::abs(c.x), std::abs(c.y), std::abs(c.z)});
    }
    return l;
}

// Answers a path under @p folder, as the viewer's staged shaders/ does.
class FolderProvider final : public io::IContentProvider {
public:
    explicit FolderProvider(std::filesystem::path folder) : folder_(std::move(folder)) {}
    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        io::RequestResult result;
        if (std::ifstream in{folder_ / ref.path, std::ios::binary}; ref.IsPath() && in) {
            result.data.assign(std::istreambuf_iterator<char>(in), {});
            result.ok = true;
        }
        cb(std::move(result));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}

private:
    std::filesystem::path folder_;
};

// One light buffer against another, relative where a channel passes 1; a NaN is worst.
struct Agreement {
    f32 worst = 0.0f;
    usize at = 0, over = 0, lit = 0;
};

Agreement Agree(const std::vector<Vector3f>& got, const std::vector<Vector3f>& want) {
    Agreement a;
    for (usize p = 0; p < kPixels; ++p) {
        const f32 g[3] = {got[p].x, got[p].y, got[p].z}, w[3] = {want[p].x, want[p].y, want[p].z};
        f32 err = 0.0f;
        for (int c = 0; c < 3; ++c) {
            const f32 e = std::abs(g[c] - w[c]) / std::max(1.0f, std::abs(w[c]));
            err = std::isnan(e) ? INFINITY : std::max(err, e);
        }
        a.lit += w[0] != 0.0f || w[1] != 0.0f || w[2] != 0.0f ? 1 : 0;
        a.over += err > 1e-4f ? 1 : 0;
        if (err > a.worst) {
            a.worst = err;
            a.at = p;
        }
    }
    return a;
}

} // namespace

TEST_CASE("Route B's lights light the game's G-buffer", "[d4][install][d3d12]") {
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
    cache.SetGamePrograms(true);
    REQUIRE(cache.Game());
    const auto programs = cache.GameLights();
    REQUIRE(programs);

    GBuffer gb([&] { return device.get(); }, [] { return static_cast<renderer::bls::BlsShaderCache*>(nullptr); });
    REQUIRE(gb.Available());
    Lights lights([&] { return device.get(); });
    ChannelReader channels(*device);

    Actor shaman = Open(*device, reader, cache, "base:meta\\Actor\\fallen_shaman.acr");
    Actor sword = Open(*device, reader, cache, "base:meta\\Actor\\sword_base01.acr");
    REQUIRE(!shaman.pieces.empty());
    REQUIRE(!sword.pieces.empty());

    const auto draw = [&](const Actor& a, const View& v) {
        REQUIRE(gb.Begin(v.frame));
        for (const Piece& p : a.pieces)
            CHECK(gb.DrawSurface(SurfaceOf(a, p)));
        gb.End();
    };
    const auto light = [&](Lights::Frame frame) {
        REQUIRE(lights.Draw(gb, *programs, frame));
    };

    const View front = ViewOn(shaman.bounds, {1, 0, 0});
    draw(shaman, front);
    const d4p::D4LightRig rig = d4p::D4ViewerLightRig(front.eye, front.centre, d4p::D4DefaultWeatherLight());
    Lights::Frame none;
    none.actorLights = false;
    light(none);
    const std::vector<Vector3f> dark = channels.Rgb(lights.LightBuffer());
    const Decoded g = Decode(channels, gb, lights);

    // The sun alone, unshadowed, against route A's term.
    {
        Lights::Frame sun = none;
        sun.rig.sunDir = rig.sunDir;
        sun.rig.sunColor = {1.0f, 1.0f, 1.0f};
        light(sun);
        const Lit lit = LightOver(channels, lights, dark);
        const Vector3f l = Unit(Rotated(rig.sunDir, front.frame.view));
        usize compared = 0, over = 0;
        f32 worst = 0.0f;
        usize worstAt = 0;
        f64 sumErr = 0.0;
        for (usize p = 0; p < kPixels; ++p) {
            if (g.depth[p] >= 1.0f || g.model[p] > 0.1f)
                continue;
            const Vector3f want = SunTerm(g, p, front, l, sun.rig.sunColor);
            const Vector3f got = lit.rgb[p];
            const f32 err = std::max({std::abs(got.x - want.x) / std::max(1.0f, std::abs(want.x)),
                                      std::abs(got.y - want.y) / std::max(1.0f, std::abs(want.y)),
                                      std::abs(got.z - want.z) / std::max(1.0f, std::abs(want.z))});
            ++compared;
            sumErr += err;
            over += err > 1e-3f ? 1 : 0;
            if (err > worst) {
                worst = err;
                worstAt = p;
            }
        }
        const Vector3f want = SunTerm(g, worstAt, front, l, sun.rig.sunColor);
        std::printf("[d4] route B sun vs route A: %zu pixels, mean error %.2e, worst %.2e at (%zu, %zu) "
                    "(%.4f %.4f %.4f vs %.4f %.4f %.4f), %zu over 1e-3\n",
                    compared, compared ? sumErr / compared : 0.0, worst, worstAt % kSize, worstAt / kSize,
                    lit.rgb[worstAt].x, lit.rgb[worstAt].y, lit.rgb[worstAt].z, want.x, want.y, want.z, over);
        usize models[4] = {};
        for (usize p = 0; p < kPixels; ++p)
            if (g.depth[p] < 1.0f)
                ++models[std::min(3, static_cast<int>(g.model[p] * 3.0f + 0.5f))];
        std::printf("[d4] route B models drawn: %zu, %zu, %zu, %zu\n", models[0], models[1], models[2], models[3]);
        CHECK(compared > 1000);
        CHECK(worst <= 1e-3f);
    }

    // Composite lays the light buffer into a scene pass with route A's MRT,
    // where route B drew, its linear depth the scene's left-handed view z.
    {
        const gfx::TextureHandle color = device->CreateColorTarget(kSize, kSize, gfx::Format::R16G16B16A16_FLOAT);
        const gfx::TextureHandle linear = device->CreateColorTarget(kSize, kSize, gfx::Format::R32_FLOAT);
        const gfx::TextureHandle normal = device->CreateColorTarget(kSize, kSize, gfx::Format::R8G8B8A8_UNORM);
        const gfx::TextureHandle depth = device->CreateDepthTarget(kSize, kSize, gfx::Format::D24_UNORM_S8_UINT);
        const gfx::TextureHandle colors[3] = {color, linear, normal};
        const f32 clears[3][4] = {{0.25f, 0.25f, 0.25f, 1.0f}, {1e5f, 0, 0, 0}, {0.5f, 0.5f, 1.0f, 0.0f}};
        auto* cmd = device->GetImmediateContext();
        cmd->BeginRenderPass(colors, 3, depth, clears, 1.0f, 0);
        cmd->SetViewport({0, 0, static_cast<f32>(kSize), static_cast<f32>(kSize), 0, 1});
        cmd->SetScissor({0, 0, kSize, kSize});
        Lights::SceneTarget target;
        target.color = gfx::Format::R16G16B16A16_FLOAT;
        target.extraCount = 2;
        target.extra[0] = gfx::Format::R32_FLOAT;
        target.extra[1] = gfx::Format::R8G8B8A8_UNORM;
        target.depth = gfx::Format::D24_UNORM_S8_UINT;
        CHECK(lights.Composite(gb, target, Matrix44f::perspective_fov_lh(0.8f, 1.0f, 0.05f, 100.0f * front.radius)));
        cmd->EndRenderPass();
        const auto laid = channels.Rgb(color);
        const auto raw = channels.Rgb(lights.LightBuffer());
        const auto viewZ = channels.Read(linear, 0);
        const Matrix44f& P = front.frame.projection;
        usize inside = 0, colourOff = 0, depthOff = 0, outsideOff = 0;
        for (usize p = 0; p < kPixels; ++p) {
            if (g.depth[p] >= 1.0f) {
                outsideOff += laid[p].x != 0.25f || viewZ[p] != 1e5f ? 1 : 0;
                continue;
            }
            ++inside;
            colourOff += laid[p].x != raw[p].x || laid[p].y != raw[p].y || laid[p].z != raw[p].z ? 1 : 0;
            const f32 d = g.depth[p];
            const f32 want = -(P.data[3][2] - P.data[3][3] * d) / (P.data[2][3] * d - P.data[2][2]);
            depthOff += std::abs(viewZ[p] - want) > 1e-4f * want ? 1 : 0;
        }
        std::printf("[d4] route B composite: %zu pixels, %zu colours apart, %zu depths apart, %zu outside written\n",
                    inside, colourOff, depthOff, outsideOff);
        CHECK(inside > 1000);
        CHECK(colourOff == 0);
        CHECK(depthOff == 0);
        CHECK(outsideOff == 0);
        for (auto t : {color, linear, normal, depth})
            device->Destroy(t);
    }

    // The ambient: the weather's sky through the probe and the SH.
    {
        Lights::Frame ambient = none;
        ambient.rig.ambient = rig.ambient;
        ambient.rig.sky = rig.sky;
        ambient.rig.skyTurn = rig.skyTurn;
        ambient.rig.skyScale = rig.skyScale;
        light(ambient);
        const Lit lit = LightOver(channels, lights, dark);
        std::printf("[d4] route B ambient: sum %.3f, peak %.4f\n", lit.sum, lit.peak);
        CHECK(lit.sum > 0.0);
    }

    // The hero lights reach a hero's pixels, never a monster's.
    Lights::Frame heroes = none;
    heroes.actorLights = true;
    heroes.rig.hero = rig.hero;
    {
        light(heroes);
        const Lit lit = LightOver(channels, lights, dark);
        std::printf("[d4] route B hero lights on the monster: peak %.4f\n", lit.peak);
        CHECK(lit.peak == 0.0f);
    }
    // The monsters' are the other way round.
    Lights::Frame monsters = none;
    monsters.actorLights = true;
    monsters.rig.monster = rig.hero;
    {
        light(monsters);
        const Lit lit = LightOver(channels, lights, dark);
        std::printf("[d4] route B monster lights on the monster: sum %.3f, peak %.4f\n", lit.sum, lit.peak);
        CHECK(lit.sum > 0.0);
    }

    // Each effect light, between the camera and the model.
    {
        const Vector3f toEye = Unit({front.eye.x - front.centre.x, front.eye.y - front.centre.y,
                                     front.eye.z - front.centre.z});
        fx::D4WorldLight base;
        base.position = {front.centre.x + toEye.x * front.radius * 1.2f, front.centre.y + toEye.y * front.radius * 1.2f,
                         front.centre.z + toEye.z * front.radius * 1.2f};
        base.axis = {-toEye.x, -toEye.y, -toEye.z};
        base.params.color = {1.0f, 0.8f, 0.6f};
        base.params.radius = 4.0f * front.radius;
        const char* names[3] = {"point", "spot", "capsule"};
        for (i32 type = 1; type <= 3; ++type) {
            fx::D4WorldLight one = base;
            one.params.type = type;
            if (type == 2) {
                one.params.cosOuter = std::cos(1.0f);
                one.params.cosInner = std::cos(0.5f);
            }
            if (type == 3) {
                one.axis = {0.0f, 1.0f, 0.0f};
                one.params.halfWidth = 0.5f * front.radius;
            }
            Lights::Frame frame = none;
            frame.locals = std::span<const fx::D4WorldLight>(&one, 1);
            light(frame);
            const Lit lit = LightOver(channels, lights, dark);
            std::printf("[d4] route B %s light: sum %.3f, peak %.4f\n", names[type - 1], lit.sum, lit.peak);
            CHECK(lit.sum > 0.0);
        }
    }

    // The sword opened alone is a hero's.
    {
        const View side = ViewOn(sword.bounds, {0, 0.7071f, 0.7071f});
        draw(sword, side);
        light(none);
        const std::vector<Vector3f> swordDark = channels.Rgb(lights.LightBuffer());
        light(heroes);
        const Lit lit = LightOver(channels, lights, swordDark);
        std::printf("[d4] route B hero lights on the hero: sum %.3f, peak %.4f\n", lit.sum, lit.peak);
        CHECK(lit.sum > 0.0);
        light(monsters);
        CHECK(LightOver(channels, lights, swordDark).peak == 0.0f);
    }

    lights.ReleaseGpu();
    gb.ReleaseGpu();
    shaman.Release(*device);
    sword.Release(*device);
}

TEST_CASE("Our own frame programs light what the game's light", "[d4][install][d3d12]") {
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
    cache.SetGamePrograms(true);
    REQUIRE(cache.Game());
    const auto programs = cache.GameLights();
    REQUIRE(programs);

    FolderProvider prebuilt(std::filesystem::path(WDX_SOURCE_DIR) / "prebuilt");
    renderer::bls::BlsShaderCache shaders(device.get(), &prebuilt, gfx::GfxApi::D3D12);
    GBuffer gb([&] { return device.get(); }, [&] { return &shaders; });
    REQUIRE(gb.Available());
    REQUIRE(gb.Module().FrameAvailable());
    Lights game([&] { return device.get(); });
    Lights ours([&] { return device.get(); });
    ChannelReader channels(*device);

    Actor shaman = Open(*device, reader, cache, "base:meta\\Actor\\fallen_shaman.acr");
    Actor sword = Open(*device, reader, cache, "base:meta\\Actor\\sword_base01.acr");
    REQUIRE(!shaman.pieces.empty());
    REQUIRE(!sword.pieces.empty());
    const auto draw = [&](const Actor& a, const View& v, bool module) {
        gb.SetPreferModule(module);
        REQUIRE(gb.Begin(v.frame));
        for (const Piece& p : a.pieces)
            CHECK(gb.DrawSurface(SurfaceOf(a, p)));
        gb.End();
    };

    const View front = ViewOn(shaman.bounds, {1, 0, 0});
    const View side = ViewOn(sword.bounds, {0, 0.7071f, 0.7071f});
    const d4p::D4LightRig rig = d4p::D4ViewerLightRig(front.eye, front.centre, d4p::D4DefaultWeatherLight());
    Lights::Frame none;
    none.actorLights = false;
    Lights::Frame sun = none;
    sun.rig.sunDir = rig.sunDir;
    sun.rig.sunColor = {1.0f, 1.0f, 1.0f};
    Lights::Frame ambient = none;
    ambient.rig.ambient = rig.ambient;
    ambient.rig.sky = rig.sky;
    ambient.rig.skyTurn = rig.skyTurn;
    ambient.rig.skyScale = rig.skyScale;
    Lights::Frame heroes = none;
    heroes.actorLights = true;
    heroes.rig.hero = rig.hero;
    // A point, a spot and a capsule between the camera and the model.
    std::array<fx::D4WorldLight, 3> locals;
    const Vector3f toEye = Unit({front.eye.x - front.centre.x, front.eye.y - front.centre.y,
                                 front.eye.z - front.centre.z});
    for (i32 type = 1; type <= 3; ++type) {
        fx::D4WorldLight& one = locals[static_cast<usize>(type - 1)];
        one.position = {front.centre.x + toEye.x * front.radius * 1.2f, front.centre.y + toEye.y * front.radius * 1.2f,
                        front.centre.z + toEye.z * front.radius * 1.2f};
        one.axis = type == 3 ? Vector3f{0.0f, 1.0f, 0.0f} : Vector3f{-toEye.x, -toEye.y, -toEye.z};
        one.params.color = {1.0f, 0.8f, 0.6f};
        one.params.radius = 4.0f * front.radius;
        one.params.type = type;
        one.params.cosOuter = std::cos(1.0f);
        one.params.cosInner = std::cos(0.5f);
        one.params.halfWidth = 0.5f * front.radius;
    }
    Lights::Frame point = none, spot = none, capsule = none;
    point.locals = std::span<const fx::D4WorldLight>(&locals[0], 1);
    spot.locals = std::span<const fx::D4WorldLight>(&locals[1], 1);
    capsule.locals = std::span<const fx::D4WorldLight>(&locals[2], 1);

    // Each light over the game's G-buffer, by the game's programs and by ours.
    const auto compare = [&](const char* what, const Lights::Frame& frame, bool lights = true) {
        REQUIRE(game.Draw(gb, *programs, frame));
        const auto want = channels.Rgb(game.LightBuffer());
        REQUIRE(ours.Draw(gb, *programs, frame, &gb.Module()));
        const auto got = channels.Rgb(ours.LightBuffer());
        const Agreement a = Agree(got, want);
        std::printf("[d4] our %s against the game's: %zu pixels lit, worst %.2e at (%zu, %zu) (%.5f %.5f %.5f vs "
                    "%.5f %.5f %.5f), %zu over 1e-4\n",
                    what, a.lit, a.worst, a.at % kSize, a.at / kSize, got[a.at].x, got[a.at].y, got[a.at].z,
                    want[a.at].x, want[a.at].y, want[a.at].z, a.over);
        CHECK((!lights || a.lit > 1000));
        // One step of the buffer's half floats (2^-10 below 2): the two compilers' DXIL may round
        // a pixel apart on hardware, never more.
        CHECK(a.worst <= 1e-3f);
        CHECK(a.over * 100 <= a.lit);
    };
    draw(shaman, front, false);
    compare("dark frame", none, false);
    compare("sun", sun);
    compare("ambient", ambient);
    compare("point light", point);
    compare("spot light", spot);
    compare("capsule light", capsule);
    draw(sword, side, false);
    compare("hero lights", heroes);

    // All of the frame ours: the sun alone against route A's term.
    {
        draw(shaman, front, true);
        REQUIRE(ours.Draw(gb, *programs, none, &gb.Module()));
        const auto dark = channels.Rgb(ours.LightBuffer());
        const Decoded g = Decode(channels, gb, ours);
        REQUIRE(ours.Draw(gb, *programs, sun, &gb.Module()));
        const Lit lit = LightOver(channels, ours, dark);
        const Vector3f l = Unit(Rotated(rig.sunDir, front.frame.view));
        usize compared = 0;
        f32 worst = 0.0f;
        for (usize p = 0; p < kPixels; ++p) {
            if (g.depth[p] >= 1.0f || g.model[p] > 0.1f)
                continue;
            const Vector3f want = SunTerm(g, p, front, l, sun.rig.sunColor);
            const Vector3f got = lit.rgb[p];
            ++compared;
            worst = std::max({worst, std::abs(got.x - want.x) / std::max(1.0f, std::abs(want.x)),
                              std::abs(got.y - want.y) / std::max(1.0f, std::abs(want.y)),
                              std::abs(got.z - want.z) / std::max(1.0f, std::abs(want.z))});
        }
        std::printf("[d4] our whole frame's sun vs route A: %zu pixels, worst %.2e\n", compared, worst);
        CHECK(compared > 1000);
        CHECK(worst <= 1e-3f);
    }

    game.ReleaseGpu();
    ours.ReleaseGpu();
    gb.ReleaseGpu();
    shaman.Release(*device);
    sword.Release(*device);
}

namespace {

f32 Srgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c < 0.003131f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

} // namespace

TEST_CASE("Route B's tone map agrees with route A's on a ramp", "[d4][install][d3d12]") {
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
    cache.SetGamePrograms(true);
    REQUIRE(cache.Game());
    const auto programs = cache.GameLights();
    REQUIRE(programs);

    // Brightness across the display's range by column, a hue by row.
    const Vector3f hues[8] = {{1, 1, 1}, {1, 0.5f, 0.25f}, {0.2f, 0.4f, 1}, {1, 0, 0},
                              {0, 1, 0}, {0, 0, 1},        {1, 1, 0},       {0.1f, 0.9f, 0.6f}};
    std::vector<f32> texels(kPixels * 4);
    for (usize p = 0; p < kPixels; ++p) {
        const f32 v = std::exp2(-12.0f + 24.0f * static_cast<f32>(p % kSize) / (kSize - 1));
        const Vector3f& h = hues[(p / kSize) % 8];
        texels[p * 4 + 0] = h.x * v;
        texels[p * 4 + 1] = h.y * v;
        texels[p * 4 + 2] = h.z * v;
        texels[p * 4 + 3] = 1.0f;
    }
    gfx::TextureDesc td{};
    td.width = td.height = kSize;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    const gfx::TextureHandle scene = device->CreateTexture(td, texels.data());
    REQUIRE(scene != gfx::TextureHandle::Invalid);

    d4p::D4GameDisplay display([&] { return device.get(); });
    constexpr f32 kExposure = renderer::core::kD4WeatherExposure;
    REQUIRE(display.Map(*programs, scene, kSize, kSize, {.exposure = kExposure}));
    ChannelReader channels(*device);
    const auto got = channels.Rgb(display.Mapped());

    // Route A's table built from the file's identity table, as the game builds
    // it; route A's own models that table with a curve, measured beside.
    const auto fileTable = renderer::core::D4BuildClut(
        {reinterpret_cast<const u16*>(programs->identityLut.data()), programs->identityLut.size() / sizeof(u16)});
    REQUIRE(!fileTable.empty());
    struct Error {
        f32 worst = 0.0f;
        f64 sum = 0.0;
        usize at = 0, over = 0;
        int channel = 0;
        f32 got = 0.0f, want = 0.0f;
        void Add(f32 a, f32 b, usize p, int c) {
            const f32 err = std::abs(Srgb(a) - Srgb(b)) * 255.0f;
            sum += err;
            over += err > 1.0f;
            if (err > worst) {
                worst = err;
                at = p;
                channel = c;
                got = a;
                want = b;
            }
        }
        void Print(const char* what) const {
            std::printf("[d4] %s: mean %.3f/255, %zu of %zu over 1/255, worst %.3f/255 at (%zu, %zu) channel %d, "
                        "%.5f vs %.5f\n",
                        what, sum / (kPixels * 3.0), over, kPixels * 3, worst, at % kSize, at / kSize, channel, got,
                        want);
        }
    } routeB, model;
    for (usize p = 0; p < kPixels; ++p) {
        const f32 x[3] = {texels[p * 4] * kExposure, texels[p * 4 + 1] * kExposure, texels[p * 4 + 2] * kExposure};
        f32 want[3], curve[3];
        renderer::core::D4Display(fileTable, x, want);
        renderer::core::D4Display(x, curve);
        const f32 g[3] = {got[p].x, got[p].y, got[p].z};
        for (int c = 0; c < 3; ++c) {
            routeB.Add(g[c], want[c], p, c);
            model.Add(curve[c], want[c], p, c);
        }
    }
    routeB.Print("route B tone map vs route A on the file's table");
    model.Print("route A's curve table vs the file's");
    // Within 1/255 but where a saturated colour's least channel lands near
    // black: there the table's cancellation meets sRGB's steepest slope, and
    // the GPU's 8-bit filter weights alone move it up to 1.6/255.
    CHECK(routeB.sum / (kPixels * 3.0) <= 0.05);
    CHECK(routeB.over <= kPixels * 3 / 1000);
    CHECK(routeB.worst <= 1.6f);

    // Our own CLUT build and DisplayMap (P21) against the game's, on the same ramp.
    {
        FolderProvider prebuilt(std::filesystem::path(WDX_SOURCE_DIR) / "prebuilt");
        renderer::bls::BlsShaderCache shaders(device.get(), &prebuilt, gfx::GfxApi::D3D12);
        d4p::D4RetailPrograms ported([&] { return device.get(); }, [&] { return &shaders; });
        REQUIRE(ported.Available());
        REQUIRE(ported.FrameAvailable());
        d4p::D4GameDisplay mine([&] { return device.get(); });
        REQUIRE(mine.Map(*programs, scene, kSize, kSize, {.exposure = kExposure}, &ported));
        const auto ours = channels.Rgb(mine.Mapped());
        Error apart;
        for (usize p = 0; p < kPixels; ++p) {
            apart.Add(ours[p].x, got[p].x, p, 0);
            apart.Add(ours[p].y, got[p].y, p, 1);
            apart.Add(ours[p].z, got[p].z, p, 2);
        }
        apart.Print("our tone map vs the game's");
        CHECK(apart.worst <= 0.01f);
        mine.ReleaseGpu();
        ported.ReleaseGpu();
    }

    display.ReleaseGpu();
    device->Destroy(scene);
}

// Layer 4's vectors move the scene's read by 0.03 of a screen each where the
// stencil is marked, and layer 23's smear it over a sixtieth of a second each
// way, the distorted scene where both drew: checked against the same sums made
// here, over a ramp and a step.
TEST_CASE("The scene moves by the vectors its layers draw", "[d4][install][d3d12]") {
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
    cache.SetGamePrograms(true);
    REQUIRE(cache.Game());
    const auto programs = cache.GameLights();
    REQUIRE(programs);

    FolderProvider prebuilt(std::filesystem::path(WDX_SOURCE_DIR) / "prebuilt");
    renderer::bls::BlsShaderCache shaders(device.get(), &prebuilt, gfx::GfxApi::D3D12);
    GBuffer gb([&] { return device.get(); }, [&] { return &shaders; });
    REQUIRE(gb.Available());
    using Vectors = d4p::D4GameScreenVectors;
    using Layer = d4p::D4VectorLayer;
    Vectors vectors([&] { return device.get(); }, gb.Module());
    CHECK(vectors.Carries(Layer::Distortion, *programs));
    CHECK(vectors.Carries(Layer::MotionBlur, *programs));
    CHECK_FALSE(vectors.Carries(Layer::None, *programs));

    Vectors::Scene scene;
    scene.width = scene.height = kSize;
    scene.colorFormat = gfx::Format::R32G32B32A32_FLOAT;
    scene.depthFormat = device->PreferredDepthStencilFormat();
    scene.color = device->CreateColorTarget(kSize, kSize, scene.colorFormat);
    scene.depth = device->CreateDepthTarget(kSize, kSize, scene.depthFormat);

    // The picture: x across, y down, and a step in the middle.
    constexpr f32 kPush[2] = {64.0f / 127.0f, 32.0f / 127.0f}; // what R8G8_SNORM keeps exactly
    constexpr f32 kMotion = 3.0f;
    const std::vector<u8> vs = Compile(kVs, "vs_5_0");
    const std::vector<u8> picture = Compile("float4 main(float4 p : SV_Position) : SV_Target {\n"
                                            "    return float4(p.xy / 256.0, p.x > 128.0 ? 1.0 : 0.0, 1.0);\n}\n",
                                            "ps_5_0");
    const std::vector<u8> push = Compile("float4 main(float4 p : SV_Position) : SV_Target {\n"
                                         "    clip(128.0 - p.x);\n    return float4(64.0, 32.0, 0.0, 127.0) / 127.0;\n}\n",
                                         "ps_5_0");
    const std::vector<u8> motion = Compile("float4 main(float4 p : SV_Position) : SV_Target {\n"
                                           "    return float4(3.0, 0.0, 0.0, 1.0);\n}\n",
                                           "ps_5_0");
    std::vector<gfx::ShaderHandle> handles;
    std::vector<gfx::PipelineHandle> pipelines;
    const auto shader = [&](gfx::ShaderStage stage, const std::vector<u8>& code) {
        REQUIRE(!code.empty());
        return handles.emplace_back(device->CreateShader(stage, code.data(), code.size()));
    };
    const gfx::ShaderHandle fullscreen = shader(gfx::ShaderStage::Vertex, vs);
    const auto pipeline = [&](const std::vector<u8>& ps, gfx::Format color, bool marks) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = fullscreen;
        desc.ps = shader(gfx::ShaderStage::Pixel, ps);
        desc.depthStencil.depthTest = desc.depthStencil.depthWrite = false;
        desc.depthStencil.stencilTest = marks;
        desc.depthStencil.stencilPass = gfx::StencilOp::Replace;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rtvFormat = color;
        desc.dsvFormat = scene.depthFormat;
        const auto pso = pipelines.emplace_back(device->NativeDxil()->CreateNativeGraphicsPipeline(desc));
        REQUIRE(pso != gfx::PipelineHandle::Invalid);
        return pso;
    };
    auto* cmd = device->GetImmediateContext();
    const auto fill = [&](gfx::PipelineHandle pso) {
        cmd->SetViewport({0, 0, static_cast<f32>(kSize), static_cast<f32>(kSize), 0, 1});
        cmd->SetScissor({0, 0, kSize, kSize});
        cmd->BindPipeline(pso);
        cmd->SetStencilRef(1);
        cmd->Draw(3);
    };
    const gfx::PipelineHandle paint = pipeline(picture, scene.colorFormat, false);

    using Picture = std::vector<Vector3f>;
    const auto texel = [](const Picture& p, i32 x, i32 y) {
        return p[static_cast<usize>(std::clamp(y, 0, kSize - 1)) * kSize + std::clamp(x, 0, kSize - 1)];
    };
    // The hardware's bilinear read, clamped.
    const auto sample = [&](const Picture& p, f32 u, f32 v) {
        const f32 x = u * kSize - 0.5f, y = v * kSize - 0.5f;
        const f32 fx = std::floor(x), fy = std::floor(y), tx = x - fx, ty = y - fy;
        const i32 ix = static_cast<i32>(fx), iy = static_cast<i32>(fy);
        Vector3f out{};
        for (const auto& [dx, dy, w] : {std::tuple{0, 0, (1 - tx) * (1 - ty)}, std::tuple{1, 0, tx * (1 - ty)},
                                        std::tuple{0, 1, (1 - tx) * ty}, std::tuple{1, 1, tx * ty}}) {
            const Vector3f c = texel(p, ix + dx, iy + dy);
            out = {out.x + w * c.x, out.y + w * c.y, out.z + w * c.z};
        }
        return out;
    };
    const auto moved = [&](const Picture& p, const auto& at) {
        Picture out(kPixels);
        for (i32 y = 0; y < kSize; ++y)
            for (i32 x = 0; x < kSize; ++x)
                out[static_cast<usize>(y) * kSize + x] =
                    at(p, x, (static_cast<f32>(x) + 0.5f) / kSize, (static_cast<f32>(y) + 0.5f) / kSize);
        return out;
    };
    const auto distorted = [&](const Picture& p, i32 x, f32 u, f32 v) {
        // The pass reads the scene through the game's PointClamp, unlike the blur's.
        const auto nearest = [](f32 c) { return static_cast<i32>(std::floor(c * kSize)); };
        return x < kSize / 2 ? texel(p, nearest(u + 0.03f * kPush[0]), nearest(v + 0.03f * kPush[1])) : sample(p, u, v);
    };
    const auto smeared = [&](const Picture& p, i32, f32 u, f32 v) {
        Vector3f sum = sample(p, u, v);
        f32 weight = 1.0f;
        for (i32 k = 0; k < 11; ++k) {
            const f32 t = static_cast<f32>(k) / 11.0f, fade = 1.0f - t * t;
            for (const f32 way : {-1.0f, 1.0f}) {
                const Vector3f c = sample(p, u + way * t * kMotion / 60.0f, v);
                sum = {sum.x + fade * c.x, sum.y + fade * c.y, sum.z + fade * c.z};
                weight += fade;
            }
        }
        return Vector3f{sum.x / weight, sum.y / weight, sum.z / weight};
    };

    ChannelReader channels(*device);
    for (const auto& [name, distorts, blurs] : {std::tuple{"distortion", true, false}, std::tuple{"motion blur", false, true},
                                                std::tuple{"both", true, true}, std::tuple{"neither", false, false}}) {
        INFO(name);
        const f32 clear[4] = {0, 0, 0, 0};
        cmd->BeginRenderPass(scene.color, scene.depth, clear, 1.0f, 0);
        fill(paint);
        cmd->EndRenderPass();
        const Picture before = channels.Rgb(scene.color);
        CHECK_FALSE(vectors.Begin(Layer::None, scene));
        for (const auto& [layer, on, ps] : {std::tuple{Layer::MotionBlur, blurs, &motion},
                                            std::tuple{Layer::Distortion, distorts, &push}}) {
            if (!on)
                continue;
            REQUIRE(vectors.Begin(layer, scene));
            fill(pipeline(*ps, vectors.Targets().rtv, layer == Layer::Distortion));
            vectors.End();
        }
        vectors.Apply(*programs, scene);
        const Picture got = channels.Rgb(scene.color);
        Picture want = before;
        if (distorts)
            want = moved(want, distorted);
        if (blurs)
            want = moved(want, smeared);
        f32 worst = 0.0f, change = 0.0f;
        usize at = 0;
        for (usize i = 0; i < kPixels; ++i) {
            const f32 e = std::max({std::abs(got[i].x - want[i].x), std::abs(got[i].y - want[i].y),
                                    std::abs(got[i].z - want[i].z)});
            if (e > worst)
                worst = e, at = i;
            change = std::max(change, std::abs(got[i].z - before[i].z));
        }
        std::printf("[d4] %s: worst %.2e at (%zu, %zu), the step moved %.2f\n", name, worst, at % kSize, at / kSize, change);
        // The sampler's weights are 1/256 of a texel.
        CHECK(worst <= 5e-3f);
        CHECK((change > 0.3f) == (distorts || blurs));
        // Drawn vectors move the scene once.
        vectors.Apply(*programs, scene);
        const Picture again = channels.Rgb(scene.color);
        CHECK(std::equal(again.begin(), again.end(), got.begin(),
                         [](const Vector3f& a, const Vector3f& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }));
    }
    for (const auto pso : pipelines)
        device->Destroy(pso);
    for (const auto h : handles)
        device->Destroy(h);
    device->Destroy(scene.color);
    device->Destroy(scene.depth);
    vectors.ReleaseGpu();
    gb.ReleaseGpu();
}

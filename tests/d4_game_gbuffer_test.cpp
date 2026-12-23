// Route B's G-buffer (D4_ROUTE_B_PLAN.md P12): the game's own programs draw a
// monster and a prop on D3D12's native registers, with the game's textures.
//
// `[install]`: their materials make pipelines and draw; the view normal they
// store faces the camera of the true view; a geoset drawn segment by segment
// on its palettes lands where the same skinning done on the CPU does; and the
// stencil references are the game's. Our own exact programs (the module,
// D4_EXACT_SHADERS_PLAN.md P18) then draw the same actors from the prebuilt
// bundles, and must leave the targets the game's programs leave. Route A
// cuts SpeedTree 8's cards as their depth pre-pass does. Without a D3D12
// device or an install, the cases skip.

#include <catch2/catch_test_macros.hpp>

#include "gfx/gfx.h"
#include "gfx/gfx_native.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_texture.h"
#include "io/file_content_provider.h"
#include "renderer/bls/bls_shader_cache.h"
#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/textures/texture.h>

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
#include <utility>
#include <vector>

using namespace whiteout::flakes;
namespace d4p = whiteout::flakes::renderer::profiles::diablo4;
namespace rm = whiteout::flakes::renderer::model;
using GBuffer = d4p::D4GameGBuffer;

namespace {

constexpr i32 kSize = 256;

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

// A shown geoset route B draws, on the device.
struct Piece {
    usize geoset = 0;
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
    std::vector<rm::SkinWeightData> weights;
    std::map<i32, gfx::TextureHandle> textures; // by GetTextures() index
    std::vector<Piece> pieces;
    usize refused = 0; // shown geosets route B leaves to route A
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

gfx::BufferHandle Vertices(gfx::IGFXDevice& device, const std::vector<u8>& bytes) {
    return device.CreateBuffer({.size = static_cast<u32>(bytes.size()), .usage = gfx::BufferUsage::Vertex},
                               bytes.data());
}

Actor Open(gfx::IGFXDevice& device, io::FileContentProvider& reader, io::D4AssetCache& cache, const char* path) {
    Actor a;
    a.adapter = io::D4ModelAdapter::Load(ContentRef::FromPath(path), cache);
    REQUIRE(a.adapter);
    a.table = d4p::BuildD4SurfaceTable(*a.adapter);
    REQUIRE(a.table);
    a.meshes = a.adapter->GetMeshes();
    a.weights = a.adapter->GetSkinWeights();
    a.bounds = a.adapter->GetBounds();
    const auto list = a.adapter->GetTextures();
    for (const rm::MeshData& mesh : a.meshes) {
        const usize g = static_cast<usize>(mesh.geosetId);
        if (g >= a.adapter->Geosets().size() || a.adapter->Geosets()[g].material < 0)
            continue;
        const d4p::D4Surface* surf = a.table->Surface(static_cast<u32>(g));
        REQUIRE(surf);
        if (!surf->game || d4p::D4DrawsForward(surf->game->family)) {
            ++a.refused;
            continue;
        }
        REQUIRE(mesh.baked.stride == 60);
        Piece p;
        p.geoset = g;
        p.surface = surf;
        p.mesh = &mesh;
        p.vb = Vertices(device, mesh.baked.data);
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

// The camera along @p dir (unit) from the bounds' centre, the bounds filling the view.
GBuffer::Frame FrameOn(const ModelBounds& b, const Vector3f& dir) {
    const Vector3f c{(b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f, (b.min.z + b.max.z) * 0.5f};
    const f32 dx = b.max.x - b.min.x, dy = b.max.y - b.min.y, dz = b.max.z - b.min.z;
    const f32 r = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    GBuffer::Frame f;
    f.width = f.height = kSize;
    f.view = Matrix44f::look_at_rh({c.x + 2.5f * r * dir.x, c.y + 2.5f * r * dir.y, c.z + 2.5f * r * dir.z}, c,
                                   {0, 0, 1});
    f.projection = Matrix44f::perspective_fov_rh(0.8f, 1.0f, 0.05f, 100.0f * r);
    return f;
}

// RT1..RT3 read back, four bytes a pixel.
struct Images {
    std::vector<u8> rt[3];
};

Images Read(gfx::IGFXDevice& device, const GBuffer& gb) {
    Images out;
    for (u32 i = 0; i < 3; ++i)
        REQUIRE(device.ReadbackTexture(gb.Target(i + 1), kSize, kSize, out.rt[i]));
    return out;
}

template <class F>
Images Render(gfx::IGFXDevice& device, GBuffer& gb, const GBuffer::Frame& frame, F&& draws) {
    REQUIRE(gb.Begin(frame));
    draws();
    gb.End();
    return Read(device, gb);
}

// The pixels some target holds other than its clear.
std::vector<bool> Covered(const Images& img, const Images& empty) {
    std::vector<bool> out(static_cast<usize>(kSize) * kSize);
    for (usize p = 0; p < out.size(); ++p)
        for (u32 i = 0; i < 3 && !out[p]; ++i)
            out[p] = std::memcmp(&img.rt[i][p * 4], &empty.rt[i][p * 4], 4) != 0;
    return out;
}

usize Count(const std::vector<bool>& mask) {
    return static_cast<usize>(std::count(mask.begin(), mask.end(), true));
}

// RT1's view normal, the spheremap the game's programs encode.
Vector3f ViewNormal(const u8* px) {
    u32 v = 0;
    std::memcpy(&v, px, 4);
    const f32 fx = (v & 1023u) / 1023.0f * 4.0f - 2.0f;
    const f32 fy = ((v >> 10) & 1023u) / 1023.0f * 4.0f - 2.0f;
    const f32 f = fx * fx + fy * fy;
    const f32 g = std::sqrt(std::max(0.0f, 1.0f - f / 4.0f));
    return {fx * g, fy * g, 1.0f - f / 2.0f};
}

struct Facing {
    usize covered = 0, toward = 0;
    Vector3f mean{0, 0, 0}; // the covered pixels' mean view normal
};

Facing Measure(const Images& img, const std::vector<bool>& mask) {
    Facing f;
    for (usize p = 0; p < mask.size(); ++p) {
        if (!mask[p])
            continue;
        const Vector3f n = ViewNormal(&img.rt[0][p * 4]);
        ++f.covered;
        f.toward += n.z > 0.0f ? 1 : 0;
        f.mean = {f.mean.x + n.x, f.mean.y + n.y, f.mean.z + n.z};
    }
    const f32 k = f.covered ? 1.0f / static_cast<f32>(f.covered) : 0.0f;
    f.mean = {f.mean.x * k, f.mean.y * k, f.mean.z * k};
    return f;
}

// @p bytes' records with every normal @p n and tangent @p t (w = 1).
std::vector<u8> Reframed(std::vector<u8> bytes, const Vector3f& n, const Vector3f& t) {
    const f32 tangent[4] = {t.x, t.y, t.z, 1.0f};
    for (usize at = 0; at + 60 <= bytes.size(); at += 60) {
        std::memcpy(&bytes[at + 12], &n, 12);
        std::memcpy(&bytes[at + 32], tangent, 16);
    }
    return bytes;
}

// A target's channels at pixel @p p: RT1's three 10-bit ones and its 2-bit one.
std::array<i32, 4> Channels(const Images& img, u32 i, usize p) {
    const u8* px = &img.rt[i][p * 4];
    if (i != 0)
        return {px[0], px[1], px[2], px[3]};
    u32 v = 0;
    std::memcpy(&v, px, 4);
    return {static_cast<i32>(v & 1023u), static_cast<i32>(v >> 10 & 1023u), static_cast<i32>(v >> 20 & 1023u),
            static_cast<i32>(v >> 30)};
}

// The pixels whose channels in some target differ by more than @p steps.
usize Apart(const Images& a, const Images& b, i32 steps) {
    usize n = 0;
    for (usize p = 0; p < static_cast<usize>(kSize) * kSize; ++p) {
        bool apart = false;
        for (u32 i = 0; i < 3 && !apart; ++i) {
            const auto x = Channels(a, i, p), y = Channels(b, i, p);
            for (usize c = 0; c < 4 && !apart; ++c)
                apart = std::abs(x[c] - y[c]) > steps;
        }
        n += apart ? 1 : 0;
    }
    return n;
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

} // namespace

TEST_CASE("Route B draws Diablo IV actors into the game's G-buffer", "[d4][install][d3d12]") {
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

    GBuffer gb([&] { return device.get(); }, [] { return static_cast<renderer::bls::BlsShaderCache*>(nullptr); });
    REQUIRE(gb.Available());

    Actor shaman = Open(*device, reader, cache, "base:meta\\Actor\\fallen_shaman.acr");
    Actor sword = Open(*device, reader, cache, "base:meta\\Actor\\sword_base01.acr");
    Actor barrel = Open(*device, reader, cache, "base:meta\\Actor\\Zakarum_Barrel_01.acr");
    std::printf("[d4] route B: fallen_shaman %zu pieces (%zu refused), sword %zu (%zu), barrel %zu (%zu)\n",
                shaman.pieces.size(), shaman.refused, sword.pieces.size(), sword.refused, barrel.pieces.size(),
                barrel.refused);
    REQUIRE(!shaman.pieces.empty());
    REQUIRE(!sword.pieces.empty());
    // A scene shader reads the instance stream, which the game's programs are
    // not fed: our module draws the prop (below), they leave it to route A.
    REQUIRE(barrel.pieces.size() == 1);
    CHECK(barrel.refused == 0);
    CHECK(barrel.pieces[0].surface->game->instanced);
    Render(*device, gb, FrameOn(barrel.bounds, {1, 0, 0}), [&] {
        const char* why = nullptr;
        CHECK_FALSE(gb.DrawSurface(SurfaceOf(barrel, barrel.pieces[0]), &why));
        CHECK(why != nullptr);
    });

    // The stencil: the actor pass's reference, a monster's bit and an item's
    // none, every pass writing all but the two low bits.
    for (const Actor* a : {&shaman, &sword}) {
        const auto& s = a->pieces[0].surface->game->stencil;
        CHECK(s.enable);
        CHECK(s.ref == 0x40);
        CHECK(s.writeMask == 0xFC);
        CHECK(s.func == 8); // ALWAYS
        CHECK(s.pass == 3); // REPLACE
    }
    CHECK(shaman.table->ActorStencil() == 0x80);
    // An item opened alone is a player's: the hero's bit.
    CHECK(sword.table->ActorStencil() == 0x20);

    for (Actor* a : {&shaman, &sword}) {
        // The shaman from its front; the sword, lying along +X, from above its side.
        const GBuffer::Frame frame =
            FrameOn(a->bounds, a == &shaman ? Vector3f{1, 0, 0} : Vector3f{0, 0.7071f, 0.7071f});
        const Images empty = Render(*device, gb, frame, [] {});
        const Images img = Render(*device, gb, frame, [&] {
            for (const Piece& p : a->pieces)
                CHECK(gb.DrawSurface(SurfaceOf(*a, p)));
        });
        const Facing f = Measure(img, Covered(img, empty));
        std::printf("[d4] route B view normals: %zu covered, %zu toward the camera\n", f.covered, f.toward);
        CHECK(f.covered > 1000);
        // Grazing pixels under a normal map may turn away; a wrong view turns half.
        CHECK(f.toward >= f.covered * 9 / 10);
    }

    // The view's x and y: from the shaman's front, a world +Y normal is the
    // view's right and +Z its up, whatever the normal map adds.
    {
        const GBuffer::Frame frame = FrameOn(shaman.bounds, {1, 0, 0});
        const Images empty = Render(*device, gb, frame, [] {});
        const Vector3f frames[2][2] = {{{0, 1, 0}, {0, 0, 1}}, {{0, 0, 1}, {1, 0, 0}}};
        for (const auto& [n, t] : frames) {
            std::vector<gfx::BufferHandle> vbs;
            const Images img = Render(*device, gb, frame, [&] {
                for (const Piece& p : shaman.pieces) {
                    vbs.push_back(Vertices(*device, Reframed(p.mesh->baked.data, n, t)));
                    GBuffer::Surface s = SurfaceOf(shaman, p);
                    s.vb = vbs.back();
                    CHECK(gb.DrawSurface(s));
                }
            });
            const Facing f = Measure(img, Covered(img, empty));
            std::printf("[d4] route B world (%g %g %g) in the view: (%.3f %.3f %.3f) over %zu pixels\n", n.x, n.y,
                        n.z, f.mean.x, f.mean.y, f.mean.z, f.covered);
            CHECK((n.y > 0 ? f.mean.x : f.mean.y) > 0.5f);
            for (auto vb : vbs)
                device->Destroy(vb);
        }
    }

    // Each node raised by its own step: the palette, its indices and weights
    // must land each vertex where the CPU's skinning puts it.
    {
        const usize nodes = shaman.adapter->NodeCount();
        std::vector<Matrix44f> offsets(nodes, Matrix44f::identity());
        for (usize k = 0; k < nodes; ++k)
            offsets[k].data[3][2] = 0.15f * static_cast<f32>((k * 7) % 5) / 4.0f;
        std::vector<GBuffer::Surface> skinned, rest, twin;
        std::vector<gfx::BufferHandle> twinVbs;
        for (const Piece& p : shaman.pieces) {
            const auto& skin = p.surface->gameSkin;
            const usize n = p.mesh->baked.VertexCount();
            REQUIRE(skin);
            REQUIRE(skin->bones.size() == n);
            const rm::SkinWeightData* sw = nullptr;
            for (const rm::SkinWeightData& w : shaman.weights)
                sw = w.geosetId == static_cast<i32>(p.geoset) ? &w : sw;
            REQUIRE(sw);
            REQUIRE(sw->influences.size() == n);
            std::vector<u8> bytes = p.mesh->baked.data;
            for (usize v = 0; v < n; ++v) {
                f32 dz = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const i32 node = sw->influences[v].boneIdx[k];
                    if (node >= 0 && static_cast<usize>(node) < nodes)
                        dz += sw->influences[v].weight[k] * offsets[static_cast<usize>(node)].data[3][2];
                }
                f32 z = 0.0f;
                std::memcpy(&z, &bytes[v * 60 + 8], 4);
                z += dz;
                std::memcpy(&bytes[v * 60 + 8], &z, 4);
            }
            twinVbs.push_back(Vertices(*device, bytes));
            GBuffer::Surface s = SurfaceOf(shaman, p);
            rest.push_back(s);
            s.vb = twinVbs.back();
            twin.push_back(s);
            s = SurfaceOf(shaman, p);
            s.skin = skin;
            s.offsets = offsets.data();
            s.nodeCount = static_cast<i32>(nodes);
            skinned.push_back(s);
        }
        const GBuffer::Frame frame = FrameOn(shaman.bounds, {1, 0, 0});
        const auto draw = [&](const std::vector<GBuffer::Surface>& list) {
            return Render(*device, gb, frame, [&] {
                for (const GBuffer::Surface& s : list)
                    CHECK(gb.DrawSurface(s));
            });
        };
        const Images empty = Render(*device, gb, frame, [] {});
        const auto onGpu = Covered(draw(skinned), empty);
        const auto onCpu = Covered(draw(twin), empty);
        const auto atRest = Covered(draw(rest), empty);
        usize apart = 0, moved = 0;
        for (usize p = 0; p < onGpu.size(); ++p) {
            apart += onGpu[p] != onCpu[p] ? 1 : 0;
            moved += onGpu[p] != atRest[p] ? 1 : 0;
        }
        std::printf("[d4] route B skinning: %zu covered on the GPU, %zu on the CPU, %zu apart, %zu moved\n",
                    Count(onGpu), Count(onCpu), apart, moved);
        CHECK(Count(onGpu) > 2000);
        CHECK(apart * 100 < Count(onGpu));
        CHECK(moved * 20 > Count(onGpu));
        for (auto vb : twinVbs)
            device->Destroy(vb);
    }

    gb.ReleaseGpu();
    shaman.Release(*device);
    sword.Release(*device);
    barrel.Release(*device);
}

TEST_CASE("Our own exact programs draw what the game's draw", "[d4][install][d3d12]") {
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

    FolderProvider prebuilt(std::filesystem::path(WDX_SOURCE_DIR) / "prebuilt");
    renderer::bls::BlsShaderCache shaders(device.get(), &prebuilt, gfx::GfxApi::D3D12);
    GBuffer gb([&] { return device.get(); }, [&] { return &shaders; });
    // The slots a material finds, asked apart from the pass.
    d4p::D4RetailPrograms ported([&] { return device.get(); }, [&] { return &shaders; });
    REQUIRE(ported.Available());

    // The render-diff corpus's environment, monster, hero and item rows; the
    // weapons lie along +X, so they are seen from the side.
    struct Row {
        const char* path;
        Vector3f dir;
    };
    usize shared = 0, own = 0;
    for (const auto& [path, dir] : {Row{"base:meta\\Actor\\Zakarum_Barrel_01.acr", {1, 0, 0}},
                                    Row{"base:meta\\Actor\\Hell_Fort_Door_A_01_Dyn.acr", {1, 0, 0}},
                                    Row{"base:meta\\Actor\\sightlessEye_lilithProjectile_projectile_rock.acr", {1, 0, 0}},
                                    Row{"base:meta\\Actor\\fallen_shaman.acr", {1, 0, 0}},
                                    Row{"base:meta\\Appearance\\barM_stor166_TRS.app", {1, 0, 0}},
                                    Row{"base:meta\\Actor\\sword_base01.acr", {0, 1, 0}},
                                    Row{"base:meta\\Actor\\wand_uniq03.acr", {0, 1, 0}},
                                    // A rigid effect, dissolved away while its
                                    // instance rows lacked the actor's values.
                                    Row{"base:meta\\Actor\\Barbarian_upheaval_payload_BigRocks.acr", {1, 0, 0}}}) {
        Actor a = Open(*device, reader, cache, path);
        // What both draw, and what the module alone does: a scene shader's.
        std::vector<const Piece*> both, ours;
        for (const Piece& p : a.pieces) {
            d4p::D4RetailPrograms::Pair pair;
            const d4p::D4RetailMiss miss = ported.Find(p.surface->game->vsProgram, p.surface->game->psProgram, pair);
            if (miss != d4p::D4RetailMiss::None)
                std::printf("[d4] module: '%s' not drawn: %s\n", p.surface->shader.c_str(),
                            d4p::D4RetailMissName(miss));
            else
                (p.surface->game->instanced ? ours : both).push_back(&p);
        }
        std::printf("[d4] module: %s: %zu of %zu pieces drawn by both, %zu by the module alone\n", path,
                    both.size(), a.pieces.size(), ours.size());
        shared += both.size();
        own += ours.size();

        const GBuffer::Frame frame = FrameOn(a.bounds, dir);
        const auto draw = [&](const std::vector<const Piece*>& list, bool module) {
            gb.SetPreferModule(module);
            return Render(*device, gb, frame, [&] {
                for (const Piece* p : list)
                    CHECK(gb.DrawSurface(SurfaceOf(a, *p)));
            });
        };
        const Images empty = Render(*device, gb, frame, [] {});
        if (!both.empty()) {
            const Images game = draw(both, false);
            const Images module = draw(both, true);
            const usize covered = Count(Covered(game, empty));
            const usize exact = static_cast<usize>(kSize) * kSize - Apart(game, module, 0);
            const usize apart = Apart(game, module, 2);
            std::printf("[d4] module against the game's: %zu covered, %zu of all pixels identical, %zu apart by "
                        "more than 2 steps\n",
                        covered, exact, apart);
            CHECK(covered > 500);
            CHECK(apart * 100 <= covered);
        }
        if (!ours.empty()) {
            // The game's programs refuse these: the instance rows place them.
            const Images img = draw(ours, true);
            const Facing f = Measure(img, Covered(img, empty));
            std::printf("[d4] module alone: %zu covered, %zu toward the camera\n", f.covered, f.toward);
            CHECK(f.covered > 500);
            CHECK(f.toward >= f.covered * 9 / 10);
        }
        a.Release(*device);
    }
    CHECK(shared > 0);
    CHECK(own > 0);

    // RT0's velocity: an actor that stood leaves the clear's middle, one that
    // moved leaves its step, the same by its world as by its bones, and the
    // same from the game's programs as from ours.
    {
        Actor a = Open(*device, reader, cache, "base:meta\\Actor\\fallen_shaman.acr");
        const GBuffer::Frame frame = FrameOn(a.bounds, {1, 0, 0});
        const std::vector<Matrix44f> rest(a.adapter->NodeCount(), Matrix44f::identity());
        // RT0's mean velocity in thousandths of the picture where the pass drew: x and y about
        // the middle, each by a power of two, whose exponents share z (gbuffer_encode.slang).
        const auto velocity = [&](bool module, f32 worldStep, f32 boneStep) {
            const auto shift = [&](f32 step) { return Matrix44f::translation({0, step * a.bounds.max.z, 0}); };
            const std::vector<Matrix44f> last(rest.size(), shift(-boneStep));
            gb.SetPreferModule(module);
            const Images empty = Render(*device, gb, frame, [] {});
            const Images img = Render(*device, gb, frame, [&] {
                for (const Piece& p : a.pieces) {
                    GBuffer::Surface s = SurfaceOf(a, p);
                    s.skin = p.surface->gameSkin;
                    s.offsets = rest.data();
                    s.nodeCount = static_cast<i32>(rest.size());
                    s.prevWorld = shift(-worldStep);
                    s.prevOffsets = last.data();
                    CHECK(gb.DrawSurface(s));
                }
            });
            std::vector<u8> rt0;
            REQUIRE(device->ReadbackTexture(gb.Target(0), kSize, kSize, rt0));
            const std::vector<bool> covered = Covered(img, empty);
            f64 x = 0.0, y = 0.0;
            for (usize p = 0; p < covered.size(); ++p) {
                if (!covered[p])
                    continue;
                const u8* px = &rt0[4 * p];
                const auto axis = [](i32 value, i32 exponent) {
                    return std::ldexp((value / 255.0 - 0.5) * 2000.0, exponent - 15);
                };
                x += axis(px[0], px[2] >> 4);
                y += axis(px[1], px[2] & 15);
            }
            const f64 n = static_cast<f64>(std::max<usize>(Count(covered), 1));
            std::printf("[d4] RT0's velocity (%s, world %+.2f, bones %+.2f): %+.3f %+.3f\n",
                        module ? "ours" : "the game's", worldStep, boneStep, x / n, y / n);
            return std::pair{x / n, y / n};
        };
        const auto apart = [](const auto& p, const auto& q) {
            return std::max(std::abs(p.first - q.first), std::abs(p.second - q.second));
        };
        const auto stood = velocity(false, 0.0f, 0.0f);
        const auto right = velocity(false, 0.05f, 0.0f), left = velocity(false, -0.05f, 0.0f);
        CHECK(apart(stood, std::pair{0.0, 0.0}) < 0.1);
        // World +Y is the view's right from the actor's front.
        CHECK(right.first > 5.0);
        CHECK(left.first < -5.0);
        CHECK(apart(velocity(false, 0.0f, 0.05f), right) < 0.3);
        CHECK(apart(velocity(true, 0.0f, 0.0f), stood) < 0.1);
        CHECK(apart(velocity(true, 0.05f, 0.0f), right) < 0.3);
        CHECK(apart(velocity(true, 0.0f, 0.05f), right) < 0.3);
        a.Release(*device);
    }

    ported.ReleaseGpu();
    gb.ReleaseGpu();
}

TEST_CASE("Route A cuts SpeedTree 8's cards where its depth pre-pass does", "[d4][install]") {
    io::FileContentProvider reader;
    const std::string root = reader.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    io::D4AssetCache cache(&reader);
    REQUIRE(cache.Game());

    const char* beech = "base:meta\\Appearance\\Frac_Foliage_Tree_Beech_Large_01.app";
    const auto adapter = io::D4ModelAdapter::Load(ContentRef::FromPath(beech), cache);
    REQUIRE(adapter);
    const auto table = d4p::BuildD4SurfaceTable(*adapter);
    REQUIRE(table);
    // Pass 0 tests no alpha. Pass 1 keeps alpha x 0.2 (the beech's alpha
    // scalar) above 25/255.
    usize cards = 0;
    for (u32 i = 0; i < table->Count(); ++i) {
        const d4p::D4Surface* s = table->Surface(i);
        if (s->shader != "speed_tree_8_alpha_pbr")
            continue;
        ++cards;
        CHECK(std::abs(s->data.family.y - 25.0f / 255.0f / 0.2f) < 1e-6f);
    }
    CHECK(cards > 0);
}

// The game draws every pass no ShaderFX asks for (`sub_140C87E50`). A geoset's
// own surface keeps its place, its later passes' follow every geoset's.
TEST_CASE("A Diablo IV geoset draws every pass its shader always does", "[d4][install]") {
    io::FileContentProvider reader;
    const std::string root = reader.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    io::D4AssetCache cache(&reader);
    cache.SetGamePrograms(true);
    REQUIRE(cache.Game());

    struct Later {
        u32 pass;
        i32 layer;
        d4p::D4Family family;
        bool fromActor;
        bool depthPass; ///< it draws at its shader's pre-pass
    };
    const auto check = [&](const char* path, const char* shader, d4p::D4Family own, const std::vector<Later>& want) {
        CAPTURE(path);
        const auto adapter = io::D4ModelAdapter::Load(ContentRef::FromPath(path), cache);
        REQUIRE(adapter);
        const auto table = d4p::BuildD4SurfaceTable(*adapter);
        REQUIRE(table);
        const usize geosets = adapter->Geosets().size();
        usize seen = 0, later = 0;
        std::string shaders;
        for (u32 g = 0; g < geosets; ++g) {
            const d4p::D4Surface* s = table->Surface(g);
            shaders += s->shader + " ";
            CHECK_FALSE(s->later);
            later += s->laterCount;
            if (s->shader != shader)
                continue;
            ++seen;
            CHECK(s->family == own);
            REQUIRE(s->laterCount == want.size());
            i16 order = s->order;
            for (u32 k = 0; k < s->laterCount; ++k) {
                const d4p::D4Surface* l = table->Surface(s->laterBegin + k);
                REQUIRE((l && l->game));
                CHECK(l->later);
                CHECK(l->game->pass == want[k].pass);
                CHECK(l->game->layer == want[k].layer);
                CHECK(l->family == want[k].family);
                CHECK(l->fromActor == want[k].fromActor);
                CHECK((s->inGameUnits && l->inGameUnits));
                CHECK((l->game->depthPass != nullptr) == want[k].depthPass);
                CHECK(l->gameTextures.size() == l->game->textures.size());
                CHECK(l->gameTextures.size() <= d4p::D4GameGBuffer::kPsTextures);
                // An actor's flagged passes sort in pass order at its one distance.
                if (s->fromActor && l->fromActor)
                    CHECK(l->order > order);
                order = l->order;
            }
        }
        INFO("its shaders: " << shaders);
        CHECK(seen > 0);
        CHECK(table->Count() == geosets + later);
    };
    using F = d4p::D4Family;
    // Its depth, then its colour EQUAL to it, then its blur as it moves.
    check("base:meta\\Appearance\\ghost_melee_male.app", "monster_ghost2", F::Vfx,
          {{1, 1, F::Vfx, true, false}, {2, 23, F::Vfx, false, false}});
    // The cards' lit colour over the cut ones.
    check("base:meta\\Appearance\\druM_H01.app", "hero_hair_high", F::Actor, {{1, 1, F::Vfx, false, false}});
    // The body, which the pre-pass laid; the smear before it is the scene's.
    check("base:meta\\Appearance\\s08_Hollow_Caster_apparition_temp.app", "monster_opaque_apparitions", F::Vfx,
          {{2, 14, F::Actor, true, true}});
    // A blur after the colour: a slash's, a flying rock's.
    check("base:meta\\Appearance\\drowned_brute_weaponTrail.app", "vfx_actor_weaponTrail", F::Vfx,
          {{1, 23, F::Vfx, false, false}});
    check("base:meta\\Appearance\\barbarian_leap_largePhysRocks.app",
          "vfx_actor_gbuffer_simple_lit_pbr_motionBlur_skinEnabled", F::Actor, {{1, 23, F::Vfx, false, false}});
    // Water over a body: a blur, then a push.
    check("base:meta\\Appearance\\Khazra_Brute_watergolem.app", "procgen_water_golem", F::GBufferBlend,
          {{1, 23, F::Vfx, false, false}, {2, 4, F::Vfx, false, false}});
    // SpeedTree 8's pre-pass is no draw of its own.
    check("base:meta\\Appearance\\Frac_Foliage_Tree_Beech_Large_01.app", "speed_tree_8_alpha_pbr", F::Environment, {});
}

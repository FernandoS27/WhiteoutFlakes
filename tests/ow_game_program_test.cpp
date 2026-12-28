// ============================================================================
// Overwatch's own programs on D3D12 (OVERWATCH_MATERIAL_PLAN.md M6): that every
// one of the installed game draws through OwGameGBuffer, which is to say that our
// register layout, vertices and targets are what they were compiled for.
//
// Hidden, since it reads some thousands of programs. Without an install or a
// D3D12 device it skips, and skipped is not passed. WHITEOUT_OW_PART=2/4 draws the
// second quarter of them alone, so that parts can run beside each other.
// The second case, [.ow-graphs], needs the install alone: that the viewer asks for every
// program a graph of ours names, since one it never asks for is never drawn.
// ============================================================================

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif

#include <catch2/catch_test_macros.hpp>

#include <whiteout/models/ow/parser.h>

#include "gfx/gfx.h"
#include "gfx/gfx_native.h"
#include "io/file_content_provider.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_files.h"
#include "io/ow/ow_game_program.h"
#include "io/ow/ow_graphs.h"
#include "io/ow/ow_material.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_paths.h"
#include "renderer/profiles/overwatch/ow_game_gbuffer.h"
#include "renderer/profiles/overwatch/ow_gbuffer.h"
#include "renderer/types.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace ::whiteout;
using namespace ::whiteout::flakes;
using namespace ::whiteout::flakes::io;
namespace ow = ::whiteout::models::ow;
namespace rp = ::whiteout::flakes::renderer::profiles::overwatch;

namespace {

constexpr i32 kSize = 16;
constexpr u32 kStride = 68; // DescribeOwVertex's

/// Of @p groups, one for every set of programs and way to blend them: some fifty
/// thousand hold some thousands. One without a main pixel and vertex program (the
/// frame's own passes, a depth) draws no surface.
std::vector<ow::Guid> Distinct(IContentProvider& reader, const std::vector<ow::Guid>& groups) {
    using Set = std::tuple<u32, std::vector<ow::Guid>>;
    std::vector<std::optional<Set>> sets(groups.size());
    ow::Parser parser;
    OwReadFiles(reader, groups, [&](usize i, std::vector<u8>&& bytes) {
        if (const auto group = parser.parseShaderGroup(bytes); group && group->main() && group->mainVertex()) {
            Set& set = sets[i].emplace(group->flags, std::vector<ow::Guid>{});
            for (const ow::ShaderProgram& p : group->programs)
                std::get<1>(set).push_back(p.shader);
        }
    });
    std::set<Set> seen;
    std::vector<ow::Guid> out;
    for (usize i = 0; i < groups.size(); ++i)
        if (sets[i] && seen.insert(*sets[i]).second)
            out.push_back(groups[i]);
    return out;
}

} // namespace

TEST_CASE("Every program of the game draws", "[.ow-programs][install]") {
    const auto device = gfx::CreateDevice(gfx::GfxApi::D3D12);
    if (!device || !rp::OwGameGBuffer::Runs(*device))
        SKIP("no D3D12 device");
    FileContentProvider reader;
    const char* named = std::getenv("WHITEOUT_CASC_OW");
    const std::string root = named && *named ? named : reader.GamePath(ProductId::Overwatch);
    if (root.empty())
        SKIP("no Overwatch install found");
    reader.SetGame(ProductId::Overwatch);
    reader.SetInstallPath(root);
    OwAssetCache cache{&reader};

    std::vector<ow::Guid> groups;
    for (const std::string& path : reader.ListFiles("contentmanifestfiles/windows-" + std::string(kOwRegion), true))
        if (const ow::Guid guid = OwGuidOfPath(path); ow::assetType(guid) == ow::AssetType::ShaderGroup)
            groups.push_back(guid);
    REQUIRE(groups.size() > 1000);
    const usize all = groups.size();
    groups = Distinct(reader, groups);
    std::fprintf(stderr, "%zu groups, %zu with programs of their own\n", all, groups.size());
    if (const char* text = std::getenv("WHITEOUT_OW_PART")) {
        usize part = 0, parts = 0;
        REQUIRE(std::sscanf(text, "%zu/%zu", &part, &parts) == 2);
        REQUIRE((part >= 1 && part <= parts));
        const usize first = groups.size() * (part - 1) / parts, end = groups.size() * part / parts;
        groups = std::vector<ow::Guid>(groups.begin() + first, groups.begin() + end);
    }

    const std::array<u8, 3 * kStride> vertices{};
    const std::array<renderer::BoneVertex, 3> boneVertices{};
    const std::array<u32, 3> indices{0, 1, 2};
    const std::array<Matrix44f, 1> palette{Matrix44f::identity()};
    const auto attributes = DescribeOwVertex();
    rp::OwGameGBuffer::Surface s;
    s.attributes = attributes;
    s.vb = device->CreateBuffer({.size = sizeof(vertices), .usage = gfx::BufferUsage::Vertex}, vertices.data());
    s.stride = kStride;
    s.ib = device->CreateBuffer({.size = sizeof(indices), .usage = gfx::BufferUsage::Index}, indices.data());
    s.indexCount = 3;
    s.layoutId = 1;
    s.world = Matrix44f::identity();
    const gfx::BufferHandle bones =
        device->CreateBuffer({.size = sizeof(boneVertices), .usage = gfx::BufferUsage::Vertex}, boneVertices.data());

    rp::OwGameGBuffer game;
    gfx::TextureDesc depthDesc{};
    depthDesc.width = depthDesc.height = kSize;
    depthDesc.format = rp::OwGBuffer::kDepthFormat;
    depthDesc.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
    const gfx::TextureHandle depth = device->CreateTexture(depthDesc, nullptr);
    // The viewer's scene: its colour, and two targets the programs leave alone.
    rp::OwGBuffer::SceneTarget scene;
    scene.color = gfx::Format::R16G16B16A16_FLOAT;
    scene.extra[0] = scene.extra[1] = gfx::Format::R16G16B16A16_FLOAT;
    scene.extraCount = 2;
    scene.depth = depthDesc.format;
    std::array<gfx::TextureHandle, 3> sceneTargets;
    for (gfx::TextureHandle& t : sceneTargets)
        t = device->CreateColorTarget(kSize, kSize, scene.color);
    using Pass = OwGameProgram::Pass;
    std::map<Pass, usize> drawn, refused;
    usize unread = 0, noBones = 0, lit = 0;
    constexpr usize kAtOnce = 128;
    for (usize from = 0; from < groups.size(); from += kAtOnce) {
        std::vector<std::shared_ptr<const OwMaterial>> materials;
        for (usize i = from; i < std::min(from + kAtOnce, groups.size()); ++i) {
            OwMaterial m;
            m.material.shaderGroup = groups[i];
            materials.push_back(std::make_shared<const OwMaterial>(std::move(m)));
        }
        const auto programs = cache.GameMaterials(materials);
        unread += static_cast<usize>(std::ranges::count(programs, nullptr));
        REQUIRE(game.Prepare(*device, kSize, kSize, 16));
        game.SetView(*device, {.view = Matrix44f::identity(), .projection = Matrix44f::identity()});
        const auto draw = [&](Pass pass) {
            for (const auto& program : programs) {
                if (!program || program->program->pass() != pass)
                    continue;
                if (pass == Pass::Forward && program->program->lit()) {
                    ++lit;
                    continue;
                }
                s.game = &program;
                bool drew = true;
                for (const bool skinned : {false, true}) {
                    if (skinned && !program->program->skinned) {
                        ++noBones;
                        continue;
                    }
                    s.boneVb = skinned ? bones : gfx::BufferHandle::Invalid;
                    s.palette = skinned ? std::span<const Matrix44f>(palette) : std::span<const Matrix44f>{};
                    drew = (pass == Pass::Forward ? game.DrawOver(*device, s, scene) : game.Draw(*device, s)) && drew;
                }
                ++(drew ? drawn : refused)[pass];
            }
            device->GetImmediateContext()->EndRenderPass();
        };
        game.BeginSolids(*device, depth);
        draw(Pass::Solid);
        game.BeginDecals(*device, depth);
        draw(Pass::Decal);
        device->GetImmediateContext()->BeginRenderPassLoadMrt(sceneTargets.data(), 3, depth, true);
        draw(Pass::Forward);
        // Submitted, so that the frame's rings start again.
        std::vector<u8> pixels;
        REQUIRE(device->ReadbackTexture(game.Target(0), kSize, kSize, pixels));
        std::fprintf(stderr, "%zu of %zu\n", std::min(from + kAtOnce, groups.size()), groups.size());
    }
    WARN(groups.size() << " groups, " << unread << " not read, " << noBones << " with no program for bones; solid "
                       << drawn[Pass::Solid] << " drawn, " << refused[Pass::Solid] << " not; decals "
                       << drawn[Pass::Decal] << " drawn, " << refused[Pass::Decal] << " not; over the scene "
                       << drawn[Pass::Forward] << " drawn, " << refused[Pass::Forward] << " not, " << lit
                       << " lit, which are ours to draw");
    CHECK(refused[Pass::Solid] == 0);
    CHECK(refused[Pass::Decal] == 0);
    // A screen effect's, which no model wears: D3D12 has no pipeline for its one output.
    CHECK(refused[Pass::Forward] <= 12);
    game.ReleaseGpu(*device);
    device->Destroy(depth);
    for (const gfx::TextureHandle t : sceneTargets)
        device->Destroy(t);
    for (const gfx::BufferHandle b : {s.vb, s.ib, bones})
        device->Destroy(b);
}

TEST_CASE("Every graph of ours is drawn by some surface", "[.ow-graphs][install]") {
    FileContentProvider reader;
    const char* named = std::getenv("WHITEOUT_CASC_OW");
    const std::string root = named && *named ? named : reader.GamePath(ProductId::Overwatch);
    if (root.empty())
        SKIP("no Overwatch install found");
    reader.SetGame(ProductId::Overwatch);
    reader.SetInstallPath(root);

    std::vector<ow::Guid> groups;
    for (const std::string& path : reader.ListFiles("contentmanifestfiles/windows-" + std::string(kOwRegion), true))
        if (const ow::Guid guid = OwGuidOfPath(path); ow::assetType(guid) == ow::AssetType::ShaderGroup)
            groups.push_back(guid);
    REQUIRE(groups.size() > 1000);

    std::set<ow::Guid> inTheGame, drawn;
    ow::Parser parser;
    OwReadFiles(reader, groups, [&](usize, std::vector<u8>&& bytes) {
        const auto group = parser.parseShaderGroup(bytes);
        if (!group)
            return;
        for (const ow::ShaderProgram& p : group->programs)
            if (OwGraphOf(p.shader))
                inTheGame.insert(p.shader);
        if (const ow::ShaderProgram* p = OwSurfaceProgram(*group); p && OwGraphOf(p->shader))
            drawn.insert(p->shader);
    });
    WARN(inTheGame.size() << " programs of the game have a graph, " << drawn.size() << " of them are drawn by it");
    REQUIRE(!inTheGame.empty());
    for (const ow::Guid program : inTheGame) {
        CAPTURE(program);
        CHECK(drawn.contains(program));
    }
}

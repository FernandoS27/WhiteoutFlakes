// ============================================================================
// Diablo II Resurrected geometry through D2rModelAdapter (D2R_MODELS_PLAN.md P3).
//
// Three files the installed game ships — a character part, an item and a prop —
// read through the storage as the viewer reads them, and pinned: their geosets,
// vertices and triangles, their bounds in the renderer's space, their UV ranges
// and tangent signs. Also the two facts the shading rests on, measured here so
// a change to the adapter that breaks them fails a test rather than a render:
//
//   - the basis: the model faces +X with its left at +Y and up at +Z, and the
//     bind pose skins every vertex to where it is stored;
//   - the bitangent: D2R's program builds it as tangent.w * cross(T, N), and on
//     shipped meshes that points AGAINST dP/dv, so a normal map's green is +y
//     toward decreasing v. The renderer keeps the game's construction.
//
// `[install]`: reads the install through CASC (detected, or WHITEOUT_CASC_D2R
// through the provider's records). Without one it skips, and skipped is not
// passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/file_content_provider.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/d2r/model.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D2rAssetCache;
using ::whiteout::flakes::io::D2rModelAdapter;
using ::whiteout::flakes::io::FileContentProvider;
namespace rm = ::whiteout::flakes::renderer::model;
using Catch::Matchers::WithinAbs;

TEST_CASE("A Diablo II Resurrected model name resolves the way unit files spell it", "[d2r]") {
    using ::whiteout::flakes::io::D2rModelCandidates;
    // A part named without its LOD: itself, then LOD 0.
    const auto bare = D2rModelCandidates("data/hd/character/enemy/fallen1/torso.model");
    REQUIRE(bare.size() == 2);
    CHECK(bare[0] == "data:data/hd/character/enemy/fallen1/torso.model");
    CHECK(bare[1] == "data:data/hd/character/enemy/fallen1/torso_lod0.model");
    // A LOD opens as it is, in any case and under the root it already has.
    const auto lod = D2rModelCandidates("data:data\\hd\\x\\door_LOD2.MODEL");
    REQUIRE(lod.size() == 1);
    CHECK(lod[0] == "data:data\\hd\\x\\door_LOD2.MODEL");
    CHECK(D2rModelCandidates("data/hd/x.texture").empty());
    CHECK(::whiteout::flakes::io::D2rGamePathKey("DATA:data\\HD\\Fallen_ORM.texture") ==
          "data/hd/fallen_orm.texture");
}

namespace {

struct Measured {
    usize geosets = 0;
    usize vertices = 0;
    usize triangles = 0;
    usize tangentPlus = 0;
    usize tangentMinus = 0;
    f32 uMin = 1e9f, uMax = -1e9f, vMin = 1e9f, vMax = -1e9f;
    // Triangles whose tangent.w * cross(T, N) points along dP/dv, and against.
    usize bitangentAlong = 0;
    usize bitangentAgainst = 0;
    usize badIndices = 0;
};

struct BakedVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
};
static_assert(sizeof(BakedVertex) == 48);

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Measured Measure(const std::vector<rm::MeshData>& meshes) {
    Measured m;
    m.geosets = meshes.size();
    for (const rm::MeshData& mesh : meshes) {
        REQUIRE(mesh.baked.Valid());
        REQUIRE(mesh.baked.stride == sizeof(BakedVertex));
        const usize n = mesh.baked.VertexCount();
        CHECK(n == mesh.positions.size());
        std::vector<BakedVertex> v(n);
        std::memcpy(v.data(), mesh.baked.data.data(), n * sizeof(BakedVertex));
        m.vertices += n;
        m.triangles += mesh.indices.size() / 3;
        for (const BakedVertex& x : v) {
            (x.tangent.w > 0.0f ? m.tangentPlus : m.tangentMinus)++;
            m.uMin = std::min(m.uMin, x.uv.x);
            m.uMax = std::max(m.uMax, x.uv.x);
            m.vMin = std::min(m.vMin, x.uv.y);
            m.vMax = std::max(m.vMax, x.uv.y);
        }
        for (usize i = 0; i + 3 <= mesh.indices.size(); i += 3) {
            const u32 a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            if (a >= n || b >= n || c >= n) {
                ++m.badIndices;
                continue;
            }
            const Vector3f e1{v[b].position.x - v[a].position.x, v[b].position.y - v[a].position.y,
                              v[b].position.z - v[a].position.z};
            const Vector3f e2{v[c].position.x - v[a].position.x, v[c].position.y - v[a].position.y,
                              v[c].position.z - v[a].position.z};
            const f32 du1 = v[b].uv.x - v[a].uv.x, dv1 = v[b].uv.y - v[a].uv.y;
            const f32 du2 = v[c].uv.x - v[a].uv.x, dv2 = v[c].uv.y - v[a].uv.y;
            const f32 det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12f)
                continue;
            const Vector3f dPdv{(e2.x * du1 - e1.x * du2) / det, (e2.y * du1 - e1.y * du2) / det,
                                (e2.z * du1 - e1.z * du2) / det};
            const Vector3f t{v[a].tangent.x, v[a].tangent.y, v[a].tangent.z};
            const Vector3f bitangent = Cross(t, v[a].normal);
            (Dot(bitangent, dPdv) * v[a].tangent.w > 0.0f ? m.bitangentAlong : m.bitangentAgainst)++;
        }
    }
    return m;
}

// Every node's palette entry at bind: inverse bind times bind world.
f32 WorstBindPalette(D2rModelAdapter& adapter) {
    const rm::SkeletonData skeleton = adapter.GetSkeleton();
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest{});
    REQUIRE(pose.boneWorldMatrices.size() == static_cast<usize>(skeleton.nodeCount));
    f32 worst = 0.0f;
    for (i32 i = 0; i < skeleton.nodeCount; ++i) {
        const Matrix44f p = skeleton.inverseBindMatrices[static_cast<usize>(i)] *
                            pose.boneWorldMatrices[static_cast<usize>(i)];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                worst = std::max(worst, std::fabs(p.data[r][c] - (r == c ? 1.0f : 0.0f)));
    }
    return worst;
}

Vector3f NodePosition(D2rModelAdapter& adapter, const char* name) {
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest{});
    for (usize n = 0; n < adapter.NodeCount(); ++n)
        if (adapter.NodeName(n) == name)
            return {pose.boneWorldMatrices[n].data[3][0], pose.boneWorldMatrices[n].data[3][1],
                    pose.boneWorldMatrices[n].data[3][2]};
    FAIL("no node " << name);
    return {};
}

void Print(const char* what, const Measured& m, const flakes::ModelBounds& b) {
    std::printf("[d2r] %s: %zu geosets, %zu vertices, %zu triangles, tangent w +%zu -%zu, "
                "u [%.4f %.4f] v [%.4f %.4f], bitangent along dP/dv %zu against %zu, "
                "bounds (%.3f %.3f %.3f)-(%.3f %.3f %.3f)\n",
                what, m.geosets, m.vertices, m.triangles, m.tangentPlus, m.tangentMinus, m.uMin,
                m.uMax, m.vMin, m.vMax, m.bitangentAlong, m.bitangentAgainst, b.min.x, b.min.y,
                b.min.z, b.max.x, b.max.y, b.max.z);
}

void CheckBounds(const flakes::ModelBounds& b, Vector3f lo, Vector3f hi) {
    REQUIRE(b.valid);
    CHECK_THAT(b.min.x, WithinAbs(lo.x, 2e-3));
    CHECK_THAT(b.min.y, WithinAbs(lo.y, 2e-3));
    CHECK_THAT(b.min.z, WithinAbs(lo.z, 2e-3));
    CHECK_THAT(b.max.x, WithinAbs(hi.x, 2e-3));
    CHECK_THAT(b.max.y, WithinAbs(hi.y, 2e-3));
    CHECK_THAT(b.max.z, WithinAbs(hi.z, 2e-3));
}

} // namespace

TEST_CASE("Diablo II Resurrected models open in the renderer's space", "[d2r][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D2r);
    if (root.empty())
        SKIP("no Diablo II Resurrected install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D2r);
    reader.SetInstallPath(root);
    D2rAssetCache cache(&reader);

    const auto open = [&](const char* path) {
        // By the name a unit file would use where there is one, as the spawn
        // resolves it.
        std::shared_ptr<D2rModelAdapter> adapter;
        for (const std::string& candidate : ::whiteout::flakes::io::D2rModelCandidates(path)) {
            auto bytes = reader.ReadFile(candidate);
            if (!bytes || bytes->empty())
                continue;
            CHECK(::whiteout::flakes::io::LooksLikeD2r(*bytes));
            adapter = D2rModelAdapter::LoadModel(ContentRef::FromPath(candidate), *bytes, cache);
            break;
        }
        REQUIRE(adapter);
        return adapter;
    };

    SECTION("Fallen's torso: nine meshes, one of them split over two materials") {
        auto adapter = open("data/hd/character/enemy/fallen1/torso.model");
        const auto meshes = adapter->GetMeshes();
        const Measured m = Measure(meshes);
        const auto bounds = adapter->GetBounds();
        Print("fallen1 torso_lod0", m, bounds);
        CHECK(m.geosets == 10);
        CHECK(m.triangles == 33973);
        CHECK(m.vertices == 20485);
        CHECK(m.badIndices == 0);
        CHECK(m.tangentPlus == 3088);
        CHECK(m.tangentMinus == 17397);
        CHECK(m.uMin >= 0.0f);
        CHECK(m.uMax <= 1.0f);
        CHECK(m.vMin >= 0.0f);
        CHECK(m.vMax <= 1.0f);
        CHECK(m.bitangentAgainst > 90 * m.bitangentAlong);
        // Maya's (x, y, z) is the renderer's (y, z, x): Y up becomes Z up.
        CheckBounds(bounds, {-0.900f, -1.842f, -0.020f}, {0.558f, 1.842f, 5.003f});

        // Faces +X, left at +Y: the jaw is ahead of the head, the left hand on
        // the left.
        const Vector3f head = NodePosition(*adapter, "head_bind_jnt");
        const Vector3f jaw = NodePosition(*adapter, "jaw_bind_jnt");
        const Vector3f left = NodePosition(*adapter, "L_hand_bind_jnt");
        const Vector3f right = NodePosition(*adapter, "R_hand_bind_jnt");
        CHECK(jaw.x > head.x);
        CHECK(left.y > 0.5f);
        CHECK(right.y < -0.5f);
        CHECK(head.z > 3.0f);
        CHECK(WorstBindPalette(*adapter) < 1e-4f);

        // Every binding resolves, and every vertex's weights add to one.
        for (const rm::SkinWeightData& sw : adapter->GetSkinWeights()) {
            for (const rm::VertexInfluence& inf : sw.influences) {
                f32 sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    CHECK(inf.boneIdx[k] < static_cast<i32>(adapter->NodeCount()));
                    sum += inf.weight[k];
                }
                CHECK_THAT(sum, WithinAbs(1.0, 0.02));
            }
        }

        // The armour cuts out at the material's threshold; the maps are keyed
        // by storage path, the data ones flagged linear.
        const auto textures = adapter->GetTextures();
        bool sawAlbedo = false;
        for (usize g = 0; g < adapter->Geosets().size(); ++g) {
            const auto maps = adapter->MapsOf(g);
            if (maps.albedo >= 0) {
                sawAlbedo = true;
                CHECK_FALSE(textures[static_cast<usize>(maps.albedo)].linearData);
                CHECK(textures[static_cast<usize>(maps.albedo)].sharedKey.starts_with("data:data/hd/"));
            }
            if (maps.normal >= 0)
                CHECK(textures[static_cast<usize>(maps.normal)].linearData);
            if (maps.orm >= 0)
                CHECK(textures[static_cast<usize>(maps.orm)].linearData);
        }
        CHECK(sawAlbedo);
    }

    SECTION("The Fallen's scimitar: one rigid mesh, every tangent mirrored") {
        auto adapter = open("data/hd/items/weapon/sword/_monsters/fallen_scimitar/fallen_scimitar_lod0.model");
        const Measured m = Measure(adapter->GetMeshes());
        const auto bounds = adapter->GetBounds();
        Print("fallen_scimitar_lod0", m, bounds);
        CHECK(m.geosets == 1);
        CHECK(m.vertices == 3242);
        CHECK(m.triangles == 5130);
        CHECK(m.badIndices == 0);
        CHECK(m.tangentPlus == 0);
        CHECK(m.tangentMinus == 3242);
        CHECK_THAT(m.uMin, WithinAbs(0.0082, 1e-3));
        CHECK_THAT(m.uMax, WithinAbs(0.9927, 1e-3));
        CHECK_THAT(m.vMin, WithinAbs(0.0112, 1e-3));
        CHECK_THAT(m.vMax, WithinAbs(0.9863, 1e-3));
        // The blade stands up the Z axis.
        CheckBounds(bounds, {-0.969f, -0.110f, -0.759f}, {0.445f, 0.110f, 2.422f});
        CHECK(WorstBindPalette(*adapter) < 1e-4f);
        // D2R's bitangent, w * cross(T, N), runs against dP/dv.
        CHECK(m.bitangentAgainst > 99 * m.bitangentAlong);
    }

    SECTION("A barracks prop: two meshes over nineteen material groups, tiled UVs") {
        auto adapter = open("data/hd/env/model/act1/barracks/act1_barracks_barrels/l_barrel01_lod0.model");
        const Measured m = Measure(adapter->GetMeshes());
        const auto bounds = adapter->GetBounds();
        Print("l_barrel01_lod0", m, bounds);
        CHECK(m.geosets == 19);
        CHECK(m.triangles == 25350);
        CHECK(m.badIndices == 0);
        CHECK(m.vMin < -0.9f);
        CHECK(m.vMax > 1.9f);
        // A geoset keeps the vertices its triangles use, so two groups that
        // share a seam both carry it.
        CHECK(m.vertices == 18235);
        CHECK(m.tangentPlus == 3935);
        CHECK(m.tangentMinus == 14300);
        CheckBounds(bounds, {-16.728f, -5.412f, -1.034f}, {0.855f, 2.565f, 8.811f});
        CHECK(WorstBindPalette(*adapter) < 1e-4f);
        CHECK(m.bitangentAgainst > 99 * m.bitangentAlong);
    }
}

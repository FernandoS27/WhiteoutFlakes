// EDIT_MODE_ANIMATION_NEXT_PLAN.md P5: an outline ghost is a mesh's feature
// edges -- borders and creases -- skinned by the ghost's pose. A cube's are its
// twelve however its corners are split; a smooth sphere has none; a two-sided
// sheet is its border, not a crease everywhere; and only the part the
// selection's subtree moves is drawn.

#include "edit/ghost_outline.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/model.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

wem::Mesh MeshOf(const std::vector<Vector3f>& positions, const std::vector<std::vector<u32>>& faces) {
    geom::FaceSet set;
    set.vertexCount = static_cast<u32>(positions.size());
    for (const std::vector<u32>& f : faces)
        set.addFace(f);
    wem::Mesh mesh;
    mesh.setFaceSet(set);
    const std::span<Vector3f> at =
        mesh.attributes.getOrCreate<Vector3f>(geom::names::kPosition, geom::Domain::Vertex, geom::AttrType::F32x3);
    std::copy(positions.begin(), positions.end(), at.begin());
    return mesh;
}

/// A unit cube, each face its own four corners (24 vertices), as a model with
/// hard normals is split.
wem::Mesh SplitCube() {
    const Vector3f c[8] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    const u32 quads[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    std::vector<Vector3f> positions;
    std::vector<std::vector<u32>> faces;
    for (const auto& quad : quads) {
        std::vector<u32> face;
        for (const u32 corner : quad) {
            face.push_back(static_cast<u32>(positions.size()));
            positions.push_back(c[corner]);
        }
        faces.push_back(face);
    }
    return MeshOf(positions, faces);
}

/// A UV sphere with its seam column repeated, as an exporter writes one.
wem::Mesh Sphere(u32 segments, u32 rings) {
    constexpr f32 kPi = 3.14159265358979f;
    std::vector<Vector3f> positions;
    for (u32 r = 0; r <= rings; ++r)
        for (u32 s = 0; s <= segments; ++s) {
            const f32 phi = kPi * r / rings, theta = 2.0f * kPi * s / segments;
            positions.push_back({std::sin(phi) * std::cos(theta), std::sin(phi) * std::sin(theta), std::cos(phi)});
        }
    std::vector<std::vector<u32>> faces;
    const auto at = [&](u32 r, u32 s) { return r * (segments + 1) + s; };
    for (u32 r = 0; r < rings; ++r)
        for (u32 s = 0; s < segments; ++s) {
            if (r == 0)
                faces.push_back({at(r, s), at(r + 1, s), at(r + 1, s + 1)});
            else if (r + 1 == rings)
                faces.push_back({at(r, s), at(r + 1, s), at(r, s + 1)});
            else
                faces.push_back({at(r, s), at(r + 1, s), at(r + 1, s + 1), at(r, s + 1)});
        }
    return MeshOf(positions, faces);
}

usize EdgeCount(const std::vector<u32>& edges) {
    return edges.size() / 2;
}

} // namespace

TEST_CASE("a cube's feature edges are its twelve, however its corners are split", "[ghost-outline]") {
    CHECK(EdgeCount(edit::FeatureEdges(SplitCube())) == 12);
    // Past 90 degrees nothing of a cube is a crease.
    CHECK(EdgeCount(edit::FeatureEdges(SplitCube(), 95.0f)) == 0);
}

TEST_CASE("a smooth sphere has none at 40 degrees, seam and poles included", "[ghost-outline]") {
    CHECK(EdgeCount(edit::FeatureEdges(Sphere(24, 12))) == 0);
    // A coarse one is all creases.
    CHECK(EdgeCount(edit::FeatureEdges(Sphere(4, 2))) > 0);
}

TEST_CASE("a sheet is its border and its fold; two-sided, still only that", "[ghost-outline]") {
    // Two unit quads sharing x = 1, the second turned up by `deg`.
    const auto folded = [](f32 deg, bool twoSided) {
        const f32 a = deg * 3.14159265358979f / 180.0f;
        const std::vector<Vector3f> positions = {
            {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {1 + std::cos(a), 0, std::sin(a)}, {1 + std::cos(a), 1, std::sin(a)}};
        std::vector<std::vector<u32>> faces = {{0, 1, 2, 3}, {1, 4, 5, 2}};
        if (twoSided) {
            faces.push_back({3, 2, 1, 0});
            faces.push_back({2, 5, 4, 1});
        }
        return MeshOf(positions, faces);
    };
    CHECK(EdgeCount(edit::FeatureEdges(folded(30.0f, false))) == 6);
    CHECK(EdgeCount(edit::FeatureEdges(folded(90.0f, false))) == 7);
    // The back faces repeat the front's corners and are left out, so the sheet
    // is not three faces to an edge, nor a crease at every edge.
    CHECK(EdgeCount(edit::FeatureEdges(folded(30.0f, true))) == 6);
    CHECK(EdgeCount(edit::FeatureEdges(folded(90.0f, true))) == 7);
}

TEST_CASE("a model past the outline budget is outlined at a wider angle", "[ghost-outline]") {
    // Eight segments: neighbouring faces meet at about 45 degrees.
    wem::Model model;
    model.meshes.push_back(Sphere(8, 4));
    const usize at40 = EdgeCount(edit::FeatureEdges(model.meshes[0]));
    REQUIRE(at40 > 0);
    CHECK(EdgeCount(edit::ModelFeatureEdges(model)[0]) == at40);
    // Over a budget of one, 60 degrees: fewer.
    CHECK(EdgeCount(edit::ModelFeatureEdges(model, 1)[0]) < at40);
}

TEST_CASE("bench: an outline's cost on a 20k-face mesh", "[.bench][ghost-outline]") {
    // P5's budget step, on a stand-in worse than any rig: a coarse sphere is all
    // creases, so every edge is skinned. The HD Footman's own is
    // `anim_key_test "[.hd-footman][ghost-outline]"`.
    wem::Model model;
    model.meshes.push_back(Sphere(200, 100));
    wem::Mesh& mesh = model.meshes.back();
    const u32 vertices = mesh.vertexCount();
    mesh.skin.reset(vertices);
    for (u32 v = 0; v < vertices; ++v) {
        const geom::Influence in[2] = {{0u, 0.5f}, {1u, 0.5f}};
        mesh.skin.assignVertex(v, in);
    }
    const auto ms = [](auto&& run) {
        const auto start = std::chrono::steady_clock::now();
        run();
        return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    std::vector<std::vector<u32>> edges;
    const f64 find = ms([&] { edges = {edit::FeatureEdges(mesh, 1.0f)}; });
    const std::vector<std::vector<u32>> outline = edit::OutlineEdges(model, edges, std::vector<u8>{1, 1});
    const std::vector<Matrix44f> skin = {Matrix44f::identity(), Matrix44f::translation({0, 0, 1})};
    std::vector<Vector3f> ends;
    const f64 eight = ms([&] {
        for (int g = 0; g < 8; ++g) {
            ends.clear();
            edit::SkinOutline(model, outline, skin, ends);
        }
    });
    WARN("faces " << mesh.faceCount() << ", edges " << EdgeCount(edges[0]) << ": found in " << find
                  << " ms, 8 ghosts skinned in " << eight << " ms");
}

TEST_CASE("the outline is the part the subtree moves, at the ghost's pose", "[ghost-outline]") {
    // The bottom four corners on node 0, the top four on node 1.
    wem::Model model;
    model.meshes.push_back(SplitCube());
    wem::Mesh& cube = model.meshes.back();
    const std::span<const Vector3f> rest =
        std::as_const(cube).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    cube.skin.reset(static_cast<u32>(rest.size()));
    for (u32 v = 0; v < rest.size(); ++v) {
        const geom::Influence in{rest[v].z > 0.5f ? 1u : 0u, 1.0f};
        cube.skin.assignVertex(v, std::span<const geom::Influence>(&in, 1));
    }
    const std::vector<std::vector<u32>> edges = {edit::FeatureEdges(cube)};
    REQUIRE(EdgeCount(edges[0]) == 12);

    // Node 1 alone: the top square and the four sides that reach it.
    const std::vector<u8> top = {0, 1};
    const std::vector<std::vector<u32>> outline = edit::OutlineEdges(model, edges, top);
    REQUIRE(outline.size() == 1);
    CHECK(EdgeCount(outline[0]) == 8);
    // Nothing marked, nothing drawn.
    CHECK(edit::OutlineEdges(model, edges, std::vector<u8>{0, 0})[0].empty());

    // Lifted by node 1: every end on top rises by 5, every one below stays.
    const std::vector<Matrix44f> skin = {Matrix44f::identity(), Matrix44f::translation({0, 0, 5})};
    std::vector<Vector3f> ends;
    edit::SkinOutline(model, outline, skin, ends);
    REQUIRE(ends.size() == outline[0].size());
    for (usize i = 0; i < ends.size(); ++i) {
        const Vector3f& was = rest[outline[0][i]];
        CHECK(ends[i].z == Catch::Approx(was.z > 0.5f ? was.z + 5.0f : was.z));
        CHECK(ends[i].x == Catch::Approx(was.x));
    }
}

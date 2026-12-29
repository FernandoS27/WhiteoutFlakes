// Mesh overlay, the device-free half (DEBUG_VIEW_DESIGN.md §9): the edges a
// triangle list yields, how element states combine, the element buffer the
// overlay vertex stages pull from, and the constant-buffer layout they read.

#include <catch2/catch_test_macros.hpp>

#include "core/mesh_overlay.h"
#include "core/tonemap_math.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ops.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::core;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

// Two triangles sharing the 1-2 diagonal of a unit quad.
const std::vector<u32> kQuad = {0, 1, 2, 2, 1, 3};

const MeshEdge* Find(const std::vector<MeshEdge>& edges, u32 a, u32 b) {
    for (const auto& e : edges)
        if (e.a == a && e.b == b)
            return &e;
    return nullptr;
}

} // namespace

TEST_CASE("Edges are unique, ordered, and know their faces", "[mesh_overlay]") {
    const auto edges = BuildMeshEdges(kQuad, 4);
    REQUIRE(edges.size() == 5);
    for (const auto& e : edges)
        CHECK(e.a < e.b);
    const MeshEdge* diagonal = Find(edges, 1, 2);
    REQUIRE(diagonal);
    CHECK(diagonal->faces[0] == 0);
    CHECK(diagonal->faces[1] == 1);
    const MeshEdge* border = Find(edges, 0, 1);
    REQUIRE(border);
    CHECK(border->faces[0] == 0);
    CHECK(border->faces[1] == kMeshNoFace);
}

TEST_CASE("Degenerate and out-of-range triangles give no bad edges", "[mesh_overlay]") {
    // A sliver with a repeated corner has one real edge; a triangle naming a
    // vertex the geoset lacks contributes nothing.
    const std::vector<u32> indices = {0, 0, 1, 0, 1, 9};
    const auto edges = BuildMeshEdges(indices, 4);
    REQUIRE(edges.size() == 1);
    CHECK(edges[0].a == 0);
    CHECK(edges[0].b == 1);
    CHECK(edges[0].faces[1] == kMeshNoFace);
}

TEST_CASE("The edge list is every edge once, where it is first met", "[mesh_overlay]") {
    u32 seed = 11;
    const auto next = [&](u32 below) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % below;
    };
    for (u32 round = 0; round < 40; ++round) {
        const u32 vertices = 3 + next(60);
        std::vector<u32> indices;
        for (u32 t = next(200); t != 0; --t)
            for (u32 k = 0; k < 3; ++k)
                // Every third round is a fan about one point; an index past the end now and then.
                indices.push_back(round % 3 == 0 && k == 0 ? 0 : next(vertices + (round % 2)));
        std::vector<MeshEdge> expected;
        for (u32 f = 0; f * 3 + 2 < indices.size(); ++f) {
            const u32* tri = &indices[f * 3];
            if (std::max({tri[0], tri[1], tri[2]}) >= vertices)
                continue;
            for (u32 k = 0; k < 3; ++k) {
                const u32 a = std::min(tri[k], tri[(k + 1) % 3]);
                const u32 b = std::max(tri[k], tri[(k + 1) % 3]);
                if (a == b)
                    continue;
                const auto at = std::find_if(expected.begin(), expected.end(),
                                             [&](const MeshEdge& e) { return e.a == a && e.b == b; });
                if (at == expected.end()) {
                    MeshEdge e;
                    e.a = a;
                    e.b = b;
                    e.faces[0] = f;
                    expected.push_back(e);
                } else if (at->faces[0] != f && at->faces[1] == kMeshNoFace) {
                    at->faces[1] = f;
                }
            }
        }
        const auto edges = BuildMeshEdges(indices, vertices);
        REQUIRE(edges.size() == expected.size());
        for (std::size_t e = 0; e < edges.size(); ++e) {
            CHECK(edges[e].a == expected[e].a);
            CHECK(edges[e].b == expected[e].b);
            CHECK(edges[e].faces[0] == expected[e].faces[0]);
            CHECK(edges[e].faces[1] == expected[e].faces[1]);
        }
    }
}

TEST_CASE("Flags apply under their mask and grow on first use", "[mesh_overlay]") {
    MeshElementStates s;
    const u32 ids[] = {1, 3, 7};
    // Clearing an untouched geoset allocates nothing.
    CHECK_FALSE(SetMeshElementFlags(s, MeshElementKind::Vertex, 4, ids, kMeshElementSelected, 0));
    CHECK(s.vertices.empty());

    CHECK(SetMeshElementFlags(s, MeshElementKind::Vertex, 4, ids, kMeshElementSelected,
                              kMeshElementSelected));
    REQUIRE(s.vertices.size() == 4);
    CHECK(s.vertices[1] == kMeshElementSelected);
    CHECK(s.vertices[3] == kMeshElementSelected);
    CHECK(s.vertices[0] == 0);
    // Id 7 is past the geoset and ignored.

    const u32 one[] = {1};
    CHECK(SetMeshElementFlags(s, MeshElementKind::Vertex, 4, one, kMeshElementHovered,
                              kMeshElementHovered));
    CHECK(s.vertices[1] == (kMeshElementSelected | kMeshElementHovered));
    CHECK_FALSE(SetMeshElementFlags(s, MeshElementKind::Vertex, 4, one, kMeshElementHovered,
                                    kMeshElementHovered));
    CHECK(SetMeshElementFlags(s, MeshElementKind::Vertex, 4, one, kMeshElementSelected, 0));
    CHECK(s.vertices[1] == kMeshElementHovered);
    CHECK(s.faces.empty());
}

TEST_CASE("An edge is marked by both ends or by a face beside it", "[mesh_overlay]") {
    const auto edges = BuildMeshEdges(kQuad, 4);
    const MeshEdge& diagonal = *Find(edges, 1, 2);
    const MeshEdge& border = *Find(edges, 0, 1);

    MeshElementStates s;
    const u32 v1[] = {1};
    SetMeshElementFlags(s, MeshElementKind::Vertex, 4, v1, kMeshElementSelected,
                        kMeshElementSelected);
    CHECK(MeshEdgeState(diagonal, s) == 0);
    const u32 v2[] = {2};
    SetMeshElementFlags(s, MeshElementKind::Vertex, 4, v2, kMeshElementSelected,
                        kMeshElementSelected);
    CHECK(MeshEdgeState(diagonal, s) == kMeshElementSelected);
    CHECK(MeshEdgeState(border, s) == 0);

    MeshElementStates f;
    const u32 face1[] = {1};
    SetMeshElementFlags(f, MeshElementKind::Face, 2, face1, kMeshElementHovered,
                        kMeshElementHovered);
    CHECK(MeshEdgeState(diagonal, f) == kMeshElementHovered);
    CHECK(MeshEdgeState(border, f) == 0);
    CHECK(AnyMarkedFace(f));
    CHECK_FALSE(AnyMarkedFace(s));
}

TEST_CASE("An edge hides with an end or with every face beside it", "[mesh_overlay]") {
    const auto edges = BuildMeshEdges(kQuad, 4);
    const MeshEdge& diagonal = *Find(edges, 1, 2);
    const MeshEdge& border = *Find(edges, 0, 1);

    MeshElementStates s;
    const u32 face0[] = {0};
    SetMeshElementFlags(s, MeshElementKind::Face, 2, face0, kMeshElementHidden, kMeshElementHidden);
    CHECK(MeshEdgeState(border, s) == kMeshElementHidden);
    // Still beside a visible face.
    CHECK(MeshEdgeState(diagonal, s) == 0);

    const u32 face1[] = {1};
    SetMeshElementFlags(s, MeshElementKind::Face, 2, face1, kMeshElementHidden, kMeshElementHidden);
    CHECK(MeshEdgeState(diagonal, s) == kMeshElementHidden);

    MeshElementStates v;
    const u32 v0[] = {0};
    SetMeshElementFlags(v, MeshElementKind::Vertex, 4, v0, kMeshElementHidden, kMeshElementHidden);
    CHECK(MeshEdgeState(border, v) == kMeshElementHidden);
    CHECK(MeshEdgeState(diagonal, v) == 0);
}

TEST_CASE("The element buffer is what the vertex stages pull", "[mesh_overlay]") {
    const std::vector<Vector3f> positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0.5f}};
    const std::vector<Vector3f> normals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0.6f, 0, 0.8f}};
    // Vertex 3 skins through bones 7 and 2 at 128/255 and 127/255.
    std::vector<u8> weights(16, 0);
    std::vector<u8> bones(16, 0);
    weights[12] = 128;
    weights[13] = 127;
    bones[12] = 7;
    bones[13] = 2;
    const auto edges = BuildMeshEdges(kQuad, 4);
    const auto layout = MeshOverlayLayoutFor(4, static_cast<u32>(edges.size()), 2);
    CHECK(layout.vertexBase == 0);
    CHECK(layout.edgeBase == 16);
    CHECK(layout.faceBase == 21);
    CHECK(layout.elementCount == 23);

    MeshElementStates s;
    const u32 v3[] = {3};
    SetMeshElementFlags(s, MeshElementKind::Vertex, 4, v3, kMeshElementSelected,
                        kMeshElementSelected);
    const u32 f1[] = {1};
    SetMeshElementFlags(s, MeshElementKind::Face, 2, f1, kMeshElementHovered, kMeshElementHovered);

    std::vector<f32> out(layout.elementCount * 4, -1.0f);
    PackMeshOverlay(out,
                    {.positions = positions,
                     .normals = normals,
                     .boneWeights = weights,
                     .boneIndices = bones,
                     .indices = kQuad,
                     .edges = edges},
                    &s, layout);

    const f32* v = &out[3 * kMeshOverlayVertexRecords * 4];
    CHECK(v[0] == 1.0f);
    CHECK(v[1] == 1.0f);
    CHECK(v[2] == 0.5f);
    CHECK(v[3] == static_cast<f32>(kMeshElementSelected));
    // The input stage's UNORM divide, bit for bit.
    CHECK(v[4] == 128.0f / 255.0f);
    CHECK(v[5] == 127.0f / 255.0f);
    CHECK(v[8] == 7.0f);
    CHECK(v[9] == 2.0f);
    // See-Through's smooth shading.
    CHECK(v[12] == 0.6f);
    CHECK(v[13] == 0.0f);
    CHECK(v[14] == 0.8f);

    const f32* face = &out[(layout.faceBase + 1) * 4];
    CHECK(face[0] == 2.0f);
    CHECK(face[1] == 1.0f);
    CHECK(face[2] == 3.0f);
    CHECK(face[3] == static_cast<f32>(kMeshElementHovered));

    const f32* edge = &out[layout.edgeBase * 4];
    CHECK(edge[0] == static_cast<f32>(edges[0].a));
    CHECK(edge[1] == static_cast<f32>(edges[0].b));
    CHECK(edge[2] == static_cast<f32>(MeshEdgeState(edges[0], s)));
}

TEST_CASE("A soft selection's weights ride the vertices, and none is no weight", "[mesh_overlay][modelling]") {
    const std::vector<Vector3f> positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}};
    const auto edges = BuildMeshEdges(kQuad, 4);
    const auto layout = MeshOverlayLayoutFor(4, static_cast<u32>(edges.size()), 2);
    // A bubble's weight leaves 0 to 1, and is not clamped on its way.
    const std::vector<f32> weights = {1.0f, 0.25f, 0.0f, -0.5f};
    const auto packed = [&](std::span<const f32> soft) {
        std::vector<f32> out(layout.elementCount * 4, -1.0f);
        PackMeshOverlay(out, {.positions = positions, .indices = kQuad, .edges = edges, .softWeights = soft}, nullptr,
                        layout);
        std::vector<f32> read;
        for (u32 v = 0; v < 4; ++v)
            read.push_back(out[(v * kMeshOverlayVertexRecords + 3) * 4 + 3]);
        return read;
    };
    CHECK(packed(weights) == weights);
    CHECK(packed({}) == std::vector<f32>(4, 0.0f));
    // Another mesh's, or a stale one's: nothing rather than some of it.
    CHECK(packed(std::span(weights).first(3)) == std::vector<f32>(4, 0.0f));
}

TEST_CASE("A rigid geoset packs zero weights, a broken triangle packs hidden", "[mesh_overlay]") {
    const std::vector<Vector3f> positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const std::vector<u32> indices = {0, 1, 2, 0, 1, 5};
    const auto edges = BuildMeshEdges(indices, 3);
    const auto layout = MeshOverlayLayoutFor(3, static_cast<u32>(edges.size()), 2);
    std::vector<f32> out(layout.elementCount * 4, -1.0f);
    PackMeshOverlay(out, {.positions = positions, .indices = indices, .edges = edges}, nullptr,
                    layout);
    for (u32 i = 0; i < 3; ++i) {
        const u32 r = i * kMeshOverlayVertexRecords;
        CHECK(out[(r + 1) * 4] == 0.0f);
        CHECK(out[(r + 2) * 4] == 0.0f);
        CHECK(out[r * 4 + 3] == 0.0f);
        // No normals: the face is shaded by its facet.
        CHECK(out[(r + 3) * 4 + 2] == 0.0f);
    }
    CHECK(out[(layout.faceBase + 1) * 4 + 3] == static_cast<f32>(kMeshElementHidden));
}

TEST_CASE("MeshOverlayCbData is MeshOverlayData's layout", "[mesh_overlay]") {
    // shaders/mesh_overlay.slang: uint4 ctl, uint4 sections, float4 viewport,
    // float4 depth, six float4 colours, uint4 ext, then uint4 hover[16].
    CHECK(sizeof(MeshOverlayCbData) == 432);
    CHECK(offsetof(MeshOverlayCbData, pass) == 0);
    CHECK(offsetof(MeshOverlayCbData, flags) == 4);
    CHECK(offsetof(MeshOverlayCbData, mark) == 8); // ctl.z
    CHECK(offsetof(MeshOverlayCbData, vertexBase) == 16);
    CHECK(offsetof(MeshOverlayCbData, edgeBase) == 20);
    CHECK(offsetof(MeshOverlayCbData, faceBase) == 24);
    CHECK(offsetof(MeshOverlayCbData, hover) == 28); // sections.w
    CHECK(offsetof(MeshOverlayCbData, halfViewport) == 32);
    CHECK(offsetof(MeshOverlayCbData, edgeWidth) == 40);
    CHECK(offsetof(MeshOverlayCbData, vertexSize) == 44);
    CHECK(offsetof(MeshOverlayCbData, depthPull) == 48);
    CHECK(offsetof(MeshOverlayCbData, clipToView) == 52);
    CHECK(offsetof(MeshOverlayCbData, faceColor) == 64);
    CHECK(offsetof(MeshOverlayCbData, edgeColor) == 80);
    CHECK(offsetof(MeshOverlayCbData, vertexColor) == 96);
    CHECK(offsetof(MeshOverlayCbData, selectedColor) == 112);
    CHECK(offsetof(MeshOverlayCbData, hoveredColor) == 128);
    CHECK(offsetof(MeshOverlayCbData, diagonalColor) == 144);
    CHECK(offsetof(MeshOverlayCbData, faceIdBase) == 160); // ext.x
    CHECK(offsetof(MeshOverlayCbData, groupBase) == 168);  // ext.z
    CHECK(offsetof(MeshOverlayCbData, hoverIds) == 176);
    // A frame that uses none of it writes what it always did.
    CHECK(MeshOverlayCbData{}.hover == 0u);
    CHECK(MeshOverlayCbData{}.faceIdBase == kMeshNoFaceIds);
    CHECK(MeshOverlayCbData{}.groupBase == kMeshNoFaceIds);
}

TEST_CASE("The depth pull is a fraction of the eye distance either way round", "[mesh_overlay]") {
    const f32 n = 10.0f;
    const f32 f = 5000.0f;
    const auto rh = Matrix44f::perspective_fov_rh(0.8f, 1.5f, n, f);
    const auto lh = Matrix44f::perspective_fov_lh(0.8f, 1.5f, n, f);
    const f32 expected = 0.01f * f * n / (f - n);
    CHECK(MeshOverlayDepthPull(rh, 0.01f) == MeshOverlayDepthPull(lh, 0.01f));
    CHECK(std::abs(MeshOverlayDepthPull(rh, 0.01f) - expected) < 1e-4f);

    // Moving a point 1% toward the eye moves its NDC depth by pull / w, to
    // first order (the exact step is 1/0.99 - 1 of it).
    auto ndc = [&](f32 zView) {
        const f32 zc = rh.data[2][2] * zView + rh.data[3][2];
        return zc / -zView;
    };
    const f32 z = -800.0f;
    const f32 moved = ndc(z * 0.99f) - ndc(z);
    CHECK(std::abs(moved + MeshOverlayDepthPull(rh, 0.01f) / 800.0f) < 2e-5f);
}

TEST_CASE("A shaded face faces the eye as its view-space normal does", "[mesh_overlay]") {
    // Clip positions through the projection, scaled as the vertex stage scales
    // them, differenced as the pixel stage's derivatives difference them.
    auto clip = [](const Matrix44f& p, const Vector3f& v) {
        auto row = [&](i32 j) {
            return v.x * p.data[0][j] + v.y * p.data[1][j] + v.z * p.data[2][j] + p.data[3][j];
        };
        return Vector3f{row(0), row(1), row(2)};
    };
    auto facing = [&](const Matrix44f& p, const Vector3f& at, const Vector3f& u, const Vector3f& v) {
        f32 s[3];
        MeshOverlayClipToView(p, s);
        auto scaled = [&](const Vector3f& point) {
            const Vector3f c = clip(p, point);
            return Vector3f{c.x * s[0], c.y * s[1], c.z * s[2]};
        };
        return MeshOverlayFacing(scaled(at + u) - scaled(at), scaled(at + v) - scaled(at));
    };
    const f32 h = std::sqrt(0.5f);
    // A wide window, so x, y and depth all scale differently.
    for (const Matrix44f& p : {Matrix44f::perspective_fov_rh(0.8f, 1.8f, 10.0f, 5000.0f),
                               Matrix44f::perspective_fov_lh(0.8f, 1.8f, 10.0f, 5000.0f)}) {
        const Vector3f at{40.0f, -25.0f, p.data[2][3] < 0.0f ? -600.0f : 600.0f};
        // Face-on, edge-on either way, and 45 degrees about each screen axis.
        CHECK(std::abs(facing(p, at, {1, 0, 0}, {0, 1, 0}) - 1.0f) < 1e-4f);
        CHECK(facing(p, at, {0, 1, 0}, {0, 0, 1}) < 1e-4f);
        CHECK(facing(p, at, {1, 0, 0}, {0, 0, 1}) < 1e-4f);
        CHECK(std::abs(facing(p, at, {0, 1, 0}, {h, 0, h}) - h) < 1e-4f);
        CHECK(std::abs(facing(p, at, {1, 0, 0}, {0, h, h}) - h) < 1e-4f);
        // Seen from behind it is the same face.
        CHECK(std::abs(facing(p, at, {0, h, h}, {1, 0, 0}) - h) < 1e-4f);
    }
}

TEST_CASE("A see-through mesh is grey and lets the eye through", "[mesh_overlay]") {
    const auto c = MeshOverlayColorsFor(DebugView::SeeThrough, 0x0000FFu, 0x202020u);
    // Not the team colour: every see-through actor is the same grey.
    CHECK(std::abs(c.face[0] - c.face[1]) < 0.05f);
    CHECK(std::abs(c.face[1] - c.face[2]) < 0.05f);
    CHECK(c.face[3] > 0.0f);
    CHECK(c.face[3] < 1.0f);
    // And, like the bare wireframe, the other brightness from the background.
    const auto onLight = MeshOverlayColorsFor(DebugView::SeeThrough, 0x0000FFu, 0xE0E0E0u);
    CHECK(c.face[0] > 0.5f);
    CHECK(onLight.face[0] < 0.5f);
    // The white mesh's edges are dark, to read on white.
    const auto white = MeshOverlayColorsFor(DebugView::WireframeWhite, 0x0000FFu, 0xE0E0E0u);
    CHECK(white.edge[0] < 0.1f);
}

TEST_CASE("A bare wireframe reads against the background", "[mesh_overlay]") {
    const u32 red = 0x0000FFu;
    const auto dark = MeshOverlayColorsFor(DebugView::Wireframe, red, 0x202020u);
    const auto light = MeshOverlayColorsFor(DebugView::Wireframe, red, 0xE0E0E0u);
    CHECK(dark.edge[0] > 0.5f);
    CHECK(light.edge[0] < 0.5f);
    // Over faces the edges are dark whatever the background.
    const auto team = MeshOverlayColorsFor(DebugView::WireframeTeamColor, red, 0x202020u);
    CHECK(team.edge[0] < 0.1f);
    CHECK(team.face[0] == 1.0f);
    CHECK(team.face[1] == 0.0f);
    CHECK(team.face[2] == 0.0f);
}

// ---------------------------------------------------------------------------
// Geoset marks (EDIT_MODE_MESH_PLAN.md R1, G17)
// ---------------------------------------------------------------------------

TEST_CASE("A geoset mark is ORed into every element state", "[mesh_overlay][marks]") {
    // The C++ twin of MeshOverlayVertexStage's `c.state |= d.ctl.z`.
    CHECK(MeshOverlayResolveState(0, 0) == 0u);
    CHECK(MeshOverlayResolveState(0, kMeshElementSelected) == kMeshElementSelected);
    CHECK(MeshOverlayResolveState(kMeshElementHovered, kMeshElementSelected) ==
          (kMeshElementSelected | kMeshElementHovered));
    // A hidden element stays hidden under a mark: the cull reads the result.
    CHECK((MeshOverlayResolveState(kMeshElementHidden, kMeshElementSelected) &
           kMeshElementHidden) != 0u);
}

TEST_CASE("The overlay's control bits are distinct", "[mesh_overlay][marks]") {
    const u32 bits[] = {kMeshOverlayTargetEncodesSrgb, kMeshOverlayMarkedFacesOnly,
                        kMeshOverlayShadeFaces,        kMeshOverlayMarkedEdgesOnly,
                        kMeshOverlayColorsLinear,      kMeshOverlayPullFaces,
                        kMeshOverlayWeightFaces,       kMeshOverlayWeightDots,
                        kMeshOverlayHideDiagonals,     kMeshOverlayShowDiagonals,
                        kMeshOverlayHardEdges,         kMeshOverlayGroupFaces,
                        kMeshOverlaySoft};
    u32 seen = 0;
    for (const u32 b : bits) {
        CHECK(b != 0u);
        CHECK((b & (b - 1)) == 0u); // one bit each
        CHECK((seen & b) == 0u);
        seen |= b;
    }
}

TEST_CASE("A geoset mark is found by id", "[mesh_overlay][marks]") {
    const std::vector<GeosetMark> marks = {{1, kMeshElementHovered}, {4, kMeshElementSelected}};
    CHECK(GeosetMarkOf(marks, 1) == kMeshElementHovered);
    CHECK(GeosetMarkOf(marks, 4) == kMeshElementSelected);
    CHECK(GeosetMarkOf(marks, 0) == 0);
    CHECK(GeosetMarkOf(marks, 3) == 0);
    CHECK(GeosetMarkOf(marks, 9) == 0);
    CHECK(GeosetMarkOf({}, 1) == 0);
}

TEST_CASE("A marked element is a selected or hovered one that is not hidden",
          "[mesh_overlay][marks]") {
    MeshElementStates s;
    CHECK_FALSE(AnyMarkedElement(s));
    s.vertices = {0, kMeshElementHidden | kMeshElementSelected};
    CHECK_FALSE(AnyMarkedElement(s));
    s.vertices.push_back(kMeshElementHovered);
    CHECK(AnyMarkedElement(s));
    s.vertices.clear();
    s.faces = {kMeshElementSelected};
    CHECK(AnyMarkedElement(s));
}

TEST_CASE("Marks in an HDR scene come out of the tonemap in their own hue",
          "[mesh_overlay][marks]") {
    // C20: the HD overlay writes the scene before the ACES tonemap, so a mark
    // there is given the value the curve maps back onto the state colour — its
    // hue exactly, dimmed only where the brightest channel would need a scene
    // value past 1 (the curve never reaches 1, and a ~7.0 red swamps blending).
    const auto aces = [](f32 x) {
        return (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
    };
    const auto linear = [](f32 d) {
        return d <= 0.04045f ? d / 12.92f : std::pow((d + 0.055f) / 1.055f, 2.4f);
    };
    for (const f32 exposure : {1.0f, 0.5f, 2.0f}) {
        CAPTURE(exposure);
        const auto display = MeshOverlayColorsFor(DebugView::Off, 0, 0x202020u);
        const auto hdr = MeshOverlayColorsFor(DebugView::Off, 0, 0x202020u, exposure);
        for (const auto& [shown, scene] : {std::pair{display.selected, hdr.selected},
                                           std::pair{display.hovered, hdr.hovered}}) {
            f32 brightest = 0.0f;
            for (i32 k = 0; k < 3; ++k)
                brightest = std::max(brightest, scene[k]);
            // Never past a scene value of 1: under the bloom's cutoff.
            CHECK(brightest <= 1.0f + 1e-4f);
            // The hue: every channel out of the curve is the display colour's
            // linear value times one common factor.
            // That factor is the dimming: the curve's value at a scene value of
            // 1 over the brightest channel, or none.
            f32 brightestShown = 0.0f;
            for (i32 k = 0; k < 3; ++k)
                brightestShown = std::max(brightestShown, linear(shown[k]));
            const f32 expected = std::min(1.0f, aces(exposure) / brightestShown);
            const f32 factor = aces(scene[0] * exposure) / linear(shown[0]);
            CHECK(std::abs(factor - expected) < 1e-3f);
            for (i32 k = 1; k < 3; ++k) {
                CAPTURE(k);
                CHECK(std::abs(aces(scene[k] * exposure) - linear(shown[k]) * factor) < 2e-3f);
            }
            // Alpha is coverage, not colour.
            CHECK(scene[3] == shown[3]);
        }
    }
    // A colour dim enough for the curve comes back exactly (the ghost's grey).
    const auto grey = MeshOverlayColorsFor(DebugView::SeeThrough, 0, 0x202020u);
    const auto greyHdr = MeshOverlayColorsFor(DebugView::SeeThrough, 0, 0x202020u, 1.0f);
    for (i32 k = 0; k < 3; ++k)
        CHECK(std::abs(aces(greyHdr.face[k]) - linear(grey.face[k])) < 1e-3f);
    // No exposure is the display values, bit for bit.
    const auto a = MeshOverlayColorsFor(DebugView::Wireframe, 0xFFu, 0x202020u);
    const auto b = MeshOverlayDisplayColors(DebugView::Wireframe, 0xFFu, 0x202020u);
    for (i32 k = 0; k < 4; ++k) {
        CHECK(a.edge[k] == b.edge[k]);
        CHECK(a.selected[k] == b.selected[k]);
    }
}

TEST_CASE("A host's mark colours replace the overlay's own and nothing else", "[overlay][mesh]") {
    const auto own = MeshOverlayColorsFor(DebugView::Off, 0, 0x202020u);
    // r | g << 8 | b << 16: a rose for the selection, the hover left alone.
    const u32 rose = 0xFFu | (0x7Au << 8) | (0xD1u << 16);
    const auto themed = MeshOverlayColorsFor(DebugView::Off, 0, 0x202020u, 0.0f, rose, kMeshMarkUnset);
    CHECK(themed.selected[0] == 1.0f);
    CHECK(std::abs(themed.selected[1] - 122.0f / 255.0f) < 1e-6f);
    CHECK(std::abs(themed.selected[2] - 209.0f / 255.0f) < 1e-6f);
    CHECK(themed.selected[3] == 1.0f);
    for (i32 k = 0; k < 4; ++k) {
        CHECK(themed.hovered[k] == own.hovered[k]);
        CHECK(themed.edge[k] == own.edge[k]);
        CHECK(themed.seam[k] == own.seam[k]);
    }
    // And it takes the tonemap's way as the overlay's own does: scene values
    // in an HDR scene, none of them past 1.
    const auto scene = MeshOverlayColorsFor(DebugView::Off, 0, 0x202020u, 1.0f, rose, kMeshMarkUnset);
    CHECK(std::abs(scene.selected[1] - themed.selected[1]) > 1e-3f);
    for (i32 k = 0; k < 3; ++k)
        CHECK(scene.selected[k] <= 1.0f + 1e-4f);
}

TEST_CASE("A line a host draws into an HDR scene comes out of the tonemap as dim as it was written",
          "[overlay][mesh]") {
    // What `SceneOverlay`'s lines go through (core/tonemap_math.h), the marks'
    // own way. The node overlay says "far from the selection" and "behind the
    // mesh" by dimming a colour, and written as it is that dimming is lost.
    const auto aces = [](f32 x) { return (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f); };
    const auto linear = [](f32 d) { return d <= 0.04045f ? d / 12.92f : std::pow((d + 0.055f) / 1.055f, 2.4f); };
    // A bone's ghost: its near-white at 0.35.
    constexpr f32 kGhost[3] = {72.0f / 255.0f, 72.0f / 255.0f, 76.0f / 255.0f};
    for (const f32 exposure : {1.0f, 0.5f, 2.0f}) {
        CAPTURE(exposure);
        f32 scene[3] = {kGhost[0], kGhost[1], kGhost[2]};
        HdrSceneColorFor(scene, exposure);
        for (i32 k = 0; k < 3; ++k)
            CHECK(std::abs(aces(scene[k] * exposure) - linear(kGhost[k])) < 1e-3f);
    }
    // Unmapped, the curve shows that grey several times as bright as meant.
    CHECK(aces(kGhost[0]) > 4.0f * linear(kGhost[0]));
    // A full colour keeps its hue and stays under a scene value of 1.
    f32 rose[3] = {1.0f, 122.0f / 255.0f, 209.0f / 255.0f};
    HdrSceneColorFor(rose, 1.0f);
    CHECK(rose[0] <= 1.0f + 1e-4f);
    const f32 factor = aces(rose[0]) / linear(1.0f);
    CHECK(std::abs(aces(rose[1]) - linear(122.0f / 255.0f) * factor) < 2e-3f);
    CHECK(std::abs(aces(rose[2]) - linear(209.0f / 255.0f) * factor) < 2e-3f);
}

// ---------------------------------------------------------------------------
// The weight views (EDIT_MODE_SKIN_DESIGN.md §4)
// ---------------------------------------------------------------------------

TEST_CASE("the weight view rides the last reserved word", "[overlay][skin]") {
    // ctl.w in the shader, which nothing else reads: the Mesh workspace took
    // ctl.z for the geoset mark and this is the word left.
    CHECK(offsetof(MeshOverlayCbData, weightView) == 3 * sizeof(u32));
    CHECK(offsetof(MeshOverlayCbData, vertexBase) == 4 * sizeof(u32));
    CHECK(MeshOverlayCbData{}.weightView == 0u);
}

TEST_CASE("the two new element states are bits nothing else uses", "[overlay][skin]") {
    CHECK(kMeshElementLocked == 8u);
    CHECK(kMeshElementFlagged == 16u);
    for (const u8 older : {kMeshElementSelected, kMeshElementHovered, kMeshElementHidden}) {
        CHECK((older & kMeshElementLocked) == 0);
        CHECK((older & kMeshElementFlagged) == 0);
    }
    // A locked or flagged vertex is not hidden, and an edge does not inherit
    // either: they are per vertex, and an edge has no lock of its own.
    MeshElementStates states;
    const u32 ids[] = {1};
    SetMeshElementFlags(states, MeshElementKind::Vertex, 4, ids, kMeshElementLocked,
                        kMeshElementLocked);
    MeshEdge edge;
    edge.a = 0;
    edge.b = 1;
    CHECK((MeshEdgeState(edge, states) & kMeshElementHidden) == 0);
    CHECK_FALSE(AnyMarkedElement(states));
}

TEST_CASE("the weights style draws whatever the view is", "[overlay][skin]") {
    MeshOverlayStyle style;
    CHECK_FALSE(style.Any());
    style.weights = true;
    CHECK(style.Any());
    // It is not a marks-only style: that one draws a mark's outline and skips
    // every unmarked geoset, and a weight view covers the whole model.
    CHECK_FALSE(style.MarksOnly());
    // And nor is it beside marks, which is the usual case — the Skin workspace
    // selects points AND shows the heat. Marks-only there would skip every
    // geoset with nothing selected in it, and its heat would not be drawn.
    style.marks = true;
    CHECK_FALSE(style.MarksOnly());
    // Marks without it still are.
    style.weights = false;
    CHECK(style.MarksOnly());
}

// ---------------------------------------------------------------------------
// The modelling levels (EDIT_MODE_MODELLING_DESIGN.md §6.2, plan MR1)
// ---------------------------------------------------------------------------

TEST_CASE("An edge carries its own state beside what its ends derive", "[mesh_overlay][modelling]") {
    const auto edges = BuildMeshEdges(kQuad, 4);
    const u32 border = static_cast<u32>(Find(edges, 0, 1) - edges.data());
    MeshElementStates s;
    const u32 ids[] = {border, 99};
    // Grown to the edge count, like the other kinds; an id past it is ignored.
    CHECK(SetMeshElementFlags(s, MeshElementKind::Edge, static_cast<u32>(edges.size()), ids,
                              kMeshElementSelected, kMeshElementSelected));
    REQUIRE(s.edges.size() == edges.size());
    CHECK(s.vertices.empty());
    CHECK(s.faces.empty());
    CHECK_FALSE(s.Empty());
    CHECK(AnyMarkedElement(s));
    CHECK(AnyElementFlag(s));

    const std::vector<Vector3f> positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}};
    const auto layout = MeshOverlayLayoutFor(4, static_cast<u32>(edges.size()), 2);
    std::vector<f32> out(layout.elementCount * 4, -1.0f);
    PackMeshOverlay(out, {.positions = positions, .indices = kQuad, .edges = edges}, &s, layout);
    for (u32 e = 0; e < edges.size(); ++e) {
        const f32* r = &out[(layout.edgeBase + e) * 4];
        // Neither end is selected, so nothing derives: the state is the edge's own.
        CHECK(r[2] == 0.0f);
        CHECK(r[3] == (e == border ? static_cast<f32>(kMeshElementSelected) : 0.0f));
    }
}

TEST_CASE("An edge inside one face packs as a diagonal", "[mesh_overlay][modelling]") {
    // Two quads side by side, each one face drawn as two triangles.
    //   3---4---5
    //   | / | / |
    //   0---1---2
    const std::vector<u32> indices = {0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4};
    const std::vector<u32> faceIds = {7, 7, 9, 9};
    const std::vector<Vector3f> positions = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0},
                                             {0, 1, 0}, {1, 1, 0}, {2, 1, 0}};
    const auto edges = BuildMeshEdges(indices, 6);
    const auto layout = MeshOverlayLayoutFor(6, static_cast<u32>(edges.size()), 4, true);
    CHECK(layout.faceIdBase == layout.faceBase + 4);
    CHECK(layout.faceIdCount == 1);
    CHECK(layout.elementCount == layout.faceIdBase + 1);
    std::vector<f32> out(layout.elementCount * 4, -1.0f);
    PackMeshOverlay(out,
                    {.positions = positions, .indices = indices, .edges = edges, .faceIds = faceIds},
                    nullptr, layout);
    u32 diagonals = 0;
    for (u32 e = 0; e < edges.size(); ++e) {
        const bool diagonal = (static_cast<u32>(out[(layout.edgeBase + e) * 4 + 3]) &
                               kMeshElementDiagonal) != 0;
        diagonals += diagonal ? 1u : 0u;
        const bool inside = (edges[e].a == 0 && edges[e].b == 4) || (edges[e].a == 1 && edges[e].b == 5);
        CHECK(diagonal == inside);
    }
    CHECK(diagonals == 2);
    // The 1-4 edge sits between two faces and is a real edge.
    const u32 between = static_cast<u32>(Find(edges, 1, 4) - edges.data());
    CHECK(out[(layout.edgeBase + between) * 4 + 3] == 0.0f);
    // The face ids, four per element, after the faces.
    const f32* ids = &out[layout.faceIdBase * 4];
    CHECK(ids[0] == 7.0f);
    CHECK(ids[1] == 7.0f);
    CHECK(ids[2] == 9.0f);
    CHECK(ids[3] == 9.0f);

    // Without face ids there is no section, and no edge is a diagonal.
    const auto plain = MeshOverlayLayoutFor(6, static_cast<u32>(edges.size()), 4);
    CHECK(plain.faceIdCount == 0);
    CHECK(plain.elementCount == plain.faceBase + 4);
    std::vector<f32> bare(plain.elementCount * 4, -1.0f);
    PackMeshOverlay(bare, {.positions = positions, .indices = indices, .edges = edges}, nullptr,
                    plain);
    for (u32 e = 0; e < edges.size(); ++e)
        CHECK(bare[(plain.edgeBase + e) * 4 + 3] == 0.0f);
}

TEST_CASE("Face groups pack after the face ids, four to an element", "[mesh_overlay][normals]") {
    // The two quads again, five triangles' worth of groups to cross an element.
    const std::vector<u32> indices = {0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4, 0, 1, 3};
    const std::vector<u32> faceIds = {7, 7, 9, 9, 11};
    const std::vector<u32> groups = {3, 3, 0, 0, 12};
    const std::vector<Vector3f> positions = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0},
                                             {0, 1, 0}, {1, 1, 0}, {2, 1, 0}};
    const auto edges = BuildMeshEdges(indices, 6);
    const u32 edgeCount = static_cast<u32>(edges.size());
    const auto layout = MeshOverlayLayoutFor(6, edgeCount, 5, true, true);
    CHECK(layout.faceIdCount == 2);
    CHECK(layout.groupBase == layout.faceIdBase + 2);
    CHECK(layout.groupCount == 2);
    CHECK(layout.elementCount == layout.groupBase + 2);
    std::vector<f32> out(layout.elementCount * 4, -1.0f);
    PackMeshOverlay(out,
                    {.positions = positions, .indices = indices, .edges = edges, .faceIds = faceIds,
                     .faceGroups = groups},
                    nullptr, layout);
    const f32* packed = &out[layout.groupBase * 4];
    for (u32 f = 0; f < 5; ++f)
        CHECK(packed[f] == static_cast<f32>(groups[f]));
    CHECK(packed[5] == 0.0f); // past the last triangle: no group
    // The face ids are where they were.
    CHECK(out[layout.faceIdBase * 4 + 4] == 11.0f);

    // Groups without face ids sit straight after the faces.
    const auto alone = MeshOverlayLayoutFor(6, edgeCount, 5, false, true);
    CHECK(alone.faceIdCount == 0);
    CHECK(alone.groupBase == alone.faceBase + 5);
    CHECK(alone.elementCount == alone.groupBase + 2);
    // And with neither the buffer is what it always was.
    const auto plain = MeshOverlayLayoutFor(6, edgeCount, 5);
    CHECK(plain.groupCount == 0);
    CHECK(plain.elementCount == plain.faceBase + 5);
    CHECK(plain.elementCount == MeshOverlayLayoutFor(6, edgeCount, 5, false, false).elementCount);
}

TEST_CASE("Neighbouring face groups take colours that tell apart", "[mesh_overlay][normals]") {
    f32 previous[3] = {0, 0, 0};
    MeshOverlayGroupColor(1, previous);
    for (u32 group = 2; group <= 64; ++group) {
        f32 colour[3];
        MeshOverlayGroupColor(group, colour);
        f32 apart = 0.0f;
        for (i32 i = 0; i < 3; ++i) {
            CHECK(colour[i] >= 0.2f);
            CHECK(colour[i] <= 0.95f);
            apart += (colour[i] - previous[i]) * (colour[i] - previous[i]);
            previous[i] = colour[i];
        }
        CHECK(apart > 0.05f);
    }
}

TEST_CASE("An element display says hard edges and groups, and neither by default", "[mesh_overlay][normals]") {
    GeosetElementDisplay display;
    CHECK_FALSE(display.hardEdges);
    CHECK_FALSE(display.groups);
    GeosetElementDisplay other = display;
    other.hardEdges = true;
    CHECK_FALSE(other == display); // a change is a change: SetDisplay sees it
    other = display;
    other.groups = true;
    CHECK_FALSE(other == display);
    CHECK_FALSE(display.soft);
    other = display;
    other.soft = true;
    CHECK_FALSE(other == display);
    CHECK_FALSE(display.markedEdges);
    CHECK_FALSE(display.markedDots);
    other = display;
    other.markedDots = true;
    CHECK_FALSE(other == display);
}

TEST_CASE("A hover names its count and its kind in one word", "[mesh_overlay][modelling]") {
    CHECK(PackMeshHover(MeshElementKind::Vertex, 0) == 0u);
    CHECK(PackMeshHover(MeshElementKind::Face, 3) == (3u | (1u << 8)));
    CHECK(PackMeshHover(MeshElementKind::Edge, 1) == (1u | (2u << 8)));
    // Past the constant buffer's room the count stops at it.
    CHECK(PackMeshHover(MeshElementKind::Vertex, 500) == kMeshHoverMax);
    CHECK(kMeshHoverMax == 64u);
    // A polygon's outline counts above the kind, in the room the ids leave.
    CHECK(PackMeshHover(MeshElementKind::Face, 1, 4) == (1u | (1u << 8) | (4u << 16)));
    CHECK(PackMeshHover(MeshElementKind::Face, 62, 9) == (62u | (1u << 8) | (2u << 16)));
    CHECK(PackMeshHover(MeshElementKind::Face, 64, 9) == (64u | (1u << 8)));
    CHECK(sizeof(MeshOverlayCbData::hoverIds) == 16 * 4 * sizeof(u32));
    // And the diagonal is a state bit nothing else uses.
    for (const u8 older : {kMeshElementSelected, kMeshElementHovered, kMeshElementHidden,
                           kMeshElementLocked, kMeshElementFlagged})
        CHECK((older & kMeshElementDiagonal) == 0);
}

namespace {

/// Three unit quads in a row, each drawn as two triangles:
///   4---5---6---7
///   | / | / | / |
///   0---1---2---3
mdx::Model StripModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "strip";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    mdx::Geoset geoset;
    for (u32 row = 0; row < 2; ++row)
        for (u32 x = 0; x < 4; ++x) {
            geoset.vertexPositions.push_back(Vector3f{static_cast<f32>(x), static_cast<f32>(row), 0});
            geoset.vertexNormals.push_back(Vector3f{0, 0, 1});
        }
    std::vector<Vector2f> uvs;
    for (const Vector3f& p : geoset.vertexPositions)
        uvs.push_back(Vector2f{p.x / 3.0f, p.y});
    geoset.textureCoordinateSets.push_back(uvs);
    for (u32 i = 0; i < 3; ++i) {
        for (const u32 v : {i, i + 1, i + 5, i, i + 5, i + 4})
            geoset.faces.push_back(v);
    }
    geoset.materialId = 0;
    geoset.matrixIndices = {0};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(geoset.vertexPositions.size(), 0);
    model.geosets.push_back(std::move(geoset));
    return model;
}

/// Dissolves the edge between the vertices at @p a and @p b.
bool DissolveBetween(wem::Mesh& mesh, Vector3f a, Vector3f b) {
    if (!mesh.ensureConnectivity().ok())
        return false;
    const auto positions =
        std::as_const(mesh).attributes.get<const Vector3f>(wem::geom::names::kPosition,
                                                           wem::geom::Domain::Vertex);
    u32 va = ~0u;
    u32 vb = ~0u;
    for (u32 v = 0; v < positions.size(); ++v) {
        va = positions[v] == a ? v : va;
        vb = positions[v] == b ? v : vb;
    }
    if (va == ~0u || vb == ~0u)
        return false;
    const wem::geom::Topology& topology = std::as_const(mesh).topology();
    const wem::geom::HalfedgeId h =
        topology.findHalfedge(wem::geom::VertexId(va), wem::geom::VertexId(vb));
    if (!h.valid())
        return false;
    const bool ok = wem::geom::DissolveEdge(mesh, wem::geom::Topology::edge(h));
    mesh.invalidateConnectivity();
    return ok;
}

} // namespace

TEST_CASE("The renderer's edges are the drawn triangles' edges", "[mesh_overlay][modelling]") {
    // The host numbers edge states and edge hovers by the renderer's edge list
    // (GeosetOverlayEdges, which is BuildMeshEdges over what was uploaded). A
    // .wem is uploaded as toMdx writes it, so the edges a host builds from
    // MdxGeosetElements' triangles must be that list, in that order.
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(StripModel());
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::Mesh& mesh = document.models[0].meshes[0];
    // The quads, then the first two joined: a hexagon and a quad.
    for (f32 x = 0; x < 3; ++x)
        REQUIRE(DissolveBetween(mesh, {x, 0, 0}, {x + 1, 1, 0}));
    REQUIRE(DissolveBetween(mesh, {1, 0, 0}, {1, 1, 0}));
    REQUIRE(mesh.faceSet().faceCount() == 2u);

    const wem::ProfileId profile = wem::ProfileId::Wc3Classic;
    const std::vector<wem::DrawnElements> drawn = wem::MdxGeosetElements(document, 0, profile);
    wem::Result<mdx::Model> exported = converter.toMdx(document, profile, 800);
    INFO(exported.diagnostics.formatHistogram());
    REQUIRE(exported.ok());
    REQUIRE(drawn.size() == exported.value->geosets.size());
    REQUIRE(drawn.size() == 1);

    const mdx::Geoset& geoset = exported.value->geosets[0];
    const u32 vertexCount = static_cast<u32>(geoset.vertexPositions.size());
    REQUIRE(drawn[0].vertices.size() == vertexCount);
    // The upload widens the file's indices to 32 bits.
    const std::vector<u32> faces(geoset.faces.begin(), geoset.faces.end());
    const auto host = BuildMeshEdges(drawn[0].triangles, vertexCount);
    const auto uploaded = BuildMeshEdges(faces, vertexCount);
    REQUIRE(host.size() == uploaded.size());
    for (usize e = 0; e < host.size(); ++e) {
        CHECK(host[e].a == uploaded[e].a);
        CHECK(host[e].b == uploaded[e].b);
        CHECK(host[e].faces[0] == uploaded[e].faces[0]);
        CHECK(host[e].faces[1] == uploaded[e].faces[1]);
    }

    // And the diagonals the pack finds from the face ids are the polygons'
    // own: three inside the hexagon, one inside the quad.
    REQUIRE(drawn[0].triangleFaces.size() * 3 == drawn[0].triangles.size());
    const auto layout = MeshOverlayLayoutFor(vertexCount, static_cast<u32>(uploaded.size()),
                                             static_cast<u32>(faces.size() / 3), true);
    std::vector<f32> out(layout.elementCount * 4, -1.0f);
    PackMeshOverlay(out,
                    {.positions = geoset.vertexPositions,
                     .indices = faces,
                     .edges = uploaded,
                     .faceIds = drawn[0].triangleFaces},
                    nullptr, layout);
    u32 diagonals = 0;
    for (u32 e = 0; e < uploaded.size(); ++e) {
        const bool diagonal =
            (static_cast<u32>(out[(layout.edgeBase + e) * 4 + 3]) & kMeshElementDiagonal) != 0;
        diagonals += diagonal ? 1u : 0u;
        // A border edge never is.
        if (uploaded[e].faces[1] == kMeshNoFace)
            CHECK_FALSE(diagonal);
    }
    CHECK(diagonals == 4);
}

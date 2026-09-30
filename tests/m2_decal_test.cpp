// ============================================================================
// World of Warcraft 12.1's M2 box decal (M2_FLAGS_RE.md §5.1a): the stencil it
// reads and the marks it reads, the box and the planar map built from a
// batch's first four vertices, and how a decal batch leaves the colour lists.
//
// Pure: hand-built values and `wm2::Model`s, no device. The pixel half is
// m2_decal.slang.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/profiles/wow/m2_decal.h"
#include "renderer/profiles/wow/m2_surface_table.h"

#include <whiteout/models/m2/m2.h>

#include <array>
#include <vector>

using Catch::Approx;
using whiteout::flakes::f32;
using whiteout::flakes::Matrix44f;
using whiteout::flakes::u8;
using whiteout::flakes::Vector2f;
using whiteout::flakes::Vector3f;
using whiteout::flakes::Vector4f;
using namespace whiteout::flakes::renderer::profiles::wow;
namespace gfx = whiteout::flakes::gfx;
namespace wm2 = whiteout::m2;

namespace {

Matrix44f Translate(f32 x, f32 y, f32 z) {
    Matrix44f m = Matrix44f::identity();
    m.data[3][0] = x;
    m.data[3][1] = y;
    m.data[3][2] = z;
    return m;
}

void CheckPlane(const Vector4f& p, f32 x, f32 y, f32 z, f32 w) {
    CHECK(p.x == Approx(x).margin(1e-6f));
    CHECK(p.y == Approx(y).margin(1e-6f));
    CHECK(p.z == Approx(z).margin(1e-6f));
    CHECK(p.w == Approx(w).margin(1e-6f));
}

// Eight vertices; the skin's first section is the four from `lookupStart`.
wm2::Model DecalModel(wm2::GlobalFlag flags, bool decal, whiteout::u16 sectionVertices) {
    wm2::Model m;
    m.fileVersion = 0x112;
    m.globalFlags.value = flags;
    m.materials.push_back({.flags = 0, .blendingMode = 2});
    m.textures.resize(1);
    m.textureCombos = {0};
    for (int i = 0; i < 8; ++i) {
        wm2::Vertex v{};
        v.position = {static_cast<f32>(i), static_cast<f32>(10 * i), 0.5f};
        v.texCoords[0] = {0.1f * static_cast<f32>(i), 0.2f};
        v.boneIndices = {static_cast<u8>(i), 0, 0, 0};
        v.boneWeights = {255, 0, 0, 0};
        m.vertices.push_back(v);
    }
    wm2::SkinProfile skin;
    skin.lodVertexBase = 2;
    skin.vertices = {3, 2, 1, 0, 0, 0};
    wm2::SkinSection section;
    section.vertexStart = 0;
    section.vertexCount = sectionVertices;
    skin.submeshes.push_back(section);
    wm2::Batch b;
    b.textureCount = 1;
    b.colorIndex = -1;
    b.skinSectionIndex = 0;
    if (decal)
        b.geosetIndex = static_cast<whiteout::u16>(wm2::BatchFlags2::Decal);
    skin.batches.push_back(b);
    m.skinProfiles.push_back(skin);
    return m;
}

} // namespace

TEST_CASE("an M2 decal's stencil test and an M2's mark are 12.1's", "[m2][decal]") {
    // 0x0000000600000612 and 0x0000000102000212 (M2SelectSecondaryPassPipelineState).
    const M2DecalStencil paints = M2DecalStencilFor(true);
    CHECK(paints.readMask == 0x06);
    CHECK(paints.ref == 0x00);
    CHECK(paints.compare == gfx::CompareOp::NotEqual);
    const M2DecalStencil terrain = M2DecalStencilFor(false);
    CHECK(terrain.readMask == 0x02);
    CHECK(terrain.ref == 0x02);
    CHECK(terrain.compare == gfx::CompareOp::Equal);

    // Class 0 writes 0x04; global 0x8000000 ORs 0x10 in.
    CHECK(M2StencilMark(false) == 0x04);
    CHECK(M2StencilMark(true) == 0x14);
    CHECK(kM2TerrainStencilMark == 0x02);
    // What each test accepts, against the three marks.
    auto passes = [](const M2DecalStencil& t, u8 s) {
        const bool eq = (t.ref & t.readMask) == (s & t.readMask);
        return t.compare == gfx::CompareOp::Equal ? eq : !eq;
    };
    CHECK(passes(terrain, kM2TerrainStencilMark));
    CHECK_FALSE(passes(terrain, M2StencilMark(false)));
    CHECK_FALSE(passes(terrain, 0x00));
    CHECK(passes(paints, kM2TerrainStencilMark));
    CHECK(passes(paints, M2StencilMark(false)));
    CHECK(passes(paints, M2StencilMark(true)));
    CHECK_FALSE(passes(paints, 0x00));
}

TEST_CASE("an M2 decal blends as Alpha, Add or BlendAdd", "[m2][decal]") {
    for (const M2Blend b : {M2Blend::Opaque, M2Blend::AlphaKey, M2Blend::Alpha, M2Blend::NoAlphaAdd,
                            M2Blend::Mod, M2Blend::Mod2x})
        CHECK(M2DecalBlend(b) == M2Blend::Alpha);
    CHECK(M2DecalBlend(M2Blend::Add) == M2Blend::Add);
    CHECK(M2DecalBlend(M2Blend::BlendAdd) == M2Blend::BlendAdd);
}

TEST_CASE("an M2 decal fogs toward the zone's colour whatever its blend", "[m2][decal]") {
    // `sub_141909910` hands every decal the zone record: no black additive fog,
    // and no material flag turns it off (the scene's switch does).
    for (const M2Blend b : {M2Blend::Alpha, M2Blend::Add, M2Blend::BlendAdd}) {
        const Vector4f f = M2DecalFog(b, 0.5f);
        CHECK(f.x == static_cast<f32>(M2FogMode::FogColor));
        CHECK(f.z == 0.5f);
    }
    CHECK(M2DecalFog(M2Blend::BlendAdd, 1.0f).y == 1.0f);
    CHECK(M2DecalFog(M2Blend::Add, 1.0f).y == 0.0f);
}

TEST_CASE("an M2 decal vertex is skinned by its palette blend", "[m2][decal]") {
    M2DecalVertex v;
    v.position = {1.0f, 0.0f, 0.0f};
    v.bones[0] = 0;
    v.bones[1] = 1;
    v.weights[0] = 128;
    v.weights[1] = 127;
    const std::vector<Matrix44f> nodes = {Translate(0, 0, 1), Translate(0, 0, 3)};
    const Vector3f p = SkinM2DecalVertex(v, nodes);
    CHECK(p.x == Approx(1.0f));
    CHECK(p.z == Approx((128.0f + 3.0f * 127.0f) / 255.0f));
    // A bone the pose does not have reads as the identity.
    v.bones[1] = 9;
    CHECK(SkinM2DecalVertex(v, nodes).z == Approx(128.0f / 255.0f));
}

TEST_CASE("an M2 decal's box is 12.1's, quirks included", "[m2][decal]") {
    // A quad off the origin on the positive side: the half extent is exact.
    const M2DecalBox box = BuildM2DecalBox(
        {Vector3f{1, 2, 0.5f}, Vector3f{3, 2, 0.5f}, Vector3f{3, 4, 0.5f}, Vector3f{1, 4, 0.5f}}, 4.0f);
    CHECK(box.rasterCentre.x == Approx(2.0f));
    CHECK(box.rasterCentre.y == Approx(3.0f));
    CHECK(box.rasterCentre.z == Approx(0.5f));
    CHECK(box.rasterSize.x == Approx(2.0f));
    CHECK(box.rasterSize.y == Approx(2.0f));
    CHECK(box.rasterSize.z == Approx(4.0f));
    // The clip box is about the model origin, out to the farthest vertex.
    CHECK(box.clipSize.x == Approx(6.0f));
    CHECK(box.clipSize.y == Approx(8.0f));
    CHECK(box.clipSize.z == Approx(4.0f));

    // |maxAbs - centre| on the negative side: wider than the quad.
    const M2DecalBox neg = BuildM2DecalBox(
        {Vector3f{-3, 0, 0}, Vector3f{-1, 0, 0}, Vector3f{-1, 1, 0}, Vector3f{-3, 1, 0}}, 4.0f);
    CHECK(neg.rasterSize.x == Approx(10.0f));

    // Nothing to measure: 1 before the doubling, and a pad of 0 is 1.
    const M2DecalBox flat = BuildM2DecalBox({Vector3f{}, Vector3f{}, Vector3f{}, Vector3f{}}, 0.0f);
    CHECK(flat.rasterSize.x == Approx(2.0f));
    CHECK(flat.rasterSize.y == Approx(2.0f));
    CHECK(flat.rasterSize.z == Approx(1.0f));
    CHECK(flat.clipSize.x == Approx(1.0f));
    CHECK(flat.clipSize.y == Approx(1.0f));
    CHECK(flat.clipSize.z == Approx(1.0f));
}

TEST_CASE("an M2 decal's planar map is solved as 12.1 solves it", "[m2][decal]") {
    const Vector3f camera{10.0f, 20.0f, 30.0f};
    const f32 s = 100.0f;

    SECTION("a right triangle: one texture over two yards of x, four of y") {
        // A yard off the camera in x and y, so the offsets are in play.
        M2DecalPlanes planes;
        REQUIRE(SolveM2DecalPlanes({Vector3f{1, 1, 0}, Vector3f{3, 1, 0}, Vector3f{1, 5, 0}},
                                   {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{0, 1}}, camera, s, planes));
        CheckPlane(planes.u, 0.5f / s, 0.0f, 0.0f, -0.5f - 0.5f * camera.x / s);
        CheckPlane(planes.v, 0.0f, 0.25f / s, 0.0f, -0.25f - 0.25f * camera.y / s);
        // The corner with u = 1, back in renderer units.
        const Vector3f p{camera.x + 3.0f * s, camera.y + 1.0f * s, 0.0f};
        CHECK(planes.u.x * p.x + planes.u.y * p.y + planes.u.w == Approx(1.0f));
        CHECK(planes.v.x * p.x + planes.v.y * p.y + planes.v.w == Approx(0.0f).margin(1e-5f));
    }
    SECTION("three points level in y take the identity map, about the camera") {
        M2DecalPlanes planes;
        REQUIRE(SolveM2DecalPlanes({Vector3f{0, 1, 0}, Vector3f{2, 1, 0}, Vector3f{5, 1, 0}},
                                   {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{0, 1}}, camera, s, planes));
        CheckPlane(planes.u, 1.0f / s, 0.0f, 0.0f, -camera.x / s);
        CheckPlane(planes.v, 0.0f, 1.0f / s, 0.0f, -camera.y / s);
    }
    SECTION("a degenerate triangle keeps the last planes") {
        M2DecalPlanes planes;
        planes.u = {1, 2, 3, 4};
        planes.v = {5, 6, 7, 8};
        CHECK_FALSE(SolveM2DecalPlanes({Vector3f{0, 0, 0}, Vector3f{0, 2, 0}, Vector3f{0, 4, 0}},
                                       {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{0, 1}}, camera, s,
                                       planes));
        CheckPlane(planes.u, 1, 2, 3, 4);
        CheckPlane(planes.v, 5, 6, 7, 8);
    }
}

TEST_CASE("an M2 decal batch keeps its first four vertices and the model's decal flags",
          "[m2][decal]") {
    const auto flags = static_cast<wm2::GlobalFlag>(
        static_cast<whiteout::u32>(wm2::GlobalFlag::PerSkinVertexBlocks) |
        static_cast<whiteout::u32>(wm2::GlobalFlag::DecalsPaintModels) |
        static_cast<whiteout::u32>(wm2::GlobalFlag::StencilMark0x10));
    const auto table = BuildM2SurfaceTable(DecalModel(flags, true, 4), 0);
    REQUIRE(table->Count() == 1);
    const M2Surface* s = table->Surface(0);
    CHECK(s->projection == M2Projection::Decal);
    REQUIRE(s->projectorValid);
    // lookup {3, 2, 1, 0} from the skin's own block at 2.
    for (int i = 0; i < 4; ++i) {
        const int g = 2 + (3 - i);
        CHECK(s->projector[i].position.x == Approx(static_cast<f32>(g)));
        CHECK(s->projector[i].position.y == Approx(10.0f * static_cast<f32>(g)));
        CHECK(s->projector[i].uv.x == Approx(0.1f * static_cast<f32>(g)));
        CHECK(s->projector[i].bones[0] == g);
        CHECK(s->projector[i].weights[0] == 255);
    }
    CHECK(table->DecalsPaintModels());
    CHECK(table->StencilMark() == 0x14);

    // Fewer than four vertices: no box.
    CHECK_FALSE(BuildM2SurfaceTable(DecalModel(flags, true, 3), 0)->Surface(0)->projectorValid);
    // Neither flag: terrain only, and class 0's mark.
    const auto plain = BuildM2SurfaceTable(DecalModel(wm2::GlobalFlag::None, true, 4), 0);
    CHECK_FALSE(plain->DecalsPaintModels());
    CHECK(plain->StencilMark() == 0x04);
    // Without the vertex blocks the lookup indexes from 0.
    CHECK(plain->Surface(0)->projector[0].position.x == Approx(3.0f));
}

TEST_CASE("an M2 decal batch is never geometry, and the cull does not reach it",
          "[m2][decal][classify]") {
    const auto table = BuildM2SurfaceTable(DecalModel(wm2::GlobalFlag::None, true, 4), 0);
    const M2Surface& s = *table->Surface(0);
    for (const f32 alpha : {1.0f, 0.0f}) {
        const auto sc = M2ClassifySurface(s, alpha, 1.0f);
        CHECK(sc.visible);
        CHECK(sc.decal);
        CHECK_FALSE(sc.needsDepthTwin);
    }
    // The same batch without the bit is ordinary geometry.
    const auto geo = BuildM2SurfaceTable(DecalModel(wm2::GlobalFlag::None, false, 4), 0);
    CHECK_FALSE(M2ClassifySurface(*geo->Surface(0), 1.0f, 1.0f).decal);
}

TEST_CASE("an M2 projector spans its section, grown by half the pad each way", "[m2][projected]") {
    const std::vector<Vector3f> three = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
    CHECK_FALSE(BuildM2Projector(three, 4.0f).has_value());

    const std::vector<Vector3f> points = {Vector3f{-1, 2, 0.5f}, Vector3f{3, 2, 0.5f},
                                          Vector3f{3, 5, 1.5f}, Vector3f{-1, 5, 0.5f}};
    const auto p = BuildM2Projector(points, 4.0f);
    REQUIRE(p.has_value());
    CHECK(p->min.x == Approx(-1.0f));
    CHECK(p->min.y == Approx(2.0f));
    CHECK(p->min.z == Approx(-1.5f));
    CHECK(p->max.x == Approx(3.0f));
    CHECK(p->max.y == Approx(5.0f));
    CHECK(p->max.z == Approx(3.5f));
    CHECK(p->zScale == Approx(0.2f));
}

TEST_CASE("an M2 projector fades out toward the far clip as 12.1 fades it", "[m2][projected]") {
    const std::vector<Vector3f> square = {Vector3f{-1, -1, 0}, Vector3f{1, -1, 0}, Vector3f{1, 1, 0},
                                          Vector3f{-1, 1, 0}};
    const auto p = BuildM2Projector(square, 4.0f);
    REQUIRE(p.has_value());
    const f32 farClip = 200.0f;
    // Within 33.3 yards of the bounds it is whole, whatever the far clip.
    CHECK(M2ProjectorFade(0.0f, 30.0f, *p, 10.0f).value() == 1.0f);
    // Past that, whole until the far clip less 66.7...
    CHECK(M2ProjectorFade(0.0f, 100.0f, *p, farClip).value() == Approx(1.0f));
    // ...then out over 33.3 yards, measured from the centre plus the half size.
    CHECK(M2ProjectorFade(0.0f, 150.0f, *p, farClip).value() ==
          Approx((200.0f - 66.666664f + 33.333332f - 151.0f) * 0.03f));
    // And beyond, not drawn at all.
    CHECK_FALSE(M2ProjectorFade(0.0f, 170.0f, *p, farClip).has_value());
}

TEST_CASE("an M2 projector's receivers are the terrain chunks under it", "[m2][projected]") {
    M2Projector p;
    p.min = {-1.0f, 2.0f, 0.0f};
    p.max = {40.0f, 5.0f, 1.0f};
    const Vector4f r = M2ProjectorReceiverRect(p);
    const f32 c = 100.0f / 3.0f;
    CHECK(r.x == Approx(-c));
    CHECK(r.y == Approx(0.0f));
    CHECK(r.z == Approx(2.0f * c));
    CHECK(r.w == Approx(c));
}

TEST_CASE("an M2 projector takes 12.1's Projected program", "[m2][projected]") {
    const auto single = M2ProjectedProgramFor(1, M2Blend::Alpha, 0);
    CHECK(single.kind == M2ProjectedKind::Single);
    CHECK(single.lit);
    CHECK(M2ProjectedProgramFor(1, M2Blend::Mod, 0).kind == M2ProjectedKind::AddSingle);
    CHECK(M2ProjectedProgramFor(2, M2Blend::Add, 0).kind == M2ProjectedKind::Two);
    CHECK(M2ProjectedProgramFor(3, M2Blend::Add, 0).kind == M2ProjectedKind::Three);
    // Four textures have no program in 12.1's table.
    CHECK(M2ProjectedProgramFor(4, M2Blend::Add, 0).kind == M2ProjectedKind::None);
    // Lit for every blend but 5 and 6, unless the material is unlit.
    CHECK_FALSE(M2ProjectedProgramFor(1, M2Blend::Mod, 0).lit);
    CHECK_FALSE(M2ProjectedProgramFor(2, M2Blend::Mod2x, 0).lit);
    CHECK(M2ProjectedProgramFor(2, M2Blend::BlendAdd, 0).lit);
    CHECK_FALSE(M2ProjectedProgramFor(2, M2Blend::Alpha, kM2Unlit).lit);
}

TEST_CASE("an M2 projector batch keeps its whole section and no depth twin", "[m2][projected]") {
    wm2::Model m = DecalModel(wm2::GlobalFlag::None, false, 6);
    m.skinProfiles[0].batches[0].flags = kM2BatchProjected;
    const auto table = BuildM2SurfaceTable(m, 0);
    const M2Surface& s = *table->Surface(0);
    CHECK(s.projection == M2Projection::Projected);
    REQUIRE(s.projectorValid);
    CHECK(s.projectorHull.size() == 6);
    CHECK(s.projector[0].position.x == Approx(3.0f));
    // A transparent batch that writes depth twins; a projector does not.
    const auto sc = M2ClassifySurface(s, 0.5f, 1.0f);
    CHECK(sc.visible);
    CHECK_FALSE(sc.decal);
    CHECK_FALSE(sc.needsDepthTwin);
    // A decal keeps four and no hull.
    const auto decal = BuildM2SurfaceTable(DecalModel(wm2::GlobalFlag::None, true, 6), 0);
    CHECK(decal->Surface(0)->projectorHull.empty());
}

TEST_CASE("an M2 projector hands its receivers the model's colour as bytes", "[m2][projected]") {
    // diffuse · track + emissive, saturated and truncated to a byte, whatever the blend.
    const Vector3f track{0.5f, 1.0f, 0.25f};
    const Vector3f diffuse{0.9f, 0.8f, 1.0f};
    const Vector3f emissive{0.2f, 0.4f, 0.0f};
    const M2BatchColor lit = M2ProjectedColorFor(true, track, diffuse, emissive);
    // 0.65 · 255 = 165.75 → 165; 1.2 saturates; 0.25 · 255 = 63.75 → 63.
    CHECK(lit.in.x == Approx(165.0f / 255.0f));
    CHECK(lit.in.y == 1.0f);
    CHECK(lit.in.z == Approx(63.0f / 255.0f));
    // A lit batch keeps the emissive in its ambients too.
    CHECK(lit.ambientAdd.x == Approx(0.2f));
    CHECK(lit.ambientAdd.y == Approx(0.4f));
    const M2BatchColor unlit = M2ProjectedColorFor(false, track, diffuse, emissive);
    CHECK(unlit.in.x == lit.in.x);
    CHECK(unlit.ambientAdd.x == 0.0f);
}

// Where a crossed StarCraft II particle is born (SC2_CORN_EXPORT_DESIGN.md
// §5.6): the Mesh shape cut up over the bones it follows, the Spline shape, the
// launch along a face, and what a particle too slow to point anywhere does.

#include "sc2_corn_made.h"

#include "export/sc2_corn_surface.h"

#include "renderer/particle/sc2/sc2_kernels_spawn.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <whiteout/models/wem/geometry/builder.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace {

using namespace whiteout::flakes;
using namespace whiteout::flakes::sc2corn_test;
namespace geom = ::whiteout::models::wem::geom;
namespace psc2 = ::whiteout::flakes::renderer::particle::sc2;
using Catch::Matchers::WithinAbs;

constexpr f32 kFrame = 1.0f / 60.0f;

Vector3f V(const corn_sim::Lanes& l) {
    return {l[0], l[1], l[2]};
}

/// Three triangles apart from each other, facing +Z, +X and -Y.
Sc2CornSurface ThreeFaces() {
    Sc2CornSurface s;
    s.triangles.push_back({{0, 0, 1}, {1, 0, 0}, {0, 1, 0}});
    s.triangles.push_back({{5, 0, 0}, {0, 2, 0}, {0, 0, 2}});
    s.triangles.push_back({{0, 5, 0}, {1, 0, 0}, {0, 0, 1}});
    return s;
}

/// Which of @p s holds @p p, or -1.
int TriangleOf(const Sc2CornSurface& s, const Vector3f& p) {
    for (std::size_t k = 0; k < s.triangles.size(); ++k) {
        const Sc2SurfaceTriangle& t = s.triangles[k];
        const Vector3f d = p - t.corner;
        const f32 a11 = t.edge1.dot(t.edge1), a12 = t.edge1.dot(t.edge2), a22 = t.edge2.dot(t.edge2);
        const f32 b1 = d.dot(t.edge1), b2 = d.dot(t.edge2);
        const f32 det = a11 * a22 - a12 * a12;
        const f32 u = (b1 * a22 - b2 * a12) / det, v = (b2 * a11 - b1 * a12) / det;
        const Vector3f off = d - t.edge1 * u - t.edge2 * v;
        if (u >= -1e-3f && v >= -1e-3f && u + v <= 1.002f && off.length() < 1e-3f)
            return static_cast<int>(k);
    }
    return -1;
}

Made MeshMade() {
    Made made;
    made.config.emitShape = static_cast<u8>(psc2::SpawnShape::Mesh);
    made.config.velocityType = static_cast<u32>(psc2::VelocityType::MeshNormal);
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.Set(P::EmissionRate, {600.0f});
    return made;
}

/// A quarter turn about Y: the effect's z along world x, its x along world -z.
constexpr std::array<std::array<f32, 4>, 3> kTipped = {{{0, 0, 1, 0}, {0, 1, 0, 0}, {-1, 0, 0, 0}}};

} // namespace

TEST_CASE("SC2 CORN: a mesh emitter covers its triangles and launches along them", "[corn][sc2corn][shape]") {
    Made made = MeshMade();
    Sc2CornEmitter e = made.Emitter();
    e.surface = ThreeFaces();
    auto effect = Build(e, "surface");
    effect->Run(60, kFrame);
    RequireClean(*effect);
    const auto born = effect->Field(kPart, "w_qp0");
    const auto flies = effect->Field(kPart, "w_qv0");
    REQUIRE(born.size() > 400);
    std::array<int, 3> hits{};
    constexpr Vector3f kFaces[] = {{0, 0, 2}, {2, 0, 0}, {0, -2, 0}};
    for (std::size_t k = 0; k < born.size(); ++k) {
        const int t = TriangleOf(*e.surface, V(born[k]));
        INFO("born at " << born[k][0] << " " << born[k][1] << " " << born[k][2]);
        REQUIRE(t >= 0);
        ++hits[static_cast<std::size_t>(t)];
        CHECK((V(flies[k]) - kFaces[t]).length() < 1e-3f);
    }
    // One as likely as the next, whatever its size.
    for (const int n : hits)
        CHECK(std::abs(static_cast<f32>(n) / static_cast<f32>(born.size()) - 1.0f / 3.0f) < 0.08f);
}

TEST_CASE("SC2 CORN: the parts of a surface add up to its emission", "[corn][sc2corn][shape]") {
    // A slow rate over many parts: each alone rounds to nothing or to one too
    // many unless they start out of step.
    Made made = MeshMade();
    made.Set(P::EmissionRate, {4.0f});
    made.Set(P::Lifetime, {100.0f});
    Sc2CornEmitter e = made.Emitter();
    e.surface = ThreeFaces();
    e.surface->share = 0.125f;
    std::size_t alive = 0;
    auto one = Build(e, "part");
    for (int k = 0; k < 8; ++k) {
        auto effect = k == 0 ? std::move(one) : Build(e, "part");
        effect->Run(600, kFrame);
        RequireClean(*effect);
        alive += effect->Alive(kPart);
    }
    CHECK(alive >= 36);
    CHECK(alive <= 44);
}

TEST_CASE("SC2 CORN: a launch off a moving bone keeps the model's up", "[corn][sc2corn][shape]") {
    // The bone lies on its side; the cone is the model's, straight up.
    Made made = MeshMade();
    made.config.velocityType = static_cast<u32>(psc2::VelocityType::Cone);
    Sc2CornEmitter e = made.Emitter();
    e.surface = ThreeFaces();
    for (const bool still : {true, false}) {
        e.surface->still = still;
        auto effect = Build(e, still ? "still" : "moving");
        effect->SetEmitter(kTipped);
        effect->Run(20, kFrame);
        RequireClean(*effect);
        for (const auto& v : effect->Field(kPart, "w_qv0"))
            CHECK((V(v) - (still ? Vector3f{2, 0, 0} : Vector3f{0, 0, 2})).length() < 1e-3f);
    }
    // In the emitter's space it is born that way and falls the model's way.
    made.config.additionalFlags = 0;
    made.config.gravity3 = {0.0f, 0.0f, -1.0f};
    e = made.Emitter();
    e.surface = ThreeFaces();
    e.surface->still = false;
    auto effect = Build(e, "local");
    effect->SetEmitter(kTipped);
    effect->Run(30, kFrame);
    RequireClean(*effect);
    const auto at = effect->Field(kPart, "Position");
    const auto born = effect->Field(kPart, "w_qp0");
    const auto age = effect->Field(kPart, "w_qage");
    REQUIRE(!at.empty());
    for (std::size_t k = 0; k < at.size(); ++k) {
        const Vector3f from{born[k][2], born[k][1], -born[k][0]};
        const f32 t = age[k][0];
        CHECK((V(at[k]) - from - Vector3f{0, 0, 2.0f * t - 0.5f * t * t}).length() < 0.02f);
    }
}

TEST_CASE("SC2 CORN: a bone that grows does not grow what is born on it", "[corn][sc2corn][shape]") {
    // The effect stands at the model's origin and is told of the bone: three
    // units up, turned a quarter about z, and longer one way than another.
    constexpr Vector3f kX{0, 3, 0}, kY{-2, 0, 0}, kZ{0, 0, 0.5f}, kAt{0, 0, 3};
    const auto held = [&](const Vector3f& v) { return kX * v.x + kY * v.y + kZ * v.z; };
    for (const bool world : {true, false}) {
        Made made = MeshMade();
        if (!world)
            made.config.additionalFlags = 0;
        made.Set(P::SizeAnimation, {0.25f, 0.25f, 0.25f});
        Sc2CornEmitter e = made.Emitter();
        const Sc2CornSurface rest = ThreeFaces();
        e.surface = rest;
        e.surface->modelOrigin = {1.0f, 0.0f, 0.0f};
        // One that stands still is laid out from the model's origin instead.
        StandInModel(*e.surface);
        CHECK(!e.surface->told);
        CHECK((e.surface->triangles[1].corner - Vector3f{4.0f, 0.0f, 0.0f}).length() < 1e-6f);
        e.surface = rest;
        e.surface->modelOrigin = {1.0f, 0.0f, 0.0f};
        e.surface->still = false;
        StandInModel(*e.surface);
        REQUIRE(e.surface->told);
        CHECK(e.surface->modelOrigin.length() == 0.0f);
        u32 r = 0;
        for (const Vector3f& row : {kX, kY, kZ, kAt}) {
            Sc2CornRead read;
            read.components = 3;
            read.value = {row.x, row.y, row.z, 0.0f};
            e.lanes.reads[Sc2CornMadeProperty(kSc2CornSurfaceMade + r++)] = read;
        }
        Sc2CornSurface want = rest;
        for (Sc2SurfaceTriangle& t : want.triangles)
            t = {held(t.corner) + kAt, held(t.edge1), held(t.edge2)};
        auto effect = Build(e, world ? "told" : "told local");
        effect->Run(60, kFrame);
        RequireClean(*effect);
        const auto born = effect->Field(kPart, "w_qp0");
        const auto flies = effect->Field(kPart, "w_qv0");
        const auto size = effect->Field(kPart, "w_size2");
        REQUIRE(born.size() > 400);
        for (std::size_t k = 0; k < born.size(); ++k) {
            const int t = TriangleOf(want, V(born[k]));
            INFO("born at " << born[k][0] << " " << born[k][1] << " " << born[k][2]);
            REQUIRE(t >= 0);
            const Sc2SurfaceTriangle& face = want.triangles[static_cast<std::size_t>(t)];
            const Vector3f n = cross(face.edge1, face.edge2);
            CHECK((V(flies[k]) - n * (2.0f / n.length())).length() < 1e-3f);
            CHECK_THAT(size[k][0], WithinAbs(0.125f, 1e-3f)); // half its width
        }
    }
}

TEST_CASE("SC2 CORN: a spline emitter covers its curve", "[corn][sc2corn][shape]") {
    const std::vector<Vector3f> points = {{0, 0, 0}, {1, 0, 1}, {2, 1, 1}, {3, 1, 0},
                                          {3, 1, 0}, {3, 1, 1}, {3, 1, 2}, {3, 1, 3}};
    const auto check = [&](std::size_t count, f32 radius, bool lanes, const std::string& name) {
        Made made;
        made.config.emitShape = static_cast<u8>(psc2::SpawnShape::Spline);
        made.Set(P::EmissionRate, {600.0f});
        made.Set(P::LowerBound, {0.1f});
        made.Set(P::UpperBound, {0.9f});
        made.Set(P::OuterRadius, {radius});
        for (std::size_t k = 0; k < count; ++k) {
            Sc2CornRead read;
            read.components = 3;
            read.value = {points[k].x, points[k].y, points[k].z, 0.0f};
            if (lanes && k == 2) {
                read.animated = true;
                read.lanes = {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ, CornLane::Count};
            }
            made.lanes.reads[wem::EmitterPropertySub(static_cast<u32>(P::SplinePoint), static_cast<u32>(k))] = read;
        }
        INFO(name);
        auto effect = Build(made.Emitter(), name);
        if (lanes)
            effect->SetAttribute("Game.ColorMultiplier", {points[2].x, points[2].y, points[2].z, 1.0f});
        effect->Run(60, kFrame);
        RequireClean(*effect);
        const auto born = effect->Field(kPart, "w_qp0");
        REQUIRE(born.size() > 400);
        f32 lo = 1.0f, hi = 0.0f;
        for (const auto& b : born) {
            f32 best = 1e9f, at = 0.0f;
            constexpr int kSteps = 2000;
            for (int s = 0; s <= kSteps; ++s) {
                const f32 t = static_cast<f32>(s) / kSteps;
                const psc2::SplineShapePoint p = psc2::SplineShapeAt({points.data(), count}, t);
                // Off the curve only across it, on the ring's two axes.
                const Vector3f d = V(b) - p.position;
                const f32 along = (d - p.n1 * d.dot(p.n1) - p.n2 * d.dot(p.n2)).length();
                if (d.length() <= radius + 0.005f && along < best) {
                    best = along;
                    at = t;
                }
            }
            CHECK(best < 0.005f);
            lo = std::min(lo, at);
            hi = std::max(hi, at);
        }
        CHECK_THAT(lo, WithinAbs(0.1f, 0.05f));
        CHECK_THAT(hi, WithinAbs(0.9f, 0.05f));
    };
    check(4, 0.0f, false, "one segment");
    check(8, 0.0f, false, "two segments");
    check(8, 0.25f, false, "a tube");
    check(8, 0.0f, true, "a moving point");
}

TEST_CASE("SC2 CORN: a tail that stands still draws nothing", "[corn][sc2corn][shape]") {
    for (const f32 speed : {0.0f, 2.0f}) {
        Made made;
        made.config.instanceType = static_cast<u8>(psc2::InstanceType::Tail);
        made.config.gravity3 = {0.0f, 0.0f, 0.0f};
        made.Set(P::InitialSpeed, {speed});
        auto effect = Build(made.Emitter(), speed == 0.0f ? "stands" : "flies");
        effect->Run(30, kFrame);
        RequireClean(*effect);
        const auto size = effect->Field(kPart, "w_size2");
        REQUIRE(!size.empty());
        for (const auto& s : size)
            CHECK((s[0] > 0.0f) == (speed > 0.0f));
    }
}

TEST_CASE("SC2 CORN: a ground quad keeps the way it pointed", "[corn][sc2corn][shape]") {
    Made made;
    made.config.instanceType = static_cast<u8>(psc2::InstanceType::TerrainDirOriented);
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.Set(P::InitialSpeed, {0.0f});
    auto effect = Build(made.Emitter(), "slow");
    effect->Run(30, kFrame);
    RequireClean(*effect);
    // Born too slow to point: a particle that is never drawn.
    for (const auto& s : effect->Field(kPart, "w_size2"))
        CHECK(s[0] == 0.0f);

    // Along world y, then braked to nothing: it goes on pointing there.
    made.config.drag = 20.0f;
    made.Set(P::InitialSpeed, {2.0f});
    made.Set(P::InitialYaw, {90.0f});
    made.Set(P::Lifetime, {3.0f});
    effect = Build(made.Emitter(), "braked");
    effect->Run(150, kFrame);
    RequireClean(*effect);
    const auto axis = effect->Field(kPart, "w_ax0");
    const auto flown = effect->Field(kPart, "w_qv0");
    const auto size = effect->Field(kPart, "w_size2");
    REQUIRE(axis.size() > 20);
    for (std::size_t k = 0; k < axis.size(); ++k) {
        const Vector3f way = V(flown[k]) * (1.0f / V(flown[k]).length());
        CHECK((V(axis[k]) - way).length() < 1e-3f);
        CHECK(size[k][0] > 0.0f);
    }
}

// --- the cutting -------------------------------------------------------------

namespace {

/// Ten triangles on each of @p bones, staged units, bone k's about (0, 100k, 0)
/// and all but the root children of it.
/// @p moves is what the clip keys of all but the root, from no change to
/// 30 of it.
wem::Document Figure(u32 bones, bool moving, const std::vector<u8>& red = {},
                     wem::Channel moves = wem::Channel::Translation) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{"Body"});
    for (u32 k = 0; k < bones; ++k) {
        wem::Node node;
        node.name = "Bone" + std::to_string(k);
        node.kind = wem::NodeKind::Bone;
        node.parent = k == 0 ? wem::kInvalidNode : 0u;
        node.pivot = {0.0f, 100.0f * static_cast<f32>(k), 0.0f};
        model.nodes.add(node);
        for (u32 t = 0; t < 10; ++t) {
            const Vector3f at{50.0f * static_cast<f32>(t), node.pivot.y, 0.0f};
            std::array<geom::VertexId, 3> v = {builder.addVertex(at), builder.addVertex(at + Vector3f{40, 0, 0}),
                                               builder.addVertex(at + Vector3f{0, 40, 0})};
            for (const geom::VertexId id : v)
                builder.addInfluence(id, k, 1.0f);
            const geom::FaceId face = builder.addTriangle(v[0], v[1], v[2]);
            const u8 r = k < red.size() ? red[k] : u8{255};
            for (u32 c = 0; c < 3; ++c)
                builder.setCornerAttr(face, c, geom::names::color(0), std::array<u8, 4>{r, 0, 0, 255});
        }
    }
    model.meshes.push_back(builder.build().mesh);
    if (moving) {
        wem::Clip& clip = document.clips.emplace_back();
        clip.name = "Stand";
        clip.model = 0;
        clip.duration = 1.0f;
        clip.containers.emplace_back();
        for (u32 k = 1; k < bones; ++k) {
            wem::AnimChannel channel;
            channel.id = model.animChannels.nextFreeId();
            channel.target.node = k;
            channel.target.channel = moves;
            channel.valueType = geom::AttrType::F32x3;
            model.animChannels.add(channel);
            wem::SubTrack& track = clip.containers[0].subTracks.emplace_back();
            track.channel = channel.id;
            track.times = {0.0f, 1.0f};
            const f32 still = moves == wem::Channel::Scale ? 1.0f : 0.0f;
            const std::array<f32, 6> values{still, still, still, still, still, 30.0f};
            track.values.resize(sizeof(values));
            std::memcpy(track.values.data(), values.data(), sizeof(values));
        }
    }
    return document;
}

} // namespace

TEST_CASE("SC2 surface: a still figure is one part, in StarCraft II's axes", "[sc2corn][shape]") {
    const wem::Document document = Figure(4, false);
    const u32 section = wem::Sc2ShapeSection(0, 0);
    const auto parts = Sc2SurfaceParts(document, 0, {&section, 1}, 0);
    REQUIRE(parts.size() == 1);
    CHECK(parts[0].node == 0);
    CHECK(parts[0].surface.still);
    CHECK_THAT(parts[0].surface.share, WithinAbs(1.0f, 1e-5f));
    REQUIRE(parts[0].surface.triangles.size() == 40);
    // Staged (x, y, z) is StarCraft II's (y, -x, z), a hundredth as long.
    const Sc2SurfaceTriangle& t = parts[0].surface.triangles[11];
    CHECK((t.corner - Vector3f{1.0f, -0.5f, 0.0f}).length() < 1e-5f);
    CHECK((t.edge1 - Vector3f{0.0f, -0.4f, 0.0f}).length() < 1e-5f);
    CHECK((t.edge2 - Vector3f{0.4f, 0.0f, 0.0f}).length() < 1e-5f);
    // The winding still faces up.
    CHECK(cross(t.edge1, t.edge2).z > 0.0f);
}

TEST_CASE("SC2 surface: each moving bone takes its share, eight at most", "[sc2corn][shape]") {
    const u32 section = wem::Sc2ShapeSection(0, 0);
    {
        // The game lands on the darker half a quarter as often.
        const wem::Document document = Figure(2, true, {255, 63});
        const auto parts = Sc2SurfaceParts(document, 0, {&section, 1}, 0);
        REQUIRE(parts.size() == 2);
        CHECK(parts[0].node == 0);
        CHECK(parts[0].surface.still);
        CHECK_THAT(parts[0].surface.share, WithinAbs(0.8f, 2e-3f));
        CHECK(parts[1].node == 1);
        CHECK(!parts[1].surface.still);
        CHECK_THAT(parts[1].surface.share, WithinAbs(0.2f, 2e-3f));
        // From its own bone's pivot, a unit up the y axis.
        CHECK((parts[1].surface.triangles[0].corner).length() < 1e-5f);
        CHECK((parts[1].surface.modelOrigin - Vector3f{-1.0f, 0.0f, 0.0f}).length() < 1e-5f);
    }
    {
        const wem::Document document = Figure(12, true);
        const auto parts = Sc2SurfaceParts(document, 0, {&section, 1}, 0);
        CHECK(parts.size() == 8);
        f32 total = 0.0f;
        std::size_t triangles = 0;
        for (const Sc2SurfacePart& p : parts) {
            total += p.surface.share;
            triangles += p.surface.triangles.size();
        }
        CHECK_THAT(total, WithinAbs(1.0f, 1e-4f));
        CHECK(triangles == 120);
    }
    // A bone that grows says so, and one a global loop moves or the camera turns.
    for (const bool grows : {true, false}) {
        wem::Document document = Figure(2, true, {}, grows ? wem::Channel::Scale : wem::Channel::Translation);
        const auto parts = Sc2SurfaceParts(document, 0, {&section, 1}, 0);
        REQUIRE(parts.size() == 2);
        for (const Sc2SurfacePart& p : parts) {
            CHECK(p.scales == (grows && p.node == 1));
            CHECK(!p.untold);
        }
        document.clips[0].flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
        for (const Sc2SurfacePart& p : Sc2SurfaceParts(document, 0, {&section, 1}, 0))
            CHECK(p.untold == (p.node == 1));
        document.clips[0].flags = wem::ClipFlags::None;
        document.models[0].nodes.nodes[1].sc2Billboards.push_back({});
        for (const Sc2SurfacePart& p : Sc2SurfaceParts(document, 0, {&section, 1}, 0))
            CHECK(p.untold == (p.node == 1));
    }
    // Nothing to emit from: the model's origin, on the emitter's own node.
    const auto none = Sc2SurfaceParts(Figure(3, true), 0, {}, 2);
    REQUIRE(none.size() == 1);
    CHECK(none[0].node == 2);
    CHECK(none[0].surface.triangles.empty());
    CHECK((none[0].surface.modelOrigin - Vector3f{-2.0f, 0.0f, 0.0f}).length() < 1e-5f);
}

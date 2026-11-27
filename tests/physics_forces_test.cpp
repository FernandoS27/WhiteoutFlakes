// G-F (EDIT_MODE_PHYSICS_REDESIGN.md §25): force fields in the Physics
// workspace -- drawn a step at a time on a bone, edited as one entry that
// undoes to the byte, sized by the gizmo's scale -- the channels bodies take
// them on, and the Test's wind and blast.
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_list.h"
#include "edit/physics_wire.h"
#include "export/pose_stage_physics.h"
#include "physics_humanoid.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace physics_fixture;
using Catch::Approx;
using edit::PhysicsPick;
using PickKind = edit::PhysicsPick::Kind;

namespace {

constexpr f32 kPi = 3.14159265f;

Vector3f RowOf(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// A field of @p volume drawn on the chest: its middle (or first corner) at
/// the chest's pivot, in the plane square to +X.
edit::PhysicsSteps Drawn(const Document& document, ForceVolume volume) {
    const Vector3f at = edit::fit::PivotOf(document.models[0].nodes, kChest);
    edit::PhysicsSteps steps;
    steps.normal = Vector3f{1, 0, 0};
    steps.points = {at, at + Vector3f{0, 6, 8}};
    if (edit::StepsOf(volume).size() == 3)
        steps.points.push_back(steps.points[1] + Vector3f{4, 0, 0});
    return steps;
}

f32 Unit(f32 v) {
    return std::abs(v);
}

} // namespace

TEST_CASE("a force field is drawn where the steps put it and tied to no bone", "[physics][forces]") {
    Document document = Humanoid();
    const NodeTree& tree = document.models[0].nodes;
    const Vector3f at = edit::fit::PivotOf(tree, kChest);
    for (const ForceVolume volume : edit::kCreateForceVolumes) {
        CAPTURE(static_cast<int>(volume));
        const ForceFieldPayload start = edit::NewForceField(ForceKind::Radial, volume, 9.8f);
        const std::optional<ForceFieldPayload> field =
            edit::ForceFromSteps(tree, kChest, start, Drawn(document, volume));
        REQUIRE(field);
        // In the model: a node at the root standing where it was drawn, its
        // frame the drawn one.
        edit::EditSession session{document, ProfileId::Wc3Reforged};
        u32 node = kInvalidNode;
        REQUIRE(session.Commit(edit::AddForceField(session.Document(), 0, kChest, *field, &node)));
        const Model& model = session.Document().models[0];
        REQUIRE(edit::ForceFieldOf(model, node) != nullptr);
        CHECK(model.nodes.nodes[node].parent == kInvalidNode);
        const Matrix44f frame = edit::ForceFrame(model, node, {});
        CHECK((RowOf(edit::RestFrame(model.nodes, node), 3) - RowOf(frame, 3)).length() == Approx(0.0f).margin(1e-3));
        switch (volume) {
        case ForceVolume::Box:
            // Across X twice its half, along Y and up Z each half.
            CHECK(field->width == Approx(6.0f));
            CHECK(field->length == Approx(4.0f));
            CHECK(field->height == Approx(2.0f));
            CHECK(Unit(RowOf(frame, 2).x) == Approx(1.0f));
            break;
        case ForceVolume::Cylinder:
            CHECK(field->width == Approx(10.0f));
            CHECK(field->height == Approx(2.0f));
            CHECK(Unit(RowOf(frame, 2).x) == Approx(1.0f));
            break;
        default:
            // Round: its reach the second point's distance, its axis the
            // drag plane's normal, its middle the first point.
            CHECK(field->width == Approx(10.0f));
            CHECK(RowOf(frame, 2).x == Approx(1.0f));
            CHECK((RowOf(frame, 3) - at).length() == Approx(0.0f).margin(1e-4));
            break;
        }
        if (volume == ForceVolume::Cone)
            CHECK(edit::ConeAngle(*field) == Approx(kPi / 6.0f).margin(1e-4));
        // Short steps draw nothing.
        edit::PhysicsSteps shortOf;
        shortOf.points = {at};
        CHECK_FALSE(edit::ForceFromSteps(tree, kChest, start, shortOf));
    }
}

TEST_CASE("a field is made, changed and removed, each one entry that undoes to the byte", "[physics][forces]") {
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    const Document empty = session.Document();
    u32 node = kInvalidNode;
    const ForceFieldPayload field = edit::NewForceField(ForceKind::Directional, ForceVolume::Sphere, 9.8f);
    REQUIRE(session.Commit(edit::AddForceField(session.Document(), 0, kChest, field, &node)));
    const Document made = session.Document();
    // A change of two fields at once is one entry.
    u32 second = kInvalidNode;
    REQUIRE(session.Commit(edit::AddForceField(session.Document(), 0, kPelvis, field, &second)));
    const Document both = session.Document();
    ForceFieldPayload stronger = field;
    stronger.strength = 30.0f;
    stronger.channels = 0x10002u;
    const std::vector<edit::ForceState> changed{{node, stronger}, {second, stronger}};
    REQUIRE(session.Commit(edit::SetForceFields(session.Document(), 0, changed)));
    CHECK(edit::ForceFieldOf(session.Document().models[0], node)->strength == 30.0f);
    CHECK(edit::ForceFieldOf(session.Document().models[0], second)->channels == 0x10002u);
    REQUIRE(session.Undo());
    CHECK(SameReflected(session.Document(), both));
    // Re-typing what it holds journals nothing.
    const std::vector<edit::ForceState> same{{node, *edit::ForceFieldOf(session.Document().models[0], node)}};
    CHECK(edit::SetForceFields(session.Document(), 0, same).empty());
    // Removed, and back.
    const std::vector<u32> fields{second};
    REQUIRE(session.Commit(edit::RemoveNodes(session.Document(), 0, fields)));
    CHECK(edit::ForceFieldsOf(session.Document().models[0]).size() == 1u);
    REQUIRE(session.Undo());
    CHECK(SameReflected(session.Document(), both));
    REQUIRE(session.Undo());
    CHECK(SameReflected(session.Document(), made));
    REQUIRE(session.Undo());
    CHECK(SameReflected(session.Document(), empty));
}

TEST_CASE("a new body is on Local 1, World Wind and World Explosion, and a field reaches who shares one",
          "[physics][forces]") {
    Document document = Humanoid();
    PhysicsSet& physics = document.models[0].physics;
    PhysicsShape ball;
    ball.kind = PhysicsShapeKind::Sphere;
    ball.radius = 2.0f;
    physics.bodies.push_back(edit::fit::NewBody(physics, kChest, ball));
    physics.bodies.push_back(edit::fit::NewBody(physics, kPelvis, ball));
    CHECK(physics.bodies[0].forceChannels == (0x1u | (1u << 16) | (1u << 17)));
    physics.bodies[1].forceChannels = 0x4u;
    const Model& model = document.models[0];
    ForceFieldPayload field = edit::NewForceField(ForceKind::Radial, ForceVolume::Sphere, 9.8f);
    CHECK(edit::BodiesPushedBy(model, field) == std::vector<u32>{physics.bodies[0].id});
    field.channels = 0x5u;
    CHECK(edit::BodiesPushedBy(model, field).size() == 2u);
    // Drag and a vortex push no body; nor does a field that pushes particles only.
    field.kind = ForceKind::Drag;
    CHECK(edit::BodiesPushedBy(model, field).empty());
    field.kind = ForceKind::Vortex;
    CHECK(edit::BodiesPushedBy(model, field).empty());
    field.volume = ForceVolume::Box;
    CHECK(edit::BodiesPushedBy(model, field).size() == 2u);
    field.affectsBodies = false;
    CHECK(edit::BodiesPushedBy(model, field).empty());
    // And from the body's side: the fields that reach it.
    Node node;
    node.name = "Force01";
    node.kind = NodeKind::ForceField;
    node.payload = edit::NewForceField(ForceKind::Directional, ForceVolume::Sphere, 9.8f);
    const u32 at = document.models[0].nodes.size();
    document.models[0].nodes.add(std::move(node));
    CHECK(edit::FieldsPushing(document.models[0], document.models[0].physics.bodies[0]) == std::vector<u32>{at});
    CHECK(edit::FieldsPushing(document.models[0], document.models[0].physics.bodies[1]).empty());
}

TEST_CASE("the gizmo's scale sizes a field, never its frame, and a cone keeps its angle", "[physics][forces]") {
    ForceFieldPayload box = edit::NewForceField(ForceKind::Directional, ForceVolume::Box, 1.0f);
    edit::ScaleForce(box, Vector3f{2.0f, 3.0f, 0.5f});
    CHECK(box.width == Approx(2.0f));
    CHECK(box.length == Approx(3.0f));
    CHECK(box.height == Approx(0.5f));
    ForceFieldPayload cylinder = edit::NewForceField(ForceKind::Radial, ForceVolume::Cylinder, 1.0f);
    edit::ScaleForce(cylinder, Vector3f{2.0f, 2.0f, 3.0f});
    CHECK(cylinder.width == Approx(2.0f));
    CHECK(cylinder.height == Approx(3.0f));
    ForceFieldPayload cone = edit::NewForceField(ForceKind::Radial, ForceVolume::Cone, 1.0f);
    const f32 angle = edit::ConeAngle(cone);
    edit::ScaleForce(cone, Vector3f{1.0f, 1.0f, 4.0f});
    CHECK(cone.width == Approx(4.0f));
    CHECK(edit::ConeAngle(cone) == Approx(angle));
    for (const ForceFieldPayload* field : {&box, &cylinder, &cone})
        CHECK(SameReflected(field->transform, Matrix44f::identity()));
}

TEST_CASE("the Test's wind blows on World Wind, and its blast lasts a tenth of a second", "[physics][forces]") {
    edit::PhysicsTestOptions test;
    edit::TestBounds model;
    model.lower = Vector3f{-10, -10, 0};
    model.upper = Vector3f{10, 10, 100};
    CHECK(edit::WorldForcesAt(test, 9.8f, 0.5f, model, std::nullopt).empty());
    test.wind = true;
    test.gusts = 0.0f;
    test.windHeading = 90.0f;
    test.windStrength = 0.5f;
    std::vector<WorldForce> world = edit::WorldForcesAt(test, 9.8f, 0.5f, model, std::nullopt);
    REQUIRE(world.size() == 1u);
    CHECK(world[0].field.kind == ForceKind::Directional);
    CHECK(world[0].field.unbounded);
    CHECK(world[0].field.channels == (1u << 16));
    CHECK(world[0].field.strength == Approx(4.9f));
    CHECK(RowOf(world[0].frame, 2).y == Approx(1.0f).margin(1e-5));
    // Gusts move it, and never below still air.
    test.gusts = 1.0f;
    f32 low = 1e9f, high = 0.0f;
    for (int k = 0; k < 600; ++k) {
        const f32 s = edit::WorldForcesAt(test, 9.8f, static_cast<f32>(k) / 60.0f, model, std::nullopt)[0].field.strength;
        low = std::min(low, s);
        high = std::max(high, s);
    }
    CHECK(low >= 0.0f);
    CHECK(high > 4.9f * 1.3f);
    // The blast: at every start, or from when it was asked, a tenth of a second.
    test.wind = false;
    test.blastAtStart = true;
    test.blastChannel = 3;
    world = edit::WorldForcesAt(test, 9.8f, 0.05f, model, std::nullopt);
    REQUIRE(world.size() == 1u);
    CHECK(world[0].field.kind == ForceKind::Radial);
    CHECK(world[0].field.falloff);
    CHECK(world[0].field.channels == (1u << 19));
    CHECK(world[0].field.width == Approx(100.0f));
    CHECK(RowOf(world[0].frame, 3).z == Approx(20.0f));
    CHECK(edit::WorldForcesAt(test, 9.8f, 0.2f, model, std::nullopt).empty());
    test.blastAtStart = false;
    CHECK(edit::WorldForcesAt(test, 9.8f, 1.05f, model, 1.0f).size() == 1u);
    CHECK(edit::WorldForcesAt(test, 9.8f, 1.2f, model, 1.0f).empty());
}

TEST_CASE("a field is picked by its node, follows a renumbering, and the list shows it", "[physics][forces]") {
    edit::EditSession session{Humanoid(), ProfileId::Wc3Reforged};
    u32 node = kInvalidNode;
    REQUIRE(session.Commit(edit::AddForceField(session.Document(), 0, kChest,
                                               edit::NewForceField(ForceKind::Radial, ForceVolume::Sphere, 9.8f),
                                               &node)));
    const Model& model = session.Document().models[0];
    const PhysicsPick pick{PickKind::Force, node};
    CHECK(edit::Exists(model, pick));
    CHECK_FALSE(edit::Exists(model, PhysicsPick{PickKind::Force, kChest}));
    const std::vector<PhysicsPick> all = edit::AllPicks(model, edit::kPickEverything);
    CHECK(std::find(all.begin(), all.end(), pick) != all.end());
    // Only with every kind, as a rig or a collider.
    const std::vector<PhysicsPick> bodies = edit::AllPicks(model, edit::kPickBodies);
    CHECK(std::find(bodies.begin(), bodies.end(), pick) == bodies.end());
    // A removal before it moves it down one.
    edit::PhysicsSelection picks;
    picks.Set(pick);
    std::vector<u32> remap(model.nodes.size());
    for (u32 n = 0; n < remap.size(); ++n)
        remap[n] = n == 0 ? kInvalidNode : n - 1;
    picks.Remap(remap);
    REQUIRE(picks.Primary() != nullptr);
    CHECK(picks.Primary()->id == node - 1);
    // Every view ends with the fields.
    for (const edit::PhysicsListView view :
         {edit::PhysicsListView::Ragdoll, edit::PhysicsListView::Bones, edit::PhysicsListView::Flat}) {
        const std::vector<edit::PhysicsListRow> rows =
            edit::BuildPhysicsRows(model, view, {}, {}, [](const char* key) { return key; });
        REQUIRE_FALSE(rows.empty());
        CHECK(rows.back().pick == pick);
        CHECK(rows.back().state == "physics.channels.local_n");
    }
}

TEST_CASE("a field is drawn as the Art Tools' helper draws it", "[physics][forces]") {
    // The lines of @p field at the origin, unit frame.
    const auto lines = [](const ForceFieldPayload& field) {
        std::vector<std::pair<Vector3f, Vector3f>> out;
        edit::wire::Field([&](const Vector3f& a, const Vector3f& b, u32) { out.emplace_back(a, b); }, field,
                          Matrix44f::identity(), 0);
        return out;
    };
    ForceFieldPayload field = edit::NewForceField(ForceKind::Radial, ForceVolume::Sphere, 10.0f, 2.0f);
    // A sphere: three great circles of its radius, and nothing for a radial push.
    const auto sphere = lines(field);
    for (const auto& [a, b] : sphere) {
        CHECK(a.length() == Approx(2.0f).epsilon(1e-4));
        CHECK(b.length() == Approx(2.0f).epsilon(1e-4));
    }
    // Directional adds Max's arrow up +Z, one size whatever the volume's.
    field.kind = ForceKind::Directional;
    const auto arrow = lines(field);
    REQUIRE(arrow.size() > sphere.size());
    f32 top = 0.0f;
    for (usize i = sphere.size(); i < arrow.size(); ++i)
        top = std::max({top, arrow[i].first.z, arrow[i].second.z});
    CHECK(top == Approx(0.24f));
    // Max keeps a height and a cone's angle in one spinner: Height 10 (the
    // record's 0.05) reads as 10 degrees, and back.
    ForceFieldPayload spun = edit::NewForceField(ForceKind::Radial, ForceVolume::Sphere, 10.0f, 0.1f);
    spun.height = 0.05f;
    edit::SetForceVolume(spun, ForceVolume::Cone);
    CHECK(edit::ConeAngle(spun) * 180.0f / kPi == Approx(10.0f));
    edit::SetForceVolume(spun, ForceVolume::Box);
    CHECK(spun.volume == ForceVolume::Box);
    CHECK(spun.height == Approx(0.05f));
    // A cone dome: a cap of its radius out to its half angle, joined to its tip.
    field.kind = ForceKind::Radial;
    field.volume = ForceVolume::Cone;
    edit::SetConeAngle(field, kPi / 4.0f);
    for (const auto& [a, b] : lines(field))
        for (const Vector3f& p : {a, b}) {
            CHECK(p.length() <= 2.0f + 1e-4f);
            if (p.length() > 1e-4f) {
                CHECK(p.z / p.length() >= std::cos(kPi / 4.0f) - 1e-4f);
            }
        }
}

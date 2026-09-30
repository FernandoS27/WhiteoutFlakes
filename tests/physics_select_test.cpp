// G-S (EDIT_MODE_PHYSICS_REDESIGN.md §5, plan R0): the Physics workspace's one
// selection -- Resolve's table row by row, the editor's modifier rule on
// picks, rays against solids, the walk and the chain, and a pick undone and
// redone as a journal entry.
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/select_combine.h"

#include <whiteout/models/wem/geometry/builder.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
using Catch::Approx;
using edit::PhysicsPick;
using Kind = edit::PhysicsPick::Kind;

namespace {

constexpr u32 kRoot = 0, kSpine = 1, kHead = 2, kArmL = 3, kHandL = 4, kArmR = 5;

/// physics_edits_test's figure: a root, a spine with a head and two arms with
/// hands, and a tube of skin round the spine.
wem::Document Figure() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot, wem::RigRole role, wem::RigSide side) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        made.pivot = pivot;
        made.rig.role = role;
        made.rig.side = side;
        return model.nodes.add(made);
    };
    const u32 root = node("Root", wem::kInvalidNode, {0, 0, 0}, wem::RigRole::Body, wem::RigSide::Centre);
    const u32 spine = node("Spine", root, {0, 0, 10}, wem::RigRole::Spine, wem::RigSide::Centre);
    node("Head", spine, {0, 0, 50}, wem::RigRole::Head, wem::RigSide::Centre);
    const u32 armL = node("Arm_L", spine, {0, 10, 40}, wem::RigRole::Upper, wem::RigSide::Left);
    node("Hand_L", armL, {0, 30, 40}, wem::RigRole::End, wem::RigSide::Left);
    const u32 armR = node("Arm_R", spine, {0, -10, 40}, wem::RigRole::Upper, wem::RigSide::Right);
    node("Hand_R", armR, {0, -30, 40}, wem::RigRole::End, wem::RigSide::Right);
    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{});
    constexpr u32 kAround = 8;
    for (u32 ring = 0; ring < 5; ++ring)
        for (u32 k = 0; k < kAround; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / kAround;
            const geom::VertexId v = builder.addVertex(
                Vector3f{5.0f * std::cos(a), 5.0f * std::sin(a), 10.0f + 10.0f * static_cast<f32>(ring)});
            builder.addInfluence(v, spine, 1.0f);
        }
    for (u32 ring = 0; ring + 1 < 5; ++ring)
        for (u32 k = 0; k < kAround; ++k) {
            const u32 a = ring * kAround + k, b = ring * kAround + (k + 1) % kAround;
            builder.addTriangle(geom::VertexId(a), geom::VertexId(b), geom::VertexId(a + kAround));
            builder.addTriangle(geom::VertexId(b), geom::VertexId(b + kAround), geom::VertexId(a + kAround));
        }
    model.meshes.push_back(builder.build().mesh);
    return document;
}

/// The figure with bodies on the spine, the head and the left arm, joined as
/// Add body joins them; a second body on the left arm; the head's body held
/// by the left arm's too (two holders); a rig of the spine and the head; and
/// a collider.
struct Rigged {
    wem::Document document = Figure();
    u32 spine = 0, head = 0, arm = 0, arm2 = 0;
    u32 spineHead = 0, spineArm = 0, armHead = 0, rig = 0, collider = 0;

    Rigged() {
        const std::vector<u32> nodes{kSpine, kHead, kArmL};
        edit::AddBodies(document, 0, nodes, nullptr);
        wem::PhysicsSet& physics = document.models[0].physics;
        spine = physics.firstBodyOn(kSpine)->id;
        head = physics.firstBodyOn(kHead)->id;
        arm = physics.firstBodyOn(kArmL)->id;
        for (const wem::PhysicsJoint& joint : physics.joints)
            (joint.bodyB == head ? spineHead : spineArm) = joint.id;
        wem::PhysicsBody second = *physics.body(arm);
        second.id = physics.allocateId();
        physics.bodies.push_back(second);
        arm2 = second.id;
        wem::PhysicsJoint both = *physics.joint(spineHead);
        both.id = physics.allocateId();
        both.bodyA = arm;
        physics.joints.push_back(both);
        armHead = both.id;
        wem::PhysicsRig made;
        made.id = physics.allocateId();
        made.bodies = {spine, head};
        physics.rigs.push_back(made);
        rig = made.id;
        const std::vector<u32> hand{kHandL};
        std::vector<u32> colliders;
        edit::AddColliders(document, 0, hand, &colliders);
        collider = colliders.front();
    }
    const wem::Model& Model() const {
        return document.models[0];
    }
};

edit::PhysicsSelection Of(std::initializer_list<PhysicsPick> picks) {
    edit::PhysicsSelection selection;
    for (const PhysicsPick& pick : picks)
        selection.Add(pick);
    return selection;
}

std::vector<u32> Ids(const Rigged& r, std::initializer_list<PhysicsPick> picks, edit::PhysicsNeed need) {
    return edit::Resolve(r.Model(), Of(picks), need).ids;
}

/// A model of loose shapes on one node at the origin, one body each.
wem::Document Shapes(std::initializer_list<wem::PhysicsShape> shapes) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    wem::Model& model = document.models.emplace_back();
    wem::Node node;
    node.name = "Root";
    node.kind = wem::NodeKind::Bone;
    model.nodes.add(node);
    for (const wem::PhysicsShape& shape : shapes) {
        wem::PhysicsBody body;
        body.id = model.physics.allocateId();
        body.node = 0;
        body.shapes = {shape};
        model.physics.bodies.push_back(body);
    }
    return document;
}

wem::PhysicsShape Capsule(Vector3f a, Vector3f b, f32 radius) {
    wem::PhysicsShape shape;
    shape.kind = wem::PhysicsShapeKind::Capsule;
    shape.points = {a, b};
    shape.radius = radius;
    return shape;
}

Matrix44f At(Vector3f at) {
    Matrix44f m = Matrix44f::identity();
    m.data[3][0] = at.x;
    m.data[3][1] = at.y;
    m.data[3][2] = at.z;
    return m;
}

std::vector<edit::PhysicsHit> Hits(const wem::Document& document, Vector3f origin, Vector3f direction) {
    const std::vector<Matrix44f> frames{Matrix44f::identity()};
    return edit::HitsAlong(document.models[0], frames, edit::PhysicsRay{origin, direction.normalized()},
                           edit::kPickEverything);
}

} // namespace

TEST_CASE("Resolve gives each verb what the table says", "[physics_select]") {
    const Rigged r;
    using N = edit::PhysicsNeed;
    const PhysicsPick bone{Kind::Bone, kArmL}, spine{Kind::Body, r.spine}, arm{Kind::Body, r.arm},
        headJoint{Kind::Joint, r.spineHead}, rig{Kind::Rig, r.rig}, collider{Kind::Collider, r.collider};

    // Bones: a bone itself, a body its bone, a joint its held body's bone.
    CHECK(Ids(r, {bone}, N::Bones) == std::vector<u32>{kArmL});
    CHECK(Ids(r, {spine}, N::Bones) == std::vector<u32>{kSpine});
    CHECK(Ids(r, {headJoint}, N::Bones) == std::vector<u32>{kHead});
    CHECK(Ids(r, {rig, collider}, N::Bones).empty());

    // Bodies: every body on a bone, a body itself, a rig its members; a joint
    // none, and says so.
    CHECK(Ids(r, {bone}, N::Bodies) == std::vector<u32>{r.arm, r.arm2});
    CHECK(Ids(r, {arm}, N::Bodies) == std::vector<u32>{r.arm});
    CHECK(Ids(r, {rig}, N::Bodies) == std::vector<u32>{r.spine, r.head});
    const edit::PhysicsResolved refused = edit::Resolve(r.Model(), Of({headJoint}), N::Bodies);
    CHECK(refused.ids.empty());
    CHECK(refused.applied == 0u);
    CHECK(refused.of == 1u);

    // In tree order: a bone its first body, a joint its two, parents first.
    CHECK(Ids(r, {bone}, N::BodiesInTreeOrder) == std::vector<u32>{r.arm});
    CHECK(Ids(r, {headJoint}, N::BodiesInTreeOrder) == std::vector<u32>{r.spine, r.head});
    CHECK(Ids(r, {PhysicsPick{Kind::Body, r.head}, spine}, N::BodiesInTreeOrder) == std::vector<u32>{r.spine, r.head});

    // Joints: the joint above a bone's body; each joint above a body with two
    // holders; a joint itself.
    CHECK(Ids(r, {bone}, N::Joints) == std::vector<u32>{r.spineArm});
    CHECK(Ids(r, {PhysicsPick{Kind::Body, r.head}}, N::Joints) == std::vector<u32>{r.spineHead, r.armHead});
    CHECK(Ids(r, {headJoint}, N::Joints) == std::vector<u32>{r.spineHead});

    // Records: a bone its bodies and the joints above them; the rest themselves.
    CHECK(Ids(r, {bone}, N::Records) == std::vector<u32>{r.arm, r.spineArm, r.arm2});
    CHECK(Ids(r, {rig, collider, headJoint}, N::Records) == std::vector<u32>{r.rig, r.collider, r.spineHead});
    CHECK(Ids(r, {collider}, N::Bodies).empty());

    // A mixed selection: what applies, and "3 of 5".
    const edit::PhysicsResolved mixed = edit::Resolve(
        r.Model(),
        Of({spine, arm, PhysicsPick{Kind::Body, r.head}, headJoint, PhysicsPick{Kind::Joint, r.spineArm}}), N::Bodies);
    CHECK(mixed.ids.size() == 3u);
    CHECK(mixed.applied == 3u);
    CHECK(mixed.of == 5u);
    CHECK(mixed.Partial());
}

TEST_CASE("a pick follows the editor's one modifier rule", "[physics_select]") {
    using edit::SelectCombine;
    using edit::SelectGesture;
    const PhysicsPick a{Kind::Body, 1}, b{Kind::Joint, 2}, c{Kind::Bone, 3};
    const PhysicsPick one[1] = {b};
    const auto after = [&](bool ctrl, bool shift, SelectGesture gesture) {
        edit::PhysicsSelection selection = Of({a, b});
        edit::Apply(selection, edit::CombineOf(ctrl, shift, gesture), one);
        return selection.items;
    };
    using Items = std::vector<PhysicsPick>;
    for (const SelectGesture gesture : {SelectGesture::Click, SelectGesture::Drag, SelectGesture::DoubleClick}) {
        // Alone replaces, Shift adds, Ctrl+Shift removes, whatever the gesture.
        CHECK(after(false, false, gesture) == Items{b});
        CHECK(after(false, true, gesture) == Items{a, b});
        CHECK(after(true, true, gesture) == Items{a});
    }
    // Ctrl toggles a click, and adds a drag and a double-click.
    CHECK(after(true, false, SelectGesture::Click) == Items{a});
    CHECK(after(true, false, SelectGesture::Drag) == Items{a, b});
    CHECK(after(true, false, SelectGesture::DoubleClick) == Items{a, b});

    // A chain toggles as one thing: in unless all of it is in.
    edit::PhysicsSelection selection = Of({a});
    const PhysicsPick chain[2] = {a, c};
    CHECK(edit::Apply(selection, SelectCombine::Toggle, chain));
    CHECK(selection.items == Items{a, c});
    CHECK_FALSE(edit::Apply(selection, SelectCombine::Toggle, chain));
    CHECK(selection.Empty());
    // A click on nothing clears, and with a modifier keeps what is there.
    selection = Of({a, b});
    edit::Apply(selection, SelectCombine::Add, {});
    CHECK(selection.items.size() == 2u);
    edit::Apply(selection, SelectCombine::Replace, {});
    CHECK(selection.Empty());
    // The last one added is the primary.
    selection = Of({a, b});
    REQUIRE(selection.Primary() != nullptr);
    CHECK(*selection.Primary() == b);
    selection.Remove(b);
    CHECK(*selection.Primary() == a);
}

TEST_CASE("a ray picks the solid, the nearer first", "[physics_select]") {
    SECTION("inside a capsule, away from every wire") {
        const wem::Document document = Shapes({Capsule({0, 0, 0}, {0, 0, 20}, 5)});
        // Through the middle, square to the axis: 3 units off the axis is
        // inside the radius and far from any drawn line.
        const std::vector<edit::PhysicsHit> hits = Hits(document, {-50, 3, 10}, {1, 0, 0});
        REQUIRE(hits.size() == 1u);
        CHECK(hits[0].t == Approx(50.0f - 4.0f).margin(1e-3));
        CHECK(Hits(document, {-50, 6, 10}, {1, 0, 0}).empty());
        // Down the axis, it meets the cap.
        const std::vector<edit::PhysicsHit> cap = Hits(document, {0, 0, 50}, {0, 0, -1});
        REQUIRE(cap.size() == 1u);
        CHECK(cap[0].t == Approx(25.0f).margin(1e-3));
    }
    SECTION("of two overlapping shapes the nearer wins") {
        wem::PhysicsShape sphere;
        sphere.kind = wem::PhysicsShapeKind::Sphere;
        sphere.radius = 5.0f;
        sphere.transform = At({4, 0, 0});
        const wem::Document document = Shapes({Capsule({-5, 0, -10}, {-5, 0, 10}, 5), sphere});
        const std::vector<edit::PhysicsHit> fromRight = Hits(document, {50, 0, 0}, {-1, 0, 0});
        REQUIRE(fromRight.size() == 2u);
        CHECK(fromRight[0].pick.id == document.models[0].physics.bodies[1].id);
        const std::vector<edit::PhysicsHit> fromLeft = Hits(document, {-50, 0, 0}, {1, 0, 0});
        REQUIRE(fromLeft.size() == 2u);
        CHECK(fromLeft[0].pick.id == document.models[0].physics.bodies[0].id);
    }
    SECTION("a turned box, and a cylinder's cap") {
        wem::PhysicsShape box;
        box.kind = wem::PhysicsShapeKind::Box;
        box.halfExtents = {10, 1, 1};
        // Turned 90 degrees about Z: long along Y now.
        box.transform = Matrix44f::identity();
        box.transform.data[0][0] = 0.0f;
        box.transform.data[0][1] = 1.0f;
        box.transform.data[1][0] = -1.0f;
        box.transform.data[1][1] = 0.0f;
        CHECK(Hits(Shapes({box}), {-50, 8, 0}, {1, 0, 0}).size() == 1u);
        CHECK(Hits(Shapes({box}), {8, -50, 0}, {0, 1, 0}).empty());
        wem::PhysicsShape cylinder;
        cylinder.kind = wem::PhysicsShapeKind::Cylinder;
        cylinder.radius = 3.0f;
        cylinder.length = 10.0f;
        const std::vector<edit::PhysicsHit> cap = Hits(Shapes({cylinder}), {1, 1, 50}, {0, 0, -1});
        REQUIRE(cap.size() == 1u);
        CHECK(cap[0].t == Approx(45.0f).margin(1e-3));
        CHECK(Hits(Shapes({cylinder}), {3.5f, 0, 50}, {0, 0, -1}).empty());
    }
    SECTION("a hull through a face, and past an edge") {
        wem::PhysicsShape hull;
        hull.kind = wem::PhysicsShapeKind::ConvexHull;
        // A tetrahedron: its face x + y + z = 1 faces the far corner.
        hull.points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        const wem::Document document = Shapes({hull});
        const std::vector<edit::PhysicsHit> through = Hits(document, {0.2f, 0.2f, 10}, {0, 0, -1});
        REQUIRE(through.size() == 1u);
        CHECK(through[0].t == Approx(10.0f - 0.6f).margin(1e-3));
        // Over the slanted edge's outside, where a box round it would hit.
        CHECK(Hits(document, {0.7f, 0.7f, 10}, {0, 0, -1}).empty());
    }
}

TEST_CASE("clicking again cycles the stacked hits in depth order", "[physics_select]") {
    wem::PhysicsShape near, mid, far;
    for (wem::PhysicsShape* shape : {&near, &mid, &far}) {
        shape->kind = wem::PhysicsShapeKind::Sphere;
        shape->radius = 2.0f;
    }
    near.transform = At({0, 0, 20});
    mid.transform = At({0, 0, 10});
    far.transform = At({0, 0, 0});
    const wem::Document document = Shapes({far, near, mid});
    const std::vector<edit::PhysicsHit> hits = Hits(document, {0, 0, 50}, {0, 0, -1});
    REQUIRE(hits.size() == 3u);
    const wem::PhysicsSet& physics = document.models[0].physics;
    CHECK(hits[0].pick.id == physics.bodies[1].id);
    CHECK(hits[1].pick.id == physics.bodies[2].id);
    CHECK(hits[2].pick.id == physics.bodies[0].id);
    // A pick filter without bodies meets none of them.
    const std::vector<Matrix44f> frames{Matrix44f::identity()};
    CHECK(edit::HitsAlong(document.models[0], frames, edit::PhysicsRay{{0, 0, 50}, {0, 0, -1}}, edit::kPickJoints)
              .empty());
}

TEST_CASE("bone picks follow a renumbering, record picks stay", "[physics_select]") {
    edit::PhysicsSelection selection = Of({{Kind::Bone, 2}, {Kind::Body, 7}, {Kind::Bone, 5}});
    // Node 2 goes; the ones past it move down.
    selection.Remap({0, 1, wem::kInvalidNode, 2, 3, 4});
    CHECK(selection.items == std::vector<PhysicsPick>{{Kind::Body, 7}, {Kind::Bone, 4}});
    REQUIRE(selection.Primary() != nullptr);
    CHECK(*selection.Primary() == PhysicsPick{Kind::Bone, 4});
    selection.Prune(4);
    CHECK(selection.items == std::vector<PhysicsPick>{{Kind::Body, 7}});
    CHECK(*selection.Primary() == PhysicsPick{Kind::Body, 7});
}

TEST_CASE("a physics pick is undone and redone as a selection entry", "[physics_select]") {
    edit::EditSession session{Rigged().document, wem::ProfileId::Wc3Reforged};
    session.RecordSelection(false, false);
    const edit::PhysicsSelection none = session.PhysicsPicks();
    session.PhysicsPicks().Set({Kind::Body, 1});
    session.PhysicsPicks().Add({Kind::Bone, kHead});
    session.PhysicsPicks().shape = 0;
    session.RecordSelection(true, false);
    const edit::PhysicsSelection picked = session.PhysicsPicks();
    REQUIRE(session.Undo());
    CHECK(session.PhysicsPicks() == none);
    REQUIRE(session.Redo());
    CHECK(session.PhysicsPicks() == picked);
}

TEST_CASE("a chain hangs from what was double-clicked, and the arrows walk the joints", "[physics_select]") {
    const Rigged r;
    const wem::Model& model = r.Model();
    // The spine's body holds the head's and the arm's; the arm's holds the
    // head's too, reached once.
    const std::vector<PhysicsPick> chain = edit::ChainOf(model, {Kind::Body, r.spine});
    CHECK(chain.front() == PhysicsPick{Kind::Body, r.spine});
    for (const u32 body : {r.head, r.arm})
        CHECK(std::count(chain.begin(), chain.end(), PhysicsPick{Kind::Body, body}) == 1);
    CHECK(std::count(chain.begin(), chain.end(), PhysicsPick{Kind::Joint, r.spineArm}) == 1);
    // A joint's chain: itself and its held body's.
    const std::vector<PhysicsPick> joint = edit::ChainOf(model, {Kind::Joint, r.spineArm});
    CHECK(joint.front() == PhysicsPick{Kind::Joint, r.spineArm});
    CHECK(std::count(joint.begin(), joint.end(), PhysicsPick{Kind::Body, r.spine}) == 0);
    // A bone's: its limb, arm to hand.
    const std::vector<PhysicsPick> limb = edit::ChainOf(model, {Kind::Bone, kArmL});
    CHECK(limb == std::vector<PhysicsPick>{{Kind::Bone, kArmL}, {Kind::Bone, kHandL}});

    const auto walk = [&](PhysicsPick from, edit::PhysicsWalk step) {
        return edit::WalkOf(model, Of({from}), step);
    };
    CHECK(walk({Kind::Body, r.arm}, edit::PhysicsWalk::Parent) == PhysicsPick{Kind::Body, r.spine});
    CHECK(walk({Kind::Body, r.spine}, edit::PhysicsWalk::Child) == PhysicsPick{Kind::Body, r.head});
    CHECK(walk({Kind::Body, r.head}, edit::PhysicsWalk::Next) == PhysicsPick{Kind::Body, r.arm});
    CHECK_FALSE(walk({Kind::Body, r.spine}, edit::PhysicsWalk::Parent).has_value());
    CHECK(walk({Kind::Bone, kArmL}, edit::PhysicsWalk::Parent) == PhysicsPick{Kind::Bone, kSpine});
    CHECK(walk({Kind::Bone, kArmL}, edit::PhysicsWalk::Next) == PhysicsPick{Kind::Bone, kArmR});
    CHECK(walk({Kind::Joint, r.spineHead}, edit::PhysicsWalk::Next) == PhysicsPick{Kind::Joint, r.spineArm});
}

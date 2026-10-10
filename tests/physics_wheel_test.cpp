// G-W (EDIT_MODE_PHYSICS_REDESIGN.md §9, plan R3): the Physics wheel's rings --
// five directions that mean the same in every ring, the ring a right click
// opens, a refusal's note and "3 of 5" -- and the Select and View verbs the
// keys share with it.
#include "edit/physics_edits.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_wheel_commands.h"
#include "edit/viewport_profile.h"
#include "physics_humanoid.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace physics_fixture;
using edit::PhysicsPick;
using edit::PhysicsRing;
using edit::PhysicsSubmenu;
using C = edit::PhysicsWheelCommand;
using PickKind = edit::PhysicsPick::Kind;

namespace {

constexpr PhysicsRing kRings[] = {PhysicsRing::Empty, PhysicsRing::Bone, PhysicsRing::Body, PhysicsRing::Joint,
                                  PhysicsRing::Test,  PhysicsRing::Force};

edit::PhysicsWheelState StateOf(PhysicsRing ring) {
    edit::PhysicsWheelState state;
    state.ring = ring;
    const edit::PhysicsReach all{2, 2};
    state.bones = state.bodies = state.joints = state.records = all;
    state.selectable.fill(true);
    return state;
}

/// Every submenu a ring can open, and the ring as a whole, checked item by item.
void CheckItems(const edit::PhysicsWheelRing& ring) {
    for (const edit::PhysicsWheelItem& item : ring.items) {
        // A left-empty direction is dim and names nothing.
        if (item.id == 0 && item.opens == PhysicsSubmenu::None) {
            CHECK_FALSE(item.enabled);
            continue;
        }
        CHECK_FALSE(item.label.empty());
        CHECK(static_cast<u32>(edit::PhysicsWheelCommandOf(item.id)) < static_cast<u32>(C::Count));
    }
}

} // namespace

TEST_CASE("physics wheel: every ring and submenu builds", "[edit][physics][wheel]") {
    for (const PhysicsRing ring : kRings) {
        INFO("ring " << static_cast<int>(ring));
        const edit::PhysicsWheelState state = StateOf(ring);
        const edit::PhysicsWheelRing first = edit::BuildPhysicsRing(state);
        CheckItems(first);
        for (u32 s = 1; s < static_cast<u32>(PhysicsSubmenu::Count); ++s) {
            INFO("submenu " << s);
            const edit::PhysicsWheelRing child = edit::BuildPhysicsSubmenu(static_cast<PhysicsSubmenu>(s), state);
            CHECK_FALSE(child.items.empty());
            CheckItems(child);
        }
        // Every submenu the ring opens is one the wheel can build.
        for (const edit::PhysicsWheelItem& item : first.items)
            if (item.opens != PhysicsSubmenu::None)
                CHECK_FALSE(edit::BuildPhysicsSubmenu(item.opens, state).items.empty());
    }
    // The twenty-two presets are rows, never sectors.
    const edit::PhysicsWheelRing materials =
        edit::BuildPhysicsSubmenu(PhysicsSubmenu::Material, StateOf(PhysicsRing::Body));
    CHECK(materials.sectors == 0);
    CHECK(materials.items.size() == 22);
}

TEST_CASE("physics wheel: Simulate leaves picking and the view live and no Set up verb", "[edit][physics][wheel]") {
    for (const PhysicsRing ring : kRings) {
        INFO("ring " << static_cast<int>(ring));
        edit::PhysicsWheelState state = StateOf(ring);
        state.simulate = true;
        for (const edit::PhysicsWheelItem& item : edit::BuildPhysicsRing(state).items) {
            INFO(item.label);
            const C command = edit::PhysicsWheelCommandOf(item.id);
            if (command == C::Delete || command == C::Play || command == C::AddBody || command == C::OpenSetups ||
                item.opens == PhysicsSubmenu::Body || item.opens == PhysicsSubmenu::Ragdoll)
                CHECK_FALSE(item.enabled);
            if (item.opens == PhysicsSubmenu::Select || command == C::FrameAll)
                CHECK(item.enabled);
        }
    }
    edit::PhysicsWheelState state = StateOf(PhysicsRing::Empty);
    state.simulate = true;
    for (const edit::PhysicsWheelItem& item : edit::BuildPhysicsSubmenu(PhysicsSubmenu::View, state).items)
        if (edit::PhysicsWheelCommandOf(item.id) == C::Simulate)
            CHECK(item.enabled);
}

TEST_CASE("physics wheel: five directions are the same in every ring", "[edit][physics][wheel]") {
    for (const PhysicsRing ring : kRings) {
        INFO("ring " << static_cast<int>(ring));
        const edit::PhysicsWheelRing first = edit::BuildPhysicsRing(StateOf(ring));
        REQUIRE(first.sectors == 8);
        CHECK(first.items[0].enabled);                                            // N, the ring's own verb
        CHECK(first.items[4].opens == PhysicsSubmenu::Pick);                      // S
        CHECK(edit::PhysicsWheelCommandOf(first.items[5].id) == C::List);         // SW
        CHECK(first.items[6].opens == PhysicsSubmenu::Select);                    // W
        CHECK(first.items[7].opens == PhysicsSubmenu::View);                      // NW
    }
    // Each ring's main verb.
    CHECK(edit::BuildPhysicsRing(StateOf(PhysicsRing::Empty)).items[0].opens == PhysicsSubmenu::Ragdoll);
    CHECK(edit::PhysicsWheelCommandOf(edit::BuildPhysicsRing(StateOf(PhysicsRing::Bone)).items[0].id) == C::AddBody);
    CHECK(edit::BuildPhysicsRing(StateOf(PhysicsRing::Body)).items[0].opens == PhysicsSubmenu::Fit);
    CHECK(edit::BuildPhysicsRing(StateOf(PhysicsRing::Joint)).items[0].opens == PhysicsSubmenu::Kind);
    CHECK(edit::PhysicsWheelCommandOf(edit::BuildPhysicsRing(StateOf(PhysicsRing::Test)).items[0].id) == C::Play);
    // R8's: the test's start and drop, its speeds and floor.
    const edit::PhysicsWheelRing test = edit::BuildPhysicsRing(StateOf(PhysicsRing::Test));
    CHECK(test.items[1].opens == PhysicsSubmenu::TestStart);
    CHECK(test.items[3].opens == PhysicsSubmenu::TestDrop);
    edit::PhysicsWheelState clipped = StateOf(PhysicsRing::Test);
    clipped.clips = {{0, "Stand"}, {3, "Death"}};
    const edit::PhysicsWheelRing starts = edit::BuildPhysicsSubmenu(PhysicsSubmenu::TestStart, clipped);
    REQUIRE(starts.items.size() == 4);
    CHECK(starts.items[3].label == "Death");
    CHECK(edit::PhysicsWheelArgOf(starts.items[3].id) == 3);
    // R4's: Body > and Joint > arm the tools; a bone's NE and E add and join.
    const edit::PhysicsWheelRing empty = edit::BuildPhysicsRing(StateOf(PhysicsRing::Empty));
    CHECK(empty.items[1].opens == PhysicsSubmenu::Body);
    CHECK(empty.items[2].opens == PhysicsSubmenu::Joint);
    const edit::PhysicsWheelRing bone = edit::BuildPhysicsRing(StateOf(PhysicsRing::Bone));
    CHECK(bone.items[1].opens == PhysicsSubmenu::BodyAs);
    CHECK(edit::PhysicsWheelCommandOf(bone.items[2].id) == C::Join);
    // R5's: the bone ring's SE is the ragdoll it is added to or taken from.
    CHECK(bone.items[3].opens == PhysicsSubmenu::RagdollPoints);
    edit::PhysicsWheelState none = StateOf(PhysicsRing::Bone);
    const edit::PhysicsWheelRing points = edit::BuildPhysicsSubmenu(PhysicsSubmenu::RagdollPoints, none);
    REQUIRE(points.items.size() == 3);
    CHECK_FALSE(points.items[0].enabled); // no ragdoll to add to
    CHECK(points.items[0].note == "physics.refused.no_ragdoll");
    CHECK(points.items[2].enabled);       // but one to build from these
    none.hasRagdoll = true;
    CHECK(edit::BuildPhysicsSubmenu(PhysicsSubmenu::RagdollPoints, none).items[0].enabled);
    // R6's: a body's shapes, a joint's range and its Pivot & axes.
    edit::PhysicsWheelState body = StateOf(PhysicsRing::Body);
    body.shapes = 1;
    CHECK(edit::BuildPhysicsRing(body).items[1].opens == PhysicsSubmenu::Shape);
    const edit::PhysicsWheelRing shapes = edit::BuildPhysicsSubmenu(PhysicsSubmenu::Shape, body);
    CHECK(shapes.sectors == 6);
    CHECK_FALSE(shapes.items[1].enabled); // a capsule is not changed to a capsule
    CHECK_FALSE(shapes.items.back().enabled); // nor a body's last shape removed
    const edit::PhysicsWheelRing joint = edit::BuildPhysicsRing(StateOf(PhysicsRing::Joint));
    CHECK(joint.items[1].opens == PhysicsSubmenu::Range);
    CHECK(joint.items[2].opens == PhysicsSubmenu::PivotAxes);
    edit::PhysicsWheelState cone = StateOf(PhysicsRing::Joint);
    cone.reframe[static_cast<usize>(edit::JointFrameOp::TurnAboutBone)] = "physics.refused.turn_cone";
    const edit::PhysicsWheelRing axes = edit::BuildPhysicsSubmenu(PhysicsSubmenu::PivotAxes, cone);
    REQUIRE(axes.sectors == 8);
    REQUIRE(axes.items.size() == 11);
    CHECK_FALSE(axes.items[8].enabled);
    CHECK(axes.items[8].note == "physics.refused.turn_cone");
}

TEST_CASE("physics wheel: a refusal says why, and a partial verb says how many", "[edit][physics][wheel]") {
    edit::PhysicsWheelState state = StateOf(PhysicsRing::Bone);
    state.addBody = "physics.refused.bodied";
    state.records = {3, 5};
    const edit::PhysicsWheelRing ring = edit::BuildPhysicsRing(state);
    CHECK_FALSE(ring.items[0].enabled);
    CHECK(ring.items[0].note == "physics.refused.bodied");
    const auto mirror = std::find_if(ring.items.begin(), ring.items.end(), [](const edit::PhysicsWheelItem& item) {
        return edit::PhysicsWheelCommandOf(item.id) == C::Mirror;
    });
    REQUIRE(mirror != ring.items.end());
    CHECK(mirror->enabled);
    CHECK(mirror->note == "physics.wheel.of");
    // Everything it reaches: no note.
    state.records = {5, 5};
    const edit::PhysicsWheelRing whole = edit::BuildPhysicsRing(state);
    for (const edit::PhysicsWheelItem& item : whole.items)
        if (edit::PhysicsWheelCommandOf(item.id) == C::Mirror)
            CHECK(item.note.empty());
    // Nothing it reaches: refused.
    state.records = {0, 5};
    for (const edit::PhysicsWheelItem& item : edit::BuildPhysicsRing(state).items)
        if (edit::PhysicsWheelCommandOf(item.id) == C::Mirror)
            CHECK_FALSE(item.enabled);
}

TEST_CASE("physics wheel: the ring follows the primary, and playing wins", "[edit][physics][wheel]") {
    edit::PhysicsSelection picks;
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Empty);
    CHECK(edit::PhysicsRingOf(picks, true) == PhysicsRing::Test);
    picks.Set({PickKind::Bone, 3});
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Bone);
    picks.Add({PickKind::Joint, 40});
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Joint);
    picks.Add({PickKind::Body, 41});
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Body);
    CHECK(edit::PhysicsRingOf(picks, true) == PhysicsRing::Test);
    picks.Set({PickKind::Rig, 42});
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Body);
    picks.Set({PickKind::Cloth, 43});
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Empty);
}

TEST_CASE("physics wheel: a command and its argument round-trip", "[edit][physics][wheel]") {
    for (u32 c = 0; c < static_cast<u32>(C::Count); ++c)
        for (const u32 arg : {0u, 1u, 21u, 0x00FFFFFFu}) {
            const u32 id = edit::PackPhysicsWheel(static_cast<C>(c), arg);
            CHECK(edit::PhysicsWheelCommandOf(id) == static_cast<C>(c));
            CHECK(edit::PhysicsWheelArgOf(id) == arg);
        }
}

TEST_CASE("physics wheel: Select and View, as the keys run them", "[edit][physics][wheel]") {
    Document document = Humanoid();
    REQUIRE_FALSE(edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
    const Model& model = document.models[0];
    const u32 thigh = model.physics.firstBodyOn(kThighL)->id;
    const u32 shin = model.physics.firstBodyOn(kShinL)->id;
    const auto knee = std::find_if(model.physics.joints.begin(), model.physics.joints.end(),
                                   [&](const PhysicsJoint& joint) { return joint.bodyB == shin; });
    REQUIRE(knee != model.physics.joints.end());

    edit::PhysicsSelection picks;
    using V = edit::PhysicsSelectVerb;
    // Nothing picked: All takes the filter's, None has nothing to do.
    CHECK(edit::SelectedBy(model, picks, edit::kPickBodies, V::All)->size() == model.physics.bodies.size());
    CHECK_FALSE(edit::SelectedBy(model, picks, edit::kPickEverything, V::None));
    CHECK_FALSE(edit::SelectedBy(model, picks, edit::kPickEverything, V::Holding));
    // A joint's bodies.
    picks.Set({PickKind::Joint, knee->id});
    CHECK(*edit::SelectedBy(model, picks, edit::kPickEverything, V::Holding) ==
          std::vector<PhysicsPick>{{PickKind::Body, thigh}});
    CHECK(*edit::SelectedBy(model, picks, edit::kPickEverything, V::Held) ==
          std::vector<PhysicsPick>{{PickKind::Body, shin}});
    CHECK(edit::SelectedBy(model, picks, edit::kPickEverything, V::Both)->size() == 2);
    // Invert through the filter leaves the pick out.
    const auto inverted = edit::SelectedBy(model, picks, edit::kPickJoints, V::Invert);
    REQUIRE(inverted);
    CHECK(inverted->size() == model.physics.joints.size() - 1);
    CHECK(std::find(inverted->begin(), inverted->end(), PhysicsPick{PickKind::Joint, knee->id}) == inverted->end());
    // A body's chain is itself and what hangs from it.
    picks.Set({PickKind::Body, thigh});
    const auto chain = edit::SelectedBy(model, picks, edit::kPickEverything, V::Chain);
    REQUIRE(chain);
    CHECK(std::find(chain->begin(), chain->end(), PhysicsPick{PickKind::Body, shin}) != chain->end());

    // Hide, then Show all; Isolate keeps the pick.
    edit::PhysicsViewOptions view;
    CHECK(edit::ApplyView(model, picks, edit::PhysicsViewVerb::Hide, view));
    CHECK(std::find(view.hidden.begin(), view.hidden.end(), thigh) != view.hidden.end());
    CHECK_FALSE(edit::ApplyView(model, picks, edit::PhysicsViewVerb::Hide, view));
    CHECK(edit::ApplyView(model, picks, edit::PhysicsViewVerb::ShowAll, view));
    CHECK(view.hidden.empty());
    CHECK(edit::ApplyView(model, picks, edit::PhysicsViewVerb::Isolate, view));
    CHECK(view.isolated);
    CHECK(std::find(view.hidden.begin(), view.hidden.end(), thigh) == view.hidden.end());
    CHECK_FALSE(view.hidden.empty());
    CHECK(edit::ApplyView(model, picks, edit::PhysicsViewVerb::ShowAll, view));
    CHECK_FALSE(view.isolated);
    // A force field's pick is a node: Isolate hides the same records with one
    // as without.
    Model withField = model;
    Node field;
    field.name = "Force01";
    field.kind = NodeKind::ForceField;
    field.payload = ForceFieldPayload{};
    withField.nodes.add(std::move(field));
    edit::PhysicsViewOptions plain, fielded;
    CHECK(edit::ApplyView(model, picks, edit::PhysicsViewVerb::Isolate, plain));
    CHECK(edit::ApplyView(withField, picks, edit::PhysicsViewVerb::Isolate, fielded));
    CHECK(fielded.hidden == plain.hidden);
}

TEST_CASE("physics wheel: a field's ring, the Create ring's fields and the Test's world", "[edit][physics][wheel]") {
    edit::PhysicsSelection picks;
    picks.Set({PickKind::Force, 40});
    CHECK(edit::PhysicsRingOf(picks, false) == PhysicsRing::Force);
    CHECK(edit::PhysicsRingOf(picks, true) == PhysicsRing::Test);
    edit::PhysicsWheelState state = StateOf(PhysicsRing::Force);
    state.fieldKind = whiteout::models::wem::ForceKind::Directional;
    state.forceVolume = whiteout::models::wem::ForceVolume::Box;
    const edit::PhysicsWheelRing ring = edit::BuildPhysicsRing(state);
    CHECK(ring.items[0].opens == PhysicsSubmenu::ForceKind);
    CHECK(ring.items[1].opens == PhysicsSubmenu::ForceVolume);
    CHECK(edit::PhysicsWheelCommandOf(ring.items[2].id) == C::Delete);
    // Its kind is checked; each row retypes the picks.
    const edit::PhysicsWheelRing kinds = edit::BuildPhysicsSubmenu(PhysicsSubmenu::ForceKind, state);
    REQUIRE(kinds.items.size() == 4u);
    CHECK(kinds.items[0].check == tools::WheelCheck::On);
    CHECK(edit::PhysicsWheelCommandOf(kinds.items[1].id) == C::SetForceKind);
    // The Create ring's Force: the kinds arm the tool, the volumes follow as rows.
    const edit::PhysicsWheelRing force = edit::BuildPhysicsSubmenu(PhysicsSubmenu::Force, state);
    CHECK(force.sectors == 4);
    CHECK(edit::PhysicsWheelCommandOf(force.items[0].id) == C::ArmForce);
    REQUIRE(force.items.size() == 9u);
    CHECK(force.items[8].check == tools::WheelCheck::On);
    CHECK(edit::PhysicsWheelCommandOf(force.items[8].id) == C::ForceVolume);
    // The Test's world: the wind a switch, a blast now or at every start.
    state.test.wind = true;
    const edit::PhysicsWheelRing world = edit::BuildPhysicsSubmenu(PhysicsSubmenu::TestWorld, state);
    REQUIRE(world.items.size() >= 3u);
    CHECK(edit::PhysicsWheelCommandOf(world.items[0].id) == C::Wind);
    CHECK(world.items[0].check == tools::WheelCheck::On);
    CHECK(edit::PhysicsWheelCommandOf(world.items[1].id) == C::Blast);
    CHECK(edit::PhysicsWheelCommandOf(world.items[2].id) == C::BlastAtStart);
    // Every ring reaches the world and the fields somewhere.
    const auto opens = [](const edit::PhysicsWheelRing& r, PhysicsSubmenu submenu) {
        return std::any_of(r.items.begin(), r.items.end(),
                           [&](const edit::PhysicsWheelItem& item) { return item.opens == submenu; });
    };
    CHECK(opens(edit::BuildPhysicsRing(StateOf(PhysicsRing::Empty)), PhysicsSubmenu::Force));
    CHECK(opens(edit::BuildPhysicsRing(StateOf(PhysicsRing::Test)), PhysicsSubmenu::TestWorld));
}


TEST_CASE("physics wheel: it holds every row the viewport bar lists for it", "[edit][physics][wheel][viewport]") {
    edit::PhysicsWheelState state = StateOf(PhysicsRing::Empty);
    state.showDrivers = false;
    const edit::PhysicsWheelRing view = edit::BuildPhysicsSubmenu(PhysicsSubmenu::View, state);
    const auto find = [&](C command) -> const edit::PhysicsWheelItem* {
        for (const edit::PhysicsWheelItem& item : view.items)
            if (item.id != 0 && edit::PhysicsWheelCommandOf(item.id) == command)
                return &item;
        return nullptr;
    };
    for (const edit::ViewRow row : edit::RowsOf(Workspace::Physics)) {
        if (!edit::InfoOf(row).wheel)
            continue;
        INFO(edit::InfoOf(row).key);
        switch (row) {
        case edit::ViewRow::Joints:
            CHECK(find(C::ShowJoints) != nullptr);
            break;
        case edit::ViewRow::Cloth:
            CHECK(find(C::ShowCloth) != nullptr);
            break;
        case edit::ViewRow::Drivers: {
            const edit::PhysicsWheelItem* item = find(C::ShowDrivers);
            REQUIRE(item != nullptr);
            CHECK(item->check == tools::WheelCheck::Off);
            CHECK(item->sticky);
            break;
        }
        default:
            FAIL("no command on the Physics wheel for this row");
        }
    }
}

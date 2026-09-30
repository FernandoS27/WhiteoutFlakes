// G-SL (EDIT_MODE_PHYSICS_REDESIGN.md §6, plan R2): Select from List's rows --
// the Ragdoll view's nesting, a row's two targets, the search over what a row
// shows, the filters -- and the one list click over physics picks.
#include "edit/list_click.h"
#include "edit/physics_edits.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_list.h"
#include "physics_humanoid.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace physics_fixture;
using edit::PhysicsListRow;
using edit::PhysicsPick;
using PickKind = edit::PhysicsPick::Kind;

namespace {

/// The English catalog's words for what the rows show.
const char* English(const char* key) {
    static const std::map<std::string, std::string> kWords{
        {"physics.joint.spherical", "Ball"},      {"physics.joint.revolute", "Hinge"},
        {"physics.joint.cone_twist", "Cone-twist"}, {"physics.joint.weld", "Weld"},
        {"physics.shape.capsule", "Capsule"},     {"physics.shape.box", "Box"},
        {"physics.state.dynamic", "Dynamic"},     {"physics.start.on_death", "On death"},
        {"physics.list.loose", "Not in a ragdoll"}, {"physics.list.shapes", "%d shapes"},
        {"physics.list.counts", "%d bodies, %d joints"},
    };
    const auto found = kWords.find(key);
    return found != kWords.end() ? found->second.c_str() : key;
}

/// The humanoid as *Ragdoll from rig* makes it; a second body on the chest,
/// a box, in the ragdoll; and a body on the knee marker outside it.
struct Listed {
    Document document = Humanoid();
    u32 chest2 = 0, loose = 0;

    Listed() {
        REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
        PhysicsSet& physics = document.models[0].physics;
        PhysicsBody box = *physics.firstBodyOn(kChest);
        box.id = physics.allocateId();
        box.shapes.front().kind = PhysicsShapeKind::Box;
        box.shapes.front().halfExtents = {4, 4, 4};
        physics.bodies.push_back(box);
        physics.rigs[0].bodies.push_back(box.id);
        chest2 = box.id;
        std::vector<u32> made;
        const std::vector<u32> marker{kMarker};
        flakes::edit::AddBodies(document, 0, marker, &made);
        loose = made.front();
    }
    const Model& Get() const {
        return document.models[0];
    }
    std::vector<PhysicsListRow> Rows(const flakes::edit::PhysicsListFilter& filter = {},
                                     const flakes::edit::PhysicsSelection& picks = {}) const {
        return flakes::edit::BuildPhysicsRows(Get(), flakes::edit::PhysicsListView::Ragdoll, filter, picks, &English);
    }
    u32 Body(u32 node) const {
        return Get().physics.firstBodyOn(node)->id;
    }
};

const PhysicsListRow* RowOf(const std::vector<PhysicsListRow>& rows, u32 body) {
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const PhysicsListRow& row) {
        return row.pick && *row.pick == PhysicsPick{PickKind::Body, body};
    });
    return found == rows.end() ? nullptr : &*found;
}

std::vector<std::string> Names(const std::vector<PhysicsListRow>& rows) {
    std::vector<std::string> out;
    for (const PhysicsListRow& row : rows)
        if (row.kind != PhysicsListRow::Kind::Heading)
            out.push_back(row.name);
    return out;
}

} // namespace

TEST_CASE("the Ragdoll view nests the links by their joints", "[physics_list]") {
    const Listed listed;
    const std::vector<PhysicsListRow> rows = listed.Rows();
    REQUIRE(rows.front().kind == PhysicsListRow::Kind::Heading);
    CHECK(rows.front().pick == PhysicsPick{PickKind::Rig, listed.Get().physics.rigs[0].id});
    CHECK(rows.front().name == "Ragdoll  (On death)");
    // The pelvis heads the tree; the chest hangs from it, the arm from the
    // chest, the forearm from the arm.
    const PhysicsListRow* pelvis = RowOf(rows, listed.Body(kPelvis));
    const PhysicsListRow* chest = RowOf(rows, listed.Body(kChest));
    const PhysicsListRow* arm = RowOf(rows, listed.Body(kUpperArmL));
    const PhysicsListRow* fore = RowOf(rows, listed.Body(kForearmL));
    REQUIRE((pelvis && chest && arm && fore));
    CHECK(pelvis->depth == 1u);
    CHECK(chest->depth == pelvis->depth + 1);
    CHECK(arm->depth == chest->depth + 1);
    CHECK(fore->depth == arm->depth + 1);
    CHECK(chest < arm);
    // A row's two targets: its joint column the joint holding it, the rest
    // of it the body.
    REQUIRE(fore->jointPick.has_value());
    const PhysicsJoint* elbow = listed.Get().physics.joint(fore->jointPick->id);
    REQUIRE(elbow != nullptr);
    CHECK(elbow->bodyB == listed.Body(kForearmL));
    CHECK(elbow->bodyA == listed.Body(kUpperArmL));
    CHECK(fore->pick == PhysicsPick{PickKind::Body, listed.Body(kForearmL)});
    CHECK_FALSE(pelvis->jointPick.has_value());
    // Two bodies on one bone are two rows.
    CHECK(RowOf(rows, listed.chest2) != nullptr);
    CHECK(RowOf(rows, listed.chest2) != chest);
    // The body outside the ragdoll is under its own heading, last.
    const PhysicsListRow* loose = RowOf(rows, listed.loose);
    REQUIRE(loose != nullptr);
    const auto heading = std::find_if(rows.begin(), rows.end(), [](const PhysicsListRow& row) {
        return row.kind == PhysicsListRow::Kind::Heading && row.name == "Not in a ragdoll";
    });
    REQUIRE(heading != rows.end());
    CHECK(&*heading < loose);
    CHECK(rows.back().pick == PhysicsPick{PickKind::Body, listed.loose});
}

TEST_CASE("the search keeps the rows whose words match", "[physics_list]") {
    const Listed listed;
    const auto search = [&](const char* text) {
        flakes::edit::PhysicsListFilter filter;
        filter.search = text;
        return Names(listed.Rows(filter));
    };
    // The knees and the elbows, and the knee marker, a Lower bone Add body hinged.
    std::vector<std::string> hinges = search("hinge");
    std::sort(hinges.begin(), hinges.end());
    CHECK(hinges == std::vector<std::string>{"Ref_Knee", "forearm_L", "forearm_R", "shin_L", "shin_R"});
    std::vector<std::string> left = search("arm_L");
    std::sort(left.begin(), left.end());
    CHECK(left == std::vector<std::string>{"forearm_L", "upperarm_L"});
    CHECK(search("box") == std::vector<std::string>{"chest"});
    CHECK(search("nothing like it").empty());
}

TEST_CASE("the filters keep what touches the selection and drop an emptied heading", "[physics_list]") {
    const Listed listed;
    flakes::edit::PhysicsListFilter filter;
    filter.selectedOnly = true;
    flakes::edit::PhysicsSelection picks;
    picks.Set({PickKind::Body, listed.loose});
    const std::vector<PhysicsListRow> rows = listed.Rows(filter, picks);
    // The ragdoll's heading went with its rows.
    REQUIRE(rows.size() == 2u);
    CHECK(rows[0].kind == PhysicsListRow::Kind::Heading);
    CHECK(rows[0].name == "Not in a ragdoll");
    CHECK(rows[1].pick == PhysicsPick{PickKind::Body, listed.loose});
    // A bone picked touches its body's row.
    picks.Set({PickKind::Bone, kShinL});
    CHECK(Names(listed.Rows(filter, picks)) == std::vector<std::string>{"shin_L"});
    // With bodies off, only the rows a joint holds stay: the roots go.
    flakes::edit::PhysicsListFilter joints;
    joints.bodies = false;
    const std::vector<PhysicsListRow> held = listed.Rows(joints);
    CHECK(RowOf(held, listed.Body(kPelvis)) == nullptr);
    CHECK(RowOf(held, listed.Body(kChest)) != nullptr);
}

TEST_CASE("a list click over physics picks runs the rows as shown", "[physics_list]") {
    const Listed listed;
    const std::vector<PhysicsListRow> rows = listed.Rows();
    std::vector<PhysicsPick> shown;
    for (const PhysicsListRow& row : rows)
        if (row.kind != PhysicsListRow::Kind::Heading && row.pick)
            shown.push_back(*row.pick);
    const PhysicsPick from{PickKind::Body, listed.Body(kChest)};
    const PhysicsPick to{PickKind::Body, listed.Body(kForearmL)};
    const auto at = [&](const PhysicsPick& pick) { return std::find(shown.begin(), shown.end(), pick) - shown.begin(); };
    REQUIRE(at(from) < at(to));
    flakes::edit::PhysicsSelection picks;
    PhysicsPick anchor = flakes::edit::ListClick(picks, PhysicsPick{}, from, false, false, shown);
    anchor = flakes::edit::ListClick(picks, anchor, to, false, true, shown);
    // The run, as the rows stand: chest, then everything between, then the forearm.
    CHECK(picks.items.size() == static_cast<usize>(at(to) - at(from) + 1));
    for (auto k = at(from); k <= at(to); ++k)
        CHECK(picks.Contains(shown[static_cast<usize>(k)]));
    CHECK(*picks.Primary() == to);
    CHECK(anchor == from);
    // Ctrl+Shift adds the next run to what is there.
    const PhysicsPick further{PickKind::Body, listed.loose};
    const usize before = picks.items.size();
    flakes::edit::ListClick(picks, anchor, further, true, true, shown);
    CHECK(picks.items.size() == static_cast<usize>(at(further) - at(from) + 1));
    CHECK(picks.items.size() > before);
    // Ctrl alone toggles one row.
    flakes::edit::ListClick(picks, anchor, from, true, false, shown);
    CHECK_FALSE(picks.Contains(from));
}

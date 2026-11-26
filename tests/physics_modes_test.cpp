// G-M0 (EDIT_MODE_PHYSICS_MODES_PLAN.md §4): what a change of the Physics
// workspace's mode puts down and picks up, and the cloth that entering Cloth
// picks.
#include "edit/edit_session.h"
#include "edit/physics_click.h"
#include "edit/physics_create.h"
#include "edit/physics_handles.h"
#include "edit/physics_modes.h"
#include "edit/physics_problems.h"
#include "physics_humanoid.h"

#include <catch2/catch_test_macros.hpp>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace physics_fixture;
namespace wem = whiteout::models::wem;
using edit::PhysicsMode;
using PickKind = edit::PhysicsPick::Kind;

namespace {

constexpr PhysicsMode kModes[] = {PhysicsMode::Rig, PhysicsMode::Cloth, PhysicsMode::Test, PhysicsMode::Simulate};

wem::Cloth ClothWithId(u32 id) {
    wem::Cloth cloth;
    cloth.id = id;
    return cloth;
}

} // namespace

TEST_CASE("G-M0 a change of mode puts down what the mode it leaves held", "[physics][modes]") {
    for (const PhysicsMode from : kModes)
        for (const PhysicsMode to : kModes) {
            INFO("from " << static_cast<int>(from) << " to " << static_cast<int>(to));
            const edit::ModeChange change = edit::ModeChangeOf(from, to);
            if (from == to) {
                CHECK_FALSE(change.endRun);
                CHECK_FALSE(change.intoSimulate);
                CHECK_FALSE(change.toolDown);
                CHECK_FALSE(change.clothDown);
                CHECK_FALSE(change.pickCloth);
                continue;
            }
            // The Test runs on among Rig, Cloth and Test (§7.3); Simulate
            // stops it either way, as Set up | Simulate did.
            const bool simulate = from == PhysicsMode::Simulate || to == PhysicsMode::Simulate;
            CHECK(change.endRun == simulate);
            CHECK(change.intoSimulate == (to == PhysicsMode::Simulate));
            CHECK(change.toolDown == (from == PhysicsMode::Rig));
            CHECK(change.clothDown == (from == PhysicsMode::Cloth));
            CHECK(change.pickCloth == (to == PhysicsMode::Cloth));
        }
}

TEST_CASE("G-M0 entering Cloth picks the one cloth, unless a cloth or collider is picked", "[physics][modes]") {
    wem::Document document = Humanoid();
    wem::Model& model = document.models[0];
    edit::PhysicsSelection picks;
    // No cloth: nothing.
    CHECK_FALSE(edit::ClothPickOnEntry(model, picks).has_value());
    model.physics.cloths.push_back(ClothWithId(700));
    // One cloth, nothing picked: that one.
    const std::optional<edit::PhysicsPick> one = edit::ClothPickOnEntry(model, picks);
    REQUIRE(one.has_value());
    CHECK(*one == edit::PhysicsPick{PickKind::Cloth, 700});
    // A bone picked is no cloth: the cloth still.
    picks.Set({PickKind::Bone, 0});
    CHECK(edit::ClothPickOnEntry(model, picks).has_value());
    // A collider picked: left as it is.
    picks.Set({PickKind::Collider, 5});
    CHECK_FALSE(edit::ClothPickOnEntry(model, picks).has_value());
    // A cloth picked: left as it is.
    picks.Set({PickKind::Cloth, 700});
    CHECK_FALSE(edit::ClothPickOnEntry(model, picks).has_value());
    // Two cloths: which one is not the mode's to say.
    picks.Clear();
    model.physics.cloths.push_back(ClothWithId(701));
    CHECK_FALSE(edit::ClothPickOnEntry(model, picks).has_value());
}

TEST_CASE("G-M0 every problem kind counts on one mode's button", "[physics][modes][problems]") {
    for (u32 k = 0; k < static_cast<u32>(edit::ProblemKind::Count); ++k) {
        INFO("kind " << k);
        CHECK(edit::AreaOf(static_cast<edit::ProblemKind>(k)) != edit::ProblemArea::Count);
    }
    CHECK(edit::AreaOf(edit::ProblemKind::ClothUnpinned) == edit::ProblemArea::Cloth);
    CHECK(edit::AreaOf(edit::ProblemKind::ColliderInCage) == edit::ProblemArea::Cloth);
    CHECK(edit::AreaOf(edit::ProblemKind::HingeFree) == edit::ProblemArea::Rigid);
    CHECK(edit::AreaOf(edit::ProblemKind::NotBaked) == edit::ProblemArea::Bake);
    std::vector<edit::PhysicsProblem> rows(3);
    rows[0].kind = edit::ProblemKind::ClothUnpinned;
    rows[1].kind = edit::ProblemKind::HingeFree;
    rows[2].kind = edit::ProblemKind::ClothPalette;
    CHECK(edit::CountIn(rows, edit::ProblemArea::Cloth) == 2);
    CHECK(edit::CountIn(rows, edit::ProblemArea::Rigid) == 1);
    CHECK(edit::CountIn(rows, edit::ProblemArea::Bake) == 0);
}

TEST_CASE("G-M1a a click with Body lit drags a handle, makes on a bare bone, else picks", "[physics][modes][click]") {
    using edit::ToolClickKind;
    using edit::PhysicsTool;
    const auto click = [](const edit::ToolClickHits& hits, PhysicsTool tool, bool shift = false, bool ctrl = false,
                          bool drag = false) { return edit::ClickWithTool(hits, tool, shift, ctrl, drag); };
    for (const PhysicsTool tool : {PhysicsTool::Body}) {
        INFO("tool " << static_cast<int>(tool));
        // A handle first, whatever else is under it.
        edit::ToolClickHits handle;
        handle.handle = true;
        handle.bareBone = 3;
        CHECK(click(handle, tool).kind == ToolClickKind::Handle);
        CHECK(click(handle, tool, true).kind == ToolClickKind::Handle);
        // A bare dot makes, even inside a neighbour's body.
        edit::ToolClickHits dot;
        dot.bareBone = 3;
        dot.record = edit::PhysicsPick{PickKind::Body, 40};
        const edit::ToolClick made = click(dot, tool);
        CHECK(made.kind == ToolClickKind::Make);
        CHECK(made.bone == 3);
        // Shift and Ctrl pick the bone, and never make.
        for (const bool shift : {true, false}) {
            const edit::ToolClick picked = click(dot, tool, shift, !shift);
            CHECK(picked.kind == ToolClickKind::Pick);
            CHECK(picked.pick == edit::PhysicsPick{PickKind::Bone, 3});
        }
        // A body, a joint's marker or a field picks.
        edit::ToolClickHits record;
        record.record = edit::PhysicsPick{PickKind::Joint, 9};
        record.skinBone = 5;
        CHECK(click(record, tool).kind == ToolClickKind::Pick);
        CHECK(click(record, tool).pick == edit::PhysicsPick{PickKind::Joint, 9});
        // The skin makes on a bare bone, picks a bodied one's body.
        edit::ToolClickHits skin;
        skin.skinBone = 5;
        CHECK(click(skin, tool).kind == ToolClickKind::Make);
        CHECK(click(skin, tool).bone == 5);
        CHECK(click(skin, tool, true).pick == edit::PhysicsPick{PickKind::Bone, 5});
        skin.skinBody = 77;
        CHECK(click(skin, tool).kind == ToolClickKind::Pick);
        CHECK(click(skin, tool).pick == edit::PhysicsPick{PickKind::Body, 77});
        // Nothing is nothing; a drag from nothing is the marquee.
        CHECK(click({}, tool).kind == ToolClickKind::Nothing);
        CHECK(click({}, tool, false, false, true).kind == ToolClickKind::Marquee);
        // A drag makes from a bare bone or its skin, else is the marquee.
        CHECK(click(dot, tool, false, false, true).kind == ToolClickKind::Make);
        edit::ToolClickHits bareSkin;
        bareSkin.skinBone = 5;
        CHECK(click(bareSkin, tool, false, false, true).kind == ToolClickKind::Make);
        CHECK(click(record, tool, false, false, true).kind == ToolClickKind::Marquee);
        CHECK(click(skin, tool, false, false, true).kind == ToolClickKind::Marquee);
        CHECK(click(dot, tool, true, false, true).kind == ToolClickKind::Marquee);
    }
}

TEST_CASE("G-M1a a click with Joint lit names an end, and a joint's marker picks", "[physics][modes][click]") {
    using edit::ToolClickKind;
    const auto click = [](const edit::ToolClickHits& hits, bool shift = false) {
        return edit::ClickWithTool(hits, edit::PhysicsTool::Joint, shift, false, false);
    };
    edit::ToolClickHits body;
    body.record = edit::PhysicsPick{PickKind::Body, 40};
    CHECK(click(body).kind == ToolClickKind::Make);
    CHECK(click(body).pick == edit::PhysicsPick{PickKind::Body, 40});
    CHECK(click(body, true).kind == ToolClickKind::Pick);
    edit::ToolClickHits dot;
    dot.bareBone = 3;
    dot.record = edit::PhysicsPick{PickKind::Body, 40};
    CHECK(click(dot).pick == edit::PhysicsPick{PickKind::Bone, 3});
    edit::ToolClickHits marker;
    marker.record = edit::PhysicsPick{PickKind::Joint, 9};
    CHECK(click(marker).kind == ToolClickKind::Pick);
    edit::ToolClickHits skin;
    skin.skinBone = 5;
    skin.skinBody = 77;
    CHECK(click(skin).pick == edit::PhysicsPick{PickKind::Body, 77});
    CHECK(click({}).kind == ToolClickKind::Nothing);
}

TEST_CASE("G-M1a a click with Field lit places it, but on a field or a joint's marker", "[physics][modes][click]") {
    using edit::ToolClickKind;
    const auto click = [](const edit::ToolClickHits& hits, bool shift = false, bool drag = false) {
        return edit::ClickWithTool(hits, edit::PhysicsTool::Field, shift, false, drag);
    };
    // On a body: at its bone, where a blast at the chest is wanted.
    edit::ToolClickHits body;
    body.record = edit::PhysicsPick{PickKind::Body, 40};
    body.recordBone = 7;
    CHECK(click(body).kind == ToolClickKind::Make);
    CHECK(click(body).bone == 7);
    CHECK(click(body, true).kind == ToolClickKind::Pick);
    // On a field or a joint's marker: picks it.
    edit::ToolClickHits field;
    field.record = edit::PhysicsPick{PickKind::Force, 12};
    CHECK(click(field).kind == ToolClickKind::Pick);
    edit::ToolClickHits marker;
    marker.record = edit::PhysicsPick{PickKind::Joint, 9};
    CHECK(click(marker).kind == ToolClickKind::Pick);
    // On nothing: at the form's bone or the model's middle, and a drag draws it.
    CHECK(click({}).kind == ToolClickKind::Make);
    CHECK(click({}).bone == whiteout::models::wem::kInvalidNode);
    CHECK(click({}, false, true).kind == ToolClickKind::Make);
    CHECK(click(body, true, true).kind == ToolClickKind::Marquee);
}

TEST_CASE("G-M1d every handle of a picked body and of its holder is hit at its own point", "[physics][modes][handles]") {
    // The shin and the knee that holds it, on the humanoid seen from its side:
    // the screen is the model's X-Z plane, a unit a pixel.
    edit::EditSession session{Humanoid(), wem::ProfileId::Wc3Reforged};
    edit::PhysicsCreateForm form;
    for (const u32 bone : {kThighL, kShinL})
        REQUIRE(session.Commit(
            edit::AddBody(session.Document(), 0, bone, wem::PhysicsShapeKind::Capsule, form, false, nullptr)));
    const wem::Model& model = session.Document().models[0];
    const wem::PhysicsBody& shin = *model.physics.firstBodyOn(kShinL);
    const std::vector<u32> above = edit::JointsAbove(model.physics, shin.id);
    REQUIRE(above.size() == 1);
    const wem::PhysicsJoint& knee = *model.physics.joint(above.front());
    const wem::PhysicsBody& thigh = *model.physics.body(knee.bodyA);
    const std::vector<edit::ShapeHandleSpot> shapes =
        edit::ShapeHandleSpots(shin.shapes[0], edit::RestFrame(model.nodes, kShinL), 1.0f, Vector3f{0, 1, 0});
    // A primary joint's range is drawn 60 pixels across.
    const std::vector<edit::LimitHandleSpot> limits =
        edit::LimitHandleSpots(knee, knee.frameA * edit::RestFrame(model.nodes, thigh.node), 60.0f);
    REQUIRE(shapes.size() == 3);
    REQUIRE_FALSE(limits.empty());
    std::vector<Vector2f> onShapes, onLimits;
    for (const edit::ShapeHandleSpot& spot : shapes)
        onShapes.push_back({spot.at.x, -spot.at.z});
    for (const edit::LimitHandleSpot& spot : limits)
        onLimits.push_back({spot.at.x, -spot.at.z});
    constexpr f32 kReach = 10.0f;
    for (usize i = 0; i < onShapes.size(); ++i) {
        INFO("shape handle " << i);
        const edit::HandleHit hit = edit::HandleAt(onShapes, onLimits, onShapes[i], kReach);
        CHECK(hit.of == edit::HandleHit::Of::Shape);
        CHECK(hit.index == static_cast<i32>(i));
    }
    for (usize i = 0; i < onLimits.size(); ++i) {
        INFO("limit handle " << i);
        const edit::HandleHit hit = edit::HandleAt(onShapes, onLimits, onLimits[i], kReach);
        CHECK(hit.of == edit::HandleHit::Of::Limit);
        CHECK(hit.index == static_cast<i32>(i));
    }
    // One rule over both kinds: a limit handle three pixels from a shape's is
    // still its own where it stands, and the shape's is its own there.
    const std::vector<Vector2f> crowded{{onShapes[0].x + 3.0f, onShapes[0].y}};
    CHECK(edit::HandleAt(onShapes, crowded, crowded[0], kReach).of == edit::HandleHit::Of::Limit);
    CHECK(edit::HandleAt(onShapes, crowded, onShapes[0], kReach).of == edit::HandleHit::Of::Shape);
    // Out of reach of every handle: none.
    CHECK(edit::HandleAt(onShapes, onLimits, {1.0e4f, 1.0e4f}, kReach).of == edit::HandleHit::Of::None);
}

TEST_CASE("G-M3a Cloth opens on Faces with no cloth, Feel on one from the file, else where it was", "[physics][modes][cloth]") {
    wem::Document document = Humanoid();
    wem::Model& model = document.models[0];
    using edit::ClothStep;
    CHECK(edit::StepOnEntry(model, nullptr, ClothStep::Hang) == ClothStep::Faces);
    model.physics.cloths.push_back(ClothWithId(700));
    wem::Cloth& cloth = model.physics.cloths.back();
    // No recipe: a cloth that came with the file.
    CHECK(edit::StepOnEntry(model, &cloth, ClothStep::Hang) == ClothStep::Feel);
    cloth.recipe = wem::ClothRecipe{};
    CHECK(edit::StepOnEntry(model, &cloth, std::nullopt) == ClothStep::Feel);
    CHECK(edit::StepOnEntry(model, &cloth, ClothStep::Collide) == ClothStep::Collide);
}

TEST_CASE("G-M3a in Cloth a cloth and a collider pick whatever the filter", "[physics][modes][cloth]") {
    using edit::PhysicsMode;
    for (const u8 filter : {u8(edit::kPickBones), u8(edit::kPickBodies), u8(edit::kPickJoints), u8(edit::kPickEverything)})
        for (const PickKind kind : {PickKind::Cloth, PickKind::Collider}) {
            INFO("filter " << int(filter));
            CHECK(edit::PassesIn(PhysicsMode::Cloth, filter, kind));
            for (const PhysicsMode other : {PhysicsMode::Rig, PhysicsMode::Test, PhysicsMode::Simulate})
                CHECK(edit::PassesIn(other, filter, kind) == (filter == edit::kPickEverything));
        }
    // A body keeps the filter in Cloth.
    CHECK_FALSE(edit::PassesIn(PhysicsMode::Cloth, edit::kPickBones, PickKind::Body));
}

TEST_CASE("G-M3a Faces opens on the picked cloth's faces when it was made here", "[physics][modes][cloth]") {
    wem::Model model;
    wem::Cloth made;
    made.id = 7;
    made.recipe.emplace();
    wem::Cloth shipped;
    shipped.id = 8;
    model.physics.cloths = {made, shipped};
    edit::PhysicsSelection picks;
    // Nothing picked: a new cloth's faces.
    CHECK(edit::ClothFacesOnOpen(model, picks) == 0u);
    // W8: the cloth picked, its faces to change.
    picks.Set({PickKind::Cloth, 7});
    CHECK(edit::ClothFacesOnOpen(model, picks) == 7u);
    // One from the file has no faces to give back; a collider is no cloth.
    picks.Set({PickKind::Cloth, 8});
    CHECK(edit::ClothFacesOnOpen(model, picks) == 0u);
    picks.Set({PickKind::Collider, 7});
    CHECK(edit::ClothFacesOnOpen(model, picks) == 0u);
}

TEST_CASE("G-M3a Cloth's left button is one thing at a time: P, then C, fits a collider", "[physics][modes][cloth]") {
    using edit::ClothClick;
    using Brush = edit::PhysicsViewOptions::Brush;
    edit::PhysicsViewOptions view;
    // W3: P paints a row of pins, then C fits colliders on a click.
    edit::ArmClothClick(view, ClothClick::PinBrush);
    CHECK(view.brush == Brush::Pin);
    edit::ArmClothClick(view, ClothClick::FitOnClick);
    CHECK(view.brush == Brush::None);
    CHECK(view.fitOnClick);
    CHECK_FALSE(view.fromBodies);
    // And back: a brush puts Fit on click down; From bodies puts the brush down.
    edit::ArmClothClick(view, ClothClick::FreeBrush);
    CHECK(view.brush == Brush::Free);
    CHECK_FALSE(view.fitOnClick);
    edit::ArmClothClick(view, ClothClick::FromBodies);
    CHECK(view.brush == Brush::None);
    CHECK((view.fromBodies && !view.fitOnClick));
    edit::ArmClothClick(view, ClothClick::None);
    CHECK((view.brush == Brush::None && !view.fitOnClick && !view.fromBodies));
}

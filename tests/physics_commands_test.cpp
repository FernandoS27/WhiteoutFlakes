// ============================================================================
// Physics as commands (MCP_NEXT_PLAN.md 4.2, 4.5): a ragdoll built, reshaped,
// tuned and taken apart by the registry, each call one undo step; a body
// stated by hand landing to the number; the user's Symmetric mirroring an
// agent's edit only when the call asks; pins by height on exactly the cage's
// top row; a force field's life; and the Test run headless. Headless: sessions
// over the synthetic humanoid.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/euler.h"
#include "edit/physics_test.h"
#include "edit/physics_tune.h"
#include "mcp/command_batch.h"

#include "physics_humanoid.h"
#include "physics_warrior.h"

#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession Humanoid() {
    return edit::EditSession(physics_fixture::Humanoid(), wem::ProfileId::Wc3Reforged);
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    INFO(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args) {
    commands::CommandResult r = Call(session, command, args);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

/// One call, then: one Undo puts the bytes back exactly, and Redo again.
commands::CommandResult UndoesWhole(edit::EditSession& session, const char* command, const std::string& args) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Ok(session, command, args);
    INFO(r.text);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    return r;
}

const wem::PhysicsSet& Physics(const edit::EditSession& session) {
    return session.Document().models[session.ModelIndex()].physics;
}

/// The id of the body on @p node, 0 for none.
u32 BodyOn(const edit::EditSession& session, u32 node) {
    const wem::PhysicsBody* body = Physics(session).firstBodyOn(node);
    return body ? body->id : 0;
}

std::string Id(u32 id) {
    return std::to_string(id);
}

/// One call that may find nothing to do; when it changed anything, one Undo
/// puts it all back.
void AtMostOneStep(edit::EditSession& session, const char* command, const std::string& args) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    Ok(session, command, args);
    if (wem::ReflectBytes(session.Document()) == before)
        return;
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
}

} // namespace

TEST_CASE("A ragdoll built, reshaped, tuned and taken apart, each call one step", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    const commands::CommandResult built = UndoesWhole(session, "physics_rig_from_rig", "{}");
    CHECK(built.data.arrayOf("made").size() > 10);
    REQUIRE(built.data.find("problems") != nullptr);
    REQUIRE(!Physics(session).rigs.empty());
    const u32 rig = Physics(session).rigs.front().id;
    const u32 chest = BodyOn(session, physics_fixture::kChest);
    REQUIRE(chest != 0);

    UndoesWhole(session, "physics_body_shape_change", R"({"body":)" + Id(chest) + R"(,"shape":0,"kind":"box"})");
    CHECK(Physics(session).body(chest)->shapes[0].kind == wem::PhysicsShapeKind::Box);
    UndoesWhole(session, "physics_body_state", R"({"bones":["head"],"state":"follows"})");
    UndoesWhole(session, "physics_body_material",
                R"({"bones":["chest"],"material":")" + std::string(wem::Sc2PhysicsMaterials()[1].name) + R"("})");
    UndoesWhole(session, "physics_body_scale", R"({"bodies":[)" + Id(chest) + R"(],"factor":1.1})");
    UndoesWhole(session, "physics_joint_retype", R"({"bones":["forearm_L"],"kind":"spherical"})");
    UndoesWhole(session, "physics_joint_range", R"({"bones":["upperarm_L"],"preset":"stiff"})");
    UndoesWhole(session, "physics_joint_frame", R"({"bones":["upperarm_L"],"frame_op":"flip"})");
    UndoesWhole(session, "physics_joint_collide", R"({"bones":["upperarm_L"],"collide":true})");
    UndoesWhole(session, "physics_lock", R"({"bones":["head"]})");
    UndoesWhole(session, "physics_body_refit", R"({"bones":["head"]})");
    const commands::CommandResult plan = Ok(session, "physics_rig_plan", R"({"rig":)" + Id(rig) + "}");
    CHECK(plan.text.find("nothing was changed") != std::string::npos);
    Ok(session, "physics_rig_balance_masses", R"({"rigs":[)" + Id(rig) + "]}");
    UndoesWhole(session, "physics_remove", R"({"bones":["head"]})");
    CHECK(BodyOn(session, physics_fixture::kHead) == 0);

    // A body keeps its last shape, and the call says what to do instead.
    const u32 thigh = BodyOn(session, physics_fixture::kThighL);
    const commands::CommandResult last =
        Call(session, "physics_body_shape_remove", R"({"body":)" + Id(thigh) + R"(,"shape":0})");
    CHECK_FALSE(last.ok);
    CHECK(last.error.find("physics_remove") != std::string::npos);
    CHECK_FALSE(Call(session, "physics_rig_fix", R"({"problem":9999})").ok);
    UndoesWhole(session, "physics_rig_delete", R"({"rig":)" + Id(rig) + "}");
    CHECK(Physics(session).rigs.empty());
}

TEST_CASE("A body stated by hand lands to the number", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    UndoesWhole(session, "physics_body_add",
                R"({"bones":["sword"],"from":"stated","join":false,
                    "stated":{"kind":"capsule","radius":1.5,"length":40,"translate":[20,0,0],"rotate":[0,90,0]}})");
    const u32 id = BodyOn(session, physics_fixture::kSword);
    REQUIRE(id != 0);
    const wem::PhysicsShape& shape = Physics(session).body(id)->shapes.at(0);
    CHECK(shape.kind == wem::PhysicsShapeKind::Capsule);
    CHECK(shape.radius == 1.5f);
    CHECK(shape.length == 40.0f);
    wem::Transform frame;
    frame.translation = Vector3f{20, 0, 0};
    frame.rotation = edit::QuaternionFromEulerDeg(Vector3f{0, 90, 0});
    const Matrix44f expected = wem::ToMatrix(frame);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK(shape.transform.data[r][c] == Catch::Approx(expected.data[r][c]).margin(1e-5));
}

TEST_CASE("The user's Symmetric mirrors an agent's edit only when the call asks", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    session.SetPhysicsCommit(&edit::SymmetricCommit);
    session.PhysicsView().symmetric = true;
    Ok(session, "physics_body_add", R"({"bones":["upperarm_L"],"join":false})");
    CHECK(BodyOn(session, physics_fixture::kUpperArmL) != 0);
    CHECK(BodyOn(session, physics_fixture::kUpperArmR) == 0);
    CHECK(session.PhysicsView().symmetric);
    const commands::CommandResult both =
        Ok(session, "physics_body_add", R"({"bones":["forearm_L"],"join":false,"symmetric":true})");
    CHECK(BodyOn(session, physics_fixture::kForearmL) != 0);
    CHECK(BodyOn(session, physics_fixture::kForearmR) != 0);
    CHECK(both.data.arrayOf("made").size() == 2);
}

namespace {

/// A spine and a cape behind it, 7 columns by 9 rows from z 45 down, its own
/// section: what *Make cloth* makes a cage of.
wem::Document Caped() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    wem::Node root;
    root.name = "Root";
    root.kind = wem::NodeKind::Bone;
    const u32 spine = [&] {
        model.nodes.add(root);
        wem::Node made;
        made.name = "Spine";
        made.kind = wem::NodeKind::Bone;
        made.parent = 0;
        made.pivot = Vector3f{0, 0, 10};
        made.local.translation = made.pivot;
        return model.nodes.add(made);
    }();
    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{"Body"});
    const u32 cape = builder.addSection(wem::MeshSection{"Cape"});
    for (u32 k = 0; k < 3; ++k)
        builder.addInfluence(builder.addVertex(Vector3f{static_cast<f32>(k), 0, 0}), spine, 1.0f);
    builder.addTriangle(geom::VertexId(0), geom::VertexId(1), geom::VertexId(2), 0);
    constexpr u32 kColumns = 7, kRows = 9;
    const u32 first = builder.vertexCount();
    for (u32 row = 0; row < kRows; ++row)
        for (u32 column = 0; column < kColumns; ++column)
            builder.addInfluence(builder.addVertex(Vector3f{-7.0f, -15.0f + 5.0f * static_cast<f32>(column),
                                                            45.0f - 5.0f * static_cast<f32>(row)}),
                                 spine, 1.0f);
    for (u32 row = 0; row + 1 < kRows; ++row)
        for (u32 column = 0; column + 1 < kColumns; ++column) {
            const u32 a = first + row * kColumns + column;
            builder.addTriangle(geom::VertexId(a), geom::VertexId(a + kColumns), geom::VertexId(a + 1), cape);
            builder.addTriangle(geom::VertexId(a + 1), geom::VertexId(a + kColumns), geom::VertexId(a + kColumns + 1),
                                cape);
        }
    model.meshes.push_back(builder.build().mesh);
    return document;
}

} // namespace

TEST_CASE("Pins by height pin exactly the cage's top row, and touch no other", "[mcp][physics]") {
    edit::EditSession session(Caped(), wem::ProfileId::Wc3Reforged);
    const std::string mesh = session.Handles().HandleOf(edit::HandleKind::Mesh, 0);
    const commands::CommandResult made =
        UndoesWhole(session, "physics_cloth_make", R"({"mesh":")" + mesh + R"(","section":1})");
    REQUIRE(Physics(session).cloths.size() == 1);
    const wem::Cloth cloth = Physics(session).cloths.front();
    const auto pins = [&] {
        const wem::Mesh& cage = session.Document().models[0].meshes.at(cloth.cage.mesh);
        const auto layer = cage.attributes.get<const u8>(geom::names::kClothMovable, geom::Domain::Vertex);
        return std::vector<u8>(layer.begin(), layer.end());
    };
    // Free first, so the pins the cloth was made with do not hide ours.
    Ok(session, "physics_cloth_pins", R"({"cloth":)" + Id(cloth.id) + R"(,"above":0,"free":true})");
    const std::vector<u8> before = pins();
    UndoesWhole(session, "physics_cloth_pins", R"({"cloth":)" + Id(cloth.id) + R"(,"above":0.95})");
    const std::vector<u8> movable = pins();
    const wem::Model& model = session.Document().models[0];
    const wem::Mesh& cage = model.meshes.at(cloth.cage.mesh);
    const auto positions = cage.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const std::vector<u8> inCage = edit::CageVertices(model, cloth);
    REQUIRE(movable.size() == before.size());
    for (u32 v = 0; v < before.size() && v < inCage.size(); ++v)
        if (inCage[v])
            CHECK(before[v] == 1);
    f32 top = -1e30f;
    for (u32 v = 0; v < inCage.size(); ++v)
        if (inCage[v])
            top = (std::max)(top, positions[v].z);
    u32 pinned = 0;
    for (u32 v = 0; v < inCage.size(); ++v) {
        if (!inCage[v])
            continue;
        INFO("vertex " << v << " at z " << positions[v].z);
        const bool atTop = positions[v].z >= top - 1e-3f;
        CHECK((movable[v] == 0) == atTop);
        pinned += atTop ? 1u : 0u;
    }
    CHECK(pinned == 7u);
}

TEST_CASE("A force field added, set and removed, each one step", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    const commands::CommandResult added = UndoesWhole(
        session, "physics_force_add", R"({"kind":"radial","volume":"sphere","strength_g":2,"translate":[0,0,50]})");
    const std::string node = added.data.stringOf("node");
    REQUIRE(!node.empty());
    UndoesWhole(session, "physics_force_set", R"({"node":")" + node + R"(","fields":{"strength":5,"unbounded":true}})");
    UndoesWhole(session, "physics_force_remove", R"({"node":")" + node + R"("})");
}

TEST_CASE("physics_query reads the records and what they derive; validate checks a target", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    Ok(session, "physics_rig_from_rig", "{}");
    const commands::CommandResult bodies = Ok(session, "physics_query", R"({"what":"bodies"})");
    const json::Value& items = bodies.data.arrayOf("items");
    REQUIRE(items.size() == Physics(session).bodies.size());
    f64 shares = 0.0;
    for (usize i = 0; i < items.size(); ++i) {
        const json::Value& body = items.at(i);
        INFO(json::Write(body));
        CHECK(body.numberOf("mass") > 0.0);
        CHECK(body.numberOf("volume") > 0.0);
        CHECK(!body.stringOf("bone").empty());
        CHECK(body.numberOf("skin_inside", -1) >= 0.0);
        CHECK(body.numberOf("skin_inside", 2) <= 1.0);
        shares += body.numberOf("mass_share");
    }
    CHECK(shares == Catch::Approx(1.0).margin(1e-4));
    const commands::CommandResult joints = Ok(session, "physics_query", R"({"what":"joints","bones":["upperarm_L"]})");
    REQUIRE(joints.data.arrayOf("items").size() >= 1);
    CHECK(joints.data.arrayOf("items").at(0).find("swing_deg") != nullptr);
    CHECK(joints.data.arrayOf("degrees").size() >= 1);
    CHECK(Ok(session, "physics_query", R"({"what":"presets"})").data.arrayOf("materials").size() == 22);
    Ok(session, "physics_query", R"({"what":"problems"})");
    const commands::CommandResult checked = Ok(session, "validate_physics", R"({"target":"sc2"})");
    CHECK(checked.data.stringOf("target") == "sc2");
    CHECK(checked.data.find("ok") != nullptr);
}

TEST_CASE("physics_sim_bake runs only from its tool, and bakes as one step", "[mcp][physics]") {
    physics_fixture::Warrior warrior = physics_fixture::MakeWarrior();
    edit::EditSession session(std::move(warrior.document), wem::ProfileId::Wc3Reforged);
    const commands::CommandSpec* bake = commands::Registry().Get("physics_sim_bake");
    REQUIRE(bake != nullptr);
    json::ParseResult args = json::Parse(R"({"clips":["Death"]})");
    REQUIRE(args.ok());
    const commands::CommandResult refused = mcp::RunGrouped(session, *bake, *args.value, "MCP: bake");
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.find("runs as a job") != std::string::npos);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult baked =
        mcp::RunGrouped(session, *bake, *args.value, "MCP: physics_sim bake", nullptr, /*curated=*/true);
    INFO(baked.error << baked.text);
    REQUIRE(baked.ok);
    CHECK(baked.data.numberOf("clips") == 1.0);
    CHECK(wem::ReflectBytes(session.Document()) != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    UndoesWhole(session, "physics_sim_unbake", R"({"clip":"Death"})");
}

TEST_CASE("MeasureTest agrees with the ragdoll gate's Drop", "[mcp][physics]") {
    // physics_ragdoll_test's bounds, as shares of the figure's height: under
    // 0.9 apart on landing, 0.05 at rest, still for the last second.
    wem::Document document = physics_fixture::Humanoid();
    REQUIRE_FALSE(edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
    const edit::TestMeasure m = edit::MeasureTest(document, 0, edit::PhysicsTestOptions{}, 8.0f);
    if (!m.solver)
        return;
    REQUIRE(m.moved);
    CHECK(m.finite);
    CHECK(m.worstGap * m.height < 0.9f);
    CHECK(m.restGap * m.height < 0.05f);
    REQUIRE(m.settledAt.has_value());
    CHECK(*m.settledAt < 7.0f);
    CHECK(m.belowFloor.empty());
}

TEST_CASE("Every physics op runs through the registry as one undo step", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    UndoesWhole(session, "physics_rig_build", R"({"name":"Built","recipe":{"torso":"box"}})");
    REQUIRE(Physics(session).rigs.size() == 1);
    const u32 rig = Physics(session).rigs.front().id;
    const std::string onRig = R"({"rig":)" + Id(rig);
    UndoesWhole(session, "physics_rig_update", onRig + R"(,"recipe":{"head":"box"}})");
    UndoesWhole(session, "physics_rig_remove", onRig + R"(,"bones":["forearm_L"]})");
    UndoesWhole(session, "physics_rig_add", onRig + R"(,"bones":["forearm_L"]})");
    const u32 chest = BodyOn(session, physics_fixture::kChest);
    REQUIRE(chest != 0);
    Ok(session, "physics_body_scale", R"({"bodies":[)" + Id(chest) + R"(],"factor":1.3})");
    UndoesWhole(session, "physics_lock", R"({"bodies":[)" + Id(chest) + R"(],"locked":false})");
    UndoesWhole(session, "physics_rig_refit_all", onRig + "}");
    UndoesWhole(session, "physics_body_shape_add", R"({"body":)" + Id(chest) + R"(,"kind":"sphere"})");
    UndoesWhole(session, "physics_body_fit_bone_length", R"({"bones":["upperarm_L"]})");
    UndoesWhole(session, "physics_body_fit_points",
                R"({"bones":["forearm_L"],"points":[[0,28,74],[0,42,78],[1,35,76],[-1,35,77]]})");
    UndoesWhole(session, "physics_body_shape_change", R"({"body":)" + Id(chest) + R"(,"shape":0,"kind":"convexHull"})");
    UndoesWhole(session, "physics_body_hull_add", R"({"body":)" + Id(chest) + R"(,"shape":0,"points":[[0,0,95]]})");
    UndoesWhole(session, "physics_body_hull_remove", R"({"body":)" + Id(chest) + R"(,"shape":0,"point":0})");
    const u32 upperarm = BodyOn(session, physics_fixture::kUpperArmL);
    UndoesWhole(session, "physics_body_cloth_collider", R"({"body":)" + Id(upperarm) + R"(,"shape":0,"on":true})");
    UndoesWhole(session, "physics_mirror", R"({"bones":["upperarm_L"]})");
    UndoesWhole(session, "physics_joint_frame",
                R"({"joint":)" + Id(Physics(session).joints.front().id) + R"(,"in_holder":{"translate":[0,0,1]}})");
    AtMostOneStep(session, "physics_rig_clear_overlaps", R"({"rigs":[)" + Id(rig) + "]}");
    UndoesWhole(session, "physics_rig_setup", R"({"bones":["sword"],"kind":"debris"})");
    UndoesWhole(session, "physics_joint_chain", R"({"bones":["pelvis","head"]})");
    UndoesWhole(session, "physics_rig_grow", onRig + R"(,"bones":["Ref_Knee"]})");
    UndoesWhole(session, "physics_cloth_collider_add", R"({"bones":["thigh_L","thigh_R"]})");
    UndoesWhole(session, "physics_cloth_collider_add",
                R"({"bones":["shin_L"],"collider":{"radius":4,"length":6,"translate":[0,0,-5]}})");
    const commands::CommandResult problems = Ok(session, "physics_query", R"({"what":"problems"})");
    const json::Value& rows = problems.data.arrayOf("items");
    for (usize i = 0; i < rows.size(); ++i) {
        const std::string fix = rows.at(i).stringOf("fix");
        if (fix == "none" || fix == "bake" || fix == "rebake")
            continue;
        UndoesWhole(session, "physics_rig_fix", R"({"problem":)" + std::to_string(i) + "}");
        break;
    }
    UndoesWhole(session, "physics_rig_delete", onRig + "}");

    // A rig from a Ragdoll stage's chain.
    wem::Document staged = physics_fixture::Humanoid();
    wem::PoseStage stage;
    stage.id = 1;
    stage.name = "Tail";
    stage.kind = wem::StageKind::Ragdoll;
    stage.driven = {physics_fixture::kSpine, physics_fixture::kChest};
    staged.models[0].poseStages.push_back(stage);
    edit::EditSession fromStage(std::move(staged), wem::ProfileId::Wc3Reforged);
    UndoesWhole(fromStage, "physics_rig_from_stage", R"({"stage":0})");

    // A cloth made, remade and deleted.
    edit::EditSession caped(Caped(), wem::ProfileId::Wc3Reforged);
    const std::string mesh = caped.Handles().HandleOf(edit::HandleKind::Mesh, 0);
    UndoesWhole(caped, "physics_cloth_make", R"({"mesh":")" + mesh + R"(","section":1})");
    REQUIRE(Physics(caped).cloths.size() == 1);
    UndoesWhole(caped, "physics_cloth_remake",
                R"({"cloth":)" + Id(Physics(caped).cloths.front().id) + R"(,"recipe":{"reach":0.5}})");
    REQUIRE(Physics(caped).cloths.size() == 1);
    UndoesWhole(caped, "physics_cloth_delete", R"({"cloth":)" + Id(Physics(caped).cloths.front().id) + "}");

    // The warrior's clips: ranges from them, and what the bake plays.
    physics_fixture::Warrior warrior = physics_fixture::MakeWarrior();
    const std::string rigs = R"("rigs":[)" + Id(warrior.rig) + "]";
    edit::EditSession sim(std::move(warrior.document), wem::ProfileId::Wc3Reforged);
    UndoesWhole(sim, "physics_joint_from_animation", R"({"bones":["upperarm_R"],"margin_deg":20})");
    UndoesWhole(sim, "physics_sim_switch", R"({"clip":"Walk","ms":200,"verb":"on",)" + rigs + "}");
    UndoesWhole(sim, "physics_sim_settings", R"({"clip":"Walk","fields":{"preheat":4}})");
    UndoesWhole(sim, "physics_sim_apply_settings", R"({"from":"Walk","to":["Attack"]})");
    UndoesWhole(sim, "physics_force_world", R"({"clip":"Attack","force":"blast","ms":300})");
    UndoesWhole(sim, "physics_sim_spans_remove", R"({"clip":"Death","spans":[{"row":"world","record":0}]})");
    const std::string node = Ok(sim, "physics_force_add", R"({"kind":"directional","volume":"box"})").data.stringOf("node");
    UndoesWhole(sim, "physics_sim_whole_clips",
                R"({"switches":[{"clip":"Stand","on":false}],"force_fields":[")" + node + R"("]})");
    UndoesWhole(sim, "physics_force_spans",
                R"({"node":")" + node + R"(","clip":"Walk","verb":"pulse","ms":100,"end_ms":400})");
}

TEST_CASE("physics_sim_test runs the Test headless and measures it", "[mcp][physics]") {
    edit::EditSession session = Humanoid();
    Ok(session, "physics_rig_from_rig", "{}");
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult test = Ok(session, "physics_sim_test", R"({"seconds":4})");
    INFO(test.text);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    if (!test.data.boolOf("solver")) {
        CHECK(test.text.find("no rigid-body solver") != std::string::npos);
        return;
    }
    CHECK(test.data.boolOf("moved"));
    CHECK(test.data.boolOf("finite"));
    CHECK(test.data.numberOf("seconds") > 3.9);
    CHECK(test.data.arrayOf("below_floor").size() == 0);
    // The joints hold the figure together: under a tenth of its height apart.
    CHECK(test.data.numberOf("worst_gap") < 0.1);
}

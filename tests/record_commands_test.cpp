// ============================================================================
// record_get and record_set (MCP_NEXT_PLAN.md 3.2-3.4): every kind of record
// written as one undo step through its workspace's edit and read back; an
// effect's gizmo field through the edit effect_set makes, a keyed one refused;
// what another verb owns refused with that verb named; angles in degrees; and
// scene_query listing stages. Headless: sessions over new documents.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/model_create.h"
#include "edit/pose_stage_edits.h"
#include "mcp/command_batch.h"

#include "edit/physics_edits.h"
#include "physics_humanoid.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Reforged;
    spec.name = "records";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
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

/// One record_set, then: one Undo puts the bytes back exactly, and Redo again.
commands::CommandResult UndoesWhole(edit::EditSession& session, const std::string& args) {
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Ok(session, "record_set", args);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    return r;
}

json::Value Read(edit::EditSession& session, const std::string& record, const std::string& fields = "") {
    const commands::CommandResult r =
        Ok(session, "record_get",
           "{\"record\":" + record + (fields.empty() ? std::string() : ",\"fields\":" + fields) + "}");
    const json::Value* value = r.data.find("value");
    REQUIRE(value != nullptr);
    return *value;
}

const json::Value& At(const json::Value& value, const char* key) {
    const json::Value* found = value.find(key);
    REQUIRE(found != nullptr);
    return *found;
}

} // namespace

TEST_CASE("record_set: a node's emitter, its gizmo field through effect_set's edit", "[mcp][record]") {
    edit::EditSession session = NewSession();
    const std::string handle =
        Ok(session, "node_add", R"({"kind":"particle_emitter_2","name":"Glow"})").data.stringOf("handle");
    const std::string record = R"({"kind":"node","node":")" + handle + R"("})";
    UndoesWhole(session, R"({"record":)" + record + R"(,"fields":{"wc3Particle2":{"speed":123,"rows":4}}})");
    const json::Value read = Read(session, record, R"(["wc3Particle2.speed","wc3Particle2.rows","name"])");
    CHECK(At(read, "wc3Particle2.speed").asNumber() == 123.0);
    CHECK(At(read, "wc3Particle2.rows").asNumber() == 4.0);
    CHECK(At(read, "name").asString() == "Glow");
    // The field's range is effect_set's.
    const commands::CommandResult negative =
        Call(session, "record_set", R"({"record":)" + record + R"(,"fields":{"wc3Particle2":{"variation":-1}}})");
    CHECK_FALSE(negative.ok);
    CHECK(negative.error.find("variation takes 0") != std::string::npos);
    // A rest pose is node_edit's, and the call says so.
    const commands::CommandResult moved =
        Call(session, "record_set", R"({"record":)" + record + R"(,"fields":{"pivot":[1,2,3]}})");
    CHECK_FALSE(moved.ok);
    CHECK(moved.error.find("node_edit set_local") != std::string::npos);
    // The whole record read and written back with one field changed.
    json::Value whole = Read(session, record);
    whole.set("name", json::Value::string("Glow2"));
    const commands::CommandResult back =
        Call(session, "record_set", R"({"record":)" + record + R"(,"fields":)" + json::Write(whole) + "}");
    INFO(back.error);
    CHECK(back.ok);
}

TEST_CASE("A particle emitter's angles are degrees to effect_set and record_set alike", "[mcp][record]") {
    edit::EditSession session = NewSession();
    const std::string handle =
        Ok(session, "node_add", R"({"kind":"particle_emitter","name":"Spawner"})").data.stringOf("handle");
    const auto latitude = [&] {
        const wem::Node& node = session.Document().models[session.ModelIndex()].nodes.nodes[
            session.Handles().Resolve(edit::HandleKind::Node, handle).index];
        return std::get<wem::Wc3ParticleEmitter1Payload>(node.payload).latitude;
    };
    const commands::CommandResult set =
        Ok(session, "effect_set", R"({"node":")" + handle + R"(","field":"latitude","value":30})");
    CHECK(latitude() == Catch::Approx(0.5235988f));
    CHECK(set.data.numberOf("value") == Catch::Approx(30.0).margin(1e-4));
    const std::string record = R"({"kind":"node","node":")" + handle + R"("})";
    UndoesWhole(session, R"({"record":)" + record + R"(,"fields":{"wc3Particle1":{"latitude":45}}})");
    CHECK(latitude() == Catch::Approx(0.7853982f));
    const commands::CommandResult read =
        Ok(session, "record_get", R"({"record":)" + record + R"(,"fields":["wc3Particle1.latitude"]})");
    CHECK(read.data.find("value")->numberOf("wc3Particle1.latitude") == Catch::Approx(45.0).margin(1e-4));
    CHECK(read.data.arrayOf("degrees").at(0).asString() == "wc3Particle1.latitude");
}

TEST_CASE("record_set: a material's block and a texture, each one step", "[mcp][record]") {
    edit::EditSession session = NewSession();
    const std::string texture =
        Ok(session, "texture_add", R"({"path":"Textures\\Footman.blp"})").data.stringOf("handle");
    const std::string material =
        Ok(session, "material_add", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    const std::string block = R"({"kind":"material","material":")" + material + R"("})";
    UndoesWhole(session, R"({"record":)" + block + R"(,"fields":{"layers":[{"alpha":0.5,"filterMode":"blend"}]}})");
    const json::Value layer = Read(session, block, R"(["layers[0]"])");
    CHECK(At(layer, "layers[0]").numberOf("alpha") == 0.5);
    CHECK(At(layer, "layers[0]").stringOf("filterMode") == "Blend");
    // A layer added or taken away is a verb's, which keeps what names it.
    const commands::CommandResult grown =
        Call(session, "record_set", R"({"record":)" + block + R"(,"fields":{"layers":[{},{}]}})");
    CHECK_FALSE(grown.ok);
    CHECK(grown.error.find("layers has 1 entries") != std::string::npos);

    const std::string tex = R"({"kind":"texture","texture":")" + texture + R"("})";
    UndoesWhole(session, R"({"record":)" + tex + R"(,"fields":{"replaceableId":1}})");
    CHECK(Read(session, tex, R"(["replaceableId"])").numberOf("replaceableId") == 1.0);
}

TEST_CASE("record_set: physics records by id, angles in degrees", "[mcp][record]") {
    wem::Document document = physics_fixture::Humanoid();
    wem::PhysicsSet& physics = document.models[0].physics;
    for (const u32 node : {physics_fixture::kChest, physics_fixture::kHead}) {
        wem::PhysicsBody body;
        body.id = physics.allocateId();
        body.node = node;
        wem::PhysicsShape shape;
        shape.kind = wem::PhysicsShapeKind::Sphere;
        shape.radius = 5.0f;
        body.shapes.push_back(shape);
        physics.bodies.push_back(body);
    }
    wem::PhysicsJoint joint;
    joint.id = physics.allocateId();
    joint.bodyA = physics.bodies[0].id;
    joint.bodyB = physics.bodies[1].id;
    joint.kind = wem::JointKind::ConeTwist;
    joint.cone = 0.5f;
    physics.joints.push_back(joint);
    edit::EditSession session(std::move(document), wem::ProfileId::Wc3Reforged);
    // A user's saved Symmetric does not mirror an agent's write.
    session.PhysicsView().symmetric = true;

    const std::string record = "{\"kind\":\"physics\",\"id\":" + std::to_string(joint.id) + "}";
    const commands::CommandResult set =
        UndoesWhole(session, R"({"record":)" + record + R"(,"fields":{"cone":40,"limitEnabled":true}})");
    CHECK(session.Document().models[0].physics.joints[0].cone == Catch::Approx(0.6981317f));
    CHECK(session.PhysicsView().symmetric);
    const commands::CommandResult read = Ok(session, "record_get", R"({"record":)" + record + "}");
    CHECK(read.data.find("value")->stringOf("type") == "joint");
    CHECK(read.data.find("value")->numberOf("cone") == Catch::Approx(40.0).margin(1e-4));
    CHECK(read.data.arrayOf("degrees").size() == 3);
    CHECK(set.data.find("value")->numberOf("cone") == Catch::Approx(40.0).margin(1e-4));

    const commands::CommandResult id =
        Call(session, "record_set", R"({"record":)" + record + R"(,"fields":{"id":99}})");
    CHECK_FALSE(id.ok);
    CHECK(id.error.find("keeps its id") != std::string::npos);
    const commands::CommandResult nobody = Call(session, "record_get", R"({"record":{"kind":"physics","id":999}})");
    CHECK_FALSE(nobody.ok);
}

TEST_CASE("record_set: a clip's fields, its bag's two numbers, and its keys refused", "[mcp][record]") {
    edit::EditSession session = NewSession();
    Ok(session, "clip_add", R"({"name":"Walk","duration_ms":800,"looping":false})");
    const std::string record = R"({"kind":"clip","clip":"Walk"})";
    UndoesWhole(session, R"({"record":)" + record +
                             R"(,"fields":{"looping":true,"moveSpeed":270,"rarity":2,"name":"Walk Fast"}})");
    const wem::Clip* walk = nullptr;
    for (const wem::Clip& clip : session.Document().clips)
        if (clip.name == "Walk Fast")
            walk = &clip;
    REQUIRE(walk != nullptr);
    CHECK(walk->looping);
    CHECK(wem::ClipMoveSpeed(*walk) == 270.0f);
    CHECK(wem::ClipRarity(*walk) == 2.0f);
    // The keys are the bulk: record_get leaves them out unless named.
    CHECK(Read(session, record).find("containers")->find("omitted") != nullptr);
    const commands::CommandResult keys =
        Call(session, "record_set", R"({"record":)" + record + R"(,"fields":{"containers":[]}})");
    CHECK_FALSE(keys.ok);
    CHECK(keys.error.find("key_set") != std::string::npos);
}

TEST_CASE("record_set: a pose stage; scene_query lists stages", "[mcp][record]") {
    edit::EditSession session = NewSession();
    Ok(session, "rig_build", R"({"template":"biped","attachments":false})");
    const auto node = [&](const char* name) {
        return session.Handles().Resolve(edit::HandleKind::Node, name).index;
    };
    REQUIRE(session.Commit(edit::AddStage(session.Document(), session.ModelIndex(), wem::StageKind::LookAt,
                                          {node("head_bind_jnt")}, {node("bone_hand_left")}, "Look At")));
    const commands::CommandResult listed = Ok(session, "scene_query", R"({"kind":"stages"})");
    REQUIRE(listed.data.arrayOf("items").size() == 1);
    const std::string name = listed.data.arrayOf("items").at(0).stringOf("name");
    CHECK(name.rfind("Look At", 0) == 0);
    CHECK(listed.data.arrayOf("items").at(0).arrayOf("driven").at(0).asString() == "head_bind_jnt");
    UndoesWhole(session, R"({"record":{"kind":"stage","stage":")" + name + R"("},"fields":{"enabled":false}})");
    CHECK_FALSE(session.Document().models[session.ModelIndex()].poseStages[0].enabled);
    const commands::CommandResult past = Call(
        session, "record_set", R"({"record":{"kind":"stage","stage":0},"fields":{"driven":[9999]}})");
    CHECK_FALSE(past.ok);

    const commands::CommandResult status = Ok(session, "document_status", "{}");
    CHECK(status.data.find("document")->numberOf("stages") == 1.0);
}

TEST_CASE("record_set: a Rope's give, its mode by name", "[mcp][record]") {
    edit::EditSession session = NewSession();
    Ok(session, "rig_build", R"({"template":"biped","attachments":false})");
    const auto node = [&](const char* name) {
        return session.Handles().Resolve(edit::HandleKind::Node, name).index;
    };
    REQUIRE(session.Commit(edit::AddStage(
        session.Document(), session.ModelIndex(), wem::StageKind::RopeIk,
        {node("L_upr_arm_bind_jnt"), node("L_lwr_arm_bind_jnt"), node("bone_hand_left")},
        {node("head_bind_jnt"), node("chest_bind_jnt")}, "Rope")));
    const std::string record = R"({"kind":"stage","stage":0})";
    UndoesWhole(session, R"({"record":)" + record +
                             R"(,"fields":{"give":{"mode":"spring","stiffness":0.3,"gravity":0.5}}})");
    const wem::IkPhysics& give = session.Document().models[session.ModelIndex()].poseStages[0].give;
    CHECK(give.mode == wem::IkGive::Spring);
    CHECK(give.stiffness == 0.3f);
    CHECK(give.gravity == 0.5f);
    CHECK(give.stretchMost == wem::IkPhysics{}.stretchMost);
    CHECK(At(Read(session, record, R"(["give.mode"])"), "give.mode").asString() == "spring");
    CHECK_FALSE(Call(session, "record_set", R"({"record":)" + record + R"(,"fields":{"give":{"mode":"taut"}}})").ok);
}

TEST_CASE("ik_goal_add: set up as the Add IK window sets it, in one undo step", "[mcp][record]") {
    edit::EditSession session = NewSession();
    Ok(session, "rig_build", R"({"template":"biped","attachments":false})");
    const auto node = [&](const char* name) {
        return session.Handles().Resolve(edit::HandleKind::Node, name).index;
    };
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    Ok(session, "ik_goal_add", R"({"end":"bone_hand_left","kind":"rope","fit":false})");
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    {
        const wem::PoseStage& rope = session.Document().models[session.ModelIndex()].poseStages.front();
        CHECK(rope.kind == wem::StageKind::RopeIk);
        CHECK(rope.driven.back() == node("bone_hand_left"));
        CHECK(rope.driven.size() >= 3u);
        CHECK(rope.holds.size() == 1u);
        CHECK(rope.targets.size() == 2u);
    }
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    // A limb without its pole, its end turning as its chain does.
    Ok(session, "ik_goal_add", R"({"end":"bone_hand_right","kind":"limb","pole":false,"with_goal":false,"fit":false})");
    const std::vector<wem::PoseStage>& stages = session.Document().models[session.ModelIndex()].poseStages;
    const auto limb = std::find_if(stages.begin(), stages.end(), [&](const wem::PoseStage& stage) {
        return stage.kind == wem::StageKind::LimbIk && stage.driven.back() == node("bone_hand_right");
    });
    REQUIRE(limb != stages.end());
    CHECK(limb->targets.size() == 1u);
    CHECK_FALSE(limb->orient);
    // An end IK drives already, and controls its kind does not take.
    CHECK_FALSE(Call(session, "ik_goal_add", R"({"end":"bone_hand_left","kind":"chain","fit":false})").ok);
    CHECK_FALSE(Call(session, "ik_goal_add", R"({"end":"head_bind_jnt","kind":"rope","count":5,"fit":false})").ok);
}

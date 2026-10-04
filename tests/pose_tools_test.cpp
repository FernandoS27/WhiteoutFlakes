// ============================================================================
// Posing an animation as an agent does (MCP_SERVER_PLAN.md G-M4 items 1-3):
// pose_key in local and world space, ik_reach to a reachable and an
// unreachable point, and the cycle helpers -- a seamless loop, a mirrored pose
// and a half-cycle offset. Headless: a session over a new document.
// ============================================================================

#include "edit/anim_cycle.h"
#include "edit/commands/command_registry.h"
#include "edit/euler.h"
#include "edit/model_create.h"
#include "mcp/command_batch.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Reforged;
    spec.name = "anim";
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

u32 Node(const edit::EditSession& session, const char* name) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Node, name);
    INFO(found.error);
    REQUIRE(found.Found());
    return found.index;
}

u32 Clip(const edit::EditSession& session, const char* name) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Clip, name);
    INFO(found.error);
    REQUIRE(found.Found());
    return found.index;
}

edit::NodePose PoseAt(const edit::EditSession& session, u32 clip, u32 ms) {
    edit::PoseTime when;
    when.clip = clip;
    when.ms = ms;
    return edit::PoseNodes(session.Document(), session.ModelIndex(), when);
}

Vector3f At(const edit::NodePose& pose, u32 node) {
    return Vector3f{pose.frame[node].data[3][0], pose.frame[node].data[3][1], pose.frame[node].data[3][2]};
}

/// A biped and a one-second looping Walk.
void Rigged(edit::EditSession& session) {
    Ok(session, "rig_build", R"({"template":"biped","attachments":false})");
    Ok(session, "clip_add", R"({"name":"Walk","duration_ms":1000,"looping":true})");
}

} // namespace

TEST_CASE("pose_key: 90 degrees about local Z turns the child about the joint", "[mcp][pose_key]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 upper = Node(session, "L_upr_arm_bind_jnt");
    const u32 lower = Node(session, "L_lwr_arm_bind_jnt");
    const edit::NodePose rest = PoseAt(session, walk, 0);
    Ok(session, "pose_key", R"({"clip":"Walk","ms":0,"bones":{"L_upr_arm_bind_jnt":{"rotate":[0,0,90]}}})");
    const edit::NodePose posed = PoseAt(session, walk, 0);
    const Vector3f shoulder = At(rest, upper);
    const Vector3f arm = At(rest, lower) - shoulder;
    // Z turns +X to +Y and +Y to -X.
    const Vector3f expected = shoulder + Vector3f{-arm.y, arm.x, arm.z};
    CHECK((At(posed, lower) - expected).length() < 1e-3f);
    // One Undo, as every call.
    REQUIRE(session.Undo());
    CHECK((At(PoseAt(session, walk, 0), lower) - At(rest, lower)).length() < 1e-4f);
}

TEST_CASE("pose_key: a world-space key on a child lands where it was asked", "[mcp][pose_key]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 hand = Node(session, "bone_hand_left");
    // Turn the parent first, so the child's world key has a frame to go through.
    Ok(session, "pose_key", R"({"clip":"Walk","ms":250,"bones":{"L_upr_arm_bind_jnt":{"rotate":[30,0,20]}}})");
    const Vector3f goal{12.0f, 30.0f, 70.0f};
    Ok(session, "pose_key",
       R"({"clip":"Walk","ms":250,"space":"world","bones":{"bone_hand_left":{"translate":[12,30,70],"rotate":[0,0,45]}}})");
    const edit::NodePose posed = PoseAt(session, walk, 250);
    CHECK((At(posed, hand) - goal).length() < 1e-3f);
    const Vector3f turned = edit::EulerDegFromQuaternion(edit::WorldRotation(*session.Nodes(), posed, hand));
    CHECK(turned.z == Catch::Approx(45.0f).margin(1e-2f));
}

TEST_CASE("ik_reach: a reachable target is met, an unreachable one reports its miss", "[mcp][ik_reach]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 foot = Node(session, "bone_leg_left");
    const Vector3f rest = At(PoseAt(session, walk, 500), foot);
    const Vector3f near = rest + Vector3f{8.0f, 0.0f, 10.0f};
    const commands::CommandResult reached =
        Ok(session, "ik_reach", "{\"clip\":\"Walk\",\"ms\":500,\"end\":\"bone_leg_left\",\"target\":[" +
                                    std::to_string(near.x) + "," + std::to_string(near.y) + "," +
                                    std::to_string(near.z) + "]}");
    // Within a thousandth of a model 100 tall.
    CHECK(reached.data.numberOf("miss", 1e9) < 0.1);
    CHECK((At(PoseAt(session, walk, 500), foot) - near).length() < 0.1f);
    const commands::CommandResult far =
        Ok(session, "ik_reach", R"({"clip":"Walk","ms":500,"end":"bone_leg_left","target":[0,9,-400]})");
    CHECK(far.data.numberOf("miss", 0) > 100.0);
    CHECK(far.text.find("out of the limb's reach") != std::string::npos);
}

TEST_CASE("Cycles: seamless, mirrored and half a cycle on", "[mcp][anim_cycle]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 leftArm = Node(session, "L_upr_arm_bind_jnt");
    const u32 rightArm = Node(session, "R_upr_arm_bind_jnt");
    const u32 rightLeg = Node(session, "R_leg_01_bind_jnt");
    Ok(session, "pose_key", R"({"clip":"Walk","ms":0,"bones":{"L_upr_arm_bind_jnt":{"rotate":[0,0,0]}}})");
    Ok(session, "pose_key", R"({"clip":"Walk","ms":1000,"bones":{"L_upr_arm_bind_jnt":{"rotate":[0,0,40]}}})");
    CHECK(edit::MeasureSeam(session.Document(), 0, walk).degrees > 30.0f);
    const commands::CommandResult seamless = Ok(session, "clip_seamless", R"({"clip":"Walk","blend_ms":200})");
    CHECK(seamless.data.numberOf("seam_degrees", 99) < 0.01);

    // The left arm's pose at 500 onto the right arm, mirrored across Y.
    Ok(session, "pose_key", R"({"clip":"Walk","ms":500,"bones":{"L_upr_arm_bind_jnt":{"rotate":[30,0,0]}}})");
    Ok(session, "clip_mirror_pose", R"({"clip":"Walk","ms":500,"nodes":["L_upr_arm_bind_jnt"]})");
    const edit::NodePose mirrored = PoseAt(session, walk, 500);
    const Vector3f left = edit::EulerDegFromQuaternion(mirrored.r[leftArm]);
    const Vector3f right = edit::EulerDegFromQuaternion(mirrored.r[rightArm]);
    CHECK(left.x == Catch::Approx(30.0f).margin(0.05f));
    CHECK(right.x == Catch::Approx(-30.0f).margin(0.05f));

    // A swing on the right leg, then half a cycle on: 0 shows what 500 did.
    Ok(session, "pose_key", R"({"clip":"Walk","ms":0,"bones":{"R_leg_01_bind_jnt":{"rotate":[0,-30,0]}}})");
    Ok(session, "pose_key", R"({"clip":"Walk","ms":500,"bones":{"R_leg_01_bind_jnt":{"rotate":[0,30,0]}}})");
    Ok(session, "pose_key", R"({"clip":"Walk","ms":1000,"bones":{"R_leg_01_bind_jnt":{"rotate":[0,-30,0]}}})");
    Ok(session, "clip_offset_half", R"({"clip":"Walk","side":"right"})");
    const Vector3f at0 = edit::EulerDegFromQuaternion(PoseAt(session, walk, 0).r[rightLeg]);
    const Vector3f at500 = edit::EulerDegFromQuaternion(PoseAt(session, walk, 500).r[rightLeg]);
    CHECK(at0.y == Catch::Approx(30.0f).margin(0.1f));
    CHECK(at500.y == Catch::Approx(-30.0f).margin(0.1f));
    // The left side is where it was.
    CHECK(edit::EulerDegFromQuaternion(PoseAt(session, walk, 500).r[leftArm]).x == Catch::Approx(30.0f).margin(0.05f));

    const commands::CommandResult checked = Ok(session, "validate_anim", "{}");
    INFO(checked.text);
    CHECK(checked.data.boolOf("ok"));
}

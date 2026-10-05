// ============================================================================
// Posing an animation as an agent does (MCP_SERVER_PLAN.md G-M4 items 1-3):
// pose_key in local and world space, ik_reach to a reachable and an
// unreachable point, and the cycle helpers -- a seamless loop, a mirrored pose
// and a half-cycle offset. MCP_NEXT_PLAN.md 8: ik_reach's pole and
// orientation, pose_query's metrics, prop_hold. Headless: a session over a new
// document.
// ============================================================================

#include "edit/anim_cycle.h"
#include "edit/commands/command_registry.h"
#include "edit/euler.h"
#include "edit/model_create.h"
#include "edit/pose_stage_edits.h"
#include "mcp/command_batch.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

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

/// The rotation composed from the channels up the chain: what pose_query read
/// before it read the frame.
Quaternion ChannelProduct(const wem::NodeTree& tree, const edit::NodePose& pose, u32 node) {
    Quaternion out{0, 0, 0, 1};
    for (u32 n = node; n != wem::kInvalidNode; n = tree.nodes[n].parent)
        out = pose.r[n] * out;
    return out;
}

std::string Point(const Vector3f& p) {
    return "[" + std::to_string(p.x) + "," + std::to_string(p.y) + "," + std::to_string(p.z) + "]";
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

TEST_CASE("pose_key: world keys on a parent and its child land, in either order", "[mcp][pose_key]") {
    for (const bool childFirst : {true, false}) {
        edit::EditSession session = NewSession();
        Rigged(session);
        const u32 walk = Clip(session, "Walk");
        const u32 pelvis = Node(session, "pelvis_bind_jnt");
        const u32 upper = Node(session, "L_upr_arm_bind_jnt");
        const u32 hand = Node(session, "bone_hand_left");
        const edit::NodePose rest = PoseAt(session, walk, 250);
        const Vector3f hips = At(rest, pelvis) + Vector3f{5.0f, 0.0f, -3.0f};
        const Vector3f goal = At(rest, hand) + Vector3f{6.0f, -4.0f, 9.0f};
        const std::string child = "\"bone_hand_left\":{\"translate\":" + Point(goal) + "}";
        const std::string parents = "\"pelvis_bind_jnt\":{\"translate\":" + Point(hips) +
                                    "},\"L_upr_arm_bind_jnt\":{\"rotate\":[30,0,20]}";
        INFO("child first: " << childFirst);
        Ok(session, "pose_key",
           "{\"clip\":\"Walk\",\"ms\":250,\"space\":\"world\",\"bones\":{" +
               (childFirst ? child + "," + parents : parents + "," + child) + "}}");
        const edit::NodePose posed = PoseAt(session, walk, 250);
        CHECK((At(posed, pelvis) - hips).length() < 1e-3f);
        CHECK((At(posed, hand) - goal).length() < 1e-3f);
        const Quaternion asked = edit::QuaternionFromEulerDeg(Vector3f{30, 0, 20});
        CHECK(std::abs(edit::WorldRotation(*session.Nodes(), posed, upper).dot(asked)) > 0.99999f);
        // One call, one Undo.
        REQUIRE(session.Undo());
        CHECK((At(PoseAt(session, walk, 250), hand) - At(rest, hand)).length() < 1e-4f);
    }
}

TEST_CASE("pose_query: a staged node's rotation is its frame's", "[mcp][pose_query]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 head = Node(session, "head_bind_jnt");
    // The head looks at the left hand: a stage turns it, and no channel does.
    REQUIRE(session.Commit(edit::AddStage(session.Document(), session.ModelIndex(), wem::StageKind::LookAt, {head},
                                          {Node(session, "bone_hand_left")}, "Look At")));
    const edit::NodePose pose = PoseAt(session, walk, 0);
    const Quaternion frame = wem::FromMatrix(pose.frame[head]).rotation.normalized();
    REQUIRE(std::abs(frame.dot(ChannelProduct(*session.Nodes(), pose, head))) < 0.999f);
    const commands::CommandResult read = Ok(session, "pose_query", R"({"clip":"Walk","ms":0,"nodes":["head_bind_jnt"]})");
    const json::Value* samples = read.data.find("samples");
    REQUIRE(samples != nullptr);
    REQUIRE(samples->size() == 1u);
    const json::Value* rotation = samples->at(0).find("nodes")->at(0).find("rotation_deg");
    REQUIRE(rotation != nullptr);
    const Quaternion reported = edit::QuaternionFromEulerDeg(
        Vector3f{rotation->at(0).asF32(), rotation->at(1).asF32(), rotation->at(2).asF32()});
    CHECK(std::abs(reported.dot(frame)) > 0.9999f);
}

TEST_CASE("WorldRotation: on an unstaged rig the frame's is the channels' product", "[mcp][pose_query]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    Ok(session, "pose_key",
       R"({"clip":"Walk","ms":400,"bones":{"pelvis_bind_jnt":{"rotate":[0,10,25]},"chest_bind_jnt":{"rotate":[15,0,-10]},
           "L_upr_arm_bind_jnt":{"rotate":[30,-20,40]},"L_lwr_arm_bind_jnt":{"rotate":[0,0,70]}}})");
    const edit::NodePose pose = PoseAt(session, walk, 400);
    for (const char* name : {"pelvis_bind_jnt", "chest_bind_jnt", "L_lwr_arm_bind_jnt", "bone_hand_left"}) {
        const u32 node = Node(session, name);
        INFO(name);
        CHECK(std::abs(edit::WorldRotation(*session.Nodes(), pose, node).dot(
                  ChannelProduct(*session.Nodes(), pose, node))) > 0.99999f);
    }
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
    // A knee only swings: the call names the foot to reach with.
    const commands::CommandResult knee =
        Call(session, "ik_reach", R"({"clip":"Walk","ms":500,"end":"L_leg_02_bind_jnt","target":[0,9,10]})");
    CHECK_FALSE(knee.ok);
    CHECK(knee.error.find("'bone_leg_left'") != std::string::npos);
}

f32 AngleDeg(const Vector3f& a, const Vector3f& b) {
    return std::acos(std::clamp(a.normalized().dot(b.normalized()), -1.0f, 1.0f)) * 180.0f / 3.14159265f;
}

TEST_CASE("ik_reach: a pole swings the elbow toward it", "[mcp][ik_reach]") {
    const auto elbowWith = [](const std::string& pole) {
        edit::EditSession session = NewSession();
        Rigged(session);
        const u32 walk = Clip(session, "Walk");
        const edit::NodePose rest = PoseAt(session, walk, 0);
        const Vector3f shoulder = At(rest, Node(session, "L_upr_arm_bind_jnt"));
        const Vector3f wrist = At(rest, Node(session, "bone_hand_left"));
        // In front of the chest, closer than the arm is long: the elbow has to bend.
        const Vector3f target = shoulder + (wrist - shoulder) * 0.5f + Vector3f{15.0f, 0.0f, 0.0f};
        const commands::CommandResult r =
            Ok(session, "ik_reach",
               "{\"clip\":\"Walk\",\"ms\":0,\"end\":\"bone_hand_left\",\"target\":" + Point(target) + pole + "}");
        const edit::NodePose posed = PoseAt(session, walk, 0);
        CHECK((At(posed, Node(session, "bone_hand_left")) - target).length() < 0.1f);
        CHECK(r.data.boolOf("reached", false));
        CHECK(r.data.stringOf("action") == "reach");
        CHECK(r.data.arrayOf("joints").size() >= 2u);
        CHECK(r.data.arrayOf("misses").size() == 1u);
        return std::pair{At(posed, Node(session, "L_lwr_arm_bind_jnt")), shoulder};
    };
    const auto [free, shoulder] = elbowWith("");
    // Far below and behind the shoulder: an elbow that hangs and points back.
    const Vector3f pole = shoulder + Vector3f{-60.0f, 0.0f, -60.0f};
    const Vector3f swung = elbowWith(",\"pole\":" + Point(pole)).first;
    CHECK((swung - pole).length() + 1.0f < (free - pole).length());
}

TEST_CASE("ik_reach: an orientation holds the End's world rotation", "[mcp][ik_reach]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 hand = Node(session, "bone_hand_left");
    const edit::NodePose rest = PoseAt(session, walk, 0);
    const Vector3f shoulder = At(rest, Node(session, "L_upr_arm_bind_jnt"));
    const Vector3f target = shoulder + (At(rest, hand) - shoulder) * 0.6f + Vector3f{10.0f, 0.0f, 5.0f};
    const commands::CommandResult r =
        Ok(session, "ik_reach", "{\"clip\":\"Walk\",\"ms\":0,\"end\":\"bone_hand_left\",\"target\":" + Point(target) +
                                    ",\"orientation\":[20,-30,45]}");
    const edit::NodePose posed = PoseAt(session, walk, 0);
    CHECK((At(posed, hand) - target).length() < 0.1f);
    const Quaternion asked = edit::QuaternionFromEulerDeg(Vector3f{20, -30, 45});
    CHECK(std::abs(edit::WorldRotation(*session.Nodes(), posed, hand).dot(asked)) > 0.9999f);
    const json::Value& reported = r.data.arrayOf("end_rotation_deg");
    REQUIRE(reported.size() == 3u);
    const Quaternion back =
        edit::QuaternionFromEulerDeg(Vector3f{reported.at(0).asF32(), reported.at(1).asF32(), reported.at(2).asF32()});
    CHECK(std::abs(back.dot(asked)) > 0.9999f);
}

TEST_CASE("pose_query: metrics on a bent arm", "[mcp][pose_query]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 upper = Node(session, "L_upr_arm_bind_jnt");
    const u32 lower = Node(session, "L_lwr_arm_bind_jnt");
    const u32 hand = Node(session, "bone_hand_left");
    const u32 pelvis = Node(session, "pelvis_bind_jnt");
    const edit::NodePose rest = PoseAt(session, walk, 0);
    // A box about the hips, skinned to the pelvis: the body the hips are inside.
    Ok(session, "mesh_create", "{\"primitive\":\"box\",\"size\":[8,8,8],\"at\":" + Point(At(rest, pelvis)) +
                                   ",\"bone\":\"pelvis_bind_jnt\"}");
    Ok(session, "pose_key", R"({"clip":"Walk","ms":0,"bones":{"L_lwr_arm_bind_jnt":{"rotate":[0,70,0]}}})");
    const edit::NodePose posed = PoseAt(session, walk, 0);
    // The parent stood still, so the swing is the forearm's turn in the world.
    const f32 swing = AngleDeg(At(rest, hand) - At(rest, lower), At(posed, hand) - At(posed, lower));
    REQUIRE(swing > 10.0f);
    const commands::CommandResult read =
        Ok(session, "pose_query",
           R"({"clip":"Walk","ms":0,"nodes":["L_lwr_arm_bind_jnt","bone_hand_left","pelvis_bind_jnt"],
               "metrics":["bend","twist","reach","inside"],"pairs":[["bone_hand_left","L_upr_arm_bind_jnt"]]})");
    const json::Value& sample = read.data.arrayOf("samples").at(0);
    const json::Value& rows = sample.arrayOf("nodes");
    REQUIRE(rows.size() == 3u);
    CHECK(rows.at(0).numberOf("bend_deg", -1) == Catch::Approx(swing).margin(0.5));
    CHECK(rows.at(0).find("twist_deg") != nullptr);
    // The hand's limb: shorter now than at rest, never past straight.
    const f64 reach = rows.at(1).numberOf("reach", -1);
    const f32 restReach = (At(rest, hand) - At(rest, upper)).length() /
                          ((At(rest, lower) - At(rest, upper)).length() + (At(rest, hand) - At(rest, lower)).length());
    CHECK(reach > 0.0);
    CHECK(reach < restReach - 0.01);
    CHECK(rows.at(2).numberOf("inside", 0) < 0.0);
    CHECK(rows.at(1).numberOf("inside", 0) > 0.0);
    const json::Value& distance = sample.arrayOf("distances").at(0);
    CHECK(distance.numberOf("distance", -1) == Catch::Approx((At(posed, hand) - At(posed, upper)).length()).margin(1e-3));
}

TEST_CASE("prop_hold: both hands stay on a stick through its keys", "[mcp][prop_hold]") {
    edit::EditSession session = NewSession();
    Rigged(session);
    const u32 walk = Clip(session, "Walk");
    const u32 left = Node(session, "bone_hand_left");
    const u32 right = Node(session, "bone_hand_right");
    const edit::NodePose rest = PoseAt(session, walk, 0);
    const Vector3f chest = At(rest, Node(session, "chest_bind_jnt"));
    const Vector3f middle = chest + Vector3f{18.0f, 0.0f, -8.0f};
    Ok(session, "node_add", "{\"kind\":\"bone\",\"name\":\"stick\",\"parent\":\"pelvis_bind_jnt\",\"position\":" +
                                Point(middle) + "}");
    Ok(session, "node_add", "{\"kind\":\"bone\",\"name\":\"L_twist\",\"parent\":\"L_lwr_arm_bind_jnt\",\"position\":" +
                                Point((At(rest, Node(session, "L_lwr_arm_bind_jnt")) + At(rest, left)) * 0.5f) + "}");
    // The hands on the stick at 0, a hand's width either side of its middle.
    Ok(session, "ik_reach", "{\"clip\":\"Walk\",\"ms\":0,\"end\":\"bone_hand_left\",\"target\":" +
                                Point(middle + Vector3f{0, 5, 0}) + "}");
    Ok(session, "ik_reach", "{\"clip\":\"Walk\",\"ms\":0,\"end\":\"bone_hand_right\",\"target\":" +
                                Point(middle + Vector3f{0, -5, 0}) + "}");
    // The stick swings up and rolls by 500.
    Ok(session, "pose_key", R"({"clip":"Walk","ms":0,"bones":{"stick":{"rotate":[0,0,0]}}})");
    Ok(session, "pose_key", "{\"clip\":\"Walk\",\"ms\":500,\"space\":\"world\",\"bones\":{\"stick\":{\"translate\":" +
                                Point(middle + Vector3f{-3.0f, 0.0f, 6.0f}) + ",\"rotate\":[25,-20,0]}}}");
    const u32 stick = Node(session, "stick");
    const edit::NodePose gripped = PoseAt(session, walk, 0);
    const Matrix44f leftGrip = gripped.frame[left] * Matrix44f::inverse(gripped.frame[stick]);
    const Matrix44f rightGrip = gripped.frame[right] * Matrix44f::inverse(gripped.frame[stick]);
    const commands::CommandResult r =
        Ok(session, "prop_hold", R"({"clip":"Walk","prop":"stick","hands":["bone_hand_left","bone_hand_right"],
                                    "grip_ms":0,"twist_bones":["L_twist"]})");
    INFO(r.text);
    CHECK(r.data.numberOf("miss", 1e9) < 0.1);
    const json::Value& holds = r.data.arrayOf("holds");
    CHECK(holds.size() == 4u);
    for (const u32 t : {0u, 500u}) {
        const edit::NodePose pose = PoseAt(session, walk, t);
        for (const auto& [hand, grip] : {std::pair{left, leftGrip}, std::pair{right, rightGrip}}) {
            INFO("ms " << t << " hand " << hand);
            const Matrix44f want = grip * pose.frame[stick];
            CHECK((At(pose, hand) - Vector3f{want.data[3][0], want.data[3][1], want.data[3][2]}).length() < 0.1f);
            CHECK(std::abs(edit::WorldRotation(*session.Nodes(), pose, hand)
                               .dot(wem::FromMatrix(want).rotation.normalized())) > 0.999f);
        }
    }
    // The left forearm carried a share of the roll: its twist was reported.
    bool twisted = false;
    for (usize i = 0; i < holds.size(); ++i)
        twisted = twisted || holds.at(i).find("forearm_twist_deg") != nullptr;
    CHECK(twisted);
    // One call, one Undo.
    REQUIRE(session.Undo());
    CHECK((At(PoseAt(session, walk, 0), left) - At(gripped, left)).length() < 1e-3f);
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

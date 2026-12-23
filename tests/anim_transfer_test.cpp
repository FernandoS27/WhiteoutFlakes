// ============================================================================
// The Workshop's Anim Transfer: the equivalence and the bake.
//
// The equivalence reads names through their sides and wrappers, then the rig
// record, then the chains. The bake is judged by what the sampler draws: every
// driven bone of ours turns in the world as the donor's turns (faced our way),
// the body travels the donor's distance scaled by the heights, a bone the
// donor moves under its parent moves as far under ours, the motion is measured
// from whichever of bind and Stand the two models agree in, Union lands a clip
// where the same-named one stood, Replace also removes the rest of ours, and
// the journal undoes it to the byte.
//
// Device-free.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_sample.h"
#include "edit/anim_transfer.h"
#include "edit/edit_session.h"
#include "edit/workshop_donor.h"
#include "io/file_content_provider.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;

namespace {

template <class T>
mdx::Track<T> MakeTrack(mdx::InterpolationType interp, std::vector<u32> times, std::vector<T> keys) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

struct Joint {
    std::string name;
    u32 parent;
    Vector3f pivot;
};

/// A figure: body, spine, and each arm as upper, lower and hand, sides at ±Y
/// when @p facingX, at ∓X when not (facing +Y). @p scale sizes it.
std::vector<Joint> Figure(const std::vector<std::string>& names, bool facingX, f32 scale) {
    const auto side = [&](f32 y, f32 z) {
        return facingX ? Vector3f{0, y * scale, z * scale} : Vector3f{-y * scale, 0, z * scale};
    };
    return {
        {names[0], mdx::Node::NO_PARENT, side(0, 50)}, {names[1], 0, side(0, 70)},
        {names[2], 1, side(10, 90)},                   {names[3], 2, side(30, 90)},
        {names[4], 3, side(50, 90)},                   {names[5], 1, side(-10, 90)},
        {names[6], 5, side(-30, 90)},                  {names[7], 6, side(-50, 90)},
    };
}

const std::vector<std::string> kBiped = {"Bip01 Pelvis",   "Bip01 Spine",   "Bip01 L UpperArm",
                                         "Bip01 L Forearm", "Bip01 L Hand",  "Bip01 R UpperArm",
                                         "Bip01 R Forearm", "Bip01 R Hand"};
const std::vector<std::string> kOurs = {"Bone_Root",      "Bone_Chest",     "Bone_Arm_Upper_L",
                                        "Bone_LowerArm_L", "Bone_Hand_L",    "Bone_Arm_Upper_R",
                                        "Bone_LowerArm_R", "Bone_Hand_R"};

mdx::Model Model(const std::vector<Joint>& joints, bool animated, Vector3f turnAxis) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "transfer";
    for (const auto& [name, start] : {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    for (u32 j = 0; j < joints.size(); ++j) {
        mdx::Bone bone;
        bone.node.name = joints[j].name;
        bone.node.objectId = j;
        bone.node.parentId = joints[j].parent;
        if (animated && j == 0) {
            bone.node.translationTracks = MakeTrack<Vector3f>(
                mdx::InterpolationType::Linear, {2000, 3000}, {Vector3f{0, 0, 0}, Vector3f{40, 0, 10}});
            bone.node.rotationTracks = MakeTrack<Quaternion>(
                mdx::InterpolationType::Linear, {2000, 3000},
                {Quaternion::identity(), Quaternion::from_axis_angle(turnAxis, 0.5f)});
        }
        if (animated && (j == 2 || j == 3)) {
            bone.node.rotationTracks = MakeTrack<Quaternion>(
                mdx::InterpolationType::Linear, {2000, 2500, 3000},
                {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{0, 0.6f, 0.8f}, 0.9f),
                 Quaternion::from_axis_angle(Vector3f{1, 0, 0}, -0.4f)});
        }
        model.bones.push_back(bone);
        model.pivotPoints.push_back(joints[j].pivot);
    }
    return model;
}

wem::Document Document(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    wem::Document document = std::move(*result.value);
    for (wem::Model& m : document.models)
        wem::EnsureRig(m);
    return document;
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

Quaternion TurnOf(const Matrix44f& frame) {
    return wem::FromMatrix(frame).rotation.normalized();
}

/// The world turn a frame took away from its rest, in the row convention.
Quaternion WorldTurn(const Matrix44f& rest, const Matrix44f& now) {
    wem::Transform undo;
    undo.rotation = TurnOf(rest);
    wem::Transform then;
    then.rotation = TurnOf(now);
    return wem::Compose(then, wem::Inverse(undo)).rotation.normalized();
}

f32 Degrees(const Quaternion& a, const Quaternion& b) {
    return 2.0f * std::acos(std::min(1.0f, std::abs(a.dot(b)))) * 57.2957795f;
}

Vector3f Apply(const Quaternion& q, const Vector3f& v) {
    wem::Transform turn;
    turn.rotation = q;
    return wem::TransformPoint(turn, v);
}

} // namespace

TEST_CASE("NameKey reads sides and wrappers the same whatever the spelling", "[workshop]") {
    CHECK(edit::NameKey("Bip01 L UpperArm") == edit::NameKey("L_UpperArm"));
    CHECK(edit::NameKey("upperArm_l_jnt") == edit::NameKey("Bip001 L UpperArm"));
    CHECK(edit::NameKey("Bone_Head") == edit::NameKey("head"));
    CHECK(edit::NameKey("mixamorig:LeftHand") == edit::NameKey("hand_left"));
    CHECK(edit::NameKey("Finger1_L") != edit::NameKey("Finger2_L"));
    CHECK(edit::NameKey("Bone_Arm_L") != edit::NameKey("Bone_Arm_R"));
}

TEST_CASE("MatchNodes pairs a biped with other names by name then by rig", "[workshop]") {
    const wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), false, {}));
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{0, 0, 1}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    const wem::NodeTree& tree = ours.models[0].nodes;
    const wem::NodeTree& theirs = donor.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n) {
        INFO(tree.nodes[n].name);
        REQUIRE(map.source[n] != wem::kInvalidNode);
        // Same place in the figure: the fixtures list them in one order.
        CHECK(theirs.nodes[map.source[n]].name == kBiped[n]);
        CHECK(map.how[n] != edit::NodeMatch::None);
    }
}

TEST_CASE("A new donor keeps the pairs made by hand whose nodes it also has", "[workshop]") {
    const wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), false, {0, 0, 1}));
    const wem::Document first = Document(Model(Figure(kBiped, true, 1.0f), true, {0, 0, 1}));
    // The next donor holds the same names in another order, and calls one hand
    // something else.
    std::vector<std::string> names = kBiped;
    std::swap(names[2], names[5]);
    std::swap(names[3], names[6]);
    std::swap(names[4], names[7]);
    names[4] = "Claw";
    const wem::Document second = Document(Model(Figure(names, true, 1.0f), true, {0, 0, 1}));
    const auto numbered = [](const wem::Document& document, const std::string& name) {
        const wem::NodeTree& tree = document.models[0].nodes;
        for (u32 n = 0; n < tree.size(); ++n)
            if (tree.nodes[n].name == name)
                return n;
        return wem::kInvalidNode;
    };

    using Pairs = std::vector<std::pair<std::string, u32>>;
    const Pairs manual = {{"Bone_Chest", numbered(first, "Bip01 L UpperArm")},
                          {"Bone_Hand_L", numbered(first, "Bip01 R Hand")},
                          {"Bone_Arm_Upper_R", wem::kInvalidNode},
                          {"Gone", wem::kInvalidNode}};
    const Pairs kept = edit::CarryManual(ours.models[0], first.models[0], second.models[0], manual);
    // The picked node by its name, the cleared row where its match would come
    // back, and nothing for a name the new donor or our model has not.
    const Pairs expected = {{"Bone_Chest", numbered(second, "Bip01 L UpperArm")},
                            {"Bone_Arm_Upper_R", wem::kInvalidNode}};
    CHECK(kept == expected);
    CHECK(kept[0].second != manual[0].second);
    CHECK(edit::CarryManual(ours.models[0], first.models[0], first.models[0], manual).size() == 3);
}

TEST_CASE("MatchNodes finds an HD pelvis and thighs in a StarCraft-shaped rig", "[workshop]") {
    // HD: turret and pelvis two roots on one point, the foot a bare
    // `bone_leg_left`. The donor: one root `Main` over `Bone Root`, whose
    // thigh `Bone Leg L` has the foot's words.
    const Vector3f at{0, 0, 50};
    const std::vector<Joint> hd = {
        {"bone_turret", mdx::Node::NO_PARENT, at},   {"spine_01_bind_jnt", 0, {0, 0, 60}},
        {"bone_chest", 1, {0, 0, 80}},               {"L_upr_arm_bind_jnt", 2, {0, 20, 85}},
        {"L_lwr_arm_bind_jnt", 3, {0, 35, 85}},      {"bone_hand_left", 4, {0, 50, 85}},
        {"R_upr_arm_bind_jnt", 2, {0, -20, 85}},     {"R_lwr_arm_bind_jnt", 6, {0, -35, 85}},
        {"bone_hand_right", 7, {0, -50, 85}},        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, at},
        {"L_leg_01_bind_jnt", 9, {0, 10, 45}},       {"L_leg_02_bind_jnt", 10, {0, 10, 25}},
        {"bone_leg_left", 11, {0, 10, 5}},           {"R_leg_01_bind_jnt", 9, {0, -10, 45}},
        {"R_leg_02_bind_jnt", 13, {0, -10, 25}},     {"bone_leg_right", 14, {0, -10, 5}},
    };
    const std::vector<Joint> sc2 = {
        {"Main", mdx::Node::NO_PARENT, at}, {"Bone Root", 0, at},
        {"Bone Stomach", 1, {0, 0, 60}},    {"Bone Chest", 2, {0, 0, 80}},
        {"Bone ARM L", 3, {0, 20, 85}},     {"Bone 4ARM L", 4, {0, 35, 85}},
        {"Bone Hand L", 5, {0, 50, 85}},    {"Bone ARM R", 3, {0, -20, 85}},
        {"Bone 4Arm R", 7, {0, -35, 85}},   {"Bone Hand R", 8, {0, -50, 85}},
        {"Bone Leg L", 1, {0, 10, 45}},     {"Bone Shin L", 10, {0, 10, 25}},
        {"Bone Foot L", 11, {0, 10, 5}},    {"Bone Leg R", 1, {0, -10, 45}},
        {"Bone Shin R", 13, {0, -10, 25}},  {"Bone Foot R", 14, {0, -10, 5}},
    };
    const wem::Document ours = Document(Model(hd, false, {}));
    const wem::Document donor = Document(Model(sc2, true, Vector3f{0, 0, 1}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    const wem::NodeTree& tree = ours.models[0].nodes;
    const wem::NodeTree& theirs = donor.models[0].nodes;
    const auto drivenBy = [&](const std::string& name) {
        for (u32 n = 0; n < tree.size(); ++n)
            if (tree.nodes[n].name == name)
                return map.source[n] < theirs.size() ? theirs.nodes[map.source[n]].name : std::string("-");
        return std::string("?");
    };
    CHECK(drivenBy("bone_turret") == "Main");
    CHECK(drivenBy("pelvis_bind_jnt") == "Bone Root");
    CHECK(drivenBy("spine_01_bind_jnt") == "Bone Stomach");
    CHECK(drivenBy("bone_chest") == "Bone Chest");
    CHECK(drivenBy("L_leg_01_bind_jnt") == "Bone Leg L");
    CHECK(drivenBy("L_leg_02_bind_jnt") == "Bone Shin L");
    CHECK(drivenBy("bone_leg_left") == "Bone Foot L");
    CHECK(drivenBy("R_leg_01_bind_jnt") == "Bone Leg R");
    CHECK(drivenBy("bone_leg_right") == "Bone Foot R");
    CHECK(drivenBy("L_upr_arm_bind_jnt") == "Bone ARM L");
    CHECK(drivenBy("bone_hand_right") == "Bone Hand R");

    // Both HD roots carry the travel, or the waist tears.
    wem::Document moved = ours;
    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Walk")};
    const edit::AnimTransferReport report = edit::TransferAnimations(moved, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    const edit::NodePose pose = edit::PoseNodes(moved, 0, edit::PoseTime{report.landed.front(), 1000, 0});
    const auto origin = [&](u32 n) {
        return Vector3f{pose.frame[n].data[3][0], pose.frame[n].data[3][1], pose.frame[n].data[3][2]};
    };
    CHECK((origin(0) - at).length() > 10.0f);
    CHECK((origin(0) - origin(9)).length() < 0.05f);
}

TEST_CASE("A transfer turns every driven bone as the donor turns and scales the travel", "[workshop]") {
    // Ours is twice the donor's size and faces +X; the donor faces +Y, so every
    // turn arrives turned a quarter about +Z.
    for (const bool sameFacing : {true, false}) {
        DYNAMIC_SECTION("donor faces " << (sameFacing ? "+X" : "+Y")) {
            wem::Document ours = Document(Model(Figure(kOurs, true, 2.0f), false, {}));
            const wem::Document donor =
                Document(Model(Figure(kBiped, sameFacing, 1.0f), true, Vector3f{1, 0, 0}));
            const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
            edit::AnimTransferOptions options;
            options.matchBind = false;
            options.reduceDegrees = 0.0f;
            const auto started = std::chrono::steady_clock::now();
            const edit::AnimTransferReport report =
                edit::TransferAnimations(ours, 0, donor, 0, map, options);
            std::printf("[workshop] transfer: %u keys in %.1f ms, facing %.1f deg, height x%.3f\n",
                        report.keys,
                        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - started)
                            .count(),
                        report.facingDegrees, report.heightRatio);
            REQUIRE(report.ok());
            CHECK(report.added == 2);
            CHECK(report.heightRatio == Approx(2.0f));
            CHECK(std::abs(report.facingDegrees) == Approx(sameFacing ? 0.0f : 90.0f).margin(0.01));

            // The facing turn: donor directions onto ours.
            const Vector3f theirForward = sameFacing ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
            // Added beside our own Walk, in the donor's order.
            const u32 donorWalk = ClipNamed(donor, "Walk");
            REQUIRE(report.landed.size() == 2);
            const u32 walk = report.landed[1];
            REQUIRE(ours.clips[walk].name == "Walk");
            const edit::NodePose ourRest = edit::PoseNodes(ours, 0, edit::PoseTime{});
            const edit::NodePose theirRest = edit::PoseNodes(donor, 0, edit::PoseTime{});
            for (const u32 ms : {0u, 250u, 500u, 800u, 1000u}) {
                const edit::NodePose ourPose = edit::PoseNodes(ours, 0, edit::PoseTime{walk, ms, 0});
                const edit::NodePose theirPose = edit::PoseNodes(donor, 0, edit::PoseTime{donorWalk, ms, 0});
                for (u32 n = 0; n < ours.models[0].nodes.size(); ++n) {
                    const u32 s = map.source[n];
                    const Quaternion mine = WorldTurn(ourRest.frame[n], ourPose.frame[n]);
                    const Quaternion theirs = WorldTurn(theirRest.frame[s], theirPose.frame[s]);
                    // Compare what each does to our forward and our up, the
                    // donor's read in its own axes.
                    for (const Vector3f& axis : {Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}}) {
                        const Vector3f theirAxis = sameFacing ? axis : Vector3f{-axis.y, axis.x, axis.z};
                        const Vector3f want = Apply(theirs, theirAxis);
                        const Vector3f wantOurs = sameFacing ? want : Vector3f{want.y, -want.x, want.z};
                        INFO("node " << ours.models[0].nodes.nodes[n].name << " at " << ms);
                        CHECK((Apply(mine, axis) - wantOurs).length() < 0.01f);
                    }
                }
                // The body's travel, twice the donor's and faced.
                const Vector3f theirTravel = Vector3f{theirPose.frame[0].data[3][0], theirPose.frame[0].data[3][1],
                                                      theirPose.frame[0].data[3][2]} -
                                             Vector3f{theirRest.frame[0].data[3][0], theirRest.frame[0].data[3][1],
                                                      theirRest.frame[0].data[3][2]};
                const Vector3f ourTravel = Vector3f{ourPose.frame[0].data[3][0], ourPose.frame[0].data[3][1],
                                                    ourPose.frame[0].data[3][2]} -
                                           Vector3f{ourRest.frame[0].data[3][0], ourRest.frame[0].data[3][1],
                                                    ourRest.frame[0].data[3][2]};
                const Vector3f faced =
                    sameFacing ? theirTravel : Vector3f{theirTravel.y, -theirTravel.x, theirTravel.z};
                CHECK((ourTravel - faced * 2.0f).length() < 0.05f);
                (void)theirForward;
            }
        }
    }
}

TEST_CASE("A transfer onto Hermite channels plays between its keys as the donor does", "[workshop]") {
    // Our own animation keys every channel Hermite, so the baked keys take that
    // controller: their tangents must follow the curve, not hold the values.
    wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), true, Vector3f{1, 0, 0}));
    for (wem::Clip& clip : ours.clips)
        for (wem::SubTrackContainer& container : clip.containers)
            for (wem::SubTrack& track : container.subTracks)
                edit::ConvertTrack(track, ours.models[0].animChannels.find(track.channel)->valueType,
                                   edit::Controller::Hermite);
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    edit::AnimTransferOptions options;
    options.matchBind = false;
    options.clips = {ClipNamed(donor, "Walk")};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    const u32 walk = report.landed.front();
    const edit::NodePose ourRest = edit::PoseNodes(ours, 0, edit::PoseTime{});
    const edit::NodePose theirRest = edit::PoseNodes(donor, 0, edit::PoseTime{});
    const auto at = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
    for (u32 ms = 0; ms <= 1000; ms += 7) {
        const edit::NodePose ourPose = edit::PoseNodes(ours, 0, edit::PoseTime{walk, ms, 0});
        const edit::NodePose theirPose = edit::PoseNodes(donor, 0, edit::PoseTime{options.clips[0], ms, 0});
        for (u32 n = 0; n < ours.models[0].nodes.size(); ++n) {
            const u32 s = map.source[n];
            INFO("node " << ours.models[0].nodes.nodes[n].name << " at " << ms);
            // A smooth curve rounds the donor's linear corner at 500 ms by a degree.
            CHECK(Degrees(WorldTurn(ourRest.frame[n], ourPose.frame[n]),
                          WorldTurn(theirRest.frame[s], theirPose.frame[s])) < 1.5f);
        }
        INFO("travel at " << ms);
        CHECK(((at(ourPose.frame[0]) - at(ourRest.frame[0])) - (at(theirPose.frame[0]) - at(theirRest.frame[0])))
                  .length() < 0.1f);
    }
}

TEST_CASE("A transfer carries our own channels from our animation of that name", "[workshop]") {
    // Only the spine is driven; the arms and the body keep what our Walk
    // keys, or a classic model's hidden gore would show in every new clip.
    wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), true, Vector3f{0, 0, 1}));
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    for (u32 n = 0; n < map.source.size(); ++n)
        if (n != 1) {
            map.source[n] = wem::kInvalidNode;
            map.how[n] = edit::NodeMatch::None;
        }
    const u32 ourWalk = ClipNamed(ours, "Walk");
    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Walk")};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    const u32 walk = report.landed.front();
    REQUIRE(walk != ourWalk);
    for (const u32 ms : {0u, 300u, 500u, 900u}) {
        const edit::NodePose made = edit::PoseNodes(ours, 0, edit::PoseTime{walk, ms, 0});
        const edit::NodePose own = edit::PoseNodes(ours, 0, edit::PoseTime{ourWalk, ms, 0});
        for (const u32 n : {0u, 2u, 3u}) {
            INFO("node " << n << " at " << ms);
            // Our Walk keeps its window on the timeline and the new clip is
            // its own: the two round the same keys a hair apart.
            CHECK(Degrees(made.r[n], own.r[n]) < 0.1f);
        }
        CHECK((made.t[0] - own.t[0]).length() < 1e-4f);
    }
}

TEST_CASE("Match Bind points our bones where the donor's point at rest", "[workshop]") {
    // Our arms hang 45 degrees down; the donor's are straight out. At the
    // donor's rest ours stand straight out too.
    std::vector<Joint> hanging = Figure(kOurs, true, 1.0f);
    hanging[3].pivot = Vector3f{0, 24.14f, 75.86f};
    hanging[4].pivot = Vector3f{0, 38.28f, 61.72f};
    wem::Document ours = Document(Model(hanging, false, {}));
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Stand")};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    const edit::NodePose pose = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), 0, 0});
    const auto origin = [&](u32 n) {
        return Vector3f{pose.frame[n].data[3][0], pose.frame[n].data[3][1], pose.frame[n].data[3][2]};
    };
    const Vector3f upper = (origin(3) - origin(2)).normalized();
    CHECK(upper.y == Approx(1.0f).margin(1e-3));
    CHECK(upper.z == Approx(0.0f).margin(1e-3));
}

TEST_CASE("A bone the donor moves under its parent moves as far under ours", "[workshop]") {
    // The donor's hand slides along its forearm through the Walk, as an eyelid
    // blinks or a hip sways: ours, twice the size, slides twice as far.
    mdx::Model moving = Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0});
    moving.bones[4].node.translationTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {2000, 3000}, {Vector3f{0, 0, 0}, Vector3f{0, 3, 6}});
    const wem::Document donor = Document(moving);
    const u32 donorWalk = ClipNamed(donor, "Walk");
    for (const bool rootMotion : {true, false}) {
        DYNAMIC_SECTION("root motion " << (rootMotion ? "on" : "off")) {
            wem::Document ours = Document(Model(Figure(kOurs, true, 2.0f), false, {}));
            const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
            edit::AnimTransferOptions options;
            options.matchBind = false;
            options.reduceDegrees = 0.0f;
            options.rootMotion = rootMotion;
            options.clips = {donorWalk};
            const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
            REQUIRE(report.ok());
            for (const u32 ms : {0u, 300u, 700u, 1000u}) {
                INFO("at " << ms);
                const edit::NodePose made = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), ms, 0});
                const edit::NodePose theirs = edit::PoseNodes(donor, 0, edit::PoseTime{donorWalk, ms, 0});
                // The forearm above turns as the donor's does, so the slide
                // reads the same in its frame.
                CHECK((made.t[4] - theirs.t[4] * 2.0f).length() < 0.02f);
                // A bone the donor only turns is not moved.
                CHECK(made.t[3].length() < 1e-4f);
                // The body's travel is the option's alone.
                CHECK((made.t[0] - (rootMotion ? theirs.t[0] * 2.0f : Vector3f{0, 0, 0})).length() < 0.02f);
            }
        }
    }
}

TEST_CASE("Two models on one skeleton are measured from their bind, whatever their Stands", "[workshop]") {
    // Ours is new: its Stand is its bind. The donor's Stand holds an arm up.
    // Measured from the Stands, that arm would hang as far down in every clip.
    const Quaternion raised = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 1.0f);
    mdx::Model posed = Model(Figure(kBiped, true, 1.0f), true, Vector3f{0, 0, 1});
    posed.bones[5].node.rotationTracks =
        MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {0, 1000}, {raised, raised});
    const wem::Document donor = Document(posed);
    wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), false, {}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    edit::AnimTransferOptions options;
    options.reduceDegrees = 0.0f;
    options.fromStand = true;
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    CHECK_FALSE(report.fromStand);
    REQUIRE(report.landed.size() == 2);
    const edit::NodePose ourRest = edit::PoseNodes(ours, 0, edit::PoseTime{});
    const edit::NodePose theirRest = edit::PoseNodes(donor, 0, edit::PoseTime{});
    for (u32 brought = 0; brought < 2; ++brought) {
        const u32 donorClip = ClipNamed(donor, brought == 0 ? "Stand" : "Walk");
        for (const u32 ms : {0u, 400u, 1000u}) {
            const edit::NodePose ourPose = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed[brought], ms, 0});
            const edit::NodePose theirPose = edit::PoseNodes(donor, 0, edit::PoseTime{donorClip, ms, 0});
            for (u32 n = 0; n < ours.models[0].nodes.size(); ++n) {
                INFO(ours.clips[report.landed[brought]].name << ", node " << n << " at " << ms);
                CHECK(Degrees(WorldTurn(ourRest.frame[n], ourPose.frame[n]),
                              WorldTurn(theirRest.frame[map.source[n]], theirPose.frame[map.source[n]])) < 0.1f);
            }
        }
    }
}

TEST_CASE("A donor bound leaning is measured from the Stands, where both stand", "[workshop]") {
    // The donor's rig was modelled tipped about its pelvis, and its Stand
    // stands it up. Ours is bound upright with a Stand that is its bind.
    const Quaternion tip = Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.7f);
    wem::Transform undo;
    undo.rotation = tip;
    const Quaternion upright = wem::Inverse(undo).rotation.normalized();
    // Where the joints stand once tipped: the sampler says, so no sense is assumed.
    mdx::Model tipping = Model(Figure(kBiped, true, 1.0f), false, {});
    tipping.bones[0].node.rotationTracks = MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {0, 1000}, {tip, tip});
    const wem::Document tipped = Document(tipping);
    const edit::NodePose leaning = edit::PoseNodes(tipped, 0, edit::PoseTime{ClipNamed(tipped, "Stand"), 0, 0});
    std::vector<Joint> bound = Figure(kBiped, true, 1.0f);
    for (u32 j = 0; j < bound.size(); ++j)
        bound[j].pivot = Vector3f{leaning.frame[j].data[3][0], leaning.frame[j].data[3][1], leaning.frame[j].data[3][2]};
    REQUIRE(std::abs(bound[1].pivot.x) > 5.0f);
    mdx::Model standing = Model(bound, false, {});
    standing.bones[0].node.rotationTracks =
        MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {0, 1000}, {upright, upright});
    const wem::Document donor = Document(standing);

    wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), false, {}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    edit::AnimTransferOptions options;
    options.reduceDegrees = 0.0f;
    options.fromStand = true;
    options.clips = {ClipNamed(donor, "Stand")};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    CHECK(report.fromStand);
    // The donor's Stand stands, and so does ours: nothing tips back.
    const edit::NodePose ourRest = edit::PoseNodes(ours, 0, edit::PoseTime{});
    const edit::NodePose made = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), 500, 0});
    for (u32 n = 0; n < ours.models[0].nodes.size(); ++n) {
        INFO("node " << n);
        CHECK(Degrees(WorldTurn(ourRest.frame[n], made.frame[n]), Quaternion::identity()) < 0.1f);
    }

    // Unticked, as it starts, the binds it is: ours tips back as far as the
    // donor's Stand does.
    wem::Document forced = Document(Model(Figure(kOurs, true, 1.0f), false, {}));
    options.fromStand = edit::AnimTransferOptions{}.fromStand;
    const edit::AnimTransferReport plain = edit::TransferAnimations(forced, 0, donor, 0, map, options);
    REQUIRE(plain.ok());
    CHECK_FALSE(plain.fromStand);
    const edit::NodePose back = edit::PoseNodes(forced, 0, edit::PoseTime{plain.landed.front(), 500, 0});
    CHECK(Degrees(WorldTurn(ourRest.frame[1], back.frame[1]), Quaternion::identity()) > 30.0f);
}

TEST_CASE("The figures' heights are their matched joints', not a backdrop's", "[workshop]") {
    // A portrait model's backdrop is a bone far overhead that nothing of ours
    // answers to. Counted, the donor is sixteen times its height and every
    // move arrives a sixteenth as long.
    std::vector<Joint> staged = Figure(kBiped, true, 1.0f);
    staged.push_back({"Portrait_Background", 0, Vector3f{-300, 0, 800}});
    const wem::Document donor = Document(Model(staged, true, Vector3f{1, 0, 0}));
    wem::Document ours = Document(Model(Figure(kOurs, true, 2.0f), false, {}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    REQUIRE(map.matched() == 8);
    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Walk")};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    CHECK(report.heightRatio == Approx(2.0f));
}

TEST_CASE("Match Bind leaves a nameless bone over one handle as it is bound", "[workshop]") {
    // A jaw over its one lip bone, named nothing a rig record reads: the line
    // between the two is where the rig put them, not where a limb points, and
    // aiming ours along the donor's opens the mouth.
    std::vector<Joint> ourFace = Figure(kOurs, true, 1.0f);
    ourFace.push_back({"biped_bone11", 1, Vector3f{5, 0, 75}});
    ourFace.push_back({"biped_bone12", 8, Vector3f{10, 0, 74}});
    std::vector<Joint> theirFace = Figure(kBiped, true, 1.0f);
    theirFace.push_back({"biped_bone11", 1, Vector3f{0, 0, 78}});
    theirFace.push_back({"biped_bone12", 8, Vector3f{10, 0, 72}});
    wem::Document ours = Document(Model(ourFace, false, {}));
    const wem::Document donor = Document(Model(theirFace, true, Vector3f{1, 0, 0}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    REQUIRE(map.source[8] == 8);
    REQUIRE(map.source[9] == 9);
    REQUIRE(ours.models[0].nodes.nodes[8].rig.role == wem::RigRole::None);
    edit::AnimTransferOptions options;
    REQUIRE(options.matchBind);
    options.clips = {ClipNamed(donor, "Stand")};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    const edit::NodePose ourRest = edit::PoseNodes(ours, 0, edit::PoseTime{});
    const edit::NodePose pose = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), 0, 0});
    CHECK(Degrees(WorldTurn(ourRest.frame[8], pose.frame[8]), Quaternion::identity()) < 0.01f);
    CHECK(Degrees(WorldTurn(ourRest.frame[9], pose.frame[9]), Quaternion::identity()) < 0.01f);
}

TEST_CASE("An animation's name matches whatever spaces an exporter left around it", "[workshop]") {
    // `Stand ` is the Stand to the game, and to a Union.
    wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), true, Vector3f{0, 0, 1}));
    wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    const u32 donorWalk = ClipNamed(donor, "Walk");
    donor.clips[donorWalk].name = "Walk ";
    const u32 ourWalk = ClipNamed(ours, "Walk");
    const usize clips = ours.clips.size();
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    edit::AnimTransferOptions options;
    options.mode = edit::TransferMode::Union;
    options.clips = {donorWalk};
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    CHECK(report.replaced == 1);
    CHECK(report.added == 0);
    CHECK(ours.clips.size() == clips);
    CHECK(report.landed.front() == ourWalk);
}

TEST_CASE("Union lands in place, Add appends, and the journal undoes both to the byte", "[workshop]") {
    edit::EditSession session(Document(Model(Figure(kOurs, true, 1.0f), true, Vector3f{0, 0, 1})),
                              wem::ProfileId::Wc3Classic);
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    const edit::NodeEquivalence map = edit::MatchNodes(session.Document().models[0], donor.models[0]);
    const wem::Document before = session.Document();
    const usize clips = before.clips.size();
    const u32 walk = ClipNamed(before, "Walk");

    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Walk")};
    options.mode = edit::TransferMode::Union;
    edit::AnimTransferReport report;
    edit::AnimTransferEdit edit =
        edit::TransferAnimationsEdit(session.Document(), 0, donor, 0, map, options, &report);
    REQUIRE(report.ok());
    CHECK(report.replaced == 1);
    CHECK(report.landed.front() == walk);
    CHECK(session.Document().clips.size() == clips);
    const wem::Document replaced = session.Document();
    REQUIRE(session.Commit(std::move(edit)));

    options.mode = edit::TransferMode::Add;
    options.clips.clear();
    edit = edit::TransferAnimationsEdit(session.Document(), 0, donor, 0, map, options, &report);
    REQUIRE(report.added == 2);
    CHECK(session.Document().clips.size() == clips + 2);
    REQUIRE(session.Commit(std::move(edit)));

    REQUIRE(session.Undo());
    CHECK(session.Document().clips.size() == replaced.clips.size());
    REQUIRE(session.Undo());
    CHECK(session.Document().clips.size() == before.clips.size());
    CHECK(session.Document().models[0].animChannels.channels.size() ==
          before.models[0].animChannels.channels.size());
    REQUIRE(session.Redo());
    REQUIRE(session.Redo());
    CHECK(session.Document().clips.size() == clips + 2);
}

TEST_CASE("Replace keeps only what was brought, and the journal gives the rest back", "[workshop]") {
    edit::EditSession session(Document(Model(Figure(kOurs, true, 1.0f), true, Vector3f{0, 0, 1})),
                              wem::ProfileId::Wc3Classic);
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    const edit::NodeEquivalence map = edit::MatchNodes(session.Document().models[0], donor.models[0]);
    const wem::Document before = session.Document();
    // A test pose on our Stand, which the Replace removes.
    session.Document().models[0].testPoses.push_back(wem::TestPose{});
    session.Document().models[0].testPoses.back().clip = ClipNamed(before, "Stand");
    const u32 walk = ClipNamed(before, "Walk");

    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Walk")};
    options.mode = edit::TransferMode::Replace;
    edit::AnimTransferReport report;
    edit::AnimTransferEdit edit =
        edit::TransferAnimationsEdit(session.Document(), 0, donor, 0, map, options, &report);
    REQUIRE(report.ok());
    CHECK(report.replaced == 1);
    CHECK(report.removed == 1);
    const wem::Document& after = session.Document();
    REQUIRE(after.clips.size() == 1);
    CHECK(after.clips[report.landed.front()].name == "Walk");
    CHECK(ClipNamed(after, "Stand") == wem::kInvalidIndex);
    CHECK(after.models[0].testPoses.front().clip == wem::kInvalidIndex);
    REQUIRE(session.Commit(std::move(edit)));

    REQUIRE(session.Undo());
    CHECK(session.Document().clips.size() == before.clips.size());
    CHECK(ClipNamed(session.Document(), "Walk") == walk);
    CHECK(session.Document().models[0].testPoses.front().clip == ClipNamed(before, "Stand"));
    REQUIRE(session.Redo());
    CHECK(session.Document().clips.size() == 1);
}

TEST_CASE("A watched transfer tells its steps, and a cancelled one gives no edit", "[workshop]") {
    const wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), true, Vector3f{0, 0, 1}));
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    edit::AnimTransferOptions options;
    options.reduceDegrees = 0.5f;

    edit::AnimTransferWatch watch;
    u32 last = 0;
    u32 steps = 0;
    bool forward = true;
    watch.progress = [&](u32 done, u32 total) {
        forward = forward && done >= last && done <= total;
        last = done;
        steps = total;
    };
    std::atomic<u32> asked{0};
    watch.cancelled = [&] {
        ++asked;
        return false;
    };
    wem::Document watched = ours;
    edit::AnimTransferReport report;
    CHECK_FALSE(edit::TransferAnimationsEdit(watched, 0, donor, 0, map, options, &report, watch).empty());
    CHECK(report.ok());
    CHECK(forward);
    CHECK(steps > 0);
    CHECK(last == steps);

    // At the first question and in the middle: never an edit.
    const u32 questions = asked;
    REQUIRE(questions > 2);
    watch.progress = nullptr;
    for (const u32 stop : {1u, questions / 2}) {
        CAPTURE(stop);
        asked = 0;
        watch.cancelled = [&] { return ++asked >= stop; };
        wem::Document stopped = ours;
        CHECK(edit::TransferAnimationsEdit(stopped, 0, donor, 0, map, options, &report, watch).empty());
        CHECK(report.cancelled);
        CHECK_FALSE(report.ok());
        CHECK(report.refusal == nullptr);
    }
}

TEST_CASE("A transfer with nothing matched is refused and writes nothing", "[workshop]") {
    wem::Document ours = Document(Model(Figure(kOurs, true, 1.0f), false, {}));
    const wem::Document donor = Document(Model(Figure(kBiped, true, 1.0f), true, Vector3f{1, 0, 0}));
    edit::NodeEquivalence none;
    none.source.assign(ours.models[0].nodes.size(), wem::kInvalidNode);
    none.how.assign(ours.models[0].nodes.size(), edit::NodeMatch::None);
    const usize clips = ours.clips.size();
    const edit::AnimTransferReport report =
        edit::TransferAnimations(ours, 0, donor, 0, none, edit::AnimTransferOptions{});
    CHECK_FALSE(report.ok());
    CHECK(ours.clips.size() == clips);
}

// A real pair, by hand: WDX_WORKSHOP_TARGET and WDX_WORKSHOP_DONOR name two
// `.mdx`. Prints the match, the fit, and each driven bone's worst turn off the
// donor's (Match Bind off, so the two should agree to the solver's precision).
TEST_CASE("Corpus pair transfer report", "[.workshop-corpus]") {
    const char* targetPath = std::getenv("WDX_WORKSHOP_TARGET");
    const char* donorPath = std::getenv("WDX_WORKSHOP_DONOR");
    if (!targetPath || !donorPath)
        SKIP("set WDX_WORKSHOP_TARGET and WDX_WORKSHOP_DONOR");
    const auto read = [](const char* path) {
        // `sd:units\...`: a classic model out of the Warcraft III storage.
        if (std::string(path).rfind("sd:", 0) == 0) {
            io::FileContentProvider provider;
            provider.SetGame(ProductId::Wc3);
            provider.SetArtTier(Wc3ArtTier::Classic);
            const std::optional<std::vector<u8>> bytes = provider.ReadFile(path + 3);
            REQUIRE(bytes);
            wem::Result<wem::Document> result =
                wem::MdxConverter{}.importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
            REQUIRE(result.ok());
            wem::Document document = std::move(*result.value);
            for (wem::Model& m : document.models)
                wem::EnsureRig(m);
            return document;
        }
        // The app's own read: the renderer's adapter and `ExportModelToWem`.
        if (std::getenv("WDX_WORKSHOP_ADAPTER")) {
            const edit::DonorModel loaded = edit::LoadDonorModel(path, nullptr);
            REQUIRE(loaded.ok());
            return wem::Document(*loaded.document);
        }
        std::ifstream in(path, std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string name(path);
        wem::Result<wem::Document> result = name.ends_with(".m3") ? wem::M3Converter{}.importFromBytes(bytes)
                                                                  : wem::MdxConverter{}.importFromBytes(bytes);
        REQUIRE(result.ok());
        wem::Document document = std::move(*result.value);
        if (document.models[0].nodes.rig != wem::RigConvention::PivotRelative)
            REQUIRE(wem::RetargetSkeleton(document, wem::ProfileId::Wc3Reforged).ok);
        for (wem::Model& m : document.models)
            wem::EnsureRig(m);
        return document;
    };
    wem::Document ours = read(targetPath);
    const wem::Document donor = read(donorPath);
    const edit::NodeEquivalence map = edit::MatchNodes(ours.models[0], donor.models[0]);
    const wem::NodeTree& tree = ours.models[0].nodes;
    const wem::NodeTree& theirs = donor.models[0].nodes;
    if (std::getenv("WDX_WORKSHOP_DONOR_TREE"))
        for (u32 n = 0; n < theirs.size(); ++n)
            std::printf("  donor %-32s parent %-28s %s/%s/%s\n", theirs.nodes[n].name.c_str(),
                        theirs.nodes[n].parent < theirs.size() ? theirs.nodes[theirs.nodes[n].parent].name.c_str() : "-",
                        wem::ToString(theirs.nodes[n].rig.role), wem::ToString(theirs.nodes[n].rig.side),
                        wem::ToString(theirs.nodes[n].kind));
    for (u32 n = 0; n < tree.size(); ++n)
        if (edit::TransfersNode(tree.nodes[n]))
            std::printf("  %-32s <- %-32s %d  %s/%s\n", tree.nodes[n].name.c_str(),
                        map.source[n] < theirs.size() ? theirs.nodes[map.source[n]].name.c_str() : "-",
                        static_cast<int>(map.how[n]), wem::ToString(tree.nodes[n].rig.role),
                        wem::ToString(tree.nodes[n].rig.side));
    edit::AnimTransferOptions options;
    options.matchBind = std::getenv("WDX_WORKSHOP_BIND") != nullptr;
    if (!std::getenv("WDX_WORKSHOP_REDUCE"))
        options.reduceDegrees = 0.0f;
    if (std::getenv("WDX_WORKSHOP_STAND"))
        options.fromStand = true;
    const edit::AnimTransferOptions asPanel;
    u32 donorClip = edit::TransferableClips(donor, 0).front();
    if (const char* clipName = std::getenv("WDX_WORKSHOP_CLIP"))
        donorClip = ClipNamed(donor, clipName);
    REQUIRE(donorClip != wem::kInvalidIndex);
    options.clips = {donorClip};
    const auto started = std::chrono::steady_clock::now();
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    std::printf("clip %s: %u keys, facing %.1f, height x%.3f, %s, %.1f ms\n", donor.clips[donorClip].name.c_str(),
                report.keys, report.facingDegrees, report.heightRatio, report.fromStand ? "from Stand" : "from bind",
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - started).count());
    const edit::NodePose ourRest = edit::PoseNodes(ours, 0, edit::PoseTime{});
    const edit::NodePose theirRest = edit::PoseNodes(donor, 0, edit::PoseTime{});
    const f32 facing = report.facingDegrees / 57.2957795f;
    const Quaternion face = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, facing);
    f32 worst = 0.0f;
    std::string worstName;
    for (u32 ms = 0; ms <= edit::Milliseconds(donor.clips[donorClip].duration); ms += 97) {
        const edit::NodePose ourPose = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), ms, 0});
        const edit::NodePose theirPose = edit::PoseNodes(donor, 0, edit::PoseTime{donorClip, ms, 0});
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 s = map.source[n];
            if (s >= theirs.size() || !edit::TransfersNode(tree.nodes[n]))
                continue;
            const Quaternion mine = WorldTurn(ourRest.frame[n], ourPose.frame[n]);
            const Quaternion want = WorldTurn(theirRest.frame[s], theirPose.frame[s]);
            f32 off = 0.0f;
            for (const Vector3f& axis : {Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}}) {
                wem::Transform f;
                f.rotation = face;
                const Vector3f theirAxis = wem::TransformPoint(wem::Inverse(f), axis);
                const Vector3f expected = wem::TransformPoint(f, Apply(want, theirAxis));
                off = std::max(off, (Apply(mine, axis) - expected).length());
            }
            if (options.matchBind && ms == 0 && tree.nodes[n].rig.role != wem::RigRole::None)
                std::printf("  bind %-28s ours %.1f deg, donor %.1f deg off rest\n", tree.nodes[n].name.c_str(),
                            Degrees(mine, Quaternion::identity()), Degrees(want, Quaternion::identity()));
            if (off > worst) {
                worst = off;
                worstName = tree.nodes[n].name;
            }
        }
    }
    std::printf("worst axis error %.4f at %s\n", worst, worstName.c_str());

    // Where each joint stands against the donor's, faced and scaled: two
    // models on one skeleton agree to the solver's precision.
    {
        const auto at = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
        wem::Transform f;
        f.rotation = face;
        std::vector<std::pair<f32, u32>> off(tree.size(), {0.0f, 0u});
        for (u32 ms = 0; ms <= edit::Milliseconds(donor.clips[donorClip].duration); ms += 33) {
            const edit::NodePose ourPose = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), ms, 0});
            const edit::NodePose theirPose = edit::PoseNodes(donor, 0, edit::PoseTime{donorClip, ms, 0});
            for (u32 n = 0; n < tree.size(); ++n) {
                const u32 s = map.source[n];
                if (s >= theirs.size() || !edit::TransfersNode(tree.nodes[n]))
                    continue;
                const Vector3f expected = wem::TransformPoint(f, at(theirPose.frame[s])) * report.heightRatio;
                const f32 away = (at(ourPose.frame[n]) - expected).length();
                if (away > off[n].first)
                    off[n] = {away, ms};
            }
        }
        std::vector<u32> byOff;
        for (u32 n = 0; n < tree.size(); ++n)
            if (off[n].first > 0.0f)
                byOff.push_back(n);
        std::sort(byOff.begin(), byOff.end(), [&](u32 a, u32 b) { return off[a].first > off[b].first; });
        const u32 shown = std::getenv("WDX_WORKSHOP_ALL") ? static_cast<u32>(byOff.size()) : 12u;
        for (u32 i = 0; i < byOff.size() && i < shown; ++i)
            std::printf("  place %-28s %7.2f off the donor's at %u ms\n", tree.nodes[byOff[i]].name.c_str(),
                        off[byOff[i]].first, off[byOff[i]].second);
    }

    // The nodes of ours WDX_WORKSHOP_TRACE names, comma-separated: what the
    // donor's node plays in its own frame, and what ours came to play.
    if (const char* trace = std::getenv("WDX_WORKSHOP_TRACE")) {
        const std::string wanted = "," + std::string(trace) + ",";
        const u32 length = edit::Milliseconds(donor.clips[donorClip].duration);
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 s = map.source[n];
            if (s >= theirs.size() || wanted.find("," + tree.nodes[n].name + ",") == std::string::npos)
                continue;
            std::printf("  trace %s <- %s\n", tree.nodes[n].name.c_str(), theirs.nodes[s].name.c_str());
            for (u32 k = 0; k <= 10; ++k) {
                const u32 ms = length * k / 10;
                const edit::NodePose mine = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), ms, 0});
                const edit::NodePose other = edit::PoseNodes(donor, 0, edit::PoseTime{donorClip, ms, 0});
                std::printf("    %5u ms  theirs t (%6.2f %6.2f %6.2f) r (%5.2f %5.2f %5.2f %5.2f) | ours t (%6.2f %6.2f %6.2f) "
                            "r (%5.2f %5.2f %5.2f %5.2f)\n",
                            ms, other.t[s].x, other.t[s].y, other.t[s].z, other.r[s].x, other.r[s].y, other.r[s].z,
                            other.r[s].w, mine.t[n].x, mine.t[n].y, mine.t[n].z, mine.r[n].x, mine.r[n].y, mine.r[n].z,
                            mine.r[n].w);
            }
        }
    }

    // Noise: each bone's world path, 10 ms apart, against the donor bone's.
    // A clean bake walks as far as the donor does; jitter walks further.
    const u32 durationMs = edit::Milliseconds(donor.clips[donorClip].duration);
    std::vector<f32> ourPath(tree.size(), 0.0f);
    std::vector<f32> theirPath(theirs.size(), 0.0f);
    std::vector<f32> ourTravel(tree.size(), 0.0f);
    std::vector<f32> theirTravel(theirs.size(), 0.0f);
    edit::NodePose ourLast = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), 0, 0});
    edit::NodePose theirLast = edit::PoseNodes(donor, 0, edit::PoseTime{donorClip, 0, 0});
    for (u32 ms = 10; ms <= durationMs; ms += 10) {
        const edit::NodePose ourPose = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), ms, 0});
        const edit::NodePose theirPose = edit::PoseNodes(donor, 0, edit::PoseTime{donorClip, ms, 0});
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 s = map.source[n];
            if (s >= theirs.size() || !edit::TransfersNode(tree.nodes[n]))
                continue;
            ourPath[n] += Degrees(WorldTurn(ourLast.frame[n], ourPose.frame[n]), Quaternion::identity());
            theirPath[s] += Degrees(WorldTurn(theirLast.frame[s], theirPose.frame[s]), Quaternion::identity());
            const auto at = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
            ourTravel[n] += (at(ourPose.frame[n]) - at(ourLast.frame[n])).length();
            theirTravel[s] += (at(theirPose.frame[s]) - at(theirLast.frame[s])).length() * report.heightRatio;
        }
        ourLast = ourPose;
        theirLast = theirPose;
    }
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 s = map.source[n];
        if (s >= theirs.size() || !edit::TransfersNode(tree.nodes[n]))
            continue;
        const f32 turnRatio = theirPath[s] > 1.0f ? ourPath[n] / theirPath[s] : 1.0f;
        const f32 moveRatio = theirTravel[s] > 1e-3f ? ourTravel[n] / theirTravel[s] : 1.0f;
        if (std::abs(turnRatio - 1.0f) > 0.1f || std::abs(moveRatio - 1.0f) > 0.1f || std::getenv("WDX_WORKSHOP_ALL"))
            std::printf("  path %-28s turn %7.1f vs %7.1f deg  move %8.2f vs %8.2f\n", tree.nodes[n].name.c_str(),
                        ourPath[n], theirPath[s], ourTravel[n], theirTravel[s]);
    }

    // What the preview and a save draw: the same bake through the `.mdx` export.
    wem::MdxConverter converter;
    const wem::Result<std::vector<u8>> saved = converter.exportToBytes(ours, ours.defaultProfile, 0);
    REQUIRE(saved.ok());
    const wem::Result<wem::Document> reopened =
        converter.importFromBytes(std::span<const u8>(saved.value->data(), saved.value->size()));
    REQUIRE(reopened.ok());
    u32 reopenedClip = wem::kInvalidIndex;
    for (u32 c = 0; c < reopened.value->clips.size(); ++c)
        if (reopened.value->clips[c].name == donor.clips[donorClip].name)
            reopenedClip = c;
    REQUIRE(reopenedClip != wem::kInvalidIndex);
    f32 exportWorst = 0.0f;
    std::string exportWorstName;
    u32 exportWorstMs = 0;
    for (u32 ms = 0; ms <= durationMs; ms += 5) {
        const edit::NodePose baked = edit::PoseNodes(ours, 0, edit::PoseTime{report.landed.front(), ms, 0});
        const edit::NodePose played = edit::PoseNodes(*reopened.value, 0, edit::PoseTime{reopenedClip, ms, 0});
        for (u32 n = 0; n < tree.size() && n < played.frame.size(); ++n) {
            if (map.source[n] >= theirs.size() || !edit::TransfersNode(tree.nodes[n]))
                continue;
            const f32 off = Degrees(WorldTurn(baked.frame[n], played.frame[n]), Quaternion::identity());
            if (off > exportWorst) {
                exportWorst = off;
                exportWorstName = tree.nodes[n].name;
                exportWorstMs = ms;
            }
        }
    }
    std::printf("export: worst turn %.3f deg at %s, %u ms\n", exportWorst, exportWorstName.c_str(), exportWorstMs);
    if (const char* savePath = std::getenv("WDX_WORKSHOP_SAVE")) {
        wem::Document all = read(targetPath);
        const edit::AnimTransferReport brought = edit::TransferAnimations(all, 0, donor, 0, map, asPanel);
        REQUIRE(brought.ok());
        const wem::Result<std::vector<u8>> bytes = converter.exportToBytes(all, all.defaultProfile, 0);
        REQUIRE(bytes.ok());
        std::ofstream out(savePath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.value->data()), static_cast<std::streamsize>(bytes.value->size()));
        std::printf("saved %u animation(s) to %s (%s)\n", static_cast<u32>(brought.landed.size()), savePath,
                    brought.fromStand ? "from Stand" : "from bind");
    }
    if (!options.matchBind)
        CHECK(worst < 0.02f);
}

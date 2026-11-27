// ============================================================================
// T6 — the re-bind as one journal entry (EDIT_MODE_TPOSE_PLAN.md §9).
//
// A re-bind rewrites vertices, normals, pivots, keys, bind frames, collision
// shapes and every extent at once, so what undo owes is not "an inverse" — an
// inverse re-bind would not come back byte-identical in float32 — but the
// document that was there. That is what is asserted, in the only way that
// leaves nothing out: write the whole document to bytes, edit, undo, write
// again, and compare the two arrays.
//
// One press is one entry, and a press that changed nothing is none.
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <whiteout/models/wem/writer.h>

#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/repose_ik.h"
#include "edit/edit_step.h"
#include "edit/skin_edits.h"
#include "edit/tpose_edits.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

/// A figure with two arms, two legs, a clip that bends every elbow and knee,
/// and a mesh bound across two bones — so the re-bind has blended vertices,
/// keys on several channels and a rest to move. With @p head, a neck and a
/// head on its spine; with @p fingers, three fingers on each hand, curled
/// 50 degrees a joint (EDIT_MODE_TPOSE_NEXT_PLAN.md).
wem::Document Figure(bool head = false, bool fingers = false) {
    mdx::Model source;
    source.version = 800;
    source.modelName = "tpose";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 600;
    source.sequences.push_back(stand);

    std::vector<std::tuple<std::string, u32, Vector3f>> bones = {
        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},
        {"spine_02_bind_jnt", 0, Vector3f{0, 0, 80}},
        {"L_upr_arm_bind_jnt", 1, Vector3f{0, 10, 95}},
        {"L_lwr_arm_bind_jnt", 2, Vector3f{8, 22, 88}},
        {"bone_hand_left", 3, Vector3f{14, 30, 80}},
        {"R_upr_arm_bind_jnt", 1, Vector3f{0, -10, 95}},
        {"R_lwr_arm_bind_jnt", 5, Vector3f{8, -22, 88}},
        {"bone_hand_right", 6, Vector3f{14, -30, 80}},
        {"L_leg_01_bind_jnt", 0, Vector3f{0, 6, 55}},
        {"L_leg_02_bind_jnt", 8, Vector3f{6, 6, 30}},
        {"bone_foot_left", 9, Vector3f{2, 6, 4}},
        {"R_leg_01_bind_jnt", 0, Vector3f{0, -6, 55}},
        {"R_leg_02_bind_jnt", 11, Vector3f{6, -6, 30}},
        {"bone_foot_right", 12, Vector3f{2, -6, 4}},
    };
    if (head) {
        bones.emplace_back("neck_bind_jnt", 1, Vector3f{1, 0, 98});
        bones.emplace_back("bone_head", static_cast<u32>(bones.size() - 1), Vector3f{3, 0, 106});
    }
    if (fingers) {
        // Each hand's fingers run on along its forearm, curling down.
        for (const u32 hand : {4u, 7u}) {
            const Vector3f wrist = std::get<2>(bones[hand]);
            const Vector3f fore = (wrist - std::get<2>(bones[hand - 1])).normalized();
            const Vector3f across = ::whiteout::cross(fore, Vector3f{0, 0, 1}).normalized();
            const Vector3f down = ::whiteout::cross(across, fore).normalized() * -1.0f;
            const std::string side = hand == 4u ? "L" : "R";
            const char* names[] = {"ind", "mid", "rng"};
            for (u32 f = 0; f < 3; ++f) {
                Vector3f at = wrist + fore * 4.0f + across * (1.5f * (static_cast<f32>(f) - 1.0f));
                u32 parent = hand;
                for (u32 k = 0; k < 3; ++k) {
                    const f32 bend = 50.0f * static_cast<f32>(k + 1) * kPi / 180.0f;
                    bones.emplace_back(side + "_" + names[f] + "_finger_0" + std::to_string(k + 1) + "_bind_jnt", parent, at);
                    parent = static_cast<u32>(bones.size() - 1);
                    at = at + (fore * std::cos(bend) + down * std::sin(bend)) * 1.5f;
                }
            }
        }
    }
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node.name = std::get<0>(bones[b]);
        bone.node.objectId = b;
        bone.node.parentId = std::get<1>(bones[b]);
        if (b == 3 || b == 6 || b == 9 || b == 12) {
            mdx::Track<Quaternion>& turn = bone.node.rotationTracks;
            turn.isUsed = true;
            turn.interpolationType = mdx::InterpolationType::Linear;
            for (u32 k = 0; k < 6; ++k) {
                const f32 half = (10.0f + 10.0f * static_cast<f32>(k)) * kPi / 360.0f;
                turn.timestamps.push_back(k * 100);
                turn.keys_data.push_back(Quaternion{0, std::sin(half), 0, std::cos(half)});
            }
            turn.keyCount = turn.timestamps.size();
        }
        source.bones.push_back(bone);
        source.pivotPoints.push_back(std::get<2>(bones[b]));
    }

    mdx::Texture texture;
    texture.fileName = "textures/body.blp";
    source.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    source.materials.push_back(material);
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{6, 18, 90}, Vector3f{10, 26, 84}, Vector3f{12, 24, 86}};
    geoset.vertexNormals.assign(3, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    // Two bones on the same group: a blended vertex, which is the one case a
    // re-bind is not exact for.
    geoset.matrixIndices = {2, 3};
    geoset.matrixGroups = {2};
    geoset.vertexGroups.assign(3, 0);
    source.geosets.push_back(geoset);

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    wem::EnsureRig(imported.value->models.front());
    return std::move(*imported.value);
}

std::vector<u8> Bytes(const wem::Document& document) {
    wem::Writer writer;
    return writer.write(document);
}

} // namespace

namespace {

/// The rules these cases solve under: a strict T, band off. They test the
/// mechanics on rigs already in HD's pose, which the default canon (R§2)
/// would leave alone.
wem::TPoseRules Tee() {
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    return rules;
}

} // namespace

namespace {

/// A correction by hand, as one entry: the turn the gizmo commits, the
/// translation the node holds left as it is.
edit::SkinSetupEdit Correct(wem::Model& model, u32 node, const Quaternion& turn) {
    edit::SkinSetupCapture capture;
    edit::CaptureSkinNodes(capture, model, std::span<const u32>(&node, 1));
    wem::PoseDelta delta = edit::ReposeDeltaOf(model, node);
    delta.rotation = turn;
    edit::WriteReposeDelta(model, node, delta);
    return edit::MakeSkinSetupEdit(model, std::move(capture));
}

} // namespace

TEST_CASE("undo puts the whole document back, byte for byte", "[tpose][edits]") {
    wem::Document document = Figure();
    const std::vector<u8> opened = Bytes(document);
    REQUIRE_FALSE(opened.empty());

    // Solve, store, correct by hand, then make it the rest pose: four presses,
    // four entries, and undo three of them back to the file that was opened.
    const edit::SkinSetupEdit stored =
        edit::StoreTPose(document.models.front(), wem::SolveTPose(document, 0, Tee()));
    REQUIRE_FALSE(stored.empty());
    const std::vector<u8> afterStore = Bytes(document);

    const u32 elbow = [&] {
        const wem::NodeTree& tree = document.models.front().nodes;
        for (u32 n = 0; n < tree.size(); ++n)
            if (tree.nodes[n].name == "L_lwr_arm_bind_jnt")
                return n;
        return wem::kInvalidNode;
    }();
    REQUIRE(elbow != wem::kInvalidNode);
    const edit::SkinSetupEdit corrected = Correct(
        document.models.front(), elbow, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.3f));
    REQUIRE_FALSE(corrected.empty());
    const std::vector<u8> afterCorrect = Bytes(document);

    const wem::TPoseResult pose = edit::StoredTPose(document.models.front());
    const std::vector<wem::Transform> rest = wem::TPoseRest(document.models.front(), pose);
    edit::RebindOutcome bound = edit::MakeRestPose(document, 0, rest);
    REQUIRE(bound.result.ok);
    REQUIRE(bound.result.nodesMoved > 0);
    REQUIRE_FALSE(bound.edit.empty());
    const std::vector<u8> afterRebind = Bytes(document);
    CHECK(afterRebind != afterCorrect);

    // Three undos, in order.
    edit::UndoEdit(document, edit::EditStep{bound.edit}, 0);
    CHECK(Bytes(document) == afterCorrect);
    edit::UndoEdit(document, edit::EditStep{corrected}, 0);
    CHECK(Bytes(document) == afterStore);
    edit::UndoEdit(document, edit::EditStep{stored}, 0);
    CHECK(Bytes(document) == opened);

    // And three redos put every one of them back.
    edit::RedoEdit(document, edit::EditStep{stored}, 0);
    CHECK(Bytes(document) == afterStore);
    edit::RedoEdit(document, edit::EditStep{corrected}, 0);
    CHECK(Bytes(document) == afterCorrect);
    edit::RedoEdit(document, edit::EditStep{bound.edit}, 0);
    CHECK(Bytes(document) == afterRebind);
}

TEST_CASE("the re-bind renumbers nothing", "[tpose][edits]") {
    wem::Document document = Figure();
    const wem::TPoseResult pose = wem::SolveTPose(document, 0, Tee());
    const std::vector<wem::Transform> rest = wem::TPoseRest(document.models.front(), pose);
    const edit::RebindOutcome bound = edit::MakeRestPose(document, 0, rest);
    REQUIRE(bound.result.ok);
    const edit::EditStep step{bound.edit};
    // The four questions `EditStep` makes every alternative answer. A re-bind
    // turns the rig and changes no topology, so all four are no — which is what
    // lets a geometry edit ride inside one.
    CHECK_FALSE(edit::RenumbersNodes(step));
    CHECK_FALSE(edit::RenumbersMeshes(step));
    CHECK_FALSE(edit::RenumbersMaterials(step));
    CHECK_FALSE(edit::RenumbersClips(step));
    CHECK_FALSE(edit::Empty(step));
}

TEST_CASE("a re-bind that moves nothing is not an entry", "[tpose][edits]") {
    wem::Document document = Figure();
    const wem::NodeTree& tree = document.models.front().nodes;
    // The rest the model already has: every node where it stands, no turn.
    std::vector<wem::Transform> rest(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        rest[n].translation = tree.nodes[n].pivot;
    const std::vector<u8> opened = Bytes(document);
    const edit::RebindOutcome bound = edit::MakeRestPose(document, 0, rest);
    CHECK(bound.result.ok);
    CHECK(bound.result.nodesMoved == 0u);
    CHECK(bound.edit.empty());
    CHECK(Bytes(document) == opened);
}

TEST_CASE("a rest of the wrong length leaves the document alone", "[tpose][edits]") {
    wem::Document document = Figure();
    const std::vector<u8> opened = Bytes(document);
    std::vector<wem::Transform> rest(document.models.front().nodes.size() - 1);
    const edit::RebindOutcome bound = edit::MakeRestPose(document, 0, rest);
    CHECK_FALSE(bound.result.ok);
    CHECK(bound.edit.empty());
    CHECK(Bytes(document) == opened);
}

namespace {

u32 Named(const wem::Model& model, const char* name) {
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

/// Every node's posed frame as the preview draws it (the stored pose read as
/// the test pose it is) against @p rest, the library's: the largest gap in
/// position and in rotation, degrees.
std::pair<f32, f32> PreviewOff(const wem::Document& document, const std::vector<wem::Transform>& rest) {
    const wem::Model& model = document.models.front();
    const edit::NodePose posed =
        edit::PoseNodes(document, 0, edit::PoseTime{}, edit::TestPoseDeltas(model, model.tPose));
    f32 moved = 0, turned = 0;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const Matrix44f& frame = posed.frame[n];
        const Vector3f at{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
        moved = std::max(moved, (at - rest[n].translation).length());
        const Quaternion a = wem::FromMatrix(frame).rotation.normalized();
        const Quaternion b = rest[n].rotation.normalized();
        const f32 dot = std::min(1.0f, std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
        turned = std::max(turned, 2.0f * std::acos(dot) * 180.0f / kPi);
    }
    return {moved, turned};
}

} // namespace

TEST_CASE("the preview stands the pose where the solve scored it", "[tpose][correct]") {
    // The stored pose is a test pose (`PoseDelta`: about the pivot, in the
    // parent's space) and the preview draws it as one. The solve, the score
    // and the re-bind read it through `StoredTPose`: every node has to stand
    // in the same place both ways, or what is shown is not what was solved.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    const wem::TPoseResult solved = wem::SolveTPose(document, 0, Tee());
    REQUIRE_FALSE(edit::StoreTPose(model, solved).empty());
    // Turns inside turns, or the order of composition would not matter.
    u32 nested = 0;
    for (const wem::TPoseJoint& joint : solved.joints)
        for (const wem::TPoseJoint& above : solved.joints)
            nested += model.nodes.nodes[joint.node].parent == above.node ? 1u : 0u;
    REQUIRE(nested > 0);
    const auto [moved, turned] = PreviewOff(document, wem::TPoseRest(model, solved));
    CHECK(moved < 1e-3f);
    CHECK(turned < 0.05f);
    // And read back, the stored pose is the solve's.
    const auto [movedBack, turnedBack] = PreviewOff(document, wem::TPoseRest(model, edit::StoredTPose(model)));
    CHECK(movedBack < 1e-3f);
    CHECK(turnedBack < 0.05f);
}

namespace {

Vector3f At(const edit::NodePose& pose, u32 node) {
    const Matrix44f& m = pose.frame[node];
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 DegreesBetween(const Quaternion& a, const Quaternion& b) {
    const f32 dot = std::min(1.0f, std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
    return 2.0f * std::acos(dot) * 180.0f / kPi;
}

Quaternion TurnOf(const edit::NodePose& pose, u32 node) {
    return wem::FromMatrix(pose.frame[node]).rotation.normalized();
}

/// The largest distance any node stands from where @p was stood it.
f32 Drift(const edit::NodePose& was, const edit::NodePose& now) {
    f32 worst = 0;
    for (u32 n = 0; n < was.frame.size(); ++n)
        worst = std::max(worst, (At(now, n) - At(was, n)).length());
    return worst;
}

edit::ReposeDrag Press(const wem::Document& document, u32 node, edit::TransformTool tool, bool mirrored) {
    return edit::PlanReposeIk(document, 0, std::span<const u32>(&node, 1), node, tool, 2, /*autoIk=*/true,
                              mirrored, true);
}

} // namespace

TEST_CASE("Move reaches with a hand or a foot, as Auto IK does", "[tpose][correct]") {
    // R§4.3: the press is the pose the preview draws, the End lands under the
    // drag, the foot keeps the rotation it stood in, and the mirrored partner
    // lands on the mirrored goal — one gesture, both legs.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const u32 foot = Named(model, "bone_foot_left");
    const u32 other = Named(model, "bone_foot_right");
    REQUIRE(foot != wem::kInvalidNode);
    const edit::NodePose was = edit::PoseRepose(document, 0);

    for (const bool mirrored : {false, true}) {
        INFO((mirrored ? "mirrored" : "one side"));
        const edit::ReposeDrag drag = Press(document, foot, edit::TransformTool::Move, mirrored);
        REQUIRE(drag.active());
        CHECK(drag.plan.action == edit::AutoIkAction::Reach);
        CHECK(drag.plan.mirrored.size() == (mirrored ? 1u : 0u));
        // A press that has not moved yet changes nothing: the first frame is
        // the pose as it stood.
        REQUIRE(edit::ApplyReposeIk(document, 0, drag, Matrix44f::identity()));
        CHECK(Drift(was, edit::PoseRepose(document, 0)) < 1e-3f);

        const Vector3f step{6, 3, 8};
        REQUIRE(edit::ApplyReposeIk(document, 0, drag, Matrix44f::translation(step)));
        const edit::NodePose now = edit::PoseRepose(document, 0);
        CHECK((At(now, foot) - (At(was, foot) + step)).length() < 1e-3f);
        CHECK(DegreesBetween(TurnOf(was, foot), TurnOf(now, foot)) < 0.05f);
        if (mirrored)
            CHECK((At(now, other) - (At(was, other) + Vector3f{6, -3, 8})).length() < 1e-3f);
        else
            CHECK((At(now, other) - At(was, other)).length() < 1e-4f);
        for (const u32 n : drag.nodes) {
            bool mine = false;
            for (const wem::TPoseJoint& joint : edit::StoredTPose(model).joints)
                if (joint.node == n)
                    mine = joint.source == wem::TPoseSource::You;
            CHECK(mine);
        }
        // Back to the press for the next round: the drag is a total from it.
        REQUIRE(edit::ApplyReposeIk(document, 0, drag, Matrix44f::identity()));
        CHECK(Drift(was, edit::PoseRepose(document, 0)) < 1e-3f);
    }
}

TEST_CASE("Move swivels a knee, turns a chain, and moves the figure by its Body", "[tpose][correct]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const edit::NodePose was = edit::PoseRepose(document, 0);

    // The knee swings about the hip-to-foot line, and the foot stays.
    const u32 knee = Named(model, "L_leg_02_bind_jnt");
    const u32 foot = Named(model, "bone_foot_left");
    const edit::ReposeDrag swivel = Press(document, knee, edit::TransformTool::Move, false);
    REQUIRE(swivel.active());
    CHECK(swivel.plan.action == edit::AutoIkAction::Swivel);
    REQUIRE(edit::ApplyReposeIk(document, 0, swivel, Matrix44f::translation(Vector3f{0, 6, 0})));
    {
        // A quarter turn about the line: the knee's chord is √2 times how far
        // it stands off the line.
        const u32 hip = Named(model, "L_leg_01_bind_jnt");
        const Vector3f line = (At(was, foot) - At(was, hip)).normalized();
        const Vector3f off = At(was, knee) - At(was, hip);
        const f32 radius = (off - line * off.dot(line)).length();
        REQUIRE(radius > 1e-3f);
        const edit::NodePose now = edit::PoseRepose(document, 0);
        CHECK((At(now, foot) - At(was, foot)).length() < 1e-3f);
        CHECK((At(now, knee) - At(was, knee)).length() > radius);
    }
    REQUIRE(edit::ApplyReposeIk(document, 0, swivel, Matrix44f::identity()));

    // The Body may move now (Q6): the re-bind takes a translation, and the
    // planted feet hold (repose_edits_test measures them).
    const u32 pelvis = Named(model, "pelvis_bind_jnt");
    const edit::ReposeDrag body = Press(document, pelvis, edit::TransformTool::Move, false);
    CHECK(body.active());
    CHECK(body.plan.action == edit::AutoIkAction::Body);
    // Rotate on the Body turns the figure about it, planted feet held.
    const edit::ReposeDrag turn = Press(document, pelvis, edit::TransformTool::Rotate, false);
    if (turn.active()) {
        const Quaternion q = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3f);
        REQUIRE(edit::ApplyReposeIk(document, 0, turn, edit::TurnAboutPoint(q, At(was, pelvis))));
        const edit::NodePose now = edit::PoseRepose(document, 0);
        CHECK((At(now, pelvis) - At(was, pelvis)).length() < 1e-3f);
        CHECK(DegreesBetween(TurnOf(was, pelvis), TurnOf(now, pelvis)) > 10.0f);
        // Held, give or take soft reach near a straight leg — Auto IK's own.
        CHECK((At(now, foot) - At(was, foot)).length() < 0.05f);
    }
}

TEST_CASE("Rotate turns one joint and what hangs from it follows rigidly", "[tpose][correct]") {
    // The stored delta lives in the parent's space, so a turn at the shoulder
    // carries the elbow's and the hand's turns with it: nothing below twists.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const u32 shoulder = Named(model, "L_upr_arm_bind_jnt");
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 hand = Named(model, "bone_hand_left");
    REQUIRE(std::fabs(edit::ReposeDeltaOf(model, elbow).rotation.w) < 0.9999f);
    const edit::NodePose was = edit::PoseRepose(document, 0);

    const Quaternion q = Quaternion::from_axis_angle(Vector3f{0.6f, 0.0f, 0.8f}, 0.6f);
    REQUIRE(edit::TurnReposeJoint(model, shoulder, was, q));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    for (const u32 n : {shoulder, elbow, hand}) {
        INFO(model.nodes.nodes[n].name);
        // Each frame gained exactly the turn, about the shoulder.
        const Quaternion gained =
            wem::FromMatrix(Matrix44f::inverse(was.frame[n]) * now.frame[n]).rotation.normalized();
        CHECK(DegreesBetween(gained, q) < 0.05f);
        const Vector3f from = At(was, n) - At(was, shoulder);
        CHECK((At(now, n) - (At(was, shoulder) + wem::Rotate(q, from))).length() < 1e-3f);
    }

    // It is yours now, and a re-solve keeps it as it stands.
    bool mine = false;
    Quaternion row{0, 0, 0, 1};
    for (const wem::TPoseJoint& joint : edit::StoredTPose(model).joints)
        if (joint.node == shoulder) {
            mine = joint.source == wem::TPoseSource::You;
            row = joint.turn;
        }
    CHECK(mine);
    const wem::TPoseResult again = wem::SolveTPose(document, 0, Tee(), wem::TPoseInputs{model.tPose});
    bool kept = false;
    for (const wem::TPoseJoint& joint : again.joints)
        if (joint.node == shoulder)
            kept = DegreesBetween(joint.turn, row) < 0.01f;
    CHECK(kept);

    // And a correction that puts the node back where it was is no entry at all.
    CHECK(Correct(model, shoulder, edit::ReposeDeltaOf(model, shoulder).rotation).empty());
}

TEST_CASE("lock keeps a joint through a re-solve, reset clears one node", "[tpose][correct]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 knee = Named(model, "R_leg_02_bind_jnt");
    const Quaternion held = edit::ReposeDeltaOf(model, elbow).rotation;
    REQUIRE(std::fabs(held.w) < 0.9999f);

    CHECK_FALSE(edit::LockReposeJoint(model, elbow).empty());
    CHECK(edit::LockReposeJoint(model, elbow).empty()); // already yours
    // Kept as the row the stored pose makes of it, axis and all.
    Quaternion row = Quaternion::identity();
    for (const wem::TPoseJoint& joint : edit::StoredTPose(model).joints)
        if (joint.node == elbow)
            row = joint.turn;
    REQUIRE(DegreesBetween(row, Quaternion::identity()) > 1.0f);
    const wem::TPoseResult again = wem::SolveTPose(document, 0, Tee(), wem::TPoseInputs{model.tPose});
    bool kept = false;
    for (const wem::TPoseJoint& joint : again.joints)
        if (joint.node == elbow)
            kept = joint.source == wem::TPoseSource::You && DegreesBetween(joint.turn, row) < 1e-3f;
    CHECK(kept);

    const Quaternion kneeWas = edit::ReposeDeltaOf(model, knee).rotation;
    REQUIRE(std::fabs(kneeWas.w) < 0.9999f);
    CHECK_FALSE(edit::ResetReposeJoint(model, knee).empty());
    CHECK(edit::ReposeDeltaOf(model, knee) == wem::PoseDelta{});
    CHECK(edit::ReposeSourceOf(model, knee) == wem::TPoseSource::None);
    // Only that node.
    CHECK(DegreesBetween(edit::ReposeDeltaOf(model, elbow).rotation, held) < 1e-4f);
}

TEST_CASE("the wheel's verbs: straighten, mirror, zero", "[tpose][correct]") {
    // R§4.4: each one entry over the selection, on the limb whichever of its
    // joints was picked.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 hand = Named(model, "bone_hand_left");
    const u32 rightHand = Named(model, "bone_hand_right");
    const std::optional<wem::Limb> arm = wem::LimbOf(model.nodes, hand);
    REQUIRE(arm.has_value());
    CHECK(edit::TPoseLimbJoints(model, std::span<const u32>(&elbow, 1)).size() == 3u);

    // Bend it by hand first, so straightening has something to do.
    {
        const edit::ReposeDrag drag = Press(document, hand, edit::TransformTool::Move, false);
        REQUIRE(drag.active());
        REQUIRE(edit::ApplyReposeIk(document, 0, drag, Matrix44f::translation(Vector3f{-4, -3, 5})));
    }
    CHECK_FALSE(edit::StraightenTPoseLimbs(document, 0, std::span<const u32>(&elbow, 1)).empty());
    {
        const std::vector<wem::Transform> now = wem::TPoseRest(model, edit::StoredTPose(model));
        const Vector3f u = (now[arm->lower].translation - now[arm->upper].translation).normalized();
        const Vector3f v = (now[arm->end].translation - now[arm->lower].translation).normalized();
        CHECK(std::acos(std::clamp(u.dot(v), -1.0f, 1.0f)) * 180.0f / kPi < 1.0f);
    }

    // The right arm takes the left's turns, reflected: the two hands stand
    // mirrored across the figure's plane.
    CHECK_FALSE(edit::MirrorTPoseLimbs(document, 0, std::span<const u32>(&rightHand, 1)).empty());
    {
        const std::vector<wem::Transform> now = wem::TPoseRest(model, edit::StoredTPose(model));
        const Vector3f l = now[hand].translation;
        const Vector3f r = now[rightHand].translation;
        CHECK((Vector3f{r.x, -r.y, r.z} - l).length() < 1e-3f);
    }

    // Zero puts the picked joints back, both halves and the source, and
    // leaves the rest. The hand moved as well as turned, so both have to go.
    const std::vector<u32> joints = edit::TPoseLimbJoints(model, std::span<const u32>(&hand, 1));
    wem::PoseDelta moved = edit::ReposeDeltaOf(model, hand);
    moved.translation = Vector3f{2.0f, 1.0f, -1.0f};
    REQUIRE(edit::WriteReposeDelta(model, hand, moved));
    CHECK_FALSE(edit::ZeroReposeJoints(model, joints).empty());
    for (const u32 n : joints) {
        CHECK(edit::ReposeDeltaOf(model, n) == wem::PoseDelta{});
        CHECK(edit::ReposeSourceOf(model, n) == wem::TPoseSource::None);
    }
    const std::optional<wem::Limb> rightArm = wem::LimbOf(model.nodes, rightHand);
    REQUIRE(rightArm.has_value());
    CHECK(std::fabs(edit::ReposeDeltaOf(model, rightArm->upper).rotation.w) < 0.99999f);
}

// ---- EDIT_MODE_TPOSE_NEXT_PLAN.md: the trunk and the fingers through the store

namespace {

/// The nodes of the stored pose a rule turned, by role.
u32 Turned(const wem::Model& model, wem::RigRole role) {
    u32 count = 0;
    for (const wem::TPoseJoint& joint : edit::StoredTPose(model).joints)
        count += model.nodes.nodes[joint.node].rig.role == role && joint.turnDeg > 0.5f ? 1u : 0u;
    return count;
}

} // namespace

TEST_CASE("a second solve on the rest the first made turns nothing", "[tpose][edits][trunk]") {
    // N2: the neck's and the head's bind frames twisted 20 degrees about +Z;
    // solve, make it the rest, solve again. The re-bind turns every node's
    // bind frame with it, so the second solve reads a square trunk and turns
    // none of it. (A strict T's straight legs come back within a degree of
    // where the first left them: the limb solve's, not this rule's.)
    wem::Document document = Figure(true);
    wem::Model& model = document.models.front();
    wem::SeedBindFrames(model.nodes);
    const u32 entry = model.nodes.bindFrameEntry();
    REQUIRE(entry != wem::kInvalidIndex);
    const Quaternion twist = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 20.0f * kPi / 180.0f);
    for (const char* name : {"neck_bind_jnt", "bone_head"}) {
        const u32 n = Named(model, name);
        REQUIRE(n != wem::kInvalidNode);
        model.nodes.nodes[n].poses[entry].rotation = (twist * model.nodes.nodes[n].poses[entry].rotation).normalized();
    }
    const wem::TPoseResult first = wem::SolveTPose(document, 0, Tee());
    REQUIRE(first.trunk.frames);
    REQUIRE(first.trunk.joints >= 1u);
    const edit::RebindOutcome bound = edit::MakeRestPose(document, 0, wem::TPoseRest(model, first));
    REQUIRE(bound.result.ok);
    const wem::TPoseResult second = wem::SolveTPose(document, 0, Tee());
    const std::vector<u32> trunk = {Named(model, "spine_02_bind_jnt"), Named(model, "neck_bind_jnt"),
                                    Named(model, "bone_head")};
    for (const wem::TPoseJoint& joint : second.joints) {
        INFO(model.nodes.nodes[joint.node].name);
        if (std::find(trunk.begin(), trunk.end(), joint.node) != trunk.end())
            CHECK(joint.turnDeg < 0.5f);
        CHECK(joint.turnDeg < 1.0f);
    }
    CHECK(second.trunk.joints == 0u);
}

TEST_CASE("a stored pose with fingers reads back, and the preview stands it where it was solved",
          "[tpose][edits][fingers]") {
    // N6: three fingers a hand curled 50 degrees a joint, no twin: the canon's
    // relaxed curl bends them. Stored as the test pose, read back through
    // `StoredTPose`, and drawn by the preview, every node stands where the
    // solve put it.
    wem::Document document = Figure(false, true);
    wem::Model& model = document.models.front();
    const wem::TPoseResult solved = wem::SolveTPose(document, 0);
    REQUIRE_FALSE(edit::StoreTPose(model, solved).empty());
    CHECK(Turned(model, wem::RigRole::Digit) > 0u);
    const auto [moved, turned] = PreviewOff(document, wem::TPoseRest(model, solved));
    CHECK(moved < 1e-3f);
    CHECK(turned < 0.05f);
    const auto [movedBack, turnedBack] = PreviewOff(document, wem::TPoseRest(model, edit::StoredTPose(model)));
    CHECK(movedBack < 1e-3f);
    CHECK(turnedBack < 0.05f);
}

TEST_CASE("a re-solve keeps a finger set by hand", "[tpose][edits][fingers]") {
    // N5, through the store: a finger joint corrected by hand is yours, and a
    // second solve keeps it — and the rest of its finger with it — while the
    // other fingers are solved again.
    wem::Document document = Figure(false, true);
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0)).empty());
    const u32 finger = Named(model, "L_mid_finger_02_bind_jnt");
    REQUIRE(finger != wem::kInvalidNode);
    const Quaternion set = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.4f);
    REQUIRE_FALSE(Correct(model, finger, set).empty());
    REQUIRE(edit::ReposeSourceOf(model, finger) == wem::TPoseSource::You);
    const wem::TPoseResult again = wem::SolveTPose(document, 0, {}, wem::TPoseInputs{model.tPose});
    bool kept = false;
    for (const wem::TPoseJoint& joint : again.joints)
        kept = kept || (joint.node == finger && joint.source == wem::TPoseSource::You);
    CHECK(kept);
    u32 others = 0;
    for (const wem::TPoseJoint& joint : again.joints)
        others += model.nodes.nodes[joint.node].rig.role == wem::RigRole::Digit &&
                          joint.source != wem::TPoseSource::You && joint.turnDeg > 0.5f
                      ? 1u
                      : 0u;
    CHECK(others > 0u);
}

// S6, the pose arms — EDIT_MODE_SKIN_DESIGN.md §9.2, §9.3, §11.
//
// Five claims, in the plan's order:
//
//   1. posing leaves the document byte-identical, and SAVING a pose is one
//      entry — a bone moved to look at a weight is not an edit (§11.1);
//   2. one writer clearing `hostOverrides` keeps the other's, because the
//      Animations live mesh and this workspace share the vector (§11.2);
//   3. a bone with a joint moves through its joint alone, between its limits,
//      and one without gets the two bends and the twist (§9.3, §11.3);
//   4. `RemoveClip` remaps a saved pose's clip, and its undo restores it (C12);
//   5. New Part undoes the bone and the skin together (§9.2).
//
// The sampler half is checked against `PoseNodes` itself, so what the test
// calls a pose is what the markers, the CPU skin and the overrides all see.

#include "edit/anim_clips.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/skin_edits.h"
#include "edit/skin_motion.h"
#include "edit/skin_pose.h"
#include "edit/skin_state.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

/// A quad at @p x, bound wholly to @p bone.
mdx::Geoset Quad(f32 x, u32 bone) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0},
                              Vector3f{x, 1, 0}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(
        {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    geoset.matrixIndices = {bone};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(4, 0);
    return geoset;
}

/// Three bones in a chain up +Z, one helper off the root, and two quads. The
/// chain is what gives a bone a segment to twist about (§11.3).
mdx::Model MakeMdx() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "skinpose";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);

    for (u32 b = 0; b < 3; ++b) {
        mdx::Bone bone;
        bone.node.name = "bone" + std::to_string(b);
        bone.node.objectId = static_cast<i32>(b);
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : static_cast<i32>(b - 1);
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, static_cast<f32>(b)});
    }
    mdx::Helper helper;
    helper.node.name = "helper";
    helper.node.objectId = 3;
    helper.node.parentId = 0;
    model.helpers.push_back(helper);
    model.pivotPoints.push_back(Vector3f{5, 0, 0});

    model.geosets.push_back(Quad(0.0f, 0));
    model.geosets.push_back(Quad(10.0f, 1));

    // One animation, so there is a clip index for a saved pose to name.
    mdx::Sequence walk;
    walk.name = "Walk";
    walk.intervalStart = 0;
    walk.intervalEnd = 1000;
    model.sequences.push_back(walk);
    return model;
}

wem::Document Import() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeMdx());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct Fixture {
    edit::EditSession session{Import(), wem::ProfileId::Wc3Classic};
    std::vector<skinning::PointTable> tables;

    Fixture() {
        Rebuild();
        session.SkinPicks().Resize(static_cast<u32>(Model().meshes.size()));
    }

    void Rebuild() {
        tables.clear();
        for (const wem::Mesh& mesh : Model().meshes)
            tables.push_back(skinning::BuildPointTable(mesh));
    }

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[session.ModelIndex()];
    }
    std::span<const skinning::PointTable> Points() const {
        return tables;
    }
    void SelectAll(u32 mesh) {
        std::vector<u32> all(Model().meshes[mesh].vertexCount());
        for (u32 v = 0; v < all.size(); ++v)
            all[v] = v;
        session.SkinPicks().Of(mesh).SetAll(all);
        session.SkinPicks().primaryMesh = mesh;
        session.SkinPicks().primaryVertex = 0;
    }
};

/// Where the pose puts @p node's origin, in the model's space.
Vector3f OriginOf(const edit::NodePose& pose, u32 node) {
    const Matrix44f& frame = pose.frame[node];
    return Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
}

constexpr u32 kBone0 = 0;
constexpr u32 kBone1 = 1;
constexpr u32 kBone2 = 2;

} // namespace

// ---- 1. Posing writes nothing; saving one is one entry ------------------------

TEST_CASE("S6 posing a bone leaves the document byte-identical", "[skin_pose]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const usize entries = f.session.JournalSize();

    // A hand move lives on the SESSION. Nothing about it reaches the document
    // until it is saved (§11.1, §11.2).
    edit::PoseStripState& strip = f.session.PoseStrip();
    edit::SetDelta(strip.deltas,
                   {kBone1, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, kPi * 0.25f), {0, 0, 0}});
    CHECK(strip.deltas.size() == 1u);
    CHECK_FALSE(strip.AtRest());
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.session.JournalSize() == entries);

    // And it MOVES the model: bone 2 hangs off bone 1, so it turns with it.
    const edit::NodePose rest = edit::PoseNodes(f.Doc(), 0, {});
    const edit::NodePose posed = edit::PoseNodes(f.Doc(), 0, {}, strip.deltas);
    CHECK((OriginOf(rest, kBone2) - OriginOf(posed, kBone2)).length() > 0.1f);
    // Bone 1's own origin is its pivot, which a rotation about that pivot
    // leaves where it was.
    CHECK((OriginOf(rest, kBone1) - OriginOf(posed, kBone1)).length() < 1e-4f);
    // And the bone above it never moved.
    CHECK((OriginOf(rest, kBone0) - OriginOf(posed, kBone0)).length() < 1e-5f);
}

TEST_CASE("S6 Test Pose and each hand move in it are undo steps that leave the document alone", "[skin_pose]") {
    Fixture f;
    const wem::Document original = f.Doc();
    edit::PoseStripState& strip = f.session.PoseStrip();
    // A frame as the host ends one: nothing changed, nothing journalled.
    f.session.RecordSelection(/*acted=*/false, /*held=*/false);
    const usize entries = f.session.JournalSize();

    // In, by a click.
    edit::SetTestPose(strip, true);
    f.session.RecordSelection(true, false);
    CHECK(f.session.JournalSize() == entries + 1);

    // A drag: held while it moves, one entry on its release.
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, kPi * 0.25f);
    edit::SetDelta(strip.deltas, {kBone1, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, kPi * 0.1f), {0, 0, 0}});
    f.session.RecordSelection(false, true);
    edit::SetDelta(strip.deltas, {kBone1, turn, {0, 0, 0}});
    f.session.RecordSelection(false, true);
    f.session.RecordSelection(true, false);
    CHECK(f.session.JournalSize() == entries + 2);
    // None of it is the document's, or makes it unsaved.
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK_FALSE(f.session.Unsaved());

    // What Flex writes over a bone is Flex's, and no step: the hand's is under it.
    edit::HoldForFlex(strip.flexHeld, strip.deltas, kBone2);
    edit::SetDelta(strip.deltas, {kBone2, Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.3f), {0, 0, 0}});
    CHECK(strip.deltas.size() == 2u);
    CHECK(edit::HandDeltas(strip).size() == 1u);
    f.session.RecordSelection(true, false);
    CHECK(f.session.JournalSize() == entries + 2);
    edit::ReleaseFlex(strip.deltas, strip.flexHeld);

    // Back through the move, then out of Test Pose; and forward again.
    REQUIRE(f.session.Undo());
    CHECK(strip.testing);
    CHECK(strip.deltas.empty());
    REQUIRE(f.session.Undo());
    CHECK_FALSE(strip.testing);
    REQUIRE(f.session.Redo());
    REQUIRE(f.session.Redo());
    CHECK(strip.testing);
    REQUIRE(strip.deltas.size() == 1u);
    CHECK(strip.deltas[0].node == kBone1);
    CHECK(strip.deltas[0].rotation.x == turn.x);
    CHECK(wem::SameReflected(f.Doc(), original));

    // Off stands the model at rest and keeps the pose for the next time.
    edit::SetTestPose(strip, false);
    CHECK(strip.AtRest());
    CHECK(strip.deltas.empty());
    edit::SetTestPose(strip, true);
    REQUIRE(strip.deltas.size() == 1u);
    CHECK(strip.deltas[0].rotation.x == turn.x);
}

TEST_CASE("S6 an identity delta is no test pose", "[skin_pose]") {
    // A drag that ends where it started leaves nothing behind, so `deltas`
    // stays empty and the strip does not claim a test pose (§11.2).
    std::vector<edit::NodeDelta> deltas;
    edit::SetDelta(deltas, {kBone1, Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.5f), {0, 0, 0}});
    CHECK(deltas.size() == 1u);
    edit::SetDelta(deltas, {kBone1, {0, 0, 0, 1}, {0, 0, 0}});
    CHECK(deltas.empty());
}

TEST_CASE("S6 saving a test pose is one entry and undoes whole", "[skin_pose]") {
    Fixture f;
    const wem::Document original = f.Doc();
    edit::PoseStripState& strip = f.session.PoseStrip();
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, kPi * 0.5f);
    edit::SetDelta(strip.deltas, {kBone1, turn, {0, 0, 0}});

    const usize entries = f.session.JournalSize();
    f.session.Commit(edit::SaveTestPose(f.Model(), "Bent", 0, 250.0f, strip.deltas));
    CHECK(f.session.JournalSize() == entries + 1);
    REQUIRE(f.Model().testPoses.size() == 1u);
    CHECK(f.Model().testPoses[0].name == "Bent");
    CHECK(f.Model().testPoses[0].clip == 0u);
    CHECK(f.Model().testPoses[0].timeMs == Catch::Approx(250.0f));
    // Every node carries an entry, the identity where it was not moved: a short
    // list would read as a node added since (§11.5).
    for (u32 n = 0; n < f.Model().nodes.size(); ++n)
        CHECK(f.Model().nodes.nodes[n].skin.poseDeltas.size() == 1u);

    // And recalling it gives back the one bone that moved, and only it.
    const std::vector<edit::NodeDelta> recalled = edit::TestPoseDeltas(f.Model(), 0);
    REQUIRE(recalled.size() == 1u);
    CHECK(recalled.front().node == kBone1);

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
    f.session.Redo();
    CHECK(f.Model().testPoses.size() == 1u);
    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("S6 deleting a test pose takes its entry off every node", "[skin_pose]") {
    Fixture f;
    const wem::Document original = f.Doc();
    std::vector<edit::NodeDelta> first;
    edit::SetDelta(first, {kBone1, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.5f), {0, 0, 0}});
    std::vector<edit::NodeDelta> second;
    edit::SetDelta(second, {kBone2, {0, 0, 0, 1}, Vector3f{0, 0, 3}});
    f.session.Commit(edit::SaveTestPose(f.Model(), "One", wem::kInvalidIndex, 0.0f, first));
    f.session.Commit(edit::SaveTestPose(f.Model(), "Two", wem::kInvalidIndex, 0.0f, second));
    REQUIRE(f.Model().testPoses.size() == 2u);

    f.session.Commit(edit::DeleteTestPose(f.Model(), 0));
    REQUIRE(f.Model().testPoses.size() == 1u);
    CHECK(f.Model().testPoses[0].name == "Two");
    for (u32 n = 0; n < f.Model().nodes.size(); ++n)
        CHECK(f.Model().nodes.nodes[n].skin.poseDeltas.size() == 1u);
    // The surviving pose still holds ITS bone, not the deleted one's.
    const std::vector<edit::NodeDelta> left = edit::TestPoseDeltas(f.Model(), 0);
    REQUIRE(left.size() == 1u);
    CHECK(left.front().node == kBone2);

    // `JournalSize` is the whole history, not the cursor: `CanUndo` is what
    // says there is a step left to take.
    while (f.session.CanUndo())
        f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("S6 saving over a name writes the pose rather than doubling it", "[skin_pose]") {
    Fixture f;
    std::vector<edit::NodeDelta> deltas;
    edit::SetDelta(deltas, {kBone1, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.5f), {0, 0, 0}});
    f.session.Commit(edit::SaveTestPose(f.Model(), "Bent", wem::kInvalidIndex, 0.0f, deltas));
    deltas.clear();
    edit::SetDelta(deltas, {kBone2, {0, 0, 0, 1}, Vector3f{0, 0, 2}});
    f.session.Commit(edit::SaveTestPose(f.Model(), "Bent", wem::kInvalidIndex, 0.0f, deltas));
    REQUIRE(f.Model().testPoses.size() == 1u);
    const std::vector<edit::NodeDelta> recalled = edit::TestPoseDeltas(f.Model(), 0);
    REQUIRE(recalled.size() == 1u);
    CHECK(recalled.front().node == kBone2);
}

// ---- 2. Two writers share one override vector (§11.2, C23) --------------------

TEST_CASE("S6 one writer clearing overrides keeps the other's", "[skin_pose]") {
    // The Animations live mesh holds renderer nodes 1 and 2; the Skin
    // workspace's hand pose holds 5. Either emptying the whole vector would
    // take the other's work with it.
    std::vector<NodeOverride> held;
    held.push_back({1, Matrix44f::identity(), true});
    held.push_back({5, Matrix44f::identity(), true});
    held.push_back({2, Matrix44f::identity(), true});

    const std::vector<i32> liveMesh{1, 2};
    edit::ForgetOverrides(held, liveMesh);
    REQUIRE(held.size() == 1u);
    CHECK(held.front().node == 5);

    const std::vector<i32> skin{5};
    edit::ForgetOverrides(held, skin);
    CHECK(held.empty());
    // And forgetting nodes that are not there is not an error.
    edit::ForgetOverrides(held, skin);
    CHECK(held.empty());
}

// ---- 3. A joint is how a bone moves (§9.3, §11.3) ----------------------------

TEST_CASE("S6 a joint limits the stress test to its own motion and range",
          "[skin_pose]") {
    Fixture f;
    wem::Joint joint;
    joint.motion = wem::JointMotion::Spin;
    joint.axis = wem::JointAxis::Z;
    joint.low = -10.0f;
    joint.high = 10.0f;
    f.Model().nodes.nodes[kBone1].skin.joint = joint;

    // A bone that says how it moves moves that way and no other: one stage, and
    // it is the joint's (§9.3).
    const std::vector<edit::FlexState> jointed =
        edit::StressStages(f.Model().nodes, kBone1, f.Model().nodes.nodes[kBone1].skin);
    REQUIRE(jointed.size() == 1u);
    CHECK(jointed.front().motion == wem::JointMotion::Spin);
    CHECK(jointed.front().axis == edit::FlexAxis::Z);

    // Any other bone: a bend about each of the two axes across it, then a twist.
    const std::vector<edit::FlexState> plain =
        edit::StressStages(f.Model().nodes, kBone0, f.Model().nodes.nodes[kBone0].skin);
    REQUIRE(plain.size() == 3u);
    CHECK(plain[0].motion == wem::JointMotion::Bend);
    CHECK(plain[1].motion == wem::JointMotion::Bend);
    CHECK(plain[2].motion == wem::JointMotion::Twist);
    CHECK(plain[0].low == Catch::Approx(-60.0f));
    CHECK(plain[2].high == Catch::Approx(45.0f));
    // Its two bend axes are across the bone, and across each other.
    const Vector3f segment = edit::BoneSegment(f.Model().nodes, kBone0);
    CHECK(std::abs(segment.dot(plain[0].stressAxis)) < 1e-4f);
    CHECK(std::abs(segment.dot(plain[1].stressAxis)) < 1e-4f);
    CHECK(std::abs(plain[0].stressAxis.dot(plain[1].stressAxis)) < 1e-4f);
}

TEST_CASE("S6 a bend stays inside its limits over the whole cycle", "[skin_pose]") {
    Fixture f;
    const edit::NodePose rest = edit::PoseNodes(f.Doc(), 0, {});
    edit::FlexState flex;
    flex.motion = wem::JointMotion::Bend;
    flex.axis = edit::FlexAxis::X;
    flex.parentSpace = true;
    flex.low = -30.0f;
    flex.high = 30.0f;

    f32 widest = 0.0f;
    for (i32 step = 0; step <= 64; ++step) {
        flex.phase = static_cast<f32>(step) / 64.0f;
        const edit::NodeDelta delta =
            edit::FlexDelta(f.Model().nodes, rest, kBone1, flex, Vector3f{0, 0, 0});
        const std::pair<Vector3f, f32> aa = delta.rotation.to_axis_angle();
        widest = std::max(widest, std::abs(aa.second));
        // Nothing but a rotation: a Bend never slides the bone (§11.3).
        CHECK(delta.translation.length() < 1e-6f);
    }
    // The swing reaches its limit and never passes it.
    CHECK(widest == Catch::Approx(30.0f * kPi / 180.0f).margin(1e-3));
}

TEST_CASE("S6 a leaf has no segment so Twist leaves it alone", "[skin_pose]") {
    Fixture f;
    const edit::NodePose rest = edit::PoseNodes(f.Doc(), 0, {});
    // Bone 2 is the end of the chain: no child bone, so no length to turn about.
    CHECK(edit::BoneSegment(f.Model().nodes, kBone2).length() < 1e-6f);
    edit::FlexState flex;
    flex.motion = wem::JointMotion::Twist;
    flex.phase = 0.25f;
    flex.low = -45.0f;
    flex.high = 45.0f;
    const edit::NodeDelta delta =
        edit::FlexDelta(f.Model().nodes, rest, kBone2, flex, Vector3f{0, 0, 0});
    CHECK(delta.Identity());
}

TEST_CASE("S6 a joint's hinge is the axis Flex bends about, carried by its parent",
          "[skin_pose][auto-ik]") {
    // EDIT_MODE_AUTO_IK_PLAN.md P5: Flex, the stress test and Auto IK read one
    // record for how a bone moves. At rest the hinge IS Flex's axis, in either
    // space and along the bone; the bend Flex puts there is the bend Auto IK's
    // limits measure; and a turned thigh turns the knee's hinge with it.
    Fixture f;
    wem::NodeTree& tree = f.Model().nodes;
    const edit::NodePose rest = edit::PoseNodes(f.Doc(), 0, {});
    struct Case {
        wem::JointAxis axis;
        bool parentSpace;
    };
    for (const Case c : {Case{wem::JointAxis::X, false}, Case{wem::JointAxis::Y, false},
                         Case{wem::JointAxis::Z, false}, Case{wem::JointAxis::X, true},
                         Case{wem::JointAxis::Y, true}, Case{wem::JointAxis::Along, false}}) {
        wem::Joint joint;
        joint.motion = wem::JointMotion::Bend;
        joint.axis = c.axis;
        joint.parentSpace = c.parentSpace;
        joint.low = -30.0f;
        joint.high = 50.0f;
        tree.nodes[kBone1].skin.joint = joint;
        edit::FlexState flex = edit::FlexOfJoint(joint);
        flex.phase = 0.25f; // The top of the swing: `high`.
        const edit::NodeDelta delta = edit::FlexDelta(tree, rest, kBone1, flex, Vector3f{0, 0, 0});
        const std::pair<Vector3f, f32> turned = delta.rotation.to_axis_angle();
        REQUIRE(turned.second == Catch::Approx(50.0f * kPi / 180.0f).margin(1e-4));
        const Vector3f hinge = edit::JointHingeAxis(tree, rest, kBone1);
        CHECK((hinge - turned.first.normalized()).length() < 1e-4f);
        const edit::NodePose posed =
            edit::PoseNodes(f.Doc(), 0, {}, std::vector<edit::NodeDelta>{delta});
        CHECK(edit::JointBendDeg(tree, posed, kBone1) == Catch::Approx(50.0f).margin(0.01));
        CHECK(edit::JointBendDeg(tree, rest, kBone1) == Catch::Approx(0.0f).margin(0.01));
    }

    // The thigh turned 30° about X: a Z hinge on the knee turns with it, and
    // the knee itself is no more bent than it was.
    wem::Joint knee;
    knee.axis = wem::JointAxis::Z;
    tree.nodes[kBone1].skin.joint = knee;
    edit::NodeDelta thigh;
    thigh.node = kBone0;
    thigh.rotation = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 30.0f * kPi / 180.0f);
    const edit::NodePose posed =
        edit::PoseNodes(f.Doc(), 0, {}, std::vector<edit::NodeDelta>{thigh});
    const Vector3f carried = thigh.rotation.rotate_vector(Vector3f{0, 0, 1});
    CHECK((edit::JointHingeAxis(tree, posed, kBone1) - carried).length() < 1e-4f);
    CHECK(edit::JointBendDeg(tree, posed, kBone1) == Catch::Approx(0.0f).margin(0.01));
    // No Bend joint, no hinge.
    knee.motion = wem::JointMotion::Twist;
    tree.nodes[kBone1].skin.joint = knee;
    CHECK(edit::JointHingeAxis(tree, posed, kBone1).length() < 1e-6f);
    tree.nodes[kBone1].skin.joint.reset();
    CHECK(edit::JointHingeAxis(tree, posed, kBone1).length() < 1e-6f);
}

TEST_CASE("S6 a joint round-trips through the strip", "[skin_pose]") {
    wem::Joint joint;
    joint.motion = wem::JointMotion::Slide;
    joint.axis = wem::JointAxis::Along;
    joint.parentSpace = true;
    joint.low = -2.5f;
    joint.high = 7.5f;
    const edit::FlexState flex = edit::FlexOfJoint(joint);
    CHECK(flex.motion == wem::JointMotion::Slide);
    CHECK(flex.axis == edit::FlexAxis::Along);
    wem::Joint back;
    REQUIRE(edit::JointOfFlex(flex, back));
    CHECK(back == joint);

    // Across depends on the view, so no joint means it: Save as Joint is
    // disabled on it, and this is the answer that disables it (§9.3).
    edit::FlexState across = flex;
    across.axis = edit::FlexAxis::Across;
    wem::Joint refused;
    CHECK_FALSE(edit::JointOfFlex(across, refused));
}

// ---- 4. RemoveClip remaps a saved pose (C12) ---------------------------------

TEST_CASE("S6 removing a clip remaps a saved pose and undoes to it",
          "[skin_pose]") {
    Fixture f;
    // A second animation, so there is an index above the one removed.
    wem::Clip second;
    second.name = "Run";
    second.model = 0;
    second.duration = 1.0f;
    f.Doc().clips.push_back(second);
    REQUIRE(f.Doc().clips.size() == 2u);

    std::vector<edit::NodeDelta> deltas;
    edit::SetDelta(deltas, {kBone1, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.5f), {0, 0, 0}});
    f.session.Commit(edit::SaveTestPose(f.Model(), "OnWalk", 0, 100.0f, deltas));
    f.session.Commit(edit::SaveTestPose(f.Model(), "OnRun", 1, 200.0f, deltas));
    const wem::Document before = f.Doc();

    f.session.Commit(edit::RemoveClip(f.Doc(), 0, 0));
    REQUIRE(f.Model().testPoses.size() == 2u);
    // The pose ON the removed clip falls back to rest rather than to whichever
    // animation slid into its index.
    CHECK(f.Model().testPoses[0].clip == wem::kInvalidIndex);
    CHECK(f.Model().testPoses[0].timeMs == Catch::Approx(0.0f));
    // And the one above it follows the renumbering.
    CHECK(f.Model().testPoses[1].clip == 0u);
    CHECK(f.Model().testPoses[1].timeMs == Catch::Approx(200.0f));

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), before));
    f.session.Redo();
    CHECK(f.Model().testPoses[0].clip == wem::kInvalidIndex);
    CHECK(f.Model().testPoses[1].clip == 0u);
}

// ---- 5. New Part is one entry (§9.2) -----------------------------------------

TEST_CASE("S6 New Part undoes the bone and the skin together", "[skin_pose]") {
    Fixture f;
    const wem::Document original = f.Doc();
    f.SelectAll(1);
    const u32 nodes = f.Model().nodes.size();
    const usize entries = f.session.JournalSize();

    edit::NewPartEdit made =
        edit::NewPart(f.Model(), f.session.SkinPicks(), f.Points(), kBone0, Vector3f{10, 0, 0});
    REQUIRE_FALSE(made.empty());
    const u32 bone = made.node.node;
    f.session.Commit(std::move(made));

    CHECK(f.session.JournalSize() == entries + 1);
    REQUIRE(f.Model().nodes.size() == nodes + 1);
    CHECK(f.Model().nodes.nodes[bone].kind == wem::NodeKind::Bone);
    CHECK(f.Model().nodes.nodes[bone].parent == kBone0);
    CHECK(f.Model().nodes.nodes[bone].name == "bone0_Part01");
    CHECK(f.Model().nodes.nodes[bone].pivot.x == Catch::Approx(10.0f));
    // And the selection went to it, rigid.
    for (u32 v = 0; v < 4; ++v) {
        const std::span<const wem::geom::Influence> held = f.Model().meshes[1].skin.forVertex(v);
        REQUIRE(held.size() == 1u);
        CHECK(held.front().bone == bone);
        CHECK(held.front().weight == Catch::Approx(1.0f));
    }

    // One entry, so one undo takes BOTH halves: a bone left behind with no
    // weights, or weights naming a bone that is gone, would be worse than
    // either (§9.2).
    f.session.Undo();
    CHECK(f.Model().nodes.size() == nodes);
    CHECK(wem::SameReflected(f.Doc(), original));
    f.session.Redo();
    CHECK(f.Model().nodes.size() == nodes + 1);
    CHECK(f.Model().meshes[1].skin.forVertex(0).front().bone == bone);
    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("S6 New Part with nothing selected is refused", "[skin_pose]") {
    Fixture f;
    const edit::NewPartEdit made =
        edit::NewPart(f.Model(), f.session.SkinPicks(), f.Points(), kBone0, Vector3f{1, 0, 0});
    CHECK(made.empty());
    CHECK(f.Model().nodes.size() == 4u);
}

// ---- Soften (§9.4) -----------------------------------------------------------

TEST_CASE("S6 Soften blends a band from one bone across to the other",
          "[skin_pose]") {
    Fixture f;
    // Mesh 0's quad goes wholly to bone 0. Give its far edge to bone 2, so the
    // near edge and the far edge are each held wholly and the band between
    // them is what Soften has to find.
    const std::vector<wem::geom::Influence> weights1{{kBone2, 1.0f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 1, weights1);
    const std::vector<wem::geom::Influence> weights2{{kBone2, 1.0f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 2, weights2);
    f.Rebuild();

    // The band is the whole quad; A is bone 0.
    f.SelectAll(0);
    const u32 partner = edit::SoftenPartner(f.Model(), f.session.SkinPicks(), f.Points(), kBone0);
    // Every point of the quad is selected, so there is nothing "just outside"
    // it to hold the far side: the command is refused rather than guessing.
    CHECK(partner == wem::kInvalidNode);

    // Select the two vertices still on bone 0, leaving the two on bone 2 just
    // outside the band: that pair is what Soften has to find for the far end.
    f.session.SkinPicks().Clear();
    f.session.SkinPicks().Of(0).SetAll({0u, 3u});
    const u32 found = edit::SoftenPartner(f.Model(), f.session.SkinPicks(), f.Points(), kBone0);
    CHECK(found == kBone2);
    // And asked about the bone that HOLDS the far side, there is nothing else
    // out there to blend to, so it is refused rather than guessed.
    CHECK(edit::SoftenPartner(f.Model(), f.session.SkinPicks(), f.Points(), kBone2) ==
          wem::kInvalidNode);
    // The blend arithmetic itself is `ops::Rigid` then `ops::Set` at a
    // per-point strength (§9.4), which `wem_skin_ops_test` gates; what is new
    // here is finding the second bone.
}

TEST_CASE("Soften's spread is how much of the band blends", "[skin_pose]") {
    // Corner 0 a quarter of the way from corner 3, on bone 0, to corner 1, on
    // bone 2, and on neither wholly itself.
    const auto softened = [](f32 spread) {
        Fixture f;
        wem::Mesh& mesh = f.Model().meshes[0];
        const std::span<Vector3f> positions =
            mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        positions[1] = {3.0f, 0.0f, 0.0f};
        const std::vector<wem::geom::Influence> far{{kBone2, 1.0f}};
        edit::WriteVertexInfluences(mesh, 1, far);
        const std::vector<wem::geom::Influence> between{{kBone1, 1.0f}};
        edit::WriteVertexInfluences(mesh, 0, between);
        f.Rebuild();
        f.session.SkinPicks().Of(0).SetAll({0u});
        edit::Soften(f.Model(), f.session.SkinPicks(), f.Points(), kBone0, kBone2, spread);
        f32 onFar = 0.0f;
        for (const wem::geom::Influence& influence : f.Model().meshes[0].skin.forVertex(0))
            if (influence.bone == kBone2)
                onFar = influence.weight;
        return onFar;
    };
    const f32 whole = softened(1.0f);
    CHECK(whole > 0.0f);
    CHECK(whole < 0.5f);
    // Half the band: less of the far bone this near the near one.
    const f32 half = softened(0.75f);
    CHECK(half < whole);
    // None of it: each side whole up to the middle.
    CHECK(softened(0.0f) == 0.0f);
}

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

#include "edit/edit_step.h"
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
/// keys on several channels and a rest to move.
wem::Document Figure() {
    mdx::Model source;
    source.version = 800;
    source.modelName = "tpose";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 600;
    source.sequences.push_back(stand);

    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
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
    const edit::SkinSetupEdit corrected = edit::CorrectTPose(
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

} // namespace

TEST_CASE("an End drag writes three turns and the End lands under the gizmo", "[tpose][correct]") {
    // R§4.3: drag a foot, the leg follows. The press is the stored pose, the
    // End lands on the goal, the foot keeps the rotation it stood in, and the
    // mirrored partner lands on the mirrored goal — one gesture, both legs.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const u32 foot = Named(model, "bone_foot_left");
    const u32 other = Named(model, "bone_foot_right");
    REQUIRE(foot != wem::kInvalidNode);
    const std::vector<wem::Transform> was = wem::TPoseRest(model, edit::StoredTPose(model));

    for (const bool mirrored : {false, true}) {
        const edit::TPoseLimbDrag drag = edit::BeginTPoseLimbDrag(model, foot, mirrored);
        REQUIRE(drag.active());
        CHECK(drag.mirror.has_value() == mirrored);
        CHECK(drag.Nodes().size() == (mirrored ? 6u : 3u));
        const Vector3f goal = was[foot].translation + Vector3f{6, 3, 8};
        REQUIRE(edit::ApplyTPoseLimbDrag(model, drag, goal));
        const std::vector<wem::Transform> now = wem::TPoseRest(model, edit::StoredTPose(model));
        INFO((mirrored ? "mirrored" : "one side"));
        CHECK((now[foot].translation - goal).length() < 1e-3f);
        // The foot's rotation is the one it stood in.
        const Quaternion a = was[foot].rotation, b = now[foot].rotation;
        CHECK(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) > 0.9999f);
        if (mirrored) {
            const Vector3f want = was[other].translation + Vector3f{6, -3, 8};
            CHECK((now[other].translation - want).length() < 1e-3f);
        }
        for (const u32 n : drag.Nodes()) {
            bool mine = false;
            for (const wem::TPoseJoint& joint : edit::StoredTPose(model).joints)
                if (joint.node == n)
                    mine = joint.source == wem::TPoseSource::You;
            CHECK(mine);
        }
        // Back to the press for the next round: the drag is a total from it.
        REQUIRE(edit::ApplyTPoseLimbDrag(model, drag, was[foot].translation));
        const std::vector<wem::Transform> back = wem::TPoseRest(model, edit::StoredTPose(model));
        CHECK((back[foot].translation - was[foot].translation).length() < 1e-3f);
    }
    // Not an End, no drag.
    CHECK_FALSE(edit::BeginTPoseLimbDrag(model, Named(model, "L_leg_02_bind_jnt"), true).active());
}

TEST_CASE("lock keeps a joint through a re-solve, reset clears one node", "[tpose][correct]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 knee = Named(model, "R_leg_02_bind_jnt");
    const Quaternion held = edit::TPoseTurnOf(model, elbow);
    REQUIRE(std::fabs(held.w) < 0.9999f);

    CHECK_FALSE(edit::LockTPoseJoint(model, elbow).empty());
    CHECK(edit::LockTPoseJoint(model, elbow).empty()); // already yours
    const wem::TPoseResult again = wem::SolveTPose(document, 0, Tee(), wem::TPoseInputs{model.tPose});
    bool kept = false;
    for (const wem::TPoseJoint& joint : again.joints)
        if (joint.node == elbow)
            kept = joint.source == wem::TPoseSource::You && std::fabs(joint.turn.w - held.w) < 1e-5f;
    CHECK(kept);

    const Quaternion kneeWas = edit::TPoseTurnOf(model, knee);
    REQUIRE(std::fabs(kneeWas.w) < 0.9999f);
    CHECK_FALSE(edit::ResetTPoseJoint(model, knee).empty());
    CHECK(std::fabs(edit::TPoseTurnOf(model, knee).w) > 0.99999f);
    // Only that node.
    CHECK(std::fabs(edit::TPoseTurnOf(model, elbow).w - held.w) < 1e-6f);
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
        const edit::TPoseLimbDrag drag = edit::BeginTPoseLimbDrag(model, hand, false);
        REQUIRE(drag.active());
        const std::vector<wem::Transform> was = wem::TPoseRest(model, edit::StoredTPose(model));
        REQUIRE(edit::ApplyTPoseLimbDrag(model, drag, was[hand].translation + Vector3f{-4, -3, 5}));
    }
    CHECK_FALSE(edit::StraightenTPoseLimbs(model, std::span<const u32>(&elbow, 1)).empty());
    {
        const std::vector<wem::Transform> now = wem::TPoseRest(model, edit::StoredTPose(model));
        const Vector3f u = (now[arm->lower].translation - now[arm->upper].translation).normalized();
        const Vector3f v = (now[arm->end].translation - now[arm->lower].translation).normalized();
        CHECK(std::acos(std::clamp(u.dot(v), -1.0f, 1.0f)) * 180.0f / kPi < 1.0f);
    }

    // The right arm takes the left's turns, reflected: the two hands stand
    // mirrored across the figure's plane.
    CHECK_FALSE(edit::MirrorTPoseLimbs(model, std::span<const u32>(&rightHand, 1)).empty());
    {
        const std::vector<wem::Transform> now = wem::TPoseRest(model, edit::StoredTPose(model));
        const Vector3f l = now[hand].translation;
        const Vector3f r = now[rightHand].translation;
        CHECK((Vector3f{r.x, -r.y, r.z} - l).length() < 1e-3f);
    }

    // Zero puts the picked joints back and leaves the rest.
    const std::vector<u32> joints = edit::TPoseLimbJoints(model, std::span<const u32>(&hand, 1));
    CHECK_FALSE(edit::ZeroTPoseJoints(model, joints).empty());
    for (const u32 n : joints)
        CHECK(std::fabs(edit::TPoseTurnOf(model, n).w) > 0.99999f);
    const std::optional<wem::Limb> rightArm = wem::LimbOf(model.nodes, rightHand);
    REQUIRE(rightArm.has_value());
    CHECK(std::fabs(edit::TPoseTurnOf(model, rightArm->upper).w) < 0.99999f);
}

TEST_CASE("a correction turns the node exactly where the preview stands it",
          "[tpose][correct]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee())).empty());

    const u32 elbow = [&] {
        const wem::NodeTree& tree = model.nodes;
        for (u32 n = 0; n < tree.size(); ++n)
            if (tree.nodes[n].name == "L_lwr_arm_bind_jnt")
                return n;
        return wem::kInvalidNode;
    }();
    REQUIRE(elbow != wem::kInvalidNode);

    // A joint the solve already turned, so the composition order MATTERS here:
    // two turns about one axis commute and would pass either way round.
    const Quaternion base = edit::TPoseTurnOf(model, elbow);
    REQUIRE(std::fabs(base.w) < 0.9999f);
    const std::vector<wem::Transform> was = wem::TPoseRest(model, edit::StoredTPose(model));

    // What the drag computes, in the drag's own words: the total delta since
    // the press, composed onto the turn the press started at, through
    // `ToMatrix`/`FromMatrix` rather than quaternion algebra.
    const Quaternion delta = Quaternion::from_axis_angle(Vector3f{0.6f, 0.0f, 0.8f}, 0.6f);
    const Quaternion turn =
        wem::FromMatrix(
            wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, base, Vector3f{1, 1, 1}}) *
            wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, delta, Vector3f{1, 1, 1}}))
            .rotation;
    REQUIRE(edit::WriteTPoseCorrection(model, elbow, turn.normalized()));
    const std::vector<wem::Transform> now = wem::TPoseRest(model, edit::StoredTPose(model));

    // The node's frame gained EXACTLY the drag and not its mirror: run the two
    // frames against each other and what is left over has to be the delta.
    const Matrix44f between =
        Matrix44f::inverse(wem::ToMatrix(was[elbow])) * wem::ToMatrix(now[elbow]);
    const Quaternion got = wem::FromMatrix(between).rotation;
    const f32 dot =
        std::fabs(got.x * delta.x + got.y * delta.y + got.z * delta.z + got.w * delta.w);
    CHECK(dot > 0.9999f);

    // It is yours now, which is what a re-solve reads to leave it alone (§3.1).
    bool mine = false;
    for (const wem::TPoseJoint& joint : edit::StoredTPose(model).joints)
        if (joint.node == elbow)
            mine = joint.source == wem::TPoseSource::You;
    CHECK(mine);
    const wem::TPoseResult again = wem::SolveTPose(document, 0, Tee(), wem::TPoseInputs{model.tPose});
    bool kept = false;
    for (const wem::TPoseJoint& joint : again.joints)
        if (joint.node == elbow)
            kept = std::fabs(joint.turn.w - turn.normalized().w) < 1e-4f;
    CHECK(kept);

    // And a drag that put the node back where it was is no entry at all.
    CHECK(edit::CorrectTPose(model, elbow, turn.normalized()).empty());
}

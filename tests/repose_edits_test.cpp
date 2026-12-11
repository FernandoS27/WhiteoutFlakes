// ============================================================================
// The pending repose (EDIT_MODE_REPOSING_PLAN.md P2, the DESIGN's §3 and §5).
//
// One reading of the pose: what the preview draws, the rest `RestOfPose` hands
// the re-bind, and where the re-bind leaves the mesh are one pose, translations
// included. The press empties it, and undo brings it back with the rest. The
// report before the press is the press's own, run on a copy.
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <whiteout/models/wem/writer.h>

#include "edit/anim_clips.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/repose_ik.h"
#include "edit/edit_step.h"
#include "edit/repose_edits.h"
#include "edit/skin_edits.h"
#include "edit/tpose_edits.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

Vector3f YawedAboutZ(const Vector3f& p, f32 deg) {
    const f32 a = deg * kPi / 180.0f;
    return {p.x * std::cos(a) - p.y * std::sin(a), p.x * std::sin(a) + p.y * std::cos(a), p.z};
}

/// Two arms, two legs, a clip that bends every elbow and knee, and a mesh
/// whose every vertex is held by ONE bone — the root, an elbow, a hand, a
/// foot — so where the re-bind leaves a vertex is exactly where the pose put
/// it, and any gap is the reading's. @p extras hangs what is in no chain on
/// it: a pauldron on each arm, a weapon, a twist, a finger, a helper and an
/// attachment. @p yaw binds the whole figure turned about +Z, as 251 of the
/// 771 DE rigs are (EDIT_MODE_TPOSE_REDESIGN_PLAN.md R3). @p pelvisHelper hangs
/// the legs from a helper under the pelvis, as the two-handed footman's are.
wem::Document Figure(bool extras = false, f32 yaw = 0.0f, bool pelvisHelper = false) {
    mdx::Model source;
    source.version = 800;
    source.modelName = "repose";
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
        source.pivotPoints.push_back(YawedAboutZ(std::get<2>(bones[b]), yaw));
    }
    if (extras) {
        u32 id = static_cast<u32>(source.bones.size());
        const std::vector<std::tuple<const char*, u32, Vector3f>> more = {
            {"L_pauldron", 2, Vector3f{0, 12, 99}},       {"R_pauldron", 5, Vector3f{0, -12, 99}},
            {"weapon", 7, Vector3f{18, -32, 78}},         {"L_forearm_twist", 3, Vector3f{11, 26, 84}},
            {"L_finger_01", 4, Vector3f{16, 33, 77}},
        };
        for (const auto& [name, parent, at] : more) {
            mdx::Bone bone;
            bone.node.name = name;
            bone.node.objectId = id++;
            bone.node.parentId = parent;
            source.bones.push_back(bone);
            source.pivotPoints.push_back(YawedAboutZ(at, yaw));
        }
        mdx::Helper helper;
        helper.node.name = "helper_dummy";
        helper.node.objectId = id++;
        helper.node.parentId = 1;
        source.helpers.push_back(helper);
        source.pivotPoints.push_back(YawedAboutZ(Vector3f{-6, 0, 90}, yaw));
        mdx::Attachment attachment;
        attachment.node.name = "Hand Left Ref";
        attachment.node.objectId = id++;
        attachment.node.parentId = 4;
        source.attachments.push_back(attachment);
        source.pivotPoints.push_back(YawedAboutZ(Vector3f{15, 31, 78}, yaw));
    }
    if (pelvisHelper) {
        mdx::Helper helper;
        helper.node.name = "Helper_Pelvis";
        helper.node.objectId = static_cast<u32>(source.bones.size() + source.helpers.size() + source.attachments.size());
        helper.node.parentId = 0;
        source.bones[8].node.parentId = helper.node.objectId;
        source.bones[11].node.parentId = helper.node.objectId;
        source.helpers.push_back(helper);
        source.pivotPoints.push_back(YawedAboutZ(Vector3f{0, 0, 56}, yaw));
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
    // Three vertices a bone, each held by that bone alone.
    const std::vector<std::pair<u32, Vector3f>> held = {
        {0, Vector3f{0, 0, 62}}, {3, Vector3f{9, 24, 87}}, {4, Vector3f{15, 31, 79}}, {10, Vector3f{3, 6, 3}}};
    for (u32 g = 0; g < held.size(); ++g) {
        const Vector3f at = held[g].second;
        for (const Vector3f off : {Vector3f{0, 0, 0}, Vector3f{2, 0, 1}, Vector3f{0, 2, -1}}) {
            geoset.vertexPositions.push_back(YawedAboutZ(at + off, yaw));
            geoset.vertexNormals.push_back(Vector3f{0, 0, 1});
            geoset.vertexGroups.push_back(static_cast<u8>(g));
        }
        const u16 first = static_cast<u16>(g * 3);
        geoset.faces.insert(geoset.faces.end(), {first, static_cast<u16>(first + 1), static_cast<u16>(first + 2)});
        geoset.matrixIndices.push_back(held[g].first);
        geoset.matrixGroups.push_back(1);
    }
    geoset.textureCoordinateSets.push_back(std::vector<Vector2f>(geoset.vertexPositions.size(), Vector2f{0, 0}));
    geoset.materialId = 0;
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

u32 Named(const wem::Model& model, const char* name) {
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Apply(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

f32 ModelSize(const wem::Model& model) {
    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (const wem::Mesh& mesh : model.meshes)
        for (const Vector3f& p : mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)) {
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    const Vector3f span = high - low;
    return std::max(1.0f, std::max(span.x, std::max(span.y, span.z)));
}

/// A pose of turns AND moves on a root, a joint mid-chain and a leaf, stored
/// by hand as yours.
void PoseByHand(wem::Model& model) {
    edit::AddReposeSlot(model);
    const auto put = [&](const char* name, const Quaternion& turn, const Vector3f& move) {
        const u32 node = Named(model, name);
        REQUIRE(node != wem::kInvalidNode);
        REQUIRE(edit::WriteReposeDelta(model, node, wem::PoseDelta{turn, move}));
    };
    put("pelvis_bind_jnt", Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3f), Vector3f{1.5f, -2.0f, 4.0f});
    put("L_lwr_arm_bind_jnt", Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.5f), Vector3f{0.5f, 3.0f, -1.0f});
    put("bone_hand_left", Quaternion::from_axis_angle(Vector3f{0, 1, 0}, -0.4f), Vector3f{-2.0f, 0.0f, 1.5f});
}

/// Where each rest vertex goes under @p pose: its one bone's skinning matrix.
std::vector<Vector3f> Posed(const wem::Model& model, const edit::NodePose& pose) {
    std::vector<Vector3f> out;
    for (const wem::Mesh& mesh : model.meshes) {
        const auto positions = mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size(); ++v) {
            u32 bone = wem::kInvalidNode;
            if (v < mesh.skin.vertexCount())
                for (const wem::geom::Influence& one : mesh.skin.forVertex(v))
                    if (one.weight > 0.5f)
                        bone = one.bone;
            for (const wem::MeshSection& section : mesh.sections)
                if (bone == wem::kInvalidNode && section.rigidNode)
                    bone = *section.rigidNode;
            REQUIRE(bone < pose.skin.size());
            out.push_back(Apply(pose.skin[bone], positions[v]));
        }
    }
    return out;
}

std::vector<Vector3f> Rest(const wem::Model& model) {
    std::vector<Vector3f> out;
    for (const wem::Mesh& mesh : model.meshes)
        for (const Vector3f& p : mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex))
            out.push_back(p);
    return out;
}

Quaternion TurnOf(const edit::NodePose& pose, u32 node) {
    return wem::FromMatrix(pose.frame[node]).rotation.normalized();
}

f32 DegreesBetween(const Quaternion& a, const Quaternion& b) {
    const f32 dot = std::min(1.0f, std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
    return 2.0f * std::acos(dot) * 180.0f / kPi;
}

} // namespace

TEST_CASE("the preview, the rest and the re-bind read one pose", "[repose][reading]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    const f32 size = ModelSize(model);
    PoseByHand(model);

    const edit::NodePose preview = edit::PoseRepose(document, 0);
    const std::vector<wem::Transform> rest = edit::RestOfPose(document, 0);
    REQUIRE(rest.size() == model.nodes.size());
    const std::vector<Vector3f> shown = Posed(model, preview);

    // Per node: the rest's pivot is the preview's frame origin, and its turn
    // takes a probe a model's width away where the preview's frame does.
    f32 worstNode = 0;
    const Vector3f probe{size, 0.5f * size, -0.25f * size};
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        worstNode = std::max(worstNode, (rest[n].translation - OriginOf(preview.frame[n])).length() / size);
        const Matrix44f turn = wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, rest[n].rotation, Vector3f{1, 1, 1}});
        Matrix44f frame = preview.frame[n];
        frame.data[3][0] = frame.data[3][1] = frame.data[3][2] = 0.0f;
        worstNode = std::max(worstNode, (Apply(turn, probe) - Apply(frame, probe)).length() / size);
    }

    // And the re-bind leaves every singly-held vertex, and every pivot, where
    // the preview drew them.
    wem::Document rebound = document;
    const wem::RebindResult result = wem::Rebind(rebound, 0, rest);
    REQUIRE(result.ok);
    REQUIRE(result.nodesMoved > 0);
    f32 worstMesh = 0;
    const std::vector<Vector3f> landed = Rest(rebound.models.front());
    REQUIRE(landed.size() == shown.size());
    for (usize v = 0; v < landed.size(); ++v)
        worstMesh = std::max(worstMesh, (landed[v] - shown[v]).length() / size);
    for (u32 n = 0; n < model.nodes.size(); ++n)
        worstMesh = std::max(worstMesh,
                             (rebound.models.front().nodes.nodes[n].pivot - OriginOf(preview.frame[n])).length() / size);
    std::printf("[repose] one reading: frames against the rest %.3e, the re-bind against the preview %.3e of the "
                "model\n",
                static_cast<double>(worstNode), static_cast<double>(worstMesh));
    CHECK(worstNode < 1e-6f);
    CHECK(worstMesh < 1e-6f);
}

TEST_CASE("a re-solve leaves what you moved where it was, and its limb with it", "[repose][reading]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, rules)).empty());
    // A joint the solve turns, taken by hand with a move as well.
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 upper = Named(model, "L_upr_arm_bind_jnt");
    const u32 hand = Named(model, "bone_hand_left");
    wem::PoseDelta mine = edit::ReposeDeltaOf(model, elbow);
    mine.rotation = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.35f);
    mine.translation = Vector3f{1.25f, -0.5f, 2.0f};
    REQUIRE(edit::WriteReposeDelta(model, elbow, mine));
    const wem::PoseDelta upperWas = edit::ReposeDeltaOf(model, upper);
    const wem::PoseDelta handWas = edit::ReposeDeltaOf(model, hand);
    const wem::TPoseSource upperSource = edit::ReposeSourceOf(model, upper);
    REQUIRE(std::fabs(upperWas.rotation.w) < 0.9999f); // the solve turned it

    wem::TPoseInputs inputs;
    inputs.keep = model.tPose;
    const wem::TPoseResult again = wem::SolveTPose(document, 0, rules, inputs);
    // Nothing moved: the whole limb stands as it did, so the store is no entry.
    CHECK(edit::StoreTPose(model, again).empty());
    const wem::PoseDelta after = edit::ReposeDeltaOf(model, elbow);
    CHECK(std::memcmp(&after, &mine, sizeof(mine)) == 0);
    CHECK(edit::ReposeSourceOf(model, elbow) == wem::TPoseSource::You);
    // The rest of the limb where the solve had it, source and all: a joint of
    // it left to the bind would bend it back under the one that was set.
    for (const auto& [node, was] : {std::pair{upper, upperWas}, std::pair{hand, handWas}}) {
        INFO(model.nodes.nodes[node].name);
        const wem::PoseDelta now = edit::ReposeDeltaOf(model, node);
        CHECK(DegreesBetween(now.rotation, was.rotation) < 1e-3f);
    }
    CHECK(edit::ReposeSourceOf(model, upper) == upperSource);
    CHECK(std::any_of(again.limbs.begin(), again.limbs.end(),
                      [&](const wem::TPoseLimb& row) { return row.end == hand && row.held; }));
}

TEST_CASE("a joint only moved is yours, and nothing solves over it", "[repose][reading]") {
    // A free move writes a translation and no turn. The solve reads yours by
    // the source: the square would otherwise turn the pelvis the store then
    // keeps as it was, and every limb stored under that turn lands yawed.
    wem::Document document = Figure(false, 40.0f);
    wem::Model& model = document.models.front();
    const u32 pelvis = Named(model, "pelvis_bind_jnt");
    edit::AddReposeSlot(model);
    const wem::PoseDelta moved{Quaternion::identity(), Vector3f{0.5f, -1.0f, 2.0f}};
    REQUIRE(edit::WriteReposeDelta(model, pelvis, moved));
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    wem::TPoseInputs inputs;
    inputs.keep = model.tPose;
    const wem::TPoseResult solved = wem::SolveTPose(document, 0, rules, inputs);
    CHECK(std::none_of(solved.joints.begin(), solved.joints.end(), [&](const wem::TPoseJoint& joint) {
        return joint.node == pelvis && joint.source != wem::TPoseSource::You;
    }));
    edit::StoreTPose(model, solved);
    CHECK(edit::ReposeDeltaOf(model, pelvis) == moved);
    // Stored as solved: the preview's turns are the solve's rows.
    const edit::NodePose preview = edit::PoseRepose(document, 0);
    const std::vector<wem::Transform> planned = wem::TPoseRest(model, solved);
    for (const wem::TPoseJoint& joint : solved.joints) {
        INFO(model.nodes.nodes[joint.node].name);
        CHECK(DegreesBetween(TurnOf(preview, joint.node), planned[joint.node].rotation.normalized()) < 1e-2f);
    }
}

TEST_CASE("the press empties the pose, and undo brings both back", "[repose][empty]") {
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    PoseByHand(model);
    const u32 slot = edit::ReposeSlotOf(model);
    REQUIRE(slot != wem::kInvalidIndex);
    const std::vector<u8> posed = Bytes(document);

    const std::vector<wem::Transform> rest = edit::RestOfPose(document, 0);
    const wem::RebindResult dry = edit::DryRunRebind(document, 0, rest);
    CHECK(Bytes(document) == posed); // the dry run touched nothing
    // And it runs the options it is handed: a carry of the wrong length is
    // refused by the re-bind, not dropped on the way to it.
    {
        const std::vector<wem::PoseDelta> wrong(model.nodes.size() + 1);
        wem::RebindOptions options;
        options.carry = wrong;
        CHECK_FALSE(edit::DryRunRebind(document, 0, rest, options).ok);
    }
    const edit::RebindOutcome bound = edit::MakeRestPose(document, 0, rest, {}, slot);
    REQUIRE(bound.result.ok);
    REQUIRE_FALSE(bound.edit.empty());

    // The report before the press is the press's.
    CHECK(dry.ok);
    CHECK(dry.nodesMoved == bound.result.nodesMoved);
    CHECK(dry.verticesMoved == bound.result.verticesMoved);
    CHECK(dry.keysRewritten == bound.result.keysRewritten);
    CHECK(dry.keysAdded == bound.result.keysAdded);
    CHECK(dry.shapesMoved == bound.result.shapesMoved);
    CHECK(dry.cases.size() == bound.result.cases.size());
    CHECK(dry.worstVertexFraction == bound.result.worstVertexFraction);

    // Empty: every delta the identity, every source None; the slot stays.
    const wem::Model& now = document.models.front();
    REQUIRE(edit::ReposeSlotOf(now) == slot);
    for (const wem::Node& node : now.nodes.nodes) {
        REQUIRE(slot < node.skin.poseDeltas.size());
        CHECK(node.skin.poseDeltas[slot] == wem::PoseDelta{});
        CHECK(node.skin.poseSources[slot] == wem::TPoseSource::None);
    }
    // Re-arming poses nothing: the preview is the rest.
    const edit::NodePose preview = edit::PoseRepose(document, 0);
    const edit::NodePose still = edit::PoseNodes(document, 0, edit::PoseTime{});
    REQUIRE(preview.frame.size() == still.frame.size());
    for (usize n = 0; n < still.frame.size(); ++n)
        CHECK(std::memcmp(&preview.frame[n], &still.frame[n], sizeof(Matrix44f)) == 0);

    const std::vector<u8> pressed = Bytes(document);
    edit::UndoEdit(document, edit::EditStep{bound.edit}, 0);
    CHECK(Bytes(document) == posed);
    edit::RedoEdit(document, edit::EditStep{bound.edit}, 0);
    CHECK(Bytes(document) == pressed);
}

TEST_CASE("the dry run reads the model it is asked about", "[repose][empty]") {
    // Two models, the second posed: the scratch takes that one and its own
    // clips, renumbered to model 0, and reports what the press on it does.
    // The first has a clip more, so a scratch of the wrong one, or of both
    // models' clips, counts other keys.
    wem::Document document = Figure();
    document.models.push_back(document.models.front());
    const std::size_t clips = document.clips.size();
    for (std::size_t c = 0; c < clips; ++c) {
        wem::Clip copy = document.clips[c];
        copy.model = 1;
        document.clips.push_back(copy);
    }
    document.clips.push_back(document.clips.front());
    PoseByHand(document.models[1]);
    const std::vector<wem::Transform> rest = edit::RestOfPose(document, 1);
    const wem::RebindResult dry = edit::DryRunRebind(document, 1, rest);
    CHECK(edit::DryRunRebind(document, 0, rest).keysRewritten != dry.keysRewritten);
    const edit::RebindOutcome bound =
        edit::MakeRestPose(document, 1, rest, {}, edit::ReposeSlotOf(document.models[1]));
    REQUIRE(bound.result.ok);
    CHECK(dry.ok);
    CHECK(bound.result.keysRewritten > 0u);
    CHECK(dry.nodesMoved == bound.result.nodesMoved);
    CHECK(dry.verticesMoved == bound.result.verticesMoved);
    CHECK(dry.keysRewritten == bound.result.keysRewritten);
    CHECK(dry.keysAdded == bound.result.keysAdded);
}

TEST_CASE("a global loop plays no part in the rest", "[repose][reading]") {
    // A loop keying the elbow, as a global sequence does, from a first frame
    // that is not its rest: read into the rest, every press would make that
    // frame the elbow's rest without a gesture asking for it.
    wem::Document document = Figure();
    wem::Clip loop = document.clips.front();
    loop.name = "globalSequence_0";
    loop.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
    loop.looping = true;
    for (wem::SubTrackContainer& container : loop.containers)
        container.concurrent = true;
    document.clips.push_back(loop);
    const u32 elbow = Named(document.models.front(), "L_lwr_arm_bind_jnt");
    edit::PoseTime playing;
    CHECK(DegreesBetween(TurnOf(edit::PoseNodes(document, 0, playing), elbow), Quaternion::identity()) > 1.0f);
    CHECK(DegreesBetween(TurnOf(edit::PoseRepose(document, 0), elbow), Quaternion::identity()) < 1e-4f);
    // So a pose that moves nothing makes a rest that moves nothing.
    edit::AddReposeSlot(document.models.front());
    CHECK(wem::Rebind(document, 0, edit::RestOfPose(document, 0)).nodesMoved == 0u);
}

TEST_CASE("a solve that turns nothing stores the bind", "[repose][tpose]") {
    // Every limb left where it stands (HD's own rig, or one already in the
    // canon) is a pose, and it is the bind: a strict T stored before goes.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    wem::TPoseRules tee;
    tee.canon = wem::TPoseCanon::StrictT();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, tee)).empty());
    wem::TPoseResult none = wem::SolveTPose(document, 0, tee);
    none.joints.clear();
    REQUIRE_FALSE(none.limbs.empty());
    REQUIRE_FALSE(edit::StoreTPose(model, none).empty());
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        CHECK(edit::ReposeDeltaOf(model, n) == wem::PoseDelta{});
        CHECK(edit::ReposeSourceOf(model, n) == wem::TPoseSource::None);
    }
    // A rig with nothing to offer is no entry.
    CHECK(edit::StoreTPose(model, wem::TPoseResult{}).empty());
}

TEST_CASE("a limb the band leaves takes no mirror of its partner", "[repose][tpose]") {
    // The left upper arm within the canon's 20 degrees of HD's direction, the
    // right one 40 degrees off: the right is solved and the left left, and the
    // symmetry rule must not reflect the right's turns onto what the band kept.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    const u32 upper = Named(model, "L_upr_arm_bind_jnt");
    const u32 lower = Named(model, "L_lwr_arm_bind_jnt");
    const u32 hand = Named(model, "bone_hand_left");
    const Vector3f canon = wem::TPoseCanon{}.Direction(wem::RigLimb::Arm, wem::RigSide::Left, wem::RigRole::Upper);
    const Vector3f near = (canon + Vector3f{0.17f, 0, 0}).normalized();
    const Vector3f shoulder = model.nodes.nodes[upper].pivot;
    model.nodes.nodes[lower].pivot = shoulder + near * 15.0f;
    model.nodes.nodes[hand].pivot = model.nodes.nodes[lower].pivot + Vector3f{4, 8, -6};
    const wem::TPoseResult solved = wem::SolveTPose(document, 0, wem::TPoseRules{});
    REQUIRE(std::any_of(solved.limbs.begin(), solved.limbs.end(),
                        [&](const wem::TPoseLimb& row) { return row.end == hand && row.inCanon; }));
    const u32 rightUpper = Named(model, "R_upr_arm_bind_jnt");
    REQUIRE(std::any_of(solved.joints.begin(), solved.joints.end(),
                        [&](const wem::TPoseJoint& joint) { return joint.node == rightUpper; }));
    for (const wem::TPoseJoint& joint : solved.joints) {
        INFO(model.nodes.nodes[joint.node].name);
        CHECK(joint.node != upper);
        CHECK(joint.node != lower);
        CHECK(joint.node != hand);
    }
}

TEST_CASE("a camera's delta is cleared though the pose never takes one", "[repose][reading]") {
    // Saved before the pose refused cameras, it is read until it is gone.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    const u32 camera = Named(model, "bone_foot_left");
    edit::AddReposeSlot(model);
    const wem::PoseDelta turned{Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3f), Vector3f{1, 2, 3}};
    REQUIRE(edit::WriteReposeDelta(model, camera, turned));
    model.nodes.nodes[camera].kind = wem::NodeKind::Camera;
    REQUIRE_FALSE(edit::ReposeHolds(model, camera));
    CHECK_FALSE(edit::WriteReposeDelta(model, camera, turned));
    CHECK_FALSE(edit::ZeroReposeJoints(model, std::span<const u32>(&camera, 1)).empty());
    CHECK(edit::ReposeDeltaOf(model, camera) == wem::PoseDelta{});
}

TEST_CASE("a clip frame is taken on either rig, and undone to the byte", "[repose][clip]") {
    // A pose adopted by name, `Model::tPose` unset: taking a frame sets it,
    // and the undo takes that back too.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    wem::TestPose named;
    named.name = edit::kReposeName;
    named.clip = wem::kInvalidIndex;
    model.testPoses.push_back(named);
    for (wem::Node& node : model.nodes.nodes) {
        node.skin.poseDeltas.resize(model.testPoses.size());
        node.skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    }
    REQUIRE(model.tPose == wem::kInvalidIndex);
    const u32 slot = edit::ReposeSlotOf(model);
    REQUIRE(slot != wem::kInvalidIndex);
    const std::vector<u8> before = Bytes(document);
    const edit::NodePose frame = edit::PoseNodes(document, 0, edit::PoseTime{0, 300, 300});
    const edit::ClipFrameTaken taken = edit::TakeClipFrame(document, 0, 0, 300);
    REQUIRE_FALSE(taken.edit.empty());
    CHECK(document.models.front().tPose == slot);
    // Each node's keys at that frame, and a node the frame leaves still is no
    // source at all.
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        INFO(model.nodes.nodes[n].name);
        const wem::PoseDelta taken1 = edit::ReposeDeltaOf(model, n);
        CHECK(DegreesBetween(taken1.rotation, frame.r[n]) < 1e-4f);
        CHECK((taken1.translation - frame.t[n]).length() < 1e-5f);
        const bool still = DegreesBetween(frame.r[n], Quaternion::identity()) < 1e-4f && frame.t[n].length() == 0.0f;
        CHECK(edit::ReposeSourceOf(model, n) == (still ? wem::TPoseSource::None : wem::TPoseSource::Clips));
    }
    CHECK(DegreesBetween(frame.r[Named(model, "L_lwr_arm_bind_jnt")], Quaternion::identity()) > 1.0f);
    edit::UndoEdit(document, edit::EditStep{taken.edit}, 0);
    CHECK(Bytes(document) == before);

    // An explicit-bind rig rests each node at its own local: the delta takes
    // that rest to the frame's, so the pose worn over it is the frame.
    model.nodes.rig = wem::RigConvention::ExplicitBind;
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    model.nodes.nodes[elbow].local.rotation = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.4f);
    model.nodes.nodes[elbow].local.translation = Vector3f{2, -1, 3};
    const std::vector<u8> explicitBind = Bytes(document);
    const edit::NodePose played = edit::PoseNodes(document, 0, edit::PoseTime{0, 300, 300});
    const edit::ClipFrameTaken bound = edit::TakeClipFrame(document, 0, 0, 300);
    REQUIRE_FALSE(bound.edit.empty());
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        INFO(model.nodes.nodes[n].name);
        const wem::Transform& rest = model.nodes.nodes[n].local;
        const wem::PoseDelta delta = edit::ReposeDeltaOf(model, n);
        CHECK(DegreesBetween((delta.rotation * rest.rotation).normalized(), played.r[n]) < 1e-3f);
        CHECK((rest.translation + delta.translation - played.t[n]).length() < 1e-4f);
    }
    CHECK(DegreesBetween(edit::ReposeDeltaOf(model, elbow).rotation, Quaternion::identity()) > 1.0f);
    edit::UndoEdit(document, edit::EditStep{bound.edit}, 0);
    CHECK(Bytes(document) == explicitBind);
}

// ---- G-gestures (P3): Move is never refused, and the skin follows -----------------

namespace {

bool IsIdentity(const wem::PoseDelta& delta) {
    return std::fabs(std::fabs(delta.rotation.w) - 1.0f) < 1e-6f && delta.translation.length() < 1e-6f;
}

edit::ReposeGesture Press(wem::Document& document, std::span<const u32> nodes, edit::TransformTool tool,
                          bool autoIk, bool mirrored = false) {
    return edit::BeginReposeGesture(document, 0, nodes, nodes.front(), tool, 2, autoIk, mirrored);
}

} // namespace

TEST_CASE("the rest is the preview, constraints included", "[repose][reading]") {
    // The right hand takes the left's rotation. At the new rest the constraint
    // runs again, reads the left hand there and leaves the right where it
    // stands, so the rest has to hold what it did: read before it, the
    // re-bound hand misses the preview by 6.3e-02 of the model.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    const u32 left = Named(model, "bone_hand_left");
    const u32 right = Named(model, "bone_hand_right");
    wem::PoseStage stage;
    stage.id = 1;
    stage.name = "match";
    stage.kind = wem::StageKind::Orientation;
    stage.driven = {right};
    stage.sources = {wem::StageSource{1, left, 1.0f}};
    model.poseStages.push_back(stage);
    PoseByHand(model);

    const edit::NodePose preview = edit::PoseRepose(document, 0);
    const edit::NodePose free = edit::PoseNodes(document, 0, edit::PoseTime{},
                                                edit::TestPoseDeltas(model, edit::ReposeSlotOf(model)),
                                                /*constrain=*/false);
    REQUIRE(DegreesBetween(TurnOf(preview, right), TurnOf(preview, left)) < 1e-3f);
    REQUIRE(DegreesBetween(TurnOf(preview, right), TurnOf(free, right)) > 1.0f);
    const std::vector<wem::Transform> rest = edit::RestOfPose(document, 0);
    CHECK(DegreesBetween(rest[right].rotation, TurnOf(preview, right)) < 1e-3f);

    // Made the rest, the model playing its constraint poses every node's
    // points where the preview posed them: a point carried to the new rest by
    // its node's move, skinned there, against the old point under the preview.
    wem::Document rebound = document;
    REQUIRE(wem::Rebind(rebound, 0, rest).ok);
    const edit::NodePose played = edit::PoseNodes(rebound, 0, edit::PoseTime{});
    const f32 size = ModelSize(model);
    f32 worst = 0;
    u32 worstNode = wem::kInvalidNode;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const Matrix44f turn = wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, rest[n].rotation, Vector3f{1, 1, 1}});
        for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
            const Vector3f v = model.nodes.nodes[n].pivot + probe;
            const Vector3f carried = Apply(turn, probe) + rest[n].translation;
            const f32 off = (Apply(played.skin[n], carried) - Apply(preview.skin[n], v)).length() / size;
            if (off > worst) {
                worst = off;
                worstNode = n;
            }
        }
    }
    // And every clip plays as before, the constraint running on both.
    const wem::Document before = [&] {
        wem::Document plain = document;
        edit::ZeroReposeJoints(plain.models.front(), std::vector<u32>{Named(model, "pelvis_bind_jnt"),
                                                                      Named(model, "L_lwr_arm_bind_jnt"), left});
        return plain;
    }();
    f32 worstClips = 0;
    for (u32 ms = 0; ms <= 600; ms += 50) {
        const edit::PoseTime at{0, ms, static_cast<i32>(ms)};
        const edit::NodePose was = edit::PoseNodes(before, 0, at);
        const edit::NodePose now = edit::PoseNodes(rebound, 0, at);
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            const Matrix44f turn = wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, rest[n].rotation, Vector3f{1, 1, 1}});
            for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                const Vector3f v = model.nodes.nodes[n].pivot + probe;
                const Vector3f carried = Apply(turn, probe) + rest[n].translation;
                worstClips = std::max(worstClips, (Apply(now.skin[n], carried) - Apply(was.skin[n], v)).length() / size);
            }
        }
    }
    std::printf("[repose] constrained: the re-bound model against the preview %.3e of the model (worst %s), "
                "the clip against the old one %.3e\n",
                static_cast<double>(worst),
                worstNode < model.nodes.size() ? model.nodes.nodes[worstNode].name.c_str() : "-",
                static_cast<double>(worstClips));
    CHECK(worst < 1e-5f);
    CHECK(worstClips < 1e-4f);
}

TEST_CASE("armed with no slot, a free move makes it in its own entry", "[repose][gesture]") {
    wem::Document document = Figure(true);
    wem::Model& model = document.models.front();
    REQUIRE(edit::ReposeSlotOf(model) == wem::kInvalidIndex);
    const std::vector<u8> opened = Bytes(document);
    const u32 pad = Named(model, "L_pauldron");
    REQUIRE(model.nodes.nodes[pad].rig.role == wem::RigRole::Pad);
    const edit::NodePose was = edit::PoseRepose(document, 0);

    edit::ReposeGesture gesture = Press(document, std::span<const u32>(&pad, 1), edit::TransformTool::Move, true);
    REQUIRE(gesture.drag.active());
    CHECK(gesture.drag.action() == edit::ReposeAction::Free);
    REQUIRE(edit::ReposeSlotOf(model) != wem::kInvalidIndex);
    const Vector3f step{1.5f, -2.0f, 3.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    CHECK((OriginOf(now.frame[pad]) - (OriginOf(was.frame[pad]) + step)).length() < 1e-4f);
    // Only that node's translation, and yours.
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (n != pad)
            CHECK(IsIdentity(edit::ReposeDeltaOf(model, n)));
    CHECK(std::fabs(edit::ReposeDeltaOf(model, pad).rotation.w - 1.0f) < 1e-6f);
    CHECK(edit::ReposeSourceOf(model, pad) == wem::TPoseSource::You);

    const edit::SkinSetupEdit entry = edit::EndReposeGesture(document, 0, gesture);
    REQUIRE_FALSE(entry.empty());
    edit::UndoEdit(document, edit::EditStep{entry}, 0);
    CHECK(Bytes(document) == opened);
    CHECK(edit::ReposeSlotOf(document.models.front()) == wem::kInvalidIndex);
}

TEST_CASE("nothing in a chain is refused: it moves or turns itself", "[repose][gesture]") {
    wem::Document document = Figure(true);
    const wem::Model& model = document.models.front();
    for (const char* name : {"helper_dummy", "L_pauldron", "L_forearm_twist", "weapon"}) {
        INFO(name);
        const u32 node = Named(model, name);
        REQUIRE(node != wem::kInvalidNode);
        CHECK_FALSE(edit::InChain(model.nodes, node));
        const auto plan = [&](edit::TransformTool tool) {
            return edit::PlanReposeIk(document, 0, std::span<const u32>(&node, 1), node, tool, 2, true, false,
                                      false);
        };
        CHECK(plan(edit::TransformTool::Move).action() == edit::ReposeAction::Free);
        CHECK(plan(edit::TransformTool::Rotate).action() == edit::ReposeAction::Turn);
    }
    // And no press anywhere on the rig, with the switch either way, is refused.
    for (u32 n = 0; n < model.nodes.size(); ++n)
        for (const bool autoIk : {true, false})
            for (const edit::TransformTool tool : {edit::TransformTool::Move, edit::TransformTool::Rotate})
                CHECK(edit::PlanReposeIk(document, 0, std::span<const u32>(&n, 1), n, tool, 2, autoIk, false, false)
                          .active());
}

TEST_CASE("with Auto IK on, a hand's attachment reaches with the hand", "[repose][gesture]") {
    // The marker a press on a hand lands on: free, it moved alone and no arm
    // reached.
    wem::Document document = Figure(true);
    const wem::Model& model = document.models.front();
    const u32 ref = Named(model, "Hand Left Ref");
    const u32 hand = Named(model, "bone_hand_left");
    const auto plan = [&](edit::TransformTool tool, bool autoIk) {
        return edit::PlanReposeIk(document, 0, std::span<const u32>(&ref, 1), ref, tool, 2, autoIk, false, false);
    };
    const edit::ReposeDrag reach = plan(edit::TransformTool::Move, true);
    REQUIRE(reach.action() == edit::ReposeAction::Reach);
    CHECK(reach.plan.limbs.front().end == hand);
    // A hand has no gesture under Rotate, and Auto IK off moves it freely.
    CHECK(plan(edit::TransformTool::Rotate, true).action() == edit::ReposeAction::Turn);
    CHECK(plan(edit::TransformTool::Move, false).action() == edit::ReposeAction::Free);
    // Animations' Auto IK reads it the same.
    CHECK(edit::PlanAutoIk(document, 0, std::span<const u32>(&ref, 1), ref, edit::TransformTool::Move, 2,
                           edit::PoseTime{}, false)
              .action == edit::AutoIkAction::Reach);

    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture = Press(document, std::span<const u32>(&ref, 1), edit::TransformTool::Move, true);
    const Vector3f step{-2.0f, 1.0f, 2.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    CHECK((OriginOf(now.frame[hand]) - (OriginOf(was.frame[hand]) + step)).length() < 1e-3f);
    CHECK((OriginOf(now.frame[ref]) - (OriginOf(was.frame[ref]) + step)).length() < 0.1f);
    CHECK(IsIdentity(edit::ReposeDeltaOf(model, ref)));
}

TEST_CASE("with Auto IK on, a helper the legs hang from moves the Body", "[repose][gesture]") {
    // The marker a press on the pelvis lands on: free, it carried the feet
    // through the floor. Whether the record calls it nothing or a Spine.
    for (const wem::RigRole role : {wem::RigRole::None, wem::RigRole::Spine}) {
        INFO(static_cast<int>(role));
        wem::Document document = Figure(false, 0.0f, /*pelvisHelper=*/true);
        wem::Model& model = document.models.front();
        const u32 helper = Named(model, "Helper_Pelvis");
        const u32 pelvis = Named(model, "pelvis_bind_jnt");
        const u32 footLeft = Named(model, "bone_foot_left");
        const u32 footRight = Named(model, "bone_foot_right");
        REQUIRE(helper != wem::kInvalidNode);
        model.nodes.nodes[helper].rig.role = role;
        REQUIRE(wem::RoleOf(model.nodes, pelvis) == wem::RigRole::Body);
        const std::optional<wem::Limb> leg = wem::LimbOf(model.nodes, footLeft);
        REQUIRE(leg.has_value());
        REQUIRE(model.nodes.nodes[leg->upper].parent == helper);
        const auto plan = [&](edit::TransformTool tool, bool autoIk) {
            return edit::PlanReposeIk(document, 0, std::span<const u32>(&helper, 1), helper, tool, 2, autoIk, false,
                                      false);
        };
        CHECK(plan(edit::TransformTool::Rotate, true).action() == edit::ReposeAction::Body);
        CHECK(plan(edit::TransformTool::Move, false).action() == edit::ReposeAction::Free);

        const edit::NodePose was = edit::PoseRepose(document, 0);
        edit::ReposeGesture gesture =
            Press(document, std::span<const u32>(&helper, 1), edit::TransformTool::Move, true);
        REQUIRE(gesture.drag.action() == edit::ReposeAction::Body);
        CHECK(gesture.drag.plan.bodies == std::vector<u32>{pelvis});
        const Vector3f step{1.0f, 0.5f, -3.0f};
        REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
        const edit::NodePose now = edit::PoseRepose(document, 0);
        CHECK((OriginOf(now.frame[pelvis]) - (OriginOf(was.frame[pelvis]) + step)).length() < 1e-4f);
        CHECK((OriginOf(now.frame[footLeft]) - OriginOf(was.frame[footLeft])).length() < 1e-3f);
        CHECK((OriginOf(now.frame[footRight]) - OriginOf(was.frame[footRight])).length() < 1e-3f);
    }
}

TEST_CASE("with Auto IK on, the Body moves and the planted feet hold", "[repose][gesture]") {
    wem::Document document = Figure();
    const wem::Model& model = document.models.front();
    const u32 pelvis = Named(model, "pelvis_bind_jnt");
    const u32 footLeft = Named(model, "bone_foot_left");
    const u32 footRight = Named(model, "bone_foot_right");
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture =
        Press(document, std::span<const u32>(&pelvis, 1), edit::TransformTool::Move, true);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Body);
    const Vector3f step{2.0f, 1.0f, -3.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    CHECK((edit::ReposeDeltaOf(model, pelvis).translation - step).length() < 1e-4f);
    CHECK((OriginOf(now.frame[pelvis]) - (OriginOf(was.frame[pelvis]) + step)).length() < 1e-4f);
    const f32 held = std::max((OriginOf(now.frame[footLeft]) - OriginOf(was.frame[footLeft])).length(),
                              (OriginOf(now.frame[footRight]) - OriginOf(was.frame[footRight])).length());
    std::printf("[repose] the Body moved %.2f units; the planted feet moved %.2e\n",
                static_cast<double>(step.length()), static_cast<double>(held));
    CHECK(held < 1e-3f);
}

TEST_CASE("with Auto IK off, Move moves an End and turns nothing", "[repose][gesture]") {
    wem::Document document = Figure();
    const wem::Model& model = document.models.front();
    const u32 hand = Named(model, "bone_hand_left");
    const std::optional<wem::Limb> arm = wem::LimbOf(model.nodes, hand);
    REQUIRE(arm.has_value());
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture = Press(document, std::span<const u32>(&hand, 1), edit::TransformTool::Move, false);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Free);
    const Vector3f step{-3.0f, 2.0f, 4.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    CHECK((OriginOf(now.frame[hand]) - (OriginOf(was.frame[hand]) + step)).length() < 1e-4f);
    for (const u32 joint : {arm->upper, arm->lower, arm->end})
        CHECK(DegreesBetween(TurnOf(was, joint), TurnOf(now, joint)) < 1e-3f);
}

TEST_CASE("a free move mirrors across the plane a yawed figure stands in", "[repose][gesture]") {
    // Unsolved, so the figure still stands 40 degrees off the model's plane: a
    // reflection across the model's Y would send the partner the wrong way.
    const f32 yaw = 40.0f;
    wem::Document document = Figure(true, yaw);
    wem::Model& model = document.models.front();
    const u32 left = Named(model, "L_pauldron");
    const u32 right = Named(model, "R_pauldron");
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture =
        Press(document, std::span<const u32>(&left, 1), edit::TransformTool::Move, true, /*mirrored=*/true);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Free);
    REQUIRE(gesture.drag.partners.size() == 1u);
    CHECK(gesture.drag.partners.front() == right);
    const Vector3f step{3.0f, 1.0f, 2.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    const Vector3f across = YawedAboutZ(Vector3f{0, 1, 0}, yaw);
    const Vector3f reflected = step - across * (2.0f * step.dot(across));
    const Vector3f moved = OriginOf(now.frame[right]) - OriginOf(was.frame[right]);
    std::printf("[repose] mirrored across the yawed plane: off by %.2e; across the model's Y it would be off "
                "by %.2f\n",
                static_cast<double>((moved - reflected).length()),
                static_cast<double>((moved - Vector3f{step.x, -step.y, step.z}).length()));
    CHECK((moved - reflected).length() < 1e-4f);
    CHECK(edit::ReposeSourceOf(model, right) == wem::TPoseSource::You);
}

namespace {

/// Turns on the joints above the pads and the weapon, so a gesture's world
/// step or turn reaches its delta through a parent frame that is not the
/// identity — at rest every one is, and a gesture that skipped the parent's
/// frame would pass.
void TurnParents(wem::Model& model) {
    edit::AddReposeSlot(model);
    const auto put = [&](const char* name, const Vector3f& axis, f32 angle) {
        const u32 node = Named(model, name);
        REQUIRE(node != wem::kInvalidNode);
        REQUIRE(edit::WriteReposeDelta(model, node,
                                       wem::PoseDelta{Quaternion::from_axis_angle(axis.normalized(), angle), {}}));
    };
    put("spine_02_bind_jnt", Vector3f{0.3f, 0.2f, 0.9f}, 0.7f);
    put("L_upr_arm_bind_jnt", Vector3f{1, 0, 0}, 0.5f);
    put("R_upr_arm_bind_jnt", Vector3f{1, 0, 0}, -0.5f);
    put("bone_hand_right", Vector3f{0, 1, 0}, 0.4f);
}

} // namespace

TEST_CASE("Rotate turns every topmost node it has", "[repose][gesture]") {
    wem::Document document = Figure(true);
    TurnParents(document.models.front());
    const wem::Model& model = document.models.front();
    const std::vector<u32> both = {Named(model, "L_pauldron"), Named(model, "weapon")};
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture = Press(document, both, edit::TransformTool::Rotate, false);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Turn);
    const Quaternion q = Quaternion::from_axis_angle(Vector3f{0.2f, 0.9f, 0.4f}.normalized(), 0.5f);
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, edit::TurnAboutPoint(q, OriginOf(was.frame[both[0]]))));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    for (const u32 node : both) {
        // Turned by q about its own pivot, in the sense q turns: every point
        // of its frame lands where q about the pivot takes it.
        const Matrix44f turn = edit::TurnAboutPoint(q, OriginOf(was.frame[node]));
        for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}})
            CHECK((Apply(now.frame[node], probe) - Apply(turn, Apply(was.frame[node], probe))).length() < 1e-4f);
    }
}

TEST_CASE("a node picked with its parent turns once, with the parent", "[repose][gesture]") {
    wem::Document document = Figure(true);
    TurnParents(document.models.front());
    const wem::Model& model = document.models.front();
    const u32 upper = Named(model, "L_upr_arm_bind_jnt");
    const u32 pad = Named(model, "L_pauldron");
    const std::vector<u32> nested = {pad, upper};
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture = Press(document, nested, edit::TransformTool::Rotate, false);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Turn);
    CHECK(gesture.drag.movers == std::vector<u32>{upper});
    const Quaternion q = Quaternion::from_axis_angle(Vector3f{0.2f, 0.9f, 0.4f}.normalized(), 0.5f);
    const Matrix44f about = edit::TurnAboutPoint(q, OriginOf(was.frame[upper]));
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, about));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    // Carried by the arm's turn about the shoulder, and by nothing of its own.
    for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}})
        CHECK((Apply(now.frame[pad], probe) - Apply(about, Apply(was.frame[pad], probe))).length() < 1e-4f);
}

TEST_CASE("a gesture that changes nothing is no entry, and changes no source", "[repose][gesture]") {
    // A click, or a frame whose delta is the identity: every delta where the
    // press found it. Neither the slot a first press made nor a source the
    // frame wrote survives it, or a solved joint would turn yours unasked.
    wem::Document document = Figure(true);
    const u32 pad = Named(document.models.front(), "L_pauldron");
    const std::vector<u8> opened = Bytes(document);
    edit::ReposeGesture first = Press(document, std::span<const u32>(&pad, 1), edit::TransformTool::Move, false);
    REQUIRE(edit::ApplyReposeIk(document, 0, first.drag, Matrix44f::identity()));
    CHECK(edit::EndReposeGesture(document, 0, first).empty());
    CHECK(Bytes(document) == opened);

    wem::Model& model = document.models.front();
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    REQUIRE_FALSE(edit::StoreTPose(model, wem::SolveTPose(document, 0, rules)).empty());
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const wem::TPoseSource solved = edit::ReposeSourceOf(model, elbow);
    REQUIRE(solved != wem::TPoseSource::You);
    const std::vector<u8> posed = Bytes(document);
    edit::ReposeGesture turn = Press(document, std::span<const u32>(&elbow, 1), edit::TransformTool::Rotate, false);
    REQUIRE(edit::ApplyReposeIk(document, 0, turn.drag, Matrix44f::identity()));
    CHECK(edit::EndReposeGesture(document, 0, turn).empty());
    CHECK(edit::ReposeSourceOf(model, elbow) == solved);
    CHECK(Bytes(document) == posed);
}

TEST_CASE("a free turn takes its partner, reflected", "[repose][gesture]") {
    const f32 yaw = 40.0f;
    wem::Document document = Figure(true, yaw);
    const wem::Model& model = document.models.front();
    const u32 left = Named(model, "L_pauldron");
    const u32 right = Named(model, "R_pauldron");
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture =
        Press(document, std::span<const u32>(&left, 1), edit::TransformTool::Rotate, false, /*mirrored=*/true);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Turn);
    REQUIRE(gesture.drag.partners == std::vector<u32>{right});
    const Quaternion q = Quaternion::from_axis_angle(Vector3f{0.2f, 0.9f, 0.4f}.normalized(), 0.5f);
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, edit::TurnAboutPoint(q, OriginOf(was.frame[left]))));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    // The figure is symmetric across its yawed plane, so the right pad stands
    // as the left one's mirror image: every point of it, reflected.
    const Vector3f across = YawedAboutZ(Vector3f{0, 1, 0}, yaw);
    const auto reflect = [&](const Vector3f& v) { return v - across * (2.0f * v.dot(across)); };
    CHECK(DegreesBetween(TurnOf(now, left), Quaternion::identity()) > 10.0f);
    for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}})
        CHECK((Apply(now.frame[right], reflect(probe)) - reflect(Apply(now.frame[left], probe))).length() < 1e-4f);
}

TEST_CASE("a hand picked with its fingers still reaches", "[repose][gesture]") {
    // A subtree pick takes what rides the hand along; the plan reads the hand
    // and every End or Body picked, not the fingers, which would make it free.
    wem::Document document = Figure(true);
    const wem::Model& model = document.models.front();
    const u32 hand = Named(model, "bone_hand_left");
    std::vector<u32> picked;
    for (const u32 node : model.nodes.subtree(hand))
        picked.push_back(node);
    REQUIRE(picked.size() > 1u);
    const edit::ReposeDrag plan =
        edit::PlanReposeIk(document, 0, picked, hand, edit::TransformTool::Move, 2, true, false, false);
    CHECK(plan.action() == edit::ReposeAction::Reach);
}

TEST_CASE("a free move under turned parents lands where the gizmo put it", "[repose][gesture]") {
    const f32 yaw = 30.0f;
    wem::Document document = Figure(true, yaw);
    TurnParents(document.models.front());
    const wem::Model& model = document.models.front();
    const u32 left = Named(model, "L_pauldron");
    const u32 right = Named(model, "R_pauldron");
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture =
        Press(document, std::span<const u32>(&left, 1), edit::TransformTool::Move, true, /*mirrored=*/true);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Free);
    REQUIRE(gesture.drag.partners.size() == 1u);
    REQUIRE(gesture.drag.partners.front() == right);
    const Vector3f step{3.0f, 1.0f, 2.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    CHECK(((OriginOf(now.frame[left]) - OriginOf(was.frame[left])) - step).length() < 1e-4f);
    // The partner through its own parent's frame, reflected across the plane
    // the press read — the hips', which the turned spine and shoulders do not
    // move.
    const Vector3f across = gesture.drag.across;
    CHECK(std::fabs(std::fabs(across.dot(YawedAboutZ(Vector3f{0, 1, 0}, yaw))) - 1.0f) < 1e-4f);
    const Vector3f reflected = step - across * (2.0f * step.dot(across));
    CHECK(((OriginOf(now.frame[right]) - OriginOf(was.frame[right])) - reflected).length() < 1e-4f);
}

TEST_CASE("a mirrored reach takes the partner across the plane a yawed figure stands in", "[repose][gesture]") {
    const f32 yaw = 40.0f;
    wem::Document document = Figure(false, yaw);
    const wem::Model& model = document.models.front();
    const u32 left = Named(model, "bone_hand_left");
    const u32 right = Named(model, "bone_hand_right");
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture =
        Press(document, std::span<const u32>(&left, 1), edit::TransformTool::Move, true, /*mirrored=*/true);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Reach);
    REQUIRE(gesture.drag.plan.mirrored.size() == 1u);
    // Toward the shoulder, so the elbow bends: the fixture's arm is nearly
    // straight, and a reach past it would stop short.
    const Vector3f step = (OriginOf(was.frame[Named(model, "L_upr_arm_bind_jnt")]) - OriginOf(was.frame[left])) * 0.2f;
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(document, 0);
    const Vector3f across = YawedAboutZ(Vector3f{0, 1, 0}, yaw);
    const Vector3f reflected = step - across * (2.0f * step.dot(across));
    const f32 off = ((OriginOf(now.frame[right]) - OriginOf(was.frame[right])) - reflected).length();
    std::printf("[repose] a mirrored reach on a figure yawed %.0f degrees: the partner %.2e off the reflection\n",
                static_cast<double>(yaw), static_cast<double>(off));
    CHECK(((OriginOf(now.frame[left]) - OriginOf(was.frame[left])) - step).length() < 1e-3f);
    CHECK(off < 1e-3f);
}

TEST_CASE("a free move, made the rest, leaves every clip where it was", "[repose][gesture]") {
    wem::Document document = Figure(true);
    const wem::Document before = document;
    const u32 pad = Named(document.models.front(), "L_pauldron");
    const u32 hand = Named(document.models.front(), "bone_hand_left");
    const std::vector<u32> moved = {pad, hand};
    edit::ReposeGesture gesture = Press(document, moved, edit::TransformTool::Move, false);
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(Vector3f{2.0f, -1.5f, 3.0f})));
    REQUIRE_FALSE(edit::EndReposeGesture(document, 0, gesture).empty());

    const std::vector<wem::Transform> rest = edit::RestOfPose(document, 0);
    const edit::RebindOutcome bound =
        edit::MakeRestPose(document, 0, rest, {}, edit::ReposeSlotOf(document.models.front()));
    REQUIRE(bound.result.ok);
    REQUIRE(bound.result.nodesMoved > 0);

    // Play as before: a vertex bound to a node, carried to the new rest by that
    // node's move, poses where the old one posed it, at every key and midpoint.
    const f32 size = ModelSize(before.models.front());
    const wem::NodeTree& tree = before.models.front().nodes;
    f32 worst = 0;
    for (u32 clip = 0; clip < before.clips.size(); ++clip) {
        for (u32 ms = 0; ms <= 600; ms += 50) {
            const edit::PoseTime at{clip, ms, static_cast<i32>(ms)};
            const edit::NodePose was = edit::PoseNodes(before, 0, at);
            const edit::NodePose now = edit::PoseNodes(document, 0, at);
            for (u32 n = 0; n < tree.size(); ++n) {
                const Matrix44f move =
                    wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, rest[n].rotation, Vector3f{1, 1, 1}});
                for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                    const Vector3f v = tree.nodes[n].pivot + probe;
                    const Vector3f carried = Apply(move, probe) + rest[n].translation;
                    worst = std::max(worst, (Apply(now.skin[n], carried) - Apply(was.skin[n], v)).length() / size);
                }
            }
        }
    }
    std::printf("[repose] a free move made the rest: worst posed point %.3e of the model\n",
                static_cast<double>(worst));
    CHECK(worst < 1e-4f);
}

TEST_CASE("Mirror from the other side carries the move as well as the turn", "[repose][gesture]") {
    // The wheel's Mirror (§6.3): the left hand moved and turned by hand, then
    // the right arm takes both, reflected across the plane the figure stands
    // in — not the model's, which a figure bound yawed is 30 degrees off.
    const f32 yaw = 30.0f;
    wem::Document document = Figure(false, yaw);
    wem::Model& model = document.models.front();
    const u32 left = Named(model, "bone_hand_left");
    const u32 right = Named(model, "bone_hand_right");
    const edit::NodePose was = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture = Press(document, std::span<const u32>(&left, 1), edit::TransformTool::Move, false);
    const Vector3f step{2.0f, 3.0f, -1.0f};
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(step)));
    REQUIRE_FALSE(edit::EndReposeGesture(document, 0, gesture).empty());
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{0.3f, 0.8f, 0.5f}.normalized(), 0.6f);
    REQUIRE(edit::TurnReposeJoint(model, left, edit::PoseRepose(document, 0), turn));

    REQUIRE_FALSE(edit::MirrorTPoseLimbs(document, 0, std::span<const u32>(&right, 1)).empty());
    const edit::NodePose now = edit::PoseRepose(document, 0);
    const Vector3f across = YawedAboutZ(Vector3f{0, 1, 0}, yaw);
    const Vector3f reflected = step - across * (2.0f * step.dot(across));
    CHECK(((OriginOf(now.frame[right]) - OriginOf(was.frame[right])) - reflected).length() < 1e-4f);
    CHECK(edit::ReposeSourceOf(document.models.front(), right) == wem::TPoseSource::You);
    // The left side is where the move put it.
    CHECK(((OriginOf(now.frame[left]) - OriginOf(was.frame[left])) - step).length() < 1e-4f);
    // And the turn: the figure is symmetric across its yawed plane, so the
    // right hand stands as the left one's mirror image, every point of it.
    const auto reflect = [&](const Vector3f& v) { return v - across * (2.0f * v.dot(across)); };
    f32 off = 0;
    for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}})
        off = std::max(off, (Apply(now.frame[right], reflect(probe)) - reflect(Apply(now.frame[left], probe))).length());
    std::printf("[repose] Mirror on a figure yawed %.0f degrees: the right hand %.2e off the left's reflection\n",
                static_cast<double>(yaw), static_cast<double>(off));
    CHECK(DegreesBetween(TurnOf(now, left), Quaternion::identity()) > 10.0f);
    CHECK(off < 1e-4f);
}

// ---- The third review -------------------------------------------------------------

TEST_CASE("a solve starts from a clip frame, and keeps what no rule reaches", "[repose][clip]") {
    // D§3: the solve goes onto the stored deltas. A frame's elbows and knees
    // are where the limbs are pressed from and turned on from, moves and all;
    // a joint no rule reaches keeps the frame whole.
    wem::Document document = Figure(true);
    wem::Model& model = document.models.front();
    REQUIRE_FALSE(edit::TakeClipFrame(document, 0, 0, 300).edit.empty());
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 spine = Named(model, "spine_02_bind_jnt");
    const u32 finger = Named(model, "L_finger_01");
    const u32 helper = Named(model, "helper_dummy");
    REQUIRE(edit::ReposeSourceOf(model, elbow) == wem::TPoseSource::Clips);
    // The frame as a clip that moves them too would give it: the chest leant
    // 20 degrees about the shoulders' line, which leaves them square and so no
    // rule's; the elbow moved across its bone; two joints no rule turns.
    const wem::PoseDelta spineFrame{Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.35f), Vector3f{0, 0, 0}};
    const wem::PoseDelta elbowFrame{edit::ReposeDeltaOf(model, elbow).rotation, Vector3f{-1.5f, 0.0f, 2.0f}};
    const wem::PoseDelta fingerFrame{Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.4f), Vector3f{0.2f, 0, 0.3f}};
    const wem::PoseDelta helperFrame{Quaternion::from_axis_angle(Vector3f{1, 0, 0}, -0.3f), Vector3f{0, 1.5f, 0}};
    REQUIRE(edit::WriteReposeDelta(model, spine, spineFrame, wem::TPoseSource::Clips));
    REQUIRE(edit::WriteReposeDelta(model, elbow, elbowFrame, wem::TPoseSource::Clips));
    REQUIRE(edit::WriteReposeDelta(model, finger, fingerFrame, wem::TPoseSource::Clips));
    REQUIRE(edit::WriteReposeDelta(model, helper, helperFrame, wem::TPoseSource::Clips));

    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    wem::TPoseResult solved;
    REQUIRE_FALSE(edit::SolveAndStoreTPose(document, 0, rules, nullptr, solved).empty());
    for (const auto& [node, frame] :
         {std::pair{spine, spineFrame}, std::pair{finger, fingerFrame}, std::pair{helper, helperFrame}}) {
        INFO(model.nodes.nodes[node].name);
        CHECK(edit::ReposeDeltaOf(model, node) == frame);
        CHECK(edit::ReposeSourceOf(model, node) == wem::TPoseSource::Clips);
    }
    // The elbow is the solve's now, and its move still the frame's.
    CHECK(edit::ReposeSourceOf(model, elbow) == wem::TPoseSource::Record);
    CHECK((edit::ReposeDeltaOf(model, elbow).translation - elbowFrame.translation).length() < 1e-6f);
    // And every limb lands where a strict T asks, pressed where the frame
    // stood it.
    const wem::TPoseScore score = wem::MeasureTPose(model, edit::RestOfPose(document, 0), rules.canon);
    u32 aimed = 0;
    for (const wem::TPoseScoreRow& row : score.rows) {
        if (row.kind != wem::TPoseScoreKind::Aim || row.role == wem::RigRole::End)
            continue;
        INFO(model.nodes.nodes[row.node].name);
        CHECK(row.value < 1.0f);
        ++aimed;
    }
    CHECK(aimed == 8u);
}

TEST_CASE("a re-solve keeps yours in a pose adopted by name", "[repose][tpose]") {
    // `Model::tPose` unset, as a file saved before the field was: the solve
    // finds the slot by its name, or what is yours is solved over.
    wem::Document document = Figure();
    wem::Model& model = document.models.front();
    wem::TestPose named;
    named.name = "T-Pose";
    named.clip = wem::kInvalidIndex;
    model.testPoses.push_back(named);
    for (wem::Node& node : model.nodes.nodes) {
        node.skin.poseDeltas.resize(model.testPoses.size());
        node.skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
    }
    REQUIRE(model.tPose == wem::kInvalidIndex);
    const u32 elbow = Named(model, "L_lwr_arm_bind_jnt");
    const u32 hand = Named(model, "bone_hand_left");
    const wem::PoseDelta mine{Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.35f), Vector3f{1.0f, 0, 0}};
    REQUIRE(edit::WriteReposeDelta(model, elbow, mine));
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    wem::TPoseResult solved;
    REQUIRE_FALSE(edit::SolveAndStoreTPose(document, 0, rules, nullptr, solved).empty());
    CHECK(edit::ReposeDeltaOf(model, elbow) == mine);
    CHECK(std::any_of(solved.limbs.begin(), solved.limbs.end(),
                      [&](const wem::TPoseLimb& row) { return row.end == hand && row.held; }));
}

TEST_CASE("entering Edit Mode alone keeps what the T-pose reads, when asked", "[repose][optimize]") {
    // Q8, and the user's choice as Edit Model asks it.
    ConversionOptimize choice;
    const std::optional<wem::OptimizeOptions> import = edit::OptimizeOptionsOf(choice, true);
    REQUIRE(import.has_value());
    CHECK(import->reduceNodes);
    REQUIRE(static_cast<bool>(import->keepNodes));
    const wem::Document document = Figure(true);
    CHECK(import->keepNodes(document, 0) == wem::TPoseNodes(document, 0));
    const std::optional<wem::OptimizeOptions> exported = edit::OptimizeOptionsOf(choice, false);
    REQUIRE(exported.has_value());
    CHECK_FALSE(static_cast<bool>(exported->keepNodes));
    choice.keepTPose = false;
    CHECK_FALSE(static_cast<bool>(edit::OptimizeOptionsOf(choice, true)->keepNodes));
    choice.keepTPose = true;
    choice.nodes = false;
    CHECK_FALSE(static_cast<bool>(edit::OptimizeOptionsOf(choice, true)->keepNodes));
    ConversionOptimize none;
    none.meshes = none.nodes = none.materials = none.keys = false;
    CHECK_FALSE(edit::OptimizeOptionsOf(none, true).has_value());
}

TEST_CASE("Auto IK starts on in Reposing and off in Animations", "[repose][gesture]") {
    // The user's answer to Q5: a pose is set by its chains; keys are not.
    const edit::TransformOptions options;
    CHECK(options.reposeAutoIk);
    CHECK_FALSE(options.autoIk);
}

TEST_CASE("a kept offset needs no moving: taken again at the new rest, it is the one it had", "[repose][reading]") {
    // A Position and an Orientation stage keeping their offsets, taken at the
    // old rest. The new rest is read with the stages, as the preview draws, so
    // at it each driven node stands just where its stage keeps it, and the
    // offset taken there again is the same one. (An Orientation's is the
    // identity either way: a pivot rig's rest turns nothing.)
    for (const wem::StageKind kind : {wem::StageKind::Position, wem::StageKind::Orientation}) {
        wem::Document document = Figure();
        wem::Model& model = document.models.front();
        wem::PoseStage stage;
        stage.id = 1;
        stage.name = "keep";
        stage.kind = kind;
        stage.driven = {Named(model, "bone_hand_right")};
        stage.sources = {wem::StageSource{1, Named(model, "bone_hand_left"), 1.0f}};
        stage.keepOffset = true;
        wem::CaptureStageOffset(document, 0, stage);
        if (kind == wem::StageKind::Position)
            REQUIRE(stage.offset.translation.length() > 1.0f);
        model.poseStages.push_back(stage);
        PoseByHand(model);
        const f32 size = ModelSize(model);
        REQUIRE(wem::Rebind(document, 0, edit::RestOfPose(document, 0)).ok);
        wem::PoseStage again = document.models.front().poseStages.front();
        wem::CaptureStageOffset(document, 0, again);
        INFO((kind == wem::StageKind::Position ? "Position" : "Orientation"));
        CHECK((again.offset.translation - stage.offset.translation).length() < 1e-5f * size);
        CHECK(DegreesBetween(again.offset.rotation, stage.offset.rotation) < 1e-3f);
    }
}

// ---- The dry run's cost (§0 row 14) -----------------------------------------------

namespace {

fs::path MdlRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::optional<wem::Document> ImportMdx(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok() || imported.value->models.empty())
        return std::nullopt;
    return std::move(*imported.value);
}

} // namespace

TEST_CASE("the dry run is a button's cost", "[repose][dryrun][corpus]") {
    // The HD footman under its T-pose, and the corpus model with the most
    // clips (340) under a turn on every bone and a lift: the budget is one
    // frame, 16 ms, past which the run moves to the task thread.
    const std::pair<const char*, bool> models[] = {
        {"war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx", true}, {"WoWTest/militia.mdx", false}};
    u32 measured = 0;
    for (const auto& [name, solve] : models) {
        std::optional<wem::Document> document = ImportMdx(MdlRoot() / name);
        if (!document) {
            WARN("no model at " << name);
            continue;
        }
        wem::EnsureRig(document->models.front());
        const wem::Model& model = document->models.front();
        std::vector<wem::Transform> rest;
        if (solve) {
            wem::TPoseRules rules;
            rules.canon = wem::TPoseCanon::StrictT();
            rest = wem::TPoseRest(model, wem::SolveTPose(*document, 0, rules));
        } else {
            rest.resize(model.nodes.size());
            const Quaternion turn = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.2f);
            for (u32 n = 0; n < model.nodes.size(); ++n) {
                rest[n].translation = model.nodes.nodes[n].pivot + Vector3f{0, 0, 3};
                rest[n].rotation = model.nodes.nodes[n].kind == wem::NodeKind::Bone ? turn : Quaternion::identity();
            }
        }
        // The copy is taken on the thread that owns the document; the re-bind
        // is what can run off it.
        const auto start = std::chrono::steady_clock::now();
        wem::Document scratch = edit::ReposeScratch(*document, 0);
        const auto copied = std::chrono::steady_clock::now();
        const wem::RebindResult report = wem::Rebind(scratch, 0, rest);
        const auto done = std::chrono::steady_clock::now();
        const f64 copyMs = std::chrono::duration<f64, std::milli>(copied - start).count();
        const f64 bindMs = std::chrono::duration<f64, std::milli>(done - copied).count();
        u32 clips = 0;
        for (const wem::Clip& clip : document->clips)
            clips += clip.model == 0 ? 1u : 0u;
        std::printf("[dryrun] %-55s %3u clips, %4u nodes moved, %6u keys rewritten: copy %.1f ms, re-bind %.1f ms\n",
                    name, clips, report.nodesMoved, report.keysRewritten, copyMs, bindMs);
        CHECK(report.ok);
        ++measured;
    }
    if (measured == 0)
        WARN("no corpus: the dry run was not timed");
}

// ---- Take the change (P5), on the HD footman ---------------------------------------

TEST_CASE("taking the change plays the pose through the footman's clips", "[repose][carry][corpus]") {
    std::optional<wem::Document> document =
        ImportMdx(MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx");
    if (!document) {
        WARN("no HD footman: take the change was not measured on it");
        return;
    }
    wem::EnsureRig(document->models.front());
    wem::Model& model = document->models.front();
    const f32 size = ModelSize(model);
    // A pose by hand on a pauldron and a prop: the fix take the change exists
    // for — moved off the arm, and off it in the attack too.
    u32 pad = wem::kInvalidNode, prop = wem::kInvalidNode;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        if (pad == wem::kInvalidNode && model.nodes.nodes[n].rig.role == wem::RigRole::Pad)
            pad = n;
        if (prop == wem::kInvalidNode && model.nodes.nodes[n].rig.role == wem::RigRole::Prop)
            prop = n;
    }
    REQUIRE(pad != wem::kInvalidNode);
    REQUIRE(prop != wem::kInvalidNode);
    edit::AddReposeSlot(model);
    REQUIRE(edit::WriteReposeDelta(
        model, pad,
        wem::PoseDelta{Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.35f), Vector3f{0.0f, 1.5f, 4.0f}}));
    REQUIRE(edit::WriteReposeDelta(
        model, prop,
        wem::PoseDelta{Quaternion::from_axis_angle(Vector3f{0.2f, 0.9f, 0.3f}.normalized(), -0.5f),
                       Vector3f{2.0f, 0.0f, -1.0f}}));
    const u32 slot = edit::ReposeSlotOf(model);
    const std::vector<edit::NodeDelta> pending = edit::TestPoseDeltas(model, slot);
    const wem::Document posed = *document;

    const std::vector<wem::Transform> rest = edit::RestOfPose(*document, 0);
    const std::vector<wem::PoseDelta> carry = edit::ReposeDeltas(model);
    wem::RebindOptions options;
    options.carry = carry;
    const edit::RebindOutcome bound = edit::MakeRestPose(*document, 0, rest, options, slot);
    REQUIRE(bound.result.ok);
    REQUIRE_FALSE(bound.edit.empty());

    // Every clip frame of the new model is the old one with the pose laid
    // over it: a vertex carried to the new rest by its node's move poses where
    // the old model, wearing the pose, put it.
    const wem::NodeTree& tree = posed.models.front().nodes;
    // A stretched node under a turn is a reported case, not a gap of this
    // one: a turn does not commute with a scale that differs by axis, and
    // everything under it rides the stretch (§5.3).
    std::vector<u8> reported(tree.size(), 0);
    for (const wem::RebindStructural& row : bound.result.cases)
        if (row.which == wem::RebindCase::NonUniformScale && row.node < tree.size())
            for (const u32 under : tree.subtree(row.node))
                reported[under] = 1;
    const u32 skipped = static_cast<u32>(std::count(reported.begin(), reported.end(), u8{1}));
    f32 worst = 0;
    u32 frames = 0;
    for (const char* name : {"stand", "walk", "attack"}) {
        u32 clip = wem::kInvalidIndex;
        for (u32 c = 0; c < posed.clips.size() && clip == wem::kInvalidIndex; ++c) {
            std::string lower = posed.clips[c].name;
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (posed.clips[c].model == 0 && lower.rfind(name, 0) == 0)
                clip = c;
        }
        REQUIRE(clip != wem::kInvalidIndex);
        const u32 duration = static_cast<u32>(posed.clips[clip].duration * 1000.0f + 0.5f);
        for (u32 ms = 0; ms <= duration; ms += 33) {
            const edit::PoseTime at{clip, ms, static_cast<i32>(ms)};
            const edit::NodePose was = edit::PoseNodes(posed, 0, at, pending);
            const edit::NodePose now = edit::PoseNodes(*document, 0, at);
            ++frames;
            for (u32 n = 0; n < tree.size(); ++n) {
                if (reported[n] != 0)
                    continue;
                const Matrix44f turn =
                    wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, rest[n].rotation, Vector3f{1, 1, 1}});
                for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                    const Vector3f v = tree.nodes[n].pivot + probe;
                    const Vector3f carried = Apply(turn, probe) + rest[n].translation;
                    worst = std::max(worst, (Apply(now.skin[n], carried) - Apply(was.skin[n], v)).length() / size);
                }
            }
        }
    }
    std::printf("[repose] take the change on the HD footman: %u frames of Stand, Walk and Attack, worst %.3e of the "
                "model; %u nodes under a reported stretch not measured\n",
                frames, static_cast<double>(worst), skipped);
    CHECK(worst < 1e-4f);
    // The skip comes from the code under test, so it is bounded: the weapon's
    // stretch, not the model.
    CHECK(skipped <= 2u);
}

// ---- From a clip (P6), on the HD footman -----------------------------------------------

TEST_CASE("a clip frame taken as the pose, then made the rest", "[repose][clip][corpus]") {
    std::optional<wem::Document> document =
        ImportMdx(MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx");
    if (!document) {
        WARN("no HD footman: From a clip was not measured on it");
        return;
    }
    wem::EnsureRig(document->models.front());
    const wem::Document before = *document;
    const f32 size = ModelSize(before.models.front());
    const wem::NodeTree& tree = before.models.front().nodes;
    const auto clipNamed = [&](const char* name) {
        for (u32 c = 0; c < before.clips.size(); ++c) {
            std::string lower = before.clips[c].name;
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (before.clips[c].model == 0 && lower.rfind(name, 0) == 0)
                return c;
        }
        return wem::kInvalidIndex;
    };
    const u32 attack = clipNamed("attack");
    REQUIRE(attack != wem::kInvalidIndex);
    const u32 ms = static_cast<u32>(before.clips[attack].duration * 500.0f);

    const edit::ClipFrameTaken taken = edit::TakeClipFrame(*document, 0, attack, ms);
    REQUIRE_FALSE(taken.edit.empty());
    // A scaled node keeps its rest scale, so it and what rides it are not the
    // frame; everything else is.
    std::vector<u8> scaled(tree.size(), 0);
    for (const u32 n : taken.scaled)
        for (const u32 under : tree.subtree(n))
            scaled[under] = 1;

    // The preview is the clip at that moment.
    const edit::NodePose preview = edit::PoseRepose(*document, 0);
    const edit::NodePose frame = edit::PoseNodes(before, 0, edit::PoseTime{attack, ms, static_cast<i32>(ms)});
    f32 worstPreview = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (scaled[n] != 0)
            continue;
        for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
            const Vector3f v = tree.nodes[n].pivot + probe;
            worstPreview = std::max(worstPreview, (Apply(preview.skin[n], v) - Apply(frame.skin[n], v)).length() / size);
        }
    }

    // Made the rest, playing as before.
    const std::vector<wem::Transform> rest = edit::RestOfPose(*document, 0);
    const edit::RebindOutcome bound =
        edit::MakeRestPose(*document, 0, rest, {}, edit::ReposeSlotOf(document->models.front()));
    REQUIRE(bound.result.ok);
    // And a stretch the re-bind reports is not measured either (§5.3).
    std::vector<u8> reported = scaled;
    for (const wem::RebindStructural& row : bound.result.cases)
        if (row.which == wem::RebindCase::NonUniformScale && row.node < tree.size())
            for (const u32 under : tree.subtree(row.node))
                reported[under] = 1;
    // The frame moved the portrait camera; the pose left it where it was, and
    // no gesture takes one either.
    u32 cameras = 0;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Camera) {
            ++cameras;
            CHECK((document->models.front().nodes.nodes[n].pivot - tree.nodes[n].pivot).length() == 0.0f);
            CHECK_FALSE(edit::PlanReposeIk(*document, 0, std::span<const u32>(&n, 1), n, edit::TransformTool::Move,
                                           2, true, false, false)
                            .active());
        }
    CHECK(cameras > 0u);
    // The skips come from the code under test, so they are bounded: the
    // scaled nodes and the weapon's stretch, not the model (4 measured).
    const u32 skipped = static_cast<u32>(std::count(reported.begin(), reported.end(), u8{1}));
    std::printf("[repose] From a clip: %u of %u nodes not measured (scaled, or under a reported stretch)\n", skipped,
                tree.size());
    CHECK(skipped <= 6u);
    f32 worstClips = 0;
    for (const char* name : {"stand", "walk", "attack"}) {
        const u32 clip = clipNamed(name);
        REQUIRE(clip != wem::kInvalidIndex);
        const u32 duration = static_cast<u32>(before.clips[clip].duration * 1000.0f + 0.5f);
        for (u32 t = 0; t <= duration; t += 33) {
            const edit::PoseTime at{clip, t, static_cast<i32>(t)};
            const edit::NodePose was = edit::PoseNodes(before, 0, at);
            const edit::NodePose now = edit::PoseNodes(*document, 0, at);
            for (u32 n = 0; n < tree.size(); ++n) {
                if (reported[n] != 0)
                    continue;
                const Matrix44f turn =
                    wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, rest[n].rotation, Vector3f{1, 1, 1}});
                for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                    const Vector3f v = tree.nodes[n].pivot + probe;
                    const Vector3f carried = Apply(turn, probe) + rest[n].translation;
                    worstClips =
                        std::max(worstClips, (Apply(now.skin[n], carried) - Apply(was.skin[n], v)).length() / size);
                }
            }
        }
    }

    // And the new rest mesh is the old one posed at that frame, vertex for
    // vertex where one bone holds it.
    f32 worstMesh = 0;
    u32 measured = 0;
    for (usize m = 0; m < before.models.front().meshes.size(); ++m) {
        const wem::Mesh& old = before.models.front().meshes[m];
        const auto was = old.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const auto now = document->models.front().meshes[m].attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                                                     wem::geom::Domain::Vertex);
        for (u32 v = 0; v < was.size() && v < now.size() && v < old.skin.vertexCount(); ++v) {
            u32 bone = wem::kInvalidNode;
            u32 holders = 0;
            for (const wem::geom::Influence& one : old.skin.forVertex(v))
                if (one.weight > 0.0f) {
                    bone = one.bone;
                    ++holders;
                }
            if (holders != 1 || bone >= tree.size() || scaled[bone] != 0)
                continue;
            ++measured;
            worstMesh = std::max(worstMesh, (now[v] - Apply(frame.skin[bone], was[v])).length() / size);
        }
    }
    std::printf("[repose] Attack at %u ms taken as the pose: preview against the clip %.3e, clips after the press "
                "%.3e, the rest mesh against the frame %.3e over %u singly-held vertices, of the model; %zu scaled "
                "nodes left at their rest scale\n",
                ms, static_cast<double>(worstPreview), static_cast<double>(worstClips),
                static_cast<double>(worstMesh), measured, taken.scaled.size());
    CHECK(worstPreview < 1e-5f);
    CHECK(worstClips < 1e-4f);
    CHECK(measured > 0u);
    CHECK(worstMesh < 1e-4f);
}

// ---- Auto IK in Reposing is Animations' (the user's rule, 2026-10-07) ----------------

#include <whiteout/models/wem/parser.h>

namespace {

/// The farthest any node stands, after the same Move press and @p step on
/// @p node, between Reposing with Auto IK on and Animations' Auto IK keying a
/// clip that keys nothing. @p action is what Reposing made of the press.
f32 ReposeAgainstAnimations(const wem::Document& opened, u32 node, const Vector3f& step,
                            edit::ReposeAction* action = nullptr) {
    wem::Document posed = opened;
    edit::ReposeGesture gesture = Press(posed, std::span<const u32>(&node, 1), edit::TransformTool::Move, true);
    if (action)
        *action = gesture.drag.action();
    const bool reposed = edit::ApplyReposeIk(posed, 0, gesture.drag, Matrix44f::translation(step));
    const edit::NodePose a = edit::PoseRepose(posed, 0);

    wem::Document keyed = opened;
    edit::NewClip spec;
    spec.name = "empty";
    edit::AddClip(keyed, 0, spec);
    edit::PoseTime when{static_cast<u32>(keyed.clips.size() - 1), 0, 0};
    when.globals = false;
    const edit::AutoIkDrag drag =
        edit::PlanAutoIk(keyed, 0, std::span<const u32>(&node, 1), node, edit::TransformTool::Move, 2, when, true);
    const edit::KeyDrag keys = edit::BeginKeyDrag(keyed, 0, when.clip);
    const bool wrote = edit::ApplyAutoIk(keyed, 0, keys, drag, Matrix44f::translation(step));
    const edit::NodePose b = edit::PoseNodes(keyed, 0, when);
    // A free move is Reposing's own: Animations refuses a chain with nothing
    // above it to turn, and leaves what is in no chain to a plain key drag.
    if (gesture.drag.action() == edit::ReposeAction::Free)
        return 0.0f;
    REQUIRE(reposed == wrote);
    f32 worst = 0.0f;
    for (u32 n = 0; n < a.frame.size() && n < b.frame.size(); ++n)
        worst = std::max(worst, (OriginOf(a.frame[n]) - OriginOf(b.frame[n])).length());
    return worst;
}

} // namespace

TEST_CASE("with Auto IK on, the end of a chain reaches as it does in Animations", "[repose][gesture]") {
    // A finger is no limb's part, and moved freely it left the hand behind. The
    // record names it a Digit (EDIT_MODE_TPOSE_NEXT_PLAN.md N1), still a run of
    // joints to a drag.
    const wem::Document document = Figure(true);
    const wem::Model& model = document.models.front();
    const u32 finger = Named(model, "L_finger_01");
    const u32 hand = Named(model, "bone_hand_left");
    REQUIRE(wem::RoleOf(model.nodes, finger) == wem::RigRole::Digit);
    CHECK(edit::InChain(model.nodes, finger));

    wem::Document posed = document;
    const edit::NodePose was = edit::PoseRepose(posed, 0);
    edit::ReposeGesture gesture = Press(posed, std::span<const u32>(&finger, 1), edit::TransformTool::Move, true);
    REQUIRE(gesture.drag.action() == edit::ReposeAction::Chain);
    const Vector3f step{-2.0f, 1.0f, 2.0f};
    REQUIRE(edit::ApplyReposeIk(posed, 0, gesture.drag, Matrix44f::translation(step)));
    const edit::NodePose now = edit::PoseRepose(posed, 0);
    // The chain above it turned and nothing stretched: the finger is as far
    // from the hand as it was, and no delta carries a move.
    CHECK(std::fabs((OriginOf(now.frame[finger]) - OriginOf(now.frame[hand])).length() -
                    (OriginOf(was.frame[finger]) - OriginOf(was.frame[hand])).length()) < 1e-3f);
    CHECK((OriginOf(now.frame[finger]) - OriginOf(was.frame[finger])).length() > 1.0f);
    for (u32 n = 0; n < posed.models.front().nodes.size(); ++n)
        CHECK(edit::ReposeDeltaOf(posed.models.front(), n).translation.length() < 1e-6f);

    // And every joint of a chain lands where Animations' Auto IK lands it.
    const Vector3f steps[] = {{0, 0, 6}, {4, 0, 0}, {0, 5, 2}, {-3, -2, 4}};
    u32 solved = 0;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        if (!edit::InChain(model.nodes, n))
            continue;
        INFO(model.nodes.nodes[n].name);
        for (const Vector3f& one : steps) {
            edit::ReposeAction action = edit::ReposeAction::Free;
            const f32 apart = ReposeAgainstAnimations(document, n, one, &action);
            if (action == edit::ReposeAction::Free)
                continue; // nothing above it to turn, which Animations refuses
            CHECK(apart < 1e-3f);
            ++solved;
        }
    }
    CHECK(solved >= 4 * 13);
}

TEST_CASE("the two-handed footman's chains reach as they do in Animations", "[repose][gesture][corpus]") {
    wem::Parser parser;
    std::optional<wem::Document> document =
        parser.parse((MdlRoot() / "TwoHandFooty/two_handed_footy.wem").string());
    if (!document)
        document = ImportMdx(MdlRoot() / "TwoHandFooty/footman_two_handed_sword.mdx");
    if (!document) {
        WARN("no two-handed footman: its chains were not measured");
        return;
    }
    wem::EnsureRig(document->models.front());
    const wem::NodeTree& tree = document->models.front().nodes;
    u32 chains = 0;
    f32 worst = 0.0f;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (!edit::InChain(tree, n))
            continue;
        edit::ReposeAction action = edit::ReposeAction::Free;
        const f32 apart = ReposeAgainstAnimations(*document, n, Vector3f{-6, -5, 7}, &action);
        if (action == edit::ReposeAction::Free)
            continue;
        INFO(tree.nodes[n].name);
        CHECK(apart < 1e-3f);
        worst = std::max(worst, apart);
        chains += action == edit::ReposeAction::Chain ? 1u : 0u;
    }
    std::printf("[repose] two-handed footman: %u chain presses, worst %.2e units from Animations\n", chains,
                static_cast<double>(worst));
    // Its fingers, thumbs and plume: three joints each.
    CHECK(chains >= 30);
    for (const char* name : {"finger_R0_2_jnt", "thumb_L0_1_jnt", "plume_C0_3_jnt", "arm_R0_4_jnt"}) {
        INFO(name);
        const u32 node = Named(document->models.front(), name);
        REQUIRE(node != wem::kInvalidNode);
        CHECK(edit::PlanReposeIk(*document, 0, std::span<const u32>(&node, 1), node, edit::TransformTool::Move, 2,
                                 true, false, false)
                  .action() == edit::ReposeAction::Chain);
    }
    // What hangs alone in no chain still moves itself.
    for (const char* name : {"pauldron_L0_0_jnt", "Greaves_L0_0_jnt", "helmet_opening_jnt"}) {
        INFO(name);
        const u32 node = Named(document->models.front(), name);
        REQUIRE(node != wem::kInvalidNode);
        CHECK(edit::PlanReposeIk(*document, 0, std::span<const u32>(&node, 1), node, edit::TransformTool::Move, 2,
                                 true, false, false)
                  .action() == edit::ReposeAction::Free);
    }
}

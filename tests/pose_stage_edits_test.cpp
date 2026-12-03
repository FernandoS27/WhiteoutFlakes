// The pose stage edits (edit/pose_stage_edits.h; WEM_ANIMATION_RUNTIME_PLAN.md
// §9), the node panel's constraints among them: each one journal entry whose
// undo puts the document back to the byte, a stage that loses its node going
// with it and a constraint that loses a source keeping the rest.
#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stage_bake.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/presence.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

/// A root bone, a head on it, a target helper, and one clip.
wem::Document Rig() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, wem::NodeKind kind) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = kind;
        return model.nodes.add(made);
    };
    const u32 root = node("root", wem::kInvalidNode, wem::NodeKind::Bone);
    node("head", root, wem::NodeKind::Bone);
    node("target", wem::kInvalidNode, wem::NodeKind::Helper);
    wem::Clip clip;
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.containers.emplace_back();
    document.clips.push_back(clip);
    return document;
}

constexpr u32 kHead = 1;
constexpr u32 kTarget = 2;

} // namespace

TEST_CASE("adding and changing a stage each undo to the byte", "[stages]") {
    edit::EditSession session{Rig(), wem::ProfileId::Wc3Reforged};
    const wem::Document original = session.Document();

    REQUIRE(session.Commit(
        edit::AddStage(session.Document(), 0, wem::StageKind::LookAt, {kHead}, {kTarget}, "Look At")));
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.poseStages.size() == 1u);
    CHECK(wem::StageWeightChannel(model, model.poseStages[0]) != nullptr);
    const wem::Document added = session.Document();

    wem::PoseStage changed = model.poseStages[0];
    changed.axis = Vector3f{0, 0, 1};
    changed.enabled = false;
    REQUIRE(session.Commit(edit::SetStage(session.Document(), 0, 0, changed)));
    CHECK_FALSE(session.Document().models[0].poseStages[0].enabled);
    const wem::Document edited = session.Document();

    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), added));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), original));
    REQUIRE(session.Redo());
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), edited));
}

TEST_CASE("removing a stage takes its weight's keys, and undo gives them back", "[stages]") {
    wem::Document document = Rig();
    edit::AddStage(document, 0, wem::StageKind::LookAt, {kHead}, {kTarget}, "Look At");
    const u32 weight = wem::StageWeightChannel(document.models[0], document.models[0].poseStages[0])->id;
    wem::SubTrack key;
    key.channel = weight;
    key.times = {0.0f};
    const f32 half = 0.5f;
    key.values.resize(sizeof(f32));
    std::memcpy(key.values.data(), &half, sizeof(f32));
    document.clips[0].containers[0].subTracks.push_back(key);

    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    const wem::Document keyed = session.Document();
    REQUIRE(session.Commit(edit::RemoveStage(session.Document(), 0, 0)));
    CHECK(session.Document().models[0].poseStages.empty());
    CHECK(session.Document().models[0].animChannels.find(weight) == nullptr);
    CHECK(session.Document().clips[0].containers[0].subTracks.empty());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), keyed));
}

TEST_CASE("removing a constraint's source keeps the constraint, and removing its node removes it",
          "[stages]") {
    edit::EditSession session{Rig(), wem::ProfileId::Wc3Reforged};
    REQUIRE(session.Commit(
        edit::AddStage(session.Document(), 0, wem::StageKind::Position, {kHead}, {kTarget}, "Position")));
    const wem::Document staged = session.Document();
    REQUIRE(session.Commit(edit::RemoveNodes(session.Document(), 0, {kTarget})));
    REQUIRE(session.Document().models[0].poseStages.size() == 1u);
    CHECK(session.Document().models[0].poseStages[0].sources.empty());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), staged));

    REQUIRE(session.Commit(edit::RemoveNodes(session.Document(), 0, {kHead})));
    CHECK(session.Document().models[0].poseStages.empty());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), staged));
}

TEST_CASE("a Link's sources start off, and a source added and removed undoes to the byte",
          "[stages]") {
    edit::EditSession session{Rig(), wem::ProfileId::Wc3Reforged};
    REQUIRE(session.Commit(edit::AddStage(session.Document(), 0, wem::StageKind::Link, {kHead}, {kTarget}, "Link")));
    const wem::Document one = session.Document();
    // The world, then the same node again, which is refused.
    REQUIRE(session.Commit(edit::AddSource(session.Document(), 0, 0, wem::kInvalidNode)));
    CHECK_FALSE(session.Commit(edit::AddSource(session.Document(), 0, 0, kTarget)));
    const wem::PoseStage& link = session.Document().models[0].poseStages[0];
    REQUIRE(link.sources.size() == 2u);
    CHECK(link.sources[0].weight == 0.0f);
    CHECK(link.sources[1].node == wem::kInvalidNode);
    CHECK(link.sources[1].weight == 0.0f);
    CHECK(link.sources[1].id == 2u);
    REQUIRE(session.Commit(edit::RemoveSource(session.Document(), 0, 0, 2)));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), one));
}

TEST_CASE("a Link source's Enabled keyed in an animation carries the node from then on", "[stages]") {
    wem::Document document = Rig();
    edit::AddStage(document, 0, wem::StageKind::Link, {kHead}, {kTarget}, "Link");
    const wem::PoseStage& link = document.models[0].poseStages[0];
    // Its row is the head's own, under Constraints, as the Curve Editor lists it.
    const std::vector<edit::TrackRow> rows = edit::NodeTracks(document, 0, kHead);
    const auto row = std::find_if(rows.begin(), rows.end(), [](const edit::TrackRow& r) {
        return r.target.channel == wem::Channel::StageSourceEnabled;
    });
    REQUIRE(row != rows.end());
    CHECK(row->target.sub == wem::StageSub(link.id, 1));
    // Off, then on at half a second, keyed as the Curve Editor keys it.
    const f32 off = 0.0f, on = 1.0f;
    std::vector<u8> value(sizeof(f32)), before(sizeof(f32));
    std::memcpy(value.data(), &on, sizeof(f32));
    std::memcpy(before.data(), &off, sizeof(f32));
    edit::WriteTrackKey(document, 0, 0, row->target, row->type, 500, value, before);
    const wem::AnimChannel* channel = edit::FindChannel(document.models[0], row->target);
    REQUIRE(channel != nullptr);
    CHECK(edit::KeyTimes(document, 0, channel->id).back() == 500u);
    CHECK(edit::FindSubTrack(document.clips[0], channel->id)->interp == wem::Interpolation::Step);
    // The target rises after the switch, and the head goes with it.
    wem::AnimChannel rise;
    rise.id = document.models[0].animChannels.nextFreeId();
    rise.target.kind = wem::TrackTarget::Kind::Node;
    rise.target.node = kTarget;
    rise.target.channel = wem::Channel::Translation;
    rise.valueType = wem::geom::AttrType::F32x3;
    document.models[0].animChannels.add(rise);
    wem::SubTrack track;
    track.channel = rise.id;
    track.times = {0.0f, 0.5f, 1.0f};
    for (const Vector3f at : {Vector3f{0, 0, 0}, Vector3f{0, 0, 0}, Vector3f{0, 0, 14}}) {
        const u8* bytes = reinterpret_cast<const u8*>(&at);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(at));
    }
    document.clips[0].containers[0].subTracks.push_back(track);
    const wem::Animator animator(document, 0);
    const auto headAt = [&](f32 seconds) {
        wem::Mix mix;
        mix.plays.push_back(wem::Play{0, seconds, 1.0f, false});
        wem::Pose pose;
        animator.evaluate(mix, pose);
        wem::StageRunner(document, 0).constrain(animator, mix, pose);
        return pose.frame[kHead].data[3][2];
    };
    CHECK(std::fabs(headAt(0.8f) - headAt(0.4f) - 8.4f) < 1e-3f);
}

TEST_CASE("a Move or a Rotate on a linked node moves it by the drag, under a turning source", "[stages]") {
    wem::Document document = Rig();
    edit::AddStage(document, 0, wem::StageKind::Link, {kHead}, {kTarget}, "Link");
    const wem::PoseStage& link = document.models[0].poseStages[0];
    wem::TrackTarget enabled;
    enabled.node = kHead;
    enabled.channel = wem::Channel::StageSourceEnabled;
    enabled.sub = wem::StageSub(link.id, 1);
    const f32 off = 0.0f, on = 1.0f;
    std::vector<u8> value(sizeof(f32)), before(sizeof(f32));
    std::memcpy(value.data(), &on, sizeof(f32));
    std::memcpy(before.data(), &off, sizeof(f32));
    edit::WriteTrackKey(document, 0, 0, enabled, wem::geom::AttrType::F32, 500, value, before);
    // The head stands 5 out from the target, which turns a quarter about Z
    // after the head links to it.
    const auto keyed = [&](u32 node, wem::Channel channel, wem::geom::AttrType type, std::vector<f32> times,
                           const auto& values) {
        wem::AnimChannel made;
        made.id = document.models[0].animChannels.nextFreeId();
        made.target.node = node;
        made.target.channel = channel;
        made.valueType = type;
        document.models[0].animChannels.add(made);
        wem::SubTrack track;
        track.channel = made.id;
        track.times = std::move(times);
        for (const auto& at : values) {
            const u8* bytes = reinterpret_cast<const u8*>(&at);
            track.values.insert(track.values.end(), bytes, bytes + sizeof(at));
        }
        document.clips[0].containers[0].subTracks.push_back(track);
    };
    const Vector3f out{5, 0, 0};
    keyed(kHead, wem::Channel::Translation, wem::geom::AttrType::F32x3, {0.0f}, std::vector<Vector3f>{out});
    const f32 half = std::sqrt(0.5f);
    const Quaternion still{0, 0, 0, 1};
    keyed(kTarget, wem::Channel::Rotation, wem::geom::AttrType::F32x4, {0.0f, 0.5f, 1.0f},
          std::vector<Quaternion>{still, still, Quaternion{0, 0, half, half}});
    const auto bytesOf = [](const auto& v) {
        std::vector<u8> b(sizeof(v));
        std::memcpy(b.data(), &v, sizeof(v));
        return b;
    };

    edit::PoseTime when;
    when.clip = 0;
    when.ms = 800;
    const edit::NodePose was = edit::PoseNodes(document, 0, when);
    const Vector3f from{was.frame[kHead].data[3][0], was.frame[kHead].data[3][1], was.frame[kHead].data[3][2]};
    // Carried, the head's frame is no longer what its tracks compose.
    REQUIRE(std::fabs(from.x) + std::fabs(from.y) > 1e-3f);
    Matrix44f step = Matrix44f::identity();
    step.data[3][0] = 3.0f;
    const std::vector<u8> moved = edit::SolveKey(edit::SolveFrameOf(document.models[0].nodes, was, kHead),
                                                 edit::KeyTool::Move, step, Vector3f{1, 1, 1});
    edit::WriteKey(document, 0, 0, kHead, edit::KindOf(edit::KeyTool::Move), 800, moved, bytesOf(out));
    const edit::NodePose now = edit::PoseNodes(document, 0, when);
    CHECK(std::fabs(now.frame[kHead].data[3][0] - from.x - 3.0f) < 1e-3f);
    CHECK(std::fabs(now.frame[kHead].data[3][1] - from.y) < 1e-3f);
    CHECK(std::fabs(now.frame[kHead].data[3][2] - from.z) < 1e-3f);

    // A quarter about Z in the world turns the head's X row onto its Y.
    const Matrix44f spin = Matrix44f::rotation(Quaternion{0, 0, half, half}).transpose();
    const std::vector<u8> turned = edit::SolveKey(edit::SolveFrameOf(document.models[0].nodes, now, kHead),
                                                  edit::KeyTool::Rotate, spin, Vector3f{1, 1, 1});
    edit::WriteKey(document, 0, 0, kHead, edit::KindOf(edit::KeyTool::Rotate), 800, turned, bytesOf(still));
    const edit::NodePose after = edit::PoseNodes(document, 0, when);
    const Vector3f x{now.frame[kHead].data[0][0], now.frame[kHead].data[0][1], now.frame[kHead].data[0][2]};
    const Vector3f expect = whiteout::transform_point(x, spin);
    for (int c = 0; c < 3; ++c)
        CHECK(std::fabs(after.frame[kHead].data[0][c] - (&expect.x)[c]) < 1e-3f);
}

TEST_CASE("StarCraft II's leg IK takes the chain above its foot, a turret its one node", "[stages][sc2]") {
    // A hip, a knee, an ankle and a toe, and a head (EDIT_MODE_SC2_PROFILE_PLAN.md S7.3).
    wem::Document document = Rig();
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::NodeTree& tree = document.models[0].nodes;
    const auto bone = [&](const char* name, u32 parent) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        return tree.add(made);
    };
    const u32 hip = bone("hip", 0);
    const u32 knee = bone("knee", hip);
    const u32 ankle = bone("ankle", knee);
    bone("toe", ankle);
    CHECK(edit::StageKindOffered(wem::ProfileId::Sc2, wem::StageKind::Sc2LegIk));
    CHECK(edit::StageKindOffered(wem::ProfileId::Heroes, wem::StageKind::Sc2Turret));
    CHECK_FALSE(edit::StageKindOffered(wem::ProfileId::Wc3Reforged, wem::StageKind::Sc2LegIk));

    // One pick is the foot: the chain is it and the two joints above it.
    edit::EditSession session{std::move(document), wem::ProfileId::Sc2};
    REQUIRE(session.Commit(edit::AddStage(session.Document(), 0, wem::StageKind::Sc2LegIk, {ankle}, {}, "Leg IK")));
    const wem::PoseStage& leg = session.Document().models[0].poseStages.back();
    CHECK(leg.driven == std::vector<u32>{hip, knee, ankle});
    CHECK(leg.legIk.has_value());
    // The game runs it whole: no weight to key.
    CHECK(wem::StageWeightChannel(session.Document().models[0], leg) == nullptr);

    // Two picks are the chain's ends.
    REQUIRE(session.Commit(
        edit::AddStage(session.Document(), 0, wem::StageKind::Sc2LegIk, {knee, ankle}, {}, "Leg IK")));
    CHECK(session.Document().models[0].poseStages.back().driven == std::vector<u32>{knee, ankle});
    // An end that is not under the root is no chain.
    CHECK(edit::AddStage(session.Document(), 0, wem::StageKind::Sc2LegIk, {kHead, ankle}, {}, "Leg IK").empty());

    REQUIRE(session.Commit(
        edit::AddStage(session.Document(), 0, wem::StageKind::Sc2Turret, {kHead, ankle}, {}, "Turret")));
    const wem::PoseStage& turret = session.Document().models[0].poseStages.back();
    CHECK(turret.driven == std::vector<u32>{kHead});
    REQUIRE(turret.turret.has_value());
    CHECK(turret.turret->yawLimited == 0);
    CHECK(turret.turret->pitchLimited == 0);
}

TEST_CASE("a limb stage's goal is in no exported file: the export is the bake without it", "[stages][ik-goal]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md K2. A leg the record names, under the root.
    wem::Document document = Rig();
    wem::NodeTree& tree = document.models[0].nodes;
    const auto bone = [&](const char* name, u32 parent, Vector3f pivot, wem::RigRole role) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        made.pivot = pivot;
        made.rig.role = role;
        made.rig.limb = wem::RigLimb::Leg;
        made.rig.side = wem::RigSide::Left;
        return tree.add(made);
    };
    const u32 hip = bone("hip", 0, Vector3f{0, 5, 20}, wem::RigRole::Upper);
    const u32 knee = bone("knee", hip, Vector3f{2, 5, 10}, wem::RigRole::Lower);
    bone("ankle", knee, Vector3f{0, 5, 0}, wem::RigRole::End);
    REQUIRE_FALSE(edit::AddIkFromRig(document, 0, "goal", "pole").empty());
    const u32 goal = document.models[0].poseStages[0].targets[0];
    // IK on where nothing keys it, as a stage a file already holds.
    document.models[0].poseStages[0].restWeight = 1.0f;
    CHECK(tree.nodes[goal].rig.role == wem::RigRole::Goal);
    CHECK(tree.nodes[goal].rig.source == wem::RigSource::You);
    CHECK(tree.nodes[goal].rig.side == wem::RigSide::Left);
    REQUIRE(document.models[0].poseStages.size() == 1u);
    CHECK(document.models[0].poseStages[0].orient);
    // The goal keyed, so the leg moves.
    const auto key = [&](u32 ms, Vector3f at) {
        std::vector<u8> value(sizeof(Vector3f));
        std::memcpy(value.data(), &at, sizeof(Vector3f));
        const Vector3f zero{0, 0, 0};
        std::vector<u8> before(sizeof(Vector3f));
        std::memcpy(before.data(), &zero, sizeof(Vector3f));
        edit::WriteKey(document, 0, 0, goal, edit::kTrsTranslation, ms, value, before);
    };
    key(0, Vector3f{1, 5, 2});
    key(500, Vector3f{4, 5, 6});

    wem::Document baked = document;
    wem::Diagnostics report;
    wem::BakeStages(baked, wem::ProfileId::Wc3Reforged, nullptr, report);
    REQUIRE(baked.models[0].poseStages.empty());
    wem::Document byHand = baked;
    REQUIRE(wem::DropAuthoringNodes(byHand) == 2u);
    const wem::Result<std::vector<u8>> withGoal = wem::MdxConverter{}.exportToBytes(baked, wem::ProfileId::Wc3Reforged);
    const wem::Result<std::vector<u8>> without = wem::MdxConverter{}.exportToBytes(byHand, wem::ProfileId::Wc3Reforged);
    REQUIRE(withGoal.ok());
    REQUIRE(without.ok());
    CHECK(*withGoal.value == *without.value);
}

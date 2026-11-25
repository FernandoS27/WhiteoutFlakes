// ============================================================================
// EDIT_MODE_ANIMATION_NEXT_PLAN.md K3 and K4: a limb stage's goal fitted to
// the animations already there, baked back to plain keys, snapped and switched
// at one time; and an End held in place over a range. On a leg the record
// names, walking; the plan's HD Footman cases, read from the game's storage,
// are `anim_key_test "[.hd-footman]"`.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/edit_session.h"
#include "edit/ik_goals.h"
#include "edit/ik_hold.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kPi = 3.14159265f;

template <class T>
void Append(std::vector<u8>& bytes, const T& value) {
    const u8* at = reinterpret_cast<const u8*>(&value);
    bytes.insert(bytes.end(), at, at + sizeof(T));
}

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 DegreesApart(const Matrix44f& a, const Matrix44f& b) {
    const Quaternion p = wem::FromMatrix(a).rotation.normalized();
    const Quaternion q = wem::FromMatrix(b).rotation.normalized();
    const Quaternion d = (p.conjugate() * q).normalized();
    const f32 sine = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return 2.0f * std::atan2(sine, std::abs(d.w)) * 180.0f / kPi;
}

edit::PoseTime At(u32 clip, u32 ms) {
    return edit::PoseTime{clip, ms, static_cast<i32>(ms)};
}

/// A pelvis, and under it a left leg the record names: hip, knee, ankle. Two
/// clips: Walk, keyed every 33 ms as a baked clip is, and Kick, keyed by hand
/// at four times.
struct Walker {
    wem::Document document;
    u32 pelvis = 0, hip = 0, knee = 0, ankle = 0;
    u32 walk = 0, kick = 1, idle = 2;

    u32 channel(u32 node, wem::Channel kind) {
        wem::Model& model = document.models[0];
        wem::AnimChannel entry;
        entry.id = model.animChannels.nextFreeId();
        entry.target.kind = wem::TrackTarget::Kind::Node;
        entry.target.node = node;
        entry.target.channel = kind;
        entry.valueType = kind == wem::Channel::Rotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
        return model.animChannels.add(entry);
    }

    /// @p node turned about y by @p degrees(t) at each of @p times of @p clip.
    template <class F>
    void turn(u32 clip, u32 node, const std::vector<u32>& times, F degrees) {
        wem::SubTrack track;
        track.channel = channelOf(node);
        track.interp = wem::Interpolation::Linear;
        for (const u32 t : times) {
            track.times.push_back(static_cast<f32>(t) / 1000.0f);
            Append(track.values, Quaternion::from_axis_angle(Vector3f{0, 1, 0}, degrees(t) * kPi / 180.0f));
        }
        document.clips[clip].containers[0].subTracks.push_back(track);
    }

    std::vector<u32> turnChannel;
    u32 channelOf(u32 node) {
        if (turnChannel[node] == 0)
            turnChannel[node] = channel(node, wem::Channel::Rotation);
        return turnChannel[node];
    }

    Walker() {
        document.declare(wem::ProfileId::Wc3Reforged);
        document.defaultProfile = wem::ProfileId::Wc3Reforged;
        wem::Model& model = document.models.emplace_back();
        const auto node = [&](const char* name, u32 parent, Vector3f pivot, wem::RigRole role) {
            wem::Node made;
            made.name = name;
            made.parent = parent;
            made.kind = wem::NodeKind::Bone;
            made.pivot = pivot;
            made.rig.role = role;
            made.rig.side = role == wem::RigRole::Body ? wem::RigSide::Centre : wem::RigSide::Left;
            made.rig.limb = role == wem::RigRole::Body ? wem::RigLimb::Other : wem::RigLimb::Leg;
            return model.nodes.add(made);
        };
        pelvis = node("pelvis", wem::kInvalidNode, Vector3f{0, 0, 20}, wem::RigRole::Body);
        hip = node("hip", pelvis, Vector3f{0, 5, 20}, wem::RigRole::Upper);
        knee = node("knee", hip, Vector3f{1, 5, 10}, wem::RigRole::Lower);
        ankle = node("ankle", knee, Vector3f{0, 5, 0}, wem::RigRole::End);
        turnChannel.assign(model.nodes.size() + 4, 0);
        for (const auto& [name, length] : {std::pair{"Walk", 1.0f}, std::pair{"Kick", 0.8f}, std::pair{"Idle", 1.0f}}) {
            wem::Clip clip;
            clip.name = name;
            clip.model = 0;
            clip.duration = length;
            clip.looping = true;
            clip.containers.emplace_back();
            document.clips.push_back(clip);
        }
        std::vector<u32> frames;
        for (u32 t = 0; t <= 1000; t += 33)
            frames.push_back(t);
        frames.back() = 1000;
        turn(walk, hip, frames, [](u32 t) { return 25.0f * std::sin(2.0f * kPi * static_cast<f32>(t) / 1000.0f); });
        turn(walk, knee, frames,
             [](u32 t) { return 20.0f + 20.0f * std::sin(2.0f * kPi * static_cast<f32>(t) / 1000.0f + 1.0f); });
        turn(kick, hip, {0, 300, 500, 800}, [](u32 t) { return t == 300 ? -60.0f : t == 500 ? -20.0f : 0.0f; });
        turn(kick, knee, {0, 300, 500, 800}, [](u32 t) { return t == 300 ? 70.0f : t == 500 ? 10.0f : 15.0f; });
        // A baked clip of a held pose: every frame keyed, and the foot still.
        turn(idle, hip, frames, [](u32) { return 10.0f; });
        turn(idle, knee, frames, [](u32) { return 25.0f; });
    }
};

/// The clip's own poses, every 33 ms, before anything is changed.
std::vector<edit::NodePose> PosesOf(const wem::Document& document, u32 clip, u32 duration) {
    std::vector<edit::NodePose> out;
    for (u32 t = 0; t <= duration; t += 33)
        out.push_back(edit::PoseNodes(document, 0, At(clip, t)));
    return out;
}

/// The farthest the ankle and the largest the knee's turn strays from @p want.
std::pair<f32, f32> Stray(const wem::Document& document, u32 clip, u32 duration, const std::vector<edit::NodePose>& want,
                          u32 knee, u32 ankle) {
    f32 move = 0.0f;
    f32 turn = 0.0f;
    usize i = 0;
    for (u32 t = 0; t <= duration; t += 33, ++i) {
        const edit::NodePose now = edit::PoseNodes(document, 0, At(clip, t));
        move = std::max(move, (Origin(now.frame[ankle]) - Origin(want[i].frame[ankle])).length());
        turn = std::max(turn, DegreesApart(now.frame[knee], want[i].frame[knee]));
    }
    return {move, turn};
}

u32 KeyCount(const wem::Document& document, u32 clip, u32 node) {
    u32 count = 0;
    for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation})
        if (const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], node, kind))
            count += static_cast<u32>(edit::KeyTimes(document, clip, channel->id).size());
    return count;
}

} // namespace

TEST_CASE("a goal fitted to the animations plays them, and fewest keys hold as well", "[ik-goals]") {
    Walker rig;
    const std::vector<edit::NodePose> walk = PosesOf(rig.document, rig.walk, 1000);
    const std::vector<edit::NodePose> kick = PosesOf(rig.document, rig.kick, 800);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, true, "goal", "pole")));
    REQUIRE(document.models[0].poseStages.size() == 1u);
    const wem::PoseStage stage = document.models[0].poseStages[0];
    REQUIRE(stage.targets.size() == 2u);
    CHECK(document.models[0].nodes.nodes[stage.targets[0]].rig.role == wem::RigRole::Goal);
    CHECK(document.models[0].nodes.nodes[stage.targets[1]].rig.role == wem::RigRole::Pole);
    // Unfitted, the goal at rest pulls the foot there.
    CHECK(Stray(document, rig.walk, 1000, walk, rig.knee, rig.ankle).first > 1.0f);

    const wem::Document added = document;
    const u32 stages[] = {0};
    const u32 clips[] = {rig.walk, rig.kick};
    edit::FitOptions fewest;
    std::vector<edit::IkReport> report;
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, fewest, &report)));
    REQUIRE(report.size() == 2u);
    const f32 tolerance = 0.001f * 20.0f;
    for (const auto& [clip, want, duration] :
         {std::tuple{rig.walk, &walk, 1000u}, std::tuple{rig.kick, &kick, 800u}}) {
        INFO("clip " << clip);
        const auto [move, turn] = Stray(document, clip, duration, *want, rig.knee, rig.ankle);
        CHECK(move < tolerance * 1.5f);
        CHECK(turn < 1.0f);
    }
    const u32 goal = stage.targets[0];
    // One entry, which undoes to the byte.
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), added));

    // Fewest against as the animation, on the walk and on a baked held pose.
    const u32 every[] = {rig.walk, rig.idle};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, every, fewest)));
    const u32 fewestWalk = KeyCount(document, rig.walk, goal);
    const u32 fewestIdle = KeyCount(document, rig.idle, goal);
    REQUIRE(session.Undo());
    edit::FitOptions asAnimation;
    asAnimation.keys = edit::FitKeys::AsAnimation;
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, every, asAnimation)));
    const u32 animationWalk = KeyCount(document, rig.walk, goal);
    const u32 animationIdle = KeyCount(document, rig.idle, goal);
    WARN("goal keys, fewest / as the animation: Walk " << fewestWalk << " / " << animationWalk << ", Idle "
                                                        << fewestIdle << " / " << animationIdle);
    CHECK(fewestWalk <= animationWalk);
    CHECK(fewestIdle < animationIdle);
    CHECK(Stray(document, rig.walk, 1000, walk, rig.knee, rig.ankle).first < tolerance * 1.5f);
}

TEST_CASE("a fit baked back gives the clip's own poses, its weight off", "[ik-goals]") {
    Walker rig;
    const std::vector<edit::NodePose> walk = PosesOf(rig.document, rig.walk, 1000);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, false, "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {rig.walk};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const wem::Document fitted = document;
    std::vector<edit::IkReport> report;
    REQUIRE(session.Commit(edit::BakeIkToBones(document, 0, stages, clips, {}, &report)));
    REQUIRE(report.size() == 1u);
    for (u32 t = 0; t <= 1000; t += 33)
        CHECK(edit::IkWeightAt(document, 0, 0, rig.walk, t) == 0.0f);
    // Kick was not baked: its stage still plays there.
    CHECK(edit::IkWeightAt(document, 0, 0, rig.kick, 400) == 1.0f);
    const auto [move, turn] = Stray(document, rig.walk, 1000, walk, rig.knee, rig.ankle);
    CHECK(move < 0.001f * 20.0f * 2.0f);
    CHECK(turn < 1.0f);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), fitted));
}

TEST_CASE("a switch to the keys at a time takes the limb on without a jump", "[ik-goals]") {
    Walker rig;
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, false, "goal", "pole")));
    const u32 goal = document.models[0].poseStages[0].targets[0];
    const u32 stages[] = {0};
    const u32 clips[] = {rig.walk};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    // The goal moved by hand at 600 ms, so IK and the keys part around it.
    const edit::NodePose at600 = edit::PoseNodes(document, 0, At(rig.walk, 600));
    edit::KeyStep(document, 0, rig.walk, goal, At(rig.walk, 600), at600, Vector3f{3, 0, 2});
    const wem::Document before = document;
    REQUIRE(session.Commit(edit::SwitchIk(document, 0, 0, rig.walk, 400, false)));
    const Vector3f a = Origin(edit::PoseNodes(document, 0, At(rig.walk, 399)).frame[rig.ankle]);
    const Vector3f b = Origin(edit::PoseNodes(document, 0, At(rig.walk, 400)).frame[rig.ankle]);
    CHECK((a - b).length() < 0.05f);
    CHECK(edit::IkWeightAt(document, 0, 0, rig.walk, 399) > 0.99f);
    CHECK(edit::IkWeightAt(document, 0, 0, rig.walk, 400) == 0.0f);
    // A weight keyed in one clip leaves the other at full.
    CHECK(edit::IkWeightAt(document, 0, 0, rig.kick, 400) == 1.0f);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a foot held over a range stays, and nothing outside the range moves", "[ik-goals][hold]") {
    Walker rig;
    const std::vector<edit::NodePose> walk = PosesOf(rig.document, rig.walk, 1000);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    const wem::Document before = document;
    const Vector3f held = Origin(edit::PoseNodes(document, 0, At(rig.walk, 200)).frame[rig.ankle]);
    const Matrix44f heldFrame = edit::PoseNodes(document, 0, At(rig.walk, 200)).frame[rig.ankle];
    const u32 ends[] = {rig.ankle};
    edit::HoldReport report;
    REQUIRE(session.Commit(edit::HoldEnds(document, 0, rig.walk, ends, 200, 600, {}, &report)));
    CHECK(report.outOfReach.empty());
    for (u32 t = 200; t <= 600; t += 33) {
        INFO("at " << t);
        const edit::NodePose now = edit::PoseNodes(document, 0, At(rig.walk, t));
        CHECK((Origin(now.frame[rig.ankle]) - held).length() < 0.01f * 20.0f);
        CHECK(DegreesApart(now.frame[rig.ankle], heldFrame) < 0.5f);
        // No bone stretched.
        CHECK(std::abs((Origin(now.frame[rig.knee]) - Origin(now.frame[rig.hip])).length() -
                       (Origin(walk[0].frame[rig.knee]) - Origin(walk[0].frame[rig.hip])).length()) < 1e-3f);
    }
    // Outside the range, the poses are the clip's own.
    for (const u32 t : {0u, 99u, 693u, 990u}) {
        const edit::NodePose now = edit::PoseNodes(document, 0, At(rig.walk, t));
        const edit::NodePose was = edit::PoseNodes(before, 0, At(rig.walk, t));
        CHECK((Origin(now.frame[rig.ankle]) - Origin(was.frame[rig.ankle])).length() < 1e-3f);
    }
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));

    // Eased over 100 ms: at the edge the foot is where the animation has it.
    edit::HoldOptions eased;
    eased.easeMs = 100;
    REQUIRE(session.Commit(edit::HoldEnds(document, 0, rig.walk, ends, 200, 600, eased)));
    const Vector3f edge = Origin(edit::PoseNodes(document, 0, At(rig.walk, 600)).frame[rig.ankle]);
    CHECK((edge - Origin(edit::PoseNodes(before, 0, At(rig.walk, 600)).frame[rig.ankle])).length() < 0.05f);
    REQUIRE(session.Undo());

    // A place the leg cannot reach: the stretch is named, and nothing stretches.
    edit::HoldOptions far;
    far.place = Vector3f{40, 5, 0};
    edit::HoldReport short_;
    REQUIRE(session.Commit(edit::HoldEnds(document, 0, rig.walk, ends, 200, 600, far, &short_)));
    CHECK_FALSE(short_.outOfReach.empty());
    const edit::NodePose reaching = edit::PoseNodes(document, 0, At(rig.walk, 400));
    CHECK(std::abs((Origin(reaching.frame[rig.ankle]) - Origin(reaching.frame[rig.knee])).length() -
                   (Origin(walk[0].frame[rig.ankle]) - Origin(walk[0].frame[rig.knee])).length()) < 1e-3f);
}

// ============================================================================
// EDIT_MODE_ANIMATION_NEXT_PLAN.md K3 and K4: a limb stage's goal fitted to
// the animations already there, baked back to plain keys, snapped and switched
// at one time; and an End held in place over a range. On a leg the record
// names, walking; the plan's HD Footman cases, read from the game's storage,
// are `anim_key_test "[.hd-footman]"`.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/dope_rows.h"
#include "edit/edit_session.h"
#include "edit/ik_goals.h"
#include "edit/ik_hold.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/rigging/followers.h>
#include <whiteout/models/wem/rigging/limb_setup.h>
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
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
    REQUIRE(document.models[0].poseStages.size() == 1u);
    const wem::PoseStage stage = document.models[0].poseStages[0];
    REQUIRE(stage.targets.size() == 2u);
    CHECK(document.models[0].nodes.nodes[stage.targets[0]].rig.role == wem::RigRole::Goal);
    CHECK(document.models[0].nodes.nodes[stage.targets[1]].rig.role == wem::RigRole::Pole);
    // Unfitted, IK is off: the walk plays its own keys (EDIT_MODE_LIMB_IK_DESIGN.md §3.1).
    CHECK(Stray(document, rig.walk, 1000, walk, rig.knee, rig.ankle).first < 1e-4f);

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
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {rig.walk};
    const u32 fits[] = {rig.walk, rig.kick};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, fits, {})));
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
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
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
    // A weight keyed in one clip leaves the other at its rest: off.
    CHECK(edit::IkWeightAt(document, 0, 0, rig.kick, 400) == 0.0f);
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

// ---- EDIT_MODE_LIMB_IK_DESIGN.md L3: the weight is the switch ----------------------

namespace {

/// An arm the record names, its forearm's two twist bones sharing the hand's
/// turn (K5): chest, shoulder, elbow, twist bones beside the hand under the
/// elbow, hand. One clip, Wave, keyed every 33 ms.
struct Reacher {
    wem::Document document;
    u32 root = wem::kInvalidNode, chest = 0, clavicle = wem::kInvalidNode, shoulder = 0, elbow = 0, near = 0, far = 0,
        hand = 0;
    u32 wave = 0;

    /// With @p hd, the chest hangs under a figure root, as an HD model's
    /// pelvis under `root_bind_jnt`; with @p collar, a clavicle stands between
    /// the chest and the shoulder.
    explicit Reacher(bool hd = false, bool collar = false) {
        document.declare(wem::ProfileId::Wc3Reforged);
        document.defaultProfile = wem::ProfileId::Wc3Reforged;
        wem::Model& model = document.models.emplace_back();
        const auto node = [&](const char* name, u32 parent, Vector3f pivot, wem::RigRole role, f32 share = 0.0f) {
            wem::Node made;
            made.name = name;
            made.parent = parent;
            made.kind = wem::NodeKind::Bone;
            made.pivot = pivot;
            made.rig.role = role;
            const bool trunk = role == wem::RigRole::Body || role == wem::RigRole::None;
            made.rig.side = trunk ? wem::RigSide::Centre : wem::RigSide::Left;
            made.rig.limb = trunk ? wem::RigLimb::Other : wem::RigLimb::Arm;
            made.rig.twistShare = share;
            return model.nodes.add(made);
        };
        if (hd)
            root = node("root_bind_jnt", wem::kInvalidNode, Vector3f{0, 0, 1}, wem::RigRole::None);
        // A top that is no Body is made one when the session reads the rig.
        chest = node("chest", root, Vector3f{0, 0, 24}, wem::RigRole::Body);
        if (collar)
            clavicle = node("clavicle", chest, Vector3f{1, 0, 22}, wem::RigRole::Clavicle);
        shoulder = node("shoulder", collar ? clavicle : chest, Vector3f{0, 0, 20}, wem::RigRole::Upper);
        elbow = node("elbow", shoulder, Vector3f{-1, 0, 10}, wem::RigRole::Lower);
        near = node("twist1", elbow, Vector3f{-0.67f, 0, 7}, wem::RigRole::Twist, 1.0f / 3.0f);
        far = node("twist2", elbow, Vector3f{-0.33f, 0, 3}, wem::RigRole::Twist, 2.0f / 3.0f);
        hand = node("hand", elbow, Vector3f{0, 0, 0}, wem::RigRole::End);
        wem::Clip clip;
        clip.name = "Wave";
        clip.model = 0;
        clip.duration = 1.0f;
        clip.looping = true;
        clip.containers.emplace_back();
        document.clips.push_back(clip);
        std::vector<u32> frames;
        for (u32 t = 0; t <= 1000; t += 33)
            frames.push_back(t);
        frames.back() = 1000;
        for (const auto& [n, amount] : {std::pair{shoulder, 30.0f}, std::pair{elbow, 25.0f}}) {
            wem::AnimChannel entry;
            entry.id = model.animChannels.nextFreeId();
            entry.target.kind = wem::TrackTarget::Kind::Node;
            entry.target.node = n;
            entry.target.channel = wem::Channel::Rotation;
            entry.valueType = wem::geom::AttrType::Quat;
            model.animChannels.add(entry);
            wem::SubTrack track;
            track.channel = entry.id;
            track.interp = wem::Interpolation::Linear;
            for (const u32 t : frames) {
                const f32 deg = (n == elbow ? 30.0f : 0.0f) +
                                amount * std::sin(2.0f * kPi * static_cast<f32>(t) / 1000.0f + (n == elbow ? 1.0f : 0.0f));
                track.times.push_back(static_cast<f32>(t) / 1000.0f);
                Append(track.values, Quaternion::from_axis_angle(Vector3f{0, 1, 0}, deg * kPi / 180.0f));
            }
            document.clips[0].containers[0].subTracks.push_back(track);
        }
    }
};

/// The farthest any of @p nodes stands, and the most any turns, between two
/// pictures.
std::pair<f32, f32> Apart(const edit::NodePose& a, const edit::NodePose& b, std::span<const u32> nodes) {
    f32 move = 0.0f, turn = 0.0f;
    for (const u32 n : nodes) {
        move = std::max(move, (Origin(a.frame[n]) - Origin(b.frame[n])).length());
        turn = std::max(turn, DegreesApart(a.frame[n], b.frame[n]));
    }
    return {move, turn};
}

/// The goal's own place at @p ms, its stage off: what its keys say.
Vector3f GoalTrackAt(wem::Document& document, u32 stage, u32 clip, u32 ms) {
    const bool was = document.models[0].poseStages[stage].enabled;
    document.models[0].poseStages[stage].enabled = false;
    const Vector3f place =
        Origin(edit::PoseNodes(document, 0, At(clip, ms)).frame[document.models[0].poseStages[stage].targets[0]]);
    document.models[0].poseStages[stage].enabled = was;
    return place;
}

} // namespace

TEST_CASE("IK to FK at 400 ms keys every node the stage writes, its twist bones too", "[ik-goals][ik-switch]") {
    // F2: the stage turns the forearm's twist bones with the hand.
    for (const bool step : {true, false}) {
        INFO((step ? "a step" : "a ramp"));
        Reacher rig;
        edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
        wem::Document& document = session.Document();
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole")));
        document.models[0].poseStages[0].restWeight = 0.0f;
        const u32 stages[] = {0};
        const u32 clips[] = {rig.wave};
        REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
        CHECK(edit::IkWeightAt(document, 0, 0, rig.wave, 400) == 1.0f);
        // The goal turned 60 degrees about the forearm at 400 ms: the hand
        // follows it, and the twist bones share the turn.
        const u32 goal = document.models[0].poseStages[0].targets[0];
        {
            const edit::NodePose at400 = edit::PoseNodes(document, 0, At(rig.wave, 400));
            const Vector3f axis = (Origin(at400.frame[rig.hand]) - Origin(at400.frame[rig.elbow])).normalized();
            edit::KeyTurn(document, 0, rig.wave, goal, At(rig.wave, 400), at400,
                          edit::TurnAboutPoint(Quaternion::from_axis_angle(axis, 60.0f * kPi / 180.0f),
                                               Origin(at400.frame[goal])));
        }
        const std::vector<u32> written = wem::IkWrittenNodes(document.models[0].nodes, document.models[0].poseStages[0]);
        REQUIRE(written.size() == 5u);
        const edit::NodePose was399 = edit::PoseNodes(document, 0, At(rig.wave, 399));
        const edit::NodePose was400 = edit::PoseNodes(document, 0, At(rig.wave, 400));
        const wem::Document before = document;
        REQUIRE(session.Commit(edit::SetIkWeight(document, 0, 0, rig.wave, 400, 0.0f, step)));
        CHECK(edit::IkWeightAt(document, 0, 0, rig.wave, 400) == 0.0f);
        const auto [move, turn] = Apart(edit::PoseNodes(document, 0, At(rig.wave, 400)), was400, written);
        CHECK(move < 1e-4f);
        CHECK(turn < 0.01f);
        const auto [moveBefore, turnBefore] = Apart(edit::PoseNodes(document, 0, At(rig.wave, 399)), was399, written);
        CHECK(moveBefore < 0.001f * 20.0f);
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(session.Document(), before));
    }
}

TEST_CASE("IK turned on in an animation it never saw moves nothing", "[ik-goals][ik-switch]") {
    for (const bool step : {true, false}) {
        INFO((step ? "a step" : "a ramp"));
        Walker rig;
        const std::vector<edit::NodePose> walk = PosesOf(rig.document, rig.walk, 1000);
        edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
        wem::Document& document = session.Document();
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
        document.models[0].poseStages[0].restWeight = 0.0f;
        // F4: an animation nothing fitted plays its own keys.
        CHECK(Stray(document, rig.walk, 1000, walk, rig.knee, rig.ankle).first < 1e-4f);
        const wem::Document before = document;
        edit::IkReport report;
        REQUIRE(session.Commit(edit::SetIkWeight(document, 0, 0, rig.walk, 400, 1.0f, step, true, &report)));
        CHECK(edit::IkWeightAt(document, 0, 0, rig.walk, 600) == 1.0f);
        const auto [move, turn] = Stray(document, rig.walk, 1000, walk, rig.knee, rig.ankle);
        CHECK(move < 0.001f * 20.0f * 1.5f);
        CHECK(turn < 1.0f);
        CHECK(report.endMiss < 0.001f * 20.0f);
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(session.Document(), before));
    }
}

TEST_CASE("a stretch switched to FK, keyed anew and switched back plays the new keys", "[ik-goals][ik-switch]") {
    // F5: the goal's old keys over the stretch are replaced, not kept.
    Walker rig;
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
    document.models[0].poseStages[0].restWeight = 0.0f;
    const u32 stages[] = {0};
    const u32 clips[] = {rig.walk};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    REQUIRE(session.Commit(edit::SwitchIk(document, 0, 0, rig.walk, 300, false)));
    // Under FK, the hip keyed anew at 792 ms.
    {
        const edit::NodePose at = edit::PoseNodes(document, 0, At(rig.walk, 792));
        edit::KeyTurn(document, 0, rig.walk, rig.hip, At(rig.walk, 792), at,
                      edit::TurnAboutPoint(Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 35.0f * kPi / 180.0f),
                                           Origin(at.frame[rig.hip])));
    }
    // What the keys play from 700 ms on.
    std::vector<edit::NodePose> fk;
    for (u32 t = 700; t <= 1000; t += 33)
        fk.push_back(edit::PoseNodes(document, 0, At(rig.walk, t)));
    REQUIRE(session.Commit(edit::SwitchIk(document, 0, 0, rig.walk, 700, true)));
    CHECK(edit::IkWeightAt(document, 0, 0, rig.walk, 800) == 1.0f);
    usize i = 0;
    for (u32 t = 700; t <= 1000; t += 33, ++i) {
        INFO("at " << t);
        const edit::NodePose now = edit::PoseNodes(document, 0, At(rig.walk, t));
        CHECK((Origin(now.frame[rig.ankle]) - Origin(fk[i].frame[rig.ankle])).length() < 0.001f * 20.0f * 1.5f);
    }
}

TEST_CASE("a goal key written where IK is off holds the place asked for", "[ik-goals][ik-switch]") {
    Walker rig;
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
    document.models[0].poseStages[0].restWeight = 0.0f;
    REQUIRE(edit::IkWeightAt(document, 0, 0, rig.walk, 500) == 0.0f);
    const u32 goal = document.models[0].poseStages[0].targets[0];
    // Where IK is off, the goal is drawn on the foot.
    const edit::NodePose shown = edit::PoseNodes(document, 0, At(rig.walk, 500));
    CHECK((Origin(shown.frame[goal]) - Origin(shown.frame[rig.ankle])).length() < 1e-4f);
    const Vector3f place{4, 2, 3};
    edit::KeyGoalAt(document, 0, 0, rig.walk, 500, place, Quaternion{0, 0, 0, 1});
    CHECK((GoalTrackAt(document, 0, rig.walk, 500) - place).length() < 1e-4f);
}

TEST_CASE("a pose the solve cannot show says how far IK misses it", "[ik-goals][ik-switch]") {
    // A two-joint solve starts from the clip's own pose, so with the goal on
    // the hand and the pole off the elbow it shows that pose exactly. What it
    // cannot show is a twist bone that does not take its share of the hand's
    // twist: here the hand turns 50 degrees about the forearm and the twist
    // bones stay.
    Reacher rig;
    {
        wem::Model& model = rig.document.models[0];
        wem::AnimChannel entry;
        entry.id = model.animChannels.nextFreeId();
        entry.target.kind = wem::TrackTarget::Kind::Node;
        entry.target.node = rig.hand;
        entry.target.channel = wem::Channel::Rotation;
        entry.valueType = wem::geom::AttrType::Quat;
        model.animChannels.add(entry);
        wem::SubTrack track;
        track.channel = entry.id;
        track.interp = wem::Interpolation::Linear;
        const Vector3f forearm = (Vector3f{0, 0, 0} - Vector3f{-1, 0, 10}).normalized();
        for (const f32 t : {0.0f, 1.0f}) {
            track.times.push_back(t);
            Append(track.values, Quaternion::from_axis_angle(forearm, 50.0f * kPi / 180.0f));
        }
        rig.document.clips[rig.wave].containers[0].subTracks.push_back(track);
    }
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole")));
    document.models[0].poseStages[0].restWeight = 0.0f;
    edit::IkReport report;
    REQUIRE(session.Commit(edit::SetIkWeight(document, 0, 0, rig.wave, 400, 1.0f, true, true, &report)));
    WARN("twist bones left behind: End " << report.endMiss << ", Lower " << report.lowerMiss);
    CHECK(std::max(report.endMiss, report.lowerMiss) > 0.001f * 24.0f);
}

TEST_CASE("a weight keyed with no matching writes the weight and nothing else", "[ik-goals][ik-switch]") {
    Walker rig;
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.ankle, "goal", "pole")));
    document.models[0].poseStages[0].restWeight = 0.0f;
    const wem::Document before = document;
    REQUIRE(session.Commit(edit::SetIkWeight(document, 0, 0, rig.walk, 400, 0.5f, false, false)));
    const wem::AnimChannel* weight = wem::StageWeightChannel(document.models[0], document.models[0].poseStages[0]);
    REQUIRE(weight != nullptr);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        std::vector<wem::SubTrack> was = before.clips[c].containers[0].subTracks;
        std::vector<wem::SubTrack> now = document.clips[c].containers[0].subTracks;
        std::erase_if(now, [&](const wem::SubTrack& t) { return t.channel == weight->id; });
        std::erase_if(was, [&](const wem::SubTrack& t) { return t.channel == weight->id; });
        REQUIRE(was.size() == now.size());
        for (usize k = 0; k < was.size(); ++k) {
            CHECK(was[k].channel == now[k].channel);
            CHECK(was[k].times == now[k].times);
            CHECK(was[k].values == now[k].values);
        }
    }
    CHECK(std::abs(edit::IkWeightAt(document, 0, 0, rig.walk, 400) - 0.5f) < 1e-6f);
}

// ---- Making and unmaking IK (EDIT_MODE_LIMB_IK_DESIGN.md L5) ------------------

namespace {

/// Each node's `local` put where its pivot says, as a file read in has it: a
/// rest edit solves the pivots from the locals.
void ConformLocals(wem::NodeTree& tree) {
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 parent = tree.nodes[n].parent;
        tree.nodes[n].local.translation = tree.nodes[n].pivot - (parent < tree.size() ? tree.nodes[parent].pivot : Vector3f{});
    }
}

/// The farthest any of @p nodes strays from @p want, in place and in turn.
std::pair<f32, f32> StrayAll(const wem::Document& document, u32 clip, u32 duration,
                             const std::vector<edit::NodePose>& want, std::initializer_list<u32> nodes) {
    f32 move = 0.0f;
    f32 turn = 0.0f;
    usize i = 0;
    for (u32 t = 0; t <= duration; t += 33, ++i) {
        const edit::NodePose now = edit::PoseNodes(document, 0, At(clip, t));
        for (const u32 n : nodes) {
            move = std::max(move, (Origin(now.frame[n]) - Origin(want[i].frame[n])).length());
            turn = std::max(turn, DegreesApart(now.frame[n], want[i].frame[n]));
        }
    }
    return {move, turn};
}

/// A second clip, Idle, keyed as Wave is.
u32 AddIdle(wem::Document& document) {
    wem::Clip idle = document.clips[0];
    idle.name = "Idle";
    document.clips.push_back(idle);
    return static_cast<u32>(document.clips.size() - 1);
}

/// Where @p stage's pole stands at rest, off the knee.
Vector3f PoleAtRest(const wem::NodeTree& tree, const wem::PoseStage& stage) {
    const std::optional<Vector3f> pole = wem::IkControlsFor(tree, wem::RestFrames(tree), stage).pole;
    REQUIRE(pole.has_value());
    return *pole;
}

} // namespace

TEST_CASE("every IK stage made has a pole, and IK starts off", "[ik-goals][ik-make]") {
    {
        Reacher rig;
        const std::vector<edit::NodePose> wave = PosesOf(rig.document, rig.wave, 1000);
        wem::Document& document = rig.document;
        REQUIRE_FALSE(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole").empty());
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        const wem::NodeTree& tree = document.models[0].nodes;
        CHECK(stage.restWeight == 0.0f);
        const u32 pole = wem::IkPoleOf(tree, stage);
        REQUIRE(pole != wem::kInvalidNode);
        CHECK(tree.nodes[pole].rig.role == wem::RigRole::Pole);
        CHECK((tree.nodes[stage.targets[0]].pivot - tree.nodes[rig.hand].pivot).length() < 1e-6f);
        // Off the elbow, on the side the arm bends.
        const Vector3f top = tree.nodes[rig.shoulder].pivot;
        const Vector3f axis = (tree.nodes[rig.hand].pivot - top).normalized();
        const auto across = [&](const Vector3f& p) { return (p - top) - axis * (p - top).dot(axis); };
        CHECK(across(tree.nodes[pole].pivot).dot(across(tree.nodes[rig.elbow].pivot)) > 0.0f);
        // Off, the wave plays its own keys.
        const auto [move, turn] = StrayAll(document, rig.wave, 1000, wave, {rig.elbow, rig.near, rig.far, rig.hand});
        CHECK(move < 1e-5f);
        CHECK(turn < 1e-3f);
    }
    {
        Reacher rig;
        REQUIRE_FALSE(edit::AddIkFromRig(rig.document, 0, "goal", "pole").empty());
        const wem::Model& model = rig.document.models[0];
        REQUIRE(model.poseStages.size() == 1u);
        CHECK(model.poseStages[0].restWeight == 0.0f);
        CHECK(wem::IkPoleOf(model.nodes, model.poseStages[0]) != wem::kInvalidNode);
    }
    {
        // The Pose Stages form and stage_add.
        Reacher rig;
        wem::Node helper;
        helper.name = "target";
        helper.kind = wem::NodeKind::Helper;
        const u32 target = rig.document.models[0].nodes.add(helper);
        REQUIRE_FALSE(edit::AddStage(rig.document, 0, wem::StageKind::LimbIk, {rig.shoulder, rig.elbow, rig.hand},
                                     {target}, "Limb IK")
                          .empty());
        CHECK(rig.document.models[0].poseStages[0].restWeight == 0.0f);
    }
}

TEST_CASE("a new goal and pole hang under the figure's root above the Body, else stand free", "[ik-goals][ik-make]") {
    for (const bool hd : {false, true}) {
        INFO((hd ? "HD" : "classic"));
        Reacher rig(hd);
        ConformLocals(rig.document.models[0].nodes);
        REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.hand, "goal", "pole").empty());
        const wem::NodeTree& tree = rig.document.models[0].nodes;
        const wem::PoseStage& stage = rig.document.models[0].poseStages[0];
        for (const u32 control : {stage.targets[0], stage.targets[1]}) {
            CHECK(tree.nodes[control].parent == (hd ? rig.root : wem::kInvalidNode));
            // Where it stands, whichever frame its rest is read in.
            CHECK((tree.worldBind(control).translation - tree.nodes[control].pivot).length() < 1e-5f);
        }
        CHECK((tree.nodes[stage.targets[0]].pivot - tree.nodes[rig.hand].pivot).length() < 1e-5f);
    }
}

TEST_CASE("a rest edit of the arm brings its goal and pole along, in one undo step", "[ik-goals][ik-make]") {
    // F7; the second pass is a stage a file already holds (v4: IK on at rest).
    for (const f32 rest : {0.0f, 1.0f}) {
        INFO("restWeight " << rest);
        Reacher rig;
        ConformLocals(rig.document.models[0].nodes);
        REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.hand, "goal", "pole").empty());
        rig.document.models[0].poseStages[0].restWeight = rest;
        edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
        wem::Document& document = session.Document();
        wem::NodeTree& tree = document.models[0].nodes;
        const wem::PoseStage stage = document.models[0].poseStages[0];
        const u32 goal = stage.targets[0];
        const u32 pole = stage.targets[1];
        REQUIRE(edit::IsIkControl(document.models[0], goal));
        REQUIRE(edit::IsIkControl(document.models[0], pole));
        CHECK_FALSE(edit::IsIkControl(document.models[0], rig.hand));

        // The shoulder moved in Nodes: the arm goes with it.
        const wem::Document before = document;
        wem::Transform moved = tree.nodes[rig.shoulder].local;
        moved.translation = moved.translation + Vector3f{3, 1, -2};
        REQUIRE(session.Commit(edit::SetNodeLocal(tree, rig.shoulder, moved)));
        CHECK((tree.nodes[goal].pivot - tree.nodes[rig.hand].pivot).length() < 1e-5f);
        CHECK((tree.nodes[pole].pivot - PoleAtRest(tree, stage)).length() < 1e-5f);
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(session.Document(), before));

        // The elbow moved alone (Rigging): the knee bends further back, the hand stays.
        const u32 elbow[] = {rig.elbow};
        const edit::RigMove move = edit::BeginRigMove(tree, elbow);
        Matrix44f delta = Matrix44f::identity();
        delta.data[3][0] = -3.0f;
        const Vector3f poleWas = tree.nodes[pole].pivot;
        REQUIRE(session.Commit(edit::ApplyRigMove(tree, move, delta)));
        CHECK((tree.nodes[goal].pivot - tree.nodes[rig.hand].pivot).length() < 1e-5f);
        CHECK((tree.nodes[pole].pivot - PoleAtRest(tree, stage)).length() < 1e-5f);
        CHECK((tree.nodes[pole].pivot - poleWas).length() > 1.0f);
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(session.Document(), before));
    }
}

TEST_CASE("Remove IK bakes where IK is on, leaves the rest, and takes the stage and its controls", "[ik-goals][ik-make]") {
    Reacher rig;
    const u32 idle = AddIdle(rig.document);
    const std::vector<u8> idleBytes = [&] {
        std::vector<u8> out;
        for (const wem::SubTrack& track : rig.document.clips[idle].containers[0].subTracks)
            out.insert(out.end(), track.values.begin(), track.values.end());
        return out;
    }();
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole")));
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, wave, {})));
    // The goal moved by hand at 500 ms, so IK plays something the keys do not.
    const u32 goal = document.models[0].poseStages[0].targets[0];
    edit::KeyStep(document, 0, rig.wave, goal, At(rig.wave, 500), edit::PoseNodes(document, 0, At(rig.wave, 500)),
                  Vector3f{2, 0, 1});
    REQUIRE(edit::IkOnClips(document, 0, 0) == std::vector<u32>{rig.wave});
    const std::vector<edit::NodePose> waved = PosesOf(document, rig.wave, 1000);
    const std::vector<edit::NodePose> idled = PosesOf(document, idle, 1000);
    const wem::Document before = document;

    std::vector<edit::IkReport> report;
    REQUIRE(edit::RemoveIk(session, 0, "Remove IK", {}, &report));
    CHECK(document.models[0].poseStages.empty());
    for (const wem::Node& node : document.models[0].nodes.nodes)
        CHECK_FALSE(wem::IsAuthoringRole(node.rig.role));
    const f32 tolerance = 0.001f * 24.0f;
    const auto [move, turn] = StrayAll(document, rig.wave, 1000, waved, {rig.elbow, rig.near, rig.far, rig.hand});
    WARN("Remove IK: Wave within " << move << " and " << turn << " deg");
    CHECK(move < tolerance * 2.0f);
    CHECK(turn < 1.0f);
    // Idle had IK off throughout: its keys are as they were.
    std::vector<u8> idleNow;
    for (const wem::SubTrack& track : document.clips[idle].containers[0].subTracks)
        idleNow.insert(idleNow.end(), track.values.begin(), track.values.end());
    CHECK(idleNow == idleBytes);
    CHECK(StrayAll(document, idle, 1000, idled, {rig.elbow, rig.hand}).first < 1e-6f);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("Use the IK/FK switch keeps what plays where the goal is keyed, and frees the rest", "[ik-goals][ik-make]") {
    Reacher rig;
    const u32 idle = AddIdle(rig.document);
    const std::vector<edit::NodePose> idleOwn = PosesOf(rig.document, idle, 1000);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole")));
    // A stage a file already holds: IK on wherever nothing keys the weight,
    // the goal fitted in Wave alone.
    document.models[0].poseStages[0].restWeight = 1.0f;
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, wave, {})));
    const u32 goal = document.models[0].poseStages[0].targets[0];
    edit::KeyStep(document, 0, rig.wave, goal, At(rig.wave, 500), edit::PoseNodes(document, 0, At(rig.wave, 500)),
                  Vector3f{2, 0, 1});
    const std::vector<edit::NodePose> waved = PosesOf(document, rig.wave, 1000);
    // Idle reaches for the goal's rest (F4).
    CHECK(StrayAll(document, idle, 1000, idleOwn, {rig.hand}).first > 0.1f);
    const wem::Document before = document;

    REQUIRE(edit::UseIkSwitch(session, 0, "Use the IK/FK switch"));
    CHECK(document.models[0].poseStages[0].restWeight == 0.0f);
    const auto [move, turn] = StrayAll(document, rig.wave, 1000, waved, {rig.elbow, rig.near, rig.far, rig.hand});
    CHECK(move < 1e-5f);
    CHECK(turn < 1e-3f);
    CHECK(StrayAll(document, idle, 1000, idleOwn, {rig.elbow, rig.hand}).first < 1e-5f);
    CHECK_FALSE(edit::UseIkSwitch(session, 0, "again"));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("Add pole on a stage without one keeps what plays", "[ik-goals][ik-make]") {
    Reacher rig;
    REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.hand, "goal", "pole").empty());
    // A stage a file holds with no pole: the pole made above is a plain helper.
    wem::Model& model = rig.document.models[0];
    model.nodes.nodes[model.poseStages[0].targets[1]].rig.role = wem::RigRole::None;
    model.poseStages[0].targets.resize(1);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, wave, {})));
    const std::vector<edit::NodePose> waved = PosesOf(document, rig.wave, 1000);
    const wem::Document before = document;

    REQUIRE(edit::AddIkPoleFitted(session, 0, "pole", "Add pole"));
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 pole = wem::IkPoleOf(tree, document.models[0].poseStages[0]);
    REQUIRE(pole != wem::kInvalidNode);
    CHECK(tree.nodes[pole].rig.role == wem::RigRole::Pole);
    const auto [move, turn] = StrayAll(document, rig.wave, 1000, waved, {rig.elbow, rig.hand});
    WARN("Add pole: Wave within " << move << " and " << turn << " deg");
    CHECK(move < 0.001f * 24.0f * 1.5f);
    CHECK(turn < 1.0f);
    CHECK_FALSE(edit::AddIkPoleFitted(session, 0, "pole", "again"));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a limb that comes straight and bends on the other way plays its keys at every millisecond", "[ik-goals][ik-make]") {
    // The elbow straightens at about 381 ms and bends on past it, so its side
    // of the shoulder-to-hand line flips between two 33 ms samples while the
    // pole's pull fades out and back in (Nova's Fidget under StarCraft II).
    Reacher rig;
    for (wem::SubTrack& track : rig.document.clips[rig.wave].containers[0].subTracks) {
        const bool elbow = rig.document.models[0].animChannels.find(track.channel)->target.node == rig.elbow;
        track.times = {0.0f, 1.0f};
        track.values.clear();
        for (const f32 deg : {0.0f, elbow ? 30.0f : 0.0f})
            Append(track.values, Quaternion::from_axis_angle(Vector3f{0, 1, 0}, deg * kPi / 180.0f));
    }
    std::vector<edit::NodePose> own;
    for (u32 t = 0; t <= 1000; ++t)
        own.push_back(edit::PoseNodes(rig.document, 0, At(rig.wave, t)));
    REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.hand, "goal", "pole").empty());
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    edit::FitIkGoals(rig.document, 0, stages, wave, {});
    // Places at the samples, as the fit keeps them; turns at every millisecond,
    // where a swing about the arm's line shows (41° at 380 ms before).
    const u32 arm[] = {rig.shoulder, rig.elbow, rig.hand};
    f32 move = 0.0f, turn = 0.0f;
    u32 worst = 0;
    for (u32 t = 0; t <= 1000; ++t) {
        const auto [m, d] = Apart(edit::PoseNodes(rig.document, 0, At(rig.wave, t)), own[t], arm);
        if (t % 33 == 0 || t == 1000)
            move = std::max(move, m);
        if (d > turn) {
            turn = d;
            worst = t;
        }
    }
    WARN("Straight and back: within " << move << " and " << turn << " deg (at " << worst << " ms)");
    // The fit's tolerance, 0.1 % of the height; a turn read a tenth of the
    // bone off the joint, about 1.4°.
    CHECK(move < 0.001f * 24.0f * 1.5f);
    CHECK(turn < 1.5f);
}

// ---- Chain length (EDIT_MODE_LIMB_IK_DESIGN.md §5.3, §6.1; L5b) ----------------

namespace {

/// @p stage's weight keys in @p clip, times and values, as bytes.
std::vector<u8> WeightKeys(const wem::Document& document, u32 stage, u32 clip) {
    std::vector<u8> out;
    const wem::AnimChannel* channel = wem::StageWeightChannel(document.models[0], document.models[0].poseStages[stage]);
    if (channel == nullptr)
        return out;
    for (const wem::SubTrackContainer& container : document.clips[clip].containers)
        for (const wem::SubTrack& track : container.subTracks)
            if (track.channel == channel->id) {
                for (const f32 t : track.times)
                    Append(out, t);
                out.insert(out.end(), track.values.begin(), track.values.end());
            }
    return out;
}

/// A tail of five joints behind a pelvis, swaying in one clip: @p flat, it
/// curls up in one plane; else sideways too. With @p fin, a fin stands on its
/// second joint, so the run of joints that carry one another alone is its
/// last three.
struct Tail {
    wem::Document document;
    std::vector<u32> joints;
    u32 sway = 0;

    explicit Tail(bool flat, bool fin = false) {
        document.declare(wem::ProfileId::Wc3Reforged);
        document.defaultProfile = wem::ProfileId::Wc3Reforged;
        wem::Model& model = document.models.emplace_back();
        wem::Node pelvis;
        pelvis.name = "pelvis";
        pelvis.kind = wem::NodeKind::Bone;
        pelvis.pivot = Vector3f{0, 0, 10};
        pelvis.rig.role = wem::RigRole::Body;
        u32 parent = model.nodes.add(pelvis);
        const Vector3f flatPivots[] = {{-3, 0, 10}, {-6, 0, 10.8f}, {-9, 0, 12.2f}, {-11.5f, 0, 14}, {-13, 0, 16.3f}};
        const Vector3f curledPivots[] = {{-3, 0, 10}, {-6, 1.2f, 10.6f}, {-8.5f, 3, 11.8f}, {-10, 5.5f, 13.5f},
                                         {-10.5f, 8, 15}};
        for (usize i = 0; i < 5; ++i) {
            wem::Node joint;
            joint.name = "tail" + std::to_string(i + 1);
            joint.parent = parent;
            joint.kind = wem::NodeKind::Bone;
            joint.pivot = flat ? flatPivots[i] : curledPivots[i];
            parent = model.nodes.add(joint);
            joints.push_back(parent);
        }
        if (fin) {
            wem::Node up;
            up.name = "fin";
            up.parent = joints[1];
            up.kind = wem::NodeKind::Bone;
            up.pivot = Vector3f{-6, 0, 12};
            model.nodes.add(up);
        }
        wem::Clip clip;
        clip.name = "Sway";
        clip.model = 0;
        clip.duration = 1.0f;
        clip.looping = true;
        clip.containers.emplace_back();
        document.clips.push_back(clip);
        for (usize i = 0; i + 1 < joints.size(); ++i) {
            wem::AnimChannel entry;
            entry.id = model.animChannels.nextFreeId();
            entry.target.kind = wem::TrackTarget::Kind::Node;
            entry.target.node = joints[i];
            entry.target.channel = wem::Channel::Rotation;
            entry.valueType = wem::geom::AttrType::Quat;
            model.animChannels.add(entry);
            wem::SubTrack track;
            track.channel = entry.id;
            track.interp = wem::Interpolation::Linear;
            for (u32 t = 0; t <= 1000; t += t == 990 ? 10 : 33) {
                const f32 deg = 12.0f * std::sin(2.0f * kPi * static_cast<f32>(t) / 1000.0f + 0.5f * static_cast<f32>(i));
                track.times.push_back(static_cast<f32>(t) / 1000.0f);
                Append(track.values, Quaternion::from_axis_angle(Vector3f{0, flat ? 1.0f : 0.6f, flat ? 0.0f : 0.8f},
                                                                 deg * kPi / 180.0f));
            }
            document.clips[0].containers[0].subTracks.push_back(track);
        }
    }
};

} // namespace

TEST_CASE("a chain moved from the Upper to the Clavicle and back plays the hand as it did, its weight keys along",
          "[ik-goals][ik-chain]") {
    Reacher rig(false, true);
    const u32 idle = AddIdle(rig.document);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole")));
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, wave, {})));
    // IK off from 600 ms, and the goal moved by hand at 300 ms, so IK plays
    // something the keys do not.
    REQUIRE(session.Commit(edit::SwitchIk(document, 0, 0, rig.wave, 600, false)));
    const u32 goal = document.models[0].poseStages[0].targets[0];
    edit::KeyStep(document, 0, rig.wave, goal, At(rig.wave, 300), edit::PoseNodes(document, 0, At(rig.wave, 300)),
                  Vector3f{2, 0, 1});
    REQUIRE(edit::IkChainTops(document, 0, 0) == std::vector<u32>{rig.shoulder, rig.clavicle});
    const std::vector<edit::NodePose> waved = PosesOf(document, rig.wave, 1000);
    const std::vector<edit::NodePose> idled = PosesOf(document, idle, 1000);
    const std::vector<u8> weights = WeightKeys(document, 0, rig.wave);
    REQUIRE_FALSE(weights.empty());
    const wem::Document before = document;
    const f32 tolerance = 0.001f * 24.0f;

    for (const u32 top : {rig.clavicle, rig.shoulder}) {
        INFO((top == rig.clavicle ? "from the clavicle" : "back to the shoulder"));
        std::vector<edit::IkReport> report;
        REQUIRE(edit::SetIkChain(session, 0, top, "goal", "Chain from", &report));
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        const wem::NodeTree& tree = document.models[0].nodes;
        CHECK(stage.driven.front() == top);
        CHECK(stage.driven.size() == (top == rig.clavicle ? 4u : 3u));
        CHECK(wem::StageWeightChannel(document.models[0], stage)->target.node == top);
        CHECK(WeightKeys(document, 0, rig.wave) == weights);
        CHECK((tree.nodes[stage.targets[1]].pivot - PoleAtRest(tree, stage)).length() < 1e-5f);
        CHECK(report.size() == 1u);
        const auto [move, turn] = StrayAll(document, rig.wave, 1000, waved, {rig.hand});
        WARN("Chain " << (top == rig.clavicle ? "from the clavicle" : "back") << ": the hand within " << move << " and "
                      << turn << " deg; the knee reported " << (report.empty() ? 0.0f : report[0].lowerMiss));
        CHECK(move < tolerance * 2.0f);
        CHECK(turn < 1.0f);
        CHECK(StrayAll(document, idle, 1000, idled, {rig.clavicle, rig.shoulder, rig.elbow, rig.hand}).first < 1e-6f);
        // The new chain solves: the goal moved, the hand goes with it.
        wem::Document moved = document;
        const Vector3f to = Origin(edit::PoseNodes(moved, 0, At(rig.wave, 200)).frame[goal]) + Vector3f{1, 0, -1};
        edit::KeyStep(moved, 0, rig.wave, goal, At(rig.wave, 200), edit::PoseNodes(moved, 0, At(rig.wave, 200)),
                      Vector3f{1, 0, -1});
        CHECK((Origin(edit::PoseNodes(moved, 0, At(rig.wave, 200)).frame[rig.hand]) - to).length() < 1e-3f);
    }
    CHECK_FALSE(edit::SetIkChain(session, 0, rig.shoulder, "goal", "the chain it has"));
    CHECK_FALSE(edit::SetIkChain(session, 0, rig.chest, "goal", "a Body"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("Add IK on a run of three joints makes a Limb stage when it lies flat and a Chain stage when it curls "
          "sideways",
          "[ik-goals][ik-chain]") {
    for (const bool flat : {true, false}) {
        INFO((flat ? "flat" : "curled sideways"));
        Tail tail(flat, true);
        wem::Document& document = tail.document;
        const std::vector<u32>& t = tail.joints;
        const std::vector<edit::NodePose> swayed = PosesOf(document, tail.sway, 1000);
        CHECK_FALSE(edit::CanAddIk(document, 0, t[1]));
        REQUIRE(edit::CanAddIk(document, 0, t[4]));
        REQUIRE_FALSE(edit::AddIkForLimb(document, 0, t[4], "goal", "pole").empty());
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        CHECK(stage.kind == (flat ? wem::StageKind::LimbIk : wem::StageKind::ChainIk));
        CHECK(stage.driven == std::vector<u32>{t[2], t[3], t[4]});
        CHECK(stage.targets.size() == (flat ? 2u : 1u));
        CHECK(stage.restWeight == 0.0f);
        CHECK(edit::IkChainTops(document, 0, 0) ==
              (flat ? std::vector<u32>{t[2], t[1], t[0]} : std::vector<u32>{t[3], t[2], t[1], t[0]}));
        CHECK_FALSE(edit::CanAddIk(document, 0, t[4]));
        // Turned on, it moves nothing.
        const u32 stages[] = {0};
        const u32 sway[] = {tail.sway};
        REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, sway, {}).empty());
        REQUIRE(edit::IkWeightAt(document, 0, 0, tail.sway, 500) == 1.0f);
        const auto [move, turn] = StrayAll(document, tail.sway, 1000, swayed, {t[2], t[3], t[4]});
        const f32 tolerance = 0.001f * edit::RigHeight(document.models[0].nodes);
        WARN((flat ? "Flat" : "Curled") << " tail, IK on: within " << move << " and " << turn << " deg (tolerance "
                                        << tolerance << ")");
        CHECK(move < tolerance * 1.5f);
        CHECK(turn < 1.0f);
        // It solves: the goal moved, the tip goes with it.
        const u32 goal = stage.targets[0];
        const Vector3f to = Origin(edit::PoseNodes(document, 0, At(tail.sway, 500)).frame[goal]) + Vector3f{0.5f, 0.3f, -0.5f};
        edit::KeyStep(document, 0, tail.sway, goal, At(tail.sway, 500), edit::PoseNodes(document, 0, At(tail.sway, 500)),
                      Vector3f{0.5f, 0.3f, -0.5f});
        CHECK((Origin(edit::PoseNodes(document, 0, At(tail.sway, 500)).frame[t[4]]) - to).length() < 1e-2f);
    }
}

// ---- The IK section and its rows (EDIT_MODE_LIMB_IK_DESIGN.md §3.2, §7; L6) ------

TEST_CASE("each chain joint and control lists the IK group, and the dope sheet shows the goal's keys under the tip",
          "[ik-goals][ik-ui]") {
    Tail tail(true, true);
    wem::Document& document = tail.document;
    const std::vector<u32>& t = tail.joints;
    REQUIRE_FALSE(edit::AddIkForLimb(document, 0, t[4], "goal", "pole").empty());
    const u32 stages[] = {0};
    const u32 sway[] = {tail.sway};
    REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, sway, {}).empty());
    const wem::PoseStage& stage = document.models[0].poseStages[0];
    const u32 goal = stage.targets[0];
    const u32 pole = stage.targets[1];
    const wem::AnimChannel* weight = wem::StageWeightChannel(document.models[0], stage);
    REQUIRE(weight != nullptr);
    const auto targets = [&](u32 node) {
        std::vector<std::pair<u32, wem::Channel>> out;
        for (const edit::TrackRow& row : edit::IkTracks(document, 0, node)) {
            CHECK(row.channel != edit::kNoChannel);
            out.emplace_back(row.target.node, row.target.channel);
        }
        return out;
    };
    using Pair = std::pair<u32, wem::Channel>;
    const Pair w{t[2], wem::Channel::StageWeight};
    const Pair gt{goal, wem::Channel::Translation}, gr{goal, wem::Channel::Rotation};
    const Pair pt{pole, wem::Channel::Translation};
    CHECK(targets(t[3]) == std::vector<Pair>{w, gt, gr, pt});
    CHECK(targets(t[4]) == std::vector<Pair>{w, gt, gr, pt});
    CHECK(targets(goal) == std::vector<Pair>{w, pt});
    CHECK(targets(pole) == std::vector<Pair>{w, gt, gr});
    CHECK(targets(t[0]).empty());
    CHECK(edit::IkGroupNodes(document, 0, t[4]) == std::vector<u32>{goal, pole});
    CHECK(edit::IkGroupNodes(document, 0, goal) == std::vector<u32>{pole});
    // The weight is no Other channel now, and found by its target.
    const std::vector<u32> unlisted = edit::UnlistedChannels(document, 0);
    CHECK(std::find(unlisted.begin(), unlisted.end(), weight->id) == unlisted.end());
    CHECK(edit::RowOf(document, 0, weight->target).has_value());
    // The tip's dope rows hold the goal's keys, under the tip.
    const u32 tip[] = {t[4]};
    const std::vector<edit::DopeRow> rows = edit::DopeRowsOf(document, 0, tail.sway, tip, tip);
    const wem::AnimChannel* goalMove = edit::TrsChannel(document.models[0], goal, edit::kTrsTranslation);
    REQUIRE(goalMove != nullptr);
    CHECK(std::any_of(rows.begin(), rows.end(), [&](const edit::DopeRow& row) {
        return row.kind == edit::DopeRow::Kind::Track && row.node == t[4] && row.channels.front() == goalMove->id;
    }));
}

TEST_CASE("a Limb stage made a Chain and back plays the tip as it did, its pole gone and back", "[ik-goals][ik-ui]") {
    Tail tail(true, true);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {sway};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const std::vector<edit::NodePose> swayed = PosesOf(document, sway, 1000);
    const wem::Document before = document;
    const usize nodes = document.models[0].nodes.size();
    const f32 tolerance = 0.001f * edit::RigHeight(document.models[0].nodes);

    std::vector<edit::IkReport> report;
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::ChainIk, "pole", "goal", "Chain", &report));
    CHECK(document.models[0].poseStages[0].kind == wem::StageKind::ChainIk);
    CHECK(document.models[0].poseStages[0].targets.size() == 1u);
    CHECK(document.models[0].nodes.size() == nodes - 1);
    CHECK(report.size() == 1u);
    auto [move, turn] = StrayAll(document, sway, 1000, swayed, {t[4]});
    WARN("Limb to Chain: the tip within " << move << " and " << turn << " deg (tolerance " << tolerance << ")");
    CHECK(move < tolerance * 1.5f);

    report.clear();
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::LimbIk, "pole", "goal", "Limb", &report));
    CHECK(document.models[0].poseStages[0].kind == wem::StageKind::LimbIk);
    CHECK(document.models[0].poseStages[0].targets.size() == 2u);
    CHECK(document.models[0].nodes.size() == nodes);
    std::tie(move, turn) = StrayAll(document, sway, 1000, swayed, {t[4]});
    WARN("and back to Limb: the tip within " << move << " and " << turn << " deg");
    CHECK(move < tolerance * 1.5f);
    CHECK_FALSE(edit::SetIkKind(session, 0, wem::StageKind::LimbIk, "pole", "goal", "the kind it has"));
    CHECK_FALSE(edit::SetIkKind(session, 0, wem::StageKind::Spring, "pole", "goal", "no IK"));
    // Three joints are too few to hold along their length.
    CHECK_FALSE(edit::SetIkKind(session, 0, wem::StageKind::SplineIk, "pole", "goal", "too short"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

// ---- A chain held along its length, and one that looks
// (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5, §6.3) -----------------------------------

namespace {

/// The farthest any of @p nodes stands, and the most any turns, from @p want
/// over the clip.
std::pair<f32, f32> StrayOf(const wem::Document& document, u32 clip, u32 duration,
                            const std::vector<edit::NodePose>& want, std::span<const u32> nodes) {
    f32 move = 0.0f, turn = 0.0f;
    usize i = 0;
    for (u32 t = 0; t <= duration; t += 33, ++i) {
        const auto [m, r] = Apart(edit::PoseNodes(document, 0, At(clip, t)), want[i], nodes);
        move = std::max(move, m);
        turn = std::max(turn, r);
    }
    return {move, turn};
}

/// A pelvis, two spine joints, a neck and a head the record names, nodding in
/// one clip.
struct Looker {
    wem::Document document;
    u32 pelvis = 0, spine = 0, chest = 0, neck = 0, head = 0;
    u32 nod = 0;

    Looker() {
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
            return model.nodes.add(made);
        };
        pelvis = node("pelvis", wem::kInvalidNode, Vector3f{0, 0, 20}, wem::RigRole::Body);
        spine = node("spine", pelvis, Vector3f{0, 0, 26}, wem::RigRole::Spine);
        chest = node("chest", spine, Vector3f{0.5f, 0, 32}, wem::RigRole::Spine);
        neck = node("neck", chest, Vector3f{0.5f, 0, 38}, wem::RigRole::Neck);
        head = node("head", neck, Vector3f{1, 0, 41}, wem::RigRole::Head);
        wem::Clip clip;
        clip.name = "Nod";
        clip.model = 0;
        clip.duration = 1.0f;
        clip.looping = true;
        clip.containers.emplace_back();
        document.clips.push_back(clip);
        u32 phase = 0;
        for (const u32 n : {chest, neck, head}) {
            wem::AnimChannel entry;
            entry.id = model.animChannels.nextFreeId();
            entry.target.kind = wem::TrackTarget::Kind::Node;
            entry.target.node = n;
            entry.target.channel = wem::Channel::Rotation;
            entry.valueType = wem::geom::AttrType::Quat;
            model.animChannels.add(entry);
            wem::SubTrack track;
            track.channel = entry.id;
            track.interp = wem::Interpolation::Linear;
            for (u32 t = 0; t <= 1000; t += t == 990 ? 10 : 33) {
                const f32 deg = 8.0f * std::sin(2.0f * kPi * static_cast<f32>(t) / 1000.0f + 0.7f * static_cast<f32>(phase));
                track.times.push_back(static_cast<f32>(t) / 1000.0f);
                Append(track.values, Quaternion::from_axis_angle(Vector3f{0.3f, 0.9f, 0.3f}.normalized(), deg * kPi / 180.0f));
            }
            document.clips[0].containers[0].subTracks.push_back(track);
            ++phase;
        }
    }
};

/// The angle between two directions, degrees.
f32 DegreesBetween(const Vector3f& a, const Vector3f& b) {
    return std::atan2(cross(a, b).length(), a.dot(b)) * 180.0f / kPi;
}

/// Where @p stage's End looks in @p frame: its `axis` as the End's frame turns it.
Vector3f SightOf(const wem::PoseStage& stage, const Matrix44f& frame) {
    return wem::FromMatrix(frame).rotation.normalized().rotate_vector(stage.axis).normalized();
}

} // namespace

TEST_CASE("Add IK on a tail's tip makes a Spline stage over the whole run, a control for every two bones",
          "[ik-goals][ik-spline]") {
    for (const bool flat : {true, false}) {
        INFO((flat ? "flat" : "curled sideways"));
        Tail tail(flat);
        wem::Document& document = tail.document;
        const std::vector<u32>& t = tail.joints;
        const std::vector<edit::NodePose> swayed = PosesOf(document, tail.sway, 1000);
        REQUIRE(edit::CanAddIk(document, 0, t[4]));
        REQUIRE_FALSE(edit::AddIkForLimb(document, 0, t[4], "goal", "pole").empty());
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        const wem::NodeTree& tree = document.models[0].nodes;
        CHECK(stage.kind == wem::StageKind::SplineIk);
        CHECK(stage.driven == t);
        // Five joints, four bones: three controls, the goal counted.
        REQUIRE(stage.targets.size() == 3u);
        CHECK(stage.holds == wem::SpreadHolds(tree, stage.driven, 2));
        REQUIRE(stage.holds.size() == 2u);
        CHECK_FALSE(stage.orient);
        CHECK(stage.restWeight == 0.0f);
        const std::vector<Matrix44f> rest = wem::RestFrames(tree);
        CHECK((Origin(rest[stage.targets[0]]) - Origin(rest[t[4]])).length() < 1e-5f);
        for (usize k = 0; k < 2; ++k) {
            const u32 control = stage.targets[k + 1];
            const u32 joint = stage.driven[stage.holds[k]];
            CHECK(tree.nodes[control].rig.role == wem::RigRole::Goal);
            CHECK(tree.nodes[control].name == tree.nodes[joint].name + " goal");
            CHECK((Origin(rest[control]) - Origin(rest[joint])).length() < 1e-5f);
        }
        CHECK_FALSE(edit::CanAddIk(document, 0, t[4]));
        // Off, the sway plays its own keys.
        CHECK(StrayOf(document, tail.sway, 1000, swayed, t).first < 1e-5f);
        // Turned on, it moves nothing.
        const u32 stages[] = {0};
        const u32 sway[] = {tail.sway};
        std::vector<edit::IkReport> report;
        REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, sway, {}, &report).empty());
        REQUIRE(report.size() == 1u);
        REQUIRE(edit::IkWeightAt(document, 0, 0, tail.sway, 500) == 1.0f);
        const auto [move, turn] = StrayOf(document, tail.sway, 1000, swayed, t);
        const f32 tolerance = 0.001f * edit::RigHeight(tree);
        WARN((flat ? "Flat" : "Curled") << " tail, Spline on: within " << move << " and " << turn
                                        << " deg (tolerance " << tolerance << "), " << report[0].keys << " keys");
        CHECK(move < tolerance * 1.5f);
        CHECK(turn < 1.0f);
        // It solves. The second control holds the end of a span of two bones:
        // moved a little nearer the first and aside, its joint goes with it,
        // and the first control's joint and the top stay.
        REQUIRE(stage.holds[1] == stage.holds[0] + 2);
        const u32 control = stage.targets[2];
        const u32 joint = stage.driven[stage.holds[1]];
        const u32 above = stage.driven[stage.holds[0]];
        const edit::NodePose was = edit::PoseNodes(document, 0, At(tail.sway, 500));
        const Vector3f back = (Origin(was.frame[above]) - Origin(was.frame[joint])).normalized();
        const Vector3f to = Origin(was.frame[joint]) + back * 0.4f + cross(back, Vector3f{0, 0, 1}).normalized() * 0.3f;
        edit::KeyControlAt(document, 0, tail.sway, control, 500, to, std::nullopt);
        const edit::NodePose now = edit::PoseNodes(document, 0, At(tail.sway, 500));
        CHECK((Origin(now.frame[joint]) - to).length() < 1e-3f);
        CHECK((Origin(now.frame[above]) - Origin(was.frame[above])).length() < 1e-3f);
        CHECK((Origin(now.frame[t[0]]) - Origin(was.frame[t[0]])).length() < 1e-5f);
        // The first control's span is one bone: it points at its control, and
        // stands the bone's length along the way.
        const u32 first = stage.targets[1];
        const Vector3f top = Origin(now.frame[t[0]]);
        const Vector3f toward = (Origin(now.frame[above]) - top).normalized();
        const Vector3f aside = (toward + cross(toward, Vector3f{0, 0, 1}).normalized() * 0.2f).normalized();
        edit::KeyControlAt(document, 0, tail.sway, first, 500, top + aside * 5.0f, std::nullopt);
        const edit::NodePose swung = edit::PoseNodes(document, 0, At(tail.sway, 500));
        const f32 bone = (Origin(now.frame[above]) - top).length();
        CHECK((Origin(swung.frame[above]) - (top + aside * bone)).length() < 1e-3f);
    }
}

TEST_CASE("a Spline's controls made four and three again, and one's joint changed, play the tail as it did",
          "[ik-goals][ik-spline]") {
    Tail tail(false);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {sway};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const std::vector<edit::NodePose> swayed = PosesOf(document, sway, 1000);
    const wem::Document before = document;
    const usize nodes = document.models[0].nodes.size();
    const f32 tolerance = 0.001f * edit::RigHeight(document.models[0].nodes);
    const std::vector<u32> spread = document.models[0].poseStages[0].holds;
    REQUIRE(spread.size() == 2u);
    const auto played = [&](const char* what) {
        const auto [move, turn] = StrayOf(document, sway, 1000, swayed, t);
        WARN(what << ": the tail within " << move << " and " << turn << " deg (tolerance " << tolerance << ")");
        CHECK(move < tolerance * 1.5f);
        CHECK(turn < 1.0f);
    };

    std::vector<edit::IkReport> report;
    const u32 four[] = {1, 2, 3};
    REQUIRE(edit::SetIkControls(session, 0, four, "goal", "Controls", &report));
    CHECK(report.size() == 1u);
    CHECK(document.models[0].poseStages[0].targets.size() == 4u);
    CHECK(document.models[0].poseStages[0].holds == std::vector<u32>{1, 2, 3});
    CHECK(document.models[0].nodes.size() == nodes + 1);
    played("Four controls");

    REQUIRE(edit::SetIkControls(session, 0, spread, "goal", "Controls"));
    CHECK(document.models[0].poseStages[0].targets.size() == 3u);
    CHECK(document.models[0].nodes.size() == nodes);
    played("Three again");

    // The first control on another joint: it takes the joint's name.
    std::vector<u32> other = spread;
    other[0] = spread[0] == 1 ? 2 : 1;
    REQUIRE(other[0] < other[1]);
    REQUIRE(edit::SetIkControls(session, 0, other, "goal", "Controls"));
    {
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        const wem::NodeTree& tree = document.models[0].nodes;
        CHECK(stage.holds == other);
        CHECK(tree.nodes[stage.targets[1]].name == tree.nodes[t[other[0]]].name + " goal");
        CHECK((tree.nodes[stage.targets[1]].pivot - tree.nodes[t[other[0]]].pivot).length() < 1e-4f);
    }
    played("A control on another joint");

    CHECK_FALSE(edit::SetIkControls(session, 0, other, "goal", "the ones it has"));
    const u32 top[] = {0, 2};
    CHECK_FALSE(edit::SetIkControls(session, 0, top, "goal", "the top"));
    const u32 end[] = {2, 4};
    CHECK_FALSE(edit::SetIkControls(session, 0, end, "goal", "the End"));
    CHECK_FALSE(edit::SetIkControls(session, 0, {}, "goal", "none"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a Spline stage made a Limb and back plays the tip as it did, its controls gone and back",
          "[ik-goals][ik-spline]") {
    Tail tail(true);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {sway};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const std::vector<edit::NodePose> swayed = PosesOf(document, sway, 1000);
    const wem::Document before = document;
    const usize nodes = document.models[0].nodes.size();
    const f32 tolerance = 0.001f * edit::RigHeight(document.models[0].nodes);
    const u32 tip[] = {t[4]};

    std::vector<edit::IkReport> report;
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::LimbIk, "pole", "goal", "Limb", &report));
    CHECK(document.models[0].poseStages[0].kind == wem::StageKind::LimbIk);
    // The two controls along it gone, a pole made.
    CHECK(document.models[0].poseStages[0].targets.size() == 2u);
    CHECK(document.models[0].poseStages[0].holds.empty());
    CHECK(document.models[0].nodes.size() == nodes - 1);
    CHECK(report.size() == 1u);
    f32 move = StrayOf(document, sway, 1000, swayed, tip).first;
    WARN("Spline to Limb: the tip within " << move << " (tolerance " << tolerance << ")");
    CHECK(move < tolerance * 1.5f);

    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::SplineIk, "pole", "goal", "Spline", &report));
    CHECK(document.models[0].poseStages[0].kind == wem::StageKind::SplineIk);
    CHECK(document.models[0].poseStages[0].targets.size() == 3u);
    CHECK(document.models[0].poseStages[0].holds.size() == 2u);
    CHECK(document.models[0].nodes.size() == nodes);
    move = StrayOf(document, sway, 1000, swayed, tip).first;
    WARN("and back to Spline: the tip within " << move);
    CHECK(move < tolerance * 1.5f);
    // An Aim looks at its goal: no kind that reaches one becomes it.
    CHECK_FALSE(edit::SetIkKind(session, 0, wem::StageKind::AimIk, "pole", "goal", "an Aim"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a Spline switched to its keys and back to IK at a time moves nothing there", "[ik-goals][ik-spline]") {
    Tail tail(false);
    wem::Document& document = tail.document;
    const std::vector<u32>& t = tail.joints;
    REQUIRE_FALSE(edit::AddIkForLimb(document, 0, t[4], "goal", "pole").empty());
    const u32 stages[] = {0};
    const u32 sway[] = {tail.sway};
    REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, sway, {}).empty());
    const f32 tolerance = 0.001f * edit::RigHeight(document.models[0].nodes);
    // A control moved at 300 ms, so IK plays what the keys do not.
    {
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        const edit::NodePose at = edit::PoseNodes(document, 0, At(tail.sway, 300));
        edit::KeyControlAt(document, 0, tail.sway, stage.targets[1], 300,
                           Origin(at.frame[stage.targets[1]]) + Vector3f{0, 0.5f, 0.3f}, std::nullopt);
    }
    const edit::NodePose at400 = edit::PoseNodes(document, 0, At(tail.sway, 400));
    const edit::NodePose at399 = edit::PoseNodes(document, 0, At(tail.sway, 399));
    REQUIRE_FALSE(edit::SwitchIk(document, 0, 0, tail.sway, 400, false).empty());
    CHECK(edit::IkWeightAt(document, 0, 0, tail.sway, 399) == 1.0f);
    CHECK(edit::IkWeightAt(document, 0, 0, tail.sway, 400) == 0.0f);
    auto [move, turn] = Apart(edit::PoseNodes(document, 0, At(tail.sway, 400)), at400, t);
    WARN("To the keys at 400 ms: within " << move << " and " << turn << " deg there");
    CHECK(move < tolerance);
    CHECK(Apart(edit::PoseNodes(document, 0, At(tail.sway, 399)), at399, t).first < tolerance);

    const edit::NodePose at700 = edit::PoseNodes(document, 0, At(tail.sway, 700));
    const edit::NodePose at699 = edit::PoseNodes(document, 0, At(tail.sway, 699));
    REQUIRE_FALSE(edit::SwitchIk(document, 0, 0, tail.sway, 700, true).empty());
    CHECK(edit::IkWeightAt(document, 0, 0, tail.sway, 700) == 1.0f);
    std::tie(move, turn) = Apart(edit::PoseNodes(document, 0, At(tail.sway, 700)), at700, t);
    WARN("Back to IK at 700 ms: within " << move << " and " << turn << " deg there");
    CHECK(move < tolerance);
    CHECK(Apart(edit::PoseNodes(document, 0, At(tail.sway, 699)), at699, t).first < tolerance);
}

TEST_CASE("Add Aim on a head takes its neck and the spine joint under it, and turned on moves nothing",
          "[ik-goals][ik-aim]") {
    Looker rig;
    wem::Document& document = rig.document;
    const std::vector<edit::NodePose> nodded = PosesOf(document, rig.nod, 1000);
    REQUIRE(edit::CanAddAim(document, 0, rig.head));
    const wem::Document bare = document;
    REQUIRE_FALSE(edit::AddAim(document, 0, rig.head, "target").empty());
    const wem::PoseStage& stage = document.models[0].poseStages[0];
    const wem::NodeTree& tree = document.models[0].nodes;
    CHECK(stage.kind == wem::StageKind::AimIk);
    CHECK(stage.driven == std::vector<u32>{rig.chest, rig.neck, rig.head});
    REQUIRE(stage.targets.size() == 1u);
    const u32 target = stage.targets[0];
    CHECK(tree.nodes[target].rig.role == wem::RigRole::Goal);
    CHECK(tree.nodes[target].name == "head target");
    CHECK(stage.restWeight == 0.0f);
    CHECK(stage.jointStiffness == std::vector<f32>{0.5f, 0.5f});
    // A quarter of the rig's height ahead of the head, on its line of sight.
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    const f32 out = 0.25f * edit::RigHeight(bare.models[0].nodes);
    CHECK((Origin(rest[target]) - (Origin(rest[rig.head]) + Vector3f{1, 0, 0} * out)).length() < 1e-4f);
    CHECK(DegreesBetween(SightOf(stage, rest[rig.head]), Vector3f{1, 0, 0}) < 0.01f);
    CHECK_FALSE(edit::CanAddAim(document, 0, rig.head));
    CHECK_FALSE(edit::CanAddAim(document, 0, rig.neck));
    CHECK_FALSE(edit::CanAddAim(document, 0, target));
    // Off, the nod plays its own keys.
    const u32 joints[] = {rig.chest, rig.neck, rig.head};
    CHECK(StrayOf(document, rig.nod, 1000, nodded, joints).first < 1e-5f);

    // Turned on, it moves nothing.
    const u32 stages[] = {0};
    const u32 nod[] = {rig.nod};
    std::vector<edit::IkReport> report;
    REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, nod, {}, &report).empty());
    REQUIRE(report.size() == 1u);
    REQUIRE(edit::IkWeightAt(document, 0, 0, rig.nod, 500) == 1.0f);
    const auto [move, turn] = StrayOf(document, rig.nod, 1000, nodded, joints);
    const f32 tolerance = 0.001f * edit::RigHeight(tree);
    WARN("Aim on: within " << move << " and " << turn << " deg (tolerance " << tolerance << "), " << report[0].keys
                           << " keys");
    CHECK(move < tolerance * 1.5f);
    CHECK(turn < 1.0f);

    // It aims: the target moved, the head's line of sight is on it, and the
    // chest and the neck each turned a part of the way.
    const edit::NodePose was = edit::PoseNodes(document, 0, At(rig.nod, 500));
    const Vector3f to = Origin(was.frame[target]) + Vector3f{-2, 5, 3};
    edit::KeyControlAt(document, 0, rig.nod, target, 500, to, std::nullopt);
    const edit::NodePose now = edit::PoseNodes(document, 0, At(rig.nod, 500));
    CHECK(DegreesBetween(SightOf(stage, now.frame[rig.head]), to - Origin(now.frame[rig.head])) < 0.05f);
    CHECK(DegreesApart(now.frame[rig.chest], was.frame[rig.chest]) > 1.0f);
    CHECK(DegreesApart(now.frame[rig.neck], now.frame[rig.chest]) !=
          DegreesApart(was.frame[rig.neck], was.frame[rig.chest]));
    CHECK(DegreesApart(now.frame[rig.spine], was.frame[rig.spine]) < 1e-4f);

    // Any other joint turns alone.
    REQUIRE(edit::CanAddAim(document, 0, rig.spine));
    REQUIRE_FALSE(edit::AddAim(document, 0, rig.spine, "target").empty());
    CHECK(document.models[0].poseStages[1].driven == std::vector<u32>{rig.spine});
    CHECK(document.models[0].poseStages[1].jointStiffness.empty());
}

TEST_CASE("Add IK on a toe under a leg the record names leaves the leg its own IK", "[ik-goals][ik-spline]") {
    Walker walker;
    wem::Document& document = walker.document;
    wem::Node toe;
    toe.name = "toe";
    toe.parent = walker.ankle;
    toe.kind = wem::NodeKind::Bone;
    toe.pivot = Vector3f{4, 5, 0};
    toe.rig.role = wem::RigRole::Toe;
    toe.rig.side = wem::RigSide::Left;
    toe.rig.limb = wem::RigLimb::Leg;
    const u32 tip = document.models[0].nodes.add(toe);
    // Pelvis, hip, knee, ankle, toe: a run of five by its shape alone.
    REQUIRE_FALSE(edit::AddIkForLimb(document, 0, tip, "goal", "pole").empty());
    REQUIRE(document.models[0].poseStages.size() == 1u);
    const wem::PoseStage& stage = document.models[0].poseStages[0];
    CHECK(stage.kind != wem::StageKind::SplineIk);
    CHECK(stage.driven == std::vector<u32>{walker.knee, walker.ankle, tip});
}

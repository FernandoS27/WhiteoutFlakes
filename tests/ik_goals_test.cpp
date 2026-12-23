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
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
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

TEST_CASE("a clip fitted again keeps none of the goal's old keys", "[ik-goals]") {
    // One left between two of the fit's own pulls the foot aside between the
    // samples the fit looks at.
    Walker rig;
    std::vector<edit::NodePose> own;
    for (u32 t = 0; t <= 1000; ++t)
        own.push_back(edit::PoseNodes(rig.document, 0, At(rig.walk, t)));
    REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.ankle, "goal", "pole").empty());
    const u32 stages[] = {0};
    const u32 walk[] = {rig.walk};
    REQUIRE_FALSE(edit::FitIkGoals(rig.document, 0, stages, walk, {}).empty());
    const u32 goal = rig.document.models[0].poseStages[0].targets[0];
    const u32 keys = KeyCount(rig.document, rig.walk, goal);
    for (const u32 stray : {50u, 415u, 780u})
        edit::KeyGoalAt(rig.document, 0, 0, rig.walk, stray, Vector3f{30, 5, 8}, Quaternion{0, 0, 0, 1});
    REQUIRE_FALSE(edit::FitIkGoals(rig.document, 0, stages, walk, {}).empty());
    CHECK(KeyCount(rig.document, rig.walk, goal) == keys);
    f32 worst = 0.0f;
    for (u32 t = 0; t <= 1000; ++t)
        worst = std::max(worst, (Origin(edit::PoseNodes(rig.document, 0, At(rig.walk, t)).frame[rig.ankle]) -
                                 Origin(own[t].frame[rig.ankle]))
                                    .length());
    CHECK(worst < 0.001f * 20.0f * 2.0f);
}

TEST_CASE("an older stage faces as it rests only once every animation it plays in is fitted", "[ik-goals]") {
    // EDIT_MODE_LIMB_IK_DESIGN.md §14: its poles were keyed for the other reading.
    Walker rig;
    REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.ankle, "goal", "pole").empty());
    CHECK(rig.document.models[0].poseStages[0].steadyFacing);
    const u32 stages[] = {0};
    const u32 both[] = {rig.walk, rig.kick};
    REQUIRE_FALSE(edit::FitIkGoals(rig.document, 0, stages, both, {}).empty());
    CHECK(edit::FaceSteadily(rig.document, 0, 0, both).empty());
    rig.document.models[0].poseStages[0].steadyFacing = false;
    CHECK(edit::FaceSteadily(rig.document, 0, 0, std::span<const u32>(both, 1)).empty());
    CHECK_FALSE(rig.document.models[0].poseStages[0].steadyFacing);
    CHECK_FALSE(edit::FaceSteadily(rig.document, 0, 0, both).empty());
    CHECK(rig.document.models[0].poseStages[0].steadyFacing);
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
    const bool byHand = GENERATE(false, true);
    INFO((byHand ? "the goal moved by hand" : "the goal as fitted"));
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
    if (byHand)
        edit::KeyStep(document, 0, rig.wave, document.models[0].poseStages[0].targets[0], At(rig.wave, 495),
                      edit::PoseNodes(document, 0, At(rig.wave, 495)), Vector3f{2, 0, 1});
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

TEST_CASE("a limb held a degree past straight keeps its elbow on that side", "[ik-goals][ik-make]") {
    // The elbow opens from 30 degrees to 1.5 past straight, stays, and closes:
    // the lean, 0.65 % of the line, was taken for noise and the elbow put on the
    // side it bends to elsewhere (the Ghost's shin in Stand Left Cover, 1 % of
    // the model's height off).
    Reacher rig;
    // The arm rests bent: the turn of its elbow that brings it straight.
    const edit::NodePose rest = edit::PoseNodes(rig.document, 0, At(rig.wave, 0));
    const Vector3f upper = (Origin(rest.frame[rig.elbow]) - Origin(rest.frame[rig.shoulder])).normalized();
    const Vector3f lower = (Origin(rest.frame[rig.hand]) - Origin(rest.frame[rig.elbow])).normalized();
    const f32 straight = std::acos(std::min(1.0f, upper.dot(lower))) * 180.0f / kPi;
    for (wem::SubTrack& track : rig.document.clips[rig.wave].containers[0].subTracks) {
        const bool elbow = rig.document.models[0].animChannels.find(track.channel)->target.node == rig.elbow;
        track.times = {0.0f, 0.4f, 0.6f, 1.0f};
        track.values.clear();
        for (const f32 deg : {30.0f, -1.5f, -1.5f, 30.0f})
            Append(track.values,
                   Quaternion::from_axis_angle(Vector3f{0, 1, 0}, (elbow ? straight + deg : 0.0f) * kPi / 180.0f));
    }
    std::vector<edit::NodePose> own;
    for (u32 t = 0; t <= 1000; ++t)
        own.push_back(edit::PoseNodes(rig.document, 0, At(rig.wave, t)));
    REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.hand, "goal", "pole").empty());
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    edit::FitIkGoals(rig.document, 0, stages, wave, {});
    const u32 arm[] = {rig.shoulder, rig.elbow, rig.hand};
    f32 held = 0.0f, turn = 0.0f;
    for (u32 t = 0; t <= 1000; ++t) {
        const auto [m, d] = Apart(edit::PoseNodes(rig.document, 0, At(rig.wave, t)), own[t], arm);
        if (t >= 400 && t <= 600)
            held = std::max(held, m);
        turn = std::max(turn, d);
    }
    WARN("Past straight: within " << held << " while held, " << turn << " deg throughout");
    // On the other side it stood 0.31 off.
    CHECK(held < 0.001f * 24.0f * 1.5f);
    CHECK(turn < 1.5f);
}

TEST_CASE("a limb whose keys fall between the fit's samples plays its corners", "[ik-goals][ik-make]") {
    // The shoulder swings there and back, a corner every 100 ms: at 900 ms the
    // nearest sample is 9 ms off, and the zergling's walk cut each such corner
    // by a sixth of its leg.
    Reacher rig;
    for (wem::SubTrack& track : rig.document.clips[rig.wave].containers[0].subTracks) {
        const bool shoulder = rig.document.models[0].animChannels.find(track.channel)->target.node == rig.shoulder;
        track.times.clear();
        track.values.clear();
        for (int k = 0; k <= 10; ++k) {
            track.times.push_back(static_cast<f32>(k) / 10.0f);
            Append(track.values, Quaternion::from_axis_angle(
                                     Vector3f{0, 1, 0}, (shoulder ? (k % 2 ? 30.0f : 0.0f) : 40.0f) * kPi / 180.0f));
        }
    }
    std::vector<edit::NodePose> own;
    for (u32 t = 0; t <= 1000; ++t)
        own.push_back(edit::PoseNodes(rig.document, 0, At(rig.wave, t)));
    REQUIRE_FALSE(edit::AddIkForLimb(rig.document, 0, rig.hand, "goal", "pole").empty());
    const u32 stages[] = {0};
    const u32 wave[] = {rig.wave};
    std::vector<edit::IkReport> reports;
    edit::FitIkGoals(rig.document, 0, stages, wave, {}, &reports);
    const u32 arm[] = {rig.shoulder, rig.elbow, rig.hand};
    f32 corner = 0.0f, between = 0.0f;
    for (u32 t = 0; t <= 1000; ++t) {
        const f32 move = std::get<0>(Apart(edit::PoseNodes(rig.document, 0, At(rig.wave, t)), own[t], arm));
        between = std::max(between, move);
        if (t % 100 == 0)
            corner = std::max(corner, move);
    }
    REQUIRE(reports.size() == 1);
    WARN("Corners off the samples: within " << corner << ", between keys " << between << ", reported "
                                            << reports[0].endMiss);
    CHECK(corner < 0.001f * 24.0f * 1.5f);
    // Between two goal keys, a third of a swing apart at most, the goal runs the
    // chord of its arc: the hand 0.09 inside it, the elbow some more.
    CHECK(between < 0.2f);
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
/// curls up in one plane; else sideways too. With @p fin, a fin of two joints
/// stands on its second joint, so the run of joints that carry one another
/// alone is its last three. With @p meshes, each joint carries a mesh bone, as
/// a classic rig's do.
struct Tail {
    wem::Document document;
    std::vector<u32> joints;
    u32 sway = 0;

    explicit Tail(bool flat, bool fin = false, bool meshes = false) {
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
            up.parent = model.nodes.add(up);
            up.name = "fin tip";
            up.pivot = Vector3f{-6, 0, 13};
            model.nodes.add(up);
        }
        for (usize i = 0; meshes && i < joints.size(); ++i) {
            wem::Node mesh;
            mesh.name = "Object0" + std::to_string(i + 1);
            mesh.parent = joints[i];
            mesh.kind = wem::NodeKind::Bone;
            mesh.pivot = model.nodes.nodes[joints[i]].pivot;
            model.nodes.add(mesh);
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

/// *Change IK Kind* to Chain on the one stage *Add IK* made on a tail: a
/// control for every two bones, each holding a joint.
void MakeHeldChain(edit::EditSession& session) {
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::ChainIk, "pole", "goal", "Chain"));
    REQUIRE(session.Document().models[0].poseStages[0].kind == wem::StageKind::ChainIk);
}

/// How far @p point is from the polyline @p line.
f32 OffLine(std::span<const Vector3f> line, const Vector3f& point) {
    f32 least = 1e30f;
    for (usize i = 0; i + 1 < line.size(); ++i) {
        const Vector3f along = line[i + 1] - line[i];
        const f32 share = std::clamp((point - line[i]).dot(along) / std::max(along.dot(along), 1e-12f), 0.0f, 1.0f);
        least = std::min(least, (line[i] + along * share - point).length());
    }
    return least;
}

/// The angle between two directions, degrees.
f32 DegreesBetween(const Vector3f& a, const Vector3f& b) {
    return std::atan2(cross(a, b).length(), a.dot(b)) * 180.0f / kPi;
}

/// Where @p stage's End looks in @p frame: its `axis` as the End's frame turns it.
Vector3f SightOf(const wem::PoseStage& stage, const Matrix44f& frame) {
    return wem::FromMatrix(frame).rotation.normalized().rotate_vector(stage.axis).normalized();
}

} // namespace

TEST_CASE("a held Chain on a tail holds a joint with a control for every two bones", "[ik-goals][ik-held]") {
    for (const bool flat : {true, false}) {
        INFO((flat ? "flat" : "curled sideways"));
        Tail tail(flat);
        const std::vector<u32> t = tail.joints;
        edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
        wem::Document& document = session.Document();
        const std::vector<edit::NodePose> swayed = PosesOf(document, tail.sway, 1000);
        REQUIRE(edit::CanAddIk(document, 0, t[4]));
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
        MakeHeldChain(session);
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        const wem::NodeTree& tree = document.models[0].nodes;
        CHECK(stage.kind == wem::StageKind::ChainIk);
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
        WARN((flat ? "Flat" : "Curled") << " tail, held Chain on: within " << move << " and " << turn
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

TEST_CASE("a held Chain's controls made four and three again, and one's joint changed, play the tail as it did",
          "[ik-goals][ik-held]") {
    Tail tail(false);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    MakeHeldChain(session);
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
    // Its goal alone is a Chain still: the other controls go, and the tail's
    // own animation plays under the one span.
    REQUIRE(edit::SetIkControls(session, 0, {}, "goal", "Controls"));
    CHECK(document.models[0].poseStages[0].targets.size() == 1u);
    CHECK(document.models[0].poseStages[0].holds.empty());
    CHECK(document.models[0].nodes.size() == nodes - 2);
    played("Its goal alone");
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a held Chain stage made a Limb and back plays the tip as it did, its controls gone and back",
          "[ik-goals][ik-held]") {
    Tail tail(true);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    MakeHeldChain(session);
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
    WARN("held Chain to Limb: the tip within " << move << " (tolerance " << tolerance << ")");
    CHECK(move < tolerance * 1.5f);

    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::ChainIk, "pole", "goal", "Chain", &report));
    CHECK(document.models[0].poseStages[0].kind == wem::StageKind::ChainIk);
    CHECK(document.models[0].poseStages[0].targets.size() == 3u);
    CHECK(document.models[0].poseStages[0].holds.size() == 2u);
    CHECK(document.models[0].nodes.size() == nodes);
    move = StrayOf(document, sway, 1000, swayed, tip).first;
    WARN("and back to held Chain: the tip within " << move);
    CHECK(move < tolerance * 1.5f);
    // An Aim looks at its goal: no kind that reaches one becomes it.
    CHECK_FALSE(edit::SetIkKind(session, 0, wem::StageKind::AimIk, "pole", "goal", "an Aim"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a held Chain switched to its keys and back to IK at a time moves nothing there", "[ik-goals][ik-held]") {
    Tail tail(false);
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    MakeHeldChain(session);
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
    CHECK(stage.kind == wem::StageKind::LimbIk);
    CHECK(stage.driven == std::vector<u32>{walker.knee, walker.ankle, tip});
}

// ---- A chain laid along a curve (EDIT_MODE_IK_SOLVERS_DESIGN.md §14) --------

namespace {

/// A chain's length as @p frames have its joints.
f32 ChainLength(std::span<const Matrix44f> frames, std::span<const u32> chain) {
    f32 length = 0.0f;
    for (usize j = 1; j < chain.size(); ++j)
        length += (Origin(frames[chain[j]]) - Origin(frames[chain[j - 1]])).length();
    return length;
}

/// How far the joints of @p stage's chain stand off its curve in @p pose, the
/// tip left out: it runs straight on past a curve shorter than the chain.
f32 OffCurve(const wem::PoseStage& stage, const edit::NodePose& pose) {
    std::vector<Vector3f> knots{Origin(pose.frame[stage.driven.front()])};
    for (usize k = 1; k < stage.targets.size(); ++k)
        knots.push_back(Origin(pose.frame[stage.targets[k]]));
    knots.push_back(Origin(pose.frame[stage.targets.front()]));
    const std::vector<Vector3f> line = wem::SplineCurve(knots);
    f32 worst = 0.0f;
    for (usize j = 0; j + 1 < stage.driven.size(); ++j)
        worst = std::max(worst, OffLine(line, Origin(pose.frame[stage.driven[j]])));
    return worst;
}

} // namespace

TEST_CASE("Add IK on a tail's tip makes a Spline stage over the whole run, laid along the curve through its controls",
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
        // Five joints, four bones: three controls, the goal counted, and none
        // of them holds a joint.
        REQUIRE(stage.targets.size() == 3u);
        CHECK(stage.targets.size() == wem::SplineControlsFor(5));
        CHECK(stage.holds.empty());
        CHECK_FALSE(stage.orient);
        CHECK(stage.restWeight == 0.0f);
        const std::vector<Matrix44f> rest = wem::RestFrames(tree);
        const f32 length = ChainLength(rest, t);
        std::vector<Vector3f> chain;
        for (const u32 joint : t)
            chain.push_back(Origin(rest[joint]));
        CHECK((Origin(rest[stage.targets[0]]) - Origin(rest[t[4]])).length() < 1e-4f);
        for (usize k = 0; k < 2; ++k) {
            const u32 control = stage.targets[k + 1];
            CHECK(tree.nodes[control].rig.role == wem::RigRole::Goal);
            CHECK(tree.nodes[control].name == "tail5 goal " + std::to_string(k + 1));
            // By the chain, where its curve lays the rest.
            CHECK(OffLine(chain, Origin(rest[control])) < 0.15f * length);
        }
        CHECK_FALSE(edit::CanAddIk(document, 0, t[4]));
        // Off, the sway plays its own keys.
        CHECK(StrayOf(document, tail.sway, 1000, swayed, t).first < 1e-5f);
        // Turned on, the tail lies on its curve: as near the sway as a curve
        // through three points comes.
        const u32 stages[] = {0};
        const u32 sway[] = {tail.sway};
        std::vector<edit::IkReport> report;
        REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, sway, {}, &report).empty());
        REQUIRE(report.size() == 1u);
        REQUIRE(edit::IkWeightAt(document, 0, 0, tail.sway, 500) == 1.0f);
        const auto [move, turn] = StrayOf(document, tail.sway, 1000, swayed, t);
        WARN((flat ? "Flat" : "Curled") << " tail, Spline on: within " << move << " of a chain " << length << " long ("
                                        << 100.0f * move / length << " %) and " << turn << " deg, " << report[0].keys
                                        << " keys");
        CHECK(move < 0.04f * length);
        const edit::NodePose was = edit::PoseNodes(document, 0, At(tail.sway, 500));
        CHECK(OffCurve(stage, was) < 1e-3f * length);
        // A point of the curve pulled aside bends the tail toward it: the top
        // stays, the joints stay on the curve, and each bone keeps its length.
        const u32 control = stage.targets[2];
        const Vector3f to = Origin(was.frame[control]) + Vector3f{0, 1.5f, 1.0f};
        edit::KeyControlAt(document, 0, tail.sway, control, 500, to, std::nullopt);
        const edit::NodePose now = edit::PoseNodes(document, 0, At(tail.sway, 500));
        CHECK((Origin(now.frame[control]) - to).length() < 1e-4f);
        CHECK((Origin(now.frame[t[0]]) - Origin(was.frame[t[0]])).length() < 1e-5f);
        CHECK(OffCurve(stage, now) < 1e-3f * length);
        CHECK((Origin(now.frame[t[3]]) - Origin(was.frame[t[3]])).length() > 0.3f);
        for (usize j = 1; j < t.size(); ++j) {
            const f32 bone = (Origin(rest[t[j]]) - Origin(rest[t[j - 1]])).length();
            CHECK(std::abs((Origin(now.frame[t[j]]) - Origin(now.frame[t[j - 1]])).length() - bone) < 1e-3f);
        }
    }
}

TEST_CASE("Add IK on a tail whose joints each carry a mesh bone makes a Spline over the whole run",
          "[ik-goals][ik-spline]") {
    // The Naga Siren's: `Object04` under `Bone_Tail_04` is no branch of the tail.
    Tail tail(false, false, true);
    wem::Document& document = tail.document;
    const std::vector<u32>& t = tail.joints;
    REQUIRE(edit::CanAddIk(document, 0, t[4]));
    REQUIRE_FALSE(edit::AddIkForLimb(document, 0, t[4], "goal", "pole").empty());
    const wem::PoseStage& stage = document.models[0].poseStages[0];
    CHECK(stage.kind == wem::StageKind::SplineIk);
    CHECK(stage.driven == t);
    CHECK(stage.targets.size() == 3u);

    // Where the End carries none, a bare joint off the run is a branch as it
    // was: an HD rig's face hangs so from the joint under its head, and a
    // helmet tail's run stops there.
    Tail plain(false);
    wem::Node face;
    face.name = "jaw";
    face.parent = plain.joints[1];
    face.kind = wem::NodeKind::Bone;
    face.pivot = Vector3f{-6, 0, 12};
    plain.document.models[0].nodes.add(face);
    REQUIRE_FALSE(edit::AddIkForLimb(plain.document, 0, plain.joints[4], "goal", "pole").empty());
    CHECK(plain.document.models[0].poseStages[0].driven ==
          std::vector<u32>{plain.joints[2], plain.joints[3], plain.joints[4]});
}

TEST_CASE("Add IK on a run of four joints makes a held Chain stage, which keeps its animation",
          "[ik-goals][ik-held]") {
    // Two controls either way, and a curve through so few strays far from a
    // wing's or a leg's animation (EDIT_MODE_IK_SOLVERS_DESIGN.md §14.6).
    Tail tail(false);
    wem::Document& document = tail.document;
    const std::vector<u32>& t = tail.joints;
    const std::vector<u32> four(t.begin(), t.begin() + 4);
    const std::vector<edit::NodePose> swayed = PosesOf(document, tail.sway, 1000);
    REQUIRE_FALSE(edit::AddIkForLimb(document, 0, t[3], "goal", "pole").empty());
    const wem::PoseStage& stage = document.models[0].poseStages[0];
    CHECK(stage.kind == wem::StageKind::ChainIk);
    CHECK(stage.driven == four);
    CHECK(stage.targets.size() == 2u);
    CHECK(stage.holds.size() == 1u);
    const u32 stages[] = {0};
    const u32 sway[] = {tail.sway};
    REQUIRE_FALSE(edit::FitIkGoals(document, 0, stages, sway, {}).empty());
    CHECK(StrayOf(document, tail.sway, 1000, swayed, four).first < 0.001f * edit::RigHeight(document.models[0].nodes) * 1.5f);
}

TEST_CASE("a Spline's controls made four and three again lay the tail as near as its curve comes",
          "[ik-goals][ik-spline]") {
    Tail tail(false);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    const std::vector<edit::NodePose> swayed = PosesOf(tail.document, sway, 1000);
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {sway};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const wem::Document before = document;
    const wem::NodeTree& tree = document.models[0].nodes;
    const usize nodes = tree.size();
    const f32 length = ChainLength(wem::RestFrames(tree), t);
    const auto played = [&](const char* what) {
        const f32 move = StrayOf(document, sway, 1000, swayed, t).first;
        WARN(what << ": the tail within " << move << " of the sway (" << 100.0f * move / length
                  << " % of its length)");
        CHECK(move < 0.05f * length);
    };
    played("Three controls");

    // A curve's controls hold no joint: the list says how many there are.
    std::vector<edit::IkReport> report;
    const u32 four[] = {1, 2, 3};
    REQUIRE(edit::SetIkControls(session, 0, four, "goal", "Controls", &report));
    CHECK(report.size() == 1u);
    {
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        REQUIRE(stage.targets.size() == 4u);
        CHECK(stage.holds.empty());
        CHECK(tree.size() == nodes + 1);
        for (usize k = 1; k < stage.targets.size(); ++k)
            CHECK(tree.nodes[stage.targets[k]].name == "tail5 goal " + std::to_string(k));
    }
    played("Four controls");

    const u32 three[] = {1, 3};
    REQUIRE(edit::SetIkControls(session, 0, three, "goal", "Controls"));
    CHECK(document.models[0].poseStages[0].targets.size() == 3u);
    CHECK(tree.size() == nodes);
    played("Three again");

    // As many as it has, whichever joints the list names.
    const u32 other[] = {2, 3};
    CHECK_FALSE(edit::SetIkControls(session, 0, other, "goal", "the count it has"));
    CHECK_FALSE(edit::SetIkControls(session, 0, {}, "goal", "none"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a Spline made a held Chain and a Spline again keeps its controls, named for what they are",
          "[ik-goals][ik-spline][ik-held]") {
    Tail tail(false);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {sway};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    // What the Spline plays: a held Chain takes that pose as it is.
    const std::vector<edit::NodePose> laid = PosesOf(document, sway, 1000);
    const wem::Document before = document;
    const wem::NodeTree& tree = document.models[0].nodes;
    const usize nodes = tree.size();
    const f32 tolerance = 0.001f * edit::RigHeight(tree);
    const f32 length = ChainLength(wem::RestFrames(tree), t);

    std::vector<edit::IkReport> report;
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::ChainIk, "pole", "goal", "Chain", &report));
    {
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        CHECK(stage.kind == wem::StageKind::ChainIk);
        REQUIRE(stage.targets.size() == 3u);
        CHECK(stage.holds == wem::SpreadHolds(tree, stage.driven, 2));
        CHECK(tree.size() == nodes);
        const std::vector<Matrix44f> rest = wem::RestFrames(tree);
        for (usize k = 0; k < stage.holds.size(); ++k) {
            const u32 joint = stage.driven[stage.holds[k]];
            CHECK(tree.nodes[stage.targets[k + 1]].name == tree.nodes[joint].name + " goal");
            CHECK((Origin(rest[stage.targets[k + 1]]) - Origin(rest[joint])).length() < 1e-4f);
        }
    }
    f32 move = StrayOf(document, sway, 1000, laid, t).first;
    WARN("Spline to held Chain: the tail within " << move << " (tolerance " << tolerance << ")");
    CHECK(move < tolerance * 1.5f);

    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::SplineIk, "pole", "goal", "Spline", &report));
    {
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        CHECK(stage.kind == wem::StageKind::SplineIk);
        REQUIRE(stage.targets.size() == 3u);
        CHECK(stage.holds.empty());
        CHECK(tree.size() == nodes);
        for (usize k = 1; k < stage.targets.size(); ++k)
            CHECK(tree.nodes[stage.targets[k]].name == "tail5 goal " + std::to_string(k));
    }
    move = StrayOf(document, sway, 1000, laid, t).first;
    WARN("and a Spline again: the tail within " << move << " (" << 100.0f * move / length << " % of its length)");
    CHECK(move < 0.02f * length);
    CHECK_FALSE(edit::SetIkKind(session, 0, wem::StageKind::SplineIk, "pole", "goal", "the kind it has"));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

// ---- What turns the End (EDIT_MODE_IK_SOLVERS_DESIGN.md §15) ------------------

namespace {

/// The degrees a fit lets a joint turn off what it plays: its tolerance, at the
/// point a tenth of @p bone off the joint that a fit measures a turn by.
f32 TurnAllowed(f32 tolerance, f32 bone) {
    return 2.0f * std::asin(std::min(1.0f, tolerance / (0.2f * bone))) * 180.0f / kPi;
}

} // namespace

TEST_CASE("turning the end with the goal keys the goal's turn where IK is on, and the end plays as it did",
          "[ik-goals][ik-end-turn]") {
    for (const bool curve : {true, false}) {
        INFO((curve ? "Spline" : "held Chain"));
        Tail tail(false);
        const u32 sway = tail.sway;
        const std::vector<u32> t = tail.joints;
        edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
        wem::Document& document = session.Document();
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
        if (!curve)
            MakeHeldChain(session);
        const u32 stages[] = {0};
        const u32 clips[] = {sway};
        REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
        const wem::NodeTree& tree = document.models[0].nodes;
        const u32 goal = document.models[0].poseStages[0].targets[0];
        REQUIRE_FALSE(document.models[0].poseStages[0].orient);
        // A turn the goal was left with: what the End would jump to. Nothing
        // reads it yet.
        edit::KeyControlAt(document, 0, sway, goal, 500, std::nullopt, Quaternion{0.0f, 0.7071068f, 0.0f, 0.7071068f});
        const std::vector<edit::NodePose> played = PosesOf(document, sway, 1000);
        const wem::Document before = document;
        const std::vector<Matrix44f> rest = wem::RestFrames(tree);
        const f32 tolerance = 0.001f * edit::RigHeight(tree);
        const f32 allowed = TurnAllowed(tolerance, (Origin(rest[t[4]]) - Origin(rest[t[3]])).length());

        std::vector<edit::IkReport> report;
        REQUIRE(edit::SetIkEndTurn(session, 0, true, false, "turn", &report));
        REQUIRE(report.size() == 1u);
        CHECK(document.models[0].poseStages[0].orient);
        const auto [move, turn] = StrayOf(document, sway, 1000, played, t);
        WARN((curve ? "Spline" : "Held Chain") << ", the goal turning its end: within " << move << " and " << turn
                                               << " deg (" << allowed << " allowed), " << report[0].keys << " keys");
        CHECK(move < tolerance * 1.5f);
        CHECK(turn < allowed * 1.5f);
        // The goal turns it now: turned a quarter, the End turns a quarter.
        const edit::NodePose was = edit::PoseNodes(document, 0, At(sway, 0));
        const Quaternion quarter{0.0f, 0.0f, 0.7071068f, 0.7071068f};
        const Quaternion had = wem::FromMatrix(was.frame[goal]).rotation.normalized();
        CHECK_FALSE(edit::SetIkEndTurn(session, 0, true, false, "as it is"));
        report.clear();
        REQUIRE(edit::SetIkEndTurn(session, 0, false, false, "off", &report));
        CHECK(report.empty());
        REQUIRE(session.Undo());
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(session.Document(), before));
        REQUIRE(edit::SetIkEndTurn(session, 0, true, false, "turn"));
        edit::KeyControlAt(document, 0, sway, goal, 0, std::nullopt, (quarter * had).normalized());
        CHECK(std::abs(DegreesApart(edit::PoseNodes(document, 0, At(sway, 0)).frame[t[4]], was.frame[t[4]]) - 90.0f) <
              0.5f);
    }
}

TEST_CASE("a Spline's goal turned along its curve turns with the end, and its own keys are not read",
          "[ik-goals][ik-end-turn][ik-spline]") {
    Tail tail(false);
    const u32 sway = tail.sway;
    const std::vector<u32> t = tail.joints;
    edit::EditSession session{std::move(tail.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, t[4], "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {sway};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 goal = document.models[0].poseStages[0].targets[0];
    REQUIRE(document.models[0].poseStages[0].kind == wem::StageKind::SplineIk);
    const std::vector<edit::NodePose> riding = PosesOf(document, sway, 1000);
    const wem::Document before = document;
    const auto apart = [](const Quaternion& a, const Quaternion& b) {
        const Quaternion d = (a.conjugate() * b).normalized();
        return 2.0f * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::abs(d.w)) * 180.0f / kPi;
    };
    const auto turnOf = [](const Matrix44f& m) { return wem::FromMatrix(m).rotation.normalized(); };

    // The curve turns the End: no key of the goal's is written.
    std::vector<edit::IkReport> report;
    REQUIRE(edit::SetIkEndTurn(session, 0, true, true, "along the curve", &report));
    CHECK(report.empty());
    CHECK(document.models[0].poseStages[0].orient);
    CHECK(document.models[0].poseStages[0].alongCurve);
    f32 off = 0.0f, bent = 0.0f;
    for (u32 ms = 0; ms <= 1000; ms += 33) {
        const edit::NodePose shown = edit::PoseNodes(document, 0, At(sway, ms));
        // The goal shows the turn its End has, and the chain lies where it did.
        off = std::max(off, apart(wem::EndRotationFromGoal(tree, goal, t[4], turnOf(shown.frame[goal])),
                                  turnOf(shown.frame[t[4]])));
        bent = std::max(bent, DegreesApart(shown.frame[t[4]], riding[ms / 33].frame[t[4]]));
        for (const u32 joint : t)
            CHECK((Origin(shown.frame[joint]) - Origin(riding[ms / 33].frame[joint])).length() < 1e-4f);
    }
    WARN("Along its curve: the goal within " << off << " deg of its End, the End turned up to " << bent
                                             << " deg off the last bone's line");
    CHECK(off < 0.05f);
    // On from the last bone the way the curve bends, and no flip.
    CHECK(bent > 0.01f);
    CHECK(bent < 45.0f);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));

    REQUIRE(edit::SetIkEndTurn(session, 0, true, true, "along the curve"));
    const std::vector<edit::NodePose> along = PosesOf(document, sway, 1000);
    // The goal's own turn is not read.
    const edit::NodePose unturned = edit::PoseNodes(document, 0, At(sway, 500));
    edit::KeyControlAt(document, 0, sway, goal, 500, std::nullopt, Quaternion{0.0f, 0.7071068f, 0.0f, 0.7071068f});
    CHECK(DegreesApart(edit::PoseNodes(document, 0, At(sway, 500)).frame[t[4]], unturned.frame[t[4]]) < 1e-3f);
    // Its own turn again: keyed to what the curve gave the End.
    REQUIRE(edit::SetIkEndTurn(session, 0, true, false, "the goal's own", &report));
    REQUIRE(report.size() == 1u);
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    const f32 tolerance = 0.001f * edit::RigHeight(tree);
    const f32 allowed = TurnAllowed(tolerance, (Origin(rest[t[4]]) - Origin(rest[t[3]])).length());
    const auto [move, turn] = StrayOf(document, sway, 1000, along, t);
    WARN("and its own turn again: within " << move << " and " << turn << " deg (" << allowed << " allowed), "
                                           << report[0].keys << " keys");
    CHECK(move < tolerance * 1.5f);
    CHECK(turn < allowed * 1.5f);
}

// ---- Rope IK (EDIT_MODE_IK_SOLVERS_DESIGN.md §16) -----------------------------

namespace {

/// The shortest turn that carries @p from's heading onto @p to's.
Quaternion TurnOnto(const Vector3f& from, const Vector3f& to) {
    const Vector3f a = from.normalized();
    const Vector3f b = to.normalized();
    const Vector3f axis = cross(a, b);
    if (axis.length() < 1e-9f)
        return Quaternion{0, 0, 0, 1};
    return Quaternion::from_axis_angle(axis.normalized(), std::atan2(axis.length(), a.dot(b)));
}

/// A cable of nine joints strung level from the top of a post, eight bones of
/// three, straight at rest. In its one clip the far end swings in and out and
/// the middle is drawn aside and down: every key, the cable hangs as a rope
/// through the two, each joint keyed to its bone's heading.
struct Cable {
    wem::Document document;
    std::vector<u32> joints;
    u32 swing = 0;

    static Vector3f EndAt(u32 ms) {
        const f32 a = 2.0f * kPi * static_cast<f32>(ms) / 1000.0f;
        return Vector3f{17.0f + 3.0f * std::cos(a), 1.5f * std::sin(a), 10.0f + std::sin(a)};
    }
    static Vector3f MiddleAt(u32 ms) {
        const f32 a = 2.0f * kPi * static_cast<f32>(ms) / 1000.0f;
        return Vector3f{0.5f * EndAt(ms).x + 0.5f * std::sin(a), -2.5f * std::sin(a + 1.0f), 7.0f - 1.5f * std::cos(a)};
    }

    Cable() {
        document.declare(wem::ProfileId::Wc3Reforged);
        document.defaultProfile = wem::ProfileId::Wc3Reforged;
        wem::Model& model = document.models.emplace_back();
        wem::Node post;
        post.name = "post";
        post.kind = wem::NodeKind::Bone;
        post.pivot = Vector3f{0, 0, 0};
        post.rig.role = wem::RigRole::Body;
        u32 parent = model.nodes.add(post);
        std::vector<Vector3f> press;
        for (usize i = 0; i < 9; ++i) {
            wem::Node joint;
            joint.name = "rope" + std::to_string(i + 1);
            joint.parent = parent;
            joint.kind = wem::NodeKind::Bone;
            joint.pivot = Vector3f{3.0f * static_cast<f32>(i), 0, 10};
            parent = model.nodes.add(joint);
            joints.push_back(parent);
            press.push_back(joint.pivot);
        }
        wem::Clip clip;
        clip.name = "Swing";
        clip.model = 0;
        clip.duration = 1.0f;
        clip.looping = true;
        clip.containers.emplace_back();
        document.clips.push_back(clip);
        std::vector<wem::SubTrack> tracks(joints.size() - 1);
        for (u32 t = 0; t <= 1000; t += t == 990 ? 10 : 33) {
            wem::RopeSetup setup;
            setup.held = 4;
            setup.control = MiddleAt(t);
            wem::IkGoal goal;
            goal.position = EndAt(t);
            goal.holdOrientation = false;
            const wem::ChainSolve hung = wem::SolveRope(press, setup, Quaternion{0, 0, 0, 1}, goal);
            Quaternion above{0, 0, 0, 1};
            for (usize j = 0; j < tracks.size(); ++j) {
                const Quaternion world = TurnOnto(Vector3f{1, 0, 0}, hung.points[j + 1] - hung.points[j]);
                tracks[j].times.push_back(static_cast<f32>(t) / 1000.0f);
                Append(tracks[j].values, (above.conjugate() * world).normalized());
                above = world;
            }
        }
        for (usize j = 0; j < tracks.size(); ++j) {
            wem::AnimChannel entry;
            entry.id = model.animChannels.nextFreeId();
            entry.target.kind = wem::TrackTarget::Kind::Node;
            entry.target.node = joints[j];
            entry.target.channel = wem::Channel::Rotation;
            entry.valueType = wem::geom::AttrType::Quat;
            model.animChannels.add(entry);
            tracks[j].channel = entry.id;
            tracks[j].interp = wem::Interpolation::Linear;
            document.clips[0].containers[0].subTracks.push_back(std::move(tracks[j]));
        }
    }
};

} // namespace

TEST_CASE("a cable made a Rope plays the swing it hung in, and its middle drawn aside pulls the cable after it",
          "[ik-goals][ik-rope]") {
    Cable cable;
    const u32 swing = cable.swing;
    const std::vector<u32> c = cable.joints;
    edit::EditSession session{std::move(cable.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const std::vector<edit::NodePose> hung = PosesOf(document, swing, 1000);
    // The clip as keyed: the cable through the end and the middle.
    for (u32 t = 0, i = 0; t <= 1000; t += 33, ++i) {
        CHECK((Origin(hung[i].frame[c[8]]) - Cable::EndAt(t)).length() < 1e-3f);
        CHECK((Origin(hung[i].frame[c[4]]) - Cable::MiddleAt(t)).length() < 1e-3f);
    }

    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, c[8], "goal", "pole")));
    REQUIRE(document.models[0].poseStages.size() == 1u);
    CHECK(document.models[0].poseStages[0].driven == c);
    std::vector<edit::IkReport> report;
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::RopeIk, "pole", "goal", "Rope", &report));
    const wem::PoseStage& stage = document.models[0].poseStages[0];
    CHECK(stage.kind == wem::StageKind::RopeIk);
    // Its goal and one control, on the joint nearest the middle.
    REQUIRE(stage.targets.size() == 2u);
    CHECK(stage.holds == std::vector<u32>{4});
    const u32 middle = stage.targets[1];
    CHECK(tree.nodes[middle].name == "rope5 goal");
    CHECK(tree.nodes[middle].rig.role == wem::RigRole::Goal);
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    CHECK((Origin(rest[middle]) - Origin(rest[c[4]])).length() < 1e-4f);
    const u32 two[] = {3, 5};
    CHECK_FALSE(edit::SetIkControls(session, 0, two, "goal", "Controls"));
    // Still off: the clip plays its own keys.
    CHECK(StrayOf(document, swing, 1000, hung, c).first < 1e-5f);

    // Turned on, the rope hangs through its controls where the clip has them.
    const u32 stages[] = {0};
    const u32 clips[] = {swing};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {}, &report)));
    REQUIRE(report.size() == 1u);
    CHECK(edit::IkWeightAt(document, 0, 0, swing, 500) == 1.0f);
    const f32 tolerance = 0.001f * edit::RigHeight(tree);
    const auto [move, turn] = StrayOf(document, swing, 1000, hung, c);
    WARN("Rope on a swinging cable: within " << move << " (tolerance " << tolerance << ") and " << turn << " deg, "
                                             << report[0].keys << " keys");
    CHECK(move < 1.5f * tolerance);
    CHECK(turn < 1.0f);

    // The middle drawn aside goes there; the top stays, the end stays on its
    // goal, the cable between follows, and no bone stretches.
    const edit::NodePose was = edit::PoseNodes(document, 0, At(swing, 500));
    const Vector3f to = Origin(was.frame[middle]) + Vector3f{0, 1.5f, 1.0f};
    edit::KeyControlAt(document, 0, swing, middle, 500, to, std::nullopt);
    const edit::NodePose now = edit::PoseNodes(document, 0, At(swing, 500));
    CHECK((Origin(now.frame[c[4]]) - to).length() < 1e-3f);
    CHECK((Origin(now.frame[c[0]]) - Origin(was.frame[c[0]])).length() < 1e-5f);
    CHECK((Origin(now.frame[c[8]]) - Origin(was.frame[c[8]])).length() < 1e-3f);
    CHECK((Origin(now.frame[c[2]]) - Origin(was.frame[c[2]])).length() > 0.3f);
    CHECK((Origin(now.frame[c[6]]) - Origin(was.frame[c[6]])).length() > 0.3f);
    for (usize j = 1; j < c.size(); ++j)
        CHECK(std::abs((Origin(now.frame[c[j]]) - Origin(now.frame[c[j - 1]])).length() - 3.0f) < 1e-3f);
}

TEST_CASE("a cable made a stretching Rope reaches a goal past its length, and its bake keeps the stretch",
          "[ik-goals][ik-rope]") {
    Cable cable;
    const u32 swing = cable.swing;
    const std::vector<u32> c = cable.joints;
    edit::EditSession session{std::move(cable.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, c[8], "goal", "pole")));
    std::vector<edit::IkReport> report;
    REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::RopeIk, "pole", "goal", "Rope", &report));
    const u32 stages[] = {0};
    const u32 clips[] = {swing};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {}, &report)));
    const auto bones = [&](const edit::NodePose& pose) {
        std::vector<f32> lengths;
        for (usize j = 1; j < c.size(); ++j)
            lengths.push_back((Origin(pose.frame[c[j]]) - Origin(pose.frame[c[j - 1]])).length());
        return lengths;
    };

    // The goal drawn out to 30 from the top: past the cable's 24, so a rigid
    // rope falls short with every bone at its length.
    const Vector3f far{30.0f, 0.0f, 10.0f};
    edit::KeyGoalAt(document, 0, 0, swing, 500, far, Quaternion{0, 0, 0, 1});
    const edit::NodePose rigid = edit::PoseNodes(document, 0, At(swing, 500));
    CHECK((Origin(rigid.frame[c[8]]) - far).length() > 5.0f);
    for (const f32 length : bones(rigid))
        CHECK(std::abs(length - 3.0f) < 1e-3f);

    // Let stretch to half again: the end reaches, the top stays.
    wem::PoseStage changed = document.models[0].poseStages[0];
    changed.give.mode = wem::IkGive::Stretch;
    changed.give.stretchMost = 1.5f;
    REQUIRE(session.Commit(edit::SetStage(document, 0, 0, changed)));
    const edit::NodePose stretched = edit::PoseNodes(document, 0, At(swing, 500));
    CHECK((Origin(stretched.frame[c[8]]) - far).length() < 1e-3f);
    CHECK((Origin(stretched.frame[c[0]]) - Origin(rigid.frame[c[0]])).length() < 1e-5f);
    f32 longest = 0.0f;
    for (const f32 length : bones(stretched)) {
        CHECK(length > 3.0f - 1e-3f);
        CHECK(length < 4.5f + 1e-3f);
        longest = std::max(longest, length);
    }
    CHECK(longest > 3.2f);

    // Baked, the keys play it with IK off: places keyed as well as turns.
    REQUIRE(session.Commit(edit::BakeIkToBones(document, 0, stages, clips, {}, &report)));
    CHECK(edit::IkWeightAt(document, 0, 0, swing, 500) == 0.0f);
    const edit::NodePose baked = edit::PoseNodes(document, 0, At(swing, 500));
    for (const u32 joint : c)
        CHECK((Origin(baked.frame[joint]) - Origin(stretched.frame[joint])).length() < 1e-3f);
}

TEST_CASE("a stretching Limb reaches a goal past the arm, its twist bones spread along the forearm, and its bake "
          "keeps it",
          "[ik-goals][ik-give]") {
    Reacher rig;
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, rig.hand, "goal", "pole")));
    const u32 stages[] = {0};
    const u32 clips[] = {rig.wave};
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
    const auto along = [&](const edit::NodePose& pose, u32 twist) {
        return (Origin(pose.frame[twist]) - Origin(pose.frame[rig.elbow])).length() /
               (Origin(pose.frame[rig.hand]) - Origin(pose.frame[rig.elbow])).length();
    };

    // The goal 26 from the shoulder, past the arm's 20.1: a rigid limb falls
    // short.
    const Vector3f far{0.0f, 0.0f, -6.0f};
    edit::KeyGoalAt(document, 0, 0, rig.wave, 500, far, Quaternion{0, 0, 0, 1});
    const edit::NodePose rigid = edit::PoseNodes(document, 0, At(rig.wave, 500));
    CHECK((Origin(rigid.frame[rig.hand]) - far).length() > 4.0f);

    wem::PoseStage changed = document.models[0].poseStages[0];
    changed.give.mode = wem::IkGive::Stretch;
    changed.give.stretchMost = 1.5f;
    REQUIRE(session.Commit(edit::SetStage(document, 0, 0, changed)));
    const edit::NodePose stretched = edit::PoseNodes(document, 0, At(rig.wave, 500));
    CHECK((Origin(stretched.frame[rig.hand]) - far).length() < 1e-3f);
    CHECK((Origin(stretched.frame[rig.shoulder]) - Origin(rigid.frame[rig.shoulder])).length() < 1e-5f);
    CHECK((Origin(stretched.frame[rig.hand]) - Origin(stretched.frame[rig.elbow])).length() > 11.0f);
    for (const u32 twist : {rig.near, rig.far})
        CHECK(std::abs(along(stretched, twist) - along(rigid, twist)) < 1e-3f);

    REQUIRE(session.Commit(edit::BakeIkToBones(document, 0, stages, clips, {})));
    CHECK(edit::IkWeightAt(document, 0, 0, rig.wave, 500) == 0.0f);
    const edit::NodePose baked = edit::PoseNodes(document, 0, At(rig.wave, 500));
    for (const u32 node : {rig.shoulder, rig.elbow, rig.near, rig.far, rig.hand})
        CHECK((Origin(baked.frame[node]) - Origin(stretched.frame[node])).length() < 1e-3f);
}

TEST_CASE("Add IK's window starts on the best match, and makes what Add IK and Add Aim made alone",
          "[ik-goals][ik-setup]") {
    // An arm the record names: a Limb from its Upper with a pole, whichever of
    // its joints the window opens on.
    {
        Reacher rig(false, true);
        for (const u32 on : {rig.hand, rig.elbow, rig.shoulder}) {
            const std::optional<edit::IkSetup> best = edit::BestIkSetup(rig.document, 0, on);
            REQUIRE(best);
            CHECK(best->kind == wem::StageKind::LimbIk);
            CHECK(best->chain == std::vector<u32>{rig.shoulder, rig.elbow, rig.hand});
            CHECK(best->pole);
        }
        wem::Document window = rig.document;
        wem::Document alone = rig.document;
        REQUIRE_FALSE(edit::AddIk(window, 0, *edit::BestIkSetup(window, 0, rig.hand), "goal", "pole").empty());
        REQUIRE_FALSE(edit::AddIkForLimb(alone, 0, rig.hand, "goal", "pole").empty());
        CHECK(wem::SameReflected(window, alone));
    }
    // A head: an Aim over its neck and the spine joint under it; every other
    // kind there to pick, ending at the head too.
    {
        Looker rig;
        const std::optional<edit::IkSetup> best = edit::BestIkSetup(rig.document, 0, rig.head);
        REQUIRE(best);
        CHECK(best->kind == wem::StageKind::AimIk);
        CHECK(best->chain == std::vector<u32>{rig.chest, rig.neck, rig.head});
        wem::Document window = rig.document;
        wem::Document alone = rig.document;
        REQUIRE_FALSE(edit::AddIk(window, 0, *best, "target", "pole").empty());
        REQUIRE_FALSE(edit::AddAim(alone, 0, rig.head, "target").empty());
        CHECK(wem::SameReflected(window, alone));
        for (const wem::StageKind kind :
             {wem::StageKind::LimbIk, wem::StageKind::ChainIk, wem::StageKind::SplineIk, wem::StageKind::RopeIk}) {
            const std::optional<edit::IkSetup> other = edit::IkSetupFor(rig.document, 0, rig.head, kind);
            REQUIRE(other);
            CHECK(other->chain.back() == rig.head);
        }
        // The figure's Body: no chain reaches from it, and it may only look.
        CHECK_FALSE(edit::IkSetupFor(rig.document, 0, rig.pelvis, wem::StageKind::LimbIk));
        CHECK_FALSE(edit::IkSetupFor(rig.document, 0, rig.pelvis, wem::StageKind::ChainIk));
        const std::optional<edit::IkSetup> body = edit::BestIkSetup(rig.document, 0, rig.pelvis);
        REQUIRE(body);
        CHECK(body->kind == wem::StageKind::AimIk);
        CHECK(body->chain == std::vector<u32>{rig.pelvis});
    }
    // A tail's tip: a Spline over the whole run.
    {
        Tail tail(false);
        const std::optional<edit::IkSetup> best = edit::BestIkSetup(tail.document, 0, tail.joints.back());
        REQUIRE(best);
        CHECK(best->kind == wem::StageKind::SplineIk);
        CHECK(best->chain == tail.joints);
        wem::Document window = tail.document;
        wem::Document alone = tail.document;
        REQUIRE_FALSE(edit::AddIk(window, 0, *best, "goal", "pole").empty());
        REQUIRE_FALSE(edit::AddIkForLimb(alone, 0, tail.joints.back(), "goal", "pole").empty());
        CHECK(wem::SameReflected(window, alone));
    }
}

TEST_CASE("Add IK's window sets the kind, the chain, its controls and settings up before the stage is made",
          "[ik-goals][ik-setup]") {
    Tail tail(false);
    edit::EditSession session{tail.document, wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    const std::vector<u32> t = tail.joints;
    // A Chain over the whole run, then from one joint lower: four joints, a
    // goal and one control between, moved to the joint under the End's.
    std::optional<edit::IkSetup> chain = edit::IkSetupFor(document, 0, t[4], wem::StageKind::ChainIk);
    REQUIRE(chain);
    CHECK(chain->chain == t);
    const std::vector<u32> tops = edit::IkTopsFor(document, 0, t[4], wem::StageKind::ChainIk);
    REQUIRE(std::find(tops.begin(), tops.end(), t[1]) != tops.end());
    *chain = edit::IkSetupFrom(document, 0, *chain, t[1]);
    CHECK(chain->chain == std::vector<u32>{t[1], t[2], t[3], t[4]});
    CHECK(chain->holds.size() == 1u);
    chain->holds = {2};
    chain->orient = true;
    chain->jointStiffness = {0.0f, 0.3f, 0.6f, 0.0f};
    const std::vector<u8> before = wem::ReflectBytes(document);
    REQUIRE(session.Commit(edit::AddIk(document, 0, *chain, "goal", "pole")));
    {
        const wem::PoseStage& made = document.models[0].poseStages[0];
        CHECK(made.kind == wem::StageKind::ChainIk);
        CHECK(made.driven == chain->chain);
        CHECK(made.holds == std::vector<u32>{2});
        REQUIRE(made.targets.size() == 2u);
        CHECK(made.orient);
        CHECK(made.jointStiffness == chain->jointStiffness);
        CHECK(made.restWeight == 0.0f);
        // The control stands on the joint it holds.
        const std::vector<Matrix44f> rest = wem::RestFrames(document.models[0].nodes);
        CHECK((Origin(rest[made.targets[1]]) - Origin(rest[t[3]])).length() < 1e-4f);
    }
    const std::vector<u8> after = wem::ReflectBytes(document);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(document) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(document) == after);
    // Its End taken, the window has nothing more to make there.
    CHECK(edit::AddIk(document, 0, *chain, "goal", "pole").empty());
    CHECK_FALSE(edit::IkSetupFor(document, 0, t[4], wem::StageKind::ChainIk));
    CHECK_FALSE(edit::BestIkSetup(document, 0, t[4]));

    // A springy Rope over the tail.
    {
        Tail other(false);
        std::optional<edit::IkSetup> rope = edit::IkSetupFor(other.document, 0, other.joints[4], wem::StageKind::RopeIk);
        REQUIRE(rope);
        CHECK(rope->chain == other.joints);
        CHECK(rope->holds.size() == 1u);
        rope->give.mode = wem::IkGive::Spring;
        rope->give.stiffness = 0.3f;
        REQUIRE_FALSE(edit::AddIk(other.document, 0, *rope, "goal", "pole").empty());
        const wem::PoseStage& made = other.document.models[0].poseStages[0];
        CHECK(made.kind == wem::StageKind::RopeIk);
        CHECK(made.give.mode == wem::IkGive::Spring);
        CHECK(made.give.stiffness == 0.3f);
        CHECK(made.holds == rope->holds);
        CHECK(made.targets.size() == 2u);
    }
    // A Limb without a pole.
    {
        Tail other(false);
        std::optional<edit::IkSetup> limb = edit::IkSetupFor(other.document, 0, other.joints[4], wem::StageKind::LimbIk);
        REQUIRE(limb);
        CHECK(limb->chain.size() == 3u);
        CHECK(limb->pole);
        limb->pole = false;
        REQUIRE_FALSE(edit::AddIk(other.document, 0, *limb, "goal", "pole").empty());
        const wem::PoseStage& made = other.document.models[0].poseStages[0];
        CHECK(made.kind == wem::StageKind::LimbIk);
        CHECK(made.targets.size() == 1u);
        CHECK(wem::IkPoleOf(other.document.models[0].nodes, made) == wem::kInvalidNode);
    }
    // A Spline through four controls, its goal turned along the curve.
    {
        Tail other(false);
        std::optional<edit::IkSetup> spline =
            edit::IkSetupFor(other.document, 0, other.joints[4], wem::StageKind::SplineIk);
        REQUIRE(spline);
        spline->holds.assign(3, 0u);
        spline->orient = true;
        spline->alongCurve = true;
        REQUIRE_FALSE(edit::AddIk(other.document, 0, *spline, "goal", "pole").empty());
        const wem::PoseStage& made = other.document.models[0].poseStages[0];
        CHECK(made.kind == wem::StageKind::SplineIk);
        CHECK(made.targets.size() == 4u);
        CHECK(made.holds.empty());
        CHECK(made.orient);
        CHECK(made.alongCurve);
    }
    // What its kind does not take is refused, and nothing is written.
    {
        Tail other(false);
        const edit::IkSetup fresh = *edit::IkSetupFor(other.document, 0, other.joints[4], wem::StageKind::ChainIk);
        edit::IkSetup bad = fresh;
        bad.holds = {0};
        CHECK(edit::AddIk(other.document, 0, bad, "goal", "pole").empty());
        bad.holds = {1, 1};
        CHECK(edit::AddIk(other.document, 0, bad, "goal", "pole").empty());
        bad = fresh;
        bad.chain.erase(bad.chain.begin() + 2);
        CHECK(edit::AddIk(other.document, 0, bad, "goal", "pole").empty());
        bad = fresh;
        bad.jointStiffness = {0.5f};
        CHECK(edit::AddIk(other.document, 0, bad, "goal", "pole").empty());
        bad = fresh;
        bad.kind = wem::StageKind::NChainIk;
        CHECK(edit::AddIk(other.document, 0, bad, "goal", "pole").empty());
        CHECK(other.document.models[0].poseStages.empty());
    }
}

TEST_CASE("Add IK's window turns IK on in every animation, fitted so each plays as it did, in one undo step",
          "[ik-goals][ik-setup]") {
    Reacher rig;
    const u32 idle = AddIdle(rig.document);
    const std::vector<edit::NodePose> waved = PosesOf(rig.document, rig.wave, 1000);
    const std::vector<edit::NodePose> idled = PosesOf(rig.document, idle, 1000);
    edit::EditSession session{std::move(rig.document), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    const std::optional<edit::IkSetup> setup = edit::BestIkSetup(document, 0, rig.hand);
    REQUIRE(setup);
    const wem::Document before = document;
    const u32 clips[] = {rig.wave, idle};

    std::vector<edit::IkReport> reports;
    const std::optional<u32> made = edit::AddIkFitted(session, *setup, clips, "goal", "pole", "Add IK", {}, &reports);
    REQUIRE(made);
    const wem::PoseStage& stage = document.models[0].poseStages[*made];
    CHECK(stage.kind == wem::StageKind::LimbIk);
    CHECK(stage.driven == setup->chain);
    CHECK(stage.restWeight == 0.0f);
    // What Add IK, then Fit to Animations over both, make.
    {
        wem::Document apart = before;
        REQUIRE_FALSE(edit::AddIk(apart, 0, *setup, "goal", "pole").empty());
        const u32 one[] = {*made};
        REQUIRE_FALSE(edit::FitIkGoals(apart, 0, one, clips, {}).empty());
        CHECK(wem::SameReflected(document, apart));
    }
    REQUIRE(reports.size() == 2u);
    const f32 tolerance = 0.001f * 24.0f;
    for (usize c = 0; c < 2; ++c) {
        const u32 clip = clips[c];
        INFO((clip == idle ? "Idle" : "Wave"));
        CHECK(reports[c].clip == clip);
        CHECK(edit::IkWeightAt(document, 0, *made, clip, 0) == 1.0f);
        CHECK(edit::IkWeightAt(document, 0, *made, clip, 1000) == 1.0f);
        const std::vector<edit::NodePose>& own = clip == idle ? idled : waved;
        const auto [move, turn] = StrayAll(document, clip, 1000, own, {rig.hand});
        CHECK(move < tolerance);
        CHECK(turn < 1e-3f);
        // The wave all but straightens the arm, where the pole's pull fades
        // (§14.7): the elbow swings about the shoulder-to-hand line, as far as
        // the report says.
        const f32 elbow = StrayAll(document, clip, 1000, own, {rig.elbow}).first;
        WARN("On in every animation: the hand within " << move << ", the elbow " << elbow << ", reported "
                                                       << reports[c].lowerMiss);
        CHECK(elbow <= reports[c].lowerMiss + 1e-4f);
    }
    const std::vector<u8> after = wem::ReflectBytes(document);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(document) == after);
    // Its End taken, nothing more is made and nothing is journalled.
    CHECK_FALSE(edit::AddIkFitted(session, *setup, clips, "goal", "pole", "again"));
    CHECK(wem::ReflectBytes(document) == after);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

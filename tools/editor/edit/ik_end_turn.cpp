// What turns an IK stage's End (EDIT_MODE_IK_SOLVERS_DESIGN.md §15.1, §15.2):
// the chain it rides, its goal's own turn, or the curve a Spline lies along.
// Device-free and UI-free.

#include "edit/ik_goals.h"

#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/ik_curve.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/rigging/limb_setup.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

/// Where the goal's turn is checked: a frame at 30 a second, as a fit's.
constexpr u32 kSampleMs = 33;

/// A turn counts as the distance a point this share of the bone's length off
/// the joint moves, as a fit counts it.
constexpr f32 kTurnProbe = 0.1f;

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Quaternion TurnOf(const Matrix44f& m) {
    return wem::FromMatrix(m).rotation.normalized();
}

PoseTime At(u32 clip, u32 ms) {
    return PoseTime{clip, ms, static_cast<i32>(ms)};
}

/// What @p stage's End turns, and what the turn is measured over.
struct EndOf {
    u32 goal = wem::kInvalidNode;
    u32 end = wem::kInvalidNode;
    u32 above = wem::kInvalidNode; ///< The chain joint before the End; the End of a chain of one.
    std::vector<u32> carried;      ///< Every node under the End that is no control.
};

EndOf EndOfStage(const wem::NodeTree& tree, const wem::PoseStage& stage) {
    EndOf out;
    out.goal = stage.targets.front();
    out.end = stage.driven.back();
    out.above = stage.driven[stage.driven.size() - (stage.driven.size() > 1 ? 2 : 1)];
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].removed || wem::IsAuthoringRole(tree.nodes[n].rig.role))
            continue;
        for (u32 up = tree.nodes[n].parent, steps = 0; up < tree.size() && steps <= tree.size();
             up = tree.nodes[up].parent, ++steps)
            if (up == out.end) {
                out.carried.push_back(n);
                break;
            }
    }
    return out;
}

/// How far the End stands in @p played from where @p wanted has it: its turn,
/// and what it carries.
f32 EndMiss(const NodePose& played, const NodePose& wanted, const EndOf& of) {
    const Quaternion d = (TurnOf(wanted.frame[of.end]).inverse() * TurnOf(played.frame[of.end])).normalized();
    const f32 angle = 2.0f * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::abs(d.w));
    const f32 bone = (OriginOf(wanted.frame[of.end]) - OriginOf(wanted.frame[of.above])).length();
    f32 miss = 2.0f * kTurnProbe * bone * std::sin(0.5f * angle);
    for (const u32 n : of.carried)
        miss = std::max(miss, (OriginOf(played.frame[n]) - OriginOf(wanted.frame[n])).length());
    return miss;
}

/// What a clip plays before the goal's turn is its End's, at every time the
/// fit may key: as it is, and with IK alone, whose End is the turn to key (a
/// weight between blends it with the animation's, as it did).
struct Before {
    std::vector<u32> samples;
    std::set<u32> seeds;
    std::map<u32, NodePose> played;
    std::map<u32, Quaternion> turn;
};

Before ReadBefore(wem::Document& document, u32 model, u32 stage, const EndOf& of, u32 clip) {
    Before out;
    const u32 duration = wem::ClipMs(document.clips[clip]);
    out.samples.push_back(0);
    for (u32 t = kSampleMs; t < duration; t += kSampleMs)
        out.samples.push_back(t);
    if (duration > 0)
        out.samples.push_back(duration);
    // The seeds: both ends, and where the goal's place is keyed, so its turn
    // has a key beside each.
    out.seeds = {0u, duration};
    if (const wem::AnimChannel* moved = TrsChannel(document.models[model], of.goal, kTrsTranslation))
        for (const u32 t : KeyTimes(document, clip, moved->id))
            if (t <= duration)
                out.seeds.insert(t);
    std::set<u32> times(out.samples.begin(), out.samples.end());
    times.insert(out.seeds.begin(), out.seeds.end());
    for (const u32 t : times) {
        out.played.emplace(t, PoseNodes(document, model, At(clip, t)));
        out.turn.emplace(t, TurnOf(PoseAtIkWeight(document, model, stage, At(clip, t), 1.0f).frame[of.end]));
    }
    return out;
}

/// The goal's turn keyed in @p clip so the End plays as @p before has it: its
/// old turn keys gone, a key at each seed, then one wherever the End still
/// strays past @p tolerance, the worst sample between two keys, pass after
/// pass, until none does.
IkReport FitGoalTurn(wem::Document& document, u32 model, const EndOf& of, u32 clip, const Before& before,
                     f32 tolerance) {
    const wem::NodeTree& tree = document.models[model].nodes;
    if (const wem::AnimChannel* turned = TrsChannel(document.models[model], of.goal, kTrsRotation)) {
        std::vector<KeyRef> old;
        for (const u32 t : KeyTimes(document, clip, turned->id))
            old.push_back(KeyRef{turned->id, t});
        if (!old.empty())
            (void)EraseKeys(document, model, clip, old);
    }
    const auto key = [&](u32 t) {
        KeyControlAt(document, model, clip, of.goal, t, std::nullopt,
                     wem::GoalRotationFromEnd(tree, of.goal, of.end, before.turn.at(t)));
    };
    std::set<u32> keyed = before.seeds;
    for (const u32 t : keyed)
        key(t);
    std::map<u32, f32> miss;
    std::set<u32> stale(before.samples.begin(), before.samples.end());
    for (usize pass = 0; pass <= before.samples.size() && !stale.empty(); ++pass) {
        for (const u32 t : stale)
            miss[t] = EndMiss(PoseNodes(document, model, At(clip, t)), before.played.at(t), of);
        stale.clear();
        std::vector<u32> worst;
        for (auto from = keyed.begin(), to = std::next(from); to != keyed.end(); from = to, ++to) {
            f32 most = tolerance;
            u32 at = *from;
            for (const u32 t : before.samples)
                if (t > *from && t < *to && miss.at(t) > most) {
                    most = miss.at(t);
                    at = t;
                }
            if (at != *from)
                worst.push_back(at);
        }
        for (const u32 t : worst) {
            key(t);
            keyed.insert(t);
            // A key moves the samples out to the second key on either side,
            // a curve's tangent reaching one key past its own span.
            auto low = keyed.find(t);
            auto high = low;
            for (int step = 0; step < 2; ++step) {
                if (low != keyed.begin())
                    --low;
                if (std::next(high) != keyed.end())
                    ++high;
            }
            for (const u32 s : before.samples)
                if (s >= *low && s <= *high)
                    stale.insert(s);
        }
    }
    IkReport report;
    report.clip = clip;
    report.keys = static_cast<u32>(keyed.size());
    for (const auto& [t, m] : miss)
        report.endMiss = std::max(report.endMiss, m);
    return report;
}

} // namespace

bool SetIkEndTurn(EditSession& session, u32 stage, bool withGoal, bool alongCurve, const char* label,
                  std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || stage >= document.models[model].poseStages.size())
        return false;
    const wem::PoseStage was = document.models[model].poseStages[stage];
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::IkTraits* traits = wem::IkTraitsOf(was.kind);
    if (!traits || !traits->endTurn || !wem::IkReady(tree, was))
        return false;
    wem::PoseStage value = was;
    value.orient = withGoal;
    value.alongCurve = alongCurve && LiesOnCurve(was);
    if (value.orient == was.orient && value.alongCurve == was.alongCurve)
        return false;
    // Where the goal's own turn comes to turn the End, it is keyed with the
    // turn the End plays now, read before the stage changes.
    const bool fits = wem::IkGoalTurnsEnd(value) && !wem::IkGoalTurnsEnd(was);
    const EndOf of = EndOfStage(tree, was);
    std::vector<u32> clips;
    std::vector<Before> before;
    if (fits) {
        clips = IkOnClips(document, model, stage);
        for (const u32 clip : clips)
            before.push_back(ReadBefore(document, model, stage, of, clip));
    }
    session.BeginGroup(label);
    session.Commit(SetStage(document, model, stage, value));
    if (!clips.empty()) {
        const AnimCapture capture = CaptureClips(document, model, clips);
        const f32 tolerance = FitOptions{}.tolerance * RigHeight(document.models[model].nodes);
        for (usize i = 0; i < clips.size(); ++i) {
            const IkReport fitted = FitGoalTurn(document, model, of, clips[i], before[i], tolerance);
            if (report)
                report->push_back(fitted);
        }
        session.Commit(DiffClips(document, model, capture));
    }
    session.EndGroup();
    return true;
}

} // namespace whiteout::flakes::edit

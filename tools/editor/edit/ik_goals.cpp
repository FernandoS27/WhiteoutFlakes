#include "edit/ik_goals.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/rigging/limb_setup.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>

namespace whiteout::flakes::edit {

namespace {

/// Where a fit is checked and a bake refined: a frame at 30 a second.
constexpr u32 kSampleMs = 33;
/// How many times a fit or a bake goes back to add keys where it still misses.
constexpr u32 kRefinePasses = 12;

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Quaternion TurnOf(const Matrix44f& m) {
    return wem::FromMatrix(m).rotation.normalized();
}

PoseTime At(u32 clip, u32 ms) {
    return PoseTime{clip, ms, static_cast<i32>(ms)};
}

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

/// Stage @p index when a fit can work on it: a limb stage with its three
/// joints and a goal.
const wem::PoseStage* LimbStage(const wem::Document& document, u32 model, u32 index) {
    if (model >= document.models.size() || index >= document.models[model].poseStages.size())
        return nullptr;
    const wem::PoseStage& stage = document.models[model].poseStages[index];
    const wem::NodeTree& tree = document.models[model].nodes;
    if (stage.kind != wem::StageKind::LimbIk || stage.driven.size() < 3 || stage.targets.empty())
        return nullptr;
    for (const u32 node : {stage.driven[0], stage.driven[1], stage.driven[2], stage.targets[0]})
        if (node >= tree.size())
            return nullptr;
    return &stage;
}

u32 PoleOf(const wem::PoseStage& stage, const wem::NodeTree& tree) {
    return stage.targets.size() > 1 && stage.targets[1] < tree.size() ? stage.targets[1] : wem::kInvalidNode;
}

/// What a stage's limb carries besides its End and Lower: the nodes under the
/// End (a foot under Max's ankle dummy, a toe), and the others under the Upper
/// (a hock, what hangs off a shin). A turn the End's own place hides moves them.
struct Carried {
    std::vector<u32> end;
    std::vector<u32> limb;
};

/// The stages @p indices of a model, copied (a write may move the vector) with
/// their indices and what each carries beside them.
struct Fitted {
    std::vector<u32> indices;
    std::vector<wem::PoseStage> stages;
    std::vector<Carried> carried;
};
Fitted FittedOf(const wem::Document& document, u32 model, std::span<const u32> indices) {
    Fitted out;
    for (const u32 index : indices)
        if (const wem::PoseStage* stage = LimbStage(document, model, index);
            stage && std::find(out.indices.begin(), out.indices.end(), index) == out.indices.end()) {
            out.indices.push_back(index);
            out.stages.push_back(*stage);
        }
    const wem::NodeTree& tree = document.models[model].nodes;
    for (const wem::PoseStage& stage : out.stages) {
        Carried& carried = out.carried.emplace_back();
        for (u32 n = 0; n < tree.size(); ++n) {
            if (n == stage.driven[0] || n == stage.driven[1] || n == stage.driven[2] ||
                wem::IsAuthoringRole(tree.nodes[n].rig.role))
                continue;
            for (u32 up = tree.nodes[n].parent; up < tree.size(); up = tree.nodes[up].parent)
                if (up == stage.driven[2] || up == stage.driven[0]) {
                    (up == stage.driven[2] ? carried.end : carried.limb).push_back(n);
                    break;
                }
        }
    }
    return out;
}

/// Switches @p stages off for as long as it lives, then back as they were.
class StagesOff {
public:
    StagesOff(wem::Document& document, u32 model, std::span<const u32> stages)
        : document_(document), model_(model) {
        for (const u32 s : stages) {
            wem::PoseStage& stage = document.models[model].poseStages[s];
            kept_.emplace_back(s, stage.enabled);
            stage.enabled = false;
        }
    }
    ~StagesOff() {
        for (const auto& [s, on] : kept_)
            document_.models[model_].poseStages[s].enabled = on;
    }
    StagesOff(const StagesOff&) = delete;
    StagesOff& operator=(const StagesOff&) = delete;

private:
    wem::Document& document_;
    u32 model_;
    std::vector<std::pair<u32, bool>> kept_;
};

std::vector<u32> ModelClips(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            out.push_back(c);
    return out;
}

/// The times inside @p clip where any transform of @p node is keyed.
void AddKeyTimes(const wem::Document& document, u32 model, u32 clip, u32 node, std::set<u32>& out) {
    for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
        if (const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind))
            for (const u32 t : KeyTimes(document, clip, channel->id))
                out.insert(t);
}

/// The same for @p nodes and every node above them.
void AddKeyTimesAbove(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes,
                      std::set<u32>& out) {
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<u8> seen(tree.size(), 0);
    for (const u32 start : nodes)
        for (u32 at = start, steps = 0; at < tree.size() && !seen[at] && steps <= tree.size(); ++steps) {
            seen[at] = 1;
            AddKeyTimes(document, model, clip, at, out);
            at = tree.nodes[at].parent;
        }
}

/// Every sample from 0 to @p duration, a frame apart, and the end.
std::vector<u32> Samples(u32 duration) {
    std::vector<u32> out;
    for (u32 t = 0; t < duration; t += kSampleMs)
        out.push_back(t);
    out.push_back(duration);
    return out;
}

/// A limb this far bent, as a share of its Upper-to-End line, says plainly where
/// its knee points: the poses a hinge is measured from.
constexpr f32 kPlainBend = 0.08f;
/// Below this the limb is straight: its knee's side of the line is no number
/// at all, and the stage's own swing reads none, so the hinge says it.
constexpr f32 kStraightBend = 1e-3f;

/// How far @p pose bends @p stage's limb, as a share of its Upper-to-End
/// line, and the direction its Lower stands off that line.
std::pair<f32, Vector3f> BendOf(const NodePose& pose, const wem::PoseStage& stage) {
    const Vector3f upper = OriginOf(pose.frame[stage.driven[0]]);
    const Vector3f lower = OriginOf(pose.frame[stage.driven[1]]);
    const Vector3f line = OriginOf(pose.frame[stage.driven[2]]) - upper;
    if (line.length() < 1e-6f)
        return {0.0f, Vector3f{0, 0, 0}};
    const Vector3f axis = line.normalized();
    const Vector3f across = (lower - upper) - axis * (lower - upper).dot(axis);
    return {across.length() / line.length(), across.length() > 1e-9f ? across.normalized() : Vector3f{0, 0, 0}};
}

/// The limb's bend axis in its Upper's frame, from the poses of @p shown where
/// it is plainly bent: what says where its knee points when it is straight. A
/// hinge's axis turns with the Upper, so a straight arm keeps the plane the
/// animation gives it. None when the clip never bends the limb plainly.
std::optional<Vector3f> HingeOf(const std::map<u32, NodePose>& shown, const wem::PoseStage& stage) {
    Vector3f sum{0, 0, 0};
    for (const auto& [t, pose] : shown) {
        if (BendOf(pose, stage).first < kPlainBend)
            continue;
        const Vector3f upper = OriginOf(pose.frame[stage.driven[0]]);
        const Vector3f lower = OriginOf(pose.frame[stage.driven[1]]);
        const Vector3f end = OriginOf(pose.frame[stage.driven[2]]);
        const Vector3f normal = ::whiteout::cross(lower - upper, end - lower);
        if (normal.length() > 1e-9f)
            sum = sum + TurnOf(pose.frame[stage.driven[0]]).inverse().rotate_vector(normal.normalized());
    }
    if (sum.length() < 1e-6f)
        return std::nullopt;
    return sum.normalized();
}

/// Where a pole stands for @p pose: beside the Lower, pushed out from the
/// Upper-to-End line by half the limb's length, toward its knee, which is the
/// side the stage swings it to. A straight limb's comes from @p hinge; with
/// none, a straight limb has no pole place.
std::optional<Vector3f> PolePlace(const NodePose& pose, const wem::PoseStage& stage,
                                  const std::optional<Vector3f>& hinge) {
    const Vector3f upper = OriginOf(pose.frame[stage.driven[0]]);
    const Vector3f lower = OriginOf(pose.frame[stage.driven[1]]);
    const Vector3f end = OriginOf(pose.frame[stage.driven[2]]);
    const Vector3f line = end - upper;
    if (line.length() < 1e-6f)
        return std::nullopt;
    const Vector3f axis = line.normalized();
    const auto [bend, knee] = BendOf(pose, stage);
    Vector3f toward = knee;
    if (bend < kStraightBend) {
        if (!hinge)
            return std::nullopt;
        // The knee's side of the line in the plane the hinge's axis spans.
        toward = ::whiteout::cross(axis, TurnOf(pose.frame[stage.driven[0]]).rotate_vector(*hinge));
    }
    if (toward.length() < 1e-6f)
        return std::nullopt;
    const f32 reach = (lower - upper).length() + (end - lower).length();
    return lower + toward.normalized() * (0.5f * reach);
}

/// @p node keyed at @p ms of @p clip so it stands at @p place, turned to
/// @p turn when there is one.
void KeyNodeAt(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms, const Vector3f& place,
               const std::optional<Quaternion>& turn) {
    const PoseTime when = At(clip, ms);
    NodePose now = PoseNodes(document, model, when);
    KeyStep(document, model, clip, node, when, now, place - OriginOf(now.frame[node]));
    if (!turn)
        return;
    now = PoseNodes(document, model, when);
    const Quaternion have = TurnOf(now.frame[node]);
    KeyTurn(document, model, clip, node, when, now,
            TurnAboutPoint((*turn * have.inverse()).normalized(), OriginOf(now.frame[node])));
}

/// @p stage's goal (and pole) keyed at @p ms where @p shown has the limb.
void KeyGoal(wem::Document& document, u32 model, u32 clip, const wem::PoseStage& stage, u32 ms,
             const NodePose& shown, const std::optional<Vector3f>& hinge) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const u32 end = stage.driven[2];
    const u32 goal = stage.targets[0];
    std::optional<Quaternion> turn;
    if (stage.orient)
        turn = wem::GoalRotationFromEnd(tree, goal, end, TurnOf(shown.frame[end]));
    KeyNodeAt(document, model, clip, goal, ms, OriginOf(shown.frame[end]), turn);
    const u32 pole = PoleOf(stage, tree);
    if (pole != wem::kInvalidNode)
        if (const std::optional<Vector3f> place = PolePlace(shown, stage, hinge))
            KeyNodeAt(document, model, clip, pole, ms, *place, std::nullopt);
}

/// @p stages' joints keyed at @p ms with the turns @p staged gives them, root
/// first, each measured from where the keys before it left it. The stages must
/// play nothing meanwhile.
void KeyLimbs(wem::Document& document, u32 model, u32 clip, std::span<const wem::PoseStage> stages, u32 ms,
              const NodePose& staged) {
    const PoseTime when = At(clip, ms);
    for (const wem::PoseStage& stage : stages)
        for (u32 j = 0; j < 3; ++j) {
            const u32 node = stage.driven[j];
            const NodePose now = PoseNodes(document, model, when);
            const Quaternion turn = TurnOf(staged.frame[node]) * TurnOf(now.frame[node]).inverse();
            KeyTurn(document, model, clip, node, when, now, TurnAboutPoint(turn.normalized(), OriginOf(now.frame[node])));
        }
}

/// How far a point a tenth of the bone's length off it moves when its frame
/// turns from @p a's to @p b's: a knee's or an elbow's turn as a distance, which
/// a straight limb swung about its own line shows where its joints' places do
/// not.
constexpr f32 kTurnProbe = 0.1f;
f32 TurnMiss(const Matrix44f& a, const Matrix44f& b, f32 bone) {
    const Quaternion d = (TurnOf(a).inverse() * TurnOf(b)).normalized();
    const f32 sine = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    const f32 angle = 2.0f * std::atan2(sine, std::abs(d.w));
    return 2.0f * kTurnProbe * bone * std::sin(0.5f * angle);
}

/// The farther of @p a's and @p b's End and Lower over @p stages: how far one
/// picture of the limbs is from another. The End's counts what it carries and
/// the Lower's the rest of the limb, since a foot turned off what the clip has
/// swings its toe though its own place holds (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md
/// R4). Each counts its turn too, for a limb that carries nothing off its line.
std::pair<f32, f32> Misses(const NodePose& a, const NodePose& b, std::span<const wem::PoseStage> stages,
                           std::span<const Carried> carried) {
    const auto apart = [&](u32 n) { return (OriginOf(a.frame[n]) - OriginOf(b.frame[n])).length(); };
    f32 end = 0.0f;
    f32 lower = 0.0f;
    for (usize i = 0; i < stages.size(); ++i) {
        const wem::PoseStage& stage = stages[i];
        const u32 l = stage.driven[1];
        const u32 e = stage.driven[2];
        const f32 bone = (OriginOf(b.frame[e]) - OriginOf(b.frame[l])).length();
        end = std::max(end, apart(e));
        if (stage.orient)
            end = std::max(end, TurnMiss(a.frame[e], b.frame[e], bone));
        lower = std::max({lower, apart(l), TurnMiss(a.frame[l], b.frame[l], bone)});
        for (const u32 n : carried[i].end)
            end = std::max(end, apart(n));
        for (const u32 n : carried[i].limb)
            lower = std::max(lower, apart(n));
    }
    return {end, lower};
}

/// One refinement pass over @p keyed: in each span between two of its times,
/// the sample whose @p miss is worst, past @p tolerance. Those times, to key.
template <class Miss>
std::vector<u32> WorstPerSpan(const std::set<u32>& keyed, std::span<const u32> samples, f32 tolerance,
                              const Miss& miss) {
    std::vector<u32> out;
    if (keyed.size() < 2)
        return out;
    auto from = keyed.begin();
    for (auto to = std::next(from); to != keyed.end(); from = to, ++to) {
        f32 worst = tolerance;
        u32 at = 0;
        bool found = false;
        for (const u32 t : samples)
            if (t > *from && t < *to)
                if (const f32 m = miss(t); m > worst) {
                    worst = m;
                    at = t;
                    found = true;
                }
        if (found)
            out.push_back(at);
    }
    return out;
}

/// What a fit or a bake leaves in @p clip, against @p wanted.
IkReport ReportOf(const wem::Document& document, u32 model, u32 clip, std::span<const u32> samples,
                  const std::map<u32, NodePose>& wanted, const Fitted& fitted, u32 keys) {
    IkReport report;
    report.clip = clip;
    report.keys = keys;
    for (const u32 t : samples) {
        const auto [end, lower] =
            Misses(PoseNodes(document, model, At(clip, t)), wanted.at(t), fitted.stages, fitted.carried);
        report.endMiss = std::max(report.endMiss, end);
        report.lowerMiss = std::max(report.lowerMiss, lower);
    }
    return report;
}

wem::TrackTarget WeightTarget(const wem::PoseStage& stage) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = stage.driven.front();
    target.channel = wem::Channel::StageWeight;
    target.sub = stage.id;
    return target;
}

bool Fittable(const wem::Document& document, u32 model, u32 clip) {
    return IsModelClip(document, model, clip) && !IsGlobalLoop(document.clips[clip]);
}

} // namespace

std::vector<u32> IkStagesOf(const wem::Document& document, u32 model, u32 node) {
    std::vector<u32> out;
    if (model >= document.models.size())
        return out;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    for (u32 s = 0; s < stages.size(); ++s) {
        const wem::PoseStage& stage = stages[s];
        if (stage.kind != wem::StageKind::LimbIk)
            continue;
        const bool driven = std::find(stage.driven.begin(), stage.driven.end(), node) != stage.driven.end();
        const bool read = std::find(stage.targets.begin(), stage.targets.end(), node) != stage.targets.end();
        if (driven || read)
            out.push_back(s);
    }
    return out;
}

f32 IkWeightAt(const wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms) {
    if (model >= document.models.size() || stage >= document.models[model].poseStages.size() ||
        !IsModelClip(document, model, clip))
        return 1.0f;
    const wem::Animator animator(document, model);
    wem::Mix mix;
    mix.plays.push_back(wem::Play{clip, static_cast<f32>(ms) / 1000.0f, 1.0f, false});
    mix.globals = false;
    wem::Pose pose;
    animator.evaluate(mix, pose);
    return wem::StageWeight(document.models[model], document.models[model].poseStages[stage], pose);
}

void KeyGoalAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const Vector3f& place,
               const Quaternion& endTurn) {
    const wem::PoseStage* found = LimbStage(document, model, stage);
    if (!found || !IsModelClip(document, model, clip))
        return;
    const wem::PoseStage copy = *found;
    std::optional<Quaternion> turn;
    if (copy.orient)
        turn = wem::GoalRotationFromEnd(document.models[model].nodes, copy.targets[0], copy.driven[2], endTurn);
    KeyNodeAt(document, model, clip, copy.targets[0], ms, place, turn);
}

AnimEdit FitIkGoals(wem::Document& document, u32 model, std::span<const u32> stages, std::span<const u32> clips,
                    const FitOptions& options, std::vector<IkReport>* report) {
    const Fitted fitted = FittedOf(document, model, stages);
    if (fitted.stages.empty())
        return {};
    // A goal keyed at a clip's ends may hold the other animations (CURVE §7.2).
    const AnimCapture capture = CaptureClips(document, model, ModelClips(document, model));
    const f32 tolerance = options.tolerance * RigHeight(document.models[model].nodes);
    for (const u32 clip : clips) {
        if (!Fittable(document, model, clip))
            continue;
        const u32 duration = ClipMs(document.clips[clip]);
        const std::vector<u32> samples = Samples(duration);
        // What the clip shows with the fitted stages off and every other one
        // on: read once, before any key is written.
        std::map<u32, NodePose> shown;
        {
            const StagesOff off(document, model, fitted.indices);
            for (const u32 t : samples)
                shown.emplace(t, PoseNodes(document, model, At(clip, t)));
        }
        const auto shownAt = [&](u32 t) -> const NodePose& {
            auto found = shown.find(t);
            if (found == shown.end()) {
                const StagesOff off(document, model, fitted.indices);
                found = shown.emplace(t, PoseNodes(document, model, At(clip, t))).first;
            }
            return found->second;
        };
        // Each limb's bend axis, for the poles of its straight moments.
        std::vector<std::optional<Vector3f>> hinges;
        for (const wem::PoseStage& stage : fitted.stages)
            hinges.push_back(HingeOf(shown, stage));
        // The seeds: both ends, and as the animation keys the limb.
        std::vector<std::set<u32>> keyed(fitted.stages.size());
        for (usize i = 0; i < fitted.stages.size(); ++i) {
            const wem::PoseStage& stage = fitted.stages[i];
            keyed[i] = {0, duration};
            if (options.keys == FitKeys::AsAnimation) {
                std::set<u32> more;
                const u32 limb[] = {stage.driven[0], stage.driven[1], stage.driven[2]};
                AddKeyTimesAbove(document, model, clip, limb, more);
                for (const u32 t : more)
                    if (t <= duration)
                        keyed[i].insert(t);
            }
            for (const u32 t : keyed[i])
                KeyGoal(document, model, clip, stage, t, shownAt(t), hinges[i]);
        }
        // Then a key wherever the stage still parts from the animation, at the
        // End or at the knee.
        for (u32 pass = 0; pass < kRefinePasses; ++pass) {
            std::map<u32, NodePose> played;
            for (const u32 t : samples)
                played.emplace(t, PoseNodes(document, model, At(clip, t)));
            bool added = false;
            for (usize i = 0; i < fitted.stages.size(); ++i) {
                const std::span<const wem::PoseStage> one(&fitted.stages[i], 1);
                const std::span<const Carried> its(&fitted.carried[i], 1);
                const std::vector<u32> worst = WorstPerSpan(keyed[i], samples, tolerance, [&](u32 t) {
                    const auto [end, lower] = Misses(played.at(t), shown.at(t), one, its);
                    return std::max(end, lower);
                });
                for (const u32 t : worst) {
                    KeyGoal(document, model, clip, fitted.stages[i], t, shownAt(t), hinges[i]);
                    keyed[i].insert(t);
                    added = true;
                }
            }
            if (!added)
                break;
        }
        if (report) {
            u32 keys = 0;
            for (const std::set<u32>& times : keyed)
                keys += static_cast<u32>(times.size());
            report->push_back(ReportOf(document, model, clip, samples, shown, fitted, keys));
        }
    }
    return DiffClips(document, model, capture);
}

AnimEdit BakeIkToBones(wem::Document& document, u32 model, std::span<const u32> stages,
                       std::span<const u32> clips, const FitOptions& options, std::vector<IkReport>* report) {
    const Fitted fitted = FittedOf(document, model, stages);
    if (fitted.stages.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, ModelClips(document, model));
    const f32 tolerance = options.tolerance * RigHeight(document.models[model].nodes);
    const wem::NodeTree& tree = document.models[model].nodes;
    for (const u32 clip : clips) {
        if (!Fittable(document, model, clip))
            continue;
        const u32 duration = ClipMs(document.clips[clip]);
        const std::vector<u32> samples = Samples(duration);
        // The seeds: the goal's and the pole's keys, and the limb's and every
        // joint's above it.
        std::set<u32> keyed{0, duration};
        for (const wem::PoseStage& stage : fitted.stages) {
            AddKeyTimes(document, model, clip, stage.targets[0], keyed);
            if (const u32 pole = PoleOf(stage, tree); pole != wem::kInvalidNode)
                AddKeyTimes(document, model, clip, pole, keyed);
            const u32 limb[] = {stage.driven[0], stage.driven[1], stage.driven[2]};
            AddKeyTimesAbove(document, model, clip, limb, keyed);
        }
        std::erase_if(keyed, [&](u32 t) { return t > duration; });
        // What the stages play, at every time a key may go: read once, first.
        std::map<u32, NodePose> staged;
        const auto stagedAt = [&](u32 t) -> const NodePose& {
            auto found = staged.find(t);
            if (found == staged.end())
                found = staged.emplace(t, PoseNodes(document, model, At(clip, t))).first;
            return found->second;
        };
        for (const u32 t : samples)
            stagedAt(t);
        for (const u32 t : keyed)
            stagedAt(t);
        // The weight to 0 through the clip, so the keys play; every other
        // animation goes on as it was.
        for (const wem::PoseStage& stage : fitted.stages) {
            const wem::TrackTarget target = WeightTarget(stage);
            const f32 off = 0.0f;
            SetTrackDefault(document, model, std::span<const u32>(&clip, 1), std::span<const wem::TrackTarget>(&target, 1),
                            wem::geom::AttrType::F32, Bytes(off), true);
        }
        for (const u32 t : keyed)
            KeyLimbs(document, model, clip, fitted.stages, t, staged.at(t));
        for (u32 pass = 0; pass < kRefinePasses; ++pass) {
            std::map<u32, NodePose> baked;
            for (const u32 t : samples)
                baked.emplace(t, PoseNodes(document, model, At(clip, t)));
            const std::vector<u32> worst = WorstPerSpan(keyed, samples, tolerance, [&](u32 t) {
                const auto [end, lower] = Misses(baked.at(t), staged.at(t), fitted.stages, fitted.carried);
                return std::max(end, lower);
            });
            for (const u32 t : worst) {
                KeyLimbs(document, model, clip, fitted.stages, t, staged.at(t));
                keyed.insert(t);
            }
            if (worst.empty())
                break;
        }
        if (report)
            report->push_back(
                ReportOf(document, model, clip, samples, staged, fitted, static_cast<u32>(keyed.size())));
    }
    return DiffClips(document, model, capture);
}

namespace {

/// `HingeOf` over @p clip as it plays with @p off's stages off: a snap's or a
/// switch's pole where the limb is straight at that time.
std::optional<Vector3f> ClipHinge(wem::Document& document, u32 model, u32 clip, const wem::PoseStage& stage,
                                  std::span<const u32> off) {
    std::map<u32, NodePose> shown;
    const StagesOff quiet(document, model, off);
    for (const u32 t : Samples(ClipMs(document.clips[clip])))
        shown.emplace(t, PoseNodes(document, model, At(clip, t)));
    return HingeOf(shown, stage);
}

} // namespace

AnimEdit SnapIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool toGoal) {
    const wem::PoseStage* found = LimbStage(document, model, stage);
    if (!found || !Fittable(document, model, clip))
        return {};
    const wem::PoseStage copy = *found;
    ms = std::min(ms, ClipMs(document.clips[clip]));
    const AnimCapture capture = CaptureClips(document, model, ModelClips(document, model));
    const u32 one[] = {stage};
    if (toGoal) {
        NodePose shown;
        {
            const StagesOff off(document, model, one);
            shown = PoseNodes(document, model, At(clip, ms));
        }
        KeyGoal(document, model, clip, copy, ms, shown, ClipHinge(document, model, clip, copy, one));
    } else {
        const NodePose staged = PoseNodes(document, model, At(clip, ms));
        const StagesOff off(document, model, one);
        KeyLimbs(document, model, clip, std::span<const wem::PoseStage>(&copy, 1), ms, staged);
    }
    return DiffClips(document, model, capture);
}

AnimEdit SwitchIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool on) {
    const wem::PoseStage* found = LimbStage(document, model, stage);
    if (!found || !Fittable(document, model, clip))
        return {};
    const wem::PoseStage copy = *found;
    ms = std::min(ms, ClipMs(document.clips[clip]));
    const f32 was = IkWeightAt(document, model, stage, clip, ms > 0 ? ms - 1 : 0);
    const AnimCapture capture = CaptureClips(document, model, ModelClips(document, model));
    const u32 one[] = {stage};
    if (on) {
        // The goal where the limb is, so IK takes it from there.
        NodePose shown;
        {
            const StagesOff off(document, model, one);
            shown = PoseNodes(document, model, At(clip, ms));
        }
        KeyGoal(document, model, clip, copy, ms, shown, ClipHinge(document, model, clip, copy, one));
    } else {
        // The limb keyed where IK has it, so the keys take it from there.
        const NodePose staged = PoseNodes(document, model, At(clip, ms));
        const StagesOff off(document, model, one);
        KeyLimbs(document, model, clip, std::span<const wem::PoseStage>(&copy, 1), ms, staged);
    }
    // The weight steps across one millisecond: the key before holds what it
    // was (A§5.3), the key at the time is the new value.
    const wem::TrackTarget target = WeightTarget(copy);
    const f32 now = on ? 1.0f : 0.0f;
    if (ms > 0)
        WriteTrackKey(document, model, clip, target, wem::geom::AttrType::F32, ms - 1, Bytes(was), Bytes(was));
    WriteTrackKey(document, model, clip, target, wem::geom::AttrType::F32, ms, Bytes(now), Bytes(was));
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit

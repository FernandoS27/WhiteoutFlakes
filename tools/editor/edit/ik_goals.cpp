#include "edit/ik_goals.h"

#include "edit/ik_curve.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/ik_kinds.h>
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

/// Stage @p index when a fit can work on it: an IK stage whose chain and goal
/// are nodes (EDIT_MODE_LIMB_IK_DESIGN.md §7).
const wem::PoseStage* IkStage(const wem::Document& document, u32 model, u32 index) {
    if (model >= document.models.size() || index >= document.models[model].poseStages.size())
        return nullptr;
    const wem::PoseStage& stage = document.models[model].poseStages[index];
    return wem::IkReady(document.models[model].nodes, stage) ? &stage : nullptr;
}

/// The chain's Lower: the joint before its End, or the End of a chain of one.
u32 LowerOf(const wem::PoseStage& stage) {
    return stage.driven[stage.driven.size() - (stage.driven.size() > 1 ? 2 : 1)];
}

/// Whether @p stage's chain plays under its solve (`IkTraits::keepsPose`).
bool KeepsPose(const wem::PoseStage& stage) {
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    return traits != nullptr && traits->keepsPose;
}

/// Whether @p stage's kind reads a pole: only then is a hinge worth measuring.
bool ReadsPole(const wem::PoseStage& stage) {
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    return traits != nullptr && traits->pole;
}

/// What a stage's chain carries besides its End and its joints: the nodes
/// under the End (a foot under Max's ankle dummy, a toe), and the others under
/// the top joint (a hock, what hangs off a shin). A turn the End's own place
/// hides moves them. And the twist bones its solve turns, which turn about
/// their own place.
struct Carried {
    std::vector<u32> end;
    std::vector<u32> limb;
    std::vector<u32> riders;
    /// What the End's turn is measured over where the turn is all the stage
    /// asks for (an Aim): the rig's height, so the probe stands a tenth of it
    /// out, about where a face is.
    f32 sight = 0.0f;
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
        if (const wem::PoseStage* stage = IkStage(document, model, index);
            stage && std::find(out.indices.begin(), out.indices.end(), index) == out.indices.end()) {
            out.indices.push_back(index);
            out.stages.push_back(*stage);
        }
    const wem::NodeTree& tree = document.models[model].nodes;
    for (const wem::PoseStage& stage : out.stages) {
        Carried& carried = out.carried.emplace_back();
        carried.riders = wem::IkRiders(tree, stage);
        const u32 top = stage.driven.front();
        const u32 end = stage.driven.back();
        if (const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind); traits && !traits->reaches)
            carried.sight = RigHeight(tree);
        for (u32 n = 0; n < tree.size(); ++n) {
            if (std::find(stage.driven.begin(), stage.driven.end(), n) != stage.driven.end() ||
                wem::IsAuthoringRole(tree.nodes[n].rig.role))
                continue;
            for (u32 up = tree.nodes[n].parent; up < tree.size(); up = tree.nodes[up].parent)
                if (up == end || up == top) {
                    (up == end ? carried.end : carried.limb).push_back(n);
                    break;
                }
        }
    }
    return out;
}

/// Holds @p stages' weight at @p value through @p clip for as long as it
/// lives: their weight tracks there taken out and their `restWeight` set, then
/// both put back. What IK plays at a time, whatever its weight there.
class WeightHeld {
public:
    WeightHeld(wem::Document& document, u32 model, std::span<const u32> stages, u32 clip, f32 value)
        : document_(document), model_(model), clip_(clip) {
        wem::Model& owner = document.models[model];
        for (const u32 s : stages) {
            wem::PoseStage& stage = owner.poseStages[s];
            rests_.emplace_back(s, stage.restWeight);
            stage.restWeight = value;
            const wem::AnimChannel* weight = wem::StageWeightChannel(owner, stage);
            if (!weight)
                continue;
            std::vector<wem::SubTrackContainer>& containers = document.clips[clip].containers;
            for (usize c = 0; c < containers.size(); ++c) {
                std::vector<wem::SubTrack>& tracks = containers[c].subTracks;
                for (usize k = tracks.size(); k-- > 0;)
                    if (tracks[k].channel == weight->id) {
                        taken_.push_back(Taken{c, k, std::move(tracks[k])});
                        tracks.erase(tracks.begin() + static_cast<std::ptrdiff_t>(k));
                    }
            }
        }
    }
    ~WeightHeld() {
        for (auto it = taken_.rbegin(); it != taken_.rend(); ++it) {
            std::vector<wem::SubTrack>& tracks = document_.clips[clip_].containers[it->container].subTracks;
            tracks.insert(tracks.begin() + static_cast<std::ptrdiff_t>(it->at), std::move(it->track));
        }
        for (const auto& [s, rest] : rests_)
            document_.models[model_].poseStages[s].restWeight = rest;
    }
    WeightHeld(const WeightHeld&) = delete;
    WeightHeld& operator=(const WeightHeld&) = delete;

private:
    struct Taken {
        usize container = 0;
        usize at = 0;
        wem::SubTrack track;
    };
    wem::Document& document_;
    u32 model_;
    u32 clip_;
    std::vector<std::pair<u32, f32>> rests_;
    std::vector<Taken> taken_;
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

/// Every sample from @p from to @p to, a frame apart on the clip's own grid,
/// and both ends.
std::vector<u32> Samples(u32 from, u32 to) {
    std::vector<u32> out{from};
    for (u32 t = (from / kSampleMs + 1) * kSampleMs; t < to; t += kSampleMs)
        out.push_back(t);
    if (to > from)
        out.push_back(to);
    return out;
}
std::vector<u32> Samples(u32 duration) {
    return Samples(0, duration);
}

/// The same, and every time @p nodes or a node above them is keyed in between:
/// a motion turns its corners there, and an animation on another grid (30 fps)
/// keys them all between two of the samples.
std::vector<u32> SamplesAndKeys(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes,
                                u32 from, u32 to) {
    const std::vector<u32> frames = Samples(from, to);
    std::set<u32> times(frames.begin(), frames.end());
    std::set<u32> keyed;
    AddKeyTimesAbove(document, model, clip, nodes, keyed);
    times.insert(keyed.lower_bound(from), keyed.upper_bound(to));
    return {times.begin(), times.end()};
}

/// A limb this far bent, as a share of its top-to-End line, says plainly where
/// its knee points: the poses a hinge is measured from.
constexpr f32 kPlainBend = 0.08f;

/// How far @p pose bends @p stage's chain: its inner joint farthest off the
/// top-to-End line, as a share of the line.
f32 BendOf(const NodePose& pose, const wem::PoseStage& stage) {
    const Vector3f top = OriginOf(pose.frame[stage.driven.front()]);
    const Vector3f line = OriginOf(pose.frame[stage.driven.back()]) - top;
    if (line.length() < 1e-6f)
        return 0.0f;
    const Vector3f axis = line.normalized();
    f32 most = 0.0f;
    for (usize i = 1; i + 1 < stage.driven.size(); ++i) {
        const Vector3f d = OriginOf(pose.frame[stage.driven[i]]) - top;
        most = std::max(most, (d - axis * d.dot(axis)).length());
    }
    return most / line.length();
}

/// The axis @p stage's chain bends about in @p pose, in its top joint's frame;
/// zero for a straight one.
Vector3f BendAxisIn(const NodePose& pose, const wem::PoseStage& stage) {
    Vector3f normal{0, 0, 0};
    for (usize i = 0; i + 2 < stage.driven.size(); ++i) {
        const Vector3f a = OriginOf(pose.frame[stage.driven[i]]);
        const Vector3f b = OriginOf(pose.frame[stage.driven[i + 1]]);
        const Vector3f c = OriginOf(pose.frame[stage.driven[i + 2]]);
        normal = normal + ::whiteout::cross(b - a, c - b);
    }
    if (normal.length() <= 1e-9f)
        return {0, 0, 0};
    return TurnOf(pose.frame[stage.driven.front()]).inverse().rotate_vector(normal.normalized());
}

/// Where a chain's knee points while it is all but straight, for its pole.
struct Hinge {
    /// The chain's bend axis in its top joint's frame, from the poses where it
    /// is plainly bent. A hinge's axis turns with the top joint, so a straight
    /// arm keeps the plane the animation gives it. None when the clip never
    /// bends it plainly.
    std::optional<Vector3f> axis;
    /// How far it bends at each sample, as a share of its line, negative
    /// against the axis.
    std::map<u32, f32> leans;
    /// The least lean that has a side. A stage that faces steadily bends a
    /// straight limb to its pole's side without turning it over, so a knee a
    /// degree past straight goes where it was; one that does not turns the limb
    /// about its line to get there, and no pole pulls it under 1 %
    /// (`PoleSwingWeight`).
    f32 sided = 0.01f;

    /// The axis at @p t, turned to the side the chain bends to there. Within
    /// `sided` that side is noise, and is read off the nearest samples past
    /// it: the one side where both agree, else the chain comes through
    /// straight there and its own lean says which side it is on by then.
    std::optional<Vector3f> at(u32 t) const {
        if (!axis || leans.empty())
            return axis;
        const auto next = leans.lower_bound(t);
        f32 before = 0.0f, after = 0.0f;
        for (auto it = next; it != leans.begin() && before == 0.0f;)
            if (--it; std::fabs(it->second) >= sided)
                before = it->second;
        for (auto it = next; it != leans.end() && after == 0.0f; ++it)
            if (std::fabs(it->second) >= sided)
                after = it->second;
        f32 side = before != 0.0f ? before : after;
        if (before * after < 0.0f) {
            side = next == leans.end() ? before : next->second;
            if (next != leans.end() && next->first > t && next != leans.begin()) {
                const auto prev = std::prev(next);
                side = std::lerp(prev->second, next->second,
                                 static_cast<f32>(t - prev->first) / static_cast<f32>(next->first - prev->first));
            }
        }
        return side < 0.0f ? *axis * -1.0f : *axis;
    }
};

/// @p stage's hinge over the poses of @p shown.
Hinge HingeOf(const std::map<u32, NodePose>& shown, const wem::PoseStage& stage) {
    Hinge out;
    if (stage.steadyFacing)
        out.sided = 0.001f;
    Vector3f sum{0, 0, 0};
    for (const auto& [t, pose] : shown)
        if (BendOf(pose, stage) >= kPlainBend)
            sum = sum + BendAxisIn(pose, stage);
    if (sum.length() < 1e-6f)
        return out;
    out.axis = sum.normalized();
    for (const auto& [t, pose] : shown)
        out.leans.emplace(t, std::copysign(BendOf(pose, stage), BendAxisIn(pose, stage).dot(*out.axis)));
    return out;
}

/// The IK stages that read @p node as their goal or pole.
std::vector<u32> ReadingStages(const wem::Document& document, u32 model, u32 node) {
    std::vector<u32> out;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    for (u32 s = 0; s < stages.size(); ++s)
        if (wem::IsIkStage(stages[s].kind) &&
            std::find(stages[s].targets.begin(), stages[s].targets.end(), node) != stages[s].targets.end())
            out.push_back(s);
    return out;
}

/// @p stage's controls keyed at @p ms where @p shown has the chain: its goal,
/// its pole, each control on the joint it holds.
void KeyGoal(wem::Document& document, u32 model, u32 clip, const wem::PoseStage& stage, u32 ms,
             const NodePose& shown, const Hinge& hinge) {
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::IkControls controls = wem::IkControlsFor(tree, shown.frame, stage, hinge.at(ms));
    if (!controls.goal)
        return;
    KeyControlAt(document, model, clip, stage.targets[0], ms, *controls.goal, controls.goalTurn);
    // A straight chain with no hinge has no pole place, and keeps its key.
    const u32 pole = wem::IkPoleOf(tree, stage);
    if (pole != wem::kInvalidNode && controls.pole)
        KeyControlAt(document, model, clip, pole, ms, *controls.pole, std::nullopt);
    const std::vector<u32> inner = wem::IkInnerOf(tree, stage);
    for (usize k = 0; k < inner.size() && k < controls.inner.size(); ++k)
        KeyControlAt(document, model, clip, inner[k], ms, controls.inner[k], std::nullopt);
}

/// The nodes @p stages write, parents before children: a twist bone a hand
/// rides is keyed before the hand.
std::vector<u32> WrittenInOrder(const wem::NodeTree& tree, std::span<const wem::PoseStage> stages) {
    std::vector<u32> out;
    for (const wem::PoseStage& stage : stages)
        for (const u32 node : wem::IkWrittenNodes(tree, stage))
            if (std::find(out.begin(), out.end(), node) == out.end())
                out.push_back(node);
    const auto depth = [&](u32 node) {
        u32 d = 0;
        for (u32 up = tree.nodes[node].parent; up < tree.size() && d <= tree.size(); up = tree.nodes[up].parent)
            ++d;
        return d;
    };
    std::stable_sort(out.begin(), out.end(), [&](u32 a, u32 b) { return depth(a) < depth(b); });
    return out;
}

/// @p node keyed at @p when so its frame turns as @p staged's does; one
/// turned so already keeps its keys unless @p pin keys it where it is. Under an
/// unevenly scaled parent an explicit rig's key falls short of the turn (as the
/// stages' turns do), so it is keyed again from where it landed until it reads
/// the staged turn.
void KeyTurnOnto(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
                 const NodePose& staged, bool pin) {
    const bool pivot = document.models[model].nodes.rig == wem::RigConvention::PivotRelative;
    for (int pass = 0; pass < (pivot ? 1 : 6); ++pass) {
        const NodePose now = PoseNodes(document, model, when);
        const Quaternion turn = (TurnOf(staged.frame[node]) * TurnOf(now.frame[node]).inverse()).normalized();
        if (!(pin && pass == 0) && std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z) < 5e-6f)
            return;
        KeyTurn(document, model, clip, node, when, now, TurnAboutPoint(turn, OriginOf(now.frame[node])));
    }
}

/// Whether one of @p stages may move @p node off where its bone's length puts
/// it: a node under the top of an IK chain that stretches, as `wem::WritesOf`
/// has it (EDIT_MODE_IK_SOLVERS_DESIGN.md §17, §19).
bool StretchedBy(const wem::NodeTree& tree, std::span<const wem::PoseStage> stages, u32 node) {
    return std::any_of(stages.begin(), stages.end(), [&](const wem::PoseStage& stage) {
        if (!wem::StretchesBones(stage) || stage.driven.empty() || node == stage.driven.front())
            return false;
        const std::vector<u32> written = wem::IkWrittenNodes(tree, stage);
        return std::find(written.begin(), written.end(), node) != written.end();
    });
}

/// @p node keyed at @p when so its origin stands where @p staged has it; one
/// there already keeps its keys unless @p pin keys it where it is.
void KeyPlaceOnto(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
                  const NodePose& staged, bool pin) {
    const NodePose now = PoseNodes(document, model, when);
    const Vector3f step = OriginOf(staged.frame[node]) - OriginOf(now.frame[node]);
    if (pin || step.length() > 1e-6f * std::max(1.0f, OriginOf(now.frame[node]).length()))
        KeyStep(document, model, clip, node, when, now, step);
}

/// Every node @p stages write (`IkWrittenNodes`: the chain and the twist
/// bones its solve turns) keyed at @p ms with the turn @p staged gives it,
/// parents first, each measured from where the keys before it left it; a
/// joint a chain stretched its place too. The stages must play nothing
/// meanwhile.
void KeyChain(wem::Document& document, u32 model, u32 clip, std::span<const wem::PoseStage> stages, u32 ms,
              const NodePose& staged) {
    const PoseTime when = At(clip, ms);
    for (const u32 node : WrittenInOrder(document.models[model].nodes, stages)) {
        if (StretchedBy(document.models[model].nodes, stages, node))
            KeyPlaceOnto(document, model, clip, node, when, staged, true);
        KeyTurnOnto(document, model, clip, node, when, staged, true);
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
/// the Lower's the rest of the chain, since a foot turned off what the clip has
/// swings its toe though its own place holds (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md
/// R4). Each counts its turn too, for a limb that carries nothing off its line,
/// and the Lower's each twist bone's.
std::pair<f32, f32> Misses(const NodePose& a, const NodePose& b, std::span<const wem::PoseStage> stages,
                           std::span<const Carried> carried) {
    const auto apart = [&](u32 n) { return (OriginOf(a.frame[n]) - OriginOf(b.frame[n])).length(); };
    f32 end = 0.0f;
    f32 lower = 0.0f;
    for (usize i = 0; i < stages.size(); ++i) {
        const wem::PoseStage& stage = stages[i];
        const u32 l = LowerOf(stage);
        const u32 e = stage.driven.back();
        const f32 bone = l != e ? (OriginOf(b.frame[e]) - OriginOf(b.frame[l])).length() : carried[i].sight;
        end = std::max(end, apart(e));
        // Where the goal turns the End, and where the End's own turn shows
        // under the solve; where it looks, when that is what the stage sets.
        if (carried[i].sight > 0.0f)
            end = std::max(end, TurnMiss(a.frame[e], b.frame[e], carried[i].sight));
        else if (stage.orient || KeepsPose(stage))
            end = std::max(end, TurnMiss(a.frame[e], b.frame[e], bone));
        lower = std::max({lower, apart(l), TurnMiss(a.frame[l], b.frame[l], bone)});
        for (usize j = 1; j + 1 < stage.driven.size(); ++j)
            lower = std::max(lower, apart(stage.driven[j]));
        for (const u32 n : carried[i].end)
            end = std::max(end, apart(n));
        for (const u32 n : carried[i].limb)
            lower = std::max(lower, apart(n));
        for (const u32 n : carried[i].riders)
            lower = std::max(lower, TurnMiss(a.frame[n], b.frame[n], bone));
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

/// The samples a key just added to @p keyed at @p t may move: those from the
/// second key before it to the second after, a curve's tangent reaching one
/// key past its own span.
void MarkStale(const std::set<u32>& keyed, u32 t, std::span<const u32> samples, std::set<u32>& stale) {
    auto low = keyed.find(t);
    auto high = low;
    for (int step = 0; step < 2; ++step) {
        if (low != keyed.begin())
            --low;
        if (std::next(high) != keyed.end())
            ++high;
    }
    for (const u32 s : samples)
        if (s >= *low && s <= *high)
            stale.insert(s);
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

/// `HingeOf` over @p clip as it plays with @p off's stages off: a snap's or a
/// switch's pole where the limb is straight at that time.
Hinge ClipHinge(wem::Document& document, u32 model, u32 clip, const wem::PoseStage& stage,
                std::span<const u32> off) {
    if (!ReadsPole(stage))
        return {};
    std::map<u32, NodePose> shown;
    const StagesOff quiet(document, model, off);
    for (const u32 t : Samples(ClipMs(document.clips[clip])))
        shown.emplace(t, PoseNodes(document, model, At(clip, t)));
    return HingeOf(shown, stage);
}

/// What a fit over part of a clip read and wrote.
struct FitPart {
    std::vector<u32> samples;
    std::map<u32, NodePose> shown;
    std::vector<std::set<u32>> keyed;
};

/// The fit of @p fitted's goals over [@p from, @p to] of @p clip (K3): keys at
/// both ends, as the animation keys the limb with `AsAnimation`, then wherever
/// IK still parts from the animation. The animation is read with the fitted
/// stages off and every other one on, IK with their weight held at 1.
FitPart FitWithin(wem::Document& document, u32 model, const Fitted& fitted, u32 clip, u32 from, u32 to,
                  const FitOptions& options, f32 tolerance) {
    FitPart part;
    std::vector<u32> limbs;
    for (const wem::PoseStage& stage : fitted.stages)
        limbs.insert(limbs.end(), stage.driven.begin(), stage.driven.end());
    part.samples = SamplesAndKeys(document, model, clip, limbs, from, to);
    // What the clip shows with the fitted stages off and every other one
    // on: read once, before any key is written.
    {
        const StagesOff off(document, model, fitted.indices);
        for (const u32 t : part.samples)
            part.shown.emplace(t, PoseNodes(document, model, At(clip, t)));
    }
    const auto shownAt = [&](u32 t) -> const NodePose& {
        auto found = part.shown.find(t);
        if (found == part.shown.end()) {
            const StagesOff off(document, model, fitted.indices);
            found = part.shown.emplace(t, PoseNodes(document, model, At(clip, t))).first;
        }
        return found->second;
    };
    // Each chain's hinge, for the poles of its straight moments: the part's
    // own, else the whole clip's.
    std::vector<Hinge> hinges;
    for (usize i = 0; i < fitted.stages.size(); ++i) {
        Hinge hinge = HingeOf(part.shown, fitted.stages[i]);
        if (!hinge.axis && (from > 0 || to < ClipMs(document.clips[clip])))
            hinge = ClipHinge(document, model, clip, fitted.stages[i], fitted.indices);
        hinges.push_back(std::move(hinge));
    }
    // The seeds: both ends, and as the animation keys the limb.
    part.keyed.assign(fitted.stages.size(), {});
    for (usize i = 0; i < fitted.stages.size(); ++i) {
        const wem::PoseStage& stage = fitted.stages[i];
        part.keyed[i] = {from, to};
        if (options.keys == FitKeys::AsAnimation) {
            std::set<u32> more;
            AddKeyTimesAbove(document, model, clip, stage.driven, more);
            for (const u32 t : more)
                if (t >= from && t <= to)
                    part.keyed[i].insert(t);
        }
        for (const u32 t : part.keyed[i])
            KeyGoal(document, model, clip, stage, t, shownAt(t), hinges[i]);
    }
    // Then a key wherever the stage still parts from the animation, at the
    // End or at the knee: the worst sample of each span between two keys, pass
    // after pass, until none parts. A pass poses again only what the keys of
    // the pass before may have moved, so a stretch that takes a key at every
    // sample costs its own length each time, not the clip's.
    std::map<u32, NodePose> played;
    std::set<u32> stale(part.samples.begin(), part.samples.end());
    // A curve or a rope is held to the nearest it comes to each sample (§14.3).
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<std::map<u32, std::vector<Vector3f>>> nearest(fitted.stages.size());
    for (usize pass = 0; pass <= part.samples.size() && !stale.empty(); ++pass) {
        {
            const WeightHeld full(document, model, fitted.indices, clip, 1.0f);
            for (const u32 t : stale)
                played.insert_or_assign(t, PoseNodes(document, model, At(clip, t)));
        }
        stale.clear();
        for (usize i = 0; i < fitted.stages.size(); ++i) {
            const std::span<const wem::PoseStage> one(&fitted.stages[i], 1);
            // No goal key changes a twist bone's share of the hand's twist.
            Carried carried = fitted.carried[i];
            carried.riders.clear();
            const std::span<const Carried> its(&carried, 1);
            const bool curve = HeldToNearest(fitted.stages[i]);
            const std::vector<u32> worst = WorstPerSpan(part.keyed[i], part.samples, tolerance, [&](u32 t) {
                if (curve) {
                    auto near = nearest[i].find(t);
                    if (near == nearest[i].end())
                        near = nearest[i].emplace(t, NearestChain(tree, part.shown.at(t).frame, fitted.stages[i])).first;
                    return CurveMiss(played.at(t).frame, part.shown.at(t).frame, fitted.stages[i], near->second);
                }
                const auto [end, lower] = Misses(played.at(t), part.shown.at(t), one, its);
                return std::max(end, lower);
            });
            for (const u32 t : worst) {
                KeyGoal(document, model, clip, fitted.stages[i], t, shownAt(t), hinges[i]);
                part.keyed[i].insert(t);
                MarkStale(part.keyed[i], t, part.samples, stale);
            }
        }
    }
    return part;
}

/// @p node's own keys of @p clip inside [@p from, @p to] (translation and
/// rotation).
std::vector<KeyRef> ControlKeys(const wem::Document& document, u32 model, u32 clip, u32 node, u32 from, u32 to) {
    std::vector<KeyRef> out;
    for (const u8 kind : {kTrsTranslation, kTrsRotation})
        if (const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind))
            for (const u32 t : KeyTimes(document, clip, channel->id))
                if (t >= from && t <= to)
                    out.push_back(KeyRef{channel->id, t});
    return out;
}

/// @p controls' keys of @p clip inside [@p from, @p to] gone, ahead of a fit
/// there: one left between two of the fit's would pull the goal aside where no
/// sample of it looks.
void ClearControls(wem::Document& document, u32 model, u32 clip, std::span<const u32> controls, u32 from, u32 to) {
    std::vector<KeyRef> stale;
    for (const u32 control : controls)
        for (const KeyRef& key : ControlKeys(document, model, clip, control, from, to))
            stale.push_back(key);
    if (!stale.empty())
        (void)EraseKeys(document, model, clip, stale);
}

/// Whether @p clip keys @p stage's weight anywhere.
bool KeysWeight(const wem::Document& document, u32 model, u32 clip, const wem::PoseStage& stage) {
    const wem::AnimChannel* weight = wem::StageWeightChannel(document.models[model], stage);
    return weight && !KeyTimes(document, clip, weight->id).empty();
}

} // namespace

std::vector<u32> IkStagesOf(const wem::Document& document, u32 model, u32 node) {
    std::vector<u32> out;
    if (model >= document.models.size())
        return out;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    for (u32 s = 0; s < stages.size(); ++s) {
        const wem::PoseStage& stage = stages[s];
        if (!wem::IsIkStage(stage.kind))
            continue;
        const bool driven = std::find(stage.driven.begin(), stage.driven.end(), node) != stage.driven.end();
        const bool read = std::find(stage.targets.begin(), stage.targets.end(), node) != stage.targets.end();
        if (driven || read)
            out.push_back(s);
    }
    return out;
}

f32 IkWeightAt(const wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms) {
    if (model >= document.models.size() || stage >= document.models[model].poseStages.size())
        return 1.0f;
    const wem::PoseStage& found = document.models[model].poseStages[stage];
    if (!IsModelClip(document, model, clip))
        return std::clamp(found.restWeight, 0.0f, 1.0f);
    const wem::Animator animator(document, model);
    wem::Mix mix;
    mix.plays.push_back(wem::Play{clip, static_cast<f32>(ms) / 1000.0f, 1.0f, false});
    mix.globals = false;
    wem::Pose pose;
    animator.evaluate(mix, pose);
    return wem::StageWeight(document.models[model], found, pose);
}

StagesOff::StagesOff(wem::Document& document, u32 model, std::span<const u32> stages)
    : document_(document), model_(model) {
    for (const u32 s : stages) {
        wem::PoseStage& stage = document.models[model].poseStages[s];
        kept_.emplace_back(s, stage.enabled);
        stage.enabled = false;
    }
}

StagesOff::~StagesOff() {
    for (const auto& [s, on] : kept_)
        document_.models[model_].poseStages[s].enabled = on;
}

NodePose PoseAtIkWeight(wem::Document& document, u32 model, u32 stage, const PoseTime& when, f32 weight) {
    if (!IkStage(document, model, stage) || !IsModelClip(document, model, when.clip))
        return PoseNodes(document, model, when);
    const u32 one[] = {stage};
    const WeightHeld held(document, model, one, when.clip, std::clamp(weight, 0.0f, 1.0f));
    return PoseNodes(document, model, when);
}

void KeyControlAt(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms,
                  const std::optional<Vector3f>& place, const std::optional<Quaternion>& turn) {
    // Read with the stages that read it off: where IK is off they stand it on
    // the limb whatever its keys say (EDIT_MODE_LIMB_IK_DESIGN.md §3.3), and a
    // key is a step from its own track.
    const PoseTime when = At(clip, ms);
    const std::vector<u32> readers = ReadingStages(document, model, node);
    const StagesOff off(document, model, readers);
    NodePose now = PoseNodes(document, model, when);
    if (place) {
        KeyStep(document, model, clip, node, when, now, *place - OriginOf(now.frame[node]));
        now = PoseNodes(document, model, when);
    }
    if (!turn)
        return;
    const Quaternion have = TurnOf(now.frame[node]);
    KeyTurn(document, model, clip, node, when, now,
            TurnAboutPoint((*turn * have.inverse()).normalized(), OriginOf(now.frame[node])));
}

void KeyIkChainAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const NodePose& staged) {
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || !IsModelClip(document, model, clip))
        return;
    const wem::PoseStage copy = *found;
    const PoseTime when = At(clip, ms);
    const std::span<const wem::PoseStage> one(&copy, 1);
    for (const u32 node : WrittenInOrder(document.models[model].nodes, one)) {
        if (StretchedBy(document.models[model].nodes, one, node))
            KeyPlaceOnto(document, model, clip, node, when, staged, false);
        KeyTurnOnto(document, model, clip, node, when, staged, false);
    }
}

void KeyIkControlsAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const NodePose& shown) {
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || !IsModelClip(document, model, clip))
        return;
    const wem::PoseStage copy = *found;
    KeyGoal(document, model, clip, copy, ms, shown, Hinge{});
}

void KeyGoalAt(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, const Vector3f& place,
               const Quaternion& endTurn) {
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || !IsModelClip(document, model, clip))
        return;
    const wem::PoseStage copy = *found;
    std::optional<Quaternion> turn;
    if (wem::IkGoalTurnsEnd(copy))
        turn = wem::GoalRotationFromEnd(document.models[model].nodes, copy.targets[0], copy.driven.back(), endTurn);
    KeyControlAt(document, model, clip, copy.targets[0], ms, place, turn);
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
        for (const wem::PoseStage& stage : fitted.stages)
            ClearControls(document, model, clip, wem::IkControlNodes(document.models[model].nodes, stage), 0, duration);
        const FitPart part = FitWithin(document, model, fitted, clip, 0, duration, options, tolerance);
        // IK on in each animation fitted where nothing there keys it yet
        // (EDIT_MODE_LIMB_IK_DESIGN.md §3.1): one key, which holds throughout.
        for (const wem::PoseStage& stage : fitted.stages)
            if (stage.restWeight < 1.0f && !KeysWeight(document, model, clip, stage)) {
                const f32 on = 1.0f;
                WriteTrackKey(document, model, clip, WeightTarget(stage), wem::geom::AttrType::F32, 0, Bytes(on),
                              Bytes(stage.restWeight));
            }
        if (report) {
            u32 keys = 0;
            for (const std::set<u32>& times : part.keyed)
                keys += static_cast<u32>(times.size());
            report->push_back(ReportOf(document, model, clip, part.samples, part.shown, fitted, keys));
        }
    }
    return DiffClips(document, model, capture);
}

namespace {
std::vector<f32> WeightsAt(const wem::Document& document, u32 model, const wem::PoseStage& stage, u32 clip,
                           std::span<const u32> times);
} // namespace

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
        // The seeds: the controls' keys, and the chain's and every joint's
        // above it.
        std::set<u32> keyed{0, duration};
        for (const wem::PoseStage& stage : fitted.stages) {
            for (const u32 control : wem::IkControlNodes(tree, stage))
                AddKeyTimes(document, model, clip, control, keyed);
            AddKeyTimesAbove(document, model, clip, stage.driven, keyed);
        }
        std::erase_if(keyed, [&](u32 t) { return t > duration; });
        // Only where IK is on (EDIT_MODE_LIMB_IK_DESIGN.md §5.4): a clip that
        // plays its own keys throughout keeps them, and so does each stretch
        // where the weight is 0, pinned at its edges.
        std::set<u32> times(samples.begin(), samples.end());
        times.insert(keyed.begin(), keyed.end());
        const std::vector<u32> all(times.begin(), times.end());
        std::vector<bool> on(all.size(), false);
        for (const wem::PoseStage& stage : fitted.stages) {
            const std::vector<f32> weight = WeightsAt(document, model, stage, clip, all);
            for (usize i = 0; i < all.size(); ++i)
                on[i] = on[i] || weight[i] > 0.0f;
        }
        if (std::find(on.begin(), on.end(), true) == on.end())
            continue;
        std::set<u32> seeds;
        for (usize i = 0; i < all.size(); ++i) {
            if (!on[i])
                continue;
            const bool first = i == 0 || !on[i - 1];
            const bool last = i + 1 == all.size() || !on[i + 1];
            if (first || last || keyed.contains(all[i]))
                seeds.insert(all[i]);
            if (first && i > 0)
                seeds.insert(all[i - 1]);
            if (last && i + 1 < all.size())
                seeds.insert(all[i + 1]);
        }
        keyed = std::move(seeds);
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
            KeyChain(document, model, clip, fitted.stages, t, staged.at(t));
        // Then wherever the keys still part from what the stages played, to
        // the end, as a fit refines.
        std::map<u32, NodePose> baked;
        std::set<u32> stale(samples.begin(), samples.end());
        for (usize pass = 0; pass <= samples.size() && !stale.empty(); ++pass) {
            for (const u32 t : stale)
                baked.insert_or_assign(t, PoseNodes(document, model, At(clip, t)));
            stale.clear();
            const std::vector<u32> worst = WorstPerSpan(keyed, samples, tolerance, [&](u32 t) {
                const auto [end, lower] = Misses(baked.at(t), staged.at(t), fitted.stages, fitted.carried);
                return std::max(end, lower);
            });
            for (const u32 t : worst) {
                KeyChain(document, model, clip, fitted.stages, t, staged.at(t));
                keyed.insert(t);
                MarkStale(keyed, t, samples, stale);
            }
        }
        if (report)
            report->push_back(
                ReportOf(document, model, clip, samples, staged, fitted, static_cast<u32>(keyed.size())));
    }
    return DiffClips(document, model, capture);
}

AnimEdit SnapIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool toGoal) {
    const wem::PoseStage* found = IkStage(document, model, stage);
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
        KeyChain(document, model, clip, std::span<const wem::PoseStage>(&copy, 1), ms, staged);
    }
    return DiffClips(document, model, capture);
}

namespace {

/// The run of @p times around @p at where @p weight is above 0, and the time
/// of 0 on each side of it, which a ramp starts or ends at; none when it is 0
/// at @p at.
std::optional<std::pair<usize, usize>> StretchAround(std::span<const u32> times, std::span<const f32> weight,
                                                     usize at) {
    if (weight[at] <= 0.0f)
        return std::nullopt;
    usize first = at;
    while (first > 0 && weight[first - 1] > 0.0f)
        --first;
    if (first > 0)
        --first;
    usize last = at;
    while (last + 1 < times.size() && weight[last + 1] > 0.0f)
        ++last;
    if (last + 1 < times.size())
        ++last;
    return std::pair{first, last};
}

/// @p stage's weight at each of @p times of @p clip.
std::vector<f32> WeightsAt(const wem::Document& document, u32 model, const wem::PoseStage& stage, u32 clip,
                           std::span<const u32> times) {
    const wem::Animator animator(document, model);
    std::vector<f32> out;
    out.reserve(times.size());
    for (const u32 t : times) {
        wem::Mix mix;
        mix.plays.push_back(wem::Play{clip, static_cast<f32>(t) / 1000.0f, 1.0f, false});
        mix.globals = false;
        wem::Pose pose;
        animator.evaluate(mix, pose);
        out.push_back(wem::StageWeight(document.models[model], stage, pose));
    }
    return out;
}

/// @p node's tracks of @p clip keyed at @p ms where they already play,
/// exactly: a time the curve keeps whatever is written past it.
void PinControl(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms) {
    const NodePose now = PoseNodes(document, model, At(clip, ms), {}, false);
    for (const u8 kind : {kTrsTranslation, kTrsRotation}) {
        const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind);
        if (!channel || KeyTimes(document, clip, channel->id).empty())
            continue;
        const std::vector<u8> value = kind == kTrsTranslation ? Bytes(now.t[node]) : Bytes(now.r[node]);
        WriteKey(document, model, clip, node, kind, ms, value, value, true);
    }
}

/// Every node @p stages write keyed at @p ms with the rotation it plays there
/// already: a key written after it reaches no earlier.
void PinChain(wem::Document& document, u32 model, u32 clip, std::span<const wem::PoseStage> stages, u32 ms) {
    const NodePose now = PoseNodes(document, model, At(clip, ms), {}, false);
    for (const u32 node : WrittenInOrder(document.models[model].nodes, stages)) {
        const std::vector<u8> value = Bytes(now.r[node]);
        WriteKey(document, model, clip, node, kTrsRotation, ms, value, value, true);
    }
}

} // namespace

AnimEdit SetIkWeight(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, f32 value, bool step,
                     bool match, IkReport* report) {
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || !Fittable(document, model, clip))
        return {};
    const wem::PoseStage copy = *found;
    const u32 duration = ClipMs(document.clips[clip]);
    ms = std::min(ms, duration);
    value = std::clamp(value, 0.0f, 1.0f);
    const u32 one[] = {stage};
    const Fitted fitted = FittedOf(document, model, one);
    const f32 tolerance = FitOptions{}.tolerance * RigHeight(document.models[model].nodes);
    const AnimCapture capture = CaptureClips(document, model, ModelClips(document, model));

    // P: what plays at the time before the edit.
    const NodePose shown = PoseNodes(document, model, At(clip, ms));
    // The weight before, on the clip's grid, its keys' times and the step's.
    const std::vector<u32> frames = Samples(duration);
    std::set<u32> grid(frames.begin(), frames.end());
    if (const wem::AnimChannel* weight = wem::StageWeightChannel(document.models[model], copy))
        for (const u32 t : KeyTimes(document, clip, weight->id))
            if (t <= duration)
                grid.insert(t);
    grid.insert(ms);
    if (ms > 0)
        grid.insert(ms - 1);
    const std::vector<u32> times(grid.begin(), grid.end());
    const std::vector<f32> before = WeightsAt(document, model, copy, clip, times);

    // The key: two for a step, the one before holding what it was (A§5.3).
    const wem::TrackTarget target = WeightTarget(copy);
    const f32 was = IkWeightAt(document, model, stage, clip, step && ms > 0 ? ms - 1 : ms);
    if (step && ms > 0)
        WriteTrackKey(document, model, clip, target, wem::geom::AttrType::F32, ms - 1, Bytes(was), Bytes(was));
    WriteTrackKey(document, model, clip, target, wem::geom::AttrType::F32, ms, Bytes(value), Bytes(was));
    if (!match)
        return DiffClips(document, model, capture);

    const std::vector<f32> after = WeightsAt(document, model, copy, clip, times);
    const usize at = static_cast<usize>(std::find(times.begin(), times.end(), ms) - times.begin());
    const std::vector<u32> controls = wem::IkControlNodes(document.models[model].nodes, copy);
    const Hinge hinge = ClipHinge(document, model, clip, copy, one);

    // Entering IK refits the goal wherever IK was off (§3.3): each run of the
    // stretch around the time where the weight was 0 before. A goal key left
    // there is a leftover nobody could see; the times either side where IK
    // stays on are kept as they play.
    if (const auto stretch = StretchAround(times, after, at)) {
        std::vector<std::pair<u32, u32>> parts;
        for (usize i = stretch->first; i <= stretch->second; ++i) {
            if (before[i] > 0.0f)
                continue;
            if (!parts.empty() && i > 0 && before[i - 1] <= 0.0f && parts.back().second == times[i - 1])
                parts.back().second = times[i];
            else
                parts.emplace_back(times[i], times[i]);
        }
        for (const auto& [from, to] : parts) {
            for (const u32 edge : {from > 0 ? from - 1 : from, to < duration ? to + 1 : to})
                if ((edge < from || edge > to) && IkWeightAt(document, model, stage, clip, edge) > 0.0f)
                    for (const u32 control : controls)
                        PinControl(document, model, clip, control, edge);
            ClearControls(document, model, clip, controls, from, to);
            FitWithin(document, model, fitted, clip, from, std::max(from, to), FitOptions{}, tolerance);
        }
    }

    // The side that does not show P is keyed to it at the time (§3.3).
    const auto ikMiss = [&] {
        const WeightHeld full(document, model, one, clip, 1.0f);
        const auto [end, lower] =
            Misses(PoseNodes(document, model, At(clip, ms)), shown, fitted.stages, fitted.carried);
        return std::max(end, lower);
    };
    const auto fkMiss = [&] {
        const StagesOff off(document, model, one);
        const auto [end, lower] =
            Misses(PoseNodes(document, model, At(clip, ms)), shown, fitted.stages, fitted.carried);
        return std::max(end, lower);
    };
    // A chain that plays under its solve shows its own keys wherever IK is
    // on, so the key this writes on it is held from reaching back into what
    // an instant switch leaves on: pinned a millisecond before, as the weight.
    const bool keeps = KeepsPose(copy);
    const auto keyChain = [&] {
        if (keeps && step && ms > 0 && was > 0.0f)
            PinChain(document, model, clip, fitted.stages, ms - 1);
        const StagesOff off(document, model, one);
        KeyChain(document, model, clip, fitted.stages, ms, shown);
    };
    if (!keeps) {
        if (value > 0.0f && ikMiss() > tolerance)
            KeyGoal(document, model, clip, copy, ms, shown, hinge);
        if (value < 1.0f && fkMiss() > tolerance)
            keyChain();
    } else {
        // Its keys first, so the controls then stand on a chain that has P;
        // and where IK alone is left to show P and its controls on their
        // joints do not, between them, the keys take P too.
        bool keyed = false;
        if (value < 1.0f && fkMiss() > tolerance) {
            keyChain();
            keyed = true;
        }
        if (value > 0.0f && ikMiss() > tolerance) {
            KeyGoal(document, model, clip, copy, ms, shown, hinge);
            if (!keyed && ikMiss() > tolerance)
                keyChain();
        }
    }
    if (report) {
        // Where the solver cannot show P (a twist bone the clip turns apart
        // from its share), the step lands and says how far it misses.
        const auto [end, lower] =
            Misses(PoseNodes(document, model, At(clip, ms)), shown, fitted.stages, fitted.carried);
        *report = IkReport{clip, end, lower, 0};
    }
    return DiffClips(document, model, capture);
}

AnimEdit SwitchIk(wem::Document& document, u32 model, u32 stage, u32 clip, u32 ms, bool on) {
    return SetIkWeight(document, model, stage, clip, ms, on ? 1.0f : 0.0f, true, true);
}

std::vector<u32> IkOnClips(const wem::Document& document, u32 model, u32 stage) {
    std::vector<u32> out;
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found)
        return out;
    for (const u32 clip : ModelClips(document, model)) {
        if (!Fittable(document, model, clip))
            continue;
        const std::vector<u32> samples = Samples(ClipMs(document.clips[clip]));
        const std::vector<f32> weight = WeightsAt(document, model, *found, clip, samples);
        if (std::any_of(weight.begin(), weight.end(), [](f32 w) { return w > 0.0f; }))
            out.push_back(clip);
    }
    return out;
}

bool RemoveIk(EditSession& session, u32 stage, const char* label, const FitOptions& options,
              std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (!IkStage(document, model, stage))
        return false;
    const std::vector<u32> controls = document.models[model].poseStages[stage].targets;
    session.BeginGroup(label);
    const std::vector<u32> clips = ModelClips(document, model);
    session.Commit(BakeIkToBones(document, model, std::span<const u32>(&stage, 1), clips, options, report));
    session.Commit(RemoveStage(document, model, stage));
    std::vector<u32> nodes;
    for (const u32 node : controls)
        if (node < document.models[model].nodes.size() &&
            wem::IsAuthoringRole(document.models[model].nodes.nodes[node].rig.role))
            nodes.push_back(node);
    if (!nodes.empty())
        session.Commit(RemoveNodes(document, model, nodes));
    session.EndGroup();
    return true;
}

bool UseIkSwitch(EditSession& session, u32 stage, const char* label) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || found->restWeight <= 0.0f)
        return false;
    const wem::PoseStage copy = *found;
    const wem::NodeTree& tree = document.models[model].nodes;
    // The animations that key a control and no weight: IK on there, as it was.
    std::vector<u32> keyed;
    for (const u32 clip : ModelClips(document, model)) {
        if (!Fittable(document, model, clip) || KeysWeight(document, model, clip, copy))
            continue;
        std::set<u32> times;
        for (const u32 control : wem::IkControlNodes(tree, copy))
            AddKeyTimes(document, model, clip, control, times);
        if (!times.empty())
            keyed.push_back(clip);
    }
    session.BeginGroup(label);
    wem::PoseStage changed = copy;
    changed.restWeight = 0.0f;
    session.Commit(SetStage(document, model, stage, changed));
    const AnimCapture capture = CaptureClips(document, model, keyed);
    const f32 on = 1.0f;
    const f32 off = 0.0f;
    for (const u32 clip : keyed)
        WriteTrackKey(document, model, clip, WeightTarget(copy), wem::geom::AttrType::F32, 0, Bytes(on), Bytes(off));
    session.Commit(DiffClips(document, model, capture));
    session.EndGroup();
    return true;
}

StageEdit FaceSteadily(wem::Document& document, u32 model, u32 stage, std::span<const u32> fitted) {
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || found->steadyFacing)
        return {};
    for (const u32 clip : IkOnClips(document, model, stage))
        if (std::find(fitted.begin(), fitted.end(), clip) == fitted.end())
            return {};
    wem::PoseStage value = *found;
    value.steadyFacing = true;
    return SetStage(document, model, stage, value);
}

std::optional<u32> AddIkFitted(EditSession& session, const IkSetup& setup, std::span<const u32> clips,
                               const char* goalName, const char* poleName, const char* label,
                               const FitOptions& options, std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    StageEdit added = AddIk(document, model, setup, goalName, poleName);
    if (added.empty())
        return std::nullopt;
    session.BeginGroup(label);
    session.Commit(std::move(added));
    // The new stage stands before the physics stages: found by its End.
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    u32 stage = 0;
    while (stage < stages.size() &&
           !(wem::IkTraitsOf(stages[stage].kind) && !stages[stage].driven.empty() &&
             stages[stage].driven.back() == setup.chain.back()))
        ++stage;
    if (stage < stages.size() && !clips.empty())
        session.Commit(FitIkGoals(document, model, std::span<const u32>(&stage, 1), clips, options, report));
    session.EndGroup();
    if (stage >= stages.size())
        return std::nullopt;
    return stage;
}

namespace {

/// @p stage made @p value with nothing moving wherever IK is on: what it plays
/// baked into the keys, @p value set, its controls made what its kind reads (a
/// pole added with @p poleName where it has none; with @p goalName, a control
/// for each joint of @p holds, `SetIkHolds`; those the kind no longer reads
/// that the editor made removed), its weight keys put back, its controls
/// placed and refitted. One undo step.
void Restage(EditSession& session, u32 stage, wem::PoseStage value, const char* poleName, const char* goalName,
             std::span<const u32> holds, const char* label, std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage was = document.models[model].poseStages[stage];
    const wem::IkTraits* traits = wem::IkTraitsOf(value.kind);
    const wem::IkTraits* had = wem::IkTraitsOf(was.kind);
    // The controls beside the goal stay where both kinds read them the same
    // way, a pole or the ones that hold joints; else those the editor made go.
    std::vector<u32> dropped;
    const bool kept = traits && had && ((traits->pole && had->pole) || (traits->maxInner > 0 && had->maxInner > 0));
    if (!kept && value.targets.size() > 1) {
        const wem::NodeTree& tree = document.models[model].nodes;
        for (usize k = 1; k < value.targets.size(); ++k)
            if (value.targets[k] < tree.size() && wem::IsAuthoringRole(tree.nodes[value.targets[k]].rig.role))
                dropped.push_back(value.targets[k]);
        value.targets.resize(1);
    }
    if (traits && traits->maxInner == 0)
        value.holds.clear();
    value.steadyFacing = true; // Every animation IK is on in is fitted again below.
    // A control that will hold another joint: its keys say where the old one
    // stood, in every animation. A curve's point holds none, so any change
    // here moves where every one of them stands.
    std::vector<u32> stale;
    if (kept && traits->maxInner > 0) {
        const wem::NodeTree& tree = document.models[model].nodes;
        const std::vector<u32> inner = wem::IkInnerOf(tree, was);
        const std::vector<u32> held = wem::IkHeldJoints(tree, was);
        const bool curve = !traits->holdsJoints || !had->holdsJoints;
        for (usize k = 0; k < inner.size() && k < holds.size(); ++k)
            if (curve || k >= held.size() || holds[k] >= value.driven.size() ||
                value.driven[holds[k]] != was.driven[held[k]])
                stale.push_back(inner[k]);
    }
    // The bake turns the weight off where it keys the chain: its keys, kept
    // to be put back.
    const std::vector<u32> clips = IkOnClips(document, model, stage);
    const wem::AnimChannel* weightChannel = wem::StageWeightChannel(document.models[model], was);
    const bool weighted = weightChannel != nullptr;
    const u32 weight = weighted ? weightChannel->id : 0;
    std::vector<std::vector<std::pair<usize, wem::SubTrack>>> weights;
    for (const u32 clip : clips) {
        std::vector<std::pair<usize, wem::SubTrack>>& kept = weights.emplace_back();
        for (usize c = 0; c < document.clips[clip].containers.size(); ++c)
            for (const wem::SubTrack& track : document.clips[clip].containers[c].subTracks)
                if (weighted && track.channel == weight)
                    kept.emplace_back(c, track);
    }
    const u32 one[] = {stage};
    session.BeginGroup(label);
    if (!clips.empty())
        session.Commit(BakeIkToBones(document, model, one, clips, FitOptions{}));
    if (!stale.empty()) {
        const std::vector<u32> every = ModelClips(document, model);
        const AnimCapture capture = CaptureClips(document, model, every);
        for (const u32 clip : every) {
            std::vector<KeyRef> keys;
            for (const u32 control : stale)
                for (const KeyRef& key : ControlKeys(document, model, clip, control, 0, ClipMs(document.clips[clip])))
                    keys.push_back(key);
            if (!keys.empty())
                (void)EraseKeys(document, model, clip, keys);
        }
        session.Commit(DiffClips(document, model, capture));
    }
    session.Commit(SetStage(document, model, stage, value));
    if (traits && traits->pole && poleName)
        session.Commit(AddIkPole(document, model, stage, poleName));
    if (traits && traits->maxInner > 0 && goalName)
        session.Commit(SetIkHolds(document, model, stage, holds, goalName, &dropped));
    if (!dropped.empty())
        session.Commit(RemoveNodes(document, model, dropped));
    NodeRestEdit placed;
    PlaceIkControls(document, model, stage, placed);
    if (!placed.empty())
        session.Commit(std::move(placed));
    if (!clips.empty()) {
        if (weighted) {
            const AnimCapture capture = CaptureClips(document, model, clips);
            for (usize i = 0; i < clips.size(); ++i) {
                std::vector<wem::SubTrackContainer>& containers = document.clips[clips[i]].containers;
                for (wem::SubTrackContainer& container : containers)
                    std::erase_if(container.subTracks, [&](const wem::SubTrack& track) { return track.channel == weight; });
                for (const auto& [c, track] : weights[i])
                    containers[std::min(c, containers.size() - 1)].subTracks.push_back(track);
            }
            session.Commit(DiffClips(document, model, capture));
        }
        session.Commit(FitIkGoals(document, model, one, clips, FitOptions{}, report));
    }
    session.EndGroup();
}

} // namespace

bool AddIkPoleFitted(EditSession& session, u32 stage, const char* poleName, const char* label) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found || !wem::IkTraitsOf(found->kind)->pole || !wem::IkReady(document.models[model].nodes, *found) ||
        wem::IkPoleOf(document.models[model].nodes, *found) != wem::kInvalidNode)
        return false;
    Restage(session, stage, *found, poleName, nullptr, {}, label, nullptr);
    return true;
}

bool SetIkChain(EditSession& session, u32 stage, u32 top, const char* goalName, const char* label,
                std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found)
        return false;
    const std::vector<u32> chain = IkChainFrom(document, model, stage, top);
    if (chain.empty() || chain == found->driven)
        return false;
    wem::PoseStage value = *found;
    value.driven = chain;
    // Each joint keeps its stiffness; one new to the chain takes its default.
    if (!found->jointStiffness.empty()) {
        const wem::NodeTree& tree = document.models[model].nodes;
        value.jointStiffness.clear();
        for (const u32 joint : chain) {
            const usize was = static_cast<usize>(std::find(found->driven.begin(), found->driven.end(), joint) -
                                                 found->driven.begin());
            value.jointStiffness.push_back(was < found->jointStiffness.size() ? found->jointStiffness[was]
                                           : tree.nodes[joint].rig.role == wem::RigRole::Hock ? 1.0f
                                                                                              : 0.0f);
        }
    }
    // A control that holds a joint keeps it where the new chain still has it
    // between its ends; else the controls are spread along the new chain.
    std::vector<u32> holds;
    if (const wem::IkTraits* traits = wem::IkTraitsOf(found->kind); traits && traits->maxInner > 0) {
        const wem::NodeTree& tree = document.models[model].nodes;
        const std::vector<u32> held = wem::IkHeldJoints(tree, *found);
        for (const u32 at : held) {
            const usize in = static_cast<usize>(std::find(chain.begin(), chain.end(), found->driven[at]) - chain.begin());
            if (in >= 1 && in + 1 < chain.size())
                holds.push_back(static_cast<u32>(in));
        }
        // A curve's controls hold no joint: as many as it has, or as the new
        // chain takes.
        const usize inner = traits->holdsJoints ? held.size() : wem::IkInnerOf(tree, *found).size();
        if (holds.size() != inner || !traits->holdsJoints)
            holds = wem::SpreadHolds(tree, chain, static_cast<u32>(std::min<usize>(inner, chain.size() - 2)));
    }
    Restage(session, stage, std::move(value), nullptr, goalName, holds, label, report);
    return true;
}

bool SetIkKind(EditSession& session, u32 stage, wem::StageKind kind, const char* poleName, const char* goalName,
               const char* label, std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage* found = IkStage(document, model, stage);
    // What an older file calls a chain held along its length is a Chain.
    if (kind == wem::StageKind::NChainIk)
        kind = wem::StageKind::ChainIk;
    const wem::IkTraits* traits = wem::IkTraitsOf(kind);
    // A kind that looks at its goal is no other way to reach one.
    if (!found || !traits || found->kind == kind || found->driven.size() < traits->minJoints ||
        found->driven.size() > traits->maxJoints || !traits->reaches || !wem::IkTraitsOf(found->kind)->reaches)
        return false;
    wem::PoseStage value = *found;
    value.kind = kind;
    std::vector<u32> holds;
    if (traits->maxInner > 0)
        holds = wem::SpreadHolds(document.models[model].nodes, value.driven,
                                 wem::IkControlCountFor(kind, static_cast<u32>(value.driven.size())) - 1u);
    Restage(session, stage, std::move(value), poleName, goalName, holds, label, report);
    return true;
}

bool SetIkControls(EditSession& session, u32 stage, std::span<const u32> holds, const char* goalName,
                   const char* label, std::vector<IkReport>* report) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PoseStage* found = IkStage(document, model, stage);
    if (!found)
        return false;
    const wem::IkTraits& traits = *wem::IkTraitsOf(found->kind);
    if (traits.maxInner == 0 || holds.size() < traits.minInner || holds.size() > traits.maxInner ||
        holds.size() + 2 > found->driven.size())
        return false;
    for (usize k = 0; k < holds.size(); ++k)
        if (holds[k] < 1 || holds[k] + 1 >= found->driven.size() || (k > 0 && holds[k] <= holds[k - 1]))
            return false;
    const wem::NodeTree& tree = document.models[model].nodes;
    const std::vector<u32> held = wem::IkHeldJoints(tree, *found);
    // A curve's controls hold no joint: only their count can change.
    if (traits.holdsJoints ? std::equal(held.begin(), held.end(), holds.begin(), holds.end()) && found->holds == held
                           : wem::IkInnerOf(tree, *found).size() == holds.size())
        return false;
    Restage(session, stage, *found, nullptr, goalName, holds, label, report);
    return true;
}

} // namespace whiteout::flakes::edit

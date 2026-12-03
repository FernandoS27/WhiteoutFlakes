#include "edit/ik_hold.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/ik_goals.h"

#include <whiteout/models/wem/anim/pose_stage.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

/// Where a hold is checked: a frame at 30 a second.
constexpr u32 kSampleMs = 33;
constexpr u32 kRefinePasses = 12;
constexpr f32 kDegrees = 57.2957795f;

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Quaternion TurnOf(const Matrix44f& m) {
    return wem::FromMatrix(m).rotation.normalized();
}

PoseTime At(u32 clip, u32 ms) {
    return PoseTime{clip, ms, static_cast<i32>(ms)};
}

f32 DegreesApart(const Quaternion& a, const Quaternion& b) {
    const Quaternion d = (a.conjugate() * b).normalized();
    const f32 sine = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return 2.0f * std::atan2(sine, std::abs(d.w)) * kDegrees;
}

Quaternion Slerp(Quaternion a, Quaternion b, f32 t) {
    if (a.dot(b) < 0.0f)
        b = Quaternion{-b.x, -b.y, -b.z, -b.w};
    const Quaternion turn = (a.conjugate() * b).normalized();
    const f32 sine = std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z);
    if (sine < 1e-7f)
        return a;
    const f32 angle = 2.0f * std::atan2(sine, turn.w);
    return (a * Quaternion::from_axis_angle(Vector3f{turn.x / sine, turn.y / sine, turn.z / sine}, angle * t))
        .normalized();
}

/// One End held: where and how it stands, and the stage whose goal holds it
/// instead of its bones, when one drives it.
struct Held {
    u32 end = wem::kInvalidNode;
    Vector3f place;
    Quaternion turn;
    u32 stage = wem::kInvalidIndex;
};

/// The stage driving @p end as a limb's End at a weight above 0 at @p ms.
u32 StageHolding(const wem::Document& document, u32 model, u32 clip, u32 end, u32 ms) {
    for (const u32 s : IkStagesOf(document, model, end)) {
        const wem::PoseStage& stage = document.models[model].poseStages[s];
        if (stage.enabled && stage.driven.size() >= 3 && stage.driven.back() == end &&
            IkWeightAt(document, model, s, clip, ms) > 0.0f)
            return s;
    }
    return wem::kInvalidIndex;
}

} // namespace

AnimEdit HoldEnds(wem::Document& document, u32 model, u32 clip, std::span<const u32> ends, u32 fromMs, u32 toMs,
                  const HoldOptions& options, HoldReport* report) {
    if (!IsModelClip(document, model, clip) || ends.empty())
        return {};
    const u32 duration = ClipMs(document.clips[clip]);
    u32 from = std::min(fromMs, duration);
    u32 to = std::min(toMs, duration);
    if (from > to)
        std::swap(from, to);
    const u32 anchor = options.anchorMs && *options.anchorMs >= from && *options.anchorMs <= to ? *options.anchorMs
                                                                                                 : from;
    const wem::NodeTree& tree = document.models[model].nodes;
    const f32 tolerance = options.tolerance * RigHeight(tree);
    HoldReport out;

    // The held places, and the animation's own over the range for the ease:
    // all read before anything is written.
    const NodePose atAnchor = PoseNodes(document, model, At(clip, anchor));
    std::vector<Held> held;
    for (const u32 end : ends) {
        if (end >= tree.size())
            continue;
        Held one;
        one.end = end;
        one.place = options.place.value_or(OriginOf(atAnchor.frame[end]));
        one.turn = options.turn.value_or(TurnOf(atAnchor.frame[end]));
        one.stage = StageHolding(document, model, clip, end, anchor);
        held.push_back(one);
    }
    if (held.empty())
        return {};
    std::vector<u32> samples;
    for (u32 t = from; t < to; t += kSampleMs)
        samples.push_back(t);
    samples.push_back(to);
    std::map<u32, NodePose> animation;
    const auto animationAt = [&](u32 t) -> const NodePose& {
        auto found = animation.find(t);
        if (found == animation.end())
            found = animation.emplace(t, PoseNodes(document, model, At(clip, t))).first;
        return found->second;
    };
    std::set<u32> keyed{from, to, anchor};
    for (const Held& one : held) {
        std::vector<u32> chain{one.end};
        for (u32 at = tree.nodes[one.end].parent, steps = 0; at < tree.size() && steps <= tree.size(); ++steps) {
            chain.push_back(at);
            at = tree.nodes[at].parent;
        }
        for (const u32 node : chain)
            for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
                if (const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind))
                    for (const u32 t : KeyTimes(document, clip, channel->id))
                        if (t > from && t < to)
                            keyed.insert(t);
        // A goal's own keys inside the range are written over too.
        if (one.stage != wem::kInvalidIndex) {
            const u32 goal = document.models[model].poseStages[one.stage].targets.front();
            for (const u8 kind : {kTrsTranslation, kTrsRotation})
                if (const wem::AnimChannel* channel = TrsChannel(document.models[model], goal, kind))
                    for (const u32 t : KeyTimes(document, clip, channel->id))
                        if (t > from && t < to)
                            keyed.insert(t);
        }
    }
    for (const u32 t : samples)
        animationAt(t);
    for (const u32 t : keyed)
        animationAt(t);

    // Where an End is asked to be at @p t: the held place, eased in from the
    // animation's own at each edge.
    const auto targetOf = [&](const Held& one, u32 t) {
        const f32 loose = options.easeMs == 0 ? 0.0f
                                              : std::max(BlendWeight(t, from, options.easeMs),
                                                         BlendWeight(t, to, options.easeMs));
        const NodePose& shown = animationAt(t);
        const Vector3f mine = OriginOf(shown.frame[one.end]);
        return std::pair{one.place + (mine - one.place) * loose, Slerp(one.turn, TurnOf(shown.frame[one.end]), loose)};
    };

    const AnimCapture capture = CaptureClips(document, model, [&] {
        std::vector<u32> clips;
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == model)
                clips.push_back(c);
        return clips;
    }());
    std::set<u32> unreachable;
    const auto solveAt = [&](u32 t) {
        const PoseTime when = At(clip, t);
        for (const Held& one : held) {
            const auto [place, turn] = targetOf(one, t);
            // Under IK the plan carries the stage's handle: the goal keyed
            // where the weight is above 0, the limb where it is below 1
            // (EDIT_MODE_LIMB_IK_DESIGN.md §4.2).
            const u32 single[] = {one.end};
            AutoIkDrag drag =
                PlanAutoIk(document, model, single, one.end, TransformTool::Move, options.chainLength, when, true);
            if (drag.action != AutoIkAction::Reach && drag.action != AutoIkAction::ChainReach) {
                if (std::find(out.refused.begin(), out.refused.end(), one.end) == out.refused.end())
                    out.refused.push_back(one.end);
                continue;
            }
            drag.endOrientation = turn;
            drag.pole = options.pole;
            const KeyDrag keys = BeginKeyDrag(document, model, clip);
            const Vector3f now = OriginOf(PoseNodes(document, model, when).frame[one.end]);
            bool reached = true;
            if (!ApplyAutoIk(document, model, keys, drag, Matrix44f::translation(place - now), 0, &reached)) {
                CancelKeyDrag(document, model, keys);
                unreachable.insert(t);
                continue;
            }
            if (!reached)
                unreachable.insert(t);
        }
    };
    for (const u32 t : keyed)
        solveAt(t);

    // Then a key wherever an End still drifts, but never where it cannot reach.
    for (u32 pass = 0; pass < kRefinePasses; ++pass) {
        std::map<u32, f32> drift;
        for (const u32 t : samples) {
            if (unreachable.count(t))
                continue;
            const NodePose now = PoseNodes(document, model, At(clip, t));
            f32 worst = 0.0f;
            for (const Held& one : held)
                worst = std::max(worst, (OriginOf(now.frame[one.end]) - targetOf(one, t).first).length());
            drift[t] = worst;
        }
        std::vector<u32> add;
        auto a = keyed.begin();
        for (auto b = std::next(a); b != keyed.end(); a = b, ++b) {
            f32 worst = tolerance;
            u32 at = 0;
            for (const auto& [t, d] : drift)
                if (t > *a && t < *b && d > worst) {
                    worst = d;
                    at = t;
                }
            if (worst > tolerance)
                add.push_back(at);
        }
        if (add.empty())
            break;
        for (const u32 t : add) {
            solveAt(t);
            keyed.insert(t);
        }
    }

    // What it left.
    for (const u32 t : samples) {
        const NodePose now = PoseNodes(document, model, At(clip, t));
        for (const Held& one : held) {
            const auto [place, turn] = targetOf(one, t);
            out.worstMove = std::max(out.worstMove, (OriginOf(now.frame[one.end]) - place).length());
            out.worstTurnDeg = std::max(out.worstTurnDeg, DegreesApart(TurnOf(now.frame[one.end]), turn));
        }
    }
    for (const u32 t : unreachable) {
        if (!out.outOfReach.empty() && t - out.outOfReach.back().second <= kSampleMs)
            out.outOfReach.back().second = t;
        else
            out.outOfReach.emplace_back(t, t);
    }
    out.keys = static_cast<u32>(keyed.size());
    if (report)
        *report = std::move(out);
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit

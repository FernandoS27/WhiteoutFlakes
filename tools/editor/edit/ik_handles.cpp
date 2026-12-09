#include "edit/ik_handles.h"

#include "edit/anim_clip_read.h"
#include "edit/ik_goals.h"

#include <whiteout/models/wem/anim/ik_kinds.h>

#include <algorithm>

namespace whiteout::flakes::edit {

bool SolvesOwnDrags(wem::StageKind kind) {
    const wem::IkTraits* traits = wem::IkTraitsOf(kind);
    return traits != nullptr && (traits->keepsPose || traits->maxInner > 0);
}

IkHandle IkHandleOf(const wem::Document& document, u32 model, u32 node, TransformTool tool, const PoseTime& when) {
    IkHandle out;
    if (model >= document.models.size() || !IsModelClip(document, model, when.clip) ||
        (tool != TransformTool::Move && tool != TransformTool::Rotate))
        return out;
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    if (node >= tree.size())
        return out;
    for (const u32 s : IkStagesOf(document, model, node)) {
        const wem::PoseStage& stage = owner.poseStages[s];
        if (!stage.enabled || !wem::IkReady(tree, stage))
            continue;
        const wem::IkTraits& traits = *wem::IkTraitsOf(stage.kind);
        const u32 end = stage.driven.back();
        const u32 goal = wem::IkGoalOf(tree, stage);
        const u32 pole = wem::IkPoleOf(tree, stage);
        // Only controls the editor made stand on the chain: a goal of your own
        // (a prop the hand holds) is dragged as itself, and the hand with it.
        const bool ownGoal = tree.nodes[goal].rig.role == wem::RigRole::Goal;
        const bool ownPole = pole == wem::kInvalidNode || tree.nodes[pole].rig.role == wem::RigRole::Pole;
        if (SolvesOwnDrags(stage.kind)) {
            // A chain that plays under its solve, or lies along a curve: the
            // control grabbed and the joint it holds, or stands nearest.
            if (!ownGoal)
                continue;
            IkPart part = IkPart::None;
            u32 control = goal;
            u32 held = end;
            if (!traits.reaches) {
                if (tool == TransformTool::Move && node == goal)
                    part = IkPart::Goal;
                else if (tool == TransformTool::Rotate && node == end)
                    part = IkPart::End;
            } else if (tool == TransformTool::Rotate) {
                if (node == end && wem::IkGoalTurnsEnd(stage))
                    part = IkPart::End;
            } else if (node == goal || node == end) {
                part = node == goal ? IkPart::Goal : IkPart::End;
            } else if (!traits.holdsJoints) {
                // A curve's point is grabbed as itself; a joint takes the
                // point nearest it along the chain, the goal for the tip's.
                const std::vector<u32> inner = wem::IkInnerOf(tree, stage);
                const usize points = inner.size() + 1;
                const usize bones = stage.driven.size() - 1;
                const usize at = static_cast<usize>(std::find(stage.driven.begin(), stage.driven.end(), node) -
                                                    stage.driven.begin());
                const usize own = static_cast<usize>(std::find(inner.begin(), inner.end(), node) - inner.begin());
                if (own < inner.size()) {
                    part = IkPart::Goal;
                    control = node;
                    held = stage.driven[std::clamp<usize>(((own + 1) * bones + points / 2) / points, 1, bones)];
                } else if (at >= 1 && at <= bones) {
                    const usize near = std::clamp<usize>((at * points + bones / 2) / bones, 1, points);
                    part = IkPart::Between;
                    control = near == points ? goal : inner[near - 1];
                    held = node;
                }
                if (part != IkPart::None && tree.nodes[control].rig.role != wem::RigRole::Goal)
                    part = IkPart::None;
            } else {
                const std::vector<u32> inner = wem::IkInnerOf(tree, stage);
                const std::vector<u32> holds = wem::IkHeldJoints(tree, stage);
                const usize at = static_cast<usize>(std::find(stage.driven.begin(), stage.driven.end(), node) -
                                                    stage.driven.begin());
                for (usize k = 0; k < inner.size() && k < holds.size() && part == IkPart::None; ++k) {
                    if (tree.nodes[inner[k]].rig.role != wem::RigRole::Goal)
                        continue;
                    const bool joint = at == holds[k];
                    // A joint between two: the next control toward the tip.
                    // A Rope shapes its whole chain, so any joint between
                    // its ends pulls its middle.
                    const bool before =
                        at >= 1 && (traits.keepsPose ? at < holds[k] : at + 1 < stage.driven.size());
                    if (node != inner[k] && !joint && !before)
                        continue;
                    part = node == inner[k] ? IkPart::Goal : joint ? IkPart::End : IkPart::Between;
                    control = inner[k];
                    held = stage.driven[holds[k]];
                }
                if (part == IkPart::None && at >= 1 && at < stage.driven.size())
                    part = IkPart::Between;
            }
            if (part == IkPart::None)
                continue;
            const f32 weight = IkWeightAt(document, model, s, when.clip, when.ms);
            // Rotate at weight 0 is the End's own key.
            if (tool == TransformTool::Rotate && weight <= 0.0f)
                continue;
            out.stage = s;
            out.part = part;
            out.weight = weight;
            out.end = end;
            out.goal = goal;
            out.control = control;
            out.held = held;
            out.keysControls = weight > 0.0f;
            out.keysBones = weight < 1.0f;
            // At weight 1 the one control; between, each is keyed on the pose
            // the drag leaves.
            if (weight >= 1.0f)
                out.controls = {control};
            else
                for (const u32 each : wem::IkControlNodes(tree, stage))
                    if (wem::IsAuthoringRole(tree.nodes[each].rig.role))
                        out.controls.push_back(each);
            return out;
        }
        const u32 lower = stage.driven[stage.driven.size() - 2];
        IkPart part = IkPart::None;
        if (tool == TransformTool::Move) {
            if (node == end && ownGoal)
                part = IkPart::End;
            else if (node == goal && ownGoal)
                part = IkPart::Goal;
            else if (node == lower && traits.planar && traits.pole && ownPole)
                part = IkPart::Lower;
            else if (node == pole && ownPole)
                part = IkPart::Pole;
        } else if (node == end && ownGoal && wem::IkGoalTurnsEnd(stage)) {
            part = IkPart::End;
        }
        if (part == IkPart::None)
            continue;
        const f32 weight = IkWeightAt(document, model, s, when.clip, when.ms);
        // Rotate at weight 0 is the End's own key, as it always was.
        if (tool == TransformTool::Rotate && weight <= 0.0f)
            continue;
        const bool knee = part == IkPart::Lower || part == IkPart::Pole;
        out.stage = s;
        out.part = part;
        out.weight = weight;
        out.end = end;
        out.goal = goal;
        out.pole = pole;
        out.control = goal;
        out.held = end;
        out.controls = {goal};
        if (pole != wem::kInvalidNode)
            out.controls.push_back(pole);
        out.keysControls = weight > 0.0f && (!knee || pole != wem::kInvalidNode);
        out.keysBones = weight < 1.0f || (knee && pole == wem::kInvalidNode);
        return out;
    }
    return out;
}

} // namespace whiteout::flakes::edit

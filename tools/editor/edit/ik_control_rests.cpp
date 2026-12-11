#include "edit/ik_control_rests.h"

#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/rigging/followers.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace whiteout::flakes::edit {

namespace {

Vector3f OriginOf(const Matrix44f& frame) {
    return Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
}

} // namespace

void PlaceControl(wem::NodeTree& tree, u32 control, const Vector3f& place, const Quaternion& turn) {
    wem::Node& node = tree.nodes[control];
    const wem::Transform parent = EffectiveParentBind(tree, control);
    if (tree.rig == wem::RigConvention::PivotRelative) {
        node.pivot = place;
        node.local.rotation = Quaternion{0, 0, 0, 1};
        node.local.translation = wem::TransformPoint(wem::Inverse(parent), place);
        return;
    }
    // Turned as the End is at rest, so a goal's rotation reads as the End's,
    // and not scaled as it is: a 3ds Max dummy's scale is no goal's.
    wem::Transform world;
    world.translation = place;
    world.rotation = turn.normalized();
    world.scale = Vector3f{1, 1, 1};
    node.local = wem::Compose(wem::Inverse(parent), world);
}

Vector3f PolePlace(const wem::NodeTree& tree, std::span<const Matrix44f> frames, const wem::PoseStage& stage) {
    if (const std::optional<Vector3f> pole = wem::IkControlsFor(tree, frames, stage).pole)
        return *pole;
    const u32 end = stage.driven.back();
    const Vector3f top = OriginOf(frames[stage.driven.front()]);
    const Vector3f knee = OriginOf(frames[stage.driven[stage.driven.size() - 2]]);
    const f32 reach = (knee - top).length() + (OriginOf(frames[end]) - knee).length();
    const bool leg = tree.nodes[end].rig.limb == wem::RigLimb::Leg;
    return knee + Vector3f{leg ? 1.0f : -1.0f, 0, 0} * (0.5f * reach);
}

namespace {

/// A control of @p stage's that the editor made, with where it rests with the
/// chain at @p frames (`wem::IkControlsFor`): the goal on the End, or out on
/// its line of sight, turned as the End rests in the tree; the pole off the
/// knee; a control that holds a joint on it; a curve's by the chain.
struct ControlRest {
    u32 node = wem::kInvalidNode;
    Vector3f place;
    Quaternion turn;
};

std::vector<ControlRest> ControlRestsOf(const wem::NodeTree& tree, std::span<const Matrix44f> frames,
                                        const wem::PoseStage& stage) {
    std::vector<ControlRest> out;
    if (!wem::IkReady(tree, stage) || frames.size() < tree.size())
        return out;
    const u32 end = stage.driven.back();
    const u32 goal = wem::IkGoalOf(tree, stage);
    const u32 pole = wem::IkPoleOf(tree, stage);
    const wem::IkControls at = wem::IkControlsFor(tree, frames, stage);
    const Quaternion turn = tree.worldBind(end).rotation.normalized();
    if (tree.nodes[goal].rig.role == wem::RigRole::Goal && at.goal)
        out.push_back(ControlRest{goal, *at.goal, turn});
    if (pole != wem::kInvalidNode && tree.nodes[pole].rig.role == wem::RigRole::Pole)
        out.push_back(ControlRest{pole, PolePlace(tree, frames, stage), turn});
    const std::vector<u32> inner = wem::IkInnerOf(tree, stage);
    const std::vector<u32> held = wem::IkHeldJoints(tree, stage);
    for (usize k = 0; k < inner.size() && k < at.inner.size(); ++k)
        if (tree.nodes[inner[k]].rig.role == wem::RigRole::Goal)
            out.push_back(ControlRest{
                inner[k], at.inner[k],
                k < held.size() ? tree.worldBind(stage.driven[held[k]]).rotation.normalized() : turn});
    return out;
}

/// @p stage's controls put where they rest with its chain at @p frames, those
/// not there already; their states join @p edit. Whether any moved.
bool PlaceControls(wem::NodeTree& tree, std::span<const Matrix44f> frames, const wem::PoseStage& stage,
                   NodeRestEdit& edit) {
    f32 length = 0.0f;
    for (usize j = 1; j < stage.driven.size(); ++j)
        length += (OriginOf(frames[stage.driven[j]]) - OriginOf(frames[stage.driven[j - 1]])).length();
    bool wrote = false;
    for (const ControlRest& rest : ControlRestsOf(tree, frames, stage)) {
        const wem::Transform was = tree.worldBind(rest.node);
        const bool turned = tree.rig != wem::RigConvention::PivotRelative &&
                            1.0f - std::abs(was.rotation.normalized().dot(rest.turn)) > 1e-7f;
        if ((OriginOf(frames[rest.node]) - rest.place).length() <= 1e-5f * std::max(length, 1.0f) && !turned)
            continue;
        // A control the edit moved already (with the figure's root) keeps
        // its state before and takes the one after.
        const usize in = static_cast<usize>(
            std::find_if(edit.before.begin(), edit.before.end(),
                         [&](const NodeRestState& state) { return state.node == rest.node; }) -
            edit.before.begin());
        const bool fresh = in == edit.before.size();
        if (fresh)
            edit.before.push_back(CaptureNodeRest(tree, rest.node));
        PlaceControl(tree, rest.node, rest.place, rest.turn);
        if (fresh)
            edit.after.push_back(CaptureNodeRest(tree, rest.node));
        else
            edit.after[in] = CaptureNodeRest(tree, rest.node);
        wrote = true;
    }
    return wrote;
}

} // namespace

u32 IkControlParent(const wem::NodeTree& tree) {
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].removed || tree.nodes[n].rig.role != wem::RigRole::Body)
            continue;
        u32 top = n;
        for (u32 up = tree.nodes[n].parent, steps = 0; up < tree.size() && up != top && steps < tree.size();
             up = tree.nodes[up].parent, ++steps)
            top = up;
        return top != n ? top : wem::kInvalidNode;
    }
    return wem::kInvalidNode;
}

bool IsIkControl(const wem::Model& owner, u32 node) {
    const wem::NodeTree& tree = owner.nodes;
    if (node >= tree.size() || !wem::IsAuthoringRole(tree.nodes[node].rig.role))
        return false;
    return std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& stage) {
        const std::vector<u32> controls = wem::IkControlNodes(tree, stage);
        return std::find(controls.begin(), controls.end(), node) != controls.end();
    });
}

void FollowIkControlRests(wem::Document& document, u32 model, NodeRestEdit& edit) {
    if (model >= document.models.size() || edit.empty())
        return;
    wem::Model& owner = document.models[model];
    wem::NodeTree& tree = owner.nodes;
    const auto same = [](const wem::Transform& a, const wem::Transform& b) {
        return a.translation == b.translation && a.rotation == b.rotation && a.scale == b.scale;
    };
    std::vector<bool> moved(tree.size(), false);
    bool any = false;
    for (usize i = 0; i < edit.before.size() && i < edit.after.size(); ++i) {
        const u32 node = edit.before[i].node;
        if (node < tree.size() &&
            (edit.before[i].pivot != edit.after[i].pivot || !same(edit.before[i].local, edit.after[i].local)))
            moved[node] = any = true;
    }
    if (!any)
        return;
    const std::vector<Matrix44f> frames = wem::RestFrames(tree);
    bool wrote = false;
    for (const wem::PoseStage& stage : owner.poseStages) {
        if (!wem::IkReady(tree, stage))
            continue;
        // A joint of the chain, or a node above it, moved.
        bool follows = false;
        for (u32 at = stage.driven.back(), steps = 0; at < tree.size() && steps <= tree.size() && !follows;
             at = tree.nodes[at].parent, ++steps)
            follows = moved[at];
        if (follows)
            wrote = PlaceControls(tree, frames, stage, edit) || wrote;
    }
    if (wrote)
        edit.drawsNothing = false;
}

void PlaceIkControls(wem::Document& document, u32 model, u32 index, NodeRestEdit& edit) {
    if (model >= document.models.size() || index >= document.models[model].poseStages.size())
        return;
    wem::Model& owner = document.models[model];
    if (PlaceControls(owner.nodes, wem::RestFrames(owner.nodes), owner.poseStages[index], edit))
        edit.drawsNothing = false;
}

void IkControlRestsAt(const wem::Model& owner, std::vector<wem::Transform>& rest) {
    const wem::NodeTree& tree = owner.nodes;
    if (rest.size() != tree.size())
        return;
    std::vector<Matrix44f> frames(rest.size());
    for (usize n = 0; n < rest.size(); ++n) {
        wem::Transform frame = rest[n];
        frame.scale = Vector3f{1, 1, 1};
        frames[n] = wem::ToMatrix(frame);
    }
    // A pivot rig rests unturned; an explicit one keeps the turn its bind has.
    const bool pivoted = tree.rig == wem::RigConvention::PivotRelative;
    for (const wem::PoseStage& stage : owner.poseStages)
        for (const ControlRest& control : ControlRestsOf(tree, frames, stage)) {
            rest[control.node].translation = control.place;
            if (pivoted)
                rest[control.node].rotation = Quaternion{0, 0, 0, 1};
        }
}

} // namespace whiteout::flakes::edit

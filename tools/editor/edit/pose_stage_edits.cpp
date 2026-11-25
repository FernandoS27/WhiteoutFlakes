#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <algorithm>
#include <span>
#include <string>

namespace whiteout::flakes::edit {

namespace {

bool ValidStage(const wem::Document& document, u32 model, u32 index) {
    return model < document.models.size() && index < document.models[model].poseStages.size();
}

/// Declares @p stage's weight channel on its first driven node: a stage runs
/// at full weight until something keys it.
void DeclareWeight(wem::Model& model, const wem::PoseStage& stage) {
    if (stage.driven.empty() || wem::StageWeightChannel(model, stage) != nullptr)
        return;
    wem::AnimChannel weight;
    weight.id = model.animChannels.nextFreeId();
    weight.target.kind = wem::TrackTarget::Kind::Node;
    weight.target.node = stage.driven.front();
    weight.target.channel = wem::Channel::StageWeight;
    weight.target.sub = stage.id;
    weight.valueType = wem::geom::AttrType::F32;
    model.animChannels.add(weight);
}

/// The ids of @p model's channels of stage @p id that @p which picks.
template <class Pick>
std::vector<u32> ChannelsOf(const wem::Model& model, u32 id, Pick which) {
    std::vector<u32> out;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsStageChannel(channel.target) && wem::StageOfSub(channel.target.sub) == id && which(channel.target))
            out.push_back(channel.id);
    return out;
}

/// @p channels gone from @p model, with their keys in every clip.
void EraseChannels(wem::Document& document, u32 model, const std::vector<u32>& channels) {
    const auto gone = [&](u32 id) { return std::find(channels.begin(), channels.end(), id) != channels.end(); };
    std::erase_if(document.models[model].animChannels.channels,
                  [&](const wem::AnimChannel& channel) { return gone(channel.id); });
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::SubTrackContainer& container : clip.containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& track) { return gone(track.channel); });
    }
}

u32 NextStageId(const wem::Model& model) {
    u32 next = 1;
    for (const wem::PoseStage& stage : model.poseStages)
        next = std::max(next, stage.id + 1);
    // Never reused, so a weight channel left keyed in a saved file cannot be
    // taken for a new stage's: past every weight's too.
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsStageChannel(channel.target))
            next = std::max(next, wem::StageOfSub(channel.target.sub) + 1);
    return next;
}

/// One past every source id @p stage has had: its sources' and every one a
/// channel of it names, so a source a sweep dropped with its keys left behind
/// never hands them to a new one.
u32 NextSourceId(const wem::Model& model, const wem::PoseStage& stage) {
    u32 next = 1;
    for (const wem::StageSource& source : stage.sources)
        next = std::max(next, source.id + 1);
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsStageChannel(channel.target) && wem::StageOfSub(channel.target.sub) == stage.id)
            next = std::max(next, wem::SourceOfSub(channel.target.sub) + 1);
    return next;
}

} // namespace

StageState CaptureStages(const wem::Document& document, u32 model, bool clips, bool nodes) {
    StageState state;
    if (model >= document.models.size())
        return state;
    state.stages = document.models[model].poseStages;
    state.channels = document.models[model].animChannels;
    state.keepsClips = clips;
    if (clips)
        state.clips = document.clips;
    state.keepsNodes = nodes;
    if (nodes)
        state.nodes = document.models[model].nodes;
    return state;
}

StageEdit FinishStages(const wem::Document& document, u32 model, StageState before) {
    StageEdit edit;
    edit.after = CaptureStages(document, model, before.keepsClips, before.keepsNodes);
    edit.changed = wem::ReflectBytes(edit.after.channels) != wem::ReflectBytes(before.channels) ||
                   edit.after.stages.size() != before.stages.size() || edit.after.keepsNodes;
    for (usize i = 0; !edit.changed && i < before.stages.size(); ++i)
        edit.changed = wem::ReflectBytes(before.stages[i]) != wem::ReflectBytes(edit.after.stages[i]);
    edit.before = std::move(before);
    return edit;
}

bool StageKindOffered(wem::ProfileId profile, wem::StageKind kind) {
    return !wem::IsGameStage(kind) ||
           (wem::Profile(profile).nativeStages & (1u << static_cast<u32>(kind))) != 0;
}

StageEdit AddStage(wem::Document& document, u32 model, wem::StageKind kind, std::vector<u32> driven,
                   std::vector<u32> nodes, const char* name) {
    if (model >= document.models.size() || driven.empty())
        return {};
    StageState before = CaptureStages(document, model, false);
    wem::Model& owner = document.models[model];
    wem::PoseStage stage;
    stage.id = NextStageId(owner);
    stage.name = std::string(name) + " " + std::to_string(stage.id);
    stage.kind = kind;
    stage.driven = std::move(driven);
    if (wem::IsConstraint(kind)) {
        // A Link's sources start off, as 3ds Max's: it carries the node from
        // the frame an animation keys one on.
        for (const u32 node : nodes)
            stage.sources.push_back(wem::StageSource{static_cast<u32>(stage.sources.size()) + 1, node,
                                                     kind != wem::StageKind::Link ? 1.0f : 0.0f});
        stage.driven.resize(1);
    } else {
        stage.targets = std::move(nodes);
    }
    // StarCraft II's own (EDIT_MODE_SC2_PROFILE_PLAN.md S7.3). A leg is the
    // chain from the first picked node down to the last, as IKJT names its root
    // and end; one picked node is the end, with the two joints above it. A
    // turret drives one node, free to aim until the form limits it.
    if (kind == wem::StageKind::Sc2LegIk) {
        const wem::NodeTree& tree = owner.nodes;
        const u32 end = stage.driven.back();
        const u32 root = stage.driven.size() > 1 ? stage.driven.front() : wem::kInvalidNode;
        if (end >= tree.size())
            return {};
        std::vector<u32> chain{end};
        for (u32 at = tree.nodes[end].parent;
             at < tree.size() && (root == wem::kInvalidNode ? chain.size() < 3 : chain.back() != root);
             at = tree.nodes[at].parent)
            chain.push_back(at);
        if (chain.size() < 2 || (root != wem::kInvalidNode && chain.back() != root))
            return {};
        std::reverse(chain.begin(), chain.end());
        stage.driven = std::move(chain);
        stage.legIk = wem::Sc2LegIkParams{};
    } else if (kind == wem::StageKind::Sc2Turret) {
        stage.driven.resize(1);
        wem::Sc2TurretParams turret;
        turret.yawLimited = 0;
        turret.pitchLimited = 0;
        stage.turret = turret;
    }
    if (kind == wem::StageKind::Ragdoll || kind == wem::StageKind::Cloth)
        stage.gravity = wem::DefaultGravity(wem::GameOf(document.defaultProfile));
    wem::CaptureStageOffset(document, model, stage);
    // Constraints and IK run before physics (§5.1): a new one goes ahead of
    // the first physics stage.
    auto at = owner.poseStages.end();
    if (!wem::IsPhysicsStage(kind))
        at = std::find_if(owner.poseStages.begin(), owner.poseStages.end(),
                          [](const wem::PoseStage& s) { return wem::IsPhysicsStage(s.kind); });
    // The game runs its own stages whole: no switch is there to weigh.
    if (!wem::IsGameStage(kind))
        DeclareWeight(owner, stage);
    owner.poseStages.insert(at, std::move(stage));
    return FinishStages(document, model, std::move(before));
}

StageEdit SetStage(wem::Document& document, u32 model, u32 index, const wem::PoseStage& value) {
    if (!ValidStage(document, model, index))
        return {};
    StageState before = CaptureStages(document, model, false);
    wem::Model& owner = document.models[model];
    wem::PoseStage& stage = owner.poseStages[index];
    const u32 id = stage.id;
    stage = value;
    stage.id = id;
    // The weight rides the first driven node.
    for (wem::AnimChannel& channel : owner.animChannels.channels)
        if (wem::IsStageWeight(channel.target) && channel.target.sub == id && !stage.driven.empty())
            channel.target.node = stage.driven.front();
    DeclareWeight(owner, stage);
    return FinishStages(document, model, std::move(before));
}

StageEdit CaptureOffset(wem::Document& document, u32 model, u32 index) {
    if (!ValidStage(document, model, index))
        return {};
    StageState before = CaptureStages(document, model, false);
    wem::CaptureStageOffset(document, model, document.models[model].poseStages[index]);
    return FinishStages(document, model, std::move(before));
}

StageEdit RemoveStage(wem::Document& document, u32 model, u32 index) {
    if (!ValidStage(document, model, index))
        return {};
    StageState before = CaptureStages(document, model, true);
    wem::Model& owner = document.models[model];
    EraseChannels(document, model,
                  ChannelsOf(owner, owner.poseStages[index].id, [](const wem::TrackTarget&) { return true; }));
    owner.poseStages.erase(owner.poseStages.begin() + index);
    return FinishStages(document, model, std::move(before));
}

StageEdit AddSource(wem::Document& document, u32 model, u32 index, u32 node) {
    if (!ValidStage(document, model, index))
        return {};
    const wem::PoseStage& stage = document.models[model].poseStages[index];
    const bool world = node == wem::kInvalidNode && stage.kind == wem::StageKind::Link;
    if (!wem::IsConstraint(stage.kind) || (!world && node >= document.models[model].nodes.size()) ||
        std::any_of(stage.sources.begin(), stage.sources.end(),
                    [&](const wem::StageSource& source) { return source.node == node; }))
        return {};
    StageState before = CaptureStages(document, model, false);
    const u32 id = NextSourceId(document.models[model], stage);
    // A Link's waits for a key or a tick.
    const bool on = stage.kind != wem::StageKind::Link;
    document.models[model].poseStages[index].sources.push_back(wem::StageSource{id, node, on ? 1.0f : 0.0f});
    return FinishStages(document, model, std::move(before));
}

StageEdit RemoveSource(wem::Document& document, u32 model, u32 index, u32 id) {
    if (!ValidStage(document, model, index))
        return {};
    wem::PoseStage& stage = document.models[model].poseStages[index];
    const auto found = std::find_if(stage.sources.begin(), stage.sources.end(),
                                    [&](const wem::StageSource& source) { return source.id == id; });
    if (found == stage.sources.end())
        return {};
    StageState before = CaptureStages(document, model, true);
    stage.sources.erase(found);
    // Its weight or Enabled goes with it, keys and all.
    EraseChannels(document, model, ChannelsOf(document.models[model], stage.id, [&](const wem::TrackTarget& target) {
                      return wem::SourceOfSub(target.sub) == id;
                  }));
    return FinishStages(document, model, std::move(before));
}

namespace {

/// Whether a limb stage drives @p end already.
bool LimbStaged(const wem::Model& owner, u32 end) {
    return std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& s) {
        return s.kind == wem::StageKind::LimbIk && std::find(s.driven.begin(), s.driven.end(), end) != s.driven.end();
    });
}

/// A control helper for @p end's limb: a free node the rig calls @p role, so
/// no exported file holds it (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2), set by
/// hand so Detect again leaves it, standing at @p place in the model's space.
u32 AddControl(wem::Model& owner, u32 end, wem::RigRole role, const std::string& name, const Vector3f& place) {
    const wem::Node& at = owner.nodes.nodes[end];
    wem::Node control;
    control.name = name;
    control.kind = wem::NodeKind::Helper;
    control.rig.role = role;
    control.rig.side = at.rig.side;
    control.rig.limb = at.rig.limb;
    control.rig.source = wem::RigSource::You;
    if (owner.nodes.rig == wem::RigConvention::PivotRelative) {
        control.pivot = place;
    } else {
        // Turned as the End is at rest, so a goal's rotation reads as the End's,
        // and not scaled as it is: a 3ds Max dummy's scale is no goal's.
        control.local = owner.nodes.worldBind(end);
        control.local.translation = place;
        control.local.rotation = control.local.rotation.normalized();
        control.local.scale = Vector3f{1, 1, 1};
    }
    return owner.nodes.add(control);
}

Vector3f RestPointOf(const wem::NodeTree& tree, u32 node) {
    return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[node].pivot : tree.worldBind(node).translation;
}

/// Every node's frame where nothing keys it, on a StarCraft II rig, whose
/// unkeyed bones play their BONE values rather than the bind; empty elsewhere.
std::vector<Matrix44f> UnkeyedFrames(const wem::Document& document, u32 model) {
    if (wem::GameOf(document.defaultProfile) != wem::Game::StarCraft ||
        document.models[model].nodes.rig != wem::RigConvention::ExplicitBind)
        return {};
    const wem::Animator animator(document, model);
    wem::Mix none;
    none.globals = false;
    wem::Pose pose;
    animator.evaluate(none, pose);
    return std::move(pose.frame);
}

/// @p goal resting where its End stands in @p unkeyed: a clip that keys
/// neither (one whose track sets leave the legs out) then plays them together.
/// Its `local` stays the End's bind, which the stage reads its turn against.
void DeclareGoalRest(wem::Model& owner, u32 goal, const Matrix44f& unkeyed) {
    const wem::Transform rest = wem::FromMatrix(unkeyed);
    const Vector3f place{unkeyed.data[3][0], unkeyed.data[3][1], unkeyed.data[3][2]};
    const Quaternion turn = rest.rotation.normalized();
    for (const wem::Channel which : {wem::Channel::Translation, wem::Channel::Rotation}) {
        wem::AnimChannel channel;
        channel.id = owner.animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = goal;
        channel.target.channel = which;
        const bool turned = which == wem::Channel::Rotation;
        channel.valueType = turned ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
        const u8* bytes = turned ? reinterpret_cast<const u8*>(&turn) : reinterpret_cast<const u8*>(&place);
        channel.initValue.assign(bytes, bytes + (turned ? sizeof(Quaternion) : sizeof(Vector3f)));
        owner.animChannels.add(channel);
    }
}

/// @p limb's stage, reading a new goal at its End and, with @p pole, a pole
/// beside its Lower: out the way the limb bends at rest (forward for a straight
/// leg, back for a straight arm) by half its length.
void AddLimbStage(wem::Model& owner, const wem::Limb& limb, bool pole, const char* goalName, const char* poleName,
                  std::span<const Matrix44f> unkeyed) {
    // A copy: adding a control may move the nodes.
    const std::string endName = owner.nodes.nodes[limb.end].name;
    std::vector<u32> targets{AddControl(owner, limb.end, wem::RigRole::Goal, endName + " " + goalName,
                                        RestPointOf(owner.nodes, limb.end))};
    if (limb.end < unkeyed.size())
        DeclareGoalRest(owner, targets.front(), unkeyed[limb.end]);
    if (pole) {
        const Vector3f upper = RestPointOf(owner.nodes, limb.upper);
        const Vector3f lower = RestPointOf(owner.nodes, limb.lower);
        const Vector3f end = RestPointOf(owner.nodes, limb.end);
        const Vector3f line = end - upper;
        const Vector3f axis = line.length() > 1e-6f ? line.normalized() : Vector3f{0, 0, -1};
        Vector3f across = (lower - upper) - axis * (lower - upper).dot(axis);
        if (across.length() < 1e-3f * line.length()) {
            const bool leg = owner.nodes.nodes[limb.end].rig.limb == wem::RigLimb::Leg;
            across = Vector3f{leg ? 1.0f : -1.0f, 0, 0};
        }
        const f32 reach = (lower - upper).length() + (end - lower).length();
        targets.push_back(AddControl(owner, limb.end, wem::RigRole::Pole, endName + " " + poleName,
                                     lower + across.normalized() * (0.5f * reach)));
    }
    wem::PoseStage stage;
    stage.id = NextStageId(owner);
    stage.name = endName;
    stage.kind = wem::StageKind::LimbIk;
    stage.driven = {limb.upper, limb.lower, limb.end};
    stage.targets = std::move(targets);
    // A goal made now turns the End too (EDIT_MODE_ANIMATION_NEXT_PLAN.md Q2).
    stage.orient = true;
    const auto at = std::find_if(owner.poseStages.begin(), owner.poseStages.end(),
                                 [](const wem::PoseStage& s) { return wem::IsPhysicsStage(s.kind); });
    DeclareWeight(owner, stage);
    owner.poseStages.insert(at, std::move(stage));
}

} // namespace

StageEdit AddIkFromRig(wem::Document& document, u32 model, const char* goalName) {
    if (model >= document.models.size())
        return {};
    StageState before = CaptureStages(document, model, false, true);
    const std::vector<Matrix44f> unkeyed = UnkeyedFrames(document, model);
    wem::Model& owner = document.models[model];
    const u32 count = owner.nodes.size();
    bool added = false;
    for (u32 end = 0; end < count; ++end) {
        if (owner.nodes.nodes[end].removed || owner.nodes.nodes[end].rig.role != wem::RigRole::End)
            continue;
        const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, end);
        if (!limb || limb->upper == wem::kInvalidNode || limb->lower == wem::kInvalidNode || LimbStaged(owner, end))
            continue;
        AddLimbStage(owner, *limb, false, goalName, "", unkeyed);
        added = true;
    }
    if (!added)
        return {};
    return FinishStages(document, model, std::move(before));
}

StageEdit AddIkForLimb(wem::Document& document, u32 model, u32 node, bool pole, const char* goalName,
                       const char* poleName) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return {};
    wem::Model& owner = document.models[model];
    const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, node);
    if (!limb || limb->upper == wem::kInvalidNode || limb->lower == wem::kInvalidNode ||
        LimbStaged(owner, limb->end))
        return {};
    StageState before = CaptureStages(document, model, false, true);
    AddLimbStage(owner, *limb, pole, goalName, poleName, UnkeyedFrames(document, model));
    return FinishStages(document, model, std::move(before));
}

} // namespace whiteout::flakes::edit

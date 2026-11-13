#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <algorithm>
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

StageEdit AddIkFromRig(wem::Document& document, u32 model, const char* goalName) {
    if (model >= document.models.size())
        return {};
    StageState before = CaptureStages(document, model, false, true);
    wem::Model& owner = document.models[model];
    const u32 count = owner.nodes.size();
    bool added = false;
    for (u32 end = 0; end < count; ++end) {
        if (owner.nodes.nodes[end].removed || owner.nodes.nodes[end].rig.role != wem::RigRole::End)
            continue;
        const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, end);
        if (!limb || limb->upper == wem::kInvalidNode || limb->lower == wem::kInvalidNode)
            continue;
        const bool staged = std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& s) {
            return s.kind == wem::StageKind::LimbIk && std::find(s.driven.begin(), s.driven.end(), end) != s.driven.end();
        });
        if (staged)
            continue;
        // The goal: a free helper standing on the end, keyed like any other.
        wem::Node goal;
        goal.name = owner.nodes.nodes[end].name + " " + goalName;
        goal.kind = wem::NodeKind::Helper;
        goal.pivot = owner.nodes.nodes[end].pivot;
        goal.local = owner.nodes.worldBind(end);
        if (owner.nodes.rig == wem::RigConvention::PivotRelative)
            goal.local = wem::Transform{};
        const u32 helper = owner.nodes.add(goal);

        wem::PoseStage stage;
        stage.id = NextStageId(owner);
        stage.name = owner.nodes.nodes[end].name;
        stage.kind = wem::StageKind::LimbIk;
        stage.driven = {limb->upper, limb->lower, end};
        stage.targets = {helper};
        const auto at = std::find_if(owner.poseStages.begin(), owner.poseStages.end(),
                                     [](const wem::PoseStage& s) { return wem::IsPhysicsStage(s.kind); });
        DeclareWeight(owner, stage);
        owner.poseStages.insert(at, std::move(stage));
        added = true;
    }
    if (!added)
        return {};
    return FinishStages(document, model, std::move(before));
}

} // namespace whiteout::flakes::edit

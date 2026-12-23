#include "edit/scene_edits.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/skinning/reduce.h>

#include <algorithm>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

/// The flags of a step from @p before to @p after.
void NoteAdded(SceneImageEdit& edit) {
    const wem::Document& before = *edit.before;
    const wem::Document& after = *edit.after;
    if (edit.model >= before.models.size() || edit.model >= after.models.size())
        return;
    const wem::Model& was = before.models[edit.model];
    const wem::Model& is = after.models[edit.model];
    edit.addsNodes = is.nodes.size() != was.nodes.size();
    edit.addsMeshes = is.meshes.size() != was.meshes.size();
    edit.addsMaterials =
        is.materialSlots.size() != was.materialSlots.size() || after.textures.size() != before.textures.size();
    edit.addsClips = after.clips.size() != before.clips.size();
}

/// Whether @p clip keys a channel of one of @p nodes.
bool KeysAny(const wem::Clip& clip, const wem::AnimChannelTable& channels, const std::vector<u8>& member) {
    for (const wem::SubTrackContainer& container : clip.containers)
        for (const wem::SubTrack& track : container.subTracks) {
            const wem::AnimChannel* channel = channels.find(track.channel);
            if (channel && channel->target.kind == wem::TrackTarget::Kind::Node &&
                channel->target.node < member.size() && member[channel->target.node] != 0)
                return true;
        }
    return false;
}

} // namespace

SceneImageEdit RescaleSceneEdit(wem::Document& document, u32 model, f32 factor, wem::SceneRescaleResult* result) {
    SceneImageEdit edit;
    if (!(factor > 0.0f) || factor == 1.0f)
        return edit;
    auto before = std::make_shared<const wem::Document>(document);
    wem::SceneRescaleResult rescaled = wem::RescaleScene(document, factor);
    if (result)
        *result = rescaled;
    if (!rescaled.rescale.ok) {
        document = *before;
        return edit;
    }
    edit.model = model;
    edit.before = std::move(before);
    edit.after = std::make_shared<const wem::Document>(document);
    NoteAdded(edit);
    return edit;
}

SceneImageEdit ReduceBonesEdit(wem::Document& document, u32 model, const wem::skinning::BoneReducePlan& plan) {
    SceneImageEdit edit;
    if (model >= document.models.size() || plan.dropped.empty())
        return edit;
    auto before = std::make_shared<const wem::Document>(document);
    if (!wem::skinning::ApplyBoneReduction(document, model, plan))
        return edit;
    edit.model = model;
    edit.renumbersNodes = true;
    edit.before = std::move(before);
    edit.after = std::make_shared<const wem::Document>(document);
    return edit;
}

SceneImageEdit MergeSceneEdit(wem::Document& document, u32 model, wem::Document donor, u32 from,
                              const wem::MergeOptions& options, wem::MergeResult* result) {
    SceneImageEdit edit;
    auto before = std::make_shared<const wem::Document>(document);
    wem::MergeResult merged = wem::MergeModel(document, model, std::move(donor), from, options);
    if (result)
        *result = merged;
    if (!merged.ok) {
        // A refusal past the append left the document half-written.
        document = *before;
        return edit;
    }
    edit.model = model;
    edit.before = std::move(before);
    edit.after = std::make_shared<const wem::Document>(document);
    NoteAdded(edit);
    return edit;
}

ScenePlaceEdit BeginPlacementCapture(const wem::Document& document, u32 model, const std::vector<u32>& nodes) {
    ScenePlaceEdit edit;
    std::vector<u8> member(document.models[model].nodes.size(), 0);
    for (const u32 n : nodes)
        member[n] = 1;

    edit.model = model;
    const wem::Model& before = document.models[model];
    for (const u32 n : nodes)
        edit.nodesBefore.emplace_back(n, before.nodes.nodes[n]);
    std::vector<u32> meshes = MeshesRiding(before, nodes);
    // An `.m3` section's bounds name their bone and take the group's scale.
    for (u32 m = 0; m < before.meshes.size(); ++m)
        for (const wem::native::M3MeshSection& bounds : before.meshes[m].sc2Bounds)
            if (bounds.nodeIndex < member.size() && member[bounds.nodeIndex] != 0 &&
                std::find(meshes.begin(), meshes.end(), m) == meshes.end())
                meshes.push_back(m);
    for (const u32 m : meshes)
        edit.meshes.push_back({m, std::make_shared<const wem::Mesh>(before.meshes[m]), nullptr});
    if (before.nodes.rig == wem::RigConvention::ExplicitBind) {
        edit.records = true;
        edit.stagesBefore = before.poseStages;
        edit.physicsBefore = before.physics;
    }
    edit.channelsBefore = before.animChannels;
    edit.clipCount = static_cast<u32>(document.clips.size());
    // The clips the placement can write: those keying the group, the frame
    // loop, and — once an animation keys the group — every animation, where a
    // turned frame may need a key of its own.
    bool animated = false;
    for (const wem::Clip& clip : document.clips)
        animated = animated || (clip.model == model && !wem::IsGlobalLoop(clip) &&
                                KeysAny(clip, before.animChannels, member));
    std::vector<u32> touched;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        const bool loop = wem::IsGlobalLoop(clip);
        // An `.m3` event's frame is its bone's, and takes the group's scale.
        const bool events = edit.records && std::any_of(clip.events.begin(), clip.events.end(), [&](const auto& e) {
                                return e.node < member.size() && member[e.node] != 0;
                            });
        if ((animated && !loop) || (loop && clip.name == wem::kFrameLoopName) ||
            KeysAny(clip, before.animChannels, member) || events)
            touched.push_back(c);
    }
    for (const u32 c : touched)
        edit.clipsBefore.emplace_back(c, document.clips[c]);
    return edit;
}

void EndPlacementCapture(ScenePlaceEdit& edit, const wem::Document& document) {
    const wem::Model& after = document.models[edit.model];
    for (const auto& [n, node] : edit.nodesBefore)
        edit.nodesAfter.emplace_back(n, after.nodes.nodes[n]);
    for (MeshGeometryEdit::Change& change : edit.meshes)
        change.after = std::make_shared<const wem::Mesh>(after.meshes[change.mesh]);
    edit.channelsAfter = after.animChannels;
    if (edit.records) {
        edit.stagesAfter = after.poseStages;
        edit.physicsAfter = after.physics;
    }
    for (const auto& [c, clip] : edit.clipsBefore)
        edit.clipsAfter.emplace_back(c, document.clips[c]);
    edit.appended.assign(document.clips.begin() + edit.clipCount, document.clips.end());
}

ScenePlaceEdit PlaceGroupEdit(wem::Document& document, u32 model, u32 root, const wem::Placement& placement,
                              wem::PlaceResult* result) {
    if (model >= document.models.size() || root >= document.models[model].nodes.size() || !placement.moves())
        return {};
    const u32 roots[] = {root};
    ScenePlaceEdit edit = BeginPlacementCapture(document, model, wem::SubtreeNodes(document.models[model].nodes, roots));
    wem::PlaceResult placed = wem::PlaceNodes(document, model, roots, placement);
    if (result)
        *result = placed;
    if (!placed.ok || placed.nodesPlaced == 0) {
        Undo(document, edit, model);
        return {};
    }
    EndPlacementCapture(edit, document);
    return edit;
}

SceneGroup FindGroup(const wem::Model& model, const std::string& name) {
    SceneGroup group;
    if (name.empty())
        return group;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        if (!model.nodes.nodes[n].removed && model.nodes.nodes[n].name == name) {
            group.root = n;
            break;
        }
    }
    if (group.root == wem::kInvalidNode)
        return group;
    const u32 roots[] = {group.root};
    group.nodes = wem::SubtreeNodes(model.nodes, roots);
    group.meshes = MeshesRiding(model, group.nodes);
    return group;
}

bool GroupPlacesAnything(const wem::Model& model, const SceneGroup& group) {
    if (!group.meshes.empty())
        return true;
    return std::any_of(group.nodes.begin(), group.nodes.end(), [&](u32 n) {
        const wem::NodeKind kind = model.nodes.nodes[n].kind;
        return kind != wem::NodeKind::Bone && kind != wem::NodeKind::Helper && kind != wem::NodeKind::Attachment;
    });
}

const std::vector<SceneGroup>& SceneGroupCache::Of(const wem::Model& model, u64 session, u32 generation,
                                                   const std::vector<std::string>& names) {
    if (session == session_ && generation == generation_ && names == names_)
        return groups_;
    session_ = session;
    generation_ = generation;
    names_ = names;
    groups_.clear();
    for (const std::string& name : names)
        groups_.push_back(FindGroup(model, name));
    return groups_;
}

std::vector<u32> MeshesRiding(const wem::Model& model, const std::vector<u32>& nodes) {
    std::vector<u8> member(model.nodes.size(), 0);
    for (const u32 n : nodes)
        if (n < member.size())
            member[n] = 1;
    std::vector<u32> meshes;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const std::vector<u32> owners = wem::VertexOwners(model.meshes[m]);
        if (std::any_of(owners.begin(), owners.end(),
                        [&](u32 owner) { return owner < member.size() && member[owner] != 0; }))
            meshes.push_back(m);
    }
    return meshes;
}

Vector3f GroupOrigin(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return Vector3f{0, 0, 0};
    if (tree.rig != wem::RigConvention::ExplicitBind)
        return tree.nodes[node].pivot;
    const Matrix44f bind = Matrix44f::inverse(tree.inverseBindMatrix(node));
    return Vector3f{bind.data[3][0], bind.data[3][1], bind.data[3][2]};
}

wem::Placement PlacementAbout(const Vector3f& origin, const Vector3f& move, const Quaternion& turn, f32 scale) {
    wem::Placement placement;
    placement.rotation = turn;
    placement.scale = scale;
    // p -> turn(scale * p) + t, with t putting the origin where the move takes it.
    placement.translation = origin + move - turn.rotate_vector(origin * scale);
    return placement;
}

} // namespace whiteout::flakes::edit

#include "edit/pose_library.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_keys.h"
#include "edit/anim_pose.h"
#include "edit/anim_sample.h"
#include "edit/anim_tween.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

PoseLibraryEdit Finish(const wem::Document& document, u32 model, std::vector<wem::SavedPose> before) {
    PoseLibraryEdit edit;
    edit.before = std::move(before);
    edit.after = document.models[model].poses;
    edit.changed = true;
    return edit;
}

/// A node the pose writes, and what it writes there.
struct Target {
    u32 onto = 0;
    wem::Transform value;
};

std::vector<Target> TargetsOf(const wem::Model& shape, const wem::SavedPose& pose, std::span<const u32> only,
                              std::optional<MirrorAxis> mirror) {
    const wem::NodeTree& tree = shape.nodes;
    const std::vector<wem::skinning::BoneMirror> pairs =
        mirror ? wem::skinning::BuildBoneMirror(tree, *mirror) : std::vector<wem::skinning::BoneMirror>{};
    std::vector<Target> out;
    for (usize i = 0; i < pose.nodes.size() && i < pose.locals.size(); ++i) {
        const u32 from = pose.nodes[i];
        if (from >= tree.size())
            continue;
        Target target{from, pose.locals[i]};
        if (mirror) {
            // As Copy Key mirrors (`CreateKeys`): the pair, reflected.
            if (from >= pairs.size() || pairs[from].source == wem::skinning::MirrorSource::None)
                continue;
            target.onto = pairs[from].node;
            target.value = MirroredTransform(target.value, *mirror);
            if (const std::optional<wem::Transform> frame = MirrorKeyFrame(tree, from, target.onto, *mirror))
                target.value = wem::Compose(*frame, target.value);
        }
        if (target.onto >= tree.size() ||
            (!only.empty() && std::find(only.begin(), only.end(), target.onto) == only.end()))
            continue;
        out.push_back(target);
    }
    std::stable_sort(out.begin(), out.end(), [](const Target& a, const Target& b) { return a.onto < b.onto; });
    out.erase(std::unique(out.begin(), out.end(), [](const Target& a, const Target& b) { return a.onto == b.onto; }),
              out.end());
    return out;
}

} // namespace

void Undo(wem::Document& document, const PoseLibraryEdit& edit, u32 model) {
    if (model < document.models.size())
        document.models[model].poses = edit.before;
}

void Redo(wem::Document& document, const PoseLibraryEdit& edit, u32 model) {
    if (model < document.models.size())
        document.models[model].poses = edit.after;
}

PoseLibraryEdit SavePose(wem::Document& document, u32 model, const std::string& name, std::span<const u32> nodes,
                         const NodePose& pose) {
    if (model >= document.models.size() || name.empty())
        return {};
    wem::SavedPose saved;
    saved.name = name;
    std::vector<u32> sorted(nodes.begin(), nodes.end());
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    for (const u32 node : sorted) {
        if (node >= document.models[model].nodes.size() || node >= pose.t.size())
            continue;
        saved.nodes.push_back(node);
        saved.locals.push_back(wem::Transform{pose.t[node], pose.r[node], pose.s[node]});
    }
    if (saved.nodes.empty())
        return {};
    std::vector<wem::SavedPose>& poses = document.models[model].poses;
    std::vector<wem::SavedPose> before = poses;
    if (const std::optional<u32> same = FindPose(document, model, name))
        poses[*same] = std::move(saved);
    else
        poses.push_back(std::move(saved));
    return Finish(document, model, std::move(before));
}

PoseLibraryEdit RenamePose(wem::Document& document, u32 model, u32 index, const std::string& name) {
    if (model >= document.models.size() || name.empty())
        return {};
    std::vector<wem::SavedPose>& poses = document.models[model].poses;
    if (index >= poses.size() || poses[index].name == name)
        return {};
    if (FindPose(document, model, name))
        return {};
    std::vector<wem::SavedPose> before = poses;
    poses[index].name = name;
    return Finish(document, model, std::move(before));
}

PoseLibraryEdit DeletePose(wem::Document& document, u32 model, u32 index) {
    if (model >= document.models.size() || index >= document.models[model].poses.size())
        return {};
    std::vector<wem::SavedPose>& poses = document.models[model].poses;
    std::vector<wem::SavedPose> before = poses;
    poses.erase(poses.begin() + index);
    return Finish(document, model, std::move(before));
}

std::optional<u32> FindPose(const wem::Document& document, u32 model, const std::string& name) {
    if (model >= document.models.size())
        return std::nullopt;
    const std::vector<wem::SavedPose>& poses = document.models[model].poses;
    for (u32 p = 0; p < poses.size(); ++p)
        if (poses[p].name == name)
            return p;
    return std::nullopt;
}

std::vector<u32> PoseTargets(const wem::Model& model, const wem::SavedPose& pose, std::span<const u32> only,
                             std::optional<MirrorAxis> mirror) {
    std::vector<u32> out;
    for (const Target& target : TargetsOf(model, pose, only, mirror))
        out.push_back(target.onto);
    return out;
}

NodePose PoseAppliedAt(const wem::Document& document, u32 model, u32 clip, u32 ms, const wem::SavedPose& pose,
                       std::span<const u32> only, f32 amount, std::optional<MirrorAxis> mirror) {
    NodePose now = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
    if (model >= document.models.size())
        return now;
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<u8> moved(tree.size(), 0);
    for (const Target& target : TargetsOf(document.models[model], pose, only, mirror)) {
        if (target.onto >= now.t.size())
            continue;
        now.t[target.onto] = now.t[target.onto] + (target.value.translation - now.t[target.onto]) * amount;
        now.r[target.onto] = TurnToward(now.r[target.onto], target.value.rotation, amount);
        now.s[target.onto] = now.s[target.onto] + (target.value.scale - now.s[target.onto]) * amount;
        moved[target.onto] = 1;
    }
    // The frames of what moved and what hangs from it, parents first, for the
    // ghost; a key reads t, r and s alone.
    for (u32 n = 0; n < tree.size() && n < now.frame.size(); ++n) {
        const u32 parent = tree.nodes[n].parent;
        if (parent < tree.size() && moved[parent])
            moved[n] = 1;
        if (moved[n])
            now.frame[n] = ComposeNodeOf(tree, now, n, now.t[n], now.r[n], now.s[n]).frame;
    }
    return now;
}

AnimEdit ApplyPose(wem::Document& document, u32 model, u32 clip, u32 ms, const wem::SavedPose& pose,
                   std::span<const u32> only, f32 amount, std::optional<MirrorAxis> mirror) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return {};
    const NodePose now = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
    const NodePose target = PoseAppliedAt(document, model, clip, ms, pose, only, amount, mirror);
    const std::vector<u32> nodes = PoseTargets(document.models[model], pose, only, mirror);
    // Mirrored already: the targets hold the pair's values.
    return CreateKeys(document, model, clip, nodes, kTrsAll, ms, target, now);
}

} // namespace whiteout::flakes::edit

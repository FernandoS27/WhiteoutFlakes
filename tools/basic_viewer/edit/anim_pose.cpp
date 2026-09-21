#include "edit/anim_pose.h"

#include <whiteout/models/wem/skinning/mirror.h>

#include <cstring>

namespace whiteout::flakes::edit {

namespace {

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

std::vector<u8> KindBytes(u8 kind, const wem::Transform& value) {
    return kind == kTrsRotation ? Bytes(value.rotation)
           : kind == kTrsScale  ? Bytes(value.scale)
                                : Bytes(value.translation);
}

wem::Transform TransformAt(const NodePose& pose, u32 node) {
    return wem::Transform{pose.t[node], pose.r[node], pose.s[node]};
}

} // namespace

bool IsPoseSource(const wem::Document& document, u32 model, u32 clip) {
    return IsModelClip(document, model, clip) && !IsGlobalLoop(document.clips[clip]);
}

AnimEdit CreateKeys(wem::Document& document, u32 model, u32 dstClip, std::span<const u32> nodes,
                    u8 filter, u32 dstMs, const NodePose& source, const NodePose& destinationNow,
                    std::optional<MirrorAxis> mirror) {
    if (!IsModelClip(document, model, dstClip) || model >= document.models.size())
        return {};
    const wem::Model& shape = document.models[model];
    std::vector<wem::skinning::BoneMirror> pairs;
    if (mirror)
        pairs = wem::skinning::BuildBoneMirror(shape.nodes, *mirror);

    const AnimCapture capture = CaptureClips(document, model, {dstClip});
    for (const u32 from : nodes) {
        if (from >= source.t.size())
            continue;
        u32 onto = from;
        wem::Transform value = TransformAt(source, from);
        if (mirror) {
            if (from >= pairs.size() || pairs[from].source == wem::skinning::MirrorSource::None)
                continue;
            onto = pairs[from].node;
            value = MirroredTransform(value, *mirror);
        }
        if (onto >= destinationNow.t.size())
            continue;
        const wem::Transform before = TransformAt(destinationNow, onto);
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            if (!(filter & kind) || !TrsChannel(shape, from, kind) ||
                !CanKey(document, model, dstClip, onto, kind).ok())
                continue;
            WriteKey(document, model, dstClip, onto, kind, dstMs, KindBytes(kind, value),
                     KindBytes(kind, before));
        }
    }
    return DiffClips(document, model, capture);
}

ClipAddEdit AddClipFromPose(wem::Document& document, u32 model, const NewClip& spec, u32 sourceClip,
                            u32 sourceMs) {
    if (spec.globalLoop || !IsPoseSource(document, model, sourceClip))
        return {};
    const NodePose source = PoseNodes(document, model,
                                      PoseTime{sourceClip, sourceMs, static_cast<i32>(sourceMs)});
    ClipAddEdit add = AddClip(document, model, spec);
    if (add.empty())
        return add;
    const u32 clip = static_cast<u32>(document.clips.size() - 1);
    std::vector<u32> every(document.models[model].nodes.size());
    for (u32 n = 0; n < every.size(); ++n)
        every[n] = n;
    const NodePose now = PoseNodes(document, model, PoseTime{clip, 0, 0});
    const AnimEdit keys = CreateKeys(document, model, clip, every, kTrsAll, 0, source, now);
    if (!keys.appended.empty()) {
        // Never, by CreateKeys' own rule — but a ClipAddEdit could not undo
        // it, so the pose is taken back rather than half-journalled.
        Undo(document, keys, model);
        return add;
    }
    add.clip = document.clips[clip];
    return add;
}

MirrorPlan PlanMirror(const wem::NodeTree& tree, std::span<const u32> nodes, MirrorAxis axis) {
    const std::vector<wem::skinning::BoneMirror> pairs =
        wem::skinning::BuildBoneMirror(tree, axis);
    MirrorPlan plan;
    for (const u32 node : nodes) {
        if (node < pairs.size() && pairs[node].source != wem::skinning::MirrorSource::None)
            plan.pairs.push_back({node, pairs[node].node});
        else
            plan.unmatched.push_back(node);
    }
    return plan;
}

} // namespace whiteout::flakes::edit

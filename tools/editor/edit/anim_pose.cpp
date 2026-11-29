#include "edit/anim_pose.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"

#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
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

bool PosesChannel(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return false;
    const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind);
    if (!channel)
        return false;
    const wem::Clip* owner = wem::ClockOwner(document, model, channel->id);
    if (IsGlobalLoop(document.clips[clip]))
        return owner == &document.clips[clip];
    // Keyed nowhere, it rests in every animation.
    return !owner || !IsGlobalLoop(*owner);
}

PoseTime SourceTime(const wem::Document& document, u32 model, u32 clip, u32 ms, PoseTime playhead) {
    // One clip at one time, whatever the playhead mixes, and the curve itself
    // rather than the blocking preview's held keys (T2).
    playhead.mix = nullptr;
    playhead.held = false;
    if (IsModelClip(document, model, clip) && IsGlobalLoop(document.clips[clip])) {
        // A time on the loop's own timeline: its last frame is its end.
        playhead.globalMs = static_cast<i32>(ms);
        playhead.holdLoopEnds = true;
    } else {
        playhead.clip = clip;
        playhead.ms = ms;
    }
    return playhead;
}

namespace {

/// `CreateKeys`' writes, between a caller's capture and its diff. @p pairs is
/// the model's mirror table under @p mirror.
void PasteKeys(wem::Document& document, u32 model, u32 dstClip, std::span<const u32> nodes, u8 filter, u32 dstMs,
               const NodePose& source, const NodePose& destinationNow, std::optional<MirrorAxis> mirror,
               std::span<const wem::skinning::BoneMirror> pairs, u32 sourceClip) {
    const wem::Model& shape = document.models[model];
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
            if (const std::optional<wem::Transform> frame = MirrorKeyFrame(shape.nodes, from, onto, *mirror))
                value = wem::Compose(*frame, value);
        }
        if (onto >= destinationNow.t.size())
            continue;
        const wem::Transform before = TransformAt(destinationNow, onto);
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            const bool posed = sourceClip == wem::kInvalidIndex
                                   ? TrsChannel(shape, from, kind) != nullptr
                                   : PosesChannel(document, model, sourceClip, from, kind);
            if (!(filter & kind) || !posed || !CanKey(document, model, dstClip, onto, kind).ok())
                continue;
            WriteKey(document, model, dstClip, onto, kind, dstMs, KindBytes(kind, value),
                     KindBytes(kind, before));
        }
    }
}

std::vector<wem::skinning::BoneMirror> MirrorPairs(const wem::Model& shape, std::optional<MirrorAxis> mirror) {
    return mirror ? wem::skinning::BuildBoneMirror(shape.nodes, *mirror) : std::vector<wem::skinning::BoneMirror>{};
}

} // namespace

AnimEdit CreateKeys(wem::Document& document, u32 model, u32 dstClip, std::span<const u32> nodes,
                    u8 filter, u32 dstMs, const NodePose& source, const NodePose& destinationNow,
                    std::optional<MirrorAxis> mirror, u32 sourceClip) {
    if (!IsModelClip(document, model, dstClip) || model >= document.models.size())
        return {};
    const std::vector<wem::skinning::BoneMirror> pairs = MirrorPairs(document.models[model], mirror);
    const AnimCapture capture = CaptureClips(document, model, {dstClip});
    PasteKeys(document, model, dstClip, nodes, filter, dstMs, source, destinationNow, mirror, pairs, sourceClip);
    return DiffClips(document, model, capture);
}

AnimEdit CopyKeysTo(wem::Document& document, u32 model, std::span<const KeyPlace> places,
                    std::span<const u32> nodes, u8 filter, const NodePose& source,
                    std::optional<MirrorAxis> mirror, u32 sourceClip) {
    if (model >= document.models.size())
        return {};
    // Each place once, within its clip.
    std::vector<KeyPlace> order;
    for (const KeyPlace& place : places)
        if (IsModelClip(document, model, place.clip))
            order.push_back({place.clip, std::min(place.ms, ClipMs(document.clips[place.clip]))});
    std::sort(order.begin(), order.end());
    order.erase(std::unique(order.begin(), order.end()), order.end());
    std::vector<u32> clips;
    for (const KeyPlace& place : order)
        clips.push_back(place.clip);
    const std::vector<wem::skinning::BoneMirror> pairs = MirrorPairs(document.models[model], mirror);
    const AnimCapture capture = CaptureClips(document, model, clips);
    for (const KeyPlace& place : order) {
        const NodePose now = PoseNodes(document, model, PoseTime{place.clip, place.ms, static_cast<i32>(place.ms)});
        PasteKeys(document, model, place.clip, nodes, filter, place.ms, source, now, mirror, pairs, sourceClip);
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

#include "edit/anim_cycle.h"

#include "edit/anim_channels.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/anim_pose.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace whiteout::flakes::edit {

namespace {

constexpr u32 kFrameMs = 33;

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

u32 DurationMs(const wem::Document& document, u32 clip) {
    return clip < document.clips.size() ? static_cast<u32>(std::lround(document.clips[clip].duration * 1000.0f)) : 0;
}

/// Poses read once per time: every write below is read from the clip as it
/// was before the first of them.
class Poses {
public:
    Poses(const wem::Document& document, u32 model, u32 clip) : document_(document), model_(model), clip_(clip) {}
    const NodePose& At(u32 ms) {
        auto found = cache_.find(ms);
        if (found == cache_.end()) {
            PoseTime when;
            when.clip = clip_;
            when.ms = ms;
            found = cache_.emplace(ms, PoseNodes(document_, model_, when, {}, /*constrain=*/false)).first;
        }
        return found->second;
    }

private:
    const wem::Document& document_;
    u32 model_;
    u32 clip_;
    std::map<u32, NodePose> cache_;
};

std::vector<u8> ValueOf(const NodePose& pose, u32 node, u8 kind) {
    return kind == kTrsRotation ? Bytes(pose.r[node]) : kind == kTrsScale ? Bytes(pose.s[node]) : Bytes(pose.t[node]);
}

std::vector<u32> TimesOf(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind) {
    const wem::AnimChannel* channel = FindChannel(document.models[model], TrsTarget(node, kind));
    return channel ? KeyTimes(document, clip, channel->id) : std::vector<u32>{};
}

struct Write {
    u32 node;
    u8 kind;
    u32 ms;
    std::vector<u8> value;
    std::vector<u8> before;
};

void Apply(wem::Document& document, u32 model, u32 clip, const std::vector<Write>& writes) {
    for (const Write& w : writes)
        WriteKey(document, model, clip, w.node, w.kind, w.ms, w.value, w.before);
}

f32 Smoothstep(f32 x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

} // namespace

std::vector<std::pair<u32, u8>> KeyedTransforms(const wem::Document& document, u32 model, u32 clip) {
    std::vector<std::pair<u32, u8>> out;
    if (model >= document.models.size() || clip >= document.clips.size())
        return out;
    const wem::NodeTree& tree = document.models[model].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
            if (!TimesOf(document, model, clip, n, kind).empty())
                out.emplace_back(n, kind);
    return out;
}

AnimEdit MakeSeamless(wem::Document& document, u32 model, u32 clip, u32 blendMs) {
    const AnimCapture capture = CaptureClips(document, model, {clip});
    const u32 end = DurationMs(document, clip);
    Poses poses(document, model, clip);
    std::vector<Write> writes;
    for (const auto& [node, kind] : KeyedTransforms(document, model, clip)) {
        const std::vector<u8> first = ValueOf(poses.At(0), node, kind);
        // The tails ease toward the first value, so the last frames do not snap.
        for (const u32 t : TimesOf(document, model, clip, node, kind)) {
            if (blendMs == 0 || t + blendMs <= end || t >= end)
                continue;
            const f32 w = Smoothstep(static_cast<f32>(t + blendMs - end) / static_cast<f32>(blendMs));
            const NodePose& at = poses.At(t);
            std::vector<u8> value;
            if (kind == kTrsRotation)
                value = Bytes(Quaternion::slerp(at.r[node], poses.At(0).r[node], w));
            else if (kind == kTrsScale)
                value = Bytes(at.s[node] + (poses.At(0).s[node] - at.s[node]) * w);
            else
                value = Bytes(at.t[node] + (poses.At(0).t[node] - at.t[node]) * w);
            writes.push_back({node, kind, t, std::move(value), ValueOf(at, node, kind)});
        }
        writes.push_back({node, kind, end, first, ValueOf(poses.At(end), node, kind)});
    }
    Apply(document, model, clip, writes);
    return DiffClips(document, model, capture);
}

AnimEdit MirrorPoseAt(wem::Document& document, u32 model, u32 clip, u32 ms, std::span<const u32> nodes) {
    std::vector<u32> chosen(nodes.begin(), nodes.end());
    if (chosen.empty()) {
        const wem::NodeTree& tree = document.models[model].nodes;
        for (u32 n = 0; n < tree.size(); ++n)
            if (tree.nodes[n].kind == wem::NodeKind::Bone && !tree.nodes[n].removed)
                chosen.push_back(n);
    }
    PoseTime when;
    when.clip = clip;
    when.ms = ms;
    const NodePose pose = PoseNodes(document, model, when, {}, /*constrain=*/false);
    return CreateKeys(document, model, clip, chosen, kTrsAll, ms, pose, pose, MirrorAxis::Y);
}

AnimEdit OffsetHalfCycle(wem::Document& document, u32 model, u32 clip, wem::RigSide side) {
    const AnimCapture capture = CaptureClips(document, model, {clip});
    const u32 end = DurationMs(document, clip);
    if (end == 0)
        return DiffClips(document, model, capture);
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<std::pair<u32, u8>> moving;
    std::vector<u32> times;
    for (const auto& [node, kind] : KeyedTransforms(document, model, clip)) {
        if (tree.nodes[node].rig.side != side)
            continue;
        moving.emplace_back(node, kind);
        for (const u32 t : TimesOf(document, model, clip, node, kind))
            times.push_back(t);
    }
    for (u32 t = 0; t <= end; t += kFrameMs)
        times.push_back(t);
    times.push_back(end);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    Poses poses(document, model, clip);
    std::vector<Write> writes;
    for (const auto& [node, kind] : moving)
        for (const u32 t : times) {
            // What this side showed half a cycle on; the end shows what 0 does.
            const u32 from = t == end ? end / 2 : (t + end / 2) % end;
            writes.push_back({node, kind, t, ValueOf(poses.At(from), node, kind), ValueOf(poses.At(t), node, kind)});
        }
    Apply(document, model, clip, writes);
    return DiffClips(document, model, capture);
}

LoopSeam MeasureSeam(const wem::Document& document, u32 model, u32 clip) {
    LoopSeam seam;
    const u32 end = DurationMs(document, clip);
    Poses poses(document, model, clip);
    const NodePose& first = poses.At(0);
    const NodePose& last = poses.At(end);
    for (const auto& [node, kind] : KeyedTransforms(document, model, clip)) {
        if (kind == kTrsRotation) {
            const f32 dot = std::clamp(std::abs(first.r[node].dot(last.r[node])), 0.0f, 1.0f);
            const f32 degrees = 2.0f * std::acos(dot) * 57.2957795f;
            if (degrees > seam.degrees) {
                seam.degrees = degrees;
                seam.node = node;
            }
        } else if (kind == kTrsTranslation) {
            seam.distance = (std::max)(seam.distance, (first.t[node] - last.t[node]).length());
        }
    }
    return seam;
}

Quaternion WorldRotation(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    // The frame is what the stages left: a Link's carrier, a don't-inherit flag.
    if (node < pose.frame.size())
        return wem::FromMatrix(pose.frame[node]).rotation.normalized();
    Quaternion out{0, 0, 0, 1};
    for (u32 n = node; n != wem::kInvalidNode && n < tree.size() && n < pose.r.size(); n = tree.nodes[n].parent)
        out = pose.r[n] * out;
    return out;
}

} // namespace whiteout::flakes::edit

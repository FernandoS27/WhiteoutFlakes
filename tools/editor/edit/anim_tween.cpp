#include "edit/anim_tween.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace whiteout::flakes::edit {

namespace {

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

template <class T>
T ValueOf(const std::vector<u8>& bytes) {
    T out{};
    if (bytes.size() >= sizeof(T))
        std::memcpy(&out, bytes.data(), sizeof(T));
    return out;
}

std::vector<u8> KindBytes(u8 kind, const NodePose& pose, u32 node) {
    return kind == kTrsRotation ? Bytes(pose.r[node]) : kind == kTrsScale ? Bytes(pose.s[node]) : Bytes(pose.t[node]);
}

} // namespace

Quaternion TurnToward(Quaternion a, Quaternion b, f32 amount) {
    a = a.normalized();
    b = b.normalized();
    if (a.dot(b) < 0.0f)
        b = Quaternion{-b.x, -b.y, -b.z, -b.w};
    const Quaternion turn = (a.conjugate() * b).normalized();
    const f32 sine = std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z);
    if (sine < 1e-7f)
        return a;
    const f32 angle = 2.0f * std::atan2(sine, turn.w);
    const Vector3f axis{turn.x / sine, turn.y / sine, turn.z / sine};
    return (a * Quaternion::from_axis_angle(axis, angle * amount)).normalized();
}

void WriteTween(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter, u32 ms,
                f32 amount, TweenCount* count) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return;
    TweenCount counted;
    const NodePose now = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
    for (const u32 node : nodes) {
        if (node >= now.t.size())
            continue;
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            if (!(filter & kind))
                continue;
            const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind);
            if (!channel)
                continue;
            if (!CanKey(document, model, clip, node, kind).ok()) {
                ++counted.refused;
                continue;
            }
            // The nearest keys either side, never one at the time itself.
            const std::vector<u32> times = KeyTimes(document, clip, channel->id);
            const auto after = std::upper_bound(times.begin(), times.end(), ms);
            const auto before = std::lower_bound(times.begin(), times.end(), ms);
            if (after == times.end() || before == times.begin()) {
                ++counted.skipped;
                continue;
            }
            const std::optional<KeyView> from = ReadKey(document, model, clip, KeyRef{channel->id, *(before - 1)});
            const std::optional<KeyView> to = ReadKey(document, model, clip, KeyRef{channel->id, *after});
            if (!from || !to) {
                ++counted.skipped;
                continue;
            }
            std::vector<u8> value;
            if (kind == kTrsRotation) {
                value = Bytes(TurnToward(ValueOf<Quaternion>(from->value), ValueOf<Quaternion>(to->value), amount));
            } else {
                const Vector3f a = ValueOf<Vector3f>(from->value);
                const Vector3f b = ValueOf<Vector3f>(to->value);
                value = Bytes(a + (b - a) * amount);
            }
            WriteKey(document, model, clip, node, kind, ms, value, KindBytes(kind, now, node));
            ++counted.written;
        }
    }
    if (count)
        *count = counted;
}

AnimEdit TweenKeys(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter, u32 ms,
                   f32 amount, TweenCount* count) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    WriteTween(document, model, clip, nodes, filter, ms, amount, count);
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit

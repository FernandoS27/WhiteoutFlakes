// The Animations workspace's edits, the curve windows' tools (anim_edits.h).

#include "edit/anim_curve_keys.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_entries.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using anim_detail::Typed;
using anim_detail::Seconds;
using anim_detail::UnitRange;
using anim_detail::MutableTrack;
using anim_detail::ChannelsOf;
using anim_detail::TimesOn;
using anim_detail::Holds;
using anim_detail::KeepHemispheres;
using anim_detail::RederiveAround;

// ---- The curve windows' key selection and tools (CURVE §5) ------------------------------------

std::vector<KeyRef> KeysOf(std::span<const CurveKeyRef> refs) {
    std::vector<KeyRef> keys;
    for (const CurveKeyRef& ref : refs)
        keys.push_back(ref.key);
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

void FollowMoves(std::vector<CurveKeyRef>& refs, std::span<const KeyMove> moves, bool forward) {
    for (CurveKeyRef& ref : refs) {
        for (const KeyMove& move : moves) {
            if (move.channel != ref.key.channel || (forward ? move.fromMs : move.toMs) != ref.key.ms)
                continue;
            ref.key.ms = forward ? move.toMs : move.fromMs;
            break;
        }
    }
    std::sort(refs.begin(), refs.end(), [](const CurveKeyRef& a, const CurveKeyRef& b) { return a.key < b.key; });
    std::vector<CurveKeyRef> merged;
    for (const CurveKeyRef& ref : refs) {
        if (!merged.empty() && merged.back().key == ref.key)
            merged.back().components |= ref.components;
        else
            merged.push_back(ref);
    }
    refs = std::move(merged);
}

bool HasKey(const wem::Document& document, u32 clip, const CurveKeyRef& ref) {
    return HasKey(document, clip, ref.key);
}

u32 CurveComponents(wem::geom::AttrType type) {
    switch (type) {
    case wem::geom::AttrType::F32x3:
    case wem::geom::AttrType::Quat:
        return 3;
    case wem::geom::AttrType::F32x4:
        return 4;
    default:
        return 1;
    }
}

namespace {

/// The components @p refs select of @p channel's key at @p ms, or 0.
u8 ComponentsAt(std::span<const CurveKeyRef> refs, u32 channel, u32 ms) {
    u8 mask = 0;
    for (const CurveKeyRef& ref : refs)
        if (ref.key.channel == channel && ref.key.ms == ms)
            mask |= ref.components;
    return mask;
}

template <class T>
f32& Component(T& value, u32 c) {
    return reinterpret_cast<f32*>(&value)[c];
}
template <class T>
f32 Component(const T& value, u32 c) {
    return reinterpret_cast<const f32*>(&value)[c];
}

/// The float components a vector value carries.
template <class T>
constexpr u32 kCurveComponents = static_cast<u32>(sizeof(T) / sizeof(f32));

/// Whether @p track takes per-component tangents: a Hermite or Bezier track
/// that is not a rotation and not TCB, whose tangents are derived (CURVE §5.4).
bool HasHandles(const wem::SubTrack& track, wem::geom::AttrType type) {
    const Controller controller = ControllerOfTrack(track);
    return type != wem::geom::AttrType::Quat && type != wem::geom::AttrType::U32 &&
           (controller == Controller::Hermite || controller == Controller::Bezier);
}

enum class TangentCommand : u8 { Smooth, Flat, Linear };

/// One of CURVE §5.7's commands on the selected components of one track's keys.
template <class T>
void ApplyTangentCommand(wem::SubTrack& track, std::span<const CurveKeyRef> refs, u32 channel, TangentCommand command) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    const bool hermite = track.interp == wem::Interpolation::Hermite;
    const std::vector<CurveKey<T>> before = keys;
    for (usize i = 0; i < keys.size(); ++i) {
        const u8 mask = ComponentsAt(refs, channel, Milliseconds(keys[i].time));
        if (mask == 0)
            continue;
        CurveKey<T> target = before[i];
        if (command == TangentCommand::Smooth) {
            std::vector<CurveKey<T>> smooth = before;
            SmoothTangents(track.interp, smooth, i);
            target = smooth[i];
        }
        for (u32 c = 0; c < kCurveComponents<T>; ++c) {
            if (!(mask & (1u << c)))
                continue;
            const f32 p = Component(before[i].value, c);
            if (command == TangentCommand::Smooth) {
                Component(keys[i].in, c) = Component(target.in, c);
                Component(keys[i].out, c) = Component(target.out, c);
            } else if (command == TangentCommand::Flat) {
                Component(keys[i].in, c) = hermite ? 0.0f : p;
                Component(keys[i].out, c) = hermite ? 0.0f : p;
            } else {
                // Pointed at the neighbouring key on each side; an end key
                // points its missing side the way its other one goes.
                const bool prev = i > 0;
                const bool next = i + 1 < keys.size();
                if (!prev && !next)
                    continue;
                const f32 in = prev ? p - Component(before[i - 1].value, c)
                                    : Component(before[i + 1].value, c) - p;
                const f32 out = next ? Component(before[i + 1].value, c) - p
                                     : p - Component(before[i - 1].value, c);
                Component(keys[i].in, c) = hermite ? in : p - in / 3.0f;
                Component(keys[i].out, c) = hermite ? out : p + out / 3.0f;
            }
        }
    }
    EncodeKeys(track, keys);
}

AnimEdit TangentCommandEntry(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs,
                             TangentCommand command) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || refs.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const u32 channel : ChannelsOf(KeysOf(refs))) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track || !HasHandles(*track, entry->valueType))
            continue;
        Typed(entry->valueType, [&](auto tag) {
            using T = decltype(tag);
            if constexpr (!std::is_same_v<T, Quaternion> && !std::is_same_v<T, u32>)
                ApplyTangentCommand<T>(*track, refs, channel, command);
        });
    }
    return DiffClips(document, model, capture);
}

} // namespace

AnimEdit SmoothKeys(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs) {
    return TangentCommandEntry(document, model, clip, refs, TangentCommand::Smooth);
}

AnimEdit FlattenKeys(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs) {
    return TangentCommandEntry(document, model, clip, refs, TangentCommand::Flat);
}

AnimEdit LinearizeKeys(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs) {
    return TangentCommandEntry(document, model, clip, refs, TangentCommand::Linear);
}

bool WriteKeyComponentTangents(wem::Document& document, u32 model, u32 clip, const KeyRef& key, u32 component,
                               f32 in, f32 out) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || !HasKey(document, clip, key))
        return false;
    const wem::AnimChannel* entry = document.models[model].animChannels.find(key.channel);
    const wem::SubTrack* current = FindSubTrack(document.clips[clip], key.channel);
    if (!entry || !current || !HasHandles(*current, entry->valueType) ||
        component >= CurveComponents(entry->valueType))
        return false;
    const wem::geom::AttrType type = entry->valueType;
    Detach(document, model, clip);
    wem::SubTrack* track = MutableTrack(document.clips[clip], key.channel);
    if (!track)
        return false;
    bool wrote = false;
    Typed(type, [&](auto tag) {
        using T = decltype(tag);
        if constexpr (!std::is_same_v<T, Quaternion> && !std::is_same_v<T, u32>) {
            std::vector<CurveKey<T>> keys = DecodeKeys<T>(*track);
            for (CurveKey<T>& k : keys) {
                if (Milliseconds(k.time) != key.ms)
                    continue;
                Component(k.in, component) = in;
                Component(k.out, component) = out;
                wrote = true;
                break;
            }
            if (wrote)
                EncodeKeys(*track, keys);
        }
    });
    return wrote;
}

namespace {

/// @p track's keys at the times @p to maps taken there, as `ShiftTyped` takes
/// them: a key landing on one that is not moving replaces it, two moving keys
/// landing on one millisecond merge with the earlier kept, and a rotation's
/// squad points follow.
template <class T>
void RetimeTyped(wem::SubTrack& track, const std::map<u32, u32>& to) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.size() != track.times.size() || to.empty())
        return;
    std::vector<CurveKey<T>> kept;
    std::vector<CurveKey<T>> moved;
    std::vector<u32> landed;
    std::vector<u32> touched;
    for (usize i = 0; i < keys.size(); ++i) {
        const u32 ms = Milliseconds(keys[i].time);
        const auto it = to.find(ms);
        if (it == to.end()) {
            kept.push_back(keys[i]);
            continue;
        }
        if (std::find(landed.begin(), landed.end(), it->second) != landed.end())
            continue; // The earlier of two that land together is kept.
        CurveKey<T> key = keys[i];
        key.time = Seconds(it->second);
        moved.push_back(key);
        landed.push_back(it->second);
        if (i > 0)
            touched.push_back(Milliseconds(keys[i - 1].time));
        if (i + 1 < keys.size())
            touched.push_back(Milliseconds(keys[i + 1].time));
    }
    std::sort(landed.begin(), landed.end());
    std::erase_if(kept, [&](const CurveKey<T>& key) { return Holds(landed, Milliseconds(key.time)); });
    kept.insert(kept.end(), moved.begin(), moved.end());
    std::stable_sort(kept.begin(), kept.end(), [](const CurveKey<T>& a, const CurveKey<T>& b) { return a.time < b.time; });
    touched.insert(touched.end(), landed.begin(), landed.end());
    RederiveAround(track, kept, std::move(touched));
    EncodeKeys(track, kept);
}

} // namespace

std::vector<KeyMove> ScaleKeyTimes(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys,
                                   i32 pivotMs, f32 factor) {
    std::vector<KeyMove> moves;
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || keys.empty())
        return moves;
    Detach(document, model, clip);
    const i64 end = ClipMs(document.clips[clip]);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const u32 channel : ChannelsOf(keys)) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track)
            continue;
        std::map<u32, u32> to;
        for (const u32 ms : TimesOn(keys, channel)) {
            const f64 scaled = static_cast<f64>(pivotMs) + (static_cast<f64>(ms) - pivotMs) * factor;
            const u32 landed = static_cast<u32>(std::clamp<i64>(std::llround(scaled), 0, end));
            to[ms] = landed;
            moves.push_back({channel, ms, landed});
        }
        Typed(entry->valueType, [&](auto tag) { RetimeTyped<decltype(tag)>(*track, to); });
    }
    return moves;
}

namespace {

/// @p key of @p target held to [0, 1] where its track is (`UnitRange`): the
/// value, and with it a Bezier key's handles, which are values too, and
/// whatever a key with no tangents carries beside it. A Hermite key's
/// derivatives are slopes and stay.
template <class T>
void HoldToUnit(const wem::TrackTarget& target, wem::Interpolation interp, CurveKey<T>& key) {
    if constexpr (std::is_same_v<T, f32>) {
        if (!UnitRange(target, wem::geom::AttrType::F32))
            return;
        key.value = std::clamp(key.value, 0.0f, 1.0f);
        if (interp == wem::Interpolation::Bezier) {
            key.in = std::clamp(key.in, 0.0f, 1.0f);
            key.out = std::clamp(key.out, 0.0f, 1.0f);
        } else if (interp != wem::Interpolation::Hermite) {
            key.in = key.out = key.value;
        }
    }
}

} // namespace

void ScaleKeyValues(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs, f32 factor) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || refs.empty())
        return;
    Detach(document, model, clip);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const u32 channel : ChannelsOf(KeysOf(refs))) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track)
            continue;
        Typed(entry->valueType, [&](auto tag) {
            using T = decltype(tag);
            std::vector<CurveKey<T>> keys = DecodeKeys<T>(*track);
            std::vector<u32> touched;
            for (CurveKey<T>& key : keys) {
                const u32 ms = Milliseconds(key.time);
                const u8 mask = ComponentsAt(refs, channel, ms);
                if (mask == 0)
                    continue;
                touched.push_back(ms);
                if constexpr (std::is_same_v<T, u32>) {
                    key.value = static_cast<u32>(std::max(0.0, std::round(static_cast<f64>(key.value) * factor)));
                    key.in = key.out = key.value;
                } else if constexpr (std::is_same_v<T, Quaternion>) {
                    // A rotation scales its Euler angles and is stored back
                    // normalised; its squad points follow.
                    Vector3f euler = EulerOf(key.value);
                    for (u32 c = 0; c < 3; ++c)
                        if (mask & (1u << c))
                            Component(euler, c) *= factor;
                    key.value = QuatOfEuler(euler);
                } else {
                    for (u32 c = 0; c < kCurveComponents<T>; ++c) {
                        if (!(mask & (1u << c)))
                            continue;
                        Component(key.value, c) *= factor;
                        Component(key.in, c) *= factor;
                        Component(key.out, c) *= factor;
                    }
                    HoldToUnit(entry->target, track->interp, key);
                }
            }
            KeepHemispheres(keys, touched);
            RederiveAround(*track, keys, std::move(touched));
            EncodeKeys(*track, keys);
        });
    }
}

void OffsetKeyValues(wem::Document& document, u32 model, u32 clip, std::span<const CurveKeyRef> refs,
                     std::span<const f32> deltas, std::span<const Vector3f> nearDegrees) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || refs.empty() ||
        deltas.size() != refs.size())
        return;
    Detach(document, model, clip);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    // Every ref naming a key: one per component when each has its own delta.
    const auto refsAt = [&](u32 channel, u32 ms) {
        std::vector<usize> at;
        for (usize r = 0; r < refs.size(); ++r)
            if (refs[r].key.channel == channel && refs[r].key.ms == ms && refs[r].components != 0)
                at.push_back(r);
        return at;
    };
    constexpr f32 kDegrees = 180.0f / 3.14159265358979f;
    for (const u32 channel : ChannelsOf(KeysOf(refs))) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track)
            continue;
        Typed(entry->valueType, [&](auto tag) {
            using T = decltype(tag);
            std::vector<CurveKey<T>> keys = DecodeKeys<T>(*track);
            std::vector<u32> touched;
            for (CurveKey<T>& key : keys) {
                const u32 ms = Milliseconds(key.time);
                const std::vector<usize> at = refsAt(channel, ms);
                if (at.empty())
                    continue;
                // What each component moves by: the delta of every ref that
                // selects it.
                std::array<f32, 4> by{};
                for (const usize r : at)
                    for (u32 c = 0; c < 4; ++c)
                        if (refs[r].components & (1u << c))
                            by[c] += deltas[r];
                touched.push_back(ms);
                if constexpr (std::is_same_v<T, u32>) {
                    key.value = static_cast<u32>(std::max(0.0, std::round(static_cast<f64>(key.value) + by[0])));
                    key.in = key.out = key.value;
                } else if constexpr (std::is_same_v<T, Quaternion>) {
                    // The angles the curve shows, moved, and the rotation they
                    // name stored back (CURVE §4.4).
                    Vector3f degrees;
                    if (nearDegrees.size() == refs.size()) {
                        degrees = UnwrapEuler(nearDegrees[at.front()], key.value);
                    } else {
                        const Vector3f radians = EulerOf(key.value);
                        degrees = Vector3f{radians.x * kDegrees, radians.y * kDegrees, radians.z * kDegrees};
                    }
                    for (u32 c = 0; c < 3; ++c)
                        Component(degrees, c) += by[c];
                    key.value = QuatOfEuler(
                        Vector3f{degrees.x / kDegrees, degrees.y / kDegrees, degrees.z / kDegrees});
                } else {
                    const bool bezier = track->interp == wem::Interpolation::Bezier;
                    for (u32 c = 0; c < kCurveComponents<T>; ++c) {
                        if (by[c] == 0.0f)
                            continue;
                        Component(key.value, c) += by[c];
                        if (bezier) {
                            Component(key.in, c) += by[c];
                            Component(key.out, c) += by[c];
                        }
                    }
                    if (track->interp != wem::Interpolation::Hermite && !bezier)
                        key.in = key.out = key.value;
                    HoldToUnit(entry->target, track->interp, key);
                }
            }
            KeepHemispheres(keys, touched);
            RederiveAround(*track, keys, std::move(touched));
            EncodeKeys(*track, keys);
        });
    }
}

void DragTrailKey(wem::Document& document, u32 model, const KeyDrag& drag, u32 node, u32 ms,
                  const Matrix44f& delta) {
    ResetKeyDrag(document, model, drag);
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return;
    // The node where it stood at the DOT's time on the press — the base is the
    // press, so every frame measures from the same place. The global clock
    // at the clip's own time, as the trail itself was sampled.
    const NodePose pose = PoseNodes(document, model, PoseTime{drag.clip, ms, static_cast<i32>(ms)});
    const NodeSolveFrame at = SolveFrameOf(document.models[model].nodes, pose, node);
    std::vector<u8> before(sizeof(Vector3f));
    std::memcpy(before.data(), &at.t, sizeof(Vector3f));
    const std::vector<u8> value = SolveKey(at, KeyTool::Move, delta, Vector3f{1, 1, 1});
    WriteKey(document, model, drag.clip, node, kTrsTranslation, ms, value, before);
}

AnimEdit EndTrailDrag(wem::Document& document, u32 model, const KeyDrag& drag,
                      const Matrix44f& delta) {
    const Vector3f moved{delta.data[3][0], delta.data[3][1], delta.data[3][2]};
    if (moved.length_squared() <= 1e-12f) {
        CancelKeyDrag(document, model, drag);
        return {};
    }
    return DiffClips(document, model, drag.before);
}

} // namespace whiteout::flakes::edit

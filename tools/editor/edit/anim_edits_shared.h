#pragma once

// What the parts of the animation edits share (anim_edits.h). Private to them.

#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_keys.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace whiteout::flakes::edit::anim_detail {

/// Whether a key at @p t (seconds) is one of the clip's own: inside
/// `[0, duration]` once both are whole milliseconds.
bool Inside(f32 t, const wem::Clip& clip);

/// The lane @p channel draws in among @p lanes, narrowed by @p filter; 0 for
/// a channel that is none of them.
u8 LaneBit(std::span<const TrackLane> lanes, const wem::AnimChannel& channel, u8 filter);

/// Container 0: the one a Warcraft III clip has, and where a channel the clip
/// does not key yet goes (§1.1). Made when a clip has none.
wem::SubTrackContainer& EditedContainer(wem::Clip& clip);

/// The container of @p clip that holds @p channel, or @p wanted when none does
/// (container 0 when it names none): a key goes where the channel already
/// plays, never into a second copy.
wem::SubTrackContainer& ContainerHolding(wem::Clip& clip, u32 channel, u32 wanted = 0);

f32 Seconds(i64 ms);

/// The controller a track keyed nowhere yet takes (CURVE §6.3): Don't
/// Interpolate for a visibility, a Link source's Enabled and an integer, the
/// on/off switches and a texture frame that hold from key to key; Linear for
/// everything else (§3.7), which a rotation spells Slerp.
wem::Interpolation NewController(const wem::TrackTarget& target, wem::geom::AttrType type);

/// A visibility is off, on or a share between, and the game reads nothing
/// past either end: every value a key of one takes is held to [0, 1].
bool UnitRange(const wem::TrackTarget& target, wem::geom::AttrType type);

/// @p value as a key of @p target stores it (`UnitRange`).
std::vector<u8> HeldValue(const wem::TrackTarget& target, wem::geom::AttrType type, std::span<const u8> value);

/// The controller a new sub-track of @p channel takes: the one its sub-tracks
/// already have elsewhere (a controller belongs to the channel, §1.4), or a new
/// track's.
wem::Interpolation ControllerFor(const wem::Document& document, u32 model, const wem::AnimChannel& channel);

void KeyAny(wem::SubTrack& track, wem::geom::AttrType type, u32 ms, std::span<const u8> value,
            std::span<const u8> before, bool onCurve, i32 endMs = -1);

wem::SubTrack* MutableTrack(wem::Clip& clip, u32 channel);

/// The distinct channels @p keys name, ascending.
std::vector<u32> ChannelsOf(std::span<const KeyRef> keys);

/// The times @p keys name on @p channel, ascending.
std::vector<u32> TimesOn(std::span<const KeyRef> keys, u32 channel);

bool Holds(const std::vector<u32>& sorted, u32 ms);

/// Calls @p fn with a value of the C++ type a channel of @p type keys, and not
/// at all for a type no Warcraft III channel has.
template <class Fn>
void Typed(wem::geom::AttrType type, Fn&& fn) {
    switch (type) {
    case wem::geom::AttrType::F32:
        fn(f32{});
        break;
    case wem::geom::AttrType::F32x3:
        fn(Vector3f{});
        break;
    case wem::geom::AttrType::F32x4:
        fn(Vector4f{});
        break;
    case wem::geom::AttrType::Quat:
        fn(Quaternion{});
        break;
    case wem::geom::AttrType::U32:
        fn(u32{});
        break;
    default:
        break;
    }
}

template <class T>
T Loaded(std::span<const u8> bytes) {
    T value{};
    if (bytes.size() == sizeof(T))
        std::memcpy(&value, bytes.data(), sizeof(T));
    return value;
}

template <class T>
std::vector<u8> Stored(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

/// The spans either side of each rotation key at @p touched made the short way:
/// both its ends in one hemisphere. q and -q are one rotation, but StarCraft II
/// lerps the stored components (`M3LerpQuatRaw`): a span between opposite signs
/// passes near zero, and the bone shrinks and swings
/// (WEM_ANIMATION_RUNTIME_DESIGN.md §3.1). Where a written key and the next one
/// stand apart, every key from there on turns over together, so each later span
/// plays as it did: a fit fills a long turn from both its ends, and the two runs
/// would meet on opposite signs. The first key nobody wrote keeps its sign.
template <class T>
void KeepHemispheres(std::vector<CurveKey<T>>& keys, std::vector<u32> touched) {
    if constexpr (std::is_same_v<T, Quaternion>) {
        std::sort(touched.begin(), touched.end());
        const auto turnOver = [](CurveKey<T>& key) {
            key.value = -key.value;
            key.in = -key.in;
            key.out = -key.out;
        };
        bool over = false;
        bool before = false;
        std::optional<bool> kept;
        for (usize i = 0; i < keys.size(); ++i) {
            const bool written = Holds(touched, Milliseconds(keys[i].time));
            if (over)
                turnOver(keys[i]);
            if (i > 0 && (written || before) && keys[i].value.dot(keys[i - 1].value) < 0.0f) {
                turnOver(keys[i]);
                over = !over;
            }
            if (!written && !kept)
                kept = over;
            before = written;
        }
        if (kept.value_or(false))
            for (CurveKey<T>& key : keys)
                turnOver(key);
    }
}

/// Squad points re-derived for the keys at @p touched and their neighbours: what
/// a rotation owes a key that was written, moved, or left beside a gap (§3.4).
/// Whatever else the sub-track shipped stays as it was.
template <class T>
void RederiveAround(const wem::SubTrack& track, std::vector<CurveKey<T>>& keys, std::vector<u32> touched) {
    if constexpr (std::is_same_v<T, Quaternion>) {
        if (!track.tcb.empty() ||
            (track.interp != wem::Interpolation::Hermite && track.interp != wem::Interpolation::Bezier))
            return;
        std::sort(touched.begin(), touched.end());
        std::vector<usize> indices;
        for (usize i = 0; i < keys.size(); ++i)
            if (Holds(touched, Milliseconds(keys[i].time)))
                for (const usize k : {i - 1, i, i + 1})
                    if (k < keys.size())
                        indices.push_back(k);
        std::sort(indices.begin(), indices.end());
        indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
        for (const usize k : indices)
            DeriveSquadPoints(keys, k);
    }
}

} // namespace whiteout::flakes::edit::anim_detail

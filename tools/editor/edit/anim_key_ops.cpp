// The Animations workspace's edits, what is done to keys already there (anim_edits.h).

#include "edit/anim_key_ops.h"

#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_entries.h"
#include "edit/anim_events.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using anim_detail::Inside;
using anim_detail::Typed;
using anim_detail::LaneBit;
using anim_detail::EditedContainer;
using anim_detail::Seconds;
using anim_detail::NewController;
using anim_detail::HeldValue;
using anim_detail::ControllerFor;
using anim_detail::Loaded;
using anim_detail::Stored;
using anim_detail::KeyAny;
using anim_detail::MutableTrack;
using anim_detail::ChannelsOf;
using anim_detail::TimesOn;
using anim_detail::Holds;
using anim_detail::RederiveAround;

// ---- The key selection (§6.4) ---------------------------------------------------------------

namespace anim_detail {

wem::SubTrack* MutableTrack(wem::Clip& clip, u32 channel) {
    for (wem::SubTrackContainer& container : clip.containers)
        for (wem::SubTrack& track : container.subTracks)
            if (track.channel == channel)
                return &track;
    return nullptr;
}

/// The distinct channels @p keys name, ascending.
std::vector<u32> ChannelsOf(std::span<const KeyRef> keys) {
    std::vector<u32> channels;
    for (const KeyRef& key : keys)
        channels.push_back(key.channel);
    std::sort(channels.begin(), channels.end());
    channels.erase(std::unique(channels.begin(), channels.end()), channels.end());
    return channels;
}

/// The times @p keys name on @p channel, ascending.
std::vector<u32> TimesOn(std::span<const KeyRef> keys, u32 channel) {
    std::vector<u32> ms;
    for (const KeyRef& key : keys)
        if (key.channel == channel)
            ms.push_back(key.ms);
    std::sort(ms.begin(), ms.end());
    ms.erase(std::unique(ms.begin(), ms.end()), ms.end());
    return ms;
}

bool Holds(const std::vector<u32>& sorted, u32 ms) {
    return std::binary_search(sorted.begin(), sorted.end(), ms);
}

} // namespace anim_detail

namespace {

bool Counted(const wem::AnimChannelTable& table, u32 channel, std::span<const u32> nodes, u8 filter) {
    const wem::AnimChannel* entry = table.find(channel);
    return entry && (TrsBit(*entry) & filter) != 0 &&
           std::find(nodes.begin(), nodes.end(), entry->target.node) != nodes.end();
}

template <class T>
void ShiftTyped(wem::SubTrack& track, const std::vector<u32>& moving, i32 offset, bool copy) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.size() != track.times.size() || moving.empty())
        return;
    std::vector<CurveKey<T>> kept;
    std::vector<CurveKey<T>> moved;
    std::vector<u32> landed;
    std::vector<u32> touched;
    for (usize i = 0; i < keys.size(); ++i) {
        const u32 ms = Milliseconds(keys[i].time);
        if (!Holds(moving, ms)) {
            kept.push_back(keys[i]);
            continue;
        }
        const u32 to = static_cast<u32>(std::max<i64>(0, static_cast<i64>(ms) + offset));
        CurveKey<T> key = keys[i];
        key.time = Seconds(to);
        moved.push_back(key);
        landed.push_back(to);
        if (copy) {
            kept.push_back(keys[i]);
        } else {
            // The neighbours it leaves have a new one.
            if (i > 0)
                touched.push_back(Milliseconds(keys[i - 1].time));
            if (i + 1 < keys.size())
                touched.push_back(Milliseconds(keys[i + 1].time));
        }
    }
    std::sort(landed.begin(), landed.end());
    // A key landing on one that is not moving replaces it (§6.5).
    std::erase_if(kept, [&](const CurveKey<T>& key) { return Holds(landed, Milliseconds(key.time)); });
    kept.insert(kept.end(), moved.begin(), moved.end());
    std::stable_sort(kept.begin(), kept.end(),
                     [](const CurveKey<T>& a, const CurveKey<T>& b) { return a.time < b.time; });
    touched.insert(touched.end(), landed.begin(), landed.end());
    RederiveAround(track, kept, std::move(touched));
    EncodeKeys(track, kept);
}

/// Returns how many keys are left.
template <class T>
usize EraseTyped(wem::SubTrack& track, const std::vector<u32>& erasing) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.size() != track.times.size())
        return track.times.size();
    std::vector<CurveKey<T>> kept;
    std::vector<u32> touched;
    for (usize i = 0; i < keys.size(); ++i) {
        if (!Holds(erasing, Milliseconds(keys[i].time))) {
            kept.push_back(keys[i]);
            continue;
        }
        if (i > 0)
            touched.push_back(Milliseconds(keys[i - 1].time));
        if (i + 1 < keys.size())
            touched.push_back(Milliseconds(keys[i + 1].time));
    }
    std::erase_if(touched, [&](u32 ms) { return Holds(erasing, ms); });
    RederiveAround(track, kept, std::move(touched));
    EncodeKeys(track, kept);
    return kept.size();
}

} // namespace

std::vector<KeyRef> KeysAt(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes,
                           u8 filter, std::span<const u32> columnMs) {
    std::vector<KeyRef> keys;
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return keys;
    const wem::Clip& source = document.clips[clip];
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const wem::AnimChannel& channel : table.channels) {
        if (!Counted(table, channel.id, nodes, filter))
            continue;
        const wem::SubTrack* track = FindSubTrack(source, channel.id);
        if (!track)
            continue;
        for (const f32 t : track->times) {
            const u32 ms = Milliseconds(t);
            if (Inside(t, source) && std::find(columnMs.begin(), columnMs.end(), ms) != columnMs.end())
                keys.push_back({channel.id, ms});
        }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

std::vector<KeyRef> LaneKeysAt(const wem::Document& document, u32 model, u32 clip, std::span<const TrackLane> lanes,
                               u8 filter, std::span<const u32> columnMs) {
    std::vector<KeyRef> keys;
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return keys;
    const wem::Clip& source = document.clips[clip];
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
        const wem::SubTrack* track = LaneBit(lanes, channel, filter) != 0 ? FindSubTrack(source, channel.id) : nullptr;
        if (!track)
            continue;
        for (const f32 t : track->times) {
            const u32 ms = Milliseconds(t);
            if (Inside(t, source) && std::find(columnMs.begin(), columnMs.end(), ms) != columnMs.end())
                keys.push_back({channel.id, ms});
        }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

void PruneLaneKeys(const wem::Document& document, u32 model, u32 clip, std::span<const TrackLane> lanes, u8 filter,
                   std::vector<KeyRef>& keys) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        keys.clear();
        return;
    }
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    std::erase_if(keys, [&](const KeyRef& key) {
        const wem::AnimChannel* channel = table.find(key.channel);
        return !channel || LaneBit(lanes, *channel, filter) == 0 || !HasKey(document, clip, key);
    });
}

bool HasKey(const wem::Document& document, u32 clip, const KeyRef& key) {
    if (clip >= document.clips.size())
        return false;
    const wem::Clip& source = document.clips[clip];
    const wem::SubTrack* track = FindSubTrack(source, key.channel);
    if (!track)
        return false;
    for (const f32 t : track->times)
        if (Inside(t, source) && Milliseconds(t) == key.ms)
            return true;
    return false;
}

void PruneKeys(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter,
               std::vector<KeyRef>& keys) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        keys.clear();
        return;
    }
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    std::erase_if(keys, [&](const KeyRef& key) {
        return !Counted(table, key.channel, nodes, filter) || !HasKey(document, clip, key);
    });
}

void FollowMoves(std::vector<KeyRef>& keys, std::span<const KeyMove> moves, bool forward) {
    for (KeyRef& key : keys) {
        for (const KeyMove& move : moves) {
            if (move.channel != key.channel || (forward ? move.fromMs : move.toMs) != key.ms)
                continue;
            key.ms = forward ? move.toMs : move.fromMs;
            break;
        }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
}

std::vector<KeyMove> MovesOf(std::span<const KeyRef> keys, i32 offsetMs) {
    std::vector<KeyMove> moves;
    for (const KeyRef& key : keys)
        moves.push_back({key.channel, key.ms,
                         static_cast<u32>(std::max<i64>(0, static_cast<i64>(key.ms) + offsetMs))});
    return moves;
}

// ---- Moving, copying and erasing keys (§6.5, §6.6) -------------------------------------------

void ShiftKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys, i32 offsetMs,
               bool copy) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || offsetMs == 0)
        return;
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const u32 channel : ChannelsOf(keys)) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track)
            continue;
        const std::vector<u32> moving = TimesOn(keys, channel);
        Typed(entry->valueType, [&](auto tag) { ShiftTyped<decltype(tag)>(*track, moving, offsetMs, copy); });
    }
}

std::vector<u32> OverwrittenMs(const wem::Document& document, u32 clip, std::span<const KeyRef> keys,
                               i32 offsetMs, bool copy) {
    std::vector<u32> overwritten;
    if (offsetMs == 0)
        return overwritten;
    for (const u32 channel : ChannelsOf(keys)) {
        const std::vector<u32> moving = TimesOn(keys, channel);
        for (const u32 ms : moving) {
            const i64 to = static_cast<i64>(ms) + offsetMs;
            if (to < 0)
                continue;
            const KeyRef landing{channel, static_cast<u32>(to)};
            if (HasKey(document, clip, landing) && (copy || !Holds(moving, landing.ms)))
                overwritten.push_back(landing.ms);
        }
    }
    std::sort(overwritten.begin(), overwritten.end());
    overwritten.erase(std::unique(overwritten.begin(), overwritten.end()), overwritten.end());
    return overwritten;
}

AnimEdit MoveKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys, i32 offsetMs,
                  bool copy) {
    if (!IsModelClip(document, model, clip) || keys.empty() || offsetMs == 0)
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    ShiftKeys(document, model, clip, keys, offsetMs, copy);
    AnimEdit edit = DiffClips(document, model, capture);
    if (!edit.empty())
        edit.moved = MovesOf(keys, offsetMs);
    return edit;
}

AnimEdit EraseKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || keys.empty())
        return {};
    // The last keys of a track whose two rests differ key every other
    // animation (CURVE §7.2), so the entry holds them all.
    std::vector<u32> clips{clip};
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const u32 channel : ChannelsOf(keys))
        if (const wem::AnimChannel* entry = table.find(channel))
            for (const u32 c : ClipsForTrack(document, model, clip, entry->target, entry->valueType))
                clips.push_back(c);
    const AnimCapture capture = CaptureClips(document, model, clips);
    Detach(document, model, clip);
    for (const u32 channel : ChannelsOf(keys)) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track)
            continue;
        const std::vector<u32> erasing = TimesOn(keys, channel);
        const wem::Interpolation interp = track->interp;
        const bool wasKeyed = KeyedAnywhere(document, model, channel);
        usize left = track->times.size();
        Typed(entry->valueType, [&](auto tag) { left = EraseTyped<decltype(tag)>(*track, erasing); });
        if (left != 0)
            continue;
        // Not animated here any more (§3.2); the channel stays for the clips
        // that still key it.
        for (wem::SubTrackContainer& container : document.clips[clip].containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return t.channel == channel; });
        HoldOtherAnimations(document, model, clip, channel, wasKeyed, interp);
    }
    return DiffClips(document, model, capture);
}

ClearEffect PreviewClearTracks(const wem::Document& document, u32 model, std::span<const u32> clips,
                               std::span<const wem::TrackTarget> targets) {
    ClearEffect effect;
    if (model >= document.models.size())
        return effect;
    for (const u32 clip : clips) {
        if (!IsModelClip(document, model, clip))
            continue;
        const wem::Clip& source = document.clips[clip];
        u32 keys = 0;
        for (const wem::TrackTarget& target : targets) {
            if (IsEventsTarget(target)) {
                keys += static_cast<u32>(EventTimes(document, clip, target.node).size());
                continue;
            }
            const wem::AnimChannel* channel = FindChannel(document.models[model], target);
            const wem::SubTrack* track = channel ? FindSubTrack(source, channel->id) : nullptr;
            if (!track)
                continue;
            for (const f32 t : track->times)
                keys += IsGlobalLoop(source) || Inside(t, source) ? 1u : 0u;
        }
        effect.keys += keys;
        effect.clips += keys != 0 ? 1u : 0u;
    }
    return effect;
}

AnimEdit ClearTracks(wem::Document& document, u32 model, std::span<const u32> clips,
                     std::span<const wem::TrackTarget> targets) {
    if (model >= document.models.size())
        return {};
    std::vector<u32> within;
    for (const u32 clip : clips)
        if (IsModelClip(document, model, clip) && std::find(within.begin(), within.end(), clip) == within.end())
            within.push_back(clip);
    if (within.empty())
        return {};
    // The hold keys of §7.2 may land in every animation left out.
    std::vector<u32> touched = within;
    for (const wem::TrackTarget& target : targets)
        if (const wem::AnimChannel* channel = FindChannel(document.models[model], target))
            for (const u32 clip : ClipsForTrack(document, model, within.front(), target, channel->valueType))
                touched.push_back(clip);
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    const AnimCapture capture = CaptureClips(document, model, touched);

    for (const wem::TrackTarget& target : targets) {
        if (IsEventsTarget(target)) {
            // An event has no curve to hold at an edge: nothing detaches (§4.11).
            for (const u32 clip : within)
                std::erase_if(document.clips[clip].events,
                              [&](const wem::ClipEvent& event) { return event.node == target.node; });
            continue;
        }
        const wem::AnimChannel* found = FindChannel(document.models[model], target);
        if (!found)
            continue;
        const u32 channel = found->id;
        const bool wasKeyed = KeyedAnywhere(document, model, channel);
        // Read before the last sub-track that says it goes.
        const wem::Interpolation interp = ControllerFor(document, model, *found);
        bool erased = false;
        for (const u32 clip : within) {
            if (!FindSubTrack(document.clips[clip], channel))
                continue;
            Detach(document, model, clip);
            for (wem::SubTrackContainer& container : document.clips[clip].containers)
                std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return t.channel == channel; });
            erased = true;
        }
        if (erased)
            HoldOtherAnimations(document, model, within, channel, wasKeyed, interp);
    }
    return DiffClips(document, model, capture);
}

// ---- Controllers and Key Properties (§3.6, §6.7) -----------------------------------------------

namespace {

/// @p channel's sub-track in @p clip converted to @p to, or removed for None.
void ConvertIn(wem::Document& document, u32 model, u32 clip, u32 channel, wem::geom::AttrType type, Controller to) {
    // A controller change is a key edit (§3.6); a global loop is never
    // detached, and converts where it is.
    Detach(document, model, clip);
    wem::Clip& target = document.clips[clip];
    if (to == Controller::None) {
        for (wem::SubTrackContainer& container : target.containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return t.channel == channel; });
    } else if (wem::SubTrack* track = MutableTrack(target, channel)) {
        ConvertTrack(*track, type, to);
    }
}

} // namespace

AnimEdit SetController(wem::Document& document, u32 model, u32 channel, Controller to) {
    if (model >= document.models.size())
        return {};
    const wem::AnimChannel* found = document.models[model].animChannels.find(channel);
    if (!found || !ControllerAllowed(to, *found))
        return {};
    const wem::geom::AttrType type = found->valueType;
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && FindSubTrack(document.clips[c], channel))
            clips.push_back(c);
    if (clips.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, clips);
    for (const u32 c : clips)
        ConvertIn(document, model, c, channel, type, to);
    return DiffClips(document, model, capture);
}

AnimEdit SetTrackController(wem::Document& document, u32 model, u32 channel, u32 clip, Controller to) {
    if (model >= document.models.size() || !IsModelClip(document, model, clip) ||
        !FindSubTrack(document.clips[clip], channel))
        return {};
    const wem::AnimChannel* found = document.models[model].animChannels.find(channel);
    if (!found || !ControllerAllowed(to, *found))
        return {};
    if (to == Controller::None) {
        // The other animations go on showing what they did (§7.2).
        const wem::TrackTarget targets[] = {found->target};
        return ClearTracks(document, model, std::span<const u32>(&clip, 1), targets);
    }
    const AnimCapture capture = CaptureClips(document, model, {clip});
    ConvertIn(document, model, clip, channel, found->valueType, to);
    return DiffClips(document, model, capture);
}

AnimEdit PickController(wem::Document& document, u32 model, u32 channel, u32 clip, Controller to) {
    return ControllerPerAnimation(document) && IsModelClip(document, model, clip)
               ? SetTrackController(document, model, channel, clip, to)
               : SetController(document, model, channel, to);
}

NoneEffect PreviewNone(const wem::Document& document, u32 model, u32 channel, u32 clip) {
    NoneEffect effect;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& source = document.clips[c];
        if (source.model != model || (clip != wem::kInvalidIndex && c != clip))
            continue;
        const wem::SubTrack* track = FindSubTrack(source, channel);
        if (!track || track->times.empty())
            continue;
        ++effect.clips;
        for (const f32 t : track->times)
            effect.keys += IsGlobalLoop(source) || Inside(t, source) ? 1u : 0u;
    }
    return effect;
}

AnimEdit AnimateTrack(wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                      wem::geom::AttrType type, Controller to) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || to == Controller::None ||
        !ControllerAllowed(to, target, type) || !CanKeyTrack(document, model, clip, target).ok())
        return {};
    if (target.kind == wem::TrackTarget::Kind::Node && target.node >= document.models[model].nodes.size())
        return {};
    // Under StarCraft II a row shows None in an animation that does not key a
    // track keyed elsewhere, and leaving it keys that animation alone
    // (SC2_CURVE_LIFT_DESIGN.md §3.3).
    const wem::AnimChannel* existing = FindChannel(document.models[model], target);
    const bool keyed = existing && KeyedAnywhere(document, model, existing->id);
    if (existing && (existing->valueType != type || (keyed && !ControllerPerAnimation(document)) ||
                     (keyed && FindSubTrack(document.clips[clip], existing->id))))
        return {};
    const AnimCapture capture = CaptureClips(document, model, ClipsForTrack(document, model, clip, target, type));
    // The one key holds what the animation shows: the static rest while
    // nothing keys the track, what plays there while something does.
    const std::vector<u8> rest = keyed ? SampleChannel(document, model, *existing, PoseTime{clip, 0, 0})
                                       : RestsOf(document, model, target, type).unkeyed;
    Detach(document, model, clip);
    wem::Model& owner = document.models[model];
    if (!FindChannel(owner, target)) {
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target = target;
        made.valueType = type;
        owner.animChannels.add(made);
    }
    const wem::AnimChannel channel = *FindChannel(owner, target);
    wem::SubTrack track;
    track.channel = channel.id;
    track.interp = NewController(target, type);
    KeyAny(track, type, 0, rest, rest, false);
    ConvertTrack(track, type, to);
    EditedContainer(document.clips[clip]).subTracks.push_back(std::move(track));
    HoldOtherAnimations(document, model, clip, channel.id, keyed);
    return DiffClips(document, model, capture);
}

// ---- A default value, in many animations (CURVE §7.3) -------------------------------------------

namespace {

/// Whether `SetTrackDefault` may write @p target in @p clip at all.
bool TakesDefault(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target) {
    return IsModelClip(document, model, clip) && !IsGlobalLoop(document.clips[clip]) &&
           CanKeyTrack(document, model, clip, target).ok();
}

} // namespace

std::vector<u32> AnimationsNamed(const wem::Document& document, u32 model, std::string_view token) {
    const auto lowered = [](std::string_view text) {
        std::string out(text);
        for (char& c : out)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    // A word is typed with a space after it as often as not.
    const usize first = token.find_first_not_of(' ');
    const std::string needle =
        first == std::string_view::npos ? std::string() : lowered(token.substr(first, token.find_last_not_of(' ') - first + 1));
    std::vector<u32> clips;
    for (const u32 clip : ListTimelineClips(document, model).animations)
        if (needle.empty() || lowered(document.clips[clip].name).find(needle) != std::string::npos)
            clips.push_back(clip);
    return clips;
}

bool ChangesIn(const wem::Document& document, u32 clip, u32 channel) {
    if (clip >= document.clips.size())
        return false;
    const wem::Clip& source = document.clips[clip];
    const wem::SubTrack* track = FindSubTrack(source, channel);
    if (!track || track->times.empty())
        return false;
    // A key's value leads its tangents.
    const usize stride = track->values.size() / track->times.size();
    const usize size = stride / std::max<usize>(wem::ValuesPerKey(track->interp), 1);
    const u8* first = nullptr;
    for (usize k = 0; k < track->times.size(); ++k) {
        if (!IsGlobalLoop(source) && !Inside(track->times[k], source))
            continue;
        const u8* at = track->values.data() + k * stride;
        if (!first)
            first = at;
        else if (std::memcmp(first, at, size) != 0)
            return true;
    }
    return false;
}

DefaultEffect PreviewTrackDefault(const wem::Document& document, u32 model, std::span<const u32> clips,
                                  std::span<const wem::TrackTarget> targets, bool replace) {
    DefaultEffect effect;
    if (model >= document.models.size())
        return effect;
    for (const u32 clip : clips) {
        bool set = false;
        bool animated = false;
        for (const wem::TrackTarget& target : targets) {
            if (!TakesDefault(document, model, clip, target))
                continue;
            const wem::AnimChannel* channel = FindChannel(document.models[model], target);
            const bool changes = channel && ChangesIn(document, clip, channel->id);
            if (changes) {
                animated = true;
                for (const f32 t : FindSubTrack(document.clips[clip], channel->id)->times)
                    effect.keys += Inside(t, document.clips[clip]) ? 1u : 0u;
            }
            set = set || !changes || replace;
        }
        effect.set += set ? 1u : 0u;
        effect.animated += animated ? 1u : 0u;
    }
    return effect;
}

AnimEdit SetTrackDefault(wem::Document& document, u32 model, std::span<const u32> clips,
                         std::span<const wem::TrackTarget> targets, wem::geom::AttrType type,
                         std::span<const u8> value, bool replace) {
    if (model >= document.models.size() || value.size() != wem::geom::AttrTypeSize(type))
        return {};
    wem::Model& owner = document.models[model];
    // Who takes it is read off the clips as they stand: a detach keys a clip's
    // edges with what plays there, and an imported default would read animated.
    struct Write {
        wem::TrackTarget target;
        std::vector<u32> clips;
    };
    std::vector<Write> writes;
    std::vector<u32> touched;
    for (const wem::TrackTarget& target : targets) {
        if (target.kind == wem::TrackTarget::Kind::Node && target.node >= owner.nodes.size())
            continue;
        const wem::AnimChannel* channel = FindChannel(owner, target);
        if (channel && channel->valueType != type)
            continue;
        Write write{target, {}};
        for (const u32 clip : clips)
            if (TakesDefault(document, model, clip, target) &&
                (replace || !channel || !ChangesIn(document, clip, channel->id)))
                write.clips.push_back(clip);
        if (write.clips.empty())
            continue;
        // The hold keys of §7.2 may land in every other animation.
        for (const u32 clip : ClipsForTrack(document, model, write.clips.front(), target, type))
            touched.push_back(clip);
        touched.insert(touched.end(), write.clips.begin(), write.clips.end());
        writes.push_back(std::move(write));
    }
    if (writes.empty())
        return {};
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    const AnimCapture capture = CaptureClips(document, model, touched);

    for (const Write& write : writes) {
        if (!FindChannel(owner, write.target)) {
            wem::AnimChannel made;
            made.id = owner.animChannels.nextFreeId();
            made.target = write.target;
            made.valueType = type;
            owner.animChannels.add(made);
        }
        const wem::AnimChannel channel = *FindChannel(owner, write.target);
        const bool wasKeyed = KeyedAnywhere(document, model, channel.id);
        // The channel's controller, read before a replace takes the last
        // sub-track that says it.
        const Controller to = ControllerOf(document, model, channel);
        const wem::Interpolation interp = ControllerFor(document, model, channel);
        const std::vector<u8> held = HeldValue(write.target, type, value);
        for (const u32 clip : write.clips) {
            Detach(document, model, clip);
            wem::SubTrack one;
            one.channel = channel.id;
            one.interp = interp;
            KeyAny(one, type, 0, held, held, false);
            ConvertTrack(one, type, to);
            if (wem::SubTrack* track = MutableTrack(document.clips[clip], channel.id))
                *track = std::move(one);
            else
                EditedContainer(document.clips[clip]).subTracks.push_back(std::move(one));
        }
        HoldOtherAnimations(document, model, write.clips.front(), channel.id, wasKeyed);
    }
    return DiffClips(document, model, capture);
}

std::vector<u32> KeyTimes(const wem::Document& document, u32 clip, u32 channel) {
    std::vector<u32> times;
    if (clip >= document.clips.size())
        return times;
    const wem::Clip& source = document.clips[clip];
    if (const wem::SubTrack* track = FindSubTrack(source, channel))
        for (const f32 t : track->times)
            if (Inside(t, source))
                times.push_back(Milliseconds(t));
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

std::optional<KeyView> ReadKey(const wem::Document& document, u32 model, u32 clip, const KeyRef& key) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return std::nullopt;
    const wem::AnimChannel* entry = document.models[model].animChannels.find(key.channel);
    const wem::SubTrack* track = FindSubTrack(document.clips[clip], key.channel);
    if (!entry || !track)
        return std::nullopt;
    const std::vector<u32> times = KeyTimes(document, clip, key.channel);
    const auto at = std::find(times.begin(), times.end(), key.ms);
    if (at == times.end())
        return std::nullopt;
    KeyView view;
    view.type = entry->valueType;
    view.controller = ControllerOfTrack(*track);
    view.index = static_cast<u32>(at - times.begin());
    view.count = static_cast<u32>(times.size());
    bool found = false;
    const wem::Clip& source = document.clips[clip];
    Typed(entry->valueType, [&](auto tag) {
        using T = decltype(tag);
        for (const CurveKey<T>& k : DecodeKeys<T>(*track)) {
            if (!Inside(k.time, source) || Milliseconds(k.time) != key.ms)
                continue;
            view.value = Stored(k.value);
            if (wem::ValuesPerKey(track->interp) == 3) {
                view.in = Stored(k.in);
                view.out = Stored(k.out);
            }
            view.tcb = k.tcb;
            found = true;
            break;
        }
    });
    return found ? std::optional<KeyView>(std::move(view)) : std::nullopt;
}

bool WriteKeyValue(wem::Document& document, u32 model, u32 clip, const KeyRef& key,
                   std::span<const u8> value) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || !HasKey(document, clip, key))
        return false;
    const wem::AnimChannel* entry = document.models[model].animChannels.find(key.channel);
    if (!entry || value.size() != wem::geom::AttrTypeSize(entry->valueType))
        return false;
    const wem::geom::AttrType type = entry->valueType;
    Detach(document, model, clip);
    wem::SubTrack* track = MutableTrack(document.clips[clip], key.channel);
    if (!track)
        return false;
    // The key is there, so this replaces it: §3.5's value change.
    const std::vector<u8> held = HeldValue(entry->target, type, value);
    KeyAny(*track, type, key.ms, held, held, false);
    return true;
}

bool WriteKeyTangents(wem::Document& document, u32 model, u32 clip, const KeyRef& key,
                      std::span<const u8> in, std::span<const u8> out) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || !HasKey(document, clip, key))
        return false;
    const wem::AnimChannel* entry = document.models[model].animChannels.find(key.channel);
    const wem::SubTrack* current = FindSubTrack(document.clips[clip], key.channel);
    if (!entry || !current || entry->valueType == wem::geom::AttrType::Quat)
        return false;
    const Controller controller = ControllerOfTrack(*current);
    if (controller != Controller::Hermite && controller != Controller::Bezier)
        return false;
    const usize size = wem::geom::AttrTypeSize(entry->valueType);
    if (in.size() != size || out.size() != size)
        return false;
    const wem::geom::AttrType type = entry->valueType;
    Detach(document, model, clip);
    wem::SubTrack* track = MutableTrack(document.clips[clip], key.channel);
    if (!track)
        return false;
    bool wrote = false;
    Typed(type, [&](auto tag) {
        using T = decltype(tag);
        std::vector<CurveKey<T>> keys = DecodeKeys<T>(*track);
        for (CurveKey<T>& k : keys) {
            if (Milliseconds(k.time) != key.ms)
                continue;
            k.in = Loaded<T>(in);
            k.out = Loaded<T>(out);
            wrote = true;
            break;
        }
        if (wrote)
            EncodeKeys(*track, keys);
    });
    return wrote;
}

bool WriteKeyTcb(wem::Document& document, u32 model, u32 clip, const KeyRef& key, const Vector3f& tcb) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || !HasKey(document, clip, key))
        return false;
    const wem::AnimChannel* entry = document.models[model].animChannels.find(key.channel);
    const wem::SubTrack* current = FindSubTrack(document.clips[clip], key.channel);
    if (!entry || !current || ControllerOfTrack(*current) != Controller::Tcb)
        return false;
    const wem::geom::AttrType type = entry->valueType;
    const Vector3f clamped{std::clamp(tcb.x, -1.0f, 1.0f), std::clamp(tcb.y, -1.0f, 1.0f),
                           std::clamp(tcb.z, -1.0f, 1.0f)};
    Detach(document, model, clip);
    wem::SubTrack* track = MutableTrack(document.clips[clip], key.channel);
    if (!track)
        return false;
    bool wrote = false;
    Typed(type, [&](auto tag) {
        using T = decltype(tag);
        std::vector<CurveKey<T>> keys = DecodeKeys<T>(*track);
        for (CurveKey<T>& k : keys) {
            if (Milliseconds(k.time) != key.ms)
                continue;
            k.tcb = clamped;
            wrote = true;
            break;
        }
        if (wrote)
            EncodeKeys(*track, keys);
    });
    return wrote;
}

AnimEdit SmoothKeys(wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || keys.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const u32 channel : ChannelsOf(keys)) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(document.clips[clip], channel);
        if (!entry || !track)
            continue;
        const Controller controller = ControllerOfTrack(*track);
        if (controller != Controller::Hermite && controller != Controller::Bezier)
            continue;
        const std::vector<u32> smoothing = TimesOn(keys, channel);
        Typed(entry->valueType, [&](auto tag) {
            using T = decltype(tag);
            std::vector<CurveKey<T>> decoded = DecodeKeys<T>(*track);
            for (usize i = 0; i < decoded.size(); ++i) {
                if (!Holds(smoothing, Milliseconds(decoded[i].time)))
                    continue;
                if constexpr (std::is_same_v<T, Quaternion>)
                    DeriveSquadPoints(decoded, i);
                else
                    SmoothTangents(track->interp, decoded, i);
            }
            EncodeKeys(*track, decoded);
        });
    }
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit

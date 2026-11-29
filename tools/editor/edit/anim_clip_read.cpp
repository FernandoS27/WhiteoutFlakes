// The Animations workspace's edits, reading a timeline (anim_edits.h).

#include "edit/anim_clip_read.h"

#include "edit/anim_channels.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_keys.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <array>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using anim_detail::Inside;
using anim_detail::LaneBit;

TimelineClips ListTimelineClips(const wem::Document& document, u32 model) {
    TimelineClips out;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        (IsGlobalLoop(clip) ? out.globalLoops : out.animations).push_back(c);
    }
    return out;
}

bool IsModelClip(const wem::Document& document, u32 model, u32 clip) {
    return clip < document.clips.size() && document.clips[clip].model == model;
}

u32 ClipOfSequence(std::span<const u32> clipSequence, i32 sequence) {
    if (sequence < 0)
        return wem::kInvalidIndex;
    for (u32 c = 0; c < clipSequence.size(); ++c)
        if (clipSequence[c] == static_cast<u32>(sequence))
            return c;
    return wem::kInvalidIndex;
}

u8 TrsBit(const wem::AnimChannel& channel) {
    if (channel.target.kind != wem::TrackTarget::Kind::Node)
        return 0;
    switch (channel.target.channel) {
    case wem::Channel::Translation:
        return kTrsTranslation;
    case wem::Channel::Rotation:
        return kTrsRotation;
    case wem::Channel::Scale:
        return kTrsScale;
    default:
        return 0;
    }
}

namespace anim_detail {

/// Whether a key at @p t (seconds) is one of the clip's own: inside
/// `[0, duration]` once both are whole milliseconds.
bool Inside(f32 t, const wem::Clip& clip) {
    return t > -0.0005f && Milliseconds(t) <= ClipMs(clip);
}

} // namespace anim_detail

u32 TrsKeyCount(const wem::Document& document, u32 model, u32 clip) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return 0;
    const wem::Clip& source = document.clips[clip];
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    u32 keys = 0;
    for (const wem::SubTrackContainer& container : source.containers) {
        for (const wem::SubTrack& track : container.subTracks) {
            const wem::AnimChannel* channel = table.find(track.channel);
            if (!channel || TrsBit(*channel) == 0)
                continue;
            for (const f32 t : track.times)
                keys += Inside(t, source) ? 1u : 0u;
        }
    }
    return keys;
}

std::vector<TrackColumn> BuildTrackColumns(const wem::Document& document, u32 model, u32 clip,
                                           std::span<const u32> nodes, u8 filter) {
    std::vector<TrackColumn> columns;
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || nodes.empty())
        return columns;
    const wem::Clip& source = document.clips[clip];
    const wem::AnimChannelTable& table = document.models[model].animChannels;

    std::map<u32, TrackColumn> byMs;
    for (const wem::AnimChannel& channel : table.channels) {
        const u8 bit = TrsBit(channel) & filter;
        if (bit == 0 ||
            std::find(nodes.begin(), nodes.end(), channel.target.node) == nodes.end())
            continue;
        const wem::SubTrack* track = FindSubTrack(source, channel.id);
        if (!track)
            continue;
        for (const f32 t : track->times) {
            if (!Inside(t, source))
                continue;
            TrackColumn& column = byMs[Milliseconds(t)];
            column.kinds |= bit;
            auto holder = std::find_if(column.holders.begin(), column.holders.end(),
                                       [&](const ColumnHolder& h) { return h.node == channel.target.node; });
            if (holder == column.holders.end())
                column.holders.push_back({channel.target.node, bit});
            else
                holder->kinds |= bit;
        }
    }
    columns.reserve(byMs.size());
    for (auto& [ms, column] : byMs) {
        column.ms = ms;
        std::sort(column.holders.begin(), column.holders.end(),
                  [](const ColumnHolder& a, const ColumnHolder& b) { return a.node < b.node; });
        columns.push_back(std::move(column));
    }
    return columns;
}

namespace anim_detail {

/// The lane @p channel draws in among @p lanes, narrowed by @p filter; 0 for
/// a channel that is none of them.
u8 LaneBit(std::span<const TrackLane> lanes, const wem::AnimChannel& channel, u8 filter) {
    for (const TrackLane& lane : lanes)
        if (SameTarget(lane.target, channel.target))
            return lane.kind & filter;
    return 0;
}

} // namespace anim_detail

std::vector<TrackColumn> BuildLaneColumns(const wem::Document& document, u32 model, u32 clip,
                                          std::span<const TrackLane> lanes, u8 filter) {
    std::vector<TrackColumn> columns;
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || lanes.empty())
        return columns;
    const wem::Clip& source = document.clips[clip];
    std::map<u32, u8> byMs;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
        const u8 bit = LaneBit(lanes, channel, filter);
        const wem::SubTrack* track = bit != 0 ? FindSubTrack(source, channel.id) : nullptr;
        if (!track)
            continue;
        for (const f32 t : track->times)
            if (Inside(t, source))
                byMs[Milliseconds(t)] |= bit;
    }
    columns.reserve(byMs.size());
    for (const auto& [ms, kinds] : byMs) {
        TrackColumn column;
        column.ms = ms;
        column.kinds = kinds;
        columns.push_back(std::move(column));
    }
    return columns;
}

std::vector<GlobalLoopNote> LaneLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                          std::span<const TrackLane> lanes, u8 filter) {
    std::vector<GlobalLoopNote> notes;
    if (model >= document.models.size() || lanes.empty())
        return notes;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
        const u8 bit = LaneBit(lanes, channel, filter);
        if (bit == 0)
            continue;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            const wem::Clip& loop = document.clips[c];
            if (c == clip || loop.model != model || !IsGlobalLoop(loop))
                continue;
            const wem::SubTrack* track = FindSubTrack(loop, channel.id);
            if (track && !track->times.empty()) {
                notes.push_back({wem::kInvalidNode, bit, c});
                break;
            }
        }
    }
    return notes;
}

std::vector<u8> TrsChannelMasks(std::span<const TrackColumn> columns, u32 nodes) {
    std::vector<u8> masks(nodes, 0);
    for (const TrackColumn& column : columns)
        for (const ColumnHolder& holder : column.holders)
            if (holder.node < nodes)
                masks[holder.node] |= holder.kinds;
    return masks;
}

std::vector<u8> KeyedAt(std::span<const TrackColumn> columns, u32 nodes, u32 ms) {
    std::vector<u8> keyed(nodes, 0);
    // Ascending by time, so the one column that can match is found rather than
    // walked to — this runs every frame while the playhead moves.
    const auto at = std::lower_bound(columns.begin(), columns.end(), ms,
                                     [](const TrackColumn& column, u32 want) {
                                         return column.ms < want;
                                     });
    if (at == columns.end() || at->ms != ms)
        return keyed;
    for (const ColumnHolder& holder : at->holders)
        if (holder.node < nodes)
            keyed[holder.node] = 1;
    return keyed;
}

std::vector<GlobalLoopNote> GlobalLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                            std::span<const u32> nodes, u8 filter) {
    std::vector<GlobalLoopNote> notes;
    if (model >= document.models.size() || nodes.empty())
        return notes;
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (const wem::AnimChannel& channel : table.channels) {
        const u8 bit = TrsBit(channel) & filter;
        if (bit == 0 ||
            std::find(nodes.begin(), nodes.end(), channel.target.node) == nodes.end())
            continue;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            const wem::Clip& loop = document.clips[c];
            if (c == clip || loop.model != model || !IsGlobalLoop(loop))
                continue;
            const wem::SubTrack* track = FindSubTrack(loop, channel.id);
            if (track && !track->times.empty()) {
                notes.push_back({channel.target.node, bit, c});
                break;
            }
        }
    }
    return notes;
}

} // namespace whiteout::flakes::edit

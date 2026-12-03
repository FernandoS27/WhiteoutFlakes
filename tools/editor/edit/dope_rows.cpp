#include "edit/dope_rows.h"

#include "edit/anim_channels.h"
#include "edit/anim_edits.h"

#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

void SortUnique(std::vector<u32>& values) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

/// @p channel's T, R or S bit, or 0 for a track that is not a node's transform.
u8 TransformBit(const wem::Model& model, u32 channel) {
    const wem::AnimChannel* found = model.animChannels.find(channel);
    if (!found || found->target.kind != wem::TrackTarget::Kind::Node)
        return 0;
    switch (found->target.channel) {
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

/// @p node's tracks @p clip keys and @p filter shows, in the track table's
/// order, then its IK group's (EDIT_MODE_LIMB_IK_DESIGN.md §3.2), once each.
std::vector<u32> KeyedTracks(const wem::Document& document, u32 model, u32 clip, u32 node, u8 filter) {
    std::vector<u32> channels;
    std::vector<TrackRow> rows = NodeTracks(document, model, node);
    for (TrackRow& row : IkTracks(document, model, node))
        rows.push_back(std::move(row));
    for (const TrackRow& row : rows) {
        if (row.channel == kNoChannel || std::find(channels.begin(), channels.end(), row.channel) != channels.end())
            continue;
        const u8 bit = TransformBit(document.models[model], row.channel);
        if (bit != 0 && (bit & filter) == 0)
            continue;
        if (!KeyTimes(document, clip, row.channel).empty())
            channels.push_back(row.channel);
    }
    return channels;
}

} // namespace

std::vector<DopeRow> DopeRowsOf(const wem::Document& document, u32 model, u32 clip, std::span<const u32> selection,
                                std::span<const u32> open, u8 filter) {
    std::vector<DopeRow> rows;
    if (model >= document.models.size() || clip >= document.clips.size())
        return rows;
    rows.push_back(DopeRow{DopeRow::Kind::Summary, ~0u, {}, false, {}});
    const u32 count = document.models[model].nodes.size();
    std::vector<u32> nodes(selection.begin(), selection.end());
    SortUnique(nodes);
    const bool every = nodes.empty();
    if (every)
        for (u32 n = 0; n < count; ++n)
            nodes.push_back(n);
    std::vector<u32> summary;
    std::vector<u32> firing;
    for (const u32 node : nodes) {
        if (node >= count)
            continue;
        const std::vector<u32> tracks = KeyedTracks(document, model, clip, node, filter);
        const bool fires = !EventTimes(document, clip, node).empty();
        if (every && tracks.empty() && !fires)
            continue;
        DopeRow row{DopeRow::Kind::Node, node, tracks, std::find(open.begin(), open.end(), node) != open.end(), {}};
        SortUnique(row.channels);
        if (fires) {
            row.events = {node};
            firing.push_back(node);
        }
        summary.insert(summary.end(), tracks.begin(), tracks.end());
        rows.push_back(std::move(row));
        if (!rows.back().open)
            continue;
        for (const u32 channel : tracks)
            rows.push_back(DopeRow{DopeRow::Kind::Track, node, {channel}, false, {}});
        if (fires)
            rows.push_back(DopeRow{DopeRow::Kind::Events, node, {}, false, {node}});
    }
    SortUnique(summary);
    rows.front().channels = std::move(summary);
    rows.front().events = std::move(firing);
    return rows;
}

std::vector<u32> RowKeyTimes(const wem::Document& document, u32 clip, const DopeRow& row) {
    std::vector<u32> times;
    for (const u32 channel : row.channels) {
        const std::vector<u32> keys = KeyTimes(document, clip, channel);
        times.insert(times.end(), keys.begin(), keys.end());
    }
    for (const u32 node : row.events) {
        const std::vector<u32> fired = EventTimes(document, clip, node);
        times.insert(times.end(), fired.begin(), fired.end());
    }
    SortUnique(times);
    return times;
}

std::vector<KeyRef> RowKeysAt(const wem::Document& document, u32 clip, const DopeRow& row, std::span<const u32> ms) {
    std::vector<u32> wanted(ms.begin(), ms.end());
    SortUnique(wanted);
    std::vector<KeyRef> keys;
    for (const u32 channel : row.channels)
        for (const u32 at : KeyTimes(document, clip, channel))
            if (std::binary_search(wanted.begin(), wanted.end(), at))
                keys.push_back(KeyRef{channel, at});
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

std::vector<EventRef> RowEventsAt(const wem::Document& document, u32 clip, const DopeRow& row,
                                  std::span<const u32> ms) {
    std::vector<u32> wanted(ms.begin(), ms.end());
    SortUnique(wanted);
    std::vector<EventRef> events;
    for (const u32 node : row.events)
        for (const u32 at : EventTimes(document, clip, node))
            if (std::binary_search(wanted.begin(), wanted.end(), at))
                events.push_back(EventRef{node, at});
    std::sort(events.begin(), events.end());
    events.erase(std::unique(events.begin(), events.end()), events.end());
    return events;
}

namespace {

/// Each row's times inside the box, for `RowKeysAt` or `RowEventsAt`.
template <class Ref, class At>
std::vector<Ref> InBox(const wem::Document& document, u32 clip, std::span<const DopeRow> rows, u32 first, u32 last,
                       f32 fromMs, f32 toMs, At at) {
    const f32 low = std::min(fromMs, toMs);
    const f32 high = std::max(fromMs, toMs);
    std::vector<Ref> found;
    for (u32 r = std::min(first, last); r <= std::max(first, last) && r < rows.size(); ++r) {
        std::vector<u32> inside;
        for (const u32 ms : RowKeyTimes(document, clip, rows[r]))
            if (static_cast<f32>(ms) >= low && static_cast<f32>(ms) <= high)
                inside.push_back(ms);
        const std::vector<Ref> those = at(document, clip, rows[r], std::span<const u32>(inside));
        found.insert(found.end(), those.begin(), those.end());
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return found;
}

} // namespace

std::vector<KeyRef> KeysInBox(const wem::Document& document, u32 clip, std::span<const DopeRow> rows, u32 first,
                              u32 last, f32 fromMs, f32 toMs) {
    return InBox<KeyRef>(document, clip, rows, first, last, fromMs, toMs, RowKeysAt);
}

std::vector<EventRef> EventsInBox(const wem::Document& document, u32 clip, std::span<const DopeRow> rows, u32 first,
                                  u32 last, f32 fromMs, f32 toMs) {
    return InBox<EventRef>(document, clip, rows, first, last, fromMs, toMs, RowEventsAt);
}

} // namespace whiteout::flakes::edit

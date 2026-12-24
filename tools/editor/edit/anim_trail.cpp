#include "edit/anim_trail.h"

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

void SortUnique(std::vector<u32>& values) {
    std::ranges::sort(values);
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

} // namespace

std::vector<std::vector<TrailSample>> SampleTrails(const wem::Document& document, u32 model,
                                                   u32 clip, std::span<const u32> nodes,
                                                   u32 stepMs) {
    std::vector<std::vector<TrailSample>> trails(nodes.size());
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || stepMs == 0)
        return trails;
    const wem::Clip& source = document.clips[clip];
    const wem::Model& shape = document.models[model];
    const u32 duration = ClipMs(source);

    // The fill, which every path shares: the extents' rule, end included.
    stepMs = std::max(stepMs, duration / kMaxTrailFill + 1);
    std::vector<u32> fill;
    for (u64 ms = 0; ms < duration; ms += stepMs)
        fill.push_back(static_cast<u32>(ms));
    fill.push_back(duration);

    // Each node's own keys, inside the clip.
    std::vector<std::vector<u32>> keys(nodes.size());
    for (usize n = 0; n < nodes.size(); ++n) {
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            const wem::AnimChannel* channel = TrsChannel(shape, nodes[n], kind);
            const wem::SubTrack* track = channel ? FindSubTrack(source, channel->id) : nullptr;
            if (!track)
                continue;
            for (const f32 t : track->times)
                if (t >= 0.0f && Milliseconds(t) <= duration)
                    keys[n].push_back(Milliseconds(t));
        }
        SortUnique(keys[n]);
    }

    std::vector<u32> times = fill;
    for (const std::vector<u32>& own : keys)
        times.insert(times.end(), own.begin(), own.end());
    SortUnique(times);

    for (const u32 ms : times) {
        // The global clock at the clip's own time, as the extents read it: a
        // global loop drawn over its own duration.
        const NodePose pose = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
        for (usize n = 0; n < nodes.size(); ++n) {
            if (nodes[n] >= pose.frame.size())
                continue;
            const bool isKey = std::ranges::binary_search(keys[n], ms);
            // A time that is only ANOTHER node's key is not this path's sample.
            if (!isKey && !std::ranges::binary_search(fill, ms))
                continue;
            const Matrix44f& frame = pose.frame[nodes[n]];
            trails[n].push_back(
                {ms, Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]}, isKey});
        }
    }
    return trails;
}

GhostTimes GhostTimesAround(std::span<const TrackColumn> columns, u32 ms, u32 count) {
    GhostTimes times;
    const auto at = std::lower_bound(columns.begin(), columns.end(), ms,
                                     [](const TrackColumn& column, u32 want) {
                                         return column.ms < want;
                                     });
    for (auto it = at; it != columns.begin() && times.before.size() < count;)
        times.before.push_back((--it)->ms);
    auto next = at;
    if (next != columns.end() && next->ms == ms)
        ++next;
    for (; next != columns.end() && times.after.size() < count; ++next)
        times.after.push_back(next->ms);
    return times;
}

GhostTimes GhostTimesStepped(u32 ms, f32 stepMs, u32 count, u32 durationMs) {
    GhostTimes times;
    if (!(stepMs > 0.0f))
        return times;
    for (u32 k = 1; k <= count; ++k) {
        const f64 back = static_cast<f64>(ms) - static_cast<f64>(stepMs) * k;
        if (back < -0.5)
            break;
        times.before.push_back(static_cast<u32>(std::max(0.0, std::round(back))));
    }
    for (u32 k = 1; k <= count; ++k) {
        const f64 ahead = static_cast<f64>(ms) + static_cast<f64>(stepMs) * k;
        if (ahead > durationMs + 0.5)
            break;
        times.after.push_back(std::min(durationMs, static_cast<u32>(std::round(ahead))));
    }
    return times;
}

TrailKey TrailKeyOf(const EditSession& session, std::span<const u32> nodes) {
    return TrailKey{&session, session.Generation(), session.Timeline().clip,
                    std::vector<u32>(nodes.begin(), nodes.end())};
}

} // namespace whiteout::flakes::edit

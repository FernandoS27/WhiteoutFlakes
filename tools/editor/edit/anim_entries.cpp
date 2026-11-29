// The Animations workspace's edits, the journal's entries (anim_edits.h).

#include "edit/anim_entries.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_edits_shared.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/detach.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using anim_detail::EditedContainer;
using anim_detail::ContainerHolding;
using anim_detail::Seconds;

// ---- The journal's entries ------------------------------------------------------------

namespace {

/// A clip's own fields: the clip with its containers left out.
wem::Clip FieldsOf(const wem::Clip& clip) {
    wem::Clip fields;
    fields.name = clip.name;
    fields.model = clip.model;
    fields.duration = clip.duration;
    fields.looping = clip.looping;
    fields.flags = clip.flags;
    fields.events = clip.events;
    fields.native = clip.native;
    fields.bounds = clip.bounds;
    fields.trackSets = clip.trackSets;
    fields.readRule = clip.readRule;
    fields.physics = clip.physics;
    return fields;
}

void WriteFields(wem::Clip& clip, const wem::Clip& fields) {
    std::vector<wem::SubTrackContainer> containers = std::move(clip.containers);
    clip = fields;
    clip.containers = std::move(containers);
}

} // namespace

namespace anim_detail {

/// Container 0: the one a Warcraft III clip has, and where a channel the clip
/// does not key yet goes (§1.1). Made when a clip has none.
wem::SubTrackContainer& EditedContainer(wem::Clip& clip) {
    if (clip.containers.empty())
        clip.containers.emplace_back();
    return clip.containers.front();
}

/// The container of @p clip that holds @p channel, or @p wanted when none does
/// (container 0 when it names none): a key goes where the channel already
/// plays, never into a second copy.
wem::SubTrackContainer& ContainerHolding(wem::Clip& clip, u32 channel, u32 wanted) {
    for (wem::SubTrackContainer& container : clip.containers)
        if (container.find(channel))
            return container;
    return wanted < clip.containers.size() ? clip.containers[wanted] : EditedContainer(clip);
}

} // namespace anim_detail

namespace {

std::vector<u32> OrderOf(const wem::Clip& clip, usize container) {
    std::vector<u32> order;
    if (container < clip.containers.size())
        for (const wem::SubTrack& track : clip.containers[container].subTracks)
            order.push_back(track.channel);
    return order;
}

const wem::SubTrack* TrackIn(const wem::Clip& clip, usize container, u32 channel) {
    return container < clip.containers.size() ? clip.containers[container].find(channel) : nullptr;
}

/// Rebuild one container in @p order: each channel's sub-track from @p changed
/// when it is there, and from the container as it stands otherwise.
void Restore(wem::Clip& clip, usize index, const std::vector<u32>& order,
             const std::vector<wem::SubTrack>& changed) {
    if (clip.containers.size() <= index)
        clip.containers.resize(index + 1);
    wem::SubTrackContainer& container = clip.containers[index];
    std::vector<wem::SubTrack> rebuilt;
    rebuilt.reserve(order.size());
    for (const u32 channel : order) {
        const auto given = std::find_if(changed.begin(), changed.end(),
                                        [&](const wem::SubTrack& t) { return t.channel == channel; });
        if (given != changed.end()) {
            rebuilt.push_back(*given);
            continue;
        }
        if (const wem::SubTrack* kept = container.find(channel))
            rebuilt.push_back(*kept);
    }
    container.subTracks = std::move(rebuilt);
}

void Step(wem::Document& document, const AnimEdit& edit, u32 model, bool forward) {
    if (model >= document.models.size())
        return;
    wem::AnimChannelTable& table = document.models[model].animChannels;
    if (forward)
        for (const wem::AnimChannel& channel : edit.appended)
            table.add(channel);
    for (usize i = 0; i < edit.clips.size(); ++i) {
        const ClipChange& change = forward ? edit.clips[i] : edit.clips[edit.clips.size() - 1 - i];
        if (change.clip >= document.clips.size())
            continue;
        wem::Clip& clip = document.clips[change.clip];
        for (const ContainerChange& container : change.containers)
            Restore(clip, container.container, forward ? container.orderAfter : container.orderBefore,
                    forward ? container.after : container.before);
        const std::optional<wem::Clip>& fields = forward ? change.fieldsAfter : change.fieldsBefore;
        if (fields)
            WriteFields(clip, *fields);
    }
    if (!forward && !edit.appended.empty() && table.channels.size() >= edit.appended.size())
        table.channels.resize(table.channels.size() - edit.appended.size());
}

} // namespace

AnimCapture CaptureClips(const wem::Document& document, u32 model, std::vector<u32> clips) {
    AnimCapture capture;
    std::sort(clips.begin(), clips.end());
    clips.erase(std::unique(clips.begin(), clips.end()), clips.end());
    for (const u32 clip : clips) {
        if (!IsModelClip(document, model, clip))
            continue;
        capture.clips.push_back(clip);
        capture.before.push_back(document.clips[clip]);
    }
    capture.channels = model < document.models.size()
                           ? static_cast<u32>(document.models[model].animChannels.channels.size())
                           : 0u;
    return capture;
}

AnimEdit DiffClips(const wem::Document& document, u32 model, const AnimCapture& capture) {
    AnimEdit edit;
    if (model < document.models.size()) {
        const auto& channels = document.models[model].animChannels.channels;
        for (usize c = capture.channels; c < channels.size(); ++c)
            edit.appended.push_back(channels[c]);
    }
    for (usize i = 0; i < capture.clips.size(); ++i) {
        const u32 index = capture.clips[i];
        if (index >= document.clips.size())
            continue;
        const wem::Clip& before = capture.before[i];
        const wem::Clip& after = document.clips[index];
        ClipChange change;
        change.clip = index;
        const usize count = std::max(before.containers.size(), after.containers.size());
        for (usize c = 0; c < count; ++c) {
            ContainerChange container;
            container.container = static_cast<u32>(c);
            container.orderBefore = OrderOf(before, c);
            container.orderAfter = OrderOf(after, c);
            for (const u32 channel : container.orderBefore) {
                const wem::SubTrack* was = TrackIn(before, c, channel);
                const wem::SubTrack* now = TrackIn(after, c, channel);
                if (!now || !wem::SameReflected(*was, *now))
                    container.before.push_back(*was);
            }
            for (const u32 channel : container.orderAfter) {
                const wem::SubTrack* was = TrackIn(before, c, channel);
                const wem::SubTrack* now = TrackIn(after, c, channel);
                if (!was || !wem::SameReflected(*was, *now))
                    container.after.push_back(*now);
            }
            if (!container.before.empty() || !container.after.empty() ||
                container.orderBefore != container.orderAfter)
                change.containers.push_back(std::move(container));
        }
        const wem::Clip fieldsBefore = FieldsOf(before);
        const wem::Clip fieldsAfter = FieldsOf(after);
        if (!wem::SameReflected(fieldsBefore, fieldsAfter)) {
            change.fieldsBefore = fieldsBefore;
            change.fieldsAfter = fieldsAfter;
        }
        if (change.containers.empty() && !change.fieldsBefore)
            continue;
        edit.clips.push_back(std::move(change));
    }
    return edit;
}

void Undo(wem::Document& document, const AnimEdit& edit, u32 model) {
    Step(document, edit, model, false);
}

void Redo(wem::Document& document, const AnimEdit& edit, u32 model) {
    Step(document, edit, model, true);
}

void Undo(wem::Document& document, const ClipAddEdit& edit, u32) {
    if (!edit.empty() && !document.clips.empty())
        document.clips.pop_back();
}

void Redo(wem::Document& document, const ClipAddEdit& edit, u32) {
    if (!edit.empty())
        document.clips.push_back(edit.clip);
}

void Undo(wem::Document& document, const ClipRemoveEdit& edit, u32 model) {
    if (edit.empty() || edit.index > document.clips.size())
        return;
    document.clips.insert(document.clips.begin() + edit.index, edit.clip);
    document.animSets = edit.setsBefore;
    for (u32 m = 0; m < edit.posesBefore.size() && m < document.models.size(); ++m)
        document.models[m].testPoses = edit.posesBefore[m];
}

void Redo(wem::Document& document, const ClipRemoveEdit& edit, u32 model) {
    if (edit.empty() || edit.index >= document.clips.size())
        return;
    document.clips.erase(document.clips.begin() + edit.index);
    document.animSets = edit.setsAfter;
    for (u32 m = 0; m < edit.posesAfter.size() && m < document.models.size(); ++m)
        document.models[m].testPoses = edit.posesAfter[m];
}

// ---- Detach (§1.5) ---------------------------------------------------------------------

namespace anim_detail {

f32 Seconds(i64 ms) {
    return static_cast<f32>(ms) / 1000.0f;
}

} // namespace anim_detail

bool OnImportedTimeline(const wem::Clip& clip) {
    return wem::OnImportedTimeline(clip);
}

void Detach(wem::Document& document, u32 model, u32 clip) {
    wem::DetachClip(document, model, clip);
}

} // namespace whiteout::flakes::edit

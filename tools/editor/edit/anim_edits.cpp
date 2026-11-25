#include "edit/anim_edits.h"

#include "edit/anim_sample.h"

#include "edit/anim_curves.h"
#include "edit/edit_scope.h"

#include <whiteout/models/wem/anim/detach.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <type_traits>

namespace whiteout::flakes::edit {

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

namespace {

/// Whether a key at @p t (seconds) is one of the clip's own: inside
/// `[0, duration]` once both are whole milliseconds.
bool Inside(f32 t, const wem::Clip& clip) {
    return t > -0.0005f && Milliseconds(t) <= ClipMs(clip);
}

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

} // namespace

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

namespace {

/// The lane @p channel draws in among @p lanes, narrowed by @p filter; 0 for
/// a channel that is none of them.
u8 LaneBit(std::span<const TrackLane> lanes, const wem::AnimChannel& channel, u8 filter) {
    for (const TrackLane& lane : lanes)
        if (SameTarget(lane.target, channel.target))
            return lane.kind & filter;
    return 0;
}

} // namespace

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
wem::SubTrackContainer& ContainerHolding(wem::Clip& clip, u32 channel, u32 wanted = 0) {
    for (wem::SubTrackContainer& container : clip.containers)
        if (container.find(channel))
            return container;
    return wanted < clip.containers.size() ? clip.containers[wanted] : EditedContainer(clip);
}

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

namespace {

f32 Seconds(i64 ms) {
    return static_cast<f32>(ms) / 1000.0f;
}

} // namespace

bool OnImportedTimeline(const wem::Clip& clip) {
    return wem::OnImportedTimeline(clip);
}

void Detach(wem::Document& document, u32 model, u32 clip) {
    wem::DetachClip(document, model, clip);
}

// ---- Clips (§7) --------------------------------------------------------------------------

ClipAddEdit AddClip(wem::Document& document, u32 model, const NewClip& spec) {
    ClipAddEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Clip clip;
    clip.name = spec.name;
    clip.model = model;
    clip.duration = Seconds(Milliseconds(spec.duration));
    clip.looping = spec.globalLoop ? true : spec.looping;
    if (spec.globalLoop)
        clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
    // A clip made here is read as the main profile's game reads one.
    clip.readRule = wem::RuleOf(wem::GameOf(document.defaultProfile));
    clip.containers.emplace_back();
    // A global loop plays over whatever animation runs, so it abstains where
    // it keys nothing, as every importer makes one.
    clip.containers.front().concurrent = spec.globalLoop;
    edit.clip = clip;
    document.clips.push_back(std::move(clip));
    return edit;
}

ClipAddEdit DuplicateClip(wem::Document& document, u32 model, u32 clip, const std::string& name) {
    ClipAddEdit edit;
    if (!IsModelClip(document, model, clip) || IsGlobalLoop(document.clips[clip]))
        return edit;
    // Detached on a copy of the document's clip list, so the original keeps
    // its window: the copy is an editor clip from the start (§7.4).
    document.clips.push_back(document.clips[clip]);
    const u32 copy = static_cast<u32>(document.clips.size() - 1);
    Detach(document, model, copy);
    document.clips[copy].name = name;
    edit.clip = document.clips[copy];
    return edit;
}

ClipRemoveEdit RemoveClip(wem::Document& document, u32 model, u32 clip) {
    ClipRemoveEdit edit;
    if (!IsModelClip(document, model, clip))
        return edit;
    edit.index = clip;
    edit.clip = document.clips[clip];
    edit.setsBefore = document.animSets;
    for (wem::AnimSet& set : document.animSets) {
        std::erase_if(set.byTag, [clip](const wem::AnimTag& row) { return row.clip == clip; });
        for (wem::AnimTag& row : set.byTag)
            if (row.clip != wem::kInvalidIndex && row.clip > clip)
                --row.clip;
    }
    edit.setsAfter = document.animSets;
    // The saved test poses name their base the same way the tag rows do
    // (§11.5): a pose ON the removed clip falls back to rest rather than to
    // whichever animation slid into its index. Every model's, because the clip
    // list is the document's and the indices past this one move for all.
    for (wem::Model& each : document.models) {
        std::vector<wem::TestPose>& poses = each.testPoses;
        edit.posesBefore.push_back(poses);
        for (wem::TestPose& pose : poses) {
            if (pose.clip == clip) {
                pose.clip = wem::kInvalidIndex;
                pose.timeMs = 0.0f;
            } else if (pose.clip != wem::kInvalidIndex && pose.clip > clip) {
                --pose.clip;
            }
        }
        edit.posesAfter.push_back(poses);
    }
    document.clips.erase(document.clips.begin() + clip);
    return edit;
}

namespace {

/// One clip's fields rewritten by @p write, as one entry.
template <class Write>
AnimEdit EditFields(wem::Document& document, u32 model, u32 clip, Write&& write) {
    if (!IsModelClip(document, model, clip))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    write(document.clips[clip]);
    return DiffClips(document, model, capture);
}

} // namespace

AnimEdit SetClipName(wem::Document& document, u32 model, u32 clip, const std::string& name) {
    if (!IsModelClip(document, model, clip))
        return {};
    // The bake settings that name it follow it (EDIT_MODE_PHYSICS_BAKE_DESIGN.md
    // §7.2): *Comes from* and *Goes to* name clips as the games do.
    const std::string was = document.clips[clip].name;
    std::vector<u32> clips{clip};
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const std::optional<wem::ClipPhysics>& physics = document.clips[c].physics;
        if (c != clip && document.clips[c].model == model && physics &&
            (physics->comesFromClip == was || physics->goesToClip == was))
            clips.push_back(c);
    }
    const AnimCapture capture = CaptureClips(document, model, clips);
    document.clips[clip].name = name;
    for (const u32 c : clips)
        if (std::optional<wem::ClipPhysics>& physics = document.clips[c].physics; c != clip && physics) {
            if (physics->comesFromClip == was)
                physics->comesFromClip = name;
            if (physics->goesToClip == was)
                physics->goesToClip = name;
        }
    return DiffClips(document, model, capture);
}

AnimEdit SwapClips(wem::Document& document, u32 model, u32 clip, u32 with) {
    if (clip == with || !IsModelClip(document, model, clip) || !IsModelClip(document, model, with) ||
        wem::IsGlobalLoop(document.clips[clip]) != wem::IsGlobalLoop(document.clips[with]))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip, with});
    Detach(document, model, clip);
    Detach(document, model, with);
    std::swap(document.clips[clip], document.clips[with]);
    std::swap(document.clips[clip].name, document.clips[with].name);
    return DiffClips(document, model, capture);
}

namespace {

/// Each clip to its index in @p remap, and every row and pose that names one
/// along with it.
void Permute(wem::Document& document, const std::vector<u32>& remap) {
    if (remap.size() != document.clips.size())
        return;
    std::vector<wem::Clip> clips(document.clips.size());
    for (u32 c = 0; c < remap.size(); ++c)
        clips[remap[c]] = std::move(document.clips[c]);
    document.clips = std::move(clips);
    const auto follow = [&](u32& clip) {
        if (clip < remap.size())
            clip = remap[clip];
    };
    for (wem::AnimSet& set : document.animSets)
        for (wem::AnimTag& row : set.byTag)
            follow(row.clip);
    for (wem::Model& each : document.models)
        for (wem::TestPose& pose : each.testPoses)
            follow(pose.clip);
}

} // namespace

void Undo(wem::Document& document, const ClipOrderEdit& edit, u32) {
    std::vector<u32> back(edit.remap.size());
    for (u32 c = 0; c < edit.remap.size(); ++c)
        back[edit.remap[c]] = c;
    Permute(document, back);
}

void Redo(wem::Document& document, const ClipOrderEdit& edit, u32) {
    Permute(document, edit.remap);
}

ClipOrderEdit ReorderClips(wem::Document& document, u32 model, std::span<const u32> order) {
    // Ascending: the places each kind holds, which it fills again.
    const TimelineClips places = ListTimelineClips(document, model);
    std::vector<u32> sorted(order.begin(), order.end());
    std::sort(sorted.begin(), sorted.end());
    std::vector<u32> all = places.all();
    std::sort(all.begin(), all.end());
    if (sorted != all)
        return {};
    TimelineClips wanted;
    for (const u32 c : order)
        (IsGlobalLoop(document.clips[c]) ? wanted.globalLoops : wanted.animations).push_back(c);
    if (wanted.animations == places.animations && wanted.globalLoops == places.globalLoops)
        return {};
    ClipOrderEdit edit;
    edit.remap.resize(document.clips.size());
    for (u32 c = 0; c < edit.remap.size(); ++c)
        edit.remap[c] = c;
    for (usize k = 0; k < wanted.animations.size(); ++k)
        edit.remap[wanted.animations[k]] = places.animations[k];
    for (usize k = 0; k < wanted.globalLoops.size(); ++k)
        edit.remap[wanted.globalLoops[k]] = places.globalLoops[k];
    Permute(document, edit.remap);
    return edit;
}

std::vector<u32> MovedOrder(std::span<const u32> list, std::span<const u32> moving, usize at) {
    const auto moves = [&](u32 c) { return std::find(moving.begin(), moving.end(), c) != moving.end(); };
    std::vector<u32> out;
    std::vector<u32> run;
    usize place = 0;
    for (usize k = 0; k < list.size(); ++k) {
        if (k == at)
            place = out.size();
        (moves(list[k]) ? run : out).push_back(list[k]);
    }
    if (at >= list.size())
        place = out.size();
    out.insert(out.begin() + static_cast<std::ptrdiff_t>(place), run.begin(), run.end());
    return out;
}

std::vector<u32> NudgedOrder(std::span<const u32> list, std::span<const u32> moving, i32 step) {
    std::vector<u32> out(list.begin(), list.end());
    if (out.size() < 2)
        return out;
    const auto moves = [&](u32 c) { return std::find(moving.begin(), moving.end(), c) != moving.end(); };
    // From the end it moves toward, so a run steps past its neighbour whole.
    if (step < 0) {
        for (usize k = 1; k < out.size(); ++k)
            if (moves(out[k]) && !moves(out[k - 1]))
                std::swap(out[k], out[k - 1]);
    } else if (step > 0) {
        for (usize k = out.size() - 1; k-- > 0;)
            if (moves(out[k]) && !moves(out[k + 1]))
                std::swap(out[k], out[k + 1]);
    }
    return out;
}

AnimEdit SetClipLooping(wem::Document& document, u32 model, u32 clip, bool looping) {
    return EditFields(document, model, clip, [&](wem::Clip& c) { c.looping = looping; });
}

AnimEdit SetClipMoveSpeed(wem::Document& document, u32 model, u32 clip, f32 speed) {
    return EditFields(document, model, clip, [&](wem::Clip& c) { wem::SetClipMoveSpeed(c, speed); });
}

AnimEdit SetClipRarity(wem::Document& document, u32 model, u32 clip, f32 rarity) {
    return EditFields(document, model, clip, [&](wem::Clip& c) { wem::SetClipRarity(c, rarity); });
}

namespace {

constexpr wem::ClipFlags kAlwaysGlobal =
    wem::ClipFlags::AutoPlay | wem::ClipFlags::Persistent | wem::ClipFlags::WorldClocked;
constexpr i64 kGlobalInPreviewer = 0x8; // SEQS's own bit, kept in the bag

} // namespace

Sc2SequenceFields Sc2FieldsOf(const wem::Clip& clip) {
    Sc2SequenceFields fields;
    fields.alwaysGlobal = wem::hasFlag(clip.flags, wem::ClipFlags::AutoPlay);
    fields.globalInPreviewer = (clip.native.value("m3SeqFlags", 0) & kGlobalInPreviewer) != 0;
    fields.blendMs = static_cast<u32>(clip.native.value("blendTime", 100));
    fields.replayStart = static_cast<u32>(clip.native.value("m3ReplayStart", 1));
    fields.replayEnd = static_cast<u32>(clip.native.value("m3ReplayEnd", 1));
    return fields;
}

AnimEdit SetClipSc2Fields(wem::Document& document, u32 model, u32 clip, const Sc2SequenceFields& fields) {
    return EditFields(document, model, clip, [&](wem::Clip& c) {
        c.flags = fields.alwaysGlobal ? c.flags | kAlwaysGlobal
                                      : static_cast<wem::ClipFlags>(static_cast<u32>(c.flags) &
                                                                    ~static_cast<u32>(kAlwaysGlobal));
        const i64 bits = c.native.value("m3SeqFlags", 0);
        c.native.set("m3SeqFlags", fields.globalInPreviewer ? bits | kGlobalInPreviewer : bits & ~kGlobalInPreviewer);
        c.native.set("blendTime", static_cast<i64>(fields.blendMs));
        c.native.set("m3ReplayStart", static_cast<i64>(fields.replayStart));
        c.native.set("m3ReplayEnd", static_cast<i64>(fields.replayEnd));
    });
}

namespace {

/// Keys past @p endMs erased, the curve first keyed at @p endMs by the exact
/// split of the span it falls in (§7.5). Returns how many keys went.
template <class T>
u32 TrimTrack(wem::SubTrack& track, u32 endMs) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.empty())
        return 0;
    // Past as validate counts it, not by the whole millisecond.
    const auto past = [&](const CurveKey<T>& key) { return key.time > Seconds(endMs) + 1e-4f; };
    const auto firstPast = std::find_if(keys.begin(), keys.end(), past);
    if (firstPast == keys.end())
        return 0;
    const usize b = static_cast<usize>(firstPast - keys.begin());
    const u32 erased = static_cast<u32>(keys.size() - b);
    if (b > 0 && Milliseconds(keys[b - 1].time) != endMs) {
        CurveKey<T>& a = keys[b - 1];
        CurveKey<T>& after = keys[b];
        const f32 u = std::clamp((Seconds(endMs) - a.time) / (after.time - a.time), 0.0f, 1.0f);
        CurveKey<T> cut = SplitSpan(track.interp, a, after, u);
        cut.time = Seconds(endMs);
        cut.out = FlatTangent(track.interp, cut.value);
        keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(b), keys.end());
        keys.push_back(cut);
        if constexpr (std::is_same_v<T, Quaternion>) {
            if (track.interp == wem::Interpolation::Hermite || track.interp == wem::Interpolation::Bezier)
                for (const usize i : {keys.size() - 2, keys.size() - 1})
                    if (i < keys.size())
                        DeriveSquadPoints(keys, i);
        }
    } else {
        keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(b), keys.end());
    }
    EncodeKeys(track, keys);
    return erased;
}

u32 TrimAny(wem::SubTrack& track, wem::geom::AttrType type, u32 endMs) {
    switch (type) {
    case wem::geom::AttrType::F32:
        return TrimTrack<f32>(track, endMs);
    case wem::geom::AttrType::F32x3:
        return TrimTrack<Vector3f>(track, endMs);
    case wem::geom::AttrType::F32x4:
        return TrimTrack<Vector4f>(track, endMs);
    case wem::geom::AttrType::Quat:
        return TrimTrack<Quaternion>(track, endMs);
    default: {
        const usize size = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
        usize keep = 0;
        while (keep < track.times.size() && track.times[keep] <= Seconds(endMs) + 1e-4f)
            ++keep;
        const u32 erased = static_cast<u32>(track.times.size() - keep);
        track.times.resize(keep);
        track.values.resize(keep * size);
        return erased;
    }
    }
}

/// Every time scaled by @p k and rounded to the millisecond; keys that land on
/// one millisecond merge, the earlier kept (§7.5). Returns how many merged.
u32 StretchTrack(wem::SubTrack& track, wem::geom::AttrType type, f32 k) {
    const usize size = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
    if (size == 0 || track.values.size() != track.times.size() * size)
        return 0;
    std::vector<f32> times;
    std::vector<u8> values;
    std::vector<f32> tcb;
    const bool hasTcb = !track.tcb.empty() && track.tcb.size() == 3 * track.times.size();
    u32 merged = 0;
    for (usize i = 0; i < track.times.size(); ++i) {
        const f32 t = Seconds(Milliseconds(track.times[i] * k));
        if (!times.empty() && Milliseconds(times.back()) == Milliseconds(t)) {
            ++merged;
            continue;
        }
        times.push_back(t);
        values.insert(values.end(), track.values.begin() + static_cast<std::ptrdiff_t>(i * size),
                      track.values.begin() + static_cast<std::ptrdiff_t>((i + 1) * size));
        if (hasTcb)
            tcb.insert(tcb.end(), track.tcb.begin() + static_cast<std::ptrdiff_t>(3 * i),
                       track.tcb.begin() + static_cast<std::ptrdiff_t>(3 * i + 3));
    }
    track.times = std::move(times);
    track.values = std::move(values);
    if (hasTcb) {
        // New spacing, new tangents: TCB derives them on every write (§3.3).
        track.tcb = std::move(tcb);
        Typed(type, [&](auto tag) {
            using T = decltype(tag);
            EncodeKeys(track, DecodeKeys<T>(track));
        });
    }
    return merged;
}

/// What @p track plays at 0 and at @p endMs, as @p clip reads it: two
/// elements of @p type, or none.
std::vector<u8> PlayedAtEdges(const wem::Clip& clip, const wem::SubTrack& track, wem::geom::AttrType type,
                              u32 endMs) {
    const i32 times[] = {0, static_cast<i32>(endMs)};
    const std::vector<u8> fallback(wem::geom::AttrTypeSize(type), 0);
    return wem::SampleSubTrackBatch(clip, track, type, times, fallback);
}

/// The keys of `[0, oldMs]` again from each multiple of @p oldMs below
/// @p newMs (§7.5); the caller cuts the last pass at the new end. A pass
/// starts and ends where the clip did: an edge it does not key is keyed with
/// what @p clip plays there, the span it never played flat. Where a pass ends
/// on the value the next starts on, the two share that key, the end's
/// in-tangent and the start's out-tangent, so either side plays as before. On
/// two values the seam keeps the end, and the next pass starts a millisecond
/// on, at what it played then: the exact split (§3.5). The keys past the old
/// end never played, and go: returns how many.
template <class T>
u32 RepeatTrack(const wem::Clip& clip, wem::SubTrack& track, wem::geom::AttrType type, u32 oldMs, u32 newMs) {
    const std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    std::vector<CurveKey<T>> pass;
    for (const CurveKey<T>& key : keys)
        if (Milliseconds(key.time) <= oldMs)
            pass.push_back(key);
    const u32 dropped = static_cast<u32>(keys.size() - pass.size());
    if (pass.empty())
        return dropped;
    const wem::Interpolation interp = track.interp;
    const bool start = Milliseconds(pass.front().time) != 0;
    const bool end = Milliseconds(pass.back().time) != oldMs;
    if (start || end) {
        const std::vector<u8> played = PlayedAtEdges(clip, track, type, oldMs);
        const auto edge = [&](usize at, f32 time) {
            CurveKey<T> key;
            key.time = time;
            std::memcpy(&key.value, played.data() + at * sizeof(T), sizeof(T));
            key.in = key.out = FlatTangent(interp, key.value);
            return key;
        };
        if (played.size() == 2 * sizeof(T)) {
            if (end) {
                pass.back().out = FlatTangent(interp, pass.back().value);
                pass.push_back(edge(1, Seconds(oldMs)));
            }
            if (start) {
                pass.front().in = FlatTangent(interp, pass.front().value);
                pass.insert(pass.begin(), edge(0, 0.0f));
            }
        }
    }
    std::vector<CurveKey<T>> out;
    std::vector<usize> cuts;
    for (u32 offset = 0; offset < newMs; offset += oldMs) {
        std::vector<CurveKey<T>> next = pass;
        usize from = 0;
        if (!out.empty() && Milliseconds(next.front().time) == 0 && Milliseconds(out.back().time) == offset) {
            if (std::memcmp(&out.back().value, &next.front().value, sizeof(T)) == 0) {
                out.back().out = next.front().out;
                from = 1;
            } else if (next.size() < 2 || Milliseconds(next[1].time) <= 1) {
                from = 1;
            } else {
                CurveKey<T> cut = SplitSpan(interp, next[0], next[1], 1.0f / static_cast<f32>(Milliseconds(next[1].time)));
                cut.time = Seconds(1);
                cut.in = FlatTangent(interp, cut.value);
                next[0] = cut;
                out.back().out = FlatTangent(interp, out.back().value);
                cuts.push_back(out.size());
            }
        }
        for (usize k = from; k < next.size(); ++k) {
            out.push_back(next[k]);
            out.back().time = Seconds(offset + Milliseconds(next[k].time));
        }
    }
    if constexpr (std::is_same_v<T, Quaternion>) {
        // Squad's points are derived (§3.4): the split's are, as a detach's are.
        if (interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier)
            for (const usize at : cuts) {
                DeriveSquadPoints(out, at);
                out[at].in = out[at].value;
                if (at + 1 < out.size())
                    DeriveSquadPoints(out, at + 1);
            }
    }
    EncodeKeys(track, out);
    return dropped;
}

/// `RepeatTrack` for any value type, by its bytes where no curve reads it;
/// then the last pass cut at @p newMs.
u32 RepeatAny(const wem::Clip& clip, wem::SubTrack& track, wem::geom::AttrType type, u32 oldMs, u32 newMs) {
    u32 dropped = 0;
    bool typed = false;
    Typed(type, [&](auto tag) {
        dropped = RepeatTrack<decltype(tag)>(clip, track, type, oldMs, newMs);
        typed = true;
    });
    const usize size = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
    if (!typed && size == wem::geom::AttrTypeSize(type) && track.tcb.empty() &&
        track.values.size() == track.times.size() * size) {
        // A held value: the edges keyed as above, and a seam on two values
        // held a millisecond longer, which is what it played there.
        std::vector<f32> times;
        std::vector<u8> values;
        for (usize k = 0; k < track.times.size() && Milliseconds(track.times[k]) <= oldMs; ++k) {
            times.push_back(track.times[k]);
            values.insert(values.end(), track.values.begin() + static_cast<std::ptrdiff_t>(k * size),
                          track.values.begin() + static_cast<std::ptrdiff_t>((k + 1) * size));
        }
        dropped = static_cast<u32>(track.times.size() - times.size());
        if (!times.empty()) {
            const std::vector<u8> played = PlayedAtEdges(clip, track, type, oldMs);
            if (played.size() == 2 * size && Milliseconds(times.back()) != oldMs) {
                times.push_back(Seconds(oldMs));
                values.insert(values.end(), played.begin() + static_cast<std::ptrdiff_t>(size), played.end());
            }
            if (played.size() == 2 * size && Milliseconds(times.front()) != 0) {
                times.insert(times.begin(), 0.0f);
                values.insert(values.begin(), played.begin(), played.begin() + static_cast<std::ptrdiff_t>(size));
            }
        }
        std::vector<f32> outTimes;
        std::vector<u8> outValues;
        for (u32 offset = 0; !times.empty() && offset < newMs; offset += oldMs) {
            for (usize k = 0; k < times.size(); ++k) {
                const u8* at = values.data() + k * size;
                u32 ms = offset + Milliseconds(times[k]);
                if (!outTimes.empty() && Milliseconds(outTimes.back()) >= ms) {
                    if (std::equal(at, at + size, outValues.end() - static_cast<std::ptrdiff_t>(size)))
                        continue;
                    ++ms;
                    if (k + 1 < times.size() && offset + Milliseconds(times[k + 1]) <= ms)
                        continue;
                }
                outTimes.push_back(Seconds(ms));
                outValues.insert(outValues.end(), at, at + size);
            }
        }
        track.times = std::move(outTimes);
        track.values = std::move(outValues);
    }
    TrimAny(track, type, newMs);
    return dropped;
}

/// The events of `[0, oldMs]` again from each multiple of @p oldMs, up to
/// @p newMs; one node fires once at a seam, where a pass's end is the next's start.
void RepeatEvents(std::vector<wem::ClipEvent>& events, u32 oldMs, u32 newMs) {
    std::vector<wem::ClipEvent> out;
    for (u32 offset = 0; offset < newMs; offset += oldMs) {
        for (const wem::ClipEvent& event : events) {
            const u32 at = Milliseconds(event.time);
            if (at > oldMs || offset + at > newMs)
                continue;
            const bool fired = std::any_of(out.begin(), out.end(), [&](const wem::ClipEvent& e) {
                return e.node == event.node && Milliseconds(e.time) == offset + at;
            });
            if (fired)
                continue;
            out.push_back(event);
            out.back().time = Seconds(offset + at);
        }
    }
    events = std::move(out);
}

/// The keys of a sub-track the table no longer knows, cut at @p endMs by time
/// alone: they never play, but validate counts them.
u32 TrimOrphan(wem::SubTrack& track, u32 endMs) {
    if (track.times.empty() || track.values.size() % track.times.size() != 0)
        return 0;
    const usize size = track.values.size() / track.times.size();
    usize keep = 0;
    while (keep < track.times.size() && track.times[keep] <= Seconds(endMs) + 1e-4f)
        ++keep;
    const u32 erased = static_cast<u32>(track.times.size() - keep);
    track.times.resize(keep);
    track.values.resize(keep * size);
    if (track.tcb.size() > 3 * keep)
        track.tcb.resize(3 * keep);
    return erased;
}

/// The duration change applied to @p clip alone. Returns what it erased and
/// merged; a caller that only wants to know runs it on a copy.
DurationEffect ApplyDuration(wem::Clip& clip, const wem::AnimChannelTable& table, f32 seconds,
                             DurationMode mode, bool trim) {
    DurationEffect effect;
    const u32 oldMs = ClipMs(clip);
    const u32 newMs = Milliseconds(seconds);
    if (newMs == oldMs)
        return effect;
    if (mode == DurationMode::Repeat && newMs > oldMs && oldMs > 0) {
        // A sub-track the table does not know never plays, and stays as it is.
        for (wem::SubTrackContainer& container : clip.containers)
            for (wem::SubTrack& track : container.subTracks)
                if (const wem::AnimChannel* channel = table.find(track.channel))
                    effect.erased += RepeatAny(clip, track, channel->valueType, oldMs, newMs);
        RepeatEvents(clip.events, oldMs, newMs);
    } else if (mode == DurationMode::Stretch && oldMs > 0) {
        const f32 k = static_cast<f32>(newMs) / static_cast<f32>(oldMs);
        for (wem::SubTrackContainer& container : clip.containers)
            for (wem::SubTrack& track : container.subTracks)
                if (const wem::AnimChannel* channel = table.find(track.channel))
                    effect.merged += StretchTrack(track, channel->valueType, k);
        for (wem::ClipEvent& event : clip.events)
            event.time = Seconds(Milliseconds(event.time * k));
    } else if (newMs < oldMs && trim) {
        for (wem::SubTrackContainer& container : clip.containers)
            for (wem::SubTrack& track : container.subTracks)
                if (const wem::AnimChannel* channel = table.find(track.channel))
                    effect.erased += TrimAny(track, channel->valueType, newMs);
                else
                    effect.erased += TrimOrphan(track, newMs);
        std::erase_if(clip.events, [&](const wem::ClipEvent& event) { return Milliseconds(event.time) > newMs; });
    }
    clip.duration = Seconds(newMs);
    return effect;
}

} // namespace

AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, DurationMode mode,
                         bool trim) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        Milliseconds(seconds) == ClipMs(document.clips[clip]))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    ApplyDuration(document.clips[clip], document.models[model].animChannels, seconds, mode, trim);
    return DiffClips(document, model, capture);
}

u32 KeysPastEnd(const wem::Clip& clip) {
    u32 past = 0;
    for (const wem::SubTrackContainer& container : clip.containers)
        for (const wem::SubTrack& track : container.subTracks)
            for (const f32 t : track.times)
                past += t > clip.duration + 1e-4f ? 1u : 0u;
    return past;
}

DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                               DurationMode mode, bool trim) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return {};
    wem::Document scratch;
    scratch.models.resize(model + 1);
    scratch.models[model].animChannels = document.models[model].animChannels;
    scratch.clips.push_back(document.clips[clip]);
    Detach(scratch, model, 0);
    return ApplyDuration(scratch.clips[0], scratch.models[model].animChannels, seconds, mode, trim);
}

namespace {

/// @p t mirrored in a clip @p endMs long, on the whole millisecond.
f32 Mirrored(f32 t, u32 endMs) {
    return Seconds(static_cast<i64>(endMs) - std::llround(static_cast<f64>(t) * 1000.0));
}

/// One sub-track backwards. A curve key keeps its value and trades its two
/// tangents; a Hermite derivative also changes sign, since time runs the other
/// way, and so does a TCB key's bias, which derives the same tangents. A
/// rotation's tangents are squad's points, and only trade. A held value holds
/// from its key up to the next, so backwards it holds from the next key's
/// mirror: each mirror takes the value of the key before it. The ends hold, so
/// the first key's mirror keeps its own and the start is keyed with the last
/// value; on a window that wraps (§1.5) the last carries round instead.
void ReverseTrack(wem::SubTrack& track, wem::geom::AttrType type, u32 endMs, bool wraps) {
    const usize size = wem::geom::AttrTypeSize(type);
    const usize stride = wem::ValuesPerKey(track.interp) * size;
    const usize n = track.times.size();
    if (n == 0 || size == 0 || track.values.size() != n * stride)
        return;
    const bool held = type == wem::geom::AttrType::U32 || track.interp == wem::Interpolation::Step;
    const bool smooth = !held && stride == 3 * size;
    const bool negate =
        smooth && track.interp == wem::Interpolation::Hermite && type != wem::geom::AttrType::Quat;
    const bool hasTcb = track.tcb.size() == 3 * n;
    std::vector<f32> times;
    std::vector<u8> values;
    std::vector<f32> tcb;
    const auto push = [&](f32 time, usize from) {
        times.push_back(time);
        const u8* at = track.values.data() + from * stride;
        const usize begin = values.size();
        values.insert(values.end(), at, at + size);
        if (!smooth) {
            values.insert(values.end(), at + size, at + stride);
        } else {
            values.insert(values.end(), at + 2 * size, at + 3 * size);
            values.insert(values.end(), at + size, at + 2 * size);
        }
        if (negate) {
            for (usize b = begin + size; b < values.size(); b += sizeof(f32)) {
                f32 v;
                std::memcpy(&v, values.data() + b, sizeof(f32));
                v = -v;
                std::memcpy(values.data() + b, &v, sizeof(f32));
            }
        }
        if (hasTcb)
            tcb.insert(tcb.end(), {track.tcb[3 * from], track.tcb[3 * from + 1], -track.tcb[3 * from + 2]});
    };
    if (held && !wraps && Milliseconds(track.times.back()) < endMs)
        push(0.0f, n - 1);
    for (usize k = n; k-- > 0;)
        push(Mirrored(track.times[k], endMs), !held ? k : k > 0 ? k - 1 : wraps ? n - 1 : 0);
    track.times = std::move(times);
    track.values = std::move(values);
    if (hasTcb)
        track.tcb = std::move(tcb);
}

} // namespace

AnimEdit ReverseClip(wem::Document& document, u32 model, u32 clip) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    wem::Clip& target = document.clips[clip];
    const u32 endMs = ClipMs(target);
    // Past its last key an imported global loop's kept window wraps round to
    // the first; every other clip holds (`ExportedKeys`).
    const bool wraps = target.readRule == wem::ReadRule::Wc3 && wem::KeepsWindow(target);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    std::vector<KeyMove> moves;
    for (wem::SubTrackContainer& container : target.containers) {
        for (wem::SubTrack& track : container.subTracks) {
            const wem::AnimChannel* channel = table.find(track.channel);
            if (!channel)
                continue;
            for (const f32 t : track.times)
                if (Inside(t, target))
                    moves.push_back({track.channel, Milliseconds(t), endMs - Milliseconds(t)});
            ReverseTrack(track, channel->valueType, endMs, wraps);
        }
    }
    for (wem::ClipEvent& event : target.events)
        event.time = Mirrored(event.time, endMs);
    AnimEdit edit = DiffClips(document, model, capture);
    if (!edit.empty())
        edit.moved = std::move(moves);
    return edit;
}

bool ClipNameTaken(const wem::Document& document, u32 model, u32 clip, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (c != clip && document.clips[c].model == model && document.clips[c].name == name)
            return true;
    return false;
}

// ---- Keys (§5) -----------------------------------------------------------------------------

wem::TrackTarget TrsTarget(u32 node, u8 kind) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.sub = 0;
    target.channel = kind == kTrsRotation ? wem::Channel::Rotation
                     : kind == kTrsScale  ? wem::Channel::Scale
                                          : wem::Channel::Translation;
    return target;
}

const wem::AnimChannel* TrsChannel(const wem::Model& model, u32 node, u8 kind) {
    return FindChannel(model, TrsTarget(node, kind));
}

namespace {

/// The index of the clip the export takes the merged track's clock from
/// (§1.4, `wem::ClockOwner`).
u32 ClockOwnerIndex(const wem::Document& document, u32 model, u32 channel) {
    const wem::Clip* owner = wem::ClockOwner(document, model, channel);
    return owner ? static_cast<u32>(owner - document.clips.data()) : wem::kInvalidIndex;
}

/// The controller a track keyed nowhere yet takes (CURVE §6.3): Don't
/// Interpolate for a visibility, a Link source's Enabled and an integer, the
/// on/off switches and a texture frame that hold from key to key; Linear for
/// everything else (§3.7), which a rotation spells Slerp.
wem::Interpolation NewController(const wem::TrackTarget& target, wem::geom::AttrType type) {
    if (type == wem::geom::AttrType::U32 || target.channel == wem::Channel::Visibility ||
        target.channel == wem::Channel::StageSourceEnabled)
        return wem::Interpolation::Step;
    return type == wem::geom::AttrType::Quat ? wem::Interpolation::Slerp : wem::Interpolation::Linear;
}

/// A visibility is off, on or a share between, and the game reads nothing
/// past either end: every value a key of one takes is held to [0, 1].
bool UnitRange(const wem::TrackTarget& target, wem::geom::AttrType type) {
    return type == wem::geom::AttrType::F32 && target.channel == wem::Channel::Visibility;
}

/// @p value as a key of @p target stores it (`UnitRange`).
std::vector<u8> HeldValue(const wem::TrackTarget& target, wem::geom::AttrType type, std::span<const u8> value) {
    std::vector<u8> out(value.begin(), value.end());
    if (UnitRange(target, type) && out.size() == sizeof(f32)) {
        f32 v = 0.0f;
        std::memcpy(&v, out.data(), sizeof(v));
        v = std::clamp(v, 0.0f, 1.0f);
        std::memcpy(out.data(), &v, sizeof(v));
    }
    return out;
}

/// The controller a new sub-track of @p channel takes: the one its sub-tracks
/// already have elsewhere (a controller belongs to the channel, §1.4), or a new
/// track's.
wem::Interpolation ControllerFor(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model)
            if (const wem::SubTrack* track = FindSubTrack(clip, channel.id))
                return track->interp;
    return NewController(channel.target, channel.valueType);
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

template <class T>
T Minus(const T& a, const T& b) {
    T out{};
    const f32* x = reinterpret_cast<const f32*>(&a);
    const f32* y = reinterpret_cast<const f32*>(&b);
    f32* z = reinterpret_cast<f32*>(&out);
    for (usize i = 0; i < sizeof(T) / sizeof(f32); ++i)
        z[i] = x[i] - y[i];
    return out;
}

template <class T>
T Plus(const T& a, const T& b) {
    T out{};
    const f32* x = reinterpret_cast<const f32*>(&a);
    const f32* y = reinterpret_cast<const f32*>(&b);
    f32* z = reinterpret_cast<f32*>(&out);
    for (usize i = 0; i < sizeof(T) / sizeof(f32); ++i)
        z[i] = x[i] + y[i];
    return out;
}

/// One key of @p track written as §5.3 and §3.5 say. @p endMs, when not -1,
/// is the clip's end, which a first key also keys.
template <class T>
void KeyTyped(wem::SubTrack& track, u32 ms, const T& value, const T& before, bool onCurve, i32 endMs = -1) {
    constexpr bool kQuat = std::is_same_v<T, Quaternion>;
    const wem::Interpolation interp = track.interp;
    const bool smooth = interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier;
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    const auto rederive = [&](usize i) {
        if constexpr (kQuat) {
            if (smooth)
                for (const usize k : {i - 1, i, i + 1})
                    if (k < keys.size())
                        DeriveSquadPoints(keys, k);
        }
    };

    if (keys.empty()) {
        // A first key away from 0 brings a key at 0, holding what the channel
        // showed before the edit; the end is not keyed (§5.3), unless asked.
        if (ms != 0)
            keys.push_back({0.0f, before, before, before});
        keys.push_back({Seconds(ms), value, value, value});
        if (endMs > static_cast<i32>(ms))
            keys.push_back({Seconds(static_cast<u32>(endMs)), value, value, value});
        for (usize i = 0; i < keys.size(); ++i)
            SmoothTangents(interp, keys, i);
        EncodeKeys(track, keys);
        return;
    }

    const auto same = std::find_if(keys.begin(), keys.end(),
                                   [&](const CurveKey<T>& key) { return Milliseconds(key.time) == ms; });
    if (same != keys.end()) {
        const usize i = static_cast<usize>(same - keys.begin());
        const T moved = Minus(value, same->value);
        same->value = value;
        if constexpr (!kQuat && !std::is_same_v<T, u32>) {
            // A Bezier key's handles are positions and move with it; a Hermite
            // key's tangents are derivatives and do not (§3.5).
            if (interp == wem::Interpolation::Bezier) {
                same->in = Plus(same->in, moved);
                same->out = Plus(same->out, moved);
            }
        }
        rederive(i);
        EncodeKeys(track, keys);
        return;
    }

    const f32 time = Seconds(ms);
    const usize at = static_cast<usize>(
        std::find_if(keys.begin(), keys.end(), [&](const CurveKey<T>& key) { return key.time > time; }) -
        keys.begin());
    CurveKey<T> key{time, value, value, value};
    if (onCurve && smooth && at > 0 && at < keys.size()) {
        // Inside a span: the exact split, which leaves the curve as it was.
        const f32 u = std::clamp((time - keys[at - 1].time) / (keys[at].time - keys[at - 1].time), 0.0f, 1.0f);
        key = SplitSpan(interp, keys[at - 1], keys[at], u);
        key.time = time;
        key.value = value;
    } else if (onCurve && smooth) {
        // Past an end the clip holds; a key there keeps the hold.
        key.in = key.out = FlatTangent(interp, value);
        if (at == 0)
            keys.front().in = FlatTangent(interp, keys.front().value);
        else
            keys.back().out = FlatTangent(interp, keys.back().value);
    }
    keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(at), key);
    if (!onCurve)
        SmoothTangents(interp, keys, at);
    rederive(at);
    EncodeKeys(track, keys);
}

/// One key of a value the curve code has no template for: two floats, which
/// only another game's track keys (an `.m3` layer's offset or tiling). Such a
/// stream holds no tangents, so a key is its value and nothing else: replaced
/// where one stands at @p ms, inserted in time order otherwise, and the first
/// one away from 0 brings a key at 0 holding @p before (§5.3).
void KeyPlain(wem::SubTrack& track, usize size, u32 ms, std::span<const u8> value, std::span<const u8> before,
              i32 endMs = -1) {
    if (value.size() != size || wem::ValuesPerKey(track.interp) != 1 || track.values.size() != track.times.size() * size)
        return;
    const auto put = [&](usize at, f32 time, std::span<const u8> bytes) {
        track.times.insert(track.times.begin() + static_cast<std::ptrdiff_t>(at), time);
        track.values.insert(track.values.begin() + static_cast<std::ptrdiff_t>(at * size), bytes.begin(), bytes.end());
    };
    if (track.times.empty()) {
        if (ms != 0 && before.size() == size)
            put(0, 0.0f, before);
        put(track.times.size(), Seconds(ms), value);
        if (endMs > static_cast<i32>(ms))
            put(track.times.size(), Seconds(static_cast<u32>(endMs)), value);
        return;
    }
    const f32 time = Seconds(ms);
    usize at = 0;
    for (; at < track.times.size() && track.times[at] <= time; ++at) {
        if (Milliseconds(track.times[at]) != ms)
            continue;
        std::copy(value.begin(), value.end(), track.values.begin() + static_cast<std::ptrdiff_t>(at * size));
        return;
    }
    put(at, time, value);
}

void KeyAny(wem::SubTrack& track, wem::geom::AttrType type, u32 ms, std::span<const u8> value,
            std::span<const u8> before, bool onCurve, i32 endMs = -1) {
    switch (type) {
    case wem::geom::AttrType::F32x2:
        KeyPlain(track, sizeof(Vector2f), ms, value, before, endMs);
        break;
    case wem::geom::AttrType::F32:
        KeyTyped<f32>(track, ms, Loaded<f32>(value), Loaded<f32>(before), onCurve, endMs);
        break;
    case wem::geom::AttrType::F32x3:
        KeyTyped<Vector3f>(track, ms, Loaded<Vector3f>(value), Loaded<Vector3f>(before), onCurve, endMs);
        break;
    case wem::geom::AttrType::F32x4:
        KeyTyped<Vector4f>(track, ms, Loaded<Vector4f>(value), Loaded<Vector4f>(before), onCurve, endMs);
        break;
    case wem::geom::AttrType::Quat: {
        Quaternion q = Loaded<Quaternion>(value).normalized();
        KeyTyped<Quaternion>(track, ms, q, Loaded<Quaternion>(before).normalized(), onCurve, endMs);
        break;
    }
    case wem::geom::AttrType::U32:
        KeyTyped<u32>(track, ms, Loaded<u32>(value), Loaded<u32>(before), onCurve, endMs);
        break;
    default:
        break;
    }
}

} // namespace

KeyGate CanKey(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const wem::Model& source = document.models[model];
    // A camera aimed at a target turns by the target; one aimed by its node
    // (StarCraft II's) is a bone like any other (V24).
    if (node < source.nodes.size() && source.nodes.nodes[node].kind == wem::NodeKind::Camera &&
        kind != kTrsTranslation && CameraConventionOf(DrawnProfile(document.defaultProfile)).aimsAtTarget) {
        gate.refusal = KeyRefusal::Camera;
        return gate;
    }
    return CanKeyTrack(document, model, clip, TrsTarget(node, kind));
}

KeyGate CanKeyTrack(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const wem::AnimChannel* channel = FindChannel(document.models[model], target);
    const u32 owner = channel ? ClockOwnerIndex(document, model, channel->id) : wem::kInvalidIndex;
    if (owner == wem::kInvalidIndex || owner == clip)
        return gate;
    const bool ownerLoop = IsGlobalLoop(document.clips[owner]);
    const bool clipLoop = IsGlobalLoop(document.clips[clip]);
    if (ownerLoop) {
        gate.refusal = KeyRefusal::OnGlobalLoop;
        gate.loop = owner;
    } else if (clipLoop) {
        gate.refusal = KeyRefusal::OnAnimations;
    }
    return gate;
}

std::vector<u32> DragRoots(const wem::NodeTree& tree, std::span<const u32> selected) {
    std::vector<u32> roots;
    for (const u32 node : selected) {
        if (node >= tree.size())
            continue;
        bool underSelected = false;
        for (u32 walk = tree.nodes[node].parent, guard = 0; walk < tree.size() && guard <= tree.size();
             walk = tree.nodes[walk].parent, ++guard) {
            if (std::find(selected.begin(), selected.end(), walk) != selected.end()) {
                underSelected = true;
                break;
            }
        }
        if (!underSelected)
            roots.push_back(node);
    }
    return roots;
}

u8 KindOf(KeyTool tool) {
    switch (tool) {
    case KeyTool::Rotate:
        return kTrsRotation;
    case KeyTool::Scale:
        return kTrsScale;
    default:
        return kTrsTranslation;
    }
}

std::vector<u8> SolveKey(const NodeSolveFrame& at, KeyTool tool, const Matrix44f& delta,
                         const Vector3f& factors) {
    switch (tool) {
    case KeyTool::Move: {
        const Vector3f step = StepInBasis(at, delta);
        return Stored(Vector3f{at.t.x + step.x, at.t.y + step.y, at.t.z + step.z});
    }
    case KeyTool::Rotate:
        return Stored(ComposeTurn(at.r, TurnInBasis(at, delta)));
    case KeyTool::Scale:
        return Stored(Vector3f{at.s.x * factors.x, at.s.y * factors.y, at.s.z * factors.z});
    }
    return {};
}

f32 BlendWeight(u32 ms, u32 centreMs, u32 halfMs) {
    if (halfMs == kBlendWhole)
        return 1.0f;
    const u32 distance = ms > centreMs ? ms - centreMs : centreMs - ms;
    if (halfMs == 0 || distance >= halfMs)
        return 0.0f;
    constexpr f32 kPi = 3.14159265358979323846f;
    return 0.5f * (1.0f + std::cos(kPi * static_cast<f32>(distance) / static_cast<f32>(halfMs)));
}

Matrix44f WeighDelta(const Matrix44f& delta, f32 weight) {
    // The turn is read from the linear part and slerped; the step, row 3, is
    // scaled. A gizmo hands over one or the other, never a mix that the two
    // halves would weigh differently.
    const Quaternion turn = wem::FromMatrix(delta).rotation.normalized();
    const Quaternion part = Quaternion::slerp(Quaternion::identity(), turn, weight);
    Matrix44f out = Matrix44f::rotation(part).transpose();
    for (i32 c = 0; c < 3; ++c) {
        out.data[3][c] = delta.data[3][c] * weight;
        out.data[c][3] = 0.0f;
    }
    out.data[3][3] = 1.0f;
    return out;
}

Vector3f WeighFactors(const Vector3f& factors, f32 weight) {
    return Vector3f{1.0f + (factors.x - 1.0f) * weight, 1.0f + (factors.y - 1.0f) * weight,
                    1.0f + (factors.z - 1.0f) * weight};
}

std::vector<BlendKey> BlendKeysOf(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind,
                                  u32 centreMs, u32 halfMs) {
    std::vector<BlendKey> keys;
    if (halfMs == 0 || !IsModelClip(document, model, clip) || model >= document.models.size())
        return keys;
    const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind);
    const wem::SubTrack* track = channel ? FindSubTrack(document.clips[clip], channel->id) : nullptr;
    if (track == nullptr)
        return keys;
    for (const f32 t : track->times) {
        const u32 ms = Milliseconds(t);
        if (ms == centreMs || BlendWeight(ms, centreMs, halfMs) <= 0.0f)
            continue;
        const NodePose pose = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
        BlendKey key;
        key.ms = ms;
        key.frame = SolveFrameOf(document.models[model].nodes, pose, node);
        const usize size = kind == kTrsRotation ? sizeof(Quaternion) : sizeof(Vector3f);
        key.before.resize(size);
        std::memcpy(key.before.data(),
                    kind == kTrsRotation ? static_cast<const void*>(&key.frame.r)
                    : kind == kTrsScale  ? static_cast<const void*>(&key.frame.s)
                                         : static_cast<const void*>(&key.frame.t),
                    size);
        keys.push_back(std::move(key));
    }
    return keys;
}

void WriteBlendKeys(wem::Document& document, u32 model, u32 clip, u32 node, KeyTool tool,
                    std::span<const BlendKey> keys, u32 centreMs, u32 halfMs, const Matrix44f& delta,
                    const Vector3f& factors) {
    for (const BlendKey& key : keys) {
        const f32 weight = BlendWeight(key.ms, centreMs, halfMs);
        const std::vector<u8> value =
            SolveKey(key.frame, tool, WeighDelta(delta, weight), WeighFactors(factors, weight));
        WriteKey(document, model, clip, node, KindOf(tool), key.ms, value, key.before);
    }
}

void WriteKey(wem::Document& document, u32 model, u32 clip, u32 node, u8 kind, u32 ms,
              std::span<const u8> value, std::span<const u8> before, bool onCurve, u32 container) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        node >= document.models[model].nodes.size() || !CanKey(document, model, clip, node, kind).ok())
        return;
    WriteTrackKey(document, model, clip, TrsTarget(node, kind),
                  kind == kTrsRotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3, ms, value,
                  before, onCurve, container);
}

void WriteTrackKey(wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                   wem::geom::AttrType type, u32 ms, std::span<const u8> value, std::span<const u8> before,
                   bool onCurve, u32 container) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        !CanKeyTrack(document, model, clip, target).ok())
        return;
    if (target.kind == wem::TrackTarget::Kind::Node && target.node >= document.models[model].nodes.size())
        return;
    Detach(document, model, clip);
    wem::Model& owner = document.models[model];
    const wem::AnimChannel* existing = FindChannel(owner, target);
    if (!existing) {
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target = target;
        made.valueType = type;
        owner.animChannels.add(made);
        existing = FindChannel(owner, target);
    }
    const wem::AnimChannel channel = *existing;
    const bool wasKeyed = KeyedAnywhere(document, model, channel.id);
    wem::Clip& keyed = document.clips[clip];
    wem::SubTrackContainer& into = ContainerHolding(keyed, channel.id, container);
    auto track = std::find_if(into.subTracks.begin(), into.subTracks.end(),
                              [&](const wem::SubTrack& t) { return t.channel == channel.id; });
    if (track == into.subTracks.end()) {
        wem::SubTrack made;
        made.channel = channel.id;
        made.interp = ControllerFor(document, model, channel);
        into.subTracks.push_back(std::move(made));
        track = into.subTracks.end() - 1;
    }
    // A StarCraft II track loops at its own last key, so its first one keys the
    // clip's end too: it holds there, as a Warcraft III track holds past its
    // last key, and wraps with the clip (EDIT_MODE_SC2_PROFILE_PLAN.md G-S3b).
    const i32 endMs = keyed.readRule == wem::ReadRule::Sc2 ? static_cast<i32>(ClipMs(keyed)) : -1;
    KeyAny(*track, channel.valueType, std::min(ms, ClipMs(keyed)), HeldValue(target, channel.valueType, value), before,
           onCurve, endMs);
    HoldOtherAnimations(document, model, clip, channel.id, wasKeyed);
}

std::vector<u32> ClipsForTrack(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                               wem::geom::AttrType type) {
    std::vector<u32> clips{clip};
    if (RestsOf(document, model, target, type).differ())
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == model && c != clip)
                clips.push_back(c);
    return clips;
}

void HoldOtherAnimations(wem::Document& document, u32 model, u32 clip, u32 channelId, bool wasKeyed,
                         std::optional<wem::Interpolation> interp) {
    HoldOtherAnimations(document, model, std::span<const u32>(&clip, 1), channelId, wasKeyed, interp);
}

void HoldOtherAnimations(wem::Document& document, u32 model, std::span<const u32> edited, u32 channelId,
                         bool wasKeyed, std::optional<wem::Interpolation> interp) {
    if (model >= document.models.size())
        return;
    const wem::AnimChannel* found = document.models[model].animChannels.find(channelId);
    if (!found)
        return;
    const wem::AnimChannel channel = *found;
    const u32 owner = ClockOwnerIndex(document, model, channelId);
    const bool keyed = owner != wem::kInvalidIndex;
    if (keyed == wasKeyed)
        return;
    // A global track plays in every animation on its own clock.
    if (keyed && IsGlobalLoop(document.clips[owner]))
        return;
    const TrackRests rests = RestsOf(document, model, channel, wem::GameOf(document.defaultProfile));
    if (!rests.differ())
        return;
    // What every other animation showed before the edit: the static while
    // nothing keyed the track, the keyed-elsewhere rest while something did.
    const std::vector<u8>& held = wasKeyed ? rests.keyedElsewhere : rests.unkeyed;
    // One key plays throughout whatever its controller; the channel's keeps
    // the track from reading Mixed.
    const wem::Interpolation controller = interp ? *interp : ControllerFor(document, model, channel);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& other = document.clips[c];
        if (std::find(edited.begin(), edited.end(), c) != edited.end() || other.model != model ||
            IsGlobalLoop(other) || FindSubTrack(other, channelId))
            continue;
        Detach(document, model, c);
        wem::SubTrack hold;
        hold.channel = channelId;
        hold.interp = controller;
        KeyAny(hold, channel.valueType, 0, held, held, false);
        EditedContainer(document.clips[c]).subTracks.push_back(std::move(hold));
    }
}

AnimEdit SetKeys(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter,
                 u32 ms, const NodePose& pose) {
    if (!IsModelClip(document, model, clip))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    for (const u32 node : nodes) {
        if (node >= pose.t.size())
            continue;
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            if (!(filter & kind) || !CanKey(document, model, clip, node, kind).ok())
                continue;
            const std::vector<u8> now = kind == kTrsRotation ? Stored(pose.r[node])
                                        : kind == kTrsScale  ? Stored(pose.s[node])
                                                             : Stored(pose.t[node]);
            WriteKey(document, model, clip, node, kind, ms, now, now, /*onCurve=*/true);
        }
    }
    return DiffClips(document, model, capture);
}

KeyDrag BeginKeyDrag(wem::Document& document, u32 model, u32 clip, bool detach) {
    KeyDrag drag;
    if (!IsModelClip(document, model, clip))
        return drag;
    drag.clip = clip;
    drag.before = CaptureClips(document, model, {clip});
    if (detach)
        Detach(document, model, clip);
    drag.base = document.clips[clip];
    return drag;
}

void ResetKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag) {
    if (drag.clip >= document.clips.size() || model >= document.models.size())
        return;
    document.clips[drag.clip] = drag.base;
    document.models[model].animChannels.channels.resize(drag.before.channels);
}

void CancelKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag) {
    if (drag.clip >= document.clips.size() || model >= document.models.size() || drag.before.before.empty())
        return;
    document.clips[drag.clip] = drag.before.before.front();
    document.models[model].animChannels.channels.resize(drag.before.channels);
}

// ---- The key selection (§6.4) ---------------------------------------------------------------

namespace {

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

bool Counted(const wem::AnimChannelTable& table, u32 channel, std::span<const u32> nodes, u8 filter) {
    const wem::AnimChannel* entry = table.find(channel);
    return entry && (TrsBit(*entry) & filter) != 0 &&
           std::find(nodes.begin(), nodes.end(), entry->target.node) != nodes.end();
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

AnimEdit SetController(wem::Document& document, u32 model, u32 channel, Controller to) {
    if (model >= document.models.size())
        return {};
    const wem::AnimChannel* found = document.models[model].animChannels.find(channel);
    if (!found || !ControllerAllowed(to, *found, wem::GameOf(document.defaultProfile)))
        return {};
    const wem::AnimChannel entry = *found;
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && FindSubTrack(document.clips[c], channel))
            clips.push_back(c);
    if (clips.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, clips);
    for (const u32 c : clips) {
        // A controller change is a key edit (§3.6); a global loop is never
        // detached, and converts where it is.
        Detach(document, model, c);
        wem::Clip& target = document.clips[c];
        if (to == Controller::None) {
            for (wem::SubTrackContainer& container : target.containers)
                std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return t.channel == channel; });
            continue;
        }
        if (wem::SubTrack* track = MutableTrack(target, channel))
            ConvertTrack(*track, entry.valueType, to);
    }
    return DiffClips(document, model, capture);
}

NoneEffect PreviewNone(const wem::Document& document, u32 model, u32 channel) {
    NoneEffect effect;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        const wem::SubTrack* track = FindSubTrack(clip, channel);
        if (!track || track->times.empty())
            continue;
        ++effect.clips;
        for (const f32 t : track->times)
            effect.keys += IsGlobalLoop(clip) || Inside(t, clip) ? 1u : 0u;
    }
    return effect;
}

AnimEdit AnimateTrack(wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                      wem::geom::AttrType type, Controller to) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() || to == Controller::None ||
        !ControllerAllowed(to, target, type, wem::GameOf(document.defaultProfile)) ||
        !CanKeyTrack(document, model, clip, target).ok())
        return {};
    if (target.kind == wem::TrackTarget::Kind::Node && target.node >= document.models[model].nodes.size())
        return {};
    if (const wem::AnimChannel* existing = FindChannel(document.models[model], target))
        if (existing->valueType != type || KeyedAnywhere(document, model, existing->id))
            return {};
    const AnimCapture capture = CaptureClips(document, model, ClipsForTrack(document, model, clip, target, type));
    // Nothing keys the track, so what it shows everywhere is its static rest:
    // the one key holds exactly that.
    const std::vector<u8> rest = RestsOf(document, model, target, type).unkeyed;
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
    HoldOtherAnimations(document, model, clip, channel.id, false);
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

// ---- Events (CURVE §4.11) ---------------------------------------------------------------

namespace {

bool Names(std::span<const EventRef> events, const wem::ClipEvent& event) {
    return std::find(events.begin(), events.end(), EventRef{event.node, Milliseconds(event.time)}) != events.end();
}

/// Each of @p events taken to `to(ms)` — or a copy of it, with @p copy — and
/// every two left on one time of one node under one name merged.
template <class To>
std::vector<EventRef> RetimeEvents(wem::Document& document, u32 clip, std::span<const EventRef> events, bool copy,
                                   const To& to) {
    std::vector<EventRef> landed;
    if (clip >= document.clips.size() || events.empty())
        return landed;
    std::vector<wem::ClipEvent>& list = document.clips[clip].events;
    std::vector<wem::ClipEvent> copies;
    for (wem::ClipEvent& event : list) {
        if (!Names(events, event))
            continue;
        const u32 ms = to(Milliseconds(event.time));
        wem::ClipEvent& moved = copy ? copies.emplace_back(event) : event;
        moved.time = static_cast<f32>(ms) / 1000.0f;
    }
    list.insert(list.end(), copies.begin(), copies.end());
    for (usize i = 0; i < list.size(); ++i)
        for (usize j = list.size(); j-- > i + 1;)
            if (list[j].node == list[i].node && list[j].name == list[i].name &&
                Milliseconds(list[j].time) == Milliseconds(list[i].time))
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(j));
    for (const EventRef& event : events) {
        const EventRef at{event.node, to(event.ms)};
        if (std::find(landed.begin(), landed.end(), at) == landed.end())
            landed.push_back(at);
    }
    return landed;
}

} // namespace

std::vector<u32> EventTimes(const wem::Document& document, u32 clip, u32 node) {
    std::vector<u32> times;
    if (clip >= document.clips.size())
        return times;
    for (const wem::ClipEvent& event : document.clips[clip].events)
        if (event.node == node)
            times.push_back(Milliseconds(event.time));
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

bool HasEvent(const wem::Document& document, u32 clip, const EventRef& event) {
    if (clip >= document.clips.size())
        return false;
    const std::vector<wem::ClipEvent>& list = document.clips[clip].events;
    return std::any_of(list.begin(), list.end(), [&](const wem::ClipEvent& e) {
        return e.node == event.node && Milliseconds(e.time) == event.ms;
    });
}

KeyGate CanKeyEvents(const wem::Document& document, u32 model, u32 clip, u32 node) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip)) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const bool clipLoop = IsGlobalLoop(document.clips[clip]);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& other = document.clips[c];
        if (c == clip || other.model != model ||
            std::none_of(other.events.begin(), other.events.end(),
                         [&](const wem::ClipEvent& event) { return event.node == node; }))
            continue;
        if (IsGlobalLoop(other)) {
            gate.refusal = KeyRefusal::OnGlobalLoop;
            gate.loop = c;
            return gate;
        }
        if (clipLoop)
            gate.refusal = KeyRefusal::OnAnimations;
    }
    return gate;
}

AnimEdit AddEvent(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms) {
    if (!CanKeyEvents(document, model, clip, node).ok() || node >= document.models[model].nodes.size())
        return {};
    ms = std::min(ms, ClipMs(document.clips[clip]));
    if (HasEvent(document, clip, {node, ms}))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    const wem::Node& fires = document.models[model].nodes.nodes[node];
    wem::ClipEvent event{static_cast<f32>(ms) / 1000.0f, node, fires.name, 0};
    // A StarCraft II event object's key fires its event with its option.
    if (const auto* object = std::get_if<wem::EventPayload>(&fires.payload); object && !object->sc2Event.empty()) {
        event.name = object->sc2Event;
        event.option = object->sc2Option;
    }
    document.clips[clip].events.push_back(std::move(event));
    return DiffClips(document, model, capture);
}

std::vector<EventRef> ShiftEvents(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                  i32 offsetMs, bool copy) {
    if (clip >= document.clips.size())
        return {};
    const i64 end = ClipMs(document.clips[clip]);
    return RetimeEvents(document, clip, events, copy, [&](u32 ms) {
        return static_cast<u32>(std::clamp<i64>(static_cast<i64>(ms) + offsetMs, 0, end));
    });
}

std::vector<EventRef> ScaleEventTimes(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                      i32 pivotMs, f32 factor) {
    if (clip >= document.clips.size())
        return {};
    const i64 end = ClipMs(document.clips[clip]);
    return RetimeEvents(document, clip, events, false, [&](u32 ms) {
        const f64 scaled = static_cast<f64>(pivotMs) + (static_cast<f64>(ms) - pivotMs) * factor;
        return static_cast<u32>(std::clamp<i64>(std::llround(scaled), 0, end));
    });
}

void RemoveEvents(wem::Document& document, u32 clip, std::span<const EventRef> events) {
    if (clip < document.clips.size())
        std::erase_if(document.clips[clip].events, [&](const wem::ClipEvent& event) { return Names(events, event); });
}

AnimEdit MoveEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events,
                    i32 offsetMs) {
    if (!IsModelClip(document, model, clip) || events.empty() || offsetMs == 0)
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    ShiftEvents(document, clip, events, offsetMs, false);
    return DiffClips(document, model, capture);
}

AnimEdit EraseEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events) {
    if (!IsModelClip(document, model, clip) || events.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    RemoveEvents(document, clip, events);
    return DiffClips(document, model, capture);
}

namespace {

wem::ClipEvent* FiringOf(wem::Document& document, u32 clip, const EventRef& event) {
    if (clip >= document.clips.size())
        return nullptr;
    for (wem::ClipEvent& firing : document.clips[clip].events)
        if (firing.node == event.node && Milliseconds(firing.time) == event.ms)
            return &firing;
    return nullptr;
}

} // namespace

std::optional<EventFields> EventFieldsOf(const wem::Document& document, u32 clip, const EventRef& event) {
    if (clip >= document.clips.size())
        return std::nullopt;
    const u32 model = document.clips[clip].model;
    for (const wem::ClipEvent& firing : document.clips[clip].events) {
        if (firing.node != event.node || Milliseconds(firing.time) != event.ms)
            continue;
        EventFields fields{firing.name, firing.option, firing.value, firing.extra};
        // A StarCraft II event object's keys fire what it says, as written.
        if (const wem::EventPayload* object = Sc2EventObject(document, model, firing.node)) {
            fields.name = object->sc2Event;
            fields.option = object->sc2Option;
        }
        return fields;
    }
    return std::nullopt;
}

const wem::EventPayload* Sc2EventObject(const wem::Document& document, u32 model, u32 node) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return nullptr;
    const auto* object = std::get_if<wem::EventPayload>(&document.models[model].nodes.nodes[node].payload);
    return object && !object->sc2Event.empty() ? object : nullptr;
}

AnimEdit SetEventFields(wem::Document& document, u32 model, u32 clip, const EventRef& event,
                        const EventFields& fields) {
    if (!IsModelClip(document, model, clip) || !FiringOf(document, clip, event))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    wem::ClipEvent& firing = *FiringOf(document, clip, event);
    firing.name = fields.name;
    firing.option = fields.option;
    firing.value = fields.value;
    firing.extra = fields.extra;
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit

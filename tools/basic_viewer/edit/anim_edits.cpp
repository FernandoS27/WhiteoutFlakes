#include "edit/anim_edits.h"

#include "edit/anim_curves.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <type_traits>

namespace whiteout::flakes::edit {

u32 Milliseconds(f32 seconds) {
    const f32 ms = seconds * 1000.0f;
    return ms <= 0.0f ? 0u : static_cast<u32>(ms + 0.5f);
}

u32 ClipMs(const wem::Clip& clip) {
    return Milliseconds(clip.duration);
}

bool IsGlobalLoop(const wem::Clip& clip) {
    return wem::hasFlag(clip.flags, wem::ClipFlags::AutoPlay) &&
           wem::hasFlag(clip.flags, wem::ClipFlags::WorldClocked);
}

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

const wem::SubTrack* FindSubTrack(const wem::Clip& clip, u32 channelId) {
    for (const wem::SubTrackContainer& container : clip.containers)
        if (const wem::SubTrack* track = container.find(channelId))
            return track;
    return nullptr;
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
    return fields;
}

void WriteFields(wem::Clip& clip, const wem::Clip& fields) {
    std::vector<wem::SubTrackContainer> containers = std::move(clip.containers);
    clip = fields;
    clip.containers = std::move(containers);
}

/// Container 0: the one a Warcraft III clip has, and the one the workspace
/// edits (§1.1). Made when a clip has none.
wem::SubTrackContainer& EditedContainer(wem::Clip& clip) {
    if (clip.containers.empty())
        clip.containers.emplace_back();
    return clip.containers.front();
}

std::vector<u32> OrderOf(const wem::Clip& clip) {
    std::vector<u32> order;
    if (!clip.containers.empty())
        for (const wem::SubTrack& track : clip.containers.front().subTracks)
            order.push_back(track.channel);
    return order;
}

const wem::SubTrack* TrackIn(const wem::Clip& clip, u32 channel) {
    return clip.containers.empty() ? nullptr : clip.containers.front().find(channel);
}

/// Rebuild container 0 in @p order: each channel's sub-track from @p changed
/// when it is there, and from the container as it stands otherwise.
void Restore(wem::Clip& clip, const std::vector<u32>& order, const std::vector<wem::SubTrack>& changed) {
    wem::SubTrackContainer& container = EditedContainer(clip);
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
        Restore(clip, forward ? change.orderAfter : change.orderBefore,
                forward ? change.after : change.before);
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
        change.orderBefore = OrderOf(before);
        change.orderAfter = OrderOf(after);
        for (const u32 channel : change.orderBefore) {
            const wem::SubTrack* was = TrackIn(before, channel);
            const wem::SubTrack* now = TrackIn(after, channel);
            if (!now || !wem::SameReflected(*was, *now))
                change.before.push_back(*was);
        }
        for (const u32 channel : change.orderAfter) {
            const wem::SubTrack* was = TrackIn(before, channel);
            const wem::SubTrack* now = TrackIn(after, channel);
            if (!was || !wem::SameReflected(*was, *now))
                change.after.push_back(*now);
        }
        const wem::Clip fieldsBefore = FieldsOf(before);
        const wem::Clip fieldsAfter = FieldsOf(after);
        if (!wem::SameReflected(fieldsBefore, fieldsAfter)) {
            change.fieldsBefore = fieldsBefore;
            change.fieldsAfter = fieldsAfter;
        }
        if (change.before.empty() && change.after.empty() && change.orderBefore == change.orderAfter &&
            !change.fieldsBefore)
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

void Undo(wem::Document& document, const ClipRemoveEdit& edit, u32) {
    if (edit.empty() || edit.index > document.clips.size())
        return;
    document.clips.insert(document.clips.begin() + edit.index, edit.clip);
    document.animSets = edit.setsBefore;
}

void Redo(wem::Document& document, const ClipRemoveEdit& edit, u32) {
    if (edit.empty() || edit.index >= document.clips.size())
        return;
    document.clips.erase(document.clips.begin() + edit.index);
    document.animSets = edit.setsAfter;
}

// ---- Detach (§1.5) ---------------------------------------------------------------------

namespace {

/// A key's millisecond on its clip's timeline, as the export writes a clip
/// that keeps its window: rounded on the absolute timeline, then rebased.
i32 WindowedMs(f32 seconds, i64 start) {
    const f32 absolute = seconds * 1000.0f + static_cast<f32>(start);
    const i64 ms = absolute <= 0.0f ? 0 : static_cast<i64>(static_cast<u32>(absolute + 0.5f));
    return static_cast<i32>(ms - start);
}

f32 Seconds(i64 ms) {
    return static_cast<f32>(ms) / 1000.0f;
}

/// One sub-track taken off a window `[start, start + end]`. False when it had
/// no key inside, and goes.
template <class T>
bool DetachTrack(wem::SubTrack& track, i64 start, i32 end) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.empty())
        return false;
    std::vector<CurveKey<T>> inside;
    for (CurveKey<T> key : keys) {
        const i32 ms = WindowedMs(key.time, start);
        if (ms < 0 || ms > end)
            continue;
        key.time = Seconds(ms);
        inside.push_back(key);
    }
    if (inside.empty())
        return false;

    const wem::Interpolation interp = track.interp;
    constexpr bool kQuat = std::is_same_v<T, Quaternion>;
    const bool smooth = interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier;
    const i32 firstMs = static_cast<i32>(Milliseconds(inside.front().time));
    const i32 lastMs = static_cast<i32>(Milliseconds(inside.back().time));
    const bool keyStart = firstMs != 0;
    const bool keyEnd = lastMs != end;
    bool preFirst = false; ///< A key one millisecond short of the first went in.
    if (keyStart || keyEnd) {
        CurveKey<T> edgeStart;
        CurveKey<T> edgeEnd;
        if (inside.size() == 1) {
            // One key plays throughout: the edges hold it, and so does it.
            CurveKey<T>& lone = inside.front();
            const T flat = FlatTangent(interp, lone.value);
            lone.in = lone.out = flat;
            edgeStart = edgeEnd = lone;
        } else {
            // What the renderer shows at either edge is its wrap from the last
            // key round to the first (`FindBracket`). Past the last key it runs
            // from 0 at the last key to `u` at the end: split it there, and the
            // left half ends at the new end key.
            const CurveKey<T> last = inside.back();
            const CurveKey<T> first = inside.front();
            const i32 span = (firstMs - lastMs) + end;
            const f32 u = span > 0 ? std::clamp(static_cast<f32>(end - lastMs) / static_cast<f32>(span), 0.0f, 1.0f)
                                   : 0.0f;
            if (keyEnd) {
                CurveKey<T> left = last;
                CurveKey<T> right = first;
                const CurveKey<T> cut = SplitSpan(interp, left, right, u);
                edgeEnd = cut;
                edgeEnd.out = FlatTangent(interp, cut.value);
                inside.back().out = left.out;
            }
            // Before the first key the game plays the same span measured from
            // the first key, so from `u - 1` at 0 up to 0, and then jumps to the
            // first key's value when the time reaches it (§1.5). That is the
            // span over `[u - 1, -1 / span]` up to one millisecond short of the
            // first key, and the jump in the millisecond after: every whole
            // millisecond lands where it did.
            if (keyStart && span > 0) {
                const f32 f0 = -static_cast<f32>(firstMs) / static_cast<f32>(span);
                const f32 f1 = -1.0f / static_cast<f32>(span);
                const auto [from, to] = SubSpan(interp, last, first, f0, f1);
                edgeStart = from;
                edgeStart.in = FlatTangent(interp, from.value);
                if (firstMs > 1 && interp != wem::Interpolation::Step) {
                    CurveKey<T> shortOf = to;
                    shortOf.time = Seconds(firstMs - 1);
                    shortOf.out = FlatTangent(interp, to.value);
                    inside.insert(inside.begin(), shortOf);
                    preFirst = true;
                } else {
                    edgeStart.out = FlatTangent(interp, from.value);
                }
                inside[preFirst ? 1 : 0].in = FlatTangent(interp, inside[preFirst ? 1 : 0].value);
            } else if (keyStart) {
                edgeStart = last;
                edgeStart.in = edgeStart.out = FlatTangent(interp, last.value);
            }
        }
        if (keyStart) {
            edgeStart.time = 0.0f;
            inside.insert(inside.begin(), edgeStart);
        }
        if (keyEnd) {
            edgeEnd.time = Seconds(end);
            inside.push_back(edgeEnd);
        }
        if constexpr (kQuat) {
            // Squad's control points are derived (§3.4): the new keys and their
            // neighbours re-derive; this split is not exact (§12).
            if (smooth) {
                const usize n = inside.size();
                for (const usize i : {usize{0}, usize{1}, preFirst ? usize{2} : usize{1}, n - 2, n - 1})
                    if (i < n)
                        DeriveSquadPoints(inside, i);
            }
        }
    }
    EncodeKeys(track, inside);
    return true;
}

/// A sub-track of a value type the curves do not cover, read the way
/// `EvaluateTrackU32` reads one: the first key inside before it, the last after.
bool DetachHeld(wem::SubTrack& track, wem::geom::AttrType type, i64 start, i32 end) {
    const usize size = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
    if (size == 0 || track.values.size() != track.times.size() * size)
        return false;
    std::vector<f32> times;
    std::vector<u8> values;
    for (usize k = 0; k < track.times.size(); ++k) {
        const i32 ms = WindowedMs(track.times[k], start);
        if (ms < 0 || ms > end)
            continue;
        times.push_back(Seconds(ms));
        values.insert(values.end(), track.values.begin() + static_cast<std::ptrdiff_t>(k * size),
                      track.values.begin() + static_cast<std::ptrdiff_t>((k + 1) * size));
    }
    if (times.empty())
        return false;
    if (Milliseconds(times.front()) != 0) {
        times.insert(times.begin(), 0.0f);
        values.insert(values.begin(), values.begin(), values.begin() + static_cast<std::ptrdiff_t>(size));
    }
    if (static_cast<i32>(Milliseconds(times.back())) != end) {
        times.push_back(Seconds(end));
        const std::vector<u8> last(values.end() - static_cast<std::ptrdiff_t>(size), values.end());
        values.insert(values.end(), last.begin(), last.end());
    }
    track.times = std::move(times);
    track.values = std::move(values);
    return true;
}

bool DetachAny(wem::SubTrack& track, wem::geom::AttrType type, i64 start, i32 end) {
    switch (type) {
    case wem::geom::AttrType::F32:
        return DetachTrack<f32>(track, start, end);
    case wem::geom::AttrType::F32x3:
        return DetachTrack<Vector3f>(track, start, end);
    case wem::geom::AttrType::F32x4:
        return DetachTrack<Vector4f>(track, start, end);
    case wem::geom::AttrType::Quat:
        return DetachTrack<Quaternion>(track, start, end);
    default:
        return DetachHeld(track, type, start, end);
    }
}

void EraseWindow(wem::Clip& clip) {
    std::erase_if(clip.native.entries, [](const wem::NativeBag::Entry& entry) {
        return entry.name == "intervalStart" || entry.name == "intervalEnd";
    });
}

} // namespace

bool OnImportedTimeline(const wem::Clip& clip) {
    return !IsGlobalLoop(clip) && clip.native.value("intervalStart", -1) >= 0;
}

void Detach(wem::Document& document, u32 model, u32 clip) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return;
    wem::Clip& target = document.clips[clip];
    if (!OnImportedTimeline(target))
        return;
    const i64 start = target.native.value("intervalStart", -1);
    const i64 stop = target.native.value("intervalEnd", -1);
    const i32 end = stop >= start ? static_cast<i32>(stop - start) : static_cast<i32>(ClipMs(target));
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    for (wem::SubTrackContainer& container : target.containers) {
        std::vector<wem::SubTrack> kept;
        kept.reserve(container.subTracks.size());
        for (wem::SubTrack& track : container.subTracks) {
            const wem::AnimChannel* channel = table.find(track.channel);
            // A sub-track nothing declares is left as it is: the export drops
            // it either way, and it is not this edit's to judge.
            if (!channel || DetachAny(track, channel->valueType, start, end))
                kept.push_back(std::move(track));
        }
        container.subTracks = std::move(kept);
    }
    EraseWindow(target);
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
    clip.containers.emplace_back();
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
    return EditFields(document, model, clip, [&](wem::Clip& c) { c.name = name; });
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

/// Keys past @p endMs erased, the curve first keyed at @p endMs by the exact
/// split of the span it falls in (§7.5). Returns how many keys went.
template <class T>
u32 TrimTrack(wem::SubTrack& track, u32 endMs) {
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.empty())
        return 0;
    const auto past = [&](const CurveKey<T>& key) { return Milliseconds(key.time) > endMs; };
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
        while (keep < track.times.size() && Milliseconds(track.times[keep]) <= endMs)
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

/// The duration change applied to @p clip alone. Returns what it erased and
/// merged; a caller that only wants to know runs it on a copy.
DurationEffect ApplyDuration(wem::Clip& clip, const wem::AnimChannelTable& table, f32 seconds,
                             bool stretch) {
    DurationEffect effect;
    const u32 oldMs = ClipMs(clip);
    const u32 newMs = Milliseconds(seconds);
    if (newMs == oldMs)
        return effect;
    if (stretch && oldMs > 0) {
        const f32 k = static_cast<f32>(newMs) / static_cast<f32>(oldMs);
        for (wem::SubTrackContainer& container : clip.containers)
            for (wem::SubTrack& track : container.subTracks)
                if (const wem::AnimChannel* channel = table.find(track.channel))
                    effect.merged += StretchTrack(track, channel->valueType, k);
        for (wem::ClipEvent& event : clip.events)
            event.time = Seconds(Milliseconds(event.time * k));
    } else if (newMs < oldMs) {
        for (wem::SubTrackContainer& container : clip.containers)
            for (wem::SubTrack& track : container.subTracks)
                if (const wem::AnimChannel* channel = table.find(track.channel))
                    effect.erased += TrimAny(track, channel->valueType, newMs);
        std::erase_if(clip.events, [&](const wem::ClipEvent& event) { return Milliseconds(event.time) > newMs; });
    }
    clip.duration = Seconds(newMs);
    return effect;
}

} // namespace

AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, bool stretch) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        Milliseconds(seconds) == ClipMs(document.clips[clip]))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    ApplyDuration(document.clips[clip], document.models[model].animChannels, seconds, stretch);
    return DiffClips(document, model, capture);
}

DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                               bool stretch) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return {};
    wem::Document scratch;
    scratch.models.resize(model + 1);
    scratch.models[model].animChannels = document.models[model].animChannels;
    scratch.clips.push_back(document.clips[clip]);
    Detach(scratch, model, 0);
    return ApplyDuration(scratch.clips[0], scratch.models[model].animChannels, seconds, stretch);
}

bool ClipNameTaken(const wem::Document& document, u32 model, u32 clip, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (c != clip && document.clips[c].model == model && document.clips[c].name == name)
            return true;
    return false;
}

// ---- Keys (§5) -----------------------------------------------------------------------------

const wem::AnimChannel* TrsChannel(const wem::Model& model, u32 node, u8 kind) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.node == node && channel.target.sub == 0 && TrsBit(channel) == kind)
            return &channel;
    return nullptr;
}

namespace {

/// The first of @p model's clips, in document order, that keys @p channel: the
/// clip the export takes the merged track's clock from (§1.4).
u32 ClockOwner(const wem::Document& document, u32 model, u32 channel) {
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        const wem::SubTrack* track = FindSubTrack(document.clips[c], channel);
        if (track && !track->times.empty())
            return c;
    }
    return wem::kInvalidIndex;
}

wem::Channel ChannelOf(u8 kind) {
    switch (kind) {
    case kTrsRotation:
        return wem::Channel::Rotation;
    case kTrsScale:
        return wem::Channel::Scale;
    default:
        return wem::Channel::Translation;
    }
}

/// The controller a new sub-track of @p channel takes: the one its sub-tracks
/// already have elsewhere (a controller belongs to the channel, §1.4), or
/// Linear for a channel keyed nowhere yet (§3.7) — which a rotation spells
/// Slerp.
wem::Interpolation ControllerFor(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model)
            if (const wem::SubTrack* track = FindSubTrack(clip, channel.id))
                return track->interp;
    return channel.valueType == wem::geom::AttrType::Quat ? wem::Interpolation::Slerp
                                                            : wem::Interpolation::Linear;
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

/// One key of @p track written as §5.3 and §3.5 say.
template <class T>
void KeyTyped(wem::SubTrack& track, u32 ms, const T& value, const T& before, bool onCurve) {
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
        // showed before the edit; the end is not keyed (§5.3).
        if (ms != 0)
            keys.push_back({0.0f, before, before, before});
        keys.push_back({Seconds(ms), value, value, value});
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
        if constexpr (!kQuat) {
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

void KeyAny(wem::SubTrack& track, wem::geom::AttrType type, u32 ms, std::span<const u8> value,
            std::span<const u8> before, bool onCurve) {
    switch (type) {
    case wem::geom::AttrType::F32:
        KeyTyped<f32>(track, ms, Loaded<f32>(value), Loaded<f32>(before), onCurve);
        break;
    case wem::geom::AttrType::F32x3:
        KeyTyped<Vector3f>(track, ms, Loaded<Vector3f>(value), Loaded<Vector3f>(before), onCurve);
        break;
    case wem::geom::AttrType::F32x4:
        KeyTyped<Vector4f>(track, ms, Loaded<Vector4f>(value), Loaded<Vector4f>(before), onCurve);
        break;
    case wem::geom::AttrType::Quat: {
        Quaternion q = Loaded<Quaternion>(value).normalized();
        KeyTyped<Quaternion>(track, ms, q, Loaded<Quaternion>(before).normalized(), onCurve);
        break;
    }
    default:
        break;
    }
}

/// The 3x3 linear part of @p m, as a 4x4 with no translation.
Matrix44f Linear3(const Matrix44f& m) {
    Matrix44f out = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            out.data[r][c] = m.data[r][c];
    return out;
}

/// The rotation nearest @p m (§5.1): polar decomposition by Newton's
/// iteration, `R <- (R + R⁻ᵀ) / 2`, which converges for any non-singular
/// linear part and is the identity map on a rotation.
Matrix44f NearestRotation(Matrix44f m) {
    for (i32 k = 0; k < 12; ++k) {
        const Matrix44f inverse = Matrix44f::inverse(m);
        Matrix44f next = m;
        for (i32 r = 0; r < 3; ++r)
            for (i32 c = 0; c < 3; ++c)
                next.data[r][c] = 0.5f * (m.data[r][c] + inverse.data[c][r]);
        m = next;
    }
    return m;
}

} // namespace

KeyGate CanKey(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const wem::Model& source = document.models[model];
    if (node < source.nodes.size() && source.nodes.nodes[node].kind == wem::NodeKind::Camera &&
        kind != kTrsTranslation) {
        gate.refusal = KeyRefusal::Camera;
        return gate;
    }
    const wem::AnimChannel* channel = TrsChannel(source, node, kind);
    const u32 owner = channel ? ClockOwner(document, model, channel->id) : wem::kInvalidIndex;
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
        // The origin moves by `Δt · A_t`, so the world displacement comes back
        // through A_t's inverse.
        const Vector3f d{delta.data[3][0], delta.data[3][1], delta.data[3][2]};
        const Matrix44f inverse = Matrix44f::inverse(Linear3(at.translateBasis));
        const Vector3f step = whiteout::transform_point(d, inverse);
        return Stored(Vector3f{at.t.x + step.x, at.t.y + step.y, at.t.z + step.z});
    }
    case KeyTool::Rotate: {
        // The frame's linear part is `S · R · A_r`; turning it by D about its own
        // origin is `R' = R · (A_r · D · A_r⁻¹)`, S cancelling on the left.
        const Matrix44f basis = Linear3(at.rotateBasis);
        const Matrix44f turn =
            NearestRotation(basis * Linear3(delta) * Matrix44f::inverse(basis));
        const Matrix44f rowR = Matrix44f::rotation(at.r).transpose();
        const Matrix44f next = NearestRotation(Linear3(rowR) * turn);
        const wem::Transform decomposed = wem::FromMatrix(next);
        return Stored(decomposed.rotation.normalized());
    }
    case KeyTool::Scale:
        return Stored(Vector3f{at.s.x * factors.x, at.s.y * factors.y, at.s.z * factors.z});
    }
    return {};
}

void WriteKey(wem::Document& document, u32 model, u32 clip, u32 node, u8 kind, u32 ms,
              std::span<const u8> value, std::span<const u8> before, bool onCurve) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        node >= document.models[model].nodes.size() || !CanKey(document, model, clip, node, kind).ok())
        return;
    Detach(document, model, clip);
    wem::Model& target = document.models[model];
    const wem::AnimChannel* existing = TrsChannel(target, node, kind);
    if (!existing) {
        wem::AnimChannel made;
        made.id = target.animChannels.nextFreeId();
        made.target.kind = wem::TrackTarget::Kind::Node;
        made.target.node = node;
        made.target.channel = ChannelOf(kind);
        made.valueType = kind == kTrsRotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
        target.animChannels.add(made);
        existing = TrsChannel(target, node, kind);
    }
    const wem::AnimChannel channel = *existing;
    wem::Clip& keyed = document.clips[clip];
    wem::SubTrackContainer& container = EditedContainer(keyed);
    auto track = std::find_if(container.subTracks.begin(), container.subTracks.end(),
                              [&](const wem::SubTrack& t) { return t.channel == channel.id; });
    if (track == container.subTracks.end()) {
        wem::SubTrack made;
        made.channel = channel.id;
        made.interp = ControllerFor(document, model, channel);
        container.subTracks.push_back(std::move(made));
        track = container.subTracks.end() - 1;
    }
    KeyAny(*track, channel.valueType, std::min(ms, ClipMs(keyed)), value, before, onCurve);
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

KeyDrag BeginKeyDrag(wem::Document& document, u32 model, u32 clip) {
    KeyDrag drag;
    if (!IsModelClip(document, model, clip))
        return drag;
    drag.clip = clip;
    drag.before = CaptureClips(document, model, {clip});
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
    const AnimCapture capture = CaptureClips(document, model, {clip});
    Detach(document, model, clip);
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    wem::Clip& target = document.clips[clip];
    for (const u32 channel : ChannelsOf(keys)) {
        const wem::AnimChannel* entry = table.find(channel);
        wem::SubTrack* track = MutableTrack(target, channel);
        if (!entry || !track)
            continue;
        const std::vector<u32> erasing = TimesOn(keys, channel);
        usize left = track->times.size();
        Typed(entry->valueType, [&](auto tag) { left = EraseTyped<decltype(tag)>(*track, erasing); });
        if (left != 0)
            continue;
        // Not animated here any more (§3.2); the channel stays for the clips
        // that still key it.
        for (wem::SubTrackContainer& container : target.containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return t.channel == channel; });
    }
    return DiffClips(document, model, capture);
}

// ---- Controllers and Key Properties (§3.6, §6.7) -----------------------------------------------

AnimEdit SetController(wem::Document& document, u32 model, u32 channel, Controller to) {
    if (model >= document.models.size())
        return {};
    const wem::AnimChannel* found = document.models[model].animChannels.find(channel);
    if (!found || !ControllerAllowed(to, *found))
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
    KeyAny(*track, type, key.ms, value, value, false);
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

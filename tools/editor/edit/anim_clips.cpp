// The Animations workspace's edits, the clip verbs (anim_edits.h).

#include "edit/anim_clips.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_entries.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/anim/transition.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using anim_detail::Inside;
using anim_detail::Typed;
using anim_detail::Seconds;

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
    const wem::Game game = wem::GameOf(document.defaultProfile);
    clip.readRule = wem::RuleOf(game);
    if (!spec.globalLoop)
        wem::SetClipBlendIn(clip, game == wem::Game::Warcraft ? wem::ModelBlendIn(document, model)
                                                              : wem::kDefaultClipBlendMs);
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

AnimEdit SetModelBlend(wem::Document& document, u32 model, u32 ms) {
    std::vector<u32> animations;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (IsModelClip(document, model, c) && !wem::IsGlobalLoop(document.clips[c]))
            animations.push_back(c);
    const AnimCapture capture = CaptureClips(document, model, animations);
    for (const u32 c : animations)
        wem::SetClipBlendIn(document.clips[c], ms);
    AnimEdit edit = DiffClips(document, model, capture);
    edit.blendsOnly = true;
    return edit;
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
    fields.blendInMs = wem::ClipBlendIn(clip);
    fields.blendOutMs = wem::ClipBlendOut(clip);
    // As the export reads it (`m3_anim.cpp`).
    const i64 rarity = static_cast<i64>(wem::ClipRarity(clip));
    fields.frequency = static_cast<u32>(clip.native.value("m3Frequency", rarity != 0 ? rarity : 100));
    fields.replayStart = static_cast<u32>(clip.native.value("m3ReplayStart", 1));
    fields.replayEnd = static_cast<u32>(clip.native.value("m3ReplayEnd", 1));
    return fields;
}

AnimEdit SetClipSc2Fields(wem::Document& document, u32 model, u32 clip, const Sc2SequenceFields& fields) {
    if (!IsModelClip(document, model, clip))
        return {};
    const Sc2SequenceFields was = Sc2FieldsOf(document.clips[clip]);
    AnimEdit edit = EditFields(document, model, clip, [&](wem::Clip& c) {
        if (fields.alwaysGlobal != was.alwaysGlobal)
            c.flags = fields.alwaysGlobal ? c.flags | kAlwaysGlobal
                                          : static_cast<wem::ClipFlags>(static_cast<u32>(c.flags) &
                                                                        ~static_cast<u32>(kAlwaysGlobal));
        if (fields.globalInPreviewer != was.globalInPreviewer) {
            const i64 bits = c.native.value("m3SeqFlags", 0);
            c.native.set("m3SeqFlags",
                         fields.globalInPreviewer ? bits | kGlobalInPreviewer : bits & ~kGlobalInPreviewer);
        }
        if (fields.blendInMs != was.blendInMs)
            wem::SetClipBlendIn(c, fields.blendInMs);
        if (fields.blendOutMs != was.blendOutMs)
            wem::SetClipBlendOut(c, fields.blendOutMs);
        if (fields.frequency != was.frequency)
            c.native.set("m3Frequency", static_cast<i64>(fields.frequency));
        if (fields.replayStart != was.replayStart)
            c.native.set("m3ReplayStart", static_cast<i64>(fields.replayStart));
        if (fields.replayEnd != was.replayEnd)
            c.native.set("m3ReplayEnd", static_cast<i64>(fields.replayEnd));
    });
    edit.blendsOnly = fields.alwaysGlobal == was.alwaysGlobal && fields.globalInPreviewer == was.globalInPreviewer &&
                      fields.frequency == was.frequency && fields.replayStart == was.replayStart &&
                      fields.replayEnd == was.replayEnd;
    return edit;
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

/// @p seconds, held to the longest @p clip may be made.
f32 Allowed(const wem::Clip& clip, f32 seconds) {
    return std::min(seconds, std::max(Seconds(kLongestClipMs), clip.duration));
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
    if (!IsModelClip(document, model, clip) || model >= document.models.size())
        return {};
    seconds = Allowed(document.clips[clip], seconds);
    if (Milliseconds(seconds) == ClipMs(document.clips[clip]))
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
    return ApplyDuration(scratch.clips[0], scratch.models[model].animChannels, Allowed(scratch.clips[0], seconds), mode,
                         trim);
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

} // namespace whiteout::flakes::edit

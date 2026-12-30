// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "sc2_loops.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

bool StartsWith(const std::string& name, std::string_view lower) {
    return name.size() >= lower.size() &&
           std::equal(lower.begin(), lower.end(), name.begin(), [](char want, char is) {
               return want == (is >= 'A' && is <= 'Z' ? static_cast<char>(is + ('a' - 'A')) : is);
           });
}

/// Whether every layer of @p clip shows the ones under it where it keys
/// nothing, which is what lets it play over an animation.
bool Overlays(const wem::Clip& clip) {
    return !clip.containers.empty() &&
           std::all_of(clip.containers.begin(), clip.containers.end(),
                       [](const wem::SubTrackContainer& layer) { return layer.concurrent; }) &&
           std::all_of(clip.trackSets.begin(), clip.trackSets.end(),
                       [](const wem::ClipTrackSet& use) { return use.concurrent; });
}

/// The priority of the layer @p clip keys @p channel on in its container @p at.
i32 LayerPriority(const wem::Clip& clip, const std::vector<wem::TrackSet>& sets, std::size_t at,
                  u32 channel) {
    const i32 own = clip.containers[at].priority;
    if (at != 0)
        return own;
    const wem::ClipTrackSet* on = nullptr;
    for (const wem::ClipTrackSet& use : clip.trackSets)
        if (use.set < sets.size() && sets[use.set].contains(channel) &&
            (on == nullptr || use.priority > on->priority))
            on = &use;
    return on != nullptr ? on->priority : own;
}

/// A clip that keys a channel, and the layer it does so on.
struct KeyedBy {
    u32 clip = wem::kInvalidIndex;
    i32 priority = 0;
};

/// The node @p channel turns, moves or scales; none for any other.
u32 PosedNode(const wem::AnimChannel* channel) {
    if (channel == nullptr || channel->target.kind != wem::TrackTarget::Kind::Node ||
        channel->target.sub != 0)
        return wem::kInvalidIndex;
    const wem::Channel what = channel->target.channel;
    return what == wem::Channel::Translation || what == wem::Channel::Rotation ||
                   what == wem::Channel::Scale
               ? channel->target.node
               : wem::kInvalidIndex;
}

void EraseTrack(wem::Clip& clip, u32 channel) {
    for (wem::SubTrackContainer& layer : clip.containers)
        std::erase_if(layer.subTracks,
                      [&](const wem::SubTrack& track) { return track.channel == channel; });
}

/// @p track of @p loop as an animation of @p duration plays it: turn after
/// turn from its start.
wem::SubTrack Unrolled(const wem::Clip& loop, const wem::SubTrack& track, wem::geom::AttrType type,
                       f32 duration) {
    constexpr f32 kMillisecond = 0.001f;
    const std::size_t stride = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
    if (loop.duration < kMillisecond || track.times.size() < 2)
        return track;
    wem::SubTrack out;
    out.channel = track.channel;
    out.interp = track.interp;
    const auto key = [&](f32 time, const u8* value) {
        out.times.push_back(time);
        out.values.insert(out.values.end(), value, value + stride);
    };
    for (u32 turn = 0; static_cast<f32>(turn) * loop.duration < duration; ++turn)
        for (std::size_t k = 0; k < track.times.size() && (k + 1) * stride <= track.values.size();
             ++k) {
            // One turn's last key and the next one's first are at one time.
            const f32 time = std::max(static_cast<f32>(turn) * loop.duration + track.times[k],
                                      out.times.empty() ? 0.0f : out.times.back() + kMillisecond);
            if (time > duration)
                break;
            key(time, track.values.data() + k * stride);
        }
    // What the loop shows where the animation cuts it off, between two keys.
    if (stride == wem::geom::AttrTypeSize(type) && !out.times.empty() &&
        out.times.back() < duration - kMillisecond) {
        const u32 at = wem::Milliseconds(std::fmod(duration, loop.duration));
        const std::vector<u8> value =
            wem::SampleSubTrack(loop, track, type, wem::ClipWindow(loop, at, -1),
                                std::span<const u8>(out.values).last(stride));
        if (value.size() == stride)
            key(duration, value.data());
    }
    return out;
}

} // namespace

void StateSc2Loops(wem::Document& document, wem::Diagnostics& out) {
    std::string stated;
    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        std::vector<u32> named, loops, animations;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            const wem::Clip& clip = document.clips[c];
            if (clip.model != mi || clip.native.find("m3SeqFlags") == nullptr)
                continue;
            if (wem::IsGlobalLoop(clip))
                loops.push_back(c);
            else if (StartsWith(clip.name, "gl") && Overlays(clip))
                named.push_back(c);
            else
                animations.push_back(c);
        }
        if (animations.empty())
            continue;
        for (const u32 c : named) {
            document.clips[c].flags |= wem::ClipFlags::AutoPlay | wem::ClipFlags::Persistent |
                                       wem::ClipFlags::WorldClocked;
            stated += (stated.empty() ? "" : ", ") + document.clips[c].name;
        }
        loops.insert(loops.end(), named.begin(), named.end());
        if (loops.empty())
            continue;

        const auto keyedIn = [&](const std::vector<u32>& clips) {
            std::map<u32, std::vector<KeyedBy>> keyed;
            for (const u32 c : clips) {
                const wem::Clip& clip = document.clips[c];
                for (std::size_t k = 0; k < clip.containers.size(); ++k)
                    for (const wem::SubTrack& track : clip.containers[k].subTracks) {
                        if (track.times.empty())
                            continue;
                        const i32 priority = LayerPriority(clip, model.trackSets, k, track.channel);
                        std::vector<KeyedBy>& by = keyed[track.channel];
                        if (!by.empty() && by.back().clip == c)
                            by.back().priority = std::max(by.back().priority, priority);
                        else
                            by.push_back({c, priority});
                    }
            }
            return keyed;
        };
        // Hands @p channel of @p loop to the animations: each plays its turns
        // where it holds no track of its own @p keeps.
        const auto unroll = [&](u32 channel, u32 loop, const auto& keeps) {
            const wem::AnimChannel* keyed = model.animChannels.find(channel);
            const wem::SubTrack* track = wem::FindSubTrack(document.clips[loop], channel);
            if (keyed == nullptr || track == nullptr || !track->wellSized(keyed->valueType))
                return;
            for (const u32 c : animations) {
                if (keeps(c))
                    continue;
                wem::Clip& clip = document.clips[c];
                EraseTrack(clip, channel);
                clip.containers.front().subTracks.push_back(
                    Unrolled(document.clips[loop], *track, keyed->valueType, clip.duration));
            }
            EraseTrack(document.clips[loop], channel);
        };

        const std::map<u32, std::vector<KeyedBy>> inAnimations = keyedIn(animations);
        std::map<u32, u32> looped; // a channel a loop alone plays to the loop
        for (const auto& [channel, by] : keyedIn(loops)) {
            // The unit's birth and death start their loops; the one it stands
            // in is what it shows otherwise. The game starts them in the file's
            // order and the newest wins a tie (`M3Anim_InsertPlayer`), so of
            // equals it is the last.
            const auto rank = [&](const KeyedBy& loop) {
                return std::pair(StartsWith(document.clips[loop.clip].name, "glstand"),
                                 loop.priority);
            };
            const KeyedBy loop =
                *std::max_element(by.rbegin(), by.rend(), [&](const KeyedBy& a, const KeyedBy& b) {
                    return rank(a) < rank(b);
                });
            for (const KeyedBy& other : by)
                if (other.clip != loop.clip)
                    EraseTrack(document.clips[other.clip], channel);

            const auto shared = inAnimations.find(channel);
            const auto over = [&](const KeyedBy& animation) {
                return animation.priority >= loop.priority;
            };
            if (shared != inAnimations.end() &&
                std::any_of(shared->second.begin(), shared->second.end(), over)) {
                unroll(channel, loop.clip, [&](u32 c) {
                    return std::any_of(shared->second.begin(), shared->second.end(),
                                       [&](const KeyedBy& animation) {
                                           return animation.clip == c && over(animation);
                                       });
                });
                continue;
            }
            if (shared != inAnimations.end())
                for (const KeyedBy& animation : shared->second)
                    EraseTrack(document.clips[animation.clip], channel);
            looped.emplace(channel, loop.clip);
        }

        // A node is turned, moved and scaled on one clock: restated about a
        // pivot, each of the three takes in the others.
        std::set<u32> posed;
        for (const auto& [channel, by] : keyedIn(animations))
            posed.insert(PosedNode(model.animChannels.find(channel)));
        posed.erase(wem::kInvalidIndex);
        for (const auto& [channel, loop] : looped)
            if (posed.count(PosedNode(model.animChannels.find(channel))) != 0)
                unroll(channel, loop, [](u32) { return false; });
    }
    if (!stated.empty())
        out.info(wem::DiagCode::Unspecified,
                 "StarCraft II's loops play beside the animations, as global sequences: " + stated,
                 wem::ElementRef(wem::ElementKind::Document, 0));
}

} // namespace whiteout::flakes

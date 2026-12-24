#include "edit/anim_layers.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_clips.h"
#include "edit/anim_curves.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_layers_cache.h"
#include "edit/anim_mirror.h"
#include "edit/edit_session.h"
#include "edit/index_follower.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

/// How far a bar may be rescaled either way.
constexpr f32 kMinScale = 0.05f;
constexpr f32 kMaxScale = 20.0f;

/// A Link source's Enabled: held from key to key, and every key of it a
/// moment the Link reads.
bool IsSwitch(const wem::AnimChannel& channel) {
    return channel.target.kind == wem::TrackTarget::Kind::Node &&
           channel.target.channel == wem::Channel::StageSourceEnabled &&
           channel.valueType == wem::geom::AttrType::F32;
}

bool Discrete(const wem::AnimChannel& channel) {
    return channel.valueType == wem::geom::AttrType::U32 || channel.target.channel == wem::Channel::Visibility ||
           IsSwitch(channel);
}

f32 Ease(f64 u) {
    const f32 t = static_cast<f32>(std::clamp(u, 0.0, 1.0));
    return t * t * (3.0f - 2.0f * t);
}

/// @p below moved toward @p laid by @p weight, in place.
void Lay(const wem::AnimChannel& channel, std::vector<u8>& below, const std::vector<u8>& laid, f32 weight) {
    if (laid.empty() || below.size() != laid.size())
        return;
    const wem::geom::AttrType type = channel.valueType;
    const bool floats = type == wem::geom::AttrType::F32 || type == wem::geom::AttrType::F32x2 ||
                        type == wem::geom::AttrType::F32x3 || type == wem::geom::AttrType::F32x4;
    if (Discrete(channel) || (!floats && type != wem::geom::AttrType::Quat)) {
        if (weight >= 0.5f)
            below = laid;
        return;
    }
    if (weight >= 1.0f) {
        below = laid;
        return;
    }
    if (type == wem::geom::AttrType::Quat) {
        Quaternion a, b;
        std::memcpy(&a, below.data(), sizeof(Quaternion));
        std::memcpy(&b, laid.data(), sizeof(Quaternion));
        const Quaternion q = Quaternion::slerp(a, b, weight);
        std::memcpy(below.data(), &q, sizeof(Quaternion));
        return;
    }
    for (usize at = 0; at + sizeof(f32) <= below.size(); at += sizeof(f32)) {
        f32 x, y;
        std::memcpy(&x, below.data() + at, sizeof(f32));
        std::memcpy(&y, laid.data() + at, sizeof(f32));
        x += (y - x) * weight;
        std::memcpy(below.data() + at, &x, sizeof(f32));
    }
}

/// The whole milliseconds inside `[0, duration]` a key of @p track sits at, and
/// the one before each: where a step changes and a Warcraft III window jumps.
void KeyTimes(const wem::Clip& clip, const wem::SubTrack& track, std::set<i32>& out) {
    const i32 duration = static_cast<i32>(ClipMs(clip));
    for (const f32 t : track.times) {
        const i32 ms = static_cast<i32>(std::lround(t * 1000.0f));
        if (ms < 0 || ms > duration)
            continue;
        out.insert(ms);
        if (ms > 1)
            out.insert(ms - 1);
    }
}

/// Whether @p track has a key @p clip's rule reads: under `Wc3` one inside the
/// window, anywhere under the others.
bool Reads(const wem::Clip& clip, const wem::SubTrack& track, const wem::AnimChannel& channel) {
    return !track.times.empty() && track.wellSized(channel.valueType) &&
           wem::ReadTrack(clip, track, channel.valueType, wem::ClipWindow(clip, 0, -1)).has_value();
}

u32 ClipMsOf(const wem::Document& document, u32 clip) {
    return clip < document.clips.size() ? ClipMs(document.clips[clip]) : 0;
}

/// A switch as the bake keys it, two keys a millisecond apart at every step,
/// made the held track the editor keys: one key a change, since a Link replays
/// every key it finds. One that slopes is left as it is.
void HoldSwitch(wem::SubTrack& track) {
    const std::vector<CurveKey<f32>> keys = DecodeKeys<f32>(track);
    std::vector<CurveKey<f32>> held;
    for (usize k = 0; k < keys.size(); ++k) {
        if (k > 0 && keys[k].value != keys[k - 1].value &&
            Milliseconds(keys[k].time) > Milliseconds(keys[k - 1].time) + 1)
            return;
        if (held.empty() || keys[k].value != held.back().value)
            held.push_back(keys[k]);
    }
    if (held.empty())
        return;
    track.interp = wem::Interpolation::Step;
    EncodeKeys(track, held);
}

} // namespace

u32 LayerClipOf(const wem::Document& document, u32 model, u32 index, const std::string& name) {
    if (IsModelClip(document, model, index) && document.clips[index].name == name)
        return index;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

namespace {

bool SameBar(const LayerBar& a, const LayerBar& b) {
    return a.startMs == b.startMs && a.lengthMs == b.lengthMs && a.scale == b.scale && a.repeat == b.repeat &&
           a.reversed == b.reversed && a.mirrored == b.mirrored && a.blendInMs == b.blendInMs &&
           a.blendOutMs == b.blendOutMs;
}

bool SameLayer(const AnimLayer& a, const AnimLayer& b) {
    return a.clip == b.clip && a.name == b.name && SameBar(a.bar, b.bar) && a.tracks == b.tracks &&
           a.enabled == b.enabled && a.weight.interp == b.weight.interp && a.weight.times == b.weight.times &&
           a.weight.values == b.weight.values;
}

} // namespace

bool SameLayering(const AnimLayering& a, const AnimLayering& b) {
    return SameLayer(a.main, b.main) && a.lengthMs == b.lengthMs && a.mirrorAxis == b.mirrorAxis &&
           std::equal(a.layers.begin(), a.layers.end(), b.layers.begin(), b.layers.end(), SameLayer);
}

void LayerPoseCache::Match(u64 written, u32 model, const AnimLayering& layering) {
    if (layering_ && written_ == written && model_ == model && SameLayering(*layering_, layering))
        return;
    switches.reset();
    carries.offsets.clear();
    written_ = written;
    model_ = model;
    layering_ = layering;
}

void ResolveLayering(const wem::Document& document, u32 model, AnimLayering& layering) {
    layering.main.clip = LayerClipOf(document, model, layering.main.clip, layering.main.name);
    for (AnimLayer& layer : layering.layers)
        layer.clip = LayerClipOf(document, model, layer.clip, layer.name);
}

void FollowLayering(IndexFollower& follower, const EditSession& session, AnimLayering& layering) {
    std::vector<IndexRef> refs{{HandleKind::Clip, &layering.main.clip}};
    for (AnimLayer& layer : layering.layers)
        refs.push_back({HandleKind::Clip, &layer.clip});
    follower.Follow(session, refs);
    const wem::Document& document = session.Document();
    const auto rename = [&](AnimLayer& layer) {
        if (IsModelClip(document, session.ModelIndex(), layer.clip))
            layer.name = document.clips[layer.clip].name;
    };
    rename(layering.main);
    for (AnimLayer& layer : layering.layers)
        rename(layer);
    ResolveLayering(document, session.ModelIndex(), layering);
}

void RemoveLayer(AnimLayering& layering, i32& selected, usize at) {
    if (at >= layering.layers.size())
        return;
    layering.layers.erase(layering.layers.begin() + static_cast<std::ptrdiff_t>(at));
    if (selected > static_cast<i32>(at))
        --selected;
    selected = std::min(selected, static_cast<i32>(layering.layers.size()) - 1);
}

void DuplicateLayer(AnimLayering& layering, i32& selected, usize at) {
    if (at >= layering.layers.size())
        return;
    const AnimLayer copy = layering.layers[at];
    layering.layers.insert(layering.layers.begin() + static_cast<std::ptrdiff_t>(at) + 1, copy);
    selected = static_cast<i32>(at) + 1;
}

bool MoveLayer(AnimLayering& layering, i32& selected, usize at, i32 by) {
    const i64 to = static_cast<i64>(at) + by;
    if (at >= layering.layers.size() || to < 0 || to >= static_cast<i64>(layering.layers.size()) || by == 0)
        return false;
    std::swap(layering.layers[at], layering.layers[static_cast<usize>(to)]);
    if (selected == static_cast<i32>(at))
        selected = static_cast<i32>(to);
    else if (selected == static_cast<i32>(to))
        selected = static_cast<i32>(at);
    return true;
}

bool LayersUse(const AnimLayering& layering, u32 clip) {
    return clip != wem::kInvalidIndex &&
           (layering.main.clip == clip || std::any_of(layering.layers.begin(), layering.layers.end(),
                                                      [&](const AnimLayer& layer) { return layer.clip == clip; }));
}

bool IsLayerSource(const wem::Document& document, u32 model, u32 clip) {
    return IsModelClip(document, model, clip) && !IsGlobalLoop(document.clips[clip]);
}

AnimLayer NewLayer(const wem::Document& document, u32 clip) {
    AnimLayer layer;
    if (clip >= document.clips.size())
        return layer;
    layer.clip = clip;
    layer.name = document.clips[clip].name;
    layer.bar.repeat = document.clips[clip].looping;
    layer.weight = DefaultWeight();
    return layer;
}

// ---- Bars ----------------------------------------------------------------------------

f32 ClampedScale(f32 scale) {
    return std::clamp(scale, kMinScale, kMaxScale);
}

f64 CycleMs(const LayerBar& bar, u32 clipMs) {
    return std::max(1.0, static_cast<f64>(clipMs) * ClampedScale(bar.scale));
}

u32 BarMs(const LayerBar& bar, u32 clipMs) {
    return bar.lengthMs > 0 ? bar.lengthMs : static_cast<u32>(std::max<i64>(1, std::llround(CycleMs(bar, clipMs))));
}

i64 BarEndMs(const LayerBar& bar, u32 clipMs) {
    return static_cast<i64>(bar.startMs) + BarMs(bar, clipMs);
}

std::optional<f64> BarClipMs(const LayerBar& bar, u32 clipMs, f64 ms) {
    const f64 since = ms - bar.startMs;
    if (since < 0.0 || since > static_cast<f64>(BarMs(bar, clipMs)))
        return std::nullopt;
    const f64 cycle = CycleMs(bar, clipMs);
    f64 phase = since;
    if (since > cycle) {
        if (!bar.repeat) {
            phase = cycle;
        } else {
            phase = std::fmod(since, cycle);
            // A cycle's end is the clip's last frame, whichever cycle it ends.
            if (phase < 1e-6)
                phase = cycle;
        }
    }
    const f64 clip = std::clamp(phase / cycle * clipMs, 0.0, static_cast<f64>(clipMs));
    return bar.reversed ? clipMs - clip : clip;
}

std::vector<f64> BarTimesOf(const LayerBar& bar, u32 clipMs, f64 keyMs, u32 lengthMs) {
    std::vector<f64> out;
    const f64 cycle = CycleMs(bar, clipMs);
    const f64 key = bar.reversed ? clipMs - keyMs : keyMs;
    const f64 phase = clipMs > 0 ? key / clipMs * cycle : 0.0;
    const f64 end = static_cast<f64>(BarEndMs(bar, clipMs));
    for (u32 n = 0;; ++n) {
        const f64 at = bar.startMs + phase + n * cycle;
        // A later cycle's key only before the bar ends: its last instant is
        // the cycle before's end.
        if (at > end || (n > 0 && at >= end) || at > lengthMs)
            break;
        if (at >= 0.0)
            out.push_back(at);
        if (!bar.repeat)
            break;
    }
    return out;
}

f32 BarBlendAt(const LayerBar& bar, u32 clipMs, f64 ms) {
    const f64 since = ms - bar.startMs;
    const f64 length = BarMs(bar, clipMs);
    if (since < 0.0 || since > length)
        return 0.0f;
    f32 blend = 1.0f;
    if (bar.blendInMs > 0 && since < bar.blendInMs)
        blend = std::min(blend, Ease(since / bar.blendInMs));
    if (bar.blendOutMs > 0 && length - since < bar.blendOutMs)
        blend = std::min(blend, Ease((length - since) / bar.blendOutMs));
    return blend;
}

f32 LayerStrengthAt(const wem::Document& document, const AnimLayer& layer, f64 ms) {
    if (!layer.enabled || layer.clip >= document.clips.size())
        return 0.0f;
    return LayerWeightAt(layer.weight, static_cast<f32>(ms)) * BarBlendAt(layer.bar, ClipMsOf(document, layer.clip), ms);
}

u32 LayeringMs(const wem::Document& document, const AnimLayering& layering) {
    if (layering.main.clip >= document.clips.size())
        return 0;
    const u32 mainMs = ClipMsOf(document, layering.main.clip);
    const u32 longest = std::max(kLongestClipMs, mainMs);
    if (layering.lengthMs > 0)
        return std::min(layering.lengthMs, longest);
    i64 end = BarEndMs(layering.main.bar, mainMs);
    for (const AnimLayer& layer : layering.layers)
        if (layer.enabled && layer.clip < document.clips.size())
            end = std::max(end, BarEndMs(layer.bar, ClipMsOf(document, layer.clip)));
    return static_cast<u32>(std::clamp<i64>(end, 1, longest));
}

std::optional<f64> MainClipMsAt(const wem::Document& document, const AnimLayering& layering, f64 ms) {
    if (layering.main.clip >= document.clips.size())
        return std::nullopt;
    return BarClipMs(layering.main.bar, ClipMsOf(document, layering.main.clip), ms);
}

std::vector<LayerTracks> LayerTrackChoices(const wem::Document& document, u32 model, u32 clip) {
    std::vector<LayerTracks> out{LayerTracks{}};
    if (model < document.models.size())
        for (u32 s = 0; s < document.models[model].trackSets.size(); ++s)
            out.push_back(LayerTracks{LayerTracks::Kind::TrackSet, s});
    if (clip < document.clips.size() && document.clips[clip].containers.size() > 1)
        for (u32 k = 0; k < document.clips[clip].containers.size(); ++k)
            out.push_back(LayerTracks{LayerTracks::Kind::Container, k});
    return out;
}

std::vector<LaidChannel> LaidChannels(const wem::Document& document, u32 model, const AnimLayer& layer,
                                      wem::skinning::MirrorAxis axis) {
    std::vector<LaidChannel> out;
    if (!layer.enabled || !IsLayerSource(document, model, layer.clip))
        return out;
    const wem::Model& owner = document.models[model];
    const wem::Clip& clip = document.clips[layer.clip];
    const bool container = layer.tracks.kind == LayerTracks::Kind::Container;
    const wem::TrackSet* set = nullptr;
    if (layer.tracks.kind == LayerTracks::Kind::TrackSet) {
        if (layer.tracks.index >= owner.trackSets.size())
            return out;
        set = &owner.trackSets[layer.tracks.index];
    }
    if (container && layer.tracks.index >= clip.containers.size())
        return out;
    std::vector<u32> to;
    std::vector<u8> reflect;
    if (layer.bar.mirrored)
        MirrorChannels(owner, axis, to, reflect);
    const std::vector<wem::AnimChannel>& channels = owner.animChannels.channels;
    for (u32 c = 0; c < channels.size(); ++c) {
        const u32 onto = layer.bar.mirrored ? to[c] : c;
        // The tracks name where the motion lands.
        if (set && !set->contains(channels[onto].id))
            continue;
        for (u32 k = 0; k < clip.containers.size(); ++k) {
            if (container && k != layer.tracks.index)
                continue;
            const wem::SubTrack* track = clip.containers[k].find(channels[c].id);
            if (track && Reads(clip, *track, channels[c])) {
                out.push_back(LaidChannel{onto, c, container ? track : nullptr});
                break;
            }
        }
    }
    return out;
}

// ---- The weight --------------------------------------------------------------------

WeightCurve WeightCurveOf(const wem::SubTrack& weight) {
    switch (weight.interp) {
    case wem::Interpolation::Step:
        return WeightCurve::Step;
    case wem::Interpolation::Hermite:
        return WeightCurve::Ease;
    default:
        return WeightCurve::Linear;
    }
}

std::vector<WeightKey> WeightKeys(const wem::SubTrack& weight) {
    std::vector<WeightKey> out;
    for (const CurveKey<f32>& key : DecodeKeys<f32>(weight))
        out.push_back(WeightKey{Milliseconds(key.time), key.value});
    return out;
}

void SetWeightKeys(wem::SubTrack& weight, std::vector<WeightKey> keys, WeightCurve curve) {
    std::stable_sort(keys.begin(), keys.end(), [](const WeightKey& a, const WeightKey& b) { return a.ms < b.ms; });
    std::vector<CurveKey<f32>> encoded;
    for (const WeightKey& key : keys) {
        CurveKey<f32> made;
        made.time = static_cast<f32>(key.ms) / 1000.0f;
        made.value = std::clamp(key.value, 0.0f, 1.0f);
        // Flat: an eased span is a smoothstep between its two keys.
        made.in = made.out = 0.0f;
        if (!encoded.empty() && Milliseconds(encoded.back().time) == key.ms)
            encoded.back() = made;
        else
            encoded.push_back(made);
    }
    weight.interp = curve == WeightCurve::Step   ? wem::Interpolation::Step
                    : curve == WeightCurve::Ease ? wem::Interpolation::Hermite
                                                 : wem::Interpolation::Linear;
    weight.tcb.clear();
    EncodeKeys(weight, encoded);
}

wem::SubTrack DefaultWeight() {
    wem::SubTrack weight;
    SetWeightKeys(weight, {WeightKey{0, 1.0f}}, WeightCurve::Linear);
    return weight;
}

namespace {

f32 WeightOf(const std::vector<CurveKey<f32>>& keys, wem::Interpolation interp, f32 ms) {
    if (keys.empty())
        return 1.0f;
    const f32 t = ms / 1000.0f;
    if (t <= keys.front().time)
        return std::clamp(keys.front().value, 0.0f, 1.0f);
    if (t >= keys.back().time)
        return std::clamp(keys.back().value, 0.0f, 1.0f);
    const auto next = std::upper_bound(keys.begin(), keys.end(), t,
                                       [](f32 at, const CurveKey<f32>& key) { return at < key.time; });
    const CurveKey<f32>& a = *(next - 1);
    const CurveKey<f32>& b = *next;
    const f32 span = b.time - a.time;
    const f32 u = span > 0.0f ? (t - a.time) / span : 0.0f;
    return std::clamp(SpanValue(interp, a, b, u), 0.0f, 1.0f);
}

} // namespace

f32 LayerWeightAt(const wem::SubTrack& weight, f32 ms) {
    return WeightOf(DecodeKeys<f32>(weight), weight.interp, ms);
}

// ---- The layered pose --------------------------------------------------------------

LayerMixer::LayerMixer(const wem::Document& document, u32 model, const AnimLayering& layering,
                       LayerPoseCache* cache)
    : document_(document), model_(model), animator_(document, model),
      switches_(cache ? &cache->switches : &own_) {
    if (animator_.empty() || !IsLayerSource(document, model, layering.main.clip))
        return;
    axis_ = layering.mirrorAxis;
    main_.source = &layering.main;
    main_.clip = layering.main.clip;
    main_.clipMs = ClipMs(document.clips[main_.clip]);
    lengthMs_ = LayeringMs(document, layering);
    const std::vector<wem::AnimChannel>& channels = document.models[model].animChannels.channels;
    const bool mirrors = layering.main.bar.mirrored ||
                         std::any_of(layering.layers.begin(), layering.layers.end(),
                                     [](const AnimLayer& layer) { return layer.enabled && layer.bar.mirrored; });
    if (mirrors)
        MirrorChannels(document.models[model], axis_, mirrorOf_, reflect_, &reflectFrames_);
    for (const AnimLayer& source : layering.layers) {
        Layer layer;
        layer.source = &source;
        layer.clip = source.clip;
        layer.container = source.tracks.kind == LayerTracks::Kind::Container;
        for (const LaidChannel& laid : LaidChannels(document, model, source, axis_))
            layer.channels.push_back(
                Laid{laid.channel, laid.source, laid.track, wem::HeldByRenderer(document, model, channels[laid.source])});
        if (layer.channels.empty())
            continue;
        layer.clipMs = ClipMs(document.clips[source.clip]);
        layers_.push_back(std::move(layer));
    }
}

std::vector<u8> LayerMixer::Reflected(u32 source, const std::vector<u8>& value) const {
    return source < reflect_.size()
               ? ReflectedValue(reflect_[source], axis_, value,
                                source < reflectFrames_.size() ? reflectFrames_[source] : std::nullopt)
               : value;
}

wem::Mix LayerMixer::MainMix(u32 ms, bool globals) const {
    wem::Mix mix;
    mix.globals = globals;
    mix.worldSeconds = static_cast<f32>(ms) / 1000.0f;
    if (empty())
        return mix;
    if (const std::optional<f64> at = BarClipMs(main_.source->bar, main_.clipMs, ms))
        mix.plays.push_back(wem::Play{main_.clip, static_cast<f32>(*at / 1000.0), 1.0f, false});
    return mix;
}

void LayerMixer::Sample(u32 ms, wem::Pose& out, bool nodesOnly, bool globals) const {
    SampleOnly(ms, out, nodesOnly, globals, nullptr);
}

void LayerMixer::SampleOnly(u32 ms, wem::Pose& out, bool nodesOnly, bool globals, const std::vector<u8>* only) const {
    const auto sample = [&](const wem::Mix& of, wem::Pose& into) {
        if (only)
            animator_.sample(of, into, std::span<const u8>(*only));
        else
            animator_.sample(of, into, nodesOnly);
    };
    const wem::Mix mix = MainMix(ms, globals);
    sample(mix, out);
    if (empty())
        return;
    const std::vector<wem::AnimChannel>& channels = document_.models[model_].animChannels.channels;
    if (main_.source->bar.mirrored && !mix.plays.empty()) {
        // The main's motion on the other side: each channel from the one that
        // lands on it; one nothing lands on keeps its own.
        const std::vector<std::vector<u8>> read = out.channelValues;
        for (u32 c = 0; c < read.size() && c < mirrorOf_.size(); ++c)
            if (!read[c].empty() && (mirrorOf_[c] != c || reflect_[c] != kKeep))
                out.channelValues[mirrorOf_[c]] = Reflected(c, read[c]);
    }
    wem::Pose laid;
    for (const Layer& layer : layers_) {
        const LayerBar& bar = layer.source->bar;
        const std::optional<f64> at = BarClipMs(bar, layer.clipMs, ms);
        if (!at)
            continue;
        if (only && std::none_of(layer.channels.begin(), layer.channels.end(),
                                 [&](const Laid& c) { return (*only)[c.channel] != 0; }))
            continue;
        const f32 strength =
            LayerWeightAt(layer.source->weight, static_cast<f32>(ms)) * BarBlendAt(bar, layer.clipMs, ms);
        if (strength <= 0.0f)
            continue;
        const wem::Clip& clip = document_.clips[layer.clip];
        // A channel the sample leaves out takes nothing.
        const auto land = [&](const Laid& c, const std::vector<u8>& value) {
            if (out.channelValues[c.channel].empty())
                return;
            Lay(channels[c.channel], out.channelValues[c.channel], bar.mirrored ? Reflected(c.source, value) : value,
                strength);
        };
        if (layer.container) {
            // One container of several: its own tracks, read as the Animator
            // reads a layer, the clock already placed here.
            wem::SampleWindow window = wem::ClipWindow(clip, static_cast<u32>(std::llround(*at)), -1);
            window.loop = false;
            for (const Laid& c : layer.channels) {
                if (out.channelValues[c.channel].empty())
                    continue;
                if (const std::optional<std::vector<u8>> read =
                        wem::ReadTrack(clip, *c.track, channels[c.source].valueType, window, c.held))
                    land(c, *read);
            }
            continue;
        }
        wem::Mix alone;
        alone.globals = false;
        alone.plays.push_back(wem::Play{layer.clip, static_cast<f32>(*at / 1000.0), 1.0f, false});
        sample(alone, laid);
        for (const Laid& c : layer.channels)
            land(c, laid.channelValues[c.source]);
    }
    animator_.place(out);
}

std::map<u32, std::set<i32>> LayerMixer::Seeds() const {
    std::map<u32, std::set<i32>> seeds = KeySeeds(nullptr);
    for (const auto& [id, found] : Switches())
        seeds[id].insert(found.keys.begin(), found.keys.end());
    return seeds;
}

std::vector<f32> LayerMixer::SwitchTimes(std::span<const u32> channels, u32 ms) const {
    std::set<i32> times;
    const std::map<u32, LayerSwitch>& switches = Switches();
    for (const u32 id : channels)
        if (const auto found = switches.find(id); found != switches.end())
            for (const i32 at : found->second.changes)
                if (at <= static_cast<i64>(ms))
                    times.insert(at);
    std::vector<f32> out;
    for (const i32 at : times)
        out.push_back(static_cast<f32>(at) / 1000.0f);
    return out;
}

const std::map<u32, LayerSwitch>& LayerMixer::Switches() const {
    if (*switches_)
        return **switches_;
    std::map<u32, LayerSwitch>& table = switches_->emplace();
    if (empty())
        return table;
    const std::vector<wem::AnimChannel>& channels = document_.models[model_].animChannels.channels;
    std::vector<u8> wanted(channels.size(), 0);
    for (u32 c = 0; c < channels.size(); ++c)
        wanted[c] = IsSwitch(channels[c]) ? 1 : 0;
    std::map<u32, std::set<i32>> seeds = KeySeeds(&wanted);
    if (seeds.empty())
        return table;
    // Under a mirrored bar what lands on one is read from its mirror.
    std::vector<u8> read = wanted;
    for (u32 c = 0; c < mirrorOf_.size(); ++c)
        if (wanted[mirrorOf_[c]])
            read[c] = 1;
    // Each one's value at a millisecond, sampled once: what the bake keys,
    // with no global loop under it.
    std::vector<u32> slot(channels.size(), 0);
    u32 slots = 0;
    for (u32 c = 0; c < channels.size(); ++c)
        if (wanted[c])
            slot[c] = slots++;
    std::map<i32, std::vector<f32>> sampled;
    wem::Pose pose;
    const auto valuesAt = [&](i32 ms) -> const std::vector<f32>& {
        auto found = sampled.find(ms);
        if (found == sampled.end()) {
            SampleOnly(static_cast<u32>(ms), pose, false, false, &read);
            std::vector<f32> values(slots, 0.0f);
            for (u32 c = 0; c < channels.size(); ++c)
                if (wanted[c] && pose.channelValues[c].size() == sizeof(f32))
                    std::memcpy(&values[slot[c]], pose.channelValues[c].data(), sizeof(f32));
            found = sampled.emplace(ms, std::move(values)).first;
        }
        return found->second;
    };
    for (auto& [id, seed] : seeds) {
        const u32 c = document_.models[model_].animChannels.indexOf(id);
        const auto value = [&](i32 ms) { return valuesAt(ms)[slot[c]]; };
        // Both ends, as the bake keys every track.
        seed.insert(0);
        seed.insert(static_cast<i32>(lengthMs_));
        const std::vector<i32> keys(seed.begin(), seed.end());
        // Between two keys that read apart, the millisecond it steps on: a
        // rescaled bar, or a cycle's end, puts it on no key's own. A step
        // holds what it steps to; a slope is keyed where its own keys are.
        for (usize k = 0; k + 1 < keys.size(); ++k) {
            i32 from = keys[k];
            const i32 to = keys[k + 1];
            while (to - from > 1 && value(from) != value(to)) {
                i32 same = from, apart = to;
                while (apart - same > 1) {
                    const i32 middle = same + (apart - same) / 2;
                    (value(middle) == value(from) ? same : apart) = middle;
                }
                if (apart < to && value(apart + 1) != value(apart))
                    break;
                seed.insert(apart - 1);
                seed.insert(apart);
                from = apart;
            }
        }
        LayerSwitch keyed;
        keyed.keys.assign(seed.begin(), seed.end());
        for (const i32 ms : keyed.keys)
            if (ms == 0 || value(ms) != value(ms - 1))
                keyed.changes.push_back(ms);
        table.emplace(id, std::move(keyed));
    }
    return table;
}

std::map<u32, std::set<i32>> LayerMixer::KeySeeds(const std::vector<u8>* only) const {
    std::map<u32, std::set<i32>> seeds;
    if (empty())
        return seeds;
    const wem::Model& owner = document_.models[model_];
    const std::vector<wem::AnimChannel>& channels = owner.animChannels.channels;
    const auto wanted = [&](u32 channel) { return !only || (*only)[channel] != 0; };
    std::unordered_map<u32, u32> indexOf;
    for (u32 c = 0; c < channels.size(); ++c)
        indexOf.emplace(channels[c].id, c);
    const f64 length = static_cast<f64>(lengthMs_);
    const auto place = [&](std::set<i32>& seed, f64 at) {
        if (at >= 0.0 && at <= length)
            seed.insert(static_cast<i32>(std::llround(at)));
    };
    // Where a bar starts, ends a cycle it holds after, ends, and blends.
    const auto edges = [&](std::set<i32>& seed, const LayerBar& bar, u32 clipMs) {
        const f64 start = bar.startMs;
        const f64 end = static_cast<f64>(BarEndMs(bar, clipMs));
        for (const f64 at : {start - 1.0, start, start + CycleMs(bar, clipMs), end, end + 1.0,
                             start + bar.blendInMs, end - bar.blendOutMs})
            place(seed, at);
    };
    const auto reach = [&](std::set<i32>& seed, const LayerBar& bar, u32 clipMs, const std::set<i32>& keys) {
        for (const i32 key : keys)
            for (const f64 at : BarTimesOf(bar, clipMs, key, lengthMs_))
                place(seed, at);
    };

    const wem::Clip& main = document_.clips[main_.clip];
    const LayerBar& mainBar = main_.source->bar;
    for (const wem::SubTrackContainer& container : main.containers)
        for (const wem::SubTrack& track : container.subTracks) {
            const auto indexed = indexOf.find(track.channel);
            if (track.times.empty() || indexed == indexOf.end())
                continue;
            const u32 c = indexed->second;
            const u32 onto = mainBar.mirrored && c < mirrorOf_.size() ? mirrorOf_[c] : c;
            if (!wanted(onto))
                continue;
            std::set<i32> keys;
            KeyTimes(main, track, keys);
            std::set<i32>& seed = seeds[channels[onto].id];
            reach(seed, mainBar, main_.clipMs, keys);
            edges(seed, mainBar, main_.clipMs);
        }

    for (const Layer& layer : layers_) {
        if (std::none_of(layer.channels.begin(), layer.channels.end(),
                         [&](const Laid& c) { return wanted(c.channel); }))
            continue;
        const wem::Clip& clip = document_.clips[layer.clip];
        const LayerBar& bar = layer.source->bar;
        std::set<i32> weights;
        for (const WeightKey& key : WeightKeys(layer.source->weight)) {
            weights.insert(static_cast<i32>(key.ms));
            if (key.ms > 1)
                weights.insert(static_cast<i32>(key.ms) - 1);
        }
        // Where the strength crosses one half, which is where what has no
        // half-way switches: no key of anything sits there, and the bake's
        // refinement looks only between keys.
        std::set<i32> halves;
        if (std::any_of(layer.channels.begin(), layer.channels.end(),
                        [&](const Laid& c) { return wanted(c.channel) && Discrete(channels[c.channel]); })) {
            const std::vector<CurveKey<f32>> curve = DecodeKeys<f32>(layer.source->weight);
            const i32 from = std::max(bar.startMs - 1, 0);
            const i32 to = static_cast<i32>(std::min<i64>(BarEndMs(bar, layer.clipMs) + 1, lengthMs_));
            const auto over = [&](i32 ms) {
                return WeightOf(curve, layer.source->weight.interp, static_cast<f32>(ms)) *
                           BarBlendAt(bar, layer.clipMs, ms) >=
                       0.5f;
            };
            bool was = over(from);
            for (i32 ms = from + 1; ms <= to; ++ms) {
                const bool now = over(ms);
                if (now != was) {
                    halves.insert(ms - 1);
                    halves.insert(ms);
                }
                was = now;
            }
        }
        for (const Laid& c : layer.channels) {
            if (!wanted(c.channel))
                continue;
            std::set<i32> keys;
            if (c.track) {
                KeyTimes(clip, *c.track, keys);
            } else {
                for (const wem::SubTrackContainer& container : clip.containers)
                    if (const wem::SubTrack* track = container.find(channels[c.source].id))
                        KeyTimes(clip, *track, keys);
            }
            std::set<i32>& seed = seeds[channels[c.channel].id];
            reach(seed, bar, layer.clipMs, keys);
            edges(seed, bar, layer.clipMs);
            seed.insert(weights.begin(), weights.end());
            if (Discrete(channels[c.channel]))
                seed.insert(halves.begin(), halves.end());
        }
    }
    return seeds;
}

NodePose PoseLayers(const wem::Document& document, u32 model, const AnimLayering& layering, u32 ms,
                    LayerPoseCache* cache) {
    NodePose pose;
    const LayerMixer mixer(document, model, layering, cache);
    if (model >= document.models.size() || mixer.empty())
        return pose;
    wem::Pose sampled;
    mixer.Sample(ms, sampled, true, true);
    const wem::Animator& animator = mixer.Animator();
    animator.compose(sampled);
    const u32 count = document.models[model].nodes.size();
    pose.t.resize(count);
    pose.r.resize(count);
    pose.s.resize(count);
    for (u32 n = 0; n < count && n < sampled.local.size(); ++n) {
        pose.t[n] = sampled.local[n].translation;
        pose.r[n] = sampled.local[n].rotation;
        pose.s[n] = sampled.local[n].scale;
    }
    // As `PoseNodes` runs them: the constraints on the tracks' pose, with the
    // output for the timeline a Link replays its switches along.
    if (!document.models[model].poseStages.empty()) {
        const auto whole = [](f32 seconds) {
            return static_cast<u32>(std::max<i64>(std::llround(static_cast<f64>(seconds) * 1000.0), 0));
        };
        wem::StageTimeline timeline;
        timeline.carries = cache ? &cache->carries : nullptr;
        timeline.sample = [&](f32 seconds, wem::Pose& out) { mixer.Sample(whole(seconds), out, true, true); };
        timeline.keys = [&](std::span<const u32> channels, f32 seconds) {
            return mixer.SwitchTimes(channels, whole(seconds));
        };
        wem::StageRunner(document, model).constrain(animator, timeline, static_cast<f32>(ms) / 1000.0f, sampled);
    }
    pose.skin = std::move(sampled.skinning);
    pose.frame = std::move(sampled.frame);
    return pose;
}

const char* LayerBakeRefusal(const wem::Document& document, u32 model, const AnimLayering& layering,
                             const std::string& name) {
    if (!IsLayerSource(document, model, layering.main.clip))
        return "layers.refused.no_main";
    if (LayeringMs(document, layering) == 0)
        return "layers.refused.no_length";
    if (name.empty())
        return "layers.refused.no_name";
    return nullptr;
}

ClipAddEdit BakeLayers(wem::Document& document, u32 model, const AnimLayering& layering, const std::string& name) {
    ClipAddEdit edit;
    if (LayerBakeRefusal(document, model, layering, name))
        return edit;
    const wem::Clip& main = document.clips[layering.main.clip];
    wem::Clip made;
    made.name = name;
    made.model = model;
    made.duration = static_cast<f32>(LayeringMs(document, layering)) / 1000.0f;
    made.looping = main.looping;
    made.flags = main.flags;
    made.native = main.native;
    // The window is where the main sat on its imported timeline, not this.
    std::erase_if(made.native.entries, [](const wem::NativeBag::Entry& entry) {
        return entry.name == "intervalStart" || entry.name == "intervalEnd";
    });
    made.bounds = main.bounds;
    made.readRule = wem::RuleOf(wem::GameOf(document.defaultProfile));

    {
        const LayerMixer mixer(document, model, layering);
        wem::SubTrackContainer baked =
            wem::BakeSampled(document.models[model], made, mixer.Seeds(), [&](i32 ms) {
                wem::Pose pose;
                mixer.Sample(static_cast<u32>(ms), pose, false, false);
                return std::move(pose.channelValues);
            });
        for (wem::SubTrack& track : baked.subTracks) {
            const u32 c = document.models[model].animChannels.indexOf(track.channel);
            if (c != wem::kInvalidIndex && IsSwitch(document.models[model].animChannels.channels[c]))
                HoldSwitch(track);
        }
        if (!main.containers.empty()) {
            baked.name = main.containers.front().name;
            baked.priority = main.containers.front().priority;
            baked.concurrent = main.containers.front().concurrent;
            baked.native = main.containers.front().native;
        }
        made.containers.push_back(std::move(baked));

        // The main's events where its bar reaches them, and a layer's where it
        // lays at least one half; a mirrored bar's fire at the mirror node.
        const u32 length = mixer.LengthMs();
        std::vector<wem::skinning::BoneMirror> pairs;
        const auto copy = [&](const AnimLayer& layer, bool main) {
            const wem::Clip& from = document.clips[layer.clip];
            if (layer.bar.mirrored && pairs.empty())
                pairs = wem::skinning::BuildBoneMirror(document.models[model].nodes, layering.mirrorAxis);
            for (const wem::ClipEvent& event : from.events)
                for (const f64 at : BarTimesOf(layer.bar, ClipMs(from), Milliseconds(event.time), length)) {
                    if (!main && LayerStrengthAt(document, layer, at) < 0.5f)
                        continue;
                    wem::ClipEvent placed = event;
                    placed.time = static_cast<f32>(std::llround(at)) / 1000.0f;
                    if (layer.bar.mirrored && event.node < pairs.size() &&
                        pairs[event.node].source != wem::skinning::MirrorSource::None)
                        placed.node = pairs[event.node].node;
                    made.events.push_back(std::move(placed));
                }
        };
        copy(layering.main, true);
        for (const AnimLayer& layer : layering.layers)
            if (layer.enabled && IsLayerSource(document, model, layer.clip))
                copy(layer, false);
        std::stable_sort(made.events.begin(), made.events.end(),
                         [](const wem::ClipEvent& a, const wem::ClipEvent& b) { return a.time < b.time; });
        const auto same = [](const wem::ClipEvent& a, const wem::ClipEvent& b) {
            return std::tie(a.time, a.node, a.name, a.value) == std::tie(b.time, b.node, b.name, b.value);
        };
        made.events.erase(std::unique(made.events.begin(), made.events.end(), same), made.events.end());
    }
    edit.clip = made;
    document.clips.push_back(std::move(made));
    return edit;
}

} // namespace whiteout::flakes::edit

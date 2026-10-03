#include "m2_corn_lanes.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <optional>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

constexpr u32 kNone = 0xFFFFFFFFu;
/// Staged (Warcraft III) units per sim unit: the game runs PopcornFX at 100
/// units to one (§5). Divided by, which rounds correctly where `* 0.01` does not.
constexpr f32 kSimUnit = 100.0f;
/// A step track sharing a linear lane holds each key up to this before the next.
constexpr f32 kStepPair = 0.001f;

bool IsGlobalLoop(const wem::Clip& clip) {
    return wem::hasFlag(clip.flags, wem::ClipFlags::AutoPlay) &&
           wem::hasFlag(clip.flags, wem::ClipFlags::WorldClocked);
}

/// As the game matches a visibility guide's names (`SetCurrentAnimationName`,
/// 0x14031CAC0): a case-insensitive substring, not an equality.
bool CaseInsensitiveContains(const std::string& haystack, const std::string& needle) {
    const auto lower = [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    if (needle.empty() || haystack.size() < needle.size()) {
        return needle.empty();
    }
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        std::size_t j = 0;
        while (j < needle.size() && lower(haystack[i + j]) == lower(needle[j])) {
            ++j;
        }
        if (j == needle.size()) {
            return true;
        }
    }
    return false;
}

bool IsLength(M2CornTrack track) {
    switch (track) {
    case M2CornTrack::Speed:
    case M2CornTrack::Gravity:
    case M2CornTrack::Width:
    case M2CornTrack::Length:
    case M2CornTrack::ZSource:
        return true;
    default:
        return false;
    }
}

bool CompressedGravity(const wem::M2ParticleEmitterPayload& e) {
    return (e.flags & static_cast<u32>(::whiteout::m2::ParticleFlag::CompressedGravity)) != 0;
}

/// A raw key value (1 or 3 floats) in the effect's units, with the component
/// count the effect reads.
std::vector<f32> ToEffect(M2CornTrack track, const f32* raw, u32 rawComps, bool vectorGravity) {
    if (track == M2CornTrack::Gravity) {
        if (vectorGravity && rawComps >= 3) {
            return {raw[0] / kSimUnit, raw[1] / kSimUnit, raw[2] / kSimUnit};
        }
        return {(rawComps >= 3 ? raw[2] : raw[0]) / kSimUnit};
    }
    return {IsLength(track) ? raw[0] / kSimUnit : raw[0]};
}

/// The track's value when no channel keys it: the payload's rest.
std::vector<f32> Static(M2CornTrack track, const wem::M2ParticleEmitterPayload& e) {
    switch (track) {
    case M2CornTrack::Speed:
        return {e.speed / kSimUnit};
    case M2CornTrack::SpeedVariation:
        return {e.speedVariation};
    case M2CornTrack::VerticalRange:
        return {e.verticalRange};
    case M2CornTrack::HorizontalRange:
        return {e.horizontalRange};
    case M2CornTrack::Gravity: {
        const f32 raw[3] = {e.gravity.x, e.gravity.y, e.gravity.z};
        return ToEffect(track, raw, 3, CompressedGravity(e));
    }
    case M2CornTrack::Lifespan:
        return {e.lifespan};
    case M2CornTrack::EmissionRate:
        return {e.emissionRate};
    case M2CornTrack::Width:
        return {e.width / kSimUnit};
    case M2CornTrack::Length:
        return {e.length / kSimUnit};
    case M2CornTrack::ZSource:
        return {e.zSource / kSimUnit};
    case M2CornTrack::Enabled:
    case M2CornTrack::Count:
        break;
    }
    return {1.0f};
}

u32 RawComponents(const wem::AnimChannel& channel) {
    return static_cast<u32>(wem::geom::AttrTypeSize(channel.valueType) / sizeof(f32));
}

/// Key @p k's value, tangents skipped.
const f32* KeyAt(const wem::SubTrack& sub, std::size_t k, u32 rawComps) {
    const std::size_t stride = wem::ValuesPerKey(sub.interp) * rawComps;
    return reinterpret_cast<const f32*>(sub.values.data()) + k * stride;
}

/// One source channel: its track, where its keys are, and whether they move.
struct Source {
    M2CornTrack track = M2CornTrack::Count;
    const wem::AnimChannel* channel = nullptr;
    u32 rawComps = 1;
    u32 comps = 1;
    bool step = false;
    u32 globalClip = kNone;
    /// Per timeline clip (the global one, or each sequence clip): its keys, or
    /// null for a sequence with none.
    std::vector<std::pair<u32, const wem::SubTrack*>> clips;
};

std::optional<M2CornTrack> TrackOf(const wem::AnimChannel& channel) {
    if (channel.target.channel == wem::Channel::Visibility) {
        return M2CornTrack::Enabled;
    }
    if (channel.target.channel == wem::Channel::EmitterProperty) {
        const u32 p = wem::EmitterPropertyOf(channel.target.sub);
        if (p < static_cast<u32>(wem::M2ParticleProperty::Count)) {
            return static_cast<M2CornTrack>(p);
        }
    }
    return std::nullopt;
}

std::vector<u32> SequenceClips(const wem::Document& doc, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < doc.clips.size(); ++c) {
        if (doc.clips[c].model == model && !IsGlobalLoop(doc.clips[c])) {
            out.push_back(c);
        }
    }
    return out;
}

const wem::SubTrack* FindSub(const wem::Clip& clip, u32 channel) {
    for (const wem::SubTrackContainer& container : clip.containers) {
        for (const wem::SubTrack& sub : container.subTracks) {
            if (sub.channel == channel) {
                return &sub;
            }
        }
    }
    return nullptr;
}

Source Gather(const wem::Document& doc, u32 model, M2CornTrack track,
              const wem::AnimChannel& channel, bool vectorGravity) {
    Source s;
    s.track = track;
    s.channel = &channel;
    s.rawComps = std::max<u32>(RawComponents(channel), 1);
    s.comps = track == M2CornTrack::Gravity && vectorGravity ? 3 : 1;
    for (u32 c = 0; c < doc.clips.size(); ++c) {
        const wem::Clip& clip = doc.clips[c];
        if (clip.model != model || !IsGlobalLoop(clip)) {
            continue;
        }
        if (const wem::SubTrack* sub = FindSub(clip, channel.id)) {
            s.globalClip = c;
            s.clips.emplace_back(c, sub);
            s.step = track == M2CornTrack::Enabled || sub->interp == wem::Interpolation::Step;
            return s;
        }
    }
    s.step = track == M2CornTrack::Enabled;
    for (const u32 c : SequenceClips(doc, model)) {
        const wem::SubTrack* sub = FindSub(doc.clips[c], channel.id);
        s.clips.emplace_back(c, sub);
        if (sub != nullptr && sub->interp == wem::Interpolation::Step) {
            s.step = true;
        }
    }
    return s;
}

/// Every value the source takes, its sequences' fills included.
std::vector<std::vector<f32>> Values(const Source& s, bool vectorGravity) {
    std::vector<std::vector<f32>> out;
    for (const auto& [clip, sub] : s.clips) {
        if (sub == nullptr) {
            out.push_back(std::vector<f32>(s.comps, M2CornFillValue(s.track)));
            continue;
        }
        for (std::size_t k = 0; k < sub->times.size(); ++k) {
            out.push_back(ToEffect(s.track, KeyAt(*sub, k, s.rawComps), s.rawComps, vectorGravity));
        }
    }
    return out;
}

/// The lane a single track prefers: the one the game names for it.
CornLane NamedLane(M2CornTrack track) {
    switch (track) {
    case M2CornTrack::Lifespan:
        return CornLane::Lifespan;
    case M2CornTrack::EmissionRate:
        return CornLane::EmissionRate;
    case M2CornTrack::Speed:
        return CornLane::Speed;
    default:
        return CornLane::Count;
    }
}

} // namespace

f32 M2CornFillValue(M2CornTrack track) {
    return track == M2CornTrack::Enabled ? 1.0f : 0.0f;
}

std::string M2CornVisibilityGuide(const wem::Document& staged, u32 model, u32 node,
                                  std::vector<std::string>& notes) {
    if (model >= staged.models.size()) {
        return {};
    }
    const wem::AnimChannel* enabled = nullptr;
    for (const wem::AnimChannel& channel : staged.models[model].animChannels.channels) {
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == wem::Channel::Visibility) {
            enabled = &channel;
            break;
        }
    }
    // No track at all reads 1 everywhere, and a track on a global loop is not
    // scoped by sequence: both are the empty guide, which the game reads as on.
    if (enabled == nullptr) {
        return {};
    }
    for (const wem::Clip& clip : staged.clips) {
        if (clip.model == model && IsGlobalLoop(clip) && FindSub(clip, enabled->id) != nullptr) {
            return {};
        }
    }

    const u32 comps = std::max<u32>(RawComponents(*enabled), 1);
    std::vector<const std::string*> on;
    std::vector<const std::string*> off;
    bool unnamedOff = false;
    for (const u32 c : SequenceClips(staged, model)) {
        const wem::Clip& clip = staged.clips[c];
        const wem::SubTrack* sub = FindSub(clip, enabled->id);
        bool ever = sub == nullptr; // a sequence with no keys reads the fill, 1
        for (std::size_t k = 0; sub != nullptr && k < sub->times.size(); ++k) {
            ever = ever || *KeyAt(*sub, k, comps) != 0.0f;
        }
        if (clip.name.empty()) {
            // Nothing to name it by. On the default side that costs nothing.
            unnamedOff = unnamedOff || !ever;
            continue;
        }
        (ever ? on : off).push_back(&clip.name);
    }
    if (off.empty() && !unnamedOff) {
        return {};
    }
    if (on.empty()) {
        return "always=off";
    }

    // `SetCurrentAnimationName` matches a listed name as a case-insensitive
    // SUBSTRING of the sequence playing, and only ever searches the list
    // opposite the default — so a token that occurs in a default-side name
    // flips that sequence too. Both directions say the same thing; take the
    // one that mis-fires least, and the shorter of two clean ones.
    const auto missCount = [](const std::vector<const std::string*>& listed,
                              const std::vector<const std::string*>& others) {
        std::size_t misses = 0;
        for (const std::string* token : listed) {
            for (const std::string* other : others) {
                misses += CaseInsensitiveContains(*other, *token) ? 1 : 0;
            }
        }
        return misses;
    };
    const std::size_t offMisses = missCount(off, on);
    const std::size_t onMisses = missCount(on, off);
    const bool listOff = offMisses < onMisses ||
                         (offMisses == onMisses && off.size() <= on.size());
    const std::vector<const std::string*>& listed = listOff ? off : on;
    const std::size_t misses = listOff ? offMisses : onMisses;
    if (misses > 0) {
        notes.push_back("its visibility guide names " + std::to_string(misses) +
                        " sequence(s) whose name is part of another's, which the game reads as "
                        "the same state");
    }
    if (unnamedOff && !listOff) {
        notes.push_back("an unnamed sequence it is disabled in stays enabled: the guide names "
                        "sequences and that one has no name");
    }

    std::string guide = listOff ? std::string() : std::string("always=off");
    for (const std::string* name : listed) {
        if (!guide.empty()) {
            guide += ',';
        }
        guide += *name;
        if (listOff) {
            guide += "=off";
        }
    }
    return guide;
}

std::string CornLaneAttribute(CornLane lane) {
    switch (lane) {
    case CornLane::Lifespan:
        return "Game.LifespanMultiplier";
    case CornLane::EmissionRate:
        return "Game.EmissionRateMultiplier";
    case CornLane::Speed:
        return "Game.SpeedMultiplier";
    case CornLane::ColorX:
    case CornLane::ColorY:
    case CornLane::ColorZ:
    case CornLane::Alpha:
        return "Game.ColorMultiplier";
    case CornLane::Count:
        break;
    }
    return {};
}

std::string CornLaneRead(CornLane lane) {
    switch (lane) {
    case CornLane::Lifespan:
        return "Wc3.Attributes.LifespanMultiplier";
    case CornLane::EmissionRate:
        return "Wc3.Attributes.EmissionRateMultiplier";
    case CornLane::Speed:
        return "Wc3.Attributes.SpeedMultiplier";
    case CornLane::ColorX:
        return "Wc3.Attributes.ColorMultiplier.x";
    case CornLane::ColorY:
        return "Wc3.Attributes.ColorMultiplier.y";
    case CornLane::ColorZ:
        return "Wc3.Attributes.ColorMultiplier.z";
    case CornLane::Alpha:
        return "Wc3.Attributes.ColorMultiplier.w";
    case CornLane::Count:
        break;
    }
    return "0.0";
}

M2CornLanePlan M2CornStaticLanes(const wem::M2ParticleEmitterPayload& payload) {
    M2CornLanePlan plan;
    for (std::size_t t = 0; t < kM2CornTrackCount; ++t) {
        const std::vector<f32> v = Static(static_cast<M2CornTrack>(t), payload);
        M2CornTrackRead& read = plan.tracks[t];
        read.components = static_cast<u32>(v.size());
        for (std::size_t c = 0; c < v.size() && c < 3; ++c) {
            read.value[c] = v[c];
        }
    }
    return plan;
}

M2CornLanePlan PlanM2CornLanes(const wem::Document& doc, u32 modelIndex, u32 nodeIndex) {
    M2CornLanePlan plan;
    const wem::Model& model = doc.models[modelIndex];
    const wem::Node& node = model.nodes.nodes[nodeIndex];
    const auto& payload = std::get<wem::M2ParticleEmitterPayload>(node.payload);
    const bool vectorGravity = CompressedGravity(payload);

    // Statics first; a channel that exists overrides them.
    for (std::size_t t = 0; t < kM2CornTrackCount; ++t) {
        const auto track = static_cast<M2CornTrack>(t);
        const std::vector<f32> v = Static(track, payload);
        M2CornTrackRead& read = plan.tracks[t];
        read.components = static_cast<u32>(v.size());
        for (std::size_t c = 0; c < v.size() && c < 3; ++c) {
            read.value[c] = v[c];
        }
    }

    std::vector<Source> animated;
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node != nodeIndex) {
            continue;
        }
        const std::optional<M2CornTrack> track = TrackOf(channel);
        if (!track) {
            continue;
        }
        const Source s = Gather(doc, modelIndex, *track, channel, vectorGravity);
        M2CornTrackRead& read = plan.tracks[static_cast<std::size_t>(*track)];
        read.channel = channel.id;
        read.globalClip = s.globalClip;
        read.step = s.step;
        read.components = s.comps;
        const std::vector<std::vector<f32>> values = Values(s, vectorGravity);
        if (values.empty()) {
            continue;
        }
        const bool moves = std::any_of(values.begin(), values.end(),
                                       [&](const std::vector<f32>& v) { return v != values[0]; });
        for (std::size_t c = 0; c < values[0].size() && c < 3; ++c) {
            read.value[c] = values[0][c];
        }
        if (moves) {
            read.animated = true;
            animated.push_back(s);
        }
    }

    // --- Allocation (§8) ---------------------------------------------------
    std::array<bool, kCornLaneCount>& used = plan.used;
    const auto assign = [&](const Source& s, std::array<CornLane, 3> lanes) {
        M2CornTrackRead& read = plan.tracks[static_cast<std::size_t>(s.track)];
        read.lanes = lanes;
        for (const CornLane lane : lanes) {
            if (lane != CornLane::Count) {
                used[static_cast<std::size_t>(lane)] = true;
            }
        }
    };

    std::vector<const Source*> singles;
    const Source* vector = nullptr;
    for (const Source& s : animated) {
        if (s.comps == 3) {
            vector = &s;
        } else {
            singles.push_back(&s);
        }
    }

    // A vector takes KPPC whole; otherwise KPPC takes up to three scalars of
    // one timeline, but only when the four single lanes are not enough —
    // alone, every track keeps its own keys and interpolation.
    std::vector<const Source*> kppc;
    if (vector != nullptr) {
        assign(*vector, {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ});
    } else if (singles.size() > 4) {
        // The timeline with the most linear tracks; step tracks join only
        // when the linear ones are too few to fit what is left.
        std::vector<u32> timelines;
        for (const Source* s : singles) {
            if (std::find(timelines.begin(), timelines.end(), s->globalClip) == timelines.end()) {
                timelines.push_back(s->globalClip);
            }
        }
        std::size_t best = 0;
        std::size_t bestLinear = 0;
        for (std::size_t t = 0; t < timelines.size(); ++t) {
            const std::size_t linear =
                std::count_if(singles.begin(), singles.end(), [&](const Source* s) {
                    return s->globalClip == timelines[t] && !s->step;
                });
            if (linear > bestLinear) {
                best = t;
                bestLinear = linear;
            }
        }
        for (const bool stepPass : {false, true}) {
            for (const Source* s : singles) {
                if (kppc.size() >= 3 || s->globalClip != timelines[best] || s->step != stepPass) {
                    continue;
                }
                if (stepPass && singles.size() - kppc.size() <= 4) {
                    continue;
                }
                kppc.push_back(s);
            }
        }
        const CornLane colour[3] = {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ};
        for (std::size_t k = 0; k < kppc.size(); ++k) {
            assign(*kppc[k], {colour[k], CornLane::Count, CornLane::Count});
        }
    }

    std::vector<const Source*> rest;
    for (const Source* s : singles) {
        if (std::find(kppc.begin(), kppc.end(), s) == kppc.end()) {
            rest.push_back(s);
        }
    }

    // More than the free single lanes: the fullest timeline rides a clock.
    const CornLane order[4] = {CornLane::Lifespan, CornLane::EmissionRate, CornLane::Speed,
                               CornLane::Alpha};
    const auto freeSingles = [&] {
        return static_cast<std::size_t>(std::count_if(std::begin(order), std::end(order), [&](CornLane l) {
            return !used[static_cast<std::size_t>(l)];
        }));
    };
    if (rest.size() > freeSingles()) {
        std::vector<std::pair<u32, std::size_t>> counts;
        for (const Source* s : rest) {
            auto it = std::find_if(counts.begin(), counts.end(),
                                   [&](const auto& c) { return c.first == s->globalClip; });
            if (it == counts.end()) {
                counts.emplace_back(s->globalClip, 1);
            } else {
                ++it->second;
            }
        }
        const auto fullest = std::max_element(
            counts.begin(), counts.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        const u32 timeline = fullest->first;
        for (const CornLane lane : order) {
            if (!used[static_cast<std::size_t>(lane)]) {
                plan.clock.used = true;
                plan.clock.lane = lane;
                used[static_cast<std::size_t>(lane)] = true;
                break;
            }
        }
        plan.clock.globalClip = timeline;
        if (timeline == kNone) {
            plan.clock.clips = SequenceClips(doc, modelIndex);
        }
        std::vector<const Source*> kept;
        for (const Source* s : rest) {
            if (s->globalClip == timeline) {
                plan.tracks[static_cast<std::size_t>(s->track)].clocked = true;
            } else {
                kept.push_back(s);
            }
        }
        rest = kept;
        plan.notes.push_back("its animated tracks outnumber the lanes on one timeline; they read "
                             "through a clock lane, so its effect is this model's own");
    }

    // The rest: the lane named for the track where it is free, else the next.
    for (const bool named : {true, false}) {
        for (const Source* s : rest) {
            M2CornTrackRead& read = plan.tracks[static_cast<std::size_t>(s->track)];
            if (read.lanes[0] != CornLane::Count) {
                continue;
            }
            CornLane pick = CornLane::Count;
            if (named) {
                const CornLane want = NamedLane(s->track);
                if (want != CornLane::Count && !used[static_cast<std::size_t>(want)]) {
                    pick = want;
                }
            } else {
                for (const CornLane lane : order) {
                    if (!used[static_cast<std::size_t>(lane)]) {
                        pick = lane;
                        break;
                    }
                }
            }
            if (pick != CornLane::Count) {
                assign(*s, {pick, CornLane::Count, CornLane::Count});
            }
        }
    }
    for (const Source* s : rest) {
        if (plan.tracks[static_cast<std::size_t>(s->track)].lanes[0] == CornLane::Count) {
            plan.overflow = true;
        }
    }

    // A lane's rest value: its track's rest.
    for (std::size_t t = 0; t < kM2CornTrackCount; ++t) {
        const M2CornTrackRead& read = plan.tracks[t];
        if (!read.animated || read.clocked) {
            continue;
        }
        for (std::size_t c = 0; c < 3; ++c) {
            if (read.lanes[c] != CornLane::Count) {
                plan.rest[static_cast<std::size_t>(read.lanes[c])] = read.value[c];
            }
        }
    }
    if (plan.clock.used) {
        plan.rest[static_cast<std::size_t>(plan.clock.lane)] = 0.0f;
    }
    return plan;
}

namespace {

/// A scalar or vector value of a source at @p time within one clip, the way
/// the client reads a particle track: linear between keys (whatever the
/// interpolation says — `M2AnimateTrack<float>` blends every non-zero type),
/// stepped for a step track, held past the ends.
std::vector<f32> SampleSource(const Source& s, const wem::SubTrack* sub, f32 time, bool vectorGravity) {
    if (sub == nullptr || sub->times.empty()) {
        return std::vector<f32>(s.comps, M2CornFillValue(s.track));
    }
    std::size_t after = 0;
    while (after < sub->times.size() && sub->times[after] <= time) {
        ++after;
    }
    if (after == 0) {
        return ToEffect(s.track, KeyAt(*sub, 0, s.rawComps), s.rawComps, vectorGravity);
    }
    const std::size_t before = after - 1;
    const std::vector<f32> a = ToEffect(s.track, KeyAt(*sub, before, s.rawComps), s.rawComps, vectorGravity);
    if (after >= sub->times.size() || s.step) {
        return a;
    }
    const std::vector<f32> b = ToEffect(s.track, KeyAt(*sub, after, s.rawComps), s.rawComps, vectorGravity);
    const f32 span = sub->times[after] - sub->times[before];
    const f32 f = span > 0.0f ? (time - sub->times[before]) / span : 0.0f;
    std::vector<f32> out(a.size());
    for (std::size_t c = 0; c < a.size(); ++c) {
        out[c] = a[c] + (b[c] - a[c]) * f;
    }
    return out;
}

/// Key times a source contributes to a lane's sub-track in one clip: its own,
/// and for a step track the instant before each change too.
void AddTimes(const Source& s, const wem::SubTrack* sub, bool asStep, std::vector<f32>& times) {
    if (sub == nullptr) {
        times.push_back(0.0f);
        return;
    }
    for (std::size_t k = 0; k < sub->times.size(); ++k) {
        times.push_back(sub->times[k]);
        if (asStep && k > 0) {
            times.push_back(std::max(sub->times[k] - kStepPair, sub->times[k - 1]));
        }
    }
}

wem::SubTrack MakeSubTrack(u32 channel, wem::Interpolation interp, const std::vector<f32>& times,
                           const std::vector<std::vector<f32>>& values) {
    wem::SubTrack sub;
    sub.channel = channel;
    sub.interp = interp;
    sub.times = times;
    for (const std::vector<f32>& v : values) {
        const auto* bytes = reinterpret_cast<const u8*>(v.data());
        sub.values.insert(sub.values.end(), bytes, bytes + v.size() * sizeof(f32));
    }
    return sub;
}

void RemoveChannel(wem::Document& doc, u32 model, u32 id) {
    for (wem::Clip& clip : doc.clips) {
        if (clip.model != model) {
            continue;
        }
        for (wem::SubTrackContainer& container : clip.containers) {
            std::erase_if(container.subTracks, [id](const wem::SubTrack& s) { return s.channel == id; });
        }
    }
    std::erase_if(doc.models[model].animChannels.channels,
                  [id](const wem::AnimChannel& c) { return c.id == id; });
}

wem::TrackTarget LaneTarget(u32 node, CornLane lane) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    switch (lane) {
    case CornLane::Lifespan:
        target.channel = wem::Channel::EmitterProperty;
        target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::Lifespan));
        break;
    case CornLane::EmissionRate:
        target.channel = wem::Channel::EmitterProperty;
        target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate));
        break;
    case CornLane::Speed:
        target.channel = wem::Channel::EmitterProperty;
        target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::Speed));
        break;
    case CornLane::Alpha:
        target.channel = wem::Channel::Alpha;
        break;
    default:
        target.channel = wem::Channel::Color;
        break;
    }
    return target;
}

std::vector<f32> Unique(std::vector<f32> times) {
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

/// One new channel on @p lanes (1 or 3 floats), keyed per clip from @p members.
void WriteLane(wem::Document& doc, u32 model, u32 node, const std::vector<const Source*>& members,
               const std::array<CornLane, 3>& lanes, bool vectorGravity) {
    wem::Model& m = doc.models[model];
    const bool triple = lanes[1] != CornLane::Count || lanes[0] == CornLane::ColorX ||
                        lanes[0] == CornLane::ColorY || lanes[0] == CornLane::ColorZ;
    const bool vector = members.size() == 1 && members[0]->comps == 3;
    wem::AnimChannel channel;
    channel.id = m.animChannels.nextFreeId();
    channel.target = LaneTarget(node, lanes[0]);
    channel.valueType = triple ? wem::geom::AttrType::F32x3 : wem::geom::AttrType::F32;
    const bool allStep = std::all_of(members.begin(), members.end(), [](const Source* s) { return s->step; });
    const wem::Interpolation interp = allStep ? wem::Interpolation::Step : wem::Interpolation::Linear;

    // The clips: the members share one timeline.
    const Source& first = *members[0];
    for (std::size_t c = 0; c < first.clips.size(); ++c) {
        const u32 clipIndex = first.clips[c].first;
        std::vector<f32> times;
        for (const Source* s : members) {
            const wem::SubTrack* sub = c < s->clips.size() ? s->clips[c].second : nullptr;
            AddTimes(*s, sub, s->step && !allStep, times);
        }
        times = Unique(times);
        std::vector<std::vector<f32>> values;
        for (const f32 t : times) {
            std::vector<f32> v(triple ? 3 : 1, 0.0f);
            if (vector) {
                v = SampleSource(first, first.clips[c].second, t, vectorGravity);
            } else {
                // KPPC's component k is the member on lanes ColorX + k.
                for (std::size_t k = 0; k < members.size(); ++k) {
                    const Source& s = *members[k];
                    const wem::SubTrack* sub = c < s.clips.size() ? s.clips[c].second : nullptr;
                    const f32 value = SampleSource(s, sub, t, vectorGravity)[0];
                    const std::size_t slot = triple ? k : 0;
                    v[slot] = value;
                }
            }
            values.push_back(v);
        }
        wem::Clip& clip = doc.clips[clipIndex];
        if (clip.containers.empty()) {
            clip.containers.emplace_back();
        }
        clip.containers[0].subTracks.push_back(MakeSubTrack(channel.id, interp, times, values));
    }
    m.animChannels.add(channel);
}

} // namespace

void ApplyM2CornLanes(wem::Document& doc, u32 modelIndex, u32 nodeIndex, const M2CornLanePlan& plan) {
    // The node is a CORN emitter by now; its payload no longer says how gravity
    // was packed, so the plan's component count does.
    const bool vectorGravity =
        plan.tracks[static_cast<std::size_t>(M2CornTrack::Gravity)].components == 3;

    // The sources, gathered before anything is removed.
    std::vector<Source> sources;
    std::vector<u32> drop;
    for (const wem::AnimChannel& channel : doc.models[modelIndex].animChannels.channels) {
        if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node != nodeIndex) {
            continue;
        }
        drop.push_back(channel.id);
        if (const std::optional<M2CornTrack> track = TrackOf(channel)) {
            sources.push_back(Gather(doc, modelIndex, *track, channel, vectorGravity));
        }
    }
    // Writing a lane appends to the clips' sub-track lists, which moves what
    // the sources point at: they read from copies instead.
    std::deque<wem::SubTrack> copies;
    for (Source& s : sources) {
        s.channel = nullptr;
        for (auto& [clip, sub] : s.clips) {
            if (sub != nullptr) {
                copies.push_back(*sub);
                sub = &copies.back();
            }
        }
    }
    const auto sourceOf = [&](M2CornTrack track) -> const Source* {
        for (const Source& s : sources) {
            if (s.track == track) {
                return &s;
            }
        }
        return nullptr;
    };

    // Singles and the vector, then KPPC's scalar group.
    std::vector<const Source*> colour(3, nullptr);
    for (std::size_t t = 0; t < kM2CornTrackCount; ++t) {
        const M2CornTrackRead& read = plan.tracks[t];
        if (!read.animated || read.clocked) {
            continue;
        }
        const Source* s = sourceOf(static_cast<M2CornTrack>(t));
        if (s == nullptr) {
            continue;
        }
        if (read.components == 3) {
            WriteLane(doc, modelIndex, nodeIndex, {s}, read.lanes, vectorGravity);
            continue;
        }
        switch (read.lanes[0]) {
        case CornLane::ColorX:
            colour[0] = s;
            break;
        case CornLane::ColorY:
            colour[1] = s;
            break;
        case CornLane::ColorZ:
            colour[2] = s;
            break;
        case CornLane::Count:
            break;
        default:
            WriteLane(doc, modelIndex, nodeIndex, {s}, read.lanes, vectorGravity);
            break;
        }
    }
    std::vector<const Source*> group;
    for (const Source* s : colour) {
        if (s != nullptr) {
            group.push_back(s);
        }
    }
    if (!group.empty()) {
        WriteLane(doc, modelIndex, nodeIndex, group,
                  {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ}, vectorGravity);
    }

    // The clock: two keys a sequence (`2s`, `2s + 1`), or 0 to 1 over a loop.
    if (plan.clock.used) {
        wem::Model& m = doc.models[modelIndex];
        wem::AnimChannel channel;
        channel.id = m.animChannels.nextFreeId();
        channel.target = LaneTarget(nodeIndex, plan.clock.lane);
        const bool colourLane = plan.clock.lane == CornLane::ColorX ||
                                plan.clock.lane == CornLane::ColorY || plan.clock.lane == CornLane::ColorZ;
        channel.valueType = colourLane ? wem::geom::AttrType::F32x3 : wem::geom::AttrType::F32;
        const auto key = [&](f32 v) {
            std::vector<f32> out(colourLane ? 3 : 1, 0.0f);
            out[colourLane ? static_cast<std::size_t>(plan.clock.lane) -
                                 static_cast<std::size_t>(CornLane::ColorX)
                           : 0] = v;
            return out;
        };
        if (plan.clock.globalClip != kNone) {
            wem::Clip& clip = doc.clips[plan.clock.globalClip];
            clip.containers[0].subTracks.push_back(MakeSubTrack(
                channel.id, wem::Interpolation::Linear, {0.0f, clip.duration}, {key(0.0f), key(1.0f)}));
        } else {
            for (std::size_t s = 0; s < plan.clock.clips.size(); ++s) {
                wem::Clip& clip = doc.clips[plan.clock.clips[s]];
                if (clip.containers.empty()) {
                    clip.containers.emplace_back();
                }
                const f32 at = 2.0f * static_cast<f32>(s);
                clip.containers[0].subTracks.push_back(MakeSubTrack(
                    channel.id, wem::Interpolation::Linear, {0.0f, clip.duration}, {key(at), key(at + 1.0f)}));
            }
        }
        m.animChannels.add(channel);
    }

    // Everything the node carried before is laned, baked or clocked now.
    for (const u32 id : drop) {
        RemoveChannel(doc, modelIndex, id);
    }
}

std::vector<CfxCurveKey> M2CornClockedCurve(const wem::Document& doc, u32 modelIndex,
                                             const M2CornLanePlan& plan, M2CornTrack track) {
    std::vector<CfxCurveKey> keys;
    const M2CornTrackRead& read = plan.tracks[static_cast<std::size_t>(track)];
    const wem::AnimChannel* channel = doc.models[modelIndex].animChannels.find(read.channel);
    if (channel == nullptr) {
        return keys;
    }
    const bool vectorGravity = read.components == 3;
    const Source s = Gather(doc, modelIndex, track, *channel, vectorGravity);
    for (std::size_t c = 0; c < s.clips.size(); ++c) {
        const wem::Clip& clip = doc.clips[s.clips[c].first];
        const wem::SubTrack* sub = s.clips[c].second;
        const f32 base = plan.clock.globalClip != kNone ? 0.0f : 2.0f * static_cast<f32>(c);
        const f32 duration = clip.duration > 0.0f ? clip.duration : 1.0f;
        std::vector<f32> times;
        AddTimes(s, sub, s.step, times);
        if (sub == nullptr) {
            times.push_back(duration);
        }
        for (const f32 t : Unique(times)) {
            const f32 x = base + std::clamp(t / duration, 0.0f, 1.0f);
            keys.push_back({x, SampleSource(s, sub, t, vectorGravity)});
        }
    }
    for (std::size_t k = 1; k < keys.size(); ++k) {
        if (keys[k].time <= keys[k - 1].time) {
            keys[k].time = std::nextafter(keys[k - 1].time, 1e30f);
        }
    }
    return keys;
}

} // namespace whiteout::flakes

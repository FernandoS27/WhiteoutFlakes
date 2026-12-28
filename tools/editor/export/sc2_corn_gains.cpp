#include "sc2_corn_gains.h"

#include "sc2_sheet_layer.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using namespace sc2sheet;

constexpr u32 kNone = 0xFFFFFFFFu;
/// How far before a step or a lap's end its last value is keyed, and the laps
/// of a short track a clip keeps.
constexpr f32 kStepPair = 0.001f;
constexpr u32 kMaxLaps = 64;
/// Points put between two keys where the weight is not a straight line.
constexpr u32 kBetween = 3;
/// What a curve may part from another, or from a straight line, and be it.
constexpr f32 kSame = 0.01f;
constexpr f32 kStraight = 0.002f;
/// Under half a byte's step: black.
constexpr f32 kBlack = 0.5f / 255.0f;
/// The phases a texture that moves by a whole of itself is baked at, the most a
/// sheet takes, and the random offsets left beside them.
constexpr f32 kPhasesPerTile = 24.0f;
constexpr u32 kMaxPhases = 64;
constexpr u32 kLeastPhases = 4;
constexpr u32 kPhasedVariants = 4;
/// How far, in wholes of a texture, one may stand from a place and be there.
constexpr f32 kThere = 0.01f;

/// A layer value a clip keys.
struct Track {
    const wem::AnimChannel* channel = nullptr;
    /// The staged global loop that keys it, or `kNone` for the sequences.
    u32 timeline = kNone;
    bool moves = false;
};

/// A layer's four tracks, in this order.
enum Field { kMultiply, kAdd, kMapAlpha, kColour, kFields };

void Put(Sc2LayerPose& pose, int field, const std::array<f32, 4>& v) {
    switch (field) {
    case kMultiply:
        pose.multiply = v[0];
        break;
    case kAdd:
        pose.add = v[0];
        break;
    case kMapAlpha:
        pose.mapAlpha = v[0];
        break;
    default:
        pose.colour = v;
        break;
    }
}

/// A share of a peak over the staged clips of one timeline.
struct Curve {
    struct Keys {
        u32 clip = kNone;
        std::vector<f32> times;
        std::vector<f32> values;

        f32 At(f32 t) const {
            const auto after = std::upper_bound(times.begin(), times.end(), t);
            if (after == times.begin())
                return values.front();
            const std::size_t k = static_cast<std::size_t>(after - times.begin());
            if (k == times.size())
                return values.back();
            const f32 f = (t - times[k - 1]) / (times[k] - times[k - 1]);
            return values[k - 1] + (values[k] - values[k - 1]) * f;
        }
    };
    u32 timeline = kNone;
    std::vector<Keys> clips;
    /// With no clip playing.
    f32 rest = 1.0f;

    const Keys* In(u32 clip) const {
        for (const Keys& keys : clips)
            if (keys.clip == clip)
                return &keys;
        return nullptr;
    }

    f32 At(u32 clip, f32 t) const {
        const Keys* keys = In(clip);
        return keys != nullptr && !keys->times.empty() ? keys->At(t) : rest;
    }

    f32 Mean() const {
        f32 area = 0.0f;
        f32 length = 0.0f;
        for (const Keys& keys : clips)
            for (std::size_t k = 1; k < keys.times.size(); ++k) {
                const f32 dt = keys.times[k] - keys.times[k - 1];
                area += 0.5f * (keys.values[k] + keys.values[k - 1]) * dt;
                length += dt;
            }
        return length > 0.0f ? area / length : rest;
    }
};
using CurvePtr = std::shared_ptr<const Curve>;

/// Every time either has, in order.
std::vector<f32> Merged(const std::vector<f32>& a, const std::vector<f32>& b) {
    std::vector<f32> out(a);
    out.insert(out.end(), b.begin(), b.end());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool Same(const Curve& a, const Curve& b) {
    if (a.timeline != b.timeline || a.clips.size() != b.clips.size())
        return false;
    for (const Curve::Keys& keys : a.clips) {
        const Curve::Keys* other = b.In(keys.clip);
        if (other == nullptr)
            return false;
        for (const f32 t : Merged(keys.times, other->times))
            if (std::fabs(keys.At(t) - other->At(t)) > kSame)
                return false;
    }
    return true;
}

bool Same(const std::vector<CurvePtr>& a, const std::vector<CurvePtr>& b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t k = 0; k < a.size(); ++k)
        if (!Same(*a[k], *b[k]))
            return false;
    return true;
}

/// Drops the keys a straight line between their neighbours gives.
void Straighten(Curve::Keys& keys) {
    Curve::Keys out;
    out.clip = keys.clip;
    std::size_t from = 0;
    for (std::size_t k = 0; k < keys.times.size(); ++k) {
        bool keep = k == 0 || k + 1 == keys.times.size();
        if (!keep) {
            // The span from the last key kept to the next one, over what it skips.
            const f32 t0 = keys.times[from];
            const f32 t1 = keys.times[k + 1];
            for (std::size_t i = from + 1; i <= k && !keep; ++i) {
                const f32 line =
                    keys.values[from] + (keys.values[k + 1] - keys.values[from]) * (keys.times[i] - t0) / (t1 - t0);
                keep = std::fabs(line - keys.values[i]) > kStraight;
            }
        }
        if (keep) {
            out.times.push_back(keys.times[k]);
            out.values.push_back(keys.values[k]);
            from = k;
        }
    }
    keys = std::move(out);
}

/// Every time of @p times, and points between those further apart than a step.
std::vector<f32> Between(const std::vector<f32>& times) {
    std::vector<f32> out;
    for (std::size_t i = 0; i < times.size(); ++i) {
        out.push_back(times[i]);
        if (i + 1 < times.size() && times[i + 1] - times[i] > 2.0f * kStepPair)
            for (u32 n = 1; n <= kBetween; ++n)
                out.push_back(times[i] + (times[i + 1] - times[i]) * static_cast<f32>(n) /
                                             static_cast<f32>(kBetween + 1));
    }
    return out;
}

/// Where the layers whose textures move stand: the UV rows of each.
using Stand = std::vector<Sc2UvRows>;

/// How far @p a is from @p b: the most any corner of the quad moves over its
/// texture, in wholes of it.
f32 Apart(const Stand& a, const Stand& b) {
    f32 most = 0.0f;
    for (std::size_t k = 0; k < a.size(); ++k)
        for (int row = 0; row < 2; ++row)
            for (int corner = 0; corner < 4; ++corner)
                most = std::max(most, std::fabs((a[k][row][0] - b[k][row][0]) * static_cast<f32>(corner & 1) +
                                                (a[k][row][1] - b[k][row][1]) * static_cast<f32>(corner >> 1) +
                                                (a[k][row][2] - b[k][row][2])));
    return most;
}

/// @p a, and @p f of the way on to @p b.
Stand Toward(const Stand& a, const Stand& b, f32 f) {
    Stand out = a;
    for (std::size_t k = 0; k < a.size(); ++k)
        for (int row = 0; row < 2; ++row)
            for (int c = 0; c < 3; ++c)
                out[k][row][c] += (b[k][row][c] - a[k][row][c]) * f;
    return out;
}

/// The textures' way through one clip.
struct Trace {
    u32 clip = kNone;
    std::vector<f32> times;
    std::vector<Stand> at;
};

/// A stretch of it without a jump, and how far along it each stand is.
struct Piece {
    std::vector<Stand> at;
    std::vector<f32> far;

    f32 Length() const {
        return far.back();
    }
    Stand StandAt(f32 d) const {
        const auto after = std::upper_bound(far.begin(), far.end(), d);
        if (after == far.begin())
            return at.front();
        if (after == far.end())
            return at.back();
        const std::size_t k = static_cast<std::size_t>(after - far.begin());
        return Toward(at[k - 1], at[k], (d - far[k - 1]) / (far[k] - far[k - 1]));
    }
    /// How far along it @p stand is, where it passes there.
    std::optional<f32> Passes(const Stand& stand) const {
        constexpr u32 kLooks = 64;
        for (u32 n = 0; n <= kLooks; ++n) {
            const f32 d = Length() * static_cast<f32>(n) / static_cast<f32>(kLooks);
            if (Apart(StandAt(d), stand) <= std::max(kThere, 0.5f * Length() / static_cast<f32>(kLooks)))
                return d;
        }
        return std::nullopt;
    }
    bool Is(const Piece& other) const {
        if (std::fabs(Length() - other.Length()) > kThere)
            return false;
        for (u32 n = 0; n <= 8; ++n)
            if (Apart(StandAt(Length() * static_cast<f32>(n) / 8.0f),
                      other.StandAt(other.Length() * static_cast<f32>(n) / 8.0f)) > 2.0f * kThere)
                return false;
        return true;
    }
};

/// Colour layers that end in one sheet together, and the curves they follow.
struct Term {
    std::array<bool, 4> on{};
    std::vector<CurvePtr> curves;
};

class Planner {
public:
    /// @p carried are the curves that have a property, those of other sections
    /// too.
    Planner(const nat::M3Standard& m, const nat::M3AnimRef<f32>* weight, bool lit, const Sc2CornTextureFetch& fetch,
            const Sc2MaterialTimelines* time, bool tube, std::vector<CurvePtr>& carried, bool distorts = false)
        : m_(m), weight_(weight), lit_(lit && (Bits(m.flags) & kMatUnshaded) == 0), time_(time), carried_(carried) {
        std::vector<std::string> unused;
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            layers_[k] = Resolve(m, static_cast<Sc2SheetLayer>(k), {}, fetch, unused);
        out_.sheets.distorts = distorts;
        if (!tube)
            return;
        // Each layer as the face of the tube shows it that shows it most.
        for (Layer& L : layers_) {
            const f32 middle = L.fresnel;
            Face(L, 0.0f);
            L.fresnel = std::max(L.fresnel, middle);
        }
    }

    Sc2MaterialPlan Run() {
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            Follow(k);
        PlanWeight();
        PlanAlpha();
        PlanColour();
        PlanPhases();
        out_.sheets.pose = pose_;
        return std::move(out_);
    }

private:
    void Note(const std::string& note) {
        if (std::find(out_.notes.begin(), out_.notes.end(), note) == out_.notes.end())
            out_.notes.push_back(note);
    }

    // --- the tracks -------------------------------------------------------

    /// The staged clips of @p timeline.
    std::vector<u32> ClipsOf(u32 timeline) const {
        if (timeline != kNone)
            return {timeline};
        std::vector<u32> out;
        for (u32 c = 0; c < time_->staged.clips.size(); ++c)
            if (time_->staged.clips[c].model == time_->model && !wem::IsGlobalLoop(time_->staged.clips[c]))
                out.push_back(c);
        return out;
    }

    const wem::Clip* SourceClip(u32 staged) const {
        const u32 c = staged < time_->sourceOf.size() ? time_->sourceOf[staged] : kNone;
        return c < time_->source.clips.size() ? &time_->source.clips[c] : nullptr;
    }

    std::array<f32, 4> At(const wem::AnimChannel& channel, u32 staged, f32 t) const {
        static const wem::Clip kStill{};
        const wem::Clip* clip = SourceClip(staged);
        return Sc2ChannelAt(clip != nullptr ? *clip : kStill, channel, t);
    }

    /// The times of @p staged any of @p channels is keyed at, its ends too.
    std::vector<f32> TimesOf(const std::vector<const wem::AnimChannel*>& channels, u32 staged) const {
        std::vector<f32> times;
        if (const wem::Clip* clip = SourceClip(staged))
            for (const wem::AnimChannel* channel : channels)
                Sc2ChannelTimes(*clip, *channel, times);
        const f32 duration = std::max(time_->staged.clips[staged].duration, 0.0f);
        for (f32& t : times)
            t = std::clamp(t, 0.0f, duration);
        times.push_back(0.0f);
        times.push_back(duration);
        return Merged(times, {});
    }

    /// The track of @p animId, where a clip keys it.
    Track TrackOf(u32 animId, wem::geom::AttrType type) const {
        Track out;
        if (time_ == nullptr || animId == 0)
            return out;
        const wem::AnimChannel* channel = time_->source.models[time_->model].animChannels.find(animId);
        if (channel == nullptr || channel->valueType != type)
            return out;
        bool keyed = false;
        bool sequences = false;
        for (const wem::Clip& clip : time_->source.clips) {
            const wem::SubTrack* track = clip.model == time_->model ? wem::FindSubTrack(clip, animId) : nullptr;
            keyed = keyed || (track != nullptr && !track->times.empty());
        }
        if (!keyed)
            return out;
        for (u32 c = 0; c < time_->staged.clips.size(); ++c) {
            const wem::Clip* clip = SourceClip(c);
            const wem::SubTrack* track = clip != nullptr && time_->staged.clips[c].model == time_->model
                                             ? wem::FindSubTrack(*clip, animId)
                                             : nullptr;
            if (track == nullptr || track->times.empty())
                continue;
            if (!wem::IsGlobalLoop(time_->staged.clips[c]))
                sequences = true;
            else if (out.timeline == kNone)
                out.timeline = c;
        }
        if (sequences)
            out.timeline = kNone;
        out.channel = channel;
        std::optional<std::array<f32, 4>> first;
        for (const u32 c : ClipsOf(out.timeline))
            for (const f32 t : TimesOf({channel}, c)) {
                const std::array<f32, 4> v = At(*channel, c, t);
                if (!first)
                    first = v;
                for (int k = 0; k < 4; ++k)
                    out.moves = out.moves || std::fabs(v[k] - (*first)[k]) > 1e-4f;
            }
        return out;
    }

    // --- one layer --------------------------------------------------------

    /// What of the shade layer @p k's value @p v scales: the mask's alpha, or
    /// what its op takes of it.
    f32 WeightOf(std::size_t k, const Rgba& v) const {
        const f32 rgb = std::max({v[0], v[1], v[2], 0.0f});
        if (k >= 4)
            return std::max(v[3], 0.0f);
        // The diffuse adds by its alpha; the decal is Lerp, whose colour it is.
        switch (k == 0 ? 2u : k == 1 ? 0u : EmissiveOp(m_, static_cast<Sc2SheetLayer>(k))) {
        case 2:
            return rgb * std::max(v[3], 0.0f);
        case 4:
            return std::clamp(v[3], 0.0f, 1.0f);
        case 5:
            return std::max(v[3], 0.0f);
        default:
            return rgb;
        }
    }

    f32 Weight(std::size_t k, const Sc2LayerPose& pose, const Rgba& texel) {
        Pose(layers_[k], pose);
        return WeightOf(k, Value(layers_[k], texel, {1.0f, 1.0f, 1.0f}));
    }

    /// Whether any texel of layer @p k shows at @p pose.
    bool Shows(std::size_t k, const Sc2LayerPose& pose) {
        const Layer& L = layers_[k];
        if (!L.active)
            return false;
        if (L.solid || L.image == nullptr || L.flat)
            return Weight(k, pose, L.flat ? L.mean : Rgba{1, 1, 1, 1}) > kBlack;
        Pose(layers_[k], pose);
        const std::span<const u8> px = L.image->data();
        const std::size_t texels = std::min<std::size_t>(px.size() / 4, std::size_t{L.image->width()} * L.image->height());
        const std::size_t step = std::max<std::size_t>(1, texels / 65536);
        for (std::size_t i = 0; i < texels; i += step) {
            const Rgba t{px[i * 4] / 255.0f, px[i * 4 + 1] / 255.0f, px[i * 4 + 2] / 255.0f, px[i * 4 + 3] / 255.0f};
            if (WeightOf(k, Value(L, t, {1.0f, 1.0f, 1.0f})) > kBlack)
                return true;
        }
        return false;
    }

    /// Layer @p k where its tracks stand at @p t of staged clip @p clip.
    Sc2LayerPose PoseAt(std::size_t k, u32 clip, f32 t) const {
        Sc2LayerPose pose = pose_[k];
        for (const auto& [field, channel] : moving_[k])
            Put(pose, field, At(*channel, clip, t));
        return pose;
    }

    /// Reads layer @p k's tracks: those that stand still at their value, those
    /// that move into its curve, the layer posed at its peak.
    void Follow(std::size_t k) {
        Layer& L = layers_[k];
        if (!L.active || time_ == nullptr)
            return;
        const Track tracks[kFields] = {TrackOf(L.src->rgbMultiply.animId, wem::geom::AttrType::F32),
                                       TrackOf(L.src->rgbAdd.animId, wem::geom::AttrType::F32),
                                       TrackOf(L.src->mapAlpha.animId, wem::geom::AttrType::F32),
                                       TrackOf(L.solid ? L.src->color.animId : 0u, wem::geom::AttrType::F32x4)};
        // The sequences' where any moves with them, else the first loop's.
        std::optional<u32> moves;
        for (const Track& track : tracks)
            if (track.channel != nullptr && track.moves && (!moves || track.timeline == kNone))
                moves = track.timeline;
        const u32 timeline = moves.value_or(kNone);
        for (int f = 0; f < kFields; ++f) {
            const Track& track = tracks[f];
            if (track.channel == nullptr)
                continue;
            if (track.moves && track.timeline == timeline) {
                moving_[k].emplace_back(f, track.channel);
                continue;
            }
            // Still at its value, or on another timeline at the middle of it.
            const std::vector<u32> clips = ClipsOf(track.timeline);
            const u32 clip = clips.empty() ? kNone : clips.front();
            Put(pose_[k], f, At(*track.channel, clip, 0.0f));
            if (track.moves) {
                const f32 half = 0.5f * std::max(time_->staged.clips[clip].duration, 0.0f);
                Put(pose_[k], f, At(*track.channel, clip, half));
                Note("a layer of its material moves on two timelines; one of them is held");
            }
        }
        if (moving_[k].empty())
            return;
        // A layer that only scales does so for every texel alike; one that adds,
        // inverts or clamps is followed by its mean texel.
        const bool scales =
            !L.invert && !L.clamp && tracks[kAdd].channel == nullptr && L.src->rgbAdd.initValue == 0.0f;
        texel_[k] = scales || L.image == nullptr ? Rgba{1, 1, 1, 1} : L.flat ? L.mean : MeanTexel(*L.image);
        if (!scales && !L.solid)
            Note("a layer of its material brightens by an offset; it follows its mean texel");
        const u32 op = k == 2 || k == 3 ? EmissiveOp(m_, static_cast<Sc2SheetLayer>(k)) : k == 0 ? 2u : 0u;
        const bool straight = scales && moving_[k].size() == 1 && op != 2;
        Peak peak;
        const CurvePtr curve = Sample(timeline, Channels({k}), straight, peak, [&](u32 clip, f32 t) {
            return Weight(k, PoseAt(k, clip, t), texel_[k]);
        });
        peaked_[k] = peak.clip != kNone ? PoseAt(k, peak.clip, peak.time) : pose_[k];
        curve_[k] = curve;
        Hue(k, timeline);
        pose_[k] = peaked_[k];
    }

    /// Notes a keyed colour whose hue turns: the sheet keeps its peak's.
    void Hue(std::size_t k, u32 timeline) {
        const bool colour = std::any_of(moving_[k].begin(), moving_[k].end(),
                                        [](const auto& f) { return f.first == kColour; });
        if (!colour || k >= 4)
            return;
        const auto hue = [](const std::array<f32, 4>& c) {
            const f32 top = std::max({c[0], c[1], c[2], 1e-6f});
            return std::array<f32, 3>{c[0] / top, c[1] / top, c[2] / top};
        };
        const std::array<f32, 3> own = hue(*peaked_[k].colour);
        std::vector<const wem::AnimChannel*> channels;
        for (const auto& [field, channel] : moving_[k])
            channels.push_back(channel);
        for (const u32 clip : ClipsOf(timeline))
            for (const f32 t : TimesOf(channels, clip)) {
                const std::array<f32, 4> c = *PoseAt(k, clip, t).colour;
                const std::array<f32, 3> h = hue(c);
                for (int i = 0; i < 3; ++i)
                    if (std::max({c[0], c[1], c[2]}) > 0.1f && std::fabs(h[i] - own[i]) > 0.1f) {
                        Note("a keyed colour of its material keeps the hue of its brightest moment");
                        return;
                    }
            }
    }

    struct Peak {
        u32 clip = kNone;
        f32 time = 0.0f;
        f32 value = 0.0f;
    };

    /// The channels that move the layers of @p layers.
    std::vector<const wem::AnimChannel*> Channels(const std::vector<std::size_t>& layers) const {
        std::vector<const wem::AnimChannel*> channels;
        for (const std::size_t k : layers)
            for (const auto& [field, channel] : moving_[k])
                channels.push_back(channel);
        return channels;
    }

    /// The curve of @p weight over @p timeline, as a share of its peak; null
    /// where it never moves. It turns at the keys of @p channels, and
    /// @p straight says it is a line between them.
    template <class F>
    CurvePtr Sample(u32 timeline, const std::vector<const wem::AnimChannel*>& channels, bool straight, Peak& peak,
                    const F& weight) {
        auto out = std::make_shared<Curve>();
        out->timeline = timeline;
        f32 low = 0.0f;
        for (const u32 clip : ClipsOf(timeline)) {
            Curve::Keys keys;
            keys.clip = clip;
            const std::vector<f32> times = TimesOf(channels, clip);
            keys.times = straight ? times : Between(times);
            for (const f32 t : keys.times) {
                const f32 w = weight(clip, t);
                keys.values.push_back(w);
                low = peak.clip == kNone ? w : std::min(low, w);
                if (peak.clip == kNone || w > peak.value)
                    peak = {clip, t, w};
            }
            out->clips.push_back(std::move(keys));
        }
        if (peak.value <= 0.0f || peak.value - low <= kSame * 0.5f * peak.value)
            return nullptr;
        for (Curve::Keys& keys : out->clips) {
            for (f32& v : keys.values)
                v /= peak.value;
            Straighten(keys);
        }
        out->rest = std::clamp(weight(kNone, 0.0f) / peak.value, 0.0f, 1.0f);
        return out;
    }

    // --- the terms --------------------------------------------------------

    /// The curves of the layers of @p on, which multiply one another: one for
    /// each timeline.
    std::vector<CurvePtr> Product(const std::vector<std::size_t>& on) {
        std::vector<CurvePtr> out;
        for (const std::size_t k : on) {
            if (curve_[k] == nullptr)
                continue;
            const auto same = std::find_if(out.begin(), out.end(), [&](const CurvePtr& c) {
                return c->timeline == curve_[k]->timeline;
            });
            if (same == out.end()) {
                out.push_back(curve_[k]);
                continue;
            }
            auto both = std::make_shared<Curve>();
            both->timeline = (*same)->timeline;
            both->rest = (*same)->rest * curve_[k]->rest;
            for (const Curve::Keys& a : (*same)->clips) {
                const Curve::Keys* b = curve_[k]->In(a.clip);
                Curve::Keys keys;
                keys.clip = a.clip;
                keys.times = Between(Merged(a.times, b->times));
                for (const f32 t : keys.times)
                    keys.values.push_back(a.At(t) * b->At(t));
                Straighten(keys);
                both->clips.push_back(std::move(keys));
            }
            *same = both;
        }
        return out;
    }

    /// One curve for the layers of @p on whose sum does not factor: how bright
    /// their mean texels shade together, all of them baked where that peaks.
    std::vector<CurvePtr> Joint(const std::array<bool, 4>& on) {
        std::vector<std::size_t> moving;
        std::optional<u32> timeline;
        for (std::size_t k = 0; k < 4; ++k)
            if (on[k] && curve_[k] != nullptr) {
                timeline = !timeline ? curve_[k]->timeline : *timeline == curve_[k]->timeline ? *timeline : kNone;
                moving.push_back(k);
            }
        if (moving.empty())
            return {};
        std::erase_if(moving, [&](std::size_t k) { return curve_[k]->timeline != *timeline; });
        Rgba texels[4];
        for (std::size_t k = 0; k < 4; ++k)
            texels[k] = layers_[k].image == nullptr ? Rgba{1, 1, 1, 1}
                        : layers_[k].flat           ? layers_[k].mean
                                                    : MeanTexel(*layers_[k].image);
        const Layer* const layers[4] = {&layers_[0], &layers_[1], &layers_[2], &layers_[3]};
        Peak peak;
        const CurvePtr curve = Sample(*timeline, Channels(moving), false, peak, [&](u32 clip, f32 t) {
            for (std::size_t k = 0; k < 4; ++k) {
                const bool moves = std::find(moving.begin(), moving.end(), k) != moving.end();
                Pose(layers_[k], moves ? PoseAt(k, clip, t) : pose_[k]);
            }
            const TeamSplit c = Compose(m_, layers, texels, on);
            f32 top = 0.0f;
            for (int i = 0; i < 3; ++i)
                top = std::max(top, c.base[i] + std::max(c.team[i], 0.0f));
            return top;
        });
        if (peak.value <= 0.0f)
            return {};
        for (const std::size_t k : moving)
            pose_[k] = PoseAt(k, peak.clip, peak.time);
        Note("layers of its material brighten apart; they share the curve of their sum");
        return curve != nullptr ? std::vector<CurvePtr>{curve} : std::vector<CurvePtr>{};
    }

    /// The property that carries @p curve, one for all that share it: with no
    /// lane left for it, it holds at @p held and @p dropped says so.
    Sc2CornProperty Carry(const CurvePtr& curve, f32 held, const char* dropped) {
        for (std::size_t n = 0; n < carried_.size(); ++n)
            if (Same(*carried_[n], *curve))
                return Sc2CornMadeProperty(kSc2GainMade + static_cast<u32>(n));
        const Sc2CornProperty property = Sc2CornMadeProperty(kSc2GainMade + static_cast<u32>(carried_.size()));
        carried_.push_back(curve);
        Sc2CornMadeSource made;
        made.property = property;
        made.timeline = curve->timeline;
        made.rest = {curve->rest};
        made.at = [curve](u32 clip, f32 t) { return std::vector<f32>{curve->At(clip, t)}; };
        made.times = [curve](u32 clip, std::vector<f32>& times) {
            if (const Curve::Keys* keys = curve->In(clip))
                times.insert(times.end(), keys->times.begin(), keys->times.end());
        };
        made.held = {held};
        made.dropped = dropped;
        out_.made.push_back(std::move(made));
        return property;
    }

    std::vector<Sc2CornProperty> Carry(const std::vector<CurvePtr>& curves) {
        std::vector<Sc2CornProperty> out;
        for (const CurvePtr& curve : curves)
            out.push_back(Carry(curve, curve->Mean(),
                                "its material's brightness moves and no lane is left for it; it holds its average"));
        return out;
    }

    /// A composite section's weight, which fades it as the vertex alpha would,
    /// or a distortion's strength, which has no end; at zero it is not drawn.
    void PlanWeight() {
        if (weight_ == nullptr)
            return;
        const auto held = [most = out_.sheets.distorts ? std::numeric_limits<f32>::max() : 1.0f](f32 v) {
            return std::clamp(v, 0.0f, most);
        };
        f32 most = held(weight_->initValue);
        const Track track = TrackOf(weight_->animId, wem::geom::AttrType::F32);
        CurvePtr curve;
        if (track.channel != nullptr) {
            Peak peak;
            curve = Sample(track.timeline, {track.channel}, false, peak,
                           [&](u32 clip, f32 t) { return held(At(*track.channel, clip, t)[0]); });
            if (peak.clip != kNone)
                most = peak.value;
        }
        if (most <= 0.0f) {
            out_.dark = true;
            return;
        }
        (out_.sheets.distorts ? out_.sheets.strength : out_.gains.fadeScale) = most;
        if (curve != nullptr)
            out_.gains.fade = Carry(std::vector<CurvePtr>{curve});
        out_.sheets.faded = most < 1.0f || curve != nullptr;
    }

    /// The masks: one curve on the alpha, where the draw takes any of it.
    void PlanAlpha() {
        const bool faded = out_.sheets.faded || (Bits(m_.additionalFlags) & kMatVertexAlpha) != 0;
        const u32 blend = Bits(m_.blendMode);
        const bool weighs = Sc2BlendMultiplies(blend) ? blend == 6 : faded || (blend != 0 && blend != 2);
        // A premultiplied colour shows whatever the masks are, and one that
        // multiplies the scene darkens it the more.
        const bool needs = (weighs && blend < 6) || m_.alphaTestThreshold > 0;
        for (std::size_t k = 4; k < 6; ++k)
            if (layers_[k].active && needs && !Shows(k, pose_[k]))
                out_.dark = true;
        if (!weighs || out_.dark)
            return;
        out_.gains.alpha = Carry(Product({4, 5}));
        out_.sheets.alphaMoves = !out_.gains.alpha.empty() || out_.sheets.faded;
    }

    void PlanColour() {
        const u32 op1 = EmissiveOp(m_, Sc2SheetLayer::Emissive1);
        const u32 op2 = EmissiveOp(m_, Sc2SheetLayer::Emissive2);
        std::array<bool, 4> shows{};
        for (std::size_t k = 0; k < 4; ++k)
            shows[k] = Shows(k, pose_[k]);
        const ColourTerms terms =
            TermsOf(m_, {layers_[0].active, layers_[1].active, layers_[2].active, layers_[3].active});
        const auto scales = [](u32 op) { return op == 0 || op == 1; };
        if (Sc2BlendMultiplies(Bits(m_.blendMode))) {
            // One factor of the scene, whatever adds up to it.
            const bool sums = shows[1] || terms.add[2] || terms.add[3] || (terms.base[2] && !scales(op1)) ||
                              (terms.base[3] && !scales(op2));
            out_.gains.colour = Carry(sums ? Joint({true, true, true, true}) : Product({0, 1, 2, 3}));
            out_.gains.add = out_.gains.colour;
            if (lit_ && (shows[0] || shows[1]))
                Note("it multiplies the scene and is lit in StarCraft II; unlit here");
            return;
        }

        std::vector<Term> all;
        // The colour: the albedo, the Mod emissives folded into it, and what an
        // environment folds in with them.
        bool shown = shows[0] || shows[1];
        bool mixes = shows[1];
        for (std::size_t k = 2; k < 4; ++k) {
            if (!terms.base[k])
                continue;
            const bool sums = !scales(k == 2 ? op1 : op2);
            mixes = mixes || (sums && shows[k]);
            shown = sums ? shown || shows[k] : shown && shows[k];
        }
        if (shown) {
            Term base;
            base.on = terms.base;
            std::vector<std::size_t> on;
            for (std::size_t k = 0; k < 4; ++k)
                if (base.on[k])
                    on.push_back(k);
            base.curves = mixes ? Joint(base.on) : Product(on);
            all.push_back(std::move(base));
        }
        const bool lit = lit_ && shown;
        // What is added over it: a Mod after an added emissive scales that one.
        const bool scaled = terms.add[2] && terms.add[3] && ModFamily(op2);
        if (scaled) {
            if (shows[2] && shows[3])
                all.push_back({{false, false, true, true}, op2 == 3 ? Joint({false, false, true, true}) : Product({2, 3})});
        } else {
            for (std::size_t k = 2; k < 4; ++k)
                if (terms.add[k] && shows[k]) {
                    Term added;
                    added.on[k] = true;
                    added.curves = Product({k});
                    all.push_back(std::move(added));
                }
        }
        if (all.empty()) {
            // Black: an alpha blend still darkens what is behind it.
            const u32 blend = Bits(m_.blendMode);
            out_.dark = out_.dark || blend == 2 || blend == 3;
            return;
        }

        // The first sheet, what follows it, and the second one.
        Term first = all.front();
        Term second;
        bool apart = false;
        for (std::size_t n = 1; n < all.size(); ++n) {
            const bool with = !lit && Same(first.curves, all[n].curves);
            Term& into = with ? first : second;
            if (!with) {
                apart = apart || (second.on != std::array<bool, 4>{} && !Same(second.curves, all[n].curves));
                second.curves = all[n].curves;
            }
            for (std::size_t k = 0; k < 4; ++k)
                into.on[k] = into.on[k] || all[n].on[k];
        }
        if (apart)
            second.curves = Joint(second.on);
        out_.sheets.lit = lit;
        out_.sheets.base = first.on;
        out_.sheets.add = second.on;
        out_.gains.colour = Carry(first.curves);
        out_.gains.add = out_.sheets.split() ? Carry(second.curves) : out_.gains.colour;
        if (out_.sheets.split() && !lit)
            Note("layers of its material that brighten apart are drawn by two renderers");
        if (out_.sheets.split() && lit)
            Note("its emissive is drawn unlit by a second renderer over the lit one");
    }

    // --- the moving textures ----------------------------------------------

    /// A layer whose texture moves, by the tracks that move it.
    struct Sliding {
        std::size_t layer = 0;
        const wem::AnimChannel* offset = nullptr;
        const wem::AnimChannel* angle = nullptr;
        const wem::AnimChannel* tiling = nullptr;
        /// The frame of a flip-book of its own, in place of the three.
        const wem::AnimChannel* frame = nullptr;
    };

    Stand StandOf(const std::vector<Sliding>& sliding, u32 clip, f32 t) const {
        Stand out;
        for (const Sliding& s : sliding) {
            const nat::M3TextureLayer& src = *layers_[s.layer].src;
            if (s.frame != nullptr) {
                const f32 frame = clip == kNone ? static_cast<f32>(src.currentFrame.initValue) : At(*s.frame, clip, t)[0];
                out.push_back(*CellRows(src, static_cast<u32>(std::max(frame, 0.0f))));
                continue;
            }
            Vector2f offset = src.uvOffset.initValue;
            Vector3f angle = src.uvAngle.initValue;
            Vector2f tiling = src.uvTiling.initValue;
            if (s.offset != nullptr) {
                const std::array<f32, 4> v = At(*s.offset, clip, t);
                offset = {v[0], v[1]};
            }
            if (s.angle != nullptr) {
                const std::array<f32, 4> v = At(*s.angle, clip, t);
                angle = {v[0], v[1], v[2]};
            }
            if (s.tiling != nullptr) {
                const std::array<f32, 4> v = At(*s.tiling, clip, t);
                tiling = {v[0], v[1]};
            }
            out.push_back(UvRows(offset, angle, tiling));
        }
        return out;
    }

    /// The cells the sheet has for the phases of its moving textures.
    u32 PhaseRoom() const {
        if (time_->quad == nullptr)
            return kMaxPhases;
        const Sc2CornFlipbook& grid = *time_->quad;
        u32 taken = 1;
        const auto any = [&](const auto& of) {
            return std::any_of(layers_.begin(), layers_.end(), [&](const Layer& L) { return L.active && of(L); });
        };
        if (any([](const Layer& L) { return L.mapping == kUvFlipbook; }))
            taken *= std::max(1u, grid.columns * grid.rows);
        if (grid.randomUv && any([](const Layer& L) { return L.randomOffset && !L.flat && L.mapping != kUvFlipbook; }))
            taken *= kPhasedVariants;
        return std::min(kMaxPhases, kSc2SheetCells / std::max(1u, taken));
    }

    /// The textures that move over a particle: what they pass through as the
    /// sheet's phases, and the curve that walks it. Of a strip's, which slides
    /// along the others, the flip-books alone.
    void PlanPhases() {
        if (time_ == nullptr || out_.dark)
            return;
        std::vector<std::array<Track, 4>> tracks;
        std::vector<std::size_t> on;
        std::optional<u32> moves;
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k) {
            const Layer& L = layers_[k];
            if (!L.active || L.solid || L.flat || L.image == nullptr || !ReadsQuad(L))
                continue;
            if (CellRows(*L.src, 0)) {
                on.push_back(k);
                tracks.push_back({Track{}, Track{}, Track{}, TrackOf(L.src->currentFrame.animId, wem::geom::AttrType::U32)});
            } else if (time_->quad != nullptr) {
                on.push_back(k);
                tracks.push_back({TrackOf(L.src->uvOffset.animId, wem::geom::AttrType::F32x2),
                                  TrackOf(L.src->uvAngle.animId, wem::geom::AttrType::F32x3),
                                  TrackOf(L.src->uvTiling.animId, wem::geom::AttrType::F32x2), Track{}});
            } else {
                continue;
            }
            for (const Track& track : tracks.back())
                if (track.moves && (!moves || track.timeline == kNone))
                    moves = track.timeline;
        }
        if (!moves)
            return;
        std::vector<Sliding> sliding;
        std::vector<const wem::AnimChannel*> channels;
        bool turns = false;
        bool steps = false;
        for (std::size_t i = 0; i < on.size(); ++i) {
            const wem::AnimChannel* of[4] = {};
            for (int f = 0; f < 4; ++f) {
                const Track& track = tracks[i][f];
                if (!track.moves)
                    continue;
                if (track.timeline != *moves) {
                    Note("the textures of its material move on two timelines; one of them holds still");
                    continue;
                }
                of[f] = track.channel;
                channels.push_back(track.channel);
                turns = turns || f == 1 || f == 2;
                steps = steps || f == 3;
            }
            if (of[0] != nullptr || of[1] != nullptr || of[2] != nullptr || of[3] != nullptr)
                sliding.push_back({on[i], of[0], of[1], of[2], of[3]});
        }
        std::vector<Trace> traces;
        for (const u32 clip : ClipsOf(*moves)) {
            Trace trace;
            trace.clip = clip;
            trace.times = TimesOf(channels, clip);
            if (turns)
                trace.times = Between(trace.times);
            for (const f32 t : trace.times)
                trace.at.push_back(StandOf(sliding, clip, t));
            traces.push_back(std::move(trace));
        }
        const u32 room = PhaseRoom();
        auto curve = std::make_shared<Curve>();
        curve->timeline = *moves;
        std::vector<Stand> phases;
        // A frame jumps to the next: each is a phase of its own.
        if (room >= kLeastPhases && !AlongLine(traces, sliding, turns || steps, room, *curve, phases))
            AlongPieces(traces, room, *curve, phases);
        if (phases.empty()) {
            Note("its moving textures are held still: its sheet has no room for what they pass through");
            return;
        }
        if (phases.size() < 2)
            return;
        // At rest, the phase nearest to it.
        const Stand rest = StandOf(sliding, kNone, 0.0f);
        const auto nearest = std::min_element(phases.begin(), phases.end(), [&](const Stand& a, const Stand& b) {
            return Apart(a, rest) < Apart(b, rest);
        });
        curve->rest = static_cast<f32>(nearest - phases.begin());
        for (Curve::Keys& keys : curve->clips)
            Straighten(keys);
        for (const Stand& stand : phases) {
            Sc2SheetPhase& phase = out_.sheets.phases.emplace_back();
            for (std::size_t i = 0; i < sliding.size(); ++i)
                phase[sliding[i].layer] = stand[i];
        }
        out_.gains.phase = {Carry(curve, curve->rest, "its material's textures move and no lane is left for it; they "
                                                      "hold still")};
        Note("its moving textures are drawn from " + std::to_string(phases.size()) + " baked phases");
    }

    /// Textures that only slide, and along one line in every clip. False where
    /// they do not (@p turns). Where the line comes round to where it began, each repeating,
    /// the phases are one lap of it and the curve counts on past them.
    bool AlongLine(const std::vector<Trace>& traces, const std::vector<Sliding>& sliding, bool turns, u32 room,
                   Curve& curve, std::vector<Stand>& phases) {
        if (turns)
            return false;
        const Stand& origin = traces.front().at.front();
        const Stand* farthest = &origin;
        for (const Trace& trace : traces)
            for (const Stand& stand : trace.at)
                if (Apart(stand, origin) > Apart(*farthest, origin))
                    farthest = &stand;
        const f32 reach = Apart(*farthest, origin);
        if (reach < kThere) {
            phases = {origin};
            return true;
        }
        // The way there, a component per layer and axis.
        const auto way = [&](const Stand& stand) {
            std::vector<f32> d;
            for (std::size_t k = 0; k < stand.size(); ++k)
                for (int row = 0; row < 2; ++row)
                    d.push_back(stand[k][row][2] - origin[k][row][2]);
            return d;
        };
        const std::vector<f32> all = way(*farthest);
        f32 square = 0.0f;
        for (const f32 v : all)
            square += v * v;
        f32 low = 0.0f;
        f32 high = 0.0f;
        for (const Trace& trace : traces) {
            Curve::Keys keys;
            keys.clip = trace.clip;
            keys.times = trace.times;
            for (const Stand& stand : trace.at) {
                const std::vector<f32> d = way(stand);
                f32 along = 0.0f;
                for (std::size_t i = 0; i < d.size(); ++i)
                    along += d[i] * all[i] / square;
                for (std::size_t i = 0; i < d.size(); ++i)
                    if (std::fabs(d[i] - along * all[i]) > kThere)
                        return false;
                low = std::min(low, along);
                high = std::max(high, along);
                keys.values.push_back(along);
            }
            curve.clips.push_back(std::move(keys));
        }
        const auto wraps = [&](std::size_t i) {
            const Layer& L = layers_[sliding[i / 2].layer];
            return i % 2 == 0 ? L.wrapU : L.wrapV;
        };
        // The shortest way along it that moves every texture by wholes.
        u32 lap = 0;
        for (u32 q = 1; q <= 4 && lap == 0; ++q) {
            bool whole = true;
            for (std::size_t i = 0; i < all.size(); ++i) {
                const f32 x = all[i] / reach * static_cast<f32>(q);
                whole = whole && std::fabs(x - std::round(x)) < 0.02f && (std::round(x) == 0.0f || wraps(i));
            }
            if (whole)
                lap = q;
        }
        const f32 laps = lap != 0 ? (high - low) * reach / static_cast<f32>(lap) : 0.0f;
        const bool round = laps > 0.9f;
        const f32 travel = round ? static_cast<f32>(lap) : (high - low) * reach;
        const u32 steps =
            std::clamp(static_cast<u32>(std::ceil(travel * kPhasesPerTile)), kLeastPhases - 1, room - 1);
        // Of the way there, where the first phase stands and how far a lap goes.
        const f32 from = round ? 0.0f : low;
        const f32 span = round ? static_cast<f32>(lap) / reach : high - low;
        for (u32 p = 0; p <= steps; ++p)
            phases.push_back(Toward(origin, *farthest, from + span * static_cast<f32>(p) / static_cast<f32>(steps)));
        for (Curve::Keys& keys : curve.clips)
            for (f32& v : keys.values)
                v = (v - from) / span * static_cast<f32>(steps);
        out_.sheets.lap = round ? steps : 0;
        return true;
    }

    /// Any other way: every stretch without a jump, each once, the longer in
    /// the more phases. None where there are more of them than cells.
    void AlongPieces(const std::vector<Trace>& traces, u32 room, Curve& curve, std::vector<Stand>& phases) {
        curve.clips.clear();
        std::vector<Piece> pieces;
        std::vector<std::vector<std::pair<std::size_t, f32>>> marks;
        for (const Trace& trace : traces) {
            std::vector<std::pair<std::size_t, f32>>& mark = marks.emplace_back();
            for (std::size_t i = 0; i < trace.at.size(); ++i) {
                const f32 step = i == 0 ? 0.0f : Apart(trace.at[i], trace.at[i - 1]);
                const bool jumps = i != 0 && trace.times[i] - trace.times[i - 1] < 1.5f * kStepPair && step > kThere;
                if (i == 0 || jumps)
                    pieces.emplace_back();
                Piece& piece = pieces.back();
                const f32 far = piece.far.empty() ? 0.0f : piece.far.back() + step;
                piece.at.push_back(trace.at[i]);
                piece.far.push_back(far);
                mark.emplace_back(pieces.size() - 1, far);
            }
        }
        // The longest first: a stand on one's way needs no phase of its own.
        struct Place {
            std::size_t in = 0;
            f32 from = 0.0f;
        };
        std::vector<std::size_t> order(pieces.size());
        for (std::size_t k = 0; k < order.size(); ++k)
            order[k] = k;
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t a, std::size_t b) { return pieces[a].Length() > pieces[b].Length(); });
        std::vector<Place> places(pieces.size());
        std::vector<std::size_t> kept;
        f32 travel = 0.0f;
        for (const std::size_t k : order) {
            const Piece& piece = pieces[k];
            const bool still = piece.Length() < kThere;
            bool found = false;
            for (std::size_t n = 0; n < kept.size() && !found; ++n) {
                const Piece& other = pieces[kept[n]];
                const std::optional<f32> at = still ? other.Passes(piece.at.front()) : std::nullopt;
                found = still ? at.has_value() : piece.Is(other);
                if (found)
                    places[k] = {n, at.value_or(0.0f)};
            }
            if (found)
                continue;
            places[k] = {kept.size(), 0.0f};
            kept.push_back(k);
            travel += still ? 0.0f : piece.Length();
        }
        // A cell to start each, and the steps by its length.
        const auto moving = static_cast<std::size_t>(
            std::count_if(kept.begin(), kept.end(), [&](std::size_t k) { return pieces[k].Length() >= kThere; }));
        if (kept.size() + moving > room)
            return;
        const f32 perTile = travel > 0.0f
                                ? std::min(kPhasesPerTile, static_cast<f32>(room - kept.size() - moving) / travel)
                                : 0.0f;
        std::vector<std::pair<f32, f32>> cells; // the first, and the steps
        for (const std::size_t k : kept) {
            const Piece& piece = pieces[k];
            const u32 steps = piece.Length() < kThere
                                  ? 0
                                  : std::max(1u, static_cast<u32>(std::ceil(piece.Length() * perTile - kThere)));
            cells.emplace_back(static_cast<f32>(phases.size()), static_cast<f32>(steps));
            for (u32 p = 0; p <= steps; ++p)
                phases.push_back(piece.StandAt(
                    steps == 0 ? 0.0f : piece.Length() * static_cast<f32>(p) / static_cast<f32>(steps)));
        }
        for (std::size_t n = 0; n < traces.size(); ++n) {
            Curve::Keys keys;
            keys.clip = traces[n].clip;
            keys.times = traces[n].times;
            for (const auto& [piece, far] : marks[n]) {
                const Place& place = places[piece];
                const f32 length = pieces[kept[place.in]].Length();
                const auto& [first, steps] = cells[place.in];
                keys.values.push_back(first + (steps > 0.0f ? std::min((place.from + far) / length, 1.0f) * steps : 0.0f));
            }
            curve.clips.push_back(std::move(keys));
        }
    }

    const nat::M3Standard& m_;
    const nat::M3AnimRef<f32>* weight_ = nullptr;
    bool lit_ = false;
    const Sc2MaterialTimelines* time_ = nullptr;
    std::array<Layer, kSc2SheetLayers> layers_;
    std::array<std::vector<std::pair<int, const wem::AnimChannel*>>, kSc2SheetLayers> moving_;
    std::array<Sc2LayerPose, kSc2SheetLayers> pose_;
    std::array<Sc2LayerPose, kSc2SheetLayers> peaked_;
    std::array<Rgba, kSc2SheetLayers> texel_{};
    std::array<CurvePtr, kSc2SheetLayers> curve_;
    std::vector<CurvePtr>& carried_;
    Sc2MaterialPlan out_;
};

} // namespace

std::array<f32, 4> Sc2ChannelAt(const wem::Clip& clip, const wem::AnimChannel& channel, f32 t) {
    std::array<f32, 4> out{};
    const std::size_t size = wem::geom::AttrTypeSize(channel.valueType);
    const std::size_t bytes = std::min(size, sizeof(out));
    const auto values = [&](const std::vector<u8>& from) {
        std::memcpy(out.data(), from.data(), bytes);
        if (channel.valueType == wem::geom::AttrType::U32)
            out[0] = static_cast<f32>(std::bit_cast<u32>(out[0]));
    };
    const wem::SubTrack* track = wem::FindSubTrack(clip, channel.id);
    if (track != nullptr && !track->times.empty() && track->wellSized(channel.valueType)) {
        const wem::SampleWindow window = wem::ClipWindow(clip, wem::Milliseconds(t), -1, true);
        if (const std::optional<std::vector<u8>> v = wem::ReadTrack(clip, *track, channel.valueType, window);
            v && v->size() >= bytes) {
            values(*v);
            return out;
        }
    }
    if (channel.initValue.size() >= bytes)
        values(channel.initValue);
    return out;
}

void Sc2ChannelTimes(const wem::Clip& clip, const wem::AnimChannel& channel, std::vector<f32>& times) {
    const wem::SubTrack* track = wem::FindSubTrack(clip, channel.id);
    if (track == nullptr || track->times.empty())
        return;
    const f32 lap = track->times.back();
    const bool laps = clip.looping && lap > 10.0f * kStepPair && lap < clip.duration - kStepPair;
    const bool step = track->interp == wem::Interpolation::Step || channel.valueType == wem::geom::AttrType::U32;
    for (u32 n = 0; n < (laps ? kMaxLaps : 1u); ++n) {
        const f32 at = lap * static_cast<f32>(n);
        if (n != 0 && at >= clip.duration)
            break;
        // The end of a lap still holds the last key; the next one starts after.
        if (n != 0)
            times.push_back(at + kStepPair);
        for (const f32 t : track->times) {
            if (step)
                times.push_back(at + std::max(t - kStepPair, 0.0f));
            times.push_back(at + t);
        }
    }
}

Sc2MaterialPlan PlanSc2Material(const nat::M3Standard& material, bool lit, const Sc2CornTextureFetch& fetch,
                                const Sc2MaterialTimelines* timelines, bool tube) {
    std::vector<CurvePtr> carried;
    return Planner(material, nullptr, lit, fetch, timelines, tube, carried).Run();
}

std::vector<Sc2MaterialPlan> PlanSc2Materials(std::span<const Sc2MaterialSection> sections, bool lit,
                                              const Sc2CornTextureFetch& fetch, const Sc2MaterialTimelines* timelines,
                                              bool tube) {
    std::vector<CurvePtr> carried;
    std::vector<Sc2MaterialPlan> out;
    for (const Sc2MaterialSection& s : sections)
        out.push_back(
            Planner(s.material, s.weight ? &*s.weight : nullptr, lit, fetch, timelines, tube, carried, s.distorts).Run());
    return out;
}

bool HoldSc2RibbonLayers(const wem::Document& source, u32 model, nat::M3Standard& material) {
    /// The least of the clips' time a value stands for them all with.
    constexpr f32 kLeastHeld = 0.1f;
    const std::array<Sc2RibbonLayerScroll, kSc2SheetLayers> scrolls = Sc2RibbonLayerScrolls(material);
    std::optional<nat::M3TextureLayer>* const layers[kSc2SheetLayers] = {
        &material.diffuseLayer,   &material.decalLayer, &material.emissiveLayer1,
        sc2sheet::EnvironmentShades(material) ? &material.environmentMaskLayer : &material.emissiveLayer2,
        &material.alphaLayer1,    &material.alphaLayer2};
    // Rests the @p count components from @p first on; true where they move.
    const auto hold = [&](u32 animId, wem::geom::AttrType type, u32 first, u32 count, f32* rest) {
        const wem::AnimChannel* channel = animId != 0 ? source.models[model].animChannels.find(animId) : nullptr;
        if (channel == nullptr || channel->valueType != type)
            return false;
        const auto alike = [&](const std::array<f32, 4>& a, const std::array<f32, 4>& b) {
            for (u32 c = first; c < first + count; ++c)
                if (std::fabs(a[c] - b[c]) > 1e-4f)
                    return false;
            return true;
        };
        std::vector<std::pair<std::array<f32, 4>, f32>> held;
        f32 total = 0.0f;
        for (const wem::Clip& clip : source.clips) {
            if (clip.model != model)
                continue;
            std::vector<f32> times{0.0f, clip.duration};
            Sc2ChannelTimes(clip, *channel, times);
            std::sort(times.begin(), times.end());
            for (std::size_t i = 0; i + 1 < times.size(); ++i) {
                const f32 span = times[i + 1] - times[i];
                total += span;
                const std::array<f32, 4> value = Sc2ChannelAt(clip, *channel, times[i]);
                if (!alike(value, Sc2ChannelAt(clip, *channel, times[i + 1])))
                    continue;
                const auto known = std::find_if(held.begin(), held.end(), [&](const auto& h) { return alike(h.first, value); });
                if (known != held.end())
                    known->second += span;
                else
                    held.emplace_back(value, span);
            }
        }
        const auto longest =
            std::max_element(held.begin(), held.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        if (longest == held.end())
            return total > 0.0f;
        if (longest->second >= kLeastHeld * total)
            std::copy_n(longest->first.begin() + first, count, rest + first);
        return longest->second < 0.999f * total;
    };
    bool moves = false;
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k) {
        if (!scrolls[k].active || !*layers[k])
            continue;
        nat::M3TextureLayer& layer = **layers[k];
        moves = hold(layer.uvAngle.animId, wem::geom::AttrType::F32x3, 2, 1, &layer.uvAngle.initValue.x) || moves;
        moves = hold(layer.uvTiling.animId, wem::geom::AttrType::F32x2, 0, 2, &layer.uvTiling.initValue.x) || moves;
        hold(layer.uvOffset.animId, wem::geom::AttrType::F32x2, 1 - scrolls[k].along, 1, &layer.uvOffset.initValue.x);
    }
    return moves;
}

Sc2MaterialSection Sc2DistortionSection(const nat::M3Displacement& d) {
    /// `b_useVertexAlpha`, of a displacement's own flags.
    constexpr u32 kVertexAlpha = 0x200;
    Sc2MaterialSection out;
    out.distorts = true;
    out.weight = d.strength;
    nat::M3Standard& m = out.material;
    m.name = d.name;
    m.blendMode = nat::M3BlendMode::AlphaBlend;
    m.flags = static_cast<nat::M3MaterialFlag>(kMatUnshaded);
    if ((d.flags & kVertexAlpha) != 0)
        m.additionalFlags = static_cast<nat::M3MaterialAdditionalFlag>(kMatVertexAlpha);
    m.priority = static_cast<i32>(d.priority);
    m.alphaLayer1 = d.strengthMap;
    // A normal is read as it is, whatever its layer would do to a colour.
    m.diffuseLayer = d.normalMap;
    if (m.diffuseLayer) {
        nat::M3TextureLayer& normal = *m.diffuseLayer;
        normal.color = {};
        normal.colorType = {};
        normal.rgbMultiply = {};
        normal.rgbAdd = {};
        normal.mapAlpha = {};
        normal.fresnelMode = {};
    }
    return out;
}

} // namespace whiteout::flakes

#include "sc2_corn_gains.h"

#include "sc2_sheet_layer.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <cmath>
#include <cstring>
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

/// Colour layers that end in one sheet together, and the curves they follow.
struct Term {
    std::array<bool, 4> on{};
    std::vector<CurvePtr> curves;
};

class Planner {
public:
    Planner(const nat::M3Standard& m, bool lit, const Sc2CornTextureFetch& fetch, const Sc2MaterialTimelines* time)
        : m_(m), lit_(lit && (Bits(m.flags) & kMatUnshaded) == 0), time_(time) {
        std::vector<std::string> unused;
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            layers_[k] = Resolve(m, static_cast<Sc2SheetLayer>(k), {}, fetch, unused);
    }

    Sc2MaterialPlan Run() {
        for (std::size_t k = 0; k < kSc2SheetLayers; ++k)
            Follow(k);
        PlanAlpha();
        PlanColour();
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
        switch (k < 2 ? 0u : Bits(k == 2 ? m_.emissiveBlendMode1 : m_.emissiveBlendMode2)) {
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
        const u32 op = k == 2 ? Bits(m_.emissiveBlendMode1) : k == 3 ? Bits(m_.emissiveBlendMode2) : 0u;
        const bool straight = scales && moving_[k].size() == 1 && op != 2;
        Peak peak;
        const CurvePtr curve = Sample(timeline, {k}, straight, peak, [&](u32 clip, f32 t) {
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

    /// The curve of @p weight over @p timeline, as a share of its peak; null
    /// where it never moves. @p layers are those whose keys it turns at, and
    /// @p straight says it is a line between them.
    template <class F>
    CurvePtr Sample(u32 timeline, const std::vector<std::size_t>& layers, bool straight, Peak& peak, const F& weight) {
        std::vector<const wem::AnimChannel*> channels;
        for (const std::size_t k : layers)
            for (const auto& [field, channel] : moving_[k])
                channels.push_back(channel);
        auto out = std::make_shared<Curve>();
        out->timeline = timeline;
        f32 low = 0.0f;
        for (const u32 clip : ClipsOf(timeline)) {
            Curve::Keys keys;
            keys.clip = clip;
            const std::vector<f32> times = TimesOf(channels, clip);
            for (std::size_t i = 0; i < times.size(); ++i) {
                keys.times.push_back(times[i]);
                if (!straight && i + 1 < times.size() && times[i + 1] - times[i] > 2.0f * kStepPair)
                    for (u32 n = 1; n <= kBetween; ++n)
                        keys.times.push_back(times[i] + (times[i + 1] - times[i]) * static_cast<f32>(n) /
                                                            static_cast<f32>(kBetween + 1));
            }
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
                const std::vector<f32> times = Merged(a.times, b->times);
                Curve::Keys keys;
                keys.clip = a.clip;
                for (std::size_t i = 0; i < times.size(); ++i) {
                    keys.times.push_back(times[i]);
                    if (i + 1 < times.size() && times[i + 1] - times[i] > 2.0f * kStepPair)
                        for (u32 n = 1; n <= kBetween; ++n)
                            keys.times.push_back(times[i] + (times[i + 1] - times[i]) * static_cast<f32>(n) /
                                                                static_cast<f32>(kBetween + 1));
                }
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
        const CurvePtr curve = Sample(*timeline, moving, false, peak, [&](u32 clip, f32 t) {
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

    /// The property that carries @p curve, one for all that share it.
    Sc2CornProperty Carry(const CurvePtr& curve) {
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
        made.held = {curve->Mean()};
        made.dropped = "its material's brightness moves and no lane is left for it; it holds its average";
        out_.made.push_back(std::move(made));
        return property;
    }

    std::vector<Sc2CornProperty> Carry(const std::vector<CurvePtr>& curves) {
        std::vector<Sc2CornProperty> out;
        for (const CurvePtr& curve : curves)
            out.push_back(Carry(curve));
        return out;
    }

    /// The masks: one curve on the alpha, where the draw takes any of it.
    void PlanAlpha() {
        const bool vertexAlpha = (Bits(m_.additionalFlags) & kMatVertexAlpha) != 0;
        const u32 blend = Bits(m_.blendMode);
        const bool weighs = vertexAlpha || (blend != 0 && blend != 2);
        // A premultiplied colour shows whatever the masks are.
        const bool needs = (weighs && blend != 7) || m_.alphaTestThreshold > 0;
        for (std::size_t k = 4; k < 6; ++k)
            if (layers_[k].active && needs && !Shows(k, pose_[k]))
                out_.dark = true;
        if (!weighs || out_.dark)
            return;
        out_.gains.alpha = Carry(Product({4, 5}));
        out_.sheets.alphaMoves = !out_.gains.alpha.empty();
    }

    void PlanColour() {
        const u32 op1 = Bits(m_.emissiveBlendMode1);
        const u32 op2 = Bits(m_.emissiveBlendMode2);
        std::array<bool, 4> shows{};
        for (std::size_t k = 0; k < 4; ++k)
            shows[k] = Shows(k, pose_[k]);
        const ColourTerms terms =
            TermsOf(m_, {layers_[0].active, layers_[1].active, layers_[2].active, layers_[3].active});

        std::vector<Term> all;
        // The colour: the albedo, and the Mod emissives folded into it.
        bool shown = shows[0] || shows[1];
        bool mixes = shows[1];
        for (std::size_t k = 2; k < 4; ++k) {
            if (!terms.base[k])
                continue;
            const bool lerp = (k == 2 ? op1 : op2) == 3;
            mixes = mixes || (lerp && shows[k]);
            shown = lerp ? shown || shows[k] : shown && shows[k];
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

    const nat::M3Standard& m_;
    bool lit_ = false;
    const Sc2MaterialTimelines* time_ = nullptr;
    std::array<Layer, kSc2SheetLayers> layers_;
    std::array<std::vector<std::pair<int, const wem::AnimChannel*>>, kSc2SheetLayers> moving_;
    std::array<Sc2LayerPose, kSc2SheetLayers> pose_;
    std::array<Sc2LayerPose, kSc2SheetLayers> peaked_;
    std::array<Rgba, kSc2SheetLayers> texel_{};
    std::array<CurvePtr, kSc2SheetLayers> curve_;
    std::vector<CurvePtr> carried_;
    Sc2MaterialPlan out_;
};

} // namespace

std::array<f32, 4> Sc2ChannelAt(const wem::Clip& clip, const wem::AnimChannel& channel, f32 t) {
    std::array<f32, 4> out{};
    const std::size_t size = wem::geom::AttrTypeSize(channel.valueType);
    const std::size_t bytes = std::min(size, sizeof(out));
    const wem::SubTrack* track = wem::FindSubTrack(clip, channel.id);
    if (track != nullptr && !track->times.empty() && track->wellSized(channel.valueType)) {
        const wem::SampleWindow window = wem::ClipWindow(clip, wem::Milliseconds(t), -1, true);
        if (const std::optional<std::vector<u8>> v = wem::ReadTrack(clip, *track, channel.valueType, window);
            v && v->size() >= bytes) {
            std::memcpy(out.data(), v->data(), bytes);
            return out;
        }
    }
    if (channel.initValue.size() >= bytes)
        std::memcpy(out.data(), channel.initValue.data(), bytes);
    return out;
}

void Sc2ChannelTimes(const wem::Clip& clip, const wem::AnimChannel& channel, std::vector<f32>& times) {
    const wem::SubTrack* track = wem::FindSubTrack(clip, channel.id);
    if (track == nullptr || track->times.empty())
        return;
    const f32 lap = track->times.back();
    const bool laps = clip.looping && lap > 10.0f * kStepPair && lap < clip.duration - kStepPair;
    const bool step = track->interp == wem::Interpolation::Step;
    for (u32 n = 0; n < (laps ? kMaxLaps : 1u); ++n) {
        const f32 at = lap * static_cast<f32>(n);
        if (n != 0 && at >= clip.duration)
            break;
        if (n != 0)
            times.push_back(at - kStepPair);
        for (const f32 t : track->times) {
            if (step)
                times.push_back(at + std::max(t - kStepPair, 0.0f));
            times.push_back(at + t);
        }
    }
}

Sc2MaterialPlan PlanSc2Material(const nat::M3Standard& material, bool lit, const Sc2CornTextureFetch& fetch,
                                const Sc2MaterialTimelines* timelines) {
    return Planner(material, lit, fetch, timelines).Run();
}

} // namespace whiteout::flakes

#include "sc2_corn_lanes.h"

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <set>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using P = wem::Sc2ParticleProperty;
using R = wem::Sc2RibbonProperty;
constexpr u32 kNone = 0xFFFFFFFFu;
/// A step held up to this before the next value, on a linear lane.
constexpr f32 kStepPair = 0.001f;
/// The part of a lap the squirt staircase marks as its start.
constexpr f32 kSquirtStart = 0.1f;

u32 Sub(P p, u32 element = 0) {
    return wem::EmitterPropertySub(static_cast<u32>(p), element);
}

P PropertyOf(Sc2CornProperty property) {
    return static_cast<P>(wem::EmitterPropertyOf(property));
}

bool Has(u32 word, auto bit) {
    return (word & static_cast<u32>(bit)) != 0;
}

/// One channel's raw keys as floats, and what an unkeyed clip reads.
struct ChannelRef {
    const wem::AnimChannel* channel = nullptr;
    u32 floats = 1;
    bool integer = false;
    std::vector<f32> fill;
};

std::vector<f32> Floats(const u8* bytes, u32 floats, bool integer) {
    std::vector<f32> out(floats, 0.0f);
    for (u32 i = 0; i < floats; ++i) {
        if (integer) {
            u32 v = 0;
            std::memcpy(&v, bytes + i * sizeof(u32), sizeof(u32));
            out[i] = static_cast<f32>(static_cast<i16>(static_cast<u16>(v)));
        } else {
            std::memcpy(&out[i], bytes + i * sizeof(f32), sizeof(f32));
        }
    }
    return out;
}

ChannelRef RefOf(const wem::AnimChannel& channel) {
    ChannelRef r;
    r.channel = &channel;
    r.integer = channel.valueType == wem::geom::AttrType::U32;
    r.floats = std::max<u32>(1, static_cast<u32>(wem::geom::AttrTypeSize(channel.valueType) / 4));
    if (channel.initValue.size() >= r.floats * 4)
        r.fill = Floats(channel.initValue.data(), r.floats, r.integer);
    else
        r.fill.assign(r.floats, 0.0f);
    return r;
}

const wem::SubTrack* KeysIn(const wem::Clip& clip, const ChannelRef& ch) {
    const wem::SubTrack* sub = wem::FindSubTrack(clip, ch.channel->id);
    return sub != nullptr && !sub->times.empty() && sub->wellSized(ch.channel->valueType) ? sub : nullptr;
}

bool Steps(const wem::SubTrack& sub, const ChannelRef& ch) {
    return sub.interp == wem::Interpolation::Step || ch.integer;
}

/// The value at @p t of one clip: linear between keys (a Warcraft III window's
/// read, which the staging restated every track for), held past the ends,
/// stepped for a step track; the fill where the clip keys nothing.
std::vector<f32> SampleAt(const wem::Clip& clip, const ChannelRef& ch, f32 t) {
    const wem::SubTrack* sub = KeysIn(clip, ch);
    if (sub == nullptr)
        return ch.fill;
    const std::size_t stride = wem::ValuesPerKey(sub->interp) * ch.floats * 4;
    const auto key = [&](std::size_t k) { return Floats(sub->values.data() + k * stride, ch.floats, ch.integer); };
    std::size_t after = 0;
    while (after < sub->times.size() && sub->times[after] <= t)
        ++after;
    if (after == 0)
        return key(0);
    const std::size_t before = after - 1;
    if (after >= sub->times.size() || Steps(*sub, ch))
        return key(before);
    const std::vector<f32> a = key(before);
    const std::vector<f32> b = key(after);
    const f32 span = sub->times[after] - sub->times[before];
    const f32 f = span > 0.0f ? (t - sub->times[before]) / span : 0.0f;
    std::vector<f32> out(a.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        out[i] = a[i] + (b[i] - a[i]) * f;
    return out;
}

/// The key times @p ch contributes in @p clip, a step's instant before each
/// change too; just 0 where it keys nothing.
void TimesIn(const wem::Clip& clip, const ChannelRef& ch, std::vector<f32>& times) {
    const wem::SubTrack* sub = KeysIn(clip, ch);
    if (sub == nullptr) {
        times.push_back(0.0f);
        return;
    }
    const bool step = Steps(*sub, ch);
    for (std::size_t k = 0; k < sub->times.size(); ++k) {
        times.push_back(sub->times[k]);
        if (step && k > 0)
            times.push_back(std::max(sub->times[k] - kStepPair, sub->times[k - 1]));
    }
}

bool StepsIn(const wem::Clip& clip, const ChannelRef& ch) {
    const wem::SubTrack* sub = KeysIn(clip, ch);
    return sub != nullptr && Steps(*sub, ch);
}

std::vector<f32> Unique(std::vector<f32> times, f32 duration) {
    for (f32& t : times)
        t = std::clamp(t, 0.0f, std::max(duration, 0.0f));
    times.push_back(0.0f);
    if (duration > 0.0f)
        times.push_back(duration);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

/// One thing a lane carries: a property, read on its timeline.
struct Source {
    Sc2CornProperty property = 0;
    u32 components = 1;
    /// The global loop it runs on, or `kNone` for the sequences.
    u32 timeline = kNone;
    bool step = false;
    /// Given up where it finds no lane: a visibility, held visible.
    bool optional = false;
    /// What it holds once given up, where that is a value, and what is said.
    std::vector<f32> held;
    std::string dropped;
    std::function<std::vector<f32>(const wem::Clip&, f32)> at;
    std::function<void(const wem::Clip&, std::vector<f32>&)> times;
    /// `Sc2CornMadeSource::slack`.
    f32 slack = 0.0f;
};

/// Drops of @p keys, from @p first on, those the lines between the others pass
/// within @p slack of.
void Thin(std::vector<CfxCurveKey>& keys, std::size_t first, f32 slack) {
    if (slack <= 0.0f || keys.size() < first + 3)
        return;
    std::vector<bool> kept(keys.size(), false);
    kept[first] = kept.back() = true;
    std::vector<std::pair<std::size_t, std::size_t>> spans{{first, keys.size() - 1}};
    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        const f32 across = std::max(keys[b].time - keys[a].time, 1e-9f);
        f32 worst = slack;
        std::size_t at = a;
        for (std::size_t k = a + 1; k < b; ++k) {
            const f32 u = (keys[k].time - keys[a].time) / across;
            for (std::size_t c = 0; c < keys[k].values.size(); ++c) {
                const f32 off = std::abs(std::lerp(keys[a].values[c], keys[b].values[c], u) - keys[k].values[c]);
                if (off > worst) {
                    worst = off;
                    at = k;
                }
            }
        }
        if (at == a)
            continue;
        kept[at] = true;
        spans.emplace_back(a, at);
        spans.emplace_back(at, b);
    }
    std::size_t out = first;
    for (std::size_t k = first; k < keys.size(); ++k)
        if (kept[k]) {
            if (out != k)
                keys[out] = std::move(keys[k]);
            ++out;
        }
    keys.resize(out);
}

/// The model's clips of one timeline: a global loop alone, or every sequence.
std::vector<u32> ClipsOf(const wem::Document& doc, u32 model, u32 timeline) {
    if (timeline != kNone)
        return {timeline};
    std::vector<u32> out;
    for (u32 c = 0; c < doc.clips.size(); ++c)
        if (doc.clips[c].model == model && !wem::IsGlobalLoop(doc.clips[c]))
            out.push_back(c);
    return out;
}

/// The global loop @p ch is keyed in, else `kNone`: the sequences keep their
/// keys where a property is keyed in both (§4.3).
u32 TimelineOf(const wem::Document& doc, u32 model, const ChannelRef& ch) {
    u32 global = kNone;
    for (u32 c = 0; c < doc.clips.size(); ++c) {
        const wem::Clip& clip = doc.clips[c];
        if (clip.model != model || KeysIn(clip, ch) == nullptr)
            continue;
        if (!wem::IsGlobalLoop(clip))
            return kNone;
        if (global == kNone)
            global = c;
    }
    return global;
}

/// Whether the effect reads @p p of this emitter at all.
bool Read(P p, const wem::Sc2ParticleEmitterPayload& e) {
    using AF = ::whiteout::m3::ParticleAdditionalFlag;
    using PF = ::whiteout::m3::ParticleFlag;
    using Shape = wem::Sc2EmitterShape;
    const auto wave = [&](const wem::Sc2Variation& v) { return v.type != wem::Sc2WaveCurve::None; };
    const bool round = e.emitterShape == Shape::Sphere || e.emitterShape == Shape::Cylinder ||
                       e.emitterShape == Shape::Disc || e.emitterShape == Shape::Spline;
    switch (p) {
    case P::InitialSpeedRandom:
        return Has(e.additionalFlags, AF::EmitSpeedRandomize);
    case P::LifetimeRandom:
        return Has(e.additionalFlags, AF::LifespanRandomize);
    case P::SizeRandomAnimation:
        return e.sizeRandomEnable != 0;
    case P::RotationRandomAnimation:
        return e.rotationRandomEnable != 0;
    case P::ColorStartRandom:
    case P::ColorMidRandom:
    case P::ColorEndRandom:
        return e.colorRandomEnable != 0;
    case P::ShapeOuter:
        return e.emitterShape == Shape::Plane || e.emitterShape == Shape::Box || e.emitterShape == Shape::Cylinder;
    case P::ShapeInner:
        return e.emitterShape == Shape::Box && Has(e.flags, PF::EmitShapeCutout);
    case P::OuterRadius:
        return round;
    case P::InnerRadius:
        return round && Has(e.flags, PF::EmitShapeCutout);
    case P::PitchAmplitude:
    case P::PitchFrequency:
        return wave(e.pitch);
    case P::YawAmplitude:
    case P::YawFrequency:
        return wave(e.yaw);
    case P::SpeedAmplitude:
    case P::SpeedFrequency:
        return wave(e.speed);
    case P::SizeAmplitude:
    case P::SizeFrequency:
        return wave(e.size);
    case P::AlphaAmplitude:
    case P::AlphaFrequency:
        return wave(e.alpha);
    case P::RotationAmplitude:
    case P::RotationFrequency:
        return wave(e.rotation);
    case P::HorizontalAmplitude:
    case P::HorizontalFrequency:
        return wave(e.horizontal);
    case P::VerticalAmplitude:
    case P::VerticalFrequency:
        return wave(e.vertical);
    case P::PhaseShift:
        return wave(e.pitch) || wave(e.yaw) || wave(e.speed) || wave(e.size) || wave(e.alpha) ||
               wave(e.rotation) || wave(e.horizontal) || wave(e.vertical);
    case P::ParticleVelocity:
        return Has(e.flags, PF::InheritParentVelocity);
    case P::LowerBound:
    case P::UpperBound:
    case P::SplinePoint:
        return e.emitterShape == wem::Sc2EmitterShape::Spline;
    case P::TrailEmissionRate:
        return e.trailLink != wem::kInvalidNode;
    case P::SquirtAmount:
    case P::EmissionRate:
    case P::ColorAmplitude:
    case P::ColorFrequency:
    case P::AlphaThreshold:
    case P::UvOffset:
    case P::UvAngle:
    case P::UvTiling:
    case P::Count:
        return false; // made, or read by nothing
    default:
        return true;
    }
}

/// The payload's rest of @p p, in the effect's units, with its component count.
std::vector<f32> RestOf(P p, u32 element, const wem::Sc2ParticleEmitterPayload& e) {
    const auto v1 = [](f32 v) { return std::vector<f32>{v}; };
    const auto v3 = [](const Vector3f& v) { return std::vector<f32>{v.x, v.y, v.z}; };
    const auto v4 = [](const Vector4f& v) { return std::vector<f32>{v.x, v.y, v.z, v.w}; };
    switch (p) {
    case P::InitialSpeed: return v1(e.initialSpeed.initValue);
    case P::InitialSpeedRandom: return v1(e.initialSpeedRandom.initValue);
    case P::InitialYaw: return v1(e.initialYaw.initValue);
    case P::InitialPitch: return v1(e.initialPitch.initValue);
    case P::InitialHorizontal: return v1(e.initialHorizontal.initValue);
    case P::InitialVertical: return v1(e.initialVertical.initValue);
    case P::Lifetime: return v1(e.lifetime.initValue);
    case P::LifetimeRandom: return v1(e.lifetimeRandom.initValue);
    case P::SizeAnimation: return v3(e.sizeAnimation.initValue);
    case P::RotationAnimation: return v3(e.rotationAnimation.initValue);
    case P::ColorStart: return v4(e.colorStart.initValue);
    case P::ColorMid: return v4(e.colorMid.initValue);
    case P::ColorEnd: return v4(e.colorEnd.initValue);
    case P::EmissionRate: return v1(e.emissionRate.initValue);
    case P::ShapeOuter: return v3(e.shapeOuter.initValue);
    case P::ShapeInner: return v3(e.shapeInner.initValue);
    case P::OuterRadius: return v1(e.outerRadius.initValue);
    case P::InnerRadius: return v1(e.innerRadius.initValue);
    case P::SizeRandomAnimation: return v3(e.sizeRandomAnimation.initValue);
    case P::RotationRandomAnimation: return v3(e.rotationRandomAnimation.initValue);
    case P::ColorStartRandom: return v4(e.colorStartRandom.initValue);
    case P::ColorMidRandom: return v4(e.colorMidRandom.initValue);
    case P::ColorEndRandom: return v4(e.colorEndRandom.initValue);
    case P::PitchAmplitude: return v1(e.pitch.amplitude.initValue);
    case P::PitchFrequency: return v1(e.pitch.frequency.initValue);
    case P::YawAmplitude: return v1(e.yaw.amplitude.initValue);
    case P::YawFrequency: return v1(e.yaw.frequency.initValue);
    case P::SpeedAmplitude: return v1(e.speed.amplitude.initValue);
    case P::SpeedFrequency: return v1(e.speed.frequency.initValue);
    case P::SizeAmplitude: return v1(e.size.amplitude.initValue);
    case P::SizeFrequency: return v1(e.size.frequency.initValue);
    case P::AlphaAmplitude: return v1(e.alpha.amplitude.initValue);
    case P::AlphaFrequency: return v1(e.alpha.frequency.initValue);
    case P::RotationAmplitude: return v1(e.rotation.amplitude.initValue);
    case P::RotationFrequency: return v1(e.rotation.frequency.initValue);
    case P::HorizontalAmplitude: return v1(e.horizontal.amplitude.initValue);
    case P::HorizontalFrequency: return v1(e.horizontal.frequency.initValue);
    case P::VerticalAmplitude: return v1(e.vertical.amplitude.initValue);
    case P::VerticalFrequency: return v1(e.vertical.frequency.initValue);
    case P::ParticleVelocity: return v1(e.particleVelocity.initValue);
    case P::PhaseShift: return v1(e.phaseShift.initValue);
    case P::LowerBound: return v1(e.lowerBound.initValue);
    case P::UpperBound: return v1(e.upperBound.initValue);
    case P::TrailEmissionRate: return v1(e.trailEmissionRate.initValue);
    case P::SplinePoint:
        return element < e.splinePoints.size() ? v3(e.splinePoints[element].initValue) : v3({0, 0, 0});
    default:
        return v1(0.0f);
    }
}

/// Whether the effect reads @p p of this ribbon (SC2_RIBBON_CORN_EXPORT_DESIGN.md
/// §5, §6): what `WriteHead` and a spline's control points take, and nothing
/// the head writer leaves alone (the random ranges, the spreads).
bool ReadRibbon(R p, const wem::Sc2RibbonEmitterPayload& e) {
    const bool spline = !e.splinePoints.empty();
    const bool length = e.cullMethod == wem::Sc2RibbonCull::Length;
    const auto wave = [](const wem::Sc2Variation& v) { return v.type != wem::Sc2WaveCurve::None; };
    const auto splineWave = [&](auto member) { return spline && wave(e.splinePoints.front().*member); };
    switch (p) {
    case R::InitialSpeed:
        return !spline;
    // A spline's set wave replaces its yaw or pitch outright.
    case R::InitialYaw:
        return !spline || !wave(e.yaw);
    case R::InitialPitch:
        return !spline || !wave(e.pitch);
    case R::Lifetime:
        return !length;
    case R::MaxLength:
        return length && !spline;
    case R::SizeAnimation:
    case R::ColorStart:
    case R::ColorMid:
    case R::ColorEnd:
        return true;
    case R::RotationAnimation:
        return !spline && e.crossSection != wem::Sc2RibbonType::Billboard;
    case R::YawAmplitude:
    case R::YawFrequency:
        return wave(e.yaw);
    case R::PitchAmplitude:
    case R::PitchFrequency:
        return wave(e.pitch);
    case R::SpeedAmplitude:
    case R::SpeedFrequency:
        return wave(e.speed);
    case R::SizeAmplitude:
    case R::SizeFrequency:
        return wave(e.size);
    case R::AlphaAmplitude:
    case R::AlphaFrequency:
        return wave(e.alpha);
    case R::ParticleVelocity:
        return !spline && Has(e.flags, ::whiteout::m3::RibbonFlag::InheritParentVelocity);
    case R::Overlay:
        return wave(e.yaw) || wave(e.pitch) || wave(e.speed) || wave(e.size) || wave(e.alpha) ||
               splineWave(&wem::Sc2RibbonSplinePoint::yawVariation) ||
               splineWave(&wem::Sc2RibbonSplinePoint::pitchVariation) ||
               splineWave(&wem::Sc2RibbonSplinePoint::velocityVariation);
    case R::SplineVelocityBaseFactor:
    case R::SplineVelocityEndFactor:
        return spline;
    case R::SplineYaw:
        return spline && !wave(e.splinePoints.front().yawVariation);
    case R::SplinePitch:
        return spline && !wave(e.splinePoints.front().pitchVariation);
    case R::SplineYawAmplitude:
    case R::SplineYawFrequency:
        return splineWave(&wem::Sc2RibbonSplinePoint::yawVariation);
    case R::SplinePitchAmplitude:
    case R::SplinePitchFrequency:
        return splineWave(&wem::Sc2RibbonSplinePoint::pitchVariation);
    case R::SplineVelocityAmplitude:
    case R::SplineVelocityFrequency:
        return splineWave(&wem::Sc2RibbonSplinePoint::velocityVariation);
    default:
        return false; // the gate is made; the rest no ribbon reads
    }
}

/// The ribbon payload's rest of @p p, as `RestOf` reads a particle's. The
/// spline's are its first `SRIB`'s, the only one the runtime reads.
std::vector<f32> RibbonRestOf(R p, const wem::Sc2RibbonEmitterPayload& e) {
    const auto v1 = [](f32 v) { return std::vector<f32>{v}; };
    const auto v3 = [](const Vector3f& v) { return std::vector<f32>{v.x, v.y, v.z}; };
    const auto v4 = [](const Vector4f& v) { return std::vector<f32>{v.x, v.y, v.z, v.w}; };
    static const wem::Sc2RibbonSplinePoint kNoSpline{};
    const wem::Sc2RibbonSplinePoint& s = e.splinePoints.empty() ? kNoSpline : e.splinePoints.front();
    switch (p) {
    case R::InitialSpeed: return v1(e.initialSpeed.initValue);
    case R::InitialYaw: return v1(e.initialYaw.initValue);
    case R::InitialPitch: return v1(e.initialPitch.initValue);
    case R::Lifetime: return v1(e.lifetime.initValue);
    case R::SizeAnimation: return v3(e.sizeAnimation.initValue);
    case R::RotationAnimation: return v3(e.rotationAnimation.initValue);
    case R::ColorStart: return v4(e.colorStart.initValue);
    case R::ColorMid: return v4(e.colorMid.initValue);
    case R::ColorEnd: return v4(e.colorEnd.initValue);
    case R::MaxLength: return v1(e.maxLength.initValue);
    case R::YawAmplitude: return v1(e.yaw.amplitude.initValue);
    case R::YawFrequency: return v1(e.yaw.frequency.initValue);
    case R::PitchAmplitude: return v1(e.pitch.amplitude.initValue);
    case R::PitchFrequency: return v1(e.pitch.frequency.initValue);
    case R::SpeedAmplitude: return v1(e.speed.amplitude.initValue);
    case R::SpeedFrequency: return v1(e.speed.frequency.initValue);
    case R::SizeAmplitude: return v1(e.size.amplitude.initValue);
    case R::SizeFrequency: return v1(e.size.frequency.initValue);
    case R::AlphaAmplitude: return v1(e.alpha.amplitude.initValue);
    case R::AlphaFrequency: return v1(e.alpha.frequency.initValue);
    case R::ParticleVelocity: return v1(e.particleVelocity.initValue);
    case R::Overlay: return v1(e.overlay.initValue);
    case R::SplineVelocityBaseFactor: return v1(s.velocityBaseFactor.initValue);
    case R::SplineVelocityEndFactor: return v1(s.velocityEndFactor.initValue);
    case R::SplineYawAmplitude: return v1(s.yawVariation.amplitude.initValue);
    case R::SplineYawFrequency: return v1(s.yawVariation.frequency.initValue);
    case R::SplinePitchAmplitude: return v1(s.pitchVariation.amplitude.initValue);
    case R::SplinePitchFrequency: return v1(s.pitchVariation.frequency.initValue);
    case R::SplineVelocityAmplitude: return v1(s.velocityVariation.amplitude.initValue);
    case R::SplineVelocityFrequency: return v1(s.velocityVariation.frequency.initValue);
    case R::SplineYaw: return v1(s.yaw.initValue);
    case R::SplinePitch: return v1(s.pitch.initValue);
    default:
        return v1(0.0f);
    }
}

/// Every property @p e can key: the table's, its spline's points and the two
/// it makes.
std::vector<Sc2CornProperty> PropertiesOf(const wem::Sc2ParticleEmitterPayload& e) {
    std::vector<Sc2CornProperty> out;
    for (u32 p = 0; p < static_cast<u32>(P::Count); ++p) {
        if (static_cast<P>(p) == P::SplinePoint) {
            for (u32 k = 0; k < e.splinePoints.size(); ++k)
                out.push_back(Sub(P::SplinePoint, k));
            continue;
        }
        out.push_back(Sub(static_cast<P>(p)));
    }
    return out;
}

const wem::AnimChannel* ChannelFor(const wem::Model& model, u32 node, wem::Channel kind, u32 sub) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == kind && (kind != wem::Channel::EmitterProperty || channel.target.sub == sub))
            return &channel;
    return nullptr;
}

using PlannedClip = Sc2CornLaneClip;
using PlannedLane = Sc2CornLaneKeys;

/// A lane member: component @ref component of source @ref source.
struct Member {
    std::size_t source = 0;
    u32 component = 0;
};

class Planner {
public:
    Planner(const wem::Document& doc, u32 model, u32 node, const Sc2CornLaneInputs& inputs)
        : doc_(doc), model_(model), node_(node), inputs_(inputs),
          owner_(inputs.propertiesOf != kNone ? inputs.propertiesOf : node),
          kind_(doc.models[model].nodes.nodes[node].kind) {}

    Sc2CornLanePlan Run() {
        GatherVisibility();
        if (kind_ == wem::NodeKind::Sc2RibbonEmitter)
            RunRibbon();
        else
            RunParticle();
        for (const Sc2CornMadeSource& made : inputs_.made)
            AddMade(made);
        for (const u32 child : inputs_.children)
            AddChild(child);
        Allocate();
        return std::move(plan_);
    }

private:
    void RunParticle() {
        const wem::Model& m = doc_.models[model_];
        const auto& self = std::get<wem::Sc2ParticleEmitterPayload>(m.nodes.nodes[node_].payload);
        const auto& owner = std::get<wem::Sc2ParticleEmitterPayload>(m.nodes.nodes[owner_].payload);

        for (const Sc2CornProperty property : PropertiesOf(owner)) {
            const P p = PropertyOf(property);
            if (p == P::EmissionRate) {
                AddRate(self);
                continue;
            }
            if (p == P::SquirtAmount) {
                AddSquirt();
                continue;
            }
            if (!Read(p, owner))
                continue;
            AddProperty(property, RestOf(p, wem::EmitterElementOf(property), owner));
        }
    }

    /// What a child's particles read of their emitter. A request makes them, so
    /// neither its rate nor the velocity it would hand on counts.
    void AddChild(u32 node) {
        const auto& child =
            std::get<wem::Sc2ParticleEmitterPayload>(doc_.models[model_].nodes.nodes[node].payload);
        std::map<Sc2CornProperty, Sc2CornProperty>& mine = plan_.children.emplace_back();
        for (const Sc2CornProperty property : PropertiesOf(child)) {
            const P p = PropertyOf(property);
            if (p == P::EmissionRate || p == P::SquirtAmount || p == P::ParticleVelocity || !Read(p, child))
                continue;
            const Sc2CornProperty here = Sc2CornMadeProperty(kSc2CornChildMade + childProperties_++);
            mine[property] = here;
            AddProperty(property, RestOf(p, wem::EmitterElementOf(property), child), node, here, true);
        }
    }

    /// A ribbon's properties, its spline's from the first `SRIB` alone, and
    /// the gate in place of `active`.
    void RunRibbon() {
        const auto& rib = std::get<wem::Sc2RibbonEmitterPayload>(doc_.models[model_].nodes.nodes[node_].payload);
        for (u32 p = 0; p < static_cast<u32>(R::Count); ++p) {
            const R r = static_cast<R>(p);
            if (r == R::Active) {
                AddGate(rib);
                continue;
            }
            if (!ReadRibbon(r, rib))
                continue;
            AddProperty(Sub(r), RibbonRestOf(r, rib));
        }
    }

    u32 Sub(P p, u32 element = 0) const {
        return wem::EmitterPropertySub(static_cast<u32>(p), element);
    }
    u32 Sub(R r, u32 element = 0) const {
        return wem::EmitterPropertySub(static_cast<u32>(r), element);
    }

    /// The value as the effect reads it: a length in sim units.
    std::vector<f32> ToEffect(Sc2CornProperty property, std::vector<f32> v) const {
        const wem::EmitterPropertyDesc* desc = wem::FindEmitterProperty(kind_, property);
        if (desc != nullptr && desc->length)
            for (f32& x : v)
                x /= kSc2CornSimUnit;
        return v;
    }

    /// A property keyed or not: a lane source when its values move. @p raw is
    /// its rest as the staged payload keeps it.
    void AddProperty(Sc2CornProperty property, const std::vector<f32>& raw) {
        AddProperty(property, raw, owner_, property, false);
    }

    /// @p property of @p owner, planned as @p here; a child's gives way to the
    /// emitter's own.
    void AddProperty(Sc2CornProperty property, const std::vector<f32>& raw, u32 owner, Sc2CornProperty here,
                     bool child) {
        const std::vector<f32> rest = ToEffect(property, raw);
        Sc2CornRead read;
        read.components = static_cast<u32>(rest.size());
        for (std::size_t c = 0; c < rest.size() && c < 4; ++c)
            read.value[c] = rest[c];
        const wem::AnimChannel* channel =
            ChannelFor(doc_.models[model_], owner, wem::Channel::EmitterProperty, property);
        if (channel != nullptr) {
            const ChannelRef ref = RefOf(*channel);
            Source s;
            s.property = here;
            s.components = read.components;
            s.timeline = TimelineOf(doc_, model_, ref);
            s.at = [this, ref, property](const wem::Clip& clip, f32 t) {
                return ToEffect(property, SampleAt(clip, ref, t));
            };
            s.times = [ref](const wem::Clip& clip, std::vector<f32>& times) { TimesIn(clip, ref, times); };
            for (const u32 c : ClipsOf(doc_, model_, s.timeline))
                s.step = s.step || StepsIn(doc_.clips[c], ref);
            if (child) {
                s.optional = true;
                s.held = Average(s);
                s.dropped = "no lane is left for all that moves in the effects its particles leave; that holds at its "
                            "average";
            }
            Consider(s, read);
        }
        plan_.reads[here] = read;
    }

    /// The mean of @p s over its timeline.
    std::vector<f32> Average(const Source& s) const {
        constexpr int kSamples = 16;
        std::vector<f32> sum(s.components, 0.0f);
        f32 weight = 0.0f;
        for (const u32 c : ClipsOf(doc_, model_, s.timeline)) {
            const wem::Clip& clip = doc_.clips[c];
            const f32 duration = std::max(clip.duration, 0.001f);
            for (int k = 0; k < kSamples; ++k) {
                const std::vector<f32> v = s.at(clip, duration * (static_cast<f32>(k) + 0.5f) / kSamples);
                for (std::size_t i = 0; i < sum.size() && i < v.size(); ++i)
                    sum[i] += v[i] * duration;
                weight += duration;
            }
        }
        for (f32& x : sum)
            x /= std::max(weight, 0.001f);
        return sum;
    }

    /// The visibilities of the emitter's bone chain keyed on one timeline.
    struct Chain {
        u32 timeline = kNone;
        std::vector<ChannelRef> refs;
    };

    /// The part of the chain's visibility on @p timeline at @p t of @p clip: 0
    /// once any of them is off, stepped (`m3_model_adapter.cpp`'s hierarchical
    /// walk).
    f32 Visible(u32 timeline, const wem::Clip& clip, f32 t) const {
        for (const Chain& chain : chains_)
            for (const ChannelRef& ref : chain.refs)
                if (chain.timeline == timeline && SampleAt(clip, ref, t)[0] == 0.0f)
                    return 0.0f;
        return 1.0f;
    }

    /// The instants the visibility on @p timeline changes at, and just before.
    void VisibleTimes(u32 timeline, const wem::Clip& clip, std::vector<f32>& times) const {
        for (const Chain& chain : chains_)
            for (const ChannelRef& ref : chain.refs)
                if (chain.timeline == timeline)
                    StepTimes(clip, ref, times);
    }

    static void StepTimes(const wem::Clip& clip, const ChannelRef& ref, std::vector<f32>& times) {
        const wem::SubTrack* sub = KeysIn(clip, ref);
        for (std::size_t k = 0; sub != nullptr && k < sub->times.size(); ++k) {
            times.push_back(sub->times[k]);
            times.push_back(std::max(sub->times[k] - kStepPair, 0.0f));
        }
    }

    /// The chain from the emitter's own node up, the sequences' part first. A
    /// node nothing keys counts once, here: one hidden at rest hides for good.
    void GatherVisibility() {
        const wem::Model& m = doc_.models[model_];
        u32 depth = 0;
        for (u32 n = node_; n < m.nodes.size() && depth < 256; n = m.nodes.nodes[n].parent, ++depth) {
            const wem::AnimChannel* vis = ChannelFor(m, n, wem::Channel::Visibility, 0);
            if (vis == nullptr)
                continue;
            const ChannelRef ref = RefOf(*vis);
            const u32 timeline = TimelineOf(doc_, model_, ref);
            if (const std::optional<f32> still = Still(ref, timeline)) {
                hidden_ = hidden_ || *still == 0.0f;
                continue;
            }
            auto chain = std::find_if(chains_.begin(), chains_.end(),
                                      [&](const Chain& c) { return c.timeline == timeline; });
            if (chain == chains_.end())
                chain = chains_.insert(timeline == kNone ? chains_.begin() : chains_.end(), {timeline, {}});
            chain->refs.push_back(ref);
        }
    }

    /// The one value a single-float @p ref has all along @p timeline, or none
    /// where it moves.
    std::optional<f32> Still(const ChannelRef& ref, u32 timeline) const {
        std::optional<f32> first;
        for (const u32 c : ClipsOf(doc_, model_, timeline)) {
            std::vector<f32> times;
            TimesIn(doc_.clips[c], ref, times);
            for (const f32 t : times) {
                const f32 v = SampleAt(doc_.clips[c], ref, t)[0];
                if (first && v != *first)
                    return std::nullopt;
                first = v;
            }
        }
        return first ? first : std::optional<f32>(ref.fill[0]);
    }

    /// The timeline a source rides that is keyed by @p ref where that moves,
    /// and by the visibility alone where it does not.
    u32 TimelineWith(const std::optional<ChannelRef>& ref) const {
        if (ref && !Still(*ref, TimelineOf(doc_, model_, *ref)))
            return TimelineOf(doc_, model_, *ref);
        return chains_.empty() ? kNone : chains_.front().timeline;
    }

    /// Into @p gates, a visibility of its own for each timeline but @p timeline.
    void GateOthers(u32 timeline, std::vector<Sc2CornProperty>& gates) {
        for (std::size_t n = 0; n < chains_.size(); ++n) {
            const u32 own = chains_[n].timeline;
            if (own == timeline)
                continue;
            const Sc2CornProperty property = Sc2CornVisible(static_cast<u32>(n));
            gates.push_back(property);
            if (plan_.reads.contains(property))
                continue;
            Sc2CornRead read;
            read.value[0] = 1.0f;
            Source s;
            s.property = property;
            s.timeline = own;
            s.optional = true;
            s.dropped = "its bone also hides on a timeline of its own that no lane is left for; it goes on while that "
                        "hides it";
            s.at = [this, own](const wem::Clip& clip, f32 t) { return std::vector<f32>{Visible(own, clip, t)}; };
            s.times = [this, own](const wem::Clip& clip, std::vector<f32>& times) { VisibleTimes(own, clip, times); };
            Consider(s, read);
            plan_.reads[property] = read;
        }
    }

    /// A ribbon's gate, `visible · (1 + active)` on one lane (ribbon design
    /// §4.2): a trail lays while it is 2 and is drawn whatever it is (its bone
    /// hidden, what it laid lives out). A spline ignores `active`, so its gate
    /// is 0 or 2, and 0 hides it.
    void AddGate(const wem::Sc2RibbonEmitterPayload& rib) {
        const Sc2CornProperty property = Sub(R::Active);
        const bool spline = !rib.splinePoints.empty();
        const wem::AnimChannel* channel =
            spline ? nullptr : ChannelFor(doc_.models[model_], node_, wem::Channel::EmitterProperty, property);
        std::optional<ChannelRef> active;
        if (channel != nullptr)
            active = RefOf(*channel);
        const f32 rest = spline || rib.active.initValue != 0 ? 1.0f : 0.0f;
        Sc2CornRead read;
        read.value[0] = hidden_ ? 0.0f : 1.0f + rest;
        Source s;
        s.property = property;
        s.timeline = TimelineWith(active);
        if (active && TimelineOf(doc_, model_, *active) != s.timeline) {
            // `active` stands still, so the visibility names the timeline.
            const f32 on = *Still(*active, TimelineOf(doc_, model_, *active));
            read.value[0] = hidden_ ? 0.0f : on != 0.0f ? 2.0f : 1.0f;
            active.reset();
        }
        const f32 still = read.value[0];
        const u32 timeline = s.timeline;
        // `SampleRefOverride(active) != 0`, as the viewer reads it.
        s.at = [this, active, still, timeline](const wem::Clip& clip, f32 t) {
            const f32 on = active ? (hidden_ ? 0.0f : SampleAt(clip, *active, t)[0] != 0.0f ? 2.0f : 1.0f) : still;
            return std::vector<f32>{Visible(timeline, clip, t) * on};
        };
        s.times = [this, active, timeline](const wem::Clip& clip, std::vector<f32>& times) {
            VisibleTimes(timeline, clip, times);
            if (active)
                StepTimes(clip, *active, times);
        };
        s.step = false;
        Consider(s, read);
        plan_.reads[property] = read;
        if (read.animated || read.value[0] > 0.0f)
            GateOthers(timeline, plan_.gates);
    }

    /// A value the crossing made, as a property of its own.
    void AddMade(const Sc2CornMadeSource& made) {
        Sc2CornRead read;
        read.components = made.components;
        for (std::size_t c = 0; c < made.rest.size() && c < 4; ++c)
            read.value[c] = made.rest[c];
        Source s;
        s.property = made.property;
        s.components = made.components;
        s.timeline = made.timeline;
        s.at = [this, &made](const wem::Clip& clip, f32 t) { return made.at(IndexOf(clip), t); };
        s.times = [this, &made](const wem::Clip& clip, std::vector<f32>& times) { made.times(IndexOf(clip), times); };
        s.optional = !made.held.empty();
        s.held = made.held;
        s.dropped = made.dropped;
        s.slack = made.slack;
        Consider(s, read);
        plan_.reads[made.property] = read;
    }

    u32 IndexOf(const wem::Clip& clip) const {
        return static_cast<u32>(&clip - doc_.clips.data());
    }

    /// The rate times the bone chain's visibility, on one lane (§4.3).
    void AddRate(const wem::Sc2ParticleEmitterPayload& self) {
        const Sc2CornProperty property = Sub(P::EmissionRate);
        const wem::AnimChannel* channel =
            ChannelFor(doc_.models[model_], node_, wem::Channel::EmitterProperty, property);
        std::optional<ChannelRef> rate;
        if (channel != nullptr)
            rate = RefOf(*channel);
        Source s;
        s.property = property;
        s.timeline = TimelineWith(rate);
        f32 constant = self.emissionRate.initValue;
        if (rate && TimelineOf(doc_, model_, *rate) != s.timeline) {
            // The rate stands still, so the visibility names the timeline.
            constant = *Still(*rate, TimelineOf(doc_, model_, *rate));
            rate.reset();
        }
        Sc2CornRead read;
        read.value[0] = hidden_ ? 0.0f : constant;
        const u32 timeline = s.timeline;
        s.at = [this, rate, constant, timeline](const wem::Clip& clip, f32 t) {
            const f32 r = rate ? SampleAt(clip, *rate, t)[0] : constant;
            return std::vector<f32>{hidden_ ? 0.0f : r * Visible(timeline, clip, t)};
        };
        s.times = [this, rate, timeline](const wem::Clip& clip, std::vector<f32>& times) {
            if (rate)
                TimesIn(clip, *rate, times);
            VisibleTimes(timeline, clip, times);
        };
        s.step = false;
        Consider(s, read);
        plan_.reads[property] = read;
        if (read.animated || read.value[0] > 0.0f)
            GateOthers(timeline, plan_.gates);
    }

    /// The squirt staircase (§4.3): `S(t)` and the way through the lap.
    void AddSquirt() {
        const Sc2CornProperty property = Sub(P::SquirtAmount);
        Sc2CornRead read;
        bool any = false;
        u32 global = kNone;
        for (const auto& [clip, keys] : inputs_.squirt) {
            if (keys.keys.empty() || clip >= doc_.clips.size())
                continue;
            any = true;
            if (wem::IsGlobalLoop(doc_.clips[clip])) {
                global = global == kNone ? clip : global;
            } else {
                global = kNone;
                break;
            }
        }
        if (!any || hidden_) {
            plan_.reads[property] = read;
            return;
        }
        Source s;
        s.property = property;
        s.timeline = global;
        squirtTimeline_ = global;
        s.at = [this](const wem::Clip& clip, f32 t) { return std::vector<f32>{Staircase(clip, t)}; };
        s.times = [this](const wem::Clip& clip, std::vector<f32>& times) {
            for (const auto& [at, amount] : KeysOf(clip)) {
                times.push_back(at);
                times.push_back(std::max(at - kStepPair, 0.0f));
            }
            times.push_back(StartOf(clip));
        };
        read.animated = true;
        read.value[0] = 0.25f;
        sources_.push_back(s);
        plan_.reads[property] = read;
        GateOthers(global, plan_.burstGates);
    }

    /// The end of what counts as the start of a lap of @p clip.
    static f32 StartOf(const wem::Clip& clip) {
        return std::min(kSquirtStart, 0.5f * std::max(clip.duration, 0.0f));
    }

    /// The bursts of @p clip that count in a lap: positive, inside it, while
    /// the bone chain is visible. A looping clip's key at its end is dropped,
    /// as retail's wrap drops a tail key past its cursor (§4.3).
    std::vector<std::pair<f32, f32>> KeysOf(const wem::Clip& clip) const {
        std::vector<std::pair<f32, f32>> out;
        const u32 index = static_cast<u32>(&clip - doc_.clips.data());
        const auto found = inputs_.squirt.find(index);
        if (found == inputs_.squirt.end())
            return out;
        const f32 duration = std::max(clip.duration, 0.0f);
        const bool loops = clip.looping || wem::IsGlobalLoop(clip);
        for (const auto& [at, amount] : found->second.keys) {
            if (!(amount > 0.0f) || at < 0.0f || at > duration + 0.0005f)
                continue;
            if (loops && duration > 0.0f && at >= duration - 0.0005f)
                continue;
            if (Visible(squirtTimeline_, clip, at) == 0.0f)
                continue;
            out.emplace_back(at, amount);
        }
        return out;
    }

    f32 Staircase(const wem::Clip& clip, f32 t) const {
        f32 sum = 0.0f;
        for (const auto& [at, amount] : KeysOf(clip))
            if (at <= t)
                sum += amount;
        const f32 duration = std::max(clip.duration, 0.0f);
        const f32 start = StartOf(clip);
        if (t < start)
            return sum + 0.25f + 0.05f * std::max(t, 0.0f) / start;
        return sum + 0.3f + (duration > start ? 0.45f * std::min((t - start) / (duration - start), 1.0f) : 0.0f);
    }

    /// A keyed property becomes a lane source when what it reads moves.
    void Consider(const Source& s, Sc2CornRead& read) {
        std::optional<std::vector<f32>> first;
        bool moves = false;
        for (const u32 c : ClipsOf(doc_, model_, s.timeline)) {
            const wem::Clip& clip = doc_.clips[c];
            std::vector<f32> times;
            s.times(clip, times);
            for (const f32 t : Unique(times, clip.duration)) {
                const std::vector<f32> v = s.at(clip, t);
                if (!first)
                    first = v;
                else if (v != *first)
                    moves = true;
            }
        }
        if (first)
            for (std::size_t c = 0; c < first->size() && c < 4; ++c)
                read.value[c] = (*first)[c];
        if (!moves)
            return;
        read.animated = true;
        sources_.push_back(s);
        sources_.back().components = read.components;
    }

    // --- allocation -------------------------------------------------------

    /// The singles in the order a property prefers them: its namesake first.
    CornLane Named(Sc2CornProperty property) const {
        if (kind_ == wem::NodeKind::Sc2RibbonEmitter) {
            switch (static_cast<R>(wem::EmitterPropertyOf(property))) {
            case R::Active:
                return CornLane::EmissionRate;
            case R::Lifetime:
            case R::MaxLength:
                return CornLane::Lifespan;
            case R::InitialSpeed:
                return CornLane::Speed;
            default:
                return CornLane::Count;
            }
        }
        switch (PropertyOf(property)) {
        case P::EmissionRate:
            return CornLane::EmissionRate;
        case P::SquirtAmount:
            return CornLane::Speed;
        case P::Lifetime:
            return CornLane::Lifespan;
        case P::InitialSpeed:
            return CornLane::Speed;
        default:
            return CornLane::Count;
        }
    }

    bool& Used(CornLane lane) {
        return plan_.used[static_cast<std::size_t>(lane)];
    }

    CornLane FreeSingle(CornLane want = CornLane::Count) {
        static constexpr CornLane kOrder[] = {CornLane::Lifespan, CornLane::EmissionRate, CornLane::Speed,
                                              CornLane::Alpha};
        if (want != CornLane::Count && !Used(want))
            return want;
        for (const CornLane lane : kOrder)
            if (!Used(lane))
                return lane;
        return CornLane::Count;
    }

    /// Whether the floats of @p live fit: one vector on KPPC (a colour's alpha
    /// on a single), the singles on the rest, or up to three singles of one
    /// timeline on KPPC when no vector takes it.
    static bool Fits(const std::vector<const Source*>& live, u32 singlesFree) {
        u32 vectors = 0;
        u32 singles = 0;
        std::map<u32, u32> perTimeline;
        for (const Source* s : live) {
            if (s->components >= 3) {
                ++vectors;
                singles += s->components == 4 ? 1u : 0u;
            } else {
                ++singles;
                ++perTimeline[s->timeline];
            }
        }
        if (vectors > 1)
            return false;
        if (vectors == 1)
            return singles <= singlesFree;
        u32 kppc = 0;
        for (const auto& [timeline, n] : perTimeline)
            kppc = std::max(kppc, std::min(n, 3u));
        return singles <= singlesFree + kppc;
    }

    /// Places every source, and where they do not fit, gives up the ones the
    /// effect can do without, the last first.
    void Allocate() {
        Sc2CornLanePlan unplaced = plan_;
        for (;;) {
            Place();
            const auto spare =
                std::find_if(sources_.rbegin(), sources_.rend(), [](const Source& s) { return s.optional; });
            if (!plan_.overflow || spare == sources_.rend())
                return;
            const Sc2CornProperty property = spare->property;
            if (spare->held.empty()) {
                unplaced.reads.erase(property);
                std::erase(unplaced.gates, property);
                std::erase(unplaced.burstGates, property);
            } else {
                // It holds: a constant in the effect.
                Sc2CornRead& read = unplaced.reads[property];
                read.animated = false;
                for (std::size_t c = 0; c < spare->held.size() && c < 4; ++c)
                    read.value[c] = spare->held[c];
            }
            if (std::find(unplaced.notes.begin(), unplaced.notes.end(), spare->dropped) == unplaced.notes.end())
                unplaced.notes.push_back(spare->dropped);
            sources_.erase(std::next(spare).base());
            plan_ = unplaced;
        }
    }

    void Place() {
        std::vector<const Source*> live;
        for (const Source& s : sources_)
            live.push_back(&s);
        u32 singlesFree = 4;
        if (inputs_.forceClock || !Fits(live, singlesFree)) {
            // The fullest timeline rides a clock (§4.3), which takes a single;
            // a forced one is the sequences'.
            std::map<u32, u32> floats;
            for (const Source* s : live)
                floats[s->timeline] += s->components;
            u32 timeline = kNone;
            if (!inputs_.forceClock)
                timeline = std::max_element(floats.begin(), floats.end(), [](const auto& a, const auto& b) {
                               return a.second < b.second;
                           })->first;
            plan_.clocked = true;
            plan_.clockLane = FreeSingle(CornLane::Lifespan);
            Used(plan_.clockLane) = true;
            plan_.clockGlobalClip = timeline;
            plan_.clockClips = ClipsOf(doc_, model_, timeline);
            --singlesFree;
            std::vector<const Source*> kept;
            for (const Source* s : live) {
                if (s->timeline == timeline)
                    Clock(*s);
                else
                    kept.push_back(s);
            }
            live = kept;
            plan_.notes.push_back(inputs_.forceClock
                                      ? "how the bone it is tied to moves is baked over a clock lane, so its effect is this model's own"
                                      : "its animated properties outnumber the lanes; they read through a clock "
                                        "lane, so its effect is this model's own");
            if (!Fits(live, singlesFree)) {
                plan_.overflow = true;
                return;
            }
        }

        // A vector, or the singles of one timeline, on KPPC.
        const Source* vector = nullptr;
        for (const Source* s : live)
            if (s->components >= 3)
                vector = s;
        std::vector<const Source*> singles;
        for (const Source* s : live)
            if (s->components < 3)
                singles.push_back(s);
        static constexpr CornLane kColour[3] = {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ};
        if (vector != nullptr) {
            PlannedLane lane;
            lane.lanes = {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ};
            Sc2CornRead& read = plan_.reads[vector->property];
            for (u32 c = 0; c < 3; ++c)
                read.lanes[c] = kColour[c];
            for (const CornLane l : kColour)
                Used(l) = true;
            Lay(lane, {{Index(vector), 0}, {Index(vector), 1}, {Index(vector), 2}}, vector->timeline);
            if (vector->components == 4) {
                // Its alpha on a single.
                const CornLane alpha = FreeSingle(CornLane::Alpha);
                Used(alpha) = true;
                read.lanes[3] = alpha;
                PlannedLane a;
                a.lanes = {alpha, CornLane::Count, CornLane::Count};
                Lay(a, {{Index(vector), 3}}, vector->timeline);
            }
        } else if (singles.size() > singlesFree) {
            std::map<u32, std::vector<const Source*>> byTimeline;
            for (const Source* s : singles)
                byTimeline[s->timeline].push_back(s);
            std::vector<const Source*>* group = nullptr;
            for (auto& [timeline, list] : byTimeline)
                if (group == nullptr || list.size() > group->size())
                    group = &list;
            std::vector<const Source*> onKppc;
            for (const Source* s : *group) {
                if (onKppc.size() >= 3 || singles.size() - onKppc.size() <= singlesFree)
                    break;
                onKppc.push_back(s);
            }
            PlannedLane lane;
            lane.lanes = {CornLane::ColorX, CornLane::ColorY, CornLane::ColorZ};
            std::vector<Member> members;
            for (std::size_t k = 0; k < onKppc.size(); ++k) {
                plan_.reads[onKppc[k]->property].lanes[0] = kColour[k];
                members.push_back({Index(onKppc[k]), 0});
            }
            for (const CornLane l : kColour)
                Used(l) = true;
            Lay(lane, members, onKppc.front()->timeline);
            std::erase_if(singles, [&](const Source* s) {
                return std::find(onKppc.begin(), onKppc.end(), s) != onKppc.end();
            });
        }
        // The singles: their namesake where it is free, else the next.
        for (const bool named : {true, false}) {
            for (const Source* s : singles) {
                Sc2CornRead& read = plan_.reads[s->property];
                if (read.lanes[0] != CornLane::Count)
                    continue;
                const CornLane want = Named(s->property);
                if (named && (want == CornLane::Count || Used(want)))
                    continue;
                const CornLane lane = named ? want : FreeSingle();
                if (lane == CornLane::Count) {
                    plan_.overflow = true;
                    return;
                }
                Used(lane) = true;
                read.lanes[0] = lane;
                PlannedLane planned;
                planned.lanes = {lane, CornLane::Count, CornLane::Count};
                Lay(planned, {{Index(s), 0}}, s->timeline);
            }
        }
        // A lane's rest: what it reads before anything keys it.
        for (const auto& [property, read] : plan_.reads) {
            if (!read.animated || read.clocked)
                continue;
            for (u32 c = 0; c < 4; ++c)
                if (read.lanes[c] != CornLane::Count)
                    plan_.rest[static_cast<std::size_t>(read.lanes[c])] = read.value[c];
        }
        if (plan_.clocked)
            plan_.rest[static_cast<std::size_t>(plan_.clockLane)] = 0.0f;
    }

    std::size_t Index(const Source* s) const {
        return static_cast<std::size_t>(s - sources_.data());
    }

    /// One lane-made channel: per clip of its timeline, every member's key
    /// times and the members sampled there.
    void Lay(PlannedLane& lane, const std::vector<Member>& members, u32 timeline) {
        lane.step = std::all_of(members.begin(), members.end(), [&](const Member& m) { return sources_[m.source].step; });
        for (const u32 c : ClipsOf(doc_, model_, timeline)) {
            const wem::Clip& clip = doc_.clips[c];
            std::vector<f32> raw;
            for (const Member& m : members)
                sources_[m.source].times(clip, raw);
            PlannedClip planned;
            planned.clip = c;
            planned.times = Unique(raw, clip.duration);
            for (const f32 t : planned.times) {
                std::vector<f32> v;
                for (const Member& m : members) {
                    const std::vector<f32> value = sources_[m.source].at(clip, t);
                    v.push_back(m.component < value.size() ? value[m.component] : 0.0f);
                }
                // KPPC is three floats whatever its members.
                if (lane.lanes[0] == CornLane::ColorX)
                    v.resize(3, 0.0f);
                planned.values.push_back(std::move(v));
            }
            lane.clips.push_back(std::move(planned));
        }
        plan_.channels.push_back(std::move(lane));
    }

    /// A clocked source's curve: each clip's keys at `2s + t/duration` (a
    /// global loop's at `t/period`).
    void Clock(const Source& s) {
        Sc2CornRead& read = plan_.reads[s.property];
        read.clocked = true;
        read.curve = static_cast<u32>(plan_.curves.size());
        Sc2CornCurve curve;
        curve.property = s.property;
        curve.components = s.components;
        const std::vector<u32> clips = ClipsOf(doc_, model_, s.timeline);
        for (std::size_t i = 0; i < clips.size(); ++i) {
            const wem::Clip& clip = doc_.clips[clips[i]];
            const f32 base = s.timeline != kNone ? 0.0f : 2.0f * static_cast<f32>(i);
            const f32 duration = clip.duration > 0.0f ? clip.duration : 1.0f;
            std::vector<f32> raw;
            s.times(clip, raw);
            raw.push_back(duration);
            const std::size_t first = curve.keys.size();
            for (const f32 t : Unique(raw, duration))
                curve.keys.push_back({base + std::clamp(t / duration, 0.0f, 1.0f), s.at(clip, t)});
            Thin(curve.keys, first, s.slack);
        }
        for (std::size_t k = 1; k < curve.keys.size(); ++k)
            if (curve.keys[k].time <= curve.keys[k - 1].time)
                curve.keys[k].time = std::nextafter(curve.keys[k - 1].time, 1e30f);
        plan_.curves.push_back(std::move(curve));
    }

    const wem::Document& doc_;
    u32 model_;
    u32 node_;
    const Sc2CornLaneInputs& inputs_;
    u32 owner_;
    wem::NodeKind kind_;
    std::vector<Chain> chains_;
    /// A bone of the chain is hidden at rest and never keyed.
    bool hidden_ = false;
    u32 squirtTimeline_ = kNone;
    u32 childProperties_ = 0;
    std::vector<Source> sources_;
    Sc2CornLanePlan plan_;
};

} // namespace

Sc2CornLanePlan PlanSc2CornLanes(const wem::Document& staged, u32 model, u32 node,
                                 const Sc2CornLaneInputs& inputs) {
    return Planner(staged, model, node, inputs).Run();
}

Sc2CornLanePlan Sc2CornLanePlan::ofChild(std::size_t k) const {
    Sc2CornLanePlan out = *this;
    out.reads.clear();
    out.gates.clear();
    out.burstGates.clear();
    out.children.clear();
    out.channels.clear();
    out.notes.clear();
    if (k < children.size())
        for (const auto& [own, here] : children[k])
            if (const Sc2CornRead* read = find(here))
                out.reads[own] = *read;
    out.reads.insert(reads.lower_bound(Sc2CornMadeProperty(kSc2CornFieldMade)), reads.end());
    return out;
}

void ApplySc2CornLanes(wem::Document& staged, u32 model, u32 node, const Sc2CornLanePlan& plan) {
    // What the node carried: its properties and its visibility, all laned,
    // clocked or constant now.
    std::vector<u32> drop;
    for (const wem::AnimChannel& channel : staged.models[model].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            (channel.target.channel == wem::Channel::EmitterProperty ||
             channel.target.channel == wem::Channel::Visibility))
            drop.push_back(channel.id);
    for (const u32 id : drop)
        RemoveCornChannel(staged, model, id);

    wem::Model& m = staged.models[model];
    const auto add = [&](const wem::TrackTarget& target, bool triple, bool step,
                         const std::vector<PlannedClip>& clips) {
        wem::AnimChannel channel;
        channel.id = m.animChannels.nextFreeId();
        channel.target = target;
        channel.valueType = triple ? wem::geom::AttrType::F32x3 : wem::geom::AttrType::F32;
        for (const PlannedClip& c : clips) {
            wem::Clip& clip = staged.clips[c.clip];
            if (clip.containers.empty())
                clip.containers.emplace_back();
            clip.containers[0].subTracks.push_back(
                CornSubTrack(channel.id, step ? wem::Interpolation::Step : wem::Interpolation::Linear, c.times,
                             c.values));
        }
        m.animChannels.add(channel);
    };
    for (const PlannedLane& lane : plan.channels)
        add(CornLaneTarget(node, lane.lanes[0]), CornLaneIsColour(lane.lanes[0]), lane.step, lane.clips);

    // The clock: `2s` to `2s + 1` over sequence s, or 0 to 1 over a loop.
    if (plan.clocked) {
        const bool colour = CornLaneIsColour(plan.clockLane);
        const std::size_t slot = colour ? static_cast<std::size_t>(plan.clockLane) -
                                              static_cast<std::size_t>(CornLane::ColorX)
                                        : 0;
        std::vector<PlannedClip> clips;
        for (std::size_t s = 0; s < plan.clockClips.size(); ++s) {
            const wem::Clip& clip = staged.clips[plan.clockClips[s]];
            const f32 at = plan.clockGlobalClip != kNone ? 0.0f : 2.0f * static_cast<f32>(s);
            std::vector<f32> a(colour ? 3 : 1, 0.0f);
            std::vector<f32> b(colour ? 3 : 1, 0.0f);
            a[slot] = at;
            b[slot] = at + 1.0f;
            clips.push_back({plan.clockClips[s], {0.0f, std::max(clip.duration, 0.0f)}, {a, b}});
        }
        add(CornLaneTarget(node, plan.clockLane), colour, false, clips);
    }
}

} // namespace whiteout::flakes

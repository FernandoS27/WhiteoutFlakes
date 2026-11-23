// A ribbon renderer's records as `RIB_` strips (D§13), and how far apart a
// trail's sprites may stand (D§7.4, I10).

#include "ribbon.h"

#include "renderer/ribbon/ribbon_constants.h"
#include "renderer/sc2/sc2_element.h"

#include <cstdlib>
#include <cstring>
#include <limits>

namespace whiteout::flakes::corn_fit {

namespace {

/// What a strip's noise amplitude is over a particle's for one drift: a
/// particle reads three rows of the table's plane, a strip three slices of
/// its volume, and the two are not as strong. Root mean square over a life of
/// @p life seconds, where the ramp to @p edge lets it show, at the particle's
/// @p frequency and @p coherence.
f32 StripNoiseGain(f32 frequency, f32 coherence, f32 edge, f32 life) {
    constexpr int kBirths = 96, kSteps = 32;
    // The golden ratio's fraction, which spreads the births' phases evenly.
    constexpr f64 kGolden = 0.6180339887498949;
    const renderer::sc2::NoiseTable& table = renderer::sc2::GlobalNoiseTable();
    f64 particle = 0.0, strip = 0.0;
    for (int m = 0; m < kBirths; ++m) {
        const f64 born = 0.5 + kGolden * m;
        for (int k = 1; k <= kSteps; ++k) {
            const f64 age = k / static_cast<f64>(kSteps);
            const f64 ramp = age < edge ? age / edge : 1.0;
            f32 rows[3];
            table.Sample(static_cast<f32>(age * life * frequency),
                         static_cast<f32>(age * coherence + coherence * (born - std::floor(born))),
                         rows);
            particle += ramp * ramp *
                        (f64(rows[0]) * rows[0] + f64(rows[1]) * rows[1] + f64(rows[2]) * rows[2]);
            const f32 along = static_cast<f32>(age * life * frequency);
            const f32 clock = static_cast<f32>(coherence * (born + age));
            for (const f32 slice : {0.0f, renderer::ribbon::kNoiseZ1, renderer::ribbon::kNoiseZ2}) {
                const f64 sample = table.Sample3D(along, clock, slice);
                strip += ramp * ramp * sample * sample;
            }
        }
    }
    return particle > 0.0 && strip > 0.0 ? static_cast<f32>(std::sqrt(particle / strip)) : 1.0f;
}

} // namespace

// The strip's life, width and colour over its points' age; `divisions` the
// points its births lay over a life; laying where its rate is on.
std::optional<cross::Sc2RibbonSpec> RibbonOf(const cross::Sc2ParticleSpec& spec, std::string& why,
                                             const std::function<void(std::string)>& ledger) {
    const m3::ParticleEmitter& record = spec.record;
    if (record.initialSpeed.initValue != 0.0f || record.initialSpeedRandom.initValue != 0.0f ||
        record.initialSpeed.animId != 0 || record.gravity != 0.0f) {
        why = "ribbon: its points move once laid";
        return std::nullopt;
    }
    if (spec.spin != 0.0f) {
        why = "ribbon: laid off an orbit";
        return std::nullopt;
    }
    // One strip leaves one point: points laid over a shape are many heads'
    // (keyed paths, P3.3).
    if (record.emitterShape != m3::EmitterShape::Point) {
        why = "ribbon: its points are laid over a shape, not along one path";
        return std::nullopt;
    }
    cross::Sc2RibbonSpec out;
    out.look = spec.look;
    out.offset = spec.offset;
    out.keys = spec.keys;
    m3::RibbonEmitter& ribbon = out.record;
    ribbon = cross::Sc2RestRibbon();
    // Its side across the view, as PopcornFX's ViewPos strip lays it.
    ribbon.emitterShape = static_cast<u32>(m3::RibbonType::Billboard);
    ribbon.lifetime = record.lifetime;
    ribbon.lifetimeRandom = record.lifetimeRandom;
    // A particle's size key is twice the point's half width and a ribbon's
    // four times it; the particle's half step of rounding (`Quant`) is its
    // own. Each point's own size is their mean.
    constexpr f32 kQuantHalfStep = 1.0f / 256.0f;
    const auto width = [](f32 v) { return v > 0.0f ? 2.0f * (v - kQuantHalfStep) : 0.0f; };
    Vector3f size = record.sizeAnimation.initValue;
    if (record.sizeRandomEnable != 0) {
        const Vector3f& hi = record.sizeRandomAnimation.initValue;
        size = {0.5f * (size.x + hi.x), 0.5f * (size.y + hi.y), 0.5f * (size.z + hi.z)};
        ledger("ribbon: each point's own width, their mean");
    }
    ribbon.sizeAnimation.initValue = {width(size.x), width(size.y), width(size.z)};
    ribbon.sizeAnimation.animId = 0;
    ribbon.sizeMidTime = record.sizeMidTime;
    ribbon.sizeMidHoldTime = record.sizeMidHoldTime;
    ribbon.sizeSmoothing = record.sizeSmoothing;
    ribbon.colorStart = record.colorStart;
    ribbon.colorMid = record.colorMid;
    ribbon.colorEnd = record.colorEnd;
    ribbon.colorMidTime = record.colorMidTime;
    ribbon.alphaMidTime = record.alphaMidTime;
    ribbon.colorMidHoldTime = record.colorMidHoldTime;
    ribbon.alphaMidHoldTime = record.alphaMidHoldTime;
    ribbon.colorSmoothing = record.colorSmoothing;
    if (record.colorRandomEnable != 0)
        ledger("ribbon: each point's own colour, their mean");
    if (record.flipbookColumns > 1 || record.flipbookRows > 1)
        ledger("ribbon: an atlas cell a point: the whole texture");
    // Its turbulence, fitted as a particle's noise (D§9.5), as the strip's
    // own: an offset that grows from the point's birth, so the strip stays on
    // its head. A strip reads the table at its points' age over their life
    // and on its own clock in seconds, a particle at its seconds lived and
    // its age over its life.
    if (record.noiseAmplitude != 0.0f && record.lifetime.initValue > 0.0f) {
        const f32 life = record.lifetime.initValue;
        ribbon.noiseFrequency = record.noiseFrequency * life;
        ribbon.noiseCoherence = record.noiseCoherence / life;
        ribbon.noiseEdge = record.noiseEdge;
        ribbon.noiseAmplitude =
            record.noiseAmplitude *
            StripNoiseGain(record.noiseFrequency, record.noiseCoherence, record.noiseEdge, life);
        ledger("ribbon: its points' drift as the strip's noise: a wave that runs along it, where "
               "each of the source's points drifts its own way");
    }
    // The points laid a second, at the most the rate keys reach, over a life.
    f32 rate = record.emissionRate.initValue;
    const cross::Sc2Keyed* rates =
        record.emissionRate.animId != 0 && record.emissionRate.animId <= spec.keys.size()
            ? &spec.keys[record.emissionRate.animId - 1]
            : nullptr;
    if (rates != nullptr)
        for (const auto& [clip, track] : *rates)
            for (std::size_t at = 0; at + sizeof(f32) <= track.values.size(); at += sizeof(f32)) {
                f32 v = 0.0f;
                std::memcpy(&v, track.values.data() + at, sizeof v);
                rate = std::max(rate, v);
            }
    constexpr f32 kMostDivisions = 128.0f;
    ribbon.divisions = std::clamp(rate * record.lifetime.initValue, 1.0f, kMostDivisions);
    if (rate * record.lifetime.initValue > kMostDivisions)
        ledger("ribbon: its points as 128 a life");
    // Laying where the rate is on.
    ribbon.active.initValue = record.emissionRate.initValue > 0.0f ? 1u : 0u;
    if (rates != nullptr) {
        cross::Sc2Keyed active;
        for (const auto& [clip, track] : *rates) {
            wem::SubTrack stepped = track;
            stepped.interp = wem::Interpolation::Step;
            for (std::size_t at = 0; at + sizeof(f32) <= stepped.values.size(); at += sizeof(f32)) {
                f32 v = 0.0f;
                std::memcpy(&v, stepped.values.data() + at, sizeof v);
                // WEM keys the flag as an f32 (`Sc2RibbonProperty::Active`).
                const f32 on = v > 0.0f ? 1.0f : 0.0f;
                std::memcpy(stepped.values.data() + at, &on, sizeof on);
            }
            active.emplace_back(clip, std::move(stepped));
        }
        out.keys.push_back(std::move(active));
        ribbon.active.animId = static_cast<u32>(out.keys.size());
    }
    ribbon.additionalFlags = m3::RibbonAdditionalFlag::None;
    if ((record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
        m3::ParticleAdditionalFlag::WorldSpace)
        ribbon.additionalFlags |= m3::RibbonAdditionalFlag::WorldSpace;
    if ((record.additionalFlags & m3::ParticleAdditionalFlag::LifespanRandomize) ==
        m3::ParticleAdditionalFlag::LifespanRandomize)
        ribbon.additionalFlags |= m3::RibbonAdditionalFlag::LifespanRandomize;
    return out;
}

std::optional<f64> RippleSpacing(const std::vector<f64>& profile) {
    if (profile.size() < 2)
        return std::nullopt;
    if (!(*std::max_element(profile.begin(), profile.end()) > 0.0))
        return std::nullopt;
    // The light r widths from the centre: linear between the samples, none
    // past the quad's edge at ½.
    const f64 last = static_cast<f64>(profile.size() - 1);
    const auto light = [&](f64 r) {
        const f64 x = r * 2.0 * last;
        if (x >= last)
            return x > last ? 0.0 : profile.back();
        const std::size_t i = static_cast<std::size_t>(x);
        return profile[i] + (profile[i + 1] - profile[i]) * (x - static_cast<f64>(i));
    };
    // Along a row spaced s apart, over one spacing: its swing over its peak.
    const auto ripple = [&](f64 s) {
        constexpr int kAlong = 48;
        const int reach = static_cast<int>(std::ceil(0.5 / s)) + 1;
        f64 lo = std::numeric_limits<f64>::infinity(), hi = 0.0;
        for (int j = 0; j < kAlong; ++j) {
            const f64 x = s * j / kAlong;
            f64 sum = 0.0;
            for (int k = -reach; k <= reach; ++k)
                sum += light(std::abs(x - k * s));
            lo = std::min(lo, sum);
            hi = std::max(hi, sum);
        }
        return hi > 0.0 ? (hi - lo) / hi : 1.0;
    };
    // The widest below which every spacing keeps within Rule A.
    constexpr f64 kStep = 0.01;
    // The steps tried at most; Rule A's share of the peak is `kTau`.
    constexpr int kMostSteps = 200;
    f64 widest = kStep;
    for (int i = 1; i <= kMostSteps && ripple(i * kStep) <= kTau; ++i)
        widest = i * kStep;
    return widest;
}

f64 SoftSpacing() {
    static const f64 spacing = [] {
        // The profile's samples from the centre to the quad's edge at ½, this
        // many a width.
        constexpr int kToEdge = 32;
        constexpr f64 kAWidth = 64.0;
        std::vector<f64> profile;
        for (int i = 0; i <= kToEdge; ++i) {
            const f64 r = i / kAWidth, sigma = 1.0 / 6.0;
            profile.push_back(std::exp(-r * r / (2.0 * sigma * sigma)));
        }
        return RippleSpacing(profile).value_or(0.25);
    }();
    return spacing;
}

} // namespace whiteout::flakes::corn_fit

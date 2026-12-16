#include "renderer/effects/d4_effect_light.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::effects {

namespace pd4 = particle::d4;

namespace {

constexpr f32 kInv4Pi = 0.079577468f;
constexpr f32 kTwoPi = 6.2831855f;

// minss and maxss: the second operand when either is NaN.
f32 MinSs(f32 a, f32 b) {
    return a < b ? a : b;
}
f32 MaxSs(f32 a, f32 b) {
    return a > b ? a : b;
}

} // namespace

D4LightRandoms DrawD4LightRandoms(pd4::MwcRng& stream) {
    // The light's +796.. in draw order: 796, 800, 804, 840, 812, 816, 820,
    // 824, 828, 832, 836. The state reads 796-812, 828 and 832.
    f32 d[11];
    for (f32& v : d)
        v = stream.NextUnit();
    D4LightRandoms r;
    r.radius = d[0];
    r.sourceRadius = d[1];
    r.softRadius = d[2];
    r.width = d[4];
    r.hotspot = d[8];
    r.shared = d[9];
    return r;
}

D4LightState EvalD4LightState(const D4LightDesc& d, const pd4::EvalCtx& c, const D4LightRandoms& r, f32 scale,
                              f32 flicker) {
    D4LightState s;
    s.radius = pd4::EvalFloat(d.radius, r.radius, c) * scale;
    s.sourceRadius = pd4::EvalFloat(d.sourceRadius, r.sourceRadius, c) * scale;
    s.softRadius = pd4::EvalFloat(d.softRadius, r.softRadius, c) * scale;
    s.falloffBias = pd4::EvalFloat(d.falloffBias, r.shared, c);
    s.exponent = pd4::EvalFloat(d.exponent, 1.0f, c);
    s.halfWidth = pd4::EvalFloat(d.width, r.width, c) * 0.5f;
    s.falloff = pd4::EvalFloat(d.falloff, r.shared, c);
    s.hotspot = MinSs(s.falloff - 0.01f, pd4::EvalFloat(d.hotspot, r.hotspot, c));

    const std::array<u8, 4> rgba = pd4::EvalColor(d.color, r.shared, c);
    for (usize k = 0; k < 3; ++k)
        (&s.linear.x)[k] = std::pow(MaxSs(static_cast<f32>(rgba[k]) * 0.0039215689f, 0.0f), 2.2f);

    f32 intensity = pd4::EvalFloat(d.intensity, r.shared, c);
    // The shape's solid angle, unless dwAffectsFlags has 0x2; the spot's under
    // an engine option the plan takes as on [inferred], else 1/pi.
    switch ((d.affectsFlags & 0x2u) ? 0 : d.type) {
    case 1:
    case 3:
        intensity *= kInv4Pi;
        break;
    case 2:
        intensity *= 1.0f / MaxSs((1.0f - std::cos(s.falloff)) * kTwoPi, 0.000001f);
        break;
    default:
        break;
    }
    s.intensity = (flicker + 1.0f) * intensity;
    return s;
}

void StepD4LightFlicker(const D4LightDesc& d, u32 id, f32 now, f32 dt, pd4::MwcRng& stream, f32& next, f32& flicker) {
    const f32 base = d.flickerAmount[0];
    const f32 spread = d.flickerAmount[1];
    if (!(spread + base > 0.000001f))
        return;
    if (now <= next) {
        flicker = std::pow(0.9f, dt) * flicker;
        return;
    }
    f32 delay = d.flickerDelay[0];
    if (d.flickerDelay[1] != 0.0f)
        delay = stream.NextUnit() * d.flickerDelay[1] + delay;
    next = delay + now;
    f32 amount = base;
    if (spread != 0.0f) {
        const u32 key = id + static_cast<u32>(static_cast<i64>(now * 1000.0f));
        amount = static_cast<f32>(key * 1791398085u + 666u) * 2.3283064e-10f * spread + base;
    }
    flicker = -amount;
}

D4EffectLight::D4EffectLight(std::shared_ptr<const D4LightDesc> desc, u32 seed, Vector2f scalar)
    : desc_(std::move(desc)), seed_(seed), scalar_(scalar), rng_(pd4::MwcRng::Seed(seed)),
      randoms_(DrawD4LightRandoms(rng_)) {}

pd4::EvalCtx D4EffectLight::Ctx() const {
    // `Light_EvalState` (0x140CBADE0): the paths run over nSystemDuration,
    // looped; both outro weights are the outro's clock over its duration.
    pd4::EvalCtx c;
    c.looped = true;
    c.time = age_;
    c.period = desc_->systemDuration > 0.0f ? desc_->systemDuration : 1.0f;
    c.spawn1 = scalar_.x;
    c.spawn2 = scalar_.y;
    if (outro_) {
        const f32 w = desc_->outroDuration > 0.0f ? std::min(outroAge_ / desc_->outroDuration, 1.0f) : 1.0f;
        c.outro = true;
        c.outroWeight = w;
        c.outroT = w;
    }
    return c;
}

void D4EffectLight::Tick(f32 dt, f32 now) {
    age_ += dt;
    if (outro_)
        outroAge_ += dt;

    // The delay's draw is the global stream's in the game; the light's own
    // stands for it, after its randoms.
    StepD4LightFlicker(*desc_, seed_, now, dt, rng_, nextFlicker_, flicker_);
}

void D4EffectLight::Outro() {
    if (outro_)
        return;
    outro_ = true;
    outroAge_ = 0.0f;
}

bool D4EffectLight::Finished() const {
    // The light's tick (0x140CB8384): without dwFlags 0x800 it goes, with no
    // outro, at nSystemDuration times tSystemDurationScalar, taken as 1.
    if (!(desc_->instanceFlags & 0x800u) && age_ >= desc_->systemDuration)
        return true;
    return outro_ && outroAge_ >= desc_->outroDuration;
}

D4LightParams D4EffectLight::Eval(f32 scale) const {
    const D4LightDesc& d = *desc_;
    const D4LightState s = EvalD4LightState(d, Ctx(), randoms_, scale, flicker_);

    D4LightParams o;
    o.type = d.type;
    o.radius = s.radius;
    o.sourceRadius = s.sourceRadius;
    o.softRadius = s.softRadius;
    o.falloffBias = s.falloffBias;
    o.halfWidth = s.halfWidth;
    o.exponent = d.inverseSquared ? 0.0f : s.exponent;
    if (d.type == 2) {
        o.cosOuter = std::cos(s.falloff);
        o.cosInner = std::cos(s.hotspot);
    }
    o.color = {s.linear.x * s.intensity, s.linear.y * s.intensity, s.linear.z * s.intensity};
    return o;
}

} // namespace whiteout::flakes::renderer::effects

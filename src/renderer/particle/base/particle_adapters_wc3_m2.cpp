#include "renderer/particle/particle_adapters.h"

#include "particle.h" // ParticleEmitterConfig
#include "renderer/particle/base/particle_constants.h"

#include <cmath>
#include <vector>

namespace whiteout::flakes::renderer::particle {

namespace {

/// The WC3 MDX layer filter mode (the adapter maps PRE2's own onto it) as the
/// service's filter modes: None, Transparent, Blend, Additive, AddAlpha,
/// Modulate, Modulate2x.
FilterMode FilterFromBlendIndex(i32 blend) {
    switch (blend) {
    case 0:
        // "None". Particles draw in the transparent pass regardless, and this
        // enum has no opaque state, so it lands on the default.
        return FilterMode::Blend;
    case 1:
        return FilterMode::AlphaKey;
    case 2:
        return FilterMode::Blend;
    case 3:
        return FilterMode::Additive;
    case 4:
        return FilterMode::Additive;
    case 5:
        return FilterMode::Modulate;
    case 6:
        return FilterMode::Modulate2X;
    default:
        return FilterMode::Blend;
    }
}

/// The M2 `blendingType`, which is the M2 material blend: a particle reaches
/// `s_gxBlend` through the same table its geosets do (m2_material.cpp). It
/// agrees with MDX's numbering up to 2 and not after — 3 is One/One, not
/// SrcAlpha/One, and 7 (BlendAdd, 13,730 shipped emitters) is premultiplied.
FilterMode FilterFromM2Blend(i32 blend) {
    switch (blend) {
    case 1:
        return FilterMode::AlphaKey;
    case 3:
        return FilterMode::AddNoAlpha;
    case 4:
        return FilterMode::Additive;
    case 5:
        return FilterMode::Modulate;
    case 6:
        return FilterMode::Modulate2X;
    case 7:
        return FilterMode::PremulBlend;
    case 0: // Opaque: no shipped particle, and the pass is transparent anyway
    case 2:
    default:
        return FilterMode::Blend;
    }
}

// WC3 stores its segment colours as bytes, so the key values are quantised the
// same way before being normalised to 0..1. Skipping this would shift every
// colour by up to one 255th relative to the original.
u8 Quant8(f32 v) {
    if (v <= 0.0f)
        return 0;
    if (v >= 255.0f)
        return 255;
    return static_cast<u8>(v);
}

Vector3f QuantColor(const Vector3f& rgb) {
    return {Quant8(rgb.x * 255.0f) / 255.0f, Quant8(rgb.y * 255.0f) / 255.0f,
            Quant8(rgb.z * 255.0f) / 255.0f};
}

} // namespace

std::shared_ptr<const EmitterDesc> DescFromWc3Config(const ParticleEmitterConfig& cfg,
                                                     bool linearScene) {
    auto desc = std::make_shared<EmitterDesc>();
    desc->decodesColor = linearScene;

    desc->sheet.Set(static_cast<u32>(cfg.rows > 0 ? cfg.rows : 1),
                    static_cast<u32>(cfg.cols > 0 ? cfg.cols : 1));
    desc->lifeSpan = cfg.lifeSpan;
    desc->tailLength = cfg.tailLength;

    const auto type = static_cast<Wc3ParticleType>(cfg.particleType);
    desc->hasHead = (type == Wc3ParticleType::Head || type == Wc3ParticleType::Both);
    desc->hasTail = (type == Wc3ParticleType::Tail || type == Wc3ParticleType::Both);

    desc->sortZ = cfg.sortZ;
    desc->modelSpace = cfg.modelSpace;
    desc->xyQuads = cfg.xyQuad;

    // A line emitter is a plane emitter with the longitudinal sweep collapsed.
    desc->shape = std::make_shared<PlaneShape>();
    desc->longitude = cfg.lineEmitter ? 0.0f : kWowTwoPi;

    desc->priorityPlane = cfg.priorityPlane;

    desc->material.textureId = cfg.textureId;
    desc->material.filterMode = FilterFromBlendIndex(cfg.filterMode);
    desc->material.unshaded = cfg.unshaded;
    desc->material.unfogged = cfg.unfogged;
    desc->material.replaceableId = cfg.replaceableId;

    desc->emission.squirtAtStart = cfg.squirt;

    // WC3's start/mid/end triple becomes a three-key curve. The mid key lands at
    // t = cfg.midTime exactly: its absolute time is midTime * lifeSpan, so
    // normalising by lifeSpan gives midTime back with no rounding.
    const f32 midT = cfg.midTime;

    auto& c = desc->curves;

    c.color.SetInterp(Interp::Linear);
    c.color.SetBias(kWc3SampleBias);
    c.color.AddKey(0.0f, QuantColor(cfg.startColor));
    c.color.AddKey(midT, QuantColor(cfg.midColor));
    c.color.AddKey(1.0f, QuantColor(cfg.endColor));

    c.alpha.SetInterp(Interp::Linear);
    c.alpha.SetBias(kWc3SampleBias);
    c.alpha.AddKey(0.0f, Quant8(cfg.startAlpha) / 255.0f);
    c.alpha.AddKey(midT, Quant8(cfg.midAlpha) / 255.0f);
    c.alpha.AddKey(1.0f, Quant8(cfg.endAlpha) / 255.0f);

    // WC3 scale is uniform; the curve carries 2D because M2/M3 are not.
    c.size.SetInterp(Interp::Linear);
    c.size.SetBias(kWc3SampleBias);
    c.size.AddKey(0.0f, Vector2f{cfg.startScale, cfg.startScale});
    c.size.AddKey(midT, Vector2f{cfg.midScale, cfg.midScale});
    c.size.AddKey(1.0f, Vector2f{cfg.endScale, cfg.endScale});

    c.headCells.SetBias(kWc3SampleBias);
    c.headCells.AddSegment(midT, cfg.headLifeStart, cfg.headLifeEnd, cfg.headLifeRepeat);
    c.headCells.AddSegment(1.0f, cfg.headDecayStart, cfg.headDecayEnd, cfg.headDecayRepeat);

    c.tailCells.SetBias(kWc3SampleBias);
    c.tailCells.AddSegment(midT, cfg.tailLifeStart, cfg.tailLifeEnd, cfg.tailLifeRepeat);
    c.tailCells.AddSegment(1.0f, cfg.tailDecayStart, cfg.tailDecayEnd, cfg.tailDecayRepeat);


    return desc;
}

namespace {

// Display-referred -> linear. The record's colour keys were authored against a
// gamma display, so an HDR profile that shades linearly has to de-gamma them or
// every particle reads washed out.
inline f32 Degamma(f32 c) {
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// M2 tracks are already normalised to [0,1] over the particle's life and are
// linearly interpolated with no sampling bias — WC3's 0.99/0.005 skew is a WC3
// quirk and must not leak into another format's curves.
template <class Curve, class Values>
void FillCurve(Curve& curve, const std::vector<f32>& times, const Values& values) {
    curve.SetInterp(Interp::Linear);
    if (values.empty())
        return;
    if (values.size() == 1 || times.size() != values.size()) {
        curve.AddKey(0.0f, values[0]);
        return;
    }
    for (usize i = 0; i < values.size(); ++i)
        curve.AddKey(times[i], values[i]);
}

// Solve the FollowPosition factor's line through the record's two
// (speed, scale) sample points, as CParticleEmitter2::SetFollowParams does.
// A degenerate pair (the two speeds equal) clears both terms rather than
// dividing, which makes the factor zero and the feature inert.
void SolveFollowLine(EmitterDesc& desc, const M2ParticleEmitterConfig& cfg) {
    const f32 ds = cfg.followSpeed2 - cfg.followSpeed1;
    if (std::fabs(ds) < kFollowSpeedEpsilon) {
        desc.followBias = 0.0f;
        desc.followSlope = 0.0f;
        return;
    }
    const f32 slope = (cfg.followScale2 - cfg.followScale1) / ds;
    desc.followSlope = slope;
    desc.followBias = cfg.followScale1 - slope * cfg.followSpeed1;
}

// A key time as the client stores it; the config holds `u16 / 32767`.
i32 KeyTime(f32 t) {
    return static_cast<i32>(std::lround(t * 32767.0f));
}

// `CParticleEmitter2_DetermineIfSimple` (0x141967180), in its order, over the
// config. `cross::M2IsSimple` is the crossing's copy.
bool IsSimpleM2(const M2ParticleEmitterConfig& cfg) {
    const auto oneToThree = [](usize n) { return n >= 1 && n <= 3; };
    if (!oneToThree(cfg.colorTimes.size()) || !oneToThree(cfg.alphaTimes.size()) ||
        !oneToThree(cfg.scaleTimes.size()))
        return false;
    for (const std::vector<f32>* cells : {&cfg.headCellTimes, &cfg.tailCellTimes}) {
        if (cells->size() > 4)
            return false;
        if (cells->size() == 4 && KeyTime((*cells)[1]) != KeyTime((*cells)[2]))
            return false;
    }
    if (cfg.lifespanVariation != 0.0f)
        return false;
    if (cfg.headCellTimes.empty() && cfg.chooseRandomTexture)
        return false;
    if (cfg.scaleVariation.x != 0.0f || cfg.scaleVariation.y != 0.0f)
        return false;
    for (const Vector2f& s : cfg.scaleValues)
        if (std::fabs(s.x - s.y) >= 2.3841858e-7f)
            return false;
    i32 middle = -1;
    const auto agrees = [&middle](const std::vector<f32>& times, bool isThree) {
        if (!isThree)
            return true;
        const i32 at = KeyTime(times[1]);
        if (middle < 0)
            middle = at;
        return middle == at;
    };
    return agrees(cfg.colorTimes, cfg.colorTimes.size() == 3) &&
           agrees(cfg.alphaTimes, cfg.alphaTimes.size() == 3) &&
           agrees(cfg.scaleTimes, cfg.scaleTimes.size() == 3) &&
           agrees(cfg.headCellTimes, cfg.headCellTimes.size() >= 3) &&
           agrees(cfg.tailCellTimes, cfg.tailCellTimes.size() >= 3);
}

// The simple path's split: the first three-key track's middle time, stored as
// `u16 * (1/32767)` in f32, or 0.
f32 SimpleMiddleM2(const M2ParticleEmitterConfig& cfg) {
    const std::vector<f32>* tracks[] = {&cfg.colorTimes, &cfg.alphaTimes, &cfg.scaleTimes,
                                        &cfg.headCellTimes, &cfg.tailCellTimes};
    for (usize k = 0; k < 5; ++k) {
        const usize n = tracks[k]->size();
        if (k >= 3 ? n >= 3 : n == 3)
            return static_cast<f32>(KeyTime((*tracks[k])[1])) * 0.000030518509f;
    }
    return 0.0f;
}

// `SetSimpleHeadCellKeys` (0x141966E00): segment 1 from c0, segment 2 from
// c0 + slope 1; two keys split their span at the middle, ROUNDED (cvtss2si).
// An unkeyed track keys zeros, to which the client still adds the base cell.
void FillSimpleCells(CellAnimTrack& track, const std::vector<f32>& values, f32 middle) {
    const auto c = [&values](usize k) { return static_cast<i32>(values[k]) & 0xFFFF; };
    i32 start1 = 0;
    i32 slope1 = 0;
    i32 slope2 = 0;
    if (!values.empty()) {
        start1 = static_cast<i32>(static_cast<i16>(c(0))) * 65536;
        if (values.size() == 2) {
            const f32 span = static_cast<f32>(c(1) - c(0));
            slope1 = static_cast<i32>(std::nearbyint(span * middle));
            slope2 = static_cast<i32>(std::nearbyint((1.0f - middle) * span));
        } else if (values.size() == 3) {
            slope1 = c(1) - c(0);
            slope2 = c(2) - c(1);
        } else if (values.size() >= 4) {
            slope1 = c(1) - c(0);
            slope2 = c(3) - c(2);
        }
    }
    const i32 start2 = start1 + static_cast<i32>(static_cast<i16>(slope1)) * 65536;
    track.SetSimpleKeys(start1, slope1, start2, slope2, static_cast<i32>(middle * 65536.0f));
}

// A cell track is keyed integers the client interpolates between and rounds
// (`CellAnimTrack::AddKey`), so the keys go in as they are. Held, Dimensius'
// `0 4 12 30 63` showed five cells of an 8x8 sheet instead of sweeping it.
void FillCells(CellAnimTrack& track, const std::vector<f32>& times,
               const std::vector<f32>& values) {
    if (values.empty())
        return;
    if (values.size() == 1 || times.size() != values.size()) {
        track.AddKey(0.0f, static_cast<i32>(values[0]));
        return;
    }
    for (usize i = 0; i < values.size(); ++i)
        track.AddKey(times[i], static_cast<i32>(values[i]));
}

} // namespace

std::shared_ptr<const EmitterDesc> DescFromM2Config(const M2ParticleEmitterConfig& cfg,
                                                    bool linearColor) {
    auto desc = std::make_shared<EmitterDesc>();

    desc->sheet.Set(static_cast<u32>(cfg.rows > 0 ? cfg.rows : 1),
                    static_cast<u32>(cfg.cols > 0 ? cfg.cols : 1));
    desc->lifeSpan = cfg.lifeSpan;
    desc->lifespanVariation = cfg.lifespanVariation;
    desc->emissionRateVariation = cfg.emissionRateVariation;
    desc->tailLength = cfg.tailLength;
    desc->hasHead = cfg.hasHead;
    desc->hasTail = cfg.hasTail;
    desc->sortZ = cfg.sortZ;
    desc->modelSpace = cfg.modelSpace;
    desc->xyQuads = cfg.xyQuad;
    desc->priorityPlane = cfg.priorityPlane;

    switch (cfg.generator) {
    case M2ParticleEmitterConfig::Generator::Sphere:
        desc->shape = std::make_shared<WowSphereShape>(cfg.hemisphereUp);
        break;
    case M2ParticleEmitterConfig::Generator::Spline:
        desc->shape = std::make_shared<WowSplineShape>(cfg.splinePoints);
        break;
    case M2ParticleEmitterConfig::Generator::Bone:
        desc->shape = std::make_shared<WowBoneShape>(cfg.boneSegments);
        desc->wowBoneGenerator = true;
        break;
    case M2ParticleEmitterConfig::Generator::Plane:
    default:
        desc->shape = std::make_shared<WowPlaneShape>();
        break;
    }

    desc->velocityOrient = cfg.velocityOrient;
    desc->inheritBoneScale = cfg.inheritBoneScale;
    desc->negateSpinRandom = cfg.negateSpinRandom;
    desc->clampTailToAge = cfg.clampTailToAge;
    desc->offsetHeadBySpin = cfg.offsetHeadBySpin;
    desc->unscaledSizeVariation = cfg.unscaledSizeVariation;
    desc->chooseRandomTexture = cfg.chooseRandomTexture;
    desc->randFlipbookStart = cfg.randFlipbookStart;

    desc->baseSpin = cfg.baseSpin;
    desc->baseSpinVariation = cfg.baseSpinVariation;
    desc->spinSpeed = cfg.spinSpeed;
    desc->spinSpeedVariation = cfg.spinSpeedVariation;
    desc->sizeVariation = cfg.scaleVariation;

    desc->twinkleSpeed = cfg.twinkleSpeed;
    desc->twinklePercent = cfg.twinklePercent;
    // SetTwinkleScale keeps the record's {min, max} as base and span, so the
    // multiplier is uniform in [min, max] — and a record that stores {0,0}
    // scales its particles away, which is the record's choice, not a fallback
    // to be second-guessed here.
    desc->twinkleBase = cfg.twinkleScale.x;
    desc->twinkleVary = cfg.twinkleScale.y - cfg.twinkleScale.x;

    desc->randomEmissionSpacing = cfg.randomEmissionSpacing;
    desc->lodIgnoreDistance = cfg.lodIgnoreDistance;
    desc->implosionFilter = cfg.implosionFilter;
    desc->projectToGround = cfg.projectToGround && !cfg.modelSpace;
    desc->followPosition = cfg.followPosition;
    desc->inheritVelocity = cfg.inheritVelocity;
    desc->inheritVelocityScale = cfg.inheritVelocity ? cfg.inheritVelocityScale : 0.0f;
    SolveFollowLine(*desc, cfg);

    desc->motion.drag = cfg.drag;
    desc->motion.wind = cfg.windVector;

    desc->material.textureId = cfg.textureId;
    desc->material.filterMode = FilterFromM2Blend(cfg.filterMode);
    desc->material.unshaded = cfg.unshaded;
    desc->material.unfogged = cfg.unfogged;
    desc->material.multiTexture = cfg.multiTexture;
    desc->material.multiTexUse3Colors = cfg.multiTexUse3Colors;
    desc->material.multiTexModx4 = cfg.multiTexModx4;
    desc->material.multiTexColorMult = cfg.colorMult;
    desc->material.textureId2 = cfg.textureId2;
    desc->material.textureId3 = cfg.textureId3;
    desc->material.softEdge = cfg.softEdge && !cfg.softExempt;
    desc->material.m2Program = true;

    desc->refraction = cfg.refraction;
    desc->multiTexture = cfg.multiTexture;
    desc->softEdge = cfg.softEdge;
    for (usize layer = 0; layer < 2; ++layer) {
        desc->multiTexScale[layer] = cfg.multiTexScale[layer];
        desc->multiTexScrollMid[layer] = cfg.multiTexScrollMid[layer];
        desc->multiTexScrollRange[layer] = cfg.multiTexScrollRange[layer];
    }

    // Squirt is one mechanism in both clients; the rising edge is detected at the
    // actor layer (ApplyParticleFrameStates). M2_PARTICLE_DESIGN.md Q5 and §11.9.
    desc->emission.squirtAtStart = cfg.squirt;

    auto& c = desc->curves;
    if (linearColor) {
        std::vector<Vector3f> linear;
        linear.reserve(cfg.colorValues.size());
        for (const Vector3f& v : cfg.colorValues)
            linear.push_back({Degamma(v.x), Degamma(v.y), Degamma(v.z)});
        FillCurve(c.color, cfg.colorTimes, linear);
    } else {
        FillCurve(c.color, cfg.colorTimes, cfg.colorValues);
    }
    FillCurve(c.alpha, cfg.alphaTimes, cfg.alphaValues);
    FillCurve(c.alphaCutoff, cfg.alphaCutoffTimes, cfg.alphaCutoffValues);
    FillCurve(c.size, cfg.scaleTimes, cfg.scaleValues);
    // The client picks one of two cell readers per emitter, at load.
    if (IsSimpleM2(cfg)) {
        const f32 middle = SimpleMiddleM2(cfg);
        FillSimpleCells(c.headCells, cfg.headCellValues, middle);
        FillSimpleCells(c.tailCells, cfg.tailCellValues, middle);
    } else {
        FillCells(c.headCells, cfg.headCellTimes, cfg.headCellValues);
        FillCells(c.tailCells, cfg.tailCellTimes, cfg.tailCellValues);
    }

    // Model particles: same sim, same spawn shape, different output. The scale
    // stays 1 — an M2 model particle takes its size from the emitter's scale
    // track every frame, not from a fixed multiplier the way PE1 does.
    if (!cfg.geometryModelPath.empty()) {
        desc->output = ParticleOutput::ChildModel;
        desc->childModelKind = EmitterDesc::ChildModelKind::M2;
        desc->childModelPaths = {cfg.geometryModelPath};
    }
    // Not an output kind: a trail emitter's particles are ordinary billboards.
    // What this names is a second model whose emitters ride this one's
    // particles, which the loader resolves and attaches.
    desc->trailModelPath = cfg.recursionModelPath;
    desc->tumbleBase = cfg.tumbleMin;
    desc->tumbleVary = {cfg.tumbleMax.x - cfg.tumbleMin.x, cfg.tumbleMax.y - cfg.tumbleMin.y,
                        cfg.tumbleMax.z - cfg.tumbleMin.z};

    return desc;
}

model::FrameState::ParticleFrameState TrailStateFromM2Config(const M2ParticleEmitterConfig& cfg) {
    model::FrameState::ParticleFrameState st{};
    st.emitterId = -1;
    st.emissionRate = cfg.initial.emissionRate;
    st.speed = cfg.initial.speed;
    st.variation = cfg.initial.variation;
    st.coneAngle = cfg.initial.coneAngle;
    st.horizontalRange = cfg.initial.horizontalRange;
    st.width = cfg.initial.width;
    st.length = cfg.initial.length;
    st.zSource = cfg.initial.zSource;
    st.lifeSpan = cfg.initial.lifeSpan;
    st.gravityVector = cfg.initial.gravityVector;
    st.gravity = -cfg.initial.gravityVector.z;
    st.hasGravityVector = true;
    st.enabled = true;
    st.visibility = 1.0f;
    // A trail is driven particle by particle and never emits from its own
    // position, so a squirt edge cannot reach it.
    st.squirting = false;
    st.boneGenerator = cfg.generator == M2ParticleEmitterConfig::Generator::Bone;
    return st;
}

std::shared_ptr<const EmitterDesc>
DescFromWc3ChildModelConfig(const model::PE1EmitterConfig& cfg) {
    auto desc = std::make_shared<EmitterDesc>();

    desc->output = ParticleOutput::ChildModel;
    desc->shape = std::make_shared<ConeShape>();
    desc->childModelPaths = {cfg.modelPath};
    desc->childScale = cfg.scale;
    desc->lifeSpan = cfg.lifespan;

    // PE1 animates its own longitude, so this is only the value the emitter
    // starts with. No curves: death is age against lifespan alone.
    desc->longitude = 0.0f;

    return desc;
}

} // namespace whiteout::flakes::renderer::particle

#include "io/d4/d4_particle_adapter.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"

#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/effect.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/particle.h>
#include <whiteout/sno/sno_reader.h>

#include <algorithm>
#include <string_view>
#include <type_traits>
#include <variant>

namespace whiteout::flakes::io {

namespace pd4 = renderer::particle::d4;
namespace d4 = sno::d4;

namespace {

pd4::Scalar ToScalar(const d4::InterpScalar& s) {
    return {s.function, s.flags, s.input.a, s.input.b, s.remap.a, s.remap.b, s.easing};
}

} // namespace

pd4::Path ToD4Path(const d4::InterpPath& in) {
    pd4::Path out;
    out.loopStart = in.loopStart;
    out.loopEnd = in.loopEnd;
    out.distribution = in.distribution;
    out.minMax = in.minMaxBehavior;
    out.flags = in.flags;
    out.nodes.reserve(in.nodes.size());
    for (const d4::InterpNode& n : in.nodes)
        out.nodes.push_back({{n.min.x, n.min.y, n.min.z, n.min.w}, {n.max.x, n.max.y, n.max.z, n.max.w}, n.time});
    for (const d4::InterpScalar& s : in.scalars)
        out.scalars.push_back(ToScalar(s));
    return out;
}

namespace {

pd4::Path PathOf(const d4::ParticleSystem& ps, std::string_view field) {
    const d4::InterpPath* p = ps.paths.get(field);
    return p ? ToD4Path(*p) : pd4::Path{};
}

pd4::ChainPhysics ToChainPhysics(const d4::Physics& p) {
    return {.flags = p.flags,
            .maxIterations = p.maxIterations,
            .friction = p.friction,
            .rollingResistance = p.rollingResistance,
            .restitution = p.restitution,
            .dragCoeff = p.dragCoeff,
            .airBuoyancy = p.airBuoyancy,
            .accelerationMax = p.accelerationMax,
            .speedMax = p.speedMax,
            .gravityMultiplier = p.gravityMultiplier,
            .randomAccel = {p.randomAccel.a, p.randomAccel.b}};
}

// What a model piece falls by when its system has no `.phy`: the world's
// gravity, no sleep, and a stony landing. [my call]
constexpr pd4::ChainPhysics kDebris{.flags = 2 | 4,
                                    .maxIterations = 1,
                                    .friction = 0.5f,
                                    .rollingResistance = 0.1f,
                                    .restitution = 0.2f,
                                    .gravityMultiplier = 1.0f};

u32 MetaU32(const sno::SnoValue* v) {
    if (!v)
        return 0;
    if (v->isUint())
        return v->asUint();
    if (v->isInt())
        return static_cast<u32>(v->asInt());
    if (v->isWord())
        return v->asWord();
    return 0;
}

f32 MetaF32(const sno::SnoValue* v) {
    return v && v->isFloat() ? v->asFloat() : 0.0f;
}

// The view reads a uint range as floats.
u32 WholeU32(f32 x) {
    return x >= 0.0f && x < 4294967296.0f ? static_cast<u32>(x) : 0u;
}

} // namespace

std::optional<D4TextureFrames> ReadD4TextureFrames(const sno::SnoReader& reader, std::span<const u8> meta) {
    const auto file = reader.parse(meta, sno::SnoGroup::Texture);
    if (!file)
        return std::nullopt;
    D4TextureFrames out;
    out.width = MetaU32(file->root.field("dwWidth"));
    out.height = MetaU32(file->root.field("dwHeight"));
    const sno::SnoValue* arr = file->root.field("ptFrame");
    if (arr && arr->isArray() && arr->asArray().isArray()) {
        const auto& a = arr->asArray();
        for (usize i = 0; i < a.size(); ++i) {
            const sno::SnoValue& e = a.asValueData()[i];
            if (e.isObject())
                out.frames.push_back({MetaF32(e.field("flU0")), MetaF32(e.field("flV0")), MetaF32(e.field("flU1")),
                                      MetaF32(e.field("flV1")), MetaF32(e.field("flTrimU0")),
                                      MetaF32(e.field("flTrimV0")), MetaF32(e.field("flTrimU1")),
                                      MetaF32(e.field("flTrimV1"))});
        }
    }
    return out;
}

namespace {

using FrameSource = std::function<std::optional<D4TextureFrames>(i32)>;

bool IsFlipbook(const pd4::TexAnim& t) {
    return t.kind == pd4::TexAnimKind::FrameByFrame || t.kind == pd4::TexAnimKind::FrameByFrameCurve;
}

// A texture's first animation layer, without its frames.
pd4::TexAnim ToTexAnim(const d4::MaterialTexture& mt) {
    pd4::TexAnim t;
    t.slot = mt.slot;
    t.bound = mt.texture >= 0;
    if (!mt.animation.empty()) {
        const d4::TexAnimLayer& l = mt.animation.front();
        t.uScale = l.uScale;
        t.vScale = l.vScale;
        switch (l.kind) {
        case d4::TexAnimKind::Scale: t.kind = pd4::TexAnimKind::Scale; break;
        case d4::TexAnimKind::FrameByFrame: t.kind = pd4::TexAnimKind::FrameByFrame; break;
        case d4::TexAnimKind::FrameByFrameCurve: t.kind = pd4::TexAnimKind::FrameByFrameCurve; break;
        case d4::TexAnimKind::Translation: t.kind = pd4::TexAnimKind::Translation; break;
        case d4::TexAnimKind::TranslationCurve: t.kind = pd4::TexAnimKind::TranslationCurve; break;
        default: break;
        }
        t.animFlags = l.animFlags;
        t.uInitial = l.uInitial;
        t.vInitial = l.vInitial;
        t.turnInitial = l.rotationInitial;
        t.uSeed = l.uSeed;
        t.vSeed = l.vSeed;
        t.turnSeed = l.rotationSeed;
        t.uSpeedLo = l.uRange.a;
        t.uSpeedSpan = l.uRange.b;
        t.vSpeedLo = l.vRange.a;
        t.vSpeedSpan = l.vRange.b;
        t.turnSpeedLo = l.rotationRange.a;
        t.turnSpeedSpan = l.rotationRange.b;
        t.uSpeedScalar = ToScalar(l.uVelocityScalar);
        t.vSpeedScalar = ToScalar(l.vVelocityScalar);
        t.uScaleScalar = ToScalar(l.uScaleScalar);
        t.vScaleScalar = ToScalar(l.vScaleScalar);
        t.pin = l.pinTranslation;
        t.order = l.orderOperation;
        t.pivot = {l.offset.x, l.offset.y};
        t.pathU = ToD4Path(l.pathU);
        t.pathV = ToD4Path(l.pathV);
        const d4::FrameAnim& f = l.frames;
        t.playbackMode = f.playbackMode;
        t.rateLo = f.frameRate.a;
        t.rateSpan = f.frameRate.b;
        t.startMin = WholeU32(f.startFrame.a);
        t.startSpan = WholeU32(f.startFrame.b);
        t.randomSeed = f.randomSeed;
        t.delayLo = f.delay.a;
        t.delaySpan = f.delay.b;
        t.overLife = f.overLife;
        t.scaleUVsToFrame = l.scaleUVsToFrame;
        t.framesOverTime = ToD4Path(l.framesOverTime);
        t.durationLo = l.duration.a;
        t.durationSpan = l.duration.b;
    }
    return t;
}

void ReadFrames(pd4::TexAnim& t, i32 texture, const FrameSource& frames) {
    if (auto read = frames(texture)) {
        t.width = read->width;
        t.height = read->height;
        t.frames = std::move(read->frames);
    }
}

void AddValues(pd4::MaterialAnimDesc& out, const d4::Material& material) {
    for (const d4::MaterialValue& v : material.values)
        if (v.graph && !v.graph->nodes.empty())
            out.values.push_back({v.snoId, v.vector, ToD4Path(*v.graph)});
}

} // namespace

void AddD4TexAnims(pd4::EmitterDesc& desc, const d4::Material& material, const FrameSource& frames) {
    // sub_1407E4B20: the particle's own life under material flag 0x10, else
    // the material's duration (over the system's time scale, taken as 1).
    desc.texAnimLife = (material.flags & 0x10u) ? -1.0f : material.duration;
    desc.texAnimLooped = (material.flags & 0x800u) != 0;
    for (const d4::MaterialTexture& mt : material.textures) {
        if (desc.texAnims.size() == pd4::kMaxTexAnims)
            break;
        pd4::TexAnim t = ToTexAnim(mt);
        if (mt.texture >= 0 && (IsFlipbook(t) || mt.slot == 1))
            ReadFrames(t, mt.texture, frames);
        desc.texAnims.push_back(std::move(t));
    }
}

std::shared_ptr<const pd4::MaterialAnimDesc> BuildD4MaterialValues(const d4::Material& material) {
    auto out = std::make_shared<pd4::MaterialAnimDesc>();
    AddValues(*out, material);
    return out->values.empty() ? nullptr : out;
}

std::shared_ptr<const pd4::MaterialAnimDesc> BuildD4MaterialAnim(const d4::Material& material,
                                                                 const FrameSource& frames) {
    auto out = std::make_shared<pd4::MaterialAnimDesc>();
    out->duration = material.duration;
    out->looped = (material.flags & 0x800u) != 0;
    AddValues(*out, material);
    bool moves = !out->values.empty();
    for (const d4::MaterialTexture& mt : material.textures) {
        pd4::TexAnim t = ToTexAnim(mt);
        if (mt.texture >= 0 && IsFlipbook(t))
            ReadFrames(t, mt.texture, frames);
        moves = moves || (t.kind != pd4::TexAnimKind::None && t.kind != pd4::TexAnimKind::Scale);
        out->textures.push_back(std::move(t));
    }
    return moves ? out : nullptr;
}

std::shared_ptr<pd4::EmitterDesc> BuildD4EmitterDesc(const d4::ParticleSystem& ps, const d4::Physics* physics) {
    auto d = std::make_shared<pd4::EmitterDesc>();
    d->snoId = ps.snoId;
    d->type = ps.type;
    d->flags = ps.flags;
    d->flagsEx = ps.flagsEx;
    d->flagsEx2 = ps.flagsEx2;
    d->duration = ps.systemDuration;
    d->outroDuration = ps.outroDuration;
    d->prepump = ps.prepumpDuration;
    d->uvFlipping = ps.uvFlipping;
    d->facing = ps.facing;
    d->secondaryFacing = ps.secondaryFacing;
    d->blendPercentage = ps.blendPercentage;
    d->alignment = ps.alignment;
    d->alignmentOffset = {ps.alignmentOffset.x, ps.alignmentOffset.y, ps.alignmentOffset.z};
    d->decalDepth = ps.decalDepth;
    d->normalBend = ps.normalBend;
    d->meshSno = ps.type == 9 ? ps.appearance : ps.actor;
    d->minSize = ps.minSize;
    d->maxSize = ps.maxSize;
    d->explosionFriction = ps.explosionFriction;
    d->boundingRadius = ps.boundingRadius;
    d->distanceFromCamera = ps.distanceFromCamera;
    d->simulated = physics || ps.type == 3;
    d->physics = physics ? ToChainPhysics(*physics) : kDebris;
    d->mass = ps.mass;
    d->windFactor = ps.windFactor;
    d->collisionRadius = ps.collisionRadius;

    // The definition's field names (ParticleDefinition, 3.3.0) and the
    // channel each is evaluated as.
    struct Route {
        std::string_view field;
        pd4::Path pd4::EmitterDesc::*path;
    };
    static constexpr Route kRoutes[] = {
        {"pathSystemScale", &pd4::EmitterDesc::systemScale},
        {"pathSystemCount", &pd4::EmitterDesc::systemCount},
        {"pathSystemBurst", &pd4::EmitterDesc::systemBurst},
        {"pathSystemAlpha", &pd4::EmitterDesc::systemAlpha},
        {"pathSystemAlphaAux", &pd4::EmitterDesc::systemAlphaAux},
        {"pathParticleDuration", &pd4::EmitterDesc::particleDuration},
        {"pathInitialScale", &pd4::EmitterDesc::initialScale},
        {"pathInitialSourceRelativeSpread", &pd4::EmitterDesc::spread},
        {"pathInitialSourceRelativeVelocity", &pd4::EmitterDesc::sourceVelocity},
        {"pathInitialWorldRelativeVelocity", &pd4::EmitterDesc::worldVelocity},
        {"pathInitialAngularVelocity", &pd4::EmitterDesc::initialAngularVelocity},
        {"pathSystemSpawnRate", &pd4::EmitterDesc::spawnRate},
        {"pathSystemSpeedSpawnRate", &pd4::EmitterDesc::speedSpawnRate},
        {"pathSystemSpeedDurationFactor", &pd4::EmitterDesc::speedDurationFactor},
        {"pathSystemSpeedFraction", &pd4::EmitterDesc::speedFraction},
        {"pathNoiseFrequency", &pd4::EmitterDesc::noiseFrequency},
        {"pathNoiseSmoothness", &pd4::EmitterDesc::noiseSmoothness},
        {"pathNoiseAmplitude", &pd4::EmitterDesc::noiseAmplitude},
        {"pathNoiseAmplitudeRange", &pd4::EmitterDesc::noiseRange},
        {"pathCameraOffset", &pd4::EmitterDesc::cameraOffset},
        {"pathParticleColor", &pd4::EmitterDesc::color},
        {"pathParticleColorIntensity", &pd4::EmitterDesc::intensity},
        {"pathParticleAlpha", &pd4::EmitterDesc::alpha},
        {"pathParticleAlphaAux", &pd4::EmitterDesc::alphaAux},
        {"pathParticleDistortionFactor", &pd4::EmitterDesc::distortion},
        {"unk_68b6b45", &pd4::EmitterDesc::extra6},
        {"pathParticleScale", &pd4::EmitterDesc::scale},
        {"unk_b92bb9a", &pd4::EmitterDesc::axisScale},
        {"pathAngularPosition", &pd4::EmitterDesc::angularPosition},
        {"pathAngularVelocity", &pd4::EmitterDesc::angularVelocity},
        {"pathOrientationVelocity", &pd4::EmitterDesc::orientVelocity},
        {"pathOrientationVelocity2", &pd4::EmitterDesc::orientVelocity2},
        {"pathOrientationPosition", &pd4::EmitterDesc::orientPosition},
        {"pathOrientationPosition2", &pd4::EmitterDesc::orientPosition2},
        {"pathOrientationAxis", &pd4::EmitterDesc::orientAxis},
        {"pathOrientationAxis2", &pd4::EmitterDesc::orientAxis2},
        {"unk_a8c5217", &pd4::EmitterDesc::normalVelocity},
        {"pathMotionCylinderRadialPos", &pd4::EmitterDesc::cylRadialPos},
        {"pathMotionCylinderRadialVel", &pd4::EmitterDesc::cylRadialVel},
        {"pathMotionCylinderAngleVel", &pd4::EmitterDesc::cylAngleVel},
        {"pathMotionCylinderAxis", &pd4::EmitterDesc::cylAxis},
        {"pathMotionSphereRadialPos", &pd4::EmitterDesc::sphereRadialPos},
        {"pathMotionSphereRadialVel", &pd4::EmitterDesc::sphereRadialVel},
        {"pathMotionWorldPos", &pd4::EmitterDesc::worldPos},
        {"pathMotionWorldVel", &pd4::EmitterDesc::worldVel},
        {"pathMotionWorldAcc", &pd4::EmitterDesc::worldAcc},
        {"pathMotionRelativeCartesianPos", &pd4::EmitterDesc::relPos},
        {"pathMotionRelativeCartesianVel", &pd4::EmitterDesc::relVel},
        {"pathMotionRelativeCartesianAcc", &pd4::EmitterDesc::relAcc},
        {"pathMotionAttractorVel", &pd4::EmitterDesc::attractorVel},
        {"pathMotionAttractorPos", &pd4::EmitterDesc::attractorPos},
        {"pathMotionAttractorOri", &pd4::EmitterDesc::attractorOri},
        {"unk_afccc6", &pd4::EmitterDesc::surfaceVel},
        {"unk_8dc0a2c", &pd4::EmitterDesc::surfacePos},
        {"pathVectorFieldMagScale", &pd4::EmitterDesc::vectorFieldMagScale},
        {"unk_cddc4fd", &pd4::EmitterDesc::vectorFieldAxisScale},
        {"pathVectorFieldRotation", &pd4::EmitterDesc::vectorFieldRotation},
    };
    for (const Route& r : kRoutes)
        (*d).*(r.path) = PathOf(ps, r.field);
    d->vectorFieldDim = {ps.vectorFieldDim.x, ps.vectorFieldDim.y, ps.vectorFieldDim.z};
    d->vectorFieldAddressMode = ps.vectorFieldAddressMode;
    d->vectorFieldScrollSpeed = ps.vectorFieldScrollSpeed;

    if (!ps.emitters.empty()) {
        pd4::EmitShape& s = d->shape;
        std::visit(
            [&](const auto& e) {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, d4::BoxEmitter>) {
                    s.kind = pd4::ShapeKind::Box;
                    s.even = e.even;
                    s.extents = ToD4Path(e.extents);
                } else if constexpr (std::is_same_v<T, d4::CylinderEmitter>) {
                    s.kind = pd4::ShapeKind::Cylinder;
                    s.facing = e.facing;
                    s.wedge = ToD4Path(e.wedge);
                    s.radius = ToD4Path(e.radius);
                    s.edgeWidth = ToD4Path(e.edgeWidth);
                    s.height = ToD4Path(e.height);
                    s.even = e.even;
                    s.edgeWidthEnabled = e.edgeWidthEnabled;
                    s.outerEdge = e.outerEdge;
                } else if constexpr (std::is_same_v<T, d4::SphericalCapEmitter>) {
                    s.kind = pd4::ShapeKind::SphericalCap;
                    s.facing = e.facing;
                    s.cone = ToD4Path(e.cone);
                    s.radius = ToD4Path(e.radius);
                } else if constexpr (std::is_same_v<T, d4::SubObjectEmitter>) {
                    s.kind = pd4::ShapeKind::SubObject;
                    s.subObject = e.subObjectName;
                    s.sequential = e.sequential;
                    s.sequentialRange = ToD4Path(e.sequentialRange);
                } else {
                    s.kind = pd4::ShapeKind::Point;
                }
            },
            ps.emitters.front());
    }
    d->caps = pd4::ComputeCaps(*d);
    return d;
}

std::shared_ptr<const pd4::VectorFieldGrid> BuildD4VectorField(const d4::VectorField& field) {
    auto g = std::make_shared<pd4::VectorFieldGrid>();
    g->dimX = field.dimX;
    g->dimY = field.dimY;
    g->dimZ = field.dimZ;
    g->samples.reserve(field.samples.size());
    for (const Vector3f& s : field.samples)
        g->samples.push_back({s.x, s.y, s.z});
    return g;
}

std::shared_ptr<renderer::effects::D4LightDesc> BuildD4LightDesc(const d4::Light& light) {
    auto d = std::make_shared<renderer::effects::D4LightDesc>();
    d->type = light.type;
    d->instanceFlags = light.instanceFlags;
    d->affectsFlags = light.affectsFlags;
    d->systemDuration = light.systemDuration;
    d->outroDuration = light.outroDuration;
    d->flickerAmount[0] = light.flickerAmount.a;
    d->flickerAmount[1] = light.flickerAmount.b;
    d->flickerDelay[0] = light.flickerDelay.a;
    d->flickerDelay[1] = light.flickerDelay.b;
    d->inverseSquared = light.inverseSquared;
    const auto path = [&](std::string_view field) {
        const d4::InterpPath* p = light.paths.get(field);
        return p ? ToD4Path(*p) : pd4::Path{};
    };
    d->radius = path("pathRadius");
    d->sourceRadius = path("pathSourceRadius");
    d->softRadius = path("pathSpecularSoftRadius");
    d->falloffBias = path("pathFalloffBias");
    d->width = path("pathWidth");
    d->hotspot = path("pathHotspot");
    d->falloff = path("pathFalloff");
    d->exponent = path("pathLightFalloffExponent");
    d->color = path("pathColor");
    d->intensity = path("pathIntensity");
    return d;
}

std::shared_ptr<pd4::TrailDesc> BuildD4TrailDesc(const d4::Trail& trail) {
    auto d = std::make_shared<pd4::TrailDesc>();
    d->flags = trail.flags;
    d->baseWidth = trail.baseWidth;
    d->textureRepeat = trail.textureRepeat;
    d->circleSegments = trail.circleSegments;
    d->segments = trail.segments;
    const auto range = [](const d4::Range& r) { return pd4::DrawRange{r.a, r.b}; };
    d->length = range(trail.length);
    d->duration = range(trail.duration);
    d->systemDuration = range(trail.systemDuration);
    d->systemDurationScalar = ToScalar(trail.systemDurationScalar);
    d->durationScalar = ToScalar(trail.durationScalar);
    d->lengthScalar = ToScalar(trail.lengthScalar);
    d->outroDuration = trail.outroDuration;
    d->type = trail.type;
    d->spawnType = trail.spawnType;
    d->normalAxis = trail.normalAxis;
    d->sineAmplitude = range(trail.sineAmplitude);
    d->sineFrequency = range(trail.sineFrequency);
    d->sineSpeed = range(trail.sineSpeed);
    d->maxSystems = trail.maxSystems;
    d->groundProbeOffset = trail.groundProbeOffset;
    const auto path = [&](std::string_view field) {
        const d4::InterpPath* p = trail.paths.get(field);
        return p ? ToD4Path(*p) : pd4::Path{};
    };
    d->colorOverTime = path("pathColorOverTime");
    d->colorOverLength = path("pathColorOverLength");
    d->alpha = path("pathAlpha");
    d->alphaOverLength = path("pathAlphaOverLength");
    d->alpha2OverTime = path("pathAlpha2OverTime");
    d->alpha2OverLength = path("pathAlpha2OverLength");
    d->distortionOverLength = path("pathDistortionFactorOverLength");
    d->intensityOverTime = path("pathColorIntensityOverTime");
    d->intensityOverLength = path("pathColorIntensityOverLength");
    d->gradientOverTime = path("unk_3a6dc3c");
    d->gradientOverLength = path("unk_5ddd86f");
    d->scaleOverTime = path("pathScaleOverTime");
    d->scaleOverLength = path("pathScaleOverLength");
    d->worldVelocityOverTime = path("pathWorldVelocityOverTime");
    d->worldVelocityOverLength = path("pathWorldVelocityOverLength");
    d->localVelocityOverTime = path("pathLocalVelocityOverTime");
    d->localVelocityOverLength = path("pathLocalVelocityOverLength");
    d->headLag = path("unk_e8edd27");
    d->sineOverLength = path("pathSineMultiplierOverLength");
    d->sineOverTime = path("pathSineMultiplierOverTime");
    return d;
}

std::shared_ptr<pd4::RopeDesc> BuildD4RopeDesc(const d4::Rope& rope, const d4::Physics* physics) {
    auto d = std::make_shared<pd4::RopeDesc>();
    d->flags = rope.flags;
    d->width = rope.width;
    d->traversalWidth = rope.traversalWidth;
    d->knotsPerMeter = rope.knotsPerMeter;
    d->length = rope.length;
    d->mass = rope.mass;
    d->massTaper = rope.massTaper;
    d->massEnd = rope.massEnd;
    d->textureRepeat = rope.textureRepeat;
    d->type = rope.type;
    d->circleSegments = rope.circleSegments;
    d->normalBend = rope.normalBend;
    d->stiffness = rope.stiffness;
    d->uvFlip = rope.uvFlip;
    const auto range = [](const d4::Range& r) { return pd4::DrawRange{r.a, r.b}; };
    d->systemDuration = range(rope.systemDuration);
    d->systemDurationScalar = ToScalar(rope.systemDurationScalar);
    d->outroDuration = rope.outroDuration;
    d->warmUpSteps = rope.warmUpSteps;
    d->sineWidthAmplitude = range(rope.sineWidthAmplitude);
    d->sineWidthFrequency = range(rope.sineWidthFrequency);
    d->sineWidthSpeed = range(rope.sineWidthSpeed);
    d->sineOffsetAmplitude = range(rope.sineOffsetAmplitude);
    d->sineOffsetFrequency = range(rope.sineOffsetFrequency);
    d->sineOffsetSpeed = range(rope.sineOffsetSpeed);
    d->noiseFrequency = rope.noiseFrequency;
    d->maxSystems = rope.maxSystems;
    if (physics) {
        d->simulated = true;
        d->physics = ToChainPhysics(*physics);
    }
    const auto path = [&](std::string_view field) {
        const d4::InterpPath* p = rope.paths.get(field);
        return p ? ToD4Path(*p) : pd4::Path{};
    };
    d->colorOverTime = path("pathColorOverTime");
    d->colorOverLength = path("pathColorOverLength");
    d->alpha = path("pathAlpha");
    d->alphaOverLength = path("pathAlphaOverLength");
    d->alpha2OverTime = path("pathAlpha2OverTime");
    d->alpha2OverLength = path("pathAlpha2OverLength");
    d->distortionOverTime = path("pathDistortionFactorOverTime");
    d->distortionOverLength = path("pathDistortionFactorOverLength");
    d->intensityOverTime = path("pathColorIntensityOverTime");
    d->intensityOverLength = path("pathColorIntensityOverLength");
    d->gradientOverTime = path("unk_3a6dc3c");
    d->gradientOverLength = path("unk_5ddd86f");
    d->knotValue = path("unk_5af7863");
    d->widthOverTime = path("pathWidthOverTime");
    d->widthOverLength = path("pathWidthOverLength");
    d->sourceUp = path("pathSourcePointWorldUpMotion");
    d->sourceAlong = path("pathSourcePointAlongRopeMotion");
    d->sourcePerpendicular = path("pathSourcePointPerpendicularMotion");
    d->destStretch = path("unk_fd2b7ac");
    d->destUp = path("pathDestPointWorldUpMotion");
    d->destAlong = path("pathDestPointAlongRopeMotion");
    d->destPerpendicular = path("pathDestPointPerpendicularMotion");
    d->sourceFollow = path("unk_e590d3c");
    d->destFollow = path("unk_24547d4");
    d->separation = path("pathSeparation");
    d->xAmpOverLength = path("pathXAmpOverLength");
    d->yAmpOverLength = path("pathYAmpOverLength");
    d->xAmpOverTime = path("unk_14d71e7");
    d->yAmpOverTime = path("unk_3e97148");
    d->frequencyOverTime = path("pathFreqOverTime");
    d->phaseSpeedOverTime = path("pathPhaseSpeedOverTime");
    d->sineWidthOverLength = path("pathSineWidthMultiplierOverLength");
    d->sineWidthOverTime = path("pathSineWidthMultiplierOverTime");
    d->sineOffsetOverLength = path("pathSineOffsetMultiplierOverLength");
    d->sineOffsetOverTime = path("pathSineOffsetMultiplierOverTime");
    d->noiseOverLength = path("pathNoiseRangeOverLength");
    d->tangentSource = path("pathTangentSourceOverTime");
    d->tangentDest = path("pathTangentDestinationOverTime");
    d->tangentSourceWorld = path("pathTangentSourceOverTimeWorld");
    d->tangentDestWorld = path("pathTangentDestinationOverTimeWorld");
    return d;
}

void AddD4MeshActor(pd4::EmitterDesc& desc, const d4::Actor& actor) {
    desc.actorScale = {actor.scale.a, actor.scale.b};
    desc.actorScaleLimit = {actor.scaleLimit.a, actor.scaleLimit.b};
    desc.actorScaleLimited = (actor.flagsEx & 0x40u) != 0;
    desc.actorExtent = {actor.bounds.extent.x, actor.bounds.extent.y, actor.bounds.extent.z};
}

} // namespace whiteout::flakes::io

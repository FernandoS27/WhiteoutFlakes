#include "edit/sc2_effect_fields.h"

#include "edit/edit_session.h"

namespace whiteout::flakes::edit {

f32 ToggleMid(EditSession& session, u32 node, u32 lane, f32 midTime, bool on) {
    return ToggleMid(session.State<Sc2MidMemory>(), node, lane, midTime, on);
}

f32 ToggleMid(Sc2MidMemory& memory, u32 node, u32 lane, f32 midTime, bool on) {
    std::map<std::pair<u32, u32>, f32>& last = memory.last;
    if (!on) {
        if (!MidIsOff(midTime))
            last[{node, lane}] = midTime;
        return kMidOff;
    }
    if (!MidIsOff(midTime))
        return midTime;
    const auto at = last.find({node, lane});
    return at != last.end() ? at->second : 0.5f;
}

namespace {

using PE = wem::Sc2ParticleEmitterPayload;
using RE = wem::Sc2RibbonEmitterPayload;
using SP = wem::Sc2RibbonSplinePoint;
using R = Sc2Rollout;
using K = Sc2RowKind;

constexpr Sc2WaveTarget<PE> kParticleWaves[] = {
    {"edit.field.yaw", &PE::pitch},
    {"edit.field.pitch", &PE::yaw},
    {"edit.field.speed", &PE::speed},
    {"edit.field.size", &PE::size},
    {"edit.field.alpha", &PE::alpha},
    {"edit.panel.rotation", &PE::rotation},
    {"edit.field.spread_horizontal", &PE::horizontal},
    {"edit.field.spread_vertical", &PE::vertical},
};

// A trail's drive what they say (SC2_RIBBON_RE.md §3.1).
constexpr Sc2WaveTarget<RE> kRibbonWaves[] = {
    {"edit.field.yaw", &RE::yaw},     {"edit.field.pitch", &RE::pitch}, {"edit.field.speed", &RE::speed},
    {"edit.field.size", &RE::size},   {"edit.field.alpha", &RE::alpha},
};

// ---- When a row means something ----

constexpr u32 kCutout = 0x10u;            // ParticleFlag::EmitShapeCutout
constexpr u32 kModelParticles = 0x400000u; // ParticleFlag::ModelParticles

bool ShapeIs(const PE& p, std::initializer_list<wem::Sc2EmitterShape> shapes) {
    for (const wem::Sc2EmitterShape s : shapes)
        if (p.emitterShape == s)
            return true;
    return false;
}
bool Extents(const PE& p) {
    return ShapeIs(p, {wem::Sc2EmitterShape::Plane, wem::Sc2EmitterShape::Box, wem::Sc2EmitterShape::Cylinder});
}
/// The spline's tube is a radius too (`ShapeRadius`).
bool Radii(const PE& p) {
    return ShapeIs(p, {wem::Sc2EmitterShape::Sphere, wem::Sc2EmitterShape::Cylinder, wem::Sc2EmitterShape::Disc,
                       wem::Sc2EmitterShape::Spline});
}
bool Cone(const PE& p) {
    return p.velocityType == wem::Sc2VelocityType::Cone;
}
bool Tail(const PE& p) {
    return p.instanceType == wem::Sc2ParticleInstance::Tail || p.instanceType == wem::Sc2ParticleInstance::Pinned ||
           p.instanceType == wem::Sc2ParticleInstance::Trail;
}
bool Facing(const PE& p) {
    const u32 type = static_cast<u32>(p.instanceType);
    return type >= 3 && type <= 6;
}

constexpr Sc2FormRow<PE> kParticleRows[] = {
    {"materialSlot", "edit.field.material", R::Header, K::Material},
    // ---- Emission: Shape ----
    {"emitterShape", "edit.field.shape", R::Emission, K::Field, "edit.section.shape"},
    {"shapeSections", "edit.field.mesh_sections", R::Emission, K::List, "edit.section.shape", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return p.emitterShape == wem::Sc2EmitterShape::Mesh; }},
    {"splinePoints", "edit.field.spline_points", R::Emission, K::List, "edit.section.shape", nullptr, 0, Sc2Unit::Plain,
     false, [](const PE& p) { return p.emitterShape == wem::Sc2EmitterShape::Spline; }},
    {"lowerBound", "edit.field.lower_bound", R::Emission, K::Field, "edit.section.shape", nullptr, 0, Sc2Unit::Plain,
     false, [](const PE& p) { return p.emitterShape == wem::Sc2EmitterShape::Spline; }},
    {"upperBound", "edit.field.upper_bound", R::Emission, K::Field, "edit.section.shape", nullptr, 0, Sc2Unit::Plain,
     false, [](const PE& p) { return p.emitterShape == wem::Sc2EmitterShape::Spline; }},
    {"shapeOuter", "edit.field.shape_outer", R::Emission, K::Field, "edit.section.shape", nullptr, 0, Sc2Unit::Plain,
     false, Extents},
    {"outerRadius", "edit.field.outer_radius", R::Emission, K::Field, "edit.section.shape", nullptr, 0,
     Sc2Unit::Plain, false, Radii},
    // Only the box's slabs read the inner extents; the cylinder's shell is a radius.
    {"shapeInner", "edit.field.shape_inner", R::Emission, K::Field, "edit.section.shape", nullptr, 0, Sc2Unit::Plain,
     false, [](const PE& p) { return (p.flags & kCutout) != 0 && p.emitterShape == wem::Sc2EmitterShape::Box; }},
    {"innerRadius", "edit.field.inner_radius", R::Emission, K::Field, "edit.section.shape", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return (p.flags & kCutout) != 0 && Radii(p); }},
    // ---- Emission: Lifespan ----
    {"maxParticles", "edit.field.max_particles", R::Emission, K::Field, "edit.section.lifetime"},
    {"emissionRate", "edit.field.emission_rate", R::Emission, K::Field, "edit.section.lifetime"},
    {"squirtAmount", "edit.field.squirt_amount", R::Emission, K::Field, "edit.section.lifetime"},
    {"lifetime", "edit.field.lifespan", R::Emission, K::Field, "edit.section.lifetime"},
    {"lifetimeRandom", "edit.field.lifespan_random", R::Emission, K::Field, "edit.section.lifetime"},
    {"killRadius", "edit.field.kill_radius", R::Emission, K::Field, "edit.section.lifetime"},
    // ---- Emission: Initial velocity ----
    {"velocityType", "edit.field.velocity_type", R::Emission, K::Field, "edit.group.initial_velocity"},
    {"initialYaw", "edit.field.yaw", R::Emission, K::Field, "edit.group.initial_velocity", nullptr, 0, Sc2Unit::Plain,
     false, Cone},
    {"pitch", "edit.field.yaw", R::Emission, K::Wave, nullptr, "initialYaw"},
    {"initialPitch", "edit.field.pitch", R::Emission, K::Field, "edit.group.initial_velocity", nullptr, 0,
     Sc2Unit::Plain, false, Cone},
    {"yaw", "edit.field.pitch", R::Emission, K::Wave, nullptr, "initialPitch"},
    {"initialHorizontal", "edit.field.spread_horizontal", R::Emission, K::Field, "edit.group.initial_velocity", nullptr,
     0, Sc2Unit::Degrees, false, Cone},
    {"horizontal", "edit.field.spread_horizontal", R::Emission, K::Wave, nullptr, "initialHorizontal"},
    {"initialVertical", "edit.field.spread_vertical", R::Emission, K::Field, "edit.group.initial_velocity", nullptr, 0,
     Sc2Unit::Degrees, false, Cone},
    {"vertical", "edit.field.spread_vertical", R::Emission, K::Wave, nullptr, "initialVertical"},
    {"initialSpeed", "edit.field.speed", R::Emission, K::Field, "edit.group.initial_velocity"},
    {"speed", "edit.field.speed", R::Emission, K::Wave, nullptr, "initialSpeed"},
    {"initialSpeedRandom", "edit.field.speed_random", R::Emission, K::Field, "edit.group.initial_velocity"},
    {"particleVelocity", "edit.field.particle_velocity", R::Emission, K::Field, "edit.group.initial_velocity"},
    // ---- Emission: Instance ----
    {"instanceType", "edit.field.instance_type", R::Emission, K::Field, "edit.section.instance"},
    {"tailLength", "edit.field.tail_length", R::Emission, K::Field, "edit.section.instance", nullptr, 0,
     Sc2Unit::Plain, false, Tail},
    {"instanceAngle", "edit.field.instance_angle", R::Emission, K::Field, "edit.section.instance", nullptr, 0,
     Sc2Unit::Plain, false, Facing},
    {"instanceDistance", "edit.field.instance_distance", R::Emission, K::Field, "edit.section.instance", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return p.instanceType == wem::Sc2ParticleInstance::Pinned; }},
    {"models", "edit.field.models", R::Emission, K::List, "edit.section.instance", nullptr, 0, Sc2Unit::Plain, false,
     [](const PE& p) { return (p.flags & kModelParticles) != 0 || !p.models.empty(); }},
    // ---- Emission: Trail emission ----
    {"trailLink", "edit.field.trail_emitter", R::Emission, K::Link, "edit.section.trail"},
    {"trailChance", "edit.field.trail_chance", R::Emission, K::Field, "edit.section.trail"},
    {"trailEmissionRate", "edit.field.trail_rate", R::Emission, K::Field, "edit.section.trail"},
    // ---- Per particle ----
    {"sizeAnimation", "edit.field.size", R::PerElement, K::Field, "edit.section.size"},
    {"size", "edit.field.size", R::PerElement, K::Wave, nullptr, "sizeAnimation"},
    {"sizeMidTime", "edit.field.middle_time", R::PerElement, K::Mid, "edit.section.size", "sizeAnimation", 0},
    {"sizeMidHoldTime", "edit.field.middle_hold", R::PerElement, K::Hold, "edit.section.size", "sizeMidTime", 0},
    {"sizeSmoothing", "edit.field.smoothing", R::PerElement, K::Field, "edit.section.size"},
    {"sizeRandomEnable", "edit.field.randomise", R::PerElement, K::Field, "edit.section.size"},
    {"sizeRandomAnimation", "edit.field.size_random", R::PerElement, K::Field, "edit.section.size", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return p.sizeRandomEnable != 0; }},
    {"colorStart", "edit.field.stage_start", R::PerElement, K::Field, "edit.section.colour"},
    {"alpha", "edit.field.alpha", R::PerElement, K::Wave, nullptr, "colorStart"},
    {"colorMid", "edit.field.stage_middle", R::PerElement, K::Field, "edit.section.colour"},
    {"colorEnd", "edit.field.stage_end", R::PerElement, K::Field, "edit.section.colour"},
    {"colorMidTime", "edit.field.middle_time", R::PerElement, K::Mid, "edit.section.colour", "colorMid", 1},
    {"colorMidHoldTime", "edit.field.middle_hold", R::PerElement, K::Hold, "edit.section.colour", "colorMidTime", 1},
    {"alphaMidTime", "edit.field.alpha_middle_time", R::PerElement, K::Mid, "edit.section.colour", "colorMid", 2},
    {"alphaMidHoldTime", "edit.field.alpha_middle_hold", R::PerElement, K::Hold, "edit.section.colour",
     "alphaMidTime", 2},
    {"colorSmoothing", "edit.field.smoothing", R::PerElement, K::Field, "edit.section.colour"},
    {"colorRandomEnable", "edit.field.randomise", R::PerElement, K::Field, "edit.section.colour"},
    {"colorStartRandom", "edit.field.random_start", R::PerElement, K::Field, "edit.section.colour", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return p.colorRandomEnable != 0; }},
    {"colorMidRandom", "edit.field.random_middle", R::PerElement, K::Field, "edit.section.colour", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return p.colorRandomEnable != 0; }},
    {"colorEndRandom", "edit.field.random_end", R::PerElement, K::Field, "edit.section.colour", nullptr, 0,
     Sc2Unit::Plain, false, [](const PE& p) { return p.colorRandomEnable != 0; }},
    {"alphaRandomEnable", "edit.field.randomise_alpha", R::PerElement, K::Field, "edit.section.colour"},
    {"rotationAnimation", "edit.panel.rotation", R::PerElement, K::Field, "edit.section.rotation"},
    {"rotation", "edit.panel.rotation", R::PerElement, K::Wave, nullptr, "rotationAnimation"},
    {"rotationMidTime", "edit.field.middle_time", R::PerElement, K::Mid, "edit.section.rotation", "rotationAnimation",
     3},
    {"rotationMidHoldTime", "edit.field.middle_hold", R::PerElement, K::Hold, "edit.section.rotation",
     "rotationMidTime", 3},
    {"rotationSmoothing", "edit.field.smoothing", R::PerElement, K::Field, "edit.section.rotation"},
    {"rotationRandomEnable", "edit.field.randomise", R::PerElement, K::Field, "edit.section.rotation"},
    {"rotationRandomAnimation", "edit.field.rotation_random", R::PerElement, K::Field, "edit.section.rotation",
     nullptr, 0, Sc2Unit::Plain, false, [](const PE& p) { return p.rotationRandomEnable != 0; }},
    {"rotationFlags", "edit.field.rotation_flags", R::PerElement, K::Bits, "edit.section.rotation"},
    {"flipbookColumns", "edit.field.columns", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookRows", "edit.field.rows", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookStartInitIndex", "edit.field.start_first", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookStartStopIndex", "edit.field.start_last", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookEndInitIndex", "edit.field.end_first", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookEndStopIndex", "edit.field.end_last", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookMidTime", "edit.field.flipbook_middle", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookColumnFraction", "edit.field.column_size", R::PerElement, K::Field, "edit.section.flipbook"},
    {"flipbookRowFraction", "edit.field.row_size", R::PerElement, K::Field, "edit.section.flipbook"},
    // ---- Misc ----
    {"flags", "edit.field.flags", R::Misc, K::Bits},
    {"additionalFlags", "edit.field.extra_flags", R::Misc, K::Bits},
    {"phaseShift", "edit.field.phase_shift", R::Misc},
    {"lodCut", "edit.field.lod_cut", R::Misc},
    {"lodReduce", "edit.field.lod_reduce", R::Misc},
    // ---- Physics ----
    {"mass", "edit.field.mass", R::Physics},
    {"massRandom", "edit.field.mass_random", R::Physics},
    {"massSizeMultiplier", "edit.field.mass_size", R::Physics},
    {"gravity", "edit.field.gravity", R::Physics},
    {"drag", "edit.field.drag", R::Physics},
    {"windMultiplier", "edit.field.wind", R::Physics},
    // ---- Noise ----
    {"noiseFrequency", "edit.field.frequency", R::Noise},
    {"noiseAmplitude", "edit.field.amplitude", R::Noise},
    {"noiseCoherence", "edit.field.coherence", R::Noise},
    {"noiseEdge", "edit.field.edge", R::Noise},
    // ---- Collision ----
    {"bounce", "edit.field.bounce", R::Collision},
    {"friction", "edit.field.friction", R::Collision},
    {"collisionDieBounce", "edit.field.die_bounce", R::Collision},
    {"collisionSpawn", "edit.field.spawn_emitter", R::Collision, K::Link},
    {"collisionSpawnChance", "edit.field.spawn_chance", R::Collision},
    {"collisionSpawnMin", "edit.field.spawn_min", R::Collision},
    {"collisionSpawnMax", "edit.field.spawn_max", R::Collision},
    {"collisionSpawnEnergy", "edit.field.spawn_energy", R::Collision},
    // The viewer draws no splat and no shipped system links one (D§10.3):
    // shown only where a file set it.
    {"splatProjector", "edit.field.splat_projector", R::Collision, K::Link, nullptr, nullptr, 0, Sc2Unit::Plain, false,
     [](const PE& p) { return p.splatProjector != wem::kInvalidNode || p.splatChance != 0.0f; }},
    {"splatChance", "edit.field.splat_chance", R::Collision, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, false,
     [](const PE& p) { return p.splatProjector != wem::kInvalidNode || p.splatChance != 0.0f; }},
    // ---- Forcefield ----
    {"localForces", "edit.field.local_forces", R::Forcefield, K::Forces},
    {"worldForces", "edit.field.world_forces", R::Forcefield, K::Forces},
    {"worldForcesMassMultiplier", "edit.field.force_mass", R::Forcefield},
    // ---- Screen space ----
    {"alphaThreshold", "edit.field.alpha_threshold", R::ScreenSpace},
    {"uvOffset", "edit.field.uv_offset", R::ScreenSpace},
    {"uvAngle", "edit.field.uv_angle", R::ScreenSpace},
    {"uvTiling", "edit.field.uv_tiling", R::ScreenSpace},
    // ---- Advanced ----
    {"localForcesFallback", "edit.field.local_forces_fallback", R::Advanced, K::Derived},
    {"worldForcesFallback", "edit.field.world_forces_fallback", R::Advanced, K::Derived},
    {"modelOrientation", "edit.field.model_orientation", R::Advanced},
    {"modelOrientationVariant", "edit.field.model_orientation_variant", R::Advanced},
    {"indexPlusLength", "edit.field.index_plus_length", R::Advanced},
    {"gravityX", "edit.field.gravity_x", R::Advanced},
    {"gravityY", "edit.field.gravity_y", R::Advanced},
    {"noiseSmoothness", "edit.field.noise_smoothness", R::Advanced},
    // The colour wave: the runtime samples no such group (§9.1).
    {"color", "edit.panel.color", R::Advanced, K::Wave, nullptr, nullptr, 0, Sc2Unit::Plain, true},
    // Carried for what reads them, drawn by the copy's own form or not at all.
    {"copyOf", "edit.field.copy_of", R::Advanced, K::Retired},
    {"ribbonLink", "edit.field.legacy_value", R::Advanced, K::Retired},
    {"splatProjectionIndex", "edit.field.legacy_value", R::Advanced, K::Retired},
};

bool Tube(const RE& r) {
    return r.crossSection == wem::Sc2RibbonType::Cylinder || r.crossSection == wem::Sc2RibbonType::Star;
}

constexpr Sc2FormRow<RE> kRibbonRows[] = {
    {"materialSlot", "edit.field.material", R::Header, K::Material},
    // ---- Emission ----
    {"crossSection", "edit.field.cross_section", R::Emission, K::Field, "edit.section.shape"},
    {"edges", "edit.field.edges", R::Emission, K::Field, "edit.section.shape", nullptr, 0, Sc2Unit::Plain, false, Tube},
    {"innerRadius", "edit.field.inner_radius", R::Emission, K::Field, "edit.section.shape", nullptr, 0,
     Sc2Unit::Plain, false, [](const RE& r) { return r.crossSection == wem::Sc2RibbonType::Star; }},
    {"divisions", "edit.field.divisions", R::Emission, K::Field, "edit.section.shape"},
    {"cullMethod", "edit.field.ribbon_end", R::Emission, K::Field, "edit.section.lifetime"},
    // A spline reads its lifespan only when Time based (§13.4).
    {"lifetime", "edit.field.lifespan", R::Emission, K::Field, "edit.section.lifetime", nullptr, 0, Sc2Unit::Plain,
     false, [](const RE& r) { return r.splinePoints.empty() || r.cullMethod == wem::Sc2RibbonCull::Time; }},
    {"maxLength", "edit.field.max_length", R::Emission, K::Field, "edit.section.lifetime", nullptr, 0, Sc2Unit::Plain,
     false, [](const RE& r) { return r.cullMethod == wem::Sc2RibbonCull::Length && r.splinePoints.empty(); }},
    {"active", "edit.field.active", R::Emission, K::Field, "edit.section.lifetime"},
    {"initialYaw", "edit.field.yaw", R::Emission, K::Field, "edit.group.initial_velocity"},
    {"yaw", "edit.field.yaw", R::Emission, K::Wave, nullptr, "initialYaw"},
    {"initialPitch", "edit.field.pitch", R::Emission, K::Field, "edit.group.initial_velocity"},
    {"pitch", "edit.field.pitch", R::Emission, K::Wave, nullptr, "initialPitch"},
    {"initialSpeed", "edit.field.speed", R::Emission, K::Field, "edit.group.initial_velocity"},
    {"speed", "edit.field.speed", R::Emission, K::Wave, nullptr, "initialSpeed"},
    {"particleVelocity", "edit.field.particle_velocity", R::Emission, K::Field, "edit.group.initial_velocity"},
    // ---- Per element ----
    {"sizeAnimation", "edit.field.size", R::PerElement, K::Field, "edit.section.size"},
    {"size", "edit.field.size", R::PerElement, K::Wave, nullptr, "sizeAnimation"},
    {"sizeMidTime", "edit.field.middle_time", R::PerElement, K::Mid, "edit.section.size", "sizeAnimation", 0},
    {"sizeMidHoldTime", "edit.field.middle_hold", R::PerElement, K::Hold, "edit.section.size", "sizeMidTime", 0},
    {"sizeSmoothing", "edit.field.smoothing", R::PerElement, K::Field, "edit.section.size"},
    {"colorStart", "edit.field.stage_start", R::PerElement, K::Field, "edit.section.colour"},
    {"alpha", "edit.field.alpha", R::PerElement, K::Wave, nullptr, "colorStart"},
    {"colorMid", "edit.field.stage_middle", R::PerElement, K::Field, "edit.section.colour"},
    {"colorEnd", "edit.field.stage_end", R::PerElement, K::Field, "edit.section.colour"},
    {"colorMidTime", "edit.field.middle_time", R::PerElement, K::Mid, "edit.section.colour", "colorMid", 1},
    {"colorMidHoldTime", "edit.field.middle_hold", R::PerElement, K::Hold, "edit.section.colour", "colorMidTime", 1},
    {"alphaMidTime", "edit.field.alpha_middle_time", R::PerElement, K::Mid, "edit.section.colour", "colorMid", 2},
    {"alphaMidHoldTime", "edit.field.alpha_middle_hold", R::PerElement, K::Hold, "edit.section.colour",
     "alphaMidTime", 2},
    {"colorSmoothing", "edit.field.smoothing", R::PerElement, K::Field, "edit.section.colour"},
    {"rotationAnimation", "edit.field.twist", R::PerElement, K::Field, "edit.section.rotation"},
    {"rotationMidTime", "edit.field.middle_time", R::PerElement, K::Mid, "edit.section.rotation", "rotationAnimation",
     3},
    {"rotationMidHoldTime", "edit.field.middle_hold", R::PerElement, K::Hold, "edit.section.rotation",
     "rotationMidTime", 3},
    // ---- Misc ----
    {"flags", "edit.field.flags", R::Misc, K::Bits},
    {"additionalFlags", "edit.field.extra_flags", R::Misc, K::Bits},
    {"overlay", "edit.field.phase_shift", R::Misc},
    {"lodCut", "edit.field.lod_cut", R::Misc},
    {"lodReduce", "edit.field.lod_reduce", R::Misc},
    // ---- Physics ----
    {"mass", "edit.field.mass", R::Physics},
    {"gravity", "edit.field.gravity", R::Physics},
    {"drag", "edit.field.drag", R::Physics},
    // ---- Noise ----
    {"noiseFrequency", "edit.field.frequency", R::Noise},
    {"noiseAmplitude", "edit.field.amplitude", R::Noise},
    {"noiseCoherence", "edit.field.coherence", R::Noise},
    {"noiseEdge", "edit.field.edge", R::Noise},
    // ---- Collision ----
    {"friction", "edit.field.friction", R::Collision},
    {"bounce", "edit.field.bounce", R::Collision},
    // ---- Forcefield ----
    {"localForces", "edit.field.local_forces", R::Forcefield, K::Forces},
    {"worldForces", "edit.field.world_forces", R::Forcefield, K::Forces},
    {"worldForcesMassMultiplier", "edit.field.force_mass", R::Forcefield},
    // ---- Curve: a spline ribbon's ----
    {"splinePoints", "edit.field.spline_points", R::Curve, K::List, nullptr, nullptr, 0, Sc2Unit::Plain, false,
     [](const RE& r) { return !r.splinePoints.empty(); }},
    // ---- Advanced: what a ribbon never reads (SC2_RIBBON_RE.md §1.1) ----
    {"initialSpeedRandom", "edit.field.speed_random", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, true},
    {"initialHorizontal", "edit.field.spread_horizontal", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Degrees,
     true},
    {"initialVertical", "edit.field.spread_vertical", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Degrees,
     true},
    {"lifetimeRandom", "edit.field.lifespan_random", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, true},
    {"killRadius", "edit.field.kill_radius", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, true},
    {"massRandom", "edit.field.mass_random", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, true},
    {"massSizeMultiplier", "edit.field.mass_size", R::Advanced, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, true},
    {"localForcesFallback", "edit.field.local_forces_fallback", R::Advanced, K::Derived},
    {"worldForcesFallback", "edit.field.world_forces_fallback", R::Advanced, K::Derived},
    {"indexPlusLength", "edit.field.index_plus_length", R::Advanced},
    {"gravityX", "edit.field.gravity_x", R::Advanced},
    {"gravityY", "edit.field.gravity_y", R::Advanced},
    {"deprecatedUnknown", "edit.field.legacy_value", R::Advanced, K::Retired},
};

/// The end point, its yaw and pitch: drawn with the end's speed in the
/// form's End point section (`SplineEnd`), not again in the record.
bool InEndPoint(const SP&) {
    return false;
}

constexpr Sc2FormRow<SP> kSplineRows[] = {
    {"node", "edit.field.spline_bone", R::Curve, K::Link, nullptr, nullptr, 0, Sc2Unit::Plain, false, InEndPoint},
    {"emissionOffset", "edit.field.emission_offset", R::Curve},
    {"emissionVector", "edit.field.emission_vector", R::Curve},
    {"endTangent", "edit.field.end_tangent", R::Curve},
    {"endOffset", "edit.field.end_offset", R::Curve},
    {"velocityBaseFactor", "edit.field.velocity_base", R::Curve},
    // The end's speed wave slides C2, as the end factor does (RIBBON_RE §3.4).
    {"velocityVariation", "edit.field.velocity", R::Curve, K::Wave, nullptr, "velocityEndFactor"},
    {"velocityEndFactor", "edit.field.velocity_end", R::Curve},
    {"yaw", "edit.field.point_yaw", R::Curve, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, false, InEndPoint},
    {"yawVariation", "edit.field.point_yaw", R::Curve, K::Wave, nullptr, "yaw"},
    {"pitch", "edit.field.point_pitch", R::Curve, K::Field, nullptr, nullptr, 0, Sc2Unit::Plain, false, InEndPoint},
    {"pitchVariation", "edit.field.point_pitch", R::Curve, K::Wave, nullptr, "pitch"},
    // The export derives both from the tangents, as the Art Tools do.
    {"emissionVectorNormFactor", "edit.field.vector_norm", R::Advanced, K::Derived},
    {"velocityNormFactor", "edit.field.velocity_norm", R::Advanced, K::Derived},
    {"velocity", "edit.field.legacy_value", R::Advanced, K::Retired},
    {"reserved", "edit.field.legacy_value", R::Advanced, K::Retired},
};

constexpr const char* kRolloutKeys[] = {
    "edit.field.material",     "edit.section.emission",      "edit.rollout.per_element", "edit.rollout.misc",
    "edit.rollout.physics",    "edit.section.noise",         "edit.section.collision",   "edit.rollout.forcefield",
    "edit.rollout.screen_space", "edit.rollout.curve",       "edit.field.advanced",
};
static_assert(std::size(kRolloutKeys) == static_cast<usize>(Sc2Rollout::Count));

} // namespace

std::span<const Sc2WaveTarget<PE>> Sc2ParticleWaveTargets() {
    return kParticleWaves;
}

std::span<const Sc2WaveTarget<RE>> Sc2RibbonWaveTargets() {
    return kRibbonWaves;
}

std::span<const Sc2FormRow<PE>> Sc2ParticleRows() {
    return kParticleRows;
}

std::span<const Sc2FormRow<RE>> Sc2RibbonRows() {
    return kRibbonRows;
}

std::span<const Sc2FormRow<SP>> Sc2SplinePointRows() {
    return kSplineRows;
}

bool Sc2SplineUnread(std::string_view field) {
    return field == "rotationAnimation" || field == "rotationMidTime" || field == "rotationMidHoldTime" ||
           field == "drag" || field == "active" || field == "particleVelocity";
}

const char* Sc2RolloutKey(Sc2Rollout rollout) {
    const usize at = static_cast<usize>(rollout);
    return at < std::size(kRolloutKeys) ? kRolloutKeys[at] : "";
}

} // namespace whiteout::flakes::edit

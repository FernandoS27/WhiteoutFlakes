#include "edit/effect_spawn_preview.h"

#include "edit/effect_gizmo_math.h"
#include "renderer/particle/sc2/sc2_kernels_spawn.h"
#include "renderer/sc2/sc2_rng.h"

#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

/// The chance a try on @p t is kept: its red at a uniform point, made a byte as
/// the runtime truncates it, against a draw in [0, 256): (byte + 1) / 256.
/// Integrated over the triangle cut into equal small ones, which a straight
/// red needs none of.
f32 KeptOn(const SpawnTriangle& t) {
    if (t.red[0] == t.red[1] && t.red[1] == t.red[2])
        return (static_cast<f32>(t.red[0]) + 1.0f) / 256.0f;
    constexpr int kSteps = 64;
    f64 sum = 0.0;
    u32 count = 0;
    // Each small triangle's centroid, in the weights of corners 0 and 1.
    const auto at = [&](f64 a, f64 b) {
        const f64 mask = (1.0 - a - b) * t.red[2] + b * t.red[1] + a * t.red[0];
        sum += (std::floor(mask) + 1.0) / 256.0;
        ++count;
    };
    for (int i = 0; i < kSteps; ++i)
        for (int j = 0; i + j < kSteps; ++j) {
            at((i + 1.0 / 3.0) / kSteps, (j + 1.0 / 3.0) / kSteps);
            if (i + j + 1 < kSteps)
                at((i + 2.0 / 3.0) / kSteps, (j + 2.0 / 3.0) / kSteps);
        }
    return static_cast<f32>(sum / count);
}

f32 AreaOf(const SpawnTriangle& t) {
    const Vector3f e1 = t.p[1] - t.p[0], e2 = t.p[2] - t.p[0];
    const Vector3f n{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
    return 0.5f * n.length();
}

} // namespace

SpawnDensity SpawnDensityOf(std::span<const SpawnTriangle> triangles) {
    SpawnDensity out;
    const usize n = triangles.size();
    if (n == 0)
        return out;
    std::vector<f32> kept(n);
    f64 mean = 0.0;
    for (usize i = 0; i < n; ++i) {
        kept[i] = KeptOn(triangles[i]);
        mean += kept[i];
    }
    mean /= static_cast<f64>(n);
    // Up to 31 tries each kept with chance a_i of a triangle by index, then
    // the 32nd taken: P_i = a_i/n · (1 − (1 − Ā)^31)/Ā + (1 − Ā)^31/n.
    const f64 missAll = std::pow(1.0 - mean, 31.0);
    const f64 keptAny = mean > 0.0 ? (1.0 - missAll) / mean : 31.0;
    f64 totalArea = 0.0;
    for (const SpawnTriangle& t : triangles)
        totalArea += AreaOf(t);
    out.share.resize(n);
    out.density.resize(n);
    for (usize i = 0; i < n; ++i) {
        out.share[i] = static_cast<f32>((kept[i] * keptAny + missAll) / static_cast<f64>(n));
        const f32 area = AreaOf(triangles[i]);
        out.density[i] = area > 0.0f ? static_cast<f32>(out.share[i] * totalArea / area) : 0.0f;
        if (out.density[i] > out.densest) {
            out.densest = out.density[i];
            out.densestTriangle = static_cast<u32>(i);
        }
    }
    return out;
}

std::vector<SpawnSample> SpawnSamplesOf(const wem::Sc2ParticleEmitterPayload& p, std::span<const SpawnTriangle> mesh,
                                        u32 count) {
    namespace sc2 = renderer::particle::sc2;
    const bool isMesh = p.emitterShape == wem::Sc2EmitterShape::Mesh;
    if (count == 0)
        count = isMesh ? kMeshSpawnSamples : kSpawnSamples;
    sc2::InitInputs in;
    std::vector<Vector3f> spline;
    for (const wem::Sc2Property<Vector3f>& point : p.splinePoints)
        spline.push_back(point.initValue);
    in.shape.shape = static_cast<sc2::SpawnShape>(p.emitterShape);
    in.shape.cutout = (p.flags & kSc2ShapeCutout) != 0;
    in.shape.shapeOuter = p.shapeOuter.initValue;
    in.shape.shapeInner = p.shapeInner.initValue;
    in.shape.outerRadius = p.outerRadius.initValue;
    in.shape.innerRadius = p.innerRadius.initValue;
    in.shape.spline = spline;
    in.shape.splineLowerBound = p.lowerBound.initValue;
    in.shape.splineUpperBound = p.upperBound.initValue;
    // A mesh as one region of its own: a triangle a run of three vertices.
    std::vector<sc2::MeshTriangle> triangles;
    std::vector<u32> faces;
    std::vector<u8> red;
    const sc2::MeshRegionBase region{};
    sc2::MeshSurfaceInputs surface;
    if (isMesh) {
        for (u32 t = 0; t < mesh.size(); ++t) {
            triangles.push_back({3 * t, 0});
            for (u32 c = 0; c < 3; ++c) {
                faces.push_back(3 * t + c);
                red.push_back(mesh[t].red[c]);
            }
        }
        surface.triangles = triangles;
        surface.faces = faces;
        surface.regions = {&region, 1};
        surface.colorR = red;
        surface.ctx = const_cast<SpawnTriangle*>(mesh.data());
        surface.position = [](void* ctx, u32 vertex) {
            return static_cast<const SpawnTriangle*>(ctx)[vertex / 3].p[vertex % 3];
        };
        in.shape.mesh = &surface;
    }
    in.velocity.velocityType = static_cast<u32>(p.velocityType);
    in.velocity.spawnYaw = p.initialYaw.initValue;
    in.velocity.spawnPitch = p.initialPitch.initValue;
    in.velocity.spawnHorizontal = p.initialHorizontal.initValue;
    in.velocity.spawnVertical = p.initialVertical.initValue;
    in.velocity.speed = p.initialSpeed.initValue;
    in.velocity.speedRandom = p.initialSpeedRandom.initValue;
    in.velocity.speedIsEndpoint = (p.additionalFlags & kSc2SpeedRandomize) != 0;
    in.velocity.flattenXY = (p.rotationFlags & kSc2FlattenXY) != 0;
    in.parFlags = p.flags;
    // The local path: the samplers' own frame, which is the emitter's.
    in.additionalFlags = p.additionalFlags & ~kSc2WorldSpace;
    in.rotationFlags = p.rotationFlags;
    in.mass = p.mass;
    in.massRandom = p.massRandom;
    in.lifetime = p.lifetime.initValue;
    in.lifetimeRandom = p.lifetimeRandom.initValue;
    std::vector<sc2::SpawnedElement> spawned(count);
    sc2::InitState state;
    renderer::sc2::Rng rng(0x5EED5u, 0u);
    sc2::InitSpawned(rng, in, {}, state, spawned);
    std::vector<SpawnSample> out;
    out.reserve(count);
    for (const sc2::SpawnedElement& e : spawned)
        out.push_back({e.position, e.velocity, e.deathTime - e.birthTime, e.invMass != 0.0f ? 1.0f / e.invMass : 0.0f});
    return out;
}

} // namespace whiteout::flakes::edit

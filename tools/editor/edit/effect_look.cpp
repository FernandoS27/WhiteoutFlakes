#include "edit/effect_look.h"

#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/particle/sc2/sc2_kernels_model.h"
#include "renderer/particle/sc2/sc2_kernels_spawn.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_rng.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

namespace sc2 = ::whiteout::flakes::renderer::particle::sc2;

constexpr u32 kModelParticles = 0x400000u;
constexpr u32 kClampTailLength = 0x40000u;
constexpr u32 kFixTailLength = 0x100000u;
constexpr u32 kRelativeRotation = 0x2u;

/// A record colour (RGBA over 255) as the samplers take it: alpha high, BGRA.
u32 Packed(const Vector4f& c) {
    const auto byte = [](f32 v) { return static_cast<u32>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (byte(c.w) << 24) | (byte(c.x) << 16) | (byte(c.y) << 8) | byte(c.z);
}

/// The emitter's matrix in SC2 units, as the tick hands it over (`FromHostSpace`).
Matrix44f InSc2Units(const Matrix44f& m, f32 host) {
    Matrix44f out = m;
    for (usize r = 0; r < 4; ++r)
        for (usize c = 0; c < 3; ++c)
            out.data[r][c] = m.data[r][c] / host;
    return out;
}

f32 Mid(f32 t) {
    return std::min(t, renderer::sc2::kMidTimeCeil);
}

/// The element `InitSpawned` makes of @p p at a fixed seed with its randoms
/// off: the size, colour and rotation lanes the build reads, a Bezier
/// channel's keys converted first as `ConvertBezierKeys` does, against the
/// size's mid time for all three. @p randomEnds: the random keys instead.
sc2::SpawnedElement ElementOf(const wem::Sc2ParticleEmitterPayload& p, bool randomEnds = false) {
    constexpr u32 kBezier = 2;
    const f32 bezierMid = Mid(p.sizeMidTime);
    const auto converted = [&](Vector3f keys, wem::Sc2Smoothing mode) {
        if (static_cast<u32>(mode) == kBezier) {
            f32 k[3] = {keys.x, keys.y, keys.z};
            renderer::sc2::ConvertColorNode(k, bezierMid);
            keys.y = k[1];
        }
        return keys;
    };
    sc2::InitInputs in;
    in.color.keys = randomEnds ? std::array<u32, 3>{Packed(p.colorStartRandom.initValue), Packed(p.colorMidRandom.initValue),
                                                    Packed(p.colorEndRandom.initValue)}
                               : std::array<u32, 3>{Packed(p.colorStart.initValue), Packed(p.colorMid.initValue),
                                                    Packed(p.colorEnd.initValue)};
    if (static_cast<u32>(p.colorSmoothing) == kBezier)
        in.color.keys[1] = renderer::sc2::ConvertColorNode3(in.color.keys[0], in.color.keys[1], in.color.keys[2], bezierMid);
    in.color.colorMidTime = Mid(p.colorMidTime);
    in.color.alphaMidTime = Mid(p.alphaMidTime);
    const Vector3f size =
        converted(randomEnds ? p.sizeRandomAnimation.initValue : p.sizeAnimation.initValue, p.sizeSmoothing);
    in.size.keys = {size.x, size.y, size.z};
    in.size.instanceType = static_cast<u32>(p.instanceType);
    in.size.instanceDistance = p.instanceDistance;
    const Vector3f turn =
        converted(randomEnds ? p.rotationRandomAnimation.initValue : p.rotationAnimation.initValue, p.rotationSmoothing);
    in.rotation.keys = {turn.x, turn.y, turn.z};
    in.rotation.relative = (p.rotationFlags & kRelativeRotation) != 0;
    in.rotation.rotationMidTime = Mid(p.rotationMidTime);
    in.parFlags = p.flags;
    in.additionalFlags = p.additionalFlags & ~kSc2WorldSpace;
    in.rotationFlags = p.rotationFlags;
    in.instanceType = static_cast<u32>(p.instanceType);
    in.mass = p.mass;
    in.lifetime = p.lifetime.initValue;
    std::array<sc2::SpawnedElement, 1> out{};
    sc2::InitState state;
    renderer::sc2::Rng rng(0x5EED5u, 0u);
    sc2::InitSpawned(rng, in, {}, state, out);
    return out[0];
}

Vector3f ByRows(const Vector3f& v, const Matrix44f& m) {
    return Vector3f{m.data[0][0], m.data[0][1], m.data[0][2]} * v.x +
           Vector3f{m.data[1][0], m.data[1][1], m.data[1][2]} * v.y +
           Vector3f{m.data[2][0], m.data[2][1], m.data[2][2]} * v.z;
}

} // namespace

std::array<Sc2LookSample, 3> Sc2LookSamples(const wem::Sc2ParticleEmitterPayload& p, const Sc2LookView& view) {
    std::array<Sc2LookSample, 3> out{};
    const f32 host = view.hostUnit > 0.0f ? view.hostUnit : 1.0f;
    const bool world = (p.additionalFlags & kSc2WorldSpace) != 0;
    const Matrix44f sim = InSc2Units(view.frame, host);
    const Matrix44f toLocal = Matrix44f::inverse(sim);
    const f32 life = std::max(view.flight.lifetime, 1e-4f);
    const f32 mid = Mid(p.sizeMidTime);
    const u32 type = static_cast<u32>(p.instanceType);

    sc2::QuadFlags flags;
    flags.instanceType = type;
    flags.sizeInterp = static_cast<i32>(p.sizeSmoothing);
    flags.colorInterp = static_cast<i32>(p.colorSmoothing);
    flags.rotationInterp = static_cast<i32>(p.rotationSmoothing);
    flags.localSpace = !world;
    flags.fixedTailLength = (p.flags & kFixTailLength) != 0;
    flags.clampedTailLength = (p.flags & kClampTailLength) != 0 && type != static_cast<u32>(sc2::InstanceType::Pinned);
    sc2::BatchDesc batch;
    batch.sizeMidTime = mid;
    batch.colorMidTime = Mid(p.colorMidTime);
    batch.alphaMidTime = Mid(p.alphaMidTime);
    batch.rotationMidTime = Mid(p.rotationMidTime);
    batch.sizeMidHoldTime = p.sizeMidHoldTime;
    batch.colorMidHoldTime = p.colorMidHoldTime;
    batch.alphaMidHoldTime = p.alphaMidHoldTime;
    batch.rotationMidHoldTime = p.rotationMidHoldTime;
    batch.worldSpace = world;
    // The eye into SC2 units; the directions carry no scale.
    sc2::QuadCamera camera = sc2::CameraFromView(view.worldToView);
    camera.eye = camera.eye * (1.0f / host);

    const sc2::SpawnedElement base = ElementOf(p);
    // Where the element stands, in the space it lives in: the world's in SC2
    // units, or the emitter's own for a local system.
    const auto inElementSpace = [&](const Vector3f& render) {
        const Vector3f s = render * (1.0f / host);
        return world ? s : transform_point(s, toLocal);
    };
    const auto directionInElementSpace = [&](const Vector3f& render) {
        const Vector3f s = render * (1.0f / host);
        return world ? s : ByRows(s, toLocal);
    };
    const Vector3f born = inElementSpace(Sc2FlightAt(view.basis, view.flight, 0.0f));
    const f32 ages[3] = {0.0f, mid, 1.0f};
    for (usize k = 0; k < 3; ++k) {
        Sc2LookSample& sample = out[k];
        sample.age = ages[k];
        sample.time = ages[k] * life;
        const Sc2FlightState at = Sc2FlightStateAt(view.basis, view.flight, sample.time);
        sc2::SpawnedElement e = base;
        e.position = inElementSpace(at.position);
        e.velocity = directionInElementSpace(at.velocity);
        e.spawnOrigin = born;
        e.birthTime = 0.0f;
        e.deathTime = life;

        sc2::CpuVertexInputs cv;
        cv.instanceType = type;
        cv.tailLength = p.tailLength;
        cv.instanceAngle = p.instanceAngle;
        cv.drag = p.drag;
        cv.gravity = p.gravity;
        cv.sizeMidTime = mid;
        cv.parFlags = p.flags;
        cv.emitterTime = sample.time;
        sc2::GpuVertex cache{};
        sc2::CpuVertexBody(cv, e, cache);

        sc2::QuadBatch row;
        sc2::BatchFrame frame;
        frame.world = sc2::Mat16(sim);
        frame.emitterTime = sample.time;
        sc2::WriteQuadBatch(row, batch, frame);
        const sc2::QuadInput input = sc2::QuadInputFrom(cache);
        const sc2::ResolvedElement resolved = sc2::Sc2ResolveElement(input, row, flags);
        const sc2::QuadResult quad = sc2::ExpandQuad(input, row, camera, flags);
        sample.centre = resolved.position * host;
        sample.size = resolved.size * host;
        sample.angle = resolved.angle;
        sample.colour = {resolved.color[0], resolved.color[1], resolved.color[2], resolved.color[3]};
        for (usize c = 0; c < 4; ++c)
            sample.corners[c] = quad.corner[c].position * host;
        if (p.flags & kModelParticles) {
            Sc2ModelState state;
            state.position = e.position;
            state.velocity = e.velocity;
            state.orientVec = e.orientVec;
            state.spawnOrigin = e.spawnOrigin;
            state.deathTime = life;
            state.emitterTime = sample.time;
            sample.model = Sc2ModelPlacement(p, view.frame, host, state);
        }
    }
    return out;
}

Sc2ElementKeys Sc2ElementKeysOf(const wem::Sc2ParticleEmitterPayload& p, bool randomEnds) {
    const sc2::SpawnedElement e = ElementOf(p, randomEnds);
    const sc2::QuadInput lanes = sc2::QuadInputFrom(sc2::VertexBody({}, e));
    Sc2ElementKeys out;
    const Vector3f& size = randomEnds ? p.sizeRandomAnimation.initValue : p.sizeAnimation.initValue;
    const Vector3f& turn = randomEnds ? p.rotationRandomAnimation.initValue : p.rotationAnimation.initValue;
    for (usize k = 0; k < 3; ++k) {
        out.halfSize[k] = lanes.size[k] * renderer::sc2::kInvSizeQuant;
        out.turn[k] = lanes.rotation[k] * renderer::sc2::kInvRotationQuant;
        out.colour[k] = {lanes.color[k][0], lanes.color[k][1], lanes.color[k][2], lanes.color[k][3]};
        // Past what a signed 16-bit lane holds, the stored value wraps.
        out.sizeWraps = out.sizeWraps || std::abs(0.5f * (&size.x)[k]) * renderer::sc2::kSizeQuant >= 32768.0f;
        out.turnWraps = out.turnWraps || std::abs((&turn.x)[k]) * renderer::sc2::kRotationQuant >= 32768.0f;
    }
    return out;
}

Matrix44f Sc2ModelPlacement(const wem::Sc2ParticleEmitterPayload& p, const Matrix44f& frame, f32 hostUnit,
                            const Sc2ModelState& state) {
    const f32 host = hostUnit > 0.0f ? hostUnit : 1.0f;
    const sc2::SpawnedElement element = ElementOf(p);
    sc2::ModelPoseInputs in;
    in.position = state.position;
    in.velocity = state.velocity;
    in.orientVec = state.orientVec;
    in.spawnOrigin = state.spawnOrigin;
    in.randomDirection = state.spinAxis;
    in.birthTime = state.birthTime;
    in.deathTime = state.deathTime;
    for (usize k = 0; k < 3; ++k) {
        in.elementSize[k] = element.size[k];
        in.elementRotation[k] = element.rotation[k];
        in.elementColors[k] = element.colorNodes[k];
    }
    in.world = sc2::Mat16(InSc2Units(frame, host));
    in.emitterTime = state.emitterTime;
    const Vector3f& size = p.sizeAnimation.initValue;
    const Vector3f& turn = p.rotationAnimation.initValue;
    in.sizeKeys = {size.x, size.y, size.z};
    in.rotationKeys = {turn.x, turn.y, turn.z};
    in.colorKeys = {Packed(p.colorStart.initValue), Packed(p.colorMid.initValue), Packed(p.colorEnd.initValue)};
    in.parFlags = p.flags;
    in.additionalFlags = p.additionalFlags;
    in.rotationFlags = p.rotationFlags;
    in.instanceType = static_cast<u32>(p.instanceType);
    in.sizeSmoothing = static_cast<u32>(p.sizeSmoothing);
    in.colorSmoothing = static_cast<u32>(p.colorSmoothing);
    in.rotationSmoothing = static_cast<u32>(p.rotationSmoothing);
    namespace mid = renderer::sc2::MidChannel;
    in.midTime[mid::Size] = Mid(p.sizeMidTime);
    in.midTime[mid::Color] = Mid(p.colorMidTime);
    in.midTime[mid::Alpha] = Mid(p.alphaMidTime);
    in.midTime[mid::Rotation] = Mid(p.rotationMidTime);
    in.midHold[mid::Size] = p.sizeMidHoldTime;
    in.midHold[mid::Color] = p.colorMidHoldTime;
    in.midHold[mid::Alpha] = p.alphaMidHoldTime;
    in.midHold[mid::Rotation] = p.rotationMidHoldTime;
    in.instanceAngle = p.instanceAngle;
    in.tailLength = p.tailLength;
    // The raw bits: a -0.0 counts, as the runtime reads the word.
    in.legacyOrient = std::bit_cast<u32>(p.modelOrientation) != 0u;
    in.orientVariant = p.modelOrientationVariant;
    // The runtime's camera rows are its defaults: nothing in the viewer sets them.
    sc2::ModelPose pose = sc2::ModelParticlePose(in);
    pose.position = pose.position * host;
    return sc2::ModelPoseMatrix(pose);
}

} // namespace whiteout::flakes::edit

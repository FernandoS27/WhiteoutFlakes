// The base record of a layer: its rate, life, shape, launch, forces, noise and
// mass, each as StarCraft II's law (D§8, D§9).

#include "layer_draft.h"

#include "euler_step.h"
#include "mass_fit.h"
#include "noise_fit.h"
#include "shape_fit.h"
#include "velocity_fit.h"

#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element.h"

#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

namespace {

/// A fit's KS distance over this is said in the ledger.
constexpr f64 kKsSaid = 1e-3;
/// A cone's spread over this, radians, is one.
constexpr f64 kSpread = 1e-3;
/// An acceleration sideways over this of the one down, or of 1, is one, which
/// no record carries.
constexpr f64 kSideways = 1e-6;
/// The hit that kills where H11 applies: the second.
constexpr u32 kSecondHit = 2;
/// The lives a noise is fitted over where none was sampled: this many, evenly
/// from the shortest to the longest.
constexpr int kNoiseLives = 8;
/// Rule A's τ (D§20.1).
constexpr f64 kTau = 0.1;

} // namespace

bool PlanEmitter(LayerDraft& d) {
    const FitOptions& options = d.fx.options;
    const corn_read::Layer& layer = d.layer;
    const Ledger& ledger = d.ledger;
    const corn_dag::LayerReading& reading = d.reading;
    const SpawnReading& spawn = d.births.spawn;
    const bool persist = d.lives.persist;
    const u32 kept = d.lives.kept;
    const f64 lifeLo = d.lives.lifeLo;
    const f64 lifeHi = d.lives.lifeHi;
    const corn_dag::MotionReading::Drift& drift = d.reading.motion.drift;
    const bool worldAxes = d.frame.worldAxes;
    const corn_dag::MotionReading& motion = d.frame.motion;
    std::vector<Spin>& spins = d.emitter.spins;
    ShapePlan& shape = d.emitter.shape;
    std::vector<std::array<f64, 3>>& masses = d.emitter.masses;
    NoisePlan& noise = d.emitter.noise;
    cross::Sc2ParticleSpec& spec = d.base;
    m3::ParticleEmitter& record = spec.record;
    record = cross::Sc2RestParticle();

    // Spawn: the rate; each record's squirts and keys are its own
    // (`KeyBirths`, in `EmitRecords`). A kept layer asks for a birth per
    // frame for each slot (`kRefill`).
    record.emissionRate.initValue = static_cast<f32>(persist ? kRefill * kept : spawn.rate);

    // Lifetime: a uniform range is exact (D§8.1).
    record.lifetime.initValue = static_cast<f32>(lifeLo);
    record.lifetimeRandom.initValue = static_cast<f32>(lifeHi);
    if (lifeHi > lifeLo)
        record.additionalFlags |= m3::ParticleAdditionalFlag::LifespanRandomize;
    record.maxParticles = persist
                              ? kept
                              : static_cast<u32>(std::ceil(spawn.rate * (lifeHi + kPoolSlack))) +
                                    kPoolSpare + spawn.burst;

    // Space: a particle that reads the emitter every step follows it.
    if (!motion.followsEmitter)
        record.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;

    // Shape and velocity: StarCraft II's laws, held to Rule B for the
    // particles one clip play shows.
    f64 longest = 0.0;
    for (const ClipPlay& play : options.clips)
        longest = std::max<f64>(longest, play.seconds);
    const f64 seen =
        persist ? std::max<f64>(1.0, kept) : std::max(1.0, spawn.rate * longest + spawn.burst);
    // An orbit about the emitter's z (F8, D§12.2): records on bones
    // spinning at its speeds, as few as keep each particle within a
    // twelfth of a turn of its own; their births round the ring the
    // spinning bones turn them through.
    const bool orbits = !motion.orbits.empty();
    const corn_dag::MotionReading ringed = orbits ? RoundTheRing(motion) : motion;
    if (orbits) {
        spins = OrbitSpins(motion, lifeHi);
        f64 lo = kHuge, hi = -kHuge, worstDrift = 0.0;
        std::string speeds;
        for (const f64 turn : motion.orbits) {
            lo = std::min(lo, std::abs(turn));
            hi = std::max(hi, std::abs(turn));
        }
        for (const Spin& spin : spins) {
            char text[24];
            std::snprintf(text, sizeof text, "%s%.0f", speeds.empty() ? "" : ", ",
                          spin.speed / kDegToRad);
            speeds += text;
            worstDrift = std::max(worstDrift, spin.drift);
        }
        char line[320];
        std::snprintf(line, sizeof line,
                      "motion: turns about the emitter's z at %.0f to %.0f degrees a second: on "
                      "%zu bone(s) spinning at %s degrees a second (D§12.2), each particle "
                      "within %.0f degrees of its own over its life",
                      lo / kDegToRad, hi / kDegToRad, spins.size(), speeds.c_str(),
                      worstDrift / kDegToRad);
        ledger(line);
        std::snprintf(line, sizeof line,
                      "shape: born round the ring its bones spin, where the source's begin "
                      "within %.0f degrees",
                      BirthArc(motion) / kDegToRad);
        ledger(line);
    }
    shape = orbits ? RingOfBirths(ringed, seen) : FitShape(layer, motion, seen);
    if (!shape.why.empty()) {
        // No law of StarCraft II's: the box the births fill (P1.16).
        ShapePlan box = BoxOfBirths(motion);
        if (!box.why.empty()) {
            ledger("shape: " + shape.why + ": not carried");
            return false;
        }
        ledger("shape: " + shape.why + ": the box its births fill, KS " + std::to_string(box.ks));
        box.ks = 0.0;
        shape = std::move(box);
    }
    if (shape.ks > 0.0)
        ledger("shape: " + std::to_string(shape.shells.size()) + " record(s): KS " +
               std::to_string(shape.ks));
    const VelocityPlan velocity = FitVelocity(ringed, shape, seen);
    if (!velocity.why.empty()) {
        ledger("velocity: " + velocity.why + ": not carried");
        return false;
    }
    if (!velocity.miss.empty())
        ledger("velocity: " + velocity.miss + ": carried");
    else if (velocity.ks > kKsSaid)
        ledger("velocity: " + velocity.law + ": KS " + std::to_string(velocity.ks));
    // A turn its spawner hands (often its own direction of travel) has no
    // record of its own: the birth as an unturned spawner gives it.
    if (reading.motion.handedTurns && motion.seeded > 0)
        ledger("velocity: turned by an orientation its spawner hands: carried unturned, as "
               "a spawner at rest hands it");
    spec.worldAxes = worldAxes;
    // Under the world's axes, a birth velocity that turns with the host
    // turns by its cone's yaw and pitch, keyed per clip (the lib's).
    if (worldAxes && reading.motion.velocityFrame == corn_dag::FrameUse::Turns &&
        velocity.type == 0) {
        spec.coneTurns = true;
        ledger(std::string("velocity: turns with the host: the cone's yaw and pitch keyed "
                           "per clip") +
               (velocity.horizontal > kSpread || velocity.vertical > kSpread
                    ? "; its spread does not roll with it"
                    : ""));
    }
    record.velocityType = velocity.type;
    record.initialYaw.initValue = static_cast<f32>(velocity.yaw);
    record.initialPitch.initValue = static_cast<f32>(velocity.pitch);
    record.initialHorizontal.initValue = static_cast<f32>(velocity.horizontal);
    record.initialVertical.initValue = static_cast<f32>(velocity.vertical);
    // StarCraft II's drag is never under 0.01 on the GPU: a source with
    // less loses travel it should not, which a faster launch pays back.
    const f64 launch = FloorLaunch(motion.drag, 0.5 * (lifeLo + lifeHi));
    record.initialSpeed.initValue = static_cast<f32>(velocity.lo * launch);
    record.initialSpeedRandom.initValue = static_cast<f32>(velocity.hi * launch);
    if (velocity.hi != velocity.lo)
        record.additionalFlags |= m3::ParticleAdditionalFlag::EmitSpeedRandomize;
    if (std::abs(motion.gravity[0]) + std::abs(motion.gravity[1]) >
        kSideways * (1.0 + std::abs(motion.gravity[2])))
        ledger("motion: a sideways acceleration is dropped");
    record.drag = static_cast<f32>(motion.drag);
    record.gravity = static_cast<f32>(motion.gravity[2]);
    record.mass = 1.0f;
    // Its bounce off the ground (D§9.6): StarCraft II's terrain response
    // is −bounce·v_n + friction·v_t, its `collisionDieBounce`-th hit kills.
    if (motion.collision.read) {
        record.flags |= m3::ParticleFlag::CollideTerrain;
        record.bounce = static_cast<f32>(motion.collision.restitution);
        record.friction = static_cast<f32>(motion.collision.friction);
        record.collisionDieBounce = motion.collision.dieOn;
        // H11: StarCraft II rests a bounce under √(3·dt) a second
        // (`kRestPerDt`), which is never hit again, while the source's
        // second hit comes within two frames of its first (2·e·v / g): one
        // killed by its second hit dies on its first, at the median launch
        // speed.
        if (motion.collision.dieOn == kSecondHit && motion.seeded > 0) {
            std::vector<f64> speeds;
            for (std::size_t i = 0; i < motion.seeded && i < motion.birthVelocities.size(); ++i) {
                const auto& launched = motion.birthVelocities[i];
                speeds.push_back(std::sqrt(launched[0] * launched[0] + launched[1] * launched[1] +
                                           launched[2] * launched[2]));
            }
            std::nth_element(speeds.begin(), speeds.begin() + speeds.size() / 2, speeds.end());
            const f64 kRestSpeed = std::sqrt(3.0 / kFramesPerSecond);
            if (!speeds.empty() &&
                motion.collision.restitution * speeds[speeds.size() / 2] < kRestSpeed) {
                record.collisionDieBounce = 1;
                ledger("motion: killed by its second hit, on its first: StarCraft II rests the "
                       "bounce between them (H11)");
            }
        }
    }
    // Its turbulence as StarCraft II's noise (P2.7, D§9.5): an offset, so
    // the field's coherence between neighbours is lost.
    if (!drift.rms.empty()) {
        std::vector<f64> lives = reading.lifetime.draws;
        for (int k = 0; lives.empty() && k < kNoiseLives; ++k)
            lives.push_back(lifeLo + (lifeHi - lifeLo) * k / static_cast<f64>(kNoiseLives - 1));
        noise = FitNoise(drift, lives);
        char line[200];
        if (!noise.fit.on || noise.amplitude < renderer::sc2::kGpuMotionGate) {
            f64 most = 0.0;
            for (const f64 rms : drift.rms)
                most = std::max(most, rms);
            std::snprintf(line, sizeof(line),
                          "motion: its turbulence drifts it %.4f at most, under StarCraft "
                          "II's noise: dropped",
                          most);
            noise = {};
        } else {
            record.noiseAmplitude = noise.amplitude;
            record.noiseFrequency = noise.frequency;
            record.noiseCoherence = noise.coherence;
            record.noiseEdge = noise.edge;
            std::snprintf(line, sizeof(line),
                          "motion: its turbulence as noise, its drift off by %.2f of its "
                          "peak%s; lost: the field's coherence (D§9.5)",
                          noise.fit.error, noise.fit.error > kTau ? " (no fit within Rule A)" : "");
        }
        ledger(line);
    }
    record.flags |= m3::ParticleFlag::MultiplyGravityByMass;
    if (!motion.drags.empty()) {
        const MassPlan mass = FitMass(motion, seen, 0.5 * (lifeLo + lifeHi));
        if (!mass.why.empty()) {
            ledger("motion: " + mass.why + ": not carried");
            return false;
        }
        if (!mass.miss.empty())
            ledger("motion: " + mass.miss + ": carried");
        else if (mass.ks > kKsSaid)
            ledger("motion: a random mass in " + std::to_string(mass.pieces.size()) +
                   " piece(s): KS " + std::to_string(mass.ks));
        record.drag = static_cast<f32>(mass.drag);
        record.gravity = static_cast<f32>(mass.gravity);
        record.additionalFlags |= m3::ParticleAdditionalFlag::MassRandomize;
        masses = mass.pieces;
    }
    return true;
}

} // namespace whiteout::flakes::corn_fit

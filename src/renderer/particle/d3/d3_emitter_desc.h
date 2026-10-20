#pragma once

// ============================================================================
// D3EmitterDesc — one `.prt` in the form the simulation reads: the immutable
// half, shared by every actor spawned from the model. A separate type because D3
// shares none of `EmitterDesc`'s subjects. See D3_PARTICLE_DESIGN.md §12.1, §30.7.
// ============================================================================

#include "renderer/particle/d3/d3_channels.h"
#include "renderer/particle/d3/d3_particle_material.h"
#include "renderer/particle/d3/d3_path.h"
#include "renderer/particle/output/particle_material.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <vector>

namespace whiteout::flakes::renderer::particle::d3 {

/// The `.prt`'s own trigger messages (`ParticleSystem_FireTriggeredEvents`
/// S:0x71000BD510); D3_RENDER_AUDIT re_round2 §1 has who fires each.
inline constexpr i32 kPrtMsgSpawned = 3000;
inline constexpr i32 kPrtMsgReleased = 3001;
inline constexpr i32 kPrtMsgStopping = 3002;
inline constexpr i32 kPrtMsgParticleBorn = 3500;
inline constexpr i32 kPrtMsgParticleDied = 3501;

/// One of those events, effect groups expanded at load: a system to spawn, or
/// a stop of the ones an earlier spawn with the same key started.
struct PrtEvent {
    i32 message = 0;
    /// 0 follows its owner, 25 stays where it spawned; 1, 7 and 26 stop.
    i32 triggerType = 0;
    u32 key = 0;
    i32 snoParticle = -1;
    f32 delay = 0.0f;  ///< seconds
    f32 repeat = 0.0f; ///< seconds between re-fires while the owner lives; 0 fires once
    /// The spawned system's mode-1 driver t when authored; otherwise the
    /// owner's (0 for the system, a particle's step length for a particle).
    bool driverOverride = false;
    f32 driverT = 0.0f;
};

struct EmitterDesc {
    // ---- system ----
    SystemType systemType = SystemType::Standard;
    u32 prtFlags = 0; ///< `PrtFlag` bits
    PrtRenderMode renderMode = PrtRenderMode::CameraGated;

    /// Seconds, converted once from the engine's 60 fps frame counts. @ref lifetime
    /// is the emitter clock's PERIOD and, without @ref prtFlags bit 0, the expiry.
    /// @ref emissionPeriod is the post-stop wind-down a viewer never sends, so
    /// nothing reads it; the tests set it to prove that (§19.1, §30.7).
    f32 lifetime = 0.0f;
    f32 emissionPeriod = 0.0f;
    f32 preSimulate = 0.0f;

    /// `Particle.tLifetimeRandom`, an InterpolationScalar that SCALES
    /// @ref lifetime once at spawn (`ParticleSystem_Spawn` @0x71000AC670), moving
    /// expiry and emitter clock together. Only mode 10 is answerable (§4.1, §30.7).
    Driver lifetimeRandom{};

    /// Kill radius, and the normalising divisor for driver mode 3.
    f32 maxDistance = 10.0f;
    /// Camera-relative placement scale, and the divisor for driver mode 6.
    f32 cameraDistScale = 0.8f;

    // ---- the wind spring (system types 6 and 8 only) ----
    f32 swayFrequency = 1.0f;
    f32 swayDamping = 0.3f;
    f32 swayMaxOffset = 1.0f;
    f32 swayGustAmount = 1.25f;
    f32 swayBaseAmount = 0.0f;

    // ---- emitter shape ----
    Shape shape = Shape::Point;
    Path shapeExtent0;
    Path shapeExtent1;
    Path shapeExtent2;

    /// Every channel, indexed by ENGINE CHANNEL ID. Slot 0 and the gaps
    /// (4, 26, 27) stay empty and evaluate to zero, which is what an absent
    /// channel does anyway.
    std::array<Path, kChannelIdCount> channels;

    /// Derived at load exactly the way `ParticleSystem_Spawn` derives it: ask
    /// each channel whether its value range is non-trivial. Without this the
    /// step function integrates five motion models for every particle of every
    /// asset; with it the typical asset runs one.
    u32 caps = 0;
    /// Channel 23 takes one value whatever the seed and time — absent, or one
    /// node with no driver and start == end. Bit 0x200 of the constancy mask
    /// `ParticleSystem_Spawn` stores at `sys+0x27C`: a constant axis is read
    /// once at birth, a varying one every step.
    bool spinAxisConstant = true;

    /// What the draw list carries: one texture id and a blend class, filled
    /// from @ref d3mat once its layers have actor texture ids. The dialects
    /// share this struct, so it is the narrow view of the material and
    /// @ref d3mat is the whole of it.
    ParticleMaterialDesc material;
    /// The four stage binds, the pass state and the per-layer UV transforms.
    MaterialDesc d3mat;
    i32 priorityPlane = 0;

    /// The `.prt`'s own SNO id, for diagnostics and the trace.
    i32 snoId = -1;
    /// Actor spawned per particle, if any (4,796 of 21,593 files set one).
    /// Reported through `ChildModelEvent`; the host owns the spawn.
    i32 snoActor = -1;
    /// That actor's tags 65543 (scale) and 65544 (a random width added to it),
    /// which the emission multiplies into the child's size. The defaults are the
    /// tag table's own (@0x7101065730), for an actor that carries neither.
    f32 actorScale = 1.0f;
    f32 actorScaleRandom = 0.0f;

    /// The `.prt`'s own events this renderer serves — systems it spawns and
    /// stops — and `nMaxInstances`, the most of this system a scene holds at
    /// once when an event spawns it (0: no cap).
    std::vector<PrtEvent> events;
    i32 maxInstances = 0;

    /// A type-9 system's bodies: its `snoPhysics` record as
    /// `ParticleBodySolver_Step` (S:0x71001F9AF0) reads it, in `.prt` units.
    /// See D3_RENDER_AUDIT/re_round2.md §9.
    struct Body {
        bool present = false;
        u32 flags = 0;            ///< `dwFlags`: 0x2 never sleeps, 0x4 gravity, 0x100 clamp, 0x4000 random
        f32 drag = 0.0f;          ///< `flUnread2C`, applied per step
        f32 gravityOffset = 0.0f; ///< `accUnread30`, x3600, onto -43.2 on Z
        f32 accelCap = 0.0f;      ///< `accUnread34`, x3600
        f32 randomMin = 0.0f;     ///< `accUnread3C`, x3600, per axis
        f32 randomRange = 0.0f;   ///< `accUnread40`
    };
    Body body;

    /// @brief Does an emission of this system produce a whole ACTOR rather than
    ///        a particle? Types 1, 3 and 4 with an actor — the
    ///        `(type - 3) < 2 || type == 1` branch of `ParticleSystem_EmitParticle`,
    ///        which never touches the pool. See §5.6a.
    bool SpawnsChildActors() const {
        return snoActor >= 0 && EmitsActors(systemType);
    }
    /// @brief Do this system's particles come off the owning model's surface?
    ///
    /// Shapes 6, 7 and 11 — 1,454 shipped files. The host builds the surface
    /// only for an emitter that says yes here.
    bool SamplesModelSurface() const {
        return shape == Shape::MeshRandom || shape == Shape::MeshActorKind4 ||
               shape == Shape::MeshSequential;
    }

    bool Has(PrtFlag f) const {
        return d3::Has(prtFlags, f);
    }

    /// @brief `billboardParams`: `Particle_PrepareSystemDrawRecord`'s flag word
    ///        (W:0x77E552) as `Particle_DrawBatch` expands it (W:0x77C24B).
    ///        .x shades by the facing normal (prtFlags bit 1); .y orients by the
    ///        particle's own quaternion rather than the camera's (the spin
    ///        capability, or a mode outside 0, 8 and 10); .z folds the quad
    ///        onto its origin (prtFlags bit 7).
    Vector4f BillboardParams() const {
        const bool own = Cap(kCapSpin) || (renderMode != PrtRenderMode::CameraGated &&
                                           renderMode != PrtRenderMode::UnorientedAlt &&
                                           renderMode != PrtRenderMode::GroundAlt);
        return {(prtFlags & 0x2u) != 0 ? 1.0f : 0.0f, own ? 1.0f : 0.0f,
                (prtFlags & 0x80u) != 0 ? 1.0f : 0.0f, 0.0f};
    }

    const Path& Channel(i32 id) const {
        return channels[(id >= 0 && id < kChannelIdCount) ? static_cast<usize>(id) : 0];
    }
    bool Has(i32 id) const {
        return !Channel(id).nodes.empty();
    }
    bool Cap(u32 bit) const {
        return (caps & bit) != 0;
    }

    /// Recompute @ref caps from the channels. Called by the adapter once the
    /// paths are in place; separated so a hand-built desc in a test gets the
    /// same treatment as a parsed one.
    void DeriveCapabilities();
};

} // namespace whiteout::flakes::renderer::particle::d3

#pragma once

// ============================================================================
// d3::Emitter — the Diablo III particle simulation: a third dialect beside
// `Emitter2`, sharing the pool, registry, draw list and transparent sort. For an
// ordinary system motion is 100% authored channels, and `eSystemType` picks the
// whole update path; each degradation is named at its site. See
// D3_PARTICLE_DESIGN.md §12 and §30.4.
// ============================================================================

#include "renderer/particle/base/particle_constants.h"
#include "renderer/particle/base/particle_emitter.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/particle/d3/d3_emit_mesh.h"
#include "renderer/particle/d3/d3_emitter_desc.h"
#include "renderer/particle/d3/d3_particle.h"
#include "renderer/particle/d3/d3_path.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::particle::d3 {

/// What one tick of a system reads the same for every particle, built once
/// after the system clock advances — the only place it changes. The two
/// emitter-wide channels are sampled here, once, which is where
/// `ParticleSystem_TickEmitter` samples them too (ch 34 -> sys+0x134
/// @0x71000AEF48, ch 35 -> sys+0x12C @0x71000AEF64).
struct EmitterFrame {
    EvalCtx ctx;              ///< the emitter channels' context
    Vector3f sysPos{0, 0, 0}; ///< the emitter's world position
    f32 unit = 1.0f;          ///< renderer units per `.prt` unit
    f32 invUnit = 1.0f;
    f32 sizeScale = 1.0f;     ///< ch 34, 1 when absent
    f32 effectScale = 1.0f;   ///< ch 35
    bool hasEffectScale = false;
    /// The hi lanes of shape extents 0 and 1 this tick (`sys+0x150/0x154`),
    /// the particle drivers' mode 3 and 6 divisors. 0 where the path is absent.
    f32 driverExtent0 = 0.0f;
    f32 driverExtent1 = 0.0f;
};

class Emitter final : public particle::ParticleEmitter {
public:
    Emitter();

    Emitter* AsD3() override {
        return this;
    }
    const Emitter* AsD3() const override {
        return this;
    }

    /// Never null: an emitter without one reads a static default whose channels
    /// are all empty, which emits nothing rather than crashing.
    void SetD3Desc(std::shared_ptr<const EmitterDesc> desc);
    const EmitterDesc& D3Desc() const {
        return *d3desc_;
    }

    void Update(f32 elapsed, f32 emissionScaler) override;
    i32 BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const override;
    void CollectOutputEvents(std::vector<ChildModelEvent>& out) override;

    /// Seeds the system stream and the emitter-channel seed (`sys+28`) from
    /// @p seed, so two actors of one `.prt` do not emit one cloud. An emitter
    /// never seeded keeps the fixed pair below and is still reproducible.
    void SetSystemSeed(u32 seed) {
        sysRng_ = MwcRng::Seed(MixSeed(seed));
        emitterSeed_ = MixSeed(seed ^ kD3ChannelSeedSalt);
    }

    /// The desc's material and priority, in the id space its output declares:
    /// a type 1/3/4 system draws nothing of its own — every emission is a whole
    /// model — so it registers as a child-model emitter and the geometry
    /// builder is never asked for it.
    EmitterDrawHeader DrawHeader() const override;

    i32 TotalAlive() const override {
        return static_cast<i32>(pool_.AliveCount());
    }

    /// @brief Who the children belong to, and what mints their handles.
    ///
    /// Same seam ChildModelEmitter takes, and for the same reason: the emitter
    /// reports births as data and the actor layer owns the spawn. Without an
    /// allocator such a system counts its emissions and produces nothing, which
    /// is the right answer for a test that only wants the simulation.
    void SetChildOwner(u32 owner, i32 emitterId, std::function<u32()> alloc) {
        children_.Bind(owner, emitterId, std::move(alloc));
    }

    /// How many child actors this system has spawned. The engine's emit clamp
    /// counts these and not particles (`sys+408 + sys+376`), which is what makes
    /// a target count of 1 — 4,189 of 4,795 shipped files — mean "one model".
    i32 ChildCount() const {
        return static_cast<i32>(children_.LiveCount());
    }

    /// The emitter's orientation: rotates the birth velocity and the
    /// emitter-local kinematic triple (§5.1). Identity makes triple B
    /// world-space, as the engine does for an unrotated emitter. See §30.4.
    void SetEmitterOrientation(const Quaternion& q) {
        // A camera-relative system keeps the rotation it spawned with.
        if (CameraRelative() && orientationSeeded_)
            return;
        emitterQuat_ = q;
        orientationSeeded_ = true;
    }

    /// The bound spawn target the seek model converges on. Without one the
    /// model is inert, which is what the engine does when nothing is bound. No
    /// host binds one yet, so the seek arm is unreachable outside a direct
    /// call.
    void SetSeekTarget(const Vector3f& t) {
        seekTarget_ = t;
        hasSeekTarget_ = true;
    }
    void ClearSeekTarget() {
        hasSeekTarget_ = false;
    }

    /// @brief The camera's view direction (`view+0x28C`), for the modes that
    ///        face it — at draw, and at emit for a child-actor system whose
    ///        render mode 0 or 13 turns the spawned MODEL (§30.4).
    void SetCameraForward(const Vector3f& f) {
        camForward_ = f;
    }

    /// Global wind, for the two foliage system types. `phase` is a shared
    /// clock; each particle offsets it by its own random so a gust travels. No
    /// host sets it yet: the spring runs at strength 0 and only settles.
    void SetWind(const Vector2f& dir, f32 strength, f32 phase) {
        windDir_ = dir;
        windStrength_ = strength;
        windPhase_ = phase;
    }

    /// Which of the model's bones this emitter rides (-1, `Default`, is the
    /// model origin) and the hardpoint's local frame composed onto it; there
    /// are no per-frame emitter tracks. See io/d3/d3_effect_resolver.h, §30.4.
    void SetAttachBone(i32 bone) {
        attachBone_ = bone;
    }
    i32 AttachBone() const {
        return attachBone_;
    }
    void SetAttachOffset(const Matrix44f& m) {
        attachOffset_ = m;
    }
    const Matrix44f& AttachOffset() const {
        return attachOffset_;
    }

    /// @brief Trigger type 25 (`TriggerEvent_SpawnAttached`): placed at its
    ///        hardpoint when it fires, then left in the world. The placement is
    ///        held from the first one after each (re)start.
    void SetDetached(bool detached) {
        detached_ = detached;
    }
    bool HoldsPlacement() const {
        return (detached_ || externallyPlaced_) && placed_;
    }
    /// @brief Placed by its owner's events rather than by a bone (a `.prt`
    ///        event's system): held at @p m until the next call.
    void PlaceAt(const Matrix44f& m);

    /// @brief `dwPrtFlags` bit 18: stands in front of the camera, so the host
    ///        places it there rather than on its bone.
    bool CameraRelative() const {
        return d3desc_->Has(PrtFlag::CameraRelative);
    }
    /// @brief The view, for the frustum tests (`View_ClassifySphere`
    ///        S:0x710019E520), and the point the types-7/8 fade measures from:
    ///        the local player in game, the view's focus here.
    void SetView(const Matrix44f& viewProj, const Vector3f& focus) {
        viewProj_ = viewProj;
        focus_ = focus;
        hasView_ = true;
    }

    /// @brief The spawn's mode-1 driver t (`TriggerEvent_Spawn`'s
    ///        spawnDesc+92): an event's authored override, else 1 for an
    ///        actor's event and what its owner hands a `.prt` event's payload.
    void SetSpawnScalar(f32 t);

    /// @brief `ParticleSystem_RequestStop` S:0x71000B03A0: 3002 fires; types
    ///        4 to 8 release at once, a persistent system winds its channels
    ///        down over `tmEmissionPeriod` and then releases, any other runs on.
    void RequestStop();
    /// @brief `ParticleSystem_Release` S:0x71000AB074: 3001 fires, what the
    ///        system's own events started is wound down, and every particle and
    ///        child actor goes.
    void Release();
    /// Released and empty: a system its owner may drop.
    bool Finished() const;
    void NotePlaced() {
        placed_ = true;
    }

    /// @brief `tmDelayMin`, in seconds: a deferred event, whose system starts
    ///        that long after each (re)start.
    void SetStartDelay(f32 seconds) {
        startDelay_ = seconds;
        delayLeft_ = seconds;
    }
    /// Still waiting on that delay: a spawn queued, not yet made.
    bool Pending() const {
        return delayLeft_ > 0.0f;
    }

    /// Seconds since the system was spawned, and whether `tmLifetime` has run
    /// out. A finished system is released, its particles with it.
    f32 SystemAge() const {
        return systemAge_;
    }
    bool EmissionFinished() const;

    /// Per-particle state, index-parallel with the pool. Exposed for the trace
    /// harness and the tests; nothing in the render path needs it.
    const std::vector<ParticleState>& States() const {
        return states_;
    }

    /// How many particles were emitted during the last Update. The emission
    /// gate asserts on this rather than on a pool count, because a particle
    /// born and killed inside one step would otherwise be invisible.
    i32 EmittedLastUpdate() const {
        return emittedLastUpdate_;
    }

    /// Restart the system: age, accumulator, pool and the placement the next
    /// move measures from. Used when an actor re-triggers an effect rather than
    /// respawning it.
    void Restart();

    /// A scene rewind is a re-trigger, so it is the same call.
    void ResetParticles() override {
        Restart();
    }

private:
    /// Grow the pool, and the per-particle state index-parallel with it.
    void GrowPool(u32 capacity);

    /// What `ParticleSystem_TickEmitter` precomputes once per tick and
    /// `ParticleSystem_SampleEmitterShape` reads per particle.
    struct EmitContext {
        Shape shape = Shape::Point;
        /// Never written, so zero. Kept as a term of the shape sum because
        /// dropping its `0 +` can flip the sign of a zero position.
        Vector3f offset{0, 0, 0};
        /// The two LANES of each shape-extent path at the emitter's current
        /// time, as `InterpolationPath_GetScalarEndpoints` hands them over —
        /// not a min and a max over the whole curve.
        f32 ext0Lo = 0.0f, ext0Hi = 0.0f;
        f32 ext1Lo = 0.0f, ext1Hi = 0.0f;
        Vector3f boxLo{0, 0, 0};
        Vector3f boxHi{0, 0, 0};
        i32 emitCount = 0;
        i32 emitIndex = 0;
        f32 ringPhase = 0.0f;
    };

    /// One area-weighted (or, for shape 11, sequential) point on
    /// `surface_.mesh`, skinned and taken to renderer units. False leaves the caller
    /// on the point case.
    bool SampleEmitMeshPoint(bool sequential, u32 sequence, Vector3f& out);
    Vector3f SkinEmitMeshVertex(const EmitMesh& m, u32 vertex) const;

    EmitterFrame BuildEmitterFrame() const;

    EvalCtx EmitterCtx() const;
    EvalCtx ParticleCtx(const ParticleState& st, const Vector3f& pos, f32 age,
                        const EmitterFrame& f) const;
    /// The material's atlas layer, per particle. See the definitions.
    void SeedUvStates(ParticleState& st) const;
    /// @returns whether the LAST present set's once-shot flip-book reached its end.
    bool StepUvStates(ParticleState& st, f32 dt) const;

    void TickEmit(f32 dt, f32 emissionScaler, const EmitterFrame& f);
    EmitContext BuildEmitContext(const EvalCtx& ectx) const;
    Vector3f SampleShape(EmitContext& ec, const Vector3f& base);
    bool BirthParticle(f32 dt, EmitContext& ec, const EmitterFrame& f);
    /// `Particle_ComputeInitialVelocity` — channels 38/39/40, in `.prt` units
    /// per second. Draws from `sysRng_` when the cone applies, so it is taken
    /// only where the engine takes it: at the end of a type 2, 3 or 9 birth
    /// record, and again when a child actor spawns.
    Vector3f BirthVelocity(u32 seed, const EvalCtx& ectx);
    bool SpawnChildActor(f32 dt, EmitContext& ec, const EmitterFrame& f);
    /// One `ParticleSystem_UpdateParticles`. False means the particle died in it.
    bool StepParticle(u32 idx, f32 dt, const EmitterFrame& f);
    /// @p pos stood on the ground under its XY, @p height above it. False over
    /// no ground; true and untouched when no host installed a query.
    bool SnapToGround(Vector3f& pos, f32 height) const;
    /// `dwPrtFlags` bit 2's birth placement. False drops the birth.
    bool PlaceOnGround(Vector3f& pos) const;
    void StepWindSpring(f32 dt);
    /// `ParticleSystem_SetEmitterTransform` @0x71000AFBE0's carry, G-D3P-21.
    void CarryWithEmitter();

    /// `Particle.tLifetimeRandom` resolved once per spawn — see
    /// @ref EmitterDesc::lifetimeRandom. Never touches `sysRng_`: the engine's
    /// draw comes off a global stream, and taking one out of the system stream
    /// would shift every positional draw after it.
    f32 LifetimeScale() const;

    /// `Particle.tmPreSimulate` — the spawn-time catch-up, run once on the
    /// first Update. See the definition.
    void RunPreSimulate();

    /// `Particle_UpdateGroundNormal` @0x71000BA330's job, against the shared
    /// ground query: the normal from two height tangents (world up on the grid,
    /// the engine's raycast-miss value), re-sampled only when XY moved (§30.4).
    void RefreshGroundNormal(ParticleState& st, const Vector3f& pos) const;

    /// One `UpdateParticles` with its deaths: age (under bit 10), the step, the
    /// kill radius (under bit 26). False means the particle died.
    bool Advance(u32 idx, f32 dt, const EmitterFrame& f);
    /// A particle's death: its 3501, then its slot back on the dead list.
    void Retire(usize aliveIndex, u32 idx);
    /// Every particle gone at once and no 3501: a release, a restart, bit 5.
    void ClearParticles();
    bool WindDownFinished() const;

    // ---- weather (types 9 and 10; re_round2 §5, §9) ----
    /// One type-9 birth: a seed, the shape about the origin, and channels
    /// fixed at age 0 (`ParticleSystem_EmitWeatherParticle` W:0x77A010).
    bool BirthWeatherParticle(f32 dt, EmitContext& ec, const EmitterFrame& f);
    /// `ParticleSystem_StepWorldWrapParticle` S:0x71000B2B70: age, wrap the
    /// body into the box, take its position. False at the end of its life.
    bool StepWeather(u32 idx, f32 dt);
    /// `ParticleBodySolver_Step` over every body, once a tick before births.
    void StepBodies(f32 dt);
    /// The cell corners a weather system draws at (`Particle_CollectVisibleCells`
    /// S:0x71000B78B0): its box tiled about the emitter or the hero, at most
    /// 64 cells the view can see. Empty when it draws nothing.
    std::vector<Vector3f> WeatherCells() const;
    bool BoxVisible(const Vector3f& lo, const Vector3f& hi) const;
    /// The bounding sphere's radius: `flMaxDistance`, grown by what it holds.
    f32 BoundRadius() const;
    bool SphereVisible(const Vector3f& c, f32 r) const;

    // ---- the `.prt`'s own events (D3_RENDER_AUDIT re_round2 §1, §2) ----

    /// Who an event fired for: the system, one of its particles (the pool slot
    /// and the generation it was alive in), or one of its child actors.
    struct EventOwner {
        enum Kind : u8 { System, Particle, Child };
        Kind kind = System;
        u32 slot = 0;
        u32 gen = 0;
    };
    struct PendingEvent {
        f32 due = 0.0f;
        u32 event = 0;
        EventOwner owner;
    };
    /// A type-0 system an event spawned: tracked for the stops and the release,
    /// and placed on its owner every tick while the owner lives.
    struct SubSystem {
        u32 handle = 0;
        u32 key = 0;
        EventOwner owner;
        bool following = true;
    };
    EventOwner ParticleOwner(u32 idx) const {
        return {EventOwner::Particle, idx, gens_[idx]};
    }
    void FireEvents(i32 message, const EventOwner& owner);
    void Execute(u32 event, const EventOwner& owner);
    bool OwnerAlive(const EventOwner& o) const;
    Matrix44f OwnerTransform(const EventOwner& o) const;
    f32 OwnerStep(const EventOwner& o) const;
    /// The queue's due events, then the followers' placements.
    void TickEvents(f32 dt);
    /// End the tracked systems carrying @p key (every one under @p anyKey);
    /// a graceful stop keeps them tracked unless @p untrack.
    void StopSubSystems(i32 stopType, bool anyKey, u32 key, bool untrack);

    std::shared_ptr<const EmitterDesc> d3desc_;
    std::vector<ParticleState> states_;

    /// The system's own random stream — particle seeds and the shape draws
    /// come out of it. The WC3/WoW `CRandom` stream is `Emitter2`'s and this
    /// class has none.
    MwcRng sysRng_{0x1234567u, 666u};
    /// The seed emitter-side channel evaluations use (`sys+28` in the engine).
    u32 emitterSeed_ = 1;

    f32 systemAge_ = 0.0f;
    f32 emitAccum_ = 0.0f;
    f32 lifetimeScale_ = 1.0f;
    bool preSimPending_ = false;
    i32 emittedLastUpdate_ = 0;
    u32 emitSequence_ = 0; ///< shape 11's monotone counter; never reset


    i32 attachBone_ = -1;
    Matrix44f attachOffset_ = Matrix44f::identity();
    bool detached_ = false;
    bool placed_ = false;
    f32 startDelay_ = 0.0f;
    f32 delayLeft_ = 0.0f;
    Quaternion emitterQuat_ = Quaternion::identity();

    // The emitter placement the live particles were last carried to. Separate
    // from `placement_.prevWorldPos`, which is the birth-lerp segment and
    // moves on a different schedule.
    Vector3f carryPos_{0, 0, 0};
    Quaternion carryQuat_ = Quaternion::identity();
    bool carrySeeded_ = false;
    Vector3f seekTarget_{0, 0, 0};
    bool hasSeekTarget_ = false;

    Vector3f camForward_{0, 1, 0};

    Vector2f windDir_{1, 0};
    f32 windStrength_ = 0.0f;
    f32 windPhase_ = 0.0f;
    f32 gustClock_ = 0.0f;
    bool gustSeeded_ = false;

    std::vector<PendingEvent> pendingEvents_;
    std::vector<SubSystem> subs_;
    std::vector<ChildModelEvent> subEvents_;
    std::vector<u32> gens_; ///< per pool slot, bumped at every death
    f32 eventClock_ = 0.0f;
    f32 spawnScalar_ = 1.0f;
    bool spawnEventPending_ = false;
    bool released_ = false;
    bool windDown_ = false;
    f32 windClock_ = 0.0f;
    bool externallyPlaced_ = false;
    bool orientationSeeded_ = false;

    Matrix44f viewProj_ = Matrix44f::identity();
    Vector3f focus_{0, 0, 0};
    bool hasView_ = false;
    f32 boundRadius_ = 0.0f;
    bool offscreen_ = false;
    bool spawnTested_ = false;
    /// The type-9 bodies' solver has not fallen asleep (it never wakes).
    bool bodiesAwake_ = true;
    /// This tick's shape box, `.prt` units: the type-9 wrap and the cell size.
    Vector3f weatherLo_{0, 0, 0};
    Vector3f weatherHi_{0, 0, 0};

    // The child actors a type 1/3/4 system has spawned, slotted by birth
    // order, and the events not yet drained. Not pool indices: these are not
    // particles, and the engine keeps them in a list of its own for exactly
    // the same reason.
    ChildOutputChannel children_;

    /// @brief A spawned actor's record, which the system keeps stepping: its
    ///        size, opacity and facing are pushed to the actor every frame
    ///        (`ParticleSystem_UpdateChildActors` W:0x780360).
    struct ChildRecord {
        ParticleState st;
        Vector3f position{0, 0, 0};
        Vector3f velocity{0, 0, 0};
        Quaternion orientation = Quaternion::identity();
        f32 actorScale = 1.0f;
        f32 age = 0.0f;
        Matrix44f transform = Matrix44f::identity();
        f32 visibility = 1.0f;
    };
    /// Indexed by child slot.
    std::vector<ChildRecord> childRecords_;
    /// Did this tick's move carry the children (re-faces a mode-7 child)?
    bool childrenCarried_ = false;
    void StepChildren(f32 dt, const EmitterFrame& f);
};

/// The five random draws the shape sampler makes, exposed so the shape gate
/// can assert on the distribution without standing up a whole emitter.
/// @{
Vector3f SamplePointOnSphere(MwcRng& rng, f32 radius);
Vector3f SamplePointOnHemisphere(MwcRng& rng, f32 radius);
Vector3f SamplePointOnCircleXY(MwcRng& rng, f32 radius);
f32 SampleRadiusInAnnulus(MwcRng& rng, f32 inner, f32 thickness);
/// @}

/// @brief What `Particle_InitLifeAndSize` @0x71000B6BB0 writes after the shape
///        sample, in its order, into @p st (whose seed must already be set):
///        base size (ch 28), lifetime (ch 29, else ONE frame) shortened by ch 30,
///        then up to three draws — spin axis, orbit phase, roll. G-D3P-A4
///        replays it. See §4.5 and §30.4.
void InitLifeAndSize(MwcRng& rng, const EmitterDesc& d, const EvalCtx& ctx, const Vector3f& prev,
                     const Vector3f& now, f32 invUnit, f32 dt, const Quaternion& emitterQuat,
                     ParticleState& st);

} // namespace whiteout::flakes::renderer::particle::d3

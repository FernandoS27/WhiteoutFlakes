#include "renderer/particle/d3/d3_emitter.h"

#include "core/draw_list.h"

#include "renderer/animation/anim_math.h"
#include "renderer/particle/d3/d3_channel_sampler.h"
#include "renderer/particle/d3/d3_orientation.h"
#include "renderer/particle/output/particle_output.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d3 {

namespace {

// The five `dwPrtFlags` bits this emitter reads are `PrtFlag` (d3_channels.h);
// what each does is D3_PARTICLE_DESIGN.md §30.5.

const std::shared_ptr<const EmitterDesc>& DefaultD3Desc() {
    static const std::shared_ptr<const EmitterDesc> d = std::make_shared<EmitterDesc>();
    return d;
}

} // namespace

Emitter::Emitter() : d3desc_(DefaultD3Desc()) {}

void Emitter::SetD3Desc(std::shared_ptr<const EmitterDesc> desc) {
    d3desc_ = desc ? std::move(desc) : DefaultD3Desc();
    Restart();
}

void Emitter::Restart() {
    // The children go with it, as they go with a released system
    // (`ParticleSystem_ReleaseAllParticles` @0x71000B0880), and so does what
    // its events started, wound down rather than cut.
    children_.DeathAll();
    childRecords_.clear();
    StopSubSystems(26, true, 0, true);
    pendingEvents_.clear();
    eventClock_ = 0.0f;
    spawnEventPending_ = true;
    released_ = false;
    windDown_ = false;
    windClock_ = 0.0f;
    boundRadius_ = 0.0f;
    offscreen_ = false;
    spawnTested_ = false;
    bodiesAwake_ = true;
    gustClock_ = 0.0f;
    gustSeeded_ = false;

    systemAge_ = 0.0f;
    emitAccum_ = 0.0f;
    emittedLastUpdate_ = 0;
    placed_ = false;
    delayLeft_ = startDelay_;
    ClearParticles();
    lifetimeScale_ = LifetimeScale();
    // Under bit 11 the pre-simulation is the owner's age, which for an actor
    // the viewer has just spawned is nothing.
    preSimPending_ = d3desc_->preSimulate > 0.0f && !d3desc_->Has(PrtFlag::PresimOwnerAge);

    // Where the emitter was goes too (a restart is usually a scrub): the next
    // distance-rate emit or carry must not measure a jump never travelled. The
    // draw stream carries on, as every dialect's does (§30.5).
    placement_.Unseed();
    carrySeeded_ = false;
}

EmitterDrawHeader Emitter::DrawHeader() const {
    EmitterDrawHeader h;
    h.output = d3desc_->SpawnsChildActors() ? ParticleOutput::ChildModel
                                            : ParticleOutput::Billboard;
    // A system sorts into its pass's phase at priority 0 — phase 6 for all but
    // the ground-projected family — against the transparent geometry's planes
    // (render_detail::D3SortPlane).
    const i32 rank = render_detail::D3PhaseRank(d3desc_->d3mat.renderPhase);
    h.priorityPlane = render_detail::D3SortPlane(rank >= 0 ? rank : render_detail::kD3FirstTransparentRank,
                                                 d3desc_->priorityPlane);
    h.material = &d3desc_->material;
    return h;
}

void Emitter::GrowPool(u32 capacity) {
    const usize before = pool_.Capacity();
    pool_.Sync(capacity);
    if (pool_.Capacity() != before) {
        states_.resize(pool_.Capacity());
        gens_.resize(pool_.Capacity(), 0);
    }
}

bool Emitter::EmissionFinished() const {
    const EmitterDesc& d = *d3desc_;
    // A persistent system has no expiry at all: the engine's release test sits
    // inside the branch this bit skips, and a viewer never sends the stop that
    // would start the wind-down. See kFlagPersistent.
    if (d.Has(PrtFlag::Persistent))
        return false;
    if (d.lifetime <= 0.0f)
        return false;
    return systemAge_ >= d.lifetime * lifetimeScale_;
}

void Emitter::RunPreSimulate() {
    constexpr f32 kStep = kFrameSeconds;
    // Round rather than truncate: the desc holds `tmPreSimulate * (1/60)` and
    // dividing that back by the same float leaves 0.5 s at 29.999998 steps,
    // one short of the 30 the engine's countdown takes.
    const f32 secs = std::min(d3desc_->preSimulate, kMaxPreSimulateSeconds);
    const i32 steps = static_cast<i32>(std::lround(secs * kFramesPerSecond));
    for (i32 i = 0; i < steps; ++i)
        Update(kStep, 1.0f);
}

f32 Emitter::LifetimeScale() const {
    const Driver& r = d3desc_->lifetimeRandom;
    // Mode 10 (uniform random): the draw is replaced by its midpoint, because
    // the engine's comes off a GLOBAL stream a scrubbed or reloaded timeline
    // cannot keep stable (§30.5).
    if (r.mode == 10)
        return 0.5f * (r.lo + r.hi);
    // The modes that evaluate at t = 1 scale by the high end (EvalDriver).
    DriverInputs in;
    in.spawnScalar = spawnScalar_;
    f32 scale = 1.0f;
    return EvalDriver(r, in, scale) ? scale : 1.0f;
}

EvalCtx Emitter::EmitterCtx() const {
    const EmitterDesc& d = *d3desc_;
    EvalCtx c;
    // `tmLifetime` is the emitter clock's period in BOTH branches; only the wrap
    // differs. `tmEmissionPeriod` is the post-stop wind-down, not a loop (§19.1,
    // §30.5).
    c.timeMode = d.Has(PrtFlag::Persistent) ? TimeMode::Looped : TimeMode::Raw;
    c.time = systemAge_;
    // A zero period takes NormalisedTime's `period == 0` early-out (t = 0). The
    // randomiser scales the PERIOD, as ParticleSystem_Spawn multiplies sys+232.
    const f32 life = d.lifetime * lifetimeScale_;
    c.period = (life > 0.0f) ? life : 0.0f;
    c.driver.spawnScalar = spawnScalar_;
    // A stop's wind-down (`TickEmitter` @0x71000AEB68): mode 2, every channel
    // pulled toward its curve end as the stop's own clock runs out.
    if (windDown_) {
        c.timeMode = TimeMode::LoopedBlend;
        const f32 w = d.emissionPeriod > 0.0f ? windClock_ / d.emissionPeriod : 1.0f;
        c.blend = c.blendT = std::clamp(w, 0.0f, 1.0f);
    }
    return c;
}

EmitterFrame Emitter::BuildEmitterFrame() const {
    const EmitterDesc& d = *d3desc_;
    EmitterFrame f;
    f.ctx = EmitterCtx();
    f.sysPos = WorldPosition();
    f.unit = UnitScale();
    f.invUnit = 1.0f / f.unit;
    // Both off the emitter's seed, 1.0 when absent, and DIFFERENT terms: ch 34
    // feeds the quad's width (`particle+0xD4` @0x71000BEF7C), ch 35 the opacity
    // byte (`particle+0xD0` @0x71000BEE28). See §28.3, §30.5.
    const ChannelSampler sys{d, emitterSeed_, f.ctx};
    f.sizeScale = sys.Scalar(kChSizeScale, 1.0f);
    f.hasEffectScale = sys.Has(kChEffectScale);
    if (f.hasEffectScale)
        f.effectScale = sys.EvalScalar(kChEffectScale);
    // `ParticleSystem_TickEmitter` @0x71000AF120: the two extents' hi lanes.
    f32 lo = 0.0f;
    d.shapeExtent0.ScalarEndpoints(f.ctx, lo, f.driverExtent0);
    d.shapeExtent1.ScalarEndpoints(f.ctx, lo, f.driverExtent1);
    return f;
}

EvalCtx Emitter::ParticleCtx(const ParticleState& st, const Vector3f& pos, f32 age,
                             const EmitterFrame& f) const {
    const EmitterDesc& d = *d3desc_;
    EvalCtx c;
    // `PrtFlag::ParticleUnwrapped` picks mode 0 (the curve once across the life)
    // over mode 1 (wrapped into the loop sub-range); see §19.2.
    c.timeMode = d.Has(PrtFlag::ParticleUnwrapped) ? TimeMode::Raw : TimeMode::Looped;
    c.time = age;
    c.period = st.lifetime;
    c.driver.spawnScalar = spawnScalar_;

    // Driver modes 3 and 6, the two a viewer can supply, normalised by the
    // shape extents' hi lanes in `.prt` units (`Particle_BuildEvalContext`
    // @0x710037AE08 / @0x710037AE68), and not clamped.
    const Vector3f rel{(pos.x - f.sysPos.x) * f.invUnit, (pos.y - f.sysPos.y) * f.invUnit,
                       (pos.z - f.sysPos.z) * f.invUnit};
    if (f.driverExtent0 > kEpsilon) {
        const f32 len = std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
        c.driver.distNorm = len / f.driverExtent0;
    }
    if (f.driverExtent1 > kEpsilon)
        c.driver.heightNorm = rel.z / f.driverExtent1;
    return c;
}

void Emitter::CollectOutputEvents(std::vector<ChildModelEvent>& out) {
    // Births and deaths, then where every live child stands this frame: the
    // engine pushes its rotation, scale and opacity each frame (F4, F11).
    children_.Drain(out);
    for (u32 slot = 0; slot < childRecords_.size(); ++slot)
        if (children_.Holds(slot))
            children_.Transform(slot, childRecords_[slot].transform,
                                childRecords_[slot].visibility, out);
    // The systems its events spawned, placed and stopped, in order.
    for (auto& ev : subEvents_)
        out.push_back(std::move(ev));
    subEvents_.clear();
}

void Emitter::StepChildren(f32 dt, const EmitterFrame& f) {
    const EmitterDesc& d = *d3desc_;
    for (u32 slot = 0; slot < childRecords_.size(); ++slot) {
        if (!children_.Holds(slot))
            continue;
        ChildRecord& r = childRecords_[slot];
        r.age += dt;
        const EvalCtx ctx = ParticleCtx(r.st, r.position, r.age, f);
        const ChannelSampler ch{d, r.st.seed, ctx};
        // record+212: ch1 x (ch28 x the actor's tags) x ch34, clamped as the
        // child types clamp it.
        const f32 size = std::clamp(ch.Scalar(kChSize, 1.0f) * r.st.baseSize * r.actorScale *
                                        f.sizeScale,
                                    kMinParticleSize, kMaxParticleSize);
        // record+200: ch5 x ch35, the actor's opacity multiplier. No ch3 tint:
        // the actor's colour slot has no reader in the draw (re_items.md §3).
        f32 opacity = ch.Scalar(kChScale, 1.0f);
        if (f.hasEffectScale)
            opacity *= f.effectScale;
        r.visibility = opacity < kEpsilon ? 0.0f : opacity;
        // The gated arm again for the camera-facing modes, and for the
        // emitter-frame mode after a carry turned the emitter.
        if (d.renderMode == PrtRenderMode::CameraGated || d.renderMode == PrtRenderMode::Vertical ||
            (d.renderMode == PrtRenderMode::EmitterFrame && childrenCarried_)) {
            d3::FrameInput fi;
            fi.camForward = camForward_;
            fi.axis = r.velocity;
            fi.axisUnit = r.velocity;
            fi.fromSystem = {r.position.x - f.sysPos.x, r.position.y - f.sysPos.y,
                             r.position.z - f.sysPos.z};
            fi.emitterQuat = emitterQuat_;
            d3::BuildChildOrientation(d.renderMode, fi, r.orientation);
        }
        r.transform = renderer::animation::ComposePivotSRT(r.position, r.orientation,
                                                           {size, size, size}, {0.0f, 0.0f, 0.0f});
    }
    childrenCarried_ = false;
}

/// `ParticleSystem_SetEmitterTransform` @0x71000AFBE0 (G-D3P-21): carry the live
/// particles under `PlanCarry`'s rule and refresh each one's `birthEmitterQuat`,
/// triple B's frame, which is not frozen at birth (§5.1, §22.3).
void Emitter::CarryWithEmitter() {
    const EmitterDesc& d = *d3desc_;
    const Vector3f now = WorldPosition();
    if (!carrySeeded_) {
        carryPos_ = now;
        carryQuat_ = emitterQuat_;
        carrySeeded_ = true;
        return;
    }
    const CarryMove move =
        PlanCarry(d.systemType, d.Has(PrtFlag::BirthAtEmitter),
                  d.Has(PrtFlag::CarryWithoutRotation), carryPos_, carryQuat_, now, emitterQuat_);
    // A type-1 system's spawned actors ride the same move under bit 8: it pools
    // no particles, but it walks its child list (@0x71000AFBE0).
    if (d.systemType == SystemType::Ribbon && !childRecords_.empty()) {
        const CarryMove cm =
            PlanCarry(SystemType::Standard, d.Has(PrtFlag::BirthAtEmitter),
                      d.Has(PrtFlag::CarryWithoutRotation), carryPos_, carryQuat_, now, emitterQuat_);
        if (cm.carries) {
            for (ChildRecord& r : childRecords_) {
                r.position = CarryPoint(cm, r.position);
                if (cm.rotates)
                    r.orientation = cm.dq * r.orientation;
            }
            childrenCarried_ = true;
        }
    }
    carryPos_ = now;
    carryQuat_ = emitterQuat_;
    if (!move.carries)
        return;

    for (usize i = 0; i < Pool().AliveCount(); ++i) {
        const u32 idx = Pool().AliveAt(i);
        Particle2& p = Pool()[idx];
        p.position = CarryPoint(move, p.position);
        // The engine's rotating arm also rotates the particle's axis at
        // pool+456; that half is recorded, not reproduced (§30.5).
        states_[idx].birthEmitterQuat = emitterQuat_;
    }
}

void Emitter::Update(f32 elapsed, f32 emissionScaler) {
    const EmitterDesc& d = *d3desc_;
    if (elapsed <= 0.0f)
        return;
    // A deferred event: the system does not exist yet. What is left of the
    // step past the delay is its first.
    if (delayLeft_ > 0.0f) {
        delayLeft_ -= elapsed;
        if (delayLeft_ > 0.0f)
            return;
        elapsed = -delayLeft_;
        delayLeft_ = 0.0f;
        if (elapsed <= 0.0f)
            return;
    }
    // The spawn-time frustum test (`ParticleSystem_Spawn` @0x71000AB754):
    // without bit 3 a system whose spawn point is off-screen, by a 50-unit
    // sphere, is refused. Types 7 and 8 are exempt.
    if (!spawnTested_) {
        spawnTested_ = true;
        const bool exempt = d.Has(PrtFlag::SkipSpawnCull) || d.systemType == SystemType::StaticClutter ||
                            d.systemType == SystemType::WindClutter || CameraRelative();
        if (!exempt && hasView_ && !SphereVisible(WorldPosition(), kSpawnCullRadius * UnitScale()))
            released_ = true;
    }
    if (released_)
        return;
    // `ParticleSystem_Spawn`'s pre-simulate at a FIXED 1/60 step (@0x71000ADF84,
    // §4.1), deferred to the first Update so it runs after the attach transform
    // arrives; run earlier, it lays the particles down at the origin (§30.5).
    // The spawn's own events fire after it (@0x71000AE0B0).
    const bool fireSpawn = spawnEventPending_;
    spawnEventPending_ = false;
    if (preSimPending_) {
        preSimPending_ = false;
        RunPreSimulate();
    }
    if (fireSpawn)
        FireEvents(kPrtMsgSpawned, EventOwner{});
    emittedLastUpdate_ = 0;
    // Bit 18's system is placed by the host each tick and carries nothing.
    if (!CameraRelative())
        CarryWithEmitter();
    // Off-screen is the bounding sphere outside the view
    // (`TickEmitter` @0x71000AEC30); a camera-relative system never is.
    offscreen_ = hasView_ && !CameraRelative() && !SphereVisible(WorldPosition(), BoundRadius());

    // Types 4, 5 and 7 — light shafts and static ground clutter. The engine
    // returns before doing anything at all, so they are one static frame.
    if (!SimulatesParticles(d.systemType)) {
        if (UsesWindSpring(d.systemType)) {
            // Foliage and clutter. Emit once so there is something to sway,
            // then run only the spring: no channels, no emission accumulator,
            // no motion models.
            if (Pool().AliveCount() == 0 && Visible()) {
                const EmitterFrame frame = BuildEmitterFrame();
                EmitContext ec = BuildEmitContext(frame.ctx);
                const ChannelSampler sys{d, emitterSeed_, frame.ctx};
                const i32 target = sys.Has(kChTargetCount) ? sys.EvalInt(kChTargetCount) : 0;
                const i32 n = std::clamp(target, 0, kMaxWindSpringPopulation);
                ec.emitCount = n;
                for (i32 i = 0; i < n; ++i) {
                    ec.emitIndex = i;
                    if (BirthParticle(elapsed, ec, frame))
                        ++emittedLastUpdate_;
                }
                // Type 6 sorts its one emission far to near, once, and draws in
                // that order (`ParticleSystem_BuildDepthSortedList` @0x71000AE180).
                if (d.systemType == SystemType::Foliage) {
                    const Vector3f fwd = camForward_;
                    Pool().SortAlive([&](u32 a, u32 b) {
                        const Vector3f& pa = Pool()[a].position;
                        const Vector3f& pb = Pool()[b].position;
                        return fwd.x * pa.x + fwd.y * pa.y + fwd.z * pa.z >
                               fwd.x * pb.x + fwd.y * pb.y + fwd.z * pb.z;
                    });
                }
            }
            StepWindSpring(elapsed);
        }
        TickEvents(elapsed);
        return;
    }

    systemAge_ += elapsed;
    if (windDown_)
        windClock_ += elapsed;
    // A system that is not persistent is RELEASED at its lifetime, and a
    // persistent one at the end of a stop's wind-down; every particle and child
    // goes with it (`ParticleSystem_Release` -> `ReleaseAllParticles` @0x71000B0880).
    if (EmissionFinished() || WindDownFinished()) {
        Release();
        return;
    }
    const EmitterFrame frame = BuildEmitterFrame();

    // Bit 5: while off-screen everything goes, every tick; emission only under
    // bit 4, and a skipped one re-latches the birth segment.
    if (offscreen_ && d.Has(PrtFlag::ReleaseOffscreen)) {
        ClearParticles();
        children_.DeathAll();
        childRecords_.clear();
    }

    // The weather box this tick, and its bodies' step ahead of the births, on a
    // tick the system may emit (`TickEmitter` S:0x71000AEDE4).
    const bool mayEmit = Visible() && (!offscreen_ || d.Has(PrtFlag::EmitOffscreen));
    if (d.systemType == SystemType::Weather || d.systemType == SystemType::WorldAnchored) {
        const EmitContext box = BuildEmitContext(frame.ctx);
        weatherLo_ = box.boxLo;
        weatherHi_ = box.boxHi;
        if (d.systemType == SystemType::Weather && mayEmit)
            StepBodies(elapsed);
    }

    // Emission first, then the walk over every live particle, newborns
    // included (`ParticleSystem_UpdateSerial` S:0x71000B1940): a newborn takes
    // its own step at age dt as it is born and a second in the walk.
    if (mayEmit)
        TickEmit(elapsed, emissionScaler, frame);
    else if (offscreen_)
        placement_.Unseed();
    if (!childRecords_.empty())
        StepChildren(elapsed, frame);

    for (usize i = 0; i < Pool().AliveCount();) {
        const u32 idx = Pool().AliveAt(i);
        if (!Advance(idx, elapsed, frame)) {
            Retire(i, idx);
            continue;
        }
        // The bounding sphere only grows (`ForEachParticle` @0x71000BDB98).
        const Particle2& p = Pool()[idx];
        const ParticleState& st = states_[idx];
        const f32 dx = p.position.x - frame.sysPos.x;
        const f32 dy = p.position.y - frame.sysPos.y;
        const f32 dz = p.position.z - frame.sysPos.z;
        const f32 extent = std::max(st.size, st.size * st.heightRatio) * frame.unit;
        boundRadius_ = std::max(boundRadius_, std::sqrt(dx * dx + dy * dy + dz * dz) + extent);
        ++i;
    }
    TickEvents(elapsed);
}

bool Emitter::Advance(u32 idx, f32 dt, const EmitterFrame& f) {
    const EmitterDesc& d = *d3desc_;
    if (d.systemType == SystemType::Weather)
        return StepWeather(idx, dt);
    Particle2& p = Pool()[idx];
    // `UpdateParticles` adds dt to the age BEFORE it samples (@0x71000BDC30).
    p.age += dt;
    // Age is a death only under `PrtFlag::ParticleUnwrapped`.
    if (d.Has(PrtFlag::ParticleUnwrapped) && p.age >= states_[idx].lifetime)
        return false;
    // The step itself kills a particle that follows the ground off it, or
    // whose flip-book ends under bit 9.
    if (!StepParticle(idx, dt, f))
        return false;
    // The kill radius only under `PrtFlag::KillRadius`, on the moved position.
    // The radius is authored, the separation is in renderer units; square the
    // conversion into the threshold rather than the distance.
    if (d.Has(PrtFlag::KillRadius)) {
        const f32 killR2 = d.maxDistance * d.maxDistance * f.unit * f.unit;
        const f32 dx = p.position.x - f.sysPos.x;
        const f32 dy = p.position.y - f.sysPos.y;
        if (dx * dx + dy * dy > killR2)
            return false;
    }
    return true;
}

void Emitter::Retire(usize aliveIndex, u32 idx) {
    // A weather particle fires no events.
    if (d3desc_->systemType != SystemType::Weather)
        FireEvents(kPrtMsgParticleDied, ParticleOwner(idx));
    ++gens_[idx];
    // Ordered, not swap-with-last: the engine compacts the live list
    // (G-D3P-20), so emission order — the draw order — survives (§22.8).
    Pool().RemoveAliveAtOrdered(aliveIndex);
    Pool().PushDead(idx);
}

void Emitter::ClearParticles() {
    for (usize i = 0; i < Pool().AliveCount(); ++i)
        ++gens_[Pool().AliveAt(i)];
    Pool().Clear();
}

bool Emitter::BirthWeatherParticle(f32 dt, EmitContext& ec, const EmitterFrame& f) {
    const EmitterDesc& d = *d3desc_;
    if (Pool().DeadEmpty()) {
        const u32 want = static_cast<u32>(std::min<usize>(
            kMaxLiveParticles, std::max<usize>(kMinPoolGrowth, Pool().Capacity() * 2)));
        if (want <= Pool().Capacity())
            return false;
        GrowPool(want);
    }
    const u32 idx = Pool().PopDead();
    Particle2& p = Pool()[idx];
    ParticleState& st = states_[idx];
    st = ParticleState{};
    // One seed, then the shape about the ORIGIN: the box is tiled at draw.
    st.seed = DrawSeedAndBase(sysRng_, f.sysPos, f.sysPos, true).seed;
    p.position = SampleShape(ec, {0, 0, 0});
    p.velocity = {0, 0, 0};
    p.age = 0.0f;

    // Size, life, colour and height, once, at age 0 — no InitLifeAndSize.
    EvalCtx c0 = ParticleCtx(st, p.position, 0.0f, f);
    const ChannelSampler ch{d, st.seed, c0};
    st.baseSize = ch.Scalar(kChBirthSize, 1.0f);
    st.size = st.baseSize;
    st.lifetime = ch.Has(kChParticleLife)
                      ? static_cast<f32>(ch.EvalInt(kChParticleLife)) * kFrameSeconds
                      : kFrameSeconds;
    if (ch.Has(kChColor)) {
        const Vector4f c = ch.EvalColor(kChColor);
        st.color = {c.x, c.y, c.z, c.w};
    }
    if (ch.Has(kChHeightRatio))
        st.heightRatio = ch.EvalScalar(kChHeightRatio);
    st.axisUnit = emitterQuat_.rotate_vector(kWorldX);
    st.orientation =
        (d.renderMode == PrtRenderMode::Unoriented) ? Quaternion::identity() : emitterQuat_;
    SeedUvStates(st);
    // Its body, at rest where it was born.
    st.bodyPos = {p.position.x * f.invUnit, p.position.y * f.invUnit, p.position.z * f.invUnit};
    st.bodyVel = {0, 0, 0};

    const bool first = d.Has(PrtFlag::NewbornFirst);
    if (first)
        Pool().PushAliveFront(idx);
    else
        Pool().PushAlive(idx);
    if (!StepWeather(idx, dt)) {
        Retire(first ? 0 : Pool().AliveCount() - 1, idx);
        return false;
    }
    return true;
}

bool Emitter::StepWeather(u32 idx, f32 dt) {
    const EmitterDesc& d = *d3desc_;
    Particle2& p = Pool()[idx];
    ParticleState& st = states_[idx];
    p.age += dt;
    // Its life ends it, whatever the flags.
    if (p.age >= st.lifetime)
        return false;
    // Shape 8 wraps the body into the box per axis, as a torus.
    if (d.shape == Shape::Box) {
        const f32 lo[3] = {weatherLo_.x, weatherLo_.y, weatherLo_.z};
        const f32 hi[3] = {weatherHi_.x, weatherHi_.y, weatherHi_.z};
        f32* pos[3] = {&st.bodyPos.x, &st.bodyPos.y, &st.bodyPos.z};
        for (i32 a = 0; a < 3; ++a) {
            const f32 size = hi[a] - lo[a];
            if (size <= kEpsilon)
                continue;
            while (*pos[a] < lo[a])
                *pos[a] += size;
            while (*pos[a] >= hi[a])
                *pos[a] -= size;
        }
    }
    const f32 u = UnitScale();
    p.position = {st.bodyPos.x * u, st.bodyPos.y * u, st.bodyPos.z * u};
    st.axis = st.bodyVel;
    if (const f32 l2 = st.bodyVel.x * st.bodyVel.x + st.bodyVel.y * st.bodyVel.y +
                       st.bodyVel.z * st.bodyVel.z;
        l2 > kFrameEpsilon) {
        const f32 inv = 1.0f / std::sqrt(l2);
        st.axisUnit = {st.bodyVel.x * inv, st.bodyVel.y * inv, st.bodyVel.z * inv};
    }
    // ch5 at the normalised age, seed 0, and nothing else.
    EvalCtx c;
    c.timeMode = TimeMode::Raw;
    c.time = p.age;
    c.period = st.lifetime;
    st.opacity = ChannelSampler{d, 0u, c}.Scalar(kChScale, 1.0f);
    return true;
}

void Emitter::StepBodies(f32 dt) {
    const EmitterDesc::Body& b = d3desc_->body;
    if (!b.present || !bodiesAwake_ || Pool().AliveCount() == 0 || dt <= 0.0f)
        return;
    // `off_71010E9CA8` (0xC22CCCCD), units/s^2, and the record's offset onto it.
    constexpr f32 kGravity = -43.2f;
    const f32 gz = (b.flags & 0x4u) ? kGravity + (b.gravityOffset * 60.0f) * 60.0f : 0.0f;
    f32 energy = 0.0f;
    for (usize i = 0; i < Pool().AliveCount(); ++i) {
        ParticleState& st = states_[Pool().AliveAt(i)];
        Vector3f a{0.0f, 0.0f, gz};
        if (b.flags & 0x4000u) {
            const auto draw = [&] {
                return b.randomMin + (b.randomRange != 0.0f ? b.randomRange * sysRng_.NextUnit() : 0.0f);
            };
            const f32 rx = draw(), ry = draw(), rz = draw();
            a = {rx * 3600.0f + a.x, ry * 3600.0f + a.y, rz * 3600.0f + a.z};
        }
        // Quadratic drag, per STEP; under bit 3 against the level's wind, which
        // with no level is still.
        if (b.drag > 0.0f) {
            const Vector3f& v = st.bodyVel;
            const f32 s = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            if (s > kEpsilon && s > 0.0005f) {
                const f32 m = std::min(s * s * (b.drag * (1.0f / 60.0f)), s) / dt;
                a = {a.x - v.x / s * m, a.y - v.y / s * m, a.z - v.z / s * m};
            }
        }
        if (b.flags & 0x100u) {
            const f32 cap = (b.accelCap * 60.0f) * 60.0f;
            const f32 n = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
            if (n > cap) {
                if (n > kEpsilon)
                    a = {a.x / n, a.y / n, a.z / n};
                a = {a.x * cap, a.y * cap, a.z * cap};
            }
        }
        // Semi-implicit Euler; with no constraints the relaxation and the
        // re-derived velocity change nothing.
        st.bodyVel = {st.bodyVel.x + a.x * dt, st.bodyVel.y + a.y * dt, st.bodyVel.z + a.z * dt};
        st.bodyPos = {st.bodyPos.x + st.bodyVel.x * dt, st.bodyPos.y + st.bodyVel.y * dt,
                      st.bodyPos.z + st.bodyVel.z * dt};
        energy += st.bodyVel.x * st.bodyVel.x + st.bodyVel.y * st.bodyVel.y +
                  st.bodyVel.z * st.bodyVel.z;
    }
    if (!(b.flags & 0x2u) && energy <= 1e-4f)
        bodiesAwake_ = false;
}

bool Emitter::BoxVisible(const Vector3f& lo, const Vector3f& hi) const {
    if (!hasView_)
        return true;
    const Matrix44f& m = viewProj_;
    auto col = [&](i32 j) {
        return Vector4f{m.data[0][j], m.data[1][j], m.data[2][j], m.data[3][j]};
    };
    const Vector4f x = col(0), y = col(1), z = col(2), w = col(3);
    const Vector4f planes[6] = {
        {w.x + x.x, w.y + x.y, w.z + x.z, w.w + x.w}, {w.x - x.x, w.y - x.y, w.z - x.z, w.w - x.w},
        {w.x + y.x, w.y + y.y, w.z + y.z, w.w + y.w}, {w.x - y.x, w.y - y.y, w.z - y.z, w.w - y.w},
        z,                                            {w.x - z.x, w.y - z.y, w.z - z.z, w.w - z.w},
    };
    // The p-vertex test (`View_BoxVisible` S:0x710019E500).
    for (const Vector4f& pl : planes) {
        const Vector3f pv{pl.x >= 0.0f ? hi.x : lo.x, pl.y >= 0.0f ? hi.y : lo.y,
                          pl.z >= 0.0f ? hi.z : lo.z};
        if (pl.x * pv.x + pl.y * pv.y + pl.z * pv.z + pl.w < 0.0f)
            return false;
    }
    return true;
}

std::vector<Vector3f> Emitter::WeatherCells() const {
    const EmitterDesc& d = *d3desc_;
    std::vector<Vector3f> cells;
    // Drawn only as a box, and only while it has an opacity.
    if (d.shape != Shape::Box)
        return cells;
    const f32 u = UnitScale();
    const Vector3f s{(weatherHi_.x - weatherLo_.x) * u, (weatherHi_.y - weatherLo_.y) * u,
                     (weatherHi_.z - weatherLo_.z) * u};
    Vector3f lo, hi;
    if (d.systemType == SystemType::Weather) {
        // +-40 in XY and 0..30 in Z about the emitter, which bit 18 keeps in
        // front of the camera (`Particle_PrepareWeatherDrawType9` W:0x77E9B0).
        const Vector3f c = WorldPosition();
        lo = {c.x - 40.0f * u, c.y - 40.0f * u, c.z};
        hi = {c.x + 40.0f * u, c.y + 40.0f * u, c.z + 30.0f * u};
    } else {
        // 144 wide about the hero from the ground up, two layers (W:0x77EB50);
        // the view's focus stands in for the hero.
        lo = {focus_.x - 72.0f * u, focus_.y - 72.0f * u, 0.0f};
        hi = {focus_.x + 72.0f * u, focus_.y + 72.0f * u, s.z};
    }
    if (s.x <= kEpsilon || s.y <= kEpsilon || s.z <= kEpsilon) {
        cells.push_back(lo);
        return cells;
    }
    // Snapped to the world grid of box-sized cells, at most 20 a side, and
    // the first 64 the view can see.
    const auto snap = [](f32 v, f32 size) { return std::floor(v / size) * size; };
    const Vector3f m{snap(lo.x, s.x), snap(lo.y, s.y), snap(lo.z, s.z)};
    const i32 n[3] = {std::min(static_cast<i32>((hi.x - m.x) / s.x) + 1, 20),
                      std::min(static_cast<i32>((hi.y - m.y) / s.y) + 1, 20),
                      std::min(static_cast<i32>((hi.z - m.z) / s.z) + 1, 20)};
    for (i32 ix = 0; ix < n[0]; ++ix) {
        for (i32 iy = 0; iy < n[1]; ++iy) {
            for (i32 iz = 0; iz < n[2]; ++iz) {
                const Vector3f corner{m.x + ix * s.x, m.y + iy * s.y, m.z + iz * s.z};
                if (!BoxVisible(corner, {corner.x + s.x, corner.y + s.y, corner.z + s.z}))
                    continue;
                cells.push_back(corner);
                if (cells.size() == 64)
                    return cells;
            }
        }
    }
    return cells;
}

bool Emitter::WindDownFinished() const {
    return windDown_ && windClock_ >= d3desc_->emissionPeriod;
}

f32 Emitter::BoundRadius() const {
    return std::max(d3desc_->maxDistance * UnitScale(), boundRadius_);
}

bool Emitter::SphereVisible(const Vector3f& c, f32 r) const {
    // The six planes of a row-vector clip transform with z in [0, w].
    const Matrix44f& m = viewProj_;
    auto col = [&](i32 j) {
        return Vector4f{m.data[0][j], m.data[1][j], m.data[2][j], m.data[3][j]};
    };
    const Vector4f x = col(0), y = col(1), z = col(2), w = col(3);
    const Vector4f planes[6] = {
        {w.x + x.x, w.y + x.y, w.z + x.z, w.w + x.w}, {w.x - x.x, w.y - x.y, w.z - x.z, w.w - x.w},
        {w.x + y.x, w.y + y.y, w.z + y.z, w.w + y.w}, {w.x - y.x, w.y - y.y, w.z - y.z, w.w - y.w},
        z,                                            {w.x - z.x, w.y - z.y, w.z - z.z, w.w - z.w},
    };
    for (const Vector4f& pl : planes) {
        const f32 len = std::sqrt(pl.x * pl.x + pl.y * pl.y + pl.z * pl.z);
        if (len <= kEpsilon)
            continue;
        if ((pl.x * c.x + pl.y * c.y + pl.z * c.z + pl.w) / len < -r)
            return false;
    }
    return true;
}

void Emitter::PlaceAt(const Matrix44f& m) {
    externallyPlaced_ = true;
    SetModelToWorld(m);
    SetWorldPosition(whiteout::transform_point({0, 0, 0}, m));
    placed_ = true;
}

void Emitter::SetSpawnScalar(f32 t) {
    spawnScalar_ = t;
    lifetimeScale_ = LifetimeScale();
}

void Emitter::RequestStop() {
    if (released_)
        return;
    FireEvents(kPrtMsgStopping, EventOwner{});
    // The message the engine then sends its child actors (1153) fires their
    // own `.acr` events, which no viewer actor carries.
    const auto t = static_cast<i32>(d3desc_->systemType);
    if (t >= static_cast<i32>(SystemType::LightShaft) && t <= static_cast<i32>(SystemType::WindClutter)) {
        Release();
        return;
    }
    // Only a persistent system winds down; any other just runs on.
    if (d3desc_->Has(PrtFlag::Persistent) && !windDown_) {
        windDown_ = true;
        windClock_ = 0.0f;
        if (d3desc_->emissionPeriod <= 0.0f)
            Release();
    }
}

void Emitter::Release() {
    if (released_)
        return;
    // 3001 first, while the system still counts as alive, then what its events
    // started is wound down, then the queue goes, then every particle — and
    // none of them fires its 3501.
    FireEvents(kPrtMsgReleased, EventOwner{});
    released_ = true;
    StopSubSystems(26, true, 0, true);
    pendingEvents_.clear();
    ClearParticles();
    children_.DeathAll();
    childRecords_.clear();
}

bool Emitter::Finished() const {
    return released_ && Pool().AliveCount() == 0 && children_.LiveCount() == 0;
}

void Emitter::FireEvents(i32 message, const EventOwner& owner) {
    const auto& events = d3desc_->events;
    for (u32 i = 0; i < events.size(); ++i) {
        const PrtEvent& e = events[i];
        if (e.message != message)
            continue;
        if (e.delay > 0.0f) {
            // Queued on the system, and dropped when its owner is gone as it
            // comes due: so a delayed 3501 never spawns.
            if (message != kPrtMsgParticleDied)
                pendingEvents_.push_back({eventClock_ + e.delay, i, owner});
            continue;
        }
        Execute(i, owner);
    }
}

void Emitter::Execute(u32 event, const EventOwner& owner) {
    const PrtEvent& e = d3desc_->events[event];
    if (!OwnerAlive(owner))
        return;
    // The alternate delay pair re-queues the event before it runs: that is how
    // an event repeats (`ParticleSystem_BindToSpawnTarget` S:0x71000AE540).
    if (e.repeat > 0.0f)
        pendingEvents_.push_back({eventClock_ + e.repeat, event, owner});
    if (e.triggerType == 1 || e.triggerType == 7 || e.triggerType == 26) {
        StopSubSystems(e.triggerType, false, e.key, false);
        return;
    }
    if (e.snoParticle < 0)
        return;
    const u32 handle = children_.Mint();
    if (handle == 0)
        return;
    ChildModelEvent ev = children_.Addressed(ChildModelEvent::Kind::Birth, handle);
    ev.route = ChildModelEvent::Route::D3System;
    ev.snoParticle = e.snoParticle;
    ev.detached = e.triggerType == 25;
    ev.transform = OwnerTransform(owner);
    ev.driverT = e.driverOverride ? e.driverT : OwnerStep(owner);
    subEvents_.push_back(std::move(ev));
    // Only a type-0 spawn is tracked; a type 25 stays where it spawned.
    if (e.triggerType == 0)
        subs_.push_back({handle, e.key, owner, true});
}

bool Emitter::OwnerAlive(const EventOwner& o) const {
    switch (o.kind) {
    case EventOwner::Particle:
        return o.slot < gens_.size() && gens_[o.slot] == o.gen;
    case EventOwner::Child:
        return children_.Holds(o.slot) && o.slot < childRecords_.size();
    default:
        return !released_;
    }
}

Matrix44f Emitter::OwnerTransform(const EventOwner& o) const {
    Vector3f pos = WorldPosition();
    Quaternion rot = emitterQuat_;
    if (o.kind == EventOwner::Particle) {
        // The post-step position, turned by the shortest arc from +X onto the
        // particle's direction of motion (`AttachRequest_GetWorldTransform`
        // S:0x71003402C0, kind 2).
        pos = Pool()[o.slot].position;
        rot = OrientationFromAxes(kWorldX, states_[o.slot].axisUnit);
        rot.normalize();
    } else if (o.kind == EventOwner::Child) {
        pos = childRecords_[o.slot].position;
        rot = childRecords_[o.slot].orientation;
    }
    return renderer::animation::ComposePivotSRT(pos, rot, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f});
}

f32 Emitter::OwnerStep(const EventOwner& o) const {
    // A particle's per-step displacement length; nothing for the system or a
    // child actor (`ParticleSystem_AttachToWorld` S:0x71000B7D18).
    if (o.kind != EventOwner::Particle)
        return 0.0f;
    const Vector3f& a = states_[o.slot].axis;
    return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}

void Emitter::TickEvents(f32 dt) {
    eventClock_ += dt;
    if (!pendingEvents_.empty()) {
        // Due ones leave the queue before any runs, so a repeat they queue
        // waits for its own time.
        std::vector<PendingEvent> due;
        for (usize i = 0; i < pendingEvents_.size();) {
            if (pendingEvents_[i].due <= eventClock_) {
                due.push_back(pendingEvents_[i]);
                pendingEvents_.erase(pendingEvents_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }
        for (const PendingEvent& pe : due)
            Execute(pe.event, pe.owner);
    }
    // A type-0 system rides its owner until the owner dies, then stays.
    for (SubSystem& s : subs_) {
        if (!s.following)
            continue;
        if (!OwnerAlive(s.owner)) {
            s.following = false;
            continue;
        }
        ChildModelEvent ev = children_.Addressed(ChildModelEvent::Kind::Transform, s.handle);
        ev.route = ChildModelEvent::Route::D3System;
        ev.transform = OwnerTransform(s.owner);
        subEvents_.push_back(std::move(ev));
    }
}

void Emitter::StopSubSystems(i32 stopType, bool anyKey, u32 key, bool untrack) {
    for (usize i = 0; i < subs_.size();) {
        if (!anyKey && subs_[i].key != key) {
            ++i;
            continue;
        }
        ChildModelEvent ev = children_.Addressed(ChildModelEvent::Kind::Death, subs_[i].handle);
        ev.route = ChildModelEvent::Route::D3System;
        ev.stopType = stopType;
        subEvents_.push_back(std::move(ev));
        // A graceful stop leaves the record tracked; the other two untrack it.
        if (stopType == 26 && !untrack) {
            ++i;
            continue;
        }
        subs_.erase(subs_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

} // namespace whiteout::flakes::renderer::particle::d3

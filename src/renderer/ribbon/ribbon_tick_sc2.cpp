// The SC2 tick: the game's frame clock, emit, move, retire, and the spline's
// whole-ribbon clock.
//
// The frame is the game's own (O5c, O5d): `CElementBased_Tick` plans the
// 60/30/15 Hz sub-steps, EmitSegments marches headU and the head through them,
// UpdateEmit gates each step's append, and Simulate_TypeN appends, integrates
// and retires. Each is a kernel measured on its own (ribbon_stages_sc2.cpp,
// sc2/sc2_element.cpp); this file is the join, and O5d replays it whole.

#include "renderer/ribbon/ribbon_emitter.h"

#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"
#include "sim_util.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::ribbon {

namespace {

namespace vs = ::whiteout::flakes::renderer::sc2::vs;
namespace element = ::whiteout::flakes::renderer::sc2;

// Terrain collision (W4) lives in sc2/sc2_element.h: a swept step against the
// ground query is element code, and the particle MOVE stage is its second
// caller (SC2_PARTICLE_DESIGN.md R6).
using ::whiteout::flakes::renderer::sc2::GroundCollide;
using ::whiteout::flakes::renderer::sc2::GroundHit;

/// The column the active sequence names, or the frame's sampled value past
/// them (the init, where nothing is keyed).
f32 PerSequence(const std::vector<f32>& columns, i32 sequence, f32 sampled) {
    return (sequence >= 0 && static_cast<usize>(sequence) < columns.size())
               ? columns[static_cast<usize>(sequence)]
               : sampled;
}

} // namespace

/// Inherit-parent-velocity (`InheritParentVelocity`) and the stationary floor,
/// in the binary's order: fold the smoothed emitter velocity in, then test the
/// squared length of the POST-inherit vector and replace a degenerate one with
/// @p dir scaled by the same constant (UpdateHeadSegment steps 4→5).
///
/// The inherit gate does NOT test world/local — a LOCAL + inherit ribbon also
/// accumulates a nonzero smoothedDir and adds it to a raw local velocity, which
/// is the binary's own quirk (DRIFT-2), not an oversight to tidy away. Doing the
/// floor in local, pre-inherit space was DRIFT-1, which is why @p dir arrives
/// already in the element's space rather than being derived here.
void RibbonEmitter::ApplyInheritAndStationaryFloor(Vector3f& velocity, const Vector3f& dir,
                                                   SimTechnique tech) const {
    if (desc_.sc2.InheritsParentVelocity()) {
        const Vector3f sm = sc2_->smoothed.Value();
        const f32 k = state_.sc2.parentVelocityScale;
        velocity = {velocity.x + sm.x * k, velocity.y + sm.y * k, velocity.z + sm.z * k};
    }
    if (!AppliesStationaryFloor(tech))
        return;
    const f32 sq =
        (velocity.x * velocity.x + velocity.y * velocity.y) + velocity.z * velocity.z;
    if (sq < kSqStationaryFloor)
        velocity = {dir.x * kSqStationaryFloor, dir.y * kSqStationaryFloor,
                    dir.z * kSqStationaryFloor};
}

RibbonElement RibbonEmitter::MakeSegmentSc2(f32 birthU) const {
    sc2::HeadInputs in;
    in.simTechnique = desc_.sc2.simTechnique;
    in.ribbonType = desc_.sc2.ribbonType;
    in.cullMethod = desc_.sc2.cullMethod;
    in.swapYawPitch = desc_.sc2.SwapsYawPitch();
    in.headU = birthU;
    in.yawDeg = state_.sc2.yawDeg;
    in.pitchDeg = state_.sc2.pitchDeg;
    in.speed = state_.sc2.speed;
    in.lifetime = state_.sc2.lifetime;
    in.size3 = state_.sc2.size3;
    // World space bakes the emitter's scale into the segment (R7): the
    // matrix's longest row over the actor's own scale, which BUILD applies.
    if (desc_.sc2.IsWorldSpace() && state_.unitScale > 0.0f)
        in.widthScale = kSizeHalfScale * MaxRowLength(state_.transform) / state_.unitScale;
    in.rotation3 = state_.sc2.rotation3;
    in.mass = desc_.sc2.mass;
    in.maxLengthBound = desc_.sc2.maxLengthBound;
    // Overlay waves (W6): the static types gate; the amplitude/frequency/phase
    // arrive per frame. The wave clock is the segment's own birthU (overlayTime
    // advances by dt exactly like the emission clock, RE §4.7).
    for (i32 i = 0; i < WaveChannel::kCount; ++i) {
        in.waveTypes[i] = desc_.sc2.waveTypes[i];
        in.waveAmp[i] = state_.sc2.waveAmp[i];
        in.waveFreq[i] = state_.sc2.waveFreq[i];
    }
    in.overlayPhase = state_.sc2.overlayPhase;
    in.overlayTime = birthU;
    const sc2::HeadElement h = sc2::WriteHead(in);

    RibbonElement e;
    // Two anchoring modes. Nearly every shipped hero ribbon is WORLD-space (the
    // corruptor tentacles, the zealot hair): the segment is born at the
    // emitter's world position AT birth time and its launch velocity/up are
    // rotated into world, so the strip traces the emitter's path through space
    // plus the drag arc — that path IS the tentacle spread. LOCAL-space births
    // at the emitter origin and BUILD transforms the whole strip by the current
    // world matrix (a rigid drag jet).
    //
    // Both spaces then run the SAME two steps in the same order; the only thing
    // the mode decides is whether the transform happens first. Writing the two
    // steps out per branch is how they came to be twenty duplicated lines.
    const bool world = desc_.sc2.IsWorldSpace();
    if (world) {
        // UpdateHeadSegment places a world head at the emitter matrix's
        // translation as the frame has it, whichever sub-step appends it (O5d).
        e.birthPos = currPos_;
        e.velocity = whiteout::transform_normal(h.velocity, state_.transform);
        e.up = whiteout::transform_normal(h.up, state_.transform);
    } else {
        e.birthPos = {0, 0, 0};
        e.velocity = h.velocity;
        e.up = h.up;
    }
    // The emission direction in the element's OWN space, which is what the
    // floor substitutes for a degenerate velocity.
    const Vector3f dir =
        world ? whiteout::transform_normal(h.dir, state_.transform) : h.dir;
    ApplyInheritAndStationaryFloor(e.velocity, dir, in.simTechnique);

    e.pos = e.birthPos;
    e.size3 = h.size3;
    e.rotation3 = h.rotation3;
    e.invMass = h.invMass;
    e.travelled = sc2_->travelled;
    e.birthU = h.birthU;
    e.deathU = h.deathU;
    // Colour stops, with the alpha overlay wave added and clamped (the head
    // kernel hands the wave back rather than owning the colours).
    for (i32 i = 0; i < ColorStop::kCount; ++i) {
        e.color3[i] = state_.sc2.color3[i];
        e.color3[i].w = std::clamp(e.color3[i].w + h.alphaWave, 0.0f, 1.0f);
    }
    return e;
}

void RibbonEmitter::TickSc2(f32 dt) {
    // A spline has no per-segment emission: Simulate_Spline rebuilds the whole
    // strip from four control points each frame, so it replaces the emit/move
    // stages rather than augmenting them (RE §3.4).
    if (desc_.sc2.hasSpline) {
        TickSplineSc2(dt);
        return;
    }
    // Whole milliseconds, a wall clock and a frame number: what the tick reads,
    // and what the host hands an emitter none of. The fraction carries, as the
    // game's millisecond clock does.
    const f32 ms = ((dt > 0.0f) ? dt : 0.0f) * kMsPerSec + sc2_->msCarry;
    const i32 dtMs = static_cast<i32>(ms);
    sc2_->msCarry = ms - static_cast<f32>(dtMs);
    sc2_->wallMs += dtMs;
    sc2_->frameIndex += 1;
    UpdateSc2At(dtMs, sc2_->wallMs, sc2_->frameIndex);
}

void RibbonEmitter::UpdateSc2At(i32 dtMs, i32 nowMs, i32 frameIndex) {
    if (!sc2_ || !posSet_)
        return;
    const f32 dt = static_cast<f32>(dtMs) * element::kSecondsPerMs;
    if (desc_.sc2.hasSpline) {
        TickSplineSc2(dt);
        return;
    }
    const bool firstTick = !updatedOnce_;
    updatedOnce_ = true;
    // Inherit-parent-velocity smoothing: push this tick's emitter motion into
    // the 8-tap ring (no-op unless inheriting).
    UpdateSmoothedVelocitySc2(dt);
    if ((static_cast<u32>(desc_.sc2.flags) & kUvByDistanceFlag) != 0 && posSet_ && state_.unitScale > 0.0f)
        sc2_->travelled += (currPos_ - prevPos_).length() / state_.unitScale;

    // R5: a spawn or a ResetTrail is our structure-changed pass, the one place
    // SimulateInit arms the pre-roll — whatever `active` says, since each
    // pre-rolled step's own gate decides what is born.
    if (firstTick && desc_.sc2.SimulatesInit() && desc_.sc2.replay.catchUp)
        sc2_->clock.stateFlags |= element::kStateSequenceChanged;
    if (firstTick && !desc_.sc2.replay.catchUp)
        sc2_->timeOffset = desc_.sc2.replay.timeOffset;

    sc2::ClockInputs in;
    in.dtMs = dtMs;
    in.nowMs = nowMs;
    in.frameIndex = frameIndex;
    in.subStepRate = kSubStepRateInit;
    // The head marches in the elements' space. The game marches the world
    // translation for a local ribbon too; ours is born at the local origin, so
    // the origin is what its walk and its snap measure from.
    in.worldPos = desc_.sc2.IsWorldSpace() ? currPos_ : Vector3f{0, 0, 0};

    sc2::CatchUpInputs cu;
    cu.cullMethod = desc_.sc2.cullMethod;
    cu.sequence = state_.sc2.sequence;
    cu.lifetime = PerSequence(desc_.sc2.lifetimePeaks, cu.sequence, state_.sc2.lifetime);
    cu.speed = PerSequence(desc_.sc2.speedTroughs, cu.sequence, state_.sc2.speed);
    cu.maxLengthBound = desc_.sc2.maxLengthBound;
    cu.fresh = sc2_->clock.lastFrameIndex < 0;

    sc2::TickRibbon(sc2_->clock, sc2_->timeOffset, in, cu,
                    [this](const sc2::StepPlan& plan) { EmitSegmentsSc2(plan); });
    // The driver's overwrite: the frame's end, not the sum of the steps.
    sc2_->headU = sc2_->clock.emitterTime;

    // A tick that moves nothing leaves the carried clocks as they were.
    if (historyTicks_ != 0 && dtMs > 0) {
        Sc2Runtime& rt = *sc2_;
        if (rt.history.size() != historyTicks_) {
            rt.history.assign(historyTicks_, ReplaySeed{});
            rt.historyNext = rt.historyCount = 0;
        }
        ReplaySeed& seed = rt.history[rt.historyNext];
        seed.emitterTime = rt.clock.emitterTime;
        seed.variationTime = rt.clock.variationTime;
        seed.lastSubStepTime = rt.clock.lastSubStepTime;
        seed.prevPos = rt.clock.prevPos;
        seed.headPos = rt.headPos;
        seed.emit = rt.emit;
        seed.count = static_cast<u8>((std::min)(edges_.size(), usize{2}));
        for (usize i = 0; i < seed.count; ++i)
            seed.newest[i] = edges_[edges_.size() - seed.count + i];
        seed.lifetime = state_.sc2.lifetime;
        seed.appended = rt.appended;
        seed.smoothed = rt.smoothed;
        rt.historyNext = (rt.historyNext + 1) % rt.history.size();
        rt.historyCount = (std::min)(rt.historyCount + 1, rt.history.size());
    }
}

bool RibbonEmitter::ReplaySeedAt(u32 ticksBack, ReplaySeed& out) const {
    if (!sc2_ || ticksBack >= sc2_->historyCount)
        return false;
    const usize size = sc2_->history.size();
    out = sc2_->history[(sc2_->historyNext + size - 1 - ticksBack) % size];
    return true;
}

void RibbonEmitter::ApplyReplaySeed(const ReplaySeed& seed) {
    if (!sc2_)
        return;
    Sc2Runtime& rt = *sc2_;
    rt.clock.emitterTime = seed.emitterTime;
    rt.clock.variationTime = seed.variationTime;
    rt.clock.lastSubStepTime = seed.lastSubStepTime;
    rt.headU = seed.emitterTime;
    rt.clock.prevPos = seed.prevPos;
    rt.headPos = seed.headPos;
    rt.emit = seed.emit;
    rt.appended = seed.appended;
    rt.smoothed = seed.smoothed;
    // The live trail's newest in place of what a fresh first tick laid, each
    // living as long as the lifetime the replay is under would have made it.
    const f32 scale = seed.lifetime > 0.0f ? state_.sc2.lifetime / seed.lifetime : 1.0f;
    edges_.assign(seed.newest, seed.newest + seed.count);
    for (RibbonElement& e : edges_)
        e.deathU = e.birthU + (e.deathU - e.birthU) * scale;
    rt.beyond.clear();
}

void RibbonEmitter::EmitSegmentsSc2(const sc2::StepPlan& plan) {
    sc2::EmitSegmentsRecord* rec = nullptr;
    if (sc2Trace_) {
        sc2Trace_->push_back({plan, {}, {}});
        rec = &sc2Trace_->back();
    }
    // `Tick` collects before it calls EmitSegments, whatever the step count.
    CollectFieldsSc2(false);
    if (plan.nSteps == 0)
        return;
    Sc2Runtime& rt = *sc2_;
    const f32 stepAdvance = plan.catchUp / static_cast<f32>(plan.nSteps);
    f32 headU = plan.startTime;
    i32 crossed = 0;
    for (u32 k = 0; k < plan.nSteps; ++k) {
        headU = headU + stepAdvance;
        rt.headU = headU;
        rt.headPos = {rt.clock.prevPos.x + plan.displacement.x,
                      rt.clock.prevPos.y + plan.displacement.y,
                      rt.clock.prevPos.z + plan.displacement.z};
        const sc2::EmitGateResult gate = sc2::EmitGate(rt.emit, GateInputsSc2(plan.subDt));
        // The step's scroll, and so its element count: UpdateEmit's 0 / 1 / 3
        // never leaves a fraction to carry.
        const i32 tiles = static_cast<i32>(gate.ret);
        crossed += tiles;
        if (rec)
            rec->uvSteps.push_back(gate.ret);
        // Update runs once anything has crossed this frame or anything lives;
        // the emit predicate (slot 27) that could also ask is not modelled.
        if (crossed != 0 || !edges_.empty()) {
            if (rec)
                rec->appends.push_back(tiles);
            SimulateSc2(plan.subDt, tiles);
        }
        rt.clock.prevPos = rt.headPos;
    }
}

sc2::EmitGateInputs RibbonEmitter::GateInputsSc2(f32 dt) const {
    const auto& s = desc_.sc2;
    sc2::EmitGateInputs g;
    g.active = true; // CRibbon activeFlag: a registered emitter is enabled
    g.worldReemit = s.IsWorldSpace();
    g.simTechnique = s.simTechnique;
    // The re-emission gates read the element before the newest (the newest's
    // prev link): its birthU, and its LIVE position — so an idle world legacy
    // trail stops only when its elements stop flying off, at launch speed 0
    // (O5d `t4-world-idle-still`).
    if (edges_.size() >= 2) {
        const RibbonElement& prev = edges_[edges_.size() - 2];
        g.haveHead = true;
        g.headBirthU = prev.birthU;
        g.headElemPos = prev.pos;
    }
    g.headU = sc2_->headU;
    g.headPos = sc2_->headPos;
    g.quality = sc2_->quality;
    g.lodCut = s.lodCut;
    g.lodReduce = s.lodReduce;
    g.cullMethod = s.cullMethod;
    g.emissionScale = 1.0f;
    g.divisions = s.divisions * s.replay.divisionsScale;
    g.lifetimeAux = state_.sc2.lifetime;
    g.maxLengthAux = state_.sc2.maxLength;
    g.dt = dt;
    g.sampledActive = state_.sc2.active;
    g.nodeActive = IsEmitterVisible(state_.visibility);
    g.elementCount = static_cast<u32>(edges_.size());
    return g;
}

void RibbonEmitter::SimulateSc2(f32 dt, i32 tiles) {
    AppendSc2(tiles);
    if (IntegratesOnCpu(desc_.sc2.simTechnique))
        IntegrateLegacySc2(dt);
    RetireSc2();
}

std::array<f32, 16> RibbonEmitter::Sc2WorldMatrix() const {
    const f32 k = state_.unitScale > 0.0f ? state_.unitScale : 1.0f;
    std::array<f32, 16> m{};
    for (usize r = 0; r < 4; ++r)
        for (usize c = 0; c < 4; ++c)
            m[r * 4 + c] = (c < 3 && k != 1.0f) ? state_.transform.data[r][c] / k
                                                : state_.transform.data[r][c];
    return m;
}

void RibbonEmitter::CollectFieldsSc2(bool worldRecords) {
    Sc2Runtime& rt = *sc2_;
    rt.fields.count = 0;
    const auto& s = desc_.sc2;
    // `CRibbon_Init` arms the collection on the fallback pair alone, as
    // `CParticleSystem::Init` does.
    if (s.forceMask == 0)
        return;
    rt.localFields.clear();
    for (const u16 i : s.localForceFields) {
        if (i < rt.modelFields.size())
            rt.localFields.push_back(&rt.modelFields[i]);
    }
    const std::array<f32, 16> world = Sc2WorldMatrix();
    const bool toEmitter = !s.IsWorldSpace() && !worldRecords;
    element::CollectForceFields(rt.localFields, rt.worldFields, s.forceMask, s.forceWorldSearch,
                                Vector3f{world[12], world[13], world[14]},
                                toEmitter ? &world : nullptr, rt.fields);
}

void RibbonEmitter::AppendSc2(i32 tiles) {
    if (tiles <= 0)
        return;
    const RibbonElement head = MakeSegmentSc2(sc2_->headU);
    if (tiles >= 3 && !edges_.empty()) {
        // Resuming over a live trail (UpdateEmit's 3): the old tail and the
        // head twinned at zero size and alpha, then the head (O17).
        AppendResumeJoint(edges_, head);
    } else {
        // A legacy trail's previous head, still where it was born, snaps to
        // where the head marched (O17 `single-t4`).
        if (IntegratesOnCpu(desc_.sc2.simTechnique) && !edges_.empty())
            edges_.back().pos = sc2_->headPos;
        edges_.push_back(head);
    }
    sc2_->appended += static_cast<u32>(tiles);
    // CRibbon_Init's element cap (O16). What the game does on reaching it is
    // not pinned; the oldest go.
    const usize cap = MaxSegmentsSc2(Sc2SectionFor(desc_.sc2, false));
    if (edges_.size() > cap)
        edges_.erase(edges_.begin(), edges_.end() - static_cast<std::ptrdiff_t>(cap));
}

void RibbonEmitter::RetireSc2() {
    if (desc_.sc2.cullMethod == CullMethod::Length) {
        RetireLengthSc2();
        return;
    }
    // The shield also lifts for attachMode 1, which nothing here sets. A replay
    // past the death holds each element `extension − 1` lives longer.
    const bool replay = desc_.sc2.replay.extension > 1.0f;
    if (replay)
        sc2_->retiring = edges_;
    sc2::RetireByDeathU(edges_, desc_.sc2.simTechnique, sc2_->headU, sc2_->Emitting());
    if (replay)
        KeepBeyondSc2(false);
}

void RibbonEmitter::RetireLengthSc2() {
    const auto& s = desc_.sc2;
    // Type3 walks only once a head has been written (rpEmitCounter).
    if (edges_.empty() || (s.simTechnique == SimTechnique::MixedTangent && sc2_->appended == 0))
        return;
    std::vector<Vector3f>& walk = sc2_->walk;
    walk.clear();
    for (const RibbonElement& e : edges_)
        walk.push_back(ElementMotionSc2(e).pos);
    // In the elements' space: a world trail's cut scales with the emitter
    // matrix (R7, O4c), a local one is in the record's own units.
    const f32 maxLen = s.IsWorldSpace() ? state_.sc2.maxLength * MaxRowLength(state_.transform)
                                        : state_.sc2.maxLength;
    const bool replay = s.replay.extension > 1.0f;
    if (replay)
        sc2_->retiring = edges_;
    sc2::RetireByLength(edges_, walk, sc2_->headPos, maxLen, IntegratesOnCpu(s.simTechnique));
    if (replay)
        KeepBeyondSc2(true);
}

void RibbonEmitter::KeepBeyondSc2(bool lengthMode) {
    const auto& s = desc_.sc2;
    std::vector<RibbonElement>& beyond = sc2_->beyond;
    const std::vector<RibbonElement>& before = sc2_->retiring;
    // What the retirement kept, in order; the rest it took. A legacy length
    // crossing moved, so an element is known by its birth and death alone.
    const usize held = beyond.size();
    usize k = 0;
    for (const RibbonElement& e : before) {
        if (k < edges_.size() && edges_[k].birthU == e.birthU && edges_[k].deathU == e.deathU)
            ++k;
        else
            beyond.push_back(e);
    }
    const auto byBirth = [](const RibbonElement& a, const RibbonElement& b) { return a.birthU < b.birthU; };
    std::inplace_merge(beyond.begin(), beyond.begin() + static_cast<std::ptrdiff_t>(held), beyond.end(), byBirth);
    if (beyond.empty())
        return;
    if (!lengthMode) {
        // `extension − 1` lives past the true death.
        const f32 slack = (s.replay.extension - 1.0f) * state_.sc2.lifetime;
        sc2::RetireByDeathU(beyond, s.simTechnique, sc2_->headU - slack, false);
        return;
    }
    // On from the trail's oldest, to `extension` times the cut, keeping the
    // element the farther cut falls on.
    const f32 maxLen = s.IsWorldSpace() ? state_.sc2.maxLength * MaxRowLength(state_.transform)
                                        : state_.sc2.maxLength;
    f32 left = maxLen * s.replay.extension;
    Vector3f prev = sc2_->headPos;
    for (usize i = edges_.size(); i-- > 0;) {
        const Vector3f at = ElementMotionSc2(edges_[i]).pos;
        left -= (at - prev).length();
        prev = at;
    }
    for (usize i = beyond.size(); i-- > 0;) {
        const Vector3f at = ElementMotionSc2(beyond[i]).pos;
        left -= (at - prev).length();
        prev = at;
        if (left <= 0.0f) {
            beyond.erase(beyond.begin(), beyond.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }
}

RibbonEmitter::ElementMotion RibbonEmitter::ElementMotionSc2(const RibbonElement& e) const {
    const auto& s = desc_.sc2;
    // Legacy integrated it per tick (Simulate_Type4); the others are the
    // closed form the VS runs (b_proceduralPosition), on the raw age.
    if (IntegratesOnCpu(s.simTechnique))
        return {e.pos, e.velocity};
    const f32 mass = (s.mass > 0.0f) ? s.mass : 1.0f;
    const f32 drag = (s.drag > 0.0f) ? s.drag : kDragFloor;
    // World space: the velocity is already in renderer units, gravity takes them.
    const f32 g = s.IsWorldSpace() ? (-s.gravity3.z * state_.unitScale) : -s.gravity3.z;
    const vs::DragResult d = vs::CalculateDisplacementAndVelocity(
        sc2_->headU - e.birthU, e.velocity, mass, 1.0f / mass, drag, 1.0f / drag, g);
    return {vs::Add(e.birthPos, d.displacement), d.velocity};
}

void RibbonEmitter::IntegrateLegacySc2(f32 dt) {
    if (dt <= 0.0f)
        return;
    const auto& s = desc_.sc2;
    const bool worldSpace = s.IsWorldSpace();
    // World-space positions live in renderer units, so gravity and the fields
    // take the model→renderer factor there.
    const f32 sc = worldSpace ? state_.unitScale : 1.0f;
    const std::span<const element::CollectedField> fields = sc2_->fields.Active();
    const f32 drag = (s.drag > 0.0f) ? s.drag : 0.01f;

    // Terrain collision (flags & 0x2, which also forces this technique): the
    // swept segment reflects off the ground query. It answers in scene space, so
    // world-space segments collide directly (identity map) while local ones map
    // there and back through the emitter transform — matching the binary, which
    // transforms a non-world segment to world before it collides.
    const bool collide = static_cast<bool>(state_.groundQuery) && s.CollidesTerrain();
    Matrix44f toScene = Matrix44f::identity(), fromScene = Matrix44f::identity();
    if (collide && !worldSpace) {
        toScene = state_.transform;
        fromScene = Matrix44f::inverse(state_.transform);
    }

    // The newest is the head: it stays where UpdateHeadSegment put it while
    // the ribbon emits (O7). A replay's retired elements fly on with the rest.
    const usize end = (sc2_->Emitting() && !edges_.empty()) ? edges_.size() - 1 : edges_.size();
    const usize beyond = sc2_->beyond.size();
    for (usize i = 0; i < end + beyond; ++i) {
        RibbonElement& e = i < end ? edges_[i] : sc2_->beyond[i - end];
        const Vector3f oldPos = e.pos;
        // Simulate_Type4: gravity and the fields into the accumulator, then
        // pos += (0.5·a·dt + v)·dt on the velocity the fields left, v += a·dt.
        sc2::IntegrateLegacyElement(e.pos, e.velocity, e.invMass, s.gravity3, fields, dt, sc);

        // Collision sits between the integrate and the drag, as the binary does.
        if (collide) {
            const Vector3f oS = whiteout::transform_point(oldPos, toScene);
            const Vector3f nS = whiteout::transform_point(e.pos, toScene);
            const Vector3f vS = whiteout::transform_normal(e.velocity, toScene);
            const GroundHit gh =
                GroundCollide(oS, nS, vS, dt, s.friction, s.bounce, state_.groundQuery);
            if (gh.hit) {
                e.pos = whiteout::transform_point(gh.pos, fromScene);
                e.velocity = whiteout::transform_normal(gh.vel, fromScene);
            }
        }

        // Drag damping v *= max(1 − invMass·drag·dt, 0) (element+28 = 1/mass;
        // the floor dword_103C458E8 is 0.0, not the 1e-4 an earlier pass used).
        const f32 damping = (std::max)(1.0f - e.invMass * drag * dt, 0.0f);
        e.velocity = {e.velocity.x * damping, e.velocity.y * damping,
                      e.velocity.z * damping};
    }
}

void RibbonEmitter::UpdateSmoothedVelocitySc2(f32 dt) {
    // The smoothing ring is fed the world-matrix translation delta whenever
    // inherit (flags & 0x10) is set — EmitSegments' gate (0x102953761) does NOT
    // test world/local, so a LOCAL + inherit ribbon also accumulates a nonzero
    // smoothedDir (DRIFT-2). Only the head ELEMENT position is forced 0 for local
    // (A2); the marched world headPos/smoothedDir are not — the old "local
    // smoothedDir is always 0" was wrong.
    if (!desc_.sc2.InheritsParentVelocity())
        return;
    if (!posSet_ || dt <= 0.0f)
        return;
    sc2_->smoothed.Push({currPos_.x - prevPos_.x, currPos_.y - prevPos_.y,
                       currPos_.z - prevPos_.z},
                      dt);
}

// ---------------------------------------------------------------------------
// SC2 spline ribbons (technique 1 / CPU spline, RIBBON_SERVICE_PLAN.md W5).
// One cubic Bezier from the single SRIB record — a whole-ribbon shape rebuilt
// each frame, not a trail of aged segments. Verified against CRibbon_Simulate_
// Spline (4.8 0x10295E170): control-point construction, persistent age² sag,
// 32 samples at t = i/31, up = world +Z, V = 1 − t.
// ---------------------------------------------------------------------------

void RibbonEmitter::TickSplineSc2(f32 dt) {
    updatedOnce_ = true;
    sc2_->splineAge = desc_.sc2.replay.splineAge >= 0.0f ? desc_.sc2.replay.splineAge
                                                         : sc2_->splineAge + ((dt >= 0) ? dt : 0.0f);

    // Whole-ribbon death (`Update` 0x10295DF10): a time-mode spline zeroes its
    // elements once its age reaches the lifetime and never re-arms; only a
    // trail reset brings it back. A length-mode spline never dies.
    const f32 life = state_.sc2.lifetime;
    if (desc_.sc2.cullMethod == CullMethod::Time && life > 0.0f && sc2_->splineAge >= life)
        sc2_->splineDead = true;

    // Quadratic sag, per control point. The binary rotates gravity into
    // emitter-local, adds the sag there, then transforms the strip back to world
    // — a round trip that nets world-space gravity, so accel is gravity3
    // (renderer units) with no rotation. DEVIATION (O9): Simulate_Spline
    // ACCUMULATES `splineSagOffset += accel·dtAccumulator²` every frame (the
    // gate's `sag-twice` vector doubles it) with dtAccumulator = the total age,
    // and the driver never zeros it, so the retail droop is accel·Σage_i². We
    // recompute accel·age² fresh instead: identical on the first frame and a
    // bounded quadratic droop rather than the retail runaway. gravity3 == 0 —
    // the common case — leaves the spline rigid, where the two agree exactly.
    const Vector3f g = desc_.sc2.gravity3;
    const f32 age2 = sc2_->splineAge * sc2_->splineAge * state_.unitScale;
    const Vector3f d = {g.x * age2, g.y * age2, g.z * age2};
    // The fields join gravity in each point's accelerator, run at the point as
    // it hangs now with no velocity of its own and `1/mass` (Simulate_Spline's
    // xmm1). DEVIATION: retail evaluates in emitter space against fields it
    // moved there; this spline lives in world space, so the records stay in
    // it and the points go to SC2 units for the kernel.
    CollectFieldsSc2(true);
    const std::span<const element::CollectedField> fields = sc2_->fields.Active();
    if (fields.empty()) {
        for (Vector3f& sg : sc2_->sag)
            sg = d;
        return;
    }
    const Sc2SplineFrame frame = BuildSplineFrameSc2();
    const f32 k = state_.unitScale > 0.0f ? state_.unitScale : 1.0f;
    const f32 invMass = 1.0f / desc_.sc2.mass;
    for (i32 i = 0; i < 4; ++i) {
        const Vector3f at{frame.p[i].x / k, frame.p[i].y / k, frame.p[i].z / k};
        Vector3f vel{0.0f, 0.0f, 0.0f};
        Vector3f a = g;
        element::ApplyForceFields(fields, at, vel, a, dt, invMass);
        sc2_->sag[i] = {a.x * age2, a.y * age2, a.z * age2};
    }
}
} // namespace whiteout::flakes::renderer::ribbon

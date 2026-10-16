#include "renderer/particle/sc2/sc2_kernels_emit.h"

#include "renderer/particle/sc2/sc2_kernel_math.h"

#include "renderer/sc2/sc2_element.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::sc2 {

f32 PreRollPeak(std::span<const f32> curve, bool haveCurve, f32 initValue) {
    if (!haveCurve)
        return initValue;
    // Seeded at zero, then the image's unrolled pairwise reduction: an odd
    // count takes key 0 against the seed first.
    const usize n = curve.size();
    f32 peak = 0.0f;
    usize k = 0;
    if ((n & 1) != 0) {
        peak = curve[0] >= 0.0f ? curve[0] : 0.0f;
        k = 1;
    }
    for (; k < n; k += 2) {
        f32 w = peak > curve[k] ? peak : curve[k];
        w = w > curve[k + 1] ? w : curve[k + 1];
        peak = w;
    }
    return peak;
}

PreRollPlan PlanPreRoll(f32 peak, u32 requestedMs) {
    PreRollPlan out;
    const f32 ms = (peak > 0.0f ? peak : 0.0f) * renderer::sc2::kMsPerSec;
    // `cvttss2si`: out of range lands on the integer indefinite, not on a clamp.
    const u32 want = ms >= 2147483648.0f ? 0x80000000u : static_cast<u32>(static_cast<i32>(ms));
    out.budgetMs = (std::min)(want, requestedMs);
    if (out.budgetMs != 0)
        out.blocks = static_cast<u32>((u64{out.budgetMs} + (kPreRollBlockMs - 1)) /
                                      kPreRollBlockMs);
    return out;
}

f32 ComputeEmitCount(const EmitCountInputs& in) {
    if (in.suppressed || !in.nodeVisible)
        return 0.0f;

    const i32 idxCut = renderer::sc2::LodIndex(in.lodCut, in.quality);
    const i32 idxReduce = renderer::sc2::LodIndex(in.lodReduce, in.quality);
    const f32 lodMul =
        renderer::sc2::kLodCut[idxCut] != 0 ? 0.0f : in.elemScaleX * renderer::sc2::kLodReduce[idxReduce];

    const f32 count = (in.rate * in.dt * in.timeScale + in.burst) * lodMul;
    return count > 0.0f ? count : 0.0f;
}

namespace {

/// The floor-and-carry `EmitParticles` applies to that count (RE §5.3, part of
/// gate OP3b). @p carry is the fractional particle not yet released; it is
/// replaced by the new remainder. See SC2_PARTICLE_RE.md §17.5.
u32 SlotEmitTarget(f32& carry, f32 count) {
    const f32 wanted = count + carry;
    const f32 whole = std::floor(wanted);
    carry = wanted - whole;
    // Not clamped at zero: a negative rate floors to −1 and the caller wants
    // that 0xFFFFFFFF, because it is what retail divides `catchUp` by.
    return static_cast<u32>(static_cast<i32>(whole));
}

} // namespace

namespace {

/// Frames and cursors add with 32-bit wrap: a saturated frame of `INT_MAX`
/// leaves its cursor at `INT_MIN`, and OP7b records exactly that.
i32 AddWrap(i32 a, i32 b) {
    return static_cast<i32>(static_cast<u32>(a) + static_cast<u32>(b));
}

} // namespace

bool CollectCrossedKeys(std::span<const KeyPlayer> players, i32 bias, KeySink& sink) {
    if (sink.cursors.size() < players.size())
        sink.cursors.resize(players.size(), 0);

    // A playhead that has not moved — every cursor already one past its frame,
    // the bias playing no part — is a no-op that keeps the last frame's keys.
    if (!sink.resync && !sink.prime) {
        bool moved = false;
        for (usize i = 0; i < players.size() && !moved; ++i)
            moved = sink.cursors[i] != AddWrap(players[i].frame, 1);
        if (!moved)
            return false;
    }

    sink.count = 0;
    for (usize i = 0; i < players.size(); ++i) {
        const KeyPlayer& p = players[i];
        const i32 now = AddWrap(p.frame, bias);
        if (sink.prime && !sink.resync) {
            sink.cursors[i] = now;
            continue;
        }
        if (sink.resync)
            sink.cursors[i] = now;
        const i32 then = sink.cursors[i];

        const usize n = (std::min)(p.track.times.size(), p.track.values.size());
        const std::span<const i32> times = p.track.times.first(n);
        const auto report = [&](usize k) {
            if (sink.count < KeySink::kCapacity)
                sink.keys[sink.count++] = {p.track.values[k], times[k]};
        };
        const usize from =
            static_cast<usize>(std::lower_bound(times.begin(), times.end(), then) - times.begin());
        if (now >= then) {
            for (usize k = from; k < n && times[k] <= now; ++k)
                report(k);
        } else {
            // Wrapped: the rest of the track from the cursor, then its head up
            // to and including now. Retail keeps only the key AT the cursor
            // from the tail and stops the head short of now and of the last
            // key; this reports all of them (design §8).
            for (usize k = from; k < n; ++k)
                report(k);
            for (usize k = 0; k < n && times[k] <= now; ++k)
                report(k);
        }
        if (!sink.prime)
            sink.cursors[i] = AddWrap(now, 1);
    }
    sink.resync = false;
    sink.prime = false;
    return true;
}

f32 SquirtBurst(const KeySink& sink) {
    i32 sum = 0;
    for (u32 k = 0; k < sink.count; ++k) {
        const i16 v = static_cast<i16>(sink.keys[k].value);
        sum += v > 0 ? v : 0;
    }
    return static_cast<f32>(sum);
}

namespace {

/// `rcpps` plus the one Newton step the reciprocal lane goes through.
f32 RcpNewton(f32 x) {
#if WDX_SC2_HAS_SSE
    const f32 r = _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(x)));
#else
    const f32 r = 1.0f / x;
#endif
    return r * (2.0f - x * r);
}

} // namespace

namespace {

/// A remainder at or below this runs no trailing catch-up pass.
constexpr f32 kRemainderFloor = 0x1p-23f;
/// Added to the trailing pass's aim so a whole-count target is reached.
constexpr f32 kCatchUpNudge = 1e-4f;

/// One spawn pass of the sub-stepped loop. `t` is time into the frame; the aim
/// is a RUNNING target, so a slot that overshot early spawns nothing until the
/// target catches up, and the shortfall is never banked.
void SpawnPass(const ScheduleInputs& in, std::span<const u32> targets,
                  std::span<u32> emitted, f32 t, std::vector<EmitEvent>& events) {
    for (usize s = 0; s < targets.size(); ++s) {
        const f32 aim = std::floor(static_cast<f32>(targets[s]) * (t / in.frameDt));
        const i32 want = static_cast<i32>(aim) - static_cast<i32>(emitted[s]);
        const u32 n = want > 0 ? static_cast<u32>(want) : 0u;
        if (n != 0 || in.haveRequests) {
            events.push_back({EmitEventKind::Spawn, static_cast<u16>(s), n});
            emitted[s] += n;
        }
    }
}

} // namespace

Schedule SpawnSchedule(const ScheduleInputs& in, std::span<f32> carry,
                             std::span<u32> targets, std::span<u32> emitted,
                             std::vector<EmitEvent>& events) {
    Schedule out;
    events.clear();

    const usize slots = targets.size();
    std::fill(emitted.begin(), emitted.end(), 0u);

    const auto measure = [&] {
        for (usize s = 0; s < slots; ++s) {
            f32 count = 0.0f;
            if (!in.frozen) {
                events.push_back({EmitEventKind::Count, static_cast<u16>(s), 0});
                // Already windowed — `ComputeEmitCount` owns that multiply, and
                // applying it a second time here scaled a squirt burst by the
                // frame length as well. See `ScheduleInputs::counts`.
                count = s < in.counts.size() ? in.counts[s] : 0.0f;
            }
            targets[s] = SlotEmitTarget(carry[s], count);
            out.total += targets[s];
        }
    };

    // The two paths order the pre-emit hook against the rate sampling
    // differently; the golden's event log is the only reason we know.
    if (in.fullStep) {
        // The full step never writes `accumTime` (OP3d `skip`): a skipped
        // frame keeps the carry it found.
        out.accumTime = in.accumTime;
        measure();
        events.push_back({EmitEventKind::PreEmit, 0, 0});
        if (out.total != 0)
            out.spawnTimeStep = in.catchUp / static_cast<f32>(out.total);
        for (usize s = 0; s < slots; ++s) {
            const bool any = static_cast<i32>(targets[s]) > 0;
            if (any || in.haveRequests) {
                const u32 n = any ? targets[s] : 0u;
                events.push_back({EmitEventKind::Spawn, static_cast<u16>(s), n});
                emitted[s] = n;
            }
        }
        if (out.total != 0 || in.anythingAlive)
            events.push_back({EmitEventKind::Update, 0, 0});
        return out;
    }

    events.push_back({EmitEventKind::PreEmit, 0, 0});
    measure();
    if (out.total != 0)
        out.spawnTimeStep = in.catchUp * RcpNewton(static_cast<f32>(out.total));

    if (in.nSubSteps == 0) {
        // Spawns the whole frame's count and never simulates, then carries the
        // entire frame into `accumTime`. A viewer above 60 Hz lands here often.
        for (usize s = 0; s < slots; ++s) {
            const bool any = static_cast<i32>(targets[s]) > 0;
            if (any || in.haveRequests) {
                const u32 n = any ? targets[s] : 0u;
                events.push_back({EmitEventKind::Spawn, static_cast<u16>(s), n});
                emitted[s] = n;
            }
        }
        out.accumTime = in.accumTime + in.frameDt;
        return out;
    }

    f32 t = in.subDt - in.accumTime;
    for (u32 step = 0; step < in.nSubSteps; ++step) {
        if (step != 0)
            t += in.subDt;
        SpawnPass(in, targets, emitted, t, events);
        if (out.total != 0 || in.anythingAlive)
            events.push_back({EmitEventKind::Update, 0, 0});
    }

    // `t` stops at the LAST pass, not one sub-step past it — the trailing
    // catch-up aims from there. It is load-bearing, not an optimisation: the
    // loop's shortfall is not banked anywhere else.
    if (in.remainder > kRemainderFloor) {
        SpawnPass(in, targets, emitted, in.remainder + kCatchUpNudge + t, events);
        out.accumTime = in.remainder;
    }
    return out;
}

Sweep SpawnSweep(const SweepInputs& in) {
    Sweep out;
    out.prevPos = in.prevPos;
    if (in.fullStep)
        return out;
    if (in.total != 0) {
        // The reciprocal the time lane takes too: retail builds `1 / total`
        // once and multiplies all four lanes by it.
        const f32 inv = RcpNewton(static_cast<f32>(in.total));
        out.spawnPosStep = {(in.worldPos.x - in.prevPos.x) * inv,
                            (in.worldPos.y - in.prevPos.y) * inv,
                            (in.worldPos.z - in.prevPos.z) * inv};
    }
    out.prevPos = in.worldPos;
    return out;
}

void PushParentVelocity(VelocityRing& ring, const Vector3f& displacement, f32 subDt) {
    ring.index = (ring.index + 1) & 7u;
    ring.displacement[ring.index] = displacement;
    ring.times[ring.index] = subDt;
    // Lane by lane in tap order, the times likewise.
    Vector3f sum = ring.displacement[0];
    f32 t = ring.times[0];
    for (usize k = 1; k < 8; ++k) {
        sum = {ring.displacement[k].x + sum.x, ring.displacement[k].y + sum.y,
               ring.displacement[k].z + sum.z};
        t = t + ring.times[k];
    }
    if (!(t > 0.0f))
        return;
#if WDX_SC2_HAS_SSE
    const f32 r = _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(t)));
#else
    const f32 r = 1.0f / t;
#endif
    const f32 inv = (1.0f - t * r) * r + r;
    ring.velocity = {sum.x * inv, sum.y * inv, sum.z * inv};
}

} // namespace whiteout::flakes::renderer::particle::sc2

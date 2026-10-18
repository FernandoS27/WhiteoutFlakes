#include "renderer/ribbon/ribbon_forecast.h"

#include "renderer/ribbon/ribbon_emitter.h"
#include "sim_util.h"

#include <algorithm>

namespace whiteout::flakes::renderer::ribbon {

u32 Sc2TechniqueReasons(const RibbonDesc& desc) {
    // `SelectSc2SimTechnique`'s operands, read back off the desc.
    const auto& s = desc.sc2;
    u32 out = 0;
    if (s.Has(m3::RibbonFlag::ForceCPUSim))
        out |= kForecastForceCpu;
    if (s.HasNoise())
        out |= kForecastNoise;
    if (s.forceMask != 0)
        out |= kForecastForces;
    if (s.Has(m3::RibbonFlag::CollideTerrain))
        out |= kForecastTerrain;
    if (s.Has(m3::RibbonFlag::CollideObjects))
        out |= kForecastObjects;
    if (s.Has(m3::RibbonFlag::UseLengthAndTime))
        out |= kForecastLengthAndTime;
    if (s.Has(m3::RibbonFlag::AccurateGPUTangents))
        out |= kForecastTangents;
    if (s.cullMethod == CullMethod::Length)
        out |= kForecastLength;
    return out;
}

namespace {

/// A spline ribbon's curve at @p state and @p age, as the runtime lays it: a
/// scratch emitter ticked once onto that age.
Sc2SplineCurve SplineAt(const RibbonDesc& desc, const RibbonState& state, f32 age) {
    RibbonDesc d = desc;
    d.sc2.replay.catchUp = false;
    d.sc2.replay.splineAge = std::max(age, 0.0f);
    RibbonEmitter emitter(d);
    emitter.SetState(state);
    emitter.SetState(state);
    emitter.UpdateSc2At(1, 1, 1);
    Sc2SplineCurve curve;
    emitter.SplineCurveSc2(curve);
    return curve;
}

/// The curve over the time-ended sweep's instants, and the cones its waves
/// turn the control points through (D§13.2).
bool ForecastSplineSc2(const RibbonDesc& desc, const ForecastPoseAt& poseAt, const ForecastRequest& request,
                       RibbonForecast& out) {
    const u32 instants = std::max(request.sweepSnapshots, 1u);
    for (u32 k = 0; k < instants; ++k) {
        const i32 back = instants > 1 ? static_cast<i32>(static_cast<i64>(request.sweepSpanMs) * k / instants) : 0;
        out.splines.push_back(SplineAt(desc, poseAt(k, back), request.splineAge - static_cast<f32>(back) * 0.001f));
    }
    out.technique = desc.sc2.simTechnique;
    out.reasons = Sc2TechniqueReasons(desc);
    out.section = Sc2SectionFor(desc.sc2, UsesSmoothFrame(desc.sc2.simTechnique, true));
    out.innerRadius = desc.sc2.innerRadius;
    out.headU = request.splineAge;
    // The curve now as the strip's nodes, from C0 (age 0) to C3 (1): what the
    // forecast's drawing and the handles along a strip read.
    const Sc2SplineCurve& now = out.splines.front();
    const bool noisy = desc.sc2.HasNoise();
    for (usize i = 0; i < now.samples.size(); ++i) {
        ForecastNode n;
        n.position = noisy ? now.samples[i] + now.noise[i] : now.samples[i];
        n.noise = noisy ? now.noise[i] : Vector3f{0, 0, 0};
        n.tangent = now.tangents[i];
        n.up = now.up;
        n.halfWidth = now.halfWidths[i];
        n.twist = now.twists[i];
        n.colour = now.colours[i];
        n.age = now.samples.size() > 1 ? static_cast<f32>(i) / static_cast<f32>(now.samples.size() - 1) : 0.0f;
        n.birthU = now.age;
        out.nodes.push_back(n);
    }
    if (!request.cones)
        return true;

    // The start's yaw and pitch waves turn C1; the end's turn C2 and C3. A
    // wave replaces its value: ± amplitude about 0, else the value alone.
    const RibbonState state = poseAt(instants, 0);
    const auto& sp = desc.sc2.spline;
    for (int end = 0; end < 2; ++end) {
        const u32 yawType = end ? sp.waveTypes[SplineWaveChannel::Yaw] : desc.sc2.waveTypes[WaveChannel::Yaw];
        const u32 pitchType = end ? sp.waveTypes[SplineWaveChannel::Pitch] : desc.sc2.waveTypes[WaveChannel::Pitch];
        const f32 a = yawType ? std::abs(end ? state.sc2.splineWaveAmp[SplineWaveChannel::Yaw]
                                             : state.sc2.waveAmp[WaveChannel::Yaw])
                              : 0.0f;
        const f32 b = pitchType ? std::abs(end ? state.sc2.splineWaveAmp[SplineWaveChannel::Pitch]
                                               : state.sc2.waveAmp[WaveChannel::Pitch])
                                : 0.0f;
        if (a <= 0.0f && b <= 0.0f)
            continue;
        const f32 cy = yawType ? 0.0f : end ? state.sc2.splineYawDeg : state.sc2.yawDeg;
        const f32 cp = pitchType ? 0.0f : end ? state.sc2.splinePitchDeg : state.sc2.pitchDeg;
        RibbonDesc still = desc;
        if (end) {
            still.sc2.spline.waveTypes[SplineWaveChannel::Yaw] = 0;
            still.sc2.spline.waveTypes[SplineWaveChannel::Pitch] = 0;
        } else {
            still.sc2.waveTypes[WaveChannel::Yaw] = 0;
            still.sc2.waveTypes[WaveChannel::Pitch] = 0;
        }
        const auto at = [&](f32 yaw, f32 pitch) {
            RibbonState st = state;
            (end ? st.sc2.splineYawDeg : st.sc2.yawDeg) = yaw;
            (end ? st.sc2.splinePitchDeg : st.sc2.pitchDeg) = pitch;
            return SplineAt(still, st, request.splineAge);
        };
        SplineCone& first = out.cones[end ? 1 : 0];
        SplineCone* tip = end ? &out.cones[2] : nullptr;
        const auto keep = [&](const Sc2SplineCurve& c, std::vector<Vector3f> SplineCone::*list) {
            (first.*list).push_back(c.p[end ? 2 : 1]);
            if (tip)
                (tip->*list).push_back(c.p[3]);
        };
        // The rim, corner to corner round the patch, or the one swing.
        constexpr int kSide = 8;
        struct Corner {
            f32 yaw, pitch;
        };
        std::vector<Corner> corners;
        if (a > 0.0f && b > 0.0f)
            corners = {{cy - a, cp - b}, {cy + a, cp - b}, {cy + a, cp + b}, {cy - a, cp + b}, {cy - a, cp - b}};
        else if (a > 0.0f)
            corners = {{cy - a, cp}, {cy + a, cp}};
        else
            corners = {{cy, cp - b}, {cy, cp + b}};
        for (usize k = 0; k + 1 < corners.size(); ++k)
            for (int j = 0; j <= kSide; ++j) {
                if (j == kSide && k + 2 < corners.size())
                    continue;
                const f32 u = static_cast<f32>(j) / kSide;
                keep(at(corners[k].yaw + (corners[k + 1].yaw - corners[k].yaw) * u,
                        corners[k].pitch + (corners[k + 1].pitch - corners[k].pitch) * u),
                     &SplineCone::rim);
            }
        // Each edge's reach, 0° to 180° about the centre.
        for (int edge = 0; edge < 4; ++edge) {
            const bool yawEdge = edge < 2;
            if ((yawEdge && a <= 0.0f) || (!yawEdge && b <= 0.0f))
                continue;
            const f32 sign = edge % 2 == 0 ? -1.0f : 1.0f;
            for (f32 deg = 0.0f; deg <= 180.0f + 1e-3f; deg += kConeStepDeg) {
                const Sc2SplineCurve c = yawEdge ? at(cy + sign * deg, cp) : at(cy, cp + sign * deg);
                first.reach[edge].push_back(c.p[end ? 2 : 1]);
                if (tip)
                    tip->reach[edge].push_back(c.p[3]);
            }
        }
        first.yawAmplitude = a;
        first.pitchAmplitude = b;
        if (tip) {
            tip->yawAmplitude = a;
            tip->pitchAmplitude = b;
        }
        if (request.coneGrid) {
            constexpr int kGrid = 21;
            for (int i = 0; i < kGrid; ++i)
                for (int j = 0; j < kGrid; ++j) {
                    const f32 u = static_cast<f32>(i) / (kGrid - 1), v = static_cast<f32>(j) / (kGrid - 1);
                    keep(at(cy - a + 2.0f * a * u, cp - b + 2.0f * b * v), &SplineCone::grid);
                }
        }
    }
    return true;
}

} // namespace

bool ForecastSc2(const RibbonDesc& desc, const ForecastPoseAt& poseAt, const ForecastRequest& request,
                 const ForecastFields& fields, RibbonForecast& out) {
    out = {};
    if (desc.family != RibbonDesc::Family::Sc2 || !poseAt)
        return false;
    if (desc.sc2.hasSpline)
        return ForecastSplineSc2(desc, poseAt, request, out);
    if (request.steps.empty())
        return false;
    // The replay's three knobs: no pre-roll (the window is the history), the
    // death and the cut moved out, the segment count scaled.
    RibbonDesc replay = desc;
    replay.sc2.replay.catchUp = false;
    replay.sc2.replay.timeOffset = request.timeOffset;
    replay.sc2.replay.extension = (std::max)(request.extension, 1.0f);
    replay.sc2.replay.divisionsScale = request.divisionsScale;
    RibbonEmitter emitter(replay);

    i32 back = 0;
    for (const i32 step : request.steps)
        back += step;
    usize index = 0;
    // The opening seeds both poses, as the live emitter's first frame does.
    emitter.SetState(poseAt(index++, back));
    // Where every segment was after each step, in its own space: a run a step,
    // each in the trail's birth order, so a segment is found by its birth.
    struct Seen {
        f32 birthU;
        Vector3f at;
    };
    std::vector<Seen> seen;
    std::vector<usize> runs;
    if (request.flightLines != 0)
        runs.reserve(request.steps.size() + 1);
    i32 frame = 0;
    // The oldest element the replay held at any step: its front, as each is
    // appended in birth order.
    f32 oldestHeld = 3.0e38f;
    // The sweep's instants, as times before the end, oldest first.
    const u32 snapshots = request.sweepSnapshots;
    std::vector<i32> instants;
    for (u32 k = snapshots; k-- > 0;)
        instants.push_back(snapshots > 1 ? static_cast<i32>(static_cast<i64>(request.sweepSpanMs) * k / snapshots) : 0);
    usize nextInstant = 0;
    std::vector<Sc2Node> snapshot;
    Sc2Cut snapshotCut;
    for (const i32 step : request.steps) {
        back -= step;
        emitter.SetState(poseAt(index++, back));
        emitter.SetForceFieldsSc2(fields.model, fields.world);
        emitter.UpdateSc2At(step, request.endWallMs - back, ++frame);
        emitter.SetForceFieldsSc2({}, {});
        // The first tick, a fresh clock's full step, then carries on as the
        // live emitter's did.
        if (frame == 1 && request.seeded)
            emitter.ApplyReplaySeed(request.seed);
        if (!emitter.Edges().empty())
            oldestHeld = (std::min)(oldestHeld, emitter.Edges().front().birthU);
        while (nextInstant < instants.size() && back <= instants[nextInstant]) {
            emitter.Sc2Nodes(snapshot, snapshotCut, true);
            std::vector<Vector3f> line;
            line.reserve(snapshot.size());
            for (const Sc2Node& n : snapshot)
                line.push_back(n.pos);
            out.sweep.insert(out.sweep.begin(), std::move(line));
            ++nextInstant;
        }
        if (request.flightLines != 0) {
            runs.push_back(seen.size());
            for (const RibbonElement& e : emitter.Edges())
                seen.push_back({e.birthU, emitter.Sc2SegmentPosition(e)});
        }
    }

    const RibbonState& state = emitter.State();
    const Sc2Runtime& runtime = *emitter.Sc2State();
    const bool world = desc.sc2.IsWorldSpace();
    // A local trail lives in the emitter's space; the strip is turned by the
    // emitter as it is now.
    const auto toRender = [&](const Vector3f& p) {
        return world ? p : whiteout::transform_point(p, state.transform);
    };
    out.technique = desc.sc2.simTechnique;
    out.reasons = Sc2TechniqueReasons(desc);
    out.section = Sc2SectionFor(desc.sc2, UsesSmoothFrame(desc.sc2.simTechnique, false));
    out.innerRadius = desc.sc2.innerRadius;
    out.headU = runtime.headU;
    out.missesLive = request.liveOldestU < oldestHeld;

    // The true strip, as the live trail holds it, and before it what the
    // replay kept past the true end.
    std::vector<Sc2Node> truth, all;
    Sc2Cut trueCut, farCut;
    emitter.Sc2Nodes(truth, trueCut, true);
    emitter.Sc2Nodes(all, farCut, false);
    const std::vector<RibbonElement>& edges = emitter.Edges();
    const auto toNode = [](const Sc2Node& n, bool extended) {
        ForecastNode f;
        f.position = n.pos;
        f.tangent = n.tangent;
        f.up = n.up;
        f.halfWidth = n.size;
        f.twist = n.twist;
        f.colour = n.color;
        f.age = n.fAge;
        f.birthU = n.birthU;
        f.extended = extended;
        f.noise = n.noise;
        return f;
    };
    const f32 oldestTrue = truth.empty() ? 3.0e38f : truth.front().birthU;
    out.nodes.reserve(all.size() + truth.size());
    for (const Sc2Node& n : all)
        if (n.birthU < oldestTrue)
            out.nodes.push_back(toNode(n, true));
    // A length-ended strip's oldest true node is the cut, as the live one moves it.
    if (trueCut.node >= 0 && !truth.empty()) {
        out.cut = static_cast<i32>(out.nodes.size());
        out.cutPoint = truth.front().pos;
    }
    for (const Sc2Node& n : truth)
        out.nodes.push_back(toNode(n, false));

    for (const RibbonElement& e : edges) {
        ForecastSegment s;
        s.birth = toRender(e.birthPos);
        s.launch = world ? e.velocity : whiteout::transform_normal(e.velocity, state.transform);
        s.birthU = e.birthU;
        out.segments.push_back(s);
    }
    // Every k-th live segment's flight, newest first.
    const usize lines = request.flightLines;
    const usize k = lines != 0 ? (edges.size() + lines - 1) / lines : 0;
    for (usize i = edges.size(); k > 0 && i-- > 0;) {
        if ((edges.size() - 1 - i) % k != 0)
            continue;
        std::vector<Vector3f> line;
        line.push_back(toRender(edges[i].birthPos));
        runs.push_back(seen.size());
        for (usize r = 0; r + 1 < runs.size(); ++r) {
            const auto begin = seen.begin() + static_cast<std::ptrdiff_t>(runs[r]);
            const auto end = seen.begin() + static_cast<std::ptrdiff_t>(runs[r + 1]);
            const auto at = std::lower_bound(begin, end, edges[i].birthU,
                                             [](const Seen& s, f32 birthU) { return s.birthU < birthU; });
            if (at != end && at->birthU == edges[i].birthU)
                line.push_back(toRender(at->at));
        }
        runs.pop_back();
        out.flightLines.push_back(std::move(line));
    }
    return true;
}

} // namespace whiteout::flakes::renderer::ribbon

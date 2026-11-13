#include "edit/ribbon_forecast_view.h"

#include "edit/effect_clock.h"
#include "edit/effect_gizmo_math.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace rb = renderer::ribbon;

f32 ForecastWindowSeconds(bool lengthEnded, f32 lifetime, f32 maxLength, f32 launchSpeed, f32 routeSpeed) {
    f32 seconds = 2.0f * std::max(lifetime, 0.0f);
    if (lengthEnded) {
        const f32 speed = std::max(std::abs(launchSpeed), std::abs(routeSpeed));
        seconds = speed > 1e-4f ? 2.0f * std::max(maxLength, 0.0f) / speed : kForecastMaxSeconds;
    }
    return std::clamp(seconds, 0.1f, kForecastMaxSeconds);
}

std::vector<i32> ForecastSteps(u32 rate, u64 stepsTaken, f32 seconds, bool held) {
    std::vector<i32> steps;
    const i64 wanted = static_cast<i64>(std::ceil(std::max(seconds, 0.0f) * 1000.0f));
    i64 covered = 0;
    if (held) {
        while (covered < wanted) {
            steps.push_back(kForecastHeldStepMs);
            covered += kForecastHeldStepMs;
        }
        return steps;
    }
    // The clock's own steps, back from the latest: the pattern repeats each
    // second, so before the restart it runs on the same way.
    const u32 r = std::max(rate, 1u);
    for (i64 i = static_cast<i64>(stepsTaken) - 1; covered < wanted; --i) {
        const u64 index = static_cast<u64>(((i % static_cast<i64>(r)) + r) % r);
        const i32 ms = EffectStepMs(r, index);
        steps.push_back(ms);
        covered += ms;
    }
    std::reverse(steps.begin(), steps.end());
    return steps;
}

bool ForecastWindowShort(const rb::RibbonForecast& forecast, f32 openingU, f32 stepSeconds) {
    // A cut strip reached its length inside the window. Otherwise the oldest
    // true node's elder, one emission gap before it, would have been laid
    // before the opening, which the replay never saw.
    if (forecast.missesLive)
        return true;
    const std::vector<rb::ForecastNode>& nodes = forecast.nodes;
    usize oldest = 0;
    while (oldest < nodes.size() && nodes[oldest].extended)
        ++oldest;
    if (forecast.cut >= 0 || oldest >= nodes.size())
        return false;
    const f32 gap = oldest + 1 < nodes.size() ? nodes[oldest + 1].birthU - nodes[oldest].birthU : 0.0f;
    return nodes[oldest].birthU - gap * 1.01f <= openingU + 1.5f * stepSeconds;
}

ForecastDrawing DrawForecast(const rb::RibbonForecast& forecast, const Vector3f& cameraDir) {
    ForecastDrawing out;
    const usize count = forecast.nodes.size();
    if (count < 2)
        return out;
    std::vector<Vector3f> section;
    // Oldest first: the extension, then the true strip from the cut (or the
    // oldest true node) to the head.
    for (usize i = 0; i < count; ++i) {
        const rb::ForecastNode& n = forecast.nodes[i];
        if (n.extended)
            out.extension.push_back(n.position);
        else
            out.centre.push_back(n.position);
        // The dashed run joins the solid one where the true strip begins: the
        // cut, when the strip is cut.
        if (n.extended && i + 1 < count && !forecast.nodes[i + 1].extended)
            out.extension.push_back(forecast.nodes[i + 1].position);
        if (n.extended)
            continue;
        out.ticks.push_back(n.position);
        rb::Sc2SectionPoints(forecast.section, n.position, n.tangent, n.up, n.halfWidth, n.twist,
                             forecast.innerRadius, cameraDir, section);
        if (forecast.section.tube) {
            // The head's ring, and every fourth node's.
            if (i + 1 == count || (count - 1 - i) % 4 == 0)
                out.rings.push_back(section);
        } else if (section.size() == 2) {
            out.top.push_back(section[0]);
            out.bottom.push_back(section[1]);
        }
    }
    if (forecast.cut >= 0)
        out.cut = forecast.cutPoint;
    return out;
}

bool ForecastSettled(const rb::RibbonForecast& forecast, std::span<const Vector3f> live) {
    std::vector<Vector3f> drawn;
    for (const rb::ForecastNode& n : forecast.nodes)
        if (!n.extended)
            drawn.push_back(n.position);
    if (drawn.size() != live.size() || drawn.size() < 2)
        return false;
    f32 length = 0.0f;
    for (usize i = 1; i < live.size(); ++i)
        length += (live[i] - live[i - 1]).length();
    const f32 tolerance = 1e-4f * std::max(length, 1e-3f);
    for (usize i = 0; i < live.size(); ++i)
        if ((drawn[i] - live[i]).length() > tolerance)
            return false;
    return true;
}

namespace {

/// One node a birth, oldest first: the head's twin passed over.
std::vector<usize> OneABirth(const rb::RibbonForecast& f, bool trueOnly) {
    std::vector<usize> at;
    for (usize i = 0; i < f.nodes.size(); ++i) {
        if (trueOnly && f.nodes[i].extended)
            continue;
        if (at.empty() || f.nodes[i].birthU != f.nodes[at.back()].birthU)
            at.push_back(i);
    }
    return at;
}

Vector3f Unit(const Vector3f& v) {
    const f32 length = v.length();
    return length > 1e-9f ? v * (1.0f / length) : Vector3f{0, 0, 0};
}

} // namespace

std::vector<usize> WaveCrests(const rb::RibbonForecast& f, const TrailWave& wave) {
    std::vector<usize> crests;
    if (!Sc2WavePeriodic(wave.type))
        return crests;
    const std::vector<usize> at = OneABirth(f, false);
    std::vector<f32> curve(at.size());
    for (usize k = 0; k < at.size(); ++k)
        curve[k] = Sc2WaveCurveAt(wave.type, wave.frequency, wave.phase, f.nodes[at[k]].birthU);
    for (usize k = at.size() - 1; k-- > 1;)
        if (curve[k] >= curve[k - 1] && curve[k] > curve[k + 1])
            crests.push_back(at[k]);
    return crests;
}

std::optional<usize> HandleCrest(const rb::RibbonForecast& f, std::span<const usize> crests) {
    for (const usize k : crests)
        if (!f.nodes[k].extended && static_cast<i32>(k) != f.cut)
            return k;
    return std::nullopt;
}

std::optional<WaveRuler> WaveRulerFrom(const rb::RibbonForecast& f, const TrailWave& wave, std::span<const usize> crests) {
    if (crests.empty())
        return std::nullopt;
    WaveRuler ruler;
    ruler.from = crests[0];
    if (crests.size() >= 2) {
        ruler.to = crests[1];
        return ruler;
    }
    // Half a period on: the node nearest the trough's birth, older than the crest.
    const f32 period = Sc2WavePeriod(wave.type, wave.frequency);
    if (period <= 0.0f)
        return std::nullopt;
    const f32 trough = f.nodes[ruler.from].birthU - 0.5f * period;
    if (f.nodes.empty() || f.nodes.front().birthU > trough + 0.25f * period)
        return std::nullopt;
    f32 best = 3.0e38f;
    for (usize i = 0; i < ruler.from; ++i)
        if (const f32 gap = std::abs(f.nodes[i].birthU - trough); gap < best) {
            best = gap;
            ruler.to = i;
        }
    ruler.half = true;
    return ruler;
}

std::vector<TrailFinding> FindTrail(const rb::RibbonForecast& f, const TrailFacts& t) {
    std::vector<TrailFinding> out;
    const f32 p = t.lengthEnded ? t.maxLength : t.lifetime;

    // Coarse: segments a cycle below 4, aliased below 2; the fix lays 8.
    if (t.divisions > 0.0f && p > 0.0f)
        for (u32 c = 0; c < t.waves.size(); ++c) {
            const TrailWave& w = t.waves[c];
            const f32 period = Sc2WavePeriod(w.type, w.frequency);
            if (!Sc2WavePeriodic(w.type) || std::abs(w.amplitude) <= 1e-6f || period <= 0.0f)
                continue;
            const f32 perCycle = t.divisions / p * period;
            if (perCycle >= 4.0f)
                continue;
            TrailFinding x;
            x.kind = TrailFindingKind::Coarse;
            x.channel = c;
            x.measure = perCycle;
            x.aliased = perCycle < 2.0f;
            x.fix = 8.0f * p / period;
            out.push_back(x);
        }

    const std::vector<usize> strip = OneABirth(f, true);
    // Edge-on: where a segment's velocity, the width's axis on techniques 0
    // and 2, runs more than 60° off a flat strip's own direction (a tube is
    // round). Seen from a camera, where the section BUILD lays for it stands
    // under half its width across the strip, which is the same angle on a
    // billboard.
    const auto seen = [&](const Vector3f& v) { return t.view ? v - *t.view * v.dot(*t.view) : v; };
    if ((f.technique == rb::SimTechnique::GpuOnly || f.technique == rb::SimTechnique::MixedLength) && !f.section.tube &&
        strip.size() >= 2) {
        f32 total = 0.0f, edgeOn = 0.0f;
        TrailFinding x;
        x.kind = TrailFindingKind::EdgeOn;
        bool open = false;
        for (usize k = 0; k + 1 < strip.size(); ++k) {
            const rb::ForecastNode& a = f.nodes[strip[k]];
            const rb::ForecastNode& b = f.nodes[strip[k + 1]];
            const Vector3f run = seen(b.position - a.position);
            const f32 length = run.length();
            // Where nothing is drawn wide, nothing turns edge-on.
            if (length <= 1e-6f || a.halfWidth <= 1e-6f)
                continue;
            total += length;
            const Vector3f along = run * (1.0f / length);
            bool turned = false;
            if (t.view) {
                std::vector<Vector3f> section;
                rb::Sc2SectionPoints(f.section, a.position, a.tangent, a.up, 1.0f, a.twist, f.innerRadius, *t.view,
                                     section);
                if (section.size() < 2)
                    continue;
                const Vector3f width = section[0] - section[1];
                const Vector3f wide = seen(width);
                turned = (wide - along * wide.dot(along)).length() < 0.5f * width.length();
            } else {
                const f32 lined =
                    0.5f * (std::abs(Unit(seen(a.tangent)).dot(along)) + std::abs(Unit(seen(b.tangent)).dot(along)));
                turned = lined < 0.5f;
            }
            if (turned) {
                edgeOn += length;
                if (open)
                    x.stretches.back().second = strip[k + 1];
                else
                    x.stretches.push_back({strip[k], strip[k + 1]});
            }
            open = turned;
        }
        if (total > 0.0f && edgeOn >= 0.25f * total) {
            x.measure = edgeOn / total;
            out.push_back(std::move(x));
        }
    }

    // Faceted: a length-ended strip of fewer than 6 segments; the fix lays 6.
    if (t.lengthEnded && strip.size() >= 2 && strip.size() - 1 < 6 && t.divisions > 0.0f) {
        TrailFinding x;
        x.kind = TrailFindingKind::Faceted;
        x.measure = static_cast<f32>(strip.size() - 1);
        x.fix = std::ceil(t.divisions * 6.0f / x.measure);
        out.push_back(x);
    }

    // Never reaches its length: an uncut strip shorter than Max Length.
    if (t.lengthEnded && f.cut < 0 && strip.size() >= 2 && t.rowScale > 0.0f) {
        f32 arc = 0.0f;
        for (usize k = 0; k + 1 < strip.size(); ++k)
            arc += (f.nodes[strip[k + 1]].position - f.nodes[strip[k]].position).length();
        const f32 reach = arc / t.rowScale;
        if (reach < 0.98f * t.maxLength) {
            TrailFinding x;
            x.kind = TrailFindingKind::ShortOfLength;
            x.measure = reach;
            x.fix = reach;
            out.push_back(x);
        }
    }

    if (t.billboard && t.twisted) {
        TrailFinding x;
        x.kind = TrailFindingKind::BillboardTwist;
        out.push_back(x);
    }
    return out;
}

f32 SweepSpanSeconds(bool still, bool model, std::span<const f32> wavePeriods, f32 clipSeconds, f32 pathPeriod) {
    f32 span = 0.0f;
    if (still) {
        for (const f32 period : wavePeriods)
            span = std::max(span, period);
    } else {
        span = model ? clipSeconds : pathPeriod;
    }
    return std::min(span > 0.0f ? span : 1.0f, 4.0f);
}

SweepMeasure MeasureSweep(const std::vector<std::vector<Vector3f>>& sweep) {
    SweepMeasure m;
    std::vector<Vector3f> tails;
    for (const std::vector<Vector3f>& line : sweep) {
        if (line.empty())
            continue;
        // Oldest first: the head is the last. The tail as it hangs off the
        // head, so a moving emitter's travel is no sway.
        for (const Vector3f& p : line)
            m.reach = std::max(m.reach, (p - line.back()).length());
        tails.push_back(line.front() - line.back());
    }
    for (usize i = 0; i < tails.size(); ++i)
        for (usize j = i + 1; j < tails.size(); ++j)
            m.sway = std::max(m.sway, (tails[i] - tails[j]).length());
    return m;
}

SweepMeasure MeasureSplineSweep(const std::vector<std::vector<Vector3f>>& sweep) {
    SweepMeasure m = MeasureSweep(sweep);
    for (usize i = 0; i < sweep.size(); ++i)
        for (usize j = i + 1; j < sweep.size(); ++j) {
            const std::vector<Vector3f>& a = sweep[i];
            const std::vector<Vector3f>& b = sweep[j];
            if (a.empty() || a.size() != b.size())
                continue;
            for (usize k = 0; k < a.size(); ++k)
                m.sway = std::max(m.sway, ((a[k] - a.back()) - (b[k] - b.back())).length());
        }
    return m;
}

const rb::RibbonForecast* ForecastCache::Find(const ForecastKey& key) const {
    return valid_ && key == key_ ? &forecast_ : nullptr;
}

void ForecastCache::Store(const ForecastKey& key, rb::RibbonForecast forecast) {
    key_ = key;
    forecast_ = std::move(forecast);
    valid_ = true;
}

void ForecastCache::Grab() {
    if (holding_)
        return;
    holding_ = valid_;
    if (valid_)
        beforeGrab_ = forecast_;
}

void ForecastCache::Release() {
    holding_ = false;
    beforeGrab_ = {};
}

void ForecastCache::Clear() {
    valid_ = false;
    forecast_ = {};
    windowNode_ = ~0u;
    window_ = 0.0f;
    Release();
}

} // namespace whiteout::flakes::edit

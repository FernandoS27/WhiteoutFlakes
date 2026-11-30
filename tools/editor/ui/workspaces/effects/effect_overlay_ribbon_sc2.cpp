// A StarCraft II trail on the Effects stage (EDIT_MODE_SC2_EFFECTS_PLAN.md X8,
// X8b; EDIT_MODE_SC2_EFFECTS_DESIGN.md §12): the forecast, drawn in every tool
// with what it finds, its flight lines and sweep, and the handles of Shape,
// Flight, Waves, Look and Field, each solved against the forecast it was
// grabbed on. EffectOverlay's, in a file of its own.

#include "ui/workspaces/effects/effect_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/anim_channels.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_view.h"
#include "edit/sc2_effect_fields.h"
#include "localization.h"
#include "renderer/effect_inspect.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/effects/effect_overlay_draw.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace rb = renderer::ribbon;
using effect_draw::Dashed;
using effect_draw::kFaint;
using effect_draw::kGuide;
using effect_draw::kShape;
using effect_draw::Polyline;
using RibbonType = decltype(rb::Sc2Section{}.xsec);

using form_kit::T;

/// The forecast's own tools, by slot: Shape, Flight, Waves, Look (5) and
/// Field (6).
constexpr u32 kShapeTool = 0;
constexpr u32 kFlightTool = 1;
constexpr u32 kWavesTool = 2;
constexpr u32 kLookTool = 4;
constexpr u32 kFieldTool = 5;

/// A finding drawn in the strip's amber.
constexpr ImU32 kAmber = IM_COL32(240, 190, 60, 240);

const char* ChannelKey(u32 channel) {
    static constexpr const char* kKeys[] = {"edit.field.yaw", "edit.field.pitch", "edit.field.speed",
                                            "edit.field.size", "edit.field.alpha"};
    return channel < std::size(kKeys) ? kKeys[channel] : "";
}

const char* CurveKey(wem::Sc2WaveCurve type) {
    switch (type) {
    case wem::Sc2WaveCurve::Sine:
        return "edit.wave.sine";
    case wem::Sc2WaveCurve::Cosine:
        return "edit.wave.cosine";
    case wem::Sc2WaveCurve::Sawtooth:
        return "edit.wave.sawtooth";
    case wem::Sc2WaveCurve::Square:
        return "edit.wave.square";
    case wem::Sc2WaveCurve::Random:
        return "edit.wave.random";
    case wem::Sc2WaveCurve::Noise:
        return "edit.wave.noise";
    default:
        return "edit.wave.none";
    }
}

const char* NothingKey(u32 cause) {
    return cause == edit::kNothingDivisions ? "effects.find.nothing.divisions"
           : cause == edit::kNothingInactive ? "effects.find.nothing.inactive"
                                             : "effects.forecast.nothing";
}

/// The trail's five waves, as the record holds them.
std::array<const wem::Sc2Variation*, 5> Waves(const wem::Sc2RibbonEmitterPayload& ribbon) {
    return {&ribbon.yaw, &ribbon.pitch, &ribbon.speed, &ribbon.size, &ribbon.alpha};
}

/// The sweep's span for this trail on this stage (D§12.5).
f32 SweepSpan(const wem::Sc2RibbonEmitterPayload& ribbon, const EffectStage& stage) {
    std::vector<f32> periods;
    for (const wem::Sc2Variation* w : Waves(ribbon))
        if (edit::Sc2WavePeriodic(w->type))
            periods.push_back(edit::Sc2WavePeriod(w->type, w->frequency.initValue));
    const edit::EffectMotion motion = stage.Motion();
    return edit::SweepSpanSeconds(motion == edit::EffectMotion::Still, motion == edit::EffectMotion::Model, periods,
                                  stage.DurationSeconds(), stage.PathPeriod());
}

/// The convex hull of @p p, by Andrew's monotone chain.
std::vector<ImVec2> Hull(std::vector<ImVec2> p) {
    if (p.size() < 3)
        return p;
    std::sort(p.begin(), p.end(), [](const ImVec2& a, const ImVec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    const auto turn = [](const ImVec2& o, const ImVec2& a, const ImVec2& b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::vector<ImVec2> h(2 * p.size());
    usize k = 0;
    for (usize i = 0; i < p.size(); ++i) {
        while (k >= 2 && turn(h[k - 2], h[k - 1], p[i]) <= 0.0f)
            --k;
        h[k++] = p[i];
    }
    for (usize i = p.size() - 1, low = k + 1; i-- > 0;) {
        while (k >= low && turn(h[k - 2], h[k - 1], p[i]) <= 0.0f)
            --k;
        h[k++] = p[i];
    }
    h.resize(k > 0 ? k - 1 : 0);
    return h;
}

Vector3f Normalised(const Vector3f& v, const Vector3f& fallback) {
    const f32 length = v.length();
    return length > 1e-6f ? v * (1.0f / length) : fallback;
}

/// The node a size handle stands on: the head, the mid time's, the true end.
usize NodeAtAge(const rb::RibbonForecast& f, f32 age) {
    usize best = f.nodes.size() - 1;
    f32 bestGap = 1e30f;
    for (usize i = 0; i < f.nodes.size(); ++i) {
        if (f.nodes[i].extended)
            continue;
        const f32 gap = std::abs(f.nodes[i].age - age);
        if (gap < bestGap) {
            bestGap = gap;
            best = i;
        }
    }
    return best;
}

/// The oldest node of the true strip.
usize TrueEnd(const rb::RibbonForecast& f) {
    for (usize i = 0; i < f.nodes.size(); ++i)
        if (!f.nodes[i].extended)
            return i;
    return f.nodes.size() - 1;
}

/// The technique and what chose it (D§12.7): `analytic (length-ended)`,
/// `stepped: noise, terrain`.
std::string TechniqueLine(const rb::RibbonForecast& f) {
    std::string line;
    switch (f.technique) {
    case rb::SimTechnique::MixedLength:
        return std::string(T("effects.forecast.analytic")) + " (" + T("effects.forecast.reason.length") + ")";
    case rb::SimTechnique::MixedTangent:
        return std::string(T("effects.forecast.analytic")) + " (" + T("effects.forecast.reason.tangents") + ")";
    case rb::SimTechnique::Legacy: {
        struct Reason {
            u32 bit;
            const char* key;
        };
        static constexpr Reason kReasons[] = {
            {rb::kForecastForceCpu, "effects.forecast.reason.force_cpu"},
            {rb::kForecastNoise, "effects.forecast.reason.noise"},
            {rb::kForecastForces, "effects.forecast.reason.forces"},
            {rb::kForecastTerrain, "effects.forecast.reason.terrain"},
            {rb::kForecastObjects, "effects.forecast.reason.objects"},
            {rb::kForecastLengthAndTime, "effects.forecast.reason.length_and_time"},
        };
        line = T("effects.forecast.stepped");
        bool first = true;
        for (const Reason& r : kReasons)
            if (f.reasons & r.bit) {
                line += first ? ": " : ", ";
                line += T(r.key);
                first = false;
            }
        return line;
    }
    default:
        return T("effects.forecast.analytic");
    }
}

} // namespace

const rb::RibbonForecast* EffectOverlay::Sc2Forecast(edit::EditSession& session, u32 node, u32 stageNode,
                                                     f32 divisionsScale, edit::ForecastCache* cache) {
    edit::ForecastCache& kept = cache ? *cache : forecast_;
    // Under Hand with the button down the live strip is the stroke (§12.4).
    if (stage_.Handling())
        return nullptr;
    const i32 id = stage_.RuntimeId(node);
    if (id < 0)
        return nullptr;
    // While the stage plays, a forecast a tenth of a second old is drawn: the
    // live strip is what moves; held or edited, every step and drag frame.
    u64 step = stage_.Steps();
    if (stage_.Playing() && !dragging_)
        step -= step % std::max(stage_.Rate() / 10u, 1u);
    // The sweep's instants ride on the forecast that draws the strip.
    const bool sweep = !cache && session.EffectView().sweep;
    const edit::ForecastKey key{session.Generation(), step, node, dragging_, sweep};
    if (const rb::RibbonForecast* hit = kept.Find(key))
        return hit;

    const auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[node].payload);
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    // The route's speed, in the record's units: how fast the bone carries it.
    f32 routeSpeed = 0.0f;
    if (const renderer::model::Actor* actor = service.SceneAt(scene).Actors().Find(stage_.Actor())) {
        const std::vector<Vector3f> route = RouteBack(stageNode, *actor, 0.5f);
        f32 run = 0.0f;
        for (usize i = 1; i < route.size(); ++i)
            run += (route[i] - route[i - 1]).length();
        routeSpeed = run / 0.5f / std::max(unit_, 1e-6f);
    }
    const bool lengthEnded = ribbon.cullMethod == wem::Sc2RibbonCull::Length;
    f32 seconds = std::max(edit::ForecastWindowSeconds(lengthEnded, ribbon.lifetime.initValue,
                                                       ribbon.maxLength.initValue, ribbon.initialSpeed.initValue,
                                                       routeSpeed),
                           kept.WindowOf(node));
    // The sweep's oldest instant needs a whole strip behind it.
    const f32 span = sweep ? SweepSpan(ribbon, stage_) : 0.0f;
    const f32 stepSeconds = 1.0f / static_cast<f32>(std::max(stage_.Rate(), 1u));
    for (;;) {
        rb::ForecastRequest request;
        request.steps = edit::ForecastSteps(stage_.Rate(), stage_.Steps(), seconds + span, dragging_);
        request.divisionsScale = divisionsScale;
        if (cache)
            request.flightLines = 0;
        if (sweep) {
            request.sweepSnapshots = edit::kSweepSnapshots;
            request.sweepSpanMs = static_cast<i32>(span * 1000.0f);
        }
        rb::RibbonForecast out;
        if (!service.ForecastRibbon(scene, stage_.Actor(), id, request, out))
            return nullptr;
        // The window doubles while the strip reaches back to its opening, up
        // to the longest; past it the strip is drawn as far as it reaches.
        if (seconds < edit::kForecastMaxSeconds &&
            edit::ForecastWindowShort(out, out.headU - seconds - span, stepSeconds)) {
            seconds = std::min(seconds * 2.0f, edit::kForecastMaxSeconds);
            continue;
        }
        kept.KeepWindow(node, seconds);
        kept.Store(key, std::move(out));
        return kept.Find(key);
    }
}

void EffectOverlay::BuildSc2Trail(edit::EditSession& session, u32 node, u32 stageNode, const edit::Basis& s,
                                  const ImVec2& pointer, bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[node].payload);
    const u32 tool = session.EffectView().tool;
    const rb::RibbonForecast* forecast = Sc2Forecast(session, node, stageNode);
    report_.node = node;
    report_.findings.clear();
    if (!forecast || forecast->nodes.size() < 2) {
        if (!forecast)
            return;
        // Nothing to draw (§12.8): no segment is laid, Active is off in this
        // clip (unless the stage holds it on), or no motion and no launch.
        const bool always = session.EffectView().emit == edit::EffectEmit::Always || stage_.ForcedAlways();
        edit::TrailFinding nothing;
        nothing.kind = edit::TrailFindingKind::NothingToDraw;
        nothing.channel = ribbon.divisions <= 0.0f ? edit::kNothingDivisions
                          : !always && PlayingValue(session, node, static_cast<u32>(wem::Sc2RibbonProperty::Active),
                                                    ribbon.active.initValue != 0 ? 1.0f : 0.0f) <= 0.0f
                              ? edit::kNothingInactive
                              : edit::kNothingStill;
        report_.findings.push_back(nothing);
        ImVec2 at;
        if (tools::WorldToScreen(projection, s.origin, &at))
            dl->AddText(ImVec2(at.x + 12.0f, at.y + 8.0f), IM_COL32(240, 200, 120, 255), T(NothingKey(nothing.channel)));
        return;
    }
    const rb::RibbonForecast& f = *forecast;

    // What the stage holds now: settled on the forecast, the strip shows
    // through and only the outline is drawn.
    const i32 id = stage_.RuntimeId(node);
    renderer::EffectInspect live;
    bool settled = false;
    if (service.InspectEmitter(scene, stage_.Actor(), renderer::EffectKind::Ribbon, id,
                               service.SceneAt(scene).Camera().GetViewMatrix(), renderer::kInspectEdges, live)) {
        std::vector<Vector3f> positions;
        for (const renderer::EffectInspect::RibbonNode& n : live.ribbonNodes)
            positions.push_back(n.position);
        settled = !dragging_ && edit::ForecastSettled(f, positions);
    }

    const usize count = f.nodes.size();
    const rb::ForecastNode& head = f.nodes.back();
    const usize end = TrueEnd(f);
    const bool lengthEnded = ribbon.cullMethod == wem::Sc2RibbonCull::Length;
    // What the stage plays: a keyed field is dragged as its whole track, from
    // the value at the playhead.
    const auto playing = [&](wem::Sc2RibbonProperty property, f32 rest) {
        return PlayingValue(session, node, static_cast<u32>(property), rest);
    };
    const f32 lifetime = playing(wem::Sc2RibbonProperty::Lifetime, ribbon.lifetime.initValue);
    const f32 maxLength = playing(wem::Sc2RibbonProperty::MaxLength, ribbon.maxLength.initValue);
    const f32 speed = playing(wem::Sc2RibbonProperty::InitialSpeed, ribbon.initialSpeed.initValue);
    const f32 yaw = playing(wem::Sc2RibbonProperty::InitialYaw, ribbon.initialYaw.initValue);
    const f32 pitch = playing(wem::Sc2RibbonProperty::InitialPitch, ribbon.initialPitch.initValue);
    const f32 phase = playing(wem::Sc2RibbonProperty::Overlay, ribbon.overlay.initValue);
    const f32 u = unit_;
    const f32 rowScale = std::max(rb::MaxRowLength(live.emitterWorld), 1e-6f);

    // ---- What the forecast finds (§12.8) ----
    edit::TrailFacts facts;
    facts.lengthEnded = lengthEnded;
    facts.lifetime = lifetime;
    facts.maxLength = maxLength;
    facts.divisions = ribbon.divisions;
    facts.rowScale = rowScale;
    {
        static constexpr wem::Sc2RibbonProperty kAmplitudes[] = {
            wem::Sc2RibbonProperty::YawAmplitude, wem::Sc2RibbonProperty::PitchAmplitude,
            wem::Sc2RibbonProperty::SpeedAmplitude, wem::Sc2RibbonProperty::SizeAmplitude,
            wem::Sc2RibbonProperty::AlphaAmplitude};
        static constexpr wem::Sc2RibbonProperty kFrequencies[] = {
            wem::Sc2RibbonProperty::YawFrequency, wem::Sc2RibbonProperty::PitchFrequency,
            wem::Sc2RibbonProperty::SpeedFrequency, wem::Sc2RibbonProperty::SizeFrequency,
            wem::Sc2RibbonProperty::AlphaFrequency};
        const auto waves = Waves(ribbon);
        for (usize c = 0; c < waves.size(); ++c)
            facts.waves[c] = {waves[c]->type, playing(kAmplitudes[c], waves[c]->amplitude.initValue),
                              playing(kFrequencies[c], waves[c]->frequency.initValue), phase};
    }
    facts.billboard = f.section.xsec == RibbonType::Billboard;
    {
        // Every property has its channel; a twist is set when a clip keys it.
        const u32 twist = edit::PropertyChannel(session.Document().models[session.ModelIndex()], node,
                                                static_cast<u32>(wem::Sc2RibbonProperty::RotationAnimation));
        facts.twisted = ribbon.rotationAnimation.initValue.z != 0.0f ||
                        (twist != edit::kNoChannel &&
                         edit::ClipsKeying(session.Document(), session.ModelIndex(), twist).Keyed());
    }
    facts.view = projection.forward;
    report_.findings = edit::FindTrail(f, facts);
    const auto found = [&](edit::TrailFindingKind kind) {
        return std::find_if(report_.findings.begin(), report_.findings.end(),
                            [&](const edit::TrailFinding& x) { return x.kind == kind; });
    };
    const bool coarse = found(edit::TrailFindingKind::Coarse) != report_.findings.end();
    const bool faceted = found(edit::TrailFindingKind::Faceted) != report_.findings.end();

    // ---- The forecast, in every tool (§12.4) ----
    const edit::ForecastDrawing d = edit::DrawForecast(f, projection.forward);
    const Vector4f ink = kShape;
    if (const rb::RibbonForecast* before = forecast_.BeforeGrab(); before && dragging_) {
        const edit::ForecastDrawing was = edit::DrawForecast(*before, projection.forward);
        Polyline(overlay, was.centre, Vector4f{kGuide.x, kGuide.y, kGuide.z, 0.6f});
    }
    if (!settled)
        Polyline(overlay, d.centre, ink);
    for (usize i = 1; i < d.extension.size(); ++i)
        Dashed(overlay, d.extension[i - 1], d.extension[i], kFaint);
    // The edges in the strip's colour, the ink where it is too faint to see.
    const auto edgeColour = [&](usize n) {
        const Vector4f c = f.nodes[std::min(n, f.nodes.size() - 1)].colour;
        return c.w < 0.25f ? kFaint : Vector4f{c.x, c.y, c.z, std::max(c.w, 0.6f)};
    };
    for (usize i = 1; i < d.top.size(); ++i) {
        overlay.AddLine(d.top[i - 1], d.top[i], edgeColour(i));
        overlay.AddLine(d.bottom[i - 1], d.bottom[i], edgeColour(i));
    }
    for (const std::vector<Vector3f>& ring : d.rings)
        for (usize i = 0; i < ring.size(); ++i)
            overlay.AddLine(ring[i], ring[(i + 1) % ring.size()], ink);
    if (!settled || coarse || faceted)
        for (const Vector3f& tick : d.ticks) {
            ImVec2 at;
            if (tools::WorldToScreen(projection, tick, &at))
                dl->AddCircleFilled(at, coarse || faceted ? 3.0f : 2.0f,
                                    coarse || faceted ? kAmber : IM_COL32(240, 150, 70, 220));
        }
    if (d.cut) {
        ImVec2 at;
        if (tools::WorldToScreen(projection, *d.cut, &at))
            dl->AddLine(ImVec2(at.x - 6.0f, at.y - 6.0f), ImVec2(at.x + 6.0f, at.y + 6.0f), IM_COL32(240, 150, 70, 255),
                        2.0f);
    }

    // ---- The findings, drawn where they happen ----
    // The wave as authored beside a coarse one: the strip at 8 × Divisions, dotted.
    if (coarse)
        if (const rb::RibbonForecast* authored = Sc2Forecast(session, node, stageNode, 8.0f, &authored_))
            for (const rb::ForecastNode& n : authored->nodes) {
                ImVec2 at;
                if (!n.extended && tools::WorldToScreen(projection, n.position, &at))
                    dl->AddCircleFilled(at, 1.5f, kAmber);
            }
    // Edge-on: the stretches hatched.
    if (const auto edgeOn = found(edit::TrailFindingKind::EdgeOn); edgeOn != report_.findings.end())
        for (const auto& [first, last] : edgeOn->stretches)
            for (usize i = first; i <= last && i < count; ++i) {
                ImVec2 at;
                if (tools::WorldToScreen(projection, f.nodes[i].position, &at))
                    dl->AddLine(ImVec2(at.x - 5.0f, at.y + 5.0f), ImVec2(at.x + 5.0f, at.y - 5.0f), kAmber, 1.5f);
            }
    // Never reaches its length: where Max Length would end it, on along the strip.
    if (const auto shortOf = found(edit::TrailFindingKind::ShortOfLength); shortOf != report_.findings.end() && end + 1 < count) {
        const Vector3f from = f.nodes[end].position;
        const Vector3f on = Normalised(from - f.nodes[end + 1].position, s.z);
        const Vector3f to = from + on * ((maxLength - shortOf->measure) * rowScale);
        Dashed(overlay, from, to, kFaint);
        ImVec2 at;
        if (tools::WorldToScreen(projection, to, &at))
            dl->AddLine(ImVec2(at.x - 6.0f, at.y - 6.0f), ImVec2(at.x + 6.0f, at.y + 6.0f), kAmber, 2.0f);
    }

    // ---- Flight lines and Sweep, rows of the viewport (§12.5) ----
    const edit::EffectViewOptions& view = session.EffectView();
    if (view.flightLines)
        for (const std::vector<Vector3f>& flight : f.flightLines)
            Polyline(overlay, flight, kGuide);
    if (view.sweep && !f.sweep.empty()) {
        std::vector<ImVec2> seen;
        for (const std::vector<Vector3f>& strip : f.sweep) {
            Polyline(overlay, strip, Vector4f{kFaint.x, kFaint.y, kFaint.z, 0.3f});
            for (const Vector3f& p : strip) {
                ImVec2 at;
                if (tools::WorldToScreen(projection, p, &at))
                    seen.push_back(at);
            }
        }
        const std::vector<ImVec2> hull = Hull(std::move(seen));
        if (hull.size() >= 3)
            dl->AddPolyline(hull.data(), static_cast<int>(hull.size()), IM_COL32(240, 150, 70, 110), ImDrawFlags_Closed, 1.0f);
        const edit::SweepMeasure m = edit::MeasureSweep(f.sweep);
        char text[160];
        std::snprintf(text, sizeof(text), T("effects.sweep.readout"), static_cast<double>(m.reach / u),
                      static_cast<double>(m.sway / u), static_cast<double>(SweepSpan(ribbon, stage_)));
        ImVec2 at;
        if (tools::WorldToScreen(projection, head.position, &at))
            dl->AddText(ImVec2(at.x + 14.0f, at.y + 6.0f), IM_COL32(236, 238, 244, 220), text);
    }

    std::vector<Handle> handles;
    f32 values[static_cast<usize>(Field::Count)] = {};

    // ---- Shape (1): the tail and the spacing (§12.6) ----
    if (tool == kShapeTool) {
        const Vector3f tail = f.cut >= 0 ? f.cutPoint : f.nodes[end].position;
        handles.push_back({lengthEnded ? Field::Sc2MaxLength : Field::Sc2TrailLife, tail, {}, false, Mark::Diamond});
        if (const i32 tick = edit::FirstTickBehindHead(f); tick >= 0)
            handles.push_back({Field::Sc2Divisions, f.nodes[static_cast<usize>(tick)].position, {}, false, Mark::Dot});
        // With Lifetime on (0x1000), the age's cut too, dashed (§12.6).
        if ((ribbon.flags & 0x1000u) != 0)
            for (usize i = 0; i + 1 < count; ++i)
                if (edit::ForecastAge(f, i) >= lifetime && edit::ForecastAge(f, i + 1) < lifetime) {
                    std::vector<Vector3f> across;
                    rb::Sc2SectionPoints(f.section, f.nodes[i].position, f.nodes[i].tangent, f.nodes[i].up,
                                         std::max(f.nodes[i].halfWidth, 0.05f * u), 0.0f, f.innerRadius,
                                         projection.forward, across);
                    if (across.size() >= 2)
                        Dashed(overlay, across[0], across[1], ink);
                }
        // The cost: segments, and the triangles they make.
        const usize kept = count - end;
        const usize triangles = (kept > 0 ? kept - 1 : 0) * 2 * (f.section.tube ? f.section.ringEdges : 1);
        char text[160];
        std::snprintf(text, sizeof(text), T("effects.forecast.cost"), static_cast<u32>(kept), static_cast<u32>(triangles));
        ImVec2 at;
        if (tools::WorldToScreen(projection, head.position, &at)) {
            dl->AddText(ImVec2(at.x + 14.0f, at.y - 30.0f), IM_COL32(236, 238, 244, 230), text);
            dl->AddText(ImVec2(at.x + 14.0f, at.y - 16.0f), IM_COL32(200, 204, 214, 200), TechniqueLine(f).c_str());
        }
    }
    values[static_cast<u8>(Field::Sc2TrailLife)] = lifetime;
    values[static_cast<u8>(Field::Sc2MaxLength)] = maxLength;
    values[static_cast<u8>(Field::Sc2Divisions)] = ribbon.divisions;

    // ---- Flight (2): the launch, the segments' flights, gravity, drag ----
    const bool swap = (ribbon.flags & 0x8000u) != 0;
    const f32 mass = ribbon.mass > 0.0f ? ribbon.mass : 1.0f;
    const f32 drag = std::max(ribbon.drag, 0.01f);
    const Vector3f localLaunch = edit::RibbonLaunchDir(yaw, pitch, swap);
    const Vector3f launch = Normalised(s.x * localLaunch.x + s.y * localLaunch.y + s.z * localLaunch.z, s.z);
    const rb::ForecastSegment* oldest = f.segments.empty() ? nullptr : &f.segments.front();
    if (view.flightLines && tool != kFlightTool)
        overlay.AddLine(head.position, head.position + launch * std::max(std::abs(speed) * u * 0.25f, 0.5f * u), ink);
    if (tool == kFlightTool) {
        const f32 reach = std::max(std::abs(speed) * u * 0.25f, 0.5f * u);
        const Vector3f tip = head.position + launch * reach;
        overlay.AddLine(head.position, tip, ink);
        handles.push_back({Field::Sc2LaunchAim, tip, {}, false, Mark::Diamond});
        // The newest and the oldest segment's flights.
        if (!f.flightLines.empty())
            Polyline(overlay, f.flightLines.front(), kGuide);
        if (f.flightLines.size() > 1)
            Polyline(overlay, f.flightLines.back(), kGuide);
        if (oldest && !f.flightLines.empty()) {
            const Vector3f now = f.flightLines.back().back();
            const Vector3f dir = Normalised(oldest->launch, launch);
            handles.push_back({Field::Sc2LaunchSpeed, now, {}, false, Mark::Arrow, {}, dir});
            handles.push_back({Field::Sc2LaunchGravity, now + Vector3f{0, 0, -0.5f * u}, {}, false, Mark::Arrow, {},
                               Vector3f{0, 0, -1}});
            // Drag's asymptote, once the segments come within a fifth of it.
            const f32 asymptote = edit::RibbonAsymptote(std::abs(speed) * u, mass, drag);
            const f32 flown = (now - oldest->birth).length();
            if (asymptote > 1e-4f && flown >= 0.8f * asymptote) {
                const Vector3f bar = oldest->birth + dir * asymptote;
                Dashed(overlay, oldest->birth, bar, kFaint);
                handles.push_back({Field::Sc2LaunchDrag, bar, {}, false, Mark::Bar, {}, dir});
            }
        }
    }
    // ---- Waves (3): each yaw or pitch wave's crests and ruler, a noise or
    // random wave's fan (§12.6) ----
    const edit::TrailWave* aimWaves = &facts.waves[0];
    if (tool == kWavesTool) {
        const bool alt = ImGui::GetIO().KeyAlt;
        ImVec2 plate;
        const bool plated = tools::WorldToScreen(projection, head.position, &plate);
        f32 line = -30.0f;
        for (u32 c = 0; c < 2; ++c) {
            const edit::TrailWave& w = aimWaves[c];
            if (w.type == wem::Sc2WaveCurve::None)
                continue;
            char text[192];
            if (edit::Sc2WavePeriodic(w.type)) {
                const std::vector<usize> crests = edit::WaveCrests(f, w);
                for (const usize k : crests) {
                    ImVec2 at;
                    if (tools::WorldToScreen(projection, f.nodes[k].position, &at))
                        dl->AddTriangle(ImVec2(at.x, at.y - 6.0f), ImVec2(at.x - 4.0f, at.y - 12.0f),
                                        ImVec2(at.x + 4.0f, at.y - 12.0f), IM_COL32(240, 150, 70, 160));
                }
                if (const std::optional<usize> handled = edit::HandleCrest(f, crests)) {
                    const usize crest = *handled;
                    const auto segment = std::find_if(f.segments.begin(), f.segments.end(), [&](const rb::ForecastSegment& g) {
                        return g.birthU == f.nodes[crest].birthU;
                    });
                    // Alt on the crest: Phase, which moves every wave.
                    if (segment != f.segments.end()) {
                        const Field field = alt ? Field::Sc2WavePhase : c == 1 ? Field::Sc2PitchCrest : Field::Sc2YawCrest;
                        handles.push_back({field, f.nodes[crest].position, {}, c == 1, Mark::Diamond});
                        if (!dragging_) {
                            grabWaves_[c].birth = segment->birth;
                            grabWaves_[c].age = f.headU - segment->birthU;
                            grabWaves_[c].birthU = segment->birthU;
                            grabWaves_[c].curve = edit::Sc2WaveCurveAt(w.type, w.frequency, w.phase, segment->birthU);
                        }
                    }
                    const std::vector<usize> from(std::find(crests.begin(), crests.end(), crest), crests.end());
                    if (const std::optional<edit::WaveRuler> ruler = edit::WaveRulerFrom(f, w, from)) {
                        const Vector3f a = f.nodes[ruler->from].position, b = f.nodes[ruler->to].position;
                        Dashed(overlay, a, b, kGuide);
                        handles.push_back({c == 1 ? Field::Sc2PitchPeriod : Field::Sc2YawPeriod, b, {}, false, Mark::Bar,
                                           {}, Normalised(b - a, s.z)});
                        if (!dragging_)
                            grabWaves_[c].half = ruler->half;
                    }
                }
                if (!dragging_) {
                    grabWaves_[c].type = w.type;
                    grabWaves_[c].frequency = w.frequency;
                }
                const f32 period = edit::Sc2WavePeriod(w.type, w.frequency);
                const f32 p = lengthEnded ? maxLength : lifetime;
                const f32 span = f.headU - f.nodes[end].birthU;
                std::snprintf(text, sizeof(text), T("effects.waves.readout"), T(ChannelKey(c)), T(CurveKey(w.type)),
                              static_cast<double>(w.amplitude), static_cast<double>(period),
                              static_cast<double>(period > 0.0f ? span / period : 0.0f),
                              static_cast<double>(p > 0.0f ? ribbon.divisions / p * period : 0.0f));
            } else {
                // A noise or random wave: a fan at ± amplitude from the head,
                // as far as the strip reaches.
                const f32 reach = std::max(edit::ForecastArc(f, end), 0.25f * u);
                for (const f32 sign : {1.0f, -1.0f}) {
                    const Vector3f local = edit::RibbonLaunchDir(c == 0 ? yaw + sign * w.amplitude : yaw,
                                                                 c == 1 ? pitch + sign * w.amplitude : pitch, swap);
                    const Vector3f tip = head.position + Normalised(s.x * local.x + s.y * local.y + s.z * local.z, s.z) * reach;
                    Dashed(overlay, head.position, tip, kGuide);
                    if (sign > 0.0f)
                        handles.push_back({c == 1 ? Field::Sc2PitchFan : Field::Sc2YawFan, tip, {}, false, Mark::Dot});
                }
                if (!dragging_)
                    grabFanFrom_ = head.position;
                std::snprintf(text, sizeof(text), T("effects.waves.readout.fan"), T(ChannelKey(c)), T(CurveKey(w.type)),
                              static_cast<double>(std::abs(w.amplitude)));
            }
            if (plated) {
                dl->AddText(ImVec2(plate.x + 14.0f, plate.y + line), IM_COL32(236, 238, 244, 230), text);
                line += 14.0f;
            }
        }
    }
    values[static_cast<u8>(Field::Sc2YawCrest)] = aimWaves[0].amplitude;
    values[static_cast<u8>(Field::Sc2PitchCrest)] = aimWaves[1].amplitude;
    values[static_cast<u8>(Field::Sc2YawFan)] = std::abs(aimWaves[0].amplitude);
    values[static_cast<u8>(Field::Sc2PitchFan)] = std::abs(aimWaves[1].amplitude);
    values[static_cast<u8>(Field::Sc2YawPeriod)] = aimWaves[0].frequency;
    values[static_cast<u8>(Field::Sc2PitchPeriod)] = aimWaves[1].frequency;
    values[static_cast<u8>(Field::Sc2WavePhase)] = phase;
    // The phase is the trail's: its readout names every wave it moves.
    if (!dragging_) {
        phaseMoves_.clear();
        const auto waves = Waves(ribbon);
        for (usize c = 0; c < waves.size(); ++c)
            if (waves[c]->type != wem::Sc2WaveCurve::None)
                phaseMoves_ += std::string(phaseMoves_.empty() ? "" : ", ") + T(ChannelKey(static_cast<u32>(c)));
    }

    // ---- Field (6): the noise's tube round the strip as it was before noise,
    // muted at the head by Edge; the segments' bounces (§12.6) ----
    const f32 edge = ribbon.noiseEdge;
    const auto mute = [&](f32 t) { return edge > 0.0f && t < edge ? t / edge : 1.0f; };
    if (tool == kFieldTool) {
        std::vector<Vector3f> line;
        for (usize i = end; i < count; ++i)
            line.push_back(f.nodes[i].position - f.nodes[i].noise);
        Polyline(overlay, line, kFaint);
        const auto ring = [&](const Vector3f& centre, const Vector3f& axis, f32 radius) {
            const Vector3f a = Normalised(cross(axis, std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0}), s.x);
            const Vector3f b = cross(axis, a);
            constexpr u32 kSides = 16;
            for (u32 k = 0; k < kSides; ++k) {
                const f32 t0 = 6.28318531f * static_cast<f32>(k) / kSides, t1 = 6.28318531f * static_cast<f32>(k + 1) / kSides;
                overlay.AddLine(centre + (a * std::cos(t0) + b * std::sin(t0)) * radius,
                                centre + (a * std::cos(t1) + b * std::sin(t1)) * radius, kFaint);
            }
        };
        for (usize i = end; i < count; i += 3) {
            const rb::ForecastNode& n = f.nodes[i];
            if (const f32 r = ribbon.noiseAmplitude * u * mute(n.age); r > 1e-5f)
                ring(n.position - n.noise, Normalised(n.tangent, s.z), r);
        }
        // Amplitude on the tail's ring, facing the eye; Edge where the mute ends.
        const rb::ForecastNode& tail = f.nodes[end];
        const Vector3f axis = Normalised(tail.tangent, s.z);
        const Vector3f side = Normalised(cross(axis, projection.forward), s.x);
        const f32 tailMute = mute(tail.age);
        Handle amplitude{Field::Sc2NoiseAmplitude,
                         tail.position - tail.noise + side * std::max(ribbon.noiseAmplitude * u * tailMute, 0.05f * u),
                         {}, false, Mark::Dot};
        amplitude.centre = tail.position - tail.noise;
        amplitude.up = axis;
        handles.push_back(amplitude);
        const usize muted = NodeAtAge(f, edge);
        handles.push_back({Field::Sc2NoiseEdge, f.nodes[muted].position - f.nodes[muted].noise, {}, false, Mark::Bar, {},
                           Normalised(f.nodes[muted].tangent, s.z)});
        if (!dragging_)
            grabNoiseMute_ = tailMute;
        // Where a colliding segment's flight turns back up off the ground.
        if ((ribbon.flags & 0x2u) != 0)
            for (const std::vector<Vector3f>& flight : f.flightLines)
                for (usize i = 1; i + 1 < flight.size(); ++i)
                    if (flight[i].z <= flight[i - 1].z && flight[i + 1].z > flight[i].z + 1e-4f * u) {
                        ImVec2 at;
                        if (tools::WorldToScreen(projection, flight[i], &at))
                            dl->AddCircle(at, 4.0f, kAmber, 12, 1.5f);
                    }
    }
    values[static_cast<u8>(Field::Sc2NoiseAmplitude)] = ribbon.noiseAmplitude;
    values[static_cast<u8>(Field::Sc2NoiseEdge)] = edge;

    values[static_cast<u8>(Field::Sc2LaunchAim)] = yaw;
    values[static_cast<u8>(Field::Sc2LaunchSpeed)] = speed;
    values[static_cast<u8>(Field::Sc2LaunchGravity)] = ribbon.gravity;
    values[static_cast<u8>(Field::Sc2LaunchDrag)] = ribbon.drag;

    // ---- Look (5): the section at the head, the widths, the twist ----
    std::vector<Vector3f> section;
    const auto across = [&](const rb::ForecastNode& n, f32 twist) {
        rb::Sc2SectionPoints(f.section, n.position, n.tangent, n.up, n.halfWidth, twist, f.innerRadius,
                             projection.forward, section);
        return section;
    };
    if (tool == kLookTool) {
        const f32 midTime = edit::MidIsOff(ribbon.sizeMidTime) ? edit::kMidOff : ribbon.sizeMidTime;
        struct Bar {
            usize node;
            Field field;
        };
        const Bar bars[] = {{count - 1, Field::Sc2SizeStart}, {NodeAtAge(f, midTime), Field::Sc2SizeMiddle},
                            {end, Field::Sc2SizeEnd}};
        for (const Bar& bar : bars) {
            const rb::ForecastNode& n = f.nodes[bar.node];
            const std::vector<Vector3f> points = across(n, n.twist);
            if (points.empty())
                continue;
            if (f.section.tube)
                for (usize i = 0; i < points.size(); ++i)
                    overlay.AddLine(points[i], points[(i + 1) % points.size()], ink);
            else if (points.size() == 2)
                overlay.AddLine(points[0], points[1], ink);
            Handle h{bar.field, points[0], {}, false, Mark::Bar};
            h.centre = n.position;
            h.across = Normalised(points[0] - n.position, s.y);
            h.up = h.across;
            handles.push_back(h);
        }
        // The mid time, along the strip.
        const usize mid = NodeAtAge(f, midTime);
        handles.push_back({Field::Sc2SizeMidTime, f.nodes[mid].position, {}, false, Mark::Dot});
        // The section's sides, and a star's inner points, at the head's ring.
        if (f.section.tube) {
            const std::vector<Vector3f> ring = across(head, head.twist);
            const Vector3f t = Normalised(head.tangent, s.z);
            const usize perEdge = f.section.xsec == RibbonType::Star ? 2 : 1;
            if (ring.size() > perEdge) {
                Handle notch{Field::Sc2Edges, ring[perEdge % ring.size()], {}, false, Mark::Dot};
                notch.centre = head.position;
                notch.up = t;
                notch.across = Normalised(ring[0] - head.position, s.y);
                handles.push_back(notch);
            }
            if (perEdge == 2 && !ring.empty()) {
                Handle inner{Field::Sc2Section, ring[0], {}, false, Mark::Dot, {}, t};
                handles.push_back(inner);
                if (!dragging_) {
                    grabFrame_ = s;
                    grabFrame_.origin = head.position;
                    grabSectionSize_ = std::max(head.halfWidth, 1e-6f);
                }
            }
        }
        // The end's twist, on a planar strip or a tube.
        if (f.section.xsec != RibbonType::Billboard) {
            const rb::ForecastNode& tail = f.nodes[end];
            const std::vector<Vector3f> flat = across(tail, 0.0f);
            const std::vector<Vector3f> turned = across(tail, tail.twist);
            if (!flat.empty() && !turned.empty()) {
                Handle twist{Field::Sc2Twist, turned[0], {}, false, Mark::Dot};
                twist.centre = tail.position;
                twist.up = Normalised(tail.tangent, s.z);
                twist.across = Normalised(flat[0] - tail.position, s.y);
                handles.push_back(twist);
            }
        }
    }
    values[static_cast<u8>(Field::Sc2SizeStart)] = ribbon.sizeAnimation.initValue.x;
    values[static_cast<u8>(Field::Sc2SizeMiddle)] = ribbon.sizeAnimation.initValue.y;
    values[static_cast<u8>(Field::Sc2SizeEnd)] = ribbon.sizeAnimation.initValue.z;
    values[static_cast<u8>(Field::Sc2SizeMidTime)] = ribbon.sizeMidTime;
    values[static_cast<u8>(Field::Sc2Twist)] = ribbon.rotationAnimation.initValue.z;
    values[static_cast<u8>(Field::Sc2Edges)] = static_cast<f32>(ribbon.edges);
    values[static_cast<u8>(Field::Sc2Section)] = ribbon.innerRadius;

    // What each handle solves against: the forecast and the launch as they
    // stand at the grab.
    // The tail solves on the forecast as it refreshes; every other handle on
    // the one it was grabbed on.
    if (dragging_ && (held_.field == Field::Sc2TrailLife || held_.field == Field::Sc2MaxLength))
        grabForecast_ = f;
    if (!dragging_) {
        grabForecast_ = f;
        if (tool != kLookTool)
            grabFrame_ = s;
        grabFlight_.forward = projection.forward;
        grabFlight_.lifespan = lengthEnded ? maxLength : lifetime;
        grabRowScale_ = rowScale;
        grabMass_ = mass;
        grabDrag_ = drag;
        grabLaunchSpeed_ = speed;
        grabGravity_ = ribbon.gravity;
        grabSwap_ = swap;
        grabPitch_ = pitch;
        grabLaunchDir_ = launch;
        if (oldest) {
            grabSegmentBirth_ = oldest->birth;
            grabSegmentAge_ = f.headU - oldest->birthU;
            grabLaunchDir_ = Normalised(oldest->launch, launch);
        }
        grabSecond_ = pitch; // the aim's other half
        grabTrailYaw_ = yaw;
        grabPhase_ = phase;
        grabToLocal_ = Matrix44f::inverse(live.emitterWorld);
    }
    const i32 hot = PickHandle(handles, pointer, offered, projection);
    RunHandles(session, node, handles, hot, pointer, offered, projection, values);
}

} // namespace whiteout::flakes

// A StarCraft II spline ribbon on the Effects stage (EDIT_MODE_SC2_EFFECTS_PLAN.md
// X8c, EDIT_MODE_SC2_EFFECTS_DESIGN.md §13): the runtime's own curve in every
// tool; Curve's four points, moved through the maps the runtime took them by;
// the cones Waves draws its waves turning them through, and their sweep; Look
// and Field along the curve. EffectOverlay's, in a file of its own.

#include "ui/workspaces/effects/effect_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/anim_channels.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_view.h"
#include "edit/node_edits.h"
#include "edit/sc2_effect_fields.h"
#include "localization.h"
#include "renderer/effect_inspect.h"
#include "renderer/render_service.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/effects/effect_overlay_draw.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <algorithm>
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

using form_kit::T;

/// A spline's tools, by slot: Curve, Waves, Look (5) and Field (6).
constexpr u32 kCurveTool = 0;
constexpr u32 kWavesTool = 2;
constexpr u32 kLookTool = 4;
constexpr u32 kFieldTool = 5;

Vector3f Normalised(const Vector3f& v, const Vector3f& fallback) {
    const f32 length = v.length();
    return length > 1e-6f ? v * (1.0f / length) : fallback;
}

/// The curve's sample nearest the parameter @p t.
usize SampleAt(const rb::RibbonForecast& f, f32 t) {
    const usize last = f.nodes.size() - 1;
    return std::min(static_cast<usize>(std::lround(std::clamp(t, 0.0f, 1.0f) * static_cast<f32>(last))), last);
}

/// The sweep's span (D§13.2): one period of the slowest periodic wave on
/// either end, or a second for random and noise.
f32 SplineSweepSpan(const wem::Sc2RibbonEmitterPayload& ribbon) {
    f32 span = 0.0f;
    const wem::Sc2RibbonSplinePoint& point = ribbon.splinePoints.front();
    for (const wem::Sc2Variation* w : {&ribbon.yaw, &ribbon.pitch, &ribbon.speed, &point.yawVariation,
                                       &point.pitchVariation, &point.velocityVariation})
        if (edit::Sc2WavePeriodic(w->type))
            span = std::max(span, edit::Sc2WavePeriod(w->type, w->frequency.initValue));
    return std::min(span > 0.0f ? span : 1.0f, 4.0f);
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

/// The point on @p reach at @p amplitude degrees, between its 5° samples.
Vector3f AlongReach(const std::vector<Vector3f>& reach, f32 amplitude) {
    const f32 at = std::clamp(amplitude / rb::kConeStepDeg, 0.0f, static_cast<f32>(reach.size() - 1));
    const usize i = std::min(static_cast<usize>(at), reach.size() - 1);
    const usize j = std::min(i + 1, reach.size() - 1);
    return reach[i] + (reach[j] - reach[i]) * (at - static_cast<f32>(i));
}

} // namespace

const rb::RibbonForecast* EffectOverlay::Sc2SplineForecast(edit::EditSession& session, u32 node, bool waves) {
    const i32 id = stage_.RuntimeId(node);
    if (id < 0)
        return nullptr;
    // While the stage plays, a curve a tenth of a second old is drawn; held or
    // edited, every step and drag frame.
    u64 step = stage_.Steps();
    if (stage_.Playing() && !dragging_)
        step -= step % std::max(stage_.Rate() / 10u, 1u);
    const edit::ForecastKey key{session.Generation(), step, node, dragging_, waves};
    if (const rb::RibbonForecast* hit = forecast_.Find(key))
        return hit;
    const auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[node].payload);
    rb::ForecastRequest request;
    request.cones = waves;
    if (waves) {
        request.sweepSnapshots = edit::kSweepSnapshots;
        request.sweepSpanMs = static_cast<i32>(SplineSweepSpan(ribbon) * 1000.0f);
    }
    rb::RibbonForecast out;
    if (!ctx_.app.Service().ForecastRibbon(stage_.ViewScene(), stage_.Actor(), id, request, out))
        return nullptr;
    forecast_.Store(key, std::move(out));
    return forecast_.Find(key);
}

void EffectOverlay::BuildSc2Spline(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                                   bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[node].payload);
    const u32 tool = session.EffectView().tool;
    report_.node = node;
    report_.findings.clear();
    const rb::RibbonForecast* forecast = Sc2SplineForecast(session, node, tool == kWavesTool);
    if (!forecast || forecast->splines.empty() || forecast->nodes.size() < 2 || ribbon.splinePoints.empty())
        return;
    const rb::RibbonForecast& f = *forecast;
    const rb::Sc2SplineCurve& curve = f.splines.front();
    const wem::Sc2RibbonSplinePoint& point = ribbon.splinePoints.front();
    const usize count = f.nodes.size();
    const f32 u = unit_;
    const auto playing = [&](wem::Sc2RibbonProperty property, f32 rest) {
        return PlayingValue(session, node, static_cast<u32>(property), rest);
    };

    // ---- The curve, in every tool (§13.1): as BUILD lays it; beside it, when
    // gravity or a field makes it sag, the curve at rest, dashed ----
    const edit::ForecastDrawing d = edit::DrawForecast(f, projection.forward);
    Polyline(overlay, d.centre, kShape);
    for (usize i = 1; i < d.top.size(); ++i) {
        const Vector4f c = f.nodes[std::min(i, count - 1)].colour;
        const Vector4f edge = c.w < 0.25f ? kFaint : Vector4f{c.x, c.y, c.z, std::max(c.w, 0.6f)};
        overlay.AddLine(d.top[i - 1], d.top[i], edge);
        overlay.AddLine(d.bottom[i - 1], d.bottom[i], edge);
    }
    for (const std::vector<Vector3f>& ring : d.rings)
        for (usize i = 0; i < ring.size(); ++i)
            overlay.AddLine(ring[i], ring[(i + 1) % ring.size()], kShape);
    for (usize i = 1; i < curve.rest.size(); ++i)
        Dashed(overlay, curve.rest[i - 1], curve.rest[i], kFaint);

    std::vector<Handle> handles;
    f32 values[static_cast<usize>(Field::Count)] = {};

    // ---- Curve (1): the two control lines, the four points, the end bone ----
    const bool shift = ImGui::GetIO().KeyShift;
    if (tool == kCurveTool) {
        Dashed(overlay, curve.p[0], curve.p[1], kShape);
        Dashed(overlay, curve.p[3], curve.p[2], kShape);
        handles.push_back({Field::Sc2SplineStart, curve.p[0], {}, false, Mark::Dot});
        handles.push_back({shift ? Field::Sc2SplineStartFactor : Field::Sc2SplineStartTangent, curve.p[1], {}, false,
                           Mark::Diamond});
        handles.push_back({shift ? Field::Sc2SplineEndFactor : Field::EndTangent, curve.p[2], {}, false, Mark::Diamond});
        handles.push_back({Field::Sc2SplineEnd, curve.p[3], {}, false, Mark::Dot});
        // The end bone's beacon, where its frame stands; Pick end… beside it.
        const Vector3f bone = transform_point(Vector3f{0, 0, 0}, curve.from[3]);
        ImVec2 at;
        if (tools::WorldToScreen(projection, bone, &at)) {
            dl->AddCircle(at, 7.0f, IM_COL32(240, 150, 70, 220), 16, 1.5f);
            ImGui::SetNextWindowPos(ImVec2(at.x + 12.0f, at.y + 10.0f));
            ImGui::SetNextWindowBgAlpha(0.75f);
            constexpr ImGuiWindowFlags kPlate = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                                ImGuiWindowFlags_NoNav;
            if (offered && !dragging_ && ImGui::Begin("##effects.spline.end", nullptr, kPlate)) {
                if (ImGui::SmallButton(T("effects.spline.pick_end")))
                    ImGui::OpenPopup("##effects.spline.ends");
                ImGui::SetItemTooltip("%s", T("effects.spline.pick_end.tip"));
                if (ImGui::BeginPopup("##effects.spline.ends")) {
                    // Any node but the ribbon's own: the bone the curve's end rides.
                    const wem::NodeTree& tree = *session.Nodes();
                    for (u32 n = 0; n < tree.size(); ++n) {
                        if (n == node || wem::IsEmitterKind(tree.nodes[n].kind))
                            continue;
                        const std::string label = tree.nodes[n].name + "##end" + std::to_string(n);
                        if (ImGui::Selectable(label.c_str(), n == point.node) && n != point.node) {
                            edit::NodeProps before = edit::CaptureNodeProps(*session.Nodes(), node);
                            std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[node].payload)
                                .splinePoints.front()
                                .node = n;
                            session.Commit(edit::MakePropsEdit(*session.Nodes(), node, std::move(before)));
                        }
                    }
                    ImGui::EndPopup();
                }
                if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
                    wantsMouse_ = true;
            }
            if (offered && !dragging_)
                ImGui::End();
        }
    }
    values[static_cast<u8>(Field::Sc2SplineStart)] = point.emissionOffset.x;
    values[static_cast<u8>(Field::Sc2SplineStartTangent)] = point.emissionVector.x;
    values[static_cast<u8>(Field::EndTangent)] = point.endTangent.x;
    values[static_cast<u8>(Field::Sc2SplineEnd)] = point.endOffset.x;
    const f32 baseFactor = playing(wem::Sc2RibbonProperty::SplineVelocityBaseFactor, point.velocityBaseFactor.initValue);
    const f32 endFactor = playing(wem::Sc2RibbonProperty::SplineVelocityEndFactor, point.velocityEndFactor.initValue);
    values[static_cast<u8>(Field::Sc2SplineStartFactor)] = baseFactor;
    values[static_cast<u8>(Field::Sc2SplineEndFactor)] = endFactor;

    // ---- Waves (3): the cones the waves turn the points through, an
    // amplitude handle on each edge, and the sweep (§13.2) ----
    const f32 startYaw = playing(wem::Sc2RibbonProperty::YawAmplitude, ribbon.yaw.amplitude.initValue);
    const f32 startPitch = playing(wem::Sc2RibbonProperty::PitchAmplitude, ribbon.pitch.amplitude.initValue);
    const f32 endYaw = playing(wem::Sc2RibbonProperty::SplineYawAmplitude, point.yawVariation.amplitude.initValue);
    const f32 endPitch = playing(wem::Sc2RibbonProperty::SplinePitchAmplitude, point.pitchVariation.amplitude.initValue);
    if (tool == kWavesTool) {
        for (const rb::SplineCone& cone : f.cones)
            Polyline(overlay, cone.rim, kShape);
        struct Edge {
            int cone, edge;
            Field field;
            f32 amplitude;
        };
        const Edge edges[] = {
            {0, 0, Field::Sc2ConeStartYaw, startYaw},   {0, 1, Field::Sc2ConeStartYaw, startYaw},
            {0, 2, Field::Sc2ConeStartPitch, startPitch}, {0, 3, Field::Sc2ConeStartPitch, startPitch},
            {1, 0, Field::Sc2ConeEndYaw, endYaw},       {1, 1, Field::Sc2ConeEndYaw, endYaw},
            {1, 2, Field::Sc2ConeEndPitch, endPitch},   {1, 3, Field::Sc2ConeEndPitch, endPitch},
        };
        for (const Edge& e : edges) {
            const std::vector<Vector3f>& reach = f.cones[e.cone].reach[e.edge];
            if (reach.size() >= 2)
                handles.push_back({e.field, AlongReach(reach, std::abs(e.amplitude)), {}, e.edge % 2 == 0, Mark::Dot});
        }
        // The sweep: the curve at eight instants, and the space they take.
        std::vector<std::vector<Vector3f>> lines;
        std::vector<ImVec2> seen;
        for (const rb::Sc2SplineCurve& c : f.splines) {
            std::vector<Vector3f> line;
            for (usize i = c.samples.size(); i-- > 0;)
                line.push_back(c.samples[i] + (i < c.noise.size() ? c.noise[i] : Vector3f{0, 0, 0}));
            Polyline(overlay, line, Vector4f{kFaint.x, kFaint.y, kFaint.z, 0.3f});
            for (const Vector3f& p : line) {
                ImVec2 at;
                if (tools::WorldToScreen(projection, p, &at))
                    seen.push_back(at);
            }
            lines.push_back(std::move(line));
        }
        const std::vector<ImVec2> hull = Hull(std::move(seen));
        if (hull.size() >= 3)
            dl->AddPolyline(hull.data(), static_cast<int>(hull.size()), IM_COL32(240, 150, 70, 110), ImDrawFlags_Closed,
                            1.0f);
        const edit::SweepMeasure m = edit::MeasureSplineSweep(lines);
        char text[160];
        std::snprintf(text, sizeof(text), T("effects.sweep.readout"), static_cast<double>(m.reach / u),
                      static_cast<double>(m.sway / u), static_cast<double>(SplineSweepSpan(ribbon)));
        ImVec2 at;
        if (tools::WorldToScreen(projection, curve.p[0], &at))
            dl->AddText(ImVec2(at.x + 14.0f, at.y + 6.0f), IM_COL32(236, 238, 244, 220), text);
    }
    values[static_cast<u8>(Field::Sc2ConeStartYaw)] = std::abs(startYaw);
    values[static_cast<u8>(Field::Sc2ConeStartPitch)] = std::abs(startPitch);
    values[static_cast<u8>(Field::Sc2ConeEndYaw)] = std::abs(endYaw);
    values[static_cast<u8>(Field::Sc2ConeEndPitch)] = std::abs(endPitch);

    // ---- Look (5): the widths at the start, the mid and the end along the
    // curve's parameter, and the section at C0 and C3 (§13.3) ----
    std::vector<Vector3f> section;
    const auto across = [&](const rb::ForecastNode& n) {
        rb::Sc2SectionPoints(f.section, n.position, n.tangent, n.up, n.halfWidth, 0.0f, f.innerRadius,
                             projection.forward, section);
        return section;
    };
    if (tool == kLookTool) {
        const f32 midTime = edit::MidIsOff(ribbon.sizeMidTime) ? edit::kMidOff : ribbon.sizeMidTime;
        struct Bar {
            usize node;
            Field field;
        };
        const Bar bars[] = {{0, Field::Sc2SizeStart}, {SampleAt(f, midTime), Field::Sc2SizeMiddle},
                            {count - 1, Field::Sc2SizeEnd}};
        for (const Bar& bar : bars) {
            const rb::ForecastNode& n = f.nodes[bar.node];
            const std::vector<Vector3f> points = across(n);
            if (points.empty())
                continue;
            if (f.section.tube)
                for (usize i = 0; i < points.size(); ++i)
                    overlay.AddLine(points[i], points[(i + 1) % points.size()], kShape);
            else if (points.size() == 2)
                overlay.AddLine(points[0], points[1], kShape);
            Handle h{bar.field, points[0], {}, false, Mark::Bar};
            h.centre = n.position;
            h.across = Normalised(points[0] - n.position, s.y);
            h.up = h.across;
            handles.push_back(h);
        }
        handles.push_back({Field::Sc2SizeMidTime, f.nodes[SampleAt(f, midTime)].position, {}, false, Mark::Dot});
    }
    values[static_cast<u8>(Field::Sc2SizeStart)] = ribbon.sizeAnimation.initValue.x;
    values[static_cast<u8>(Field::Sc2SizeMiddle)] = ribbon.sizeAnimation.initValue.y;
    values[static_cast<u8>(Field::Sc2SizeEnd)] = ribbon.sizeAnimation.initValue.z;
    values[static_cast<u8>(Field::Sc2SizeMidTime)] = ribbon.sizeMidTime;

    // ---- Field (6): the noise tube round the curve, pinched at both ends by
    // Edge, which only a spline does (§13.3) ----
    const f32 edge = ribbon.noiseEdge;
    if (tool == kFieldTool) {
        std::vector<Vector3f> line;
        for (const rb::ForecastNode& n : f.nodes)
            line.push_back(n.position - n.noise);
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
        for (usize i = 0; i < count; i += 3) {
            const rb::ForecastNode& n = f.nodes[i];
            if (const f32 r = ribbon.noiseAmplitude * u * rb::sc2::NoiseMute(n.age, edge, true); r > 1e-5f)
                ring(n.position - n.noise, Normalised(n.tangent, s.z), r);
        }
        // Amplitude on the widest rim, mid-curve; Edge as a diamond at the pinch.
        const rb::ForecastNode& widest = f.nodes[SampleAt(f, 0.5f)];
        const Vector3f axis = Normalised(widest.tangent, s.z);
        const Vector3f side = Normalised(cross(axis, projection.forward), s.x);
        const f32 mute = rb::sc2::NoiseMute(widest.age, edge, true);
        Handle amplitude{Field::Sc2NoiseAmplitude,
                         widest.position - widest.noise + side * std::max(ribbon.noiseAmplitude * u * mute, 0.05f * u),
                         {}, false, Mark::Dot};
        amplitude.centre = widest.position - widest.noise;
        amplitude.up = axis;
        handles.push_back(amplitude);
        const rb::ForecastNode& pinch = f.nodes[SampleAt(f, edge)];
        handles.push_back({Field::Sc2NoiseEdge, pinch.position - pinch.noise, {}, false, Mark::Diamond});
        if (!dragging_)
            grabNoiseMute_ = mute;
    }
    values[static_cast<u8>(Field::Sc2NoiseAmplitude)] = ribbon.noiseAmplitude;
    values[static_cast<u8>(Field::Sc2NoiseEdge)] = edge;

    // What each handle solves against: the curve and its maps at the grab.
    if (!dragging_) {
        grabForecast_ = f;
        grabCurve_ = curve;
        grabFrame_ = s;
        grabFlight_.forward = projection.forward;
        // Shift's record and factor: the start tangent's or the end's, by the
        // handle under the pointer.
        grabSplineRecord_ = point.emissionVector;
        grabSplineFactor_ = baseFactor;
    }
    const i32 hot = PickHandle(handles, pointer, offered, projection);
    if (!dragging_ && hot >= 0 && handles[static_cast<usize>(hot)].field == Field::Sc2SplineEndFactor) {
        grabSplineRecord_ = point.endTangent;
        grabSplineFactor_ = endFactor;
    }
    RunHandles(session, node, handles, hot, pointer, offered, projection, values);
}

} // namespace whiteout::flakes

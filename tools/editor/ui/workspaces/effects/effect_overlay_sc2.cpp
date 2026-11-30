// The Effects overlay's StarCraft II particle arm (EDIT_MODE_SC2_PROFILE_PLAN.md
// S5.4, EDIT_MODE_SC2_EFFECTS_PLAN.md X0, X2, X4): a `PAR_`'s Shape, Direction,
// Flight and Field, members of `EffectOverlay` kept apart. Ribbons have files of
// their own.

#include "ui/workspaces/effects/effect_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_spawn_preview.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "localization.h"
#include "renderer/physics/ground_plane.h"
#include "renderer/render_service.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/effects/effect_overlay_draw.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using effect_draw::Dashed;
using effect_draw::kDegrees;
using effect_draw::kFaint;
using effect_draw::kGuide;
using effect_draw::kPi;
using effect_draw::kShape;
using effect_draw::Polyline;

using form_kit::T;

/// A point of the emitter's frame, in the record's units, in render space.
Vector3f Placed(const edit::Basis& b, f32 unit, const Vector3f& v) {
    return b.origin + (b.x * v.x + b.y * v.y + b.z * v.z) * unit;
}

} // namespace

EffectOverlay::Field EffectOverlay::ShapeField(edit::Sc2ShapeValue value) {
    using V = edit::Sc2ShapeValue;
    switch (value) {
    case V::OuterX: return Field::Sc2ShapeX;
    case V::OuterY: return Field::Sc2ShapeY;
    case V::OuterZ: return Field::Sc2ShapeZ;
    case V::InnerX: return Field::Sc2InnerX;
    case V::InnerY: return Field::Sc2InnerY;
    case V::InnerZ: return Field::Sc2InnerZ;
    case V::OuterRadius: return Field::Sc2OuterRadius;
    case V::InnerRadius: return Field::Sc2InnerRadius;
    case V::Corner: return Field::Sc2ShapeCorner;
    case V::PlaneCorner: return Field::Sc2PlaneCorner;
    case V::Lower: return Field::Sc2SplineLower;
    case V::Upper: return Field::Sc2SplineUpper;
    }
    return Field::Sc2ShapeX;
}

edit::Sc2ShapeValue EffectOverlay::ShapeValue(Field field) {
    using V = edit::Sc2ShapeValue;
    switch (field) {
    case Field::Sc2ShapeY: return V::OuterY;
    case Field::Sc2ShapeZ: return V::OuterZ;
    case Field::Sc2InnerX: return V::InnerX;
    case Field::Sc2InnerY: return V::InnerY;
    case Field::Sc2InnerZ: return V::InnerZ;
    case Field::Sc2OuterRadius: return V::OuterRadius;
    case Field::Sc2InnerRadius: return V::InnerRadius;
    case Field::Sc2ShapeCorner: return V::Corner;
    case Field::Sc2PlaneCorner: return V::PlaneCorner;
    case Field::Sc2SplineLower: return V::Lower;
    case Field::Sc2SplineUpper: return V::Upper;
    default: return V::OuterX;
    }
}

void EffectOverlay::BeginSplineDrag(edit::EditSession& session, u32 node, const Handle& handle,
                                    const Vector3f& rayOrigin, const Vector3f& rayDir) {
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    const edit::EffectViewOptions& view = session.EffectView();
    splineGrabPoints_.clear();
    for (const wem::Sc2Property<Vector3f>& point : p.splinePoints)
        splineGrabPoints_.push_back(point.initValue);
    std::vector<u32> pick;
    if (view.splineNode == node)
        for (const u32 i : view.splinePoints)
            if (i < splineGrabPoints_.size())
                pick.push_back(i);
    if (pick.empty())
        return;
    const u32 lead = handle.field == Field::Sc2SplinePoint ? handle.index : pick.front();
    // Joined carries the other end of each joint; Smooth mirrors a lone
    // tangent's neighbour where the curve is smooth at the grab (D§3.4).
    const f32 tolerance = edit::SplineJoinTolerance(splineGrabPoints_);
    std::vector<u32> moved;
    for (const u32 i : pick)
        for (const u32 j : view.splineJoined ? edit::SplineJoinedPoints(splineGrabPoints_, i, tolerance)
                                             : std::vector<u32>{i})
            if (std::find(moved.begin(), moved.end(), j) == moved.end())
                moved.push_back(j);
    splineMirror_.reset();
    if (view.splineSmooth && pick.size() == 1 && edit::SplineSmoothAt(splineGrabPoints_, lead, tolerance))
        if (const std::optional<edit::SplineNeighbour> n = edit::SplineNeighbourOf(splineGrabPoints_, lead, tolerance);
            n && std::find(moved.begin(), moved.end(), n->point) == moved.end()) {
            splineMirror_ = n;
            splineTangent_ = lead;
            moved.push_back(n->point);
        }
    // In the view's plane through the point, or along the arrow's axis.
    splineGrabAt_ = Placed(grabFrame_, grabUnits_.shape, splineGrabPoints_[lead]);
    if (handle.field == Field::Sc2SplinePoint) {
        const std::optional<Vector3f> hit = edit::PlaneHit(splineGrabAt_, grabFlight_.forward, rayOrigin, rayDir);
        if (!hit)
            return;
        splineGrabHit_ = *hit;
    } else {
        const std::optional<f32> t = edit::AlongAxis(splineGrabAt_, handle.up, rayOrigin, rayDir);
        if (!t)
            return;
        splineGrabT_ = *t;
    }
    splineDrag_.emplace(session, node, std::move(moved));
    dragging_ = true;
}

void EffectOverlay::MoveSplinePoints(f32 step, bool snap, const Vector3f& rayOrigin, const Vector3f& rayDir) {
    Vector3f delta{0, 0, 0};
    if (held_.field == Field::Sc2SplinePoint) {
        const std::optional<Vector3f> hit = edit::PlaneHit(splineGrabAt_, grabFlight_.forward, rayOrigin, rayDir);
        if (!hit)
            return;
        delta = *hit - splineGrabHit_;
    } else {
        const std::optional<f32> t = edit::AlongAxis(splineGrabAt_, held_.up, rayOrigin, rayDir);
        if (!t)
            return;
        delta = held_.up * (*t - splineGrabT_);
    }
    // Into the record: the emitter's frame and its units, snapped as a length.
    const edit::Basis& g = grabFrame_;
    const f32 u = grabUnits_.shape > 0.0f ? grabUnits_.shape : 1.0f;
    const Vector3f d{edit::Snapped(delta.dot(g.x) / u, step, snap), edit::Snapped(delta.dot(g.y) / u, step, snap),
                     edit::Snapped(delta.dot(g.z) / u, step, snap)};
    std::vector<Vector3f> at;
    for (const u32 i : splineDrag_->Points())
        at.push_back(splineMirror_ && i == splineMirror_->point
                         ? edit::SplineMirrored(splineGrabPoints_, *splineMirror_,
                                                splineGrabPoints_[splineTangent_] + d)
                         : splineGrabPoints_[i] + d);
    splineDrag_->Set(at);
    char text[160];
    std::snprintf(text, sizeof(text), T(splineDrag_->Keyed() ? "effects.readout.moved_keyed" : "effects.readout.moved"),
                  static_cast<double>(d.x), static_cast<double>(d.y), static_cast<double>(d.z), splineDrag_->Keyed());
    readout_ = text;
}

void EffectOverlay::BuildSc2Particle(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                                     bool offered, renderer::SceneOverlay& overlay,
                                     const tools::CameraProjection& projection, u32 tool, bool lines) {
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    // A copy emits its source's system; its own form is its rate.
    if (p.isCopy())
        return;
    using SP = wem::Sc2ParticleProperty;
    const auto playing = [&](SP property, f32 rest) {
        return PlayingValue(session, node, static_cast<u32>(property), rest);
    };
    // Render units per the record's: the frame's own for what goes through
    // the emitter's matrix, a bone's scale and all, the host's for the world (X4).
    const edit::Sc2FlightUnits units = edit::Sc2FlightUnitsOf(p, sc2FrameScale_, unit_);
    const f32 u = units.shape;
    // Yaw and pitch are degrees in the file, the spreads radians.
    const f32 yaw = playing(SP::InitialYaw, p.initialYaw.initValue) / kDegrees;
    const f32 pitch = playing(SP::InitialPitch, p.initialPitch.initValue) / kDegrees;
    const f32 horizontal = playing(SP::InitialHorizontal, p.initialHorizontal.initValue);
    const f32 vertical = playing(SP::InitialVertical, p.initialVertical.initValue);
    const f32 outer = playing(SP::OuterRadius, p.outerRadius.initValue);
    const f32 inner = playing(SP::InnerRadius, p.innerRadius.initValue);
    edit::Sc2Flight flight;
    flight.dir = edit::Sc2Direction(s, yaw, pitch, 0.0f, 0.0f);
    flight.zG = edit::GravityAxis(s, (p.additionalFlags & edit::kSc2WorldSpace) == 0);
    flight.speed = playing(SP::InitialSpeed, p.initialSpeed.initValue) * units.launch;
    flight.gravity = p.gravity * units.gravity;
    flight.mass = p.mass;
    flight.drag = p.drag;
    flight.lifetime = std::max(playing(SP::Lifetime, p.lifetime.initValue), 0.0f);
    const bool all = lines && session.EffectView().allShapes && ctx_.app.OverlaysShown();
    const auto shapeColour = [&](u32 of) { return of == tool ? kShape : kFaint; };
    std::vector<Handle> handles;

    // ① Shape: where a particle is born, as the runtime samples it (X2,
    // D§3.2-§3.4): the outer solid, the inner dashed, the shell between.
    edit::Sc2Shape shape = edit::Sc2ShapeOf(p);
    shape.outerRadius = outer;
    shape.innerRadius = inner;
    if (tool == 0 || all) {
        const Vector4f colour = shapeColour(0);
        const Vector4f faint{colour.x, colour.y, colour.z, colour.w * 0.35f};
        const bool handled = tool == 0;
        if (p.emitterShape == wem::Sc2EmitterShape::Point) {
            const f32 tick = tools::WorldSizeForPixels(projection, s.origin, 6.0f);
            for (const Vector3f& axis : {s.x, s.y, s.z})
                overlay.AddLine(s.origin - axis * tick, s.origin + axis * tick, colour);
        }
        const auto dashed = [&](const std::vector<Vector3f>& line, const Vector4f& c) {
            for (usize i = 1; i < line.size(); ++i)
                Dashed(overlay, line[i - 1], line[i], c);
        };
        if (lines) {
            const edit::Sc2ShapeLines drawn = edit::Sc2ShapeDrawing(shape, s, u, projection.eye);
            for (const std::vector<Vector3f>& line : drawn.outer)
                Polyline(overlay, line, colour);
            for (const std::vector<Vector3f>& line : drawn.inner)
                dashed(line, colour);
            for (const std::vector<Vector3f>& line : drawn.hatch)
                Polyline(overlay, line, faint);
            for (const std::vector<Vector3f>& line : drawn.polygons)
                Polyline(overlay, line, faint);
            for (const std::vector<Vector3f>& line : drawn.outside)
                dashed(line, faint);
            for (const std::vector<Vector3f>& line : drawn.ticks)
                Polyline(overlay, line, colour);
        }
        if (handled) {
            // A keyed extent drags one face at a time, its own component: no
            // corner moves three (D§3.6).
            const bool keyed = edit::PropertyKeyed(session.Document(), session.ModelIndex(), node,
                                                   static_cast<u32>(SP::ShapeOuter));
            const std::vector<edit::Sc2ShapeHandle> found =
                edit::Sc2ShapeHandles(shape, s, u, projection.forward, projection.right, projection.up, !keyed);
            for (usize i = 0; i < found.size(); ++i) {
                const edit::Sc2ShapeHandle& h = found[i];
                using V = edit::Sc2ShapeValue;
                Handle handle;
                handle.field = ShapeField(h.value);
                handle.at = h.at;
                handle.up = h.axis;
                handle.centre = h.from;
                handle.index = static_cast<u32>(i);
                handle.hollow = h.hollow;
                handle.mark = h.hollow                                                  ? Mark::Ring
                              : h.value == V::OuterRadius || h.value == V::InnerRadius ? Mark::Dot
                              : h.value == V::Corner || h.value == V::PlaneCorner ||
                                      h.value == V::Lower || h.value == V::Upper
                                  ? Mark::Diamond
                              : p.emitterShape == wem::Sc2EmitterShape::Cylinder ? Mark::Arrow
                                                                                 : Mark::Bar;
                handles.push_back(handle);
            }
            // A spline's points: a click picks, Shift adds; the arrows move
            // the pick along an axis, a point's own drag in the view's plane.
            if (p.emitterShape == wem::Sc2EmitterShape::Spline) {
                edit::EffectViewOptions& view = session.EffectView();
                if (view.splineNode != node) {
                    view.splineNode = node;
                    view.splinePoints.clear();
                }
                for (u32 i = 0; i < shape.spline.size() / 4 * 4; ++i) {
                    Handle point;
                    point.field = Field::Sc2SplinePoint;
                    point.at = Placed(s, u, shape.spline[i]);
                    point.index = i;
                    point.picked =
                        std::find(view.splinePoints.begin(), view.splinePoints.end(), i) != view.splinePoints.end();
                    handles.push_back(point);
                }
                if (!view.splinePoints.empty() && view.splinePoints.front() < shape.spline.size()) {
                    const Vector3f lead = Placed(s, u, shape.spline[view.splinePoints.front()]);
                    const f32 reach = tools::WorldSizeForPixels(projection, lead, 48.0f);
                    u32 k = 0;
                    for (const Vector3f& axis : {s.x, s.y, s.z}) {
                        if (!edit::AxisEndOn(axis, projection.forward)) {
                            overlay.AddLine(lead, lead + axis * reach, kGuide);
                            Handle arrow;
                            arrow.field = Field::Sc2SplineAxis;
                            arrow.at = lead + axis * reach;
                            arrow.up = axis;
                            arrow.mark = Mark::Arrow;
                            arrow.index = k;
                            handles.push_back(arrow);
                        }
                        ++k;
                    }
                }
            }
        }
    }
    // The flight as it plays (X4, D§5.1): the base particle dies at the base
    // life; the band ranges over what the record draws.
    const edit::Sc2FlightRanges ranges =
        edit::Sc2RangesOf(p, playing(SP::InitialSpeed, p.initialSpeed.initValue),
                          playing(SP::InitialSpeedRandom, p.initialSpeedRandom.initValue), flight.lifetime,
                          playing(SP::LifetimeRandom, p.lifetimeRandom.initValue), units.launch);
    const f32 longest = edit::Sc2LongestLife(ranges);
    const std::array<edit::Sc2Flight, 4> corners = edit::Sc2BandFlights(flight, ranges);
    // Direction's sphere: where the launches carry a particle with gravity
    // off, the farthest of the band over the longest life.
    f32 slant = tools::WorldSizeForPixels(projection, s.origin, 80.0f);
    for (const edit::Sc2Flight& corner : corners) {
        edit::Sc2Flight weightless = corner;
        weightless.gravity = 0.0f;
        slant = std::max(slant, (edit::Sc2FlightAt(s, weightless, longest) - s.origin).length());
    }
    // ② Direction (X4, D§4).
    BuildSc2Direction(session, node, s, slant, overlay, projection, tool, all, handles);
    // ③ Flight: the band all particles fly in, slowed by their drag as the
    // runtime's closed form moves them (D§5.1-§5.2).
    if (tool == 2 || all) {
        const Vector4f colour = shapeColour(2);
        const Vector4f faint{colour.x, colour.y, colour.z, colour.w * 0.35f};
        const f32 shortest = std::min(ranges.life[0], ranges.life[1]);
        // Solid to the shorter life; the stretch only the long-lived reach, dashed.
        const auto path = [&](const edit::Sc2Flight& f, const Vector4f& c) {
            edit::Sc2Flight solid = f;
            solid.lifetime = shortest;
            Polyline(overlay, edit::Sc2FlightPath(s, solid, 32), c);
            if (longest > shortest + 1e-4f)
                for (int i = 0; i < 8; i += 2)
                    overlay.AddLine(edit::Sc2FlightAt(s, f, shortest + (longest - shortest) * static_cast<f32>(i) / 8.0f),
                                    edit::Sc2FlightAt(s, f, shortest + (longest - shortest) * static_cast<f32>(i + 1) / 8.0f),
                                    c);
        };
        if (ranges.speed[0] != ranges.speed[1] || ranges.mass[0] != ranges.mass[1]) {
            for (const edit::Sc2Flight& corner : corners)
                path(corner, faint);
            // Filled faintly: rungs across the band.
            for (int i = 1; i <= 8; ++i) {
                const f32 t = longest * static_cast<f32>(i) / 8.0f;
                std::vector<Vector3f> rung;
                for (int k = 0; k <= 4; ++k)
                    rung.push_back(edit::Sc2FlightAt(s, corners[static_cast<usize>(k % 4)], t));
                Polyline(overlay, rung, faint);
            }
        }
        edit::Sc2Flight base = flight;
        base.lifetime = longest;
        path(base, colour);
        // A speed wave widens the band by its amplitude, dashed; the random
        // speed ignores it.
        if (const f32 amplitude = std::abs(p.speed.amplitude.initValue) * u;
            p.speed.type != wem::Sc2WaveCurve::None && amplitude > 0.0f &&
            !(p.additionalFlags & edit::kSc2SpeedRandomize))
            for (const f32 sign : {-1.0f, 1.0f}) {
                edit::Sc2Flight waved = base;
                waved.speed = base.speed + sign * amplitude;
                const std::vector<Vector3f> line = edit::Sc2FlightPath(s, waved, 32);
                for (usize i = 1; i < line.size(); i += 2)
                    overlay.AddLine(line[i - 1], line[i], faint);
            }
        // The launch line the speed is read on, with gravity off.
        const f32 perSpeed = edit::Sc2ReachPerSpeed(s, flight, flight.lifetime);
        const Vector3f tip = s.origin + flight.dir * (flight.speed * perSpeed);
        Dashed(overlay, s.origin, tip, colour);
        const Vector3f end = edit::Sc2FlightAt(s, flight, ranges.life[0]);
        const Vector3f longEnd = edit::Sc2FlightAt(s, flight, ranges.life[1]);
        // Drag's bar: the line the travel across gravity never crosses.
        const std::optional<edit::Sc2Asymptote> asymptote =
            p.drag > 0.0f ? edit::Sc2AsymptoteOf(s, flight) : std::nullopt;
        if (asymptote) {
            f32 lo = 0.0f, hi = 0.0f;
            for (const Vector3f& q : edit::Sc2FlightPath(s, base, 32)) {
                lo = std::min(lo, (q - s.origin).dot(flight.zG));
                hi = std::max(hi, (q - s.origin).dot(flight.zG));
            }
            const f32 pad = 0.15f * std::max(hi - lo, asymptote->reach * 0.25f);
            Dashed(overlay, asymptote->at + flight.zG * (lo - pad), asymptote->at + flight.zG * (hi + pad), colour);
        }
        if (tool == 2 && flight.lifetime > 0.0f) {
            if (!edit::AxisEndOn(flight.dir, projection.forward)) {
                handles.push_back({Field::Sc2Speed, tip, {}, false, Mark::Diamond});
                if (p.additionalFlags & edit::kSc2SpeedRandomize)
                    handles.push_back(
                        {Field::Sc2SpeedRange, s.origin + flight.dir * (ranges.speed[1] * perSpeed), {}, false, Mark::Diamond});
            }
            // Gravity's arrow hangs below the base end, which is the life's dot.
            const Vector3f hang = end - flight.zG * tools::WorldSizeForPixels(projection, end, 18.0f);
            handles.push_back({Field::Sc2Gravity, hang, {}, false, Mark::Arrow, {}, flight.zG * -1.0f});
            handles.push_back({Field::Sc2Lifetime, end, {}, false, Mark::Dot});
            if (p.additionalFlags & edit::kSc2LifespanRandomize)
                handles.push_back({Field::Sc2LifetimeRange, longEnd, {}, false, Mark::Dot});
            if (asymptote && !edit::AxisEndOn(asymptote->across, projection.forward))
                handles.push_back({Field::Sc2Drag, asymptote->at + flight.zG * (end - s.origin).dot(flight.zG), {}, false,
                                   Mark::Bar, {}, asymptote->across});
        }
        if (!dragging_) {
            grabPerSpeed_ = perSpeed;
            grabUntil_ = std::max(2.0f * longest, longest + 1.0f);
            if (asymptote) {
                grabAsymptote_ = *asymptote;
                const Vector3f v = flight.dir * flight.speed;
                grabAcrossSpeed_ = (v - flight.zG * v.dot(flight.zG)).length();
            }
        }
    }
    // ⑤ Look (X5, D§6-§7).
    BuildSc2Look(session, node, s, flight, overlay, projection, tool, all, handles);
    // ⑥ Field (X4, D§5.4-§5.5, §10.3).
    BuildSc2Field(session, node, s, flight, longest, overlay, projection, tool, all, handles);

    // In Nodes, the transform gizmo wins where it stands: a handle on its arms,
    // its centre or its rings is not offered there (D§16.2).
    if (nodesView_ && nodesView_->gizmo && !dragging_) {
        const NodesView& v = *nodesView_;
        const auto near = [&](const Vector3f& at) {
            ImVec2 p;
            if (!tools::WorldToScreen(projection, at, &p))
                return false;
            const auto toSegment = [&](const ImVec2& a, const ImVec2& b) {
                const f32 dx = b.x - a.x, dy = b.y - a.y;
                const f32 len2 = dx * dx + dy * dy;
                const f32 t = len2 > 1e-6f ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0f, 1.0f) : 0.0f;
                const f32 ex = a.x + dx * t - p.x, ey = a.y + dy * t - p.y;
                return std::sqrt(ex * ex + ey * ey);
            };
            constexpr f32 kClear = 12.0f;
            if (v.gizmoRings) {
                const f32 r = std::sqrt((p.x - v.gizmoCentre.x) * (p.x - v.gizmoCentre.x) +
                                        (p.y - v.gizmoCentre.y) * (p.y - v.gizmoCentre.y));
                return std::abs(r - v.gizmoRadius) < kClear || r < kClear;
            }
            for (const ImVec2& tip : v.gizmoTips)
                if (toSegment(v.gizmoCentre, tip) < kClear)
                    return true;
            return false;
        };
        handles.erase(std::remove_if(handles.begin(), handles.end(), [&](const Handle& h) { return near(h.at); }),
                      handles.end());
    }
    const i32 hot = PickHandle(handles, pointer, offered, projection);
    f32 values[static_cast<usize>(Field::Count)] = {};
    // A hollow inner handle stands on the outer surface: it moves from there.
    const bool shelled = edit::Sc2Shelled(shape);
    values[static_cast<u8>(Field::Sc2OuterRadius)] = outer;
    values[static_cast<u8>(Field::Sc2InnerRadius)] = shelled ? inner : outer;
    values[static_cast<u8>(Field::Sc2ShapeX)] = p.shapeOuter.initValue.x;
    values[static_cast<u8>(Field::Sc2ShapeY)] = p.shapeOuter.initValue.y;
    values[static_cast<u8>(Field::Sc2ShapeZ)] = p.shapeOuter.initValue.z;
    values[static_cast<u8>(Field::Sc2InnerX)] = shelled ? p.shapeInner.initValue.x : std::abs(p.shapeOuter.initValue.x);
    values[static_cast<u8>(Field::Sc2InnerY)] = shelled ? p.shapeInner.initValue.y : std::abs(p.shapeOuter.initValue.y);
    values[static_cast<u8>(Field::Sc2InnerZ)] = shelled ? p.shapeInner.initValue.z : std::abs(p.shapeOuter.initValue.z);
    values[static_cast<u8>(Field::Sc2ShapeCorner)] = 1.0f;
    values[static_cast<u8>(Field::Sc2PlaneCorner)] = p.shapeOuter.initValue.x;
    values[static_cast<u8>(Field::Sc2SplineLower)] = p.lowerBound.initValue;
    values[static_cast<u8>(Field::Sc2SplineUpper)] = p.upperBound.initValue;
    values[static_cast<u8>(Field::Sc2Horizontal)] = std::abs(horizontal) * kDegrees;
    values[static_cast<u8>(Field::Sc2Vertical)] = std::abs(vertical) * kDegrees;
    values[static_cast<u8>(Field::Sc2Aim)] = pitch * kDegrees;
    values[static_cast<u8>(Field::Sc2Speed)] = flight.speed / units.launch;
    values[static_cast<u8>(Field::Sc2Gravity)] = p.gravity;
    values[static_cast<u8>(Field::Sc2SpeedRange)] = ranges.speed[1] / units.launch;
    values[static_cast<u8>(Field::Sc2Drag)] = p.drag;
    values[static_cast<u8>(Field::Sc2Lifetime)] = ranges.life[0];
    values[static_cast<u8>(Field::Sc2LifetimeRange)] = ranges.life[1];
    // The kill sphere's handle is its radius; the record keeps the square.
    values[static_cast<u8>(Field::Sc2KillRadius)] = edit::Sc2KillSphereRadius(p.killRadius);
    values[static_cast<u8>(Field::Sc2NoiseAmplitude)] = p.noiseAmplitude;
    values[static_cast<u8>(Field::Sc2FlightNoiseEdge)] = p.noiseEdge;
    values[static_cast<u8>(Field::Sc2Bounce)] = p.bounce;
    values[static_cast<u8>(Field::Sc2Friction)] = p.friction;
    values[static_cast<u8>(Field::Sc2LookSizeStart)] = p.sizeAnimation.initValue.x;
    values[static_cast<u8>(Field::Sc2LookSizeMiddle)] = p.sizeAnimation.initValue.y;
    values[static_cast<u8>(Field::Sc2LookSizeEnd)] = p.sizeAnimation.initValue.z;
    // Turns are radians in the record, degrees on the handle.
    values[static_cast<u8>(Field::Sc2LookTurnStart)] = p.rotationAnimation.initValue.x * kDegrees;
    values[static_cast<u8>(Field::Sc2LookTurnMiddle)] = p.rotationAnimation.initValue.y * kDegrees;
    values[static_cast<u8>(Field::Sc2LookTurnEnd)] = p.rotationAnimation.initValue.z * kDegrees;
    values[static_cast<u8>(Field::Sc2LookMid)] = p.sizeMidTime;
    values[static_cast<u8>(Field::Sc2LookTail)] = p.tailLength;
    values[static_cast<u8>(Field::Sc2LookFacing)] = p.instanceAngle.x;
    values[static_cast<u8>(Field::Sc2LookOffset)] = p.instanceDistance;
    if (!dragging_) {
        grabFrame_ = s;
        grabFlight_.forward = projection.forward;
        grabSc2_ = flight;
        grabYaw_ = yaw;
        grabPitch_ = pitch;
        grabSlant_ = slant;
        // The aim's other half; a plane corner's length.
        grabSecond_ = tool == 0 ? p.shapeOuter.initValue.y : yaw * kDegrees;
        grabShape_ = shape;
        grabUnits_ = units;
    }
    RunHandles(session, node, handles, hot, pointer, offered, projection, values);
}

namespace {

/// A line with a head at @p to, drawn across the view.
void Arrow(renderer::SceneOverlay& overlay, const Vector3f& from, const Vector3f& to, const Vector4f& colour,
           const tools::CameraProjection& projection) {
    overlay.AddLine(from, to, colour);
    const Vector3f d = to - from;
    const f32 length = d.length();
    if (length < 1e-6f)
        return;
    const Vector3f dir = d * (1.0f / length);
    Vector3f side = cross(dir, projection.forward);
    if (side.length() < 1e-4f)
        side = cross(dir, projection.up);
    side = side * (length * 0.1f / std::max(side.length(), 1e-6f));
    const Vector3f back = to - dir * (length * 0.18f);
    overlay.AddLine(to, back + side, colour);
    overlay.AddLine(to, back - side, colour);
}

/// Every other segment of @p line.
void DashedLine(renderer::SceneOverlay& overlay, const std::vector<Vector3f>& line, const Vector4f& colour) {
    for (usize i = 1; i < line.size(); i += 2)
        overlay.AddLine(line[i - 1], line[i], colour);
}

/// A ring of @p radius round @p centre, across @p axis.
void Ring(renderer::SceneOverlay& overlay, const Vector3f& centre, const Vector3f& axis, f32 radius,
          const Vector4f& colour) {
    Vector3f a = cross(axis, std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0});
    a = a * (1.0f / std::max(a.length(), 1e-6f));
    const Vector3f b = cross(axis, a);
    constexpr int kSegments = 24;
    Vector3f last = centre + a * radius;
    for (int i = 1; i <= kSegments; ++i) {
        const f32 t = 2.0f * kPi * static_cast<f32>(i) / kSegments;
        const Vector3f at = centre + (a * std::cos(t) + b * std::sin(t)) * radius;
        overlay.AddLine(last, at, colour);
        last = at;
    }
}

/// A label beside @p at, in the view.
void Label(const tools::CameraProjection& projection, const Vector3f& at, const char* text) {
    ImVec2 p;
    if (!tools::WorldToScreen(projection, at, &p))
        return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 corner(p.x + 6.0f, p.y - size.y * 0.5f);
    dl->AddRectFilled(ImVec2(corner.x - 3.0f, corner.y - 1.0f), ImVec2(corner.x + size.x + 3.0f, corner.y + size.y + 1.0f),
                      IM_COL32(20, 22, 28, 200), 3.0f);
    dl->AddText(corner, IM_COL32(236, 238, 244, 255), text);
}

} // namespace

void EffectOverlay::BuildSc2Direction(edit::EditSession& session, u32 node, const edit::Basis& s, f32 slant,
                                      renderer::SceneOverlay& overlay, const tools::CameraProjection& projection,
                                      u32 tool, bool all, std::vector<Handle>& handles) {
    if (tool != 1 && !all)
        return;
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    using SP = wem::Sc2ParticleProperty;
    const auto playing = [&](SP property, f32 rest) {
        return PlayingValue(session, node, static_cast<u32>(property), rest);
    };
    const edit::Sc2FlightUnits units = edit::Sc2FlightUnitsOf(p, sc2FrameScale_, unit_);
    const f32 u = units.shape;
    const f32 yaw = playing(SP::InitialYaw, p.initialYaw.initValue) / kDegrees;
    const f32 pitch = playing(SP::InitialPitch, p.initialPitch.initValue) / kDegrees;
    const f32 horizontal = playing(SP::InitialHorizontal, p.initialHorizontal.initValue);
    const f32 vertical = playing(SP::InitialVertical, p.initialVertical.initValue);
    const Vector4f colour = tool == 1 ? kShape : kFaint;
    const Vector4f faint{colour.x, colour.y, colour.z, colour.w * 0.35f};
    const Vector3f aim = edit::Sc2Direction(s, yaw, pitch, 0.0f, 0.0f);
    const f32 speed = playing(SP::InitialSpeed, p.initialSpeed.initValue) * units.launch;

    if (p.velocityType == wem::Sc2VelocityType::Cone) {
        // The patch (D§4.1); XY only draws it as the fan its launches flatten to.
        if (p.rotationFlags & edit::kSc2FlattenXY) {
            Polyline(overlay, edit::Sc2FanOutline(s, edit::Sc2FanOf(yaw, pitch, horizontal, vertical), slant, 48), colour);
            Polyline(overlay, edit::Sc2SpreadOutline(s, yaw, pitch, horizontal, vertical, slant, 16), faint);
        } else {
            Polyline(overlay, edit::Sc2SpreadOutline(s, yaw, pitch, horizontal, vertical, slant, 16), colour);
            // Filled faintly: its middle lines each way.
            const f32 hMax = std::min(std::abs(horizontal), kPi), vMax = std::min(std::abs(vertical), kPi * 0.5f);
            for (const f32 k : {-0.5f, 0.0f, 0.5f}) {
                std::vector<Vector3f> across, along;
                for (int i = 0; i <= 16; ++i) {
                    const f32 w = -1.0f + 2.0f * static_cast<f32>(i) / 16.0f;
                    across.push_back(s.origin + edit::Sc2Direction(s, yaw, pitch, w * hMax, k * vMax) * slant);
                    along.push_back(s.origin + edit::Sc2Direction(s, yaw, pitch, k * hMax, w * vMax) * slant);
                }
                Polyline(overlay, across, faint);
                Polyline(overlay, along, faint);
            }
        }
        overlay.AddLine(s.origin, s.origin + aim * slant, colour);
        // Waves (D§4.1, §9): the patch's envelope over their amplitudes,
        // dashed, and where they hold it now. The first group swings yaw.
        const auto amplitude = [](const wem::Sc2Variation& v) {
            return v.type == wem::Sc2WaveCurve::None ? 0.0f : std::abs(v.amplitude.initValue);
        };
        const f32 yawSwing = amplitude(p.pitch) / kDegrees, pitchSwing = amplitude(p.yaw) / kDegrees;
        const f32 hSwing = amplitude(p.horizontal), vSwing = amplitude(p.vertical);
        if (yawSwing + pitchSwing + hSwing + vSwing > 0.0f) {
            for (const f32 a : {-1.0f, 1.0f})
                for (const f32 b : {-1.0f, 1.0f})
                    if ((yawSwing > 0.0f || a < 0.0f) && (pitchSwing > 0.0f || b < 0.0f))
                        DashedLine(overlay,
                                   edit::Sc2SpreadOutline(s, yaw + a * yawSwing, pitch + b * pitchSwing,
                                                          std::abs(horizontal) + hSwing, std::abs(vertical) + vSwing,
                                                          slant, 24),
                                   colour);
            if (sc2Stage_) {
                const f32 phase = playing(SP::PhaseShift, p.phaseShift.initValue);
                const auto now = [&](const wem::Sc2Variation& v) {
                    return edit::Sc2WavePeriodic(v.type)
                               ? v.amplitude.initValue *
                                     edit::Sc2WaveCurveAt(v.type, v.frequency.initValue, phase, sc2Stage_->waveClock)
                               : 0.0f;
                };
                Polyline(overlay,
                         edit::Sc2SpreadOutline(s, yaw + now(p.pitch) / kDegrees, pitch + now(p.yaw) / kDegrees,
                                                std::abs(horizontal + now(p.horizontal)),
                                                std::abs(vertical + now(p.vertical)), slant, 16),
                         kGuide);
            }
        }
        if (tool == 1) {
            Polyline(overlay, edit::SphereOutline(s.origin, slant, projection.eye, 64), kGuide);
            // Yaw and pitch, each an arc from +Z, labelled: a 90° yaw reads as one.
            const f32 r = slant * 0.3f;
            std::vector<Vector3f> yawArc, pitchArc;
            for (int i = 0; i <= 24; ++i) {
                const f32 k = static_cast<f32>(i) / 24.0f;
                yawArc.push_back(s.origin + edit::Sc2Direction(s, yaw * k, 0.0f, 0.0f, 0.0f) * r);
                pitchArc.push_back(s.origin + edit::Sc2Direction(s, yaw, pitch * k, 0.0f, 0.0f) * r);
            }
            char text[64];
            if (std::abs(yaw) * kDegrees >= 0.5f) {
                Polyline(overlay, yawArc, kGuide);
                std::snprintf(text, sizeof(text), "%s %.0f\xC2\xB0", T("edit.field.yaw"),
                              static_cast<double>(yaw * kDegrees));
                Label(projection, yawArc[12], text);
            }
            if (std::abs(pitch) * kDegrees >= 0.5f) {
                Polyline(overlay, pitchArc, kGuide);
                std::snprintf(text, sizeof(text), "%s %.0f\xC2\xB0", T("edit.field.pitch"),
                              static_cast<double>(pitch * kDegrees));
                Label(projection, pitchArc[12], text);
            }
            handles.push_back({Field::Sc2Aim, s.origin + aim * slant, {}, false, Mark::Diamond});
            handles.push_back({Field::Sc2Horizontal,
                               s.origin + edit::Sc2Direction(s, yaw, pitch, std::abs(horizontal), 0.0f) * slant});
            handles.push_back({Field::Sc2Vertical,
                               s.origin + edit::Sc2Direction(s, yaw, pitch, 0.0f, std::abs(vertical)) * slant});
        }
    } else {
        // The other four rules, from where particles are born (D§4.2-§4.3): a
        // mesh's sources where the stage poses them, in the emitter's frame.
        std::vector<edit::SpawnTriangle> triangles;
        if (p.emitterShape == wem::Sc2EmitterShape::Mesh && sc2Stage_ && sc2Stage_->stage && sc2Stage_->pose) {
            triangles = Sc2SourceTriangles(session, sc2Stage_->stageNode, *sc2Stage_->stage, *sc2Stage_->pose);
            for (edit::SpawnTriangle& t : triangles)
                for (Vector3f& c : t.p) {
                    const Vector3f r = transform_point(c, sc2Stage_->toRender) - s.origin;
                    c = Vector3f{r.dot(s.x), r.dot(s.y), r.dot(s.z)} * (1.0f / std::max(u, 1e-9f));
                }
        }
        wem::Sc2ParticleEmitterPayload shown = p;
        shown.outerRadius.initValue = playing(SP::OuterRadius, p.outerRadius.initValue);
        shown.innerRadius.initValue = playing(SP::InnerRadius, p.innerRadius.initValue);
        // A launch with no speed still has a direction to show.
        shown.initialSpeed.initValue = std::abs(speed) > 1e-6f ? speed / std::max(units.launch, 1e-9f) : 1.0f;
        if (std::abs(shown.initialSpeedRandom.initValue) < 1e-6f)
            shown.initialSpeedRandom.initValue = shown.initialSpeed.initValue;
        const std::vector<edit::SpawnSample> samples = edit::SpawnSamplesOf(shown, triangles);
        const Vector4f down{0.45f, 0.68f, 1.0f, colour.w};
        if (p.velocityType == wem::Sc2VelocityType::Random)
            Polyline(overlay, edit::SphereOutline(s.origin, slant, projection.eye, 64), faint);
        if (p.velocityType == wem::Sc2VelocityType::Axis) {
            Arrow(overlay, s.origin, s.origin + s.z * (slant * 0.5f), colour, projection);
            Arrow(overlay, s.origin, s.origin - s.z * (slant * 0.5f), down, projection);
        }
        for (const edit::Sc2LaunchArrow& a : edit::Sc2LaunchArrows(samples, s, u, slant * 0.35f)) {
            if (p.velocityType == wem::Sc2VelocityType::Radial)
                overlay.AddLine(s.origin, a.from, faint);
            Arrow(overlay, a.from, a.to, p.velocityType == wem::Sc2VelocityType::Axis && a.down ? down : colour,
                  projection);
        }
    }
    // Inherit Parent Velocity (D§4.4): the emitter's velocity times the share,
    // live, against the launch at the patch's scale; absent while it is still.
    if ((p.flags & edit::kSc2InheritVelocity) && (p.additionalFlags & edit::kSc2WorldSpace) && sc2Stage_ &&
        sc2Stage_->emitterVelocity.length() > 1e-4f && std::abs(speed) > 1e-6f) {
        const f32 share = playing(SP::ParticleVelocity, p.particleVelocity.initValue);
        Arrow(overlay, s.origin, s.origin + sc2Stage_->emitterVelocity * (share * slant / std::abs(speed)), kGuide,
              projection);
    }
}

void EffectOverlay::BuildSc2Field(edit::EditSession& session, u32 node, const edit::Basis& s,
                                  const edit::Sc2Flight& flight, f32 longest, renderer::SceneOverlay& overlay,
                                  const tools::CameraProjection& projection, u32 tool, bool all,
                                  std::vector<Handle>& handles) {
    if (tool != 5 && !all)
        return;
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    // The kill sphere in the elements' space; the noise in the world's.
    const edit::Sc2FlightUnits units = edit::Sc2FlightUnitsOf(p, sc2FrameScale_, unit_);
    const f32 u = unit_;
    const Vector4f colour = tool == 5 ? kShape : kFaint;
    const Vector4f faint{colour.x, colour.y, colour.z, colour.w * 0.35f};
    const Vector4f kill{0.92f, 0.30f, 0.26f, colour.w};

    // The kill sphere (D§5.4): kept while the squared distance is at most the
    // record's number, so drawn at its root, at the emitter's origin.
    if (const f32 radius = edit::Sc2KillSphereRadius(p.killRadius) * units.kill; radius > 0.0f) {
        Polyline(overlay, edit::SphereOutline(s.origin, radius, projection.eye, 64), kill);
        // A particle born past it lives one frame: the shape there, in red.
        const edit::Sc2ShapeLines drawn = edit::Sc2ShapeDrawing(edit::Sc2ShapeOf(p), s, units.shape, projection.eye);
        for (const auto* group : {&drawn.outer, &drawn.hatch})
            for (const std::vector<Vector3f>& line : *group)
                for (usize i = 1; i < line.size(); ++i)
                    if (((line[i - 1] + line[i]) * 0.5f - s.origin).length() > radius)
                        overlay.AddLine(line[i - 1], line[i], kill);
        if (tool == 5)
            handles.push_back({Field::Sc2KillRadius, s.origin + projection.right * radius, {}, false, Mark::Dot});
    }

    // Noise (D§5.5): the tube round the base flight, the amplitude muted near
    // birth, and one noisy flight through it at a fixed phase.
    if (p.noiseAmplitude > 0.0f && flight.lifetime > 0.0f) {
        const f32 amplitude = p.noiseAmplitude * u;
        constexpr int kRings = 12;
        for (int i = 1; i <= kRings; ++i) {
            const f32 age = static_cast<f32>(i) / kRings;
            const edit::Sc2FlightState at = edit::Sc2FlightStateAt(s, flight, flight.lifetime * age);
            const Vector3f along = at.velocity.length() > 1e-6f ? at.velocity * (1.0f / at.velocity.length()) : flight.dir;
            if (const f32 r = amplitude * edit::Sc2NoiseMute(age, p.noiseEdge); r > 1e-5f)
                Ring(overlay, at.position, along, r, faint);
        }
        Polyline(overlay,
                 edit::Sc2NoisyPath(s, flight, amplitude, p.noiseFrequency, p.noiseCoherence, p.noiseEdge,
                                    0.37f * p.noiseCoherence, 96),
                 colour);
        if (tool == 5) {
            const edit::Sc2FlightState tail = edit::Sc2FlightStateAt(s, flight, flight.lifetime);
            const Vector3f along =
                tail.velocity.length() > 1e-6f ? tail.velocity * (1.0f / tail.velocity.length()) : flight.dir;
            Vector3f side = cross(along, projection.forward);
            side = side.length() > 1e-4f ? side * (1.0f / side.length()) : projection.right;
            const f32 mute = edit::Sc2NoiseMute(1.0f, p.noiseEdge);
            Handle rim{Field::Sc2NoiseAmplitude, tail.position + side * std::max(amplitude * mute, 0.05f * u)};
            rim.centre = tail.position;
            rim.up = along;
            handles.push_back(rim);
            handles.push_back({Field::Sc2FlightNoiseEdge,
                               edit::Sc2FlightAt(s, flight, flight.lifetime * std::clamp(p.noiseEdge, 0.0f, 1.0f)), {},
                               false, Mark::Diamond});
            if (!dragging_)
                grabNoiseMute_ = mute;
        }
    }

    // The bounce (D§10.3): Terrain Collision's arcs off the grid, each by the
    // runtime's response, over the longest life; the first rebound's apex is
    // the bounce, its landing the friction.
    edit::Sc2Flight longFlight = flight;
    longFlight.lifetime = std::max(longest, flight.lifetime);
    if ((p.flags & edit::kSc2CollideTerrain) && longFlight.lifetime > 0.0f) {
        const edit::Sc2Bounce b = edit::Sc2BounceArcs(s, longFlight, renderer::physics::kGroundZ, p.bounce, p.friction,
                                                      p.collisionDieBounce, units.gravity);
        for (usize i = 0; i < b.arcs.size(); ++i)
            Polyline(overlay, b.arcs[i], i == 0 ? faint : colour);
        const f32 tick = tools::WorldSizeForPixels(projection, s.origin, 5.0f);
        for (const Vector3f& c : b.contacts) {
            overlay.AddLine(c - Vector3f{tick, 0, 0}, c + Vector3f{tick, 0, 0}, colour);
            overlay.AddLine(c - Vector3f{0, tick, 0}, c + Vector3f{0, tick, 0}, colour);
        }
        if (tool == 5 && !b.contacts.empty()) {
            if (b.apex)
                handles.push_back({Field::Sc2Bounce, *b.apex, {}, false, Mark::Dot, {}, Vector3f{0, 0, 1}});
            if (b.landing)
                handles.push_back({Field::Sc2Friction, *b.landing, {}, false, Mark::Diamond});
        }
        if (!dragging_) {
            // The bounce's handles solve on the flight they were drawn on.
            grabLongest_ = longFlight.lifetime;
            grabContact_ = b.contacts.empty() ? s.origin : b.contacts.front();
            grabBounce_ = p.bounce;
            grabFriction_ = p.friction;
            grabDie_ = p.collisionDieBounce;
        }
    }
}

} // namespace whiteout::flakes

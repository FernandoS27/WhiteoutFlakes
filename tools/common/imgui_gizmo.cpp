#include "imgui_gizmo.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace whiteout::flakes::tools {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

// Handle ids. Move and Rotate never coexist, so one numbering serves both.
constexpr i32 kNone = -1;
constexpr i32 kAxis0 = 0;  // .. kAxis0 + 2: the three arrows, or the three rings
constexpr i32 kPlane0 = 3; // .. kPlane0 + 2: the three plane quads (Move only)
constexpr i32 kScreen = 6; // the centre disc: screen-plane move, or trackball
constexpr i32 kViewRing = 7; // Rotate only: the ring around the view axis
/// A tool's own handle (UX §4). It shares this one drag with the gizmo, so a
/// handle cannot be grabbed while an axis is held and neither can resume
/// against the other's grab.
constexpr i32 kHandle = 8;
constexpr f32 kHandlePick = 9.0f; // px
constexpr f32 kHandleSegments = 48.0f;

/// A handle whose direction is this close to the view axis cannot be aimed at,
/// so it is dimmed and dropped from the hit test rather than left as a trap.
constexpr f32 kDegenerateCos = 0.990f; // ~8 degrees
constexpr f32 kDegenerateSin = 0.139f; // the same angle, the other way round

constexpr f32 kAxisPick = 7.0f;  // px
constexpr f32 kRingPick = 7.0f;  // px
constexpr f32 kRingSegments = 72.0f;

GizmoColors s_colors;

ImU32 Fade(ImU32 c, f32 alpha) {
    const ImU32 a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
    return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

/// The handle in hand's colour, at @p alpha of 255.
ImU32 Hot(i32 alpha = 255) {
    return Fade(s_colors.hot | IM_COL32_A_MASK, static_cast<f32>(alpha) / 255.0f);
}

ImU32 AxisColor(i32 axis, bool hot) {
    return hot ? Hot() : Fade(s_colors.axis[axis < 2 ? axis : 2] | IM_COL32_A_MASK, 235.0f / 255.0f);
}

bool PointInQuad(ImVec2 p, const ImVec2 q[4]) {
    bool pos = false;
    bool neg = false;
    for (i32 i = 0; i < 4; ++i) {
        const ImVec2& a = q[i];
        const ImVec2& b = q[(i + 1) & 3];
        const f32 s = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        pos |= (s > 0.0f);
        neg |= (s < 0.0f);
    }
    return !(pos && neg);
}

/// One drag, from the press that started it. Everything here is captured once,
/// at `began`, so a camera the user orbits mid-drag cannot change what the drag
/// has already meant.
struct GizmoState {
    i32 active = kNone;
    /// Who grabbed it. Only that host's calls solve against this drag, and only
    /// its ResetGizmo drops it.
    GizmoOwner owner = GizmoOwner::Nodes;
    GizmoMode mode = GizmoMode::Move;
    Vector3f origin{0, 0, 0};
    Vector3f axis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    /// Axis move: the parameter along the axis where the grab landed.
    f32 grabT = 0.0f;
    /// Plane / screen move: the world point where the grab landed.
    Vector3f grabPoint{0, 0, 0};
    /// Rotate: the angle the grab landed at, in the ring's own plane.
    f32 grabAngle = 0.0f;
    ImVec2 grabMouse{0, 0};
    /// The handle's shape, its value when it was grabbed, and where it stands
    /// now (UX §4). Only read while @ref active is `kHandle`.
    HandleShape shape = HandleShape::Arrow;
    f32 grabValue = 0.0f;
    f32 value = 0.0f;
    /// Aim: which end is held, and whether it was grabbed on the eye's side.
    bool farEnd = false;
    bool facing = true;
    /// Held rather than recomputed when a solve degenerates (§8.3).
    Vector3f translation{0, 0, 0};
    Vector3f rotationAxis{0, 0, 1};
    f32 rotationAngle = 0.0f;
    Vector3f scale{1, 1, 1};
};

/// The smallest factor a scale drag hands back: a drag through the origin
/// would otherwise mirror the node, which no scale handle is for.
constexpr f32 kMinScale = 0.01f;

f32 SnapScale(f32 factor, f32 step) {
    if (step > 0.0f)
        factor = std::max(step, std::round(factor / step) * step);
    return std::max(factor, kMinScale);
}
GizmoState s_gizmo;

Matrix44f DeltaMatrix(const GizmoState& state) {
    if (state.mode == GizmoMode::Move)
        return Matrix44f::translation(state.translation);
    if (state.mode == GizmoMode::Scale) {
        // Along the frame's own axes, about its origin: the sum of each axis's
        // outer product with itself, weighted by its factor.
        Matrix44f s = Matrix44f::identity();
        for (i32 r = 0; r < 3; ++r)
            for (i32 c = 0; c < 3; ++c) {
                f32 v = 0.0f;
                for (i32 a = 0; a < 3; ++a)
                    v += state.scale.data[a] * state.axis[a].data[r] * state.axis[a].data[c];
                s.data[r][c] = v;
            }
        return Matrix44f::translation(-state.origin) * s * Matrix44f::translation(state.origin);
    }
    // Rotation about the gizmo's own origin: back to the origin, turn, out again.
    const Matrix44f r =
        Matrix44f::rotation(Quaternion::from_axis_angle(state.rotationAxis, state.rotationAngle));
    // Matrix44f::rotation is the column-vector form; transpose for row vectors,
    // exactly as wem::ToMatrix does.
    Matrix44f rowR = Matrix44f::identity();
    for (i32 a = 0; a < 3; ++a)
        for (i32 b = 0; b < 3; ++b)
            rowR.data[a][b] = r.data[b][a];
    return Matrix44f::translation(-state.origin) * rowR * Matrix44f::translation(state.origin);
}

/// The dragged handle's reading, as the plate shows it: numbers and axis
/// letters only, so the widget stays inside its host-agnostic contract and
/// needs no translation (EDIT_MODE_READABILITY_DESIGN.md §9).
void FormatReadout(const GizmoState& g, char* out, usize size) {
    static constexpr char kLetter[3] = {'X', 'Y', 'Z'};
    const i32 h = g.active;
    const bool axis = h >= kAxis0 && h < kAxis0 + 3;
    const bool plane = h >= kPlane0 && h < kPlane0 + 3;
    const f32 degrees = g.rotationAngle * (180.0f / kPi);
    // "\xC2\xB0" is the degree sign and "\xC3\x97" the multiplication sign:
    // both Latin-1, so every font the host bakes has them.
    switch (g.mode) {
    case GizmoMode::Move:
        if (axis) {
            std::snprintf(out, size, "%c %+.2f", kLetter[h - kAxis0],
                          g.translation.dot(g.axis[h - kAxis0]));
        } else if (plane) {
            const i32 a = h - kPlane0;
            std::snprintf(out, size, "%+.2f, %+.2f", g.translation.dot(g.axis[(a + 1) % 3]),
                          g.translation.dot(g.axis[(a + 2) % 3]));
        } else {
            std::snprintf(out, size, "%+.2f, %+.2f, %+.2f", g.translation.dot(g.axis[0]),
                          g.translation.dot(g.axis[1]), g.translation.dot(g.axis[2]));
        }
        return;
    case GizmoMode::Rotate:
        if (axis)
            std::snprintf(out, size, "%c %+.1f\xC2\xB0", kLetter[h - kAxis0], degrees);
        else
            std::snprintf(out, size, "%+.1f\xC2\xB0", degrees);
        return;
    case GizmoMode::Scale:
        // An axis moves one factor, a plane two alike and the centre all three:
        // one number says each of them.
        std::snprintf(out, size, "\xC3\x97%.3f",
                      axis    ? g.scale.data[h - kAxis0]
                      : plane ? g.scale.data[(h - kPlane0 + 1) % 3]
                              : g.scale.data[0]);
        return;
    }
}

/// §9's feedback while a drag is held — the responsiveness half of the gizmo.
/// Drawn from the drag's OWN state, captured at the press, so it reads the
/// same whatever the host does to the frame it passes in mid-drag.
void DrawDragFeedback(ImDrawList* dl, const CameraProjection& camera, ImVec2 originPx, f32 length,
                      f32 viewRingR, f32 dpi, const GizmoOptions& options) {
    const GizmoState& g = s_gizmo;
    const i32 h = g.active;
    const bool axis = h >= kAxis0 && h < kAxis0 + 3;
    const ImU32 hot = AxisColor(0, true);

    // ---- The axis guide, and the snap ticks along it ----
    // The dragged axis across the whole view, so the drag reads against the
    // model and not against the handle.
    ImVec2 o;
    ImVec2 tip;
    if (axis && g.mode != GizmoMode::Rotate && WorldToScreen(camera, g.origin, &o) &&
        WorldToScreen(camera, g.origin + g.axis[h - kAxis0] * length, &tip)) {
        const f32 dx = tip.x - o.x;
        const f32 dy = tip.y - o.y;
        const f32 len = std::sqrt(dx * dx + dy * dy);
        if (len > 1e-3f) {
            const ImVec2 d(dx / len, dy / len);
            const ImVec2 lo = dl->GetClipRectMin();
            const ImVec2 hi = dl->GetClipRectMax();
            const f32 span = (hi.x - lo.x) + (hi.y - lo.y);
            dl->AddLine(ImVec2(o.x - d.x * span, o.y - d.y * span),
                        ImVec2(o.x + d.x * span, o.y + d.y * span),
                        Fade(AxisColor(h - kAxis0, false), 0.3f), 1.0f * dpi);
            // At the step, centred on where the drag has got to rather than on
            // where it began, and only while they are far enough apart to be
            // ticks and not a smear.
            const f32 step = options.translateSnap;
            const f32 stepPx = len / std::max(length, 1e-6f) * step;
            if (g.mode == GizmoMode::Move && step > 0.0f && stepPx >= 6.0f * dpi) {
                const Vector3f dir = g.axis[h - kAxis0];
                const i32 at = static_cast<i32>(std::round(g.translation.dot(dir) / step));
                const i32 reach = std::min(40, static_cast<i32>(span / stepPx) + 1);
                const ImVec2 n(-d.y, d.x);
                const f32 half = 4.0f * dpi;
                for (i32 k = at - reach; k <= at + reach; ++k) {
                    ImVec2 p;
                    if (!WorldToScreen(camera, g.origin + dir * (step * static_cast<f32>(k)), &p))
                        continue;
                    dl->AddLine(ImVec2(p.x - n.x * half, p.y - n.y * half),
                                ImVec2(p.x + n.x * half, p.y + n.y * half), Fade(hot, 0.4f),
                                1.0f * dpi);
                }
            }
        }
    }

    // ---- The rotation arc ----
    // From where the ring was grabbed to where the turn has got to, in the
    // ring's own plane, with a radial tick at each end.
    if (g.mode == GizmoMode::Rotate && (axis || h == kViewRing) &&
        std::abs(g.rotationAngle) > 1e-4f) {
        const auto at = [&](f32 angle, f32 scale, ImVec2* out) {
            if (h == kViewRing) {
                const f32 r = viewRingR * scale;
                *out = ImVec2(originPx.x + std::cos(angle) * r, originPx.y + std::sin(angle) * r);
                return true;
            }
            const i32 a = h - kAxis0;
            const Vector3f u = g.axis[(a + 1) % 3];
            const Vector3f v = g.axis[(a + 2) % 3];
            return WorldToScreen(camera,
                                 g.origin + (u * std::cos(angle) + v * std::sin(angle)) *
                                                (length * scale),
                                 out);
        };
        const i32 slices =
            std::max(2, static_cast<i32>(std::abs(g.rotationAngle) / (2.0f * kPi) * 72.0f) + 1);
        dl->PathLineTo(originPx);
        bool ok = true;
        for (i32 i = 0; i <= slices && ok; ++i) {
            ImVec2 p;
            ok = at(g.grabAngle + g.rotationAngle * (static_cast<f32>(i) / slices), 1.0f, &p);
            dl->PathLineTo(p);
        }
        if (ok)
            dl->PathFillConcave(Fade(hot, 0.25f));
        else
            dl->PathClear();
        for (const f32 end : {g.grabAngle, g.grabAngle + g.rotationAngle}) {
            ImVec2 inner;
            ImVec2 outer;
            if (at(end, 0.8f, &inner) && at(end, 1.15f, &outer))
                dl->AddLine(inner, outer, hot, 2.0f * dpi);
        }
    }

    // ---- The readout ----
    // Beside the origin, below and right of the centre disc, on a plate: the
    // numbers sit over the model, and a textured mesh is the worst background
    // a line of text can have.
    char text[64];
    FormatReadout(g, text, sizeof(text));
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 plate(originPx.x + 18.0f * dpi, originPx.y + 14.0f * dpi);
    const f32 pad = 4.0f * dpi;
    dl->AddRectFilled(ImVec2(plate.x - pad, plate.y - pad),
                      ImVec2(plate.x + size.x + pad, plate.y + size.y + pad),
                      IM_COL32(18, 20, 26, 220), 3.0f * dpi);
    dl->AddText(plate, IM_COL32(242, 242, 246, 255), text);
}

} // namespace

bool RingPointFacesEye(const Vector3f& point, const Vector3f& origin, const Vector3f& eye) {
    // The eye's ray to the point against the ring's own radius there: when the
    // two point the same way, the eye is looking past the centre to reach it.
    return (point - eye).dot(point - origin) <= 0.0f;
}

namespace {

/// The same, as @p camera sees it: an orthographic one along its own forward,
/// which is every sight line it has.
bool RingPointFaces(const CameraProjection& camera, const Vector3f& point, const Vector3f& origin) {
    if (camera.orthographic)
        return camera.forward.dot(point - origin) <= 0.0f;
    return RingPointFacesEye(point, origin, camera.eye);
}

} // namespace

void SetGizmoColors(const GizmoColors& colors) {
    s_colors = colors;
}

void ResetGizmo(GizmoOwner owner) {
    // Somebody else's drag, or none: nothing of this host's to drop. An overlay
    // that stands down every frame while another one drags would otherwise
    // clear the drag under it (EDIT_MODE_MODELLING_DESIGN.md §5.3).
    if (s_gizmo.active != kNone && s_gizmo.owner != owner)
        return;
    s_gizmo = GizmoState{};
}

bool GizmoIsDragging() {
    return s_gizmo.active != kNone;
}

GizmoResult DrawGizmo(ImDrawList* dl, const CameraProjection& camera, const GizmoFrame& frame,
                      const GizmoOptions& options) {
    GizmoResult result;

    ImVec2 originPx;
    if (!WorldToScreen(camera, frame.origin, &originPx)) {
        // Behind the eye: nothing to draw and nothing to grab, and an in-flight
        // drag has nowhere to resolve. A handle's drag stands somewhere else and
        // is left alone.
        if (s_gizmo.active != kNone && s_gizmo.active != kHandle && s_gizmo.owner == options.owner)
            ResetGizmo(options.owner);
        return result;
    }

    // Screen-constant: the world size of the handles is recomputed per frame so
    // they stay grabbable at any zoom (§8.1).
    const f32 dpi = std::max(options.dpiScale, 0.1f);
    const f32 radiusPx = options.pixelRadius * dpi;
    const f32 axisPick = kAxisPick * dpi;
    const f32 ringPick = kRingPick * dpi;
    const f32 length = WorldSizeForPixels(camera, frame.origin, radiusPx);
    const bool rotate = options.mode == GizmoMode::Rotate;
    const bool scaling = options.mode == GizmoMode::Scale;

    // ---- Geometry, projected once and reused by the draw and the hit test ----
    struct AxisView {
        bool usable = false; ///< Not degenerate against the view direction.
        bool tipOk = false;
        ImVec2 tip{0, 0};
        /// Rotate only: the projected ring, and whether each SEGMENT (i to
        /// i + 1) faces the eye — decided once, here, and read by both the hit
        /// test and the draw so the two cannot disagree about the back half.
        ImVec2 ring[static_cast<i32>(kRingSegments)];
        bool facing[static_cast<i32>(kRingSegments)] = {};
        bool ringOk = false;
    };
    AxisView view[3];
    const i32 segments = static_cast<i32>(kRingSegments);

    for (i32 a = 0; a < 3; ++a) {
        const Vector3f dir = frame.axis[a];
        const f32 align = std::abs(dir.dot(camera.forward));
        if (!rotate) {
            view[a].tipOk = WorldToScreen(camera, frame.origin + dir * length, &view[a].tip);
            view[a].usable = view[a].tipOk && align < kDegenerateCos;
            continue;
        }
        // A ring seen edge-on is the degenerate one — its normal is the axis, so
        // "edge-on" is the axis lying across the view rather than along it.
        view[a].usable = align > kDegenerateSin;
        // Two in-plane axes for the ring.
        const Vector3f u = frame.axis[(a + 1) % 3];
        const Vector3f v = frame.axis[(a + 2) % 3];
        bool ok = true;
        for (i32 i = 0; i < segments && ok; ++i) {
            const f32 t = (static_cast<f32>(i) / kRingSegments) * 2.0f * kPi;
            const Vector3f p =
                frame.origin + u * (std::cos(t) * length) + v * (std::sin(t) * length);
            ok = WorldToScreen(camera, p, &view[a].ring[i]);
            // At the segment's middle, which is where the draw asked before.
            const f32 m = ((static_cast<f32>(i) + 0.5f) / kRingSegments) * 2.0f * kPi;
            view[a].facing[i] = RingPointFaces(
                camera, frame.origin + u * (std::cos(m) * length) + v * (std::sin(m) * length), frame.origin);
        }
        view[a].ringOk = ok;
        view[a].usable &= ok;
    }

    // ---- Hit test: centre, then planes, then axes (§8.2) ----
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 discR = radiusPx * 0.11f;
    const f32 viewRingR = radiusPx * 1.16f;
    i32 hot = kNone;
    ImVec2 planeQuad[3][4];
    bool planeOk[3] = {false, false, false};

    if (!rotate) {
        for (i32 a = 0; a < 3; ++a) {
            const Vector3f u = frame.axis[(a + 1) % 3];
            const Vector3f v = frame.axis[(a + 2) % 3];
            const f32 lo = length * 0.32f;
            const f32 hi = length * 0.62f;
            bool ok = true;
            ok &= WorldToScreen(camera, frame.origin + u * lo + v * lo, &planeQuad[a][0]);
            ok &= WorldToScreen(camera, frame.origin + u * hi + v * lo, &planeQuad[a][1]);
            ok &= WorldToScreen(camera, frame.origin + u * hi + v * hi, &planeQuad[a][2]);
            ok &= WorldToScreen(camera, frame.origin + u * lo + v * hi, &planeQuad[a][3]);
            // A plane quad seen edge-on is as unaimable as an edge-on ring.
            planeOk[a] = ok && std::abs(frame.axis[a].dot(camera.forward)) > kDegenerateSin;
        }
    }

    const bool takesInput = options.inputEnabled && !options.dimmed;
    if (takesInput && s_gizmo.active == kNone) {
        const f32 dxc = mouse.x - originPx.x;
        const f32 dyc = mouse.y - originPx.y;
        const f32 fromCentre = std::sqrt(dxc * dxc + dyc * dyc);
        if (fromCentre <= discR) {
            hot = kScreen;
        } else if (!rotate) {
            for (i32 a = 0; a < 3 && hot == kNone; ++a)
                if (planeOk[a] && PointInQuad(mouse, planeQuad[a]))
                    hot = kPlane0 + a;
            f32 best = axisPick;
            for (i32 a = 0; a < 3; ++a) {
                if (!view[a].usable)
                    continue;
                const f32 d = DistanceToSegment(mouse, originPx, view[a].tip);
                if (d < best) {
                    best = d;
                    hot = kAxis0 + a;
                }
            }
        } else {
            f32 best = ringPick;
            for (i32 a = 0; a < 3; ++a) {
                if (!view[a].usable)
                    continue;
                for (i32 i = 0; i < segments; ++i) {
                    if (!view[a].facing[i])
                        continue; // not drawn, so not there to be aimed at
                    const f32 d = DistanceToSegment(mouse, view[a].ring[i],
                                                    view[a].ring[(i + 1) % segments]);
                    if (d < best) {
                        best = d;
                        hot = kAxis0 + a;
                    }
                }
            }
            if (hot == kNone && std::abs(fromCentre - viewRingR) <= ringPick)
                hot = kViewRing;
        }
    }

    // ---- Grab ----
    if (takesInput && s_gizmo.active == kNone && hot != kNone &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        Vector3f rayO, rayD;
        ScreenToRay(camera, mouse, &rayO, &rayD);
        s_gizmo = GizmoState{};
        s_gizmo.active = hot;
        s_gizmo.owner = options.owner;
        s_gizmo.mode = options.mode;
        s_gizmo.origin = frame.origin;
        for (i32 a = 0; a < 3; ++a)
            s_gizmo.axis[a] = frame.axis[a];
        s_gizmo.grabMouse = mouse;

        if (scaling) {
            if (hot >= kAxis0 && hot < kAxis0 + 3) {
                RayAxisClosest(rayO, rayD, frame.origin, frame.axis[hot - kAxis0], &s_gizmo.grabT);
            } else if (hot >= kPlane0 && hot < kPlane0 + 3) {
                RayPlane(rayO, rayD, frame.origin, frame.axis[hot - kPlane0], &s_gizmo.grabPoint);
            }
        } else if (!rotate) {
            if (hot >= kAxis0 && hot < kAxis0 + 3) {
                RayAxisClosest(rayO, rayD, frame.origin, frame.axis[hot - kAxis0], &s_gizmo.grabT);
            } else {
                const Vector3f normal =
                    (hot == kScreen) ? camera.forward : frame.axis[hot - kPlane0];
                RayPlane(rayO, rayD, frame.origin, normal, &s_gizmo.grabPoint);
            }
        } else if (hot >= kAxis0 && hot < kAxis0 + 3) {
            const i32 a = hot - kAxis0;
            Vector3f hit;
            if (RayPlane(rayO, rayD, frame.origin, frame.axis[a], &hit)) {
                const Vector3f r = hit - frame.origin;
                s_gizmo.grabAngle = std::atan2(r.dot(frame.axis[(a + 2) % 3]),
                                               r.dot(frame.axis[(a + 1) % 3]));
            }
            s_gizmo.rotationAxis = frame.axis[a];
        } else if (hot == kViewRing) {
            s_gizmo.grabAngle = std::atan2(mouse.y - originPx.y, mouse.x - originPx.x);
            s_gizmo.rotationAxis = camera.forward;
        }
        result.began = true;
    }

    // ---- Solve ----
    // Ours only: another host's drag is in the same state, and reading it here
    // would hand this caller a delta from a gesture it never started.
    const bool owns =
        s_gizmo.active != kNone && s_gizmo.active != kHandle && s_gizmo.owner == options.owner;
    if (owns) {
        const Vector3f prevT = s_gizmo.translation;
        const f32 prevA = s_gizmo.rotationAngle;
        const Vector3f prevAxis = s_gizmo.rotationAxis;
        const Vector3f prevS = s_gizmo.scale;

        Vector3f rayO, rayD;
        ScreenToRay(camera, mouse, &rayO, &rayD);
        const i32 h = s_gizmo.active;

        if (!ImGui::IsMousePosValid()) {
            // A pointer that is nowhere — focus lost, and ImGui has put it at
            // -FLT_MAX — holds the last solution: an angle to it is garbage.
        } else if (s_gizmo.mode == GizmoMode::Scale) {
            if (h >= kAxis0 && h < kAxis0 + 3) {
                // The pointer's distance along the axis over the grab's.
                f32 t = 0.0f;
                const i32 a = h - kAxis0;
                if (RayAxisClosest(rayO, rayD, s_gizmo.origin, s_gizmo.axis[a], &t) &&
                    std::abs(s_gizmo.grabT) > 1e-6f) {
                    s_gizmo.scale = Vector3f{1, 1, 1};
                    s_gizmo.scale.data[a] = SnapScale(t / s_gizmo.grabT, options.scaleSnap);
                }
            } else if (h >= kPlane0 && h < kPlane0 + 3) {
                // Two axes together, by the distance from the origin in the plane.
                const i32 a = h - kPlane0;
                Vector3f hit;
                const f32 grab = (s_gizmo.grabPoint - s_gizmo.origin).length();
                if (RayPlane(rayO, rayD, s_gizmo.origin, s_gizmo.axis[a], &hit) && grab > 1e-6f) {
                    const f32 k = SnapScale((hit - s_gizmo.origin).length() / grab, options.scaleSnap);
                    s_gizmo.scale = Vector3f{k, k, k};
                    s_gizmo.scale.data[a] = 1.0f;
                }
            } else if (h == kScreen) {
                // Uniform, and multiplicative, so no drag passes through zero.
                const f32 travel = (mouse.x - s_gizmo.grabMouse.x) - (mouse.y - s_gizmo.grabMouse.y);
                const f32 k = SnapScale(std::exp(travel / std::max(radiusPx, 1.0f)),
                                        options.scaleSnap);
                s_gizmo.scale = Vector3f{k, k, k};
            }
        } else if (s_gizmo.mode == GizmoMode::Move) {
            if (h >= kAxis0 && h < kAxis0 + 3) {
                const Vector3f axis = s_gizmo.axis[h - kAxis0];
                f32 t = 0.0f;
                if (RayAxisClosest(rayO, rayD, s_gizmo.origin, axis, &t))
                    s_gizmo.translation = axis * SnapDelta(t - s_gizmo.grabT, options.translateSnap);
            } else {
                const Vector3f normal =
                    (h == kScreen) ? camera.forward : s_gizmo.axis[h - kPlane0];
                Vector3f hit;
                if (RayPlane(rayO, rayD, s_gizmo.origin, normal, &hit)) {
                    Vector3f d = hit - s_gizmo.grabPoint;
                    if (options.translateSnap > 0.0f) {
                        // Quantise along the plane's own axes, or a snapped drag
                        // would step in whatever direction the ray happened to
                        // move rather than in the handle's.
                        const Vector3f u = (h == kScreen) ? camera.right
                                                          : s_gizmo.axis[(h - kPlane0 + 1) % 3];
                        const Vector3f v = (h == kScreen) ? camera.up
                                                          : s_gizmo.axis[(h - kPlane0 + 2) % 3];
                        d = u * SnapDelta(d.dot(u), options.translateSnap) +
                            v * SnapDelta(d.dot(v), options.translateSnap);
                    }
                    s_gizmo.translation = d;
                }
            }
        } else if (h >= kAxis0 && h < kAxis0 + 3) {
            const i32 a = h - kAxis0;
            const Vector3f axis = s_gizmo.axis[a];
            Vector3f hit;
            if (RayPlane(rayO, rayD, s_gizmo.origin, axis, &hit)) {
                const Vector3f r = hit - s_gizmo.origin;
                const f32 angle = std::atan2(r.dot(s_gizmo.axis[(a + 2) % 3]),
                                             r.dot(s_gizmo.axis[(a + 1) % 3]));
                f32 d = angle - s_gizmo.grabAngle;
                while (d > kPi)
                    d -= 2.0f * kPi;
                while (d < -kPi)
                    d += 2.0f * kPi;
                s_gizmo.rotationAxis = axis;
                s_gizmo.rotationAngle = SnapDelta(d, options.rotateSnapRad);
            }
        } else if (h == kViewRing) {
            const f32 angle = std::atan2(mouse.y - originPx.y, mouse.x - originPx.x);
            f32 d = angle - s_gizmo.grabAngle;
            while (d > kPi)
                d -= 2.0f * kPi;
            while (d < -kPi)
                d += 2.0f * kPi;
            // Screen y runs down, so a clockwise drag is a positive turn about
            // the axis pointing into the screen.
            s_gizmo.rotationAxis = camera.forward;
            s_gizmo.rotationAngle = SnapDelta(d, options.rotateSnapRad);
        } else if (h == kScreen) {
            const f32 k = kPi / std::max(radiusPx, 1.0f);
            const Quaternion q =
                Quaternion::from_axis_angle(camera.up, -(mouse.x - s_gizmo.grabMouse.x) * k) *
                Quaternion::from_axis_angle(camera.right, (mouse.y - s_gizmo.grabMouse.y) * k);
            const auto aa = q.to_axis_angle();
            s_gizmo.rotationAxis = aa.first;
            s_gizmo.rotationAngle = aa.second;
        }

        result.dragging = true;
        hot = s_gizmo.active;
        result.changed = (s_gizmo.translation != prevT) || (s_gizmo.rotationAngle != prevA) ||
                         (s_gizmo.rotationAxis != prevAxis) || (s_gizmo.scale != prevS);

        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            result.ended = true;
            result.dragging = false;
        }
    }

    // What the pointer will do, said by the cursor as well as by the colour: a
    // hand over something that will grab, and the move cursor while it is held.
    if (takesInput) {
        if (s_gizmo.active != kNone)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        else if (hot != kNone)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    // ---- Draw ----
    // The hot handle is heavier as well as yellow (§9): a colour change alone
    // is the cue that is hardest to see on a busy model.
    const f32 th = 2.4f * dpi;
    const f32 thHot = 3.6f * dpi;
    // Away from the gizmo, the handles that are not being aimed at step back,
    // so the gizmo is not a permanent obstruction over a small rig; they return
    // as the pointer comes in. A pointer that is nowhere is far away.
    const f32 px = mouse.x - originPx.x;
    const f32 py = mouse.y - originPx.y;
    const f32 reach = radiusPx * 1.4f;
    const bool distant = !ImGui::IsMousePosValid() || px * px + py * py > reach * reach;
    const auto ink = [&](ImU32 c) { return options.dimmed ? Fade(c, 0.3f) : c; };
    const auto rest = [&](ImU32 c, bool on) { return distant && !on ? Fade(c, 0.6f) : c; };
    if (!rotate) {
        for (i32 a = 0; a < 3; ++a) {
            const bool on = hot == kAxis0 + a;
            ImU32 col = rest(ink(AxisColor(a, on)), on);
            if (!view[a].usable)
                col = Fade(col, 0.25f);
            if (!view[a].tipOk || (!view[a].usable && !on))
                continue;
            const ImVec2 tip = view[a].tip;
            dl->AddLine(originPx, tip, col, on ? thHot : th);
            // The heads and boxes grow with the line, by a fifth when hot.
            const f32 grow = (on ? 1.2f : 1.0f) * dpi;
            if (scaling) {
                // A box at the end, which is how every editor tells the scale
                // handle from the move arrow.
                const f32 b = 5.0f * grow;
                dl->AddRectFilled(ImVec2(tip.x - b, tip.y - b), ImVec2(tip.x + b, tip.y + b), col);
                continue;
            }
            // The head: a screen-space triangle on the axis's own direction, so
            // it points the way the arrow does at any perspective.
            const f32 dx = tip.x - originPx.x;
            const f32 dy = tip.y - originPx.y;
            const f32 len = std::sqrt(dx * dx + dy * dy);
            if (len > 1e-3f) {
                const ImVec2 d(dx / len, dy / len);
                const ImVec2 n(-d.y, d.x);
                const f32 hl = 11.0f * grow;
                const f32 hw = 4.5f * grow;
                dl->AddTriangleFilled(ImVec2(tip.x + d.x * hl, tip.y + d.y * hl),
                                      ImVec2(tip.x + n.x * hw, tip.y + n.y * hw),
                                      ImVec2(tip.x - n.x * hw, tip.y - n.y * hw), col);
            }
        }
        for (i32 a = 0; a < 3; ++a) {
            if (!planeOk[a])
                continue;
            const bool on = hot == kPlane0 + a;
            const ImU32 col = rest(ink(AxisColor(a, on)), on);
            dl->AddConvexPolyFilled(planeQuad[a], 4, Fade(col, on ? 0.55f : 0.22f));
            dl->AddPolyline(planeQuad[a], 4, col, ImDrawFlags_Closed, (on ? 2.0f : 1.4f) * dpi);
        }
        // The disc grows when hot, and only in the drawing: its hit radius stays
        // where it was, so the growth cannot capture a pointer that was on a
        // plane handle the frame before.
        dl->AddCircleFilled(originPx, hot == kScreen ? radiusPx * 0.14f : discR,
                            rest(ink(hot == kScreen ? Hot(210) : IM_COL32(210, 210, 216, 150)),
                                 hot == kScreen));
    } else {
        for (i32 a = 0; a < 3; ++a) {
            if (!view[a].ringOk)
                continue;
            const bool on = hot == kAxis0 + a;
            ImU32 col = rest(ink(AxisColor(a, on)), on);
            if (!view[a].usable)
                col = Fade(col, 0.25f);
            // Back-half culled against the ring's own plane, which is what makes
            // a ring read as a circle in space rather than as a flat disc. The
            // hot ring is drawn whole, so a drag can be followed round the back.
            for (i32 i = 0; i < segments; ++i) {
                if (!view[a].facing[i] && !on)
                    continue;
                dl->AddLine(view[a].ring[i], view[a].ring[(i + 1) % segments], col,
                            on ? thHot : th);
            }
        }
        dl->AddCircle(originPx, viewRingR,
                      rest(ink(hot == kViewRing ? Hot() : IM_COL32(190, 194, 204, 170)),
                           hot == kViewRing),
                      0, hot == kViewRing ? thHot : 1.6f * dpi);
        dl->AddCircleFilled(originPx, hot == kScreen ? radiusPx * 0.14f : discR,
                            rest(ink(hot == kScreen ? Hot(210) : IM_COL32(210, 210, 216, 120)),
                                 hot == kScreen));
    }

    // Last, over the handles: while a drag is held, what it has done so far.
    if (s_gizmo.active != kNone && !options.dimmed)
        DrawDragFeedback(dl, camera, originPx, length, viewRingR, dpi, options);

    result.hovered = hot != kNone;
    result.delta = DeltaMatrix(s_gizmo);
    result.translation = s_gizmo.translation;
    result.rotationAxis = s_gizmo.rotationAxis;
    result.rotationAngle = s_gizmo.rotationAngle;
    result.scale = s_gizmo.scale;
    if (!owns) {
        result.delta = Matrix44f::identity();
        result.translation = Vector3f{0, 0, 0};
        result.rotationAngle = 0.0f;
        result.scale = Vector3f{1, 1, 1};
    }
    if (result.ended)
        ResetGizmo(options.owner);
    return result;
}

// ---- A tool's own handle (EDIT_MODE_MODELLING_UX_DESIGN.md §4) ------------------

namespace {

constexpr ImU32 kHandleIdle = IM_COL32(226, 232, 244, 235);

/// Two axes across @p normal, for a ring's own plane. Any pair will do: the
/// ring is a circle, so where it starts is not visible.
void PlaneAxes(const Vector3f& normal, Vector3f* u, Vector3f* v) {
    const Vector3f other =
        std::abs(normal.data[2]) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    Vector3f a = ::whiteout::cross(normal, other);
    if (a.length_squared() <= 1e-12f)
        a = Vector3f{1, 0, 0};
    *u = a.normalized();
    *v = ::whiteout::cross(normal, *u).normalized();
}

/// The distance in pixels from @p p to the polyline @p pts, which is how a ring
/// is picked: sampled once and read by both the hit test and the draw, as the
/// rotate rings already are.
f32 DistanceToPolyline(ImVec2 p, const ImVec2* pts, i32 count, const bool* ok) {
    f32 best = std::numeric_limits<f32>::max();
    for (i32 i = 0; i < count; ++i) {
        const i32 j = (i + 1) % count;
        if (!ok[i] || !ok[j])
            continue;
        const ImVec2 a = pts[i];
        const ImVec2 b = pts[j];
        const f32 dx = b.x - a.x;
        const f32 dy = b.y - a.y;
        const f32 len = dx * dx + dy * dy;
        f32 t = len > 1e-6f ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        best = std::min(best, std::hypot(p.x - (a.x + dx * t), p.y - (a.y + dy * t)));
    }
    return best;
}

/// The way the eye looks at @p origin.
Vector3f SightOf(const CameraProjection& camera, const Vector3f& origin) {
    const Vector3f sight = origin - camera.eye;
    return camera.orthographic || !(sight.length() > 1e-9f) ? camera.forward : sight.normalized();
}

/// Into the plan's range, then onto the snap's step. Both ways round matter:
/// a snapped value outside the range would be a handle that reads one number
/// and applies another.
f32 SettleValue(f32 value, const HandleOptions& options) {
    if (options.snap > 0.0f)
        value = std::round(value / options.snap) * options.snap;
    if (options.high > options.low)
        value = std::clamp(value, options.low, options.high);
    return value;
}

} // namespace

HandleResult DrawHandle(ImDrawList* dl, const CameraProjection& camera, const HandleOptions& options) {
    HandleResult result;
    result.value = options.value;
    const bool aims = options.shape == HandleShape::Aim;

    const f32 dpi = std::max(options.dpiScale, 0.1f);
    const f32 pick = kHandlePick * dpi;
    // A stub in world units that is a constant length on screen, so the head is
    // there to grab at a value of zero and the whole handle keeps its size
    // whatever the zoom (§8.1's rule, which the gizmo already follows).
    const f32 stub = WorldSizeForPixels(camera, options.origin, options.pixelRadius * dpi);

    Vector3f dir = options.direction;
    if (dir.length_squared() <= 1e-12f)
        dir = Vector3f{0, 0, 1};
    dir = dir.normalized();
    result.direction = dir;

    // Where the handle stands for the value it was handed. Mid-drag this is the
    // solved value, because the caller feeds back what the last frame returned.
    Vector3f along = dir;
    if (options.shape == HandleShape::Slide) {
        along = options.second - options.origin;
        if (along.length_squared() <= 1e-12f)
            along = dir;
    }
    const Vector3f slideEnd = options.origin + along;

    Vector3f at = options.origin;
    switch (options.shape) {
    case HandleShape::Arrow:
        at = options.origin + dir * (options.value + stub);
        break;
    case HandleShape::Ring:
        at = options.origin;
        break;
    case HandleShape::Slide:
        at = options.origin + along * std::clamp(options.value, 0.0f, 1.0f);
        break;
    case HandleShape::Aim:
        at = options.origin + dir * options.value;
        break;
    }

    // ---- Geometry, projected once for the hit test and the draw ----
    ImVec2 originPx;
    ImVec2 atPx;
    const bool originOk = WorldToScreen(camera, options.origin, &originPx);
    const bool atOk = WorldToScreen(camera, at, &atPx);
    // Aim's other end.
    ImVec2 farPx;
    const bool farOk = aims && WorldToScreen(camera, options.origin - dir * options.value, &farPx);

    const i32 segments = static_cast<i32>(kHandleSegments);
    ImVec2 ring[static_cast<i32>(kHandleSegments)];
    bool ringOk[static_cast<i32>(kHandleSegments)] = {};
    Vector3f ringU{1, 0, 0};
    Vector3f ringV{0, 1, 0};
    const f32 ringR = std::max(options.radius + options.value, 0.0f);
    if (options.shape == HandleShape::Ring) {
        PlaneAxes(dir, &ringU, &ringV);
        for (i32 i = 0; i < segments; ++i) {
            const f32 t = (static_cast<f32>(i) / kHandleSegments) * 2.0f * kPi;
            ringOk[i] = WorldToScreen(
                camera, options.origin + ringU * (std::cos(t) * ringR) + ringV * (std::sin(t) * ringR),
                &ring[i]);
        }
    }

    // ---- Hit test ----
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    bool hot = false;
    bool onFar = false;
    if (options.shape == HandleShape::Ring) {
        hot = originOk && DistanceToPolyline(mouse, ring, segments, ringOk) <= pick;
    } else if (aims) {
        const f32 near = atOk ? std::hypot(mouse.x - atPx.x, mouse.y - atPx.y) : 1e9f;
        const f32 away = farOk ? std::hypot(mouse.x - farPx.x, mouse.y - farPx.y) : 1e9f;
        onFar = away < near;
        hot = std::min(near, away) <= pick * 1.2f;
    }
    else
        hot = atOk && (std::hypot(mouse.x - atPx.x, mouse.y - atPx.y) <= pick * 1.6f ||
                       (options.wholeArrow && options.shape == HandleShape::Arrow && originOk &&
                        DistanceToSegment(mouse, originPx, atPx) <= pick));

    // ---- Grab ----
    const bool takesInput = options.inputEnabled && !ImGui::GetIO().WantCaptureMouse;
    // Nor does one that could not be taken look as if it could.
    hot = hot && takesInput && s_gizmo.active == kNone;
    if (hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        Vector3f rayO, rayD;
        ScreenToRay(camera, mouse, &rayO, &rayD);
        s_gizmo = GizmoState{};
        s_gizmo.active = kHandle;
        s_gizmo.owner = options.owner;
        s_gizmo.shape = options.shape;
        s_gizmo.origin = options.origin;
        s_gizmo.axis[0] = dir;
        s_gizmo.axis[1] = along;
        s_gizmo.grabValue = options.value;
        s_gizmo.value = options.value;
        s_gizmo.grabMouse = mouse;
        switch (options.shape) {
        case HandleShape::Arrow:
            RayAxisClosest(rayO, rayD, options.origin, dir, &s_gizmo.grabT);
            break;
        case HandleShape::Ring: {
            Vector3f hit;
            if (RayPlane(rayO, rayD, options.origin, dir, &hit))
                s_gizmo.grabT = (hit - options.origin).length();
            break;
        }
        case HandleShape::Slide:
            RayAxisClosest(rayO, rayD, options.origin, along, &s_gizmo.grabT);
            break;
        case HandleShape::Aim: {
            // The ends turn on a ball, which is dragged by its face as seen
            // along the sight: an end stays on the side it was grabbed on, and
            // one square to the sight comes toward the eye.
            const Vector3f sight = SightOf(camera, options.origin);
            const Vector3f end = dir * (onFar ? -options.value : options.value);
            Vector3f hit = options.origin;
            RayPlane(rayO, rayD, options.origin, sight, &hit);
            s_gizmo.farEnd = onFar;
            s_gizmo.facing = end.dot(sight) <= std::abs(options.value) * 1e-2f;
            s_gizmo.grabPoint = end - sight * end.dot(sight) - (hit - options.origin);
            break;
        }
        }
        result.began = true;
    }

    // ---- Solve ----
    // This host's handle only. Another overlay's drag is in the same state, and
    // reading it here would hand this caller a value from a gesture it never
    // started -- the same rule the gizmo's own solve keeps.
    const bool owns = s_gizmo.active == kHandle && s_gizmo.owner == options.owner &&
                      s_gizmo.shape == options.shape;
    if (owns) {
        const f32 before = s_gizmo.value;
        const Vector3f wayBefore = s_gizmo.axis[1];
        Vector3f rayO, rayD;
        ScreenToRay(camera, mouse, &rayO, &rayD);
        switch (s_gizmo.shape) {
        case HandleShape::Arrow: {
            f32 t = 0.0f;
            if (RayAxisClosest(rayO, rayD, s_gizmo.origin, s_gizmo.axis[0], &t))
                s_gizmo.value = SettleValue(s_gizmo.grabValue + (t - s_gizmo.grabT), options);
            break;
        }
        case HandleShape::Ring: {
            Vector3f hit;
            if (RayPlane(rayO, rayD, s_gizmo.origin, s_gizmo.axis[0], &hit))
                s_gizmo.value = SettleValue(
                    s_gizmo.grabValue + ((hit - s_gizmo.origin).length() - s_gizmo.grabT), options);
            break;
        }
        case HandleShape::Slide: {
            f32 t = 0.0f;
            if (RayAxisClosest(rayO, rayD, s_gizmo.origin, s_gizmo.axis[1], &t))
                s_gizmo.value = SettleValue(s_gizmo.grabValue + (t - s_gizmo.grabT), options);
            break;
        }
        case HandleShape::Aim: {
            const Vector3f sight = SightOf(camera, s_gizmo.origin);
            Vector3f hit;
            if (ImGui::IsMousePosValid() && RayPlane(rayO, rayD, s_gizmo.origin, sight, &hit)) {
                const Vector3f off = hit - s_gizmo.origin + s_gizmo.grabPoint;
                const f32 inside = s_gizmo.grabValue * s_gizmo.grabValue - off.length_squared();
                const Vector3f to = off + sight * (std::sqrt(std::max(inside, 0.0f)) * (s_gizmo.facing ? -1.0f : 1.0f));
                if (to.length() > 1e-9f)
                    s_gizmo.axis[1] = to.normalized() * (s_gizmo.farEnd ? -1.0f : 1.0f);
            }
            result.direction = s_gizmo.axis[1];
            onFar = s_gizmo.farEnd;
            break;
        }
        }
        result.dragging = true;
        result.value = s_gizmo.value;
        result.changed = result.began || s_gizmo.value != before || s_gizmo.axis[1] != wayBefore;
        result.ended = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (result.ended)
            result.dragging = false;
    }
    result.hovered = hot || owns;

    // ---- Draw ----
    const ImU32 idle = options.color != 0 ? options.color : kHandleIdle;
    const ImU32 colour = (hot || owns) ? Hot() : idle;
    const f32 thick = ((hot || owns) ? 2.5f : 1.8f) * dpi;
    switch (options.shape) {
    case HandleShape::Arrow:
        if (originOk && atOk) {
            dl->AddLine(originPx, atPx, Fade(colour, 0.85f), thick);
            // A head that points where the drag goes, built in screen space so
            // it reads the same however the direction lies against the view.
            const f32 dx = atPx.x - originPx.x;
            const f32 dy = atPx.y - originPx.y;
            const f32 len = std::hypot(dx, dy);
            if (len > 1e-3f) {
                const ImVec2 d(dx / len, dy / len);
                const ImVec2 n(-d.y, d.x);
                const f32 head = 9.0f * dpi;
                dl->AddTriangleFilled(atPx,
                                      ImVec2(atPx.x - d.x * head * 1.8f + n.x * head * 0.6f,
                                             atPx.y - d.y * head * 1.8f + n.y * head * 0.6f),
                                      ImVec2(atPx.x - d.x * head * 1.8f - n.x * head * 0.6f,
                                             atPx.y - d.y * head * 1.8f - n.y * head * 0.6f),
                                      colour);
            }
            // The origin, so the amount reads against where it started.
            dl->AddCircleFilled(originPx, 2.5f * dpi, Fade(colour, 0.7f));
        }
        break;
    case HandleShape::Ring: {
        bool any = false;
        for (i32 i = 0; i < segments; ++i) {
            const i32 j = (i + 1) % segments;
            if (!ringOk[i] || !ringOk[j])
                continue;
            dl->AddLine(ring[i], ring[j], colour, thick);
            any = true;
        }
        if (any && originOk)
            dl->AddCircleFilled(originPx, 2.5f * dpi, Fade(colour, 0.7f));
        break;
    }
    case HandleShape::Slide:
        if (originOk && atOk) {
            // The rail it slides on, then the grip where it stands.
            ImVec2 endPx;
            if (WorldToScreen(camera, slideEnd, &endPx))
                dl->AddLine(originPx, endPx, Fade(colour, 0.35f), 1.5f * dpi);
            dl->AddCircleFilled(atPx, 5.0f * dpi, colour);
        }
        break;
    case HandleShape::Aim:
        if (atOk && farOk)
            dl->AddLine(farPx, atPx, Fade(idle, 0.75f), 1.6f * dpi);
        for (const bool away : {true, false}) {
            if (!(away ? farOk : atOk))
                continue;
            const ImVec2 end = away ? farPx : atPx;
            const bool lit = (hot || owns) && away == onFar;
            dl->AddCircleFilled(end, (lit ? 7.0f : 5.5f) * dpi, lit ? Hot() : idle);
            dl->AddCircle(end, (lit ? 7.0f : 5.5f) * dpi, IM_COL32(18, 20, 26, 200), 0, 1.2f * dpi);
        }
        break;
    }

    // The reading, beside the handle and on a plate: the numbers sit over the
    // model, and a textured mesh is the worst background a line of text has.
    if (options.readout && (hot || owns)) {
        const bool ringed = options.shape == HandleShape::Ring;
        const ImVec2 anchor = ringed ? originPx : aims && onFar ? farPx : atPx;
        if (ringed ? originOk : aims && onFar ? farOk : atOk) {
            const ImVec2 size = ImGui::CalcTextSize(options.readout);
            const ImVec2 to(anchor.x + 12.0f * dpi, anchor.y + 10.0f * dpi);
            const f32 pad = 3.0f * dpi;
            dl->AddRectFilled(ImVec2(to.x - pad, to.y - pad),
                              ImVec2(to.x + size.x + pad, to.y + size.y + pad),
                              IM_COL32(18, 20, 26, 205), 3.0f * dpi);
            dl->AddText(to, IM_COL32(255, 255, 255, 240), options.readout);
        }
    }
    // The grab is dropped where it ends, as `DrawGizmo`'s is. Without this the
    // state stayed `kHandle` after the button came up, so the solve above ran
    // on every later mouse move: a handle let go went on following the pointer,
    // and nothing else could be grabbed until the tool itself ended.
    if (result.ended)
        ResetGizmo(options.owner);
    return result;
}

void DrawPlane(ImDrawList* dl, const CameraProjection& camera, const GizmoFrame& frame, f32 radius,
               f32 dpiScale, bool shadeSides, bool keepPositive) {
    const f32 dpi = std::max(dpiScale, 0.1f);
    // The third axis is the normal, so the quad lies on the other two: the
    // caller hands the plane in as a frame, and a Move or Rotate gizmo on that
    // same frame is what places it (UX §5.1).
    const Vector3f u = frame.axis[0];
    const Vector3f v = frame.axis[1];
    const Vector3f n = frame.axis[2];
    ImVec2 quad[4];
    bool ok = true;
    for (i32 i = 0; i < 4 && ok; ++i) {
        const f32 su = (i == 0 || i == 3) ? -1.0f : 1.0f;
        const f32 sv = (i < 2) ? -1.0f : 1.0f;
        ok = WorldToScreen(camera, frame.origin + u * (radius * su) + v * (radius * sv), &quad[i]);
    }
    if (!ok)
        return;
    dl->AddQuadFilled(quad[0], quad[1], quad[2], quad[3], IM_COL32(104, 150, 236, 40));
    dl->AddQuad(quad[0], quad[1], quad[2], quad[3], IM_COL32(148, 186, 245, 200), 1.5f * dpi);
    // The normal, so which way is "positive" is a thing on screen rather than a
    // word to reason about.
    ImVec2 originPx;
    ImVec2 tipPx;
    const f32 side = keepPositive ? 1.0f : -1.0f;
    if (WorldToScreen(camera, frame.origin, &originPx) &&
        WorldToScreen(camera, frame.origin + n * (radius * 0.5f * (shadeSides ? side : 1.0f)), &tipPx)) {
        dl->AddLine(originPx, tipPx, IM_COL32(148, 186, 245, 220), 2.0f * dpi);
        dl->AddCircleFilled(tipPx, 3.5f * dpi, IM_COL32(148, 186, 245, 235));
    }
}

void DrawCylinder(ImDrawList* dl, const CameraProjection& camera, const Vector3f& origin, const Vector3f& axis,
                  f32 radius, f32 low, f32 high, f32 dpiScale) {
    constexpr i32 kRound = 64;
    constexpr ImU32 kLine = IM_COL32(148, 186, 245, 200);
    const f32 dpi = std::max(dpiScale, 0.1f);
    if (!(axis.length() > 1e-6f) || !(radius > 0.0f))
        return;
    const Vector3f way = axis.normalized();
    Vector3f u, v;
    PlaneAxes(way, &u, &v);
    ImVec2 cap[2][kRound];
    for (i32 end = 0; end < 2; ++end)
        for (i32 i = 0; i < kRound; ++i) {
            const f32 t = static_cast<f32>(i) / kRound * 2.0f * kPi;
            if (!WorldToScreen(camera,
                               origin + way * (end == 0 ? low : high) + u * (std::cos(t) * radius) +
                                   v * (std::sin(t) * radius),
                               &cap[end][i]))
                return; // partly behind the eye: no outline to draw
        }

    // What it covers on screen is convex: the outline of both caps together.
    ImVec2 all[2 * kRound], hull[2 * kRound + 1];
    std::copy(&cap[0][0], &cap[0][0] + 2 * kRound, all);
    std::sort(std::begin(all), std::end(all),
              [](ImVec2 a, ImVec2 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    const auto turns = [](ImVec2 a, ImVec2 b, ImVec2 c) {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    i32 count = 0;
    for (i32 pass = 0; pass < 2; ++pass) {
        const i32 base = count;
        for (i32 i = 0; i < 2 * kRound; ++i) {
            const ImVec2 p = all[pass == 0 ? i : 2 * kRound - 1 - i];
            while (count >= base + 2 && turns(hull[count - 2], hull[count - 1], p) <= 0.0f)
                --count;
            hull[count++] = p;
        }
        --count; // the next pass starts with it
    }
    if (count >= 3) {
        dl->AddConvexPolyFilled(hull, count, IM_COL32(104, 150, 236, 30));
        dl->AddPolyline(hull, count, kLine, ImDrawFlags_Closed, 1.5f * dpi);
    }
    // The cap toward the eye is whole; the other shows through.
    for (i32 end = 0; end < 2; ++end) {
        const Vector3f middle = origin + way * (end == 0 ? low : high);
        const Vector3f out = way * (end == 0 ? -1.0f : 1.0f);
        const Vector3f sight = camera.orthographic ? camera.forward : middle - camera.eye;
        dl->AddPolyline(cap[end], kRound, Fade(kLine, sight.dot(out) < 0.0f ? 1.0f : 0.35f), ImDrawFlags_Closed,
                        1.5f * dpi);
    }
}

} // namespace whiteout::flakes::tools

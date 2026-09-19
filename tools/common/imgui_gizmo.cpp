#include "imgui_gizmo.h"

#include <algorithm>
#include <cmath>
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

/// A handle whose direction is this close to the view axis cannot be aimed at,
/// so it is dimmed and dropped from the hit test rather than left as a trap.
constexpr f32 kDegenerateCos = 0.990f; // ~8 degrees
constexpr f32 kDegenerateSin = 0.139f; // the same angle, the other way round

constexpr f32 kAxisPick = 7.0f;  // px
constexpr f32 kRingPick = 7.0f;  // px
constexpr f32 kRingSegments = 72.0f;

ImU32 AxisColor(i32 axis, bool hot) {
    if (hot)
        return IM_COL32(255, 214, 92, 255);
    switch (axis) {
    case 0:
        return IM_COL32(226, 92, 92, 235);
    case 1:
        return IM_COL32(112, 204, 116, 235);
    default:
        return IM_COL32(104, 150, 236, 235);
    }
}

ImU32 Fade(ImU32 c, f32 alpha) {
    const ImU32 a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
    return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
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

} // namespace

void ResetGizmo() {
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
        // drag has nowhere to resolve.
        if (s_gizmo.active != kNone)
            ResetGizmo();
        return result;
    }

    // Screen-constant: the world size of the handles is recomputed per frame so
    // they stay grabbable at any zoom (§8.1).
    const f32 length = WorldSizeForPixels(camera, frame.origin, options.pixelRadius);
    const bool rotate = options.mode == GizmoMode::Rotate;
    const bool scaling = options.mode == GizmoMode::Scale;

    // ---- Geometry, projected once and reused by the draw and the hit test ----
    struct AxisView {
        bool usable = false; ///< Not degenerate against the view direction.
        bool tipOk = false;
        ImVec2 tip{0, 0};
        /// Rotate only: the projected ring, and whether each point faces the eye.
        ImVec2 ring[static_cast<i32>(kRingSegments)];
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
        }
        view[a].ringOk = ok;
        view[a].usable &= ok;
    }

    // ---- Hit test: centre, then planes, then axes (§8.2) ----
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 discR = options.pixelRadius * 0.11f;
    const f32 viewRingR = options.pixelRadius * 1.16f;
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
            f32 best = kAxisPick;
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
            f32 best = kRingPick;
            for (i32 a = 0; a < 3; ++a) {
                if (!view[a].usable)
                    continue;
                for (i32 i = 0; i < segments; ++i) {
                    const f32 d = DistanceToSegment(mouse, view[a].ring[i],
                                                    view[a].ring[(i + 1) % segments]);
                    if (d < best) {
                        best = d;
                        hot = kAxis0 + a;
                    }
                }
            }
            if (hot == kNone && std::abs(fromCentre - viewRingR) <= kRingPick)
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
    if (s_gizmo.active != kNone) {
        const Vector3f prevT = s_gizmo.translation;
        const f32 prevA = s_gizmo.rotationAngle;
        const Vector3f prevAxis = s_gizmo.rotationAxis;
        const Vector3f prevS = s_gizmo.scale;

        Vector3f rayO, rayD;
        ScreenToRay(camera, mouse, &rayO, &rayD);
        const i32 h = s_gizmo.active;

        if (s_gizmo.mode == GizmoMode::Scale) {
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
                const f32 k = SnapScale(std::exp(travel / std::max(options.pixelRadius, 1.0f)),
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
            const f32 k = kPi / std::max(options.pixelRadius, 1.0f);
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

    // ---- Draw ----
    const f32 th = 2.4f;
    const auto ink = [&](ImU32 c) { return options.dimmed ? Fade(c, 0.3f) : c; };
    if (!rotate) {
        for (i32 a = 0; a < 3; ++a) {
            const bool on = hot == kAxis0 + a;
            ImU32 col = ink(AxisColor(a, on));
            if (!view[a].usable)
                col = Fade(col, 0.25f);
            if (!view[a].tipOk || (!view[a].usable && !on))
                continue;
            const ImVec2 tip = view[a].tip;
            dl->AddLine(originPx, tip, col, th);
            if (scaling) {
                // A box at the end, which is how every editor tells the scale
                // handle from the move arrow.
                const f32 b = 5.0f;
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
                const f32 hl = 11.0f;
                const f32 hw = 4.5f;
                dl->AddTriangleFilled(ImVec2(tip.x + d.x * hl, tip.y + d.y * hl),
                                      ImVec2(tip.x + n.x * hw, tip.y + n.y * hw),
                                      ImVec2(tip.x - n.x * hw, tip.y - n.y * hw), col);
            }
        }
        for (i32 a = 0; a < 3; ++a) {
            if (!planeOk[a])
                continue;
            const bool on = hot == kPlane0 + a;
            const ImU32 col = ink(AxisColor(a, on));
            dl->AddConvexPolyFilled(planeQuad[a], 4, Fade(col, on ? 0.55f : 0.22f));
            dl->AddPolyline(planeQuad[a], 4, col, ImDrawFlags_Closed, 1.4f);
        }
        dl->AddCircleFilled(originPx, discR,
                            ink(hot == kScreen ? IM_COL32(255, 214, 92, 210) : IM_COL32(210, 210, 216, 150)));
    } else {
        for (i32 a = 0; a < 3; ++a) {
            if (!view[a].ringOk)
                continue;
            const bool on = hot == kAxis0 + a;
            ImU32 col = ink(AxisColor(a, on));
            if (!view[a].usable)
                col = Fade(col, 0.25f);
            // Back-half culled against the ring's own plane, which is what makes
            // a ring read as a circle in space rather than as a flat disc.
            const Vector3f u = frame.axis[(a + 1) % 3];
            const Vector3f v = frame.axis[(a + 2) % 3];
            for (i32 i = 0; i < segments; ++i) {
                const f32 t = ((static_cast<f32>(i) + 0.5f) / kRingSegments) * 2.0f * kPi;
                const Vector3f p =
                    frame.origin + u * (std::cos(t) * length) + v * (std::sin(t) * length);
                if ((p - camera.eye).dot(p - frame.origin) > 0.0f && !on)
                    continue; // facing away from the eye
                dl->AddLine(view[a].ring[i], view[a].ring[(i + 1) % segments], col, th);
            }
        }
        dl->AddCircle(originPx, viewRingR,
                      ink(hot == kViewRing ? IM_COL32(255, 214, 92, 255) : IM_COL32(190, 194, 204, 170)),
                      0, hot == kViewRing ? th : 1.6f);
        dl->AddCircleFilled(originPx, discR,
                            ink(hot == kScreen ? IM_COL32(255, 214, 92, 210) : IM_COL32(210, 210, 216, 120)));
    }

    result.hovered = hot != kNone;
    result.delta = DeltaMatrix(s_gizmo);
    result.translation = s_gizmo.translation;
    result.rotationAxis = s_gizmo.rotationAxis;
    result.rotationAngle = s_gizmo.rotationAngle;
    result.scale = s_gizmo.scale;
    if (s_gizmo.active == kNone) {
        result.delta = Matrix44f::identity();
        result.translation = Vector3f{0, 0, 0};
        result.rotationAngle = 0.0f;
        result.scale = Vector3f{1, 1, 1};
    }
    if (result.ended)
        ResetGizmo();
    return result;
}

} // namespace whiteout::flakes::tools

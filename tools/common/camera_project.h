#pragma once

// ============================================================================
// World <-> screen for host-side overlays: the one place the scene camera's
// arithmetic is repeated outside the renderer.
//
// The view cube already does its own camera maths (imgui_viewcube.h) and the
// node overlay, the picker and the gizmo need three more answers — where a
// world point lands in pixels, which world ray a pixel names, and how many
// pixels one world unit covers at a given depth. Those three have to agree or
// a marker is drawn where it cannot be clicked, so they live together.
//
// Conventions, because getting either wrong is invisible on a symmetric model:
//
//   * Matrix44f is ROW-vector here, as everywhere else in this tree: a point
//     is `p * V * P`, translation sits in `data[3]`, and `A * B` means A then B.
//   * The projection is `Camera::ProjectionRH`, whose clip z runs 0 (near) to
//     1 (far) — D3D's range, not GL's.
//   * The rect is the caller's: the viewer's scene fills the whole window and
//     the panels overlay it, so it passes the main viewport.
// ============================================================================

#include "renderer/camera.h"

#include <imgui.h>

#include <cmath>

namespace whiteout::flakes::tools {

using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::Vector4f;

/// One frame's camera, frozen: the matrices, their inverse, and the basis the
/// gizmo builds its screen-space handles from.
///
/// Built once per frame and passed by const reference. Holding it rather than
/// the camera is deliberate — the overlay hit-tests against the same matrices
/// it drew with, and a camera the orbit input moved mid-frame would not.
struct CameraProjection {
    Matrix44f viewProj = Matrix44f::identity();
    Matrix44f inverseViewProj = Matrix44f::identity();
    /// World-space camera frame. `forward` points INTO the screen.
    Vector3f eye{0, 0, 0};
    Vector3f right{1, 0, 0};
    Vector3f up{0, 0, 1};
    Vector3f forward{0, 1, 0};
    /// The rect NDC is mapped onto, in ImGui's screen coordinates.
    ImVec2 origin{0, 0};
    ImVec2 size{1, 1};
    /// The projection is orthographic: every sight line runs along `forward`
    /// rather than out of `eye`, which is then only a point of the eye's plane.
    bool orthographic = false;
};

/// The direction every point is seen along, for a cast that asks what hides
/// it: `forward` under an orthographic view, and zero under a perspective one,
/// whose sight lines meet at the eye and are the eye's to give.
inline Vector3f SightAlong(const CameraProjection& cp) {
    return cp.orthographic ? cp.forward : Vector3f{0, 0, 0};
}

/// `p * m` for a row vector with the given w.
inline Vector4f MulRow(const Vector3f& p, f32 w, const Matrix44f& m) {
    return Vector4f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + w * m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + w * m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + w * m.data[3][2],
                    p.x * m.data[0][3] + p.y * m.data[1][3] + p.z * m.data[2][3] + w * m.data[3][3]};
}

/// @p rect is where the scene is drawn, in ImGui coordinates. The aspect ratio
/// comes from it rather than from the render target: the two agree, and asking
/// the rect keeps this header free of the pipeline.
inline CameraProjection MakeCameraProjection(const renderer::Camera& camera, ImVec2 origin,
                                             ImVec2 size) {
    CameraProjection cp;
    cp.origin = origin;
    cp.size = ImVec2(size.x > 1.0f ? size.x : 1.0f, size.y > 1.0f ? size.y : 1.0f);
    const f32 aspect = cp.size.x / cp.size.y;
    const Matrix44f view = camera.ViewRH();
    cp.viewProj = view * camera.ProjectionRH(aspect);
    cp.inverseViewProj = Matrix44f::inverse(cp.viewProj);
    cp.eye = camera.GetSource();
    // look_at_rh stores the basis in COLUMNS of the row-vector matrix: column 0
    // is the camera's right axis, 1 its up, 2 the axis pointing back at the eye.
    cp.right = Vector3f{view.data[0][0], view.data[1][0], view.data[2][0]}.normalized();
    cp.up = Vector3f{view.data[0][1], view.data[1][1], view.data[2][1]}.normalized();
    const Vector3f back{view.data[0][2], view.data[1][2], view.data[2][2]};
    cp.forward = (-back).normalized();
    cp.orthographic = camera.IsOrthographic();
    return cp;
}

/// Where @p p lands. False — and @p out untouched — for a point at or behind
/// the eye plane, which has no screen position at all rather than a wrapped one.
/// @p depth is the view-space distance along the view axis, for painter sorting.
inline bool WorldToScreen(const CameraProjection& cp, const Vector3f& p, ImVec2* out,
                          f32* depth = nullptr) {
    const Vector4f clip = MulRow(p, 1.0f, cp.viewProj);
    if (clip.w <= 1e-4f)
        return false;
    const f32 inv = 1.0f / clip.w;
    if (out)
        *out = ImVec2(cp.origin.x + (clip.x * inv * 0.5f + 0.5f) * cp.size.x,
                      cp.origin.y + (0.5f - clip.y * inv * 0.5f) * cp.size.y);
    // A perspective w is that distance already; an orthographic one is 1.
    if (depth)
        *depth = cp.orthographic ? (p - cp.eye).dot(cp.forward) : clip.w;
    return true;
}

/// The pixel @p px as a world ray. Unprojects the near and far plane points
/// rather than shooting from `eye`, so it stays right under a camera whose
/// source and view matrix ever disagree.
inline void ScreenToRay(const CameraProjection& cp, ImVec2 px, Vector3f* rayOrigin,
                        Vector3f* rayDir) {
    const f32 ndcX = ((px.x - cp.origin.x) / cp.size.x) * 2.0f - 1.0f;
    const f32 ndcY = 1.0f - ((px.y - cp.origin.y) / cp.size.y) * 2.0f;
    const auto unproject = [&](f32 ndcZ) -> Vector3f {
        const Vector4f h = MulRow(Vector3f{ndcX, ndcY, ndcZ}, 1.0f, cp.inverseViewProj);
        const f32 w = (std::abs(h.w) > 1e-8f) ? h.w : 1e-8f;
        return Vector3f{h.x / w, h.y / w, h.z / w};
    };
    const Vector3f nearP = unproject(0.0f);
    const Vector3f farP = unproject(1.0f);
    if (rayOrigin)
        *rayOrigin = nearP;
    if (rayDir) {
        const Vector3f d = farP - nearP;
        *rayDir = (d.length_squared() > 1e-12f) ? d.normalized() : cp.forward;
    }
}

/// Pixels one world unit covers at @p at. What a screen-constant gizmo and a
/// screen-constant marker are sized from; measured through the same projection
/// they are drawn with rather than derived from the fov, so a projection change
/// cannot leave the two disagreeing. Zero when @p at is behind the eye.
inline f32 PixelsPerUnit(const CameraProjection& cp, const Vector3f& at) {
    ImVec2 a, b;
    if (!WorldToScreen(cp, at, &a) || !WorldToScreen(cp, at + cp.right, &b))
        return 0.0f;
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    return std::sqrt(dx * dx + dy * dy);
}

/// The world size that covers @p pixels at @p at. Falls back to a metre-ish
/// constant behind the eye, where no size is right and a zero would collapse
/// every handle onto the origin.
inline f32 WorldSizeForPixels(const CameraProjection& cp, const Vector3f& at, f32 pixels) {
    const f32 ppu = PixelsPerUnit(cp, at);
    return (ppu > 1e-4f) ? pixels / ppu : pixels;
}

/// Quantise a DELTA to @p step, never the result: a snapped drag moves in
/// whole steps from where it started rather than jumping to a global lattice.
/// @p step of zero or less is "no snap".
inline f32 SnapDelta(f32 value, f32 step) {
    if (step <= 0.0f)
        return value;
    return std::round(value / step) * step;
}

// ---- Ray solves, shared by the gizmo and the picker --------------------------

/// Distance from @p p to the segment @p a -> @p b, in whatever units they are.
inline f32 DistanceToSegment(ImVec2 p, ImVec2 a, ImVec2 b) {
    const f32 vx = b.x - a.x;
    const f32 vy = b.y - a.y;
    const f32 len2 = vx * vx + vy * vy;
    f32 t = 0.0f;
    if (len2 > 1e-8f)
        t = ((p.x - a.x) * vx + (p.y - a.y) * vy) / len2;
    t = (t < 0.0f) ? 0.0f : (t > 1.0f ? 1.0f : t);
    const f32 dx = p.x - (a.x + vx * t);
    const f32 dy = p.y - (a.y + vy * t);
    return std::sqrt(dx * dx + dy * dy);
}

/// Ray ∩ the plane through @p point with normal @p normal. False when the ray
/// runs along the plane — the caller holds its last good answer rather than
/// snapping, which is where naive gizmos throw a model across the scene.
inline bool RayPlane(const Vector3f& rayOrigin, const Vector3f& rayDir, const Vector3f& point,
                     const Vector3f& normal, Vector3f* hit) {
    const f32 denom = rayDir.dot(normal);
    if (std::abs(denom) < 1e-5f)
        return false;
    const f32 t = (point - rayOrigin).dot(normal) / denom;
    if (t <= 0.0f)
        return false;
    if (hit)
        *hit = rayOrigin + rayDir * t;
    return true;
}

/// The point on the line `point + axis * t` nearest the ray. False when the two
/// are parallel, for the reason above.
inline bool RayAxisClosest(const Vector3f& rayOrigin, const Vector3f& rayDir,
                           const Vector3f& point, const Vector3f& axis, f32* t) {
    const f32 aa = axis.dot(axis);
    const f32 ad = axis.dot(rayDir);
    const f32 dd = rayDir.dot(rayDir);
    const f32 denom = aa * dd - ad * ad;
    if (std::abs(denom) < 1e-6f)
        return false;
    const Vector3f w = point - rayOrigin;
    const f32 wa = w.dot(axis);
    const f32 wd = w.dot(rayDir);
    // The closest-approach parameter on the axis line (w = point - rayOrigin).
    if (t)
        *t = (ad * wd - dd * wa) / denom;
    return true;
}

/// Zoom the orbit @p step world units in (negative: out) toward where the
/// pointer's ray crosses the target's plane, scaling the view about that point
/// so it holds still under the pointer. A step past the orbit's closest
/// approach carries the eye and the target on together along the ray, through
/// whatever is there, rather than stopping at the target.
inline void ZoomAlongRay(renderer::Camera& cam, const Vector3f& rayOrigin, const Vector3f& rayDir,
                         const Vector3f& forward, f32 step) {
    const Vector3f target = cam.GetTarget();
    Vector3f focus = target;
    if (!RayPlane(rayOrigin, rayDir, target, forward, &focus))
        focus = target;
    const f32 distance = cam.GetDistance();
    const f32 wanted = (std::min)(distance - step, cam.GetMaxDistance());
    const f32 kept = (std::max)(wanted, cam.GetMinDistance());
    Vector3f moved = focus + (target - focus) * (kept / distance);
    if (wanted < kept)
        moved = moved + rayDir * ((kept - wanted) / (std::max)(rayDir.dot(forward), 0.1f));
    cam.SetTarget(moved);
    cam.SetDistance(kept);
}

} // namespace whiteout::flakes::tools

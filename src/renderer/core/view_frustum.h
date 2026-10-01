#pragma once

// ============================================================================
// A camera's view volume as six inward planes, built from the same quantities
// the frame's RH view and projection are (eye, look-at, ViewUp, the vertical
// field of view at the viewport's aspect, near and far), so whole objects can
// be culled before they reach a draw list.
// ============================================================================

#include "renderer/camera.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <cmath>

namespace whiteout::flakes::renderer::core {

struct ViewFrustum {
    /// xyz the inward unit normal, w the offset: a point p is inside a plane
    /// when dot(n, p) + w >= 0.
    std::array<Vector4f, 6> planes{};

    static ViewFrustum FromCamera(const Camera& cam, f32 aspect) {
        const Vector3f eye = cam.GetSource();
        Vector3f fwd = cam.GetTarget() - eye;
        fwd = fwd.length() > 0.0f ? fwd.normalized() : Vector3f{1.0f, 0.0f, 0.0f};
        const Vector3f up = cam.GetViewUp();
        const Vector3f right = cross(fwd, up).normalized();
        const Vector3f trueUp = cross(right, fwd);
        const f32 tanV = std::tan(0.5f * cam.VerticalFovAt(aspect));
        const f32 tanH = tanV * aspect;

        ViewFrustum f;
        // Each side plane holds the eye and one edge of the view; its normal is
        // turned to face the centre ray.
        const auto plane = [&](const Vector3f& edge, const Vector3f& along) {
            Vector3f u = cross(edge, along).normalized();
            if (u.x * fwd.x + u.y * fwd.y + u.z * fwd.z < 0.0f)
                u = u * -1.0f;
            return Vector4f{u.x, u.y, u.z, -(u.x * eye.x + u.y * eye.y + u.z * eye.z)};
        };
        f.planes[0] = plane(fwd - right * tanH, trueUp);  // left
        f.planes[1] = plane(fwd + right * tanH, trueUp);  // right
        f.planes[2] = plane(fwd - trueUp * tanV, right);  // bottom
        f.planes[3] = plane(fwd + trueUp * tanV, right);  // top
        const f32 d = fwd.x * eye.x + fwd.y * eye.y + fwd.z * eye.z;
        f.planes[4] = {fwd.x, fwd.y, fwd.z, -(d + cam.GetNearZ())};  // near
        f.planes[5] = {-fwd.x, -fwd.y, -fwd.z, d + cam.GetFarZ()};   // far
        return f;
    }

    /// False only when the box lies wholly outside one plane by more than
    /// @p slack; a box that straddles the frustum's corner may pass.
    bool TouchesBox(const Vector3f& lo, const Vector3f& hi, f32 slack = 0.0f) const {
        for (const Vector4f& p : planes) {
            const f32 x = p.x >= 0.0f ? hi.x : lo.x;
            const f32 y = p.y >= 0.0f ? hi.y : lo.y;
            const f32 z = p.z >= 0.0f ? hi.z : lo.z;
            if (p.x * x + p.y * y + p.z * z + p.w < -slack)
                return false;
        }
        return true;
    }
};

} // namespace whiteout::flakes::renderer::core

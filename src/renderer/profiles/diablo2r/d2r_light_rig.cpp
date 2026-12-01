#include "renderer/profiles/diablo2r/d2r_light_rig.h"

#include <cmath>

namespace whiteout::flakes::renderer::profiles::diablo2r {

namespace {

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vector3f Normalized(const Vector3f& v, const Vector3f& fallback) {
    const f32 l2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (l2 < 1e-12f)
        return fallback;
    const f32 inv = 1.0f / std::sqrt(l2);
    return {v.x * inv, v.y * inv, v.z * inv};
}

Vector3f Mix(const Vector3f& fwd, const Vector3f& right, const Vector3f& up, f32 f, f32 r, f32 u) {
    return {f * fwd.x + r * right.x + u * up.x, f * fwd.y + r * right.y + u * up.y,
            f * fwd.z + r * right.z + u * up.z};
}

} // namespace

D2rLightRig D2rViewerLightRig(const Vector3f& eye, const Vector3f& target) {
    const Vector3f fwd =
        Normalized({target.x - eye.x, target.y - eye.y, target.z - eye.z}, {1.0f, 0.0f, 0.0f});
    // Degenerates only looking straight down the up axis; the fallback keeps
    // the key in front rather than at zero.
    const Vector3f right = Normalized(Cross(fwd, {0.0f, 0.0f, 1.0f}), {0.0f, -1.0f, 0.0f});
    const Vector3f up = Cross(right, fwd);

    D2rLightRig rig;
    // Toward the light: back toward the camera, left and up — a three-quarter
    // key, off the view axis so the specular lobe and the normal maps read.
    rig.keyDir = Normalized(Mix(fwd, right, up, -0.75f, -0.55f, 0.75f), {0.0f, 0.0f, 1.0f});
    rig.keyColor = {3.4f, 3.2f, 2.95f};
    rig.fillDir = Normalized(Mix(fwd, right, up, -0.5f, 0.8f, -0.1f), {0.0f, 0.0f, 1.0f});
    rig.fillColor = {1.1f, 1.2f, 1.4f};
    rig.skyColor = {0.55f, 0.58f, 0.66f};
    rig.groundColor = {0.2f, 0.17f, 0.15f};
    return rig;
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

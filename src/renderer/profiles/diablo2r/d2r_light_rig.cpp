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

    // exposureValue 4 as 2^-EV. Where the game turns the value into its frame
    // exposure (cb10[0].x of ps_models_p) was not found, so the plain
    // photographic relation stands in.
    constexpr f32 kExposure = 1.0f / 16.0f;
    D2rLightRig rig;
    // Toward the light: back toward the camera, left and up — a three-quarter
    // key, off the view axis so the specular lobe and the normal maps read.
    rig.keyDir = Normalized(Mix(fwd, right, up, -0.75f, -0.55f, 0.75f), {0.0f, 0.0f, 1.0f});
    rig.keyColor = {35.0f * kExposure, 35.0f * kExposure, 35.0f * kExposure};
    rig.fillDir = Normalized(Mix(fwd, right, up, -0.5f, 0.8f, -0.1f), {0.0f, 0.0f, 1.0f});
    rig.fillColor = {25.0f * kExposure, 25.0f * 0.9372549f * kExposure, 25.0f * 0.8784314f * kExposure};
    // Behind the model, above it and a little to the right: its silhouette.
    rig.backDir = Normalized(Mix(fwd, right, up, 0.8f, 0.3f, 0.5f), {0.0f, 0.0f, 1.0f});
    rig.backColor = {75.0f * 0.8980392f * kExposure, 75.0f * 0.9176471f * kExposure, 75.0f * kExposure};
    // The old inspection rig's ambient, at the same share of the key.
    rig.skyColor = {0.35f, 0.37f, 0.42f};
    rig.groundColor = {0.13f, 0.11f, 0.1f};
    return rig;
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

#include "renderer/profiles/diablo2r/d2r_light_rig.h"

#include <algorithm>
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

D2rKeyShadow D2rKeyShadowFrame(const Vector3f& center, f32 radius, const Vector3f& keyDir, i32 resolution,
                               f32 minTexel) {
    const Vector3f toLight = Normalized(keyDir, {0.0f, 0.0f, 1.0f});
    const f32 r = std::max(radius, 1e-3f);
    const f32 res = static_cast<f32>(std::max(resolution, 1));
    D2rKeyShadow f;
    f.texel = std::max(2.0f * r / res, minTexel);
    f.halfExtent = 0.5f * f.texel * res;
    const Vector3f eye{center.x + toLight.x * 2.0f * r, center.y + toLight.y * 2.0f * r,
                       center.z + toLight.z * 2.0f * r};
    const Vector3f up = std::abs(toLight.z) < 0.95f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{0.0f, 1.0f, 0.0f};
    f.view = Matrix44f::look_at_lh_sgcompat(eye, center, up);
    f.view.data[3][0] = std::round(f.view.data[3][0] / f.texel) * f.texel;
    f.view.data[3][1] = std::round(f.view.data[3][1] / f.texel) * f.texel;
    // The sphere's depth from the eye, two radii out, to its far side.
    Matrix44f p{};
    p.data[0][0] = 1.0f / f.halfExtent;
    p.data[1][1] = 1.0f / f.halfExtent;
    p.data[2][2] = 1.0f / (4.0f * r);
    p.data[3][3] = 1.0f;
    f.proj = p;
    return f;
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

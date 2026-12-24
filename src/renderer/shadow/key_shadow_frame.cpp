#include "renderer/shadow/key_shadow_frame.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer {

KeyShadowFrame FitKeyShadow(const Vector3f& center, f32 radius, const Vector3f& keyDir,
                            i32 resolution, f32 minTexel) {
    const f32 length = std::sqrt(keyDir.x * keyDir.x + keyDir.y * keyDir.y + keyDir.z * keyDir.z);
    const Vector3f toLight =
        length < 1e-6f ? Vector3f{0.0f, 0.0f, 1.0f}
                       : Vector3f{keyDir.x / length, keyDir.y / length, keyDir.z / length};
    const f32 r = std::max(radius, 1e-3f);
    const f32 res = static_cast<f32>(std::max(resolution, 1));
    KeyShadowFrame f;
    f.texel = std::max(2.0f * r / res, minTexel);
    f.halfExtent = 0.5f * f.texel * res;
    const Vector3f eye{center.x + toLight.x * 2.0f * r, center.y + toLight.y * 2.0f * r,
                       center.z + toLight.z * 2.0f * r};
    const Vector3f up =
        std::abs(toLight.z) < 0.95f ? Vector3f{0.0f, 0.0f, 1.0f} : Vector3f{0.0f, 1.0f, 0.0f};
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

} // namespace whiteout::flakes::renderer

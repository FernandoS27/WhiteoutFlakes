#include "wow_ground_align.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vector3f Normalize(const Vector3f& v) {
    const f32 len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return len > 0.0f ? Vector3f{v.x / len, v.y / len, v.z / len} : v;
}

// Up becomes the normal; the facing is projected onto the ground plane.
void FullAlign(Vector3f& x, Vector3f& y, Vector3f& z, const Vector3f& n) {
    y = Normalize(Cross(n, x));
    x = Cross(y, n);
    z = n;
}

Matrix44f FromAxes(const Vector3f& x, const Vector3f& y, const Vector3f& z) {
    Matrix44f m = Matrix44f::identity();
    const Vector3f* rows[3] = {&x, &y, &z};
    for (int r = 0; r < 3; ++r) {
        m.data[r][0] = rows[r]->x;
        m.data[r][1] = rows[r]->y;
        m.data[r][2] = rows[r]->z;
    }
    return m;
}

} // namespace

f32 WowGroundRampWeight(u32 sequenceFlags, f32 timeMs, f32 speed, u32 durationMs) {
    const u32 k = sequenceFlags & 0xEu;
    if (k == 8)
        return 1.0f;
    if (k != 2 && k != 4)
        return -1.0f;
    f32 w = 1.0f;
    if (speed < 0.0f)
        w = 0.0f;
    else if (speed != 0.0f)
        w = std::clamp(std::trunc(timeMs / speed) / static_cast<f32>(durationMs >> 1), 0.0f, 1.0f);
    return k == 4 ? 1.0f - w : w;
}

Matrix44f WowGroundMatrix(f32 facing, const Vector3f& n, u32 v, f32 rampWeight) {
    const f32 c = std::cos(facing);
    const f32 s = std::sin(facing);
    const Vector3f yawX{c, s, 0.0f}, yawY{-s, c, 0.0f}, yawZ{0.0f, 0.0f, 1.0f};
    Vector3f x = yawX, y = yawY, z = yawZ;
    switch (v & 3u) {
    case 1: // pitch only: the left axis stays level
        y = Normalize({-x.y, x.x, 0.0f});
        x = Normalize(Cross(y, n));
        z = Cross(x, y);
        break;
    case 3:
        FullAlign(x, y, z, n);
        break;
    default:
        break;
    }
    Matrix44f m = FromAxes(x, y, z);
    // The ramp lerps element-wise toward full alignment of the yaw frame, and
    // nothing re-orthonormalises it.
    if (rampWeight > 0.0f) {
        Vector3f fx = yawX, fy = yawY, fz = yawZ;
        FullAlign(fx, fy, fz, n);
        const Matrix44f full = FromAxes(fx, fy, fz);
        for (int r = 0; r < 3; ++r)
            for (int col = 0; col < 3; ++col)
                m.data[r][col] = (1.0f - rampWeight) * m.data[r][col] + rampWeight * full.data[r][col];
    }
    return m;
}

Matrix44f WowGroundTilt(f32 facing, const Vector3f& n, u32 v, f32 rampWeight) {
    const f32 c = std::cos(facing);
    const f32 s = std::sin(facing);
    const Matrix44f unyaw = FromAxes({c, -s, 0.0f}, {s, c, 0.0f}, {0.0f, 0.0f, 1.0f});
    return WowGroundMatrix(facing, n, v, rampWeight) * unyaw;
}

Vector3f WowBlendGroundNormal(const Vector3f& cur, const Vector3f& target, f32 dtSeconds) {
    const Vector3f d{cur.x - target.x, cur.y - target.y, cur.z - target.z};
    if (d.x * d.x + d.y * d.y + d.z * d.z <= 1.1920929e-7f || target.z < 0.35721236f)
        return cur;
    const f32 k = std::pow(0.0018f, dtSeconds);
    return {target.x + d.x * k, target.y + d.y * k, target.z + d.z * k};
}

} // namespace whiteout::flakes::renderer::profiles::wow

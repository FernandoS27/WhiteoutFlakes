#pragma once

// Euler angles as the MCP tools state them (MCP_SERVER_PLAN.md M1.2): degrees,
// XYZ extrinsic -- about X, then the fixed Y, then the fixed Z -- which is
// Blender's "XYZ Euler" and `q = qz * qy * qx`. Written out in components so
// the convention does not hang on the library's own `to_euler_angles` (YXZ).

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

inline Quaternion QuaternionFromEulerDeg(const Vector3f& degrees) {
    constexpr f32 kHalfRad = 3.14159265358979f / 360.0f;
    const f32 cx = std::cos(degrees.x * kHalfRad), sx = std::sin(degrees.x * kHalfRad);
    const f32 cy = std::cos(degrees.y * kHalfRad), sy = std::sin(degrees.y * kHalfRad);
    const f32 cz = std::cos(degrees.z * kHalfRad), sz = std::sin(degrees.z * kHalfRad);
    Quaternion q;
    q.w = cx * cy * cz + sx * sy * sz;
    q.x = sx * cy * cz - cx * sy * sz;
    q.y = cx * sy * cz + sx * cy * sz;
    q.z = cx * cy * sz - sx * sy * cz;
    return q;
}

inline Vector3f EulerDegFromQuaternion(const Quaternion& q) {
    constexpr f32 kDeg = 180.0f / 3.14159265358979f;
    const f32 x = std::atan2(2.0f * (q.w * q.x + q.y * q.z), 1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    const f32 y = std::asin(std::clamp(2.0f * (q.w * q.y - q.z * q.x), -1.0f, 1.0f));
    const f32 z = std::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z));
    return Vector3f{x * kDeg, y * kDeg, z * kDeg};
}

} // namespace whiteout::flakes::edit

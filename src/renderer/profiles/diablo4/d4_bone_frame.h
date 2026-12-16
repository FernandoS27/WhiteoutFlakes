#pragma once

// A model-space bone matrix (rows: three scaled axes, then the origin) as the
// rotation, origin and largest axis scale Diablo IV's physics hosts hand
// Domino, and back. Shared by the cloth and rigid stages.

#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4BoneFrame {
    Quaternion q{0.0f, 0.0f, 0.0f, 1.0f};
    Vector3f p{0.0f, 0.0f, 0.0f};
    f32 scale = 1.0f;
};

/// `Mat_ToQuat` over three unit basis rows, Shepperd's branches as the game
/// takes them, normalised once there and once more by its callers.
inline Quaternion D4QuatOfRows(const f32 (&m)[3][3]) {
    const f32 tr = ((m[1][1] + m[0][0]) + m[2][2]) + 1.0f;
    f32 q[4];
    if (tr >= 1.0f) {
        q[0] = m[1][2] - m[2][1], q[1] = m[2][0] - m[0][2], q[2] = m[0][1] - m[1][0], q[3] = tr;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        q[0] = ((m[0][0] - m[1][1]) - m[2][2]) + 1.0f, q[1] = m[1][0] + m[0][1], q[2] = m[2][0] + m[0][2];
        q[3] = m[1][2] - m[2][1];
    } else if (m[1][1] > m[2][2]) {
        q[0] = m[1][0] + m[0][1], q[1] = ((m[1][1] - m[2][2]) - m[0][0]) + 1.0f, q[2] = m[2][1] + m[1][2];
        q[3] = m[2][0] - m[0][2];
    } else {
        q[0] = m[2][0] + m[0][2], q[1] = m[2][1] + m[1][2], q[2] = ((m[2][2] - m[0][0]) - m[1][1]) + 1.0f;
        q[3] = m[0][1] - m[1][0];
    }
    for (int pass = 0; pass < 2; ++pass) {
        const f32 dot = (q[3] * q[3] + q[2] * q[2]) + (q[1] * q[1] + q[0] * q[0]);
        if (!(dot > 0.0f))
            return Quaternion{0.0f, 0.0f, 0.0f, 1.0f};
        const f32 inv = 1.0f / std::sqrt(dot);
        for (f32& v : q)
            v *= inv;
    }
    return Quaternion{q[0], q[1], q[2], q[3]};
}

inline D4BoneFrame D4DecomposeBone(const Matrix44f& m) {
    f32 rows[3][3];
    D4BoneFrame out;
    out.scale = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const f32 len = std::sqrt(m.data[i][0] * m.data[i][0] + m.data[i][1] * m.data[i][1] +
                                  m.data[i][2] * m.data[i][2]);
        out.scale = (std::max)(out.scale, len);
        const f32 inv = len > 0.0f ? 1.0f / len : 0.0f;
        for (int j = 0; j < 3; ++j)
            rows[i][j] = m.data[i][j] * inv;
    }
    out.q = D4QuatOfRows(rows);
    out.p = Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
    return out;
}

/// Rotation @p q, uniform @p scale, origin @p p, in `D4PrsMatrix`'s layout.
inline Matrix44f D4BoneMatrix(const Quaternion& q, const Vector3f& p, f32 scale = 1.0f) {
    const f32 x = q.x, y = q.y, z = q.z, w = q.w;
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = scale * (1 - 2 * (y * y + z * z));
    m.data[0][1] = scale * (2 * (x * y + w * z));
    m.data[0][2] = scale * (2 * (x * z - w * y));
    m.data[1][0] = scale * (2 * (x * y - w * z));
    m.data[1][1] = scale * (1 - 2 * (x * x + z * z));
    m.data[1][2] = scale * (2 * (y * z + w * x));
    m.data[2][0] = scale * (2 * (x * z + w * y));
    m.data[2][1] = scale * (2 * (y * z - w * x));
    m.data[2][2] = scale * (1 - 2 * (x * x + y * y));
    m.data[3][0] = p.x;
    m.data[3][1] = p.y;
    m.data[3][2] = p.z;
    return m;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

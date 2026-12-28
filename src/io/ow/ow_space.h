#pragma once

// From Overwatch's space, Y up and facing +Z, into the renderer's: a proper
// rotation, so its inverse is its transpose.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::io {

/// @brief Forward onto +X, left onto +Y, up onto +Z.
inline Vector3f OwToRenderer(const Vector3f& v) {
    return {v.z, v.x, v.y};
}

inline Vector3f OwFromRenderer(const Vector3f& v) {
    return {v.y, v.z, v.x};
}

inline Matrix44f OwBasisToRenderer() {
    Matrix44f m = Matrix44f::zero();
    m.data[0][1] = 1.0f;
    m.data[1][2] = 1.0f;
    m.data[2][0] = 1.0f;
    m.data[3][3] = 1.0f;
    return m;
}

inline Vector3f OwTransformPoint(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
}

/// @brief A direction, by @p m's rotation alone.
inline Vector3f OwTransformVector(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2]};
}

} // namespace whiteout::flakes::io

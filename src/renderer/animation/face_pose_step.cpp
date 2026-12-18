#include "face_pose_step.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::animation {

namespace {

// Below this a frame's 3x3 is taken as not inverting: an exact zero scale, or
// one so small that its inverse would overflow what follows.
constexpr f32 kSingularDeterminant = 1e-24f;

bool Finite(const Matrix44f& m) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c)
            if (!std::isfinite(m.data[r][c]))
                return false;
    return true;
}

/// The inverse of an affine row-vector matrix, or false when its 3x3 does not
/// invert.
bool InvertAffine(const Matrix44f& m, Matrix44f& out) {
    const f32 a = m.data[0][0], b = m.data[0][1], c = m.data[0][2];
    const f32 d = m.data[1][0], e = m.data[1][1], f = m.data[1][2];
    const f32 g = m.data[2][0], h = m.data[2][1], i = m.data[2][2];
    const f32 c00 = e * i - f * h, c01 = f * g - d * i, c02 = d * h - e * g;
    const f32 det = a * c00 + b * c01 + c * c02;
    if (!std::isfinite(det) || std::fabs(det) <= kSingularDeterminant)
        return false;
    const f32 k = 1.0f / det;
    out = Matrix44f::identity();
    out.data[0][0] = c00 * k;
    out.data[0][1] = (c * h - b * i) * k;
    out.data[0][2] = (b * f - c * e) * k;
    out.data[1][0] = c01 * k;
    out.data[1][1] = (a * i - c * g) * k;
    out.data[1][2] = (c * d - a * f) * k;
    out.data[2][0] = c02 * k;
    out.data[2][1] = (b * g - a * h) * k;
    out.data[2][2] = (a * e - b * d) * k;
    const f32 tx = m.data[3][0], ty = m.data[3][1], tz = m.data[3][2];
    for (i32 col = 0; col < 3; ++col)
        out.data[3][col] = -(tx * out.data[0][col] + ty * out.data[1][col] + tz * out.data[2][col]);
    return true;
}

/// A row-vector matrix as position, rotation and scale; false when a row has
/// no length. A mirrored frame takes its mirror on x.
bool Decompose(const Matrix44f& m, Vector3f& position, Quaternion& rotation, Vector3f& scale) {
    f32 rows[3][3];
    f32 s[3];
    for (i32 r = 0; r < 3; ++r) {
        s[r] = std::sqrt(m.data[r][0] * m.data[r][0] + m.data[r][1] * m.data[r][1] + m.data[r][2] * m.data[r][2]);
        if (!(s[r] > 1e-12f))
            return false;
    }
    const f32 det = m.data[0][0] * (m.data[1][1] * m.data[2][2] - m.data[1][2] * m.data[2][1]) -
                    m.data[0][1] * (m.data[1][0] * m.data[2][2] - m.data[1][2] * m.data[2][0]) +
                    m.data[0][2] * (m.data[1][0] * m.data[2][1] - m.data[1][1] * m.data[2][0]);
    if (det < 0.0f)
        s[0] = -s[0];
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            rows[r][c] = m.data[r][c] / s[r];

    // Rows are the images of x, y and z: the transpose of the column form.
    const f32 trace = rows[0][0] + rows[1][1] + rows[2][2];
    Quaternion q;
    if (trace > 0.0f) {
        const f32 k = std::sqrt(trace + 1.0f) * 2.0f;
        q = Quaternion{(rows[1][2] - rows[2][1]) / k, (rows[2][0] - rows[0][2]) / k, (rows[0][1] - rows[1][0]) / k,
                       0.25f * k};
    } else if (rows[0][0] > rows[1][1] && rows[0][0] > rows[2][2]) {
        const f32 k = std::sqrt(1.0f + rows[0][0] - rows[1][1] - rows[2][2]) * 2.0f;
        q = Quaternion{0.25f * k, (rows[0][1] + rows[1][0]) / k, (rows[2][0] + rows[0][2]) / k,
                       (rows[1][2] - rows[2][1]) / k};
    } else if (rows[1][1] > rows[2][2]) {
        const f32 k = std::sqrt(1.0f + rows[1][1] - rows[0][0] - rows[2][2]) * 2.0f;
        q = Quaternion{(rows[0][1] + rows[1][0]) / k, 0.25f * k, (rows[1][2] + rows[2][1]) / k,
                       (rows[2][0] - rows[0][2]) / k};
    } else {
        const f32 k = std::sqrt(1.0f + rows[2][2] - rows[0][0] - rows[1][1]) * 2.0f;
        q = Quaternion{(rows[2][0] + rows[0][2]) / k, (rows[1][2] + rows[2][1]) / k, 0.25f * k,
                       (rows[0][1] - rows[1][0]) / k};
    }
    rotation = q;
    scale = {s[0], s[1], s[2]};
    position = {m.data[3][0], m.data[3][1], m.data[3][2]};
    return true;
}

} // namespace

Matrix44f FaceLocalMatrix(const Vector3f& position, const Quaternion& rotation, const Vector3f& scale) {
    const f32 x = rotation.x, y = rotation.y, z = rotation.z, w = rotation.w;
    Matrix44f m = Matrix44f::identity();
    const f32 rows[3][3] = {
        {1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + w * z), 2.0f * (x * z - w * y)},
        {2.0f * (x * y - w * z), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + w * x)},
        {2.0f * (x * z + w * y), 2.0f * (y * z - w * x), 1.0f - 2.0f * (x * x + y * y)},
    };
    const f32 s[3] = {scale.x, scale.y, scale.z};
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            m.data[r][c] = rows[r][c] * s[r];
    m.data[3][0] = position.x;
    m.data[3][1] = position.y;
    m.data[3][2] = position.z;
    return m;
}

void FaceBlendTrs(Vector3f& position, Quaternion& rotation, Vector3f& scale, const Vector3f& facePosition,
                  const Quaternion& faceRotation, const Vector3f& faceScale, f32 g) {
    if (g <= 0.0f)
        return;
    if (g >= 1.0f) {
        position = facePosition;
        rotation = faceRotation;
        scale = faceScale;
        return;
    }
    const f32 k = 1.0f - g;
    position = {position.x * k + facePosition.x * g, position.y * k + facePosition.y * g,
                position.z * k + facePosition.z * g};
    scale = {scale.x * k + faceScale.x * g, scale.y * k + faceScale.y * g, scale.z * k + faceScale.z * g};
    const f32 dot = rotation.x * faceRotation.x + rotation.y * faceRotation.y + rotation.z * faceRotation.z +
                    rotation.w * faceRotation.w;
    const f32 side = dot < 0.0f ? -g : g;
    Quaternion q{rotation.x * k + faceRotation.x * side, rotation.y * k + faceRotation.y * side,
                 rotation.z * k + faceRotation.z * side, rotation.w * k + faceRotation.w * side};
    const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len > 0.0f)
        q = Quaternion{q.x / len, q.y / len, q.z / len, q.w / len};
    rotation = q;
}

Matrix44f FaceBlendMatrix(const Matrix44f& body, const Matrix44f& face, f32 g) {
    if (g <= 0.0f)
        return body;
    if (g >= 1.0f)
        return face;
    Matrix44f out = Matrix44f::identity();
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 3; ++c)
            out.data[r][c] = body.data[r][c] + (face.data[r][c] - body.data[r][c]) * g;
    return out;
}

void ApplyFacePose(const FacePose& pose, std::span<const i32> parents, std::span<const Matrix44f> binds,
                   std::span<const Vector3f> pivots, std::vector<Matrix44f>& bones, FacePoseScratch& scratch) {
    const usize count = (std::min)(bones.size(), parents.size());
    if (pose.bones.empty() || count == 0)
        return;
    const bool matrix = pose.space == FacePose::Space::Matrix;
    const bool follow = pose.descendants == FacePose::Descendants::Follow;

    scratch.boneAt.assign(count, -1);
    bool any = false;
    for (usize k = 0; k < pose.bones.size(); ++k) {
        const i32 node = pose.bones[k].node;
        if (node >= 0 && static_cast<usize>(node) < count && pose.bones[k].blend > 0.0f) {
            scratch.boneAt[static_cast<usize>(node)] = static_cast<i32>(k);
            any = true;
        }
    }
    if (!any)
        return;

    // Parents first, whatever order the format keeps its nodes in. A cycle's
    // nodes take the depth of the guard and go last.
    scratch.moved.assign(count, 0);
    scratch.depth.resize(count);
    scratch.order.resize(count);
    for (usize n = 0; n < count; ++n) {
        i32 d = 0;
        for (i32 p = parents[n]; p >= 0 && static_cast<usize>(p) < count && static_cast<usize>(d) <= count;
             p = parents[static_cast<usize>(p)])
            ++d;
        scratch.depth[n] = d;
        scratch.order[n] = static_cast<i32>(n);
    }
    std::sort(scratch.order.begin(), scratch.order.end(), [&](i32 a, i32 b) {
        const i32 da = scratch.depth[static_cast<usize>(a)], db = scratch.depth[static_cast<usize>(b)];
        return da != db ? da < db : a < b;
    });

    scratch.body.assign(bones.begin(), bones.begin() + static_cast<std::ptrdiff_t>(count));
    const auto bind = [&](usize n) {
        if (n < binds.size())
            return binds[n];
        const Vector3f p = n < pivots.size() ? pivots[n] : Vector3f{0.0f, 0.0f, 0.0f};
        return Matrix44f::translation(p);
    };
    // A node's frame: its bind frame times its skin delta in Matrix space, the
    // bone itself in Trs.
    const auto frame = [&](usize n, const Matrix44f& w) { return matrix ? bind(n) * w : w; };
    const auto parentOf = [&](usize n) -> i32 {
        const i32 p = parents[n];
        return (p >= 0 && static_cast<usize>(p) < count) ? p : -1;
    };

    for (const i32 node : scratch.order) {
        const usize n = static_cast<usize>(node);
        const i32 p = parentOf(n);
        const i32 k = scratch.boneAt[n];
        const Matrix44f parentFrame = p >= 0 ? frame(static_cast<usize>(p), bones[static_cast<usize>(p)])
                                             : Matrix44f::identity();
        Matrix44f g;
        if (k >= 0) {
            const FaceBone& face = pose.bones[static_cast<usize>(k)];
            const f32 blend = (std::min)(face.blend, 1.0f);
            const Matrix44f local = FaceLocalMatrix(face.position, face.rotation, face.scale);
            if (blend >= 1.0f) {
                // Skipped as a partial blend is, so a face fading in does not
                // jump to a collapsed bone at full weight.
                Matrix44f inverse;
                if (p >= 0 && !InvertAffine(parentFrame, inverse))
                    continue;
                g = local * parentFrame;
            } else if (matrix) {
                // The body's local against the parent's frame as the face left
                // it (WFD §3.8).
                Matrix44f inverse;
                if (!InvertAffine(parentFrame, inverse))
                    continue;
                g = FaceBlendMatrix(frame(n, scratch.body[n]) * inverse, local, blend) * parentFrame;
            } else {
                Matrix44f bodyLocal = scratch.body[n];
                if (p >= 0) {
                    Matrix44f inverse;
                    if (!InvertAffine(scratch.body[static_cast<usize>(p)], inverse))
                        continue;
                    bodyLocal = bodyLocal * inverse;
                }
                Vector3f position, scale;
                Quaternion rotation;
                if (!Decompose(bodyLocal, position, rotation, scale))
                    continue;
                FaceBlendTrs(position, rotation, scale, face.position, face.rotation, face.scale, blend);
                g = FaceLocalMatrix(position, rotation, scale) * parentFrame;
            }
        } else if (follow && p >= 0 && scratch.moved[static_cast<usize>(p)]) {
            Matrix44f inverse;
            if (!InvertAffine(frame(static_cast<usize>(p), scratch.body[static_cast<usize>(p)]), inverse))
                continue;
            g = frame(n, scratch.body[n]) * inverse * parentFrame;
        } else {
            continue;
        }

        Matrix44f written = g;
        if (matrix) {
            Matrix44f inverse;
            if (!InvertAffine(bind(n), inverse))
                continue;
            written = inverse * g;
        }
        if (!Finite(written))
            continue;
        bones[n] = written;
        scratch.moved[n] = 1;
    }
}

} // namespace whiteout::flakes::renderer::animation

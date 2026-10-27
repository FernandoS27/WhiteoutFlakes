#include "sc2_mirror.h"

#include <cmath>

namespace whiteout::flakes::renderer::sc2 {

namespace {

Vector3f Reflect(const Vector3f& p, const Sc2MirrorPlane& plane) {
    const f32 dist = plane.normal.x * p.x + plane.normal.y * p.y + plane.normal.z * p.z + plane.d;
    return {p.x - 2.0f * dist * plane.normal.x, p.y - 2.0f * dist * plane.normal.y,
            p.z - 2.0f * dist * plane.normal.z};
}

/// I - 2nn^T with the plane's translation, for row vectors.
Matrix44f ReflectionMatrix(const Sc2MirrorPlane& plane) {
    const f32 n[3] = {plane.normal.x, plane.normal.y, plane.normal.z};
    Matrix44f r = Matrix44f::identity();
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            r.data[i][j] = (i == j ? 1.0f : 0.0f) - 2.0f * n[i] * n[j];
        r.data[3][i] = -2.0f * plane.d * n[i];
    }
    return r;
}

/// @p proj with its z column replaced by the plane in @p view's space (the
/// game's `P[2], P[6], P[10], P[14]`), and x mirrored. An orthographic one has
/// no w to divide by, so its distance is spread over its depth range instead.
Matrix44f Oblique(const Matrix44f& view, const Matrix44f& proj, const Sc2MirrorPlane& plane, f32 epsilon,
                  f32 orthoDepth) {
    Matrix44f out = proj;
    const Vector4f c = Sc2MirrorPlaneInView(view, plane);
    const f32 column[4] = {c.x, c.y, c.z, c.w + epsilon};
    const f32 scale = orthoDepth > 0.0f ? 1.0f / orthoDepth : 1.0f;
    for (int i = 0; i < 4; ++i) {
        out.data[i][2] = column[i] * scale;
        out.data[i][0] = -out.data[i][0];
    }
    return out;
}

} // namespace

Sc2MirrorPlane Sc2MirrorPlaneOf(const Matrix44f& actorWorld, f32 offset) {
    Vector3f n{actorWorld.data[2][0], actorWorld.data[2][1], actorWorld.data[2][2]};
    const f32 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    n = length > 0.0f ? Vector3f{n.x / length, n.y / length, n.z / length} : Vector3f{0.0f, 0.0f, 1.0f};
    const Vector3f t{actorWorld.data[3][0], actorWorld.data[3][1], actorWorld.data[3][2]};
    Sc2MirrorPlane plane;
    plane.normal = n;
    plane.d = -(n.x * t.x + n.y * t.y + n.z * t.z + offset);
    return plane;
}

Vector4f Sc2MirrorPlaneInView(const Matrix44f& view, const Sc2MirrorPlane& plane) {
    // A view point back in the world is p_view * inverse(view); the plane's
    // distance is linear in it.
    const Matrix44f q = Matrix44f::inverse(view);
    const f32 n[3] = {plane.normal.x, plane.normal.y, plane.normal.z};
    f32 c[4];
    for (int i = 0; i < 4; ++i)
        c[i] = q.data[i][0] * n[0] + q.data[i][1] * n[1] + q.data[i][2] * n[2];
    return {c[0], c[1], c[2], c[3] + plane.d};
}

Camera::Mirror BuildSc2Mirror(const Camera& camera, f32 aspect, const Sc2MirrorPlane& plane, f32 epsilon) {
    const Matrix44f reflect = ReflectionMatrix(plane);
    const f32 orthoDepth = camera.IsOrthographic() ? camera.GetFarZ() - camera.GetNearZ() : 0.0f;
    Camera::Mirror mirror;
    mirror.views.viewLH = reflect * camera.ViewLH();
    mirror.views.viewRH = reflect * camera.ViewRH();
    mirror.views.projLH = Oblique(mirror.views.viewLH, camera.ProjectionLH(aspect), plane, epsilon, orthoDepth);
    mirror.views.projRH = Oblique(mirror.views.viewRH, camera.ProjectionRH(aspect), plane, epsilon, orthoDepth);
    mirror.eye = Reflect(camera.GetSource(), plane);
    mirror.target = Reflect(camera.GetTarget(), plane);
    return mirror;
}

Sc2MirrorBlurKernel Sc2MirrorBlur(f32 spacing) {
    constexpr int kTaps = 17;
    constexpr f32 kSigma = 8.0f / 3.0f;
    f32 w[kTaps];
    f32 sum = 0.0f;
    for (int i = 0; i < kTaps; ++i) {
        const f32 x = static_cast<f32>(i - 8);
        w[i] = std::exp(-x * x / (2.0f * kSigma * kSigma)) / (kSigma * 2.50662827f);
        sum += w[i];
    }
    for (f32& v : w)
        v /= sum;
    Sc2MirrorBlurKernel kernel;
    kernel.centre = w[8];
    // (-8,-7) (-6,-5) (-4,-3) (-2,-1) (+1,+2) (+3,+4) (+5,+6) (+7,+8).
    constexpr int kPairs[8][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {9, 10}, {11, 12}, {13, 14}, {15, 16}};
    for (int k = 0; k < 8; ++k) {
        const int a = kPairs[k][0];
        const int b = kPairs[k][1];
        const f32 weight = w[a] + w[b];
        const f32 offA = static_cast<f32>(a - 8) * spacing;
        const f32 offB = static_cast<f32>(b - 8) * spacing;
        kernel.weights[k] = weight;
        kernel.offsets[k] = weight > 0.0f ? offB + (offA - offB) * (w[a] / weight) : 0.0f;
    }
    return kernel;
}

} // namespace whiteout::flakes::renderer::sc2

#include "edit/effect_gizmo_math.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.dot(b);
}

Vector3f Row(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

Vector3f Unit(const Vector3f& v) {
    const f32 length = v.length();
    return length > 1e-12f ? v * (1.0f / length) : Vector3f{0, 0, 0};
}

std::optional<Vector3f> RayPlane(const Vector3f& rayOrigin, const Vector3f& rayDir, const Vector3f& point,
                                 const Vector3f& normal) {
    const f32 denom = Dot(rayDir, normal);
    if (std::abs(denom) < 1e-8f)
        return std::nullopt;
    const f32 t = Dot(point - rayOrigin, normal) / denom;
    if (t < 0.0f)
        return std::nullopt;
    return rayOrigin + rayDir * t;
}

} // namespace

Basis BasisOf(const Matrix44f& m) {
    Basis b;
    b.x = Unit(Row(m, 0));
    b.y = Unit(Row(m, 1));
    b.z = Unit(Row(m, 2));
    b.origin = Row(m, 3);
    return b;
}

Matrix44f Pre2Frame(const Matrix44f& nodeFrame) {
    // Row vectors: the turn applies first, as the adapter composes it.
    return Matrix44f::rotation_z(kPi * 0.5f) * nodeFrame;
}

std::array<Vector3f, 4> AreaCorners(const Basis& s, f32 width, f32 length) {
    const Vector3f w = s.x * (width * 0.5f);
    const Vector3f l = s.y * (length * 0.5f);
    return {s.origin - w - l, s.origin + w - l, s.origin + w + l, s.origin - w + l};
}

std::optional<f32> SolveAreaSpan(const Basis& s, const Vector3f& rayOrigin, const Vector3f& rayDir, bool widthAxis) {
    const std::optional<Vector3f> hit = RayPlane(rayOrigin, rayDir, s.origin, s.z);
    if (!hit)
        return std::nullopt;
    const f32 coordinate = Dot(*hit - s.origin, widthAxis ? s.x : s.y);
    return 2.0f * std::abs(coordinate);
}

f32 EffectiveLatitude(f32 latitudeDeg) {
    return std::clamp(std::abs(latitudeDeg), 0.0f, 180.0f);
}

Vector3f ConeRimPoint(const Basis& s, f32 latitudeDeg, f32 slant, const Vector3f& across) {
    // `across` made square to the axis, so the handle stays on the rim.
    Vector3f side = across - s.z * Dot(across, s.z);
    side = side.length() > 1e-6f ? Unit(side) : s.x;
    const f32 a = EffectiveLatitude(latitudeDeg) * kPi / 180.0f;
    return s.origin + (s.z * std::cos(a) + side * std::sin(a)) * slant;
}

std::vector<Vector3f> ConeRim(const Basis& s, f32 latitudeDeg, f32 slant, u32 segments) {
    std::vector<Vector3f> rim;
    rim.reserve(segments + 1);
    for (u32 i = 0; i <= segments; ++i) {
        const f32 turn = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(std::max(segments, 1u));
        rim.push_back(ConeRimPoint(s, latitudeDeg, slant, s.x * std::cos(turn) + s.y * std::sin(turn)));
    }
    return rim;
}

std::vector<std::vector<Vector3f>> ConeCap(const Basis& s, f32 latitudeDeg, f32 slant, u32 meridians, u32 segments) {
    const f32 polar = EffectiveLatitude(latitudeDeg) * kPi / 180.0f;
    const u32 steps = std::max(segments, 1u);
    std::vector<std::vector<Vector3f>> arcs;
    for (u32 m = 0; m < meridians; ++m) {
        const f32 azimuth = 2.0f * kPi * static_cast<f32>(m) / static_cast<f32>(meridians);
        std::vector<Vector3f>& points = arcs.emplace_back();
        for (u32 i = 0; i <= steps; ++i)
            points.push_back(s.origin +
                             PremDirection(s, polar * static_cast<f32>(i) / static_cast<f32>(steps), azimuth) * slant);
    }
    return arcs;
}

std::vector<Vector3f> FanArc(const Basis& s, f32 latitudeDeg, f32 slant, u32 segments) {
    const f32 polar = EffectiveLatitude(latitudeDeg) * kPi / 180.0f;
    const u32 steps = std::max(segments, 2u);
    std::vector<Vector3f> points;
    points.reserve(steps + 1);
    for (u32 i = 0; i <= steps; ++i) {
        const f32 a = polar * (2.0f * static_cast<f32>(i) / static_cast<f32>(steps) - 1.0f);
        points.push_back(s.origin + (s.z * std::cos(a) + s.x * std::sin(a)) * slant);
    }
    return points;
}

std::vector<Vector3f> Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 segments) {
    const u32 steps = std::max(segments, 3u);
    std::vector<Vector3f> points;
    points.reserve(steps + 1);
    for (u32 i = 0; i <= steps; ++i) {
        const f32 turn = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(steps);
        points.push_back(centre + (u * std::cos(turn) + v * std::sin(turn)) * radius);
    }
    return points;
}

std::vector<Vector3f> SphereOutline(const Vector3f& centre, f32 radius, const Vector3f& eye, u32 segments) {
    const Vector3f sight = centre - eye;
    const f32 distance = sight.length();
    if (distance <= radius)
        return {};
    const Vector3f n = sight * (1.0f / distance);
    const Vector3f u = Unit(cross(std::abs(n.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0}, n));
    const Vector3f v = cross(n, u);
    // The grazing circle stands r²/d towards the eye, its radius r·√(1 − r²/d²).
    const f32 k = radius / distance;
    return Circle(centre - n * (radius * k), u, v, radius * std::sqrt(1.0f - k * k), segments);
}

std::optional<f32> SolveLatitude(const Basis& s, const Vector3f& across, const Vector3f& cameraForward,
                                 const Vector3f& rayOrigin, const Vector3f& rayDir) {
    Vector3f side = across - s.z * Dot(across, s.z);
    side = side.length() > 1e-6f ? Unit(side) : s.x;
    const Vector3f meridian = Unit(cross(s.z, side));
    const Vector3f normal = PlaneEdgeOn(meridian, cameraForward) ? cameraForward : meridian;
    const std::optional<Vector3f> hit = RayPlane(rayOrigin, rayDir, s.origin, normal);
    if (!hit)
        return std::nullopt;
    const Vector3f out = *hit - s.origin;
    const f32 along = Dot(out, s.z);
    const f32 off = (out - s.z * along).length();
    return std::clamp(std::atan2(off, along) * 180.0f / kPi, 0.0f, 180.0f);
}

Vector3f PremDirection(const Basis& s, f32 polar, f32 azimuth) {
    const f32 sp = std::sin(polar);
    return s.x * (sp * std::cos(azimuth)) + s.y * (sp * std::sin(azimuth)) + s.z * std::cos(polar);
}

std::vector<std::vector<Vector3f>> PremRim(const Basis& s, f32 latitude, f32 longitude, f32 slant, u32 segments) {
    const f32 polar = std::min(std::abs(latitude), kPi);
    const f32 turn = std::min(std::abs(longitude), kPi * 0.5f);
    const bool ring = turn >= kPi * 0.5f - 1e-4f;
    std::vector<std::vector<Vector3f>> arcs;
    for (u32 arc = 0; arc < (ring ? 1u : 2u); ++arc) {
        const f32 from = ring ? 0.0f : (arc == 0 ? 0.0f : kPi) - turn;
        const f32 span = ring ? 2.0f * kPi : 2.0f * turn;
        const u32 steps = std::max(ring ? segments : segments / 2, 2u);
        std::vector<Vector3f>& points = arcs.emplace_back();
        for (u32 i = 0; i <= steps; ++i)
            points.push_back(s.origin +
                             PremDirection(s, polar, from + span * static_cast<f32>(i) / static_cast<f32>(steps)) * slant);
    }
    return arcs;
}

std::optional<f32> SolveLongitude(const Basis& s, f32 height, const Vector3f& rayOrigin, const Vector3f& rayDir) {
    const std::optional<Vector3f> hit = RayPlane(rayOrigin, rayDir, s.origin + s.z * height, s.z);
    if (!hit)
        return std::nullopt;
    const Vector3f out = *hit - s.origin;
    const f32 x = Dot(out, s.x), y = Dot(out, s.y);
    if (std::abs(x) + std::abs(y) < 1e-6f)
        return std::nullopt;
    return std::abs(std::atan2(y, x));
}

Vector3f GravityAxis(const Basis& s, bool modelSpace) {
    return modelSpace ? s.z : Vector3f{0, 0, 1};
}

Vector3f FlightAt(const Basis& s, const Vector3f& gravityAxis, f32 speed, f32 gravity, f32 t) {
    return s.origin + s.z * (speed * t) - gravityAxis * (0.5f * gravity * t * t);
}

std::vector<Vector3f> FlightPath(const Basis& s, const Vector3f& gravityAxis, f32 speed, f32 gravity, f32 lifespan,
                                 u32 samples) {
    std::vector<Vector3f> path;
    path.reserve(samples + 1);
    for (u32 i = 0; i <= samples; ++i)
        path.push_back(FlightAt(s, gravityAxis, speed, gravity,
                                lifespan * static_cast<f32>(i) / static_cast<f32>(std::max(samples, 1u))));
    return path;
}

std::optional<f32> AlongAxis(const Vector3f& origin, const Vector3f& axis, const Vector3f& rayOrigin,
                             const Vector3f& rayDir) {
    // The closest points of two lines: solve for the axis parameter.
    const Vector3f w = origin - rayOrigin;
    const f32 a = Dot(axis, axis);
    const f32 b = Dot(axis, rayDir);
    const f32 c = Dot(rayDir, rayDir);
    const f32 d = Dot(axis, w);
    const f32 e = Dot(rayDir, w);
    const f32 denom = a * c - b * b;
    if (std::abs(denom) < 1e-8f)
        return std::nullopt;
    return (b * e - c * d) / denom;
}

f32 NearestFlightTime(const Basis& s, const Vector3f& gravityAxis, f32 speed, f32 gravity, f32 lifespan,
                      const Vector3f& rayOrigin, const Vector3f& rayDir) {
    constexpr u32 kSamples = 64;
    f32 best = 0.0f;
    f32 bestDistance = 1e30f;
    const Vector3f dir = Unit(rayDir);
    for (u32 i = 0; i <= kSamples; ++i) {
        const f32 t = lifespan * static_cast<f32>(i) / kSamples;
        const Vector3f p = FlightAt(s, gravityAxis, speed, gravity, t);
        const Vector3f to = p - rayOrigin;
        const f32 distance = (to - dir * Dot(to, dir)).length();
        if (distance < bestDistance) {
            bestDistance = distance;
            best = t;
        }
    }
    return best;
}

std::array<Vector3f, 4> SquareCorners(const Vector3f& centre, const Vector3f& right, const Vector3f& up, f32 half) {
    const Vector3f r = right * half;
    const Vector3f u = up * half;
    return {centre - r - u, centre + r - u, centre + r + u, centre - r + u};
}

std::optional<f32> SolveSquare(const Vector3f& centre, const Vector3f& right, const Vector3f& up,
                               const Vector3f& normal, const Vector3f& rayOrigin, const Vector3f& rayDir) {
    const std::optional<Vector3f> hit = RayPlane(rayOrigin, rayDir, centre, normal);
    if (!hit)
        return std::nullopt;
    const Vector3f out = *hit - centre;
    return std::max(std::abs(Dot(out, right)), std::abs(Dot(out, up)));
}

bool PlaneEdgeOn(const Vector3f& normal, const Vector3f& viewDir, f32 degrees) {
    return std::abs(Dot(Unit(normal), Unit(viewDir))) < std::sin(degrees * kPi / 180.0f);
}

bool AxisEndOn(const Vector3f& axis, const Vector3f& viewDir, f32 degrees) {
    return std::abs(Dot(Unit(axis), Unit(viewDir))) > std::cos(degrees * kPi / 180.0f);
}

f32 Snapped(f32 value, f32 step, bool snap) {
    return snap && step > 0.0f ? std::round(value / step) * step : value;
}

} // namespace whiteout::flakes::edit

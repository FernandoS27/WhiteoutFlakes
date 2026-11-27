#include "edit/effect_gizmo_math.h"

#include "edit/effect_spawn_preview.h"
#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/particle/sc2/sc2_kernels_spawn.h"
#include "renderer/ribbon/ribbon_forecast.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"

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

Vector3f Sc2Direction(const Basis& s, f32 yaw, f32 pitch, f32 h, f32 v) {
    const f32 a = yaw, b = pitch, hh = kPi + h;
    // sin(hh − B) and cos(hh − B), expanded as the runtime takes them.
    const f32 sinHb = std::sin(hh) * std::cos(b) - std::cos(hh) * std::sin(b);
    const f32 cosHb = std::cos(hh) * std::cos(b) + std::sin(hh) * std::sin(b);
    const f32 x = std::cos(v) * sinHb;
    const f32 y = std::sin(a) * std::cos(v) * cosHb + std::cos(a) * std::sin(v);
    const f32 z = std::sin(a) * std::sin(v) - std::cos(a) * std::cos(v) * cosHb;
    return s.x * x + s.y * y + s.z * z;
}

std::vector<Vector3f> Sc2SpreadOutline(const Basis& s, f32 yaw, f32 pitch, f32 horizontal, f32 vertical, f32 slant,
                                       u32 segments) {
    const f32 hMax = std::min(std::abs(horizontal), kPi), vMax = std::min(std::abs(vertical), kPi * 0.5f);
    std::vector<Vector3f> out;
    const auto at = [&](f32 h, f32 v) { out.push_back(s.origin + Sc2Direction(s, yaw, pitch, h, v) * slant); };
    const f32 n = static_cast<f32>(std::max(segments, 1u));
    for (u32 i = 0; i <= segments; ++i)
        at(-hMax + 2.0f * hMax * static_cast<f32>(i) / n, vMax);
    for (u32 i = 1; i <= segments; ++i)
        at(hMax, vMax - 2.0f * vMax * static_cast<f32>(i) / n);
    for (u32 i = 1; i <= segments; ++i)
        at(hMax - 2.0f * hMax * static_cast<f32>(i) / n, -vMax);
    for (u32 i = 1; i <= segments; ++i)
        at(-hMax, -vMax + 2.0f * vMax * static_cast<f32>(i) / n);
    return out;
}

std::optional<f32> SolveSweep(const Basis& s, const Vector3f& u, const Vector3f& w, const Vector3f& rayOrigin,
                              const Vector3f& rayDir) {
    const std::optional<Vector3f> hit = RayPlane(rayOrigin, rayDir, s.origin, cross(u, w));
    if (!hit)
        return std::nullopt;
    const Vector3f out = *hit - s.origin;
    if (out.length() < 1e-9f)
        return std::nullopt;
    return std::atan2(Dot(out, w), Dot(out, u));
}

std::optional<std::pair<f32, f32>> SolveSc2Aim(const Basis& s, f32 slant, const Vector3f& cameraForward,
                                               const Vector3f& rayOrigin, const Vector3f& rayDir) {
    // The near hit on the sphere, else the plane through its centre.
    const Vector3f dir = Unit(rayDir);
    const Vector3f to = s.origin - rayOrigin;
    const f32 along = Dot(to, dir);
    const f32 miss = Dot(to, to) - along * along;
    std::optional<Vector3f> hit;
    if (miss <= slant * slant && along > 0.0f)
        hit = rayOrigin + dir * (along - std::sqrt(slant * slant - miss));
    else
        hit = RayPlane(rayOrigin, rayDir, s.origin, cameraForward);
    if (!hit)
        return std::nullopt;
    const Vector3f d = Unit(*hit - s.origin);
    const f32 x = Dot(d, s.x), y = Dot(d, s.y), z = Dot(d, s.z);
    // At h = v = 0 the direction is (sin B, −sin A cos B, cos A cos B).
    const f32 pitch = std::asin(std::clamp(x, -1.0f, 1.0f));
    const f32 yaw = std::atan2(-y, z);
    return std::pair<f32, f32>{pitch, yaw};
}

Vector3f Sc2FlightAt(const Basis& s, const Sc2Flight& flight, f32 t) {
    return Sc2FlightStateAt(s, flight, t).position;
}

Sc2FlightState Sc2FlightStateAt(const Basis& s, const Sc2Flight& flight, f32 t) {
    namespace vs = ::whiteout::flakes::renderer::sc2::vs;
    // The closed form's frame has gravity on Z: the velocity crosses into it.
    const Vector3f z = Unit(flight.zG);
    Vector3f e1 = cross(z, s.x);
    if (e1.length() < 1e-4f)
        e1 = cross(z, s.y);
    e1 = Unit(e1);
    const Vector3f e2 = cross(z, e1);
    const Vector3f v = Unit(flight.dir) * flight.speed;
    const Vector3f v0{Dot(v, e1), Dot(v, e2), Dot(v, z)};
    const f32 mass = std::max(flight.mass, 1e-4f);
    const f32 drag = std::max(flight.drag, 0.01f);
    const f32 invDrag = flight.drag < 0.01f ? 100.0f : 1.0f / drag;
    const vs::DragResult r =
        vs::CalculateDisplacementAndVelocity(t, v0, mass, 1.0f / mass, drag, invDrag, -flight.gravity);
    return {s.origin + e1 * r.displacement.x + e2 * r.displacement.y + z * r.displacement.z,
            e1 * r.velocity.x + e2 * r.velocity.y + z * r.velocity.z};
}

std::vector<Vector3f> Sc2FlightPath(const Basis& s, const Sc2Flight& flight, u32 samples) {
    std::vector<Vector3f> out;
    out.reserve(samples + 1);
    for (u32 i = 0; i <= samples; ++i)
        out.push_back(Sc2FlightAt(s, flight, flight.lifetime * static_cast<f32>(i) / static_cast<f32>(samples)));
    return out;
}

std::optional<f32> SolveRadius(const Vector3f& centre, const Vector3f& normal, const Vector3f& rayOrigin,
                               const Vector3f& rayDir) {
    const std::optional<Vector3f> hit = RayPlane(rayOrigin, rayDir, centre, normal);
    if (!hit)
        return std::nullopt;
    const Vector3f n = Unit(normal);
    const Vector3f out = *hit - centre;
    return (out - n * Dot(out, n)).length();
}

std::optional<Vector3f> PlaneHit(const Vector3f& point, const Vector3f& normal, const Vector3f& rayOrigin,
                                 const Vector3f& rayDir) {
    return RayPlane(rayOrigin, rayDir, point, normal);
}

f32 Sc2DropPerGravity(const Basis& s, const Sc2Flight& flight) {
    Sc2Flight none = flight, one = flight;
    none.gravity = 0.0f;
    one.gravity = 1.0f;
    return Dot(Sc2FlightAt(s, none, flight.lifetime) - Sc2FlightAt(s, one, flight.lifetime), Unit(flight.zG));
}

i32 NearestForecastNode(const renderer::ribbon::RibbonForecast& forecast, const Vector3f& rayOrigin,
                        const Vector3f& rayDir) {
    const f32 length = rayDir.length();
    if (length <= 1e-9f)
        return -1;
    const Vector3f dir = rayDir * (1.0f / length);
    i32 best = -1;
    f32 bestDistance = 1e30f;
    for (usize i = 0; i < forecast.nodes.size(); ++i) {
        const Vector3f to = forecast.nodes[i].position - rayOrigin;
        const f32 distance = (to - dir * to.dot(dir)).length();
        if (distance < bestDistance) {
            bestDistance = distance;
            best = static_cast<i32>(i);
        }
    }
    return best;
}

f32 ForecastAge(const renderer::ribbon::RibbonForecast& forecast, usize node) {
    return node < forecast.nodes.size() ? forecast.headU - forecast.nodes[node].birthU : 0.0f;
}

i32 FirstTickBehindHead(const renderer::ribbon::RibbonForecast& forecast) {
    for (usize i = forecast.nodes.size(); i-- > 0;)
        if (ForecastAge(forecast, i) > 1e-5f)
            return forecast.nodes[i].extended ? -1 : static_cast<i32>(i);
    return -1;
}

f32 ForecastArc(const renderer::ribbon::RibbonForecast& forecast, usize node) {
    f32 arc = 0.0f;
    for (usize i = forecast.nodes.size(); i-- > node + 1 && i > 0;)
        arc += (forecast.nodes[i].position - forecast.nodes[i - 1].position).length();
    return arc;
}

std::optional<f32> ForecastAgeAt(const renderer::ribbon::RibbonForecast& forecast, const Vector3f& rayOrigin,
                                 const Vector3f& rayDir) {
    const usize count = forecast.nodes.size();
    const f32 length = rayDir.length();
    if (count < 2 || length <= 1e-9f)
        return std::nullopt;
    const Vector3f dir = rayDir * (1.0f / length);
    f32 bestDistance = 1e30f, bestAge = 0.0f;
    for (usize i = 1; i < count; ++i) {
        const Vector3f a = forecast.nodes[i - 1].position, b = forecast.nodes[i].position;
        // The segment's point nearest the ray, by a few samples: plenty for a
        // handle a pixel wide.
        for (int k = 0; k <= 8; ++k) {
            const f32 u = static_cast<f32>(k) / 8.0f;
            const Vector3f p = a + (b - a) * u;
            const Vector3f to = p - rayOrigin;
            const f32 distance = (to - dir * to.dot(dir)).length();
            if (distance < bestDistance) {
                bestDistance = distance;
                const f32 ageA = ForecastAge(forecast, i - 1), ageB = ForecastAge(forecast, i);
                bestAge = ageA + (ageB - ageA) * u;
            }
        }
    }
    return bestAge;
}

Vector3f RibbonLaunchDir(f32 yawDeg, f32 pitchDeg, bool swap) {
    const auto m = renderer::ribbon::sc2::YawPitchBasis(yawDeg, pitchDeg, swap);
    // The basis turns the launch's +Z: its third row.
    return Vector3f{m.m[2][0], m.m[2][1], m.m[2][2]};
}

std::pair<f32, f32> RibbonAimOf(const Vector3f& dir, bool swap) {
    // dir = (sin yaw, −sin pitch·cos yaw, cos pitch·cos yaw); the swap
    // exchanges the operands.
    constexpr f32 kDeg = 57.29577951f;
    const f32 len = dir.length();
    if (len <= 1e-9f)
        return {0.0f, 0.0f};
    const Vector3f d = dir * (1.0f / len);
    const f32 yaw = std::asin(std::clamp(d.x, -1.0f, 1.0f)) * kDeg;
    const f32 pitch = std::atan2(-d.y, d.z) * kDeg;
    return swap ? std::pair<f32, f32>{pitch, yaw} : std::pair<f32, f32>{yaw, pitch};
}

f32 RibbonReachPerSpeed(f32 age, f32 mass, f32 drag) {
    namespace vs = renderer::sc2::vs;
    const f32 m = mass > 0.0f ? mass : 1.0f;
    const f32 d = drag > 0.0f ? drag : 0.01f;
    return vs::CalculateDisplacementAndVelocity(age, Vector3f{0, 0, 1}, m, 1.0f / m, d, 1.0f / d, 0.0f).displacement.z;
}

f32 RibbonDropPerGravity(f32 age, f32 mass, f32 drag, f32 unit) {
    namespace vs = renderer::sc2::vs;
    const f32 m = mass > 0.0f ? mass : 1.0f;
    const f32 d = drag > 0.0f ? drag : 0.01f;
    // The build's gravity is the record's negated, in render units.
    return -vs::CalculateDisplacementAndVelocity(age, Vector3f{0, 0, 0}, m, 1.0f / m, d, 1.0f / d, -unit)
                .displacement.z;
}

u32 EdgesForNotch(f32 angle) {
    constexpr f32 kTau = 6.28318530718f;
    const f32 a = std::clamp(std::abs(angle), kTau / 32.0f, kTau / 3.0f);
    return static_cast<u32>(std::lround(kTau / a));
}

f32 Sc2WavePeriod(wem::Sc2WaveCurve type, f32 frequency) {
    constexpr f32 kTau = 6.28318530718f;
    const f32 f = std::abs(frequency);
    if (f <= 1e-6f)
        return 0.0f;
    switch (type) {
    case wem::Sc2WaveCurve::Sine:
    case wem::Sc2WaveCurve::Cosine:
        return kTau / f;
    case wem::Sc2WaveCurve::Sawtooth:
    case wem::Sc2WaveCurve::Square:
    case wem::Sc2WaveCurve::Noise:
        return 1.0f / f;
    default:
        return 0.0f;
    }
}

f32 Sc2WaveFrequency(wem::Sc2WaveCurve type, f32 period) {
    // The period's rule run backwards: the same curve at the same frequency.
    const f32 unit = Sc2WavePeriod(type, 1.0f);
    return period > 1e-6f && unit > 0.0f ? unit / period : 0.0f;
}

f32 Sc2WaveCurveAt(wem::Sc2WaveCurve type, f32 frequency, f32 phase, f32 birthU) {
    return renderer::sc2::SampleWave(static_cast<u32>(type), frequency * birthU + phase, 1.0f, nullptr);
}

std::optional<f32> NearestAlongLine(const std::vector<Vector3f>& line, const Vector3f& rayOrigin,
                                    const Vector3f& rayDir) {
    const f32 length = rayDir.length();
    if (line.size() < 2 || length <= 1e-9f)
        return std::nullopt;
    const Vector3f dir = rayDir * (1.0f / length);
    f32 bestDistance = 1e30f, best = 0.0f;
    for (usize i = 1; i < line.size(); ++i)
        for (int k = 0; k <= 8; ++k) {
            const f32 u = static_cast<f32>(k) / 8.0f;
            const Vector3f to = line[i - 1] + (line[i] - line[i - 1]) * u - rayOrigin;
            if (const f32 distance = (to - dir * to.dot(dir)).length(); distance < bestDistance) {
                bestDistance = distance;
                best = static_cast<f32>(i - 1) + u;
            }
        }
    return best;
}

Vector3f SolveSplinePoint(const renderer::ribbon::Sc2SplineCurve& curve, int point, const Vector3f& target) {
    return transform_point(target - curve.sag[point], Matrix44f::inverse(curve.from[point]));
}

f32 SolveSplineFactor(const renderer::ribbon::Sc2SplineCurve& curve, int point, const Vector3f& target,
                      const Vector3f& record, f32 factor) {
    // The map holds the factor: the target back through it is the record
    // stretched by new ÷ old along itself.
    const f32 length2 = record.dot(record);
    if (length2 <= 1e-12f)
        return factor;
    return factor * SolveSplinePoint(curve, point, target).dot(record) / length2;
}

std::optional<f32> SolveWaveCrest(const WaveCrestGrab& g, bool pitchChannel, const Vector3f& at,
                                  const Vector3f& forward, const Vector3f& rayOrigin, const Vector3f& rayDir) {
    const std::optional<Vector3f> hit = PlaneHit(at, forward, rayOrigin, rayDir);
    if (!hit || std::abs(g.curve) < 0.2f)
        return std::nullopt;
    const Vector3f fall = Vector3f{0, 0, -1} * (RibbonDropPerGravity(g.age, g.mass, g.drag, g.unit) * g.gravity);
    const Vector3f d = *hit - g.birth - fall;
    return Sc2WaveSwing(transform_normal(d, g.toLocal), g.yaw, g.pitch, g.swap, pitchChannel) / g.curve;
}

std::optional<f32> SolveWavePeriod(const renderer::ribbon::RibbonForecast& forecast, f32 crestBirthU, bool half,
                                   wem::Sc2WaveCurve type, f32 frequency, const Vector3f& rayOrigin,
                                   const Vector3f& rayDir) {
    const std::optional<f32> age = ForecastAgeAt(forecast, rayOrigin, rayDir);
    if (!age)
        return std::nullopt;
    const f32 period = std::abs(crestBirthU - (forecast.headU - *age)) * (half ? 2.0f : 1.0f);
    if (period <= 1e-4f)
        return std::nullopt;
    return std::copysign(Sc2WaveFrequency(type, period), frequency);
}

std::optional<f32> SolveWavePhase(const renderer::ribbon::RibbonForecast& forecast, f32 crestBirthU, f32 phase,
                                  f32 frequency, const Vector3f& rayOrigin, const Vector3f& rayDir) {
    const std::optional<f32> age = ForecastAgeAt(forecast, rayOrigin, rayDir);
    if (!age)
        return std::nullopt;
    return phase + frequency * (crestBirthU - (forecast.headU - *age));
}

f32 Sc2WaveSwing(const Vector3f& dir, f32 yawDeg, f32 pitchDeg, bool swap, bool pitchChannel) {
    const auto [yaw, pitch] = RibbonAimOf(dir, swap);
    f32 swing = pitchChannel ? pitch - pitchDeg : yaw - yawDeg;
    while (swing > 180.0f)
        swing -= 360.0f;
    while (swing < -180.0f)
        swing += 360.0f;
    return swing;
}

// ---- A StarCraft II particle's shape (EDIT_MODE_SC2_EFFECTS_PLAN.md X2) ----

namespace {

namespace ps = renderer::particle::sc2;
using Shape = wem::Sc2EmitterShape;

/// A point of the emitter's frame, in the record's units, in render space.
Vector3f Placed(const Basis& b, f32 unit, const Vector3f& v) {
    return b.origin + (b.x * v.x + b.y * v.y + b.z * v.z) * unit;
}

/// A direction of the emitter's frame in render space.
Vector3f Turned(const Basis& b, const Vector3f& v) {
    return b.x * v.x + b.y * v.y + b.z * v.z;
}

f32 Comp(const Vector3f& v, int i) {
    return i == 0 ? v.x : i == 1 ? v.y : v.z;
}

void SetComp(Vector3f& v, int i, f32 value) {
    (i == 0 ? v.x : i == 1 ? v.y : v.z) = value;
}

/// Segment @p seg's cubic at its own @p u: the drawn curve, end to end.
Vector3f SegmentPoint(const std::vector<Vector3f>& spline, usize seg, f32 u) {
    const Vector3f* c = spline.data() + 4 * seg;
    const f32 m = 1.0f - u;
    return c[0] * (m * m * m) + c[1] * (3.0f * u * m * m) + c[2] * (3.0f * u * u * m) + c[3] * (u * u * u);
}

/// The t in [lo, hi] where @p distance is least: a dense walk, refined by
/// thirds within a step of the best.
template <class D>
f32 NearestT(f32 lo, f32 hi, usize segments, D&& distance) {
    const int steps = std::max(64 * static_cast<int>(segments), 64);
    f32 best = lo, bestDistance = distance(lo);
    for (int i = 1; i <= steps; ++i) {
        const f32 t = lo + (hi - lo) * static_cast<f32>(i) / static_cast<f32>(steps);
        if (const f32 d = distance(t); d < bestDistance) {
            bestDistance = d;
            best = t;
        }
    }
    const f32 step = (hi - lo) / static_cast<f32>(steps);
    f32 a = std::max(lo, best - step), c = std::min(hi, best + step);
    for (int k = 0; k < 48; ++k) {
        const f32 m1 = a + (c - a) / 3.0f, m2 = c - (c - a) / 3.0f;
        if (distance(m1) < distance(m2))
            c = m2;
        else
            a = m1;
    }
    const f32 refined = 0.5f * (a + c);
    return distance(refined) < bestDistance ? refined : best;
}

/// How far @p p stands from the part of the spline particles start on.
f32 SplineDistance(const Sc2Shape& s, const Vector3f& p) {
    if (s.spline.size() < 4)
        return p.length();
    const auto d = [&](f32 t) { return (ps::SplineShapeAt(s.spline, t).position - p).length(); };
    return d(NearestT(std::min(s.lower, s.upper), std::max(s.lower, s.upper), s.spline.size() / 4, d));
}

} // namespace

Sc2Shape Sc2ShapeOf(const wem::Sc2ParticleEmitterPayload& p) {
    Sc2Shape s;
    s.kind = p.emitterShape;
    s.outer = p.shapeOuter.initValue;
    s.inner = p.shapeInner.initValue;
    s.outerRadius = p.outerRadius.initValue;
    s.innerRadius = p.innerRadius.initValue;
    s.cutout = (p.flags & kSc2ShapeCutout) != 0;
    for (const wem::Sc2Property<Vector3f>& point : p.splinePoints)
        s.spline.push_back(point.initValue);
    s.lower = p.lowerBound.initValue;
    s.upper = p.upperBound.initValue;
    return s;
}

bool Sc2ShapeReadsInner(wem::Sc2EmitterShape kind) {
    return kind == Shape::Sphere || kind == Shape::Box || kind == Shape::Cylinder || kind == Shape::Disc ||
           kind == Shape::Spline;
}

bool Sc2InsideOuter(const Sc2Shape& s, const Vector3f& p, f32 tolerance) {
    const f32 radial = std::sqrt(p.x * p.x + p.y * p.y);
    const auto within = [&](int axis) { return std::abs(Comp(p, axis)) <= 0.5f * std::abs(Comp(s.outer, axis)) + tolerance; };
    switch (s.kind) {
    case Shape::Point:
        return p.length() <= tolerance;
    case Shape::Plane:
        return within(0) && within(1) && std::abs(p.z) <= tolerance;
    case Shape::Sphere:
        return p.length() <= s.outerRadius + tolerance;
    case Shape::Box:
        return within(0) && within(1) && within(2);
    case Shape::Cylinder:
        return radial <= s.outerRadius + tolerance && within(2);
    case Shape::Disc:
        return radial <= s.outerRadius + tolerance && std::abs(p.z) <= tolerance;
    case Shape::Spline:
        return SplineDistance(s, p) <= s.outerRadius + tolerance;
    case Shape::Mesh:
        return true;
    }
    return true;
}

bool Sc2OutsideInner(const Sc2Shape& s, const Vector3f& p, f32 tolerance) {
    if (!Sc2Shelled(s))
        return true;
    const f32 radial = std::sqrt(p.x * p.x + p.y * p.y);
    switch (s.kind) {
    case Shape::Sphere:
        return p.length() >= s.innerRadius - tolerance;
    case Shape::Box:
        // A slab pair of one axis each: past the inner box on that one.
        for (int axis = 0; axis < 3; ++axis)
            if (std::abs(Comp(p, axis)) >= 0.5f * std::abs(Comp(s.inner, axis)) - tolerance)
                return true;
        return false;
    case Shape::Cylinder:
    case Shape::Disc:
        return radial >= s.innerRadius - tolerance;
    case Shape::Spline:
        return SplineDistance(s, p) >= s.innerRadius - tolerance;
    default:
        return true;
    }
}

Vector3f Sc2SplineShapePoint(const Sc2Shape& s, const Basis& b, f32 unit, f32 t) {
    return Placed(b, unit, ps::SplineShapeAt(s.spline, t).position);
}

std::optional<f32> NearestSplineShapeT(const Sc2Shape& s, const Basis& b, f32 unit, const Vector3f& rayOrigin,
                                       const Vector3f& rayDir) {
    if (s.spline.size() < 4)
        return std::nullopt;
    const Vector3f dir = Unit(rayDir);
    const auto d = [&](f32 t) {
        const Vector3f q = Sc2SplineShapePoint(s, b, unit, t) - rayOrigin;
        return (q - dir * Dot(q, dir)).length();
    };
    return NearestT(0.0f, 1.0f, s.spline.size() / 4, d);
}

Sc2ShapeLines Sc2ShapeDrawing(const Sc2Shape& s, const Basis& b, f32 unit, const Vector3f& eye) {
    Sc2ShapeLines out;
    const bool shell = Sc2Shelled(s);
    const auto at = [&](const Vector3f& v) { return Placed(b, unit, v); };
    // The box's twelve edges at @p half.
    const auto box = [&](const Vector3f& half, std::vector<std::vector<Vector3f>>& into) {
        const auto corner = [&](int c) {
            return at({(c & 1) ? half.x : -half.x, (c & 2) ? half.y : -half.y, (c & 4) ? half.z : -half.z});
        };
        for (int c = 0; c < 8; ++c)
            for (int axis = 0; axis < 3; ++axis)
                if (!(c & (1 << axis)))
                    into.push_back({corner(c), corner(c | (1 << axis))});
    };
    // Strokes from radius @p from to @p to round the axis at height @p z.
    const auto spokes = [&](f32 from, f32 to, f32 z, u32 count) {
        for (u32 k = 0; k < count; ++k) {
            const f32 th = 2.0f * kPi * static_cast<f32>(k) / static_cast<f32>(count);
            const Vector3f centre = at({0.0f, 0.0f, z});
            const Vector3f dir = b.x * std::cos(th) + b.y * std::sin(th);
            out.hatch.push_back({centre + dir * (from * unit), centre + dir * (to * unit)});
        }
    };
    switch (s.kind) {
    case Shape::Point:
    case Shape::Mesh:
        break;
    case Shape::Plane: {
        const f32 hx = 0.5f * s.outer.x, hy = 0.5f * s.outer.y;
        out.outer.push_back({at({-hx, -hy, 0}), at({hx, -hy, 0}), at({hx, hy, 0}), at({-hx, hy, 0}), at({-hx, -hy, 0})});
        break;
    }
    case Shape::Sphere: {
        const f32 r = s.outerRadius * unit;
        out.outer.push_back(Circle(b.origin, b.x, b.y, r, 48));
        out.outer.push_back(Circle(b.origin, b.x, b.z, r, 48));
        out.outer.push_back(Circle(b.origin, b.y, b.z, r, 48));
        if (std::vector<Vector3f> rim = SphereOutline(b.origin, r, eye, 64); !rim.empty())
            out.outer.push_back(std::move(rim));
        if (shell) {
            // The inner seen whole, in the view's plane, and the gap across.
            Vector3f look = Unit(b.origin - eye);
            if (look.length() < 0.5f)
                look = b.z;
            const Vector3f across = Unit(cross(look, std::abs(Dot(look, b.z)) < 0.95f ? b.z : b.x));
            const Vector3f up = cross(across, look);
            const f32 ri = s.innerRadius * unit;
            out.inner.push_back(Circle(b.origin, across, up, ri, 48));
            for (u32 k = 0; k < 32; ++k) {
                const f32 th = 2.0f * kPi * static_cast<f32>(k) / 32.0f;
                const Vector3f dir = across * std::cos(th) + up * std::sin(th);
                out.hatch.push_back({b.origin + dir * ri, b.origin + dir * r});
            }
        }
        break;
    }
    case Shape::Box: {
        const Vector3f outerHalf = s.outer * 0.5f;
        box(outerHalf, out.outer);
        if (!shell)
            break;
        const Vector3f innerHalf = s.inner * 0.5f;
        box(innerHalf, out.inner);
        // Each axis's slab pair, stroked across its thickness on the four
        // faces round it: where two pairs overlap, the strokes cross.
        constexpr int kStrokes = 6;
        for (int k = 0; k < 3; ++k)
            for (const f32 side : {-1.0f, 1.0f})
                for (int face = 1; face <= 2; ++face) {
                    const int i = (k + face) % 3, j = (k + 3 - face) % 3;
                    for (const f32 fi : {-1.0f, 1.0f})
                        for (int m = 0; m <= kStrokes; ++m) {
                            Vector3f from{0, 0, 0};
                            SetComp(from, i, fi * Comp(outerHalf, i));
                            SetComp(from, j, Comp(outerHalf, j) * (2.0f * static_cast<f32>(m) / kStrokes - 1.0f));
                            Vector3f to = from;
                            SetComp(from, k, side * Comp(innerHalf, k));
                            SetComp(to, k, side * Comp(outerHalf, k));
                            out.hatch.push_back({at(from), at(to)});
                        }
                }
        break;
    }
    case Shape::Cylinder:
    case Shape::Disc: {
        const bool cylinder = s.kind == Shape::Cylinder;
        const f32 h = cylinder ? 0.5f * s.outer.z : 0.0f;
        const f32 r = s.outerRadius * unit;
        out.outer.push_back(Circle(at({0, 0, h}), b.x, b.y, r, 48));
        if (cylinder) {
            out.outer.push_back(Circle(at({0, 0, -h}), b.x, b.y, r, 48));
            for (const Vector3f& side : {b.x, b.y, b.x * -1.0f, b.y * -1.0f})
                out.outer.push_back({at({0, 0, h}) + side * r, at({0, 0, -h}) + side * r});
        }
        if (shell) {
            out.inner.push_back(Circle(at({0, 0, h}), b.x, b.y, s.innerRadius * unit, 48));
            spokes(s.innerRadius, s.outerRadius, h, 24);
            if (cylinder) {
                out.inner.push_back(Circle(at({0, 0, -h}), b.x, b.y, s.innerRadius * unit, 48));
                spokes(s.innerRadius, s.outerRadius, -h, 24);
            }
        }
        break;
    }
    case Shape::Spline: {
        const usize segments = s.spline.size() / 4;
        if (segments == 0)
            break;
        const f32 n = static_cast<f32>(segments);
        const f32 lo = std::min(s.lower, s.upper), hi = std::max(s.lower, s.upper);
        f32 size = 0.0f;
        for (const Vector3f& p : s.spline)
            for (const Vector3f& q : s.spline)
                size = std::max(size, (p - q).length());
        for (usize seg = 0; seg < segments; ++seg) {
            const Vector3f* c = s.spline.data() + 4 * seg;
            out.polygons.push_back({at(c[0]), at(c[1]), at(c[2]), at(c[3])});
            // The curve, solid where particles start and dashed past the bounds.
            std::vector<Vector3f> run;
            bool inside = true;
            for (int i = 0; i <= 32; ++i) {
                const f32 u = static_cast<f32>(i) / 32.0f;
                const f32 t = (static_cast<f32>(seg) + u) / n;
                const bool in = t >= lo - 1e-6f && t <= hi + 1e-6f;
                const Vector3f p = at(SegmentPoint(s.spline, seg, u));
                if (i == 0)
                    inside = in;
                else if (in != inside) {
                    run.push_back(p);
                    (inside ? out.outer : out.outside).push_back(std::move(run));
                    run.clear();
                    inside = in;
                }
                run.push_back(p);
            }
            (inside ? out.outer : out.outside).push_back(std::move(run));
            // The tube: five rings, each in the frame the runtime lays its ring
            // in, dashed past the bounds.
            for (const f32 u : {0.1f, 0.3f, 0.5f, 0.7f, 0.9f}) {
                const f32 t = (static_cast<f32>(seg) + u) / n;
                const ps::SplineShapePoint f = ps::SplineShapeAt(s.spline, t);
                const Vector3f centre = at(f.position);
                (t >= lo && t <= hi ? out.outer : out.outside)
                    .push_back(Circle(centre, Turned(b, f.n1), Turned(b, f.n2), s.outerRadius * unit, 24));
                if (shell)
                    out.inner.push_back(Circle(centre, Turned(b, f.n1), Turned(b, f.n2), s.innerRadius * unit, 24));
            }
        }
        // A tick at each tenth of t: as many particles between each pair.
        const f32 tick = std::max(s.outerRadius * 0.5f, size * 0.02f) * unit;
        for (int k = 0; k <= 10; ++k) {
            const ps::SplineShapePoint f = ps::SplineShapeAt(s.spline, static_cast<f32>(k) / 10.0f);
            const Vector3f centre = at(f.position);
            out.ticks.push_back({centre - Turned(b, f.n1) * tick, centre + Turned(b, f.n1) * tick});
        }
        break;
    }
    }
    return out;
}

std::vector<Sc2ShapeHandle> Sc2ShapeHandles(const Sc2Shape& s, const Basis& b, f32 unit, const Vector3f& viewDir,
                                            const Vector3f& viewRight, const Vector3f& viewUp, bool corners) {
    using V = Sc2ShapeValue;
    std::vector<Sc2ShapeHandle> out;
    const bool shell = Sc2Shelled(s);
    const Vector3f axes[3] = {b.x, b.y, b.z};
    // An extent's two faces, out along its axis either way from @p from.
    const auto faces = [&](V value, int k, f32 half, const Vector3f& from, bool hollow) {
        if (AxisEndOn(axes[k], viewDir))
            return;
        for (const f32 sign : {1.0f, -1.0f})
            out.push_back({value, from + axes[k] * (sign * half * unit), from, axes[k] * sign, hollow});
    };
    switch (s.kind) {
    case Shape::Plane: {
        const f32 hx = 0.5f * std::abs(s.outer.x), hy = 0.5f * std::abs(s.outer.y);
        faces(V::OuterX, 0, hx, b.origin, false);
        faces(V::OuterY, 1, hy, b.origin, false);
        if (corners && !PlaneEdgeOn(b.z, viewDir))
            for (const f32 sx : {-1.0f, 1.0f})
                for (const f32 sy : {-1.0f, 1.0f}) {
                    const Vector3f at = Placed(b, unit, {sx * hx, sy * hy, 0.0f});
                    out.push_back({V::PlaneCorner, at, b.origin, Unit(at - b.origin), false});
                }
        break;
    }
    case Shape::Box: {
        const Vector3f half{0.5f * std::abs(s.outer.x), 0.5f * std::abs(s.outer.y), 0.5f * std::abs(s.outer.z)};
        for (int k = 0; k < 3; ++k)
            faces(static_cast<V>(static_cast<u8>(V::OuterX) + k), k, Comp(half, k), b.origin, false);
        // The inner faces on a line half way to the next axis's face, so they
        // stand clear of the outer ones: on the outer face while the shell is off.
        for (int k = 0; k < 3; ++k) {
            const int next = (k + 1) % 3;
            const Vector3f from = b.origin + axes[next] * (0.5f * Comp(half, next) * unit);
            faces(static_cast<V>(static_cast<u8>(V::InnerX) + k), k,
                  shell ? 0.5f * std::abs(Comp(s.inner, k)) : Comp(half, k), from, !shell);
        }
        if (corners)
            for (int c = 0; c < 8; ++c) {
                const Vector3f at = Placed(
                    b, unit, {(c & 1) ? half.x : -half.x, (c & 2) ? half.y : -half.y, (c & 4) ? half.z : -half.z});
                out.push_back({V::Corner, at, b.origin, Unit(at - b.origin), false});
            }
        break;
    }
    case Shape::Sphere: {
        // On the outline facing the view: the outer to the right, the inner above.
        out.push_back({V::OuterRadius, b.origin + viewRight * (s.outerRadius * unit), b.origin, viewDir, false});
        out.push_back({V::InnerRadius, b.origin + viewUp * ((shell ? s.innerRadius : s.outerRadius) * unit),
                       b.origin, viewDir, !shell});
        break;
    }
    case Shape::Cylinder:
    case Shape::Disc: {
        const f32 h = s.kind == Shape::Cylinder ? 0.5f * std::abs(s.outer.z) : 0.0f;
        const Vector3f top = Placed(b, unit, {0.0f, 0.0f, h});
        if (!PlaneEdgeOn(b.z, viewDir)) {
            out.push_back({V::OuterRadius, top + b.x * (s.outerRadius * unit), top, b.z, false});
            out.push_back({V::InnerRadius, top + b.y * ((shell ? s.innerRadius : s.outerRadius) * unit), top, b.z,
                           !shell});
        }
        if (s.kind == Shape::Cylinder)
            faces(V::OuterZ, 2, h, b.origin, false);
        break;
    }
    case Shape::Spline: {
        const usize segments = s.spline.size() / 4;
        if (segments == 0)
            break;
        // The radius on the middle ring of the middle segment, as the cylinder's.
        const f32 mid = (static_cast<f32>(segments / 2) + 0.5f) / static_cast<f32>(segments);
        const ps::SplineShapePoint f = ps::SplineShapeAt(s.spline, mid);
        const Vector3f centre = Placed(b, unit, f.position);
        const Vector3f n1 = Turned(b, f.n1), n2 = Turned(b, f.n2);
        const Vector3f normal = Unit(cross(n1, n2));
        if (!PlaneEdgeOn(normal, viewDir)) {
            out.push_back({V::OuterRadius, centre + n1 * (s.outerRadius * unit), centre, normal, false});
            out.push_back({V::InnerRadius, centre + n2 * ((shell ? s.innerRadius : s.outerRadius) * unit), centre,
                           normal, !shell});
        }
        out.push_back({V::Lower, Sc2SplineShapePoint(s, b, unit, s.lower), b.origin, b.z, false});
        out.push_back({V::Upper, Sc2SplineShapePoint(s, b, unit, s.upper), b.origin, b.z, false});
        break;
    }
    case Shape::Point:
    case Shape::Mesh:
        break;
    }
    return out;
}

std::optional<f32> SolveSc2ShapeHandle(const Sc2ShapeHandle& h, const Sc2Shape& s, const Basis& b, f32 unit,
                                       const Vector3f& rayOrigin, const Vector3f& rayDir, f32* second) {
    using V = Sc2ShapeValue;
    const f32 u = unit > 0.0f ? unit : 1.0f;
    switch (h.value) {
    case V::OuterX:
    case V::OuterY:
    case V::OuterZ:
    case V::InnerX:
    case V::InnerY:
    case V::InnerZ: {
        // A centred extent: twice the reach along its line.
        const std::optional<f32> t = AlongAxis(h.from, h.axis, rayOrigin, rayDir);
        return t ? std::optional<f32>(std::max(2.0f * *t, 0.0f) / u) : std::nullopt;
    }
    case V::OuterRadius:
    case V::InnerRadius: {
        const std::optional<f32> r = SolveRadius(h.from, h.axis, rayOrigin, rayDir);
        return r ? std::optional<f32>(*r / u) : std::nullopt;
    }
    case V::Corner: {
        const f32 reach = (h.at - h.from).length();
        const std::optional<f32> t = AlongAxis(h.from, h.axis, rayOrigin, rayDir);
        if (!t || reach < 1e-9f)
            return std::nullopt;
        return std::max(*t / reach, 0.0f);
    }
    case V::PlaneCorner: {
        const std::optional<Vector3f> hit = PlaneHit(b.origin, b.z, rayOrigin, rayDir);
        if (!hit)
            return std::nullopt;
        const Vector3f d = *hit - b.origin;
        if (second)
            *second = 2.0f * std::abs(Dot(d, b.y)) / u;
        return 2.0f * std::abs(Dot(d, b.x)) / u;
    }
    case V::Lower:
    case V::Upper:
        return NearestSplineShapeT(s, b, u, rayOrigin, rayDir);
    }
    return std::nullopt;
}

// ---- A StarCraft II effect's body in Nodes (X2, D§16.1) ----

namespace {

/// A shaft @p length along @p dir from @p from, with a head.
void Arrow(Sc2Body& out, const Vector3f& from, const Vector3f& dir, f32 length) {
    const Vector3f tip = from + dir * length;
    Vector3f side = cross(dir, std::abs(dir.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0});
    side = Unit(side) * (length * 0.15f);
    out.lines.push_back({from, tip});
    out.lines.push_back({tip - dir * (length * 0.25f) + side, tip, tip - dir * (length * 0.25f) - side});
}

} // namespace

// ---- A StarCraft II particle's Direction, Flight and Field (X4) ----

Sc2FlightUnits Sc2FlightUnitsOf(const wem::Sc2ParticleEmitterPayload& p, f32 frameScale, f32 unit) {
    const bool world = (p.additionalFlags & kSc2WorldSpace) != 0;
    Sc2FlightUnits u;
    u.shape = frameScale;
    u.launch = world && (p.flags & kSc2InheritVelocity) ? unit : frameScale;
    u.gravity = world ? unit : frameScale;
    u.kill = world ? unit : frameScale;
    return u;
}

f32 Sc2KillSphereRadius(f32 killRadius) {
    return killRadius > 0.0f ? std::sqrt(killRadius) : 0.0f;
}

f32 Sc2FrameScale(const Matrix44f& frame) {
    return (Row(frame, 0).length() + Row(frame, 1).length() + Row(frame, 2).length()) / 3.0f;
}

std::pair<f32, f32> Sc2SpreadOf(f32 yaw, f32 pitch, const Vector3f& dir) {
    // sin v = cos A·y + sin A·z; and cos v·cos(h' − B) = sin A·y − cos A·z
    // beside cos v·sin(h' − B) = x, with h' = π + h.
    const Vector3f d = Unit(dir);
    const f32 v = std::asin(std::clamp(std::cos(yaw) * d.y + std::sin(yaw) * d.z, -1.0f, 1.0f));
    f32 h = std::atan2(d.x, std::sin(yaw) * d.y - std::cos(yaw) * d.z) + pitch - kPi;
    while (h > kPi)
        h -= 2.0f * kPi;
    while (h < -kPi)
        h += 2.0f * kPi;
    return {h, v};
}

namespace {

f32 Wrapped(f32 a) {
    while (a > kPi)
        a -= 2.0f * kPi;
    while (a <= -kPi)
        a += 2.0f * kPi;
    return a;
}

} // namespace

Sc2Fan Sc2FanOf(f32 yaw, f32 pitch, f32 horizontal, f32 vertical) {
    Sc2Fan fan;
    const f32 hMax = std::min(std::abs(horizontal), kPi), vMax = std::min(std::abs(vertical), kPi * 0.5f);
    const Basis local;
    // A patch round a vertical launch keeps every azimuth.
    for (const f32 z : {1.0f, -1.0f}) {
        const auto [h, v] = Sc2SpreadOf(yaw, pitch, {0, 0, z});
        if (std::abs(h) <= hMax + 1e-6f && std::abs(v) <= vMax + 1e-6f) {
            fan.whole = true;
            return fan;
        }
    }
    const Vector3f aim = Sc2Direction(local, yaw, pitch, 0.0f, 0.0f);
    const f32 ref = std::atan2(aim.y, aim.x);
    f32 lo = 0.0f, hi = 0.0f;
    constexpr int kSteps = 48;
    for (int i = 0; i <= kSteps; ++i)
        for (int j = 0; j <= kSteps; ++j) {
            const f32 h = -hMax + 2.0f * hMax * static_cast<f32>(i) / kSteps;
            const f32 v = -vMax + 2.0f * vMax * static_cast<f32>(j) / kSteps;
            const Vector3f d = Sc2Direction(local, yaw, pitch, h, v);
            if (d.x * d.x + d.y * d.y < 1e-10f)
                continue;
            const f32 off = Wrapped(std::atan2(d.y, d.x) - ref);
            lo = std::min(lo, off);
            hi = std::max(hi, off);
        }
    fan.from = ref + lo;
    fan.to = ref + hi;
    fan.whole = hi - lo >= 2.0f * kPi - 1e-3f;
    return fan;
}

bool Sc2InFan(const Sc2Fan& fan, f32 azimuth, f32 tolerance) {
    if (fan.whole)
        return true;
    f32 past = azimuth - fan.from;
    while (past < 0.0f)
        past += 2.0f * kPi;
    while (past >= 2.0f * kPi)
        past -= 2.0f * kPi;
    return past <= fan.to - fan.from + tolerance || past >= 2.0f * kPi - tolerance;
}

std::vector<Vector3f> Sc2FanOutline(const Basis& s, const Sc2Fan& fan, f32 slant, u32 segments) {
    std::vector<Vector3f> out;
    const f32 from = fan.whole ? 0.0f : fan.from, to = fan.whole ? 2.0f * kPi : fan.to;
    if (!fan.whole)
        out.push_back(s.origin);
    const f32 n = static_cast<f32>(std::max(segments, 1u));
    for (u32 i = 0; i <= segments; ++i) {
        const f32 a = from + (to - from) * static_cast<f32>(i) / n;
        out.push_back(s.origin + (s.x * std::cos(a) + s.y * std::sin(a)) * slant);
    }
    if (!fan.whole)
        out.push_back(s.origin);
    return out;
}

std::vector<Sc2LaunchArrow> Sc2LaunchArrows(std::span<const SpawnSample> samples, const Basis& b, f32 unit,
                                            f32 length) {
    std::vector<Sc2LaunchArrow> out;
    for (const SpawnSample& sample : samples) {
        const Vector3f& v = sample.velocity;
        if (v.length() < 1e-6f)
            continue;
        Sc2LaunchArrow arrow;
        arrow.from = b.origin + (b.x * sample.position.x + b.y * sample.position.y + b.z * sample.position.z) * unit;
        arrow.to = arrow.from + Unit(b.x * v.x + b.y * v.y + b.z * v.z) * length;
        arrow.down = v.z < 0.0f;
        out.push_back(arrow);
    }
    return out;
}

f32 NearestSc2FlightTime(const Basis& s, const Sc2Flight& flight, f32 until, const Vector3f& rayOrigin,
                         const Vector3f& rayDir) {
    const Vector3f dir = Unit(rayDir);
    const auto miss = [&](f32 t) {
        const Vector3f to = Sc2FlightAt(s, flight, t) - rayOrigin;
        return (to - dir * Dot(to, dir)).length();
    };
    constexpr u32 kSamples = 96;
    f32 best = 0.0f, bestMiss = 1e30f;
    for (u32 i = 0; i <= kSamples; ++i) {
        const f32 t = until * static_cast<f32>(i) / kSamples;
        if (const f32 m = miss(t); m < bestMiss) {
            bestMiss = m;
            best = t;
        }
    }
    // Between the samples either side, by thirds.
    f32 lo = std::max(best - until / kSamples, 0.0f), hi = std::min(best + until / kSamples, until);
    for (int i = 0; i < 24; ++i) {
        const f32 a = lo + (hi - lo) / 3.0f, c = hi - (hi - lo) / 3.0f;
        if (miss(a) < miss(c))
            hi = c;
        else
            lo = a;
    }
    return 0.5f * (lo + hi);
}

f32 Sc2ReachPerSpeed(const Basis& s, const Sc2Flight& flight, f32 t) {
    Sc2Flight one = flight;
    one.speed = 1.0f;
    one.gravity = 0.0f;
    return Dot(Sc2FlightAt(s, one, t) - s.origin, Unit(flight.dir));
}

Sc2FlightRanges Sc2RangesOf(const wem::Sc2ParticleEmitterPayload& p, f32 speed, f32 speedRandom, f32 life,
                            f32 lifeRandom, f32 unit) {
    Sc2FlightRanges r;
    r.speed[0] = speed * unit;
    r.speed[1] = (p.additionalFlags & kSc2SpeedRandomize) ? speedRandom * unit : r.speed[0];
    r.mass[0] = p.mass;
    r.mass[1] = (p.additionalFlags & kSc2MassRandomize) ? p.massRandom : p.mass;
    r.life[0] = std::max(life, 0.0f);
    r.life[1] = (p.additionalFlags & kSc2LifespanRandomize) ? std::max(lifeRandom, 0.0f) : r.life[0];
    return r;
}

std::array<Sc2Flight, 4> Sc2BandFlights(const Sc2Flight& base, const Sc2FlightRanges& r) {
    std::array<Sc2Flight, 4> out;
    static constexpr int kCorners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int i = 0; i < 4; ++i) {
        out[i] = base;
        out[i].speed = r.speed[kCorners[i][0]];
        out[i].mass = r.mass[kCorners[i][1]];
        out[i].lifetime = Sc2LongestLife(r);
    }
    return out;
}

f32 Sc2BandMiss(const Basis& s, const Sc2Flight& base, const Sc2FlightRanges& r, const Vector3f& dir, f32 t,
                const Vector3f& offset) {
    Basis at = s;
    at.origin = {0, 0, 0};
    // Linear in the speed: for one mass the band is the segment between the
    // slow and the fast flight's points.
    const auto missAt = [&](f32 mass) {
        Sc2Flight f = base;
        f.dir = dir;
        f.mass = mass;
        f.speed = r.speed[0];
        const Vector3f a = Sc2FlightAt(at, f, t);
        f.speed = r.speed[1];
        const Vector3f b = Sc2FlightAt(at, f, t);
        const Vector3f ab = b - a;
        const f32 len2 = Dot(ab, ab);
        const f32 k = len2 > 1e-20f ? std::clamp(Dot(offset - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
        return (offset - (a + ab * k)).length();
    };
    const f32 m0 = std::min(r.mass[0], r.mass[1]), m1 = std::max(r.mass[0], r.mass[1]);
    if (m1 - m0 <= 1e-9f * std::max(m1, 1.0f))
        return missAt(m0);
    constexpr int kSamples = 32;
    int best = 0;
    f32 bestMiss = 1e30f;
    for (int i = 0; i <= kSamples; ++i)
        if (const f32 m = missAt(m0 + (m1 - m0) * static_cast<f32>(i) / kSamples); m < bestMiss) {
            bestMiss = m;
            best = i;
        }
    f32 lo = m0 + (m1 - m0) * static_cast<f32>(std::max(best - 1, 0)) / kSamples;
    f32 hi = m0 + (m1 - m0) * static_cast<f32>(std::min(best + 1, kSamples)) / kSamples;
    for (int i = 0; i < 32; ++i) {
        const f32 a = lo + (hi - lo) / 3.0f, c = hi - (hi - lo) / 3.0f;
        if (missAt(a) < missAt(c))
            hi = c;
        else
            lo = a;
    }
    return std::min(bestMiss, missAt(0.5f * (lo + hi)));
}

std::optional<Sc2Asymptote> Sc2AsymptoteOf(const Basis& s, const Sc2Flight& flight) {
    const Vector3f z = Unit(flight.zG);
    const Vector3f v = Unit(flight.dir) * flight.speed;
    const Vector3f across = v - z * Dot(v, z);
    if (across.length() <= 1e-6f * std::max(std::abs(flight.speed), 1.0f))
        return std::nullopt;
    // The closed form's term0b, `mass · invDrag`, with the builder's floor.
    const f32 mass = std::max(flight.mass, 1e-4f);
    const f32 invDrag = flight.drag < 0.01f ? 100.0f : 1.0f / flight.drag;
    Sc2Asymptote out;
    out.across = Unit(across);
    out.reach = across.length() * mass * invDrag;
    out.at = s.origin + out.across * out.reach;
    return out;
}

std::vector<Vector3f> Sc2NoisyPath(const Basis& s, const Sc2Flight& flight, f32 amplitude, f32 frequency,
                                   f32 coherence, f32 edge, f32 phase, u32 samples) {
    std::vector<Vector3f> out;
    out.reserve(samples + 1);
    for (u32 i = 0; i <= samples; ++i) {
        const f32 t = flight.lifetime * static_cast<f32>(i) / static_cast<f32>(std::max(samples, 1u));
        const f32 age = flight.lifetime > 0.0f ? t / flight.lifetime : 0.0f;
        f32 n[3];
        ::whiteout::flakes::renderer::sc2::GlobalNoiseTable().Sample(t * frequency, age * coherence + phase, n);
        const f32 amp = amplitude * Sc2NoiseMute(age, edge);
        out.push_back(Sc2FlightAt(s, flight, t) + Vector3f{n[0], n[1], n[2]} * amp);
    }
    return out;
}

namespace {

/// Up to @p contacts of a bounced flight: the arcs, each contact resolved by
/// the runtime's response.
Sc2Bounce Bounced(const Basis& s, const Sc2Flight& flight, f32 ground, f32 bounce, f32 friction, u32 dieOnBounce,
                  f32 unit, u32 contacts) {
    namespace k = ::whiteout::flakes::renderer::particle::sc2;
    namespace sc2 = ::whiteout::flakes::renderer::sc2;
    Sc2Bounce out;
    if (flight.lifetime <= 0.0f)
        return out;
    const Vector3f up{0, 0, 1};
    Basis frame = s;
    Sc2Flight f = flight;
    f32 born = 0.0f;
    const f32 u = unit > 0.0f ? unit : 1.0f;
    constexpr u32 kSamples = 48;
    for (u32 arc = 0; arc <= contacts; ++arc) {
        const f32 left = flight.lifetime - born;
        if (left <= 1e-5f)
            break;
        f.lifetime = left;
        std::vector<Vector3f> line{frame.origin};
        // Below the ground at its start, a flight finds nothing to hit.
        const bool above = frame.origin.z >= ground - 1e-6f;
        f32 hitAt = -1.0f;
        for (u32 i = 1; i <= kSamples; ++i) {
            const f32 t = left * static_cast<f32>(i) / kSamples;
            const Vector3f p = Sc2FlightAt(frame, f, t);
            if (above && p.z < ground && line.back().z >= ground) {
                f32 lo = left * static_cast<f32>(i - 1) / kSamples, hi = t;
                for (int b = 0; b < 30; ++b) {
                    const f32 mid = 0.5f * (lo + hi);
                    (Sc2FlightAt(frame, f, mid).z >= ground ? lo : hi) = mid;
                }
                hitAt = hi;
                break;
            }
            line.push_back(p);
        }
        if (hitAt < 0.0f) {
            out.arcs.push_back(std::move(line));
            if (arc == 1 && !out.landing)
                out.landing = out.arcs.back().back();
            break;
        }
        // The contact pushed out along the ground's normal, as the step does.
        const Sc2FlightState hit = Sc2FlightStateAt(frame, f, hitAt);
        Vector3f contact{hit.position.x, hit.position.y, ground};
        line.push_back(contact);
        out.arcs.push_back(std::move(line));
        if (arc == 1)
            out.landing = contact;
        // The last arc ends on the ground: no response is drawn past it.
        if (arc == contacts)
            break;
        contact = contact + up * (sc2::kParticleCollideRadius * u);
        out.contacts.push_back(contact);
        if (arc == 0)
            out.impact = hit.velocity;
        // Die on Bounce kills at its count; a contact leaving the ground is none.
        if (dieOnBounce != 0 && out.contacts.size() >= dieOnBounce)
            break;
        const Vector3f mv = hit.velocity * (1.0f / u);
        const f32 d = (up.z * mv.z + up.x * mv.x) + up.y * mv.y;
        if (d >= 0.0f)
            break;
        const Vector3f r = k::BounceResponse(mv, up, d, bounce, friction);
        if (Dot(r, r) < sc2::kRestPerDt / 60.0f)
            break;
        frame.origin = contact;
        f.dir = Unit(r);
        f.speed = r.length() * u;
        born += hitAt;
        if (arc == 0) {
            // The first rebound's apex, where its climb stops.
            f32 lo = 0.0f, hi = flight.lifetime - born;
            for (int b = 0; b < 40; ++b) {
                const f32 a = lo + (hi - lo) / 3.0f, c = hi - (hi - lo) / 3.0f;
                if (Sc2FlightAt(frame, f, a).z < Sc2FlightAt(frame, f, c).z)
                    lo = a;
                else
                    hi = c;
            }
            out.apex = Sc2FlightAt(frame, f, 0.5f * (lo + hi));
        }
    }
    return out;
}

} // namespace

Sc2Bounce Sc2BounceArcs(const Basis& s, const Sc2Flight& flight, f32 ground, f32 bounce, f32 friction,
                        u32 dieOnBounce, f32 unit) {
    return Bounced(s, flight, ground, bounce, friction, dieOnBounce, unit, 3);
}

std::optional<f32> SolveSc2Bounce(const Basis& s, const Sc2Flight& flight, f32 ground, f32 friction, u32 dieOnBounce,
                                  f32 unit, f32 height) {
    // The apex climbs with the bounce: halve between none and enough.
    const auto rise = [&](f32 bounce) -> std::optional<f32> {
        const Sc2Bounce b = Bounced(s, flight, ground, bounce, friction, dieOnBounce, unit, 2);
        if (b.contacts.empty())
            return std::nullopt;
        return b.apex ? b.apex->z - b.contacts.front().z : 0.0f;
    };
    if (!rise(1.0f))
        return std::nullopt;
    f32 lo = 0.0f, hi = 1.0f;
    while (hi < 8.0f && rise(hi).value_or(0.0f) < height)
        hi *= 2.0f;
    for (int i = 0; i < 32; ++i) {
        const f32 mid = 0.5f * (lo + hi);
        (rise(mid).value_or(0.0f) < height ? lo : hi) = mid;
    }
    return 0.5f * (lo + hi);
}

std::optional<f32> SolveSc2Friction(const Basis& s, const Sc2Flight& flight, f32 ground, f32 bounce, u32 dieOnBounce,
                                    f32 unit, f32 reach) {
    // The landing slides further with the friction kept.
    const auto slide = [&](f32 friction) -> std::optional<f32> {
        const Sc2Bounce b = Bounced(s, flight, ground, bounce, friction, dieOnBounce, unit, 2);
        if (b.contacts.empty() || !b.landing)
            return std::nullopt;
        const Vector3f d = *b.landing - b.contacts.front();
        return std::sqrt(d.x * d.x + d.y * d.y);
    };
    if (!slide(1.0f))
        return std::nullopt;
    f32 lo = 0.0f, hi = 2.0f;
    for (int i = 0; i < 32; ++i) {
        const f32 mid = 0.5f * (lo + hi);
        (slide(mid).value_or(0.0f) < reach ? lo : hi) = mid;
    }
    return 0.5f * (lo + hi);
}

Sc2Body Sc2ParticleBody(const wem::Sc2ParticleEmitterPayload& p, const Basis& b, f32 unit, const Vector3f& eye,
                        f32 arrow, bool shape, bool dashed) {
    Sc2Body out;
    if (shape) {
        Sc2ShapeLines lines = Sc2ShapeDrawing(Sc2ShapeOf(p), b, unit, eye);
        auto& solid = dashed ? out.dashed : out.lines;
        for (std::vector<Vector3f>& line : lines.outer)
            solid.push_back(std::move(line));
        for (std::vector<Vector3f>& line : lines.inner)
            out.dashed.push_back(std::move(line));
    }
    if (p.velocityType == wem::Sc2VelocityType::Cone && arrow > 0.0f)
        Arrow(out, b.origin,
              Sc2Direction(b, p.initialYaw.initValue * kPi / 180.0f, p.initialPitch.initValue * kPi / 180.0f, 0.0f,
                           0.0f),
              arrow);
    return out;
}

Sc2Body Sc2RibbonBody(const wem::Sc2RibbonEmitterPayload& r, const Basis& b, f32 unit, f32 arrow) {
    Sc2Body out;
    const bool swap = (r.flags & 0x8000u) != 0;
    const Vector3f local = RibbonLaunchDir(r.initialYaw.initValue, r.initialPitch.initValue, swap);
    const Vector3f launch = Unit(b.x * local.x + b.y * local.y + b.z * local.z);
    const f32 half = Sc2RibbonHalfWidth(r.sizeAnimation.initValue.x) * unit;
    // Across the launch: the node's Z where it can, its X where they run together.
    Vector3f across = cross(launch, std::abs(Dot(launch, b.z)) < 0.95f ? b.z : b.x);
    across = Unit(across);
    const Vector3f other = cross(launch, across);
    switch (Sc2RibbonSection(r)) {
    case wem::Sc2RibbonType::Cylinder:
        out.lines.push_back(Circle(b.origin, across, other, half, 24));
        break;
    case wem::Sc2RibbonType::Star:
        for (int k = 0; k < 4; ++k) {
            const f32 a = kPi * 0.5f * static_cast<f32>(k);
            out.lines.push_back({b.origin, b.origin + (across * std::cos(a) + other * std::sin(a)) * half});
        }
        break;
    default:
        out.lines.push_back({b.origin - across * half, b.origin + across * half});
        break;
    }
    if (std::abs(r.initialSpeed.initValue) > 1e-6f && arrow > 0.0f)
        Arrow(out, b.origin, launch, arrow);
    return out;
}

Sc2Body Sc2SplineRibbonBody(const wem::Sc2RibbonEmitterPayload& r, const Basis& b, const Basis* end, f32 unit,
                            f32 marker) {
    Sc2Body out;
    if (r.splinePoints.empty())
        return out;
    namespace vs = renderer::sc2::vs;
    const wem::Sc2RibbonSplinePoint& point = r.splinePoints.front();
    const bool swap = (r.flags & 0x8000u) != 0;
    const vs::Mat3 rib = renderer::ribbon::sc2::YawPitchBasis(r.initialYaw.initValue, r.initialPitch.initValue, swap);
    const vs::Mat3 srib = renderer::ribbon::sc2::YawPitchBasis(point.yaw.initValue, point.pitch.initValue, swap);
    const auto at = [&](const Basis& frame, const Vector3f& v) {
        return frame.origin + (frame.x * v.x + frame.y * v.y + frame.z * v.z) * unit;
    };
    const auto mark = [&](const Vector3f& p) {
        for (const Vector3f& axis : {b.x, b.y, b.z})
            out.lines.push_back({p - axis * (marker * 0.5f), p + axis * (marker * 0.5f)});
    };
    // An end's velocity, out to its control point; its head no longer than a
    // marker and a half, so a long tangent stays a line with a tip.
    const auto velocity = [&](const Vector3f& from, const Vector3f& to) {
        const Vector3f d = to - from;
        const f32 length = d.length();
        if (length <= 1e-6f)
            return;
        const Vector3f dir = d * (1.0f / length);
        const f32 head = std::min(length * 0.25f, marker * 1.5f);
        Vector3f side = cross(dir, std::abs(dir.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0});
        side = Unit(side) * (head * 0.5f);
        out.lines.push_back({from, to});
        out.lines.push_back({to - dir * head + side, to, to - dir * head - side});
    };
    // RIBBON_RE §3.4's points: the start and its tangent in the emitter's frame,
    // the end tangent and the end in the end bone's.
    const Vector3f c0 = at(b, point.emissionOffset);
    const Vector3f c1 = at(b, vs::MulVecMat3(point.emissionVector, rib) * point.velocityBaseFactor.initValue);
    mark(c0);
    velocity(c0, c1);
    if (!end)
        return out;
    const Vector3f c2 = at(*end, vs::MulVecMat3(point.endTangent, srib) * point.velocityEndFactor.initValue);
    const Vector3f c3 = at(*end, vs::MulVecMat3(point.endOffset, srib));
    std::vector<Vector3f> curve;
    for (int i = 0; i <= 32; ++i) {
        const f32 t = static_cast<f32>(i) / 32.0f, m = 1.0f - t;
        curve.push_back(c0 * (m * m * m) + c1 * (3.0f * t * m * m) + c2 * (3.0f * t * t * m) + c3 * (t * t * t));
    }
    out.lines.push_back(std::move(curve));
    mark(c3);
    velocity(c3, c2);
    return out;
}

} // namespace whiteout::flakes::edit

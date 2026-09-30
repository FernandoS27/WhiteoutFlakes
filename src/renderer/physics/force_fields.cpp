#include "renderer/physics/force_fields.h"

#include "snowball/distance.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::physics {
namespace {

namespace sb = ::snowball;

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

Vector3f Unit(const Vector3f& v) {
    const f32 length = v.length();
    return length > 0.0f ? v * (1.0f / length) : Vector3f{0, 0, 0};
}

/// Away from the centre, `(1 - distance / width)` of the strength with falloff:
/// the radial push every volume shares, before its gradient.
Vector3f Radial(const ForceField& field, const Vector3f& d, f32 gradient) {
    const f32 distance = d.length();
    // The client divides by it and the body path drops the NaN.
    if (!(distance > 0.0f))
        return Vector3f{0, 0, 0};
    const f32 falloff = field.falloff ? 1.0f - distance / field.width : 1.0f;
    return d * (field.strength * gradient * falloff / distance);
}

sb::Vec4 ToVec4(const Vector3f& v) {
    return sb::Vec4{v.x, v.y, v.z, 0.0f};
}

/// The point of @p body's first fixture nearest @p target: where the client
/// applies a field, so an off-centre push turns the body.
sb::Vec4 NearestPoint(const sb::Scene& scene, const sb::ShapeStore& shapes, const sb::Body& body,
                      const Vector3f& target) {
    if (body.fixtureHead < 0)
        return body.worldCentre;
    const sb::Shape& shape = shapes.Get(scene.GetFixture(body.fixtureHead).def.shape);
    if (std::holds_alternative<sb::TreeMesh>(shape) || std::holds_alternative<sb::HeightField>(shape))
        return body.worldCentre;
    sb::DistanceInput in;
    in.proxyA = sb::SupportProxy(shape);
    in.proxyB = sb::SupportProxy(sb::Shape{sb::Sphere{}});
    in.xfA = body.transform;
    in.xfB.position = ToVec4(target);
    in.useRadii = true;
    sb::GjkCache cache;
    return sb::Distance(in, cache).pointA;
}

} // namespace

Vector3f FieldAcceleration(const ForceField& field, const Vector3f& at) {
    if (field.kind == FieldKind::Drag)
        return Vector3f{0, 0, 0};
    const Vector3f origin = Row(field.frame, 3);
    const Vector3f x = Row(field.frame, 0), y = Row(field.frame, 1), z = Row(field.frame, 2);
    const Vector3f axis = Unit(z);
    const bool unbounded = field.unbounded;
    switch (field.volume) {
    case FieldVolume::Sphere: {
        const Vector3f d = at - origin;
        const f32 gradient = field.heightGradient ? (1.0f - d.dot(z) / field.width) * 0.5f : 1.0f;
        if (!unbounded && d.dot(d) > field.width * field.width)
            return Vector3f{0, 0, 0};
        if (field.kind == FieldKind::Directional)
            return axis * (field.strength * gradient);
        if (field.kind == FieldKind::Vortex)
            return Vector3f{0, 0, 0};
        return Radial(field, d, gradient);
    }
    case FieldVolume::Cylinder: {
        // From its base, -height along the axis, to its top at +height; a
        // radial push is measured from the base.
        const Vector3f base = origin - axis * field.height;
        const Vector3f d = at - base;
        const f32 along = axis.dot(d);
        if (along < 0.0f)
            return Vector3f{0, 0, 0};
        if (!unbounded) {
            if ((at - (origin + axis * field.height)).dot(axis) > 0.0f)
                return Vector3f{0, 0, 0};
            const Vector3f off = d - axis * along;
            if (off.dot(off) > field.width * field.width)
                return Vector3f{0, 0, 0};
        }
        const f32 gradient = field.heightGradient ? 1.0f - along / field.height : 1.0f;
        if (field.kind == FieldKind::Directional)
            return axis * (field.strength * gradient);
        if (field.kind == FieldKind::Vortex)
            return Vector3f{0, 0, 0};
        return Radial(field, d, gradient);
    }
    case FieldVolume::Box: {
        const Vector3f d = at - origin;
        const f32 up = z.dot(d);
        if (!unbounded && (std::abs(up) > field.height || std::abs(x.dot(d)) > 0.5f * field.width ||
                           std::abs(y.dot(d)) > field.length))
            return Vector3f{0, 0, 0};
        const f32 gradient = field.heightGradient ? (1.0f - up / field.height) * 0.5f : 1.0f;
        if (field.kind == FieldKind::Directional)
            return axis * (field.strength * gradient);
        // A vortex in a box pushes as a radial field does, and its falloff
        // stops at nothing rather than turning round.
        const f32 distance = d.length();
        if (!(distance > 0.0f))
            return Vector3f{0, 0, 0};
        const f32 falloff = field.falloff ? std::max(1.0f - distance / field.width, 0.0f) : 1.0f;
        return d * (field.strength * gradient * falloff / distance);
    }
    case FieldVolume::Hemisphere: {
        const Vector3f d = at - origin;
        if (!unbounded && d.dot(d) > field.width * field.width)
            return Vector3f{0, 0, 0};
        const f32 along = axis.dot(d);
        if (along < 0.0f && !unbounded)
            return Vector3f{0, 0, 0};
        const f32 gradient = field.heightGradient ? 1.0f - along / field.width : 1.0f;
        if (field.kind == FieldKind::Directional)
            return axis * (field.strength * gradient);
        if (field.kind == FieldKind::Vortex)
            return Vector3f{0, 0, 0};
        return Radial(field, d, gradient);
    }
    case FieldVolume::Cone: {
        const Vector3f d = at - origin;
        if (!unbounded && d.dot(d) > field.width * field.width)
            return Vector3f{0, 0, 0};
        const f32 distance = d.length();
        // Inside the angle whose cosine the height is.
        if (!unbounded && !(axis.dot(d) > field.height * distance))
            return Vector3f{0, 0, 0};
        const f32 gradient = field.heightGradient ? 1.0f - distance / field.width : 1.0f;
        if (field.kind == FieldKind::Directional)
            return axis * (field.strength * gradient);
        if (field.kind == FieldKind::Vortex)
            return Vector3f{0, 0, 0};
        return Radial(field, d, gradient);
    }
    }
    return Vector3f{0, 0, 0};
}

void ApplyFields(sb::Scene& scene, const sb::ShapeStore& shapes, std::span<const sb::BodyId> bodies,
                 std::span<const u32> channels, std::span<const ForceField> fields) {
    for (std::size_t k = 0; k < bodies.size() && k < channels.size(); ++k) {
        if (channels[k] == 0)
            continue;
        const sb::Body& body = scene.Get(bodies[k]);
        if (body.type != sb::BodyType::Dynamic || !body.active)
            continue;
        const Vector3f centre{body.worldCentre.x, body.worldCentre.y, body.worldCentre.z};
        // The world's fields are gathered around the body's bounds.
        sb::Aabb bounds{body.worldCentre, body.worldCentre};
        for (sb::FixtureId f = body.fixtureHead; f >= 0; f = scene.GetFixture(f).next) {
            const sb::Aabb box = sb::ComputeAabb(shapes.Get(scene.GetFixture(f).def.shape), body.transform);
            bounds.lower = sb::Vec4{std::min(bounds.lower.x, box.lower.x), std::min(bounds.lower.y, box.lower.y),
                                    std::min(bounds.lower.z, box.lower.z), 0.0f};
            bounds.upper = sb::Vec4{std::max(bounds.upper.x, box.upper.x), std::max(bounds.upper.y, box.upper.y),
                                    std::max(bounds.upper.z, box.upper.z), 0.0f};
        }
        const Vector3f middle{(bounds.lower.x + bounds.upper.x) * 0.5f, (bounds.lower.y + bounds.upper.y) * 0.5f,
                              (bounds.lower.z + bounds.upper.z) * 0.5f};
        const bool worldly = channels[k] > 0xFFFFu;
        u32 taken = 0;
        for (const bool world : {false, true}) {
            for (const ForceField& field : fields) {
                if (field.world != world || taken >= kMaxFieldsPerBody || (field.channels & channels[k]) == 0 ||
                    std::abs(field.strength) <= 1.1920929e-7f)
                    continue;
                if (world) {
                    const f32 reach = field.width + kWorldFieldReach;
                    const Vector3f off = Row(field.frame, 3) - middle;
                    if (!worldly || off.dot(off) >= reach * reach)
                        continue;
                }
                // A field that pushes no body still takes a place, as the client counts.
                ++taken;
                if (!field.affectsBodies)
                    continue;
                const Vector3f a = FieldAcceleration(field, centre);
                if (!(a.dot(a) > 0.0f))
                    continue;
                const sb::Vec4 point = NearestPoint(scene, shapes, body, Row(field.frame, 3));
                scene.Wake(bodies[k]);
                scene.ApplyForceAtPoint(bodies[k], ToVec4(a * body.mass), point);
            }
        }
    }
}

} // namespace whiteout::flakes::renderer::physics

#include "edit/physics_handles.h"

#include "edit/physics_fit.h"
#include "edit/physics_tune.h"

#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

} // namespace

std::vector<ShapeHandleSpot> ShapeHandleSpots(const wem::PhysicsShape& shape, const Matrix44f& node, f32 round,
                                              const Vector3f& forward) {
    using fit::Origin;
    using Part = ShapeHandleSpot::Part;
    std::vector<ShapeHandleSpot> out;
    const Matrix44f frame = shape.transform * node;
    const auto across = [&](const Vector3f& axis) {
        Vector3f side = cross(axis, forward);
        if (side.length() < 1e-4f)
            side = cross(axis, Vector3f{0, 0, 1});
        return side.length() > 1e-6f ? side.normalized() : Vector3f{1, 0, 0};
    };
    const auto add = [&](Part part, const Vector3f& at, const Vector3f& along, u32 face, f32 reach) {
        ShapeHandleSpot spot;
        spot.part = part;
        spot.face = face;
        spot.at = at;
        spot.along = along;
        spot.reach = reach;
        out.push_back(spot);
    };
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule: {
        const auto [endA, endB] = wem::CapsuleEnds(shape);
        const Vector3f a = transform_point(endA, node), b = transform_point(endB, node);
        Vector3f u = b - a;
        u = u.length() > 1e-5f ? u.normalized() : Row(frame, 2).normalized();
        add(Part::EndA, a, u * -1.0f, 0, Row(frame, 2).length());
        add(Part::EndB, b, u, 0, Row(frame, 2).length());
        const Vector3f side = across(u);
        add(Part::Radius, (a + b) * 0.5f + side * (shape.radius * round), side, 0, round);
        break;
    }
    case wem::PhysicsShapeKind::Sphere: {
        const Vector3f side = across(Row(frame, 2).normalized());
        add(Part::Radius, Origin(frame) + side * (shape.radius * round), side, 0, round);
        break;
    }
    case wem::PhysicsShapeKind::Cylinder: {
        const Vector3f z = Row(frame, 2).normalized();
        const f32 half = shape.length * 0.5f * Row(frame, 2).length();
        add(Part::EndA, Origin(frame) - z * half, z * -1.0f, 0, Row(frame, 2).length());
        add(Part::EndB, Origin(frame) + z * half, z, 0, Row(frame, 2).length());
        // On its ring the way that faces the view, the ring being an ellipse
        // wherever the shape's first two rows differ.
        const Vector3f local = transform_normal(across(z), Matrix44f::inverse(frame));
        const f32 flat = std::hypot(local.x, local.y);
        const Vector3f rim = flat > 1e-6f ? Row(frame, 0) * (local.x / flat) + Row(frame, 1) * (local.y / flat)
                                          : Row(frame, 0);
        add(Part::Radius, Origin(frame) + rim * shape.radius, rim.normalized(), 0, rim.length());
        break;
    }
    case wem::PhysicsShapeKind::Box:
        for (u32 axis = 0; axis < 3; ++axis) {
            const Vector3f row = Row(frame, static_cast<int>(axis));
            const f32 reach =
                (axis == 0 ? shape.halfExtents.x : axis == 1 ? shape.halfExtents.y : shape.halfExtents.z) * row.length();
            const Vector3f unit = row.normalized();
            add(Part::Face, Origin(frame) - unit * reach, unit * -1.0f, axis * 2, row.length());
            add(Part::Face, Origin(frame) + unit * reach, unit, axis * 2 + 1, row.length());
        }
        break;
    case wem::PhysicsShapeKind::ConvexHull:
        // Every point, dragged across the view (§24.2).
        for (u32 p = 0; p < shape.points.size(); ++p)
            add(Part::Point, transform_point(shape.points[p], frame), forward, p, 1.0f);
        break;
    default:
        break;
    }
    return out;
}

std::vector<LimitHandleSpot> LimitHandleSpots(const wem::PhysicsJoint& joint, const Matrix44f& frame, f32 reach) {
    using Limit = LimitHandleSpot::Limit;
    std::vector<LimitHandleSpot> out;
    const Vector3f at = fit::Origin(frame);
    const Vector3f x = Row(frame, 0).normalized(), y = Row(frame, 1).normalized(), z = Row(frame, 2).normalized();
    const auto around = [&](f32 angle, f32 radius) { return at + (x * std::cos(angle) + y * std::sin(angle)) * radius; };
    switch (joint.kind) {
    case wem::JointKind::ConeTwist: {
        const f32 cone = std::clamp(joint.cone, kMinCone, kMaxCone);
        const Vector3f rim = at + z * (reach * std::cos(cone));
        out.push_back({Limit::Cone, rim + x * (reach * std::sin(cone))});
        const f32 twist = reach * 0.45f;
        if (joint.limitEnabled) {
            out.push_back({Limit::Lower, around(joint.lower, twist)});
            out.push_back({Limit::Upper, around(joint.upper, twist)});
        }
        break;
    }
    case wem::JointKind::Revolute: {
        const f32 arc = reach * 0.7f;
        if (joint.limitEnabled) {
            out.push_back({Limit::Lower, around(joint.lower, arc)});
            out.push_back({Limit::Upper, around(joint.upper, arc)});
        }
        break;
    }
    default:
        break;
    }
    return out;
}

HandleHit HandleAt(std::span<const Vector2f> shapes, std::span<const Vector2f> limits, Vector2f pointer, f32 reach) {
    HandleHit hit;
    f32 nearest = reach;
    const auto look = [&](std::span<const Vector2f> spots, HandleHit::Of of) {
        for (usize i = 0; i < spots.size(); ++i) {
            const f32 d = std::hypot(spots[i].x - pointer.x, spots[i].y - pointer.y);
            if (d < nearest) {
                nearest = d;
                hit = {of, static_cast<i32>(i)};
            }
        }
    };
    look(shapes, HandleHit::Of::Shape);
    look(limits, HandleHit::Of::Limit);
    return hit;
}

} // namespace whiteout::flakes::edit

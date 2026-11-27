#include "edit/physics_wire.h"

#include "edit/physics_forces.h"
#include "edit/physics_tune.h"
#include "export/pose_stage_physics.h"

#include <whiteout/models/m3/physics_cook.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace whiteout::flakes::edit::wire {

namespace {

namespace geom = wem::geom;

constexpr f32 kPi = 3.14159265f;
constexpr u32 kCircleSteps = 20;

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// Two unit vectors square to @p axis and to each other.
std::pair<Vector3f, Vector3f> Square(const Vector3f& axis) {
    const Vector3f z = axis.length() > 1e-8f ? axis.normalized() : Vector3f{0, 0, 1};
    const Vector3f helper = std::abs(z.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f u = cross(helper, z).normalized();
    return {u, cross(z, u)};
}

f32 ScaleOf(const Matrix44f& m) {
    return (Row(m, 0).length() + Row(m, 1).length() + Row(m, 2).length()) / 3.0f;
}

} // namespace

void Circle(const Sink& sink, const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba,
            f32 from, f32 to) {
    Vector3f last = centre + (u * std::cos(from) + v * std::sin(from)) * radius;
    for (u32 step = 1; step <= kCircleSteps; ++step) {
        const f32 t = from + (to - from) * static_cast<f32>(step) / static_cast<f32>(kCircleSteps);
        const Vector3f at = centre + (u * std::cos(t) + v * std::sin(t)) * radius;
        sink(last, at, rgba);
        last = at;
    }
}

void Capsule(const Sink& sink, const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba) {
    const Vector3f along = b - a;
    const auto [u, v] = Square(along);
    const Vector3f z = along.length() > 1e-6f ? along.normalized() : Vector3f{0, 0, 1};
    if (along.length() <= 1e-6f) {
        Circle(sink, a, u, v, radius, rgba);
        Circle(sink, a, u, z, radius, rgba);
        Circle(sink, a, v, z, radius, rgba);
        return;
    }
    Circle(sink, a, u, v, radius, rgba);
    Circle(sink, b, u, v, radius, rgba);
    for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
        sink(a + side * radius, b + side * radius, rgba);
    // The caps: half circles over each end, in two planes.
    Circle(sink, b, u, z, radius, rgba, 0.0f, kPi);
    Circle(sink, b, v, z, radius, rgba, 0.0f, kPi);
    Circle(sink, a, u, z * -1.0f, radius, rgba, 0.0f, kPi);
    Circle(sink, a, v, z * -1.0f, radius, rgba, 0.0f, kPi);
}

void Shape(const Sink& sink, const wem::PhysicsShape& shape, const Matrix44f& node, u32 rgba) {
    // As the host builds it (`AddShape`): what is drawn is what simulates.
    const Matrix44f frame = shape.transform * node;
    const Vector3f nodeScale{Row(node, 0).length(), Row(node, 1).length(), Row(node, 2).length()};
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule: {
        const auto [a, b] = wem::CapsuleEnds(shape);
        Capsule(sink, transform_point(a, node), transform_point(b, node),
                shape.radius * RoundShapeScale(shape, nodeScale), rgba);
        break;
    }
    case wem::PhysicsShapeKind::Sphere:
        Capsule(sink, Origin(frame), Origin(frame), shape.radius * RoundShapeScale(shape, nodeScale), rgba);
        break;
    case wem::PhysicsShapeKind::Cylinder: {
        // Its rings through the whole frame: a row longer than the other
        // squashes its section, as the prism it simulates as is.
        const Vector3f z = Row(frame, 2) * (shape.length * 0.5f);
        const Vector3f u = Row(frame, 0), v = Row(frame, 1);
        Circle(sink, Origin(frame) + z, u, v, shape.radius, rgba);
        Circle(sink, Origin(frame) - z, u, v, shape.radius, rgba);
        for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
            sink(Origin(frame) - z + side * shape.radius, Origin(frame) + z + side * shape.radius, rgba);
        break;
    }
    case wem::PhysicsShapeKind::Box: {
        std::array<Vector3f, 8> corner;
        for (u32 k = 0; k < 8; ++k)
            corner[k] = transform_point(Vector3f{(k & 1) ? shape.halfExtents.x : -shape.halfExtents.x,
                                                 (k & 2) ? shape.halfExtents.y : -shape.halfExtents.y,
                                                 (k & 4) ? shape.halfExtents.z : -shape.halfExtents.z},
                                        frame);
        for (u32 k = 0; k < 8; ++k)
            for (const u32 bit : {1u, 2u, 4u})
                if ((k & bit) == 0)
                    sink(corner[k], corner[k | bit], rgba);
        break;
    }
    case wem::PhysicsShapeKind::ConvexHull: {
        std::vector<Vector3f> points;
        for (const Vector3f& p : shape.points)
            points.push_back(transform_point(p, frame));
        std::vector<std::array<u32, 3>> triangles;
        if (!m3::HullTriangles(shape.points, triangles)) {
            // No faces to draw, a flat hull's or one with a point off the
            // map: every point to every other, few as such hulls have.
            for (usize i = 0; i < points.size(); ++i)
                for (usize j = i + 1; j < points.size(); ++j)
                    sink(points[i], points[j], rgba);
            break;
        }
        // Its faces' edges, less those between two triangles of one flat face.
        struct Edge {
            u32 a, b;
            Vector3f normal;
        };
        std::vector<Edge> edges;
        for (const std::array<u32, 3>& t : triangles) {
            const Vector3f& o = shape.points[t[0]];
            const Vector3f normal = cross(shape.points[t[1]] - o, shape.points[t[2]] - o).normalized();
            for (u32 k = 0; k < 3; ++k)
                edges.push_back({std::min(t[k], t[(k + 1) % 3]), std::max(t[k], t[(k + 1) % 3]), normal});
        }
        std::sort(edges.begin(), edges.end(),
                  [](const Edge& x, const Edge& y) { return x.a != y.a ? x.a < y.a : x.b < y.b; });
        for (usize e = 0; e < edges.size();) {
            const bool paired = e + 1 < edges.size() && edges[e + 1].a == edges[e].a && edges[e + 1].b == edges[e].b;
            if (!paired || !(edges[e].normal.dot(edges[e + 1].normal) > 0.9999f))
                sink(points[edges[e].a], points[edges[e].b], rgba);
            e += paired ? 2 : 1;
        }
        break;
    }
    case wem::PhysicsShapeKind::TriangleMesh:
        for (usize t = 0; t + 2 < shape.triangles.size(); t += 3)
            for (usize k = 0; k < 3; ++k) {
                const u32 i = shape.triangles[t + k], j = shape.triangles[t + (k + 1) % 3];
                if (i < shape.vertices.size() && j < shape.vertices.size())
                    sink(transform_point(shape.vertices[i], frame), transform_point(shape.vertices[j], frame), rgba);
            }
        break;
    default:
        break;
    }
}

void Arrow(const Sink& sink, const Vector3f& a, const Vector3f& b, u32 rgba) {
    sink(a, b, rgba);
    const Vector3f along = b - a;
    const f32 length = along.length();
    if (length <= 1e-6f)
        return;
    const auto [u, v] = Square(along);
    const Vector3f back = along * (-0.25f);
    sink(b, b + back + u * (length * 0.12f), rgba);
    sink(b, b + back - u * (length * 0.12f), rgba);
    sink(b, b + back + v * (length * 0.12f), rgba);
}

void Field(const Sink& sink, const wem::ForceFieldPayload& field, const Matrix44f& frame, u32 rgba) {
    // As the Art Tools' helper draws itself (`CStar2ForceField::Display`): the
    // volume the game tests, in the field's frame, and a Directional field's
    // arrow up +Z. Max's sizes are these x100; a height and a length are half.
    const Vector3f o = Origin(frame);
    const Vector3f u = Row(frame, 0).normalized(), v = Row(frame, 1).normalized(), z = Row(frame, 2).normalized();
    const f32 s = ScaleOf(frame);
    const f32 w = std::max(field.width * s, 1e-3f);
    const auto around = [&](f32 polar, f32 azimuth) {
        return o + (u * std::cos(azimuth) + v * std::sin(azimuth)) * (w * std::sin(polar)) + z * (w * std::cos(polar));
    };
    switch (field.volume) {
    case wem::ForceVolume::Sphere:
        Circle(sink, o, u, v, w, rgba);
        Circle(sink, o, u, z, w, rgba);
        Circle(sink, o, v, z, w, rgba);
        break;
    case wem::ForceVolume::Hemisphere:
        // Its dome over +Z, where the game finds what it pushes.
        Circle(sink, o, u, v, w, rgba);
        Circle(sink, o, u, z, w, rgba, 0.0f, kPi);
        Circle(sink, o, v, z, w, rgba, 0.0f, kPi);
        break;
    case wem::ForceVolume::Cone: {
        // The Art Tools' ConeDome: a cap of the radius, out to the half angle
        // from +Z, in three rings and twelve meridians, each joined to the tip.
        constexpr u32 kMeridians = 12, kRings = 3, kArcSteps = 4;
        const f32 angle = ConeAngle(field);
        for (u32 r = 1; r <= kRings; ++r) {
            const f32 polar = angle * static_cast<f32>(r) / static_cast<f32>(kRings);
            Circle(sink, o + z * (w * std::cos(polar)), u, v, w * std::sin(polar), rgba);
        }
        for (u32 m = 0; m < kMeridians; ++m) {
            const f32 azimuth = 2.0f * kPi * static_cast<f32>(m) / static_cast<f32>(kMeridians);
            Vector3f last = around(0.0f, azimuth);
            for (u32 k = 1; k <= kRings * kArcSteps; ++k) {
                const Vector3f at = around(angle * static_cast<f32>(k) / static_cast<f32>(kRings * kArcSteps), azimuth);
                sink(last, at, rgba);
                last = at;
            }
            sink(o, last, rgba);
        }
        break;
    }
    case wem::ForceVolume::Cylinder: {
        // Its height either way of its middle.
        constexpr u32 kSides = 12;
        const Vector3f h = z * (field.height * s);
        Circle(sink, o + h, u, v, w, rgba);
        Circle(sink, o - h, u, v, w, rgba);
        for (u32 k = 0; k < kSides; ++k) {
            const f32 a = 2.0f * kPi * static_cast<f32>(k) / static_cast<f32>(kSides);
            const Vector3f side = (u * std::cos(a) + v * std::sin(a)) * w;
            sink(o - h + side, o + h + side, rgba);
        }
        break;
    }
    case wem::ForceVolume::Box: {
        // Across X its whole width, along Y and up Z twice its length and height.
        const Vector3f half{field.width * 0.5f * s, field.length * s, field.height * s};
        std::array<Vector3f, 8> corner;
        for (u32 k = 0; k < 8; ++k)
            corner[k] = o + u * ((k & 1) ? half.x : -half.x) + v * ((k & 2) ? half.y : -half.y) +
                        z * ((k & 4) ? half.z : -half.z);
        for (u32 k = 0; k < 8; ++k)
            for (const u32 bit : {1u, 2u, 4u})
                if ((k & bit) == 0)
                    sink(corner[k], corner[k | bit], rgba);
        break;
    }
    default:
        break;
    }
    if (field.kind != wem::ForceKind::Directional)
        return;
    // Max's arrow (`Star2Gizmo::AddArrow(4, 4, 16)`), one size whatever the
    // volume's: a shaft 8 units square and 16 long, a head 16 wide to 24 up.
    constexpr f32 kMaxUnit = 0.01f;
    const f32 shaft = 4.0f * kMaxUnit * s, head = 8.0f * kMaxUnit * s;
    const Vector3f neck = o + z * (16.0f * kMaxUnit * s), tip = o + z * (24.0f * kMaxUnit * s);
    const auto square = [&](const Vector3f& at, f32 r, Vector3f* out) {
        out[0] = at - u * r - v * r;
        out[1] = at + u * r - v * r;
        out[2] = at + u * r + v * r;
        out[3] = at - u * r + v * r;
    };
    Vector3f base[4], top[4], collar[4];
    square(o, shaft, base);
    square(neck, shaft, top);
    square(neck, head, collar);
    for (u32 k = 0; k < 4; ++k) {
        sink(base[k], base[(k + 1) % 4], rgba);
        sink(base[k], top[k], rgba);
        sink(collar[k], collar[(k + 1) % 4], rgba);
        sink(collar[k], tip, rgba);
    }
}

void JointRange(const Sink& sink, const wem::PhysicsJoint& joint, const Matrix44f& frame, f32 reach, u32 rgba) {
    const Vector3f at = Origin(frame);
    const Vector3f x = Row(frame, 0).normalized(), y = Row(frame, 1).normalized(), z = Row(frame, 2).normalized();
    const auto around = [&](f32 angle, f32 radius) { return at + (x * std::cos(angle) + y * std::sin(angle)) * radius; };
    switch (joint.kind) {
    case wem::JointKind::ConeTwist: {
        const f32 cone = std::clamp(joint.cone, kMinCone, kMaxCone);
        const Vector3f rim = at + z * (reach * std::cos(cone));
        const f32 wide = reach * std::sin(cone);
        Circle(sink, rim, x, y, wide, rgba);
        for (const Vector3f& side : {x, y, x * -1.0f, y * -1.0f})
            sink(at, rim + side * wide, rgba);
        // The twist B's frame may turn about the axis, from A's +X.
        const f32 twist = reach * 0.45f;
        if (joint.limitEnabled) {
            Circle(sink, at, x, y, twist, rgba, joint.lower, joint.upper);
            sink(at, around(joint.lower, twist), rgba);
            sink(at, around(joint.upper, twist), rgba);
        }
        break;
    }
    case wem::JointKind::Revolute: {
        // The hinge's axis, and the arc its bone may sweep from rest (+X).
        sink(at - z * (reach * 0.3f), at + z * (reach * 0.3f), rgba);
        const f32 arc = reach * 0.7f;
        const f32 low = joint.limitEnabled ? joint.lower : -kPi, high = joint.limitEnabled ? joint.upper : kPi;
        Circle(sink, at, x, y, arc, rgba, low, high);
        sink(at, around(low, arc), rgba);
        sink(at, around(high, arc), rgba);
        sink(around(0.0f, arc * 0.8f), around(0.0f, arc * 1.15f), rgba);
        break;
    }
    case wem::JointKind::Prismatic:
        sink(at + z * joint.lower, at + z * joint.upper, rgba);
        break;
    case wem::JointKind::Weld:
        for (const Vector3f& side : {x, y, z})
            sink(at - side * (reach * 0.2f), at + side * (reach * 0.2f), rgba);
        break;
    default:
        Circle(sink, at, x, y, reach * 0.25f, rgba);
        Circle(sink, at, x, z, reach * 0.25f, rgba);
        break;
    }
}

void Collider(const Sink& sink, const wem::ClothCollider& collider, const Matrix44f& frame, u32 rgba) {
    const Vector3f z = Row(frame, 2).normalized();
    if (collider.kind == wem::ClothColliderKind::Capsule) {
        const f32 half = collider.length * 0.5f * Row(frame, 2).length();
        Capsule(sink, Origin(frame) - z * half, Origin(frame) + z * half, collider.radius * ScaleOf(frame), rgba);
        return;
    }
    const Vector3f u = Row(frame, 0).normalized() * collider.radius, v = Row(frame, 1).normalized() * collider.radius;
    const Vector3f o = Origin(frame);
    sink(o - u - v, o + u - v, rgba);
    sink(o + u - v, o + u + v, rgba);
    sink(o + u + v, o - u + v, rgba);
    sink(o - u + v, o - u - v, rgba);
    sink(o, o + z * collider.radius, rgba);
}

void Cage(const Sink& sink, const wem::Mesh& mesh, const wem::Cloth& cloth, std::span<const Vector3f> positions,
          u32 rgba) {
    const geom::FaceSet& faces = mesh.faceSet();
    const std::span<const u32> sections = mesh.faceSections();
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f) {
        if (f >= sections.size() || sections[f] != cloth.cage.section)
            continue;
        for (u32 k = 0; k < faces.faceValence[f]; ++k) {
            const u32 i = faces.cornerVertex[corner + k];
            const u32 j = faces.cornerVertex[corner + (k + 1) % faces.faceValence[f]];
            // Each edge once: the half with the lower index first.
            if (i < j && j < positions.size())
                sink(positions[i], positions[j], rgba);
        }
    }
}

u32 BodyColour(const wem::PhysicsBody& body, bool moves) {
    if (BodyStateOf(body) == BodyState::Inherit)
        return moves ? kDynamic : kKinematic;
    return body.motion == wem::BodyMotion::Dynamic     ? kDynamic
           : body.motion == wem::BodyMotion::Kinematic ? kKinematic
                                                       : kStatic;
}

void Physics(const Sink& sink, const wem::Model& model, std::span<const Matrix44f> frames, f32 jointReach) {
    const auto frameOf = [&](u32 node) { return node < frames.size() ? frames[node] : Matrix44f::identity(); };
    const std::vector<u8> moving = BodyMoves(model.physics, model.nodes);
    for (usize i = 0; i < model.physics.bodies.size(); ++i) {
        const wem::PhysicsBody& body = model.physics.bodies[i];
        const u32 rgba = BodyColour(body, i < moving.size() && moving[i] != 0);
        for (const wem::PhysicsShape& shape : body.shapes)
            Shape(sink, shape, frameOf(body.node), rgba);
    }
    for (const wem::PhysicsJoint& joint : model.physics.joints)
        if (const wem::PhysicsBody* a = model.physics.body(joint.bodyA))
            JointRange(sink, joint, joint.frameA * frameOf(a->node), jointReach, kJoint);
    for (const wem::ClothCollider& collider : model.physics.colliders)
        Collider(sink, collider, collider.transform * frameOf(collider.node), kCollider);
    for (const u32 node : ForceFieldsOf(model)) {
        const wem::ForceFieldPayload& field = *ForceFieldOf(model, node);
        const bool pushes = field.affectsBodies && PushesBodies(field.kind, field.volume);
        Field(sink, field, ForceFrame(model, node, frames), pushes ? kField : kFieldIdle);
    }
    for (const wem::Cloth& cloth : model.physics.cloths) {
        if (cloth.cage.mesh >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[cloth.cage.mesh];
        Cage(sink, mesh, cloth, mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex),
             kCage);
    }
}

} // namespace whiteout::flakes::edit::wire

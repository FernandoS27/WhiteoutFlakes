#include "edit/physics_select.h"

#include "edit/physics_fit.h"
#include "edit/physics_forces.h"
#include "edit/select_combine.h"
#include "export/pose_stage_physics.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;
using Kind = PhysicsPick::Kind;

bool LiveNode(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() && !tree.nodes[node].removed;
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f RowOf(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// @p v turned by @p m, its translation left out.
Vector3f Turned(const Matrix44f& m, const Vector3f& v) {
    return transform_point(v, m) - OriginOf(m);
}

f32 MeanScale(const Matrix44f& m) {
    return (RowOf(m, 0).length() + RowOf(m, 1).length() + RowOf(m, 2).length()) / 3.0f;
}

constexpr f32 kNone = -1.0f;

/// The nearest t >= 0 at which @p ray is inside the ball, or `kNone`.
f32 RaySphere(const PhysicsRay& ray, const Vector3f& centre, f32 radius) {
    const Vector3f oc = ray.origin - centre;
    const f32 b = oc.dot(ray.direction);
    const f32 c = oc.dot(oc) - radius * radius;
    const f32 disc = b * b - c;
    if (disc < 0.0f)
        return kNone;
    const f32 root = std::sqrt(disc);
    if (-b + root < 0.0f)
        return kNone;
    return std::max(-b - root, 0.0f);
}

/// The same for the capsule from @p a to @p b: its tube, then its two caps.
f32 RayCapsule(const PhysicsRay& ray, const Vector3f& a, const Vector3f& b, f32 radius) {
    f32 best = kNone;
    const auto keep = [&best](f32 t) {
        if (t >= 0.0f && (best < 0.0f || t < best))
            best = t;
    };
    keep(RaySphere(ray, a, radius));
    keep(RaySphere(ray, b, radius));
    const Vector3f ba = b - a, oa = ray.origin - a;
    const f32 baba = ba.dot(ba);
    if (baba < 1e-12f)
        return best;
    const f32 bard = ba.dot(ray.direction), baoa = ba.dot(oa), rdoa = ray.direction.dot(oa), oaoa = oa.dot(oa);
    const f32 qa = baba - bard * bard;
    const f32 qb = baba * rdoa - baoa * bard;
    const f32 qc = baba * oaoa - baoa * baoa - radius * radius * baba;
    if (qa < 1e-12f * baba)
        return best; // along the axis: the caps answer it
    const f32 h = qb * qb - qa * qc;
    if (h < 0.0f)
        return best;
    const f32 root = std::sqrt(h);
    const f32 t0 = (-qb - root) / qa, t1 = (-qb + root) / qa;
    if (t1 < 0.0f)
        return best;
    // Inside the tube's radius already, the entry is where the ray is now.
    const f32 t = std::max(t0, 0.0f);
    const f32 y = baoa + t * bard;
    if (y > 0.0f && y < baba)
        keep(t);
    return best;
}

/// The entry t of @p ray into the intersection of slabs @p lo..@p hi in the
/// frame @p toLocal, or `kNone`. The local direction is not made unit, so t
/// stays the model's distance.
f32 RayBox(const PhysicsRay& ray, const Matrix44f& toLocal, const Vector3f& half) {
    const Vector3f o = transform_point(ray.origin, toLocal), d = Turned(toLocal, ray.direction);
    f32 lo = 0.0f, hi = 1e30f;
    const std::array<f32, 3> os{o.x, o.y, o.z}, ds{d.x, d.y, d.z}, hs{half.x, half.y, half.z};
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(ds[axis]) < 1e-12f) {
            if (std::abs(os[axis]) > hs[axis])
                return kNone;
            continue;
        }
        f32 t1 = (-hs[axis] - os[axis]) / ds[axis], t2 = (hs[axis] - os[axis]) / ds[axis];
        if (t1 > t2)
            std::swap(t1, t2);
        lo = std::max(lo, t1);
        hi = std::min(hi, t2);
        if (hi < lo)
            return kNone;
    }
    return lo;
}

/// The cylinder of @p radius about local +Z, @p half either way of its middle.
f32 RayCylinder(const PhysicsRay& ray, const Matrix44f& toLocal, f32 radius, f32 half) {
    const Vector3f o = transform_point(ray.origin, toLocal), d = Turned(toLocal, ray.direction);
    f32 lo = 0.0f, hi = 1e30f;
    // The tube, as an interval of t.
    const f32 a = d.x * d.x + d.y * d.y, b = o.x * d.x + o.y * d.y, c = o.x * o.x + o.y * o.y - radius * radius;
    if (a < 1e-12f) {
        if (c > 0.0f)
            return kNone;
    } else {
        const f32 disc = b * b - a * c;
        if (disc < 0.0f)
            return kNone;
        const f32 root = std::sqrt(disc);
        lo = std::max(lo, (-b - root) / a);
        hi = std::min(hi, (-b + root) / a);
    }
    // The two caps' slab.
    if (std::abs(d.z) < 1e-12f) {
        if (std::abs(o.z) > half)
            return kNone;
    } else {
        f32 t1 = (-half - o.z) / d.z, t2 = (half - o.z) / d.z;
        if (t1 > t2)
            std::swap(t1, t2);
        lo = std::max(lo, t1);
        hi = std::min(hi, t2);
    }
    return hi < lo ? kNone : lo;
}

/// The convex hull of @p points (local), by its planes (§5.2).
f32 RayHull(const PhysicsRay& ray, const Matrix44f& toLocal, std::span<const Vector3f> points) {
    std::vector<std::array<u32, 3>> triangles;
    if (!m3::HullTriangles(points, triangles))
        return kNone;
    const Vector3f o = transform_point(ray.origin, toLocal), d = Turned(toLocal, ray.direction);
    f32 lo = 0.0f, hi = 1e30f;
    for (const std::array<u32, 3>& t : triangles) {
        const Vector3f p = points[t[0]];
        const Vector3f n = cross(points[t[1]] - p, points[t[2]] - p);
        const f32 outside = n.dot(o - p), toward = n.dot(d);
        if (std::abs(toward) < 1e-20f) {
            if (outside > 0.0f)
                return kNone;
            continue;
        }
        const f32 at = -outside / toward;
        if (toward < 0.0f)
            lo = std::max(lo, at);
        else
            hi = std::min(hi, at);
        if (hi < lo)
            return kNone;
    }
    return lo;
}

/// Möller and Trumbore's, either side facing.
f32 RayTriangle(const Vector3f& o, const Vector3f& d, const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    const Vector3f e1 = b - a, e2 = c - a;
    const Vector3f p = cross(d, e2);
    const f32 det = e1.dot(p);
    if (std::abs(det) < 1e-20f)
        return kNone;
    const f32 inv = 1.0f / det;
    const Vector3f s = o - a;
    const f32 u = s.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
        return kNone;
    const Vector3f q = cross(s, e1);
    const f32 v = d.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f)
        return kNone;
    const f32 t = e2.dot(q) * inv;
    return t >= 0.0f ? t : kNone;
}

/// Where @p ray first meets @p shape on a node at @p node, or `kNone`.
f32 RayShape(const PhysicsRay& ray, const wem::PhysicsShape& shape, const Matrix44f& node) {
    const Matrix44f frame = shape.transform * node;
    const Vector3f nodeScale{RowOf(node, 0).length(), RowOf(node, 1).length(), RowOf(node, 2).length()};
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Sphere:
        return RaySphere(ray, OriginOf(frame), shape.radius * RoundShapeScale(shape, nodeScale));
    case wem::PhysicsShapeKind::Capsule: {
        const auto [a, b] = wem::CapsuleEnds(shape);
        return RayCapsule(ray, transform_point(a, node), transform_point(b, node),
                          shape.radius * RoundShapeScale(shape, nodeScale));
    }
    case wem::PhysicsShapeKind::Box:
        return RayBox(ray, Matrix44f::inverse(frame), shape.halfExtents);
    case wem::PhysicsShapeKind::Cylinder:
        return RayCylinder(ray, Matrix44f::inverse(frame), shape.radius, shape.length * 0.5f);
    case wem::PhysicsShapeKind::ConvexHull:
        return RayHull(ray, Matrix44f::inverse(frame), shape.points);
    case wem::PhysicsShapeKind::TriangleMesh: {
        const Matrix44f toLocal = Matrix44f::inverse(frame);
        const Vector3f o = transform_point(ray.origin, toLocal), d = Turned(toLocal, ray.direction);
        f32 best = kNone;
        for (usize t = 0; t + 2 < shape.triangles.size(); t += 3) {
            const u32 i = shape.triangles[t], j = shape.triangles[t + 1], k = shape.triangles[t + 2];
            if (i >= shape.vertices.size() || j >= shape.vertices.size() || k >= shape.vertices.size())
                continue;
            const f32 at = RayTriangle(o, d, shape.vertices[i], shape.vertices[j], shape.vertices[k]);
            if (at >= 0.0f && (best < 0.0f || at < best))
                best = at;
        }
        return best;
    }
    default:
        return kNone;
    }
}

/// A cloth collider: a capsule along its +Z, or a square facing +Z.
f32 RayCollider(const PhysicsRay& ray, const wem::ClothCollider& collider, const Matrix44f& node) {
    const Matrix44f frame = collider.transform * node;
    if (collider.kind == wem::ClothColliderKind::Capsule) {
        const f32 half = collider.length * 0.5f;
        return RayCapsule(ray, transform_point(Vector3f{0, 0, -half}, frame), transform_point(Vector3f{0, 0, half}, frame),
                          collider.radius * MeanScale(frame));
    }
    const Vector3f centre = OriginOf(frame), normal = RowOf(frame, 2).normalized();
    const f32 toward = normal.dot(ray.direction);
    if (std::abs(toward) < 1e-12f)
        return kNone;
    const f32 t = normal.dot(centre - ray.origin) / toward;
    if (t < 0.0f)
        return kNone;
    const Vector3f at = ray.origin + ray.direction * t - centre;
    const bool inside = std::abs(at.dot(RowOf(frame, 0).normalized())) <= collider.radius &&
                        std::abs(at.dot(RowOf(frame, 1).normalized())) <= collider.radius;
    return inside ? t : kNone;
}

/// A cloth's cage, face by face, fanned into triangles.
f32 RayCage(const PhysicsRay& ray, const wem::Model& model, const wem::Cloth& cloth) {
    if (cloth.cage.mesh >= model.meshes.size())
        return kNone;
    const wem::Mesh& mesh = model.meshes[cloth.cage.mesh];
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::FaceSet& faces = mesh.faceSet();
    const std::span<const u32> sections = mesh.faceSections();
    f32 best = kNone;
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f) {
        if (f >= sections.size() || sections[f] != cloth.cage.section)
            continue;
        const u32 first = faces.cornerVertex[corner];
        for (u32 k = 1; k + 1 < faces.faceValence[f]; ++k) {
            const u32 b = faces.cornerVertex[corner + k], c = faces.cornerVertex[corner + k + 1];
            if (first >= positions.size() || b >= positions.size() || c >= positions.size())
                continue;
            const f32 t = RayTriangle(ray.origin, ray.direction, positions[first], positions[b], positions[c]);
            if (t >= 0.0f && (best < 0.0f || t < best))
                best = t;
        }
    }
    return best;
}

/// The bodies and joints hanging from body @p from through joints, depth
/// first in joint order, into @p out.
void HangingFrom(const wem::PhysicsSet& physics, u32 from, std::vector<PhysicsPick>& out, std::set<u32>& seen) {
    for (const wem::PhysicsJoint& joint : physics.joints) {
        if (joint.bodyA != from || physics.body(joint.bodyB) == nullptr || !seen.insert(joint.bodyB).second)
            continue;
        out.push_back({Kind::Joint, joint.id});
        out.push_back({Kind::Body, joint.bodyB});
        HangingFrom(physics, joint.bodyB, out, seen);
    }
}

/// The joint holding @p body, the first in the list; 0 for none.
u32 FirstJointAbove(const wem::PhysicsSet& physics, u32 body) {
    for (const wem::PhysicsJoint& joint : physics.joints)
        if (joint.bodyB == body)
            return joint.id;
    return 0;
}

} // namespace

bool Apply(PhysicsSelection& selection, SelectCombine combine, std::span<const PhysicsPick> picks) {
    switch (combine) {
    case SelectCombine::Replace:
        selection.Clear();
        for (const PhysicsPick& pick : picks)
            selection.Add(pick);
        return !picks.empty();
    case SelectCombine::Add:
        for (const PhysicsPick& pick : picks)
            selection.Add(pick);
        return !picks.empty();
    case SelectCombine::Toggle: {
        const bool all = !picks.empty() && std::all_of(picks.begin(), picks.end(), [&](const PhysicsPick& pick) {
                             return selection.Contains(pick);
                         });
        if (all) {
            for (const PhysicsPick& pick : picks)
                selection.Remove(pick);
            return false;
        }
        for (const PhysicsPick& pick : picks)
            selection.Add(pick);
        return !picks.empty();
    }
    case SelectCombine::Remove:
        for (const PhysicsPick& pick : picks)
            selection.Remove(pick);
        return false;
    }
    return false;
}

// ---- Resolve ------------------------------------------------------------------

std::vector<u32> JointsAbove(const wem::PhysicsSet& physics, u32 body) {
    std::vector<u32> out;
    for (const wem::PhysicsJoint& joint : physics.joints)
        if (joint.bodyB == body)
            out.push_back(joint.id);
    return out;
}

PhysicsResolved Resolve(const wem::Model& model, const PhysicsSelection& selection, PhysicsNeed need) {
    const wem::PhysicsSet& physics = model.physics;
    PhysicsResolved out;
    out.of = static_cast<u32>(selection.items.size());
    for (const PhysicsPick& pick : selection.items) {
        bool gave = false;
        const auto give = [&](u32 id) {
            gave = true;
            if (std::find(out.ids.begin(), out.ids.end(), id) == out.ids.end())
                out.ids.push_back(id);
        };
        switch (pick.kind) {
        case Kind::Bone: {
            if (!LiveNode(model.nodes, pick.id))
                break;
            if (need == PhysicsNeed::Bones) {
                give(pick.id);
                break;
            }
            for (const wem::PhysicsBody& body : physics.bodies) {
                if (body.node != pick.id)
                    continue;
                if (need == PhysicsNeed::Bodies || need == PhysicsNeed::Records ||
                    (need == PhysicsNeed::BodiesInTreeOrder && !gave))
                    give(body.id);
                if (need == PhysicsNeed::Joints || need == PhysicsNeed::Records)
                    for (const u32 joint : JointsAbove(physics, body.id))
                        give(joint);
            }
            break;
        }
        case Kind::Body: {
            const wem::PhysicsBody* body = physics.body(pick.id);
            if (body == nullptr)
                break;
            if (need == PhysicsNeed::Bones) {
                if (LiveNode(model.nodes, body->node))
                    give(body->node);
            } else if (need == PhysicsNeed::Joints) {
                for (const u32 joint : JointsAbove(physics, body->id))
                    give(joint);
            } else {
                give(body->id);
            }
            break;
        }
        case Kind::Joint: {
            const wem::PhysicsJoint* joint = physics.joint(pick.id);
            if (joint == nullptr)
                break;
            if (need == PhysicsNeed::Bones) {
                const wem::PhysicsBody* held = physics.body(joint->bodyB);
                if (held != nullptr && LiveNode(model.nodes, held->node))
                    give(held->node);
            } else if (need == PhysicsNeed::BodiesInTreeOrder) {
                for (const u32 id : {joint->bodyA, joint->bodyB})
                    if (physics.body(id) != nullptr)
                        give(id);
            } else if (need != PhysicsNeed::Bodies) {
                give(joint->id);
            }
            break;
        }
        case Kind::Rig: {
            const wem::PhysicsRig* rig = physics.rig(pick.id);
            if (rig == nullptr)
                break;
            if (need == PhysicsNeed::Bodies || need == PhysicsNeed::BodiesInTreeOrder) {
                for (const u32 id : rig->bodies)
                    if (physics.body(id) != nullptr)
                        give(id);
            } else if (need == PhysicsNeed::Records) {
                give(rig->id);
            }
            break;
        }
        case Kind::Collider:
            if (need == PhysicsNeed::Records && physics.collider(pick.id) != nullptr)
                give(pick.id);
            break;
        case Kind::Cloth:
            if (need == PhysicsNeed::Records && physics.cloth(pick.id) != nullptr)
                give(pick.id);
            break;
        // A field is a node, which no need names: its verbs read it directly.
        case Kind::Force:
            break;
        }
        out.applied += gave ? 1 : 0;
    }
    if (need == PhysicsNeed::BodiesInTreeOrder)
        std::stable_sort(out.ids.begin(), out.ids.end(), [&](u32 a, u32 b) {
            return fit::DepthOf(model.nodes, physics.body(a)->node) < fit::DepthOf(model.nodes, physics.body(b)->node);
        });
    return out;
}

std::optional<PhysicsPick> PickOfRecord(const wem::PhysicsSet& physics, u32 id) {
    if (physics.body(id) != nullptr)
        return PhysicsPick{Kind::Body, id};
    if (physics.joint(id) != nullptr)
        return PhysicsPick{Kind::Joint, id};
    if (physics.rig(id) != nullptr)
        return PhysicsPick{Kind::Rig, id};
    if (physics.collider(id) != nullptr)
        return PhysicsPick{Kind::Collider, id};
    if (physics.cloth(id) != nullptr)
        return PhysicsPick{Kind::Cloth, id};
    return std::nullopt;
}

std::vector<PhysicsPick> PicksOfRecords(const wem::PhysicsSet& physics, std::span<const u32> ids) {
    std::vector<PhysicsPick> out;
    for (const u32 id : ids)
        if (const std::optional<PhysicsPick> pick = PickOfRecord(physics, id))
            out.push_back(*pick);
    return out;
}

std::vector<PhysicsPick> PicksOfMade(const wem::PhysicsSet& physics, std::span<const u32> made,
                                     PhysicsPick::Kind kind) {
    std::vector<PhysicsPick> all = PicksOfRecords(physics, made);
    std::vector<PhysicsPick> of;
    for (const PhysicsPick& pick : all)
        if (pick.kind == kind)
            of.push_back(pick);
    return of.empty() ? all : of;
}

bool Exists(const wem::Model& model, const PhysicsPick& pick) {
    if (pick.kind == Kind::Bone)
        return LiveNode(model.nodes, pick.id);
    if (pick.kind == Kind::Force)
        return ForceFieldOf(model, pick.id) != nullptr;
    const std::optional<PhysicsPick> found = PickOfRecord(model.physics, pick.id);
    return found && found->kind == pick.kind;
}

std::vector<PhysicsPick> AllPicks(const wem::Model& model, u8 filter) {
    std::vector<PhysicsPick> out;
    const wem::PhysicsSet& physics = model.physics;
    const bool everything = (filter & kPickEverything) == kPickEverything;
    if ((filter & kPickBones) != 0 && !everything)
        for (u32 node = 0; node < model.nodes.size(); ++node)
            if (LiveNode(model.nodes, node) && model.nodes.nodes[node].kind == wem::NodeKind::Bone)
                out.push_back({Kind::Bone, node});
    if ((filter & kPickBodies) != 0)
        for (const wem::PhysicsBody& body : physics.bodies)
            out.push_back({Kind::Body, body.id});
    if ((filter & kPickJoints) != 0)
        for (const wem::PhysicsJoint& joint : physics.joints)
            out.push_back({Kind::Joint, joint.id});
    if (everything) {
        for (const wem::ClothCollider& collider : physics.colliders)
            out.push_back({Kind::Collider, collider.id});
        for (const wem::Cloth& cloth : physics.cloths)
            out.push_back({Kind::Cloth, cloth.id});
        for (const u32 field : ForceFieldsOf(model))
            out.push_back({Kind::Force, field});
    }
    return out;
}

// ---- Picking --------------------------------------------------------------------

std::vector<PhysicsHit> HitsAlong(const wem::Model& model, std::span<const Matrix44f> frames, const PhysicsRay& ray,
                                  u8 filter, std::span<const u32> hidden) {
    std::vector<PhysicsHit> hits;
    const auto shown = [&](u32 id) { return std::find(hidden.begin(), hidden.end(), id) == hidden.end(); };
    const auto frameOf = [&](u32 node) { return node < frames.size() ? frames[node] : Matrix44f::identity(); };
    if (Passes(filter, Kind::Body)) {
        for (const wem::PhysicsBody& body : model.physics.bodies) {
            if (!shown(body.id) || body.node >= frames.size())
                continue;
            PhysicsHit hit{{Kind::Body, body.id}, 0, kNone};
            for (u32 s = 0; s < body.shapes.size(); ++s) {
                const f32 t = RayShape(ray, body.shapes[s], frames[body.node]);
                if (t >= 0.0f && (hit.t < 0.0f || t < hit.t)) {
                    hit.t = t;
                    hit.shape = s;
                }
            }
            if (hit.t >= 0.0f)
                hits.push_back(hit);
        }
    }
    if (Passes(filter, Kind::Collider)) {
        for (const wem::ClothCollider& collider : model.physics.colliders) {
            if (!shown(collider.id))
                continue;
            const f32 t = RayCollider(ray, collider, frameOf(collider.node));
            if (t >= 0.0f)
                hits.push_back({{Kind::Collider, collider.id}, 0, t});
        }
        for (const wem::Cloth& cloth : model.physics.cloths) {
            if (!shown(cloth.id))
                continue;
            const f32 t = RayCage(ray, model, cloth);
            if (t >= 0.0f)
                hits.push_back({{Kind::Cloth, cloth.id}, 0, t});
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const PhysicsHit& a, const PhysicsHit& b) { return a.t < b.t; });
    return hits;
}

std::vector<PhysicsPick> ChainOf(const wem::Model& model, const PhysicsPick& pick) {
    const wem::PhysicsSet& physics = model.physics;
    std::vector<PhysicsPick> out;
    std::set<u32> seen;
    switch (pick.kind) {
    case Kind::Body:
        if (physics.body(pick.id) == nullptr)
            return out;
        out.push_back(pick);
        seen.insert(pick.id);
        HangingFrom(physics, pick.id, out, seen);
        return out;
    case Kind::Joint: {
        const wem::PhysicsJoint* joint = physics.joint(pick.id);
        if (joint == nullptr)
            return out;
        out.push_back(pick);
        if (physics.body(joint->bodyB) != nullptr) {
            out.push_back({Kind::Body, joint->bodyB});
            seen.insert(joint->bodyB);
            HangingFrom(physics, joint->bodyB, out, seen);
        }
        return out;
    }
    case Kind::Bone: {
        const wem::NodeTree& tree = model.nodes;
        if (!LiveNode(tree, pick.id))
            return out;
        out.push_back(pick);
        const fit::Figure figure(model);
        u32 at = pick.id;
        for (u32 guard = 0; guard <= tree.size(); ++guard) {
            u32 next = figure.figure[at] != 0 ? figure.ChainChild(at) : wem::kInvalidNode;
            if (next == wem::kInvalidNode) {
                // No figure below: the bones below while each has one child.
                u32 only = wem::kInvalidNode, count = 0;
                for (u32 child = 0; child < tree.size(); ++child)
                    if (LiveNode(tree, child) && tree.nodes[child].parent == at) {
                        only = child;
                        ++count;
                    }
                next = count == 1 ? only : wem::kInvalidNode;
            }
            if (next == wem::kInvalidNode || !seen.insert(next).second)
                break;
            out.push_back({Kind::Bone, next});
            at = next;
        }
        return out;
    }
    default:
        if (Exists(model, pick))
            out.push_back(pick);
        return out;
    }
}

std::optional<PhysicsPick> WalkOf(const wem::Model& model, const PhysicsSelection& selection, PhysicsWalk walk) {
    const PhysicsPick* from = selection.Primary();
    if (from == nullptr)
        return std::nullopt;
    const wem::PhysicsSet& physics = model.physics;
    // Among @p row, the one before or after @p id.
    const auto beside = [&](const std::vector<u32>& row, u32 id, Kind kind) -> std::optional<PhysicsPick> {
        const auto at = std::find(row.begin(), row.end(), id);
        if (at == row.end())
            return std::nullopt;
        if (walk == PhysicsWalk::Previous)
            return at == row.begin() ? std::nullopt : std::optional<PhysicsPick>(PhysicsPick{kind, *(at - 1)});
        return at + 1 == row.end() ? std::nullopt : std::optional<PhysicsPick>(PhysicsPick{kind, *(at + 1)});
    };
    switch (from->kind) {
    case Kind::Bone: {
        const wem::NodeTree& tree = model.nodes;
        if (!LiveNode(tree, from->id))
            return std::nullopt;
        const u32 parent = tree.nodes[from->id].parent;
        if (walk == PhysicsWalk::Parent)
            return LiveNode(tree, parent) ? std::optional<PhysicsPick>(PhysicsPick{Kind::Bone, parent}) : std::nullopt;
        std::vector<u32> row;
        const u32 over = walk == PhysicsWalk::Child ? from->id : parent;
        for (u32 node = 0; node < tree.size(); ++node)
            if (LiveNode(tree, node) && tree.nodes[node].parent == over)
                row.push_back(node);
        if (walk == PhysicsWalk::Child)
            return row.empty() ? std::nullopt : std::optional<PhysicsPick>(PhysicsPick{Kind::Bone, row.front()});
        return beside(row, from->id, Kind::Bone);
    }
    case Kind::Body: {
        const u32 above = FirstJointAbove(physics, from->id);
        const wem::PhysicsJoint* joint = physics.joint(above);
        if (walk == PhysicsWalk::Parent)
            return joint ? std::optional<PhysicsPick>(PhysicsPick{Kind::Body, joint->bodyA}) : std::nullopt;
        std::vector<u32> row;
        const u32 holder = walk == PhysicsWalk::Child ? from->id : (joint ? joint->bodyA : 0u);
        for (const wem::PhysicsJoint& j : physics.joints)
            if (holder != 0 && j.bodyA == holder && physics.body(j.bodyB) != nullptr &&
                std::find(row.begin(), row.end(), j.bodyB) == row.end())
                row.push_back(j.bodyB);
        if (walk == PhysicsWalk::Child)
            return row.empty() ? std::nullopt : std::optional<PhysicsPick>(PhysicsPick{Kind::Body, row.front()});
        return beside(row, from->id, Kind::Body);
    }
    case Kind::Joint: {
        const wem::PhysicsJoint* joint = physics.joint(from->id);
        if (joint == nullptr)
            return std::nullopt;
        if (walk == PhysicsWalk::Parent) {
            const u32 up = FirstJointAbove(physics, joint->bodyA);
            return up != 0 ? std::optional<PhysicsPick>(PhysicsPick{Kind::Joint, up}) : std::nullopt;
        }
        std::vector<u32> row;
        const u32 holder = walk == PhysicsWalk::Child ? joint->bodyB : joint->bodyA;
        for (const wem::PhysicsJoint& j : physics.joints)
            if (j.bodyA == holder)
                row.push_back(j.id);
        if (walk == PhysicsWalk::Child)
            return row.empty() ? std::nullopt : std::optional<PhysicsPick>(PhysicsPick{Kind::Joint, row.front()});
        return beside(row, from->id, Kind::Joint);
    }
    default:
        return std::nullopt;
    }
}

std::vector<u32> IsolateKeeps(const wem::Model& model, const PhysicsSelection& selection) {
    std::vector<u32> keep = Resolve(model, selection, PhysicsNeed::Records).ids;
    const auto add = [&](u32 id) {
        if (std::find(keep.begin(), keep.end(), id) == keep.end())
            keep.push_back(id);
    };
    for (const PhysicsPick& pick : selection.items) {
        const wem::PhysicsJoint* joint = pick.kind == Kind::Joint ? model.physics.joint(pick.id) : nullptr;
        if (joint == nullptr)
            continue;
        for (const u32 body : {joint->bodyA, joint->bodyB})
            for (const PhysicsPick& hung : ChainOf(model, {Kind::Body, body}))
                add(hung.id);
    }
    return keep;
}

} // namespace whiteout::flakes::edit

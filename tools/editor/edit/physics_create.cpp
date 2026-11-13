#include "edit/physics_create.h"

#include "edit/edit_units.h"
#include "edit/physics_fit.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/fit.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

namespace whiteout::flakes::edit {

using namespace fit;

namespace {

namespace geom = wem::geom;

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// @p bone's skin and where it points, shared out as *Add body* shares it:
/// the bone and every bodied bone take theirs.
struct Cloud {
    std::vector<Vector3f> points;
    std::optional<Vector3f> toward;
};

Cloud CloudOf(const wem::Model& model, const Figure& figure, u32 bone) {
    const u32 one[1] = {bone};
    const std::vector<std::vector<Vector3f>> clouds =
        CloudsOf(figure, OwnersOf(model.nodes, Bodied(model, one)).link);
    return {clouds[bone], figure.Toward(bone)};
}

/// The first body on @p node, writable.
wem::PhysicsBody* FirstBodyOn(wem::PhysicsSet& physics, u32 node) {
    const wem::PhysicsBody* found = physics.firstBodyOn(node);
    return found ? physics.body(found->id) : nullptr;
}

bool Above(const wem::NodeTree& tree, u32 high, u32 low) {
    for (u32 at = low < tree.size() ? tree.nodes[low].parent : wem::kInvalidNode, guard = 0;
         at < tree.size() && guard <= tree.size(); at = tree.nodes[at].parent, ++guard)
        if (at == high)
            return true;
    return false;
}

/// @p joint shaped as the form says, @p held hanging from @p holder: the
/// form's kind (else the role's), at its pivot, with its range and collision.
void ShapeAs(wem::PhysicsJoint& joint, const wem::Model& model, const Figure& figure, const wem::PhysicsBody& holder,
             const wem::PhysicsBody& held, const PhysicsCreateForm& form) {
    const wem::JointKind kind = form.jointKind ? *form.jointKind : KindFor(figure.Role(held.node));
    const Vector3f at = form.pivot == JoinPivot::Parent    ? PivotOf(model.nodes, holder.node)
                        : form.pivot == JoinPivot::Contact ? ContactPoint(model, holder, held)
                                                           : PivotOf(model.nodes, held.node);
    ShapeJoint(joint, figure, holder, held, kind, at);
    ApplyRange(joint, figure, holder, held, form.range);
    joint.collideConnected = form.collide;
}

/// A new joint hanging @p held from @p holder, shaped as the form says.
u32 Join(wem::Model& owner, const Figure& figure, u32 holder, u32 held, const PhysicsCreateForm& form,
         std::vector<u32>* made) {
    // Copies: pushing a joint may move nothing, but the bodies are read after.
    const wem::PhysicsBody a = *owner.physics.body(holder);
    const wem::PhysicsBody b = *owner.physics.body(held);
    wem::PhysicsJoint joint;
    joint.id = owner.physics.allocateId();
    joint.bodyA = a.id;
    joint.bodyB = b.id;
    ShapeAs(joint, owner, figure, a, b, form);
    owner.physics.joints.push_back(joint);
    if (made)
        made->push_back(joint.id);
    // The pair in one ragdoll: the one either is in, else the On-death one,
    // else a new one.
    wem::PhysicsSet& physics = owner.physics;
    const auto rigOf = [&](u32 body) -> wem::PhysicsRig* {
        for (wem::PhysicsRig& rig : physics.rigs)
            if (std::find(rig.bodies.begin(), rig.bodies.end(), body) != rig.bodies.end())
                return &rig;
        return nullptr;
    };
    wem::PhysicsRig* rig = rigOf(a.id);
    if (rig == nullptr)
        rig = rigOf(b.id);
    if (rig == nullptr)
        for (wem::PhysicsRig& each : physics.rigs)
            if (each.start == wem::RigStart::OnDeath) {
                rig = &each;
                break;
            }
    if (rig == nullptr) {
        wem::PhysicsRig fresh;
        fresh.id = physics.allocateId();
        fresh.name = form.rigName;
        fresh.start = wem::RigStart::OnDeath;
        physics.rigs.push_back(std::move(fresh));
        rig = &physics.rigs.back();
        if (made)
            made->push_back(rig->id);
    }
    for (const u32 body : {a.id, b.id})
        if (rigOf(body) == nullptr)
            rig->bodies.push_back(body);
    return joint.id;
}

/// @p shape on @p bone: a shape of the bone's body when it has one and
/// @p separate is off, else a body of its own with the form's material and
/// state, joined to the body above when the form says so. The body's id.
u32 PlaceShape(wem::Model& owner, const Figure& figure, u32 bone, wem::PhysicsShape shape,
               const PhysicsCreateForm& form, bool separate, std::vector<u32>* made) {
    if (!separate)
        if (wem::PhysicsBody* body = FirstBodyOn(owner.physics, bone)) {
            // A compound body stays one material.
            if (!body->shapes.empty())
                shape.material = body->shapes.front().material;
            body->shapes.push_back(std::move(shape));
            return body->id;
        }
    wem::PhysicsBody body = NewBody(owner.physics, bone, std::move(shape));
    ApplyPreset(body, form.material);
    SetBodyState(body, form.state);
    owner.physics.bodies.push_back(body);
    if (made)
        made->push_back(body.id);
    if (form.join)
        if (const wem::PhysicsBody* parent = AncestorBody(owner, bone))
            Join(owner, figure, parent->id, body.id, form, made);
    return body.id;
}

/// A fitted @p kind body of its own on @p bone, not joined: what a bone with
/// no body is given before something joins it.
u32 FittedBody(wem::Model& owner, const Figure& figure, u32 bone, wem::PhysicsShapeKind kind,
               const PhysicsCreateForm& form, std::vector<u32>* made) {
    const Cloud cloud = CloudOf(owner, figure, bone);
    FitParams params;
    params.hullPoints = form.hullPoints;
    PhysicsCreateForm alone = form;
    alone.join = false;
    return PlaceShape(owner, figure, bone, FitShape(kind, owner.nodes, bone, cloud.points, cloud.toward, params),
                      alone, true, made);
}

/// The body a pick names, a bone's fitted when it has none.
u32 BodyFor(wem::Model& owner, const Figure& figure, const PhysicsPick& pick, const PhysicsCreateForm& form,
            std::vector<u32>* made) {
    if (pick.kind == PhysicsPick::Kind::Body)
        return owner.physics.body(pick.id) ? pick.id : 0u;
    if (pick.kind != PhysicsPick::Kind::Bone || !Live(owner.nodes, pick.id))
        return 0;
    if (const wem::PhysicsBody* body = owner.physics.firstBodyOn(pick.id))
        return body->id;
    if (!form.fitBare)
        return 0;
    return FittedBody(owner, figure, pick.id, wem::PhysicsShapeKind::Capsule, form, made);
}

/// The joint already between @p a and @p b, writable.
wem::PhysicsJoint* JointBetween(wem::PhysicsSet& physics, u32 a, u32 b) {
    for (wem::PhysicsJoint& joint : physics.joints)
        if ((joint.bodyA == a && joint.bodyB == b) || (joint.bodyA == b && joint.bodyB == a))
            return &joint;
    return nullptr;
}

/// A pair already joined takes the kind asked for, where it stands (§7.4).
void Retype(wem::Model& owner, const Figure& figure, wem::PhysicsJoint& joint, const PhysicsCreateForm& form) {
    const wem::PhysicsBody* a = owner.physics.body(joint.bodyA);
    const wem::PhysicsBody* b = owner.physics.body(joint.bodyB);
    if (a == nullptr || b == nullptr)
        return;
    const wem::JointKind kind = form.jointKind ? *form.jointKind : KindFor(figure.Role(b->node));
    if (kind != joint.kind)
        ShapeJoint(joint, figure, *a, *b, kind, JointOrigin(owner, joint));
}


/// Two model axes square to @p n, right-handed with it: a drag plane's own.
std::pair<Vector3f, Vector3f> PlaneAxes(const Vector3f& n) {
    const Vector3f z = n.length() > 1e-6f ? n.normalized() : Vector3f{0, 0, 1};
    const Vector3f helper = std::abs(z.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f u = std::abs(z.x) > 0.99f   ? Vector3f{0, 1, 0}
                       : std::abs(z.y) > 0.99f ? Vector3f{0, 0, 1}
                       : std::abs(z.z) > 0.99f ? Vector3f{1, 0, 0}
                                               : cross(helper, z).normalized();
    return {u, cross(z, u)};
}

Matrix44f FrameOfRows(const Vector3f& origin, const Vector3f& x, const Vector3f& y, const Vector3f& z) {
    Matrix44f frame = Matrix44f::identity();
    const std::array<Vector3f, 4> rows{x, y, z, origin};
    for (int r = 0; r < 4; ++r) {
        frame.data[r][0] = rows[r].x;
        frame.data[r][1] = rows[r].y;
        frame.data[r][2] = rows[r].z;
    }
    return frame;
}

/// The rig a body is in, when any.
wem::PhysicsRig* RigOf(wem::PhysicsSet& physics, u32 body) {
    for (wem::PhysicsRig& rig : physics.rigs)
        if (std::find(rig.bodies.begin(), rig.bodies.end(), body) != rig.bodies.end())
            return &rig;
    return nullptr;
}

} // namespace

std::span<const PhysicsStep> StepsOf(wem::PhysicsShapeKind kind) {
    static constexpr PhysicsStep kSphere[] = {PhysicsStep::Centre, PhysicsStep::Radius};
    static constexpr PhysicsStep kCapsule[] = {PhysicsStep::End, PhysicsStep::End, PhysicsStep::Radius};
    static constexpr PhysicsStep kBox[] = {PhysicsStep::Corner, PhysicsStep::Corner, PhysicsStep::Height};
    static constexpr PhysicsStep kCylinder[] = {PhysicsStep::Centre, PhysicsStep::Radius, PhysicsStep::Height};
    switch (kind) {
    case wem::PhysicsShapeKind::ConvexHull:
    case wem::PhysicsShapeKind::Sphere:
        return kSphere;
    case wem::PhysicsShapeKind::Capsule:
        return kCapsule;
    case wem::PhysicsShapeKind::Box:
        return kBox;
    case wem::PhysicsShapeKind::Cylinder:
        return kCylinder;
    default:
        return {};
    }
}

std::optional<wem::PhysicsShape> ShapeFromSteps(const wem::NodeTree& tree, u32 bone, wem::PhysicsShapeKind kind,
                                                const PhysicsSteps& steps, f32 unit) {
    const std::vector<Vector3f>& p = steps.points;
    if (StepsOf(kind).empty() || p.size() < StepsOf(kind).size())
        return std::nullopt;
    const Matrix44f toNode = wem::AffineInverse(NodeFrame(tree, bone));
    const Vector3f n = steps.normal.length() > 1e-6f ? steps.normal.normalized() : Vector3f{0, 0, 1};
    wem::PhysicsShape shape;
    shape.kind = kind;
    shape.material.friction = 0.6f;
    switch (kind) {
    case wem::PhysicsShapeKind::Sphere:
        shape.transform = FrameOfRows(p[0], {1, 0, 0}, {0, 1, 0}, {0, 0, 1}) * toNode;
        shape.radius = std::max((p[1] - p[0]).length(), 0.01f * unit);
        return shape;
    case wem::PhysicsShapeKind::Capsule: {
        // As thick as the third point stands off the axis.
        const auto [onAxis, atPointer] = Closest(p[0], p[1], p[2], p[2]);
        return CapsuleShape(tree, bone, Capsule{p[0], p[1], std::max((atPointer - onAxis).length(), 0.01f * unit)});
    }
    case wem::PhysicsShapeKind::Box: {
        const auto [u, v] = PlaneAxes(n);
        const Vector3f across = p[1] - p[0];
        const f32 height = (p[2] - p[1]).dot(n);
        const Vector3f middle = (p[0] + p[1]) * 0.5f + n * (height * 0.5f);
        shape.transform = FrameOfRows(middle, u, v, n) * toNode;
        shape.halfExtents = Vector3f{std::max(std::abs(across.dot(u)) * 0.5f, 0.01f * unit),
                                     std::max(std::abs(across.dot(v)) * 0.5f, 0.01f * unit),
                                     std::max(std::abs(height) * 0.5f, 0.01f * unit)};
        return shape;
    }
    case wem::PhysicsShapeKind::Cylinder: {
        const Vector3f out = p[1] - p[0];
        const f32 height = (p[2] - p[1]).dot(n);
        const Vector3f middle = p[0] + n * (height * 0.5f);
        shape.transform = FrameAlong(middle, height < 0.0f ? n * -1.0f : n) * toNode;
        shape.radius = std::max((out - n * out.dot(n)).length(), 0.01f * unit);
        shape.length = std::max(std::abs(height), 0.01f * unit);
        return shape;
    }
    case wem::PhysicsShapeKind::ConvexHull: {
        const std::optional<wem::PhysicsShape> box = ShapeFromSteps(tree, bone, wem::PhysicsShapeKind::Box, steps, unit);
        shape.transform = box->transform;
        const Vector3f h = box->halfExtents;
        for (const f32 x : {-h.x, h.x})
            for (const f32 y : {-h.y, h.y})
                for (const f32 z : {-h.z, h.z})
                    shape.points.push_back(Vector3f{x, y, z});
        return shape;
    }
    default:
        return std::nullopt;
    }
}

std::span<const PhysicsStep> StepsOf(ColliderShape shape) {
    static constexpr PhysicsStep kPlane[] = {PhysicsStep::Centre, PhysicsStep::End};
    switch (shape) {
    case ColliderShape::Capsule:
        return StepsOf(wem::PhysicsShapeKind::Capsule);
    case ColliderShape::Sphere:
        return StepsOf(wem::PhysicsShapeKind::Sphere);
    case ColliderShape::Plane:
        return kPlane;
    }
    return {};
}

const char* ColliderShapeKey(ColliderShape shape) {
    switch (shape) {
    case ColliderShape::Sphere:
        return "physics.shape.sphere";
    case ColliderShape::Plane:
        return "physics.collider.plane";
    default:
        return "physics.collider.capsule";
    }
}

std::optional<wem::ClothCollider> ColliderFromSteps(const wem::NodeTree& tree, u32 bone, ColliderShape shape,
                                                    const PhysicsSteps& steps, f32 unit) {
    const std::vector<Vector3f>& p = steps.points;
    if (p.size() < StepsOf(shape).size())
        return std::nullopt;
    if (shape == ColliderShape::Plane) {
        if ((p[1] - p[0]).length() < 1e-6f)
            return std::nullopt;
        wem::ClothCollider collider;
        collider.node = bone;
        collider.kind = wem::ClothColliderKind::Plane;
        collider.transform = FrameAlong(p[0], p[1] - p[0]) * wem::AffineInverse(NodeFrame(tree, bone));
        return collider;
    }
    // Drawn as the body's shape is, and stated as `PHCC` states one.
    const std::optional<wem::PhysicsShape> drawn = ShapeFromSteps(
        tree, bone, shape == ColliderShape::Capsule ? wem::PhysicsShapeKind::Capsule : wem::PhysicsShapeKind::Sphere,
        steps, unit);
    if (!drawn)
        return std::nullopt;
    wem::PhysicsBody body;
    body.node = bone;
    body.shapes = {*drawn};
    return wem::ColliderOfShape(body, 0);
}

PhysicsEdit AddCollider(wem::Document& document, u32 model, const wem::ClothCollider& collider,
                        std::vector<u32>* made) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::PhysicsSet& physics = document.models[model].physics;
    wem::ClothCollider added = collider;
    added.id = physics.allocateId();
    for (wem::Cloth& cloth : physics.cloths)
        cloth.colliders.push_back(added.id);
    for (wem::SoftBody& soft : physics.soft)
        soft.colliders.push_back(added.id);
    physics.colliders.push_back(added);
    if (made != nullptr)
        made->push_back(added.id);
    return FinishPhysics(document, model, std::move(before));
}

wem::PhysicsShape FittedShape(const wem::Model& model, u32 bone, wem::PhysicsShapeKind kind, u32 hullPoints) {
    const Figure figure(model);
    const Cloud cloud = CloudOf(model, figure, bone);
    FitParams params;
    params.hullPoints = hullPoints;
    return FitShape(kind, model.nodes, bone, cloud.points, cloud.toward, params);
}

PhysicsEdit AddBody(wem::Document& document, u32 model, u32 bone, wem::PhysicsShapeKind kind,
                    const PhysicsCreateForm& form, bool separate, std::vector<u32>* made) {
    if (model >= document.models.size() || !Live(document.models[model].nodes, bone))
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    wem::PhysicsShape shape = FittedShape(owner, bone, kind, form.hullPoints);
    const Figure figure(owner);
    PlaceShape(owner, figure, bone, std::move(shape), form, separate, made);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit BodyFromSteps(wem::Document& document, u32 model, u32 bone, wem::PhysicsShapeKind kind,
                          const PhysicsSteps& steps, const PhysicsCreateForm& form, bool separate,
                          std::vector<u32>* made) {
    if (model >= document.models.size() || !Live(document.models[model].nodes, bone))
        return {};
    std::optional<wem::PhysicsShape> shape =
        ShapeFromSteps(document.models[model].nodes, bone, kind, steps, EditSize(document, 1.0f));
    if (!shape)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    PlaceShape(owner, figure, bone, std::move(*shape), form, separate, made);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit BodyFromShape(wem::Document& document, u32 model, u32 bone, wem::PhysicsShape shape,
                          const PhysicsCreateForm& form, bool separate, std::vector<u32>* made) {
    if (model >= document.models.size() || !Live(document.models[model].nodes, bone))
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    PlaceShape(owner, figure, bone, std::move(shape), form, separate, made);
    return FinishPhysics(document, model, std::move(before));
}

f32 SkinShare(const wem::Model& model, const wem::PhysicsBody& body, u32* points) {
    if (points)
        *points = 0;
    if (body.node >= model.nodes.size())
        return 0.0f;
    const Figure figure(model);
    const Cloud cloud = CloudOf(model, figure, body.node);
    if (points)
        *points = static_cast<u32>(cloud.points.size());
    if (cloud.points.empty())
        return 0.0f;
    u32 inside = 0;
    for (const Vector3f& p : cloud.points)
        for (u32 s = 0; s < body.shapes.size(); ++s)
            if (ShapeContains(model, body, s, p)) {
                ++inside;
                break;
            }
    return static_cast<f32>(inside) / static_cast<f32>(cloud.points.size());
}

PhysicsEdit RemoveHullPoint(wem::Document& document, u32 model, u32 body, u32 shape, u32 point) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsBody* found = document.models[model].physics.body(body);
    if (found == nullptr || shape >= found->shapes.size() ||
        found->shapes[shape].kind != wem::PhysicsShapeKind::ConvexHull || found->shapes[shape].points.size() <= 4 ||
        point >= found->shapes[shape].points.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::PhysicsBody* writable = document.models[model].physics.body(body);
    std::vector<Vector3f>& points = writable->shapes[shape].points;
    points.erase(points.begin() + point);
    writable->locked = true;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit BodyFromMesh(wem::Document& document, u32 model, u32 bone, wem::PhysicsShapeKind kind,
                         std::span<const Vector3f> vertices, const PhysicsCreateForm& form, bool separate,
                         std::vector<u32>* made) {
    if (model >= document.models.size() || !Live(document.models[model].nodes, bone) || vertices.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    FitParams params;
    params.unit = EditSize(document, 1.0f);
    params.hullPoints = form.hullPoints;
    PlaceShape(owner, figure, bone, FitShape(kind, owner.nodes, bone, vertices, figure.Toward(bone), params), form,
               separate, made);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit AddBodiesAs(wem::Document& document, u32 model, std::span<const u32> bones, wem::PhysicsShapeKind kind,
                        const PhysicsCreateForm& form, std::vector<u32>* made) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    std::vector<u32> wanted;
    for (const u32 bone : bones)
        if (Live(owner.nodes, bone) && owner.physics.firstBodyOn(bone) == nullptr &&
            std::find(wanted.begin(), wanted.end(), bone) == wanted.end())
            wanted.push_back(bone);
    if (wanted.empty())
        return {};
    const Figure figure(owner);
    // Every new body takes its share of the skin at once, as *Add body* does,
    // so two neighbours do not each wrap the other's.
    const std::vector<std::vector<Vector3f>> clouds =
        CloudsOf(figure, OwnersOf(owner.nodes, Bodied(owner, wanted)).link);
    FitParams params;
    params.unit = EditSize(document, 1.0f);
    params.hullPoints = form.hullPoints;
    // Parents first, so each finds the body above it already made.
    for (const u32 bone : ParentsFirst(owner.nodes, wanted))
        PlaceShape(owner, figure, bone, FitShape(kind, owner.nodes, bone, clouds[bone], figure.Toward(bone), params),
                   form, true, made);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit AddMeshPoints(wem::Document& document, u32 model, u32 body, u32 shape,
                          std::span<const Vector3f> vertices, u32 hullPoints) {
    if (model >= document.models.size() || vertices.empty())
        return {};
    wem::Model& owner = document.models[model];
    const wem::PhysicsBody* found = owner.physics.body(body);
    if (found == nullptr || shape >= found->shapes.size() || !Live(owner.nodes, found->node))
        return {};
    const wem::PhysicsShape& old = found->shapes[shape];
    if (old.kind != wem::PhysicsShapeKind::ConvexHull && old.kind != wem::PhysicsShapeKind::TriangleMesh)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    // Every point in model space, the old and the new, and the shape made
    // again over them where it stands.
    const Matrix44f frame = old.transform * NodeFrame(owner.nodes, found->node);
    std::vector<Vector3f> points;
    for (const Vector3f& p : old.kind == wem::PhysicsShapeKind::ConvexHull ? old.points : old.vertices)
        points.push_back(Through(frame, p));
    points.insert(points.end(), vertices.begin(), vertices.end());
    FitParams params;
    params.unit = EditSize(document, 1.0f);
    params.hullPoints = hullPoints;
    wem::PhysicsShape made = FitShape(old.kind, owner.nodes, found->node, points, std::nullopt, params);
    made.material = old.material;
    made.gameFlags = old.gameFlags;
    owner.physics.body(body)->shapes[shape] = std::move(made);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit AddShape(wem::Document& document, u32 model, u32 body, wem::PhysicsShapeKind kind, u32 hullPoints) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    const wem::PhysicsBody* found = owner.physics.body(body);
    if (found == nullptr || !Live(owner.nodes, found->node))
        return {};
    PhysicsState before = CapturePhysics(document, model);
    const Figure figure(owner);
    const Cloud cloud = CloudOf(owner, figure, found->node);
    FitParams params;
    params.unit = EditSize(document, 1.0f);
    params.hullPoints = hullPoints;
    wem::PhysicsShape shape = FitShape(kind, owner.nodes, found->node, cloud.points, cloud.toward, params);
    wem::PhysicsBody& target = *owner.physics.body(body);
    if (!target.shapes.empty())
        shape.material = target.shapes.front().material;
    target.shapes.push_back(std::move(shape));
    target.locked = true;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit ChangeShape(wem::Document& document, u32 model, u32 body, u32 shape, wem::PhysicsShapeKind kind,
                        u32 hullPoints) {
    if (model >= document.models.size())
        return {};
    wem::PhysicsBody* target = document.models[model].physics.body(body);
    if (target == nullptr || shape >= target->shapes.size() || target->shapes[shape].kind == kind)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    target = document.models[model].physics.body(body);
    target->shapes[shape] = ChangeShapeKind(target->shapes[shape], kind, hullPoints);
    target->locked = true;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RemoveShape(wem::Document& document, u32 model, u32 body, u32 shape) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsBody* found = document.models[model].physics.body(body);
    if (found == nullptr || shape >= found->shapes.size() || found->shapes.size() < 2)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::PhysicsBody& target = *document.models[model].physics.body(body);
    target.shapes.erase(target.shapes.begin() + shape);
    wem::ShapeErased(document.models[model].physics, body, shape);
    target.locked = true;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RefitShape(wem::Document& document, u32 model, u32 body, u32 shape, u32 hullPoints) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    const wem::PhysicsBody* found = owner.physics.body(body);
    if (found == nullptr || shape >= found->shapes.size() || !Live(owner.nodes, found->node))
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::PhysicsShape fitted = FittedShape(owner, found->node, found->shapes[shape].kind, hullPoints);
    wem::PhysicsBody& target = *owner.physics.body(body);
    fitted.material = target.shapes[shape].material;
    fitted.gameFlags = target.shapes[shape].gameFlags;
    target.shapes[shape] = std::move(fitted);
    target.locked = false;
    return FinishPhysics(document, model, std::move(before));
}

const char* CanJoin(const wem::Document& document, u32 model, const PhysicsPick& a, const PhysicsPick& b,
                    bool fitBare) {
    if (model >= document.models.size())
        return "physics.refused.join";
    const wem::Model& owner = document.models[model];
    const auto nodeOf = [&](const PhysicsPick& pick) -> u32 {
        if (pick.kind == PhysicsPick::Kind::Bone)
            return Live(owner.nodes, pick.id) ? pick.id : wem::kInvalidNode;
        const wem::PhysicsBody* body = pick.kind == PhysicsPick::Kind::Body ? owner.physics.body(pick.id) : nullptr;
        return body ? body->node : wem::kInvalidNode;
    };
    const u32 na = nodeOf(a), nb = nodeOf(b);
    if (na == wem::kInvalidNode || nb == wem::kInvalidNode)
        return "physics.refused.join";
    if (a == b || (a.kind == PhysicsPick::Kind::Bone && b.kind == PhysicsPick::Kind::Bone && na == nb))
        return "physics.refused.join_self";
    if (!fitBare)
        for (const PhysicsPick* pick : {&a, &b})
            if (pick->kind == PhysicsPick::Kind::Bone && owner.physics.firstBodyOn(pick->id) == nullptr)
                return "physics.refused.draw_first";
    return nullptr;
}

PhysicsEdit JoinBodies(wem::Document& document, u32 model, const PhysicsPick& a, const PhysicsPick& b,
                       const PhysicsCreateForm& form, std::vector<u32>* made) {
    if (CanJoin(document, model, a, b, form.fitBare) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    const u32 first = BodyFor(owner, figure, a, form, made);
    const u32 second = BodyFor(owner, figure, b, form, made);
    if (first == 0 || second == 0 || first == second)
        return FinishPhysics(document, model, std::move(before));
    // The one higher in the tree holds; across branches, the first clicked.
    u32 holder = first, held = second;
    if (Above(owner.nodes, owner.physics.body(second)->node, owner.physics.body(first)->node))
        std::swap(holder, held);
    if (wem::PhysicsJoint* joint = JointBetween(owner.physics, holder, held))
        Retype(owner, figure, *joint, form);
    else
        Join(owner, figure, holder, held, form, made);
    return FinishPhysics(document, model, std::move(before));
}

u32 JoinableCount(std::span<const PhysicsPick> picks) {
    return static_cast<u32>(std::count_if(picks.begin(), picks.end(), [](const PhysicsPick& pick) {
        return pick.kind == PhysicsPick::Kind::Bone || pick.kind == PhysicsPick::Kind::Body;
    }));
}

PhysicsEdit JoinSelected(wem::Document& document, u32 model, std::span<const PhysicsPick> picks,
                         const PhysicsCreateForm& form, std::vector<u32>* made) {
    if (model >= document.models.size() || picks.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    std::vector<u32> bodies;
    const auto take = [&](u32 id) {
        if (id != 0 && std::find(bodies.begin(), bodies.end(), id) == bodies.end())
            bodies.push_back(id);
    };
    for (const PhysicsPick& pick : picks) {
        if (pick.kind == PhysicsPick::Kind::Joint) {
            if (const wem::PhysicsJoint* joint = owner.physics.joint(pick.id)) {
                take(owner.physics.body(joint->bodyA) ? joint->bodyA : 0u);
                take(owner.physics.body(joint->bodyB) ? joint->bodyB : 0u);
            }
            continue;
        }
        take(BodyFor(owner, figure, pick, form, made));
    }
    const auto depthOf = [&](u32 id) { return DepthOf(owner.nodes, owner.physics.body(id)->node); };
    std::stable_sort(bodies.begin(), bodies.end(), [&](u32 x, u32 y) { return depthOf(x) < depthOf(y); });
    std::set<u32> nodes;
    for (const u32 id : bodies)
        nodes.insert(owner.physics.body(id)->node);
    for (const u32 id : bodies) {
        const u32 node = owner.physics.body(id)->node;
        // The nearest selected ancestor's body, else the nearest bodied one.
        u32 holder = 0;
        for (u32 at = owner.nodes.nodes[node].parent, guard = 0; at < owner.nodes.size() && guard <= owner.nodes.size();
             at = owner.nodes.nodes[at].parent, ++guard)
            if (nodes.count(at) != 0) {
                for (const u32 other : bodies)
                    if (owner.physics.body(other)->node == at) {
                        holder = other;
                        break;
                    }
                break;
            }
        if (holder == 0)
            if (const wem::PhysicsBody* above = AncestorBody(owner, node))
                holder = above->id;
        if (holder == 0)
            continue; // it starts the chain
        if (wem::PhysicsJoint* joint = JointBetween(owner.physics, holder, id))
            Retype(owner, figure, *joint, form);
        else
            Join(owner, figure, holder, id, form, made);
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit MakeSetup(wem::Document& document, u32 model, std::span<const u32> bones, SetupKind kind,
                      const PhysicsCreateForm& form, const char* rigName, std::vector<u32>* made) {
    if (model >= document.models.size() || bones.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const Figure figure(owner);
    std::vector<u32> wanted;
    for (const u32 bone : ParentsFirst(tree, {bones.begin(), bones.end()}))
        if (Live(tree, bone) && std::find(wanted.begin(), wanted.end(), bone) == wanted.end())
            wanted.push_back(bone);
    // A hanging chain runs on down each bone's limb.
    if (kind == SetupKind::HangingChain && wanted.size() == 1)
        for (u32 at = wanted.front(), guard = 0; guard <= tree.size(); ++guard) {
            u32 next = figure.figure[at] != 0 ? figure.ChainChild(at) : wem::kInvalidNode;
            if (next == wem::kInvalidNode) {
                u32 only = wem::kInvalidNode, count = 0;
                for (const u32 child : tree.children(at))
                    if (Live(tree, child)) {
                        only = child;
                        ++count;
                    }
                next = count == 1 ? only : wem::kInvalidNode;
            }
            if (next == wem::kInvalidNode || std::find(wanted.begin(), wanted.end(), next) != wanted.end())
                break;
            wanted.push_back(next);
            at = next;
        }
    if (wanted.empty())
        return {};

    PhysicsCreateForm alone = form;
    alone.join = false;
    std::vector<u32> bodies;
    // What the first hangs from: a body above; for a prop, W§9.1's holder --
    // what it rides, else what it hangs from, else the body nearest where it
    // is held, within a quarter of the figure.
    const auto holderOf = [&](u32 bone, bool prop) -> u32 {
        if (prop) {
            const u32 rides = tree.nodes[bone].rig.ridesWith;
            if (rides < tree.size())
                if (const wem::PhysicsBody* body = owner.physics.firstBodyOn(rides))
                    return body->id;
        }
        if (const wem::PhysicsBody* body = AncestorBody(owner, bone))
            return body->id;
        if (!prop)
            return 0u;
        u32 nearest = 0;
        f32 reach = 0.25f * figure.height;
        for (const wem::PhysicsBody& body : owner.physics.bodies) {
            const auto [a, b] = AxisOf(owner, body);
            const auto [onAxis, at] = Closest(a, b, PivotOf(tree, bone), PivotOf(tree, bone));
            const f32 d = (at - onAxis).length();
            if (body.node != bone && d <= reach) {
                reach = d;
                nearest = body.id;
            }
        }
        return nearest;
    };
    const auto anchor = [&](u32 bone) -> u32 {
        const u32 parent = tree.nodes[bone].parent;
        if (!Live(tree, parent))
            return 0u;
        // A small sphere on the parent that follows the animation, as *Make
        // rig from stage* hangs a chain.
        const Cloud cloud = CloudOf(owner, figure, bone);
        const f32 unit = EditSize(document, 1.0f);
        const Capsule fitted = FitCapsule(PivotOf(tree, bone), cloud.points, cloud.toward, 0.75f, 1.0f, unit);
        FitParams small;
        small.unit = unit;
        wem::PhysicsShape ball = FitShape(wem::PhysicsShapeKind::Sphere, tree, parent, {}, std::nullopt, small);
        ball.transform = FrameOfRows(PivotOf(tree, parent), {1, 0, 0}, {0, 1, 0}, {0, 0, 1}) *
                         wem::AffineInverse(NodeFrame(tree, parent));
        ball.radius = std::max(fitted.radius * 0.5f, 0.01f * unit);
        wem::PhysicsBody body = NewBody(owner.physics, parent, std::move(ball));
        SetBodyState(body, BodyState::Follows);
        MaterialForGame(document, body);
        owner.physics.bodies.push_back(body);
        if (made)
            made->push_back(body.id);
        return body.id;
    };

    u32 holder = 0;
    switch (kind) {
    case SetupKind::HingedPart: {
        for (const u32 bone : wanted) {
            // A box when the skin is flat, else a capsule.
            const Cloud cloud = CloudOf(owner, figure, bone);
            bool flat = false;
            geom::OrientedBox box;
            if (cloud.points.size() >= 4) {
                const Vector3f along = cloud.toward ? *cloud.toward - PivotOf(tree, bone) : Vector3f{0, 0, 0};
                box = geom::FitOrientedBox(cloud.points, along, 0.75f);
                flat = box.halfExtents.y < 0.34f * box.halfExtents.x;
            }
            const u32 part = FittedBody(owner, figure, bone,
                                        flat ? wem::PhysicsShapeKind::Box : wem::PhysicsShapeKind::Capsule, alone, made);
            bodies.push_back(part);
            u32 above = holderOf(bone, false);
            if (above == 0)
                above = anchor(bone);
            if (holder == 0)
                holder = above;
            if (above == 0)
                continue;
            // The hinge: the bone's axis squarest to the part's plane runs
            // along its edge -- a door's upright, a lid's back.
            const Matrix44f frame = NodeFrame(tree, bone);
            const Vector3f edge = flat ? box.axes[0] : (cloud.toward ? *cloud.toward - PivotOf(tree, bone) : Row(frame, 0));
            Vector3f axis = Row(frame, 0);
            f32 best = -1.0f;
            for (int r = 0; r < 3; ++r) {
                const Vector3f candidate = Row(frame, r).normalized();
                const f32 fit = flat ? std::abs(candidate.dot(edge.normalized()))
                                     : 1.0f - std::abs(candidate.dot(edge.normalized()));
                if (fit > best) {
                    best = fit;
                    axis = candidate;
                }
            }
            const wem::PhysicsBody a = *owner.physics.body(above), b = *owner.physics.body(part);
            wem::PhysicsJoint joint;
            joint.id = owner.physics.allocateId();
            joint.bodyA = a.id;
            joint.bodyB = b.id;
            joint.kind = wem::JointKind::Revolute;
            const Vector3f out = cloud.toward ? *cloud.toward - PivotOf(tree, bone) : Vector3f{1, 0, 0};
            PlaceJoint(joint, tree, FrameAbout(PivotOf(tree, bone), axis, out), a.node, b.node);
            joint.limitEnabled = true;
            joint.lower = 0.0f;
            joint.upper = 90.0f * kDegree;
            joint.collideConnected = form.collide;
            owner.physics.joints.push_back(joint);
            if (made)
                made->push_back(joint.id);
        }
        break;
    }
    case SetupKind::HangingChain: {
        PhysicsCreateForm hair = alone;
        hair.material = 20; // Hair
        u32 above = holderOf(wanted.front(), false);
        if (above == 0)
            above = anchor(wanted.front());
        holder = above;
        for (const u32 bone : wanted) {
            const u32 link = FittedBody(owner, figure, bone, wem::PhysicsShapeKind::Capsule, hair, made);
            bodies.push_back(link);
            if (above != 0) {
                const wem::PhysicsBody a = *owner.physics.body(above), b = *owner.physics.body(link);
                wem::PhysicsJoint joint;
                joint.id = owner.physics.allocateId();
                joint.bodyA = a.id;
                joint.bodyB = b.id;
                ShapeJoint(joint, figure, a, b, wem::JointKind::ConeTwist, PivotOf(tree, bone));
                ApplyRange(joint, figure, a, b, form.range, true);
                joint.collideConnected = form.collide;
                owner.physics.joints.push_back(joint);
                if (made)
                    made->push_back(joint.id);
            }
            above = link;
        }
        break;
    }
    case SetupKind::SwingingProp:
    case SetupKind::WeldedProp: {
        const bool weld = kind == SetupKind::WeldedProp;
        for (const u32 bone : wanted) {
            const u32 above = holderOf(bone, true);
            const u32 prop = FittedBody(owner, figure, bone, wem::PhysicsShapeKind::Capsule, alone, made);
            bodies.push_back(prop);
            if (holder == 0)
                holder = above;
            if (above == 0)
                continue;
            // No heavier than what holds it (§9.1's prop rule).
            if (weld) {
                wem::PhysicsBody& fresh = *owner.physics.body(prop);
                const f32 carried = MassOf(tree, fresh), holding = MassOf(tree, *owner.physics.body(above));
                if (carried > holding && holding > 0.0f)
                    for (wem::PhysicsShape& shape : fresh.shapes)
                        shape.material.density *= holding / carried;
            }
            const wem::PhysicsBody a = *owner.physics.body(above), b = *owner.physics.body(prop);
            wem::PhysicsJoint joint;
            joint.id = owner.physics.allocateId();
            joint.bodyA = a.id;
            joint.bodyB = b.id;
            ShapeJoint(joint, figure, a, b, weld ? wem::JointKind::Weld : wem::JointKind::Spherical,
                       PivotOf(tree, bone));
            joint.collideConnected = form.collide;
            owner.physics.joints.push_back(joint);
            if (made)
                made->push_back(joint.id);
        }
        break;
    }
    case SetupKind::Debris:
        for (const u32 bone : wanted) {
            PhysicsCreateForm dynamic = alone;
            dynamic.state = BodyState::Dynamic;
            const u32 piece = FittedBody(owner, figure, bone, wem::PhysicsShapeKind::Capsule, dynamic, made);
            wem::PhysicsBody& body = *owner.physics.body(piece);
            if (!body.sc2)
                body.sc2 = wem::Sc2BodyExtension{};
            body.sc2->stackable = true;
            bodies.push_back(piece);
        }
        break;
    case SetupKind::StaticCollider:
        for (const u32 bone : wanted) {
            PhysicsCreateForm still = alone;
            still.state = BodyState::Static;
            FittedBody(owner, figure, bone, wem::PhysicsShapeKind::Box, still, made);
        }
        return FinishPhysics(document, model, std::move(before));
    default:
        break;
    }

    // Where the bodies go (§7.6): the holder's ragdoll, the On-death rig for
    // what starts on death, else a rig of their own.
    const bool onDeath = kind == SetupKind::Debris;
    wem::PhysicsRig* rig = holder != 0 ? RigOf(owner.physics, holder) : nullptr;
    if (rig == nullptr && onDeath)
        for (wem::PhysicsRig& candidate : owner.physics.rigs)
            if (candidate.start == wem::RigStart::OnDeath) {
                rig = &candidate;
                break;
            }
    if (rig == nullptr) {
        wem::PhysicsRig fresh;
        fresh.id = owner.physics.allocateId();
        fresh.name = rigName;
        fresh.start = onDeath ? wem::RigStart::OnDeath : wem::RigStart::Always;
        owner.physics.rigs.push_back(std::move(fresh));
        rig = &owner.physics.rigs.back();
        if (made)
            made->push_back(rig->id);
    }
    for (const u32 id : bodies)
        if (std::find(rig->bodies.begin(), rig->bodies.end(), id) == rig->bodies.end())
            rig->bodies.push_back(id);
    return FinishPhysics(document, model, std::move(before));
}

void RestSkin::Build(const wem::Model& model) {
    positions_.clear();
    indices_.clear();
    bones_.clear();
    const Figure figure(model);
    // A bone's link: itself or the nearest figure node above it.
    std::vector<u32> linkOf(model.nodes.size(), wem::kInvalidNode);
    for (u32 node = 0; node < model.nodes.size(); ++node)
        linkOf[node] = figure.figure[node] != 0                        ? node
                       : figure.above[node] != wem::kInvalidNode       ? figure.above[node]
                                                                        : node;
    for (const wem::Mesh& mesh : model.meshes) {
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const u32 base = static_cast<u32>(positions_.size());
        for (u32 v = 0; v < positions.size(); ++v) {
            positions_.push_back(positions[v]);
            const auto influences = v < mesh.skin.vertexCount() ? mesh.skin.forVertex(v)
                                                                 : std::span<const geom::Influence>{};
            const u32 bone = influences.empty() ? wem::kInvalidNode : influences.front().bone;
            bones_.push_back(bone < linkOf.size() ? linkOf[bone] : wem::kInvalidNode);
        }
        const geom::FaceSet& faces = mesh.faceSet();
        std::size_t corner = 0;
        for (std::size_t f = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f)
            for (u32 k = 1; k + 1 < faces.faceValence[f]; ++k)
                for (const u32 at : {0u, k, k + 1}) {
                    const u32 vertex = faces.cornerVertex[corner + at];
                    indices_.push_back(vertex < positions.size() ? base + vertex : base);
                }
    }
    if (indices_.empty())
        bvh_ = {};
    else
        bvh_.build(indices_, positions_);
}

u32 RestSkin::BoneAt(const PhysicsRay& ray, Vector3f* at) const {
    if (bvh_.empty())
        return wem::kInvalidNode;
    const geom::RayHit hit = bvh_.raycast(ray.origin, ray.direction);
    if (!hit.hit())
        return wem::kInvalidNode;
    const Vector3f point = ray.origin + ray.direction * hit.distance;
    if (at)
        *at = point;
    // The corner nearest the hit: the barycentric weights say which.
    const u32 t = hit.triangle * 3;
    const f32 w0 = 1.0f - hit.u - hit.v;
    const u32 corner = w0 >= hit.u && w0 >= hit.v ? indices_[t] : hit.u >= hit.v ? indices_[t + 1] : indices_[t + 2];
    return bones_[corner];
}


} // namespace whiteout::flakes::edit

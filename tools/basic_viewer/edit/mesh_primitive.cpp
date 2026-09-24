#include "edit/mesh_primitive.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

/// How far the view has to look down the ground for the ground to be the plane
/// a shape is placed on: the node editor's number, and for its reason -- a ray
/// that grazes lands six times as far off per pixel at ten degrees.
constexpr f32 kGroundPitch = 0.34f;

/// The smallest half-extent a shape is made with. Zero is a shape with no
/// inside, which the kernel would take and nobody could see.
constexpr f32 kLeast = 0.01f;

f32 Snapped(f32 value, f32 step) {
    return step > 0.0f ? std::round(value / step) * step : value;
}

/// Ray meets the plane through @p point with normal @p normal. False when it
/// runs along the plane or away from it -- the caller keeps its last answer.
bool Hit(const PrimitiveRay& ray, const Vector3f& point, const Vector3f& normal, Vector3f* at) {
    const f32 slope = ray.direction.dot(normal);
    if (std::abs(slope) < 1e-5f)
        return false;
    const f32 travel = (point - ray.origin).dot(normal) / slope;
    if (travel <= 0.0f)
        return false;
    *at = ray.origin + ray.direction * travel;
    return true;
}

/// The plane facing the camera, which every view can measure on.
Vector3f Facing(const PrimitiveRay& ray) {
    return ray.forward;
}

/// Whether the view is too level for the ground to be measured on. The
/// CAMERA's own pitch and not this pixel's ray, so the plane a placement lands
/// on is the same one all over the screen: one ray per pixel would swap planes
/// under the hand near the edges of a shallow view.
bool TooLevel(const PrimitiveRay& ray) {
    return std::abs(ray.forward.z) < kGroundPitch;
}

} // namespace

PrimitiveDraft BeginPrimitive(PrimitiveKind kind, const Vector3f& at, const Vector3f& size) {
    PrimitiveDraft draft;
    draft.kind = kind;
    draft.base = at;
    draft.corner = at;
    draft.size = {std::max(size.x, kLeast), std::max(size.y, kLeast), std::max(size.z, kLeast)};
    // The height it already has, so the box drawn before the `Rise` step is
    // reached is the height the shape would be made at.
    draft.rise = draft.size.z * 2.0f;
    draft.grab = at;
    return draft;
}

Vector3f PrimitiveCentre(const PrimitiveDraft& draft) {
    // A sphere is placed at its middle, as the node editor's is: it has no base
    // to stand on, and a radius grows evenly around a point. A plane has no
    // height to rise by. Everything else grew from the base that was clicked.
    if (draft.kind == PrimitiveKind::Sphere || draft.kind == PrimitiveKind::Plane)
        return draft.base;
    return Vector3f{draft.base.x, draft.base.y, draft.base.z + draft.rise * 0.5f};
}

bool AimPrimitive(PrimitiveDraft& draft, MeshStep step, const PrimitiveRay& ray, f32 snap) {
    Vector3f at;
    switch (step) {
    case MeshStep::Where: {
        // The ground plane through where it stands now -- the plane its base
        // will be cut in. A view too level to meet that well places on the
        // plane facing the camera instead, which is how a shape is put up in
        // the air from a front view and is `FacingPlane`'s rule in the node
        // editor.
        const bool level = TooLevel(ray);
        if (!Hit(ray, draft.base, level ? Facing(ray) : Vector3f{0, 0, 1}, &at))
            return false;
        draft.base.x = Snapped(at.x, snap);
        draft.base.y = Snapped(at.y, snap);
        if (level)
            draft.base.z = Snapped(at.z, snap);
        draft.corner = draft.base;
        return true;
    }
    case MeshStep::Base: {
        // From the placed corner to the one under the pointer, as the node
        // editor's box is drawn: the base's middle is halfway between them.
        if (!Hit(ray, draft.corner, Vector3f{0, 0, 1}, &at))
            return false;
        const f32 dx = Snapped(at.x - draft.corner.x, snap);
        const f32 dy = Snapped(at.y - draft.corner.y, snap);
        draft.base.x = draft.corner.x + dx * 0.5f;
        draft.base.y = draft.corner.y + dy * 0.5f;
        draft.size.x = std::max(std::abs(dx) * 0.5f, kLeast);
        draft.size.y = std::max(std::abs(dy) * 0.5f, kLeast);
        return true;
    }
    case MeshStep::Radius: {
        // A sphere is sized where it is seen and a cylinder in its own base --
        // the node editor's rule, and for its reason: a sphere has no base to
        // measure in, so the plane facing the camera is the only one that
        // answers from every angle.
        const bool ball = draft.kind == PrimitiveKind::Sphere;
        if (!Hit(ray, draft.base, ball ? Facing(ray) : Vector3f{0, 0, 1}, &at))
            return false;
        const f32 radius = std::max(Snapped((at - draft.base).length(), snap), kLeast);
        draft.size.x = radius;
        draft.size.y = radius;
        // A sphere reads `size.x` for everything, so the third number is set
        // with the others: the box drawn round it is then the ball's own reach.
        if (ball) {
            draft.size.z = radius;
            draft.rise = radius * 2.0f;
        }
        return true;
    }
    case MeshStep::Rise: {
        // Moving the pointer UP, on the plane facing the camera through the
        // base -- 3ds Max's way, and the node editor's. The axis it grows along
        // is the one a top-down view looks straight down, so where the pointer
        // lands on the ground is no measure of it at all.
        if (!Hit(ray, draft.base, Facing(ray), &at))
            return false;
        draft.rise = Snapped((at - draft.grab).dot(ray.up), snap);
        draft.size.z = std::max(std::abs(draft.rise) * 0.5f, kLeast);
        return true;
    }
    default:
        return false; // not one of Create's
    }
}

void OpenPrimitiveStep(PrimitiveDraft& draft, MeshStep step, const PrimitiveRay& ray) {
    if (step != MeshStep::Rise)
        return;
    // Where the pointer stands as the step opens, so the first pixel of
    // movement is the first unit of height. Without this the shape would jump
    // to whatever the screen's up happened to read at the base.
    if (!Hit(ray, draft.base, Facing(ray), &draft.grab))
        draft.grab = draft.base;
    draft.rise = 0.0f;
    draft.size.z = kLeast;
}

} // namespace whiteout::flakes::edit

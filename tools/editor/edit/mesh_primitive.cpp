#include "edit/mesh_primitive.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/primitives.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

/// How far the view has to look down the ground for the ground to be the plane
/// a shape is placed on: the node editor's number, and for its reason -- a ray
/// that grazes lands six times as far off per pixel at ten degrees.
constexpr f32 kGroundPitch = 0.34f;

/// How nearly a height's line may run along the view before the height is read
/// up the screen instead: past it a pixel would be three units of height, and
/// at the end-on view itself, infinitely many.
constexpr f32 kEndOn = 0.94f;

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
/// on is the same one all over the screen.
bool TooLevel(const PrimitiveRay& ray) {
    return std::abs(ray.forward.z) < kGroundPitch;
}

u32 AxisOf(const Vector3f& v) {
    const Vector3f a{std::abs(v.x), std::abs(v.y), std::abs(v.z)};
    return a.x >= a.y && a.x >= a.z ? 0u : a.y >= a.z ? 1u : 2u;
}

/// The construction plane a view draws on (3ds Max's grid per viewport): the
/// ground, or in a view too level to meet it, the upright axis plane most
/// square to the view, faced toward the eye -- so a Front view draws on the
/// wall in front of it.
Vector3f PlaneFor(const PrimitiveRay& ray) {
    if (!TooLevel(ray))
        return {0, 0, 1};
    const Vector3f& f = ray.forward;
    if (std::abs(f.x) > std::abs(f.y))
        return {f.x > 0.0f ? -1.0f : 1.0f, 0, 0};
    return {0, f.y > 0.0f ? -1.0f : 1.0f, 0};
}

/// Whether a height is read on the upright plane through its own line, which
/// keeps the corner under the pointer as it rises. A line seen end on has no
/// such plane, and is read up the screen instead, as 3ds Max reads one.
bool Upright(const PrimitiveDraft& draft, const PrimitiveRay& ray) {
    return std::abs(ray.forward.dot(draft.normal)) < kEndOn;
}

/// The plane a height is measured on: upright through the height's line and
/// turned to the camera, or the one facing the camera.
Vector3f RisePlane(const PrimitiveDraft& draft, const PrimitiveRay& ray, bool upright) {
    if (!upright)
        return Facing(ray);
    const Vector3f across = ray.forward - draft.normal * ray.forward.dot(draft.normal);
    return across.length_squared() > 1e-12f ? across.normalized() : Facing(ray);
}

/// How far the pointer at @p at has gone from where the height took hold.
f32 Moved(const PrimitiveDraft& draft, const PrimitiveRay& ray, const Vector3f& at) {
    return (at - draft.grab).dot(draft.upright ? draft.normal : ray.up);
}

bool Grows(PrimitiveKind kind) {
    return kind != PrimitiveKind::Sphere && kind != PrimitiveKind::Plane;
}

/// @p v in @p frame's axes, which are a proper turn: lengths, angles and the
/// winding all survive it.
Vector3f Turned(const PrimitiveFrame& frame, const Vector3f& v) {
    return frame.x * v.x + frame.y * v.y + frame.z * v.z;
}

} // namespace

PrimitiveDraft BeginPrimitive(PrimitiveKind kind, const Vector3f& at, const Vector3f& size, f32 least) {
    PrimitiveDraft draft;
    draft.kind = kind;
    draft.base = at;
    draft.corner = at;
    draft.least = least;
    draft.size = {std::max(size.x, least), std::max(size.y, least), std::max(size.z, least)};
    // The height it already has, so Apply pressed before the `Rise` step makes
    // the height the caddy says.
    draft.rise = draft.size.z * 2.0f;
    draft.grab = at;
    return draft;
}

Vector3f PrimitiveCentre(const PrimitiveDraft& draft) {
    // A sphere is placed at its middle, as the node editor's is: it has no base
    // to stand on, and a radius grows evenly around a point. A plane has no
    // height to rise by. Everything else grew out of the base that was clicked.
    if (!Grows(draft.kind))
        return draft.base;
    return draft.base + draft.normal * (draft.rise * 0.5f);
}

PrimitiveFrame FrameOf(const PrimitiveDraft& draft) {
    PrimitiveFrame frame;
    frame.z = Grows(draft.kind) && draft.rise < 0.0f ? -draft.normal : draft.normal;
    frame.x = AxisOf(draft.normal) == 0 ? Vector3f{0, 1, 0} : Vector3f{1, 0, 0};
    frame.y = cross(frame.z, frame.x);
    return frame;
}

wem::Mesh BuildPrimitive(const PrimitiveDraft& draft, u32 sides, u32 segments) {
    geom::PrimitiveParams params;
    params.size = draft.size;
    params.sides = std::max<u32>(3, sides);
    params.segments = std::max<u32>(1, segments);
    wem::Mesh made = draft.kind == PrimitiveKind::Box        ? geom::MakeBox(params)
                     : draft.kind == PrimitiveKind::Plane    ? geom::MakePlane(params)
                     : draft.kind == PrimitiveKind::Cylinder ? geom::MakeCylinder(params)
                     : draft.kind == PrimitiveKind::Cone     ? geom::MakeCone(params)
                                                             : geom::MakeSphere(params);
    const PrimitiveFrame frame = FrameOf(draft);
    if (frame.z.z > 0.5f)
        return made; // the ground, grown up: the kernel's own axes
    for (Vector3f& p : made.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        p = Turned(frame, p);
    if (made.attributes.has(geom::names::kNormal, geom::Domain::Halfedge))
        for (Vector3f& n : made.attributes.edit<Vector3f>(geom::names::kNormal, geom::Domain::Halfedge))
            n = Turned(frame, n);
    if (made.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
        for (Vector4f& t : made.attributes.edit<Vector4f>(geom::names::kTangent, geom::Domain::Halfedge)) {
            const Vector3f turned = Turned(frame, Vector3f{t.x, t.y, t.z});
            t = Vector4f{turned.x, turned.y, turned.z, t.w};
        }
    made.recomputeBounds();
    return made;
}

bool AimPrimitive(PrimitiveDraft& draft, MeshStep step, const PrimitiveRay& ray, f32 snap) {
    Vector3f at;
    switch (step) {
    case MeshStep::Where: {
        // On the construction plane through where it stands now, which the view
        // decides: the ground, or the wall a level view faces. Its coordinate
        // across the plane is the plane's; the two in it snap.
        const Vector3f normal = PlaneFor(ray);
        if (!Hit(ray, draft.base, normal, &at))
            return false;
        draft.normal = normal;
        const u32 along = AxisOf(normal);
        for (u32 k = 0; k < 3; ++k)
            if (k != along)
                draft.base.data[k] = Snapped(at.data[k], snap);
        draft.corner = draft.base;
        return true;
    }
    case MeshStep::Base: {
        // From the placed corner to the one under the pointer, in the plane:
        // the base's middle is halfway between them.
        if (!Hit(ray, draft.corner, draft.normal, &at))
            return false;
        const PrimitiveFrame frame = FrameOf(draft);
        const Vector3f span = at - draft.corner;
        const f32 dx = Snapped(span.dot(frame.x), snap);
        const f32 dy = Snapped(span.dot(frame.y), snap);
        draft.base = draft.corner + frame.x * (dx * 0.5f) + frame.y * (dy * 0.5f);
        draft.size.x = std::max(std::abs(dx) * 0.5f, draft.least);
        draft.size.y = std::max(std::abs(dy) * 0.5f, draft.least);
        return true;
    }
    case MeshStep::Radius: {
        // A sphere is sized where it is seen and a cylinder in its own base --
        // the node editor's rule, and for its reason: a sphere has no base to
        // measure in, so the plane facing the camera is the only one that
        // answers from every angle.
        const bool ball = draft.kind == PrimitiveKind::Sphere;
        if (!Hit(ray, draft.base, ball ? Facing(ray) : draft.normal, &at))
            return false;
        const f32 radius = std::max(Snapped((at - draft.base).length(), snap), draft.least);
        draft.size.x = radius;
        draft.size.y = radius;
        // A sphere reads `size.x` for everything, so the third number is set
        // with the others: the caddy then shows the ball's own reach.
        if (ball) {
            draft.size.z = radius;
            draft.rise = radius * 2.0f;
        }
        return true;
    }
    case MeshStep::Rise: {
        // Along the plane's normal, on the upright plane through the line the
        // pointer took hold on: the corner under the pointer rises with it, at
        // any pitch. A camera turned past the end-on view mid-step takes hold
        // again on the other plane, keeping the height it has.
        const bool upright = Upright(draft, ray);
        if (upright != draft.upright) {
            draft.upright = upright;
            if (Hit(ray, draft.grab, RisePlane(draft, ray, upright), &at))
                draft.grab = at;
            draft.held = draft.rise;
        }
        if (!Hit(ray, draft.grab, RisePlane(draft, ray, upright), &at))
            return false;
        draft.rise = Snapped(draft.held + Moved(draft, ray, at), snap);
        draft.size.z = std::max(std::abs(draft.rise) * 0.5f, draft.least);
        return true;
    }
    default:
        return false; // not one of Create's
    }
}

void OpenPrimitiveStep(PrimitiveDraft& draft, MeshStep step, const PrimitiveRay& ray) {
    if (step != MeshStep::Rise)
        return;
    // Hold on where the pointer meets the base's plane -- a box's far corner,
    // the rim of a round base -- so that is the point that rises under it, and
    // the first pixel of movement is the first unit of height.
    Vector3f anchor;
    if (!Hit(ray, draft.base, draft.normal, &anchor))
        anchor = draft.base;
    draft.upright = Upright(draft, ray);
    if (!Hit(ray, anchor, RisePlane(draft, ray, draft.upright), &draft.grab))
        draft.grab = anchor;
    draft.rise = 0.0f;
    draft.held = 0.0f;
    draft.size.z = draft.least;
}

} // namespace whiteout::flakes::edit

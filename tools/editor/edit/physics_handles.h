#pragma once

// ============================================================================
// The handles a picked body's shape and a joint's range are dragged by
// (EDIT_MODE_PHYSICS_REDESIGN.md §12.3, §13.4), device-free: where each stands,
// model space, and which one a pointer is on. The overlay projects them and
// draws them; `HandleAt` is the one rule over both kinds, the nearest within
// a reach that is the same lit or not -- a hit area never depends on its own
// hover -- so a joint's handle drawn beside its held body's
// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.4) is never hidden behind one.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/physics.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A shape's handle: the part of the shape it moves, where it stands, and the
/// way a drag moves it (model space, unit).
struct ShapeHandleSpot {
    enum class Part : u8 { EndA, EndB, Radius, Face, Point } part = Part::Radius;
    u32 face = 0; ///< A box's: its axis, twice, and 1 for the + side; a hull's point.
    Vector3f at{0, 0, 0};
    Vector3f along{0, 0, 1};
    /// Model units the handle travels per unit of the size it drags: the
    /// node's scale and the shape's own row, as the shape is drawn.
    f32 reach = 1.0f;
};
/// @p shape's handles on a node at @p node (model space), @p round its round
/// scale as it is drawn (`RoundShapeScale`), a radius's handle set across
/// @p forward, the view's way in.
std::vector<ShapeHandleSpot> ShapeHandleSpots(const wem::PhysicsShape& shape, const Matrix44f& node, f32 round,
                                              const Vector3f& forward);

/// A joint's limit handle: which limit, and where.
struct LimitHandleSpot {
    enum class Limit : u8 { Lower, Upper, Cone } limit = Limit::Lower;
    Vector3f at{0, 0, 0};
};
/// @p joint's limit handles, its range drawn @p reach across about @p frame
/// (its holder's frame, model space), as `wire::JointRange` draws it.
std::vector<LimitHandleSpot> LimitHandleSpots(const wem::PhysicsJoint& joint, const Matrix44f& frame, f32 reach);

/// Which handle a pointer is on.
struct HandleHit {
    enum class Of : u8 { None, Shape, Limit } of = Of::None;
    i32 index = -1;
};
/// The handle @p pointer is on: the nearest of @p shapes and @p limits (on
/// screen) within @p reach, whichever kind it is.
HandleHit HandleAt(std::span<const Vector2f> shapes, std::span<const Vector2f> limits, Vector2f pointer, f32 reach);

} // namespace whiteout::flakes::edit

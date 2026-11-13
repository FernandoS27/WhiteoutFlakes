#pragma once

// ============================================================================
// A primitive being made, step by step (EDIT_MODE_MODELLING_UX_DESIGN.md §7.6)
// -- the Mesh workspace's counterpart of `edit/node_create.h`'s `AimDraft`, and
// deliberately the same arithmetic, because a box is made the same way whether
// it ends up a collision shape or a mesh.
//
// `mesh_steps.h` says WHICH steps a shape takes; this says what each one
// measures. It is device-free: a ray in the DOCUMENT's space goes in, the
// shape's place and size come out. Turning a pixel into that ray is the
// overlay's, and making the mesh is `RunPrimitive`'s.
//
// The shape is always built in the model's own axes, because every
// `geom::Make...` cuts its base in X and Y and grows it along Z. So the
// construction plane is the model's ground plane and not the view's: a base
// drawn anywhere else would not be the base that gets made.
// ============================================================================

#include "edit/mesh_steps.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// The pointer as the steps read it, in the document's space.
struct PrimitiveRay {
    Vector3f origin{0, 0, 0};
    Vector3f direction{0, 0, 1};
    Vector3f forward{0, 0, 1}; ///< Where the camera looks.
    Vector3f up{0, 1, 0};      ///< The screen's up.
};

/// A shape being made. It holds the ANSWERS the steps gave, not the mesh.
struct PrimitiveDraft {
    PrimitiveKind kind = PrimitiveKind::Box;
    /// The middle of its BASE, in model space -- and a sphere's own centre,
    /// which is what the node editor places too. The `Where` step puts it; a
    /// box's or a plane's `Base` step then moves it between the two corners.
    Vector3f base{0, 0, 0};
    /// Where the `Where` step put it: a box's or a plane's first corner.
    Vector3f corner{0, 0, 0};
    /// Half-extents, as `PrimitiveParams::size` is: x and y across the base (x
    /// the radius for the round ones), z half the height.
    Vector3f size{10.0f, 10.0f, 10.0f};
    /// The signed height the `Rise` step measured, which is what tells the
    /// shape whether it grew up from its base or down from it. `size.z` is its
    /// half-length; this keeps the sign.
    f32 rise = 0.0f;
    /// Where the pointer stood when the `Rise` step opened. Moving up from
    /// there is the height, as 3ds Max measures one.
    Vector3f grab{0, 0, 0};
    /// The smallest half-extent it is made with, in the document's units: zero
    /// is a shape with no inside, which the kernel would take and nobody could
    /// see.
    f32 least = 0.01f;
};

/// A draft of @p kind standing at @p at, @p size big -- the tool's current
/// numbers, so the shape under the pointer is a shape and not a speck before
/// the first step has measured anything. @p least is `PrimitiveDraft::least`.
PrimitiveDraft BeginPrimitive(PrimitiveKind kind, const Vector3f& at, const Vector3f& size, f32 least = 0.01f);

/// Where `RunPrimitive` puts it: its CENTRE, which is not where it was placed.
/// Every shape is cut about the origin, so one with a height stands half of it
/// above the point that was clicked.
Vector3f PrimitiveCentre(const PrimitiveDraft& draft);

/// Measure @p draft's @p step from @p ray. @p snap is the grid step, zero for
/// none: a placement snaps its coordinates, a size its length.
///
/// False when the ray gives the step no answer -- it runs along the plane the
/// step measures on, or away from it -- and @p draft then keeps what it had,
/// which is what stops a grazing ray from throwing the shape across the scene.
/// A step that is not one of Create's is never measured and is always false.
bool AimPrimitive(PrimitiveDraft& draft, MeshStep step, const PrimitiveRay& ray, f32 snap);

/// @p step has just opened: seed what it measures from. A height is measured
/// from where the pointer was when it began, so it starts at nothing and grows
/// with the hand rather than jumping to wherever the last shape stood.
void OpenPrimitiveStep(PrimitiveDraft& draft, MeshStep step, const PrimitiveRay& ray);

} // namespace whiteout::flakes::edit

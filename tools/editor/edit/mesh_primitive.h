#pragma once

// ============================================================================
// A primitive being made, step by step (EDIT_MODE_MODELLING_UX_DESIGN.md §7.6)
// -- the Mesh workspace's counterpart of `edit/node_create.h`'s `AimDraft`.
//
// `mesh_steps.h` says WHICH steps a shape takes; this says what each one
// measures. It is device-free: a ray in the DOCUMENT's space goes in, the
// shape's place, size and turn come out. Turning a pixel into that ray is the
// overlay's, and making the mesh is `RunMadeMesh`'s, from `BuildPrimitive`.
//
// The base is drawn on a CONSTRUCTION PLANE, as 3ds Max draws one on its grid:
// the model's ground, or -- in a view too level to meet the ground -- the
// model's axis plane facing the camera, so a Front view draws a base on the
// wall in front of it and grows the shape toward the eye. The plane is always
// one of the model's own, so a box is never made askew.
// ============================================================================

#include "edit/mesh_steps.h"
#include "whiteout/flakes/types.h"

namespace whiteout::models::wem {
class Mesh;
}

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
    /// The construction plane's normal: a model axis, signed toward the eye
    /// that placed it. +Z is the ground. A positive height grows along it.
    Vector3f normal{0, 0, 1};
    /// Half-extents, as `PrimitiveParams::size` is: x and y across the base (x
    /// the radius for the round ones), z half the height.
    Vector3f size{10.0f, 10.0f, 10.0f};
    /// The signed height the `Rise` step measured, which is what tells the
    /// shape whether it grew out of its base or behind it. `size.z` is its
    /// half-length; this keeps the sign.
    f32 rise = 0.0f;
    /// Where the `Rise` step took hold of the pointer, and the height it had
    /// then: the height is that plus how far the pointer has gone since.
    Vector3f grab{0, 0, 0};
    f32 held = 0.0f;
    /// Which plane `grab` lies on: the upright one holding the height's line
    /// (true), or the one facing the camera, for a line seen end on.
    bool upright = true;
    /// The smallest half-extent it is made with, in the document's units: zero
    /// is a shape with no inside, which the kernel would take and nobody could
    /// see.
    f32 least = 0.01f;
};

/// A draft of @p kind standing at @p at, @p size big -- the tool's current
/// numbers, so Apply pressed before any step makes the shape the caddy says.
/// @p least is `PrimitiveDraft::least`.
PrimitiveDraft BeginPrimitive(PrimitiveKind kind, const Vector3f& at, const Vector3f& size, f32 least = 0.01f);

/// Where `RunMadeMesh` puts it: its CENTRE, which is not where it was placed.
/// Every shape is cut about the origin, so one with a height stands half of it
/// out of the base that was clicked.
Vector3f PrimitiveCentre(const PrimitiveDraft& draft);

/// The shape's own axes in the model: x and y across its base, z the way it
/// grew -- the plane's normal, turned over when the height went behind it, so
/// a cone hung below its base points down. A proper turn, so the faces built
/// in it stay wound outward.
struct PrimitiveFrame {
    Vector3f x{1, 0, 0};
    Vector3f y{0, 1, 0};
    Vector3f z{0, 0, 1};
};
PrimitiveFrame FrameOf(const PrimitiveDraft& draft);

/// The shape @p draft measured, @p sides round and @p segments cut, turned
/// into its frame about its own middle: `PrimitiveCentre` is where it goes.
/// The preview draws this mesh and Apply makes it, so the two are one shape.
::whiteout::models::wem::Mesh BuildPrimitive(const PrimitiveDraft& draft, u32 sides, u32 segments);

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

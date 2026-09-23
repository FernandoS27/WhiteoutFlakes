#pragma once

// ============================================================================
// Move, rotate and scale gizmos drawn and hit-tested entirely with ImGui — a sibling
// of imgui_viewcube.h, and the same shape of thing: plain ImGui plus a draw
// list, no new render state, nothing a host does not already link.
//
// Host-agnostic on purpose. Nothing here knows about WEM, documents, actors or
// the scene; it is handed a frame (an origin and three axes, in world space)
// and hands back the transform the user dragged out of it. The viewer maps that
// back onto whatever it is editing; another host could point it at something
// else entirely.
//
// A drag never touches anything but this widget's own state. `GizmoResult`
// carries the TOTAL delta since the drag began, so the caller previews by
// applying it to the transforms it saved at `began` and commits once at
// `ended`. That is what makes the drag cost a hit test and one intersection
// per frame (EDIT_MODE_DESIGN.md §8.4).
//
// One gizmo per frame: the drag state is file-static, as the ribbon's layout is.
// ============================================================================

#include "camera_project.h"

#include <imgui.h>

namespace whiteout::flakes::tools {

enum class GizmoMode : u8 {
    Move,
    Rotate,
    /// Axis boxes, plane handles and a centre handle for uniform scale
    /// (EDIT_MODE_ANIMATIONS_DESIGN.md §5.2). The factors are along the frame's
    /// own axes, so the caller hands it the axes the scale is meant along.
    Scale,
};

/// Where the gizmo stands. @ref axis is orthonormal and world-space: the caller
/// has already resolved Local / Parent / World into three directions.
struct GizmoFrame {
    Vector3f origin{0, 0, 0};
    Vector3f axis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};

/// Which overlay a gizmo belongs to.
///
/// The widget keeps ONE drag, and more than one overlay draws a gizmo in the
/// same frame: the node overlay stands down in the Mesh workspace on the very
/// frames the element overlay is dragging through. Naming the host is what
/// keeps one overlay's stand-down from dropping another's drag.
enum class GizmoOwner : u8 { Nodes, Elements, Skin };

struct GizmoOptions {
    GizmoMode mode = GizmoMode::Move;
    /// Who is drawing this one. Say it: a gizmo that claims the wrong host has
    /// its drag dropped the moment that host stands down.
    GizmoOwner owner = GizmoOwner::Nodes;
    /// Radius the handles are drawn at, whatever the zoom, at 100 % display
    /// scale. The widget multiplies it by @ref dpiScale itself.
    f32 pixelRadius = 110.0f;
    /// The display's scale, applied to the radius, the pick tolerances and
    /// every stroke TOGETHER — a handle drawn twice as large with a pick area
    /// that stayed put would be a handle that looks grabbable and is not.
    f32 dpiScale = 1.0f;
    /// Quantise the DELTA, never the result (§8.3). Zero is off.
    f32 translateSnap = 0.0f;
    f32 rotateSnapRad = 0.0f;
    /// A scale factor quantised to multiples of this (0.1 is 10 %). Zero is off.
    f32 scaleSnap = 0.0f;
    /// False while something else owns the mouse — a panel, the ribbon, a
    /// marquee in flight. The gizmo still draws; it just does not grab.
    bool inputEnabled = true;
    /// Drawn faded: the gizmo is up but refuses the drag, and the host says why
    /// (EDIT_MODE_ANIMATIONS_DESIGN.md §5.7). Implies no input.
    bool dimmed = false;
};

/// What the gizmo did this frame.
///
/// @ref delta is the total transform since the drag began, in world space and
/// in this tree's row-vector convention, so a world matrix `M` follows the drag
/// as `M * delta`. It is the identity when nothing is being dragged.
struct GizmoResult {
    bool hovered = false;
    bool dragging = false;
    /// The drag started this frame — the caller's cue to snapshot what it is
    /// about to move.
    bool began = false;
    /// Released this frame. @ref delta still holds the final value, so the
    /// commit and the last preview agree exactly.
    bool ended = false;
    /// @ref delta differs from the previous frame's.
    bool changed = false;

    Matrix44f delta = Matrix44f::identity();
    /// The same value decomposed, for a caller that wants to read it out.
    Vector3f translation{0, 0, 0};
    Vector3f rotationAxis{0, 0, 1};
    f32 rotationAngle = 0.0f;
    /// Scale: one factor per axis of the frame, 1 where the drag does not
    /// reach. Never zero or negative.
    Vector3f scale{1, 1, 1};
};

/// Whether a point of a rotate ring faces the eye, for a ring centred at
/// @p origin. The draw culls a ring's back half with this and the hit test
/// skips the same half: a far segment that is invisible and grabbable starts a
/// rotation about an axis the user did not aim at
/// (EDIT_MODE_READABILITY_DESIGN.md §9). Free so a test can drive it with no
/// ImGui context, as `SectorAt` is.
bool RingPointFacesEye(const Vector3f& point, const Vector3f& origin, const Vector3f& eye);

/// Draw @p frame's gizmo into @p dl and run one frame of interaction.
GizmoResult DrawGizmo(ImDrawList* dl, const CameraProjection& camera, const GizmoFrame& frame,
                      const GizmoOptions& options);

/// Drop @p owner's drag, if it is the one in flight. The host calls this when
/// the thing being dragged stops existing -- a workspace change, a document
/// close -- so the next frame does not resume against a stale grab. Another
/// host's drag is left alone: this is one widget with one drag in it, shared.
void ResetGizmo(GizmoOwner owner);

/// Whether a drag is in flight, for a host arbitrating the mouse before it
/// reaches this widget.
bool GizmoIsDragging();

} // namespace whiteout::flakes::tools

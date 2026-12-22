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
/// has already resolved Local / Parent / World / View into three directions.
struct GizmoFrame {
    Vector3f origin{0, 0, 0};
    Vector3f axis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};

/// The View space's axes: the screen's right and up, and the way to the eye.
inline void AlignToView(GizmoFrame& frame, const CameraProjection& camera) {
    frame.axis[0] = camera.right;
    frame.axis[1] = camera.up;
    frame.axis[2] = camera.forward * -1.0f;
}

/// Which overlay a gizmo belongs to.
///
/// The widget keeps ONE drag, and more than one overlay draws a gizmo in the
/// same frame: the node overlay stands down in the Mesh workspace on the very
/// frames the element overlay is dragging through. Naming the host is what
/// keeps one overlay's stand-down from dropping another's drag.
enum class GizmoOwner : u8 { Nodes, Elements, Skin, Physics, Uv, Workshop, Effects, Normals };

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

/// What the gizmo and a tool's handle are drawn in: one colour an axis, and
/// one for whichever handle the pointer is on or holds. The host's to set (a
/// colour theme, in the viewer), and file-static as the drag is; what stands
/// until then is red, green and blue under a yellow.
struct GizmoColors {
    ImU32 axis[3] = {IM_COL32(226, 92, 92, 255), IM_COL32(112, 204, 116, 255), IM_COL32(104, 150, 236, 255)};
    ImU32 hot = IM_COL32(255, 214, 92, 255);
};
void SetGizmoColors(const GizmoColors& colors);

// ---- A tool's own handle (EDIT_MODE_MODELLING_UX_DESIGN.md §4) ------------------
//
// Beside the Move/Rotate/Scale gizmo, and sharing its ONE drag, so a handle
// cannot grab while an axis is held and `GizmoIsDragging` answers for both.
// Three shapes cover every amount the modelling tools have, and a fourth a
// direction one of them is given.

enum class HandleShape : u8 {
    /// Along one direction from an origin: Extrude, Border Extrude, Chamfer.
    /// The head stands a constant screen length past the amount, so it is
    /// grabbable at zero and tracks the preview after that.
    Arrow,
    /// Radial in a plane: Inset, and Weld's threshold. The ring is drawn at
    /// @ref radius + the value, and a drag moves it in or out.
    Ring,
    /// A parameter in [0, 1] along a segment: Connect's and Loop Cut's slide.
    Slide,
    /// An axis turned by either of its ends: Circularize's cylinder. The knobs
    /// stand @ref value from the origin along the direction, both ways, and a
    /// drag swings the axis after the pointer (@ref HandleResult::direction).
    Aim,
};

struct HandleOptions {
    GizmoOwner owner = GizmoOwner::Elements;
    HandleShape shape = HandleShape::Arrow;
    /// Arrow: a press anywhere along it takes it, not on its head alone. For an
    /// arrow that may point down the screen, against the free drag behind it.
    bool wholeArrow = false;
    Vector3f origin{0, 0, 0};
    /// Arrow: the way it goes. Ring: the plane's normal. Aim: the axis. Slide: unused.
    Vector3f direction{0, 0, 1};
    /// Slide: the far end of the segment.
    Vector3f second{0, 0, 0};
    /// Ring: the radius the value is measured from, in world units.
    f32 radius = 0.0f;
    /// What it stands at: world units for Arrow and Ring, [0, 1] for Slide.
    f32 value = 0.0f;
    /// What the plan allows. Equal ends mean unbounded.
    f32 low = 0.0f;
    f32 high = 0.0f;
    /// Quantise the value, Ctrl inverting it as the gizmo's snap does.
    f32 snap = 0.0f;
    /// How long the arrow's stub is, and how far the readout sits; in pixels at
    /// 100 % display scale, as the gizmo's own radius is.
    f32 pixelRadius = 44.0f;
    f32 dpiScale = 1.0f;
    bool inputEnabled = true;
    /// What it is drawn in while nothing is on it; 0 is the usual light ink.
    ImU32 color = 0;
    /// Drawn beside the handle. The caller formats it, because only the caller
    /// knows whether it is a height, a radius or a share of an edge.
    const char* readout = nullptr;
};

struct HandleResult {
    bool hovered = false;
    bool dragging = false;
    bool began = false;
    bool ended = false;
    bool changed = false;
    /// Clamped into [@ref low, @ref high] and snapped. It is @ref
    /// HandleOptions::value when nothing is being dragged.
    f32 value = 0.0f;
    /// Aim: the axis, unit, unsnapped: only the caller knows its steps.
    Vector3f direction{0, 0, 1};
};

/// Draw @p options' handle into @p dl and run one frame of interaction.
HandleResult DrawHandle(ImDrawList* dl, const CameraProjection& camera, const HandleOptions& options);

/// A plane, drawn and not grabbed: a translucent quad of @p radius (world
/// units) about @p frame's origin, on the plane its third axis is the normal
/// of, with an arrow along that normal. It is moved and rotated by an ordinary
/// `DrawGizmo` on the same frame, which is why this one does not interact.
/// @p keepPositive shades the half a Remove would keep.
void DrawPlane(ImDrawList* dl, const CameraProjection& camera, const GizmoFrame& frame, f32 radius,
               f32 dpiScale, bool shadeSides, bool keepPositive);

/// A cylinder, drawn and not grabbed: about @p axis through @p origin, from
/// @p low to @p high along it, its far side faint.
void DrawCylinder(ImDrawList* dl, const CameraProjection& camera, const Vector3f& origin, const Vector3f& axis,
                  f32 radius, f32 low, f32 high, f32 dpiScale);

/// Drop @p owner's drag, if it is the one in flight. The host calls this when
/// the thing being dragged stops existing -- a workspace change, a document
/// close -- so the next frame does not resume against a stale grab. Another
/// host's drag is left alone: this is one widget with one drag in it, shared.
void ResetGizmo(GizmoOwner owner);

/// Whether a drag is in flight, for a host arbitrating the mouse before it
/// reaches this widget.
bool GizmoIsDragging();

} // namespace whiteout::flakes::tools

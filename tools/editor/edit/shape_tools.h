#pragma once

// ============================================================================
// The Mesh workspace's shaping tools (EDIT_MODE_MODELLING_DESIGN.md §5.9):
// Relax, Set Flow, Conform, Straighten, Space Evenly, Circularize and Solidify.
//
// Each opens as a preview with an amount, as Extrude does. For most the amount
// is how far the selection goes toward its new shape, in percent; Circularize's
// is the radius and Solidify's the thickness, in the model's units.
//
// Device-free.
// ============================================================================

#include "edit/element_edits.h"
#include "edit/shape_settings.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <optional>

namespace whiteout::flakes::edit {

enum class LiveTool : u8;
enum class ToolId : u8;
struct LiveGesture;

/// Whether @p tool is one of them.
bool IsShapeTool(LiveTool tool);
/// Whether its amount is a share of the way, 0 to 100.
bool ShapesByShare(LiveTool tool);
/// The gesture @p tool opens, for one of them.
std::optional<LiveTool> ShapeOf(ToolId tool);

/// @p tool opened over the selection at @p level at the amount it was last
/// applied at -- Circularize at the radius that fits, Solidify at a thickness
/// for the size of what it thickens -- or planned again at the one it stands at.
ToolRefusal BeginShape(const ElementScope& scope, MeshLevel level, LiveTool tool, const ShapeTools& settings);

/// The same in one press, as one entry. An @p amount of 0 is Circularize's
/// fitted radius.
ToolRefusal RunShape(const ElementScope& scope, MeshLevel level, LiveTool tool, const ShapeTools& settings,
                     f32 amount);

/// What @p tool was applied at, for it to open at next.
void KeepShapeAmount(ShapeTools& settings, LiveTool tool, f32 amount);

/// `EditSession::State<ShapedCircle>()`: the cylinder an open Circularize goes
/// round, which its gizmo is. It is the first circle's, whose radius is the
/// amount.
struct ShapedCircle {
    Vector3f center{0, 0, 0};
    Vector3f normal{0, 0, 1};
    f32 low = 0.0f, high = 0.0f; ///< How far the points on it reach along it, from the centre.
    f32 fitted = 0.0f;           ///< The radius that fits.
    u32 count = 0;               ///< The circles and arcs made, a Live Symmetry copy's not counted.
    Vector3f stand{0, 0, 0};     ///< Where on it its gizmo stands, and it turns about.
    std::vector<HeldCircle> middles; ///< Each circle's, as it is before the move.
    ShapeTools settings;         ///< What it was planned with: the last that could be.
};

/// @p way turned onto the model's axis it is nearly along, or, with a
/// @p stepDegrees, to a whole number of steps round and up. Unit.
Vector3f SettledAxis(const Vector3f& way, f32 stepDegrees);
/// The cylinder put along @p way by hand, or on the model's axis it is along.
void AimCircle(ShapeTools& settings, const Vector3f& way);
/// Turned from here on, @p circle turns about where it stands.
void HoldCircle(ShapeTools& settings, const ShapedCircle& circle);
/// The cylinder along @p axis, where the circles fit along it.
void ChooseCircleAxis(ShapeTools& settings, CircleAxis axis);
/// The cylinder back where the circles fit by themselves.
void ReleaseCircle(ShapeTools& settings);

/// The way an open Solidify's thickness goes, near @p from: off the sheet's own
/// point there, @p perAmount of it for each unit of the thickness.
struct ThicknessArrow {
    Vector3f origin{0, 0, 0};
    Vector3f direction{0, 0, 1};
    f32 perAmount = 1.0f;
};
ThicknessArrow ThicknessArrowOf(const LiveGesture& open, const Vector3f& from);

} // namespace whiteout::flakes::edit

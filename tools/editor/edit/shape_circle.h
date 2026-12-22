#pragma once

// ============================================================================
// Circularize (EDIT_MODE_MODELLING_DESIGN.md §5.11): what the selection is,
// seen along an axis, made round about it.
//
// The axis says what becomes round. A loop that goes round it is a circle; a
// band of polygons that bends about it is an arc for each of its rows; a run
// with two ends is an arc. Without one each loop has the way it faces.
//
// Device-free.
// ============================================================================

#include "edit/shape_settings.h"
#include "edit/shape_tools.h"
#include "edit/shape_tools_shared.h"

#include <functional>
#include <optional>
#include <utility>

namespace whiteout::flakes::edit::shape_detail {

/// What one opening of Circularize shares over its meshes.
struct CirclesPlanned {
    ShapedCircle found;
    /// The line they all go round, a point and its way, when they share one.
    std::optional<std::pair<Vector3f, Vector3f>> line;
    /// Why the parts it left were left, or it refused.
    ViewerRefusal left = ViewerRefusal::NeedsLoop;
};

/// Circles made of @p set, the amount their radius: the first one's, against
/// which the others keep their size. @p copied says whether a place is in a Live
/// Symmetry copy's part: what is there follows the source's, and is not counted.
Shaped PlanCircles(const wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings,
                   const std::function<bool(const Vector3f&)>& copied, CirclesPlanned& planned);

} // namespace whiteout::flakes::edit::shape_detail

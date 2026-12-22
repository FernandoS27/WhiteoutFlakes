#pragma once

// What the shaping tools share (shape_tools.cpp, shape_circle.cpp): a mesh read
// as points, the runs a selection makes, and a plan that only moves points.

#include "edit/element_edits.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/skinning/points.h>

#include <map>
#include <set>
#include <vector>

namespace whiteout::flakes::edit::shape_detail {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

/// A mesh's points -- coincident UV copies are one -- and what joins them.
struct ShapeGraph {
    skinning::PointTable points;
    std::vector<Vector3f> pos;
    std::vector<std::vector<u32>> adjacent;
    std::vector<std::vector<u32>> alongBorder; ///< Empty off the border.

    explicit ShapeGraph(const wem::Mesh& mesh);

    bool OnBorder(u32 p) const {
        return !alongBorder[p].empty();
    }
};

/// What a plan comes back with: the plan, and why there is none where the
/// library has no word for it.
struct Shaped {
    geom::ModelPlan plan;
    ViewerRefusal why = ViewerRefusal::None;
};
Shaped Refused(ViewerRefusal why);

/// Every vertex of @p point taken to `base + amount * direction`.
void Take(geom::ModelPlan& plan, const skinning::PointTable& points, u32 point, const Vector3f& base,
          const Vector3f& direction);
/// The plan of a tool that only moves points: the rows it touches.
void CloseMoves(const wem::Mesh& mesh, geom::ModelPlan& plan);

/// Points joined end to end, in order; a loop's first is not repeated.
struct Chain {
    std::vector<u32> points;
    bool closed = false;
};
/// Per point, the ones it is joined to.
using Links = std::map<u32, std::set<u32>>;

/// What @p set joins: its edges, the outline of its polygons, or the edges
/// between its vertices.
Links LinksOf(const wem::Mesh& mesh, const skinning::PointTable& points, const geom::ElementSet& set);
/// The runs @p links make. @p rest takes the points of each part that is none:
/// one that branches or crosses, and so has no order, and one too short.
std::vector<Chain> ChainsOf(const Links& links, std::vector<std::vector<u32>>& rest);

} // namespace whiteout::flakes::edit::shape_detail

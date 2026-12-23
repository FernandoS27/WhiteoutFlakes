#pragma once

// What a click in the Skin workspace would take beyond one point: the way a
// Shift-click walks to it (EDIT_MODE_REFINEMENT_PLAN.md §7.1), the loops and
// rings through a selection, and the outline of a face, an island or a mesh
// under the pointer. No device and no ImGui: the overlay projects what comes
// back.

#include "edit/skin_pick.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// The shortest way over the points' shared edges from the nearest of @p from
/// to @p to, by its length at @p positions (per vertex): its points in order,
/// both ends in. Empty where nothing joins them.
std::vector<u32> PointPath(const wem::skinning::PointTable& points, std::span<const Vector3f> positions,
                           std::span<const u32> from, u32 to);

/// Every point of the edge loops -- the rings, with @p ring -- through the
/// edges of @p mesh whose two ends are both in @p selected, a sorted list of
/// points. Sorted; empty where no two of them share an edge. A triangulated
/// mesh is walked over the quads it was cut from, as the Mesh levels walk it.
std::vector<u32> PointLoops(const wem::Mesh& mesh, const wem::skinning::PointTable& points,
                            std::span<const u32> selected, bool ring);

/// The triangles one click takes, by the edges between them.
struct SkinShape {
    struct Edge {
        u32 a = 0, b = 0;                 ///< Vertices of the mesh.
        u32 first = 0;                    ///< The triangle it was met in.
        u32 second = wem::kInvalidIndex;  ///< The one across it, none at a border.
    };
    std::vector<Edge> edges;
    std::vector<u8> taken; ///< Per triangle of the mesh's cast: whether it is one of them.

    bool Empty() const {
        return edges.empty();
    }
};

/// What @p hit takes under @p mode, nothing for `SkinPickMode::Point`. Edges
/// are matched by point, so a texture seam is not a border.
SkinShape ShapeOfHit(const SkinCast& cast, const wem::skinning::PointTable& points, const SkinHit& hit,
                     SkinPickMode mode);

/// @p shape's outline as the eye sees it, in document space: the edges with
/// the shape in sight on one side of them and something else, or nothing, on
/// the other. So a fold inside it draws no line, nor does what another surface
/// hides. @p eye and @p along are `PointVisible`'s.
std::vector<std::array<Vector3f, 2>> SeenOutline(const SkinShape& shape, const SkinCast& cast, u32 mesh,
                                                 const Vector3f& eye, const Vector3f& along = {});

} // namespace whiteout::flakes::edit

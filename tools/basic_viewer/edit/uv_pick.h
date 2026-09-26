#pragma once

// ============================================================================
// The UV window's pick (EDIT_MODE_UV_DESIGN.md §10.2): what is under the
// pointer, or inside a marquee or a lasso, in UV space, at the workspace's
// level.
//
// Two rules the element pick does not have. A seam vertex is two UV vertices
// in one place when the two islands still meet there, so the one picked is the
// wedge of the island under the pointer. And a stack -- islands with the same
// UVs, the corpus's mirror twins -- is one thing under the pointer, so the
// Island level picks it whole.
//
// The 3D view's pick lives here too, over the element levels' casts: the same
// four levels, and Auto's rule for which of them a click takes.
//
// Device-free.
// ============================================================================

#include "edit/element_pick.h"
#include "edit/uv_edit.h"

#include <whiteout/models/wem/geometry/uv/islands.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One mesh in UV space, as the window draws it.
struct UvPickTarget {
    u32 mesh = wem::kInvalidIndex;
    /// Per wedge: where it is, and its corners.
    std::vector<Vector2f> wedgeUv;
    /// Per UV edge: the island's side (a halfedge id) and its two wedges.
    std::vector<u32> edgeHalfedge;
    std::vector<u32> edgeWedges;
    /// Per face slot: its wedges in loop order, `faceWedges[faceOffsets[f] ..]`,
    /// empty for a deleted face.
    std::vector<u32> faceOffsets;
    std::vector<u32> faceWedges;
    /// The islands, and per island the stack it is in (an island alone is its
    /// own stack).
    wem::geom::uv::UvIslands islands;
    std::vector<u32> stackOf;
};

/// The side that names @p h's UV edge: an edge the UVs cut is two UV edges,
/// one per side; one they do not is one, named by its lower halfedge. What
/// every UV edge in a selection is spelled as, so a run is never counted twice.
u32 UvEdgeSide(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands, u32 h);

/// @p view's target in @p set, for @p mesh.
UvPickTarget MakeUvPickTarget(const wem::Mesh& view, u32 set, u32 mesh);

/// What a pick found: every element it selects, in the view's numbering at the
/// level's kind (corners, halfedges or faces), and the one clicked.
struct UvPickResult {
    u32 mesh = wem::kInvalidIndex;
    std::vector<u32> elements;
    u32 primary = wem::kInvalidIndex;

    bool empty() const {
        return elements.empty();
    }
};

/// The pick under @p point (UV space). @p dotPx and @p edgePx are the reaches
/// in pixels and @p pixelsPerUv the window's zoom.
UvPickResult PickUvAt(std::span<const UvPickTarget> targets, const Vector2f& point, f32 dotPx, f32 edgePx,
                      f32 pixelsPerUv, UvLevel level);

/// Everything inside @p polygon (UV space), per mesh: a UV vertex inside; a UV
/// edge whose two ends are; a face all of whose corners are; an island any of
/// whose faces is, whole, with its stack.
std::vector<UvPickResult> PickUvInPolygon(std::span<const UvPickTarget> targets,
                                          std::span<const Vector2f> polygon, UvLevel level);

/// The wedge the 3D view means at @p vertex when the pointer is over @p face:
/// the seam-vertex rule reached through the surface. `kInvalidIndex` when the
/// face has no corner there.
u32 WedgeThroughFace(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands, u32 face, u32 vertex);

// ---- The 3D view (EDIT_MODE_UV_REDESIGN.md §6.4, §14.4) -----------------------------

/// The kind a click takes. With Auto on, a plain click takes an edge within
/// reach, else a face; a modifier never changes the kind, so a selection is
/// never silently converted, and a held level is held.
UvLevel ClickLevel(UvLevel current, bool autoLevel, bool modifier, bool edgeInReach);

/// One mesh as the 3D view picks it: its prepared view, points and UV target.
struct UvViewMesh {
    const wem::Mesh* view = nullptr;
    const wem::skinning::PointTable* points = nullptr;
    const UvPickTarget* target = nullptr;
};

/// What the 3D view takes at @p level (never Auto's choice; see `ClickLevel`):
/// a UV vertex by the seam-vertex rule, the UV edge on the side under the
/// pointer, a face, an island. A double-click takes the edge's loop at the Edge
/// level and the connected part at the others -- the Mesh levels' own gesture.
/// @p meshes is by mesh index.
UvPickResult PickUvInView(std::span<const PickTarget> targets, const PickView& view,
                          std::span<const UvViewMesh> meshes, UvLevel level, bool doubleClick);

/// Everything a marquee or a lasso (@p polygon, NDC, y up) holds at @p level,
/// per mesh, through the element levels' own polygon pick: whole islands at
/// the Island level, and a mesh edge as its UV edges.
std::vector<UvPickResult> PickUvInViewPolygon(std::span<const PickTarget> targets, const PickView& view,
                                              std::span<const UvViewMesh> meshes, UvLevel level,
                                              std::span<const Vector2f> polygon);

/// @p edges (mesh edges) as the UV edges a selection names: one per side with
/// a face, spelled by `UvEdgeSide`.
std::vector<u32> UvSidesOfEdges(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands,
                                std::span<const u32> edges);

/// The Edge level's double-click in the window (R§6.3), from the UV edge
/// @p side: on an island's border, the run of that border all round; inside
/// an island, the grid line through quads, both ways, to a vertex that is not
/// four quads of the island. Sides as `UvEdgeSide` spells them.
std::vector<u32> UvLoopInWindow(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands, u32 side);

} // namespace whiteout::flakes::edit

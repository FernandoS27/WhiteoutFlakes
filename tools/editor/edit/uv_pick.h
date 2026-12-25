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
    /// Counted over every session. `serial` moves with any change to the target;
    /// `made` is the build its numbering and its edges' states are from, which a
    /// drag that only moves points keeps (`MoveUvPickTarget`).
    u64 serial = 0;
    u64 made = 0;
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
    /// Per mesh edge, how both views draw it (EDIT_MODE_UV_AUDIT.md U4): cut,
    /// marked, and a mark no solve has opened yet, which draws dashed.
    enum EdgeState : u8 { kEdgeBorder = 1, kEdgeCut = 2, kEdgeMarked = 4, kEdgePending = 8 };
    std::vector<u8> meshEdges;
    /// Per face slot, its UV edges (indices into `edgeHalfedge`) in loop
    /// order, beside `faceWedges` at the same offsets.
    std::vector<u32> faceEdges;
    /// A uniform grid over the faces' UV bounds (EDIT_MODE_UV_AUDIT.md W2):
    /// per cell, the faces whose bounds meet it, ascending, so a pick reads
    /// the few faces near the pointer rather than every face. Empty reads as
    /// one cell holding everything.
    Vector2f gridLow{0.0f, 0.0f};
    f32 gridCell = 1.0f;
    u32 gridColumns = 0;
    u32 gridRows = 0;
    std::vector<u32> gridOffsets;
    std::vector<u32> gridFaces;
    /// Twins (EDIT_MODE_UV_AUDIT.md S2): per face slot, UV edge and wedge, the
    /// next of the same element in the other islands of its stack -- the same
    /// UV corners, the same two ends, the same point, as `FindStacks` matches
    /// points -- round a ring back to itself; itself when it has none.
    std::vector<u32> faceTwin;
    std::vector<u32> edgeTwin;
    std::vector<u32> wedgeTwin;

    u8 EdgeStateOf(u32 edge) const {
        return edge < meshEdges.size() ? meshEdges[edge] : u8{0};
    }
};

/// Whether the corners either side of interior mesh edge @p edge hold the same
/// UVs at both ends: a mark there has not yet been cut by a solve.
bool UvSidesAgree(const wem::Mesh& view, u32 set, u32 edge);

/// A mark waiting for Unwrap (R§4.5, EDIT_MODE_UV_AUDIT.md U4): marked, one
/// island either side, and both sides still agreeing -- a slit no solve has
/// opened. A mark between two islands already separates them, and is a cut;
/// one whose sides share their wedges at both ends (a slit touching no border
/// and no other mark) cuts nothing a solve could open, and waits for nothing.
bool UvMarkPending(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands, u32 set, u32 edge);

/// The side that names @p h's UV edge: an edge the UVs cut is two UV edges,
/// one per side; one they do not is one, named by its lower halfedge. What
/// every UV edge in a selection is spelled as, so a run is never counted twice.
u32 UvEdgeSide(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands, u32 h);

/// @p view's target in @p set, for @p mesh.
UvPickTarget MakeUvPickTarget(const wem::Mesh& view, u32 set, u32 mesh);
/// @p target brought to where @p view has it now, @p corners of which took other
/// UVs: what making it again would give, without looking at an edge that has no
/// moved corner. False, with nothing written, where the move joined or parted two
/// sides of an edge: the islands may be others then.
bool MoveUvPickTarget(UvPickTarget& target, const wem::Mesh& view, std::span<const u32> corners);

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
/// in pixels and @p pixelsPerUv the window's zoom. The targets by pointer, as
/// the window holds the session's cached ones, or by value. @p shown, per
/// target, the islands Isolate leaves on screen (EDIT_MODE_UV_AUDIT.md
/// §4.2); empty, or empty for a target, is every island.
UvPickResult PickUvAt(std::span<const UvPickTarget* const> targets, const Vector2f& point, f32 dotPx, f32 edgePx,
                      f32 pixelsPerUv, UvLevel level, std::span<const std::vector<u8>> shown = {});
UvPickResult PickUvAt(std::span<const UvPickTarget> targets, const Vector2f& point, f32 dotPx, f32 edgePx,
                      f32 pixelsPerUv, UvLevel level);

/// The ring of twins @p element is in at @p level (a face; a UV edge's side; a
/// corner of a wedge; at the Island level any face of it), one element per
/// twin in the pick's own spelling -- a face, a side, a wedge's first corner,
/// an island's first face -- starting with @p element's own.
std::vector<u32> UvTwinRing(const UvPickTarget& target, UvLevel level, u32 element);
/// @p pick widened to every twin of what it took: the window's click, which
/// takes the arm on both sides of a mirrored stack (S2). The primary stays. An
/// island's pick is its stack already.
void AddUvTwins(UvPickResult& pick, const UvPickTarget& target, UvLevel level);
/// What selecting @p element alone takes at @p level: a face, a side, every
/// corner of a wedge, an island's faces -- one twin, as Alt+click takes it.
std::vector<u32> UvElementsOf(const UvPickTarget& target, UvLevel level, u32 element);

/// What @p polygon (UV space) crosses, per mesh: a UV vertex inside; a UV edge
/// or a face with any part inside; an island any of whose faces has, whole,
/// with its stack.
std::vector<UvPickResult> PickUvInPolygon(std::span<const UvPickTarget* const> targets,
                                          std::span<const Vector2f> polygon, UvLevel level,
                                          std::span<const std::vector<u8>> shown = {});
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

/// Auto's edge reach (EDIT_MODE_UV_AUDIT.md S3): @p maxPx, or a third of the
/// inradius, in pixels, of the face under the pointer when that is less -- so
/// a click on a dense mesh takes the face, and zooming in brings edges back.
/// In the window at @p point (UV space, @p pixelsPerUv the zoom)...
f32 UvAutoEdgeReach(std::span<const UvPickTarget* const> targets, const Vector2f& point, f32 pixelsPerUv,
                    f32 maxPx, std::span<const std::vector<u8>> shown = {});

/// What the 3D view takes at @p level (never Auto's choice; see `ClickLevel`):
/// a UV vertex by the seam-vertex rule, the UV edge on the side under the
/// pointer, a face, an island. A double-click takes the edge's loop at the Edge
/// level and the connected part at the others -- the Mesh levels' own gesture.
/// @p meshes is by mesh index.
UvPickResult PickUvInView(std::span<const PickTarget> targets, const PickView& view,
                          std::span<const UvViewMesh> meshes, UvLevel level, bool doubleClick);

/// The same in a 3D view, over @p face of @p view as @p target's cast stands:
/// Normals' Auto takes its edges by it too.
f32 FaceEdgeReach(const PickTarget& target, const wem::Mesh& view, u32 face, const PickView& at, f32 maxPx);
/// ...and in the 3D view, over the face the pointer's ray hits.
f32 ViewAutoEdgeReach(std::span<const PickTarget> targets, const PickView& view, std::span<const UvViewMesh> meshes,
                      f32 maxPx);
/// Auto's most in the 3D view: past it a click takes the face. Tighter than
/// the Edge level's own reach (`kPickEdgePixels`), which has no face to give
/// way to.
inline constexpr f32 kUvAutoEdgePixels = 6.0f;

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
/// an island, the Mesh levels' loop through the edge (`geom::EdgeLoop`, over
/// triangles too), both ways, as far as it stays inside the island. Sides as
/// `UvEdgeSide` spells them.
std::vector<u32> UvLoopInWindow(const wem::Mesh& view, const wem::geom::uv::UvIslands& islands, u32 side);

} // namespace whiteout::flakes::edit

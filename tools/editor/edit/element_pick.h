#pragma once

// ============================================================================
// The element levels' pick (EDIT_MODE_MODELLING_DESIGN.md §4.4): one cast per
// prepared mesh, built from `TriangulateFace` and a `TriangleBvh` as Skin's
// cast is, and at rest, so the drawn positions are the stored ones.
//
// Every answer is in the PREPARED view's numbering: a vertex is a point (a
// twin the weld kept apart comes with it), an edge is a topology edge (a seam
// is one edge, and a diagonal is never one), a polygon is a face slot.
//
// Device-free.
// ============================================================================

#include "edit/element_selection.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/bvh.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/skinning/points.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One prepared mesh's triangles, as they are drawn, and the tree over them.
struct ElementCast {
    std::vector<Vector3f> positions;  ///< The view's positions, at rest, in document space.
    /// A number no other shape has had, taken when the cast is built or refit:
    /// what an answer made from the view is kept against.
    u64 stamp = 0;
    wem::geom::TriangleBvh bvh;
    std::vector<u32> triangleFace;   ///< Per triangle: the view's face slot.
    std::vector<u32> triangleVertex; ///< Three per triangle: view vertex ids.
    /// Every edge of the view: its two vertices, and whether it is a border.
    std::vector<u32> edgeVertex;     ///< Two per edge, in the view's edge order.
    std::vector<u8> edgeBorder;
    /// Every drawn diagonal (§2.3): a side of a polygon's triangle that is no
    /// edge of the view. Two vertices each, and the face they cut.
    std::vector<u32> diagonalVertex;
    std::vector<u32> diagonalFace;
    /// Per face slot, the edges round it: `faceEdges[faceEdgeFirst[f] ..
    /// faceEdgeFirst[f + 1])`. What the pointer on a face picks from.
    std::vector<u32> faceEdgeFirst;
    std::vector<u32> faceEdges;
    std::vector<u8> visiblePoints; ///< Empty for an unfiltered cast.
    /// Per face slot, one a ray stops at and no pick takes (`SourceCast`).
    std::vector<u8> lockedFaces;

    bool Empty() const {
        return triangleFace.empty();
    }
};

/// The cast of @p view, which must have its connectivity built.
ElementCast BuildElementCast(const wem::Mesh& view);
ElementCast VisibleCast(const ElementCast& source, const wem::skinning::PointTable& points,
                        std::span<const u8> hiddenFaces);
/// @p source with @p lockedFaces, and what only they touch, left out of every
/// pick. They still hide what is behind them: Live Symmetry's copies.
ElementCast SourceCast(const ElementCast& source, const wem::skinning::PointTable& points,
                       std::span<const u8> lockedFaces);
/// Per point, edge or face of @p level, one no pick over @p cast takes: what a
/// path may not cross. Empty for a cast nothing was left out of.
std::vector<u8> Unpickable(const ElementCast& cast, MeshLevel level);
/// Its positions moved and nothing else: the tree is refit, not rebuilt.
void RefitElementCast(ElementCast& cast, const wem::Mesh& view);
/// The same to @p positions, one a vertex: where a pose puts the view.
void RefitElementCast(ElementCast& cast, std::span<const Vector3f> positions);

/// One prepared mesh, as the pick reads it.
struct PickTarget {
    u32 mesh = wem::kInvalidIndex;
    const wem::skinning::PointTable* points = nullptr;
    const ElementCast* cast = nullptr;
};

/// Where the pointer is and how the view projects (render space).
struct PickView {
    Matrix44f documentToRender = Matrix44f::identity();
    Matrix44f viewProjection = Matrix44f::identity(); ///< Row vectors: render -> clip.
    Vector2f viewport{1.0f, 1.0f};                    ///< Pixels.
    Vector2f pointer{0.0f, 0.0f};                     ///< Pixels from the viewport's corner.
    Vector3f origin{0, 0, 0};                         ///< The pointer's ray.
    Vector3f direction{0, 0, 1};
    Vector3f eye{0, 0, 0};                            ///< The camera, in render space.
    /// The view's direction there, unit, where the view is orthographic and a
    /// point is seen along it rather than from the eye; zero otherwise.
    Vector3f sight{0, 0, 0};
    /// Select Through (§4.4): nothing the surface hides is skipped.
    bool through = false;
    /// The cage is drawn through the surface (the viewport's Backfaces), so a
    /// hidden element is in sight too and is not passed over for a shown one.
    bool xray = false;
};

/// What a pick found, in the prepared view's numbering.
struct ElementPick {
    u32 mesh = wem::kInvalidIndex;
    u32 element = wem::kInvalidIndex; ///< A point, an edge or a face slot.
    f32 pixels = 0.0f;                ///< How far from the pointer, where that decided it.
    bool Hit() const {
        return mesh != wem::kInvalidIndex;
    }
};

/// A visible point within this many pixels beats the surface under the pointer.
inline constexpr f32 kPickVertexPixels = 8.0f;
/// The nearest edge within this many pixels is picked.
inline constexpr f32 kPickEdgePixels = 8.0f;

// Every pick near the pointer (§4.4) ranks the same way: the nearest element
// in sight within reach; else, with the pointer on the surface, the nearest of
// the face under it, however far; else, under Select Through, the nearest
// hidden one within reach. With the cage drawn through the surface (`xray`) a
// hidden element is in sight too, and loses only a tie to a shown one.

/// The point under the pointer: the ranking above, over points.
ElementPick PickVertex(std::span<const PickTarget> targets, const PickView& view);
/// Snap to Vertex's reach (§5.3): the Vertex pick's, raised by two pixels.
inline constexpr f32 kSnapPixels = kPickVertexPixels + 2.0f;

/// Snap to Vertex's target (§5.3): the visible point nearest the pointer
/// within `kSnapPixels`, skipping every point with a member in
/// @p moving[mesh] (sorted vertex lists: the points being dragged). Its
/// position, in document space, is written to @p at.
ElementPick PickSnapPoint(std::span<const PickTarget> targets, const PickView& view,
                          std::span<const std::vector<u32>> moving, Vector3f& at);

/// The edge under the pointer: the ranking above, over edges, an edge in sight
/// where it is nearest; with @p bordersOnly, over border edges alone.
ElementPick PickEdge(std::span<const PickTarget> targets, const PickView& view, bool bordersOnly);
enum class SnapFeature { Vertex, Edge, Midpoint, FaceCenter, Surface };
bool PickFeature(std::span<const PickTarget> targets, const PickView& view,
                 std::span<const std::vector<u32>> moving, SnapFeature feature, Vector3f& at);
struct CutPick {
    ElementPick hit;
    bool vertex = false;
    bool midpoint = false;
    f32 t = 0.5f;
};
CutPick PickCutTarget(std::span<const PickTarget> targets, const PickView& view, f32 dpi,
                      u32 divisions = 0);

/// The face of the hit triangle, and where on it the ray lands (document
/// space) in @p at when given.
ElementPick PickPolygon(std::span<const PickTarget> targets, const PickView& view, Vector3f* at = nullptr);
/// Turn's pick (§3.4): the ranking above, over diagonals. `element` is its
/// index in the cast's diagonal list.
ElementPick PickDiagonal(std::span<const PickTarget> targets, const PickView& view);

/// One mesh's share of a marquee or a lasso.
struct ElementRegion {
    u32 mesh = wem::kInvalidIndex;
    std::vector<u32> elements; ///< Sorted: points, edges or faces.
};

/**
 * @brief The marquee and the lasso (§4.4), crossing as 3ds Max's is. @p polygon
 * is in NDC, y up.
 *
 * - Vertex: every point with a member projecting inside;
 * - Edge and Border: every edge (border edge) with any part inside;
 * - Polygon: every face with any part inside.
 * Unless `through`, what the surface hides is left out: a point, an edge where
 * it is inside, a face no ray through the region sees first (or, finer than
 * the rays, whose centre is hidden).
 */
std::vector<ElementRegion> PickElementsInPolygon(std::span<const PickTarget> targets, const PickView& view,
                                                 MeshLevel level, std::span<const Vector2f> polygon);

} // namespace whiteout::flakes::edit

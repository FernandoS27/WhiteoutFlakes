#pragma once

// ============================================================================
// The Skin workspace's pick (EDIT_MODE_SKIN_DESIGN.md §3.5, §3.6): the Mesh
// workspace's ray cast with one change — the triangles are POSED, not the
// document's rest positions.
//
// In this workspace the model is usually posed, and a stroke has to land where
// the mesh is drawn. The posed position is `Σ w_i · p · M_i`, row-vector, as
// the renderer skins, over the WRITTEN influences (§12.3), because those are
// what the picture uses. At rest every skin matrix of a `PivotRelative` rig is
// the identity, so the posed positions are the stored ones and the cast is
// exactly the Mesh workspace's.
//
// The posed triangles sit in a `geom::TriangleBvh`, refit when the pose or the
// weights move them and rebuilt when the triangle set changes. Hover, the
// marquee, the visibility test and (later) the brush all query it.
//
// The cast answers in POINTS (§3.2), never raw vertices: a UV seam gives one
// position two or three vertices, and painting one side would open the seam.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/bvh.h>
#include <whiteout/models/wem/skinning/points.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What a click and a marquee select (§3.3).
enum class SkinPickMode : u8 { Point = 0, Face, Island, Mesh };

/// Where the model is posed, as the cast sees it (§3.5, §11.2).
///
/// Empty is Rest, which is where the workspace opens: no skin matrices means
/// every vertex stays where the document put it, and `written` is then beside
/// the point. The pose strip fills both, and bumps @ref key so the cast refits.
struct SkinPose {
    /// Per node, its skin matrix — identity at rest for a `PivotRelative` rig,
    /// as `boneWorldMatrices` and `PoseAt` produce them.
    std::vector<Matrix44f> skin;
    /// Per mesh, per vertex, what the FILE binds (`MdxConverter::writtenSkin`).
    /// A mesh with an empty entry is posed by its own influences instead.
    std::vector<std::vector<std::vector<wem::geom::Influence>>> written;
    /// Bumped whenever either moves. The cast refits when it changes.
    u32 key = 0;

    bool Rest() const {
        return skin.empty();
    }
};

/// One mesh's posed triangles and the tree over them.
struct SkinMeshCast {
    /// Per vertex, where the pose puts it, in DOCUMENT space — the ray is taken
    /// in rather than every vertex out, as the Mesh pick does.
    std::vector<Vector3f> posed;
    wem::geom::TriangleBvh bvh;
    /// Per BVH triangle: the document face it came from (an n-gon fans into
    /// several) and its three vertices.
    std::vector<u32> triangleFace;
    std::vector<u32> triangleVertex; ///< Three per triangle.

    bool Empty() const {
        return triangleFace.empty();
    }
};

/**
 * @brief The posed triangles of every pickable mesh, kept across frames.
 *
 * `Update` rebuilds a mesh whose topology moved and refits one whose pose or
 * weights did. A mesh that is not pickable is dropped, so nothing pays for a
 * hidden LOD.
 */
class SkinCast {
public:
    /// @p pickable is the Mesh workspace's filter (§3.5), one byte per mesh.
    /// @p numbering is the session's mesh numbering: a change rebuilds every
    /// mesh. @p topology and @p positions are each mesh's counters
    /// (EDIT_MODE_MODELLING_DESIGN.md §7.2): a topology move rebuilds that
    /// mesh, a positions move refits it. Empty spans read 0.
    /// Returns whether anything was built or refit.
    bool Update(const wem::Model& model, std::span<const u8> pickable, const SkinPose& pose, u32 numbering,
                std::span<const u32> topology, std::span<const u32> positions);
    /// Drop everything: what leaving the workspace does.
    void Clear();

    const SkinMeshCast& Of(u32 mesh) const;
    /// The meshes it holds, in index order.
    u32 MeshCount() const {
        return static_cast<u32>(meshes_.size());
    }
    bool Ready(u32 mesh) const;

private:
    std::vector<SkinMeshCast> meshes_;
    std::vector<u8> built_; ///< Per mesh: whether it is in.
    u32 topology_ = ~0u; ///< The mesh numbering the set was built at.
    /// Per mesh, the counters it was built and refit at.
    std::vector<u32> meshTopology_;
    std::vector<u32> meshPositions_;
    /// The pickable set the trees were built over: a mesh entering or leaving it
    /// changes the triangle set, which is a rebuild rather than a refit (§3.6).
    u32 builtKey_ = ~0u;
    u32 poseKey_ = ~0u;
};

/// What a cast found.
struct SkinHit {
    u32 mesh = wem::kInvalidIndex;
    u32 face = 0;                     ///< The document face; an n-gon's fan names it.
    u32 point = wem::kInvalidIndex;   ///< The point nearest the pointer on that face (§3.2).
    u32 vertex = wem::kInvalidIndex;  ///< One member of it: what the selection holds.
    Vector3f position{0, 0, 0};       ///< Where the ray met the face, in document space.
    f32 distance = 0.0f;              ///< Along the ray.

    bool Hit() const {
        return mesh != wem::kInvalidIndex;
    }
};

/// The nearest posed face @p origin + t · @p direction (RENDER space, t > 0)
/// hits. @p documentToRender is `DocumentToRender` of the actor on screen; the
/// ray is taken into document space through its inverse, as the Mesh pick does.
SkinHit PickSkin(const wem::Model& model, const SkinCast& cast,
                 std::span<const wem::skinning::PointTable> points,
                 const Matrix44f& documentToRender, const Vector3f& origin,
                 const Vector3f& direction, std::span<const u8> pickable);

/// What @p hit selects under @p mode (§3.3): the point alone, the hit face's
/// points, the hit island's, or every point of the mesh. Sorted.
std::vector<u32> PointsOfHit(const wem::Model& model, const wem::skinning::PointTable& points,
                             const SkinHit& hit, SkinPickMode mode);

/// Whether @p point of @p mesh is reached by the eye before any face that does
/// not contain it (§3.3), cast against the BVH of every ready mesh. @p eye is in
/// document space. @p from is where along eye-to-point the ray starts, as a
/// fraction: the near plane's crossing, since what lies between the eye and it
/// is clipped away and hides nothing on screen.
///
/// @p along is the view's direction, unit, where the view is orthographic: the
/// point is then seen along it, from the eye's plane, and @p eye is any point
/// of that plane. Zero is a perspective view.
bool PointVisible(const SkinCast& cast, const wem::skinning::PointTable& points, u32 mesh,
                  u32 point, const Vector3f& eye, f32 from = 1e-4f, const Vector3f& along = {});

/// One mesh's share of a region pick.
struct SkinRegionPick {
    u32 mesh = wem::kInvalidIndex;
    std::vector<u32> points; ///< Sorted.
};

/**
 * @brief The marquee and the lasso (§3.3).
 *
 * @p polygon is in NDC, y up, and is a rectangle's four corners for a marquee.
 * A point is caught when a member of it projects inside, in front of the near
 * plane — crossing, as 3ds Max's is. @p mode widens what a caught point drags
 * in with it: its face, its island or its whole mesh; at the Face mode a face
 * with any part inside counts too, unless @p visibleOnly. With @p visibleOnly,
 * a point the surface hides is skipped.
 *
 * @p eye is the camera position in document space, for that test.
 */
std::vector<SkinRegionPick> PickSkinInPolygon(const wem::Model& model, const SkinCast& cast,
                                              std::span<const wem::skinning::PointTable> points,
                                              const Matrix44f& documentToRender,
                                              const Matrix44f& viewProjection,
                                              std::span<const Vector2f> polygon,
                                              std::span<const u8> pickable, SkinPickMode mode,
                                              bool visibleOnly, const Vector3f& eye,
                                              const Vector3f& along = {});

/// The vertices of @p points, over the whole mesh: what the selection holds.
/// Sorted, with no repeats.
std::vector<u32> VerticesOfPoints(const wem::skinning::PointTable& points,
                                  std::span<const u32> selected);

/// The points every vertex of @p vertices belongs to. Sorted. The way back from
/// what the selection holds to what a command walks.
std::vector<u32> PointsOfVertices(const wem::skinning::PointTable& points,
                                  std::span<const u32> vertices);

/// Every point of every island that holds one of @p selected: the Selection
/// group's Islands (EDIT_MODE_SKIN_UX_DESIGN.md §3.3), which turns a click
/// anywhere on a plate into the whole plate. Sorted.
std::vector<u32> IslandsOfPoints(const wem::skinning::PointTable& points,
                                 std::span<const u32> selected);

} // namespace whiteout::flakes::edit

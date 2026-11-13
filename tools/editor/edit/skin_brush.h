#pragma once

// ============================================================================
// The brush (EDIT_MODE_SKIN_DESIGN.md §7.1-7.3): §6's operations applied
// through a footprint, a dab at a time.
//
// Device-free, and free of the cast: a dab is a question about a mesh's points
// and where the pose put them, so it takes the posed positions rather than the
// tree they are held in. That is what lets a gate ask for a dab without a
// device, a camera or a pointer.
//
// The two things a dab has to get right are both about §3.2's points:
//
//  - it is found in POINTS, so a stroke across a UV seam writes both sides and
//    cannot open it;
//  - **Connected** is a walk over the welded ring rather than a sphere test, so
//    painting an inner thigh does not reach the other leg, which is inside the
//    sphere but not on the surface under the pointer.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/skinning/points.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What a dab does to the points it covers (§7.1). Select adds them to the
/// selection instead of writing anything, which is the one mode that is not an
/// operation from §6.
enum class BrushMode : u8 { Add = 0, Subtract, Set, Smooth, Sharpen, Select };

/// How the strength falls from the centre of the dab to its edge (§7.1).
enum class BrushFalloff : u8 { Smooth = 0, Linear, Constant };

/// What the dab is allowed to reach (§7.1).
enum class BrushFootprint : u8 {
    Connected = 0, ///< The points the SURFACE joins to the hit point.
    Through,       ///< Every point in the sphere, whatever it belongs to.
};

/// §7.1's table, as the session keeps it. The radius is in screen pixels, so a
/// brush stays the same size on screen as the camera moves; the world radius is
/// found at the dab from the depth of the hit.
struct BrushState {
    BrushMode mode = BrushMode::Add;
    f32 radiusPixels = 40.0f;
    f32 strength = 0.25f;
    f32 target = 1.0f; ///< Set's destination.
    BrushFalloff falloff = BrushFalloff::Smooth;
    BrushFootprint footprint = BrushFootprint::Connected;
    /// Skip a point whose posed normal faces away from the eye.
    bool frontFacesOnly = false;
    /// Mirror every dab through §7.5's maps.
    bool symmetry = false;
    /// Limit(4) after each dab (§6.3), so a stroke cannot leave a point with
    /// more influences than the file or the GPU can hold.
    bool limit = true;
};

/// The points one dab covers, and how strongly it writes each of them: exactly
/// the two spans `skinning::SkinScope` takes.
struct BrushDab {
    std::vector<u32> points;
    std::vector<f32> strength;

    bool empty() const {
        return points.empty();
    }
};

/// The falloff at @p t, the distance from the centre over the radius. 1 at the
/// centre, 0 at the edge, and clamped outside `[0, 1]`.
f32 FalloffAt(BrushFalloff falloff, f32 t);

/**
 * @brief The footprint of one dab (§7.1).
 *
 * @p posed is per VERTEX, where the pose put it (§7.3) — the footprint is
 * found on the mesh as it is drawn, not on the rest positions, because that is
 * where the pointer is.
 *
 * @p normals is per vertex too and may be empty, in which case Front faces only
 * does nothing rather than guessing at a facing.
 *
 * @p seed is the point under the pointer, which Connected walks out from. A
 * Through dab ignores it and takes the sphere whole.
 */
BrushDab DabAt(const wem::skinning::PointTable& points, std::span<const Vector3f> posed,
               std::span<const Vector3f> normals, u32 seed, const Vector3f& centre, f32 radius,
               const BrushState& brush, const Vector3f& eye);

/// The posed normal of every vertex of a mesh, area-weighted over the posed
/// triangles that use it: what Front faces only tests against. @p triangleVertex
/// is three vertex indices per triangle, as `SkinMeshCast` keeps them.
std::vector<Vector3f> PosedNormals(std::span<const Vector3f> posed,
                                   std::span<const u32> triangleVertex);

} // namespace whiteout::flakes::edit

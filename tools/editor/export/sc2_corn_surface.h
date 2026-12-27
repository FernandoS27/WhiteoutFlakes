#pragma once

// ============================================================================
// The surface a StarCraft II `Mesh` shape emits from, cut up for PopcornFX
// (SC2_CORN_EXPORT_DESIGN.md §5.6). An effect rides one node and cannot skin,
// so the triangles go to the bones they follow, one effect a bone, each with
// its share of the emission and a table of triangles in that bone's frame.
//
// The game picks a triangle whatever its size, then rejects points by the red
// of the vertex colours, 32 tries (`SampleMeshSurface`). The tables carry both:
// a triangle stands in one as often as the game would land on it.
//
// Pure: no I/O. The same model cuts the same way.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <vector>

namespace whiteout::flakes {

/// A triangle in the effect's frame, sim units: a corner and the edges from it
/// to the next two in winding order, whose cross product is the game's normal.
struct Sc2SurfaceTriangle {
    Vector3f corner{0, 0, 0};
    Vector3f edge1{0, 0, 0};
    Vector3f edge2{0, 0, 0};
};

/// What of an emitter's surface one effect emits from.
struct Sc2CornSurface {
    /// One as likely as the next, `kSc2SurfaceTriangles` at most. Empty where
    /// the emitter names no surface: it emits from the model's origin.
    std::vector<Sc2SurfaceTriangle> triangles;
    /// This effect's part of the emission.
    f32 share = 1.0f;
    /// The model's origin in the effect's frame, at rest.
    Vector3f modelOrigin{0, 0, 0};
    /// Its bone never moves against the model, whose frame a `Mesh` emitter's
    /// particles fly in (SC2_PARTICLE_RE.md §19).
    bool still = true;
    /// The effect stands at the model's origin and reads where the bone is: its
    /// three axes and its pivot in the model, `kSc2CornSurfaceMade` and the three
    /// made properties after it. The triangles stay the bone's.
    bool told = false;
};

struct Sc2SurfacePart {
    /// The bone it rides, at the bone's pivot.
    u32 node = ::whiteout::models::wem::kInvalidNode;
    Sc2CornSurface surface;
    /// The bone is ever of another size than its rest, and it moves in a way no
    /// sequence's frames tell: by a global loop, or to face the camera.
    bool scales = false;
    bool untold = false;
};

inline constexpr std::size_t kSc2SurfaceTriangles = 256;
inline constexpr std::size_t kSc2SurfaceParts = 8;

/// The surface @p sections (`Sc2ShapeSection` entries) of @p staged, a document
/// staged for Warcraft III, whose nodes rest unturned about their pivots. The
/// heaviest part first; never empty, @p fallback being the node of a model with
/// nothing to emit from.
std::vector<Sc2SurfacePart> Sc2SurfaceParts(const ::whiteout::models::wem::Document& staged, u32 model,
                                            std::span<const u32> sections, u32 fallback);

/// Makes @p surface that of an effect which stands at the model's origin instead
/// of riding the bone.
void StandInModel(Sc2CornSurface& surface);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// Soft selection: how far a transform of the selection reaches past it, and how
// much of the transform each point there takes (EDIT_MODE_MODELLING_DESIGN.md
// §5.8).
//
// One `SoftField` is the shape a selection is weighed over, as the view shows
// it, and `WeighSoft` the weights a setting gives it. The preview on the mesh
// and the drag read the same two, so what is coloured is what moves.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;
enum class MeshLevel : u8;
struct ElementScope;

/// How the influence falls from the selection to the edge of the reach. The
/// first eight are Blender's; Custom is 3ds Max's bubble, shaped by its Pinch
/// and Bubble.
enum class SoftFalloff : u8 { Smooth, Sphere, Root, InverseSquare, Sharp, Linear, Constant, Random, Custom, Count };

/// What "how far" means.
enum class SoftDistance : u8 {
    Surface,  ///< Along the edges: a gap in the mesh stops it.
    Straight, ///< Through the air, whatever lies between.
    View,     ///< Across the picture: how far behind something is does not count.
    Edges,    ///< In edges, however long each is.
    Count,
};

inline constexpr f32 kSoftShapeLimit = 2.0f; ///< Of Pinch and Bubble, either way.
inline constexpr i32 kSoftMostEdges = 100;

/// `EditSession::State<SoftSelection>()`: the Mesh workspace's setting. A tool
/// that moves elements with no hand on a gizmo (`transform`) brings its own.
struct SoftSelection {
    bool on = false;
    /// In the model's units; 0 until it is first turned on, which takes one
    /// from the model's size.
    f32 radius = 0.0f;
    i32 edges = 3; ///< The reach of `SoftDistance::Edges`.
    SoftFalloff falloff = SoftFalloff::Smooth;
    f32 pinch = 0.0f, bubble = 0.0f;
    SoftDistance distance = SoftDistance::Surface;
    /// Straight and View: only what is joined to the selection by edges.
    bool connected = false;
    /// The other meshes on screen, too; along the surface, over the points
    /// where they touch.
    bool acrossMeshes = false;
    /// A point facing away from the selection is reached as any other.
    bool backfacing = true;
    /// The direction the view looks in, in document space: what View measures
    /// across. The overlay keeps it.
    Vector3f sight{0, 0, 0};

    bool operator==(const SoftSelection&) const = default;
};

/// Their catalog keys; a tooltip's is the same with `.tip`.
const char* SoftFalloffKey(SoftFalloff falloff);
const char* SoftDistanceKey(SoftDistance distance);

/// The share of a transform a point takes at @p t of the reach: 1 at the
/// selection (0), nothing at its edge (1). @p point is what Random draws by, so
/// a point keeps its share as long as the mesh keeps its points. Custom leaves
/// 0..1 with a bubble that does.
f32 SoftWeight(const SoftSelection& settings, f32 t, u32 point = 0);

/// Whether @p settings reach any further than the selection itself.
bool Reaches(const SoftSelection& settings);

/// Turns it on or off. On for the first time, the radius is a tenth of the
/// model's size, rounded to a number a hand would type.
void SwitchSoftSelection(EditSession& session, bool on);
/// The radius that first time gives.
f32 SoftRadiusFor(const EditSession& session);
/// The reach a step longer or shorter: a tenth of the radius, or an edge.
void StepSoftReach(SoftSelection& settings, i32 steps);

/// The meshes a selection is weighed over, as the view shows them: every point
/// of each, end to end.
struct SoftField {
    struct Mesh {
        u32 mesh = 0;
        u32 first = 0; ///< Its first point here.
        std::vector<u32> pointOf; ///< Per vertex of its view: a point here.
    };
    std::vector<Mesh> meshes;
    std::vector<Vector3f> position;
    std::vector<Vector3f> normal; ///< Unit; zero where nothing says.
    /// Per point, the points an edge joins it to, and those of other meshes at
    /// its place: `ring[ringOffsets[p] .. ringOffsets[p + 1])`.
    std::vector<u32> ringOffsets;
    std::vector<u32> ring;
    /// Laid out as `ring`: the points it shares a polygon with and no edge. A
    /// step along the surface takes either way over a quad, whichever way it is
    /// cut to be drawn; a step counted in edges takes neither.
    std::vector<u32> acrossOffsets;
    std::vector<u32> across;
    std::vector<u32> seeds;  ///< The selection's points, ascending.
    /// Parallel to `seeds`: which run of joined points it is of, whose centre
    /// Individual Origins turns about.
    std::vector<u32> island;
    std::vector<Vector3f> centres; ///< Per island.
    /// Points nothing reaches: Live Symmetry's copies, which follow the source.
    std::vector<u8> held;
};

/// @p scope's selection at @p level over the meshes it is in, or, with
/// @p acrossMeshes, over every offered one. Empty with nothing selected.
SoftField SoftFieldOf(const ElementScope& scope, MeshLevel level, bool acrossMeshes);

/// What a field's points take of a transform.
struct SoftWeights {
    /// Per point: 1 for the selection's, 0 past the reach.
    std::vector<f32> weight;
    /// Per point, the island of the selected point nearest it; `~0u` for one
    /// with no weight.
    std::vector<u32> island;
    u32 reached = 0; ///< Points with a weight that are not the selection's.
};
SoftWeights WeighSoft(const SoftField& field, const SoftSelection& settings);

/// @p weights as @p mesh's vertices have them; empty when none of it moves.
std::vector<f32> VertexWeights(const SoftField::Mesh& mesh, const SoftWeights& weights);

} // namespace whiteout::flakes::edit

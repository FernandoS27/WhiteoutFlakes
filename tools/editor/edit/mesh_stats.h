#pragma once

// ============================================================================
// What a mesh is, in numbers (MCP_SERVER_PLAN.md M2.5): the Mesh panel's
// Statistics section and the MCP server's `mesh_info` and `validate` read the
// same counts. Device-free.
//
// The surface counts (parts, open borders, non-manifold edges) are taken over
// POINTS, as the weld sees them: a file's mesh split at every UV seam is still
// one closed surface, and says so.
// ============================================================================

#include "edit/derived_value.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

/// An edge of the welded surface: where its two ends are, and the faces that
/// hold it, by their ids (`select`'s `ids` at the mesh's topology_rev).
struct SurfaceEdge {
    Vector3f from;
    Vector3f to;
    std::vector<u32> faces;
};

struct MeshStats {
    u32 vertices = 0;
    u32 faces = 0;
    u32 triangles = 0;
    u32 quads = 0;
    u32 ngons = 0; ///< Faces of five corners or more.
    std::vector<u32> bones; ///< Bones any vertex weighs above 0, ascending.
    u32 uvSets = 0;         ///< The most any of the meshes carries.
    bool tangents = true;   ///< Every mesh carries them.
    u32 unweighted = 0;     ///< Vertices with no influence, in a skinned mesh.
    u32 maxInfluences = 0;
    /// Over points, with `surface`: connected parts, edges with one face,
    /// edges with three or more.
    u32 parts = 0;
    u32 openEdges = 0;
    u32 nonManifoldEdges = 0;
    /// The first @ref kSurfaceEdgesKept of each, with `surface`: where to look.
    std::vector<SurfaceEdge> openAt;
    std::vector<SurfaceEdge> nonManifoldAt;
    static constexpr usize kSurfaceEdgesKept = 32;
    /// What import repaired to make the file's faces one manifold.
    u32 importSplits = 0;
    u32 importDroppedFaces = 0;
};

/// @p meshes of @p model counted together. @p surface also walks the welded
/// surface, which builds each mesh's point table: not a per-frame count.
MeshStats CountMeshes(const wem::Model& model, std::span<const u32> meshes, bool surface);

/// Triangles @p mesh draws as: a polygon of n corners is n - 2.
u32 TriangleCount(const wem::Mesh& mesh);

/// The vertices `toMdx` writes for @p meshes once it splits at seams, through
/// the export's own geoset check.
u32 WrittenVertices(const wem::Document& document, u32 model, std::span<const u32> meshes, wem::ProfileId profile);

/// What a panel says of @p meshes every frame: @ref CountMeshes without the
/// surface, and @ref WrittenVertices for the profile drawn. `Generic` is no
/// `.mdx` profile of its own (C54).
struct MeshNumbers {
    MeshStats stats;
    u32 written = 0;
};
struct MeshNumbersKey {
    u32 generation = 0;
    std::vector<u32> meshes;
    bool operator==(const MeshNumbersKey&) const = default;
};
/// The last ones, while the next are counted beside the frame. With @p held, a
/// drag under way, no count is started.
Shown<MeshNumbersKey, MeshNumbers> LatestMeshNumbers(EditSession& session, const std::vector<u32>& meshes,
                                                     bool held = false);

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// What the exports that build a WEM document from an adapter's own output share
// (d4_wem_export.h, ow_wem_export.h): the explicit-bind node tree, a drawn
// geoset as a mesh, and each sequence sampled from the pose the viewer draws.
//
// Each decides for itself what is shown, what a node is called and what its
// materials are.
// ============================================================================

#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <array>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace whiteout::models::wem {
class Diagnostics;
}

namespace whiteout::flakes::io::adapter_export {

/// @brief @p name, or its first free `name_2`, `name_3`... in @p used, which takes it.
std::string UniqueName(std::string name, std::set<std::string>& used);

/// @brief A node of the document and the adapter's node it is.
struct Node {
    std::string name;
    i32 parent = -1; ///< In the document, always before the node.
    usize source = 0;
    Matrix44f rest = Matrix44f::identity(); ///< Its world at bind, as the adapter has it.
};

/// @brief @p nodes as @p model's tree, bound where they rest.
void BuildNodes(std::span<const Node> nodes, ::whiteout::models::wem::Model& model);

/// @brief A point on node @p parent of @p model, a tree BuildNodes made, at
///        @p local in the node's space; after every node there is. Its index.
u32 AddPoint(::whiteout::models::wem::Model& model, std::string name, u32 parent, const Matrix44f& local);

struct Vertex {
    Vector3f position;
    Vector3f normal;
    Vector4f tangent; ///< `w * cross(N, T)` the bitangent, as WEM's.
    std::array<Vector2f, 3> uvs;
    f32 occlusion = 1.0f; ///< Where Geoset::occluded.
};

/// @brief One drawn geoset, at bind in the model's space.
struct Geoset {
    usize index = 0; ///< The adapter's, for what is said about it.
    std::string name;
    u32 slot = 0;
    u32 uvSets = 1;
    bool occluded = false; ///< Its vertices have an occlusion, which goes in their colour.
    std::span<const Vertex> vertices;
    std::span<const u32> indices;
    const renderer::model::SkinWeightData* skin = nullptr; ///< Null: it follows the root.
    u32 root = 0; ///< The document's node that a vertex without a weight follows.
};

/// @brief @p geoset as a mesh of one section, its vertices welded where they
///        share a place and deform alike. @p nodeOf is the document's node per
///        adapter node, -1 for one left out. False when it has no triangle.
bool BuildMesh(const Geoset& geoset, std::span<const i32> nodeOf, ::whiteout::models::wem::Model& model,
               ::whiteout::models::wem::Diagnostics& diagnostics);

/// @brief The box of @p model and @p document around its meshes.
void SetBounds(::whiteout::models::wem::Model& model, ::whiteout::models::wem::Document& document);

/// @brief The sequences of @p source as BuildClips makes clips of them: its
///        rest first, then the rest of them in their own order.
std::vector<usize> ClipOrder(const renderer::model::IModelSource& source);

/// @brief The clips BuildClips makes of @p source, their names and lengths alone.
std::vector<::whiteout::models::wem::Clip> ClipHeads(const renderer::model::IModelSource& source);

/// What BuildClips samples.
struct Sampling {
    /// Run the source's own pose stages (its bodies and cloth) over each clip,
    /// a looping one once through first.
    bool physics = false;
    /// Clips, by their place in ClipOrder, the caller will drop: made empty,
    /// which leaves the others where they are.
    std::span<const u32> leftOut;
};

/// @brief A clip per sequence of @p source in ClipOrder, sampled at @p fps
///        from the pose @p source evaluates onto @p document's first model,
///        which has @p nodes.
void BuildClips(const renderer::model::IModelSource& source, std::span<const Node> nodes, u32 fps,
                const Sampling& sampling, ::whiteout::models::wem::Document& document,
                ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes::io::adapter_export

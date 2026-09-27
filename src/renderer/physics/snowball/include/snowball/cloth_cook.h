//===----------------------------------------------------------------------===//
// snowball/cloth_cook.h -- mesh -> ClothAsset, Snowball's own cooker.
//
// Domino's cloth consumes a cooked record (cloth.h); Diablo IV builds it offline and ships
// no cooker. This one gives hosts that start from a triangle mesh the same record:
//
//   * particles are the mesh vertices, pinned ones first (a vertex is pinned when flagged or
//     its inverse mass is 0) -- the solver skins [0, firstSimulated) and simulates the rest;
//   * phase 3 (stiffness 1.0 by default) holds the mesh edges, phase 2 (0.9) the pairs of
//     vertices opposite each shared edge; phases 0 and 1 stay empty. Each phase is packed
//     into quads of vertex-disjoint pairs, a short quad repeating its first pair (a repeat
//     reads and writes the same values, so it is inert);
//   * a breadth-first walk from the pinned set over the edges gives every particle its level
//     (the attachment LUT index and the collider batching key), its parent (one hop nearer the
//     pins) and its tether root, with the tether length the rest path length to that root;
//   * each particle's reference frame is the inverse of its rest {T, B, N}, so a cloth at
//     rest reads back identity rotations; T points along its longest edge.
//===----------------------------------------------------------------------===//
#pragma once

#include <array>

#include "snowball/cloth.h"
#include "snowball/alloc.h"

namespace snowball {

struct ClothMeshVertex {
    Vec4 position{};
    f32 inverseMass{1.0f};
    bool pinned{false};
    std::array<i16, 4> bones{};                 // local bones of the 4-way skin
    Vec4 weights{1.0f, 0.0f, 0.0f, 0.0f};
    f32 pullWeight{0.0f};
    f32 skinBlend{0.0f};
};

struct ClothMesh {
    Vector<ClothMeshVertex> vertices;
    Vector<std::array<i32, 3>> triangles;
    Vector<ClothSqt> bind;                 // local bone bind poses
    Vector<i16> boneMap;                   // skeleton bone -> local bone
    Vector<ClothCapsuleDef> capsules;
    Vector<ClothPlaneDef> planes;
    f32 density{1.0f};
};

struct ClothCooked {
    ClothAsset asset;
    Vector<i32> particleOf;                // vertex -> particle
};

/// False when the mesh does not fit the record -- more than 32764 vertices (the padded count is
/// an i16), more than 32767 triangles, a phase whose pairs pass the 16-bit batch index, a
/// triangle index out of range, or an inverse mass that is not finite; `out` is then
/// unspecified.
bool CookCloth(const ClothMesh& mesh, ClothCooked& out);

}  // namespace snowball

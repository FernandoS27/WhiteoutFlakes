#pragma once

// ============================================================================
// Outline ghosts (EDIT_MODE_ANIMATION_NEXT_PLAN.md P5): a ghost pose drawn as
// the mesh's feature edges -- its borders and its creases -- skinned by that
// pose. The edges are found once per mesh; each ghost skins only their ends.
// Device-free: the overlay moves the points to render space and draws them as
// scene lines.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The angle between two faces past which their shared edge is a crease.
inline constexpr f32 kGhostCreaseDeg = 40.0f;

/// @p mesh's feature edges, two vertex ids an edge: every border, every edge
/// three faces or more share, and every edge whose two faces meet at more than
/// @p creaseDeg. Vertices at one position are one, so a UV seam is no border,
/// and a face that repeats another's corners (a two-sided sheet's back) is
/// left out, so the sheet is not a crease everywhere.
std::vector<u32> FeatureEdges(const wem::Mesh& mesh, f32 creaseDeg = kGhostCreaseDeg);

/// The most outline edges a model draws per ghost (P5's budget, measured: 32k
/// edges skin in 0.8 ms a ghost, before they are drawn).
inline constexpr usize kGhostOutlineBudget = 8000;
/// Every mesh's `FeatureEdges` at @p creaseDeg, or at 60 or 80 degrees when the
/// model's total runs past @p budget, the first that fits (the last if none).
std::vector<std::vector<u32>> ModelFeatureEdges(const wem::Model& model, usize budget = kGhostOutlineBudget,
                                                f32 creaseDeg = kGhostCreaseDeg);

/// Of @p edges (per mesh of @p model, as `FeatureEdges` gives them), the ones
/// with an end skinned to a node @p nodes marks (one byte a node), per mesh.
std::vector<std::vector<u32>> OutlineEdges(const wem::Model& model, std::span<const std::vector<u32>> edges,
                                           std::span<const u8> nodes);

/// @p outline's ends where @p skin (per node, `NodePose::skin`) puts them,
/// two points an edge, appended to @p out in document space.
void SkinOutline(const wem::Model& model, std::span<const std::vector<u32>> outline,
                 std::span<const Matrix44f> skin, std::vector<Vector3f>& out);

} // namespace whiteout::flakes::edit

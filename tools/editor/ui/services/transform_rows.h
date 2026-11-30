#pragma once

// The gizmo's rows on the ribbon: Space and Snap, which the Mesh workspace's
// Transform groups draw, and the compact Transform group the Physics workspace
// draws between two groups of its own. A part two workspaces use is a service
// (MAINTAINABILITY_REDESIGN.md §4.2).

namespace whiteout::flakes {

namespace edit {
class EditSession;
struct TransformOptions;
} // namespace edit

namespace transform_rows {

/// The Space and Snap rows Nodes has, for the Mesh workspace's gizmos: the
/// same four spaces, Parent being the bone the selection is bound to.
/// @p spaceTip is Space's tooltip; null has none.
void BuildMeshSpaceRows(edit::TransformOptions& gizmo, bool live, const char* spaceTip = "edit.space.mesh.tip");

/// Move, Rotate and Scale as glyphs beside Space and Snap, so the Physics
/// workspace's Selection, Create and this stay open at 1280
/// (EDIT_MODE_PHYSICS_REDESIGN.md §10).
void BuildCompactTransformGroup(edit::EditSession* session);

} // namespace transform_rows

} // namespace whiteout::flakes

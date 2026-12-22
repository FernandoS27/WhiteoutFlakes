#pragma once

// ============================================================================
// Symmetrize's and Live Symmetry's choices (`ElementTools::symmetry*`) and the
// place their gizmo has been put, as the setting the edit takes, and back again
// (EDIT_MODE_SYMMETRY_DESIGN.md §5.3). Device-free.
//
// The place is a frame. Mirrored, its third axis is square to the first plane
// named and the others follow the model's axes round, so turning it turns every
// plane. Radial, its third axis is the line and its first is where the wedges
// start.
// ============================================================================

#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

/// The model axes the planes choice is square to: one, two or all three.
std::vector<u32> SymmetryAxes(const ElementTools& tools);
/// Which axis of the place is square to @p axis's plane, which is one of them.
u32 SymmetrySlot(const ElementTools& tools, u32 axis);

/// The place the choices start at, through @p origin.
SelectionFrame SymmetryStart(const ElementTools& tools, const Vector3f& origin);
/// What the choices ask for at @p place. Live Symmetry (@p live) always mirrors
/// each wedge: without that no part of one is the source alone.
SymmetrySetting SymmetryAt(const ElementTools& tools, const SelectionFrame& place, bool live);
/// The choices and the place that ask for @p setting, whose form stands at
/// @p form now.
SelectionFrame ReadSymmetry(ElementTools& tools, const SymmetrySetting& setting, const wem::geom::SymmetryForm& form);
/// The source moved to where @p at is: to its side of each plane it is more
/// than @p slack from, or to the wedge it is in.
void KeepWhere(ElementTools& tools, SelectionFrame& place, const Vector3f& at, f32 slack);

} // namespace whiteout::flakes::edit

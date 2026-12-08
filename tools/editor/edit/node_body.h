#pragma once

// ============================================================================
// A node body's own geometry (EDIT_MODE_RIGGING_DESIGN.md §2, §5, §10): the
// sizes a bone's body is drawn at, the frames a stored tip and a record's
// numbers are read in. Shared by the shapes the view draws (node_shapes.h)
// and the handles that size them (shape_handles.h), so a handle stands on
// the line it moves.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <optional>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Half the width of the fin drawn for a bone @p length long, at a node whose
/// marker unit is @p unit. Exposed because the PICKER needs it too: a bone that
/// is drawn twenty pixels wide and clickable within five is a bone that does
/// not respond where it looks like it should.
f32 BoneFinWidth(f32 length, f32 unit);

/// How large one model unit is in @p frame's space: the mean length of its
/// three axes, so a body sized in model units follows the view's scale and
/// the node's own.
f32 FrameScale(const Matrix44f& frame);

/// Half the width @p node's bone body is drawn at, in the frames' space: its
/// own width (EDIT_MODE_RIGGING_DESIGN.md §2) times @p scale, never under a
/// pixel (@p pixel, the world size of one); from its @p length as
/// `BoneFinWidth` has it where it has none. The picker reads it too.
f32 BoneBodyWidth(const wem::Node& node, f32 length, f32 unit, f32 scale, f32 pixel);

/// Render units per the record's at a node: its frame's first row.
f32 FrameUnit(const Matrix44f& m);

/// Any two unit vectors perpendicular to @p axis and to each other.
void PerpendicularBasis(const Vector3f& axis, Vector3f* u, Vector3f* v);

/// One bone body's frame and size: from the joint along `axis` for `length`,
/// `width` across, `height` up, each a half size in the frames' space.
struct BoneBody {
    Vector3f from{0, 0, 0};
    Vector3f to{0, 0, 0};
    Vector3f axis{1, 0, 0};
    Vector3f across{0, 1, 0};
    Vector3f up{0, 0, 1};
    f32 length = 0.0f;
    f32 width = 0.0f;
    f32 height = 0.0f;
};

/// @p node's body from @p from to @p to as the view draws it, at a node framed
/// by @p frame whose marker unit is @p unit and pixel @p pixel: squared against
/// the node's Z, or its Y where the bone runs within a dozen degrees of Z, so
/// the body turns with the bone (RIGGING §5). None for a body with no length.
std::optional<BoneBody> BoneBodyOf(const wem::Node& node, const Matrix44f& frame, const Vector3f& from,
                                   const Vector3f& to, f32 unit, f32 pixel);

/// @p frame without @p node's bind turn (`NodeFrame`): the frame a bone's
/// stored tip was measured in.
Matrix44f TipFrame(const wem::NodeTree& tree, u32 node, const Matrix44f& frame);

/// The node axis a Warcraft III ribbon's span is drawn along: `heightAbove`
/// toward +Y, `heightBelow` toward -Y, the edge the renderer sweeps
/// (`RibbonEmitter::SetState`).
inline const Vector3f kRibbonSpanAxis{0.0f, 1.0f, 0.0f};

} // namespace whiteout::flakes::edit

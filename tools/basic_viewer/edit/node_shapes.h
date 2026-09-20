#pragma once

// ============================================================================
// The Nodes workspace's marker geometry, as world-space lines
// (EDIT_MODE_DESIGN.md §5.2).
//
// A marker used to be a glyph in screen space, drawn over the model whatever
// stood in front of it. A bone that is inside the mesh it drives then reads the
// same as one in front of it, and a rig is a picture of depth. So the bodies
// are real 3D shapes now — an octahedral fin per bone, a dummy's box per
// helper, the collider's own wireframe, a Warcraft III emitter's plane, a
// ribbon's span and a camera with its frustum — submitted to the scene and
// tested against its depth buffer, the way 3ds Max draws the same things.
//
// Device-free on purpose: a `renderer::SceneOverlay` is a pair of vectors, so
// the gate builds exactly the geometry the viewport does rather than a copy of
// it. Nothing here touches ImGui, the camera or an actor — the caller projects,
// this decides what shape goes where.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_emphasis.h"
#include "renderer/scene_overlay.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// One node as the overlay found it. `unit` is the world size of one marker
/// unit at that node — the caller derives it from the camera, so a helper's box
/// keeps its size on screen while a bone keeps its size in the model.
///
/// `frame` is where the node stands now. A collider's vertices are MODEL-space
/// values, so they are placed through the node's rest (`NodeTree::worldBind`)
/// to this frame — the one body that reads the tree as well as the frame.
struct NodeShapeFrame {
    Matrix44f frame = Matrix44f::identity();
    f32 unit = 1.0f;
    bool visible = false;
    /// The view has frozen this node (EDIT_MODE_WHEEL_PLAN.md §3.2): it is
    /// still drawn, in grey, and the caller has already taken it out of the
    /// picking. Here so the colour is decided in one place with the rest.
    bool frozen = false;
    /// How loudly this node is drawn (`node_emphasis.h`). Computed once per
    /// frame by the caller, never worked out again here.
    NodeEmphasis emphasis = NodeEmphasis::Near;
    /// This tier came from the POINTER rather than the selection, so whatever
    /// extra geometry it buys is drawn and NOT handed to the picker
    /// (EDIT_MODE_READABILITY_DESIGN.md §5). Revealing a collider's wireframe
    /// on hover and letting it take the hit test lets the next frame pick a
    /// different node, which hides it again: a two-frame flicker under the
    /// pointer.
    bool hoverPromoted = false;
};

/// One edge of a node's body in world space, kept for the picker. What a user
/// aims at is the drawn body, so the hit area is built from the very lines the
/// scene was handed rather than from a second description that could drift.
struct NodeBodyEdge {
    u32 node = 0;
    Vector3f a{0, 0, 0};
    Vector3f b{0, 0, 0};
};

/// Which way a camera node looks and how its field of view is measured, which
/// the formats disagree on. MDX and M2 aim at the payload's `target` and give a
/// diagonal angle; an M3 camera bone looks down its own -Z with +Y up, and a
/// glTF camera down -Z of glTF space, which the import's permutation makes
/// WEM's -X with +Z up. Both of those give a vertical angle.
struct CameraConvention {
    bool aimsAtTarget = true;
    bool diagonalFov = true;
    Vector3f forward{0, 0, -1}; ///< The node axis it looks down, with no target.
    Vector3f up{0, 1, 0};
};

CameraConvention CameraConventionOf(wem::ProfileId profile);

/// What a camera's frustum needs besides its node: the file's convention, and
/// the shape of the view it would fill — the viewport's, which is what looking
/// through it shows.
struct CameraShapeContext {
    CameraConvention convention;
    f32 aspect = 16.0f / 9.0f;
};

/// Half the width of the fin drawn for a bone @p length long, at a node whose
/// marker unit is @p unit. Exposed because the PICKER needs it too: a bone that
/// is drawn twenty pixels wide and clickable within five is a bone that does
/// not respond where it looks like it should.
f32 BoneFinWidth(f32 length, f32 unit);

/// The kind's colour, packed the way `IM_COL32` packs one (0xAABBGGRR), so the
/// 3D body and the label beside it cannot drift apart.
u32 NodeKindColorRgba(const wem::Node& node);

/// That colour at @p emphasis: the kind's own hue, dimmed at Rest, dimmed
/// again for a node the model has hidden. A FROZEN node is grey whatever else
/// it is — 3ds Max's answer, and the point of freezing is that it stops
/// reading as something to aim at.
///
/// **Identity only.** Selection and hover are NOT in here any more: a state
/// that replaced the hue took the kind away with it, so a selected emitter and
/// a selected bone looked identical (§1). Ask @ref NodeAccentRgba for those.
u32 NodeStateColorRgba(const wem::Node& node, NodeEmphasis emphasis, bool frozen = false);

/// The accent a node in this state wears, or 0 for none. Magenta for selected
/// and white for hovered — two colours outside the kind palette entirely, so
/// they can be read as state without first knowing what the node is.
u32 NodeAccentRgba(bool selected, bool hovered);

/// Every visible node's body, appended to @p out. Reads `view.depth` to decide
/// which of the overlay's three lists each line lands in — and, under `Ghost`,
/// whether it lands in two of them — and nothing else about the view;
/// the kind filter has already been applied to `frames[i].visible`.
///
/// @p edges, when given, receives every body line again, tagged with its node.
/// A bone's fin is left out: the link test already covers it at the width it is
/// drawn (`BoneFinWidth`), and a second, differently-shaped hit area for the
/// same pixels would only make the two disagree at the edges. So is a camera's
/// frustum: it spans half the view, and a click anywhere in it would take the
/// camera instead of whatever the user was aiming at.
void BuildNodeShapes(const wem::NodeTree& tree, std::span<const NodeShapeFrame> frames,
                     const NodeSelection& selection, u32 hovered, const NodeViewOptions& view,
                     renderer::SceneOverlay& out, std::vector<NodeBodyEdge>* edges = nullptr,
                     const CameraShapeContext& cameras = {});

} // namespace whiteout::flakes::edit

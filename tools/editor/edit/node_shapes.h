#pragma once

// ============================================================================
// The Nodes workspace's marker geometry, as world-space lines
// (EDIT_MODE_DESIGN.md §5.2).
//
// A marker used to be a glyph in screen space, drawn over the model whatever
// stood in front of it. A bone that is inside the mesh it drives then reads the
// same as one in front of it, and a rig is a picture of depth. So the bodies
// are real 3D shapes now — an octahedral fin per bone, the gizmo its record
// names per helper, the collider's own wireframe, a Warcraft III emitter's plane, a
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

#include <optional>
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
    /// The tier the selection alone gives this node where the POINTER lifted
    /// it to `emphasis`; unset where the two agree. The picker is handed the
    /// shape at this tier, never the drawn one (EDIT_MODE_READABILITY_DESIGN.md
    /// §5): a hit area that changed with the hover would let the next frame
    /// miss it, or pick another node, and then come back — a flicker under
    /// the pointer.
    std::optional<NodeEmphasis> pickEmphasis;
    /// The world size of one screen pixel at this node, which a stroke's width
    /// is measured in (EDIT_MODE_READABILITY_DESIGN.md §7). Zero draws every
    /// line one hardware pixel wide, as a caller with no camera gets.
    f32 pixel = 0.0f;
    /// A mode's colour for this node — the T-pose's provenance while it is
    /// armed (EDIT_MODE_TPOSE_REDESIGN.md §4.1). It REPLACES the kind's ink and
    /// never a state's: a selected, hovered or frozen node keeps its state's.
    /// Zero for none.
    u32 tint = 0;
    /// The drawn profile does not hold this node but holds one under it
    /// (`wem::NodePresence::Placement`): it is drawn as the helper its file
    /// writes, and no bone body runs to or from it.
    bool placement = false;
    /// A camera aimed at a target, where the pose puts that target, in the
    /// frame's space: its Target keys move it apart from the camera. Unset
    /// carries the rest target with `frame` (`CameraTargetOf`).
    std::optional<Vector3f> target;
    /// A camera's roll about its line of sight, radians, as the view looking
    /// through it rolls (`renderer::Camera::SetDirectPose`).
    f32 roll = 0.0f;
    /// A camera's field of view where its keys put it; 0 is the payload's.
    f32 fov = 0.0f;
};

/// The inks a node is drawn in, packed as `IM_COL32` packs one (0xAABBGGRR):
/// each kind's, and the three states that repaint a node whatever its kind.
/// State the host sets (a colour theme, in the viewer) and this layer reads;
/// what stands until then is the viewer's first palette, which the gates hold.
struct NodeInks {
    u32 bone = 0xEBD8CFCDu;
    u32 helper = 0xCD8A949Eu;
    u32 attachment = 0xEBE2D25Cu;
    /// A light whose payload gives it no colour of its own.
    u32 light = 0xEBA0C8CCu;
    u32 camera = 0xEB5CBEE8u;
    /// The classic particle emitters, of every game.
    u32 emitter = 0xEB4696F0u;
    u32 corn = 0xEB3048FFu;
    u32 ribbon = 0xEBEB82BEu;
    u32 event = 0xEB5CE2F0u;
    u32 collision = 0xEB78D46Eu;
    u32 forceField = 0xEBDCC85Au;
    u32 vertexWarp = 0xEBBE78D2u;
    u32 faceFx = 0xEB96A0ECu;
    u32 link = 0xD2A29896u;
    u32 frozen = 0xEB686260u;
    /// What a picked or hovered shape is repainted with, in every overlay:
    /// orange, pale yellow, and between the two when both.
    u32 selected = 0xFF2896FFu;
    u32 hovered = 0xFFAAF2FFu;
    u32 selectedHovered = 0xFF60C2FFu;
};
const NodeInks& Inks();
void SetNodeInks(const NodeInks& inks);

inline u32 SelectedRgba() {
    return Inks().selected;
}
inline u32 HoveredRgba() {
    return Inks().hovered;
}
inline u32 SelectedHoveredRgba() {
    return Inks().selectedHovered;
}

/// The T-pose's provenance inks, shared by the bodies and the panel's legend.
inline constexpr u32 kTPoseTwinRgba = 0xFFD2C850u;   ///< From the twin: teal.
inline constexpr u32 kTPoseSolvedRgba = 0xFFFF966Eu; ///< Solved from the record: blue.
inline constexpr u32 kTPoseClipRgba = 0xFFE678C8u;   ///< Taken from a clip's frame: violet.
inline constexpr u32 kTPoseYoursRgba = 0xFF3CAAFFu;  ///< Set by hand: orange.

/// How wide a selected or hovered node's lines are drawn, in pixels: its state
/// colour at a weight the eye finds before it finds the hue. Everything else
/// stays one hardware pixel (§7) but a PopcornFX burst and a particle emitter
/// 1's spray, drawn at two so their many short lines read as a shape. The
/// weight is the whole change — the
/// colour is still the state's own, never an outline in another one.
inline constexpr f32 kMarkedStrokePixels = 3.0f;

/// One edge of a node's body in world space, kept for the picker. What a user
/// aims at is the drawn body, so the hit area is built from the very lines the
/// scene was handed rather than from a second description that could drift.
struct NodeBodyEdge {
    u32 node = 0;
    Vector3f a{0, 0, 0};
    Vector3f b{0, 0, 0};
    /// Half the width the edge was DRAWN at, in pixels, or 0 for a hardware
    /// line. The picker takes it as a floor, so an edge is never drawn wider
    /// than it can be clicked (§7).
    f32 halfWidthPx = 0.0f;
};

/// What a camera's frustum needs besides its node: the file's convention, and
/// the shape of the view it would fill — the viewport's, which is what looking
/// through it shows.
struct CameraShapeContext {
    CameraConvention convention;
    f32 aspect = 16.0f / 9.0f;
    /// Where the view is, in the frames' space: what a stroke is turned to
    /// face. Unset draws every line as a hardware line.
    std::optional<Vector3f> eye;
    /// The camera whose TARGET the pointer is on, which lights that and not
    /// the camera; `kInvalidNode` for none.
    u32 hoveredTarget = wem::kInvalidNode;
};

/// Where the camera @p node looks, in the space @p frame — its node frame —
/// is in: what its frustum runs out to, and where its target is drawn and
/// picked. Nothing for a node that is no camera, or where @p convention aims a
/// camera by its own axes.
std::optional<Vector3f> CameraTargetOf(const wem::NodeTree& tree, u32 node, const Matrix44f& frame,
                                       const CameraConvention& convention);

/// The corners of @p node's projector volume (its box, or its frustum's two
/// rectangles) where @p frame stands the node; none for another kind. Framing
/// takes them in: a projector is its volume, not a point inside it.
std::vector<Vector3f> ProjectorCorners(const wem::Node& node, const Matrix44f& frame);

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

/// The kind's colour, packed the way `IM_COL32` packs one (0xAABBGGRR), so the
/// 3D body and the label beside it cannot drift apart. A node given a colour
/// of its own (`NodeDisplay::color`) wears that instead.
u32 NodeKindColorRgba(const wem::Node& node);

/// What one node is drawn in. A state takes the whole colour — selected is
/// amber, hovered cream, both together the blend of the two — and where there
/// is no state the kind's own hue stands, dimmed at Rest and dimmed again for
/// a node the model has hidden. A FROZEN node is grey whatever else it is:
/// 3ds Max's answer, and the point of freezing is that it stops reading as
/// something to aim at.
///
/// Tried as an accent instead (§1: hue for the kind, a magenta ring for the
/// state) and it lost: on a rig with a dozen nodes selected the rings read as
/// circles belonging to nothing, and the selected node was still drawn in the
/// colour of not being selected.
/// A motion trail's path (EDIT_MODE_READABILITY_DESIGN.md §10.2) through
/// @p points, already in render space: @p node's kind colour dimmed to 0.6, and
/// under the same depth rule as a Focus node's own lines — solid in front,
/// ghosted where it passes behind the mesh, solid everywhere under X-Ray. A
/// trail that goes behind the torso reads as going behind the torso.
void BuildTrailLines(const wem::Node& node, std::span<const Vector3f> points,
                     const NodeViewOptions& view, renderer::SceneOverlay& out);

/// A ghost pose (§10.4): the bone links of @p nodes as @p frames (render
/// space, one per tree node) stand them — links only, no bodies, no symbols
/// — at @p rgba dimmed to 0.35, under the view's depth rule. The caller picks
/// the tint: cool for a key before the playhead, warm for one after.
void BuildGhostLinks(const wem::NodeTree& tree, std::span<const Matrix44f> frames,
                     std::span<const u32> nodes, u32 rgba, const NodeViewOptions& view,
                     renderer::SceneOverlay& out);
/// An outline ghost (EDIT_MODE_ANIMATION_NEXT_PLAN.md P5): @p ends, two
/// render-space points a line (`edit/ghost_outline.h`), in @p rgba dimmed
/// further than the links, under the view's depth rule.
void BuildGhostOutline(std::span<const Vector3f> ends, u32 rgba, const NodeViewOptions& view,
                       renderer::SceneOverlay& out);

/// @p placement draws the node in a helper's ink: what a profile that holds
/// only the nodes under it writes it as.
u32 NodeStateColorRgba(const wem::Node& node, NodeEmphasis emphasis, bool selected = false,
                       bool hovered = false, bool frozen = false, bool placement = false);

/// The kind a node is drawn as: a helper where it stands in for nodes under
/// it, its own otherwise.
inline wem::NodeKind ShownKind(const wem::Node& node, bool placement) {
    return placement ? wem::NodeKind::Helper : node.kind;
}

/// Every visible node's body, appended to @p out. Reads `view.depth` to decide
/// which of the overlay's three lists each line lands in — and, under `Ghost`,
/// whether it lands in two of them — and nothing else about the view;
/// the kind filter has already been applied to `frames[i].visible`.
///
/// A segment is drawn once, for its owner (`SegmentOf`, node_limbs.h): a bone
/// with one limb child owns the body out to it, and every other segment is its
/// child's.
///
/// @p edges, when given, receives every body line again, tagged with its node.
/// A bone's fin is left out: the link test already covers it, as the same
/// owner and at the width it is drawn (`BoneFinWidth`), and a second,
/// differently-shaped hit area for the same pixels would only make the two
/// disagree at the edges. So is a camera's
/// frustum: it spans half the view, and a click anywhere in it would take the
/// camera instead of whatever the user was aiming at. And its target, which
/// the caller picks as a point (`CameraTargetOf`): it is a part of the camera
/// with a state of its own (`NodeViewOptions::cameraPart`), which an edge
/// tagged with the node could not say.
void BuildNodeShapes(const wem::NodeTree& tree, std::span<const NodeShapeFrame> frames,
                     const NodeSelection& selection, u32 hovered, const NodeViewOptions& view,
                     renderer::SceneOverlay& out, std::vector<NodeBodyEdge>* edges = nullptr,
                     const CameraShapeContext& cameras = {});

} // namespace whiteout::flakes::edit

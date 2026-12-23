#pragma once

// ============================================================================
// The Nodes workspace's viewport half: the markers over the model, the picking
// that selects them, the gizmos that move them, the pick Link asks for and the
// clicks Create takes (EDIT_MODE_DESIGN.md §5.2, §6, §7, §8, §11.7, §11.9).
//
// The picking is screen-space arithmetic over projected node positions — no GPU
// picking pass and no readback. A Warcraft III model has nodes in the tens to
// low hundreds, so the loop is free at frame rate and the result is exact
// against what the user sees.
//
// The markers themselves are not: a node BODY is world-space geometry handed to
// the scene (node_shapes.h), because a rig drawn over the mesh it lives inside
// is a picture with no depth in it. What stays here is the symbols, the labels,
// the marquee and the gizmo — the things that are about the screen.
//
// Nothing in a drag touches the journal, the converter or the renderer. The
// frame does: hit-test a few hundred projected points, solve one intersection,
// write the locals, draw. One journal entry is committed on release, and the
// actor is rebuilt only when §10 says so — which under re-bind semantics it
// usually does not need to be at all, because a bone edit changes nothing about
// the rest-pose picture.
// ============================================================================

#include "camera_project.h"
#include "edit/anim_sample.h"
#include "edit/anim_trail.h"
#include "edit/auto_ik.h"
#include "edit/foot_pivots.h"
#include "edit/node_edits.h"
#include "edit/node_emphasis.h"
#include "edit/node_pick.h"
#include "edit/node_shapes.h"
#include "edit/node_view.h"
#include "edit/repose_ik.h"
#include "edit/rig_repose.h"
#include "ui/drag_select.h"
#include "ui/services/node_create_tool.h"
#include "ui/services/shape_handles_tool.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes {

struct Document;
struct UiContext;

class NodeOverlay {
public:
    explicit NodeOverlay(UiContext& ctx);

    /// One frame. Draws nothing and claims nothing outside the Nodes and
    /// Animations workspaces. In Animations the markers stand where the pose at
    /// the playhead puts each node (EDIT_MODE_ANIMATIONS_DESIGN.md §4.3).
    void Build();

    /// §7.1: whether the editor owns the left mouse button this frame. Read by
    /// the orbit camera, which is a frame behind it — the same one-frame lag
    /// `WantCaptureMouse` already has in this architecture, because the GLFW
    /// callbacks fire during `glfwPollEvents`, before the ImGui frame decides.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// Link (§11.7): the next click on a node makes it the selection's parent.
    /// Esc, a click on empty space, or the Link button again leaves it; so does
    /// anything that takes the selection away. No marquee, drag or gizmo while
    /// it is up — a click means "this one".
    void BeginLinkPick();
    /// Rig ▸ Rides With… (EDIT_MODE_AUTO_IK_PLAN.md A3): Link's pick, where the
    /// click sets what the selection rides rather than its parent.
    void BeginRidePick();
    /// A node a field of a form asks for, picked as Link's is.
    struct NodeAsk {
        /// The field's: its button is lit while this waits.
        std::string id;
        /// What the pick is, before the name of the node it would take, and
        /// why a node cannot be it. Catalog keys.
        const char* label = "";
        const char* refused = "";
        std::function<bool(const edit::wem::NodeTree&, u32)> fits;
        std::function<void(edit::EditSession&, u32)> take;
    };
    /// A Create waiting for its clicks waits on, under it.
    void BeginNodeAsk(NodeAsk ask);
    bool Asking(std::string_view id) const {
        return linkPick_ && ask_ && ask_->id == id;
    }
    void CancelLinkPick() {
        linkPick_ = false;
    }
    /// Any of the three waits for its click.
    bool LinkPicking() const {
        return linkPick_;
    }
    /// Rides With's does.
    bool PickingRide() const {
        return linkPick_ && ridePick_;
    }
    /// Link's own does.
    bool Linking() const {
        return linkPick_ && !ask_ && !ridePick_;
    }

    /// The node under the pointer this frame, or `kInvalidNode`. The wheel
    /// reads it when it opens (§11.5): a right click on a node should act on
    /// that node, not on whatever was selected before the hand moved. Blank
    /// during a drag, which is right — a right click mid-drag selects nothing.
    u32 Hovered() const {
        return hovered_;
    }
    /// Where the selection's transform gizmo stood on screen this frame
    /// (shape_handles_tool.h).
    using GizmoPrint = ::whiteout::flakes::GizmoPrint;
    const std::optional<GizmoPrint>& Gizmo() const {
        return gizmoPrint_;
    }
    /// Where @p node stood this frame, in render space; none when not drawn.
    std::optional<Matrix44f> FrameOf(u32 node) const {
        if (node >= byNode_.size() || byNode_[node] >= points_.size() || !points_[byNode_[node]].visible)
            return std::nullopt;
        return points_[byNode_[node]].frame;
    }
    const tools::CameraProjection& Projection() const {
        return camera_;
    }

    /// Where @p node's marker stood on screen this frame, if it was drawn.
    std::optional<ImVec2> ScreenOf(u32 node) const {
        if (node >= byNode_.size() || byNode_[node] >= points_.size() || !points_[byNode_[node]].onScreen)
            return std::nullopt;
        return points_[byNode_[node]].screen;
    }

    /// The Skin workspace's Alt pick: the bone whose marker or body is under
    /// @p at as this frame drew the rig, or `kInvalidNode`; and the bone to
    /// draw as hovered next frame. The rig is drawn here and worked there.
    u32 BoneUnder(ImVec2 at) const;
    void LightBone(u32 node) {
        litByHost_ = node;
    }

    /// Something over the view owns the mouse this frame whatever ImGui says:
    /// the node wheel, whose popup covers the ring but not the click that
    /// dismisses it (EDIT_MODE_WHEEL_PLAN.md §1). Cleared every frame, so a
    /// caller that stops asking stops blocking.
    void BlockForFrame() {
        blockedByHost_ = true;
    }

    /// Z, and the wheel's two Frame sectors (EDIT_MODE_WHEEL_PLAN.md §2): the
    /// camera onto the selected nodes, or onto every node the view shows. Reads
    /// the tree rather than this frame's projection, so it answers the same
    /// before the overlay has drawn once.
    void FrameSelection();
    void FrameAll();
    /// 3ds Max's "Create Camera From View": a camera node where the view
    /// stands, looking where it looks, and the view then looking through it.
    /// The registered `node_camera` command, with the view read here: a
    /// command touches the document and may not ask the app for a camera.
    void CreateCameraFromView();

    /// Pick the selected cameras by @p part, as a press in the view does: the
    /// inspector's choice, which is not then taken for a selection that moved on.
    void PickCameraPart(edit::EditSession& session, edit::CameraPart part);

    /// Create (§11.9): the next click in the view places a node of @p tool,
    /// until it is put down. Link's pick and Create's clicks cannot both be
    /// waiting, so each one begun ends the other.
    void BeginCreate(edit::CreateTool tool);
    void EndCreate() {
        create_.Disarm();
    }
    NodeCreateTool& Create() {
        return create_;
    }

    /// Why @p tool cannot key the selection's drag roots now, or empty — the
    /// gizmo's wording, which `Pose ▸`'s Set Key repeats rather than words again.
    std::string KeyRefusalText(const edit::EditSession& session, edit::KeyTool tool) const;
    /// The same for a drag, which keys a camera picked by its target on its
    /// Target track, in place of its Position or beside it.
    std::string KeyDragRefusal(const edit::EditSession& session, edit::KeyTool tool) const;
    /// Why @p node's @p kind cannot be keyed now, or empty — the one place the
    /// refusal is worded: the gizmo's roots, a trail dot (§10.3), Create Key.
    std::string KeyRefusalFor(const edit::EditSession& session, u32 node, u8 kind) const;
    /// The same in @p clip, for a key that goes to another clip than the timeline's.
    std::string KeyRefusalFor(const edit::EditSession& session, u32 clip, u32 node, u8 kind) const;
    /// Why @p node's Target cannot be keyed at the playhead; empty when it can.
    std::string TargetRefusalFor(const edit::EditSession& session, u32 node) const;

private:
    /// One node, projected. Built fresh each frame: the tree is small and a
    /// cache would have to be invalidated by every edit, every camera move and
    /// every rebuild.
    struct NodePoint {
        u32 node = 0;
        /// The node's frame in RENDER space — §6's formula applied to its world
        /// bind. Row 3 is its origin, rows 0..2 its axes.
        Matrix44f frame = Matrix44f::identity();
        Vector3f world{0, 0, 0};
        /// The world size of one marker unit here — what keeps a helper's box
        /// the same size on screen whatever it is riding.
        f32 unit = 1.0f;
        ImVec2 screen{0, 0};
        f32 depth = 0.0f;
        bool onScreen = false;
        bool visible = false; ///< Passes the Display group's kind filter.
        /// The drawn profile holds only nodes under it: drawn as a helper.
        bool placement = false;
        /// From `emphasisDraw_` — the one with hover folded in.
        edit::NodeEmphasis emphasis = edit::NodeEmphasis::Near;
        /// A camera in Animations: where its Target keys put its target, in
        /// render space, and the roll its Roll keys give the view through it.
        std::optional<Vector3f> target;
        f32 roll = 0.0f;
        /// Its field of view where its keys put it; 0 is the payload's.
        f32 fov = 0.0f;
    };

    void Project(const edit::wem::NodeTree& tree, const renderer::model::Actor& actor);
    /// The view the frame is DRAWN with: the node wheel's preview while its
    /// pointer rests on an item (EDIT_MODE_READABILITY_DESIGN.md §11.4), the
    /// session's otherwise. Drawing only — commands, picks and drags read the
    /// session's own, and the wheel blocks the picking while it is up anyway.
    const edit::NodeViewOptions& DrawnView(const edit::EditSession& session) const;
    void DrawMarkers(ImDrawList* dl, const edit::wem::NodeTree& tree,
                     const edit::EditSession& session);
    /// The node bodies, as world-space lines in the scene's own overlay — which
    /// is what puts them behind the mesh they live inside (§5.2).
    void SubmitShapes(const edit::wem::NodeTree& tree, const edit::EditSession& session);
    /// The gizmo and its drag. True when it is hovered or dragging, which is
    /// what stops a marker underneath it from being picked instead.
    bool RunGizmo(ImDrawList* dl, edit::wem::NodeTree& tree, edit::EditSession& session,
                  bool blocked);
    /// The primary node's size handles (EDIT_MODE_RIGGING_DESIGN.md §10), in
    /// Nodes at rest: after the gizmo, which wins where they meet. True while
    /// one is under the pointer or in hand.
    bool RunShapeHandles(ImDrawList* dl, edit::EditSession& session, bool blocked, bool gizmoOwns);
    /// A size drag put back where its buffer, the workspace or the mode left it.
    void SettleShapeDrag(const edit::EditSession* session, bool inNodes);
    /// Hover, click, ctrl/shift, marquee and the drag-move (§7).
    void Interact(ImDrawList* dl, edit::wem::NodeTree& tree, edit::EditSession& session,
                  bool blocked);
    /// Link's half of the frame, in place of the gizmo and `Interact`: hover
    /// only the nodes the selection can hang off, say why the others are
    /// refused, and link on the click.
    void PickParent(ImDrawList* dl, edit::wem::NodeTree& tree, edit::EditSession& session,
                    bool blocked);

    /// @p nodes' rest origins in render space, boxed and padded, handed to
    /// `ui::FrameWorldBounds`. A single node would otherwise be an empty box.
    void FrameNodes(const std::vector<u32>& nodes);

    void BeginDrag(const edit::wem::NodeTree& tree, const edit::EditSession& session);
    /// One frame of the drag: its total @p delta (render space), or under Scale
    /// @p factors along each root's own axes.
    void ApplyDrag(edit::wem::NodeTree& tree, const Matrix44f& delta, const Vector3f& factors);
    void EndDrag(edit::wem::NodeTree& tree, edit::EditSession& session);
    void CancelDrag();

    // ---- A camera's target (`edit::CameraPart`) ----
    /// One camera's target as this frame draws it, which is where it is picked.
    struct TargetHandle {
        u32 node = 0;
        Vector3f world{0, 0, 0};
        ImVec2 screen{0, 0};
        bool onScreen = false;
    };
    /// Every target the frame draws, of the cameras the drawn profile aims at
    /// one: in Animations where the playhead's keys put it, and a drag of it
    /// keys its own track. None while a repose is armed, which poses bones.
    void CollectTargets(const edit::wem::NodeTree& tree, const edit::EditSession& session);
    const TargetHandle* TargetOf(u32 node) const;
    /// The part the selection's cameras are picked by; `Body` where it holds
    /// none with a target, whatever the view last said.
    edit::CameraPart PickedPart(const edit::EditSession& session) const;
    /// A press on the target of camera @p node, under the editor's one
    /// selection rule: plain picks it, Ctrl or Shift adds it to the camera.
    void PressTarget(edit::EditSession& session, u32 node, bool additive);
    /// A press on the BODY @p node. True when it only changed which part of a
    /// selected camera is picked, and the selection rule has nothing left to do.
    bool PressBody(edit::EditSession& session, u32 node, bool additive);
    /// The pose the markers stand in, in Nodes: the pending repose while
    /// armed, the constrained rest otherwise. The actor shows the same through
    /// the pose feed (`EditService::FeedPose`).
    void PoseReposePreview(edit::EditSession* session);

    // ---- Reposing's drags (EDIT_MODE_REPOSING_DESIGN.md §4) ----
    /// Whether a drag writes the pending repose rather than the rest: the
    /// section open, in Nodes, not held for a look at the rest. No slot is
    /// asked for — the first gesture makes it — so the rest edit is never
    /// reachable while armed.
    bool Reposing(const edit::EditSession& session) const;
    /// Space held over an armed section: the rest is shown, and nothing edits.
    /// Never engaged mid-gesture (`ReposeState::gesturing`).
    bool ReposeComparing() const;
    /// The gizmo while armed: §4's table, and the plate naming it.
    bool RunReposeGizmo(ImDrawList* dl, edit::wem::NodeTree& tree, edit::EditSession& session, bool blocked);
    edit::ReposeDrag PlanRepose(const edit::EditSession& session, std::span<const u32> nodes, u32 primary,
                                bool atPress) const;
    /// False, and nothing begun, when the press does nothing: neither Move nor
    /// Rotate is up, or no node picked is one the pose holds.
    bool BeginReposeDrag(edit::EditSession& session, std::span<const u32> nodes, u32 primary);
    void ApplyReposeDrag(edit::EditSession& session, const Matrix44f& delta);
    /// One entry when the drag moved; a click puts the press back and is none.
    void EndReposeDrag(edit::EditSession& session);
    /// Back to the press, with no entry, in the document the press was made in:
    /// Esc, and every way the drag can lose its gizmo or its document.
    void CancelReposeDrag();
    void ForgetReposeDrag();
    /// The document the live gesture was pressed in, wherever the tabs are now.
    Document* ReposeDocument();

    // ---- Rigging (EDIT_MODE_RIGGING_DESIGN.md §1) ----
    /// Whether a Move moves the selection alone: the switch on, in Nodes.
    bool Rigging(const edit::EditSession& session) const;
    /// Why Rigging cannot take this press, as a catalog key, or null: a turn
    /// under Reposing, or a repose on a rig it does not hold.
    const char* RiggingRefusal(const edit::EditSession& session) const;
    /// The plate over the gizmo naming what a Rigging press does, or why not.
    void DrawRiggingPlate(ImDrawList* dl, const edit::EditSession& session, ImVec2 at) const;
    /// The user's Q4 over what a Rotate press turns on its own frame (a leaf,
    /// or every picked node under Rigging): the first refusal, else the first
    /// note (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4).
    edit::OrientVerdict TurnVerdict(const edit::wem::NodeTree& tree, const edit::EditSession& session) const;
    /// @p text on the hint's plate at @p at, in the refusal's ink or the hint's,
    /// wrapped so a note does not run under the panels; its height.
    f32 DrawPlate(ImDrawList* dl, const char* text, ImVec2 at, bool refused) const;
    /// Under Reposing: the posed joints moved, the posed mesh and children
    /// kept. False, and nothing begun, when nothing picked is in the pose.
    bool BeginRigReposeDrag(edit::EditSession& session, std::span<const u32> nodes);

    /// The document's pose at the Animations workspace's playhead, recomputed
    /// only when what it was taken at moved (§4.3).
    const edit::NodePose& PoseAtPlayhead(const edit::EditSession& session,
                                         const renderer::model::Actor& actor);

    // ---- The Animations workspace's key drag (EDIT_MODE_ANIMATIONS_DESIGN.md §5) ----
    /// The gizmo in Animations: a drag keys the selection at the playhead
    /// instead of moving its rest, and a selection that cannot be keyed is
    /// shown the gizmo dimmed, with the reason beside it (§5.7).
    bool RunKeyGizmo(ImDrawList* dl, edit::wem::NodeTree& tree, edit::EditSession& session,
                     bool blocked);
    /// §10.3: a trail dot dragged. One frame of it, and its release.
    void ApplyTrailDrag(edit::EditSession& session, const Vector3f& renderDelta);
    void EndTrailDrag(edit::EditSession& session);
    void BeginKeyDrag(edit::EditSession& session, edit::KeyTool tool);
    /// One frame: the keys the drag's total @p delta (render space) — or, for
    /// Scale, @p factors along each node's own axes — implies, written over
    /// the press's state.
    void ApplyKeyDrag(edit::EditSession& session, const Matrix44f& delta, const Vector3f& factors);
    /// Release: one `AnimEdit` for the whole drag, or nothing when it moved nothing.
    void EndKeyDrag(edit::EditSession& session);
    /// Esc: the document as it was on the press (§5.4).
    void CancelKeyDrag(edit::EditSession& session);
    /// Tween held (EDIT_MODE_ANIMATION_NEXT_PLAN.md P1): begun by its key or the
    /// wheel, the pointer's travel sets the share, a click keeps it, Esc or a
    /// right click drops it. A key drag of its own, so it is one entry.
    void BeginTween(edit::EditSession& session);
    void RunTween(ImDrawList* dl, edit::EditSession& session);
    void CancelTween(edit::EditSession& session);
    // ---- Foot roll and the swivel handle (EDIT_MODE_ANIMATION_NEXT_PLAN.md K6, K7) ----
    struct RollPress {
        Vector3f pivot{0, 0, 0}; ///< Document space.
        bool holdToes = false;
    };
    /// The roll a Rotate on @p end makes: its picked pivot where the playhead
    /// stands it. None without one picked.
    std::optional<RollPress> RollFor(edit::EditSession& session, u32 end);
    /// A handle a press may take: one of a foot's three pivot dots, or the
    /// dot beside a limb's knee that swings it.
    struct LimbHandle {
        enum class Kind : u8 { Pivot, Swivel };
        Kind kind = Kind::Pivot;
        edit::FootPivot pivot = edit::FootPivot::Heel;
        u32 node = ~0u; ///< The foot's End, or the Lower a swivel turns.
        Vector3f world{0, 0, 0}; ///< Render space.
        ImVec2 screen{0, 0};
    };
    /// The handles the selection shows, found and hit-tested before the gizmo,
    /// so the gizmo takes no press while one is under the pointer.
    void FindLimbHandles(edit::EditSession& session, bool blocked);
    /// Drawn over the gizmo, the one under the pointer lit, and its press taken.
    void RunLimbHandles(ImDrawList* dl, edit::EditSession& session);
    /// Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4): whether it is live — on, in
    /// Animations, under Move or Rotate, with the timeline stopped.
    bool AutoIkLive(const edit::EditSession& session) const;
    /// What a press on @p nodes (@p primary the one pressed) would do, with the
    /// key gates applied to every node it keys: nothing, with @p why saying so
    /// in the words the gizmo uses, when refused; an `Fk` plan when Auto IK
    /// leaves the drag to the plain key tools. Cheap enough for every frame.
    std::optional<edit::AutoIkDrag> KeyableAutoIk(const edit::EditSession& session,
                                                  std::span<const u32> nodes, u32 primary,
                                                  const edit::PoseTime& when, std::string* why) const;
    /// Why @p drag cannot write a key it would, or empty.
    std::string AutoIkRefusal(const edit::EditSession& session, const edit::AutoIkDrag& drag) const;
    /// An Auto IK press, planned in full (plants, riders) and keyed at @p when —
    /// the playhead for a marker or the gizmo, the dot's own time for a trail
    /// key. A marker drag grabs the camera-facing plane through @p origin
    /// (render space). False, and nothing begun, when it is refused or FK.
    bool BeginAutoIkDrag(edit::EditSession& session, std::span<const u32> nodes, u32 primary,
                         const Vector3f& origin, const edit::PoseTime& when, ImVec2 mouse);
    /// One frame of it: @p delta is the drag's total world delta, render space.
    void ApplyAutoIkDrag(edit::EditSession& session, const Matrix44f& delta);
    /// The hover plate's words for a press on @p node: the action, and the
    /// part of the rig it moves with where that came from ("Reach: left leg
    /// (from names)"), and "planted" on an End that holds (§4, §6).
    std::string AutoIkHint(const edit::EditSession& session, u32 node) const;

    UiContext& ctx_;
    tools::CameraProjection camera_;
    std::vector<NodePoint> points_;
    /// Node index -> its slot in `points_`, for the link draw and the parents.
    std::vector<u32> byNode_;
    /// The same points as §7's rules see them. Built beside `points_` so the
    /// picking the user gets is the picking node_pick_test drives.
    std::vector<edit::PickPoint> picks_;
    /// The same points as the shape builder takes them. A member rather than a
    /// local so a frame of markers is not a frame of allocations.
    std::vector<edit::NodeShapeFrame> shapeFrames_;
    /// Every body line the shape builder drew, in world space and then on the
    /// screen: a collider is picked by the wireframe the user is aiming at, not
    /// by the pivot at its centre (§7).
    std::vector<edit::NodeBodyEdge> bodyEdges_;
    std::vector<edit::PickSegment> bodyPicks_;

    /// The emphasis tier per node, computed TWICE and on purpose: what is drawn
    /// counts the hovered node as focused, and what is PICKED does not. A hit
    /// area that grew under the pointer would grow the thing that put the
    /// pointer there, and the two would chase each other every frame (§5).
    std::vector<edit::NodeEmphasis> emphasisDraw_;
    std::vector<edit::NodeEmphasis> emphasisPick_;

    u32 hovered_ = edit::wem::kInvalidNode;
    bool wantsMouse_ = false;
    std::optional<GizmoPrint> gizmoPrint_;
    /// @ref BlockForFrame, consumed and cleared by the next `Build`.
    bool blockedByHost_ = false;
    /// @ref LightBone, the same way.
    u32 litByHost_ = edit::wem::kInvalidNode;
    bool linkPick_ = false;
    /// The pick is Rides With…'s rather than Link's.
    bool ridePick_ = false;
    /// The pick is a form's.
    std::optional<NodeAsk> ask_;
    /// The buffer the pick was begun on, so one begun on one document tab
    /// cannot land on the next one's tree.
    const edit::EditSession* linkSession_ = nullptr;
    NodeCreateTool create_;
    /// The size handles, and the frames they are found on.
    ShapeHandlesTool shapes_;
    std::vector<edit::BodyFrame> bodyFrames_;

    /// Skin draws the rig and does not work it, so its Focus node is the heat
    /// bone rather than a node selection the user never made
    /// (EDIT_MODE_READABILITY_DESIGN.md §4).
    bool skinning_ = false;
    /// The Workshop draws it to pick nodes on, where the model plays: a click,
    /// a double-click and a drag select, and nothing moves.
    bool picking_ = false;
    /// Either: another workspace's bones, through `skinView_`.
    bool bonesOnly_ = false;
    /// What a Shift-click under the pointer would take, found last frame.
    std::vector<u32> way_;
    /// The selection as the last click found it, which a double-click starts
    /// from again.
    edit::NodeSelection beforeClick_;
    /// The rig as Skin draws it this frame (`edit::SkinRigView`), or any
    /// workspace's with every kind put away while the viewport bar's eye is off.
    edit::NodeViewOptions skinView_;

    // ---- The Animations workspace ----
    /// The frames come from the pose at the playhead, not the rest; the gizmo,
    /// Create, Link's pick and the drag-move are Nodes' until keying arrives.
    bool animating_ = false;
    /// What `pose_` was taken at: the buffer and its write counter — not the
    /// revision, which a live drag does not move — the clip, the playhead and
    /// the global clock.
    struct PoseKey {
        const edit::EditSession* session = nullptr;
        u32 generation = 0;
        u32 clip = edit::wem::kInvalidIndex;
        u32 ms = 0;
        i32 globalMs = 0;
        bool holdLoopEnds = false;
        bool holdTrackEnds = false;
        bool valid = false;
        /// The blocking preview's (T2).
        bool held = false;
        bool operator==(const PoseKey&) const = default;
    };
    PoseKey poseKey_;
    edit::NodePose pose_;
    /// The cameras' targets and rolls at the same moment, in document space,
    /// which no node frame holds (KTTR, KCRL).
    struct CameraAt {
        u32 node = 0;
        Vector3f target{0, 0, 0};
        f32 roll = 0.0f;
        f32 fov = 0.0f;
    };
    std::vector<CameraAt> camerasAt_;
    /// The previewed pose itself, so the MARKERS stand in it too and the gizmo
    /// is where the mesh is: the pending repose armed, the constrained rest
    /// otherwise; unset where neither moves a node.
    std::optional<edit::NodePose> reposePose_;

    // ---- Reposing's drag ----
    bool reposeDragging_ = false;
    /// The drag is Rigging's under the pose (`rigRepose_`), not the pose's.
    bool rigReposing_ = false;
    edit::RigReposeMove rigRepose_;
    std::vector<edit::NodeRestState> rigReposeBefore_;
    /// Rigging's rest drag: the move taken at the press; empty when the drag
    /// is the plain one.
    edit::RigMove rigMove_;
    /// `EditSession::Serial` of the buffer it was pressed in.
    u64 reposeSerial_ = 0;
    /// The plan and the capture, taken at the press: every frame writes the
    /// drag's total from them, never onto the last frame.
    edit::ReposeGesture reposeGesture_;

    /// §10.5's two marks. `columns` is every key of the clip, over the WHOLE
    /// tree rather than the selection the track bar asks about, so a node the
    /// user has not selected still says whether it moves.
    ///
    /// Memoised on the buffer, its write counter and the clip — and NOT on the
    /// playhead, which moves every frame and changes neither of them. Only
    /// `keyedNow_` is a function of the time, and it is one binary search.
    struct AnimMarkKey {
        const edit::EditSession* session = nullptr;
        u32 generation = 0;
        u32 clip = edit::wem::kInvalidIndex;
        bool valid = false;
        bool operator==(const AnimMarkKey&) const = default;
    };
    AnimMarkKey animMarkKey_;
    std::vector<edit::TrackColumn> keyColumns_;
    std::vector<u8> channelMask_; ///< Per node, a mask of the `kTrs*` bits.
    std::vector<u8> keyedNow_;    ///< Per node, 1 when it keys the playhead.
    /// `BuildTrackColumns` asks for the nodes to count as a span. Held so the
    /// whole-tree list is not rebuilt on every memo miss.
    std::vector<u32> allNodes_;
    /// §10.2's motion trails: the paths, and what they were built from — the
    /// selection and the clip, never the playhead (`edit::TrailKey`).
    edit::TrailKey trailKey_;
    std::vector<std::vector<edit::TrailSample>> trails_;
    /// How many nodes were selected when the trail was cut back to the primary
    /// alone, which the plate says; 0 when it was not.
    usize trailCapped_ = 0;
    /// This frame's key dots on the screen: what §10.3 grabs.
    struct TrailDot {
        u32 node = 0;
        u32 ms = 0;
        ImVec2 screen{0, 0};
    };
    std::vector<TrailDot> trailDots_;
    /// The dot under the pointer this frame (an index into @ref trailDots_),
    /// or -1. It wins over the marker it sits on: the dot is the smaller
    /// target, and the marker is reachable everywhere else along its body.
    i32 trailHover_ = -1;
    /// The dot being dragged: its node, its time, and the last render-space
    /// delta written, which the release decides on.
    u32 trailNode_ = edit::wem::kInvalidNode;
    u32 trailMs_ = 0;
    Vector3f trailDelta_{0, 0, 0};
    /// The Auto IK drag in flight: planned on the press, replayed every frame.
    edit::AutoIkDrag autoIk_;
    bool autoIking_ = false;
    /// §10.4's ghost poses: each ghost's frames for the selection's subtree,
    /// and its outline (P5), in document space, and whether it is before the
    /// playhead. The key is the trail's plus how the ghosts are asked for; the
    /// poses are taken again when the key or the ghosts' times change, so a
    /// scrub between two keys poses nothing.
    struct GhostKey {
        edit::TrailKey trail;
        u8 count = 0;
        u8 every = 0;
        edit::GhostStyle style = edit::GhostStyle::Bones;
        f32 stepMs = 0.0f;
        bool operator==(const GhostKey&) const = default;
    };
    struct GhostPose {
        bool before = false;
        std::vector<Matrix44f> frames;
        std::vector<Vector3f> outline;
    };
    GhostKey ghostKey_;
    edit::GhostTimes ghostTimes_;
    std::vector<edit::TrackColumn> ghostColumns_;
    std::vector<GhostPose> ghosts_;
    std::vector<u32> ghostNodes_;
    /// The outline's edges (`edit/ghost_outline.h`): every mesh's feature
    /// edges, found again on a commit, and those of the selection's subtree.
    std::vector<std::vector<u32>> featureEdges_;
    const edit::EditSession* featureSession_ = nullptr;
    u32 featureRevision_ = 0;
    u32 featureModel_ = edit::wem::kInvalidIndex;
    std::vector<std::vector<u32>> ghostOutline_;
    void UpdateGhosts(const edit::EditSession& session);

    /// Document space to render space, as `Project` last composed it.
    Matrix44f toRender_ = Matrix44f::identity();
    void UpdateTrails(const edit::EditSession& session);
    /// The dots, the ticks and the plate; the path itself is scene geometry
    /// and goes out with the node bodies (`SubmitShapes`).
    void DrawTrails(ImDrawList* dl, const edit::wem::NodeTree& tree,
                    const edit::EditSession& session);
    /// A Spline IK stage's curve through its controls, where IK is on at the
    /// playhead (EDIT_MODE_IK_SOLVERS_DESIGN.md §14.5; ik_curve_overlay.cpp).
    void DrawIkCurves(ImDrawList* dl, const edit::wem::NodeTree& tree, const edit::EditSession& session);
    /// Which stages are such a curve and on, as of `curveKey_`.
    PoseKey curveKey_;
    std::vector<bool> curveOn_;

    /// Refreshes the three above for this frame. Nodes only; in the Nodes
    /// workspace there is no playhead on screen, and a ring that meant "keyed
    /// at a time you cannot see" would be a mark with no referent.
    void UpdateAnimMarks(const edit::EditSession& session, u32 nodes);
    /// A key drag in flight: what it restores and pairs with, the tool, and
    /// each root's pose and channel value on the press.
    bool keyDragging_ = false;
    edit::KeyDrag keyDrag_;
    edit::KeyTool keyTool_ = edit::KeyTool::Move;
    std::vector<edit::NodeSolveFrame> keyFrames_;
    std::vector<std::vector<u8>> keyBefore_;
    /// Blend ± ms (EDIT_MODE_AUTO_IK_DESIGN.md §7): each root's keys inside the
    /// window, read on the press, which every frame fades the drag across.
    std::vector<std::vector<edit::BlendKey>> keyBlend_;
    u32 keyBlendMs_ = 0;
    Vector3f lastScreenDelta_{0, 0, 0};
    /// A Tween in hand: where the pointer began, the share it has set, and
    /// what it keys, all fixed at its start.
    struct TweenGesture {
        bool active = false;
        u64 serial = 0;
        f32 startX = 0.0f;
        f32 amount = 0.5f;
        bool written = false;
        u32 clip = 0;
        u32 ms = 0;
        u8 filter = 0;
        std::vector<u32> nodes;
        edit::KeyDrag keys;
    };
    TweenGesture tween_;
    /// The last Auto IK delta, for Blend over the whole animation's release (P4).
    Matrix44f autoIkDelta_ = Matrix44f::identity();
    std::vector<LimbHandle> handles_;
    i32 hotHandle_ = -1;
    /// Mirror Drag on a plain key drag (K7): `dragRoots_` from this index on are
    /// the partners, keyed with the drag seen across @ref mirrorAcross_.
    usize mirrorFrom_ = ~usize{0};
    Vector3f mirrorAcross_{0, 1, 0};

    // ---- One drag ----
    /// `Trail` is a key dot of a motion trail (§10.3), moved in the screen
    /// plane as `Screen` moves a marker, and keyed at the DOT's time.
    /// `AutoIk` is a marker or a trail key dragged with Auto IK live
    /// (EDIT_MODE_AUTO_IK_DESIGN.md §4), replaying `autoIk_` to follow the
    /// pointer. The gizmo's Auto IK drags stay `Gizmo`. `Repose` is a marker
    /// dragged under Move while Reposing is armed, writing the pending pose
    /// through `reposeGesture_`; the gizmo's repose drags stay `Gizmo` too.
    enum class Drag : u8 { None, Marquee, Gizmo, Screen, Trail, AutoIk, Repose };
    Drag drag_ = Drag::None;
    ImVec2 pressAt_{0, 0};
    bool pressAdditive_ = false;
    /// Ctrl+Shift at the press: the marquee takes away (the editor's one
    /// selection rule, EDIT_MODE_SKIN_UX_DESIGN.md §5.1).
    bool pressRemove_ = false;
    bool moved_ = false;
    /// The marquee's shape: a box or a lasso, as every workspace's drag is.
    ui::DragSelect region_;

    /// Captured once at the press, so a camera orbited mid-drag (Alt is still
    /// live) cannot change what the drag has already meant.
    Matrix44f docToRender_ = Matrix44f::identity();
    Matrix44f renderToDoc_ = Matrix44f::identity();
    /// The nodes the drag moves — the selection with every node whose ancestor
    /// is also selected dropped, or it would be moved twice.
    std::vector<u32> dragRoots_;
    std::vector<Matrix44f> dragWorld_;     ///< Each root's world bind at the press.
    std::vector<Matrix44f> dragParentInv_; ///< Its effective parent, inverted.
    /// A Scale of the rests (`edit::ScalesRests`): each root's local at the
    /// press, its scale multiplied by the drag's.
    bool dragScale_ = false;
    std::vector<edit::wem::Transform> dragLocal_;
    /// Everything the edit touches, captured before the first write so the whole
    /// drag undoes as one step.
    std::vector<edit::NodeRestState> dragBefore_;
    std::vector<u32> dragTouched_;
    /// A Rotate on a pivot rig turns frames, not locals: replayed from the
    /// press every frame (`TurnRests`), so no turn piles on another.
    std::optional<edit::TurnMode> dragTurn_;
    /// The cameras whose TARGET the drag moves, and each one's at the press, in
    /// the document's space: its rest in Nodes, its posed place in Animations,
    /// where the drag keys it.
    std::vector<u32> dragTargets_;
    std::vector<Vector3f> dragTargetAt_;

    std::vector<TargetHandle> targets_;
    /// The camera whose target the pointer is on, or `kInvalidNode`.
    u32 targetHover_ = edit::wem::kInvalidNode;
    /// The selection the picked part was chosen on. One that moved on by any
    /// other road — the list, an undo, another tab — is a camera picked whole.
    const edit::EditSession* partSession_ = nullptr;
    u32 partPrimary_ = edit::wem::kInvalidNode;
    /// Screen-plane drag only: where the ray met the plane at the press, and the
    /// plane's own origin.
    Vector3f grabPoint_{0, 0, 0};
    Vector3f grabOrigin_{0, 0, 0};
};

} // namespace whiteout::flakes

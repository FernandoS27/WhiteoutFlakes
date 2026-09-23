#pragma once

// ============================================================================
// The element levels' view half (EDIT_MODE_MODELLING_DESIGN.md §4, §6.2):
// the prepared views of the offered meshes, the pick under the pointer, click,
// double-click, marquee and lasso, and what it hands the renderer -- the cage
// and dots of each offered geoset, the face each drawn triangle belongs to, the
// hover, and the selection as element flags.
//
// Entering a level writes nothing (D1): an unmodelled mesh is prepared on a
// copy, on a task when it is large, and the level waits behind a "preparing"
// line. Built after the node overlay, as the mesh overlay is, which stands down
// at a level and keeps only its ghosts.
//
// And the tools' host (§5.3-§5.6): the gizmo over the selection and its live
// writes, Snap to Vertex, the click modes, and the pointer while a tool's
// preview is up.
// ============================================================================

#include "camera_project.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class ElementOverlay {
public:
    explicit ElementOverlay(UiContext& ctx);

    void Build();

    /// The left button is the level's while the pointer is over the view and
    /// not taken by a panel or Alt (§7.1).
    bool WantsMouse() const {
        return wantsMouse_;
    }
    /// A mesh's view is still being prepared: the panel says so.
    bool Preparing() const {
        return preparing_;
    }

    // ---- The Selection group's commands and keys (§4.3) ----
    void Run(edit::ElementCommand command);
    /// Convert the active level's selection to @p to's; Ctrl+Shift encloses.
    void Convert(edit::MeshLevel to, bool enclosed);
    /// Z: the orbit to the selected elements; false with nothing selected, when
    /// the caller frames the meshes instead.
    bool FrameSelection();

    /// The shots have no pointer: select through the same commands.
    void SelectLoopForShot();
    /// And no drag: the gizmo's began, changed and ended, driven. @p by moves
    /// the selection (document space) once the first edit's rebuild has
    /// landed; with @p end the move is journalled, else the shot shows its
    /// live write. With @p weld, the primary point snaps onto a neighbour
    /// instead and Weld on Snap closes the edge between them.
    void MoveForShot(Vector3f by, bool end, bool weld);
    /// To Quads' preview over the selected polygons, once the views are up;
    /// with @p apply it is journalled, so the shot shows the joined cage.
    void ToQuadsForShot(bool apply);
    /// The shot's extrude: the loop's polygons lifted to @p amount, left open
    /// so the preview and its panel are on screen.
    void ExtrudeForShot(f32 amount);
    /// The shot's chamfer: the loop's edges cut to @p amount, left open.
    void ChamferForShot(f32 amount);

    // ---- The tools (§5.3-§5.6) ----
    /// Target Weld's click mode (§3.6), at the Vertex and Border levels: armed
    /// from the ribbon, ended by Esc or a right click.
    void ArmTargetWeld();
    bool TargetWeldArmed() const {
        return clickMode_ == ClickMode::TargetWeld;
    }
    /// Turn's and Edit Triangulation's click modes (§3.4): the first shows the
    /// diagonals and turns the one clicked; the second joins two corners of one
    /// polygon.
    void ArmTurn();
    bool TurnArmed() const {
        return clickMode_ == ClickMode::Turn;
    }
    void ArmEditTriangulation();
    /// The click modes §3.14 adds: a click splits the edge under the pointer, a
    /// click cuts the hovered edge's ring, and a chain of clicks cuts the
    /// surface. Each is armed from the ribbon and lit while it is on.
    void ArmInsertVertex();
    bool InsertVertexArmed() const {
        return clickMode_ == ClickMode::InsertVertex;
    }
    void ArmLoopCut();
    bool LoopCutArmed() const {
        return clickMode_ == ClickMode::LoopCut;
    }
    void ArmCut();
    bool CutArmed() const {
        return clickMode_ == ClickMode::Cut;
    }
    /// Whether any click mode is armed, which is when the overlay owns the
    /// right button: the Mesh wheel stands down for it.
    bool ClickModeArmed() const {
        return clickMode_ != ClickMode::None;
    }
    /// The Mesh wheel's claim on this frame: an open ring, and the click that
    /// dismisses it, reach nothing behind it. The wheel is built after the
    /// overlay, so it asks for the frame after.
    void BlockForFrame() {
        blockFrame_ = true;
    }
    bool EditTriangulationArmed() const {
        return clickMode_ == ClickMode::EditTriangulation;
    }
    /// Weld, the press (§3.6), with the panel's threshold.
    void Weld();
    /// The tools with an amount (§3.8): each opens a preview, and pressing one
    /// again with another type re-plans it. Extrude and Inset are the Polygon
    /// level's, Border Extrude the Border level's.
    void Extrude();
    void Inset();
    void Chamfer();
    /// The parts tools (§3.16): Detach its three ways, Duplicate, Create
    /// Polygon, Bridge, and a primitive at the gizmo's place.
    void Detach(edit::DetachTo to);
    /// Detach's first way, which its ribbon button, its key and its wheel
    /// sector all take, so none of them can pick a different first way.
    void DetachToNewMesh() {
        Detach(edit::DetachTo::NewMesh);
    }
    void Duplicate();
    void CreatePolygon();
    void Bridge();
    void Primitive(edit::PrimitiveKind kind);
    /// Symmetrize (§3.15) and Make Planar (§3.17), both presses.
    void Symmetrize();
    void MakePlanar();
    /// §3.14's presses: Connect (a press at the Vertex level, a preview at the
    /// Edge level), Divide, and Slice over the gizmo's plane.
    void Connect();
    void Divide();
    void Slice();
    /// Apply, then start the same tool again on what it made: 3ds Max's
    /// caddy "+" (Ctrl+Enter).
    void ApplyAndRepeat();
    /// The open preview's amount, and what setting it landed on.
    f32 Amount() const;
    void SetAmount(f32 amount);
    /// The level's own presses (§3.7, §3.10): Collapse and Remove at Vertex and
    /// Edge, Hard and Soft at Edge, Cap at Border, Delete and Flip at Polygon.
    void Collapse();
    void Remove();
    void Delete();
    void Cap();
    void Flip();
    void Sharpen(bool hard);
    /// The Topology group's presses (§3.3, §3.4), at the Polygon level over the
    /// selected polygons and at the Mesh level over every offered mesh.
    void ToPolygons();
    void Retriangulate();
    void Triangulate();
    /// To Polygons' counts line, on a copy.
    edit::JoinCount DissolveCounts();
    /// To Quads (§5.4): the join written as the session's gesture, or
    /// re-planned from its captured meshes when one is open.
    void ToQuads();
    /// The counts line, re-planned on a copy while the parameters move.
    edit::JoinCount JoinCounts();
    /// The open gesture's Apply and Cancel: Enter, Esc, the panel's buttons.
    void ApplyGesture();
    void CancelGesture();
    /// Esc at a level: a click mode ends, a drag or a preview is cancelled.
    /// False when there was nothing to end.
    bool Escape();
    /// The last command's refusal sentence (a catalog key), until the next one.
    const char* Refusal() const {
        return refusal_;
    }

private:
    enum class ClickMode : u8 { None, TargetWeld, Turn, EditTriangulation, InsertVertex, LoopCut, Cut };
    /// The Mesh level has no views of its own: the Topology section's
    /// commands prepare them here, over the meshes the level would offer.
    edit::ElementScope MeshLevelScope(edit::EditSession& session);
    std::vector<u8> OfferedAt(edit::EditSession& session) const;
    struct Offered {
        u32 mesh = 0;
        const edit::PreparedMesh* view = nullptr;
    };
    void StandDown();
    void UpdateViews(edit::EditSession& session, const std::vector<u8>& offered);
    void UpdateDrawn(edit::EditSession& session);
    void Interact(edit::EditSession& session, bool blocked);
    /// The gizmo over the selection (§5.3); whether it has the pointer.
    bool RunTransform(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Target Weld's two clicks.
    void RunClickMode(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The pointer while a tool's preview is up (§5.4): a click applies, a
    /// right click cancels, nothing selects.
    void RunPreview(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The dragged meshes' geosets handed to the renderer (§6.1); false while
    /// one refuses (the rebuilt actor has not uploaded yet).
    bool LiveWrite(edit::EditSession& session);
    /// How much of the world one pixel covers at the selection's own depth, so
    /// a drag moves the amount a pixel at a time.
    f32 WorldPerPixel(edit::EditSession& session);
    /// Where along the hovered edge the pointer is, in [0, 1] from its first
    /// end: what Insert Vertex splits at.
    f32 EdgeParameterAt(edit::EditSession& session, const edit::ElementPick& pick, ImVec2 at);
    /// Cut's own frame: the chain of clicks, and what ends it.
    void RunCutMode(ImDrawList* dl, edit::EditSession& session, bool blocked);
    edit::ElementScope Scope(edit::EditSession& session);
    /// Remember @p refusal's sentence for the panel; true when it refused.
    bool Show(const edit::ToolRefusal& refusal);
    void Publish(edit::EditSession& session);
    edit::ElementViews& Views(edit::EditSession& session);
    std::vector<edit::PickTarget> Targets(edit::EditSession& session) const;
    edit::PickView PickViewAt(ImVec2 pointer) const;

    UiContext& ctx_;
    tools::CameraProjection camera_;
    std::vector<u8> offered_;
    bool preparing_ = false;
    bool wantsMouse_ = false;
    /// BlockForFrame's request, taken by the next Build.
    bool blockFrame_ = false;
    // What is under the pointer, in the prepared view's numbering.
    edit::ElementPick hovered_;
    ImVec2 castAt_{-1.0f, -1.0f};
    u32 castSerial_ = ~0u;
    bool pressing_ = false;
    bool dragging_ = false;
    ImVec2 pressAt_{0.0f, 0.0f};
    std::vector<ImVec2> lasso_;
    // The renderer's side, re-sent when it moved.
    edit::FlagPublisher flags_;
    u32 mapsSerial_ = 0;
    u32 publishedActor_ = 0;
    u32 facesFor_ = ~0u; ///< The maps' serial the face ids were sent for.
    // SkinPrint is taken once per generation.
    u32 printGeneration_ = ~0u;
    std::vector<u64> prints_;
    // The shots': prepare on the spot, and select a loop once the views are up.
    bool prepareNow_ = false;
    bool shotLoop_ = false;
    void MakeShotLoop(edit::EditSession& session);
    struct ShotMove {
        u8 stage = 0; ///< 0 none, 1 begin, 2 move once mapped, 3 done.
        Vector3f by{0, 0, 0};
        bool end = false;
        bool weld = false;
    } shotMove_;
    u8 shotQuads_ = 0; ///< 1 preview, 2 preview and apply.
    bool shotExtrude_ = false;
    bool shotChamfer_ = false;
    f32 shotAmount_ = 0.0f;
    void RunShotMove(edit::EditSession& session);
    // The tools.
    ClickMode clickMode_ = ClickMode::None;
    u32 clickMesh_ = ~0u;
    u32 clickElement_ = ~0u; ///< The first click's point or edge; none yet.
    edit::MoveDrag drag_;
    bool moving_ = false;
    /// The move in flight was started by the gizmo, not by the shot harness:
    /// only that one is ended by the mouse button coming up.
    bool gizmoDrag_ = false;
    /// A live write some geoset refused: sent again every frame until it
    /// lands, as the flags are, so a drag held still after a first edit's
    /// rebuild still shows where it is.
    bool livePending_ = false;
    /// Cut's chain (§3.14): where the last click landed, and the mesh it is on.
    ::whiteout::models::wem::geom::CutPoint cutFrom_;
    u32 cutMesh_ = ::whiteout::models::wem::kInvalidIndex;
    bool cutting_ = false;
    /// Loop Cut's ring, repainted as Hovered while the pointer is on an edge.
    std::vector<u32> ringed_;
    /// A drag that is setting the open preview's amount (§5.4 step 2).
    bool amountDragging_ = false;
    f32 amountAtPress_ = 0.0f;
    edit::SelectionFrame dragFrame_; ///< Where the gizmo stood at `began`.
    Matrix44f dragDelta_ = Matrix44f::identity(); ///< The drag's last delta, document space.
    Matrix44f docToRender_ = Matrix44f::identity();
    Matrix44f renderToDoc_ = Matrix44f::identity();
    const char* refusal_ = nullptr;
    std::vector<u8> offeredBefore_;
    bool previewPress_ = false;
    // The counts lines, kept until the selection, the document, the level or
    // the parameters move.
    edit::JoinCount joinCount_;
    u32 joinSerial_ = ~0u;
    u32 joinGeneration_ = ~0u;
    u64 joinParams_ = ~0ull;
    edit::JoinCount dissolveCount_;
    u32 dissolveSerial_ = ~0u;
    u32 dissolveGeneration_ = ~0u;
    u64 dissolveParams_ = ~0ull;
};

} // namespace whiteout::flakes

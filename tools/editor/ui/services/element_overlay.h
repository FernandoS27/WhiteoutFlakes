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
#include "edit/derived_value.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/mesh_pose.h"
#include "edit/mesh_primitive.h"
#include "edit/mesh_steps.h"
#include "edit/retopo_edits.h"
#include "edit/shift_path.h"
#include "edit/transform_pivot.h"
#include "ui/drag_select.h"
#include "ui/hotkeys.h"
#include "ui/services/boolean_tool.h"
#include "ui/services/soft_selection_preview.h"
#include "ui/tool_caddy.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
struct LiveGesture;
enum class TransformTool : u8;
}

/// Whether a right click on @p tool's preview asks its last step again.
bool StepsAskAgain(edit::ToolId tool);
/// "Onto: " and the mesh Conform lays on, for its caddy and its pick.
std::string ConformOnto(const edit::EditSession& session, u32 mesh);

/// The key that starts a mesh tool, at the levels where it does.
struct MeshToolKey {
    hotkeys::Hotkey hotkey;
    /// Bit `1 << MeshLevel` per level.
    u8 levels;
    edit::ToolId tool;
};
/// Every such key: what the viewer's keys run and what the tooltips name.
std::span<const MeshToolKey> MeshToolKeys();
/// The key that starts @p tool at @p level, or Hotkey::Count when none does.
hotkeys::Hotkey MeshToolHotkey(edit::ToolId tool, edit::MeshLevel level);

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
    /// A shape is being stepped out in the view (UX §7.6). At the Mesh level
    /// this is the one thing this overlay runs, and the Mesh overlay stands
    /// down for it so the click that places the shape picks no mesh.
    bool Placing() const {
        return armed_ == edit::ToolId::Primitive && stepping_;
    }
    /// This overlay has the button at the MESH level: a shape being stepped
    /// out, or the transform gizmo under the pointer or in a drag (UX §7.5,
    /// §7.6). The Mesh overlay keeps its ghosts and its marks and lets the
    /// button alone while it is true -- a mesh picked from under a gizmo handle
    /// is a selection nobody asked for.
    bool Grabbed() const {
        return Placing() || gizmoHot_ || boolean_.IsOpen();
    }
    /// A gizmo drag of elements is in flight: what Cancel puts back mid-drag.
    bool Moving() const {
        return moving_;
    }
    /// The wheel is this level's this frame (UX §7.3): Connect's and Loop Cut's
    /// open previews read it as their segment count, so the camera's zoom
    /// stands down for exactly as long as one of them is up.
    bool WantsScroll() const {
        return wantsScroll_;
    }

    // ---- Soft selection, snapping and the pivot (EDIT_MODE_MODELLING_DESIGN.md
    // §5.8, §5.10; element_transform.cpp) ----
    /// What the setting's keys and buttons do, a drag in flight weighed again
    /// as it changes: on or off, the falloff after this one, and the reach
    /// @p steps longer or shorter. Each says beside the pointer what it left.
    void SwitchSoft();
    bool SoftOn() const;
    void NextSoftFalloff();
    void StepSoft(i32 steps);
    /// Snapping on or off, and what it snaps to: the one after this, or with
    /// snapping off this one, turned on.
    void SwitchSnap();
    void NextSnapTarget();
    /// What turns work about: @p mode, or the one after the mode it has. The
    /// placed point asks for its click the first time.
    void SetPivot(edit::PivotMode mode);
    void NextPivot();
    /// The next click in the view puts the pivot there; pressed again, none does.
    void PlacePivot();
    const ui::SoftSelectionPreview& Soft() const {
        return soft_;
    }

    // ---- The UV workspace (EDIT_MODE_UV_DESIGN.md §10.2) ----
    /// The levels' maps and views made for the UV workspace, as a level makes
    /// them each frame, and the scope its commands run in. The views are the
    /// levels' own, so entering either from the other prepares nothing twice.
    edit::ElementScope UvScope(edit::EditSession& session);
    /// Every mesh the Mesh level would let you pick (EDIT_MODE_MESH §3.4),
    /// selected or not: what the UV window's mesh list offers.
    std::vector<u8> PickableAt(edit::EditSession& session) const;
    /// A tool that lists every mesh itself (the Soft Body's *Meshes*) is
    /// offered them all, whatever the Mesh level has picked: there the picks
    /// are not in sight to narrow by.
    void OfferEveryMesh(bool every) {
        everyMesh_ = every;
    }
    /// Per offered mesh, what the UV workspace marks beside the selection: the
    /// edges a set's UVs are cut along, the marks not yet a cut (EDIT_MODE_UV
    /// §10.2), and the faces stretched past the panel's threshold (§10.3).
    struct UvMarks {
        std::vector<std::vector<u32>> cuts;
        std::vector<std::vector<u32>> marks;
        std::vector<std::vector<u32>> flagged;
    };
    /// The UV selection published through the levels' own path: the cage and
    /// its dots, then per offered mesh the elements at @p level that @p selected
    /// names (points, edges or polygons) and @p marks, re-sent when @p serial
    /// moves, and the hover. A selection repaints the element (the one rule for
    /// overlays).
    /// The Normals workspace's two views of the same cage: `cuts` drawn as
    /// hard edges, bold and in the cage's colour, and each face tinted by the
    /// group the host gave its triangles.
    struct PublishViews {
        bool hardEdges = false;
        bool groups = false;
        /// The cage even with the viewport's Edges off: a value being dragged
        /// is previewed on its edges.
        bool keepCage = false;
        /// The selection is drawn in a window of its own as well, and with the
        /// viewport's Edges off, or Vertices at their level, there alone: the
        /// model is then there to be seen under its texture.
        bool inWindow = false;
    };
    /// Whether the viewport's Edges have the cage up.
    bool CageShown() const;
    void PublishUv(edit::EditSession& session, edit::MeshLevel level,
                   const std::vector<std::vector<u32>>& selected, const UvMarks& marks, u32 serial,
                   u32 hoverMesh, const std::vector<u32>& hover, edit::MeshLevel hoverLevel,
                   const PublishViews& shown);
    /// An overload, not a `= {}` default: Clang rejects a default argument that
    /// needs the nested struct's member initializers before the class is complete.
    void PublishUv(edit::EditSession& session, edit::MeshLevel level,
                   const std::vector<std::vector<u32>>& selected, const UvMarks& marks, u32 serial,
                   u32 hoverMesh, const std::vector<u32>& hover, edit::MeshLevel hoverLevel) {
        PublishUv(session, level, selected, marks, serial, hoverMesh, hover, hoverLevel, PublishViews{});
    }
    /// The 3D pick's inputs, for the Seam tool.
    std::vector<edit::PickTarget> UvTargets(edit::EditSession& session) const {
        return Targets(session);
    }
    /// `edit::ShortestPath` in @p mesh at the session's level, round what no
    /// click takes: hidden components, and Live Symmetry's copies. A
    /// Shift-click's, here and in Normals.
    std::vector<u32> PathTo(edit::EditSession& session, u32 mesh, std::span<const u32> from, u32 to,
                            bool partialLoop);
    edit::PickView UvPickViewAt(ImVec2 pointer) const {
        return PickViewAt(pointer);
    }
    /// The camera's look and up in document space: UV's Project From view.
    /// False with no actor.
    bool CameraInDocument(edit::EditSession& session, Vector3f& ahead, Vector3f& up) const;
    /// A marquee's or a lasso's pixels in this view's NDC, for the UV view's
    /// polygon pick.
    std::vector<Vector2f> UvNdc(std::span<const ImVec2> pixels) const {
        return ui::PixelsToNdc(pixels, ImVec2(camera_.origin.x, camera_.origin.y),
                               ImVec2(camera_.size.x, camera_.size.y));
    }

    // ---- The Selection group's commands and keys (§4.3) ----
    void Run(edit::ElementCommand command);
    /// Shortest Path, and with @p partialLoop Partial Loop. Two elements already
    /// selected are joined at once; otherwise it is in hand until put down: a
    /// click sets where the path starts, and each one after it where it goes on
    /// to (3ds Max's Point-to-Point Selection). Pressed again, it is put down.
    void Path(bool partialLoop);
    bool PathArmed(bool partialLoop) const {
        return clickMode_ == ClickMode::Path && pathLoop_ == partialLoop;
    }
    /// What the next click does, a catalog key; null with no path in hand.
    const char* PathStepKey() const;
    /// The loops through the selected edges, removed as Remove takes edges.
    void DissolveLoop();
    int SelectIssues(edit::MeshLevel level, std::vector<u32> edit::MeshIssues::* field);
    void ArmSwiftLoop();
    bool SwiftArmed() const { return swift_ && LoopCutArmed(); }
    bool HideComponents(bool isolate);
    /// Show All inside the meshes. False where the meshes are to be shown too:
    /// with nothing hidden inside one, and at the Mesh level.
    bool ShowComponents();
    bool HasHiddenComponents() const;
    void CollapsePair(bool last);
    /// Convert the active level's selection to @p to's; Ctrl+Shift encloses.
    void Convert(edit::MeshLevel to, bool enclosed);
    /// Z: the orbit to the selected elements; false with nothing selected, when
    /// the caller frames the meshes instead.
    bool FrameSelection();
    /// The orbit to @p selected, per mesh the elements at @p level in the
    /// views' numbering: what the UV workspace's Z frames its own selection
    /// through (EDIT_MODE_UV_AUDIT.md S1). False when there is none.
    bool FrameElements(edit::EditSession& session, edit::MeshLevel level,
                       const std::vector<std::vector<u32>>& selected);

    /// The shots have no pointer: select through the same commands.
    void SelectLoopForShot();
    /// And no drag: the gizmo's began, changed and ended, driven. @p by moves
    /// the selection (document space) once the first edit's rebuild has
    /// landed; with @p end the move is journalled, else the shot shows its
    /// live write. With @p weld, the primary point snaps onto a neighbour
    /// instead and Weld on Snap closes the edge between them. @p gestures
    /// ended moves are made in turn, each by @p by: the first edit's release
    /// rebuilds, a later one keeps the actor (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
    /// §4.3) -- or, with @p rebuildLast, is rebuilt anyway, the picture to
    /// hold it against.
    void MoveForShot(Vector3f by, bool end, bool weld, u8 gestures = 1, bool rebuildLast = false);
    /// To Quads' preview over the selected polygons, once the views are up;
    /// with @p apply it is journalled, so the shot shows the joined cage.
    void ToQuadsForShot(bool apply);
    /// The shot's extrude: the loop's polygons lifted to @p amount, left open
    /// so the preview and its panel are on screen. With @p apply 1 it is
    /// applied, which redraws its mesh in place
    /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3); with 2 the whole actor is
    /// rebuilt after, the picture to hold that against.
    void ExtrudeForShot(f32 amount, u8 apply = 0);
    /// The same loop's polygons hinged on the boundary edge nearest the
    /// selection's centre on screen, the preview open at @p degrees (§3.8).
    void HingeForShot(f32 degrees);
    /// The border loop the Border level found, taken at the EDGE level instead:
    /// the same edges, held as the level that picks them one at a time holds
    /// them (§5.2). The panel must have set the Border level, which is what
    /// finds the loop. On its own this leaves a selection and starts nothing,
    /// which is what a shot driving `--ui-shot-key shift+e` wants.
    void SelectBorderRunForShot();
    /// The same selection, then extruded to @p amount and left open.
    void ExtrudeEdgeForShot(f32 amount);
    /// The shot's chamfer: the loop's edges cut to @p amount, left open.
    void ChamferForShot(f32 amount);
    /// The same loop's vertices cut off, three fifths of the way to where two
    /// cuts on one edge meet, left open.
    void ChamferVertexForShot() {
        shotChamferVertex_ = true;
    }
    /// The shot's connect: the loop's edges joined with @p segments loops, the
    /// slide left at @p amount so the handle riding the rail is on screen.
    void ConnectForShot(f32 amount, u32 segments);
    /// The shot's slice: every polygon selected and the plane armed, once the
    /// views are up -- there is nothing to select before they are.
    void SliceForShot() {
        shotSlice_ = true;
    }
    /// The shot's weld: every vertex selected and the threshold armed, so the
    /// rings and the count are what the picture shows.
    void WeldRingForShot(f32 threshold) {
        shotWeld_ = threshold;
    }
    /// The shot's divide: the loop's edges selected and the cuts armed, so the
    /// ticks where they will land are on screen.
    void DivideForShot(u32 parts) {
        shotDivide_ = parts;
    }
    /// Live Symmetry placed over the meshes it reaches, on the caddy's @p planes
    /// or, past them, radial; with @p on the mode is turned on, before the shot
    /// selects or moves anything.
    void SymmetryForShot(u32 planes, bool on) {
        shotSymmetry_ = static_cast<i32>(planes);
        shotSymmetryOn_ = on;
    }
    /// The shot's symmetrize: every polygon selected and the plane armed on
    /// @p axis, so the plane, its shaded source side and the mirrored half are
    /// what the picture shows.
    void MirrorForShot(u32 axis) {
        shotMirror_ = static_cast<i32>(axis);
    }
    /// The shot's make planar: every polygon selected and the plane armed, with
    /// @p axis 3 for the fit, so the travel lines onto it are on screen.
    void PlanarForShot(u32 axis) {
        shotPlanar_ = static_cast<i32>(axis);
    }
    /// The shot's dissolve preview: every polygon selected and @p tool's edges
    /// lit, which is what a hand on its angle asks for (UX §7.5).
    void DissolveForShot(edit::ToolId tool) {
        shotDissolve_ = tool;
    }
    /// The shot's Polygon-level bridge: two polygons a way apart selected and
    /// bridged at once, so the band between their rims is on screen (§3.16).
    void BridgeFacesForShot() {
        shotBridge_ = true;
    }
    /// The shot's shell: a primitive made INTO the selected mesh rather than as
    /// a mesh of its own (§3.16).
    void ShellForShot(edit::PrimitiveKind kind) {
        shotShell_ = static_cast<i32>(kind);
    }
    /// The shot's Create: @p kind armed and left on its first step, so a
    /// pointer shows the shape waiting to be placed and `--ui-shot-drag`'s
    /// press places it and its move sizes the base (UX §7.6).
    void CreateStepForShot(edit::PrimitiveKind kind) {
        shotArmCreate_ = static_cast<i32>(kind);
    }
    /// The shot's Create, MADE: @p kind armed and applied in one frame, so the
    /// picture is of the new mesh rather than of a shape waiting to be placed.
    void CreateNowForShot(edit::PrimitiveKind kind) {
        shotMakeCreate_ = static_cast<i32>(kind);
    }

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
    /// Move, Rotate or Scale picked: the hand asks for the gizmo back, so a click
    /// mode is put down with it, a cut keeping what it has cut.
    void PickGizmo(edit::TransformTool tool);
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
    /// Weld (§3.6). Armed rather than run (UX §5.3): the threshold goes on
    /// screen as a ring at every selected point, with a live count of what
    /// would merge, and Apply is what welds.
    void Weld();
    /// The weld itself, which Apply runs.
    void WeldNow();
    /// The tools with an amount (§3.8): each opens a preview, and pressing one
    /// again with another type re-plans it. Extrude and Inset are the Polygon
    /// level's, Border Extrude the Border level's.
    void Extrude();
    void Inset();
    /// Poke: a raised centre in each polygon, its height the amount.
    void Poke();
    /// Hinge (§3.8): the polygons swung about one of their edges, which its
    /// second step picks; the amount is the angle.
    void Hinge();
    void Chamfer();
    /// The parts tools (§3.16): Detach its three ways, Duplicate, Create
    /// Polygon, Bridge, and a primitive at the gizmo's place. Detach's plain
    /// button and Create arm (UX §6); Detach's menu names a way outright and
    /// runs it, because a menu that named one and then asked again would be
    /// asking twice.
    void Detach(edit::DetachTo to);
    void DetachArmed();
    /// Detach's first way, which its ribbon button, its key and its wheel
    /// sector all take, so none of them can pick a different first way.
    void DetachToNewMesh() {
        DetachArmed();
    }
    void Duplicate();
    /// Create Polygon: fills three or more selected vertices at once, as
    /// Blender's F does; otherwise arms drawing one a corner at a time.
    void CreatePolygon();
    bool PolygonArmed() const {
        return clickMode_ == ClickMode::CreatePolygon;
    }
    void Bridge();
    void Primitive(edit::PrimitiveKind kind);
    /// Symmetrize (§3.15) and Make Planar (§3.17). Armed rather than run
    /// (UX §5.2): the plane they act on goes on screen first, and Apply is
    /// what commits. A second press of the same button applies it too.
    void Symmetrize();
    /// Live Symmetry (EDIT_MODE_SYMMETRY_DESIGN.md §5): off where it is on, else
    /// its plane placed as Symmetrize's is, and Apply turns it on.
    void Symmetry();
    /// Its plane placed again, on or off.
    void PlaceSymmetry();
    /// On for what the switch would act on.
    bool SymmetryOn() const;
    bool SymmetryArmed() const {
        return armed_ == edit::ToolId::Symmetry;
    }
    void MakePlanar();
    /// The Control Gizmo: a lattice fitted round the selected meshes (Mesh
    /// level) or polygons (Polygon level), whose points the gizmo moves to bend
    /// what is inside. An open gesture, so Apply journals it and Esc puts it back.
    void ControlGizmo();
    /// Mirror (Mesh level): its plane armed at the pivot with the reflection
    /// drawn, the caddy beside it, and Apply what reflects.
    void Mirror();
    bool MirrorArmed() const {
        return armed_ == edit::ToolId::Mirror;
    }
    /// Boolean (Mesh level, EDIT_MODE_BOOLEAN_DESIGN.md §5): the selection's
    /// primary the target, the rest the operands, or the operands picked next;
    /// @p op is set first. Pressed again with the same operation, it applies.
    void Boolean(u32 op);
    bool BooleanOpen() const {
        return boolean_.IsOpen();
    }
    /// Enter and Esc while it is up.
    void ApplyBoolean();
    void CancelBoolean();
    /// All, None and Invert over the lattice's points while one is open. False,
    /// with nothing done, when none is.
    bool LatticeSelect(edit::ElementCommand command);
    /// What the rows of the tool in hand changed this frame, in the caddy or the
    /// panel: its amount set, a press run, or the tool planned again.
    void FieldEdited(const ToolFieldEdit& change);
    /// The shot's Control Gizmo: opened over the selection with @p divisions,
    /// and the lattice's top far corner pulled by @p pull (document space) once
    /// the first edit's rebuild has landed, so the bend is on screen.
    void LatticeForShot(u32 divisions, Vector3f pull) {
        shotLattice_ = 1;
        shotLatticeDivisions_ = divisions;
        shotLatticePull_ = pull;
    }
    /// The shot's Mirror: armed over the selected meshes on @p axis, and with
    /// @p apply run with @p copy, so the reflected copy is what is on screen.
    void MirrorToolForShot(u32 axis, bool apply, bool copy) {
        shotMirrorTool_ = static_cast<i32>(axis);
        shotMirrorApply_ = apply;
        shotMirrorCopy_ = copy;
    }
    /// Whether a press is armed with its plane up, so the wheel and the panel
    /// can tell.
    /// Light the edges @p tool would take away, for this frame (UX §7.5).
    ///
    /// The Mesh panel asks while the pointer is on To Quads' or To Polygons'
    /// own controls, and the caddy asks while it is on its rows: reaching for
    /// the angle is what asks "which edges?", and lighting them for as long as
    /// a section happens to be open would light them all day. Published per
    /// frame like the wheel's claim, so an ask never outlives its frame.
    void AskDissolvePreview(edit::ToolId tool) {
        dissolveAsk_ = tool;
    }

    bool ToolArmed() const {
        return armed_ != edit::ToolId::None;
    }
    /// The armed tool's Apply, as its caddy's: what Enter does with no
    /// preview open.
    void ApplyArmedTool() {
        ApplyArmed();
        StopSteps();
    }
    /// §3.14's presses: Connect (a press at the Vertex level, a preview at the
    /// Edge level), Divide, and Slice over the gizmo's plane.
    void Connect();
    void Divide();
    void Slice();
    /// Apply, then start the same tool again on what it made: 3ds Max's
    /// caddy "+" (Ctrl+Enter).
    void ApplyAndRepeat();
    /// Extrude again by the last applied height, the steps' shape with it, on
    /// what is selected now: Blender's Shift+R. The Polygon, Border and Edge
    /// levels', the last two by their own last distance.
    void RepeatExtrude();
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
    /// What a counts line is planned for.
    struct CountKey {
        u32 generation = 0;
        u32 selection = 0;
        edit::MeshLevel level = edit::MeshLevel::Mesh;
        std::vector<u32> meshes; ///< The Mesh level's picks, which move no serial.
        std::array<f32, 3> params{};
        bool operator==(const CountKey&) const = default;
    };
    using ShownCount = edit::Shown<CountKey, edit::JoinCount>;
    /// To Polygons' counts line, planned on a copy on a worker: the last one
    /// that landed until the one for the document as it stands does.
    ShownCount DissolveCounts();
    /// To Quads (§5.4): the join written as the session's gesture, or
    /// re-planned from its captured meshes when one is open.
    void ToQuads();
    /// Retopologize (EDIT_MODE_RETOPOLOGY_DESIGN.md §3): the meshes the
    /// presses above take, rebuilt as quads on a task with progress and Cancel;
    /// one entry, written only if the session has not moved since it began.
    void Retopologize();
    bool Retopologizing() const {
        return retopoRunning_;
    }
    struct RetopoStatus {
        enum class Outcome : u8 { None, Written, Cancelled, Stale, Failed };
        Outcome outcome = Outcome::None;
        edit::RetopoSummary summary;
        f64 seconds = 0.0;
    };
    /// The last run's result, for the panel's line.
    const RetopoStatus& LastRetopo() const {
        return retopoStatus_;
    }
    /// The triangles of the meshes Retopologize would take, for its target.
    u32 RetopoTriangles();
    /// The counts line, re-planned on a copy while the parameters move; on a
    /// worker, as `DissolveCounts`.
    ShownCount JoinCounts();
    /// A gizmo, lattice or amount drag in hand: it writes the document every
    /// frame, so a readout of the whole document waits for its release.
    bool Dragging() const {
        return moving_ || latticeMoving_ || amountDragging_ || circleDrag_.on;
    }
    /// An open Circularize's axis on to the next: the fit, X, Y, Z and the view,
    /// past any its selection is edge-on to. False with none open.
    bool NextCircleAxis();
    /// Run the open gesture's tool again with what its fields now say (§5.4
    /// step 3): what a re-planning field does when it is let go, in the caddy
    /// and in the panel alike. A tool with nothing re-plannable is left as it is.
    void ReplanLive();
    /// The open gesture's Apply and Cancel: Enter, Esc, the panel's buttons.
    void ApplyGesture();
    void CancelGesture();
    /// Esc: the tool in hand is put down whole, in one press, and a drag or a
    /// preview is cancelled. False when there was nothing to end.
    bool Escape();
    /// The last command's refusal, or the line it left when it ran, in the
    /// interface's words until the next one; empty for neither.
    std::string Refusal() const;

    // ---- The transform bar's type-in ----
    /// The gizmo stood idle over a selection last frame: nothing armed, no
    /// preview, no drag. Only then does a typed value move anything.
    bool TypeInReady() const {
        return typeInReady_;
    }
    /// The selection's centroid as the gizmo last stood on it, document space.
    Vector3f TypeInCentre() const {
        return typeInCentre_;
    }
    /// The selection through @p delta (document space, row vectors): a move
    /// begun, written and ended at once, so one journal entry.
    void TypeIn(const Matrix44f& delta);

    /// Start @p tool through the very entry its ribbon button uses, so the
    /// panel, the ribbon and the wheel cannot start the same tool three
    /// different ways. A tool that does not run at this level does nothing.
    void StartToolById(edit::ToolId tool);
    /// The tool in hand and the step it is on, for the panel's own line.
    const edit::MeshDraft& Draft() const {
        return draft_;
    }
    /// The views prepared on the spot, never on a task: a command's, which runs
    /// once and cannot wait (Physics' *By bone*, EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2).
    edit::ElementScope CommandScope(edit::EditSession& session) {
        return MeshLevelScope(session);
    }

private:
    bool swift_ = false;
    bool swiftDragging_ = false;
    enum class ClickMode : u8 {
        None,
        TargetWeld,
        Turn,
        EditTriangulation,
        InsertVertex,
        LoopCut,
        Cut,
        CreatePolygon,
        Path,
    };
    /// The Mesh level has no views of its own: its tools prepare
    /// them here, over the meshes the level would offer.
    edit::ElementScope MeshLevelScope(edit::EditSession& session);
    std::vector<u8> OfferedAt(edit::EditSession& session) const;
    /// Into `offered_` in place: every scope made this frame spans it.
    void SetOffered(const std::vector<u8>& offered);
    struct Offered {
        u32 mesh = 0;
        const edit::PreparedMesh* view = nullptr;
    };
    void StandDown();
    /// Where a tool is taken up: the document, its mode, workspace and level.
    struct ToolPlace {
        const void* document = nullptr;
        const void* session = nullptr;
        u8 mode = 0;
        u8 workspace = 0;
        u8 level = 0;
        bool operator==(const ToolPlace&) const = default;
    };
    ToolPlace PlaceNow(const edit::EditSession* session) const;
    /// @p mode taken up, or put down when it is the one in hand.
    void ArmClickMode(ClickMode mode);
    /// The tool in hand down, whatever shape it has -- armed, stepping or a
    /// click mode -- so that two are never in hand (DRF-2). An open preview is
    /// the session's, settled by whatever starts the next.
    void PutDownTool();
    /// The Mesh level's narrow path: Create and the transform gizmo, and
    /// nothing else. A shape is MADE rather than changed and a mesh is moved
    /// whole, so neither picks anything -- which is what the rest of this
    /// overlay needs its prepared views for, and why the level stood the whole
    /// of it down (§4.2, UX §7.5, §7.6).
    void BuildMeshLevel(edit::EditSession& session, bool wheelBlocked);

    // ---- The steps (mesh_steps.h, UX §2) ----

    /// Keep @ref draft_ in step with whatever the overlay is actually running.
    /// The tool in hand is derived once per frame and a change re-begins it, so
    /// the four ways a tool can be started do not each have to wire a draft in.
    void SyncDraft(edit::EditSession& session);
    /// Start @p tool at the session's level: the selection closes its first
    /// step when it can, and otherwise the tool waits for the click that says
    /// what it works on. Nothing happens if it does not run at this level.
    void StartTool(edit::ToolId tool);
    /// Put the tool down and forget the step it was on.
    void StopSteps();
    /// The draft's picking step: hover the kind the step wants and let a left
    /// click close it. True while it holds the pointer.
    bool RunPickStep(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Make @p pick the level's selection, as a plain click would -- or add it
    /// to what is there, which is how a second loop joins the first.
    bool SelectPick(edit::EditSession& session, const edit::ElementPick& pick, edit::MeshLevel level,
                    bool add = false);
    /// Hand @p tool over now that its target is settled: open its gesture, arm
    /// its plane or its ring, whichever it has. The same `element_edits.h`
    /// entry the ribbon used to call outright.
    bool BeginDraftTool(edit::EditSession& session, edit::ToolId tool, edit::MeshLevel level);
    /// A tool whose only step was its target: run it, now that it has one.
    void RunFinishedTool(edit::EditSession& session, edit::ToolId tool);
    /// A press (Collapse, Delete, Cap, Hard...) taken up as a tool: what was
    /// armed goes down, and nothing selected asks for the target (DRF-5).
    void PressTool(edit::ToolId tool);
    /// The press itself, over the current selection.
    void RunPress(edit::EditSession& session, edit::ToolId tool);
    /// Close the step the pointer just answered and open whatever comes next --
    /// another pick, a gesture with a handle, or the end of the tool.
    void CloseStep(edit::EditSession& session);
    /// Every step is answered: run it, and put the tool down.
    void FinishDraft(edit::EditSession& session);
    /// The plane steps (UX §5.1, §5.2): `Where` lays the first point of the cut
    /// down, `Aim` turns the plane about it so the line drawn from that point to
    /// the pointer is the line it cuts along. True when the pointer answered.
    bool AimPlaneStep(edit::EditSession& session, edit::MeshStep step, bool blocked);
    /// Create's steps (UX §7.6): `Where` puts the shape on the ground, `Base`
    /// or `Radius` sizes it there, `Rise` raises it. Each one writes the place
    /// and the size the caddy shows and Apply builds, so the box on screen, the
    /// numbers in the box and the mesh made are one answer. True when the
    /// pointer answered the step.
    bool AimPrimitiveStep(edit::EditSession& session, edit::MeshStep step, bool blocked);
    /// Poke's `Where` (3ds Max's Insert Vertex on a polygon): the pointer on a
    /// selected polygon is where its tip goes, every other one's the same
    /// offset from its own middle, fans drawn; a click sets it and opens the
    /// height.
    bool RunPokeWhere(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The pointer as `mesh_primitive.h` reads it, in the document's space.
    /// False with no actor to take it into, or no pointer at all.
    bool PrimitiveRayAt(edit::EditSession& session, edit::PrimitiveRay* ray) const;
    /// The shape as measured so far, written where the box, the caddy's Size
    /// row and `ApplyArmed` already read it: they cannot then disagree.
    void WritePrimitive(edit::EditSession& session);
    /// A construction tool's value step (Bridge, Bevel, Array, Grid Fill,
    /// Stitch): a drag or the wheel sets the number its caddy shows, the
    /// preview follows, and Apply builds it.
    void RunMeasureStep(edit::EditSession& session, edit::MeshStep step, bool blocked);
    /// Its caddy and preview go up as its first value step opens.
    void OpenMeasureStep(edit::EditSession& session);
    /// What Array turns and scales about: the selection's centre, or the origin.
    Vector3f ConstructionPivot(edit::EditSession& session);
    /// Whether the selection can answer a tool's first step. At the Mesh level
    /// the offered meshes always can, which is what a whole-mesh press runs on.
    bool HaveTarget(const edit::EditSession& session) const;
    /// What a second pick would add to: border loops at the Border level, runs
    /// of edges at the Edge level, else elements, over the offered meshes.
    u32 TargetsHeld(edit::EditSession& session, edit::MeshLevel level);
    /// The level the hover was PICKED at, which is not always the session's:
    /// Edit Triangulation picks corners at the Polygon level and a loop cut
    /// rings an edge. Publishing a corner through the Polygon level lit the
    /// face with the same number, or nothing at all.
    edit::MeshLevel HoverLevel(edit::MeshLevel level) const;
    /// The line beside the pointer: what the next left click does, and under it
    /// what a right click does. Drawn for whatever tool is in hand, which is
    /// §7.7's "a mode you are in and cannot tell you are in is a trap".
    void DrawStepHint(ImDrawList* dl) const;
    void UpdateViews(edit::EditSession& session, const std::vector<u8>& offered);
    /// An open preview applied before a selection key reads the views, and
    /// @p then held until they are of what it left (SEL-2). False, with
    /// nothing held, when no preview was open.
    bool SettleForSelection(edit::EditSession& session, std::function<void()> then);
    std::function<void()> afterSettle_;
    void UpdateDrawn(edit::EditSession& session);
    void Interact(edit::EditSession& session, bool blocked);
    /// The gizmo over the selection (§5.3); whether it has the pointer.
    bool RunTransform(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Target Weld's two clicks.
    void RunClickMode(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The pointer while a tool's preview is up (§5.4): a click applies, a
    /// right click cancels, nothing selects.
    void RunPreview(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The open tool's own handle, at the geometry (UX §4): an arrow along the
    /// mean normal, a ring on the rim, a grip on the loop it cut. True while it
    /// has the pointer, so the free drag behind it does not also set the amount.
    bool RunAmountHandle(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The open Extrude's or Inset's step past its amount, or `Amount` when
    /// there is none: the free drag sets what it names.
    edit::MeshStep ShapeStep(const edit::LiveGesture* open) const;
    void RunShapeStep(edit::EditSession& session, edit::MeshStep step, bool blocked);
    /// Extrude's direction, or Circularize's axis, taken off an edge or a
    /// polygon (the caddy's Pick).
    void RunAimPick(edit::EditSession& session, bool blocked);
    /// Remember the edge a Connect or a Loop Cut will slide along, in document
    /// space (UX §7.3). Positions and not indices: the tool renumbers the view
    /// it was read from, and an index into that view would be stale the moment
    /// the preview opened.
    void HoldSlideRail(edit::EditSession& session, u32 mesh, u32 edge);
    /// The rail from the selection, for a Connect started with edges already
    /// picked rather than from a click.
    void HoldSlideRailFromSelection(edit::EditSession& session);
    /// Arm @p tool rather than running it (UX §5): its plane goes up, its
    /// caddy with it, and Apply is what runs it. Arming the armed tool applies.
    void ArmTool(edit::ToolId tool);
    void Disarm();
    /// Run the armed tool for real, and disarm.
    void ApplyArmed();
    /// One frame of an armed tool: its plane, the gizmo that places it and the
    /// cut it would make. True while it has the pointer.
    bool RunArmed(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Where the plane meets the surface, face by face (UX §5.1).
    void DrawCutLine(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender);
    /// Weld's threshold as a ring (UX §5.3): one to drag at the selection's
    /// centre, and the same radius drawn at every point it measures from.
    bool RunWeldRing(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Divide's cuts as ticks on the edges they will land on (UX §6).
    void DrawDivideTicks(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender);
    /// To Quads' and To Polygons' edges, lit where they are (UX §7.5): the
    /// counts line says how many, and this says which, which is the question a
    /// hand on the angle is asking.
    void DrawDissolveEdges(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender);
    /// Symmetrize, Live Symmetry and Mirror, while their plane is placed: the
    /// meshes as they will stand, planned again when anything that decides them
    /// moved (@p now for a last time before Apply).
    void PreviewPlaced(edit::EditSession& session, bool now);
    /// The planes or the line where the caddy's choices put them.
    edit::SelectionFrame SymmetryStart(const edit::ElementTools& tools) const;
    /// Mirror's plane, likewise.
    edit::SelectionFrame MirrorStart(const edit::ElementTools& tools) const;
    /// The open gesture that runs as one: null for what `PreviewPlaced` shows,
    /// which is the armed tool's picture and ends with it.
    const edit::LiveGesture* OpenTool(const edit::EditSession& session) const;
    /// Says once that an edit turned Live Symmetry off.
    void SaySymmetryLost(edit::EditSession& session);
    /// The planes of the meshes with Live Symmetry on, as outlines.
    void DrawSymmetryPlanes(ImDrawList* dl, edit::EditSession& session);
    /// Make Planar's result: every selected point where it lands, with the way
    /// it travels drawn from where it is now (UX §5.2) -- and with Each part,
    /// each part's own plane.
    void DrawPlanarPreview(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender);
    /// Make Planar's rule from the caddy, facing the view as it is now.
    edit::PlanarRule PlanarRuleNow(edit::EditSession& session) const;

    // ---- The Control Gizmo ----
    /// The lattice put round the selection, on the axes the Space row names.
    void BeginControlGizmo(edit::EditSession& session);
    /// One frame of an open lattice: its cage and points, their pick and
    /// marquee, and the gizmo over the picked points. True: the pointer is its.
    bool RunLattice(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Whether the session's open gesture is the lattice this overlay holds.
    bool LatticeAlive(const edit::EditSession& session) const;
    /// Forget the lattice: its gesture was applied, cancelled or replaced.
    void CloseLattice();
    /// Every point back at rest, or the lattice refitted with the caddy's
    /// divisions: both are a refit, the reset keeping the count it has.
    void RefitLatticeNow(bool keepCount);
    /// Where @p px meets the armed plane, in document space. False when the ray
    /// runs along the plane, which is a camera looking down its edge.
    bool PlanePointAt(ImVec2 px, const Matrix44f& toRender, Vector3f* at) const;
    /// What Create's open step is setting: a mark where a click would place
    /// it, then the shape's own wireframe -- flat on its base until its height
    /// is asked for -- with the size being set read out beside it. The mesh
    /// drawn is `BuildPrimitive`'s, which is the mesh Apply makes.
    void DrawPrimitive(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender);
    /// The shape Create just made, selected (§7.6): at the Mesh level the mesh
    /// at once; at an element level its elements, once its view is ready.
    /// @p mesh is a new mesh's index, or none for a shell, which is found by
    /// @p shell, its corners where they were put.
    void SelectMade(edit::EditSession& session, u32 mesh, std::vector<Vector3f> shell);
    void SelectMadeWhenReady(edit::EditSession& session);
    /// The caddy (UX §3): opened and closed by the gesture itself, so every way
    /// of starting a tool -- ribbon, key, wheel -- brings its controls along
    /// without needing a call site of its own.
    void RunCaddy(edit::EditSession& session);
    /// Where a caddy opens: the selection's own screen point, else the pointer.
    /// @p clear comes back as how far the selection reaches from it in pixels,
    /// which is how far the box has to stand off to leave the handle visible.
    ImVec2 CaddyAnchor(edit::EditSession& session, f32* clear);
    /// The dragged meshes' geosets handed to the renderer (§6.1); false while
    /// one refuses (the rebuilt actor has not uploaded yet).
    bool LiveWrite(edit::EditSession& session);
    /// Whether @p mesh's drawn maps were made from it as it is numbered now. A
    /// frame that reshapes it, under a drag, holds the ones made before it
    /// until the redraw it asked for: their corners and edges are other ones.
    bool MapsStand(edit::EditSession& session, u32 mesh) const;
    /// How much of the world one pixel covers at the selection's own depth, so
    /// a drag moves the amount a pixel at a time.
    f32 WorldPerPixel(edit::EditSession& session);
    /// The selection's frame, for what an open tool measures or stands by: an
    /// edge Extrude's stays at the feet of its strips, as the far edges it has
    /// picked move with its amount.
    edit::SelectionFrame ToolFrame(edit::EditSession& session, bool local);
    /// Where along the hovered edge the pointer is, in [0, 1] from its first
    /// end: what Insert Vertex splits at.
    f32 EdgeParameterAt(edit::EditSession& session, const edit::ElementPick& pick, ImVec2 at);
    /// Cut's own frame: the chain of clicks, and what ends it.
    void RunCutMode(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// Create Polygon's drawing: a corner a click, the polygon shown as it
    /// would close, and Enter, a right click or its first corner closing it.
    void RunPolygonMode(ImDrawList* dl, edit::EditSession& session, bool blocked);
    void ClosePolygon(edit::EditSession& session);
    /// Shortest Path's clicks, and the path to the pointer before each.
    void RunPathMode(edit::EditSession& session, bool blocked);
    edit::ElementScope Scope(edit::EditSession& session);
    /// What a plane is placed over: at an element level Symmetry's is whole
    /// meshes too, picked or not, so none may be left out for its view.
    edit::ElementScope PlacedScope(edit::EditSession& session, edit::ToolId tool);
    /// The Mesh workspace's pose (mesh_pose.h) as the views are to see it this
    /// frame, its matrices sampled again only when the time or the document
    /// moved; rest anywhere else.
    void SyncPose(edit::EditSession& session);
    /// `pose_`, or null at rest: what a scope and the views' refresh take.
    const edit::ViewPose* PoseOrRest() const;
    /// `SyncPose`, then whether a pose is up: asked by a tool's start, which
    /// may come from the ribbon before this frame's views.
    bool SyncedPose(edit::EditSession& session);
    /// Remember @p refusal's sentence for the panel; true when it refused.
    bool Show(const edit::ToolRefusal& refusal);
    void Publish(edit::EditSession& session);
    /// What `Publish` set, taken off the actor: the cage, the dots, the flags
    /// and the hover. The Mesh level shows none of them.
    void Unpublish();
    /// One mesh's hidden faces (`edit::HiddenFaces`), and what is left to pick.
    struct ComponentMask {
        std::vector<u8> faces;
        edit::ElementCast cast;
        edit::ViewKey key;
        const ::whiteout::models::wem::Mesh* copy = nullptr; ///< The view's, which `key` does not tell apart.
        u64 pose = 0;
    };
    std::vector<ComponentMask> masks_;
    u64 maskOwner_ = 0; ///< The session they are of.
    u32 filteredSerial_ = ~0u;
    /// `masks_` brought to the hidden faces as they stand. After the views.
    void UpdateHidden(edit::EditSession& session);
    void DropMasks();
    /// The hidden faces onto @p actor, where it does not have them. False when
    /// it refused some; a geoset still drawn from other faces than the view's
    /// keeps what it has until its redraw lands, and is no refusal.
    bool PublishHidden(edit::EditSession& session, u32 actor);
    /// Off the actor, for a view that hides nothing. The document keeps them.
    void UnpublishHidden(edit::EditSession& session);
    void FilterHidden(edit::EditSession& session);
    std::vector<u8> Barred(edit::EditSession& session, u32 mesh) const;
    edit::ShiftPath shiftPath_;
    /// A mesh's copies under Live Symmetry: drawn, but with no cage, and never
    /// picked.
    struct CopyMask {
        std::vector<u8> faces;
        edit::ElementCast cast;
        edit::ViewKey key;
        u64 pose = 0;
        u32 masked = 0; ///< `maskSerial_` its cast was made at.
    };
    std::vector<CopyMask> copies_;
    u32 maskSerial_ = 0;   ///< Moves when `masks_` hides other faces, or is renumbered.
    /// `ElementScope::shownPoints`, of `masks_` at `shownFor_`.
    std::vector<std::vector<u8>> shownPoints_;
    u32 shownFor_ = 0;
    u32 copiesSerial_ = 0; ///< Moves when `copies_` names other faces.
    /// What the actor holds of them: `copiesSerial_` and `mapsSerial_` as sent.
    std::pair<u32, u32> copiesSent_{~0u, ~0u};
    bool copyFlags_ = false;
    void UpdateCopies(edit::EditSession& session);
    void PublishCopies(edit::EditSession& session, u32 actor);
    void ClearCopyFlags();
    edit::ElementViews& Views(edit::EditSession& session);
    std::vector<edit::PickTarget> Targets(edit::EditSession& session) const;
    edit::PickView PickViewAt(ImVec2 pointer) const;

    UiContext& ctx_;
    tools::CameraProjection camera_;
    std::vector<u8> offered_;
    edit::ViewPose pose_;
    bool everyMesh_ = false;
    /// The buffer `offered_` outgrew, which a scope made before may still read.
    std::vector<u8> retired_;
    bool preparing_ = false;
    bool wantsMouse_ = false;
    /// BlockForFrame's request, taken by the next Build.
    bool blockFrame_ = false;
    // What is under the pointer, in the prepared view's numbering.
    edit::ElementPick hovered_;
    ImVec2 castAt_{-1.0f, -1.0f};
    u64 castKey_ = 0; ///< What the cast read besides the pointer, hashed.
    ui::DragSelect select_;
    // The renderer's side, re-sent when it moved.
    edit::FlagPublisher flags_;
    /// Lights @p elements of @p mesh as hovered, however many there are.
    void PublishHover(u32 actor, const edit::ElementViews& views, u32 mesh, edit::MeshLevel level,
                      const std::vector<u32>& elements);
    u64 hoverKey_ = 0; ///< The hover marked on the mesh, hashed; 0 while none is.
    u32 mapsSerial_ = 0;
    u32 publishedActor_ = 0;
    u32 facesFor_ = ~0u; ///< The maps' serial the face ids were sent for.
    // The shots': prepare on the spot, and select a loop once the views are up.
    bool prepareNow_ = false;
    bool shotLoop_ = false;
    void MakeShotLoop(edit::EditSession& session);
    struct ShotMove {
        u8 stage = 0; ///< 0 none, 1 begin, 2 move once mapped, 3 done.
        Vector3f by{0, 0, 0};
        bool end = false;
        bool weld = false;
        u8 gestures = 1;
        bool rebuildLast = false;
    } shotMove_;
    u8 shotQuads_ = 0; ///< 1 preview, 2 preview and apply.
    bool shotExtrude_ = false;
    u8 shotExtrudeApply_ = 0;
    bool shotHinge_ = false;
    bool shotEdgeRun_ = false;    ///< Move the found border loop to the Edge level.
    bool shotExtrudeEdge_ = false; ///< And extrude it there.
    bool shotChamfer_ = false;
    bool shotChamferVertex_ = false;
    u32 shotConnect_ = 0; ///< The segment count, or 0 for no connect.
    i32 shotMirror_ = -1;  ///< Symmetrize's axis, or -1.
    i32 shotSymmetry_ = -1; ///< Live Symmetry's planes, and whether it is turned on.
    bool shotSymmetryOn_ = false;
    /// The symmetry or the mirror being placed: what is shown, and what it was
    /// planned from.
    struct PlacedPreview {
        bool asked = false; ///< `planned` has been asked for, shown or refused.
        bool shown = false; ///< Its gesture is open.
        edit::SymmetrySetting planned;
        bool copy = false; ///< Mirror's.
        /// The selection as the plane went up, and how far the meshes reach:
        /// the preview moves both.
        edit::SelectionFrame frame;
        f32 radius = 0.0f;
        Vector3f low{0, 0, 0}, high{0, 0, 0};
        /// No plan before this: a drag over a mesh slow to plan skips frames.
        std::chrono::steady_clock::time_point next;
    };
    PlacedPreview placing_;
    i32 shotPlanar_ = -1;  ///< Make Planar's plane, or -1.
    i32 shotShell_ = -1;   ///< The shell's `PrimitiveKind`, or -1.
    i32 shotArmCreate_ = -1; ///< Create armed and left on its first step.
    i32 shotMakeCreate_ = -1; ///< Create armed and applied: the mesh made.
    /// The Mesh level's gizmo has the pointer, this frame: what `Grabbed` adds
    /// to a shape in flight, and what the Mesh overlay stands down for.
    bool gizmoHot_ = false;
    bool typeInReady_ = false;
    Vector3f typeInCentre_{0, 0, 0};
    bool shotBridge_ = false;
    edit::ToolId shotDissolve_ = edit::ToolId::None;
    bool shotSlice_ = false;
    f32 shotWeld_ = -1.0f;
    u32 shotDivide_ = 0;
    f32 shotAmount_ = 0.0f;
    void RunShotMove(edit::EditSession& session);
    void RunShotLattice(edit::EditSession& session);
    // The tools.
    ClickMode clickMode_ = ClickMode::None;
    u32 clickMesh_ = ~0u;
    u32 clickElement_ = ~0u; ///< The first click's point or edge; none yet.
    std::vector<std::pair<u32, u32>> turnedFaces_;
    bool paintingTurns_ = false;
    bool weldPressed_ = false;
    std::array<u32, 5> previewKey_{};
    edit::ToolRefusal previewResult_;
    u32 turnEnds_[2]{};
    std::vector<edit::CutStep> cutSteps_;
    ::whiteout::models::wem::geom::CutPoint cutCandidate_;
    Vector3f cutPlane_{0, 0, 0};
    double cutCheckAt_ = 0;
    u32 cutGeneration_ = ~0u;

    edit::MoveDrag drag_;
    bool moving_ = false;
    ui::SoftSelectionPreview soft_;
    bool softReady_ = false;  ///< This frame's hand would transform the selection.
    bool moveStale_ = false;  ///< A setting moved, which a drag in flight has yet to take.
    std::string settingSaid_; ///< The pointer's readout, until `settingSaidUntil_`.
    f64 settingSaidUntil_ = 0;
    /// Beside the pointer for a moment: what a key or the wheel left a setting at.
    void SaySetting(const char* captionKey, const std::string& value);
    bool PlacingPivot() const;
    void RunPivotPick(ImDrawList* dl, edit::EditSession& session, bool blocked);

    // ---- The shaping tools (§5.9, element_shaping.cpp) ----
    /// The meshes Conform can lay its selection on.
    std::vector<u8> ConformMeshes(edit::EditSession& session);
    /// Conform's second step where there is nothing to choose: the one other
    /// mesh is it. False with none at all, said, the tool put down.
    bool AnswerConformMesh(edit::EditSession& session);
    /// Its click, on a whole mesh.
    bool RunMeshPick(ImDrawList* dl, edit::EditSession& session, bool blocked);
    /// The open preview dropped, and the step before it asked again.
    void StepBack(edit::EditSession& session);
    /// The passes @p open runs in, which the wheel sets; null for a tool without.
    u32* PassesOf(edit::EditSession& session, const edit::LiveGesture* open) const;
    /// Open @p tool, or plan the open one again. True when it refused, which
    /// leaves an open Circularize with the settings it stands on.
    bool PlanShape(edit::EditSession& session, edit::MeshLevel level, edit::LiveTool tool);
    /// Circularize's cylinder: its outline, a gizmo that moves or turns it, and
    /// its axis with an end to tilt it by at either side. The radius is the
    /// ring's, `RunAmountHandle`'s. True while it has the pointer.
    bool RunCylinder(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender, bool blocked);
    /// Both Extrudes' direction: rings about the model's axes, at the foot of
    /// what is extruded, that turn @p way, the way it goes now, in the
    /// document. True while they have the pointer.
    bool RunExtrudeAim(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender, const Vector3f& way,
                       bool blocked);
    /// The way View and Placed stand for, taken as the choice is made.
    void HoldCircleWay(edit::EditSession& session);
    /// The move in flight was started by the gizmo, not by the shot harness:
    /// only that one is ended by the mouse button coming up.
    bool gizmoDrag_ = false;
    /// A live write some geoset refused: sent again every frame until it
    /// lands, as the flags are, so a drag held still after a first edit's
    /// rebuild still shows where it is.
    bool livePending_ = false;
    /// Cut's chain (§3.14): where the last click landed, in the document, and
    /// the mesh it is on.
    ::whiteout::models::wem::geom::CutPoint cutFrom_;
    Vector3f cutFromAt_{0.0f, 0.0f, 0.0f};
    u32 cutMesh_ = ::whiteout::models::wem::kInvalidIndex;
    bool cutting_ = false;
    bool cutHasSegments_ = false;
    /// Create Polygon's corners so far, in one mesh, named at one generation:
    /// an edit under them (an Undo) drops them. Why the last close refused.
    std::vector<::whiteout::models::wem::geom::PolygonCorner> polygonCorners_;
    u32 polygonMesh_ = ::whiteout::models::wem::kInvalidIndex;
    u32 polygonGeneration_ = ~0u;
    const char* polygonRefusal_ = nullptr;
    /// Shortest Path in hand: whether it keeps to a loop, what is under the
    /// pointer, the elements a click there selects, and whether nothing joins it
    /// to the start (`clickMesh_`, `clickElement_`).
    bool pathLoop_ = false;
    edit::ElementPick pathHover_;
    std::vector<u32> pathAhead_;
    bool pathRefused_ = false;
    /// Loop Cut's ring, repainted as Hovered while the pointer is on an edge.
    std::vector<u32> ringed_;
    /// The tool's own controls, at the tool (UX §3). It follows the open
    /// gesture: nothing opens or closes it by hand.
    ToolCaddy caddy_;
    /// Boolean's own hand: its picks, gizmo, worker and caddy.
    BooleanTool boolean_;
    /// A press with parameters, armed rather than run (UX §3, §5): its caddy
    /// is up, its plane is on screen, and Apply is what runs it.
    edit::ToolId armed_ = edit::ToolId::None;
    /// The tool in hand and the step it is on, whichever way it was started.
    edit::MeshDraft draft_;
    /// The draft is waiting for a pick of its own, so it -- and not `armed_`,
    /// `clickMode_` or an open gesture -- is what the overlay is running.
    bool stepping_ = false;
    /// Where the tool in hand was taken up. It is put down when that moves
    /// (DRF-1, DRF-3): its steps, plane and picks were chosen there.
    ToolPlace place_;
    /// The plane it acts on, in document space, with the normal as the third
    /// axis -- which is where `DrawPlane` and the gizmo both expect it.
    edit::SelectionFrame armedPlane_;
    /// Where the plane stood when the gizmo grabbed it: the delta is the total
    /// since `began`, so it is applied to that rather than accumulated.
    edit::SelectionFrame planeAtGrab_;
    /// The caddy's choices that place the plane, as last read, so a change to
    /// one re-places it (`PlacementKey`).
    u32 armedAxis_ = ~0u;
    /// Make Planar: where its rule put the plane, before the gizmo moved it --
    /// what each part's own plane turns and moves from (`PlacedLike`) -- and,
    /// with Each part, every part's plane, per mesh, for the preview.
    edit::SelectionFrame planarStart_;
    std::vector<edit::PlanarMeshPieces> planarPieces_;
    /// The rule it was placed by, the view's direction as it was then: Apply
    /// gives each part the plane the preview drew for it.
    edit::PlanarRule planarRule_;
    /// The selection it was placed over: another one is another plane.
    u32 armedSerial_ = ~0u;
    /// Which shape an armed Create will make: the button said it, and Apply is
    /// what builds it.
    edit::PrimitiveKind armedKind_ = edit::PrimitiveKind::Box;
    /// Which tool's dissolve is lit: asked this frame, shown the next, so the
    /// panel (which builds after this) can ask at all.
    edit::ToolId dissolveAsk_ = edit::ToolId::None;
    edit::ToolId dissolveShow_ = edit::ToolId::None;
    /// The shape Create is measuring out, step by step: where its base stands
    /// and how big it is so far. `armedPlane_.origin` and `primitiveSize` are
    /// written from it, because those are what the box and Apply already read.
    edit::PrimitiveDraft primitive_;
    /// The press that placed it is still down: let go after a move and the
    /// base (or the radius) is set by the drag, 3ds Max's gesture; let go
    /// without one and the step waits for a click.
    bool primitiveDrag_ = false;
    bool primitiveDragged_ = false;
    /// The preview's shape at unit size, kept until its kind or its cut
    /// changes: a frame scales and turns it rather than building it again.
    struct PrimitiveWire {
        edit::PrimitiveKind kind = edit::PrimitiveKind::Box;
        u32 sides = 0;
        u32 segments = 0;
        std::vector<Vector3f> points;
        std::vector<u32> valence; ///< Corners per face.
        std::vector<u32> corners; ///< Concatenated, in face order.
        /// Each edge once: its two points and the faces either side (the
        /// second `~0u` on a border).
        std::vector<std::array<u32, 4>> edges;
    };
    PrimitiveWire primitiveWire_;
    /// The size the open step is setting, read out above the pointer.
    std::string primitiveReadout_;
    /// A construction tool's value step: its own press (not the click that
    /// answered the pick before it), what it set at the press, where Array's
    /// drag met the view, and the number read out.
    bool measurePress_ = false;
    f32 measureAtPress_ = 0.0f;
    Vector3f offsetAtPress_{0, 0, 0};
    Vector3f measureOrigin_{0, 0, 0};
    Vector3f measureFrom_{0, 0, 0};
    std::string measureReadout_;
    /// The construction preview's last plan, so its refusal is shown once.
    u32 wirePlanned_ = 0;
    /// A shape made at an element level, waiting for its view to select it.
    struct MadeSelection {
        u64 session = 0; ///< None waiting.
        edit::MeshLevel level = edit::MeshLevel::Mesh;
        u32 mesh = ~0u;
        std::vector<Vector3f> shell;
        u32 frames = 0;
    };
    MadeSelection made_;
    /// Weld's count, kept until the selection, the document or the threshold
    /// moves: the pairwise walk is cheap but not free.
    edit::WeldCount weldCount_;
    u32 weldSerial_ = ~0u;
    u32 weldGeneration_ = ~0u;
    f32 weldFor_ = -1.0f;
    /// The edge a Loop Cut was rung from, for the re-plan a segment count
    /// asks for. Valid again after the gesture's own restore, which is why it
    /// can be an id where the rail below cannot.
    u32 loopCutMesh_ = ~0u;
    u32 loopCutEdge_ = ~0u;
    /// The edge a Connect's or a Loop Cut's slide rides, in document space,
    /// and whether there is one (UX §7.3).
    Vector3f slideFrom_{0, 0, 0};
    Vector3f slideTo_{0, 0, 0};
    bool slideRail_ = false;
    /// The wheel is the segment count's this frame.
    bool wantsScroll_ = false;
    /// A drag that is setting the open preview's amount (§5.4 step 2).
    bool amountDragging_ = false;
    f32 amountAtPress_ = 0.0f;
    edit::SelectionFrame dragFrame_; ///< Where the gizmo stood at `began`.
    Matrix44f dragDelta_ = Matrix44f::identity(); ///< The drag's last delta, document space.
    /// A Fast Hinge's angle is the ring's, signed so the swing goes out of the
    /// surface the way the ring turned (§5.3 rules 11, 12).
    f32 hingeSign_ = 1.0f;
    /// A polygon Fast Hinge pressed but not yet turned far enough to say which
    /// edge: the press's nearest one and the snap's primary, for the start.
    bool hingeWaiting_ = false;
    u32 hingeNearest_[2] = {~0u, ~0u};
    u32 hingePrimary_[2] = {~0u, ~0u};
    // The Control Gizmo's lattice, the vertices inside it and the session whose
    // gesture it is; its picked points and the drag working them.
    edit::LatticeDrag lattice_;
    bool latticeOpen_ = false;
    u64 latticeSession_ = 0;
    /// The count it was fitted with, so Reset keeps it whatever the caddy says.
    u32 latticeDivisions_[3] = {3, 3, 3};
    edit::IndexSelection latticePicks_;
    ui::DragSelect latticeSelect_;
    bool latticeMoving_ = false;
    std::vector<Vector3f> latticeGrab_;      ///< Every point where the drag found it.
    edit::SelectionFrame latticeFrame_;      ///< The gizmo at `began`.
    Matrix44f latticeDelta_ = Matrix44f::identity();
    /// The Parent space's axes, the bone the selection hangs from, taken as it
    /// opened; the world's when nothing binds it.
    Vector3f latticeParent_[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    /// The drag of Circularize's cylinder, all of it from where it was grabbed.
    struct CircleDrag {
        bool on = false;
        bool ends = false;  ///< By an end of the axis, not by the gizmo.
        bool turns = false; ///< The gizmo's rings, not its arrows.
        bool held = false;  ///< Turned already, and so about where it stood.
        Vector3f way{0, 0, 1}; ///< The axis: the document's, or as the end in hand has it on screen.
        Vector3f move{0, 0, 0};
        f32 rotation = 0.0f;
        Vector3f axis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; ///< The gizmo's.
        Matrix44f turned = Matrix44f::identity();             ///< How far it has taken them.
        f32 reach = 0.0f;                                     ///< How far off the ends stand.
    } circleDrag_;
    /// The drag of an Extrude's rings, from the way it went when they were taken.
    struct AimDrag {
        bool on = false;
        Vector3f way{0, 0, 1};
        Vector3f foot{0, 0, 0};
    } aimDrag_;
    u8 shotLattice_ = 0; ///< 1 open, 2 pull once mapped, 0 done.
    u32 shotLatticeDivisions_ = 3;
    Vector3f shotLatticePull_{0, 0, 0};
    i32 shotMirrorTool_ = -1;
    bool shotMirrorApply_ = false;
    bool shotMirrorCopy_ = false;
    /// The hinge nearest (@p x, @p y) on screen: at the Polygon level the
    /// selection's boundary edge, which a Shift+Rotate falls back on, at the
    /// Edge and Border levels the selected edges' vertex, which it takes
    /// (§5.3 rule 11). False with nothing to choose from -- a closed shell
    /// selected whole has no boundary.
    bool HingeUnderPointer(edit::EditSession& session, edit::MeshLevel level, const Matrix44f& toRender,
                           f32 x, f32 y, u32* mesh, u32* element);
    Matrix44f docToRender_ = Matrix44f::identity();
    Matrix44f renderToDoc_ = Matrix44f::identity();
    const char* refusal_ = nullptr;
    /// Esc cancelled a gizmo drag whose button is still down (XFM-2).
    bool cancelHeld_ = false;
    /// A run's own line when it was not refused (Q2's count), already in
    /// words; `refusal_`, a catalog key otherwise, points at it then.
    std::string said_;
    std::vector<u8> offeredBefore_;
    void FinishRetopo(const edit::RetopoJob& job, u64 owner, u32 generation, bool ok, bool cancelled);
    bool retopoRunning_ = false;
    RetopoStatus retopoStatus_;
    bool previewPress_ = false;
    /// A shaping step's drag: the value at the press, and where the press met
    /// the view's plane through the selection (Bend's direction).
    f32 shapeAtPress_ = 0.0f;
    Vector3f shapeFrom_{0, 0, 0};
    /// Extrude waiting for the edge or polygon its direction is read from, and
    /// what is under the pointer meanwhile (`Interact` clears `hovered_`).
    bool pickingAim_ = false;
    edit::ElementPick aimHover_;
    bool aimHoverEdge_ = false;
    // The counts lines, planned again on a worker when the selection, the
    // document, the level or the parameters move: a plan of a hard-surface
    // body takes a few hundred milliseconds, which no frame can hold.
    template <class Plan>
    ShownCount Counted(edit::DerivedValue<CountKey, edit::JoinCount>& counts, edit::EditSession& session,
                       const std::array<f32, 3>& params, Plan plan);
};

} // namespace whiteout::flakes

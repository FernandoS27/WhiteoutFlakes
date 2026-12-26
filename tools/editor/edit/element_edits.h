#pragma once

// ============================================================================
// The element levels' commands (EDIT_MODE_MODELLING_DESIGN.md §5): what the
// gizmo, the ribbon, the keys and the click modes call, over the prepared
// views (§4.2) and the session's open gesture (§5.4).
//
// Every command settles an open gesture first (another tool's start applies
// it) and writes a mesh's view into the document on its first edit. A mesh
// whose plan refuses is left as it was and counted while the rest go on, one
// undo step (Q2); only when every mesh refuses is the command refused.
//
// Device-free.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/lattice.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/primitives.h>
#include <whiteout/models/wem/geometry/refine.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct SoftField;
struct SoftSelection;
struct ViewPose;

/// The refusals only the viewer can know (§5.6).
enum class ViewerRefusal : u8 {
    None,
    /// §4.2's check: the document mesh no longer prepares to the view.
    MeshChanged,
    /// Bridge at the Polygon level joins exactly two polygons (§3.16). The
    /// kernel takes the two, so counting them is the viewer's own job, and
    /// "nothing is selected" would be a lie about a selection of five.
    NeedsTwoPolygons,
    /// A rotating hinge still requires a free side.
    NeedsBorderEdges,
    /// A tool that places a plane or a shape in space, asked while the view
    /// is posed (mesh_pose.h): it would place it in the rest's space, where
    /// nothing on screen stands.
    Posed,
    /// Make Planar's rule finds no plane in the selection: Best fit over a line,
    /// a mean normal with no face under it.
    NoPlane,
    /// Make Planar with every point already on its plane.
    AlreadyFlat,
    /// Hard or Soft on edges already so (HS-1).
    AlreadyHard,
    AlreadySoft,
    /// Inset of regions that close round, with no border to start from (INS-5).
    InsetClosed,
    /// Bridge at the Border level joins exactly two loops, as at the Polygon
    /// level two polygons.
    NeedsTwoLoops,
    NeedsQuadStrip,
    /// Conform with no other mesh to lay on.
    NeedsSurface,
    /// Solidify of a part already closed.
    NeedsSheet,
    /// A shaping tool whose selection stands where it would put it, or meets
    /// nothing the way Conform goes.
    AlreadyShaped,
    MissedSurface,
    /// What Straighten, Space Evenly and Circularize run on (shape_tools.h).
    NeedsChain,
    NeedsRun,
    NeedsLoop,
    /// Circularize along an axis the selection is a line from.
    AxisAcross,
};

/// Why a command did not run, one sentence each (§5.6); or, not refused, what
/// the result line says of a run: the parts it left (Q2) or that it changed
/// nothing (X11).
struct ToolRefusal {
    wem::geom::ModelRefusal model = wem::geom::ModelRefusal::None;
    ViewerRefusal viewer = ViewerRefusal::None;
    /// Parts left as they were while the rest were done -- a mesh whose plan
    /// refused counts one -- and the catalog key of why the first was.
    u32 kept = 0;
    const char* keptKey = nullptr;
    /// It ran and journalled nothing.
    bool unchanged = false;

    bool Refused() const {
        return model != wem::geom::ModelRefusal::None || viewer != ViewerRefusal::None;
    }
};

/// `edit.mesh.refused.<snake_case of the value>`; null when nothing refused.
const char* RefusalKey(wem::geom::ModelRefusal refusal);
const char* RefusalKey(const ToolRefusal& refusal);

/// What the session's last Apply came to, as a run's result: its finish's
/// refusal (a Chamfer at 0, Q3), else whether it journalled anything.
ToolRefusal AppliedOutcome(EditSession& session);

/// What a command acts on: the session, its views and the offered meshes; and
/// the pose the views are seen in (mesh_pose.h), which a move maps back from.
/// Null is rest, which every caller but the Mesh workspace's view is.
struct ElementScope {
    EditSession& session;
    ElementViews& views;
    std::span<const u8> offered;
    const ViewPose* pose = nullptr;
    /// Per mesh and point, 0 for one its hidden elements took off the screen,
    /// which no soft influence reaches; empty where nothing is hidden.
    std::span<const std::vector<u8>> shownPoints = {};
};

/// The offered meshes with a view and a selection at @p level, ascending.
std::vector<u32> SelectedMeshes(const ElementScope& scope, MeshLevel level);
/// The meshes a Topology command runs on (§5.5): at the Mesh level every
/// offered mesh with a view, over all its faces; at an element level the
/// selected ones, over their selected polygons.
std::vector<u32> TopologyMeshes(const ElementScope& scope, MeshLevel level);

/// §4.2's first edit: @p mesh's view written into the document, after
/// checking that the document mesh, prepared now, is that view; `MeshChanged`
/// when it is not. Nothing to do on a modelled mesh.
ToolRefusal WriteView(const ElementScope& scope, u32 mesh);

/// What every command that writes meshes opens with: @p meshes captured, and
/// each one's view written on its first edit. @p written gets one change a
/// mesh, its `after` still empty. On a refusal nothing is written.
ToolRefusal CaptureMeshes(const ElementScope& scope, const std::vector<u32>& meshes,
                          std::vector<MeshGeometryEdit::Change>& written);
/// The meshes of @p written put back as they were captured.
void RestoreMeshes(EditSession& session, const std::vector<MeshGeometryEdit::Change>& written);

// ---- Move (§5.3) --------------------------------------------------------------

/// Where the gizmo stands for a selection: the centroid of every selected
/// point across the meshes, and World or Local axes (the mean normal, and the
/// longest edge projected into its plane). Document space.
struct SelectionFrame {
    bool any = false;
    Vector3f origin{0, 0, 0};
    Vector3f axis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    /// How far the selection reaches from @ref origin, as the mean distance of
    /// its points. Inset's ring stands on it (UX §7.2), and it is what tells a
    /// handle how big the thing it is measuring is.
    f32 radius = 0.0f;
};
SelectionFrame FrameOfSelection(const ElementScope& scope, MeshLevel level, bool local);
/// The Space row's Parent for a selection: @p frame's axes turned to the bind
/// frame of the bone it hangs from -- the one its skin weighs most, or its
/// rigid section's node. False, and @p frame left as it was, when nothing binds
/// it.
bool AlignToBone(const ElementScope& scope, MeshLevel level, SelectionFrame& frame);

/// One drag's points, captured at `began`.
struct MoveDrag {
    struct Part {
        u32 mesh = wem::kInvalidIndex;
        std::vector<u32> vertices;   ///< Every member of every moved point.
        std::vector<Vector3f> base;  ///< Their positions at `began`.
        std::vector<u32> faces;      ///< The faces around them: re-shaded, and their rows kept valid.
        /// The custom normals of `faces` at `began`, a corner each: what every
        /// frame turns from (EDIT_MODE_NORMALS_DESIGN.md §5.3).
        std::vector<std::pair<u32, Vector3f>> held;
        /// Under a pose (mesh_pose.h), each vertex's skin matrix and its
        /// inverse: the delta is the posed view's, so a point goes out to the
        /// pose, moves, and comes back to rest. Empty at rest.
        std::vector<Matrix44f> toPosed;
        std::vector<Matrix44f> toRest;
        /// Parallel to `vertices`, the selection's first: the share of the move
        /// each takes. Empty when all of them take it whole.
        std::vector<f32> influence;
        std::vector<Vector3f> pivotOffset; ///< Individual Origins': from the drag's.
        /// The re-shade a move that keeps every shape makes
        /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.5): the corners at points
        /// whose every face moves whole, with their normal and tangent at
        /// `began`, are turned with the move; the other points of `faces`,
        /// the rim, are shaded again.
        std::vector<u32> turned;
        std::vector<Vector3f> turnedNormals;
        std::vector<Vector4f> turnedTangents;
        std::vector<u32> rim;
        /// A clone's under Live Symmetry: `vertices` holds the source's movers
        /// alone, each with a bit per side whose seam it began on, and `twins`
        /// the copies' movers, each written as the image of one of them.
        struct Twin {
            u32 vertex = 0;
            u32 of = 0;     ///< An index of `vertices`.
            u32 copy = 0;   ///< Of `form`.
        };
        std::optional<wem::geom::SymmetryForm> form;
        std::vector<u32> seams;
        std::vector<Twin> twins;
        /// A Border or Edge clone's strip and its plan as they were made, and
        /// the `StripSlides::shape` the mesh now has of it: at a concave corner
        /// the drag slides the strip along the faces it meets
        /// (EDIT_MODE_MODELLING_DESIGN.md §3.8). Null for any other drag.
        std::shared_ptr<const wem::Mesh> strip;
        std::shared_ptr<const wem::geom::ModelPlan> stripPlan;
        std::vector<u32> shape;
        bool slid = false;
    };
    std::vector<Part> parts;
    /// Snap's primary point (§5.3): a vertex of it, and where it was.
    u32 primaryMesh = wem::kInvalidIndex;
    u32 primaryVertex = wem::kInvalidIndex;
    Vector3f primaryBase{0, 0, 0};
    /// Where the view shows it: `primaryBase` posed, which is what a snap's
    /// delta is measured from. The same at rest.
    Vector3f primarySeen{0, 0, 0};
    bool snapped = false; ///< The last frame landed the primary on a point.
    /// What the drag is (§5.3). Anything but a plain move is a Shift-transform:
    /// its points are a clone pulled out of the selection's base, a drag that
    /// never moved them is cancelled at its end rather than journalled with
    /// zero-area walls, and Weld on Snap does not apply. A Clone is driven by
    /// transform (`MoveTo`); a Hinge and an Inset by amount (`SetLiveAmount`),
    /// the angle off the rotate gizmo's ring and the distance off the scale
    /// gizmo's factor.
    enum class Kind : u8 { Move, Clone, Hinge, Inset };
    Kind kind = Kind::Move;
    /// What a soft move was weighed over as it began (soft_selection.h), so a
    /// new reach under the hand weighs the shape the drag started from.
    std::shared_ptr<const SoftField> field;
};
using DragKind = MoveDrag::Kind;

/// `began`: the selection's points captured, each mesh's view written on its
/// first edit, and the move opened as the session's gesture. @p primaryVertex
/// (a vertex of @p primaryMesh's view) is Snap's primary; any when invalid.
ToolRefusal BeginMove(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                      u32 primaryVertex);
/// The same with @p soft and @p individual (Individual Origins) in place of the
/// session's own: a command's move, which no setting of the panel's may bend.
ToolRefusal BeginMove(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                      u32 primaryVertex, const SoftSelection& soft, bool individual);
/// The session's soft selection as it now stands put on a soft move that is
/// open, every point back at its start: the caller's next `MoveTo` places them.
/// @p origin is the gizmo's as the drag began. A mesh the reach has grown onto
/// joins the gesture.
void ResizeInfluence(const ElementScope& scope, MoveDrag& drag, const Vector3f& origin);
/// One frame: every point at its `began` position through @p delta (document
/// space, row vectors); with @p snapTo, the primary point written as it, bit
/// for bit. The faces around re-shaded when @p reshade, a clone's walls with the
/// hard edges its release will leave. A Border or Edge clone slides along the
/// faces it meets at its concave corners, which may give the mesh other faces
/// (`NoteLiveReshape`), never other vertices. Live writes.
void MoveTo(EditSession& session, MoveDrag& drag, const Matrix44f& delta, const std::optional<Vector3f>& snapTo,
            bool reshade);
/// `ended`: with @p weld, every moved point that landed on an unmoved one is
/// welded onto it (`PlanWeld`'s `onto` form, within `CoincidenceTolerance`);
/// then the move, and the weld with it, is one journal entry. A weld the
/// kernel refuses leaves the move standing and is returned. A CLONED drag
/// (`BeginExtrudeDrag`) that moved nothing is cancelled instead, and one that
/// did never welds.
ToolRefusal EndMove(const ElementScope& scope, MoveDrag& drag, bool weld);

/// Fast Extrude (§5.3, 3ds Max's Shift+Clone): `began` with Shift held. The
/// selection is cloned out of its base -- the extrude's own plan, at no height
/// yet: `PlanExtrudeFaces(Group)` at the Polygon level, edge strips at
/// the Border and Edge levels -- and @p drag holds the CLONE's points, so the
/// frames that follow are `MoveTo` and the release is `EndMove`, as any move's:
/// one entry, journalled on release, and the selection is the clone throughout.
ToolRefusal BeginExtrudeDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                             u32 primaryVertex);
/// The Polygon level's Fast Hinge edge (§5.3 rule 11): the selection's boundary
/// edge that @p turn -- the ring's rotation so far, document space -- takes
/// deepest into the surface against the selection's own normal, so that a
/// positive swing about it goes out the way the ring turns. Read on the views'
/// casts, posed or not. False, with nothing written, when the turn lifts no
/// side over another (a spin about that normal) or the selection has no
/// outside (a band round a limb).
bool HingeByTurn(const ElementScope& scope, const Matrix44f& turn, u32* mesh, u32* edge);
/// Fast Hinge (§5.3, §3.8): Shift held as a ROTATE drag begins. The selection
/// is cloned about a hinge -- @p hinge an edge of @p hingeMesh's view at the
/// Polygon level (`PlanHingeFaces`), a vertex at the Border and Edge levels
/// (`PlanHingeBorder`, along @p axis, the ring's, in document space) -- and the
/// drag's angle is the plan's amount, `SetLiveAmount` per frame. Refused as
/// `BeginExtrudeDrag` is, and when the hinge is not on the selection's boundary.
ToolRefusal BeginHingeDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 hingeMesh, u32 hinge,
                           const Vector3f& axis, u32 primaryMesh, u32 primaryVertex);
/// Fast Inset (§5.3): Shift held as a SCALE drag begins, at the Polygon level
/// alone. `PlanInset(Group)`, its amount set per frame from the scale's factor.
ToolRefusal BeginInsetDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                           u32 primaryVertex);

// ---- The Control Gizmo (3ds Max's FFD Box) -----------------------------------

/// The lattice the Control Gizmo bends the selection with, and the vertices
/// inside it: where each was when the tool opened, and where it sits in the box.
struct LatticeDrag {
    struct Part {
        u32 mesh = wem::kInvalidIndex;
        std::vector<u32> vertices;          ///< Every member of every point inside.
        std::vector<Vector3f> base;         ///< Their positions as the tool opened.
        std::vector<Vector3f> coordinates;  ///< Where each sits in the lattice.
        std::vector<u32> faces;             ///< Re-shaded as it bends; their rows kept valid.
        std::vector<std::pair<u32, Vector3f>> held; ///< As `MoveDrag::Part::held`.
    };
    std::vector<Part> parts;
    wem::geom::Lattice lattice;
};

/// The Control Gizmo opened over the selection: every vertex of the selected
/// meshes at the Mesh level, and below it the selected vertices, or those of the
/// selected edges, borders or polygons. The lattice is fitted round them on
/// @p axes (document space, unit and square) with `divisions + 1` points along
/// each, and the tool is an open gesture (`LiveTool::Lattice`): Apply journals
/// one entry, Cancel puts every vertex back.
ToolRefusal BeginLattice(const ElementScope& scope, MeshLevel level, LatticeDrag& drag, const Vector3f (&axes)[3],
                         const u32 (&divisions)[3]);
/// Every vertex inside @p drag's lattice placed where its controls now bend it,
/// the faces around re-shaded when @p reshade. Live writes.
void DeformLattice(EditSession& session, const LatticeDrag& drag, bool reshade);
/// The lattice fitted again round where the vertices started, with
/// @p divisions, every control at rest and every vertex back at its start: a
/// new count is a new lattice, and the same count is Reset.
void RefitLattice(EditSession& session, LatticeDrag& drag, const u32 (&divisions)[3], bool reshade);

// ---- Presses (§3.6) -----------------------------------------------------------

/// Weld: every selected point within @p threshold of another merges (0 is the
/// mesh's default). One entry, journalled at once.
ToolRefusal RunWeld(const ElementScope& scope, MeshLevel level, f32 threshold);

/// What a Weld at @p threshold would do (UX §5.3), so the ring on screen can
/// say it before the press: a distance in the model's own units is a number
/// nobody can read, and "7 of 23 merge into 4" is one anybody can.
struct WeldCount {
    u32 merging = 0; ///< Selected points that would move.
    u32 of = 0;      ///< Selected points in all.
    u32 into = 0;    ///< Points they would become.
    f32 used = 0.0f; ///< The threshold it counted at, with 0 resolved.
    bool capped = false; ///< Too many to count per frame; the weld still runs.
};
WeldCount CountWeld(const ElementScope& scope, MeshLevel level, f32 threshold);

/// The selected points' positions at @p level, one per point, in document
/// space: where Weld's rings are drawn (UX §5.3).
std::vector<Vector3f> SelectedPointPositions(const ElementScope& scope, MeshLevel level);
/// Target Weld: at the Vertex level @p source and @p target are points of
/// @p mesh's view (the click mode's two picks); at the Border level, border
/// edges. `DifferentMeshes` is the click mode's to refuse.
ToolRefusal RunTargetWeld(const ElementScope& scope, MeshLevel level, u32 mesh, u32 source, u32 target);
wem::geom::ModelPlan PlanPointWeld(wem::Mesh& mesh, const wem::skinning::PointTable& points,
                                   u32 from, u32 onto);

// ---- Collapse, Remove, Delete, Cap, Flip, Hard and Soft (§3.7, §3.10) ------------

/// Collapse each connected part to its centroid, or two disconnected points to their midpoint.
ToolRefusal RunCollapse(const ElementScope& scope, MeshLevel level);
/// Remove: the selected edges dissolved and the selected vertices' rings
/// closed, with the panel's Clean vertices.
ToolRefusal RunRemove(const ElementScope& scope, MeshLevel level);
/// The selected edges removed, and the vertices left on a straight edge with
/// them; one alone takes its loop.
ToolRefusal RunDissolveLoop(const ElementScope& scope);
/// Delete, 3ds Max's: the selected polygons, or every polygon using a selected
/// vertex or edge, leaving a hole.
ToolRefusal RunDelete(const ElementScope& scope, MeshLevel level);
/// Cap: every selected border loop closed with one polygon.
ToolRefusal RunCap(const ElementScope& scope, MeshLevel level);
/// Flip: the selected polygons reversed, detaching along their border.
ToolRefusal RunFlip(const ElementScope& scope, MeshLevel level);
/// Hard and Soft: `sharp` set or cleared on the selected edges.
ToolRefusal RunSharpen(const ElementScope& scope, MeshLevel level, bool hard);

// ---- Extrude, Border Extrude and Inset (§3.8, §5.4) -----------------------------

/// The panel's settings as the library's types.
wem::geom::ExtrudeType ExtrudeTypeOf(const ElementTools& tools);
wem::geom::InsetType InsetTypeOf(const ElementTools& tools);
/// The way @p aim stands for, unit, or @p custom's for `Custom`; zero for `Normal`.
Vector3f ExtrudeWay(ExtrudeAim aim, const Vector3f& custom);
/// Sets @p aim to go along @p way: the model's axis it is, or `Custom` and @p custom.
void AimExtrude(ExtrudeAim& aim, Vector3f& custom, const Vector3f& way);
/// The caddy's whole Extrude and Inset, type and shape both.
wem::geom::ExtrudeParams ExtrudeParamsOf(const ElementTools& tools);
wem::geom::EdgeExtrudeParams EdgeExtrudeParamsOf(const ElementTools& tools);
wem::geom::InsetParams InsetParamsOf(const ElementTools& tools);
wem::geom::EdgeInsetParams EdgeInsetParamsOf(const ElementTools& tools);

/// Extrude and Inset at the Polygon level, Border Extrude and the edges' Inset
/// at the Border and Edge levels: each opens a preview the caller then gives an
/// amount. Called again with another type while one is open, it re-plans that
/// one from what it captured (§5.4 step 3).
ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, wem::geom::ExtrudeType type);
ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, const wem::geom::ExtrudeParams& params);
/// Border runs extend outward. Interior edges grow along their face normals.
/// @p params shape the strip; the defaults are the plain one.
ToolRefusal BeginExtrudeBorder(const ElementScope& scope, MeshLevel level,
                               const wem::geom::EdgeExtrudeParams& params = {});
/// Hinge (§3.8, 3ds Max's Hinge From Edge; Polygon level): the selected
/// polygons swung about @p hingeEdge of @p hingeMesh's view, which must be a
/// boundary edge of the selection (`HingeNotOnBoundary`). One mesh only: a
/// selection reaching into another has no hinge there (`DifferentMeshes`).
/// The amount is the angle in degrees; pressing it again with another edge
/// re-plans.
ToolRefusal BeginHinge(const ElementScope& scope, MeshLevel level, u32 hingeMesh, u32 hingeEdge);
ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, wem::geom::InsetType type);
ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, const wem::geom::InsetParams& params);
/// Inset along the selected edges: a rim beside them, in the surface. The Edge
/// level comes out with the rim's new line selected, for another press to go on
/// from; the Border level, which that line is no part of, with its borders.
ToolRefusal BeginInsetEdges(const ElementScope& scope, MeshLevel level,
                            const wem::geom::EdgeInsetParams& params = {});
/// Poke: a vertex on each selected polygon, fanned to its corners; the amount
/// is its height along the polygon's normal, and @p params the spike's shape
/// and where on the polygon it stands.
ToolRefusal BeginPoke(const ElementScope& scope, MeshLevel level, const wem::geom::PokeParams& params = {});
/// The caddy's Poke.
wem::geom::PokeParams PokeParamsOf(const ElementTools& tools);

/// Chamfer (§3.9), opened as a preview like the others: at the Edge level a
/// strip per selected edge, @p params' segments and profile making it a bevel;
/// at the Vertex level each selected vertex cut off, with `open` a hole.
ToolRefusal BeginChamfer(const ElementScope& scope, MeshLevel level, const wem::geom::ChamferParams& params = {});
/// The caddy's Chamfer at @p level: Open at a vertex, Segments at an edge.
wem::geom::ChamferParams ChamferParamsOf(const ElementTools& tools, MeshLevel level);

// ---- Adding topology by hand (§3.14, §5.4) --------------------------------------

/// Insert Vertex (§3.14): one click's split of @p edge at @p t, journalled at
/// once.
ToolRefusal RunInsertVertex(const ElementScope& scope, u32 mesh, u32 edge, f32 t);

/// Divide (§3.14): every selected edge cut into @p segments equal parts.
ToolRefusal RunDivide(const ElementScope& scope, MeshLevel level, u32 segments);

/// Connect (§3.14). Vertices join immediately. Edges and polygon strips
/// (Loop Segment) open a preview whose amount is the Slide.
ToolRefusal RunConnect(const ElementScope& scope, MeshLevel level,
                       const wem::geom::ConnectParams& params);

/// Loop Cut (§3.14): Connect over the ring of @p edge, opened as a preview.
/// Called again with the same ring while one is open, it re-plans that one from
/// what it captured (§5.4 step 3) -- which is what the segment count does when
/// the wheel turns (UX §7.3). Until that count was reachable, this took no
/// parameters at all and cut exactly one loop whatever the panel said.
ToolRefusal BeginLoopCut(const ElementScope& scope, u32 mesh, u32 edge,
                         const wem::geom::ConnectParams& params = {});

/// Slice (§3.14) at the Polygon level, or over every offered mesh at the Mesh
/// level: one press.
/// @p fill caps each opening a Remove leaves, as Blender's Bisect Fill.
ToolRefusal RunSlice(const ElementScope& scope, MeshLevel level, const wem::geom::SliceParams& params,
                     bool fill = false);

// ---- Parts (§3.16) -------------------------------------------------------------

/// Where Detach puts what it took (§3.16).
enum class DetachTo : u8 {
    NewMesh, ///< A mesh of its own, appended after the model's last.
    Clone,   ///< The same, with the source left as it was.
    Element, ///< Left in the mesh, parted along its border.
};

/// Detach at the Polygon level: one entry, which adds a mesh for the first two
/// ways and its undo takes it away again.
ToolRefusal RunDetach(const ElementScope& scope, MeshLevel level, DetachTo to);

/// Duplicate at the Polygon level (§3.16): the selected faces copied in place,
/// as a shell of their own.
ToolRefusal RunDuplicate(const ElementScope& scope, MeshLevel level);

/// Create Polygon at the Vertex and Border levels (§3.16): one face over the
/// selected border vertices, in their border order.
ToolRefusal RunCreatePolygon(const ElementScope& scope, MeshLevel level);
/// Create Polygon drawn a corner at a time: one face in @p mesh through
/// @p corners (view vertex ids, or new points), turned toward @p facing unless
/// a border it runs along says otherwise. One journal entry.
ToolRefusal RunCreatePolygonAt(const ElementScope& scope, MeshLevel level, u32 mesh,
                               std::span<const wem::geom::PolygonCorner> corners, const Vector3f& facing);

/// What the construction tools build with: Bridge's rings, Grid Fill's grid,
/// where Stitch's chains meet (0 the first, 1 the second), Bevel's height and
/// inset, Array's copies. A command fills it from its arguments.
struct ConstructionSettings {
    i32 segments = 1, twist = 0, span = 0, corner = 0, count = 2;
    f32 taper = 0, height = 1, inset = 0.1f, angle = 0, scale = 1, meet = 0.5f;
    Vector3f offset{1, 0, 0}, pivot{0, 0, 0};
    bool autoUV = false;
    /// Array: the row, the original too, cut back to this plane and capped.
    std::optional<wem::geom::SliceParams> trim;
};
/// The tools' own, with Array's copies turned and scaled about @p pivot.
ConstructionSettings ConstructionOf(const ElementTools& tools, const Vector3f& pivot);
enum class Construction { Grid, Stitch, Bevel, Array };
/// Grid Fill, Stitch, Bevel or Array over the selection, one undo step.
ToolRefusal RunConstruction(const ElementScope& scope, MeshLevel level, Construction action,
                            const ConstructionSettings& settings);
/// Bridge (§3.16). At the Border level the two selected border loops are
/// joined, and at the Edge level the two edges or runs of them
/// (`PlanBridgeEdges`); at the Polygon level the two selected polygons are
/// replaced by a band of quads between their rims, which is `PlanBridgeFaces`.
ToolRefusal RunBridge(const ElementScope& scope, MeshLevel level, const ConstructionSettings& settings = {});
/// A bridge's band cut into rows and tapered; @p rungs are an open band's ends.
void SegmentBridge(wem::Mesh& mesh, wem::geom::ModelPlan& plan, const ConstructionSettings& settings,
                   const wem::geom::BandRungs& rungs = {});
void MapWalls(wem::Mesh& mesh, const wem::geom::ModelPlan& plan, u32 oldFaces);
struct MeshIssues {
    std::vector<u32> borders, loose, degenerate, duplicates, nonManifold;
};
MeshIssues InspectMesh(const wem::Mesh& mesh);

/// Symmetrize (§3.15) by @p setting as one press: over the selected meshes at the
/// Mesh level, and below it the ones the level has a selection in.
ToolRefusal RunSymmetrize(const ElementScope& scope, MeshLevel level, const SymmetrySetting& setting);

/// The meshes Symmetrize is about: the selected ones, or with nothing selected
/// at an element level every offered one. @p live is Live Symmetry's switch,
/// which at an element level is about them all, whatever is selected.
std::vector<u32> SymmetryMeshes(const ElementScope& scope, MeshLevel level, bool live);
/// Symmetrize over those by @p setting, held open (EDIT_MODE_SYMMETRY_DESIGN.md
/// §5.3): the meshes shown are the ones that will stand, and each call plans
/// them again from where they began. With @p live its Apply turns Live Symmetry
/// on for them. A mesh with nothing on the source's side is left as it was;
/// with every one so, nothing is shown.
ToolRefusal BeginSymmetry(const ElementScope& scope, MeshLevel level, const SymmetrySetting& setting, bool live);
/// Live Symmetry turned off for those of them that have it on: both halves
/// stay, and are edited each on its own from then on.
ToolRefusal EndSymmetry(const ElementScope& scope, MeshLevel level);

/// Mirror (the Mesh level's): the selected meshes reflected in the plane
/// (@p origin, @p normal), in place -- or, with @p copy, a reflected copy of
/// each appended and selected in its place, as Duplicate selects its copies.
/// With @p bones the reflected skin crosses to the other side's bones through
/// Skin's own map for @p axis (Left and Right, by name). One entry.
ToolRefusal RunMirror(const ElementScope& scope, const Vector3f& origin, const Vector3f& normal, u32 axis, bool copy,
                      bool bones);
/// What `RunMirror` would make, shown: a picture, each call planned again from
/// where the meshes began. A copy is shown in the mesh it is of.
ToolRefusal BeginMirror(const ElementScope& scope, const Vector3f& origin, const Vector3f& normal, u32 axis, bool copy,
                        bool bones);

/// Make Planar's rule for its plane (§3.17), as `ElementTools` holds it.
struct PlanarRule {
    /// 0, 1, 2 square to that axis; 3 the best fit; 4 the mean normal of the
    /// faces the selection covers (3ds Max's); 5 square to @ref view.
    u32 facing = 3;
    /// Where it stands along its normal: 0 the centre, 1 the lowest point, 2
    /// the highest, 3 the model's origin.
    u32 through = 0;
    /// The eye's direction in the document, for facing 5.
    Vector3f view{0, 0, -1};
};

/// The plane @p rule gives @p points, whose faces' summed area normal is
/// @p faces: its normal in axis 2, standing where `through` says, sized to
/// reach them. False when it gives none: no point, Best fit over a line, or no
/// face to take a normal from.
bool PlanarPlaneOf(std::span<const Vector3f> points, const Vector3f& faces, const PlanarRule& rule,
                   SelectionFrame& plane);
/// The rule's plane over the whole selection at @p level, every selected
/// mesh's points together: where the placed plane starts.
SelectionFrame PlanarStart(const ElementScope& scope, MeshLevel level, const PlanarRule& rule);

/// One connected part of the selection (*Each part*) and its rule's plane.
struct PlanarPiece {
    std::vector<u32> vertices;
    SelectionFrame plane;
};
/// @p set's parts in @p mesh, each with the plane @p rule gives it. A part the
/// rule finds no plane for is left out, and stays where it is.
std::vector<PlanarPiece> PlanarPiecesOf(const wem::Mesh& mesh, const wem::skinning::PointTable& points,
                                        const wem::geom::ElementSet& set, const PlanarRule& rule);
/// Every selected mesh's pieces at @p level, on its view: what Each part's
/// preview draws, from the same call Apply makes on the document.
struct PlanarMeshPieces {
    u32 mesh = wem::kInvalidIndex;
    std::vector<PlanarPiece> pieces;
};
std::vector<PlanarMeshPieces> PlanarPiecesAt(const ElementScope& scope, MeshLevel level, const PlanarRule& rule);
/// @p plane turned and moved as the gizmo took @p start to @p placed: each
/// part's plane goes with the one the gizmo stands on, about its own place.
SelectionFrame PlacedLike(const SelectionFrame& plane, const SelectionFrame& start, const SelectionFrame& placed);

/// Make Planar as the caddy leaves it.
struct PlanarRun {
    PlanarRule rule;
    bool eachPart = false;
    /// 0 leaves each point where it is, 1 lands it on its plane.
    f32 strength = 1.0f;
    /// Where the plane started (`PlanarStart`) and where the gizmo has put it
    /// since. Neither set: the rule's plane, as it stands.
    SelectionFrame start;
    SelectionFrame placed;
};

/// Make Planar (§3.17): the selection flattened onto `placed`, one plane for
/// every selected mesh -- or with `eachPart` every connected part onto its own
/// rule's plane, turned and moved as `placed` was from `start`. One entry.
ToolRefusal RunMakePlanar(const ElementScope& scope, MeshLevel level, PlanarRun run);

/// A primitive placed at @p at: one entry, which adds it.
///
/// `NewMesh` appends a mesh wearing the selected mesh's material. `Shell` merges
/// the shape into the selected mesh instead (§3.16's Polygon-level form): it
/// wears the section of the first selected polygon, or the host's first, and
/// is folded into it, so the mesh still draws in one go and the host's other
/// sections keep their faces (PRM-1). With @p material it wears that slot, in
/// the host's section of that slot or a section of its own (PRM-5). Every
/// vertex of it takes the influences of the host's point nearest @p at, so the
/// shell follows the model rather than standing still while it moves.
ToolRefusal RunPrimitive(const ElementScope& scope, PrimitiveKind kind,
                         const wem::geom::PrimitiveParams& params, const Vector3f& at,
                         PrimitiveTo to = PrimitiveTo::NewMesh, u32 material = wem::kInvalidIndex);
/// A shape built elsewhere (a lathe), born finished as a primitive is, placed
/// and added as `RunPrimitive` adds one. An empty @p made is refused.
ToolRefusal RunMadeMesh(const ElementScope& scope, wem::Mesh made, const Vector3f& at,
                        PrimitiveTo to = PrimitiveTo::NewMesh, u32 material = wem::kInvalidIndex);

/// Subdivide (MCP_SERVER_PLAN.md M2.4) at the Mesh level, or over the selected
/// polygons: one press.
ToolRefusal RunSubdivide(const ElementScope& scope, MeshLevel level, const wem::geom::SubdivideParams& params);
/// Smooth over the selected vertices, or every vertex of the meshes or the
/// selected polygons: one press, positions only.
ToolRefusal RunSmooth(const ElementScope& scope, MeshLevel level, const wem::geom::SmoothParams& params);
/// Normals: with @p outside every part turned to face out first
/// (`PlanOrientOutward`), then each edge between two of the faces set hard
/// where they meet at more than @p angle (radians) and soft elsewhere, and the
/// faces re-shaded by those flags. The Mesh level's meshes or the selected
/// polygons; one press.
ToolRefusal RunNormals(const ElementScope& scope, MeshLevel level, bool outside, f32 angle);

/// A mesh given as arrays (MCP_SERVER_PLAN.md M2.4): what an agent builds a
/// shape from when no primitive is it.
struct MeshArrays {
    std::vector<Vector3f> positions;
    std::vector<std::vector<u32>> faces; ///< Corner lists, counter-clockwise seen from outside.
    /// One per position, or one per corner in face order; empty for none.
    std::vector<Vector2f> uvs;
    /// One per corner in face order; empty to shade by `creaseAngle`.
    std::vector<Vector3f> normals;
    /// One per face: the shell it belongs to. Coincident corners weld only
    /// within a shell, so pieces that touch stay apart; empty welds them all.
    std::vector<u32> shells;
    u32 material = wem::kInvalidIndex;
    u32 bone = wem::kInvalidIndex; ///< Bound whole to it; invalid for the model's first bone.
    std::string name;
};

struct CreateMeshOutcome {
    ToolRefusal refusal;
    /// A bad index or a count that does not fit, named: nothing was built.
    std::string error;
    u32 mesh = wem::kInvalidIndex; ///< The new mesh.
    u32 verticesWelded = 0;        ///< Coincident vertices the prepare merged.
    wem::geom::RepairLog::Stats repairs;
};

/// @p arrays checked, built through `geom::MeshBuilder` (which repairs what
/// is not a manifold, and says so), prepared for modelling as a primitive is,
/// and appended as `RunPrimitive` appends: one entry, which adds it.
CreateMeshOutcome RunCreateMesh(const ElementScope& scope, const MeshArrays& arrays, f32 creaseAngle);

/// Cut (§3.14): the chain's first click opens one gesture, so the whole cut is
/// one journal entry; each pair of clicks cuts its own segment into it, and
/// Apply or Cancel ends it. @p plane is the cut plane's normal, and @p end gets
/// the vertex the segment ended on, as the mesh is now numbered: the next
/// segment's start.
ToolRefusal BeginCut(const ElementScope& scope, u32 mesh);
struct CutStep {
    wem::geom::CutPoint from, to;
    Vector3f start, plane;
};
/// Restore the prefix of a live chain from its prepared starting mesh.
ToolRefusal ReplayCut(EditSession& session, u32 mesh, std::span<const CutStep> steps);
ToolRefusal RunCutSegment(const ElementScope& scope, u32 mesh, const wem::geom::CutPoint& from,
                          const wem::geom::CutPoint& to, const Vector3f& plane, u32* end = nullptr);

/// The open preview's amount: every mesh re-placed by `ApplyAmount` and its
/// geometry written live (§5.4 step 2). The amount it was clamped into the
/// plans' range at comes back.
f32 SetLiveAmount(EditSession& session, f32 amount);

/// What the open gesture's plans allow, the tightest of them; {0, 0} when none
/// is open.
std::pair<f32, f32> LiveAmountRange(const EditSession& session);

// ---- To Quads (§3.2, §5.4) ------------------------------------------------------

wem::geom::JoinTrianglesParams JoinParamsOf(const ElementTools& tools);

/// The counts line ("812 of 1204 triangles join"): planned on a copy of each
/// mesh's view, the document untouched.
struct JoinCount {
    u32 joined = 0;
    u32 of = 0;
    /// The edges the plan would take away, per mesh, in that mesh's own view
    /// numbering -- `ModelPlan::dissolvedEdges` as the copy was numbered, which
    /// is how the view is numbered. The count says how many; these say which,
    /// so the overlay can light them before the press (UX §7.5).
    struct MeshEdges {
        u32 mesh = wem::kInvalidIndex;
        std::vector<u32> edges;
    };
    std::vector<MeshEdges> going;
};
/// A count's meshes taken on the frame: each one's view copied, with the faces
/// the tool would run over, so the plan can run on another thread.
struct CountInput {
    struct Mesh {
        u32 mesh = wem::kInvalidIndex;
        wem::Mesh copy;
        wem::geom::ElementSet faces;
    };
    std::vector<Mesh> meshes;
};
CountInput TakeCountInput(const ElementScope& scope, MeshLevel level);
/// Any thread.
JoinCount CountToQuads(CountInput input, const wem::geom::JoinTrianglesParams& params);
JoinCount CountToQuads(const ElementScope& scope, MeshLevel level, const wem::geom::JoinTrianglesParams& params);
/// On release: the join written and opened as the gesture, or re-planned from
/// the captured meshes when one is open (a parameter moved).
ToolRefusal BeginToQuads(const ElementScope& scope, MeshLevel level, const wem::geom::JoinTrianglesParams& params);

// ---- The rest of the Topology group (§3.3, §3.4) ----------------------------------

wem::geom::LimitedDissolveParams DissolveParamsOf(const ElementTools& tools);
/// To Polygons' counts line ("%d of %d edges dissolve"), on a copy; the first
/// form on any thread.
JoinCount CountToPolygons(CountInput input, const wem::geom::LimitedDissolveParams& params);
JoinCount CountToPolygons(const ElementScope& scope, MeshLevel level, const wem::geom::LimitedDissolveParams& params);
/// Presses, journalled at once over `TopologyMeshes`.
ToolRefusal RunToPolygons(const ElementScope& scope, MeshLevel level, const wem::geom::LimitedDissolveParams& params);
ToolRefusal RunRetriangulate(const ElementScope& scope, MeshLevel level);
ToolRefusal RunTriangulate(const ElementScope& scope, MeshLevel level);
/// Turn (§3.4): @p mesh's drawn diagonal @p diagonal (an index in its view's
/// cast diagonal list) swapped for the other diagonal of its two triangles.
/// Rows only: nothing renumbers.
ToolRefusal RunTurn(const ElementScope& scope, u32 mesh, u32 diagonal);
/// Edit Triangulation (§3.4): points @p a and @p b of @p mesh's view, corners
/// of one polygon, joined by a diagonal of its cut. Rows only.
ToolRefusal RunEditTriangulation(const ElementScope& scope, u32 mesh, u32 a, u32 b);

// ---- The live write (§6.1) ------------------------------------------------------

/// One drawn geoset's vertex data as `RenderService::SetGeosetGeometry` takes
/// it, read from @p mesh through @p drawn: positions per WEM vertex, the rest
/// per corner.
struct LiveSpans {
    std::vector<Vector3f> positions;
    std::vector<Vector3f> normals;
    std::vector<Vector4f> tangents;
    std::vector<Vector2f> uvs;
    std::vector<Vector2f> uvs1;
    /// Sets 2 and past, for a geoset that holds every set (`FillEverySet`).
    std::vector<std::vector<Vector2f>> laterUvs;
};
/// @p secondSet is the set the actor's second stream carries: 1, or the UV
/// workspace's active set past 0 (EDIT_MODE_UV_DESIGN.md §9.1).
LiveSpans FillLiveSpans(const wem::Mesh& mesh, const wem::DrawnElements& drawn, u32 secondSet = 1);
/// The same for a geoset whose records hold every set the mesh has, up to
/// @p sets: `uvs` is set 0, `uvs1` set 1, `laterUvs` the rest. A layer the mesh
/// lacks is left empty, so the write keeps what the upload holds there
/// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.1).
LiveSpans FillEverySet(const wem::Mesh& mesh, const wem::DrawnElements& drawn, u32 sets);

} // namespace whiteout::flakes::edit

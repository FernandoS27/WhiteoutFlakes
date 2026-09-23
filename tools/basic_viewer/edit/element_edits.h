#pragma once

// ============================================================================
// The element levels' commands (EDIT_MODE_MODELLING_DESIGN.md §5): what the
// gizmo, the ribbon, the keys and the click modes call, over the prepared
// views (§4.2) and the session's open gesture (§5.4).
//
// Every command settles an open gesture first (another tool's start applies
// it), writes a mesh's view into the document on its first edit, and refuses
// the whole command, with nothing written, when any mesh refuses.
//
// Device-free.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/primitives.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The refusals only the viewer can know (§5.6).
enum class ViewerRefusal : u8 {
    None,
    /// §4.2's check: the document mesh no longer prepares to the view.
    MeshChanged,
};

/// Why a command did not run, one sentence each (§5.6).
struct ToolRefusal {
    wem::geom::ModelRefusal model = wem::geom::ModelRefusal::None;
    ViewerRefusal viewer = ViewerRefusal::None;

    bool Refused() const {
        return model != wem::geom::ModelRefusal::None || viewer != ViewerRefusal::None;
    }
};

/// `edit.mesh.refused.<snake_case of the value>`; null when nothing refused.
const char* RefusalKey(wem::geom::ModelRefusal refusal);
const char* RefusalKey(const ToolRefusal& refusal);

/// What a command acts on: the session, its views and the offered meshes.
struct ElementScope {
    EditSession& session;
    ElementViews& views;
    std::span<const u8> offered;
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

// ---- Move (§5.3) --------------------------------------------------------------

/// Where the gizmo stands for a selection: the centroid of every selected
/// point across the meshes, and World or Local axes (the mean normal, and the
/// longest edge projected into its plane). Document space.
struct SelectionFrame {
    bool any = false;
    Vector3f origin{0, 0, 0};
    Vector3f axis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};
SelectionFrame FrameOfSelection(const ElementScope& scope, MeshLevel level, bool local);

/// One drag's points, captured at `began`.
struct MoveDrag {
    struct Part {
        u32 mesh = wem::kInvalidIndex;
        std::vector<u32> vertices;   ///< Every member of every moved point.
        std::vector<Vector3f> base;  ///< Their positions at `began`.
        std::vector<u32> faces;      ///< The faces around them: re-shaded, and their rows kept valid.
    };
    std::vector<Part> parts;
    /// Snap's primary point (§5.3): a vertex of it, and where it was.
    u32 primaryMesh = wem::kInvalidIndex;
    u32 primaryVertex = wem::kInvalidIndex;
    Vector3f primaryBase{0, 0, 0};
    bool snapped = false; ///< The last frame landed the primary on a point.
};

/// `began`: the selection's points captured, each mesh's view written on its
/// first edit, and the move opened as the session's gesture. @p primaryVertex
/// (a vertex of @p primaryMesh's view) is Snap's primary; any when invalid.
ToolRefusal BeginMove(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                      u32 primaryVertex);
/// One frame: every point at its `began` position through @p delta (document
/// space, row vectors); with @p snapTo, the primary point written as it, bit
/// for bit. The faces around re-shaded when @p reshade. Live writes.
void MoveTo(EditSession& session, MoveDrag& drag, const Matrix44f& delta, const std::optional<Vector3f>& snapTo,
            bool reshade);
/// `ended`: with @p weld, every moved point that landed on an unmoved one is
/// welded onto it (`PlanWeld`'s `onto` form, within `CoincidenceTolerance`);
/// then the move, and the weld with it, is one journal entry. A weld the
/// kernel refuses leaves the move standing and is returned.
ToolRefusal EndMove(const ElementScope& scope, MoveDrag& drag, bool weld);

// ---- Presses (§3.6) -----------------------------------------------------------

/// Weld: every selected point within @p threshold of another merges (0 is the
/// mesh's default). One entry, journalled at once.
ToolRefusal RunWeld(const ElementScope& scope, MeshLevel level, f32 threshold);
/// Target Weld: at the Vertex level @p source and @p target are points of
/// @p mesh's view (the click mode's two picks); at the Border level, border
/// edges. `DifferentMeshes` is the click mode's to refuse.
ToolRefusal RunTargetWeld(const ElementScope& scope, MeshLevel level, u32 mesh, u32 source, u32 target);

// ---- Collapse, Remove, Delete, Cap, Flip, Hard and Soft (§3.7, §3.10) ------------

/// Collapse: each connected part of the level's selection to its centroid.
ToolRefusal RunCollapse(const ElementScope& scope, MeshLevel level);
/// Remove: the selected edges dissolved and the selected vertices' rings
/// closed, with the panel's Clean vertices.
ToolRefusal RunRemove(const ElementScope& scope, MeshLevel level);
/// Delete: the selected polygons, leaving a hole.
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

/// Extrude and Inset at the Polygon level, Border Extrude at the Border level:
/// each opens a preview the caller then gives an amount. Called again with
/// another type while one is open, it re-plans that one from what it captured
/// (§5.4 step 3).
ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, wem::geom::ExtrudeType type);
ToolRefusal BeginExtrudeBorder(const ElementScope& scope, MeshLevel level);
ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, wem::geom::InsetType type);

/// Chamfer at the Edge level (§3.9): a strip per selected edge, opened as a
/// preview like the others.
ToolRefusal BeginChamfer(const ElementScope& scope, MeshLevel level);

// ---- Adding topology by hand (§3.14, §5.4) --------------------------------------

/// Insert Vertex (§3.14): one click's split of @p edge at @p t, journalled at
/// once.
ToolRefusal RunInsertVertex(const ElementScope& scope, u32 mesh, u32 edge, f32 t);

/// Divide (§3.14): every selected edge cut into @p segments equal parts.
ToolRefusal RunDivide(const ElementScope& scope, MeshLevel level, u32 segments);

/// Connect (§3.14). At the Vertex level it is a press; at the Edge level it
/// opens a preview whose amount is the Slide.
ToolRefusal RunConnect(const ElementScope& scope, MeshLevel level,
                       const wem::geom::ConnectParams& params);

/// Loop Cut (§3.14): Connect over the ring of @p edge, opened as a preview.
ToolRefusal BeginLoopCut(const ElementScope& scope, u32 mesh, u32 edge);

/// Slice (§3.14) at the Polygon level, or over every offered mesh at the Mesh
/// level: one press.
ToolRefusal RunSlice(const ElementScope& scope, MeshLevel level, const wem::geom::SliceParams& params);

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

/// Bridge at the Border level (§3.16): the two selected border loops joined.
ToolRefusal RunBridge(const ElementScope& scope, MeshLevel level);

/// Symmetrize (§3.15) over the selected meshes, or every offered one at the
/// Mesh level: one press, with the bone map the document's own nodes give.
ToolRefusal RunSymmetrize(const ElementScope& scope, MeshLevel level, u32 axis, bool fromPositive);

/// Make Planar (§3.17): the selection flattened onto the plane @p axis names —
/// 0, 1, 2 for the axis planes through its centre, 3 for the fit.
ToolRefusal RunMakePlanar(const ElementScope& scope, MeshLevel level, u32 axis);

/// The shapes Create makes (§3.16).
enum class PrimitiveKind : u8 { Box, Plane, Cylinder, Cone, Sphere };

/// A primitive as a new mesh, placed at @p at: one entry, which adds it.
ToolRefusal RunPrimitive(const ElementScope& scope, PrimitiveKind kind,
                         const wem::geom::PrimitiveParams& params, const Vector3f& at);

/// Cut (§3.14): the chain's first click opens one gesture, so the whole cut is
/// one journal entry; each pair of clicks cuts its own segment into it, and
/// Apply or Cancel ends it.
ToolRefusal BeginCut(const ElementScope& scope, u32 mesh);
ToolRefusal RunCutSegment(const ElementScope& scope, u32 mesh, const wem::geom::CutPoint& from,
                          const wem::geom::CutPoint& to, const Vector3f& plane);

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
};
JoinCount CountToQuads(const ElementScope& scope, MeshLevel level, const wem::geom::JoinTrianglesParams& params);
/// On release: the join written and opened as the gesture, or re-planned from
/// the captured meshes when one is open (a parameter moved).
ToolRefusal BeginToQuads(const ElementScope& scope, MeshLevel level, const wem::geom::JoinTrianglesParams& params);

// ---- The rest of the Topology group (§3.3, §3.4) ----------------------------------

wem::geom::LimitedDissolveParams DissolveParamsOf(const ElementTools& tools);
/// To Polygons' counts line ("%d of %d edges dissolve"), on a copy.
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
};
LiveSpans FillLiveSpans(const wem::Mesh& mesh, const wem::DrawnElements& drawn);

} // namespace whiteout::flakes::edit

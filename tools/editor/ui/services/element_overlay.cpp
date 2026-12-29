#include "ui/shown.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "edit/drag_region.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/construction_preview.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/edit_units.h"
#include "edit/element_refresh.h"
#include "edit/hidden_faces.h"
#include "edit/live_symmetry.h"
#include "edit/symmetry_tool.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_pose.h"
#include "edit/mesh_view.h"
#include "edit/physics_edits.h"
#include "edit/select_combine.h"
#include "edit/shape_tools.h"
#include "edit/skin_print.h"
#include "edit/transform_options.h"
#include "edit/viewport_profile.h"
#include "export/retopo_quantize.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/drag_select.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/wheel_popup.h"
#include "ui/widgets.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/select.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <unordered_map>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace core = renderer::core;
namespace wem = ::whiteout::models::wem;

// The Nodes marquee's colours, so a drag reads the same in every workspace.
ImU32 Marquee() {
    return ui::MarqueeLine();
}
/// An unmodelled mesh with fewer faces is prepared on the spot: the task's
/// own cost is more than the prepare's.
constexpr u32 kPrepareOnTaskFaces = 2000;
/// How far a Fast Hinge's ring turns, in radians, before its way picks the
/// hinge: a degree, past the jitter of a press.
constexpr f32 kHingeDecides = 0.0175f;

/// The tools that place a plane or a shape in space, which a posed view has
/// none of (mesh_pose.h).
bool PlacesInSpace(edit::ToolId tool) {
    switch (tool) {
    case edit::ToolId::Primitive:
    case edit::ToolId::Symmetrize:
    case edit::ToolId::Symmetry:
    case edit::ToolId::MakePlanar:
    case edit::ToolId::Slice:
    case edit::ToolId::ControlGizmo:
    case edit::ToolId::Mirror:
    case edit::ToolId::Boolean:
        return true;
    default:
        return false;
    }
}

/// The view the viewport bar asks for: here, its Edges, Vertices and Backfaces.
edit::ViewportFrame ViewNow(ViewerApp& app) {
    return edit::ResolveViewport(app.Edit().ActiveWorkspace(), app.Views(), app.Edit().Session());
}

/// The viewport's Backfaces row: the cage's far side drawn through the
/// surface. Select Through says what a pick reaches, not what is drawn.
bool Backfaces(ViewerApp& app) {
    return ViewNow(app).backfaces;
}

bool AtLevel(const DocumentState& state, const edit::EditSession* session) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh && session &&
           session->Level() != edit::MeshLevel::Mesh;
}

const std::vector<u32>& GeosetsOf(const DocumentState& state, u32 mesh) {
    static const std::vector<u32> kNone;
    return mesh < state.drawn->Parts().size() ? state.drawn->Parts()[mesh] : kNone;
}

bool Hidden(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.hiddenGeosets.begin(), state.hiddenGeosets.end(),
                              static_cast<i32>(geoset));
}

bool Frozen(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.frozenGeosets.begin(), state.frozenGeosets.end(),
                              static_cast<i32>(geoset));
}

core::MeshElementKind KindOf(edit::MeshLevel level) {
    return level == edit::MeshLevel::Vertex    ? core::MeshElementKind::Vertex
           : level == edit::MeshLevel::Polygon ? core::MeshElementKind::Face
                                               : core::MeshElementKind::Edge;
}

/// The drawn ids of @p map whose prepared element is in @p selected (sorted).
std::vector<u32> DrawnIds(const edit::DrawnMap& map, edit::MeshLevel level, const std::vector<u32>& selected) {
    const std::span<const u32> of = level == edit::MeshLevel::Vertex    ? map.vertexOf
                                    : level == edit::MeshLevel::Polygon ? map.faceOf
                                                                        : std::span<const u32>(map.edgeOf);
    std::vector<u32> ids;
    if (selected.empty())
        return ids;
    for (u32 i = 0; i < of.size(); ++i)
        if (of[i] != wem::kInvalidIndex && std::binary_search(selected.begin(), selected.end(), of[i]))
            ids.push_back(i);
    return ids;
}

/// The hover as the overlay's constant names it in @p map: a vertex or an edge
/// by its drawn id, a face by its face id, the prepared face `SetGeosetFaceIds`
/// gave each drawn triangle. Empty when @p map draws none of @p elements.
std::vector<u32> HoverIds(const edit::DrawnMap& map, edit::MeshLevel level, const std::vector<u32>& elements) {
    if (level != edit::MeshLevel::Polygon)
        return DrawnIds(map, level, elements);
    std::vector<u32> faces;
    for (const u32 f : elements)
        if (std::find(map.faceOf.begin(), map.faceOf.end(), f) != map.faceOf.end())
            faces.push_back(f);
    return faces;
}

/// The drawn edges round @p faces in @p map: a hovered polygon's outline,
/// which a tint alone loses on a pale texture.
std::vector<u32> OutlineIds(const edit::DrawnMap& map, const edit::ElementCast& cast, std::span<const u32> faces) {
    std::vector<u32> edges;
    for (const u32 f : faces)
        if (f + 1 < cast.faceEdgeFirst.size())
            edges.insert(edges.end(), cast.faceEdges.begin() + cast.faceEdgeFirst[f],
                         cast.faceEdges.begin() + cast.faceEdgeFirst[f + 1]);
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    return DrawnIds(map, edit::MeshLevel::Edge, edges);
}

/// The edges only one of @p faces has: the line round them all.
std::vector<u32> BorderOf(const edit::ElementCast& cast, std::span<const u32> faces) {
    std::vector<u32> edges;
    for (const u32 f : faces)
        if (f + 1 < cast.faceEdgeFirst.size())
            edges.insert(edges.end(), cast.faceEdges.begin() + cast.faceEdgeFirst[f],
                         cast.faceEdges.begin() + cast.faceEdgeFirst[f + 1]);
    std::sort(edges.begin(), edges.end());
    std::vector<u32> border;
    for (usize i = 0; i < edges.size(); ++i)
        if ((i == 0 || edges[i - 1] != edges[i]) && (i + 1 == edges.size() || edges[i + 1] != edges[i]))
            border.push_back(edges[i]);
    return border;
}

} // namespace

namespace {

/// The tools whose steps the overlay drives (UX §2). It grows a phase at a
/// time; every other tool keeps the path it had until it does.
bool StepsDriven(edit::ToolId tool) {
    if (edit::ShapeOf(tool))
        return true;
    switch (tool) {
    case edit::ToolId::Extrude:
    case edit::ToolId::ExtrudeBorder:
    case edit::ToolId::Inset:
    case edit::ToolId::Poke:
    case edit::ToolId::Chamfer:
    case edit::ToolId::Slice:
    case edit::ToolId::Symmetrize:
    case edit::ToolId::MakePlanar:
    case edit::ToolId::Weld:
    case edit::ToolId::Divide:
    case edit::ToolId::ToPolygons:
    case edit::ToolId::Detach:
    case edit::ToolId::Bridge:
    // A right click on their preview goes back to the pick before it, as
    // their hints say (DRF-4): Hinge's edge, Connect's edges.
    case edit::ToolId::Hinge:
    case edit::ToolId::Connect:
        return true;
    default:
        return false;
    }
}

/// Whether @p step is answered by pointing at something rather than by a
/// distance, a count or a plane.
bool IsPickStep(edit::MeshStep step) {
    return step == edit::MeshStep::Target || step == edit::MeshStep::Second ||
           step == edit::MeshStep::Chain;
}

/// Poke's spot on the polygon, clicked before its gesture opens.
bool PokeWhere(const edit::MeshDraft& draft) {
    return draft.tool == edit::ToolId::Poke && !edit::Done(draft) && edit::StepAt(draft) == edit::MeshStep::Where;
}

/// The most polygons Poke's `Where` draws a fan over, a frame.
constexpr u32 kPokeFansShown = 4096;

/// @p point, on a polygon whose corners stand at @p from, where the same spot
/// stands with them at @p to: a posed polygon is its rest one moved, so the
/// spot keeps its place in the fan about the corners' mean.
Vector3f CarryOnPolygon(std::span<const Vector3f> from, std::span<const Vector3f> to, const Vector3f& point) {
    const size_t n = from.size();
    if (n < 3 || to.size() != n)
        return point;
    Vector3f fromMid{0, 0, 0};
    Vector3f toMid{0, 0, 0};
    for (size_t i = 0; i < n; ++i) {
        fromMid = fromMid + from[i];
        toMid = toMid + to[i];
    }
    fromMid = fromMid * (1.0f / static_cast<f32>(n));
    toMid = toMid * (1.0f / static_cast<f32>(n));
    // The fan triangle the point is most inside of, by its least weight.
    f32 best = -std::numeric_limits<f32>::max();
    Vector3f out = toMid;
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        const Vector3f a = from[i] - fromMid;
        const Vector3f b = from[j] - fromMid;
        const Vector3f p = point - fromMid;
        const f32 aa = a.dot(a);
        const f32 ab = a.dot(b);
        const f32 bb = b.dot(b);
        const f32 det = aa * bb - ab * ab;
        if (det <= 1e-12f * aa * bb)
            continue;
        const f32 u = (bb * p.dot(a) - ab * p.dot(b)) / det;
        const f32 v = (aa * p.dot(b) - ab * p.dot(a)) / det;
        const f32 least = std::min({1.0f - u - v, u, v});
        if (least > best) {
            best = least;
            out = toMid + (to[i] - toMid) * u + (to[j] - toMid) * v;
        }
    }
    return out;
}

/// The two that make a mesh symmetric.
bool Symmetric(edit::ToolId tool) {
    return tool == edit::ToolId::Symmetrize || tool == edit::ToolId::Symmetry;
}

/// The ones that show the meshes as they will stand while their plane is placed.
bool ShowsResult(edit::ToolId tool) {
    return Symmetric(tool) || tool == edit::ToolId::Mirror;
}

/// The ones that are a plane and a side (UX §5.1, §5.2).
bool PlaneTool(edit::ToolId tool) {
    return tool == edit::ToolId::Slice || Symmetric(tool) || tool == edit::ToolId::MakePlanar;
}

/// Built from what is picked, then set by hand: armed from their first value
/// step, as Create is, so the caddy and the preview are up while it is set.
bool Constructs(edit::ToolId tool) {
    return tool == edit::ToolId::Bridge || tool == edit::ToolId::Bevel || tool == edit::ToolId::Array ||
           tool == edit::ToolId::GridFill || tool == edit::ToolId::Stitch;
}

edit::ConstructionPreview PreviewOf(edit::ToolId tool) {
    switch (tool) {
    case edit::ToolId::Bridge:
        return edit::ConstructionPreview::Bridge;
    case edit::ToolId::GridFill:
        return edit::ConstructionPreview::Grid;
    case edit::ToolId::Bevel:
        return edit::ConstructionPreview::Bevel;
    case edit::ToolId::Array:
        return edit::ConstructionPreview::Array;
    case edit::ToolId::Stitch:
        return edit::ConstructionPreview::Stitch;
    default:
        return edit::ConstructionPreview::None;
    }
}

/// @p normal as a whole frame: `DrawPlane` and the gizmo want the normal in
/// axis 2 and the quad's two directions across it.
void SetPlaneNormal(edit::SelectionFrame& plane, const Vector3f& normal) {
    plane.axis[2] = normal;
    const Vector3f other = std::abs(normal.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
    plane.axis[0] = cross(other, normal).normalized();
    plane.axis[1] = cross(normal, plane.axis[0]).normalized();
    plane.any = true;
}

/// The pointer met with the plane (@p origin, @p normal), in the document's
/// space: the plane steps' one way of turning a pixel into a place.
bool RayMeetsPlane(const tools::CameraProjection& camera, ImVec2 px, const Matrix44f& toDoc,
                   const Vector3f& origin, const Vector3f& normal, Vector3f* at) {
    Vector3f from{0, 0, 0};
    Vector3f along{0, 0, 1};
    tools::ScreenToRay(camera, px, &from, &along);
    const Vector3f eye = ::whiteout::transform_point(from, toDoc);
    const Vector3f ahead = ::whiteout::transform_normal(along, toDoc);
    const f32 slope = ahead.dot(normal);
    if (std::abs(slope) < 1e-6f)
        return false;
    const f32 travel = (origin - eye).dot(normal) / slope;
    if (travel <= 0.0f)
        return false;
    if (at)
        *at = eye + ahead * travel;
    return true;
}

/// A right CLICK, which is what puts a tool down or takes a step back (UX
/// §2) -- and not the camera's right DRAG, which must cost nothing. The wheels'
/// own rule, so there is one answer to "was that a click or an orbit?", and it
/// is answered on the RELEASE: acting on the press is what made looking round
/// an open Extrude throw the gesture away.
bool RightClicked(bool blocked) {
    if (blocked || !WheelPopup::QuickRightClick())
        return false;
    // Acted on here, so the Mesh wheel does not open for it too (DRF-4).
    WheelPopup::TakeRightClick();
    return true;
}

} // namespace

bool StepsAskAgain(edit::ToolId tool) {
    return StepsDriven(tool);
}

ElementOverlay::ElementOverlay(UiContext& ctx) : ctx_(ctx), boolean_(ctx) {}

edit::ElementViews& ElementOverlay::Views(edit::EditSession& session) {
    edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    return views ? *views : session.ElementCache().Set(new edit::ElementViews());
}

void ElementOverlay::StandDown() {
    // Boolean settles as any open gesture does when its level goes.
    boolean_.StandDown(ctx_.app.Edit().Session());
    // A drag cut short by a workspace or tab change: the session settles the
    // gesture, and the gizmo lets go of its grab.
    if (moving_)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    moving_ = false;
    gizmoDrag_ = false;
    hingeWaiting_ = false;
    drag_ = {};
    clickMode_ = ClickMode::None;
    clickElement_ = ~0u;
    previewPress_ = false;
    StopSteps();
    Disarm();
    CloseLattice();
    armedAxis_ = ~0u;
    wantsScroll_ = false;
    dissolveAsk_ = dissolveShow_ = edit::ToolId::None;
    slideRail_ = false;
    loopCutMesh_ = loopCutEdge_ = ~0u;
    caddy_.Close();
    Unpublish();
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        UnpublishHidden(*session);
    flags_ = {};
    facesFor_ = ~0u;
    hovered_ = {};
    select_.Cancel();
    wantsMouse_ = false;
    gizmoHot_ = false;
    preparing_ = false;
}

void ElementOverlay::Build() {
    // The Mesh wheel's claim on this frame, taken whether or not a level is up
    // so a request never outlives the frame that made it.
    const bool wheelBlocked = blockFrame_;
    blockFrame_ = false;
    typeInReady_ = false;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    // A tool taken up at one level of one tab's workspace goes down when any of
    // them moves, before anything below can run it where its steps, plane and
    // picks mean something else (DRF-1, DRF-3) -- or the UV workspace's early
    // way out carries it there and back.
    if (const ToolPlace here = PlaceNow(session); !(here == place_)) {
        PutDownTool();
        place_ = here;
    }
    // The copies' cage is hidden at this workspace's levels alone.
    if (copyFlags_ && !(AtLevel(state, session) && actor))
        ClearCopyFlags();
    // The UV workspace drives this overlay's views and publishing itself
    // (`UvScope`, `PublishUv`): standing down here would take its flags off
    // the actor every frame.
    if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Uv && session && actor)
        return;
    // And the Normals workspace, the same way (ui/normals_overlay).
    if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Normals && session && actor)
        return;
    // So does Physics while *Choose faces* is armed (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2).
    if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Physics && session && actor &&
        session->PhysicsView().chooseFaces) {
        UnpublishHidden(*session);
        return;
    }
    // And the Workshop's Soft Body while *Choose points* is (EDIT_MODE_SOFTBODY_DESIGN.md §5.1).
    if (session && actor && app.Edit().ChoosingSoft()) {
        UnpublishHidden(*session);
        return;
    }
    if (!AtLevel(state, session) || !actor) {
        // Two of this overlay's things do run at the Mesh level: Create, which
        // MAKES a mesh rather than changing one, and the transform gizmo, which
        // moves whole ones. Neither picks anything, which is what the rest of
        // this overlay needs its prepared views for; the picking up there is the
        // Mesh overlay's (§4.2, UX §7.5, §7.6).
        if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh && session && actor &&
            session->Level() == edit::MeshLevel::Mesh) {
            BuildMeshLevel(*session, wheelBlocked);
            return;
        }
        StandDown();
        return;
    }
    // Boolean is the Mesh level's alone.
    if (boolean_.IsOpen())
        boolean_.StandDown(session);
    SetOffered(OfferedAt(*session));
    // H, the Geosets checkboxes, Show ▸ Hidden Meshes: a change to the offered
    // meshes applies an open gesture, so no call site has to (§5.4).
    if (session->HasLive() && !moving_ && !offeredBefore_.empty() && offeredBefore_ != offered_)
        session->Settle();
    offeredBefore_ = offered_;
    UpdateViews(*session, offered_);
    UpdateDrawn(*session);
    UpdateHidden(*session);
    PublishHidden(*session, actor->handle);
    UpdateCopies(*session);
    SaySymmetryLost(*session);
    FilterHidden(*session);
    // A selection key that applied a preview runs once the views are of what
    // the preview left (SEL-2).
    if (afterSettle_ && !preparing_ && !session->HasLive()) {
        const std::function<void()> run = std::move(afterSettle_);
        afterSettle_ = nullptr;
        run();
    }
    // And a shape Create just made, once there is a view of it to select in.
    SelectMadeWhenReady(*session);
    // Applied, cancelled or settled from anywhere: the lattice goes with it.
    if (latticeOpen_ && !LatticeAlive(*session))
        CloseLattice();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    // Before the loop, which is then taken on the source's side.
    if (shotSymmetry_ >= 0) {
        if (!Targets(*session).empty()) {
            edit::ElementTools& tools = session->ElementToolState();
            tools.symmetryRadial = shotSymmetry_ > 6;
            if (!tools.symmetryRadial)
                tools.symmetryPlanes = static_cast<u32>(shotSymmetry_);
            shotSymmetry_ = -1;
            PlaceSymmetry();
            if (shotSymmetryOn_) {
                ApplyArmed();
                StopSteps();
            }
        }
    } else if (shotLoop_)
        MakeShotLoop(*session);
    if (!shotLoop_ && shotMove_.stage != 0)
        RunShotMove(*session);
    if (!shotLoop_ && shotLattice_ != 0)
        RunShotLattice(*session);
    if (!shotLoop_ && shotDivide_ != 0) {
        session->ElementToolState().divideSegments = shotDivide_;
        shotDivide_ = 0;
        Divide();
    }
    if (!shotLoop_ && shotWeld_ >= 0.0f) {
        session->ElementToolState().weldThreshold = shotWeld_;
        shotWeld_ = -1.0f;
        Run(edit::ElementCommand::All);
        Weld();
    }
    if (!shotLoop_ && shotSlice_) {
        shotSlice_ = false;
        Run(edit::ElementCommand::All);
        Slice();
    }
    if (!shotLoop_ && shotMirror_ >= 0) {
        session->ElementToolState().symmetryPlanes = static_cast<u32>(shotMirror_);
        shotMirror_ = -1;
        Run(edit::ElementCommand::All);
        Symmetrize();
        // Off the origin, as an asymmetric model's own seam is: a plane the
        // gizmo has not been asked to move proves nothing about one it has.
        armedPlane_.origin = armedPlane_.origin + armedPlane_.axis[2] * (armedPlane_.radius * 0.08f);
    }
    if (!shotLoop_ && shotPlanar_ >= 0) {
        session->ElementToolState().planarAxis = static_cast<u32>(shotPlanar_);
        shotPlanar_ = -1;
        Run(edit::ElementCommand::All);
        MakePlanar();
    }
    if (!shotLoop_ && shotDissolve_ != edit::ToolId::None) {
        const edit::ToolId tool = shotDissolve_;
        shotDissolve_ = edit::ToolId::None;
        Run(edit::ElementCommand::All);
        // As the panel asks while the pointer is on the angle: the ask is
        // published next frame, and the shot ticks more than once.
        AskDissolvePreview(tool);
        if (tool == edit::ToolId::ToPolygons)
            ArmTool(edit::ToolId::ToPolygons);
    }
    if (!shotLoop_ && shotBridge_) {
        // Two polygons of one mesh that share no vertex, which is what the
        // Polygon form wants: the first, and the first that is clear of it.
        shotBridge_ = false;
        const edit::ElementScope scope = Scope(*session);
        for (const u32 m : session->MeshPicks().Items()) {
            const edit::PreparedMesh* view = scope.views.Of(m);
            if (!view)
                continue;
            const wem::Mesh& mesh = view->View(session->Document().models[session->ModelIndex()], m);
            if (!mesh.hasConnectivity())
                continue;
            const wem::geom::Topology& topology = mesh.topology();
            const auto cornersOf = [&](u32 f) {
                std::vector<u32> out;
                for (const wem::geom::HalfedgeId h : topology.fh(wem::geom::FaceId(f)))
                    out.push_back(topology.from(h).value());
                return out;
            };
            // The FARTHEST such face, not the first: two faces a step apart have
            // the face between them already joining their rims, and a band that
            // would repeat its edges is refused (`PlanBridgeFaces`). A tunnel
            // across the body has nothing in its way.
            const std::vector<Vector3f>& at = view->cast.positions;
            const auto centreOf = [&](const std::vector<u32>& loop) {
                Vector3f sum{0, 0, 0};
                for (const u32 v : loop)
                    sum = sum + (v < at.size() ? at[v] : Vector3f{0, 0, 0});
                return loop.empty() ? sum : sum * (1.0f / static_cast<f32>(loop.size()));
            };
            u32 first = ~0u;
            u32 second = ~0u;
            f32 farthest = -1.0f;
            for (u32 f = 0; f < topology.faceCount(); ++f) {
                if (topology.isDeleted(wem::geom::FaceId(f)))
                    continue;
                if (first == ~0u) {
                    first = f;
                    continue;
                }
                const std::vector<u32> mine = cornersOf(first);
                const std::vector<u32> theirs = cornersOf(f);
                if (mine.size() != theirs.size())
                    continue;
                bool shares = false;
                for (const u32 v : theirs)
                    shares = shares || std::find(mine.begin(), mine.end(), v) != mine.end();
                if (shares)
                    continue;
                const f32 apart = (centreOf(theirs) - centreOf(mine)).length();
                if (apart > farthest) {
                    farthest = apart;
                    second = f;
                }
            }
            if (second == ~0u)
                continue;
            edit::ElementSelections& picks = session->ElementPicksToChange();
            picks.ClearAt(edit::MeshLevel::Polygon);
            edit::CombineElements(picks.Of(m), edit::MeshLevel::Polygon, edit::SelectCombine::Replace,
                                  {first, second});
            picks.primaryMesh = m;
            break;
        }
        Bridge();
        ApplyArmedTool(); // at the segments it opens on
    }
    if (!shotLoop_ && shotArmCreate_ >= 0) {
        const edit::PrimitiveKind kind = static_cast<edit::PrimitiveKind>(shotArmCreate_);
        shotArmCreate_ = -1;
        session->ElementToolState().primitiveTo = 0; // a mesh of its own
        Primitive(kind);
    }
    if (!shotLoop_ && shotShell_ >= 0) {
        const edit::PrimitiveKind kind = static_cast<edit::PrimitiveKind>(shotShell_);
        shotShell_ = -1;
        session->ElementToolState().primitiveTo = 1; // a shell in this mesh
        // Armed, then applied: the picture is of a mesh that GAINED a shell, so
        // the merge is what the shot proves and not only the box over it.
        Primitive(kind);
        Primitive(kind);
    }
    if (!shotLoop_ && shotConnect_ != 0) {
        // The loop's edges joined, the slide left off centre so the grip on the
        // rail is somewhere the picture can show it.
        session->ElementToolState().connectSegments = shotConnect_;
        shotConnect_ = 0;
        Connect();
        SetAmount(shotAmount_);
    }
    if (!shotLoop_ && shotChamfer_) {
        // The loop's own edges, chamfered and left mid-amount.
        shotChamfer_ = false;
        Chamfer();
        SetAmount(shotAmount_);
    }
    if (!shotLoop_ && shotChamferVertex_) {
        // The loop's vertices, each cut off: the amount is a share of the
        // plans' own reach, since a unit means nothing on a model this size.
        shotChamferVertex_ = false;
        Convert(edit::MeshLevel::Vertex, false);
        Chamfer();
        const auto [low, high] = edit::LiveAmountRange(*session);
        if (high > 0.0f && high < 1e9f)
            SetAmount(high * 0.6f);
    }
    if (!shotLoop_ && shotHinge_) {
        // The loop's polygons hinged on the boundary edge nearest the
        // selection's centre on screen, and left mid-angle: the caddy's Hinge
        // with its arrow, its Angle, and the walls that are triangles at the
        // hinge (§3.8).
        shotHinge_ = false;
        Convert(edit::MeshLevel::Polygon, false);
        Run(edit::ElementCommand::Grow);
        Run(edit::ElementCommand::Grow);
        const model::Actor* actor = ctx_.app.Playback().FocusActor();
        const edit::SelectionFrame frame =
            edit::FrameOfSelection(Scope(*session), edit::MeshLevel::Polygon, false);
        ImVec2 centre;
        u32 mesh = wem::kInvalidIndex;
        u32 edge = wem::kInvalidIndex;
        if (actor && frame.any) {
            const Matrix44f toRender =
                edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
            if (tools::WorldToScreen(camera_, ::whiteout::transform_point(frame.origin, toRender), &centre) &&
                HingeUnderPointer(*session, edit::MeshLevel::Polygon, toRender, centre.x, centre.y, &mesh, &edge)) {
                Show(edit::BeginHinge(Scope(*session), edit::MeshLevel::Polygon, mesh, edge));
                SetAmount(shotAmount_);
            }
        }
    }
    if (!shotLoop_ && shotExtrude_) {
        // The loop's polygons, extruded and left mid-amount: the preview, its
        // walls and the panel's height are what the shot shows.
        shotExtrude_ = false;
        Convert(edit::MeshLevel::Polygon, false);
        Run(edit::ElementCommand::Grow);
        Run(edit::ElementCommand::Grow);
        Extrude();
        SetAmount(shotAmount_);
        if (shotExtrudeApply_ != 0) {
            const model::Actor* drawing = ctx_.app.Playback().FocusActor();
            ApplyGesture();
            if (shotExtrudeApply_ == 2)
                session->RequestRebuild();
            std::printf("[viewer] Mesh: shot extrude applied on actor %u, %zu entries\n",
                        drawing ? drawing->handle : 0u, session->JournalSize());
            shotExtrudeApply_ = 0;
        }
    }
    if (!shotLoop_ && shotEdgeRun_) {
        // The border loop the shot found, moved to the EDGE level: the same
        // edges, held as the level that picks them one at a time holds them,
        // which is the selection Extrude runs on there (§3.8). Every one of
        // them is a border, so the gate passes.
        shotEdgeRun_ = false;
        session->SetLevel(edit::MeshLevel::Edge);
        edit::ElementSelections& picks = session->ElementPicksToChange();
        for (edit::ElementSelection& selection : picks.meshes)
            selection.edges.SetAll(selection.borders.Items());
        picks.ClearAt(edit::MeshLevel::Border);
        // Left here when nothing asked for the tool: a shot driving Shift+E or
        // a Shift-drag needs the selection standing and the tool NOT started.
        if (shotExtrudeEdge_) {
            shotExtrudeEdge_ = false;
            Extrude();
            SetAmount(shotAmount_);
        }
    }
    if (!shotLoop_ && shotQuads_ != 0) {
        // Every polygon of the offered mesh (Ctrl+A), then the join.
        const bool apply = shotQuads_ == 2;
        shotQuads_ = 0;
        Run(edit::ElementCommand::All);
        ToQuads();
        if (apply)
            ApplyGesture();
    }
    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it (§7.1).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt || wheelBlocked;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const edit::LiveGesture* live = OpenTool(*session);
    bool taken = false;
    DrawSymmetryPlanes(dl, *session);
    // Claimed per frame and only by `RunPreview`, so it falls away the moment
    // the preview does: a claim that outlived its tool would be a camera that
    // never zoomed again.
    wantsScroll_ = false;
    softReady_ = false;
    // What an armed construction tool will build, planned on a copy as its
    // numbers change; a plan it cannot make says why in its caddy.
    const edit::ConstructionPreview building = PreviewOf(armed_);
    auto& wire = session->State<edit::ConstructionWire>();
    wire.Update(Scope(*session), building,
                building == edit::ConstructionPreview::None
                    ? edit::ConstructionSettings{}
                    : edit::ConstructionOf(session->ElementToolState(), ConstructionPivot(*session)));
    if (wire.planned != wirePlanned_) {
        wirePlanned_ = wire.planned;
        if (building != edit::ConstructionPreview::None)
            Show(wire.refusal);
    }
    if (!wire.lines.empty()) {
        const auto render = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
        for (usize i = 0; i + 1 < wire.lines.size(); i += 2) {
            ImVec2 a, b;
            if (tools::WorldToScreen(camera_, ::whiteout::transform_point(wire.lines[i], render), &a) &&
                tools::WorldToScreen(camera_, ::whiteout::transform_point(wire.lines[i + 1], render), &b))
                dl->AddLine(a, b, ImGui::GetColorU32(ImGuiCol_PlotLinesHovered), 1.5f * ImGuiDpiScale());
        }
    }
    // The dissolve preview asked for on the LAST frame: the panel and the caddy
    // both build after this, so an ask made there is shown here one frame on,
    // which is a frame nobody can see (UX §7.5).
    dissolveShow_ = dissolveAsk_;
    dissolveAsk_ = edit::ToolId::None;
    SyncDraft(*session);
    if (LatticeAlive(*session)) {
        taken = RunLattice(dl, *session, blocked);
    } else if (CutArmed() && (!live || live->tool == edit::LiveTool::Cut)) {
        // The live gesture groups the chain for Undo. Cut still owns the next click.
        RunCutMode(dl, *session, blocked);
        taken = true;
    } else if (live && live->tool != edit::LiveTool::Move && !moving_) {
        RunPreview(dl, *session, blocked);
        taken = true;
    } else if (stepping_) {
        taken = RunPickStep(dl, *session, blocked);
        // A plane tool's picture -- the plane, the cut line, the mirrored half --
        // is the armed path's, and it is drawing what the step just placed.
        if (armed_ != edit::ToolId::None)
            RunArmed(dl, *session, blocked);
    } else if (armed_ != edit::ToolId::None) {
        taken = RunArmed(dl, *session, blocked);
    } else if (clickMode_ != ClickMode::None) {
        RunClickMode(dl, *session, blocked);
        taken = true;
    } else {
        softReady_ = true;
        taken = RunTransform(dl, *session, blocked || select_.Pressing());
    }
    // After the tool, so the lit edges sit over the cage rather than under it.
    if (dissolveShow_ != edit::ToolId::None || armed_ == edit::ToolId::ToQuads ||
        armed_ == edit::ToolId::ToPolygons)
        DrawDissolveEdges(dl, *session,
                          edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                 session->Document().space));
    // One line for every tool, after the tool has drawn, so the words sit over
    // the handle rather than under it. Nothing is said under a panel, and a
    // headless capture has no pointer to say it beside.
    if (!blocked && ImGui::IsMousePosValid())
        DrawStepHint(dl);
    if (ImGui::GetTime() < settingSaidUntil_ && ImGui::IsMousePosValid())
        ui::DrawPointerReadout(ImGui::GetForegroundDrawList(), settingSaid_.c_str());
    Interact(*session, blocked || (taken && !select_.Pressing()));
    if (pickingAim_)
        hovered_ = aimHover_;
    if (clickMode_ == ClickMode::Path)
        hovered_ = pathHover_;
    FilterHidden(*session);
    wantsMouse_ = wantsMouse_ || taken;
    // EVERY live write, not only a move's: an amount is a live write too, and
    // gating this on the gizmo's drag is what kept an open Extrude off the
    // screen -- the arrow slid, the readout counted, the model stood still.
    if (livePending_)
        livePending_ = !LiveWrite(*session);
    Publish(*session);
    RunCaddy(*session);
}

void ElementOverlay::BuildMeshLevel(edit::EditSession& session, bool wheelBlocked) {
    ViewerApp& app = ctx_.app;
    // A level's cage and flags, left on the actor by the level this one was
    // entered from: nothing here publishes, so nothing else would take them off.
    Unpublish();
    // The same preamble `Build` runs, because the two things this level does --
    // step a shape out and move whole meshes -- both project through the camera
    // and the second writes the model live, which needs the map and the views
    // that a live write is sent through (§6.1).
    // Only the SELECTED meshes, never every pickable one: a prepared view costs
    // tens of milliseconds per mesh, the gizmo moves what is selected and
    // nothing else, and standing on the Mesh level with nothing selected must
    // not cost a model's worth of them (§4.2's filter is for the levels, which
    // edit inside a mesh; this one is about whole ones).
    SetOffered(OfferedAt(session));
    for (u32 m = 0; m < offered_.size(); ++m)
        offered_[m] = session.MeshPicks().Contains(m) ? offered_[m] : u8{0};
    if (session.HasLive() && !moving_ && !offeredBefore_.empty() && offeredBefore_ != offered_)
        session.Settle();
    offeredBefore_ = offered_;
    UpdateViews(session, offered_);
    UpdateDrawn(session);
    // What is hidden inside a mesh is hidden up here too.
    UpdateHidden(session);
    if (const model::Actor* actor = app.Playback().FocusActor())
        PublishHidden(session, actor->handle);
    SaySymmetryLost(session);
    if (latticeOpen_ && !LatticeAlive(session))
        CloseLattice();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    if (shotLattice_ != 0)
        RunShotLattice(session);
    if (shotMirrorTool_ >= 0) {
        session.ElementToolState().mirrorAxis = static_cast<u32>(shotMirrorTool_);
        session.ElementToolState().mirrorCopy = shotMirrorCopy_;
        shotMirrorTool_ = -1;
        Mirror();
        if (shotMirrorApply_)
            Mirror(); // the same button twice is Apply
    }
    // The harness's "arm Create and leave it on its first step", taken here for
    // the reason the level path takes its own copy: a shot of the Mesh level
    // stepping cannot be set up by a path that never runs.
    if (shotArmCreate_ >= 0) {
        const edit::PrimitiveKind kind = static_cast<edit::PrimitiveKind>(shotArmCreate_);
        shotArmCreate_ = -1;
        session.ElementToolState().primitiveTo = 0; // a mesh of its own
        Primitive(kind);
    }
    // And the harness's "make one now": armed, then applied, so the picture is
    // of a mesh that EXISTS -- which is what a shot of a new mesh's material
    // has to be about.
    if (shotMakeCreate_ >= 0) {
        const edit::PrimitiveKind kind = static_cast<edit::PrimitiveKind>(shotMakeCreate_);
        shotMakeCreate_ = -1;
        session.ElementToolState().primitiveTo = 0;
        Primitive(kind);
        Primitive(kind);
    }
    // A shape armed at an element level and carried up here by a level change
    // is not this level's shape -- its steps were chosen for the old one -- and
    // `SyncDraft` is the one place that says so.
    SyncDraft(session);
    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it (§7.1).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt || wheelBlocked;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    bool taken = false;
    DrawSymmetryPlanes(dl, session);
    if (boolean_.IsOpen()) {
        // Boolean picks its operands and moves them itself, and never the
        // selection: the Mesh overlay lets the button alone while it is up.
        taken = boolean_.Build(session, camera_, PickableAt(session), blocked);
        gizmoHot_ = boolean_.IsOpen();
    } else if (LatticeAlive(session)) {
        // The lattice's points are what a click picks up here while it is
        // open, so the Mesh overlay leaves the button alone.
        taken = RunLattice(dl, session, blocked);
        gizmoHot_ = true;
    } else if (armed_ == edit::ToolId::Primitive && stepping_) {
        taken = RunPickStep(dl, session, blocked);
        RunArmed(dl, session, blocked); // the shape as the step has measured it
        gizmoHot_ = false;
    } else if (armed_ != edit::ToolId::None) {
        // A shape armed with its steps put down (the caddy's Apply): it still
        // has to be drawn and still has its caddy. Mirror's and Symmetrize's
        // planes have a gizmo, which a mesh picked from under it must not steal.
        taken = RunArmed(dl, session, blocked);
        gizmoHot_ = taken && ShowsResult(armed_);
    } else {
        // Nothing in hand: the transform gizmo, standing on the selected
        // MESHES and moving every vertex of them (§7.5). It is the only other
        // thing this level's pointer does, and the Mesh overlay lets the button
        // alone while it has it.
        taken = RunTransform(dl, session, blocked);
        // A hover claims the button only while the button is UP: a marquee that
        // began on the model and was dragged over a handle is still the Mesh
        // overlay's drag, and standing it down mid-drag would drop it.
        gizmoHot_ = taken && (moving_ || !ImGui::IsMouseDown(ImGuiMouseButton_Left));
    }
    if (!blocked && ImGui::IsMousePosValid())
        DrawStepHint(dl);
    wantsMouse_ = taken;
    // No `Interact` and no `Publish`: there is nothing to pick up here -- the
    // meshes are the Mesh overlay's -- and nothing to mark. The caddy is the
    // tool's own numbers, as it is anywhere.
    if (livePending_)
        livePending_ = !LiveWrite(session);
    RunCaddy(session);
}

std::vector<u8> ElementOverlay::PickableAt(edit::EditSession& session) const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(model.meshes.size());
    const bool ghosts = session.MeshView().hiddenMeshes;
    std::vector<u8> pickable(meshCount, 0);
    for (u32 m = 0; m < meshCount; ++m) {
        bool viewHidden = false;
        bool frozen = false;
        for (const u32 g : GeosetsOf(state, m)) {
            viewHidden = viewHidden || Hidden(state, g);
            frozen = frozen || Frozen(state, g);
        }
        pickable[m] =
            edit::WhyMeshAbsent(model, m, session.Profile(), viewHidden, ghosts) == edit::MeshAbsence::None && !frozen
                ? 1
                : 0;
    }
    return pickable;
}

std::vector<u8> ElementOverlay::OfferedAt(edit::EditSession& session) const {
    // What the Mesh level would let you pick (EDIT_MODE_MESH §3.4) and, when
    // meshes are selected there, only those (§4.2).
    const edit::MeshSelection& meshes = session.MeshPicks();
    std::vector<u8> offered = PickableAt(session);
    for (u32 m = 0; m < offered.size(); ++m)
        offered[m] = offered[m] && (everyMesh_ || meshes.Empty() || meshes.Contains(m)) ? 1 : 0;
    return offered;
}

void ElementOverlay::SetOffered(const std::vector<u8>& offered) {
    // A scope taken earlier still reads the old buffer: freed under it, the
    // UV window dropped meshes for a frame and its islands blinked.
    if (offered.size() > offered_.capacity())
        retired_ = std::exchange(offered_, {});
    offered_.assign(offered.begin(), offered.end());
}

edit::ElementScope ElementOverlay::UvScope(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    // The views and the maps, exactly as a level makes them (§4.2).
    SetOffered(OfferedAt(session));
    UpdateViews(session, offered_);
    UpdateDrawn(session);
    // The other tools that borrow these views choose from all of a mesh.
    const Workspace workspace = app.Documents().ActiveState().workspace;
    const model::Actor* actor = app.Playback().FocusActor();
    if (actor && (workspace == Workspace::Uv || workspace == Workspace::Normals)) {
        UpdateHidden(session);
        PublishHidden(session, actor->handle);
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    return {session, Views(session), offered_};
}

bool ElementOverlay::CageShown() const {
    return ViewNow(ctx_.app).cage;
}

void ElementOverlay::PublishUv(edit::EditSession& session, edit::MeshLevel level,
                               const std::vector<std::vector<u32>>& selected, const UvMarks& marks, u32 serial,
                               u32 hoverMesh, const std::vector<u32>& hover, edit::MeshLevel hoverLevel,
                               const PublishViews& shown) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    const model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    if (publishedActor_ != 0 && publishedActor_ != handle) {
        service.ClearMeshElementFlags(publishedActor_, core::kMeshElementSelected | core::kMeshElementHovered);
        service.SetGeosetElementDisplay(publishedActor_, {});
        service.SetMeshHover(publishedActor_, -1, core::MeshElementKind::Vertex, {});
        flags_ = {};
        hoverKey_ = 0;
        facesFor_ = ~0u;
    }
    publishedActor_ = handle;
    if (!handle)
        return;
    const edit::ElementViews& views = Views(session);
    const edit::ViewportFrame view = ViewNow(app);
    const bool vertices = level == edit::MeshLevel::Vertex;
    std::vector<core::GeosetElementDisplay> display;
    for (u32 m = 0; m < views.drawn.size(); ++m)
        for (const edit::DrawnMap& map : views.drawn[m])
            display.push_back({.geosetId = static_cast<i32>(map.geoset),
                               .cage = view.cage || shown.keepCage,
                               .dots = vertices && view.dots,
                               .diagonals = false,
                               .xray = view.backfaces,
                               .hardEdges = shown.hardEdges,
                               .groups = shown.groups,
                               // Two selected vertices mark the edge between
                               // them, which is an edge all the same.
                               .markedEdges = !vertices || hoverLevel != edit::MeshLevel::Vertex,
                               .markedDots = vertices});
    service.SetGeosetElementDisplay(handle, display);
    if (facesFor_ != mapsSerial_) {
        for (u32 m = 0; m < views.drawn.size(); ++m)
            for (const edit::DrawnMap& map : views.drawn[m])
                service.SetGeosetFaceIds(handle, static_cast<i32>(map.geoset), map.faceOf);
        facesFor_ = mapsSerial_;
    }
    const bool marked = !shown.inWindow || (vertices ? view.dots : view.cage);
    serial ^= marked ? 0u : 0x9E3779B9u; // the rows send it again, as a change does
    if (flags_.Needs(serial, mapsSerial_, level)) {
        service.ClearMeshElementFlags(handle, core::kMeshElementSelected | core::kMeshElementSeam |
                                                  core::kMeshElementMark | core::kMeshElementFlagged);
        bool landed = true;
        // One mesh's list of @p kind elements at @p at, under @p flag.
        const auto send = [&](const std::vector<std::vector<u32>>& lists, edit::MeshLevel at, u8 flag) {
            for (u32 m = 0; m < views.drawn.size() && m < lists.size(); ++m) {
                if (lists[m].empty())
                    continue;
                for (const edit::DrawnMap& map : views.drawn[m]) {
                    const std::vector<u32> ids = DrawnIds(map, at, lists[m]);
                    if (!ids.empty())
                        landed = service.SetMeshElementFlags(handle, static_cast<i32>(map.geoset), KindOf(at), ids,
                                                             flag, flag) &&
                                 landed;
                }
            }
        };
        if (marked)
            send(selected, level, core::kMeshElementSelected);
        send(marks.cuts, edit::MeshLevel::Edge, core::kMeshElementSeam);
        send(marks.marks, edit::MeshLevel::Edge, core::kMeshElementMark);
        send(marks.flagged, edit::MeshLevel::Polygon, core::kMeshElementFlagged);
        flags_.Sent(serial, mapsSerial_, level, landed);
    }
    PublishHover(handle, views, hoverMesh, hoverLevel, hover);
}

void ElementOverlay::PublishHover(u32 actor, const edit::ElementViews& views, u32 mesh, edit::MeshLevel level,
                                  const std::vector<u32>& elements) {
    renderer::RenderService& service = ctx_.app.Service();
    const bool drawn = mesh < views.drawn.size() && !elements.empty();
    // More than the overlay's constant holds, an island or a long way, is marked
    // on the mesh as a selection is. That packs its buffer again, so only when
    // the hover moves to something else.
    const bool many = drawn && elements.size() > core::kMeshHoverMax;
    u64 key = 0;
    if (many) {
        key = 14695981039346656037ull;
        const auto mix = [&key](u64 v) { key = (key ^ v) * 1099511628211ull; };
        mix(actor);
        mix(mesh);
        mix(static_cast<u64>(level));
        mix(mapsSerial_);
        for (const u32 e : elements)
            mix(e);
    }
    if (key != hoverKey_) {
        if (hoverKey_ != 0)
            service.ClearMeshElementFlags(actor, core::kMeshElementHovered);
        hoverKey_ = key;
        bool landed = true;
        const auto send = [&](const edit::DrawnMap& map, edit::MeshLevel at, const std::vector<u32>& of) {
            const std::vector<u32> ids = DrawnIds(map, at, of);
            if (!ids.empty())
                landed = service.SetMeshElementFlags(actor, static_cast<i32>(map.geoset), KindOf(at), ids,
                                                     core::kMeshElementHovered, core::kMeshElementHovered) &&
                         landed;
        };
        if (many) {
            std::vector<u32> sorted = elements;
            std::sort(sorted.begin(), sorted.end());
            const edit::PreparedMesh* view = views.Of(mesh);
            const std::vector<u32> border = level == edit::MeshLevel::Polygon && view
                                                ? BorderOf(view->cast, sorted)
                                                : std::vector<u32>{};
            for (const edit::DrawnMap& map : views.drawn[mesh]) {
                send(map, level, sorted);
                send(map, edit::MeshLevel::Edge, border);
            }
        }
        // A geoset not up yet takes it on a later frame.
        if (!landed)
            hoverKey_ = 1;
    }
    i32 geoset = -1;
    std::vector<u32> ids;
    std::vector<u32> outline;
    if (drawn && !many) {
        const edit::PreparedMesh* view = views.Of(mesh);
        // In the one geoset that draws it first; a face is named by its face
        // id, which is the prepared face.
        for (const edit::DrawnMap& map : views.drawn[mesh]) {
            ids = HoverIds(map, level, elements);
            if (!ids.empty()) {
                geoset = static_cast<i32>(map.geoset);
                if (level == edit::MeshLevel::Polygon && view)
                    outline = OutlineIds(map, view->cast, ids);
                break;
            }
        }
    }
    service.SetMeshHover(actor, geoset, KindOf(level), ids, outline);
}

edit::ElementScope ElementOverlay::MeshLevelScope(edit::EditSession& session) {
    // The Mesh level's own tools plan on the same views a level
    // would, prepared on the spot: it is a command, not a frame.
    SetOffered(OfferedAt(session));
    const bool now = prepareNow_;
    prepareNow_ = true;
    UpdateViews(session, offered_);
    prepareNow_ = now;
    return {session, Views(session), offered_, PoseOrRest()};
}

void ElementOverlay::SyncPose(edit::EditSession& session) {
    // The Mesh workspace's alone: every other one this overlay serves edits at
    // rest, and the views are put back there for it.
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::SyncViewPose(pose_, session, state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh);
}

const edit::ViewPose* ElementOverlay::PoseOrRest() const {
    return pose_.Rest() ? nullptr : &pose_;
}

bool ElementOverlay::SyncedPose(edit::EditSession& session) {
    SyncPose(session);
    return !pose_.Rest();
}

void ElementOverlay::UpdateViews(edit::EditSession& session, const std::vector<u8>& offered) {
    const auto started = std::chrono::steady_clock::now();
    SyncPose(session);
    // A mesh with something hidden in it too: its view numbers the hidden faces.
    std::vector<u8> wanted = offered;
    const edit::HiddenFaces& hidden = session.State<edit::HiddenFaces>();
    for (u32 m = 0; m < wanted.size() && m < hidden.meshes.size(); ++m)
        wanted[m] = wanted[m] || !hidden.meshes[m].from.empty() ? 1 : 0;
    const edit::RefreshOutcome refreshed = edit::RefreshElementViews(
        session, Views(session), wanted, {prepareNow_, kPrepareOnTaskFaces, PoseOrRest()});
    if (refreshed.changed)
        ++mapsSerial_;
    preparing_ = refreshed.preparing;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const auto& [m, key] : refreshed.deferred) {
        auto input = std::make_shared<wem::Mesh>(model.meshes[m]);
        auto result = std::make_shared<edit::PreparedMesh>();
        // By serial, not by pointer: a document closed while the task is out
        // can leave its address to the next one opened.
        const u64 owner = session.Serial();
        ctx_.app.Tasks().Run(
            i18n::tr("edit.mesh.tool.preparing"),
            [input, result, key](io::ProgressMonitor&) {
                const auto began = std::chrono::steady_clock::now();
                const u32 faces = input->faceSet().faceCount();
                *result = edit::PrepareView(std::move(*input), key);
                std::printf("[viewer] Mesh: a view of %u faces prepared on a task in %.1f ms\n", faces,
                            static_cast<double>(std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                                                    std::chrono::steady_clock::now() - began)
                                                    .count()));
                return io::TaskResult::Ok();
            },
            [this, result, owner, m, key](const io::TaskOutcome& outcome) {
                edit::EditSession* s = ctx_.app.Edit().Session();
                if (!s || s->Serial() != owner)
                    return;
                edit::ElementViews* v = s->ElementCache().Get<edit::ElementViews>();
                if (!v)
                    return;
                // A failed task still frees the mesh for the next frame to ask again.
                if (!outcome.ok) {
                    if (m < v->preparing.size() && v->pending[m] == key)
                        v->preparing[m] = 0;
                    return;
                }
                if (edit::AdoptPreparedView(*s, *v, m, key, std::move(*result)))
                    ++mapsSerial_;
            },
            /*cancellable=*/false, /*modal=*/false);
    }
    if (refreshed.prepared > 0)
        std::printf("[viewer] Mesh: %u view(s) prepared on the frame in %.1f ms\n", refreshed.prepared,
                    static_cast<double>(std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                                            std::chrono::steady_clock::now() - started)
                                            .count()));
}

void ElementOverlay::UpdateDrawn(edit::EditSession& session) {
    edit::ElementViews& views = Views(session);
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(views.views.size());
    edit::DrawnFile& file = *state.drawn;
    views.drawn.resize(meshCount);
    views.drawnKeys.resize(meshCount);
    // A map is of the actor on screen, in the view's numbering, and not of any
    // position: a drag never waits on its own writes (§6.1). Where the actor
    // was drawn from other elements than the view's there is none, and so
    // nothing is published or live-written, until its redraw lands.
    const bool redrawn = std::exchange(views.drawnGeneration, file.Serial()) != file.Serial();
    bool changed = redrawn;
    for (u32 m = 0; m < meshCount; ++m) {
        const edit::PreparedMesh* view = views.views[m].get();
        std::optional<edit::ViewKey> key;
        if (view && offered_[m] && file.MeshNumbering() == session.MeshNumbering()) {
            key = view->key;
            key->positions = 0;
        }
        if (!redrawn && key == views.drawnKeys[m])
            continue;
        views.drawnKeys[m] = key;
        std::vector<edit::DrawnMap> had = std::exchange(views.drawn[m], {});
        if (key) {
            if (view->origin)
                file.FollowPrepared(m, view->origin->source, view->origin->copy, view->origin->report);
            const wem::Mesh& viewMesh = view->View(model, m);
            for (const u32 g : GeosetsOf(state, m)) {
                std::shared_ptr<const wem::DrawnElements> elements = file.Elements(m, g, viewMesh);
                if (!elements)
                    continue;
                // A first edit or its undo changes the view, and not its map.
                const auto kept = std::find_if(had.begin(), had.end(),
                                               [&](const edit::DrawnMap& map) { return map.of == elements; });
                views.drawn[m].push_back(kept != had.end() ? std::move(*kept)
                                                           : edit::MapDrawn(g, std::move(elements), viewMesh));
                changed = changed || kept == had.end();
            }
        }
        changed = changed || had.size() != views.drawn[m].size();
    }
    if (changed)
        ++mapsSerial_;
}

std::vector<edit::PickTarget> ElementOverlay::Targets(edit::EditSession& session) const {
    std::vector<edit::PickTarget> targets;
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (!views)
        return targets;
    for (u32 m = 0; m < views->views.size() && m < offered_.size(); ++m) {
        const edit::PreparedMesh* view = views->views[m].get();
        if (view && offered_[m])
            targets.push_back(
                {m, &view->points,
                 m < copies_.size() && !copies_[m].faces.empty() ? &copies_[m].cast
                 : m < masks_.size() && !masks_[m].faces.empty() ? &masks_[m].cast
                                                                 : &view->cast});
    }
    return targets;
}

edit::PickView ElementOverlay::PickViewAt(ImVec2 pointer) const {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    edit::PickView view;
    if (!session || !actor)
        return view;
    view.documentToRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    view.viewProjection = camera_.viewProj;
    view.viewport = {camera_.size.x, camera_.size.y};
    view.pointer = {pointer.x - camera_.origin.x, pointer.y - camera_.origin.y};
    tools::ScreenToRay(camera_, pointer, &view.origin, &view.direction);
    view.eye = app.Service().Scene().Camera().GetSource();
    view.sight = tools::SightAlong(camera_);
    view.through = session->ElementToolState().through;
    view.xray = Backfaces(app);
    return view;
}

void ElementOverlay::Interact(edit::EditSession& session, bool blocked) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const edit::MeshLevel level = session.Level();
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];

    // The cast, again only when the pointer or anything it reads moved: a zoom,
    // a frame or a playing pose moves the picture under a still pointer.
    if (!blocked && ImGui::IsMousePosValid() && !select_.Dragging()) {
        const edit::PickView pick = PickViewAt(mouse);
        u64 key = 0xCBF29CE484222325ull;
        const auto fold = [&](const void* bytes, usize size) {
            for (usize i = 0; i < size; ++i)
                key = (key ^ static_cast<const u8*>(bytes)[i]) * 0x100000001B3ull;
        };
        const u32 counters[] = {session.SelectionSerial(), session.Generation(), mapsSerial_,
                                static_cast<u32>(level), pick.through ? 1u : 0u, pick.xray ? 1u : 0u};
        fold(counters, sizeof(counters));
        fold(&pose_.key, sizeof(pose_.key));
        fold(&pick.viewProjection.data, sizeof(pick.viewProjection.data));
        fold(&pick.documentToRender.data, sizeof(pick.documentToRender.data));
        if (mouse.x != castAt_.x || mouse.y != castAt_.y || key != castKey_) {
            hovered_ = level == edit::MeshLevel::Vertex   ? edit::PickVertex(targets, pick)
                       : level == edit::MeshLevel::Edge   ? edit::PickEdge(targets, pick, false)
                       : level == edit::MeshLevel::Border ? edit::PickEdge(targets, pick, true)
                                                          : edit::PickPolygon(targets, pick);
            castAt_ = mouse;
            castKey_ = key;
        }
    } else if (!select_.Pressing()) {
        hovered_ = {};
        castAt_ = ImVec2(-1.0f, -1.0f);
    }
    wantsMouse_ = !blocked || select_.Pressing();

    const auto viewOf = [&](u32 m) -> const edit::PreparedMesh* { return views.Of(m); };
    const auto elementsOf = [&](const edit::ElementPick& pick, bool doubled) {
        const edit::PreparedMesh* view = viewOf(pick.mesh);
        if (!view)
            return std::vector<u32>{};
        const wem::Mesh& mesh = view->View(model, pick.mesh);
        return doubled ? edit::ElementsOfDoubleClick(level, pick.element, mesh, view->points)
                       : edit::ElementsOfPick(level, pick.element, mesh, view->points);
    };
    // One gesture into every mesh: Replace empties the level everywhere once,
    // and each mesh's share then goes in as an Add (Skin's `BeginCombine`).
    const auto combine = [&](edit::SelectCombine how, u32 mesh, const std::vector<u32>& elements,
                             bool clearFirst) {
        edit::ElementSelections& picks = session.ElementPicksToChange();
        if (clearFirst && how == edit::SelectCombine::Replace)
            picks.ClearAt(level);
        if (mesh == wem::kInvalidIndex)
            return;
        const edit::SelectCombine each = edit::PerMeshCombine(how);
        if (edit::CombineElements(picks.Of(mesh), level, clearFirst ? each : how, elements)) {
            picks.primaryMesh = mesh;
            picks.primaryElement = elements.empty() ? wem::kInvalidIndex : elements.front();
        }
    };

    // A double-click: a loop, a border's loop, a connected part (§4.3).
    if (!blocked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
        // Its first click was a click: a path that one took goes back.
        if (io.KeyShift && shiftPath_.serial == session.SelectionSerial())
            session.ElementPicksToChange().Of(shiftPath_.mesh).At(level) = std::move(shiftPath_.before);
        shiftPath_ = {};
        combine(edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::DoubleClick), hovered_.mesh,
                elementsOf(hovered_, true), true);
        select_.Cancel();
        return;
    }
    if (!select_.Pressing() && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        select_.Press(mouse);
    const ui::DragSelect::Step step = select_.Track(mouse, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                  session.ElementToolState().lasso, ImGui::GetBackgroundDrawList());
    if (step == ui::DragSelect::Step::Idle || step == ui::DragSelect::Step::Held)
        return;
    if (step == ui::DragSelect::Step::Drag) {
        const std::vector<Vector2f> polygon =
            ui::PixelsToNdc(select_.Polygon(), ImVec2(camera_.origin.x, camera_.origin.y),
                            ImVec2(camera_.size.x, camera_.size.y));
        const std::vector<edit::ElementRegion> caught =
            edit::PickElementsInPolygon(targets, PickViewAt(mouse), level, polygon);
        const edit::SelectCombine how = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
        combine(how, wem::kInvalidIndex, {}, true);
        for (const edit::ElementRegion& region : caught) {
            const edit::PreparedMesh* view = viewOf(region.mesh);
            if (!view)
                continue;
            const wem::Mesh& mesh = view->View(model, region.mesh);
            // Points select their members; border edges their loops.
            std::vector<u32> elements;
            for (const u32 e : region.elements) {
                const std::vector<u32> of = edit::ElementsOfPick(level, e, mesh, view->points);
                elements.insert(elements.end(), of.begin(), of.end());
            }
            std::sort(elements.begin(), elements.end());
            elements.erase(std::unique(elements.begin(), elements.end()), elements.end());
            combine(how, region.mesh, elements, false);
        }
        return;
    }
    // A click: the element under the pointer, or empty space. With Shift, what
    // lies on the way to it from the selection as well (§4.3); where there is no
    // way, or nothing to start from in its mesh, the element alone.
    const std::vector<u32> clicked = hovered_.Hit() ? elementsOf(hovered_, false) : std::vector<u32>{};
    std::vector<u32> way;
    edit::IndexSelection before;
    if (io.KeyShift && !io.KeyCtrl && !clicked.empty()) {
        if (const edit::ElementSelection* picks = session.ElementPicks().Find(hovered_.mesh))
            before = picks->At(level);
        way = PathTo(session, hovered_.mesh, before.Items(), clicked.front(), false);
        if (!way.empty())
            combine(edit::SelectCombine::Add, hovered_.mesh, way, true);
    }
    combine(edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click), hovered_.mesh, clicked, true);
    shiftPath_ = {};
    if (!way.empty())
        shiftPath_ = {hovered_.mesh, session.SelectionSerial(), std::move(before)};
}

std::vector<u8> ElementOverlay::Barred(edit::EditSession& session, u32 mesh) const {
    for (const edit::PickTarget& target : Targets(session))
        if (target.mesh == mesh)
            return edit::Unpickable(*target.cast, session.Level());
    return {};
}

std::vector<u32> ElementOverlay::PathTo(edit::EditSession& session, u32 mesh, std::span<const u32> from, u32 to,
                                        bool partialLoop) {
    const edit::PreparedMesh* view = from.empty() ? nullptr : Views(session).Of(mesh);
    if (!view)
        return {};
    return edit::ShortestPath(session.Level(), from, to,
                              view->View(session.Document().models[session.ModelIndex()], mesh), view->points,
                              Barred(session, mesh), partialLoop);
}

// Selection commands (All, Grow, double-click, etc.) walk the full topology.
// Remove invisible results before a subsequent transform can take them along.
void ElementOverlay::FilterHidden(edit::EditSession& session) {
    const bool copies = edit::AnySymmetry(session);
    if ((masks_.empty() && !copies) || session.HasLive() || filteredSerial_ == session.SelectionSerial())
        return;
    // Live Symmetry's copies follow the source, and are never selected.
    if (copies) {
        const std::vector<wem::Mesh>& meshes =
            std::as_const(session).Document().models[session.ModelIndex()].meshes;
        for (u32 m = 0; m < meshes.size(); ++m) {
            const edit::ElementSelection* picks = session.ElementPicks().Find(m);
            const wem::geom::SymmetryLayout* layout = picks ? edit::SymmetryLayoutOf(session, m) : nullptr;
            if (!layout)
                continue;
            edit::ElementSelection kept = *picks;
            edit::KeepSource(kept, meshes[m], *layout);
            for (const auto level : {edit::MeshLevel::Vertex, edit::MeshLevel::Edge, edit::MeshLevel::Border,
                                     edit::MeshLevel::Polygon})
                if (kept.At(level).Items().size() != picks->At(level).Items().size()) {
                    session.ElementPicksToChange().Of(m) = std::move(kept);
                    break;
                }
        }
    }
    for (u32 m = 0; m < masks_.size(); ++m) {
        const auto& mask = masks_[m];
        const auto* picks = session.ElementPicks().Find(m);
        const auto* view = Views(session).Of(m);
        if (!picks || !view || mask.faces.empty() ||
            mask.key.topology != session.TopologyNumbering(m))
            continue;
        for (const auto level : {edit::MeshLevel::Vertex, edit::MeshLevel::Edge,
                                 edit::MeshLevel::Border, edit::MeshLevel::Polygon}) {
            auto ids = picks->At(level).Items();
            const auto hidden = [&](u32 id) {
                if (level == edit::MeshLevel::Polygon)
                    return id >= mask.faces.size() || mask.faces[id] != 0;
                if (level == edit::MeshLevel::Vertex)
                    return id >= mask.cast.positions.size() ||
                           !mask.cast.visiblePoints[view->points.pointOfVertex(id)];
                return id >= mask.cast.edgeBorder.size() ||
                       mask.cast.edgeVertex[2 * id] == wem::kInvalidIndex;
            };
            if (std::erase_if(ids, hidden))
                session.ElementPicksToChange().Of(m).At(level).SetAll(ids);
        }
    }
    filteredSerial_ = session.SelectionSerial();
}

bool ElementOverlay::ShowComponents() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    return session && session->Level() != edit::MeshLevel::Mesh && edit::ShowHiddenFaces(*session);
}

bool ElementOverlay::HasHiddenComponents() const {
    edit::EditSession* session = ctx_.app.Edit().Session();
    return session && session->State<edit::HiddenFaces>().Any();
}

void ElementOverlay::DropMasks() {
    if (masks_.empty())
        return;
    masks_.clear();
    ++maskSerial_;
    castKey_ = 0;
}

void ElementOverlay::UpdateHidden(edit::EditSession& session) {
    edit::FollowHiddenFaces(session);
    const edit::HiddenFaces& hidden = session.State<edit::HiddenFaces>();
    if (std::exchange(maskOwner_, session.Serial()) != session.Serial() || !hidden.Any())
        DropMasks();
    if (!hidden.Any())
        return;
    const edit::ElementViews& views = Views(session);
    masks_.resize(views.views.size());
    bool changed = false;
    for (u32 m = 0; m < masks_.size(); ++m) {
        ComponentMask& mask = masks_[m];
        const edit::PreparedMesh* view = views.Of(m);
        const std::span<const u8> faces = hidden.Of(m);
        if (faces.empty() || !view) {
            changed = changed || !mask.faces.empty();
            mask = {};
            continue;
        }
        // One still being prepared: the mask is of the view that stands.
        if (view->key.topology != session.TopologyNumbering(m))
            continue;
        if (mask.key.topology != view->key.topology || mask.key.meshNumbering != view->key.meshNumbering ||
            mask.copy != view->copy.get() || !std::ranges::equal(mask.faces, faces)) {
            mask.faces.assign(faces.begin(), faces.end());
            mask.cast = edit::VisibleCast(view->cast, view->points, mask.faces);
            changed = true;
        } else if (view->key.positions != mask.key.positions || view->posedAt != mask.pose || session.HasLive()) {
            edit::RefitElementCast(mask.cast, view->cast.positions);
        } else {
            continue;
        }
        mask.key = view->key;
        mask.copy = view->copy.get();
        mask.pose = view->posedAt;
    }
    if (changed) {
        ++maskSerial_;
        castKey_ = 0;
        filteredSerial_ = ~0u;
    }
}

namespace {

/// What an actor holds of the hidden faces. Kept with the document, whose
/// actor and scene stay as they are while another tab is up.
struct HiddenOnActor {
    struct Sent {
        std::vector<u32> triangles;
        u32 drawn = ~0u; ///< `DrawnFile::Serial` they were sent at.
    };
    u32 actor = 0;
    std::map<i32, Sent> geosets; ///< The ones with something hidden.
    /// `HiddenFaces::serial` and `DrawnFile::Serial` all of it was sent at.
    std::pair<u32, u32> at{~0u, ~0u};

    /// Its flags were cleared with another's: everything goes again.
    void Again() {
        at = {~0u, ~0u};
        for (auto& [geoset, sent] : geosets)
            sent.drawn = ~0u;
    }
};

} // namespace

bool ElementOverlay::PublishHidden(edit::EditSession& session, u32 actor) {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::DrawnFile& file = *state.drawn;
    const edit::HiddenFaces& hidden = session.State<edit::HiddenFaces>();
    HiddenOnActor& sent = session.State<HiddenOnActor>();
    if (sent.actor != actor)
        sent = {.actor = actor}; // the one before went with what it had
    const std::pair<u32, u32> now{hidden.serial, file.Serial()};
    if (sent.at == now)
        return true;
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    bool refused = false;
    bool waits = false;
    const bool any = hidden.Any();
    for (u32 m = 0; m < model.meshes.size() && (any || !sent.geosets.empty()); ++m) {
        const std::span<const u8> faces = hidden.Of(m);
        const edit::PreparedMesh* view = views.Of(m);
        if (!faces.empty() && (!view || view->key.topology != session.TopologyNumbering(m) ||
                               file.MeshNumbering() != session.MeshNumbering())) {
            waits = true;
            continue;
        }
        const wem::Mesh* viewMesh = faces.empty() ? nullptr : &view->View(model, m);
        if (viewMesh && view->origin)
            file.FollowPrepared(m, view->origin->source, view->origin->copy, view->origin->report);
        for (const u32 part : GeosetsOf(state, m)) {
            const i32 geoset = static_cast<i32>(part);
            std::vector<u32> triangles;
            if (viewMesh) {
                const std::shared_ptr<const wem::DrawnElements> elements = file.Elements(m, part, *viewMesh);
                if (!elements) {
                    waits = true;
                    continue;
                }
                for (u32 t = 0; t < elements->triangleFaces.size(); ++t)
                    if (elements->triangleFaces[t] < faces.size() && faces[elements->triangleFaces[t]])
                        triangles.push_back(t);
            }
            const auto held = sent.geosets.find(geoset);
            if (held == sent.geosets.end() ? triangles.empty()
                                           : held->second.drawn == now.second && held->second.triangles == triangles)
                continue;
            if (!ctx_.app.Service().SetHiddenTriangles(actor, geoset, triangles)) {
                refused = true;
                continue;
            }
            copiesSent_ = {~0u, ~0u}; // one flag hides these and the copies
            if (triangles.empty())
                sent.geosets.erase(held);
            else
                sent.geosets[geoset] = {std::move(triangles), now.second};
        }
    }
    if (!refused && !waits)
        sent.at = now;
    return !refused;
}

void ElementOverlay::UnpublishHidden(edit::EditSession& session) {
    DropMasks();
    HiddenOnActor& sent = session.State<HiddenOnActor>();
    for (const auto& [geoset, was] : sent.geosets)
        ctx_.app.Service().SetHiddenTriangles(sent.actor, geoset, {});
    if (!sent.geosets.empty())
        copiesSent_ = {~0u, ~0u};
    sent = {};
}

void ElementOverlay::UpdateCopies(edit::EditSession& session) {
    if (copies_.empty() && !placing_.shown && !edit::AnySymmetry(session))
        return;
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = std::as_const(session).Document().models[session.ModelIndex()];
    copies_.resize(views.views.size());
    bool any = false;
    for (u32 m = 0; m < copies_.size(); ++m) {
        CopyMask& mask = copies_[m];
        const edit::PreparedMesh* view = m < offered_.size() && offered_[m] ? views.Of(m) : nullptr;
        if (!view || !(placing_.shown || edit::SymmetryOf(session, m))) {
            if (!mask.faces.empty()) {
                mask = {};
                ++copiesSerial_;
            }
            continue;
        }
        any = true;
        const edit::ElementCast& seen = m < masks_.size() && !masks_[m].faces.empty() ? masks_[m].cast : view->cast;
        // By the layout, which names the document's elements: a view still
        // behind it keeps what it had until its own lands.
        const bool same = !mask.faces.empty() && mask.key.topology == view->key.topology &&
                          mask.key.meshNumbering == view->key.meshNumbering && mask.masked == maskSerial_ &&
                          mask.cast.positions.size() == seen.positions.size();
        if (!same) {
            if (view->key.topology != session.TopologyNumbering(m))
                continue;
            const wem::Mesh& mesh = view->View(model, m);
            std::vector<u8> faces;
            // While the plane is placed, the cage says which side is kept.
            if (!placing_.shown)
                faces = edit::CopyFaces(session, m, mesh);
            else if (const auto layout = wem::geom::FindSymmetry(mesh, placing_.planned.form)) {
                faces.assign(mesh.faceCount(), 1);
                std::fill_n(faces.begin(), std::min<usize>(layout->faces, faces.size()), u8{0});
            }
            mask.cast = edit::SourceCast(seen, view->points, faces);
            mask.masked = maskSerial_;
            if (faces != mask.faces) {
                mask.faces = std::move(faces);
                ++copiesSerial_;
            }
        } else if (view->key.positions != mask.key.positions || view->posedAt != mask.pose || session.HasLive()) {
            edit::RefitElementCast(mask.cast, view->cast.positions);
        } else {
            continue;
        }
        mask.key = view->key;
        mask.pose = view->posedAt;
        castKey_ = 0;
    }
    if (!any)
        copies_.clear();
}

void ElementOverlay::PublishCopies(edit::EditSession& session, u32 actor) {
    const std::pair<u32, u32> now{copiesSerial_, mapsSerial_};
    if (copiesSent_ == now || (copies_.empty() && !copyFlags_))
        return;
    renderer::RenderService& service = ctx_.app.Service();
    // One flag hides these and what H hid.
    if (copyFlags_) {
        service.ClearMeshElementFlags(actor, core::kMeshElementHidden);
        session.State<HiddenOnActor>().Again();
        PublishHidden(session, actor);
    }
    copyFlags_ = false;
    bool landed = true;
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    for (u32 m = 0; views && m < copies_.size() && m < views->drawn.size(); ++m) {
        const CopyMask& mask = copies_[m];
        const edit::PreparedMesh* view = views->Of(m);
        if (mask.faces.empty() || !view)
            continue;
        std::vector<u32> faces;
        for (u32 f = 0; f < mask.faces.size(); ++f)
            if (mask.faces[f])
                faces.push_back(f);
        // A point the source shares keeps its dot: a hidden one would take
        // every edge at it, the source's own too.
        std::vector<u32> vertices;
        for (u32 v = 0; v < mask.cast.positions.size(); ++v) {
            const u32 point = view->points.pointOfVertex(v);
            if (point < mask.cast.visiblePoints.size() && !mask.cast.visiblePoints[point])
                vertices.push_back(v);
        }
        for (const edit::DrawnMap& map : views->drawn[m])
            for (const auto& [level, ids] : {std::pair{edit::MeshLevel::Polygon, &faces},
                                             std::pair{edit::MeshLevel::Vertex, &vertices}}) {
                const std::vector<u32> drawn = DrawnIds(map, level, *ids);
                if (drawn.empty())
                    continue;
                copyFlags_ = true;
                landed = service.SetMeshElementFlags(actor, static_cast<i32>(map.geoset), KindOf(level), drawn,
                                                     core::kMeshElementHidden, core::kMeshElementHidden) &&
                         landed;
            }
    }
    copiesSent_ = landed ? now : std::pair<u32, u32>{~0u, ~0u};
}

void ElementOverlay::ClearCopyFlags() {
    if (copyFlags_ && publishedActor_ != 0) {
        ctx_.app.Service().ClearMeshElementFlags(publishedActor_, core::kMeshElementHidden);
        if (edit::EditSession* session = ctx_.app.Edit().Session())
            session->State<HiddenOnActor>().Again();
    }
    copyFlags_ = false;
    copiesSent_ = {~0u, ~0u};
}

bool ElementOverlay::HideComponents(bool isolate) {
    auto* s = ctx_.app.Edit().Session();
    if (!s || s->Level() == edit::MeshLevel::Mesh || s->ElementPicks().EmptyAt(s->Level()))
        return false;
    if (s->HasLive() || preparing_ || !publishedActor_)
        return true;
    const auto& views = Views(*s);
    const auto& model = s->Document().models[s->ModelIndex()];
    edit::HiddenFaces& hidden = s->State<edit::HiddenFaces>();
    const edit::HiddenFaces was = hidden;
    for (u32 m = 0; m < views.views.size() && m < offered_.size(); ++m) {
        const auto* view = views.Of(m);
        if (!view || !offered_[m] || m >= views.drawn.size() || views.drawn[m].empty())
            continue;
        edit::ElementSelection selected;
        if (const auto* picks = s->ElementPicks().Find(m))
            selected.At(s->Level()) = picks->At(s->Level());
        edit::ConvertElementSelection(selected, s->Level(), edit::MeshLevel::Polygon, false,
                                      view->View(model, m), view->points);
        if (!isolate && selected.polygons.Empty())
            continue;
        const std::span<const u8> had = hidden.Of(m);
        std::vector<u8> faces(had.begin(), had.end());
        faces.resize(view->cast.faceEdgeFirst.empty() ? 0 : view->cast.faceEdgeFirst.size() - 1);
        for (u32 f = 0; f < faces.size(); ++f)
            if (selected.polygons.Contains(f) != isolate)
                faces[f] = 1;
        edit::SetHiddenFaces(*s, m, *view, std::move(faces));
    }
    if (!PublishHidden(*s, publishedActor_)) {
        const u32 serial = hidden.serial;
        hidden = was;
        hidden.serial = serial + 1;
        refusal_ = "edit.mesh.refused.mesh_changed";
        return true;
    }
    if (!isolate)
        s->ElementPicksToChange().ClearAt(s->Level());
    UpdateHidden(*s);
    UpdateCopies(*s);
    FilterHidden(*s);
    return true;
}

void ElementOverlay::Unpublish() {
    ClearCopyFlags();
    if (publishedActor_ == 0)
        return;
    renderer::RenderService& service = ctx_.app.Service();
    service.ClearMeshElementFlags(publishedActor_, core::kMeshElementSelected | core::kMeshElementHovered);
    service.SetGeosetElementDisplay(publishedActor_, {});
    service.SetMeshHover(publishedActor_, -1, core::MeshElementKind::Vertex, {});
    soft_.Unpublish(service, publishedActor_);
    publishedActor_ = 0;
    flags_ = {};
    hoverKey_ = 0;
    facesFor_ = ~0u;
}

void ElementOverlay::Publish(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    const model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    // What was set on another actor -- the tab before, or the actor a rebuild
    // replaced -- comes off it first, and everything goes again.
    if (publishedActor_ != 0 && publishedActor_ != handle) {
        service.ClearMeshElementFlags(publishedActor_, core::kMeshElementSelected | core::kMeshElementHovered);
        service.SetGeosetElementDisplay(publishedActor_, {});
        service.SetMeshHover(publishedActor_, -1, core::MeshElementKind::Vertex, {});
        soft_.Unpublish(service, publishedActor_);
        flags_ = {};
        hoverKey_ = 0;
        facesFor_ = ~0u;
    }
    if (publishedActor_ != handle) {
        copyFlags_ = false; // the new actor holds none
        copiesSent_ = {~0u, ~0u};
    }
    publishedActor_ = handle;
    if (!handle)
        return;
    PublishCopies(session, handle);
    const edit::MeshLevel level = session.Level();
    const edit::ElementViews& views = Views(session);
    bool stands = true;
    for (u32 m = 0; m < views.drawn.size(); ++m)
        stands = stands && (views.drawn[m].empty() || MapsStand(session, m));
    // What the selection would take with it, as a move would: the hand has the
    // gizmo, and nothing but a move of its own is open.
    soft_.Update(Scope(session), level, moving_ ? &drag_ : nullptr, maskSerial_,
                 softReady_ && (moving_ || !session.HasLive()));
    if (stands)
        soft_.Publish(service, handle, views, mapsSerial_);

    // The cage of every offered geoset, its dots at the Vertex level, and its
    // far side, by the viewport's Edges, Vertices and Backfaces (§6.2). With
    // either of the first two off, the selection and the hover still draw.
    // Cheap to repeat.
    const edit::ViewportFrame asked = ViewNow(app);
    const bool vertices = level == edit::MeshLevel::Vertex;
    const edit::MeshLevel picked = HoverLevel(level);
    // A tool taking its own picks has to be able to see what it is picking,
    // whatever the level is.
    const bool toolDots = clickMode_ == ClickMode::EditTriangulation || CutArmed() ||
                          (!vertices && picked == edit::MeshLevel::Vertex);
    // Turn picks a diagonal, so it has to see them (§3.4).
    const bool turning = clickMode_ == ClickMode::Turn;
    std::vector<core::GeosetElementDisplay> display;
    for (u32 m = 0; m < views.drawn.size(); ++m)
        for (const edit::DrawnMap& map : views.drawn[m])
            display.push_back({.geosetId = static_cast<i32>(map.geoset),
                               .cage = asked.cage || turning,
                               .dots = (vertices && asked.dots) || toolDots,
                               .diagonals = turning,
                               .xray = asked.backfaces,
                               .soft = soft_.On(m),
                               .markedEdges = !vertices || picked != edit::MeshLevel::Vertex ||
                                              clickMode_ == ClickMode::LoopCut,
                               .markedDots = vertices});
    service.SetGeosetElementDisplay(handle, display);

    // The face of each drawn triangle, so a polygon draws as one; held by
    // geoset id, so a set before the upload lands with it.
    if (facesFor_ != mapsSerial_) {
        for (u32 m = 0; m < views.drawn.size(); ++m)
            for (const edit::DrawnMap& map : views.drawn[m])
                service.SetGeosetFaceIds(handle, static_cast<i32>(map.geoset), map.faceOf);
        facesFor_ = mapsSerial_;
    }

    // The selection, only when it or the maps moved, and until every geoset
    // has taken it. One in a numbering the maps are not of yet waits for them,
    // or it would mark other elements for a frame.
    if (stands && flags_.Needs(session.SelectionSerial(), mapsSerial_, level)) {
        service.ClearMeshElementFlags(handle, core::kMeshElementSelected);
        bool landed = true;
        for (u32 m = 0; m < views.drawn.size(); ++m) {
            const edit::ElementSelection* picks = session.ElementPicks().Find(m);
            if (!picks)
                continue;
            const std::vector<u32>& selected = picks->At(level).Items();
            for (const edit::DrawnMap& map : views.drawn[m]) {
                const std::vector<u32> ids = DrawnIds(map, level, selected);
                if (ids.empty())
                    continue;
                landed = service.SetMeshElementFlags(handle, static_cast<i32>(map.geoset), KindOf(level), ids,
                                                     core::kMeshElementSelected, core::kMeshElementSelected) &&
                         landed;
            }
        }
        flags_.Sent(session.SelectionSerial(), mapsSerial_, level, landed);
    }

    // The hover.
    if (clickMode_ == ClickMode::LoopCut) {
        // The ring the cut would cross, every edge of it at once (§3.14).
        PublishHover(handle, views, hovered_.Hit() ? hovered_.mesh : wem::kInvalidIndex, edit::MeshLevel::Edge,
                     ringed_);
        return;
    }
    if (clickMode_ == ClickMode::Turn) {
        PublishHover(handle, views, wem::kInvalidIndex, edit::MeshLevel::Edge, {});
        i32 hoverGeoset = -1;
        std::vector<u32> hoverIds;
        // A diagonal has no edge id: its drawn edge is found by its two ends.
        const edit::PreparedMesh* view = hovered_.Hit() ? views.Of(hovered_.mesh) : nullptr;
        if (view && hovered_.element < view->cast.diagonalFace.size() && hovered_.mesh < views.drawn.size()) {
            const u32 a = view->cast.diagonalVertex[hovered_.element * 2];
            const u32 b = view->cast.diagonalVertex[hovered_.element * 2 + 1];
            for (const edit::DrawnMap& map : views.drawn[hovered_.mesh]) {
                for (u32 e = 0; e * 2 + 1 < map.edgeEnds.size(); ++e) {
                    const u32 p = map.edgeEnds[e * 2], q = map.edgeEnds[e * 2 + 1];
                    if ((p == a && q == b) || (p == b && q == a))
                        hoverIds.push_back(e);
                }
                if (!hoverIds.empty()) {
                    hoverGeoset = static_cast<i32>(map.geoset);
                    break;
                }
            }
        }
        service.SetMeshHover(handle, hoverGeoset, core::MeshElementKind::Edge, hoverIds);
        return;
    }
    // The kind the hover actually IS, which a tool taking its own picks can
    // change without the level changing under it.
    const edit::MeshLevel hoverLevel = HoverLevel(level);
    std::vector<u32> elements;
    if (hovered_.Hit() && hovered_.mesh < views.drawn.size()) {
        const edit::PreparedMesh* view = views.Of(hovered_.mesh);
        if (clickMode_ == ClickMode::Path)
            elements = pathAhead_; // the whole way there
        else if (hoverLevel == edit::MeshLevel::Polygon)
            elements = {hovered_.element};
        else if (view)
            elements = edit::ElementsOfPick(hoverLevel, hovered_.element,
                                            view->View(session.Document().models[session.ModelIndex()], hovered_.mesh),
                                            view->points);
    }
    PublishHover(handle, views, hovered_.mesh, hoverLevel, elements);
}

bool ElementOverlay::SettleForSelection(edit::EditSession& session, std::function<void()> then) {
    // A selection key under an open preview would read the mid-gesture mesh
    // (SEL-2): the preview is applied first, as any other start applies it,
    // and the key runs when the views are of what it left.
    if (!session.HasLive())
        return false;
    session.Settle();
    afterSettle_ = std::move(then);
    return true;
}

void ElementOverlay::Run(edit::ElementCommand command) {
    // While a lattice is open its points are the selection the keys work on.
    if (LatticeSelect(command))
        return;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Level() == edit::MeshLevel::Mesh)
        return;
    if (SettleForSelection(*session, [this, command] { Run(command); }))
        return;
    const edit::MeshLevel level = session->Level();
    edit::ElementViews& views = Views(*session);
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::ElementSelections& picks = session->ElementPicksToChange();
    if (command == edit::ElementCommand::None) {
        picks.ClearAt(level);
        return;
    }
    for (u32 m = 0; m < views.views.size() && m < offered_.size(); ++m) {
        const edit::PreparedMesh* view = views.views[m].get();
        if (!view || !offered_[m])
            continue;
        edit::RunElementCommand(picks.Of(m), level, command, view->View(model, m), view->points,
                                session->ElementToolState().linkStops,
                                session->ElementToolState().creaseAngle * 0.0174532925f);
    }
}

int ElementOverlay::SelectIssues(edit::MeshLevel level, std::vector<u32> edit::MeshIssues::* field) {
    auto* session = ctx_.app.Edit().Session();
    if (!session || session->HasLive())
        return -1;
    PutDownTool();
    auto scope = session->Level() == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    const auto& model = session->Document().models[session->ModelIndex()];
    int count = 0;
    auto picks = session->ElementPicks();
    for (auto& mesh : picks.meshes)
        mesh.At(level).Clear();
    for (u32 m = 0; m < scope.offered.size(); ++m) {
        auto* view = scope.views.Of(m);
        if (!scope.offered[m] || !view)
            continue;
        auto issues = edit::InspectMesh(view->View(model, m));
        auto& ids = issues.*field;
        if (ids.empty())
            continue;
        std::sort(ids.begin(), ids.end());
        picks.Of(m).At(level).SetAll(ids);
        picks.primaryMesh = m;
        picks.primaryElement = ids.back();
        count += static_cast<int>(ids.size());
    }
    if (count)
        session->SetSelectionAsStep([&] {
            session->SetLevel(level);
            session->ElementPicksToChange() = std::move(picks);
        });
    return count;
}

void ElementOverlay::Path(bool partialLoop) {
    auto* session = ctx_.app.Edit().Session();
    if (!session || session->Level() == edit::MeshLevel::Mesh || session->Level() == edit::MeshLevel::Border)
        return;
    if (SettleForSelection(*session, [this, partialLoop] { Path(partialLoop); }))
        return;
    if (PathArmed(partialLoop)) {
        PutDownTool();
        return;
    }
    const auto level = session->Level();
    const auto& model = session->Document().models[session->ModelIndex()];
    const auto selected = edit::SelectedMeshes(Scope(*session), level);
    const u32 m = selected.size() == 1 ? selected.front() : wem::kInvalidIndex;
    const auto* view = m != wem::kInvalidIndex ? Views(*session).Of(m) : nullptr;
    // Two elements already selected are the two ends.
    if (view) {
        edit::ElementSelection joined = *session->ElementPicks().Find(m);
        const std::vector<u32> ends = joined.At(level).Items();
        if (edit::SelectPath(joined, level, view->View(model, m), view->points, partialLoop, Barred(*session, m)) &&
            joined.At(level).Items() != ends) {
            session->ElementPicksToChange().Of(m) = std::move(joined);
            refusal_ = nullptr;
            return;
        }
    }
    if (clickMode_ == ClickMode::Path)
        clickMode_ = ClickMode::None; // the other of the two is in hand
    ArmClickMode(ClickMode::Path);
    pathLoop_ = partialLoop;
    pathHover_ = {};
    pathAhead_.clear();
    pathRefused_ = false;
    // One already selected is where it starts.
    if (view) {
        const std::vector<u32>& items = session->ElementPicks().Find(m)->At(level).Items();
        const auto elementOf = [&](u32 e) {
            return level == edit::MeshLevel::Vertex ? view->points.pointOfVertex(e) : e;
        };
        const u32 first = elementOf(items.front());
        if (std::all_of(items.begin(), items.end(), [&](u32 e) { return elementOf(e) == first; })) {
            clickMesh_ = m;
            clickElement_ = first;
        }
    }
}

const char* ElementOverlay::PathStepKey() const {
    if (clickMode_ != ClickMode::Path)
        return nullptr;
    return clickElement_ == ~0u ? "edit.mesh.step.path.from" : "edit.mesh.step.path.to";
}

void ElementOverlay::CollapsePair(bool last) {
    auto* session = ctx_.app.Edit().Session();
    if (!session || session->HasLive())
        return;
    const auto selected = edit::SelectedMeshes(Scope(*session), edit::MeshLevel::Vertex);
    refusal_ = "edit.mesh.pair.invalid";
    if (selected.size() != 1)
        return;
    const u32 m = selected.front();
    const auto* view = Views(*session).Of(m);
    const auto& picks = session->ElementPicks();
    const auto& vertices = picks.Find(m)->vertices;
    if (!view || picks.primaryMesh != m || !vertices.Contains(picks.primaryElement))
        return;
    const auto& points = view->points;
    const u32 active = points.pointOfVertex(picks.primaryElement);
    u32 other = ~0u;
    for (u32 v : vertices.Items()) {
        const u32 point = points.pointOfVertex(v);
        if (point != active) {
            if (other != ~0u && point != other)
                return;
            other = point;
        }
    }
    if (other != ~0u)
        Show(edit::RunTargetWeld(Scope(*session), edit::MeshLevel::Vertex, m, last ? other : active,
                                 last ? active : other));
}

void ElementOverlay::Convert(edit::MeshLevel to, bool enclosed) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Level() == edit::MeshLevel::Mesh || to == edit::MeshLevel::Mesh)
        return;
    if (SettleForSelection(*session, [this, to, enclosed] { Convert(to, enclosed); }))
        return;
    const edit::MeshLevel from = session->Level();
    edit::ElementViews& views = Views(*session);
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::ElementSelections& picks = session->ElementPicksToChange();
    for (u32 m = 0; m < views.views.size() && m < offered_.size(); ++m) {
        const edit::PreparedMesh* view = views.views[m].get();
        if (!view || !offered_[m])
            continue;
        edit::ConvertElementSelection(picks.Of(m), from, to, enclosed, view->View(model, m), view->points);
    }
    // 3ds Max's rule: the level follows the selection it made.
    session->SetLevel(to);
}

bool ElementOverlay::FrameSelection() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Level() == edit::MeshLevel::Mesh)
        return false;
    const edit::MeshLevel level = session->Level();
    std::vector<std::vector<u32>> selected(Views(*session).views.size());
    for (u32 m = 0; m < selected.size(); ++m)
        if (const edit::ElementSelection* picks = session->ElementPicks().Find(m))
            selected[m] = picks->At(level).Items();
    return FrameElements(*session, level, selected);
}

bool ElementOverlay::FrameElements(edit::EditSession& session, edit::MeshLevel level,
                                   const std::vector<std::vector<u32>>& selected) {
    ViewerApp& app = ctx_.app;
    const model::Actor* actor = app.Playback().FocusActor();
    if (!actor || level == edit::MeshLevel::Mesh)
        return false;
    const edit::ElementViews& views = Views(session);
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = -lo;
    bool any = false;
    const auto take = [&](const Vector3f& p) {
        const Vector3f r = ::whiteout::transform_point(p, toRender);
        lo = Vector3f{std::min(lo.x, r.x), std::min(lo.y, r.y), std::min(lo.z, r.z)};
        hi = Vector3f{std::max(hi.x, r.x), std::max(hi.y, r.y), std::max(hi.z, r.z)};
        any = true;
    };
    for (u32 m = 0; m < views.views.size() && m < selected.size(); ++m) {
        const edit::PreparedMesh* view = views.views[m].get();
        if (!view)
            continue;
        const edit::ElementCast& c = view->cast;
        if (level == edit::MeshLevel::Polygon) {
            // One pass over the triangles, not one per face: a whole island
            // is an ordinary selection here.
            std::vector<u8> chosen;
            for (const u32 e : selected[m]) {
                if (e >= chosen.size())
                    chosen.resize(static_cast<usize>(e) + 1, 0);
                chosen[e] = 1;
            }
            for (usize t = 0; t < c.triangleFace.size(); ++t)
                if (c.triangleFace[t] < chosen.size() && chosen[c.triangleFace[t]] != 0)
                    for (u32 k = 0; k < 3; ++k)
                        take(c.positions[c.triangleVertex[t * 3 + k]]);
            continue;
        }
        for (const u32 e : selected[m]) {
            if (level == edit::MeshLevel::Vertex) {
                if (e < c.positions.size())
                    take(c.positions[e]);
            } else if (e * 2 + 1 < c.edgeVertex.size()) {
                for (u32 k = 0; k < 2; ++k)
                    if (c.edgeVertex[e * 2 + k] < c.positions.size())
                        take(c.positions[c.edgeVertex[e * 2 + k]]);
            }
        }
    }
    if (!any)
        return false;
    ui::FrameWorldBounds(app, lo, hi);
    return true;
}

void ElementOverlay::SelectLoopForShot() {
    shotLoop_ = true;
    prepareNow_ = true;
}

// A click as the user's gesture makes it. At the Border level, on the border
// edge the pick finds whose loop is biggest, over the middle of the viewport
// (any offered mesh). Else, nearest the viewport's middle, on the biggest
// offered mesh's surface: the longest
// double-click loop through the hit face's edges (a file's triangles stop a
// loop within three edges), grown four rings (Ctrl+PgUp) so it can be seen at
// the model's scale; the Vertex and Polygon levels take that patch through
// Convert's touching rule.
void ElementOverlay::MakeShotLoop(edit::EditSession& session) {
    namespace geom = ::whiteout::models::wem::geom;
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<edit::PickTarget> targets = Targets(session);
    if (targets.empty())
        return;
    shotLoop_ = false;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const edit::MeshLevel level = session.Level();
    if (level == edit::MeshLevel::Border) {
        u32 mesh = wem::kInvalidIndex;
        std::vector<u32> loop;
        for (i32 gy = -30; gy <= 30; ++gy)
            for (i32 gx = -30; gx <= 30; ++gx) {
                const f32 x = 0.5f + 0.01f * static_cast<f32>(gx), y = 0.5f + 0.01f * static_cast<f32>(gy);
                const edit::ElementPick at = edit::PickEdge(
                    targets, PickViewAt(ImVec2(vp->Pos.x + vp->Size.x * x, vp->Pos.y + vp->Size.y * y)), true);
                if (!at.Hit())
                    continue;
                const edit::PreparedMesh& view = *views.views[at.mesh];
                std::vector<u32> of = edit::ElementsOfPick(edit::MeshLevel::Border, at.element,
                                                           view.View(model, at.mesh), view.points);
                if (of.size() > loop.size()) {
                    loop = std::move(of);
                    mesh = at.mesh;
                }
            }
        if (mesh != wem::kInvalidIndex)
            session.ElementPicksToChange().Of(mesh).borders.SetAll(loop);
        return;
    }
    // The biggest offered mesh, and the click nearest the viewport's middle
    // that lands on it.
    u32 biggest = wem::kInvalidIndex;
    usize most = 0;
    for (const edit::PickTarget& t : targets)
        if (t.cast->triangleFace.size() > most) {
            most = t.cast->triangleFace.size();
            biggest = t.mesh;
        }
    edit::ElementPick hit;
    f32 nearest = std::numeric_limits<f32>::max();
    for (i32 gy = -10; gy <= 10; ++gy)
        for (i32 gx = -10; gx <= 10; ++gx) {
            const f32 x = 0.5f + 0.04f * static_cast<f32>(gx), y = 0.5f + 0.04f * static_cast<f32>(gy);
            const f32 d = std::hypot(x - 0.5f, y - 0.5f);
            if (d >= nearest)
                continue;
            const edit::ElementPick at = edit::PickPolygon(
                targets, PickViewAt(ImVec2(vp->Pos.x + vp->Size.x * x, vp->Pos.y + vp->Size.y * y)));
            if (at.Hit() && at.mesh == biggest) {
                hit = at;
                nearest = d;
            }
        }
    if (!hit.Hit())
        return;
    const edit::PreparedMesh& view = *views.views[hit.mesh];
    const wem::Mesh& mesh = view.View(model, hit.mesh);
    const geom::Topology& topology = mesh.topology();
    edit::ElementSelection& picks = session.ElementPicksToChange().Of(hit.mesh);
    std::vector<u32> loop;
    for (const geom::HalfedgeId h : topology.fh(geom::FaceId(hit.element))) {
        std::vector<u32> through = edit::ElementsOfDoubleClick(edit::MeshLevel::Edge,
                                                               geom::Topology::edge(h).value(), mesh, view.points);
        if (through.size() > loop.size())
            loop = std::move(through);
    }
    picks.edges.SetAll(loop);
    for (u32 ring = 0; ring < 4; ++ring)
        edit::RunElementCommand(picks, edit::MeshLevel::Edge, edit::ElementCommand::Grow, mesh, view.points);
    if (level != edit::MeshLevel::Edge)
        edit::ConvertElementSelection(picks, edit::MeshLevel::Edge, level, false, mesh, view.points);
}

// ---- The tools (EDIT_MODE_MODELLING_DESIGN.md §5.3-§5.6) -----------------------

edit::ElementScope ElementOverlay::Scope(edit::EditSession& session) {
    if (shownFor_ != maskSerial_) {
        shownPoints_.assign(masks_.size(), {});
        for (u32 m = 0; m < masks_.size(); ++m)
            if (!masks_[m].faces.empty())
                shownPoints_[m] = masks_[m].cast.visiblePoints;
        shownFor_ = maskSerial_;
    }
    return {session, Views(session), offered_, PoseOrRest(), shownPoints_};
}

edit::ElementScope ElementOverlay::PlacedScope(edit::EditSession& session, edit::ToolId tool) {
    return session.Level() == edit::MeshLevel::Mesh || Symmetric(tool) ? MeshLevelScope(session) : Scope(session);
}

std::string ElementOverlay::Refusal() const {
    if (!refusal_)
        return {};
    return refusal_ == said_.c_str() ? said_ : hotkeys::Expand(i18n::tr(refusal_));
}

bool ElementOverlay::Show(const edit::ToolRefusal& refusal) {
    refusal_ = edit::RefusalKey(refusal);
    if (!refusal_ && refusal.kept > 0 && refusal.keptKey) {
        char line[384];
        i18n::Format(line, sizeof(line), "edit.mesh.kept", static_cast<int>(refusal.kept),
                     i18n::tr(refusal.keptKey));
        said_ = line;
        refusal_ = said_.c_str();
    } else if (!refusal_ && refusal.unchanged) {
        refusal_ = "edit.mesh.unchanged";
    }
    if (refusal_)
        std::printf("[viewer] Mesh: %s\n", i18n::Unshape(Refusal()).c_str());
    return refusal.Refused();
}

/// How far @p p is from the segment @p a to @p b, in pixels.
static f32 PointToSegment(const ImVec2& p, const ImVec2& a, const ImVec2& b) {
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = dx * dx + dy * dy;
    f32 t = length > 1e-12f ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    return std::hypot(p.x - (a.x + dx * t), p.y - (a.y + dy * t));
}

bool ElementOverlay::HingeUnderPointer(edit::EditSession& session, edit::MeshLevel level, const Matrix44f& toRender,
                                       f32 x, f32 y, u32* mesh, u32* element) {
    const ImVec2 at(x, y);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    f32 nearest = std::numeric_limits<f32>::max();
    *mesh = wem::kInvalidIndex;
    *element = wem::kInvalidIndex;
    const auto onScreen = [&](const Vector3f& p, ImVec2* px) {
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(p, toRender), px);
    };
    for (const u32 m : edit::SelectedMeshes(Scope(session), level)) {
        const edit::PreparedMesh* view = Views(session).Of(m);
        const edit::ElementSelection* picks = session.ElementPicks().Find(m);
        if (!view || !picks)
            continue;
        const wem::Mesh& viewed = view->View(model, m);
        if (!viewed.hasConnectivity())
            continue;
        const wem::geom::Topology& topology = viewed.topology();
        const std::span<const Vector3f> pos = view->cast.positions;
        if (level == edit::MeshLevel::Polygon) {
            // The selection's boundary: an edge of a selected face whose other
            // side is not selected, a hole included.
            std::vector<u8> chosen(topology.faceCount(), 0);
            for (const u32 f : picks->polygons.Items())
                if (f < chosen.size())
                    chosen[f] = 1;
            for (const u32 f : picks->polygons.Items()) {
                if (f >= chosen.size() || topology.isDeleted(wem::geom::FaceId(f)))
                    continue;
                for (const wem::geom::HalfedgeId h : topology.fh(wem::geom::FaceId(f))) {
                    const wem::geom::FaceId across = topology.face(wem::geom::Topology::opposite(h));
                    if (across.valid() && across.value() < chosen.size() && chosen[across.value()] != 0)
                        continue;
                    const u32 a = topology.from(h).value();
                    const u32 b = topology.to(h).value();
                    ImVec2 pa;
                    ImVec2 pb;
                    if (a >= pos.size() || b >= pos.size() || !onScreen(pos[a], &pa) || !onScreen(pos[b], &pb))
                        continue;
                    const f32 d = PointToSegment(at, pa, pb);
                    if (d < nearest) {
                        nearest = d;
                        *mesh = m;
                        *element = wem::geom::Topology::edge(h).value();
                    }
                }
            }
            continue;
        }
        for (const u32 e : picks->At(level).Items()) {
            if (e >= topology.edgeCount() || topology.isDeleted(wem::geom::EdgeId(e)))
                continue;
            const wem::geom::HalfedgeId h = wem::geom::Topology::halfedge(wem::geom::EdgeId(e), 0);
            for (const u32 v : {topology.from(h).value(), topology.to(h).value()}) {
                ImVec2 px;
                if (v >= pos.size() || !onScreen(pos[v], &px))
                    continue;
                const f32 d = std::hypot(px.x - at.x, px.y - at.y);
                if (d < nearest) {
                    nearest = d;
                    *mesh = m;
                    *element = v;
                }
            }
        }
    }
    return *mesh != wem::kInvalidIndex;
}

bool ElementOverlay::RunTransform(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return false;
    const edit::MeshLevel level = session.Level();
    const edit::TransformOptions& opts = session.Gizmo();
    const edit::ElementTools& tools = session.ElementToolState();
    const bool local = opts.space == edit::TransformSpace::Local;
    // Mid-drag the gizmo is drawn where the drag has taken the selection; its
    // grab and its delta are the widget's own, from `began`.
    const edit::ElementSnap& snap = session.State<edit::ElementSnap>();
    if (!moving_ && PlacingPivot()) {
        RunPivotPick(dl, session, blocked);
        return true;
    }
    edit::SelectionFrame frame = moving_ ? dragFrame_ : edit::FrameOfSelection(Scope(session), level, local);
    if (!frame.any)
        return false;
    // The levels' alone, whose panel shows it.
    if (!moving_ && level != edit::MeshLevel::Mesh)
        frame.origin = edit::PivotPoint(Scope(session), level, frame, session.State<edit::TransformPivot>());
    // Parent: the bone the selection hangs from, or the world's axes when
    // nothing binds it.
    if (!moving_ && opts.space == edit::TransformSpace::Parent)
        edit::AlignToBone(Scope(session), level, frame);
    typeInReady_ = !moving_;
    typeInCentre_ = frame.origin;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    auto& soft = session.State<edit::SoftSelection>();
    if (!moving_ && soft.distance == edit::SoftDistance::View)
        soft.sight = ::whiteout::transform_normal(camera_.forward, Matrix44f::inverse(toRender));
    if (!moving_ && opts.space == edit::TransformSpace::View) {
        // In the document's space like the rest of the frame, so a drag keeps
        // the axes it began on.
        tools::GizmoFrame view;
        tools::AlignToView(view, camera_);
        const Matrix44f toDocument = Matrix44f::inverse(toRender);
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = ::whiteout::transform_normal(view.axis[a], toDocument);
    }
    if (moving_) {
        frame.origin = ::whiteout::transform_point(frame.origin, dragDelta_);
        for (Vector3f& axis : frame.axis)
            axis = ::whiteout::transform_normal(axis, dragDelta_);
    }
    tools::GizmoFrame g;
    g.origin = ::whiteout::transform_point(frame.origin, toRender);
    for (i32 a = 0; a < 3; ++a) {
        const Vector3f axis = ::whiteout::transform_normal(frame.axis[a], toRender);
        g.axis[a] = axis.length() > 1e-12f ? axis.normalized() : g.axis[a];
    }
    // Ctrl inverts the grid snap for the drag, as everywhere else.
    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Elements;
    options.mode = opts.tool == edit::TransformTool::Rotate  ? tools::GizmoMode::Rotate
                   : opts.tool == edit::TransformTool::Scale ? tools::GizmoMode::Scale
                                                             : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * 3.14159265358979f / 180.0f;
    if (opts.snapScale != invert)
        options.scaleSnap = std::max(opts.scaleStepPct, 0.1f) / 100.0f;
    // A drag cancelled under a held button stays cancelled until the button
    // is let go: the gizmo would otherwise start it again from the same press,
    // the whole way out (XFM-2).
    if (cancelHeld_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        cancelHeld_ = false;
    options.inputEnabled = (!blocked || moving_) && !cancelHeld_;
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, g, options);

    if (result.began && !moving_) {
        // Snap's primary: the last point clicked at the Vertex level, else the
        // selection's vertex nearest the pointer (§5.3).
        const edit::ElementSelections& picks = session.ElementPicks();
        u32 primaryMesh = picks.primaryMesh;
        u32 primaryVertex = level == edit::MeshLevel::Vertex ? picks.primaryElement : wem::kInvalidIndex;
        if (primaryVertex == wem::kInvalidIndex) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            f32 nearest = std::numeric_limits<f32>::max();
            for (const u32 m : edit::SelectedMeshes(Scope(session), level)) {
                const edit::PreparedMesh& view = *Views(session).Of(m);
                edit::ElementSelection copy = *picks.Find(m);
                if (level != edit::MeshLevel::Vertex)
                    edit::ConvertElementSelection(copy, level, edit::MeshLevel::Vertex, false,
                                                  view.View(session.Document().models[session.ModelIndex()], m),
                                                  view.points);
                for (const u32 v : copy.vertices.Items()) {
                    ImVec2 px;
                    if (v >= view.cast.positions.size() ||
                        !tools::WorldToScreen(camera_, ::whiteout::transform_point(view.cast.positions[v], toRender), &px))
                        continue;
                    const f32 d = std::hypot(px.x - mouse.x, px.y - mouse.y);
                    if (d < nearest) {
                        nearest = d;
                        primaryMesh = m;
                        primaryVertex = v;
                    }
                }
            }
        }
        // Shift held as the drag begins is a Shift-transform (§5.3), 3ds Max's
        // Shift+Clone: the selection is cloned out of its base and THIS drag
        // works the clone -- Move extrudes it, Rotate hinges it, Scale insets
        // it -- and the release journals it. No caddy: the gesture is a move
        // whose plan is the tool's, so everything below this line is the
        // move's own, with the hinge and the inset fed an amount off the
        // gizmo rather than a transform. Shift is read here and never again
        // (rule 1). A refusal -- another level, an interior edge in an Edge
        // selection, nothing to hinge on -- falls through to the transform the
        // drag would have been, and its sentence is put back after the move's
        // own `Show` clears it, so the panel says why the hand got a move
        // (rule 4). Until 2026-09-24 this opened the caddy's Extrude and drove
        // its amount off the press, which stopped for an Apply.
        bool cloned = false;
        const char* refused = nullptr;
        hingeSign_ = 1.0f;
        if (ImGui::GetIO().KeyShift &&
            (level == edit::MeshLevel::Polygon || level == edit::MeshLevel::Border ||
             level == edit::MeshLevel::Edge)) {
            bool tried = true;
            edit::ToolRefusal refusal;
            switch (opts.tool) {
            case edit::TransformTool::Move:
                refusal = edit::BeginExtrudeDrag(Scope(session), level, drag_, primaryMesh, primaryVertex);
                break;
            case edit::TransformTool::Rotate: {
                // At the Edge and Border levels the hinge is the selected
                // edges' vertex nearest the pointer, and the ring's axis is its
                // axis outright (rules 11, 12).
                const Vector3f ring =
                    ::whiteout::transform_normal(result.rotationAxis, Matrix44f::inverse(toRender));
                u32 hingeMesh = wem::kInvalidIndex;
                u32 hinge = wem::kInvalidIndex;
                if (!HingeUnderPointer(session, level, toRender, ImGui::GetIO().MousePos.x,
                                       ImGui::GetIO().MousePos.y, &hingeMesh, &hinge))
                    refusal = {.model = wem::geom::ModelRefusal::HingeNotOnBoundary};
                else if (level == edit::MeshLevel::Polygon &&
                         edit::SelectedMeshes(Scope(session), level).size() != 1)
                    refusal = {.model = wem::geom::ModelRefusal::DifferentMeshes};
                else if (level == edit::MeshLevel::Polygon) {
                    // A polygon's hinge waits for the ring to turn: the edge is
                    // the one the turn takes into the surface (rule 11), so
                    // which way the hand turns says it. The edge nearest the
                    // pointer stands in where no way does.
                    drag_ = {};
                    drag_.kind = edit::DragKind::Hinge;
                    hingeWaiting_ = true;
                    hingeNearest_[0] = hingeMesh;
                    hingeNearest_[1] = hinge;
                    hingePrimary_[0] = primaryMesh;
                    hingePrimary_[1] = primaryVertex;
                } else
                    refusal = edit::BeginHingeDrag(Scope(session), level, drag_, hingeMesh, hinge, ring,
                                                   primaryMesh, primaryVertex);
                break;
            }
            case edit::TransformTool::Scale:
                // Edge and Border have no inset: the plain scale, and nothing
                // said (rule 13).
                if (level != edit::MeshLevel::Polygon) {
                    tried = false;
                    break;
                }
                refusal = edit::BeginInsetDrag(Scope(session), level, drag_, primaryMesh, primaryVertex);
                break;
            }
            if (tried) {
                cloned = !Show(refusal);
                refused = refusal_;
            }
        }
        if (!cloned) {
            if (Show(edit::BeginMove(Scope(session), level, drag_, primaryMesh, primaryVertex))) {
                tools::ResetGizmo(tools::GizmoOwner::Elements);
                return true;
            }
            refusal_ = refused;
        }
        moving_ = true;
        gizmoDrag_ = true;
        dragFrame_ = frame;
        dragDelta_ = Matrix44f::identity();
        docToRender_ = toRender;
        renderToDoc_ = Matrix44f::inverse(toRender);
    }
    if (moving_ && hingeWaiting_ && (result.changed || result.began) &&
        std::abs(result.rotationAngle) >= kHingeDecides) {
        // The ring has turned far enough to say which way: the clone hinges on
        // the boundary edge this turn takes deepest into the surface, so the
        // rest of it swings out the way the ring goes, and the angle runs
        // positive -- out -- that way.
        hingeWaiting_ = false;
        const Matrix44f turn = docToRender_ * result.delta * renderToDoc_;
        const Vector3f ring =
            ::whiteout::transform_normal(result.rotationAxis, renderToDoc_);
        u32 hingeMesh = hingeNearest_[0];
        u32 hinge = hingeNearest_[1];
        const bool byTurn = edit::HingeByTurn(Scope(session), turn, &hingeMesh, &hinge);
        const edit::ToolRefusal refusal =
            edit::BeginHingeDrag(Scope(session), edit::MeshLevel::Polygon, drag_, hingeMesh, hinge, ring,
                                 hingePrimary_[0], hingePrimary_[1]);
        if (Show(refusal)) {
            // Rule 4, late: the drag is the rotation it would have been.
            const char* refused = refusal_;
            if (Show(edit::BeginMove(Scope(session), level, drag_, hingePrimary_[0], hingePrimary_[1]))) {
                tools::ResetGizmo(tools::GizmoOwner::Elements);
                moving_ = false;
                gizmoDrag_ = false;
                return true;
            }
            refusal_ = refused;
        } else if (byTurn) {
            hingeSign_ = result.rotationAngle < 0.0f ? -1.0f : 1.0f;
        } else {
            // The ring turns about the normal: rule 12's sign, off the edge.
            const edit::LiveGesture* open = session.Live();
            if (open && !open->plans.empty() && open->plans.front().hinge)
                hingeSign_ = ring.dot(open->plans.front().hinge->axis) < 0.0f ? -1.0f : 1.0f;
        }
    }
    bool resized = false;
    if (moving_ && soft.on && drag_.field && !blocked) {
        // The wheel is the reach's for as long as the drag is.
        wantsScroll_ = true;
        if (const f32 wheel = ImGui::GetIO().MouseWheel; wheel != 0)
            StepSoft(static_cast<i32>(std::copysign(std::max(1.0f, std::round(std::abs(wheel))), wheel)));
    }
    if (moving_ && moveStale_) {
        if (drag_.field)
            edit::ResizeInfluence(Scope(session), drag_, dragFrame_.origin);
        resized = true;
    }
    moveStale_ = false;
    if (moving_ && hingeWaiting_) {
        // Nothing to swing yet.
    } else if (moving_ && (result.changed || result.began) && drag_.kind == edit::DragKind::Hinge) {
        // The ring's angle IS the hinge's, in the caddy's degrees and signed as
        // the choice above says. The gizmo stays put: the pivot is the hinge,
        // not the frame the gizmo stands on.
        edit::SetLiveAmount(session, result.rotationAngle * (180.0f / 3.14159265358979f) * hingeSign_);
        livePending_ = !LiveWrite(session);
    } else if (moving_ && (result.changed || result.began) && drag_.kind == edit::DragKind::Inset) {
        // The factor farthest from 1 over the three axes, against the
        // selection's reach at the press: a drag to half insets half-way in,
        // whatever the model's units (§5.3).
        f32 factor = 1.0f;
        for (const f32 k : {result.scale.x, result.scale.y, result.scale.z})
            if (std::abs(k - 1.0f) > std::abs(factor - 1.0f))
                factor = k;
        edit::SetLiveAmount(session, (1.0f - factor) * dragFrame_.radius);
        livePending_ = !LiveWrite(session);
    } else if (moving_ && (result.changed || result.began || resized)) {
        Matrix44f delta = result.changed || result.began ? docToRender_ * result.delta * renderToDoc_ : dragDelta_;
        std::optional<Vector3f> snapTo;
        if (snap.on && opts.tool == edit::TransformTool::Move) {
            // The points being moved are not their own target.
            std::vector<std::vector<u32>> moving(offered_.size());
            for (const edit::MoveDrag::Part& part : drag_.parts)
                if (part.mesh < moving.size())
                    moving[part.mesh] = part.vertices;
            for (std::vector<u32>& list : moving)
                std::sort(list.begin(), list.end());
            Vector3f at{0, 0, 0};
            const std::vector<edit::PickTarget> targets = Targets(session);
            if (edit::PickFeature(targets, PickViewAt(ImGui::GetIO().MousePos), moving, snap.to, at)) {
                ImVec2 px;
                if (tools::WorldToScreen(camera_, ::whiteout::transform_point(at, docToRender_), &px))
                    dl->AddCircle(px, 6.f * ImGuiDpiScale(), Marquee(), 0, 2.f);
                snapTo = at;
                delta = Matrix44f::translation(at - drag_.primarySeen);
            }
        }
        edit::MoveTo(session, drag_, delta, snapTo, tools.recomputeNormals);
        dragDelta_ = delta;
        livePending_ = !LiveWrite(session);
    }
    // The gizmo reports the release. A drag whose grab stopped existing first
    // -- an origin that went behind the eye -- never will, and a move left open
    // with nothing holding it is a view that no longer answers the mouse: end it
    // on the button instead. Only a drag the gizmo started, so the shot
    // harness's move stays open for its picture.
    const bool lostGrab = moving_ && gizmoDrag_ && !result.ended && !result.dragging &&
                          !ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (moving_ && (result.ended || lostGrab)) {
        const bool weld = snap.Welds() && drag_.snapped;
        refusal_ = nullptr;
        Show(edit::EndMove(Scope(session), drag_, weld));
        moving_ = false;
        gizmoDrag_ = false;
        hingeWaiting_ = false;
    }
    return result.hovered || result.dragging || moving_;
}

void ElementOverlay::TypeIn(const Matrix44f& delta) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !typeInReady_ || moving_)
        return;
    // No live write: the commit moves the topology counter, and the rebuild
    // that follows draws what was written.
    edit::MoveDrag drag;
    if (Show(edit::BeginMove(Scope(*session), session->Level(), drag, session->ElementPicks().primaryMesh,
                             wem::kInvalidIndex)))
        return;
    edit::MoveTo(*session, drag, delta, std::nullopt, session->ElementToolState().recomputeNormals);
    Show(edit::EndMove(Scope(*session), drag, false));
}

bool ElementOverlay::MapsStand(edit::EditSession& session, u32 mesh) const {
    // By the document, not the view: it follows on the next frame.
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    const edit::PreparedMesh* view = views ? views->Of(mesh) : nullptr;
    if (!view || mesh >= model.meshes.size())
        return false;
    const wem::Mesh* prepared = view->PreparedOf(model.meshes[mesh]);
    return ctx_.app.Documents().ActiveState().drawn->Reads(mesh, prepared ? *prepared : model.meshes[mesh]);
}

bool ElementOverlay::LiveWrite(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const model::Actor* actor = app.Playback().FocusActor();
    const DocumentState& state = app.Documents().ActiveState();
    if (!actor || !state.drawn->Live(edit::LiveKind::Geometry))
        return false;
    bool landed = true;
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto write = [&](u32 mesh) {
        // Only onto an actor whose elements are the mesh's: until a reshaped
        // one's redraw lands nothing is written (§6.1).
        landed = mesh < views.drawn.size() && !views.drawn[mesh].empty() &&
                 state.drawn->WriteMesh(app.Service(), actor->handle, mesh, model.meshes[mesh]) && landed;
    };
    // A move writes the meshes its drag holds. An AMOUNT writes the ones the
    // gesture captured: `SetLiveAmount` places their vertices from the plan's
    // own bases and moves nothing but the positions counter, so without this
    // an extrude, an inset and a chamfer were on screen only as the shape the
    // actor happened to be REBUILT at -- the amount the tool opened on. The
    // preview then arrived in one jump, on Apply, which is the one moment a
    // preview is of no use at all.
    if (moving_) {
        for (const edit::MoveDrag::Part& part : drag_.parts)
            write(part.mesh);
    } else if (const edit::LiveGesture* open = session.Live()) {
        for (const edit::MeshGeometryEdit::Change& change : open->captured)
            write(change.mesh);
    }
    return landed;
}

void ElementOverlay::RunPathMode(edit::EditSession& session, bool blocked) {
    const edit::MeshLevel level = session.Level();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto elementsOf = [&](u32 mesh, u32 element) {
        const edit::PreparedMesh* view = mesh != wem::kInvalidIndex ? Views(session).Of(mesh) : nullptr;
        return view ? edit::ElementsOfPick(level, element, view->View(model, mesh), view->points)
                    : std::vector<u32>{};
    };
    // The start is a selected element: deselected, or taken away by an Undo, it
    // is none any more.
    if (clickElement_ != ~0u) {
        const edit::ElementSelection* picks = session.ElementPicks().Find(clickMesh_);
        const std::vector<u32> start = elementsOf(clickMesh_, clickElement_);
        if (!picks || start.empty() || !std::all_of(start.begin(), start.end(), [&](u32 e) {
                return picks->At(level).Contains(e);
            }))
            clickElement_ = ~0u;
    }
    const bool started = clickElement_ != ~0u;
    if (RightClicked(blocked) || (!blocked && hotkeys::Pressed(hotkeys::Hotkey::Apply))) {
        clickMode_ = ClickMode::None;
        clickElement_ = ~0u;
        pathHover_ = {};
        pathRefused_ = false;
        return;
    }
    const edit::PickView at = PickViewAt(ImGui::GetIO().MousePos);
    pathHover_ = blocked                            ? edit::ElementPick{}
                 : level == edit::MeshLevel::Vertex ? edit::PickVertex(Targets(session), at)
                 : level == edit::MeshLevel::Edge   ? edit::PickEdge(Targets(session), at, false)
                                                    : edit::PickPolygon(Targets(session), at);
    const std::array<u32, 5> key{session.Generation(), pathHover_.mesh, pathHover_.element, clickMesh_,
                                 clickElement_};
    if (key != previewKey_) {
        previewKey_ = key;
        pathAhead_ = elementsOf(pathHover_.mesh, pathHover_.element);
        pathRefused_ = false;
        const bool same = pathHover_.mesh == clickMesh_ && pathHover_.element == clickElement_;
        if (started && !pathAhead_.empty() && !same) {
            std::vector<u32> way;
            if (pathHover_.mesh == clickMesh_)
                way = PathTo(session, clickMesh_, elementsOf(clickMesh_, clickElement_), pathAhead_.front(), pathLoop_);
            pathRefused_ = way.empty();
            if (!pathRefused_)
                pathAhead_ = std::move(way);
        }
    }
    if (blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || !pathHover_.Hit() || pathRefused_)
        return;
    // The first click selects as any click does, a modifier keeping what was
    // there; the ones after it go on.
    if (!started) {
        SelectPick(session, pathHover_, level, ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl);
    } else {
        edit::ElementSelections& picks = session.ElementPicksToChange();
        edit::CombineElements(picks.Of(pathHover_.mesh), level, edit::SelectCombine::Add, pathAhead_);
        picks.primaryMesh = pathHover_.mesh;
        picks.primaryElement = elementsOf(pathHover_.mesh, pathHover_.element).front();
    }
    clickMesh_ = pathHover_.mesh;
    clickElement_ = pathHover_.element;
}

void ElementOverlay::RunClickMode(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    if (clickMode_ == ClickMode::Path) {
        RunPathMode(session, blocked);
        return;
    }
    if (clickMode_ == ClickMode::CreatePolygon) {
        RunPolygonMode(dl, session, blocked);
        return;
    }
    const edit::MeshLevel level = session.Level();
    const ImVec2 at = ImGui::GetIO().MousePos;
    const bool weld = clickMode_ == ClickMode::TargetWeld;
    const bool right = RightClicked(blocked);
    if (weld && clickElement_ != ~0u) {
        const auto* source = Views(session).Of(clickMesh_);
        if (!source || (level == edit::MeshLevel::Vertex ? clickElement_ >= source->points.pointCount
                                                          : clickElement_ >= source->cast.edgeBorder.size()) ||
            (!blocked && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
            clickElement_ = ~0u;
            weldPressed_ = false;
            refusal_ = nullptr;
            return;
        }
    }
    if (right || ((weld || SwiftArmed() || clickMode_ == ClickMode::Turn) && !blocked &&
                  hotkeys::Pressed(hotkeys::Hotkey::Apply))) {
        clickMode_ = ClickMode::None;
        clickElement_ = ~0u;
        weldPressed_ = paintingTurns_ = false;
        refusal_ = nullptr;
        return;
    }
    const auto projectPoint = [&](Vector3f p, ImVec2& px) {
        const model::Actor* actor = ctx_.app.Playback().FocusActor();
        if (!actor)
            return false;
        const auto matrix = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                   session.Document().space);
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(p, matrix), &px);
    };
    const auto& model = session.Document().models[session.ModelIndex()];
    const auto previewChanged = [&] {
        const std::array<u32, 5> key{session.Generation(), hovered_.mesh, hovered_.element,
                                     clickMesh_, clickElement_};
        if (key == previewKey_)
            return false;
        previewKey_ = key;
        previewResult_ = {};
        return true;
    };
    if (clickMode_ == ClickMode::Turn) {
        // One click on a diagonal turns it (§3.4).
        const std::vector<edit::PickTarget> targets = Targets(session);
        hovered_ = blocked ? edit::ElementPick{} : edit::PickDiagonal(targets, PickViewAt(at));
        if (blocked || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
            paintingTurns_ = false;
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            turnedFaces_.clear();
            paintingTurns_ = true;
        }
        refusal_ = nullptr;
        if (!hovered_.Hit())
            return;
        // A normal click can use the face fallback. A stroke must cross the diagonal itself.
        if (paintingTurns_ && !ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            hovered_.pixels > edit::kPickEdgePixels * ImGuiDpiScale())
            return;
        const auto* view = Views(session).Of(hovered_.mesh);
        const auto& cast = view->cast;
        const u32 d = hovered_.element, face = cast.diagonalFace[d];
        const auto id = std::make_pair(hovered_.mesh, face);
        if (paintingTurns_ &&
            std::find(turnedFaces_.begin(), turnedFaces_.end(), id) != turnedFaces_.end())
            return;
        if (previewChanged()) {
            namespace geom = wem::geom;
            const u32 a = cast.diagonalVertex[2 * d], b = cast.diagonalVertex[2 * d + 1];
            auto trial = view->View(model, hovered_.mesh);
            previewResult_.model =
                geom::PlanTurn(trial, geom::FaceId(face), geom::VertexId(a), geom::VertexId(b))
                    .refusal;
            // Opposite corners of the two triangles sharing this diagonal.
            turnEnds_[0] = turnEnds_[1] = ~0u;
            for (usize t = 0; t < cast.triangleFace.size(); ++t) {
                if (cast.triangleFace[t] != face)
                    continue;
                const auto* v = &cast.triangleVertex[3 * t];
                for (int j = 0; j < 3; ++j)
                    if ((v[j] == a && v[(j + 1) % 3] == b) || (v[j] == b && v[(j + 1) % 3] == a))
                        turnEnds_[v[j] == a ? 0 : 1] = v[(j + 2) % 3];
            }
        }
        refusal_ = edit::RefusalKey(previewResult_);
        ImVec2 x, y;
        if (turnEnds_[0] < cast.positions.size() && turnEnds_[1] < cast.positions.size() &&
            projectPoint(cast.positions[turnEnds_[0]], x) &&
            projectPoint(cast.positions[turnEnds_[1]], y))
            dl->AddLine(x, y,
                        refusal_ ? ui::kPointerRefused : Marquee(),
                        2 * ImGuiDpiScale());
        if (paintingTurns_ && !refusal_) {
            turnedFaces_.push_back(id);
            Show(edit::RunTurn(Scope(session), hovered_.mesh, d));
            previewKey_ = {};
        }
        return;
    }
    if (clickMode_ == ClickMode::EditTriangulation) {
        // Two corners of one polygon (§3.4).
        const std::vector<edit::PickTarget> targets = Targets(session);
        hovered_ = blocked ? edit::ElementPick{} : edit::PickVertex(targets, PickViewAt(at));
        // The diagonal it would draw, from the corner already clicked: the
        // same rubber band Target Weld has, for the same reason (UX §7.7).
        if (clickElement_ != ~0u) {
            const edit::PreparedMesh* view = Views(session).Of(clickMesh_);
            const model::Actor* actor = ctx_.app.Playback().FocusActor();
            if (view && actor && clickElement_ < view->points.pointCount) {
                const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                                  session.Document().space);
                ImVec2 px;
                if (tools::WorldToScreen(
                        camera_,
                        ::whiteout::transform_point(
                            view->cast.positions[view->points.membersOf(clickElement_).front()], toRender),
                        &px))
                    dl->AddLine(px, at, Marquee(), 1.6f * ImGuiDpiScale());
            }
        }
        if (blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || !hovered_.Hit())
            return;
        if (clickElement_ == ~0u) {
            clickMesh_ = hovered_.mesh;
            clickElement_ = hovered_.element;
            refusal_ = nullptr;
            return;
        }
        if (hovered_.mesh != clickMesh_)
            Show({.model = wem::geom::ModelRefusal::NotOneFace});
        else
            Show(edit::RunEditTriangulation(Scope(session), clickMesh_, clickElement_, hovered_.element));
        clickElement_ = ~0u;
        return;
    }
    if (clickMode_ == ClickMode::InsertVertex) {
        // One click splits the edge under the pointer where it was clicked.
        const std::vector<edit::PickTarget> targets = Targets(session);
        hovered_ = blocked ? edit::ElementPick{} : edit::PickEdge(targets, PickViewAt(at), false);
        f32 t = 0.5f;
        if (hovered_.Hit()) {
            t = EdgeParameterAt(session, hovered_, at);
            // The dot WHERE IT WILL SPLIT, and the middle snapped to: a click
            // mode that draws only a line of text leaves the one number it is
            // about -- where along the edge -- entirely to the imagination
            // (UX §7.7).
            const edit::PreparedMesh* view = Views(session).Of(hovered_.mesh);
            const model::Actor* actor = ctx_.app.Playback().FocusActor();
            if (view && actor && static_cast<usize>(hovered_.element) * 2 + 1 < view->cast.edgeVertex.size()) {
                const Vector3f a = view->cast.positions[view->cast.edgeVertex[hovered_.element * 2]];
                const Vector3f b = view->cast.positions[view->cast.edgeVertex[hovered_.element * 2 + 1]];
                const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                                  session.Document().space);
                ImVec2 middlePx;
                const bool middleOk = tools::WorldToScreen(
                    camera_, ::whiteout::transform_point((a + b) * 0.5f, toRender), &middlePx);
                const f32 dpi = ImGuiDpiScale();
                // Within a few pixels of the middle, take the middle: it is the
                // split anyone asking for one usually wants, and hitting 0.500
                // by hand on a short edge is not a thing a mouse can do.
                const bool snapped =
                    middleOk && std::hypot(middlePx.x - at.x, middlePx.y - at.y) <= 7.0f * dpi;
                if (snapped)
                    t = 0.5f;
                ImVec2 px;
                if (tools::WorldToScreen(camera_, ::whiteout::transform_point(a + (b - a) * t, toRender),
                                         &px)) {
                    dl->AddCircleFilled(px, 4.0f * dpi, Marquee());
                    if (snapped)
                        dl->AddCircle(px, 7.0f * dpi, Marquee(), 0, 1.5f * dpi);
                }
            }
        }
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
            refusal_ = nullptr;
            Show(edit::RunInsertVertex(Scope(session), hovered_.mesh, hovered_.element, t));
        }
        return;
    }
    if (clickMode_ == ClickMode::LoopCut) {
        if (SwiftArmed()) {
            namespace geom = wem::geom;
            using Top = geom::Topology;
            auto& controls = session.ElementToolState();
            const auto& io = ImGui::GetIO();
            wantsScroll_ = !blocked;
            if (!blocked && io.MouseWheel != 0)
                controls.connectSegments = static_cast<u32>(std::clamp(
                    static_cast<i32>(controls.connectSegments) + (io.MouseWheel > 0 ? 1 : -1), 1, 8));
            // Interact clears the ordinary hover at frame end while this mode owns the mouse.
            if (swiftDragging_)
                hovered_ = {loopCutMesh_, loopCutEdge_};
            else
                hovered_ = blocked ? edit::ElementPick{} : edit::PickEdge(Targets(session), PickViewAt(at), false);
            ringed_.clear();
            const auto* view = hovered_.Hit() ? Views(session).Of(hovered_.mesh) : nullptr;
            if (!view || hovered_.element >= view->cast.edgeBorder.size()) {
                swiftDragging_ = false;
                return;
            }
            if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                loopCutMesh_ = hovered_.mesh;
                loopCutEdge_ = hovered_.element;
                swiftDragging_ = true;
            }
            const bool commit = swiftDragging_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                swiftDragging_ = false;
            const auto& mesh = view->View(model, hovered_.mesh);
            const auto& top = mesh.topology();
            const auto seed = geom::EdgeId(hovered_.element);
            const auto& pos = view->cast.positions;
            const u32 count = std::clamp(controls.connectSegments, 1u, 8u);
            const f32 slide = io.KeyCtrl ? 0.f : std::clamp(
                2.f * EdgeParameterAt(session, hovered_, at) - 1.f, -0.98f, 0.98f);
            const auto first = Top::halfedge(seed, 0);
            const auto seedVertex = top.from(first);
            const auto axis = pos[top.to(first).value()] - pos[seedVertex.value()];
            // Carry orientation across opposite quad sides, including around a closed belt.
            struct Rail {
                geom::HalfedgeId h;
                f32 offset;
            };
            std::vector<Rail> pending{{first, slide}, {Top::opposite(first), -slide}};
            std::vector<u8> seen(top.faceCount());
            u32 crossed = 0;
            while (!pending.empty()) {
                const auto [h, offset] = pending.back();
                pending.pop_back();
                const auto f = top.face(h);
                if (!f.valid() || seen[f.value()])
                    continue;
                seen[f.value()] = 1;
                const auto other = top.next(top.next(h));
                if (other == h || top.next(top.next(other)) != h)
                    continue;
                ++crossed;
                const auto next = Top::opposite(other);
                pending.push_back({next, offset});
                const auto a = pos[top.from(h).value()], b = pos[top.to(h).value()];
                const auto c = pos[top.from(next).value()], d = pos[top.to(next).value()];
                for (u32 k = 1; k <= count; ++k) {
                    const f32 t = (k + offset) / (count + 1.f);
                    ImVec2 from, to;
                    if (projectPoint(a + (b - a) * t, from) && projectPoint(c + (d - c) * t, to))
                        dl->AddLine(from, to, Marquee(), 2.f * ImGuiDpiScale());
                }
            }
            refusal_ = crossed ? nullptr : "edit.mesh.swift.quad";
            if (!commit || blocked || !crossed)
                return;
            const f32 pinch = controls.loopPinch, bias = controls.loopBias, curve = controls.loopCurve;
            controls.loopPinch = controls.loopBias = 0;
            controls.loopCurve = io.KeyShift ? 1.f : 0.f;
            const auto result = edit::BeginLoopCut(Scope(session), hovered_.mesh, hovered_.element,
                                                   {.segments = count});
            controls.loopPinch = pinch;
            controls.loopBias = bias;
            controls.loopCurve = curve;
            if (Show(result))
                return;
            // The kernel aligns the ring from its own seed. Match its sign at the clicked rail.
            const auto& plan = session.Live()->plans.front();
            const auto& built = std::as_const(session.Document().models[session.ModelIndex()].meshes[hovered_.mesh]).topology();
            f32 sign = 1;
            for (auto h : built.voh(seedVertex)) {
                const auto id = built.to(h).value();
                for (const auto& motion : plan.motions)
                    if (motion.vertex == id)
                        sign = motion.direction.dot(axis) < 0 ? -1.f : 1.f;
            }
            SetAmount(slide * sign);
            ApplyGesture();
            hovered_ = {};
            return;
        }
        // Hovering repaints the ring the cut will cross (§3.14): the elements
        // it acts on, never a line where the new loop would be.
        const std::vector<edit::PickTarget> targets = Targets(session);
        hovered_ = blocked ? edit::ElementPick{} : edit::PickEdge(targets, PickViewAt(at), false);
        ringed_.clear();
        if (hovered_.Hit()) {
            if (const edit::PreparedMesh* view = Views(session).Of(hovered_.mesh)) {
                const wem::geom::ElementSet ring = wem::geom::EdgeRing(
                    view->View(session.Document().models[session.ModelIndex()], hovered_.mesh),
                    view->points, wem::geom::EdgeId(hovered_.element));
                ringed_ = ring.edges;
            }
        }
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
            refusal_ = nullptr;
            HoldSlideRail(session, hovered_.mesh, hovered_.element);
            loopCutMesh_ = hovered_.mesh;
            loopCutEdge_ = hovered_.element;
            wem::geom::ConnectParams params;
            params.segments = std::max<u32>(1, session.ElementToolState().connectSegments);
            Show(edit::BeginLoopCut(Scope(session), hovered_.mesh, hovered_.element, params));
            clickMode_ = ClickMode::None;
            ringed_.clear();
        }
        return;
    }
    if (level != edit::MeshLevel::Vertex && level != edit::MeshLevel::Border) {
        clickMode_ = ClickMode::None;
        return;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::PickView pick = PickViewAt(mouse);
    hovered_ = blocked ? edit::ElementPick{}
                       : level == edit::MeshLevel::Vertex ? edit::PickVertex(targets, pick)
                                                          : edit::PickEdge(targets, pick, true);
    // A drag released over empty face space should not weld to a distant fallback corner.
    if (weldPressed_ && hovered_.pixels > edit::kSnapPixels * ImGuiDpiScale())
        hovered_ = {};
    ImVec2 destination = mouse;
    refusal_ = nullptr;
    if (clickElement_ != ~0u && hovered_.Hit()) {
        if (hovered_.mesh != clickMesh_)
            refusal_ = edit::RefusalKey(wem::geom::ModelRefusal::DifferentMeshes);
        else if (hovered_.element != clickElement_) {
            const auto* view = Views(session).Of(clickMesh_);
            const auto& cast = view->cast;
            const bool vertex = level == edit::MeshLevel::Vertex;
            const u32 target = hovered_.element;
            const u32 a =
                vertex ? view->points.membersOf(target).front() : cast.edgeVertex[2 * target];
            const u32 b = vertex ? a : cast.edgeVertex[2 * target + 1];
            projectPoint((cast.positions[a] + cast.positions[b]) * 0.5f, destination);
            if (previewChanged()) {
                namespace geom = wem::geom;
                auto trial = view->View(model, clickMesh_);
                previewResult_.model =
                    vertex ? edit::PlanPointWeld(trial, view->points,
                                                 view->points.membersOf(clickElement_).front(), a)
                                 .refusal
                           : geom::PlanTargetWeldEdges(trial, geom::EdgeId(clickElement_),
                                                       geom::EdgeId(target))
                                 .refusal;
            }
            refusal_ = edit::RefusalKey(previewResult_);
        }
    }
    if (clickElement_ != ~0u) {
        const edit::PreparedMesh* view = Views(session).Of(clickMesh_);
        const model::Actor* actor = ctx_.app.Playback().FocusActor();
        if (view && actor) {
            Vector3f at{0, 0, 0};
            if (level == edit::MeshLevel::Vertex && clickElement_ < view->points.pointCount)
                at = view->cast.positions[view->points.membersOf(clickElement_).front()];
            else if (clickElement_ * 2 + 1 < view->cast.edgeVertex.size())
                at = (view->cast.positions[view->cast.edgeVertex[clickElement_ * 2]] +
                      view->cast.positions[view->cast.edgeVertex[clickElement_ * 2 + 1]]) *
                     0.5f;
            ImVec2 px;
            const Matrix44f toRender =
                edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
            if (tools::WorldToScreen(camera_, ::whiteout::transform_point(at, toRender), &px))
                dl->AddLine(px, destination,
                            refusal_ ? ui::kPointerRefused
                                     : Marquee(),
                            1.6f * ImGuiDpiScale());
            if (hovered_.Hit())
                dl->AddCircle(destination, 6 * ImGuiDpiScale(), ImGui::GetColorU32(ImGuiCol_Text));
        }
    }
    const bool released = weldPressed_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        weldPressed_ = false;
    if (blocked || (!released && !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) || !hovered_.Hit())
        return;
    if (clickElement_ == ~0u) {
        weldPressed_ = true;
        previewKey_ = {};
        clickMesh_ = hovered_.mesh;
        clickElement_ = hovered_.element;
        refusal_ = nullptr;
        return;
    }
    // Weld is within one mesh: a crack between two is closed by merging them
    // first (§5.3).
    if (!refusal_ && hovered_.element != clickElement_ &&
        !Show(edit::RunTargetWeld(Scope(session), level, clickMesh_, clickElement_,
                                  hovered_.element)))
        clickElement_ = ~0u;
}

void ElementOverlay::HoldSlideRail(edit::EditSession& session, u32 mesh, u32 edge) {
    // The edge in DOCUMENT space, not as an index: Connect and Loop Cut both
    // renumber the view they were read from (§7.2), so an index kept across the
    // start would point at something else by the time the handle asked.
    slideRail_ = false;
    const edit::PreparedMesh* view = Views(session).Of(mesh);
    if (!view || static_cast<usize>(edge) * 2 + 1 >= view->cast.edgeVertex.size())
        return;
    const u32 a = view->cast.edgeVertex[static_cast<usize>(edge) * 2];
    const u32 b = view->cast.edgeVertex[static_cast<usize>(edge) * 2 + 1];
    if (a >= view->cast.positions.size() || b >= view->cast.positions.size())
        return;
    slideFrom_ = view->cast.positions[a];
    slideTo_ = view->cast.positions[b];
    slideRail_ = (slideTo_ - slideFrom_).length() > 1e-9f;
}

void ElementOverlay::HoldSlideRailFromSelection(edit::EditSession& session) {
    // Connect is started with the edges already picked, so the rail is one of
    // them: the loop crosses every selected edge alike, and the first is as
    // good a place to read the slide against as any.
    slideRail_ = false;
    for (const u32 m : edit::SelectedMeshes(Scope(session), edit::MeshLevel::Edge)) {
        const edit::ElementSelection* picks = session.ElementPicks().Find(m);
        if (!picks || picks->edges.Empty())
            continue;
        HoldSlideRail(session, m, picks->edges.Items().front());
        if (slideRail_)
            return;
    }
}

namespace {

/// The way an edge Extrude's strips go, as one: the mean of what its plans
/// move, or @p normal where they cancel, as round a whole sheet's border.
Vector3f StripsWay(const edit::LiveGesture& open, const Vector3f& normal) {
    Vector3f sum{0, 0, 0};
    f32 all = 0.0f;
    for (const wem::geom::ModelPlan& plan : open.plans)
        for (const wem::geom::VertexMotion& motion : plan.motions) {
            sum = sum + motion.direction;
            all += motion.direction.length();
        }
    return sum.length() > 0.25f * all && all > 1e-6f ? sum.normalized() : normal;
}

/// Where an edge Extrude's arrow stands and points: at @p centre along its
/// strips or, where those leave every way round, at one of their feet along it.
std::pair<Vector3f, Vector3f> StripsArrow(const edit::LiveGesture& open, const Vector3f& centre) {
    const Vector3f way = StripsWay(open, Vector3f{0, 0, 0});
    if (way.length() > 0.0f)
        return {centre, way};
    f32 most = 0.0f;
    for (const wem::geom::ModelPlan& plan : open.plans)
        for (const wem::geom::VertexMotion& motion : plan.motions)
            most = std::max(most, motion.direction.length());
    for (const wem::geom::ModelPlan& plan : open.plans)
        for (const wem::geom::VertexMotion& motion : plan.motions)
            if (most > 1e-6f && motion.direction.length() > 0.99f * most)
                return {motion.base, motion.direction.normalized()};
    return {centre, Vector3f{0, 0, 1}};
}

/// Where an edge Inset's arrow stands and points: on the longest of the lines
/// its rim's last row ends on, square to it, @p speed how far that line goes
/// per unit of amount. At @p centre, going nowhere, where there is none.
std::pair<Vector3f, Vector3f> RimArrow(const edit::LiveGesture& open, const wem::Model& model, const Vector3f& centre,
                                       f32& speed) {
    std::pair<Vector3f, Vector3f> arrow{centre, Vector3f{0, 0, 1}};
    f32 longest = 0.0f;
    speed = 0.0f;
    for (usize i = 0; i < open.plans.size(); ++i) {
        const std::vector<wem::geom::VertexMotion>& motions = open.plans[i].motions;
        const wem::geom::Topology& topology = model.meshes[open.captured[i].mesh].topology();
        std::unordered_map<u32, u32> motionOf;
        for (u32 m = 0; m < motions.size(); ++m)
            motionOf[motions[m].vertex] = m;
        for (const wem::geom::VertexMotion& a : motions) {
            for (const wem::geom::HalfedgeId h : topology.voh(wem::geom::VertexId(a.vertex))) {
                const auto found = motionOf.find(topology.to(h).value());
                if (found == motionOf.end() || motions[found->second].vertex < a.vertex)
                    continue;
                const wem::geom::VertexMotion& b = motions[found->second];
                const Vector3f along = b.base - a.base;
                const f32 length = along.length();
                if (length < 1e-6f)
                    continue;
                const Vector3f mean = (a.direction + b.direction) * 0.5f;
                const Vector3f way = mean - along * (mean.dot(along) / (length * length));
                // The rows between go a share as far, so the last is the fastest.
                const f32 rate = way.length();
                if (rate > speed * 1.01f || (rate > speed * 0.99f && length > longest)) {
                    speed = rate;
                    longest = length;
                    arrow = {(a.base + b.base) * 0.5f, way * (1.0f / std::max(rate, 1e-9f))};
                }
            }
        }
    }
    return arrow;
}

/// Inset along edges, which a rim's own handle and settings are for.
bool InsetsEdges(const edit::LiveGesture& open) {
    return open.tool == edit::LiveTool::Inset && open.level != edit::MeshLevel::Polygon;
}

/// The settings a shape step sets: an Extrude's, an edge's strip's, or Poke's
/// spike's, which each tool keeps apart.
struct ShapeState {
    u32& count;
    f32& taper;
    f32& twist;
    f32& bend;
    Vector3f& bendToward;
    u32 fewest;
    u32 most;
};

ShapeState ShapeOf(const edit::MeshDraft& draft, edit::ElementTools& tools) {
    switch (draft.tool) {
    case edit::ToolId::ExtrudeBorder:
        return {tools.edgeSegments, tools.edgeTaper, tools.edgeTwist, tools.edgeBend, tools.edgeBendToward, 1, 64};
    case edit::ToolId::Poke:
        return {tools.pokeSegments, tools.pokeTaper, tools.pokeTwist, tools.pokeBend, tools.pokeBendToward, 1, 64};
    // Inset has a count alone: its corners' arcs or, along edges, its rows.
    case edit::ToolId::Inset:
        if (draft.level != edit::MeshLevel::Polygon)
            return {tools.insetRows, tools.extrudeTaper,      tools.extrudeTwist, tools.extrudeBend,
                    tools.extrudeBendToward, 1, 64};
        return {tools.insetCorners, tools.extrudeTaper,      tools.extrudeTwist, tools.extrudeBend,
                tools.extrudeBendToward, 0, 16};
    default:
        return {tools.extrudeSegments, tools.extrudeTaper,      tools.extrudeTwist, tools.extrudeBend,
                tools.extrudeBendToward, 1, 64};
    }
}

/// How much of a share a pixel of the free drag is: 100 % is 200 of them.
constexpr f32 kSharePerPixel = 0.5f;

/// The amount tools whose amount is not their last step.
bool ShapesPastAmount(edit::LiveTool tool) {
    return tool == edit::LiveTool::Extrude || tool == edit::LiveTool::ExtrudeBorder ||
           tool == edit::LiveTool::Inset || tool == edit::LiveTool::Poke;
}

/// The direction the open tool's strips or faces are given, which Pick
/// direction sets.
bool PicksDirection(const edit::LiveGesture* open) {
    return open && (open->tool == edit::LiveTool::Extrude || open->tool == edit::LiveTool::ExtrudeBorder ||
                    open->tool == edit::LiveTool::Circularize);
}

/// Whether @p draft stands on a step its settings leave nothing to set in: a
/// strip along a given direction has no angle left.
bool StepIsIdle(const edit::MeshDraft& draft, const edit::ElementTools& tools) {
    return draft.tool == edit::ToolId::ExtrudeBorder && tools.edgeAim != edit::ExtrudeAim::Normal && !edit::Done(draft) &&
           edit::StepAt(draft) == edit::MeshStep::Angle;
}

} // namespace

bool ElementOverlay::RunAmountHandle(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    // The tool's own handle, at the geometry (UX §1.1, §4). Before this, the
    // whole of an open Extrude on screen was one line of grey text beside the
    // pointer: which way it went, how far it had gone and what the plan allowed
    // were all in the panel.
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    const edit::LiveGesture* open = session.Live();
    if (!actor || !open)
        return false;
    const Matrix44f toDoc =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    // Connect's and Loop Cut's amount is a SHARE of an edge, not a length, so
    // their handle rides the edge itself rather than standing off a frame
    // (§3.14: -1 and +1 are its ends, 0 its middle).
    if (open->tool == edit::LiveTool::Connect || open->tool == edit::LiveTool::LoopCut) {
        const auto [low, high] = edit::LiveAmountRange(session);
        if (!slideRail_ || !(high > low) || low < -1e9f || high > 1e9f)
            return false;
        tools::HandleOptions slide;
        slide.owner = tools::GizmoOwner::Elements;
        slide.dpiScale = ImGuiDpiScale();
        slide.inputEnabled = !blocked;
        slide.shape = tools::HandleShape::Slide;
        slide.origin = ::whiteout::transform_point(slideFrom_, toDoc);
        slide.second = ::whiteout::transform_point(slideTo_, toDoc);
        slide.low = 0.0f;
        slide.high = 1.0f;
        slide.value = (open->amount - low) / (high - low);
        char share[48];
        std::snprintf(share, sizeof(share), "%+.2f", open->amount);
        slide.readout = share;
        const tools::HandleResult r = tools::DrawHandle(dl, camera_, slide);
        if (r.changed)
            SetAmount(low + r.value * (high - low));
        return r.hovered || r.dragging;
    }
    // The selection's own frame, so the third axis is the mean normal (§5.3).
    const edit::SelectionFrame frame = ToolFrame(session, true);
    if (!frame.any)
        return false;

    tools::HandleOptions h;
    h.owner = tools::GizmoOwner::Elements;
    h.dpiScale = ImGuiDpiScale();
    h.inputEnabled = !blocked;
    Vector3f origin = frame.origin;
    bool onCylinder = false;
    f32 perAmount = 1.0f; // how far what the handle is on goes per unit of amount
    switch (open->tool) {
    case edit::LiveTool::Extrude:
        // Where the faces go: one arrow on the mean normal, whatever the type.
        // An arrow per polygon would be a thicket on a 200-face selection, and
        // the preview itself is what shows By Polygon splitting them (UX §7.1).
        // Along a direction it is given, that.
        h.shape = tools::HandleShape::Arrow;
        h.direction = edit::ExtrudeParamsOf(session.ElementToolState()).direction;
        if (!(h.direction.length() > 1e-6f))
            h.direction = frame.axis[2];
        break;
    case edit::LiveTool::ExtrudeBorder:
        // Along the strips themselves, which leave their edges in the surface
        // unless an angle or a direction turns them out of it.
        h.shape = tools::HandleShape::Arrow;
        std::tie(origin, h.direction) = StripsArrow(*open, frame.origin);
        break;
    case edit::LiveTool::Chamfer:
        // Off the edge, in the surface: axis[0] is the longest selected edge,
        // so axis[1] is across it and still on the face (UX §6).
        h.shape = tools::HandleShape::Arrow;
        h.direction = frame.axis[1];
        break;
    case edit::LiveTool::Inset:
        // Along edges the rim goes one way, and the arrow with it.
        if (InsetsEdges(*open)) {
            h.shape = tools::HandleShape::Arrow;
            h.wholeArrow = true;
            std::tie(origin, h.direction) =
                RimArrow(*open, session.Document().models[session.ModelIndex()], frame.origin, perAmount);
            break;
        }
        // No direction, only a distance inward, so the handle is the rim: a
        // ring that shrinks as the inset grows (UX §7.2).
        h.shape = tools::HandleShape::Ring;
        h.direction = frame.axis[2];
        break;
    case edit::LiveTool::Hinge:
        // The swing lifts the faces along their normal (§3.8), so the arrow
        // stands where Extrude's does; what it measures is degrees.
    case edit::LiveTool::Poke:
        h.shape = tools::HandleShape::Arrow;
        h.direction = frame.axis[2];
        break;
    case edit::LiveTool::Circularize: {
        onCylinder = RunCylinder(dl, session, toDoc, blocked);
        open = session.Live(); // planned again
        if (!open)
            return true;
        h.inputEnabled = !blocked && !onCylinder;
        // The circle itself, out from its middle: the handle's own radius is 0.
        const edit::ShapedCircle& circle = session.State<edit::ShapedCircle>();
        h.shape = tools::HandleShape::Ring;
        origin = circle.center;
        h.direction = circle.normal;
        break;
    }
    case edit::LiveTool::Solidify: {
        const edit::ThicknessArrow arrow = edit::ThicknessArrowOf(*open, frame.origin);
        h.shape = tools::HandleShape::Arrow;
        h.wholeArrow = true;
        origin = arrow.origin;
        h.direction = arrow.direction;
        perAmount = arrow.perAmount;
        break;
    }
    // Shares of the way, which have no place on the model.
    case edit::LiveTool::Relax:
    case edit::LiveTool::SetFlow:
    case edit::LiveTool::Conform:
    case edit::LiveTool::Straighten:
    case edit::LiveTool::SpaceEvenly:
    // Answered above: their amount is a share of an edge, not a length.
    case edit::LiveTool::Connect:
    case edit::LiveTool::LoopCut:
    case edit::LiveTool::ToQuads:
    case edit::LiveTool::Cut:
    case edit::LiveTool::Move:
    case edit::LiveTool::Lattice:
        return false;
    }

    // Into render space, which is where the camera and the widget both are. The
    // amount is in the document's units, so it is scaled across and back.
    const Matrix44f& toRender = toDoc;
    const Vector3f way = h.direction;
    const Vector3f mapped = ::whiteout::transform_normal(way, toRender);
    // A hinge's amount is an angle (§3.8), so its arrow measures degrees: the
    // selection's own reach stands for a right angle, whatever the model's
    // units, and the Transform group's rotate snap is the one that applies.
    const edit::LiveTool tool = open->tool;
    const bool angular = tool == edit::LiveTool::Hinge;
    const f32 unitsPerAmount = angular ? std::max(frame.radius, 1e-3f) / 90.0f : perAmount;
    const f32 scale = mapped.length() * unitsPerAmount;
    if (!(scale > 1e-9f))
        return false;
    h.origin = ::whiteout::transform_point(origin, toRender);
    h.direction = mapped * (1.0f / mapped.length());
    h.radius = open->tool == edit::LiveTool::Circularize ? 0.0f : frame.radius * mapped.length();

    const auto [low, high] = edit::LiveAmountRange(session);
    const bool bounded = low > -1e9f && high < 1e9f && high > low;
    // Inset grows INWARD, so its ring shrinks as the amount rises: the handle
    // carries the negated value, and the range turned around with it.
    const bool inward = open->tool == edit::LiveTool::Inset && !InsetsEdges(*open);
    const f32 sign = inward ? -1.0f : 1.0f;
    h.value = open->amount * scale * sign;
    if (bounded) {
        h.low = (inward ? -high : low) * scale;
        h.high = (inward ? -low : high) * scale;
    }
    // The grid snap, Ctrl inverting it, as every other drag in the editor --
    // the rotate snap for the one amount that is an angle.
    const edit::TransformOptions& opts = session.Gizmo();
    const bool ctrl = ImGui::GetIO().KeyCtrl;
    if (angular ? opts.snapRotate != ctrl : opts.snapTranslate != ctrl)
        h.snap = (angular ? std::max(opts.rotateStepDeg, 0.1f) : std::max(opts.translateStep, 0.001f)) * scale;

    // The number at the handle, in the document's units: the same value the
    // caddy's field shows, so the two cannot read differently.
    char readout[48];
    if (angular)
        std::snprintf(readout, sizeof(readout), "%+.1f\xC2\xB0", open->amount);
    else // A size has no way it goes.
        std::snprintf(readout, sizeof(readout), edit::IsShapeTool(open->tool) ? "%.2f" : "%+.2f", open->amount);
    h.readout = readout;

    const tools::HandleResult r = tools::DrawHandle(dl, camera_, h);
    if (r.changed)
        SetAmount(r.value * sign / scale);
    const bool onArrow = r.hovered || r.dragging;
    // The rings that turn an Extrude's direction, but while it is picked.
    const bool turns = !pickingAim_ && (tool == edit::LiveTool::Extrude || tool == edit::LiveTool::ExtrudeBorder) &&
                       RunExtrudeAim(dl, session, toRender, way, blocked || onArrow);
    return onCylinder || turns || onArrow;
}

void ElementOverlay::RunPreview(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    measureReadout_.clear();
    // Extrude's direction being picked: the pointer is the pick's until it
    // lands, and the handle stands still meanwhile.
    if (pickingAim_) {
        if (PicksDirection(session.Live())) {
            wantsScroll_ = false;
            RunAmountHandle(dl, session, true);
            RunAimPick(session, blocked);
            return;
        }
        pickingAim_ = false;
    }
    // The handle is drawn first and answers first: a press that landed on it is
    // its drag, and the free drag behind it must not also take the frame.
    const bool onHandle = RunAmountHandle(dl, session, blocked);
    if (session.HasLive() && StepIsIdle(draft_, session.ElementToolState()))
        edit::Advance(draft_);
    // Extrude's and Inset's steps past the amount, which the free drag sets.
    const edit::MeshStep shaping = ShapeStep(session.Live());
    // Connect and Loop Cut take the WHEEL as their segment count while they are
    // open (UX §7.3): a small integer, and the hand is already on the mouse.
    // The camera's zoom stands down for exactly as long as one of them is up,
    // and keeps the wheel everywhere else. Extrude's rows and Inset's rounding
    // take it on their own step.
    // Relax's and Set Flow's passes take it too.
    {
        const edit::LiveGesture* open = session.Live();
        const bool rows = shaping == edit::MeshStep::Segments;
        u32* const passes = PassesOf(session, open);
        wantsScroll_ = rows || passes || (open && (open->tool == edit::LiveTool::Connect ||
                                                   open->tool == edit::LiveTool::LoopCut));
        if (wantsScroll_ && !blocked && io.MouseWheel != 0.0f) {
            edit::ElementTools& tools = session.ElementToolState();
            const ShapeState shape = ShapeOf(draft_, tools);
            u32& count = rows ? shape.count : passes ? *passes : tools.connectSegments;
            const i32 next = std::clamp(static_cast<i32>(count) + (io.MouseWheel > 0.0f ? 1 : -1),
                                        rows ? static_cast<i32>(shape.fewest) : 1,
                                        rows     ? static_cast<i32>(shape.most)
                                        : passes ? static_cast<i32>(edit::kMostShapePasses)
                                                 : 8);
            if (static_cast<u32>(next) != count) {
                count = static_cast<u32>(next);
                ReplanLive();
            }
            if (passes)
                SaySetting("edit.mesh.shape.passes", std::to_string(count));
        }
    }
    if (RightClicked(blocked)) {
        // Past the amount, a step back keeps the preview: only the amount's
        // own step goes back to the pick.
        if (shaping != edit::MeshStep::Amount) {
            edit::Back(draft_);
            if (StepIsIdle(draft_, session.ElementToolState()))
                edit::Back(draft_);
            previewPress_ = false;
            amountDragging_ = false;
            return;
        }
        // The contract: a right click takes the LAST STEP back, so a tool the
        // overlay drives comes back to its target and asks again rather than
        // being put down outright (UX §2).
        StepBack(session);
        return;
    }
    // A press in the view is the preview's: a drag sets the amount, and a
    // click without one is consumed and changes nothing -- it selects nothing,
    // and Apply (the caddy, Enter) is what commits (DRF-6).
    if (!blocked && !onHandle && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        previewPress_ = true;
    // A drag sets the amount instead, upwards for more, a pixel at a time at
    // the selection's own depth (§5.4 step 2). Only a tool with an amount has
    // one to set.
    const edit::LiveGesture* open = session.Live();
    const bool hasAmount = open && open->tool != edit::LiveTool::Move && open->tool != edit::LiveTool::ToQuads;
    if (shaping != edit::MeshStep::Amount) {
        RunShapeStep(session, shaping, blocked);
    } else if (hasAmount && previewPress_ &&
               ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::kMarqueeThreshold)) {
        if (!amountDragging_) {
            amountDragging_ = true;
            amountAtPress_ = open->amount;
        }
        const ImVec2 by = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, ui::kMarqueeThreshold);
        // A share has no size on the model to follow: sideways, as a slider is.
        SetAmount(edit::ShapesByShare(open->tool) ? amountAtPress_ + by.x * kSharePerPixel
                                                  : amountAtPress_ - by.y * WorldPerPixel(session));
    }
    if (const edit::LiveGesture* now = session.Live(); now && edit::ShapesByShare(now->tool)) {
        char share[16];
        std::snprintf(share, sizeof(share), "%.0f%%", now->amount);
        measureReadout_ = i18n::Formatted("app.label_value", i18n::tr("edit.mesh.tool.planar.strength"), share);
    }
    if (previewPress_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        previewPress_ = false;
        amountDragging_ = false;
        // Letting go ENDS THE DRAG AND NOTHING ELSE: the amount stays where it
        // was let go and the preview stands there, so the number can be typed,
        // the type changed, the handle picked up again -- and Apply is what
        // commits. Applying on release made the caddy unreachable: the gesture
        // was over before the hand could arrive, and its Apply, its Height and
        // its Type were controls for a tool that had already run.
        // Both Extrudes, Inset and Poke have steps after their amount, so
        // letting go sets this one and opens the next, as Bevel's steps do;
        // never past the last.
        const edit::LiveGesture* now = session.Live();
        if (!blocked && now && ShapesPastAmount(now->tool) && draft_.tool != edit::ToolId::None && !edit::Done(draft_) &&
            draft_.step + 1 < edit::StepsOf(draft_.tool, draft_.level, draft_.shape).size())
            edit::Advance(draft_);
    }
}

edit::MeshStep ElementOverlay::ShapeStep(const edit::LiveGesture* open) const {
    if (!open || !ShapesPastAmount(open->tool) || draft_.tool == edit::ToolId::None || edit::Done(draft_))
        return edit::MeshStep::Amount;
    const edit::MeshStep step = edit::StepAt(draft_);
    return IsPickStep(step) ? edit::MeshStep::Amount : step;
}

void ElementOverlay::RunShapeStep(edit::EditSession& session, edit::MeshStep step, bool blocked) {
    edit::ElementTools& tools = session.ElementToolState();
    const bool corners = draft_.tool == edit::ToolId::Inset && draft_.level == edit::MeshLevel::Polygon;
    const auto [count, taper, twist, bend, bendToward, fewest, most] = ShapeOf(draft_, tools);
    f32& depth = draft_.level == edit::MeshLevel::Polygon ? tools.insetDepth : tools.insetEdgeDepth;
    const ImGuiIO& io = ImGui::GetIO();
    // The Transform group's snaps, Ctrl turning them the other way, as every
    // other drag in the editor.
    const edit::TransformOptions& options = session.Gizmo();
    const f32 degrees = options.snapRotate != io.KeyCtrl ? std::max(options.rotateStepDeg, 0.1f) : 0.0f;
    const f32 units = options.snapTranslate != io.KeyCtrl ? std::max(options.translateStep, 0.001f) : 0.0f;
    const auto snapped = [](f32 v, f32 step) { return step > 0.0f ? std::round(v / step) * step : v; };
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    const Matrix44f toDoc = actor ? Matrix44f::inverse(edit::DocumentToRender(
                                        actor->worldTransform, actor->worldScale, session.Document().space))
                                  : Matrix44f::identity();
    // Bend's direction is the drag's, on the view's plane through the selection.
    const auto onPlane = [&](ImVec2 px, Vector3f* at) {
        Vector3f ahead;
        Vector3f up;
        const edit::SelectionFrame frame = ToolFrame(session, false);
        return frame.any && CameraInDocument(session, ahead, up) &&
               RayMeetsPlane(camera_, px, toDoc, frame.origin, ahead.normalized(), at);
    };
    if (!blocked && previewPress_ && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::kMarqueeThreshold)) {
        if (!amountDragging_) {
            amountDragging_ = true;
            shapeAtPress_ = step == edit::MeshStep::Segments ? static_cast<f32>(count)
                            : step == edit::MeshStep::Taper  ? taper
                            : step == edit::MeshStep::Twist  ? twist
                            : step == edit::MeshStep::Bend   ? bend
                            : step == edit::MeshStep::Angle  ? tools.edgeAngle
                            : step == edit::MeshStep::Curl   ? tools.edgeCurl
                                                             : depth;
            if (!onPlane(io.MouseClickedPos[ImGuiMouseButton_Left], &shapeFrom_))
                shapeFrom_ = Vector3f{0, 0, 0};
        }
        const ImVec2 by = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, ui::kMarqueeThreshold);
        bool changed = false;
        const auto set = [&changed](f32& field, f32 value) {
            changed = changed || field != value;
            field = value;
        };
        switch (step) {
        case edit::MeshStep::Segments: {
            // Upwards for more, for a hand without a wheel.
            const i32 next = std::clamp(static_cast<i32>(std::lround(shapeAtPress_ - by.y / 16.0f)),
                                        static_cast<i32>(fewest), static_cast<i32>(most));
            changed = static_cast<u32>(next) != count;
            count = static_cast<u32>(next);
            break;
        }
        case edit::MeshStep::Taper:
            set(taper, std::clamp(shapeAtPress_ - by.y / 200.0f, -0.95f, 4.0f));
            break;
        case edit::MeshStep::Twist:
            set(twist, std::clamp(snapped(shapeAtPress_ + by.x * 0.5f, degrees), -720.0f, 720.0f));
            break;
        case edit::MeshStep::Bend: {
            // As far as the drag goes, toward where it goes.
            Vector3f at;
            if (onPlane(io.MousePos, &at) && (at - shapeFrom_).length() > 1e-6f) {
                const Vector3f toward = (at - shapeFrom_).normalized();
                changed = changed || (toward - bendToward).length() > 1e-4f;
                bendToward = toward;
            }
            const f32 pixels = std::sqrt(by.x * by.x + by.y * by.y);
            set(bend, std::min(snapped(pixels * 0.5f, degrees), 180.0f));
            break;
        }
        // Up turns the strip up off the surface, and rolls it that way.
        case edit::MeshStep::Angle:
            set(tools.edgeAngle, std::clamp(snapped(shapeAtPress_ - by.y * 0.5f, degrees), -180.0f, 180.0f));
            break;
        case edit::MeshStep::Curl:
            set(tools.edgeCurl, std::clamp(snapped(shapeAtPress_ - by.y, degrees), -360.0f, 360.0f));
            break;
        case edit::MeshStep::Depth:
            // Downwards sinks it, as the amount's drag raises it upwards.
            set(depth, snapped(shapeAtPress_ - by.y * WorldPerPixel(session), units));
            break;
        default:
            break;
        }
        if (changed)
            ReplanLive();
    }

    // The number the step is setting, above the pointer.
    char value[64];
    const char* label = nullptr;
    switch (step) {
    case edit::MeshStep::Segments:
        label = corners ? "edit.mesh.tool.inset.corners" : "edit.mesh.tool.connect.segments";
        std::snprintf(value, sizeof(value), "%u", count);
        break;
    case edit::MeshStep::Taper:
        label = "edit.display.taper";
        std::snprintf(value, sizeof(value), "%+.2f", taper);
        break;
    case edit::MeshStep::Twist:
        label = "edit.field.twist";
        std::snprintf(value, sizeof(value), "%+.1f\xC2\xB0", twist);
        break;
    case edit::MeshStep::Bend:
        label = "edit.mesh.tool.extrude.bend";
        std::snprintf(value, sizeof(value), "%.1f\xC2\xB0", bend);
        break;
    case edit::MeshStep::Angle:
        label = "edit.mesh.tool.angle";
        std::snprintf(value, sizeof(value), "%+.1f\xC2\xB0", tools.edgeAngle);
        break;
    case edit::MeshStep::Curl:
        label = "edit.mesh.tool.extrude.curl";
        std::snprintf(value, sizeof(value), "%+.1f\xC2\xB0", tools.edgeCurl);
        break;
    case edit::MeshStep::Depth:
        label = "edit.mesh.tool.inset.depth";
        std::snprintf(value, sizeof(value), "%+.2f", depth);
        break;
    default:
        break;
    }
    measureReadout_ = label ? i18n::Formatted("app.label_value", i18n::tr(label), value) : std::string{};
}

void ElementOverlay::RunAimPick(edit::EditSession& session, bool blocked) {
    aimHover_ = {};
    if (RightClicked(blocked)) {
        pickingAim_ = false;
        return;
    }
    if (blocked || !ImGui::IsMousePosValid())
        return;
    // An edge near the pointer gives its line, else the polygon under it its
    // normal: Blender's Extrude along a picked orientation, taken by a click.
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::PickView pick = PickViewAt(ImGui::GetIO().MousePos);
    aimHover_ = edit::PickEdge(targets, pick, false);
    aimHoverEdge_ = aimHover_.Hit() && aimHover_.pixels <= edit::kPickEdgePixels * ImGuiDpiScale();
    if (!aimHoverEdge_)
        aimHover_ = edit::PickPolygon(targets, pick);
    if (!aimHover_.Hit() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    const edit::PreparedMesh* view = Views(session).Of(aimHover_.mesh);
    if (!view)
        return;
    const edit::ElementCast& cast = view->cast;
    const auto at = [&cast](u32 v) { return v < cast.positions.size() ? cast.positions[v] : Vector3f{0, 0, 0}; };
    Vector3f aim{0, 0, 0};
    if (aimHoverEdge_) {
        const usize e = static_cast<usize>(aimHover_.element) * 2;
        if (e + 1 < cast.edgeVertex.size())
            aim = at(cast.edgeVertex[e + 1]) - at(cast.edgeVertex[e]);
    } else {
        for (usize t = 0; t < cast.triangleFace.size(); ++t)
            if (cast.triangleFace[t] == aimHover_.element) {
                const Vector3f a = at(cast.triangleVertex[t * 3]);
                aim = aim + cross(at(cast.triangleVertex[t * 3 + 1]) - a, at(cast.triangleVertex[t * 3 + 2]) - a);
            }
    }
    if (!(aim.length() > 1e-9f))
        return;
    aim = aim.normalized();
    if (session.Live() && session.Live()->tool == edit::LiveTool::Circularize) {
        // Either way along it is the same axis: the one it stands nearer.
        const f32 side = aim.dot(session.State<edit::ShapedCircle>().normal) < 0.0f ? -1.0f : 1.0f;
        edit::ShapeTools& shape = session.ElementToolState().shape;
        edit::AimCircle(shape, aim * side);
        edit::ChooseCircleAxis(shape, shape.circleAxis);
        pickingAim_ = false;
        aimHover_ = {};
        ReplanLive();
        return;
    }
    // Out of the selection rather than into it, whichever end was clicked: a
    // strip's way out is the one it was going.
    const edit::LiveGesture* open = session.Live();
    const bool strips = open && open->tool == edit::LiveTool::ExtrudeBorder;
    const edit::SelectionFrame frame =
        edit::FrameOfSelection(Scope(session), strips ? open->level : edit::MeshLevel::Polygon, true);
    if ((frame.any || strips) && aim.dot(strips ? StripsWay(*open, frame.axis[2]) : frame.axis[2]) < 0.0f)
        aim = aim * -1.0f;
    edit::ElementTools& tools = session.ElementToolState();
    edit::AimExtrude(strips ? tools.edgeAim : tools.extrudeAim, strips ? tools.edgePicked : tools.extrudePicked, aim);
    pickingAim_ = false;
    aimHover_ = {};
    ReplanLive();
}

// ---- The caddy (EDIT_MODE_MODELLING_UX_DESIGN.md §3) ---------------------------

// ---- Armed presses: the plane tools (EDIT_MODE_MODELLING_UX_DESIGN.md §5) ------
//
// Slice, Symmetrize and Make Planar each read a plane out of `ElementTools` and
// ran at once, with no plane anywhere on screen (UX §1.2). Armed instead, they
// put the plane where it will cut, the caddy beside it, and run on Apply.

namespace {

/// @p frame with @p axis turned into its NORMAL, which is where `DrawPlane` and
/// the gizmo both expect it: the quad lies on the other two.
edit::SelectionFrame PlaneAbout(const edit::SelectionFrame& frame, u32 axis) {
    edit::SelectionFrame plane = frame;
    const u32 a = std::min<u32>(axis, 2);
    plane.axis[2] = frame.axis[a];
    plane.axis[0] = frame.axis[(a + 1) % 3];
    plane.axis[1] = frame.axis[(a + 2) % 3];
    return plane;
}

/// The caddy's choices that decide where @p tool's plane starts: a change to
/// any of them puts it up again there (`RunArmed`).
u32 PlacementKey(edit::ToolId tool, const edit::ElementTools& tools) {
    switch (tool) {
    case edit::ToolId::Slice:
        return tools.sliceAxis;
    case edit::ToolId::Symmetrize:
    case edit::ToolId::Symmetry:
        return (tools.symmetryRadial ? 8u + tools.symmetryAround : tools.symmetryPlanes) + 16u * tools.symmetryPivot;
    case edit::ToolId::Mirror:
        return tools.mirrorAxis + 4u * tools.mirrorPivot;
    case edit::ToolId::MakePlanar:
        return tools.planarAxis + 8u * tools.planarThrough + (tools.planarEachPart ? 64u : 0u);
    default:
        return 0u;
    }
}

/// @p plane as the gizmo's frame in render space, and the scale its normal
/// takes on the way there.
tools::GizmoFrame RenderFrame(const edit::SelectionFrame& plane, const Matrix44f& toRender, f32* scale) {
    tools::GizmoFrame g;
    g.origin = ::whiteout::transform_point(plane.origin, toRender);
    *scale = 1.0f;
    for (i32 a = 0; a < 3; ++a) {
        const Vector3f mapped = ::whiteout::transform_normal(plane.axis[a], toRender);
        const f32 length = mapped.length();
        if (a == 2)
            *scale = length;
        g.axis[a] = length > 1e-9f ? mapped * (1.0f / length) : g.axis[a];
    }
    return g;
}

/// How far the box from @p low to @p high reaches along each of @p place's
/// axes, a little over.
struct PlacedSpan {
    f32 low[3], high[3];
};
PlacedSpan SpanOf(const edit::SelectionFrame& place, const Vector3f& low, const Vector3f& high) {
    PlacedSpan span;
    f32 most = 0.0f;
    for (u32 a = 0; a < 3; ++a) {
        const Vector3f& n = place.axis[a];
        const f32 middle = ((low + high) * 0.5f - place.origin).dot(n);
        const Vector3f half = (high - low) * 0.5f;
        const f32 reach = std::abs(half.x * n.x) + std::abs(half.y * n.y) + std::abs(half.z * n.z);
        span.low[a] = middle - reach;
        span.high[a] = middle + reach;
        most = std::max(most, reach);
    }
    for (u32 a = 0; a < 3; ++a) {
        span.low[a] -= 0.08f * most;
        span.high[a] += 0.08f * most;
    }
    return span;
}

/// Symmetrize's planes, each with the side it keeps; or its wedges round the
/// line, the source's own between two half planes and the other seams as spokes.
/// @p span is in render units.
void DrawSymmetryForm(ImDrawList* dl, const tools::CameraProjection& camera, const tools::GizmoFrame& g,
                      PlacedSpan span, const edit::ElementTools& tools, bool live) {
    const f32 dpi = ImGuiDpiScale();
    const auto line = [&](const Vector3f& a, const Vector3f& b, ImU32 colour, f32 width) {
        ImVec2 from, to;
        if (tools::WorldToScreen(camera, a, &from) && tools::WorldToScreen(camera, b, &to))
            dl->AddLine(from, to, colour, width * dpi);
    };
    // Faint: what is read through it is the result.
    const auto sheet = [&](const Vector3f& a, const Vector3f& b, const Vector3f& c, const Vector3f& d) {
        ImVec2 quad[4];
        const Vector3f* corners[4] = {&a, &b, &c, &d};
        for (i32 i = 0; i < 4; ++i)
            if (!tools::WorldToScreen(camera, *corners[i], &quad[i]))
                return;
        dl->AddQuadFilled(quad[0], quad[1], quad[2], quad[3], IM_COL32(104, 150, 236, 22));
        dl->AddQuad(quad[0], quad[1], quad[2], quad[3], IM_COL32(148, 186, 245, 200), 1.5f * dpi);
    };
    if (!tools.symmetryRadial) {
        const std::vector<u32> axes = edit::SymmetryAxes(tools);
        // The copies reach as far from each plane as the source does.
        for (const u32 axis : axes) {
            const u32 slot = edit::SymmetrySlot(tools, axis);
            const f32 kept = tools.symmetryFrom[axis] ? span.high[slot] : -span.low[slot];
            if (kept > 0.0f) {
                span.low[slot] = -kept;
                span.high[slot] = kept;
            }
        }
        for (const u32 axis : axes) {
            const u32 slot = edit::SymmetrySlot(tools, axis);
            const u32 u = (slot + 1) % 3;
            const u32 v = (slot + 2) % 3;
            const auto at = [&](f32 a, f32 b) { return g.origin + g.axis[u] * a + g.axis[v] * b; };
            sheet(at(span.low[u], span.low[v]), at(span.high[u], span.low[v]), at(span.high[u], span.high[v]),
                  at(span.low[u], span.high[v]));
            // The side it keeps.
            const Vector3f tip = g.origin + g.axis[slot] * (0.6f * (tools.symmetryFrom[axis] ? span.high[slot]
                                                                                             : span.low[slot]));
            line(g.origin, tip, IM_COL32(148, 186, 245, 220), 2.0f);
            if (ImVec2 px; tools::WorldToScreen(camera, tip, &px))
                dl->AddCircleFilled(px, 3.5f * dpi, IM_COL32(148, 186, 245, 235));
        }
        return;
    }
    const Vector3f foot = g.origin + g.axis[2] * span.low[2];
    const Vector3f head = g.origin + g.axis[2] * span.high[2];
    const f32 radius = std::max({-span.low[0], span.high[0], -span.low[1], span.high[1]});
    const u32 parts = tools.symmetryCount * (live || tools.symmetryWedges ? 2u : 1u);
    const f32 part = 6.2831853f / static_cast<f32>(std::max(parts, 2u));
    const auto out = [&](f32 turn) {
        return g.origin + (g.axis[0] * std::cos(turn) + g.axis[1] * std::sin(turn)) * radius;
    };
    for (u32 i = 0; i < parts; ++i)
        line(g.origin, out(part * static_cast<f32>(i)), IM_COL32(148, 186, 245, 110), 1.0f);
    for (const f32 turn : {0.0f, part}) {
        const Vector3f away = out(turn) - g.origin;
        sheet(foot, foot + away, head + away, head);
    }
    // The source, marked at the rim.
    const i32 steps = std::max(1, static_cast<i32>(std::ceil(part / 0.1f)));
    for (i32 i = 0; i < steps; ++i)
        line(out(part * static_cast<f32>(i) / static_cast<f32>(steps)),
             out(part * static_cast<f32>(i + 1) / static_cast<f32>(steps)), IM_COL32(148, 186, 245, 235), 3.0f);
    line(foot, head, IM_COL32(148, 186, 245, 220), 2.0f);
}

} // namespace

u32 ElementOverlay::TargetsHeld(edit::EditSession& session, edit::MeshLevel level) {
    // Border loops at the Border level, runs of touching edges at the Edge
    // level (what Stitch pairs), else elements: what a second pick adds.
    if (level != edit::MeshLevel::Border && level != edit::MeshLevel::Edge)
        return static_cast<u32>(session.ElementPicks().CountAt(level).first);
    if (level == edit::MeshLevel::Edge && draft_.tool == edit::ToolId::Bridge)
        return edit::BridgeSidesHeld(Scope(session));
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (level == edit::MeshLevel::Edge) {
        u32 runs = 0;
        for (u32 m = 0; m < offered_.size(); ++m) {
            const edit::ElementSelection* picks = session.ElementPicks().Find(m);
            const edit::PreparedMesh* view = offered_[m] && picks ? Views(session).Of(m) : nullptr;
            if (!view)
                continue;
            const wem::Mesh& seen = view->View(model, m);
            if (!seen.hasConnectivity())
                continue;
            const wem::geom::Topology& topology = seen.topology();
            std::unordered_map<u32, u32> parent;
            const auto root = [&](u32 p) {
                parent.try_emplace(p, p);
                while (parent[p] != p)
                    p = parent[p] = parent[parent[p]];
                return p;
            };
            for (const u32 e : picks->edges.Items()) {
                if (e >= topology.edgeCount())
                    continue;
                const wem::geom::HalfedgeId h = topology.halfedge(wem::geom::EdgeId(e), 0);
                const u32 a = root(view->points.pointOfVertex(topology.from(h).value()));
                const u32 b = root(view->points.pointOfVertex(topology.to(h).value()));
                if (a != b)
                    parent[a] = b;
            }
            for (const auto& [p, up] : parent)
                runs += p == up ? 1u : 0u;
        }
        return runs;
    }
    u32 loops = 0;
    for (u32 m = 0; m < offered_.size(); ++m) {
        const edit::ElementSelection* picks = session.ElementPicks().Find(m);
        const edit::PreparedMesh* view = offered_[m] && picks ? Views(session).Of(m) : nullptr;
        if (!view)
            continue;
        const wem::Mesh& seen = view->View(model, m);
        if (!seen.hasConnectivity())
            continue;
        std::vector<u8> taken(seen.topology().edgeCount(), 0);
        for (const u32 e : picks->borders.Items()) {
            if (e >= taken.size() || taken[e])
                continue;
            ++loops;
            for (const u32 other : wem::geom::BorderLoop(seen, view->points, wem::geom::EdgeId(e)).edges)
                if (other < taken.size())
                    taken[other] = 1;
        }
    }
    return loops;
}

bool ElementOverlay::HaveTarget(const edit::EditSession& session) const {
    const edit::MeshLevel level = session.Level();
    // A whole-mesh tool runs over every offered mesh, so its first step is
    // always answered; there is nothing to point at up there anyway.
    if (level == edit::MeshLevel::Mesh)
        return true;
    // Only what a tool can run on: a hidden or frozen mesh's picks are no
    // target, and the tool asks for one rather than refusing (SEL-3).
    const edit::ElementSelections& picks = session.ElementPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < offered_.size(); ++m)
        if (offered_[m] && !picks.meshes[m].At(level).Empty())
            return true;
    return false;
}

edit::MeshLevel ElementOverlay::HoverLevel(edit::MeshLevel level) const {
    if (pickingAim_)
        return aimHoverEdge_ ? edit::MeshLevel::Edge : edit::MeshLevel::Polygon;
    if (draft_.tool == edit::ToolId::None || edit::Done(draft_))
        return level;
    switch (edit::PickOf(draft_.tool, edit::StepAt(draft_), draft_.level)) {
    case edit::PickKind::Vertex:
        return edit::MeshLevel::Vertex;
    case edit::PickKind::Edge:
    case edit::PickKind::Ring:
        return edit::MeshLevel::Edge;
    case edit::PickKind::Border:
        return edit::MeshLevel::Border;
    case edit::PickKind::Polygon:
        return edit::MeshLevel::Polygon;
    // A cut takes a vertex if there is one under the pointer and an edge
    // otherwise, and the pick does not say which it was: telling them apart
    // needs a kind on `ElementPick`, which is S5's to add.
    case edit::PickKind::VertexOrEdge:
    case edit::PickKind::Diagonal:
    // A whole mesh is drawn as wire by its own pick.
    case edit::PickKind::Mesh:
    case edit::PickKind::None:
        break;
    }
    return level;
}

void ElementOverlay::SyncDraft(edit::EditSession& session) {
    // A tool waiting for a pick of its own IS the tool in hand: nothing else is
    // running yet, so there is nothing to derive it from. A level change under
    // it puts it down, because its steps were chosen for the old one.
    if (stepping_) {
        if (draft_.tool == edit::ToolId::None || draft_.level != session.Level())
            StopSteps();
        return;
    }
    // Which tool is actually in hand. A preview outranks an armed tool, which
    // outranks a click mode, because that is the order `Build` runs them in.
    const edit::LiveGesture* live = OpenTool(session);
    edit::ToolId running = edit::ToolId::None;
    if (live && live->tool != edit::LiveTool::Move)
        running = edit::ToolOf(live->tool, live->level);
    else if (armed_ != edit::ToolId::None)
        running = armed_;
    else
        switch (clickMode_) {
        case ClickMode::TargetWeld:
            running = edit::ToolId::TargetWeld;
            break;
        case ClickMode::Turn:
            running = edit::ToolId::Turn;
            break;
        case ClickMode::EditTriangulation:
            running = edit::ToolId::EditTriangulation;
            break;
        case ClickMode::InsertVertex:
            running = edit::ToolId::InsertVertex;
            break;
        case ClickMode::LoopCut:
            running = edit::ToolId::LoopCut;
            break;
        case ClickMode::Cut:
            running = edit::ToolId::Cut;
            break;
        case ClickMode::CreatePolygon:
            running = edit::ToolId::CreatePolygon;
            break;
        // A selection tool, with its own steps (`PathStepKey`).
        case ClickMode::Path:
        case ClickMode::None:
            break;
        }
    if (running == edit::ToolId::None) {
        draft_ = {};
        return;
    }
    if (draft_.tool != running || draft_.level != session.Level())
        draft_ = edit::BeginDraft(running, session.Level(), HaveTarget(session));

    // Each old shape keeps its own progress, so read it into the draft rather
    // than have two notions of which step is open. From S3 this turns round --
    // the draft leads and the tool follows it.
    // An open preview means every pick was answered -- Hinge's edge included,
    // which the derived draft would otherwise still be asking for while the
    // angle is already on screen (§3.8).
    // Cut's chain is open from its first click and never advances, so walking
    // it here would never end.
    if (live && live->tool != edit::LiveTool::Move && live->tool != edit::LiveTool::Cut)
        while (!edit::Done(draft_) && (IsPickStep(edit::StepAt(draft_)) || PokeWhere(draft_)))
            edit::Advance(draft_);
    if (clickMode_ == ClickMode::TargetWeld && clickElement_ == ~0u &&
        edit::StepAt(draft_) == edit::MeshStep::Second)
        edit::Back(draft_);
    if (clickElement_ != ~0u &&
        (clickMode_ == ClickMode::TargetWeld || clickMode_ == ClickMode::EditTriangulation) &&
        edit::StepAt(draft_) == edit::MeshStep::Target)
        edit::Advance(draft_);
    draft_.chaining = (clickMode_ == ClickMode::Cut && cutting_) ||
                      (clickMode_ == ClickMode::CreatePolygon && !polygonCorners_.empty());
}

void ElementOverlay::DrawStepHint(ImDrawList* dl) const {
    (void)dl;
    // Its degrees are read there while the cylinder or a direction is in hand.
    if (circleDrag_.on || aimDrag_.on)
        return;
    if (SwiftArmed()) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), refusal_ ? Refusal().c_str() : i18n::tr("edit.mesh.swift"),
                            refusal_ ? ui::kPointerRefused : ui::PointerWaiting(), i18n::tr("edit.mesh.right.exit"));
        return;
    }
    if (const char* step = PathStepKey()) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr(pathRefused_ ? "edit.mesh.path.invalid" : step),
                            pathRefused_ ? ui::kPointerRefused : ui::PointerWaiting(), i18n::tr("edit.mesh.right.exit"));
        return;
    }
    // The lattice has no steps: its points are picked and moved until Apply.
    if (latticeOpen_) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr("edit.mesh.step.lattice"),
                            ui::PointerWaiting(), i18n::tr("edit.mesh.right.cancel"));
        return;
    }
    // Mirror and Symmetrize wait on the gizmo as Slice does, and Enter is what
    // mirrors; Make Planar too, once it has what it flattens.
    if (armed_ == edit::ToolId::MakePlanar && !stepping_) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr("edit.mesh.step.planar"),
                            ui::PointerWaiting(), i18n::tr("edit.mesh.right.exit"));
        return;
    }
    if (armed_ == edit::ToolId::Symmetry) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr("edit.mesh.step.symmetry"),
                            ui::PointerWaiting(), i18n::tr("edit.mesh.right.exit"));
        return;
    }
    if (armed_ == edit::ToolId::Mirror || armed_ == edit::ToolId::Symmetrize) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr("edit.mesh.step.mirror"),
                            ui::PointerWaiting(), i18n::tr("edit.mesh.right.exit"));
        return;
    }
    // Slice has no steps to name, and a plane waiting on the gizmo does not
    // say by itself that Enter cuts.
    if (armed_ == edit::ToolId::Slice && !stepping_) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr("edit.mesh.step.slice"),
                            ui::PointerWaiting(), i18n::tr("edit.mesh.right.exit"));
        return;
    }
    if (pickingAim_) {
        const char* step = draft_.tool == edit::ToolId::Circularize ? "edit.mesh.step.circle.axis" : "edit.mesh.step.direction";
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr(step),
                            ui::PointerWaiting(), i18n::tr("edit.mesh.right.back"));
        return;
    }
    if (PlacingPivot()) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), i18n::tr("edit.mesh.pivot.placing"), ui::PointerWaiting());
        return;
    }
    if (draft_.tool == edit::ToolId::None || edit::Done(draft_))
        return;
    if (refusal_ && (clickMode_ == ClickMode::Turn || clickMode_ == ClickMode::TargetWeld || CutArmed() ||
                     PolygonArmed() || (stepping_ && draft_.tool == edit::ToolId::Conform))) {
        ui::DrawPointerHint(ImGui::GetForegroundDrawList(), Refusal().c_str(),
                            ui::kPointerRefused);
        return;
    }
    // On the FOREGROUND list, above the caddy. The caddy opens beside the
    // selection and the pointer is usually right there, so on the overlay's own
    // list the one line telling you what to click was drawn underneath the box
    // -- and the box is the thing you can move.
    // Create's drag says what letting go does.
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const bool shape = draft_.tool == edit::ToolId::Primitive;
    ui::DrawPointerHint(fg, i18n::tr(shape && primitiveDrag_ && primitiveDragged_ ? "edit.mesh.step.release"
                                                                                  : edit::StepKey(draft_)),
                        ui::PointerWaiting(), i18n::tr(edit::RightClickKey(draft_)));
    // And the size it is setting, on a plate just above the pointer, where the
    // eye already is.
    if (shape)
        ui::DrawPointerReadout(fg, primitiveReadout_.c_str());
    // What a key or the wheel has just said stands in its place.
    else if (edit::ShapeOf(draft_.tool) && ImGui::GetTime() >= settingSaidUntil_)
        ui::DrawPointerReadout(fg, measureReadout_.c_str());
    else if ((Constructs(draft_.tool) || draft_.tool == edit::ToolId::Extrude ||
              draft_.tool == edit::ToolId::ExtrudeBorder || draft_.tool == edit::ToolId::Inset ||
              draft_.tool == edit::ToolId::Poke) &&
             !IsPickStep(edit::StepAt(draft_)) && !measureReadout_.empty())
        ui::DrawPointerReadout(fg, measureReadout_.c_str());
}

// None of them asks a question: each either opens a preview Esc cancels or
// writes one journal entry Ctrl+Z takes back. That is what §5.2's older rule --
// "a key that opens a question is a key pressed by accident" -- guarded, and it
// still holds. A key at a level that has no such tool does nothing at all,
// rather than acting at another level (the wheel's rule for a sector that
// cannot fire, EDIT_MODE_WHEEL_PLAN.md §6).
std::span<const MeshToolKey> MeshToolKeys() {
    using L = edit::MeshLevel;
    using T = edit::ToolId;
    using hotkeys::Hotkey;
    constexpr auto bit = [](L level) { return static_cast<u8>(1u << static_cast<u8>(level)); };
    constexpr u8 kMesh = bit(L::Mesh);
    constexpr u8 kVertex = bit(L::Vertex);
    constexpr u8 kEdge = bit(L::Edge);
    constexpr u8 kBorder = bit(L::Border);
    constexpr u8 kPolygon = bit(L::Polygon);
    constexpr u8 kElements = static_cast<u8>(kVertex | kEdge | kBorder | kPolygon);
    static constexpr MeshToolKey kKeys[] = {
        {Hotkey::Inset, static_cast<u8>(kEdge | kBorder | kPolygon), T::Inset},
        {Hotkey::Cut, static_cast<u8>(kVertex | kEdge | kPolygon), T::Cut},
        {Hotkey::Connect, static_cast<u8>(kVertex | kEdge), T::Connect},
        {Hotkey::Weld, static_cast<u8>(kVertex | kBorder), T::Weld},
        // One key makes a face out of what is selected, which is Cap on a
        // border loop and Create Polygon on loose border vertices.
        {Hotkey::MakeFace, kBorder, T::Cap},
        {Hotkey::MakeFace, kVertex, T::CreatePolygon},
        // Remove deletes what the level is, as Blender's X does: the ring
        // closed at the Vertex and Edge levels, the hole left at the Polygon
        // level. Del is 3ds Max's Delete at every level: the polygons the
        // selection is in go, leaving a hole.
        {Hotkey::Remove, static_cast<u8>(kVertex | kEdge), T::Remove},
        {Hotkey::Remove, kPolygon, T::Delete},
        {Hotkey::Delete, static_cast<u8>(kVertex | kEdge | kBorder | kPolygon), T::Delete},
        {Hotkey::Detach, kPolygon, T::Detach},
        {Hotkey::Extrude, static_cast<u8>(kEdge | kBorder), T::ExtrudeBorder},
        {Hotkey::Extrude, kPolygon, T::Extrude},
        // At the Mesh level the same key duplicates the selected MESHES (§7.5):
        // one key, one command, whatever the level is about.
        {Hotkey::Duplicate, static_cast<u8>(kMesh | kPolygon), T::Duplicate},
        {Hotkey::TargetWeld, static_cast<u8>(kVertex | kBorder), T::TargetWeld},
        {Hotkey::Flip, kPolygon, T::Flip},
        {Hotkey::ToQuads, static_cast<u8>(kMesh | kPolygon), T::ToQuads},
        // Every level: the edges form, the border loops form and §3.16's
        // two-polygons form are one call (`RunBridge`).
        {Hotkey::Bridge, static_cast<u8>(kEdge | kBorder | kPolygon), T::Bridge},
        {Hotkey::Chamfer, static_cast<u8>(kVertex | kEdge), T::Chamfer},
        {Hotkey::LoopCut, kEdge, T::LoopCut},
        {Hotkey::Hinge, kPolygon, T::Hinge},
        {Hotkey::Collapse, static_cast<u8>(kVertex | kEdge | kPolygon), T::Collapse},
        {Hotkey::InsertVertex, kEdge, T::InsertVertex},
        {Hotkey::Divide, kEdge, T::Divide},
        {Hotkey::Turn, kEdge, T::Turn},
        {Hotkey::Hard, kEdge, T::Hard},
        {Hotkey::Soft, kEdge, T::Soft},
        {Hotkey::Slice, static_cast<u8>(kMesh | kPolygon), T::Slice},
        {Hotkey::Symmetrize, static_cast<u8>(kMesh | kPolygon), T::Symmetrize},
        {Hotkey::Symmetry, static_cast<u8>(kMesh | kVertex | kEdge | kBorder | kPolygon), T::Symmetry},
        {Hotkey::MakePlanar, static_cast<u8>(kVertex | kEdge | kPolygon), T::MakePlanar},
        {Hotkey::Primitive, static_cast<u8>(kMesh | kPolygon), T::Primitive},
        {Hotkey::ToPolygons, static_cast<u8>(kMesh | kPolygon), T::ToPolygons},
        {Hotkey::EditTriangulation, kPolygon, T::EditTriangulation},
        {Hotkey::Triangulate, static_cast<u8>(kMesh | kPolygon), T::Triangulate},
        {Hotkey::Retriangulate, static_cast<u8>(kMesh | kPolygon), T::Retriangulate},
        {Hotkey::ControlGizmo, static_cast<u8>(kMesh | kVertex | kEdge | kBorder | kPolygon), T::ControlGizmo},
        {Hotkey::Mirror, kMesh, T::Mirror},
        {Hotkey::MeshRelax, kElements, T::Relax},
        {Hotkey::MeshSetFlow, static_cast<u8>(kVertex | kEdge), T::SetFlow},
        {Hotkey::MeshConform, kElements, T::Conform},
        {Hotkey::MeshStraighten, static_cast<u8>(kVertex | kEdge), T::Straighten},
        {Hotkey::MeshSpaceEvenly, kElements, T::SpaceEvenly},
        {Hotkey::MeshCircularize, kElements, T::Circularize},
        {Hotkey::MeshSolidify, kPolygon, T::Solidify},
    };
    return kKeys;
}

hotkeys::Hotkey MeshToolHotkey(edit::ToolId tool, edit::MeshLevel level) {
    for (const MeshToolKey& k : MeshToolKeys())
        if (k.tool == tool && (k.levels & (1u << static_cast<u8>(level))) != 0)
            return k.hotkey;
    return hotkeys::Hotkey::Count;
}

void ElementOverlay::StartToolById(edit::ToolId tool) {
    switch (tool) {
    case edit::ToolId::Extrude:
    case edit::ToolId::ExtrudeBorder:
        Extrude();
        break;
    case edit::ToolId::Inset:
        Inset();
        break;
    case edit::ToolId::Poke:
        Poke();
        break;
    case edit::ToolId::Hinge:
        Hinge();
        break;
    case edit::ToolId::Chamfer:
        Chamfer();
        break;
    case edit::ToolId::Weld:
        Weld();
        break;
    case edit::ToolId::TargetWeld:
        ArmTargetWeld();
        break;
    case edit::ToolId::LoopSegment:
    case edit::ToolId::Connect:
        Connect();
        break;
    case edit::ToolId::LoopCut:
        ArmLoopCut();
        break;
    case edit::ToolId::InsertVertex:
        ArmInsertVertex();
        break;
    case edit::ToolId::Divide:
        Divide();
        break;
    case edit::ToolId::Cut:
        ArmCut();
        break;
    case edit::ToolId::Turn:
        ArmTurn();
        break;
    case edit::ToolId::EditTriangulation:
        ArmEditTriangulation();
        break;
    case edit::ToolId::Slice:
        Slice();
        break;
    case edit::ToolId::Symmetrize:
        Symmetrize();
        break;
    case edit::ToolId::Symmetry:
        Symmetry();
        break;
    case edit::ToolId::MakePlanar:
        MakePlanar();
        break;
    case edit::ToolId::ToQuads:
        ToQuads();
        break;
    case edit::ToolId::ToPolygons:
        ToPolygons();
        break;
    case edit::ToolId::Retriangulate:
        Retriangulate();
        break;
    case edit::ToolId::Triangulate:
        Triangulate();
        break;
    case edit::ToolId::Detach:
        DetachToNewMesh();
        break;
    case edit::ToolId::Duplicate:
        Duplicate();
        break;
    case edit::ToolId::Bridge:
    case edit::ToolId::Bevel:
    case edit::ToolId::Array:
    case edit::ToolId::GridFill:
    case edit::ToolId::Stitch:
    case edit::ToolId::Relax:
    case edit::ToolId::SetFlow:
    case edit::ToolId::Conform:
    case edit::ToolId::Straighten:
    case edit::ToolId::SpaceEvenly:
    case edit::ToolId::Circularize:
    case edit::ToolId::Solidify:
        StartTool(tool);
        break;
    case edit::ToolId::Primitive:
        Primitive(armedKind_);
        break;
    case edit::ToolId::ControlGizmo:
        ControlGizmo();
        break;
    case edit::ToolId::Mirror:
        Mirror();
        break;
    case edit::ToolId::Boolean:
        if (edit::EditSession* session = ctx_.app.Edit().Session())
            Boolean(session->ElementToolState().booleanOp);
        break;
    case edit::ToolId::Cap:
        Cap();
        break;
    case edit::ToolId::Flip:
        Flip();
        break;
    case edit::ToolId::Delete:
        Delete();
        break;
    case edit::ToolId::Collapse:
        Collapse();
        break;
    case edit::ToolId::Remove:
        Remove();
        break;
    case edit::ToolId::CreatePolygon:
        CreatePolygon();
        break;
    case edit::ToolId::Hard:
        Sharpen(true);
        break;
    case edit::ToolId::Soft:
        Sharpen(false);
        break;
    case edit::ToolId::None:
    case edit::ToolId::Count:
        break;
    }
}

void ElementOverlay::StopSteps() {
    stepping_ = false;
    draft_ = {};
    hovered_ = {};
    primitiveDrag_ = false;
    measurePress_ = false;
    measureReadout_.clear();
    pickingAim_ = false;
}

ElementOverlay::ToolPlace ElementOverlay::PlaceNow(const edit::EditSession* session) const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    ToolPlace place;
    place.document = ctx_.app.Documents().Active();
    place.session = session;
    place.mode = static_cast<u8>(state.mode);
    place.workspace = static_cast<u8>(state.workspace);
    place.level = session ? static_cast<u8>(session->Level()) : u8{0};
    return place;
}

void ElementOverlay::PutDownTool() {
    afterSettle_ = nullptr; // a key held for one place's views
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->State<edit::TransformPivot>().picking = false;
    StopSteps();
    Disarm();
    clickMode_ = ClickMode::None;
    clickElement_ = ~0u;
    cutting_ = false;
    cutHasSegments_ = false;
    cutSteps_.clear();

    cutGeneration_ = ~0u;
    paintingTurns_ = weldPressed_ = false;
    previewKey_ = {};
    cutFrom_ = {};
    cutMesh_ = wem::kInvalidIndex;
    polygonCorners_.clear();
    polygonRefusal_ = nullptr;
}

void ElementOverlay::PickGizmo(edit::TransformTool tool) {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Gizmo().tool = tool;
    if (clickMode_ == ClickMode::None)
        return;
    if (CutArmed())
        ApplyGesture();
    else
        PutDownTool();
    refusal_ = nullptr;
}

void ElementOverlay::StartTool(edit::ToolId tool) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // Starting a tool is a start like any other, so it settles what was open.
    session->Settle();
    refusal_ = nullptr;
    session->State<edit::TransformPivot>().picking = false;
    // And it is the one tool in hand (DRF-2): another one's plane, steps or
    // clicks go down first. The armed tool pressed again is its Apply, which
    // `ArmTool` runs.
    if (armed_ != tool)
        Disarm();
    if (draft_.tool != tool)
        StopSteps();
    clickMode_ = ClickMode::None;
    place_ = PlaceNow(session);
    const edit::MeshLevel level = session->Level();
    if (!edit::RunsAt(tool, level)) {
        StopSteps();
        return;
    }
    // A plane or a shape placed in space would be placed in the rest's, where
    // nothing on screen stands while the view is posed (mesh_pose.h); a shape
    // worked out from the rest would not be the one in sight.
    if ((PlacesInSpace(tool) || edit::ShapeOf(tool)) && SyncedPose(*session)) {
        StopSteps();
        Show({.viewer = edit::ViewerRefusal::Posed});
        return;
    }
    // A construction tool pressed again while its numbers are up builds, as
    // any armed tool does.
    if (Constructs(tool) && armed_ == tool) {
        ApplyArmed();
        StopSteps();
        return;
    }
    // Create is placed in the viewport too, and stepped out there (UX §7.6) --
    // at every level, the Mesh level included. It is the one tool of this
    // overlay that runs up there, because a shape is made rather than changed
    // and so needs none of the views the rest of it stands down without.
    if (tool == edit::ToolId::Primitive) {
        ArmTool(tool); // the box, its caddy, and the shape seeded at the gizmo
        draft_ = edit::BeginDraft(tool, level, HaveTarget(*session), armedKind_);
        stepping_ = true;
        return;
    }
    // Mirror stays armed at the Mesh level, the one tool besides Create that
    // does: its plane and the reflection are drawn over the selected meshes
    // until Apply. With nothing selected there is nothing to reflect.
    if (tool == edit::ToolId::Mirror) {
        if (session->MeshPicks().Empty()) {
            Show({.model = wem::geom::ModelRefusal::EmptySelection});
            return;
        }
        ArmTool(tool);
        return;
    }
    // A plane is placed in the viewport: up at once where the caddy's choices
    // put it, the gizmo moving it, Apply running the tool. At the Mesh level
    // Slice stays the press it has always been (`ArmTool`).
    if (PlaneTool(tool)) {
        // Make Planar asks for what it flattens when nothing is selected, and
        // Symmetrize for a mesh to mirror (SYM-7); the plane goes up once it
        // is picked (`FinishDraft`). Slice has no step at all.
        if (level != edit::MeshLevel::Mesh && armed_ != tool) {
            draft_ = edit::BeginDraft(tool, level, HaveTarget(*session));
            if (!edit::Done(draft_)) {
                Disarm();
                stepping_ = true;
                return;
            }
        }
        ArmTool(tool); // the plane, its preview and the caddy
        return;
    }
    // Where the last cylinder stood was the last selection's.
    if (tool == edit::ToolId::Circularize)
        edit::ReleaseCircle(session->ElementToolState().shape);
    draft_ = edit::BeginDraft(tool, level, HaveTarget(*session));
    // Bridge joins border edges, so other edges selected answer nothing.
    if (tool == edit::ToolId::Bridge && level == edit::MeshLevel::Edge && TargetsHeld(*session, level) == 0)
        draft_ = edit::BeginDraft(tool, level, false);
    // Bridge joins TWO loops (or two polygons), so a selection that already
    // holds both answers its second step as well -- which is how it has always
    // been pressed. One loop of many edges is one, and asks for the second
    // (BRG-1). A second pick that is the tool's own is never the selection's.
    if (!edit::Done(draft_) && edit::StepAt(draft_) == edit::MeshStep::Second &&
        !edit::PickAnswersTool(tool, edit::MeshStep::Second) && TargetsHeld(*session, level) >= 2)
        edit::Advance(draft_);
    if (!AnswerConformMesh(*session))
        return;
    // The steps run the whole tool, picks and values both; Apply builds.
    if (Constructs(tool)) {
        stepping_ = true;
        if (!edit::Done(draft_) && !IsPickStep(edit::StepAt(draft_)))
            OpenMeasureStep(*session);
        return;
    }
    // With nothing selected the tool asks for what it works on rather than
    // refusing with "Select something first" (UX §1.2). Poke asks where its
    // tip stands before its gesture opens.
    if (!edit::Done(draft_) && (IsPickStep(edit::StepAt(draft_)) || PokeWhere(draft_))) {
        stepping_ = true;
        return;
    }
    stepping_ = false;
    if (edit::Done(draft_)) {
        const edit::ToolId settled = draft_.tool;
        StopSteps();
        RunFinishedTool(*session, settled);
        return;
    }
    BeginDraftTool(*session, draft_.tool, draft_.level);
}

bool ElementOverlay::SelectPick(edit::EditSession& session, const edit::ElementPick& pick,
                                edit::MeshLevel level, bool add) {
    const edit::PreparedMesh* view = pick.Hit() ? Views(session).Of(pick.mesh) : nullptr;
    if (!view)
        return false;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<u32> elements =
        edit::ElementsOfPick(level, pick.element, view->View(model, pick.mesh), view->points);
    // Exactly what a plain click does: the level emptied everywhere once, then
    // this mesh's share added (§4.3). A second pick keeps the first, which is
    // what a Shift-click does and what a bridge between two loops needs.
    edit::ElementSelections& picks = session.ElementPicksToChange();
    if (!add)
        picks.ClearAt(level);
    if (!edit::CombineElements(picks.Of(pick.mesh), level,
                               add ? edit::SelectCombine::Add
                                   : edit::PerMeshCombine(edit::SelectCombine::Replace),
                               elements))
        return false;
    picks.primaryMesh = pick.mesh;
    picks.primaryElement = elements.empty() ? wem::kInvalidIndex : elements.front();
    return true;
}

bool ElementOverlay::BeginDraftTool(edit::EditSession& session, edit::ToolId tool,
                                    edit::MeshLevel level) {
    refusal_ = nullptr;
    const edit::ElementTools& tools = session.ElementToolState();
    if (const auto shape = edit::ShapeOf(tool)) {
        const bool refused = PlanShape(session, level, *shape);
        // The mesh, or the way to it, would not do: the step that asks for one,
        // with the panel's rows beside it.
        if (refused && tool == edit::ToolId::Conform && draft_.tool == tool &&
            edit::Back(draft_) == edit::MeshBack::Step)
            stepping_ = true;
        return refused;
    }
    switch (tool) {
    case edit::ToolId::Extrude:
        return Show(edit::BeginExtrude(Scope(session), level, edit::ExtrudeParamsOf(tools)));
    case edit::ToolId::ExtrudeBorder:
        return Show(edit::BeginExtrudeBorder(Scope(session), level, edit::EdgeExtrudeParamsOf(tools)));
    case edit::ToolId::Inset:
        return Show(level == edit::MeshLevel::Polygon
                        ? edit::BeginInset(Scope(session), level, edit::InsetParamsOf(tools))
                        : edit::BeginInsetEdges(Scope(session), level, edit::EdgeInsetParamsOf(tools)));
    case edit::ToolId::Poke:
        return Show(edit::BeginPoke(Scope(session), level, edit::PokeParamsOf(tools)));
    // The hinge is the draft's second pick, which answered the tool and not
    // the selection (`PickAnswersTool`), in the mesh that pick landed in.
    case edit::ToolId::Hinge:
        return Show(edit::BeginHinge(Scope(session), level, draft_.mesh, draft_.second));
    case edit::ToolId::Chamfer:
        return Show(edit::BeginChamfer(Scope(session), level, edit::ChamferParamsOf(tools, level)));
    // These wear a ring, a row of ticks or a caddy rather than a gesture, and
    // the armed path is what draws them. The target step is what they were
    // missing, not a new way of running.
    case edit::ToolId::Weld:
    case edit::ToolId::Divide:
    case edit::ToolId::ToPolygons:
    case edit::ToolId::Detach:
        ArmTool(tool);
        return true;
    default:
        return false;
    }
}

void ElementOverlay::RunFinishedTool(edit::EditSession& session, edit::ToolId tool) {
    (void)session;
    switch (tool) {
    case edit::ToolId::Detach:
        ArmTool(tool);
        break;
    case edit::ToolId::ControlGizmo:
        BeginControlGizmo(session);
        break;
    case edit::ToolId::Collapse:
    case edit::ToolId::Remove:
    case edit::ToolId::Delete:
    case edit::ToolId::Cap:
    case edit::ToolId::Flip:
    case edit::ToolId::Duplicate:
    case edit::ToolId::CreatePolygon:
    case edit::ToolId::Hard:
    case edit::ToolId::Soft:
        refusal_ = nullptr;
        RunPress(session, tool);
        break;
    default:
        break;
    }
}

bool ElementOverlay::CameraInDocument(edit::EditSession& session, Vector3f& ahead, Vector3f& up) const {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return false;
    const Matrix44f toDoc =
        Matrix44f::inverse(edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space));
    ahead = ::whiteout::transform_normal(camera_.forward, toDoc);
    up = ::whiteout::transform_normal(camera_.up, toDoc);
    return ahead.length_squared() > 1e-12f && up.length_squared() > 1e-12f;
}

bool ElementOverlay::AimPlaneStep(edit::EditSession& session, edit::MeshStep step, bool blocked) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (blocked || !actor || !ImGui::IsMousePosValid())
        return false;
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                      session.Document().space);
    const Matrix44f toDoc = Matrix44f::inverse(toRender);
    Vector3f ahead = ::whiteout::transform_normal(camera_.forward, toDoc);
    Vector3f up = ::whiteout::transform_normal(camera_.up, toDoc);
    if (ahead.length_squared() < 1e-12f || up.length_squared() < 1e-12f)
        return false;
    ahead = ahead.normalized();
    up = up.normalized();
    const ImVec2 px = ImGui::GetIO().MousePos;
    Vector3f at;

    if (step == edit::MeshStep::Where) {
        // The first point of the cut, taken on the screen's own plane through
        // wherever the plane stands now. Its depth hardly matters: the plane the
        // Aim step builds runs along the view, so it passes through the pointer
        // whatever depth this lands at.
        if (!RayMeetsPlane(camera_, px, toDoc, armedPlane_.origin, ahead, &at))
            return false;
        armedPlane_.origin = at;
        // Edge-on to the view until it is aimed, so the picture is a line
        // through the pointer rather than a slab across the screen.
        const Vector3f normal = cross(ahead, up);
        if (normal.length_squared() > 1e-12f)
            SetPlaneNormal(armedPlane_, normal.normalized());
        return true;
    }
    // Aim: the plane holds the fixed point, the view direction, and the line
    // from that point to the pointer -- which is the cut drawn on the surface.
    if (!RayMeetsPlane(camera_, px, toDoc, armedPlane_.origin, ahead, &at))
        return false;
    const Vector3f along = at - armedPlane_.origin;
    if (along.length_squared() < 1e-10f)
        return false;
    const Vector3f normal = cross(ahead, along.normalized());
    if (normal.length_squared() < 1e-12f)
        return false;
    SetPlaneNormal(armedPlane_, normal.normalized());
    return true;
}

bool ElementOverlay::PrimitiveRayAt(edit::EditSession& session, edit::PrimitiveRay* ray) const {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor || !ImGui::IsMousePosValid())
        return false;
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                      session.Document().space);
    const Matrix44f toDoc = Matrix44f::inverse(toRender);
    Vector3f from{0, 0, 0};
    Vector3f along{0, 0, 1};
    tools::ScreenToRay(camera_, ImGui::GetIO().MousePos, &from, &along);
    const auto heading = [&](const Vector3f& v, const Vector3f& fallback) {
        const Vector3f d = ::whiteout::transform_normal(v, toDoc);
        return d.length_squared() > 1e-12f ? d.normalized() : fallback;
    };
    ray->origin = ::whiteout::transform_point(from, toDoc);
    ray->direction = heading(along, Vector3f{0, 0, -1});
    ray->forward = heading(camera_.forward, Vector3f{0, 0, -1});
    ray->up = heading(camera_.up, Vector3f{0, 0, 1});
    return true;
}

bool ElementOverlay::AimPrimitiveStep(edit::EditSession& session, edit::MeshStep step, bool blocked) {
    edit::PrimitiveRay ray;
    if (blocked || !PrimitiveRayAt(session, &ray))
        return false;
    // The Transform group's snap, turned the other way while Ctrl is held -- the
    // node editor's rule for its own creation steps, so one hand learns one
    // thing.
    const edit::TransformOptions& options = session.Gizmo();
    const f32 snap = options.snapTranslate != ImGui::GetIO().KeyCtrl
                         ? std::max(options.translateStep, 0.001f)
                         : 0.0f;
    // Whatever the caddy's Size row says is the shape's before the step runs,
    // so a number typed into the box is not thrown away by the next frame of a
    // step that is not measuring it. The step then overwrites the ones it owns.
    // A typed height has to reach `rise`, which is what carries its SIGN.
    edit::ElementTools& tools = session.ElementToolState();
    if (std::abs(tools.primitiveSize.z - primitive_.size.z) > 1e-6f)
        primitive_.rise = (primitive_.rise < 0.0f ? -2.0f : 2.0f) * tools.primitiveSize.z;
    primitive_.size = tools.primitiveSize;
    if (!edit::AimPrimitive(primitive_, step, ray, snap))
        return false;
    WritePrimitive(session);
    return true;
}

void ElementOverlay::WritePrimitive(edit::EditSession& session) {
    // One answer, written where the readers already look: the caddy's Size
    // row, `DrawPrimitive` and `ApplyArmed` read `primitiveSize` and the armed
    // plane's origin. So the shape on screen, the numbers in the box and the
    // mesh that gets made cannot disagree.
    session.ElementToolState().primitiveSize = primitive_.size;
    armedPlane_.origin = edit::PrimitiveCentre(primitive_);
}

void ElementOverlay::FinishDraft(edit::EditSession& session) {
    // Make Planar's one step is what it flattens: answered, its plane goes up
    // over that for the gizmo and the caddy, and Apply is what flattens.
    if (draft_.tool == edit::ToolId::MakePlanar || draft_.tool == edit::ToolId::Symmetrize) {
        const edit::ToolId tool = draft_.tool;
        StopSteps();
        armed_ = edit::ToolId::None; // so ArmTool places rather than applying
        ArmTool(tool);
        return;
    }
    // Create's steps wrote the place and the size that `ApplyArmed` builds
    // from, so finishing them is Apply; a construction tool's the same.
    if (PlaneTool(draft_.tool) || draft_.tool == edit::ToolId::Primitive || Constructs(draft_.tool)) {
        ApplyArmed();
        StopSteps();
        Disarm();
        return;
    }
    // Everything else whose only step was its target: the tool is run now that
    // it has one. The draft goes first, because running is allowed to start
    // something of its own.
    const edit::ToolId tool = draft_.tool;
    StopSteps();
    RunFinishedTool(session, tool);
}

void ElementOverlay::CloseStep(edit::EditSession& session) {
    if (edit::Advance(draft_)) {
        FinishDraft(session);
        return;
    }
    if (Constructs(draft_.tool)) {
        if (!IsPickStep(edit::StepAt(draft_)))
            OpenMeasureStep(session);
        return;
    }
    if (!AnswerConformMesh(session))
        return;
    switch (edit::StepAt(draft_)) {
    case edit::MeshStep::Amount:
    case edit::MeshStep::Segments:
    case edit::MeshStep::Slide:
        // The gesture is the step from here: its handle, its caddy and
        // `RunPreview` are what run it.
        stepping_ = false;
        BeginDraftTool(session, draft_.tool, draft_.level);
        break;
    case edit::MeshStep::Base:
    case edit::MeshStep::Radius:
    case edit::MeshStep::Rise: {
        // A height is measured from where the pointer stood when its step
        // opened, so the step is told that before its first frame -- otherwise
        // the shape jumps to whatever the screen's up read at the base.
        edit::PrimitiveRay ray;
        if (PrimitiveRayAt(session, &ray))
            edit::OpenPrimitiveStep(primitive_, edit::StepAt(draft_), ray);
        WritePrimitive(session);
        break;
    }
    default:
        break; // another pick, or the plane's second half
    }
}

bool ElementOverlay::RunPickStep(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    (void)dl;
    const edit::MeshLevel level = draft_.level;
    const edit::PickKind kind = edit::PickOf(draft_.tool, edit::StepAt(draft_), level);

    // A right CLICK takes the step back, and with nothing to take back it puts
    // the tool down. A right DRAG is the orbit and must not cost anything.
    if (RightClicked(blocked)) {
        if (edit::Back(draft_) == edit::MeshBack::Tool) {
            StopSteps();
            Disarm();
        } else if (Constructs(draft_.tool)) {
            // A second pick the selection answered by itself is picked again
            // from the first, or a click would only add a third. Back on a
            // pick, the caddy and the preview of what it built go.
            if (edit::StepAt(draft_) == edit::MeshStep::Second && TargetsHeld(session, level) >= 2)
                edit::Back(draft_);
            measurePress_ = false;
            measureReadout_.clear();
            if (IsPickStep(edit::StepAt(draft_)))
                Disarm();
        }
        return true;
    }

    const edit::MeshStep step = edit::StepAt(draft_);
    if (Constructs(draft_.tool) && !IsPickStep(step)) {
        hovered_ = {};
        RunMeasureStep(session, step, blocked);
        return true;
    }
    if (draft_.tool == edit::ToolId::Primitive) {
        // Create's own steps (UX §7.6): place it, size its base, raise it.
        hovered_ = {};
        const bool aimed = AimPrimitiveStep(session, step, blocked);
        // The press that placed it, still held, is sizing the base: let go
        // after a move and that step is set too, 3ds Max's gesture; let go
        // where it was pressed and the step waits for a click.
        if (primitiveDrag_) {
            primitiveDragged_ = primitiveDragged_ || ImGui::IsMouseDragging(ImGuiMouseButton_Left);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                primitiveDrag_ = false;
                if (primitiveDragged_ && (step == edit::MeshStep::Base || step == edit::MeshStep::Radius))
                    CloseStep(session);
            }
            return true;
        }
        // A size keeps what it last measured, so a click closes its step
        // whether or not this frame could answer it; a PLACEMENT needs the
        // pointer on the plane, because there is nothing to keep yet.
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            (aimed || step != edit::MeshStep::Where)) {
            primitiveDrag_ = step == edit::MeshStep::Where;
            primitiveDragged_ = false;
            CloseStep(session);
        }
        return true;
    }
    if (PokeWhere(draft_))
        return RunPokeWhere(dl, session, blocked);
    if (kind == edit::PickKind::Mesh)
        return RunMeshPick(dl, session, blocked);
    // A plane step is answered by where the pointer is, not by what is under it.
    if (step == edit::MeshStep::Where || step == edit::MeshStep::Aim) {
        hovered_ = {};
        const bool aimed = AimPlaneStep(session, step, blocked);
        if (aimed && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            CloseStep(session);
        return true;
    }

    hovered_ = {};
    if (!blocked && ImGui::IsMousePosValid()) {
        const std::vector<edit::PickTarget> targets = Targets(session);
        const edit::PickView pick = PickViewAt(ImGui::GetIO().MousePos);
        switch (kind) {
        case edit::PickKind::Vertex:
            hovered_ = edit::PickVertex(targets, pick);
            break;
        case edit::PickKind::Edge:
            hovered_ = edit::PickEdge(targets, pick, draft_.tool == edit::ToolId::Bridge);
            break;
        case edit::PickKind::Border:
            hovered_ = edit::PickEdge(targets, pick, true);
            break;
        case edit::PickKind::Polygon:
            hovered_ = edit::PickPolygon(targets, pick);
            break;
        default:
            break;
        }
    }
    // The left click closes the step, and the step it opens is the tool's own.
    if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
        if (edit::PickAnswersTool(draft_.tool, step)) {
            // The pick is the tool's own parameter -- Hinge's edge (§3.8) --
            // and the selection is not touched by it: at the Polygon level an
            // edge is no element of the selection, and selecting by its number
            // would light some polygon. The tool's start checks it is in the
            // selection's mesh.
            draft_.mesh = hovered_.mesh;
            draft_.second = hovered_.element;
            CloseStep(session);
        } else if (SelectPick(session, hovered_, level, step == edit::MeshStep::Second)) {
            if (step == edit::MeshStep::Second) {
                draft_.second = hovered_.element;
            } else {
                draft_.mesh = hovered_.mesh;
                draft_.first = hovered_.element;
            }
            CloseStep(session);
        }
    }
    // The pointer belongs to the tool while it waits, so the click that answers
    // a step does not also start a marquee behind it.
    return true;
}

bool ElementOverlay::RunPokeWhere(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    hovered_ = {};
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (blocked || !actor || !ImGui::IsMousePosValid())
        return true;
    const ImVec2 px = ImGui::GetIO().MousePos;
    Vector3f at{0, 0, 0};
    const edit::ElementPick pick = edit::PickPolygon(Targets(session), PickViewAt(px), &at);
    const edit::ElementSelection* picks = pick.Hit() ? session.ElementPicks().Find(pick.mesh) : nullptr;
    const edit::PreparedMesh* view = picks ? Views(session).Of(pick.mesh) : nullptr;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // Only a polygon the tool works on: one of the selection's.
    if (!view || !picks->polygons.Contains(pick.element) || !view->View(model, pick.mesh).hasConnectivity())
        return true;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const auto onScreen = [&](const Vector3f& p, ImVec2* to) {
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(p, toRender), to);
    };
    // The view shows the cast, which a pose moves, and the tool edits rest: a
    // spot is carried between the two on its polygon.
    std::vector<Vector3f> shownCorners;
    std::vector<Vector3f> restCorners;
    const auto cornersOf = [&](const edit::PreparedMesh& of, u32 m, u32 f) {
        const wem::Mesh& mesh = of.View(model, m);
        const auto rest = mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const std::span<const Vector3f> cast = of.cast.positions;
        shownCorners.clear();
        restCorners.clear();
        for (const wem::geom::HalfedgeId h : mesh.topology().fh(wem::geom::FaceId(f))) {
            const u32 v = mesh.topology().from(h).value();
            if (v >= rest.size() || v >= cast.size())
                return false;
            shownCorners.push_back(cast[v]);
            restCorners.push_back(rest[v]);
        }
        return true;
    };
    if (!cornersOf(*view, pick.mesh, pick.element))
        return true;
    const bool posed = view->posedAt != 0;
    const Vector3f middle = wem::geom::PokeCentre(view->View(model, pick.mesh), wem::geom::FaceId(pick.element));
    Vector3f offset = (posed ? CarryOnPolygon(shownCorners, restCorners, at) : at) - middle;
    // Near the middle is the middle: no click lands on it exactly.
    const f32 dpi = ImGuiDpiScale();
    ImVec2 middlePx;
    if (onScreen(posed ? CarryOnPolygon(restCorners, shownCorners, middle) : middle, &middlePx) &&
        std::hypot(px.x - middlePx.x, px.y - middlePx.y) <= edit::kSnapPixels * dpi)
        offset = {0, 0, 0};
    hovered_ = pick;
    // The fans it would make, in the construction tools' ink: every selected
    // polygon takes the same offset from its own middle, which a row of studs
    // wants, and the library holds each tip inside its polygon.
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_PlotLinesHovered);
    u32 shown = 0;
    for (const u32 m : edit::SelectedMeshes(Scope(session), edit::MeshLevel::Polygon)) {
        const edit::PreparedMesh* other = Views(session).Of(m);
        const edit::ElementSelection* chosen = session.ElementPicks().Find(m);
        if (!other || !chosen || !other->View(model, m).hasConnectivity())
            continue;
        const wem::Mesh& mesh = other->View(model, m);
        for (const u32 f : chosen->polygons.Items()) {
            if (shown++ >= kPokeFansShown)
                break;
            if (f >= mesh.topology().faceCount() || mesh.topology().isDeleted(wem::geom::FaceId(f)) ||
                !cornersOf(*other, m, f))
                continue;
            const Vector3f tip = wem::geom::PokePoint(mesh, wem::geom::FaceId(f), offset);
            ImVec2 tipPx;
            if (!onScreen(other->posedAt != 0 ? CarryOnPolygon(restCorners, shownCorners, tip) : tip, &tipPx))
                continue;
            for (const Vector3f& corner : shownCorners) {
                ImVec2 cornerPx;
                if (onScreen(corner, &cornerPx))
                    dl->AddLine(tipPx, cornerPx, ink, 1.5f * dpi);
            }
            dl->AddCircleFilled(tipPx, 3.0f * dpi, ink);
        }
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        session.ElementToolState().pokeOffset = offset;
        hovered_ = {};
        CloseStep(session);
    }
    return true;
}

void ElementOverlay::ArmTool(edit::ToolId tool) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // Arming is a start like any other, so it settles what was open (§5.4).
    session->Settle();
    clickMode_ = ClickMode::None;
    refusal_ = nullptr;
    // The same button twice is Apply. A hand that does not want to reach for the
    // box presses the key again, and a tool that ignored that would be a tool
    // that got slower the moment it got a plane.
    if (armed_ == tool) {
        ApplyArmed();
        return;
    }
    // One tool in hand (DRF-2): the plane of the one armed before goes down.
    if (armed_ != edit::ToolId::None)
        Disarm();
    place_ = PlaceNow(session);
    armed_ = tool;
    const edit::ElementTools& tools = session->ElementToolState();
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = PlacedScope(*session, tool);
    const edit::SelectionFrame frame = edit::FrameOfSelection(scope, level, false);
    armedPlane_ = frame;
    armedPlane_.any = true;
    // Where each one's plane actually stands, which is not the same question
    // for the three of them.
    switch (tool) {
    case edit::ToolId::Slice:
        // Free: `SliceParams` carries an origin and a normal, so the gizmo can
        // put it anywhere. The axis field is where it STARTS.
        armedPlane_ = PlaneAbout(frame, tools.sliceAxis);
        if (!frame.any)
            armedPlane_.origin = Vector3f{0, 0, 0};
        break;
    case edit::ToolId::Symmetrize:
    case edit::ToolId::Symmetry: {
        // Square to the axis the caddy names, through the model's origin --
        // where a mirrored model's own plane is -- or the selection's centre;
        // the gizmo moves and turns it from there.
        placing_ = {};
        placing_.frame = frame;
        // Sized to what it mirrors, which is whole meshes at either level: the
        // selected polygons only say which. With none, every mesh on offer.
        const std::vector<u32> meshes = edit::SymmetryMeshes(scope, level, tool == edit::ToolId::Symmetry);
        Vector3f low{FLT_MAX, FLT_MAX, FLT_MAX};
        Vector3f high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (const u32 m : meshes)
            if (const edit::PreparedMesh* view = scope.views.Of(m))
                for (const Vector3f& p : view->cast.positions) {
                    low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                    high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
                }
        if (high.x >= low.x) {
            placing_.radius = (high - low).length() * 0.6f;
            placing_.low = low;
            placing_.high = high;
        }
        edit::ElementTools& state = session->ElementToolState();
        std::shared_ptr<const edit::SymmetrySetting> on;
        u32 of = 0;
        for (const u32 m : meshes)
            if (tool == edit::ToolId::Symmetry && !on && (on = edit::SymmetryOf(*session, m)))
                of = m;
        if (on) {
            // Already on: up where it stands, to be moved from there.
            armedPlane_ = edit::ReadSymmetry(state, *on, *edit::SymmetryFormOf(*session, of));
            armedPlane_.radius = placing_.radius;
        } else {
            armedPlane_ = SymmetryStart(state);
            // The side being worked on is the side to keep.
            if (tool == edit::ToolId::Symmetry && level != edit::MeshLevel::Mesh && frame.any)
                edit::KeepWhere(state, armedPlane_, frame.origin, placing_.radius * 0.01f);
        }
        break;
    }
    case edit::ToolId::MakePlanar:
        // Where the caddy's rule puts it over the whole selection -- the call
        // Apply makes, so the plane drawn is the plane flattened onto -- and,
        // with Each part, every part's own, for the preview.
        planarRule_ = PlanarRuleNow(*session);
        armedPlane_ = edit::PlanarStart(scope, level, planarRule_);
        planarStart_ = armedPlane_;
        planarPieces_.clear();
        if (tools.planarEachPart)
            planarPieces_ = edit::PlanarPiecesAt(scope, level, planarRule_);
        break;
    case edit::ToolId::Weld:
        // No plane: its picture is a ring at every point it measures from.
        break;
    case edit::ToolId::Mirror:
        // Square to the axis the caddy names, through the selected meshes'
        // centre or the model's origin; the gizmo moves and turns it from there.
        placing_ = {};
        placing_.frame = frame;
        placing_.radius = frame.radius * 1.5f;
        armedPlane_ = MirrorStart(tools);
        break;
    case edit::ToolId::Primitive:
        // Where the shape starts out, which is where the gizmo stands (§3.16),
        // or the origin with nothing selected. The steps move it from there;
        // until one has, the box stands at the size the caddy says.
        primitive_ = edit::BeginPrimitive(armedKind_, frame.any ? frame.origin : Vector3f{0, 0, 0},
                                          tools.primitiveSize, edit::EditSize(session->Document(), 0.01f));
        armedPlane_.origin = edit::PrimitiveCentre(primitive_);
        armedPlane_.any = true;
        break;
    case edit::ToolId::Divide:
    case edit::ToolId::ToPolygons:
    case edit::ToolId::Detach:
        // Their picture is the ticks, or nothing at all: the caddy is what
        // they were missing (UX §1.3).
        break;
    default:
        break;
    }
    if (armedPlane_.radius <= 0.0f)
        armedPlane_.radius = frame.radius > 0.0f ? frame.radius : 1.0f;
    armedAxis_ = PlacementKey(tool, tools);
    armedSerial_ = session->SelectionSerial();
    // The element overlay stands down at the Mesh level -- it has no views
    // there (§4.2) -- so nothing of this would survive to the next frame: no
    // plane, no caddy. At that level the plane tools stay the presses they have
    // always been, and their controls stay the panel's own sections, which is
    // where a whole-mesh tool's controls have always lived. Everything above
    // still ran, so Apply has the plane and the place it needs.
    //
    // Create is the exception, and the reason `BuildPlacing` keeps a narrow
    // path open up there: a shape is measured out by hand wherever it is made.
    // Mirror and Symmetrize are the others: their plane is placed by its
    // gizmo, and over whole meshes is where both are mostly used.
    if (level == edit::MeshLevel::Mesh && tool != edit::ToolId::Primitive && !ShowsResult(tool))
        ApplyArmed();
    if (ShowsResult(tool))
        PreviewPlaced(*session, true);
}

edit::SelectionFrame ElementOverlay::MirrorStart(const edit::ElementTools& tools) const {
    edit::SelectionFrame plane = PlaneAbout(edit::SelectionFrame{}, tools.mirrorAxis);
    plane.origin = tools.mirrorPivot == 1 || !placing_.frame.any ? Vector3f{0, 0, 0} : placing_.frame.origin;
    plane.radius = placing_.radius;
    plane.any = true;
    return plane;
}

edit::SelectionFrame ElementOverlay::SymmetryStart(const edit::ElementTools& tools) const {
    edit::SelectionFrame plane = edit::SymmetryStart(
        tools, tools.symmetryPivot == 1 || !placing_.frame.any ? Vector3f{0, 0, 0} : placing_.frame.origin);
    plane.radius = placing_.radius;
    return plane;
}

const edit::LiveGesture* ElementOverlay::OpenTool(const edit::EditSession& session) const {
    const edit::LiveGesture* open = session.Live();
    return open && ShowsResult(edit::ToolOf(open->tool)) ? nullptr : open;
}

void ElementOverlay::PreviewPlaced(edit::EditSession& session, bool now) {
    const bool open = session.HasLive() && !OpenTool(session);
    if (placing_.shown && !open) {
        // Applied or taken back from elsewhere, as a level change applies it.
        placing_ = {};
        StopSteps();
        Disarm();
        return;
    }
    const edit::ElementTools& tools = session.ElementToolState();
    const bool mirror = armed_ == edit::ToolId::Mirror;
    edit::SymmetrySetting setting;
    if (mirror) {
        setting = edit::SymmetryAbout(tools.mirrorAxis, true, armedPlane_.origin, armedPlane_.axis[2]);
        setting.bones = tools.mirrorBones;
    } else {
        setting = edit::SymmetryAt(tools, armedPlane_, armed_ == edit::ToolId::Symmetry);
    }
    const bool copy = mirror && tools.mirrorCopy;
    if (placing_.asked && edit::SameSymmetry(setting, placing_.planned) && copy == placing_.copy)
        return;
    const auto began = std::chrono::steady_clock::now();
    if (!now && began < placing_.next)
        return;
    const edit::MeshLevel level = session.Level();
    // Once open it plans from what it captured, and asks for no view.
    const edit::ElementScope scope = open ? Scope(session) : PlacedScope(session, armed_);
    refusal_ = nullptr;
    Show(mirror ? edit::BeginMirror(scope, armedPlane_.origin, armedPlane_.axis[2], tools.mirrorAxis, copy,
                                    tools.mirrorBones)
                : edit::BeginSymmetry(scope, level, setting, armed_ == edit::ToolId::Symmetry));
    placing_.asked = true;
    placing_.copy = copy;
    placing_.shown = session.HasLive() && !OpenTool(session);
    placing_.planned = std::move(setting);
    // Redrawing it costs about as much again as planning it.
    const auto ended = std::chrono::steady_clock::now();
    placing_.next = ended + 2 * (ended - began);
}

void ElementOverlay::SaySymmetryLost(edit::EditSession& session) {
    if (bool& lost = session.State<edit::LiveSymmetry>().lost; std::exchange(lost, false))
        refusal_ = "edit.mesh.symmetry.lost";
}

void ElementOverlay::DrawSymmetryPlanes(ImDrawList* dl, edit::EditSession& session) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    // The plane being placed is drawn by its own tool, and a posed view has
    // no place for one.
    if (!actor || Symmetric(armed_) || !pose_.Rest() || !edit::AnySymmetry(session))
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    // One rectangle per plane, over all the meshes mirrored in it.
    struct Shown {
        wem::geom::SymmetryPlane plane;
        Vector3f u, v;
        f32 low[2] = {FLT_MAX, FLT_MAX}, high[2] = {-FLT_MAX, -FLT_MAX};
    };
    std::vector<Shown> planes;
    const auto outline = [&](const Vector3f (&corners)[4]) {
        ImVec2 quad[4];
        for (i32 i = 0; i < 4; ++i)
            if (!tools::WorldToScreen(camera_, ::whiteout::transform_point(corners[i], toRender), &quad[i]))
                return;
        dl->AddQuad(quad[0], quad[1], quad[2], quad[3], IM_COL32(148, 186, 245, 110), 1.0f * ImGuiDpiScale());
    };
    const edit::ElementViews& views = Views(session);
    for (u32 m = 0; m < views.views.size() && m < offered_.size(); ++m) {
        const edit::PreparedMesh* view = offered_[m] ? views.Of(m) : nullptr;
        if (!view || view->cast.positions.empty())
            continue;
        const wem::geom::SymmetryForm* form = edit::SymmetryFormOf(session, m);
        if (!form)
            continue;
        if (form->turns) {
            // The two sides of the wedge that is edited, out from the line.
            const Vector3f origin = form->turns->origin;
            const Vector3f line = form->turns->axis.normalized();
            f32 low = FLT_MAX, high = -FLT_MAX, out = 0.0f;
            for (const Vector3f& p : view->cast.positions) {
                const Vector3f from = p - origin;
                const f32 along = from.dot(line);
                low = std::min(low, along);
                high = std::max(high, along);
                out = std::max(out, (from - line * along).length());
            }
            const f32 margin = 0.04f * std::max(high - low, out);
            const std::vector<wem::geom::SymmetryPlane> sides = wem::geom::SymmetrySides(*form);
            for (usize i = 0; i < sides.size(); ++i) {
                const Vector3f away = cross(sides[i].normal, line).normalized() * (i == 0 ? out + margin : -out - margin);
                const Vector3f foot = origin + line * (low - margin);
                const Vector3f head = origin + line * (high + margin);
                outline({foot, foot + away, head + away, head});
            }
            continue;
        }
        for (const wem::geom::SymmetryPlane& plane : form->planes) {
            const Vector3f n = plane.normal;
            auto at = std::find_if(planes.begin(), planes.end(), [&](const Shown& one) {
                return std::abs(one.plane.normal.dot(n)) > 0.9999f &&
                       std::abs((plane.origin - one.plane.origin).dot(n)) <=
                           1e-3f * std::max(one.high[0] - one.low[0], one.high[1] - one.low[1]);
            });
            if (at == planes.end()) {
                const Vector3f u =
                    cross(n, std::abs(n.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0}).normalized();
                at = planes.insert(planes.end(), {plane, u, cross(n, u)});
            }
            for (const Vector3f& p : view->cast.positions) {
                const f32 on[2] = {(p - at->plane.origin).dot(at->u), (p - at->plane.origin).dot(at->v)};
                for (i32 a = 0; a < 2; ++a) {
                    at->low[a] = std::min(at->low[a], on[a]);
                    at->high[a] = std::max(at->high[a], on[a]);
                }
            }
        }
    }
    for (const Shown& one : planes) {
        const f32 margin = 0.04f * std::max(one.high[0] - one.low[0], one.high[1] - one.low[1]);
        const auto at = [&](f32 a, f32 b) { return one.plane.origin + one.u * a + one.v * b; };
        const f32 a[2] = {one.low[0] - margin, one.high[0] + margin};
        const f32 b[2] = {one.low[1] - margin, one.high[1] + margin};
        outline({at(a[0], b[0]), at(a[1], b[0]), at(a[1], b[1]), at(a[0], b[1])});
    }
}

void ElementOverlay::Disarm() {
    if (armed_ != edit::ToolId::None)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    // Put down unapplied, a symmetry goes back.
    if (edit::EditSession* session = ctx_.app.Edit().Session();
        placing_.shown && session && session->HasLive() && !OpenTool(*session))
        session->CancelLive();
    placing_ = {};
    armed_ = edit::ToolId::None;
    armedPlane_ = {};
    planarPieces_.clear();
}

void ElementOverlay::ApplyArmed() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::ToolId tool = armed_;
    if (!session || tool == edit::ToolId::None)
        return;
    refusal_ = nullptr;
    if (tool == edit::ToolId::Mirror && placing_.shown) {
        // The picture goes back first: the edit begins from views of what was there.
        session->CancelLive();
        placing_ = {};
    }
    const edit::ElementTools& tools = session->ElementToolState();
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    switch (tool) {
    case edit::ToolId::Slice: {
        wem::geom::SliceParams params;
        // The plane as it now stands, which is where the cut line has been
        // drawn: the picture and the edit are the same plane.
        params.origin = armedPlane_.origin;
        params.normal = armedPlane_.axis[2];
        params.mode = tools.sliceMode == 1   ? wem::geom::SliceMode::Split
                      : tools.sliceMode == 2 ? wem::geom::SliceMode::Remove
                                             : wem::geom::SliceMode::Cut;
        params.keepPositive = tools.sliceKeepPositive;
        Show(edit::RunSlice(scope, level, params));
        break;
    }
    case edit::ToolId::Symmetrize:
    case edit::ToolId::Symmetry:
        // What is on screen is what stands, once it is of the plane's last move.
        PreviewPlaced(*session, true);
        if (placing_.shown)
            session->ApplyLive();
        placing_ = {};
        break;
    case edit::ToolId::MakePlanar: {
        // Likewise the plane the preview landed the points on, and the rule
        // that put it there for each part to follow.
        edit::PlanarRun run;
        run.rule = planarRule_;
        run.eachPart = tools.planarEachPart;
        run.strength = tools.planarStrength / 100.0f;
        run.start = planarStart_;
        run.placed = armedPlane_;
        Show(edit::RunMakePlanar(scope, level, run));
        break;
    }
    case edit::ToolId::Weld:
        WeldNow();
        break;
    case edit::ToolId::Divide:
        Show(edit::RunDivide(scope, level, std::max<u32>(2, tools.divideSegments)));
        break;
    case edit::ToolId::ToPolygons:
        Show(edit::RunToPolygons(scope, level, edit::DissolveParamsOf(tools)));
        break;
    case edit::ToolId::Detach:
        Show(edit::RunDetach(scope, level, static_cast<edit::DetachTo>(std::min<u32>(tools.detachTo, 2))));
        break;
    case edit::ToolId::Mirror:
        // The plane as it now stands, which is the one the picture was made in.
        Show(edit::RunMirror(scope, armedPlane_.origin, armedPlane_.axis[2], tools.mirrorAxis, tools.mirrorCopy,
                             tools.mirrorBones));
        break;
    case edit::ToolId::Primitive: {
        // The shape the steps measured, at the numbers the caddy holds and
        // turned onto the plane it was drawn on: the mesh the preview drew.
        edit::PrimitiveDraft draft = primitive_;
        draft.kind = armedKind_;
        draft.size = tools.primitiveSize;
        wem::Mesh made = edit::BuildPrimitive(draft, tools.primitiveSides, tools.primitiveSegments);
        // A shell wants a mesh to go into, which the Mesh level has not got.
        const edit::PrimitiveTo to = level != edit::MeshLevel::Mesh && tools.primitiveTo == 1
                                         ? edit::PrimitiveTo::Shell
                                         : edit::PrimitiveTo::NewMesh;
        std::vector<Vector3f> shell;
        if (to == edit::PrimitiveTo::Shell)
            for (const Vector3f& p :
                 made.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex))
                shell.push_back(p + armedPlane_.origin);
        const u32 meshes = static_cast<u32>(session->Document().models[session->ModelIndex()].meshes.size());
        if (!Show(edit::RunMadeMesh(scope, std::move(made), armedPlane_.origin, to)))
            SelectMade(*session, to == edit::PrimitiveTo::NewMesh ? meshes : ~0u, std::move(shell));
        break;
    }
    // At the numbers the steps and the caddy set, which the preview was planned at.
    case edit::ToolId::Bridge:
        Show(edit::RunBridge(scope, level, edit::ConstructionOf(tools, ConstructionPivot(*session))));
        break;
    case edit::ToolId::Bevel:
    case edit::ToolId::Array:
    case edit::ToolId::GridFill:
    case edit::ToolId::Stitch: {
        const edit::Construction action = tool == edit::ToolId::Bevel   ? edit::Construction::Bevel
                                          : tool == edit::ToolId::Array ? edit::Construction::Array
                                          : tool == edit::ToolId::Stitch
                                              ? edit::Construction::Stitch
                                              : edit::Construction::Grid;
        Show(edit::RunConstruction(scope, level, action, edit::ConstructionOf(tools, ConstructionPivot(*session))));
        break;
    }
    default:
        break;
    }
    Disarm();
}

Vector3f ElementOverlay::ConstructionPivot(edit::EditSession& session) {
    const edit::ElementTools& tools = session.ElementToolState();
    if (armed_ != edit::ToolId::Array || tools.arrayPivot == 1)
        return Vector3f{0, 0, 0};
    const edit::SelectionFrame frame = edit::FrameOfSelection(Scope(session), session.Level(), false);
    return frame.any ? frame.origin : Vector3f{0, 0, 0};
}

void ElementOverlay::OpenMeasureStep(edit::EditSession& session) {
    measurePress_ = false;
    measureReadout_.clear();
    // Armed from the first value step on, so its caddy and its preview are up.
    if (armed_ != draft_.tool)
        ArmTool(draft_.tool);
    // Grid Fill opens at the loop's quarter, as Blender's span does.
    if (draft_.tool == edit::ToolId::GridFill)
        if (const u32 span = edit::GridFillSpan(Scope(session), draft_.level))
            session.ElementToolState().gridSpan = span;
}

void ElementOverlay::RunMeasureStep(edit::EditSession& session, edit::MeshStep step, bool blocked) {
    edit::ElementTools& tools = session.ElementToolState();
    const ImGuiIO& io = ImGui::GetIO();
    // The Transform group's snap, turned the other way while Ctrl is held, as
    // Create's steps take it.
    const edit::TransformOptions& options = session.Gizmo();
    const f32 snap = options.snapTranslate != io.KeyCtrl ? std::max(options.translateStep, 0.001f) : 0.0f;
    const auto snapped = [snap](f32 v) { return snap > 0.0f ? std::round(v / snap) * snap : v; };
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    const Matrix44f toRender = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                              session.Document().space)
                                     : Matrix44f::identity();
    const Matrix44f toDoc = Matrix44f::inverse(toRender);

    // A count is the wheel's, as Connect's is (UX §7.3).
    if (step == edit::MeshStep::Segments) {
        wantsScroll_ = true;
        if (!blocked && io.MouseWheel != 0.0f) {
            const i32 by = io.MouseWheel > 0.0f ? 1 : -1;
            const auto bump = [by](u32 value, i32 low, i32 high) {
                return static_cast<u32>(std::clamp(static_cast<i32>(value) + by, low, high));
            };
            if (draft_.tool == edit::ToolId::Bridge)
                tools.bridgeSegments = bump(tools.bridgeSegments, 1, 64);
            else if (draft_.tool == edit::ToolId::Array)
                tools.arrayCount = bump(tools.arrayCount, 2, 128);
            else if (draft_.tool == edit::ToolId::GridFill)
                tools.gridSpan = bump(tools.gridSpan, 1, 64);
        }
    }

    // Its own press, so the click that answered the pick before it does not
    // also start a drag here.
    if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        measurePress_ = true;
        measureAtPress_ = step == edit::MeshStep::Outline ? tools.bevelOutline
                          : step == edit::MeshStep::Slide ? tools.stitchMeet
                                                          : tools.bevelHeight;
        offsetAtPress_ = tools.arrayOffset;
        // Array's drag runs on the view's plane through the selection.
        const edit::SelectionFrame frame = edit::FrameOfSelection(Scope(session), session.Level(), false);
        measureOrigin_ = frame.any ? frame.origin : Vector3f{0, 0, 0};
        Vector3f ahead;
        Vector3f up;
        if (!CameraInDocument(session, ahead, up) ||
            !RayMeetsPlane(camera_, io.MousePos, toDoc, measureOrigin_, ahead.normalized(), &measureFrom_))
            measureFrom_ = measureOrigin_;
    }
    if (measurePress_ && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::kMarqueeThreshold)) {
        // Upwards for more, a pixel at a time at the selection's depth, as an
        // open preview's amount is dragged (§5.4 step 2).
        const f32 by = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, ui::kMarqueeThreshold).y;
        switch (step) {
        case edit::MeshStep::Amount:
            tools.bevelHeight = snapped(measureAtPress_ - by * WorldPerPixel(session));
            break;
        case edit::MeshStep::Outline:
            tools.bevelOutline = std::max(0.0f, snapped(measureAtPress_ - by * WorldPerPixel(session)));
            break;
        case edit::MeshStep::Offset: {
            // The first copy follows the pointer across the view.
            Vector3f ahead;
            Vector3f up;
            Vector3f at;
            if (CameraInDocument(session, ahead, up) &&
                RayMeetsPlane(camera_, io.MousePos, toDoc, measureOrigin_, ahead.normalized(), &at)) {
                const Vector3f moved = at - measureFrom_;
                tools.arrayOffset = offsetAtPress_ + Vector3f{snapped(moved.x), snapped(moved.y), snapped(moved.z)};
            }
            break;
        }
        case edit::MeshStep::Slide: {
            // Where the pointer falls between the two chains on screen: 0 at
            // the first, 1 at the second, held at a half and the ends by snap.
            Vector3f first;
            Vector3f second;
            ImVec2 a;
            ImVec2 b;
            if (edit::StitchSides(Scope(session), draft_.level, first, second) &&
                tools::WorldToScreen(camera_, ::whiteout::transform_point(first, toRender), &a) &&
                tools::WorldToScreen(camera_, ::whiteout::transform_point(second, toRender), &b)) {
                const ImVec2 along(b.x - a.x, b.y - a.y);
                const f32 length = along.x * along.x + along.y * along.y;
                if (length > 1.0f) {
                    f32 t = ((io.MousePos.x - a.x) * along.x + (io.MousePos.y - a.y) * along.y) / length;
                    t = std::clamp(t, 0.0f, 1.0f);
                    if (snap > 0.0f)
                        for (const f32 held : {0.0f, 0.5f, 1.0f})
                            if (std::abs(t - held) < 0.06f)
                                t = held;
                    tools.stitchMeet = t;
                }
            }
            break;
        }
        default:
            break;
        }
    }
    if (measurePress_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        measurePress_ = false;
        // Letting go -- after a drag or without one -- sets a step that has
        // one after it, 3ds Max's Bevel gesture; on the last one it changes
        // nothing, and Apply builds (DRF-6).
        if (!blocked && draft_.step + 1 < edit::StepsOf(draft_.tool, draft_.level, draft_.shape).size()) {
            CloseStep(session);
            return;
        }
    }

    // The number the step is setting, above the pointer.
    char value[96];
    const char* label = nullptr;
    switch (step) {
    case edit::MeshStep::Amount:
        label = "edit.mesh.tool.extrude.height";
        std::snprintf(value, sizeof(value), "%.2f", tools.bevelHeight);
        break;
    case edit::MeshStep::Outline:
        label = "edit.mesh.tool.inset";
        std::snprintf(value, sizeof(value), "%.2f", tools.bevelOutline);
        break;
    case edit::MeshStep::Offset:
        label = "edit.panel.offset";
        std::snprintf(value, sizeof(value), "%.2f, %.2f, %.2f", tools.arrayOffset.x, tools.arrayOffset.y,
                      tools.arrayOffset.z);
        break;
    case edit::MeshStep::Slide:
        label = "edit.mesh.tool.stitch.meet";
        std::snprintf(value, sizeof(value), "%.2f", tools.stitchMeet);
        break;
    case edit::MeshStep::Segments:
        label = draft_.tool == edit::ToolId::Array      ? "viewport.weights.count"
                : draft_.tool == edit::ToolId::GridFill ? "edit.panel.width"
                                                        : "edit.mesh.tool.connect.segments";
        std::snprintf(value, sizeof(value), "%u",
                      draft_.tool == edit::ToolId::Array      ? tools.arrayCount
                      : draft_.tool == edit::ToolId::GridFill ? tools.gridSpan
                                                              : tools.bridgeSegments);
        break;
    default:
        break;
    }
    measureReadout_ = label ? i18n::Formatted("app.label_value", i18n::tr(label), value) : std::string{};
}

void ElementOverlay::DrawDivideTicks(ImDrawList* dl, edit::EditSession& session,
                                     const Matrix44f& toRender) {
    // Where the cuts land, on the edges they land on (UX §6). A count in a
    // panel says how many; this says where, which is the question.
    const edit::ElementScope scope = Scope(session);
    const u32 parts = std::max<u32>(2, session.ElementToolState().divideSegments);
    const f32 dpi = ImGuiDpiScale();
    usize drawn = 0;
    constexpr usize kMostEdges = 400;
    for (const u32 m : edit::SelectedMeshes(scope, edit::MeshLevel::Edge)) {
        const edit::PreparedMesh* view = scope.views.Of(m);
        const edit::ElementSelection* picks = session.ElementPicks().Find(m);
        if (!view || !picks)
            continue;
        for (const u32 e : picks->edges.Items()) {
            if (drawn++ >= kMostEdges)
                return;
            if (static_cast<usize>(e) * 2 + 1 >= view->cast.edgeVertex.size())
                continue;
            const Vector3f a = view->cast.positions[view->cast.edgeVertex[e * 2]];
            const Vector3f b = view->cast.positions[view->cast.edgeVertex[e * 2 + 1]];
            for (u32 i = 1; i < parts; ++i) {
                const f32 t = static_cast<f32>(i) / static_cast<f32>(parts);
                ImVec2 px;
                if (tools::WorldToScreen(camera_, ::whiteout::transform_point(a + (b - a) * t, toRender), &px))
                    dl->AddCircleFilled(px, 3.0f * dpi, Marquee());
            }
        }
    }
}

void ElementOverlay::DrawPlanarPreview(ImDrawList* dl, edit::EditSession& session,
                                       const Matrix44f& toRender) {
    // Where each selected point lands, and the way it travels to get there (UX
    // §5.2): the whole question Make Planar is asked is "how far will this
    // move?", and a plane on its own does not answer it. Part of the way, at a
    // strength under 100.
    const edit::ElementTools& tools = session.ElementToolState();
    const f32 strength = std::clamp(tools.planarStrength / 100.0f, 0.0f, 1.0f);
    constexpr ImU32 kLands = IM_COL32(126, 214, 168, 235);
    constexpr ImU32 kTravel = IM_COL32(126, 214, 168, 120);
    const f32 dpi = ImGuiDpiScale();
    usize drawn = 0;
    constexpr usize kMostPoints = 3000;
    const auto land = [&](const Vector3f& p, const edit::SelectionFrame& plane) {
        if (drawn++ >= kMostPoints)
            return;
        const Vector3f onto = p - plane.axis[2] * ((p - plane.origin).dot(plane.axis[2]) * strength);
        ImVec2 was;
        ImVec2 will;
        if (!tools::WorldToScreen(camera_, ::whiteout::transform_point(p, toRender), &was) ||
            !tools::WorldToScreen(camera_, ::whiteout::transform_point(onto, toRender), &will))
            return;
        dl->AddLine(was, will, kTravel, 1.0f * dpi);
        dl->AddCircleFilled(will, 2.5f * dpi, kLands);
    };
    if (!tools.planarEachPart) {
        for (const Vector3f& p : edit::SelectedPointPositions(Scope(session), session.Level()))
            land(p, armedPlane_);
        return;
    }
    // Each part on its own plane, turned and moved as the gizmo's has been,
    // and drawn where the part is: a plane drawn once for all of them would be
    // a picture of the press Each part does not make.
    const edit::ElementViews& views = Views(session);
    constexpr usize kMostPlanes = 64;
    usize planes = 0;
    for (const edit::PlanarMeshPieces& mesh : planarPieces_) {
        const edit::PreparedMesh* view = views.Of(mesh.mesh);
        if (!view)
            continue;
        for (const edit::PlanarPiece& piece : mesh.pieces) {
            const edit::SelectionFrame plane = edit::PlacedLike(piece.plane, planarStart_, armedPlane_);
            if (planes++ < kMostPlanes) {
                f32 scale = 1.0f;
                const tools::GizmoFrame g = RenderFrame(plane, toRender, &scale);
                tools::DrawPlane(dl, camera_, g, std::max(plane.radius, 1e-3f) * std::max(scale, 1e-6f), dpi, false,
                                 true);
            }
            for (const u32 v : piece.vertices)
                if (v < view->cast.positions.size())
                    land(view->cast.positions[v], plane);
        }
    }
}

edit::PlanarRule ElementOverlay::PlanarRuleNow(edit::EditSession& session) const {
    const edit::ElementTools& tools = session.ElementToolState();
    edit::PlanarRule rule;
    rule.facing = tools.planarAxis;
    rule.through = tools.planarThrough;
    Vector3f ahead;
    Vector3f up;
    if (CameraInDocument(session, ahead, up))
        rule.view = ahead.normalized();
    return rule;
}

void ElementOverlay::DrawDissolveEdges(ImDrawList* dl, edit::EditSession& session,
                                       const Matrix44f& toRender) {
    // The edges the join would take away, lit where they are (UX §7.5). The
    // plan that counts them already knows which, and the copy it planned on is
    // the view -- so these numbers index the very positions drawn here.
    const edit::ToolId tool = dissolveShow_ != edit::ToolId::None ? dissolveShow_ : armed_;
    if (tool != edit::ToolId::ToQuads && tool != edit::ToolId::ToPolygons)
        return;
    // While a join is open its result is on screen, and the edges it took are
    // not there to light.
    if (session.HasLive())
        return;
    const ShownCount counts = tool == edit::ToolId::ToQuads ? JoinCounts() : DissolveCounts();
    // A count of an earlier document names edges that may be others by now.
    if (!counts || counts.key->generation != session.Generation())
        return;
    constexpr ImU32 kGoing = IM_COL32(255, 138, 128, 235);
    const f32 dpi = ImGuiDpiScale();
    const edit::ElementViews& views = Views(session);
    usize drawn = 0;
    constexpr usize kMostEdges = 6000;
    for (const edit::JoinCount::MeshEdges& mesh : counts->going) {
        const edit::PreparedMesh* view = views.Of(mesh.mesh);
        if (!view)
            continue;
        const std::vector<Vector3f>& at = view->cast.positions;
        const std::vector<u32>& ends = view->cast.edgeVertex;
        for (const u32 e : mesh.edges) {
            if (drawn++ >= kMostEdges)
                return;
            if (static_cast<usize>(e) * 2 + 1 >= ends.size())
                continue;
            ImVec2 first;
            ImVec2 second;
            if (tools::WorldToScreen(camera_, ::whiteout::transform_point(at[ends[e * 2]], toRender), &first) &&
                tools::WorldToScreen(camera_, ::whiteout::transform_point(at[ends[e * 2 + 1]], toRender),
                                     &second))
                dl->AddLine(first, second, kGoing, 2.0f * dpi);
        }
    }
}

void ElementOverlay::DrawPrimitive(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender) {
    const edit::ElementTools& tools = session.ElementToolState();
    const bool stepping = stepping_ && draft_.tool == edit::ToolId::Primitive && !edit::Done(draft_);
    const edit::MeshStep step = stepping ? edit::StepAt(draft_) : edit::MeshStep::Chain;
    const f32 dpi = ImGuiDpiScale();
    constexpr ImU32 kShape = IM_COL32(148, 186, 245, 235);
    constexpr ImU32 kBehind = IM_COL32(148, 186, 245, 70);
    constexpr ImU32 kMark = IM_COL32(255, 210, 96, 240);
    primitiveReadout_.clear();
    const auto screen = [&](const Vector3f& p, ImVec2* px) {
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(p, toRender), px);
    };
    // The draft at the caddy's numbers, which is what Apply reads.
    edit::PrimitiveDraft draft = primitive_;
    draft.kind = armedKind_;
    draft.size = tools.primitiveSize;
    const edit::PrimitiveFrame frame = edit::FrameOf(draft);
    const Matrix44f toDoc = Matrix44f::inverse(toRender);
    const Vector3f eye = ::whiteout::transform_point(camera_.eye, toDoc);
    const Vector3f ahead = ::whiteout::transform_normal(camera_.forward, toDoc);

    // A point the steps put down: a ring lying in the construction plane, so
    // its tilt says which plane the click lands on.
    const auto mark = [&](const Vector3f& at, bool ring) {
        ImVec2 centre;
        if (!screen(at, &centre))
            return;
        dl->AddCircleFilled(centre, 3.0f * dpi, kMark);
        if (!ring)
            return;
        const f32 probe = std::max((at - eye).length() * 0.01f, 1e-4f);
        ImVec2 alongX, alongY;
        if (!screen(at + frame.x * probe, &alongX) || !screen(at + frame.y * probe, &alongY))
            return;
        const f32 perUnit = std::max(std::hypot(alongX.x - centre.x, alongX.y - centre.y),
                                     std::hypot(alongY.x - centre.x, alongY.y - centre.y)) / probe;
        if (!(perUnit > 1e-6f))
            return;
        const f32 reach = 9.0f * dpi / perUnit;
        constexpr i32 kRound = 32;
        ImVec2 loop[kRound];
        for (i32 i = 0; i < kRound; ++i) {
            const f32 a = 6.28318530718f * static_cast<f32>(i) / static_cast<f32>(kRound);
            if (!screen(at + (frame.x * std::cos(a) + frame.y * std::sin(a)) * reach, &loop[i]))
                return;
        }
        dl->AddPolyline(loop, kRound, kMark, ImDrawFlags_Closed, 1.5f * dpi);
    };
    if (step == edit::MeshStep::Where) {
        mark(primitive_.base, true); // nothing is measured yet: where it goes is all there is
        return;
    }

    // The shape's own mesh at unit size, built once per kind and cut.
    PrimitiveWire& wire = primitiveWire_;
    const u32 sides = std::max<u32>(3, tools.primitiveSides);
    const u32 segments = std::max<u32>(1, tools.primitiveSegments);
    if (wire.points.empty() || wire.kind != armedKind_ || wire.sides != sides || wire.segments != segments) {
        wire = {};
        wire.kind = armedKind_;
        wire.sides = sides;
        wire.segments = segments;
        const wem::Mesh unit =
            edit::BuildPrimitive(edit::BeginPrimitive(armedKind_, {0, 0, 0}, {1, 1, 1}), sides, segments);
        const std::span<const Vector3f> places =
            unit.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        wire.points.assign(places.begin(), places.end());
        const wem::geom::FaceSet& set = unit.faceSet();
        wire.valence = set.faceValence;
        wire.corners = set.cornerVertex;
        // Each side of each face, then each edge once with the faces either side.
        std::vector<std::array<u32, 3>> halves;
        for (u32 f = 0, c = 0; f < wire.valence.size(); c += wire.valence[f++])
            for (u32 i = 0; i < wire.valence[f]; ++i) {
                const u32 a = wire.corners[c + i];
                const u32 b = wire.corners[c + (i + 1) % wire.valence[f]];
                halves.push_back({std::min(a, b), std::max(a, b), f});
            }
        std::sort(halves.begin(), halves.end());
        for (usize i = 0; i < halves.size();) {
            std::array<u32, 4> edge{halves[i][0], halves[i][1], halves[i][2], ~0u};
            usize j = i + 1;
            for (; j < halves.size() && halves[j][0] == edge[0] && halves[j][1] == edge[1]; ++j)
                edge[3] = halves[j][2];
            wire.edges.push_back(edge);
            i = j;
        }
    }

    // Flat on its base until the step that raises it: a base being drawn is a
    // base, and the height it will have is the next click's to say.
    const bool ball = armedKind_ == edit::PrimitiveKind::Sphere;
    const bool sheet = armedKind_ == edit::PrimitiveKind::Plane;
    const bool round = ball || armedKind_ == edit::PrimitiveKind::Cylinder || armedKind_ == edit::PrimitiveKind::Cone;
    const bool flat = !ball && !sheet && (step == edit::MeshStep::Base || step == edit::MeshStep::Radius);
    const Vector3f s = draft.size;
    // What each shape reads of the three (§3.16): a round one's x is its radius
    // across, and a sphere's its radius every way.
    const Vector3f scale{s.x, round ? s.x : s.y, sheet || flat ? 0.0f : ball ? s.x : s.z};
    const Vector3f at = flat ? draft.base : armedPlane_.origin;
    const usize count = wire.points.size();
    std::vector<Vector3f> placed(count);
    std::vector<ImVec2> px(count);
    std::vector<u8> seen(count, 0);
    for (usize i = 0; i < count; ++i) {
        const Vector3f& p = wire.points[i];
        placed[i] = at + frame.x * (p.x * scale.x) + frame.y * (p.y * scale.y) + frame.z * (p.z * scale.z);
        seen[i] = screen(placed[i], &px[i]) ? 1 : 0;
    }
    // Which faces look at the eye, judged where they were wound: an edge with
    // no face toward the eye is behind the shape, and drawn faint. A plane is
    // a sheet, seen from either side; a face flattened to nothing faces both.
    std::vector<u8> front(wire.valence.size(), 1);
    if (!sheet)
        for (u32 f = 0, c = 0; f < wire.valence.size(); c += wire.valence[f++]) {
            Vector3f normal{0, 0, 0};
            for (u32 i = 0; i < wire.valence[f]; ++i)
                normal = normal + cross(placed[wire.corners[c + i]], placed[wire.corners[c + (i + 1) % wire.valence[f]]]);
            if (normal.length_squared() > 1e-20f)
                front[f] = (camera_.orthographic ? -ahead.dot(normal)
                                                 : (eye - placed[wire.corners[c]]).dot(normal)) > 0.0f
                               ? 1
                               : 0;
        }
    for (const bool lit : {false, true})
        for (const std::array<u32, 4>& edge : wire.edges) {
            if ((front[edge[2]] || (edge[3] != ~0u && front[edge[3]])) != lit || !seen[edge[0]] || !seen[edge[1]])
                continue;
            const ImVec2 a = px[edge[0]];
            const ImVec2 b = px[edge[1]];
            if (std::abs(a.x - b.x) + std::abs(a.y - b.y) < 0.5f)
                continue; // a side flattened to nothing
            dl->AddLine(a, b, lit ? kShape : kBehind, (lit ? 1.5f : 1.0f) * dpi);
        }

    // What the open step is setting: the points it runs between, and its size
    // in full -- the caddy's row is half-extents, this is the shape.
    char line[160];
    switch (step) {
    case edit::MeshStep::Base:
        mark(primitive_.corner, false);
        mark(primitive_.corner + (primitive_.base - primitive_.corner) * 2.0f, false);
        std::snprintf(line, sizeof(line), "%s %.2f  \xC2\xB7  %s %.2f", i18n::tr("edit.panel.width"), s.x * 2.0f,
                      i18n::tr("edit.panel.length"), s.y * 2.0f);
        primitiveReadout_ = line;
        break;
    case edit::MeshStep::Radius: {
        // Out from the middle toward the pointer, as far as the radius reaches.
        Vector3f toward = frame.x;
        edit::PrimitiveRay ray;
        if (PrimitiveRayAt(session, &ray)) {
            const Vector3f normal = ball ? ray.forward : primitive_.normal;
            const f32 slope = ray.direction.dot(normal);
            if (std::abs(slope) > 1e-5f) {
                const Vector3f hit =
                    ray.origin + ray.direction * ((primitive_.base - ray.origin).dot(normal) / slope);
                if ((hit - primitive_.base).length_squared() > 1e-12f)
                    toward = (hit - primitive_.base).normalized();
            }
        }
        ImVec2 from, to;
        if (screen(primitive_.base, &from) && screen(primitive_.base + toward * s.x, &to))
            dl->AddLine(from, to, kMark, 1.5f * dpi);
        mark(primitive_.base, false);
        std::snprintf(line, sizeof(line), "%s %.2f", i18n::tr("edit.panel.radius"), s.x);
        primitiveReadout_ = line;
        break;
    }
    case edit::MeshStep::Rise:
        std::snprintf(line, sizeof(line), "%s %.2f", i18n::tr("edit.panel.height"),
                      (primitive_.rise < 0.0f ? -2.0f : 2.0f) * s.z);
        primitiveReadout_ = line;
        break;
    default:
        break;
    }
}

void ElementOverlay::SelectMade(edit::EditSession& session, u32 mesh, std::vector<Vector3f> shell) {
    made_ = {};
    const edit::MeshLevel level = session.Level();
    // The next thing done is done to what was just made, as after Duplicate.
    if (level == edit::MeshLevel::Mesh) {
        if (mesh != ~0u)
            session.MeshPicks().Set(mesh);
        return;
    }
    // Offered here, where the Mesh level's selection narrows what is (§4.2).
    if (mesh != ~0u && !session.MeshPicks().Empty())
        session.MeshPicks().Add(mesh);
    if (mesh == ~0u && shell.empty())
        return;
    made_ = {.session = session.Serial(), .level = level, .mesh = mesh, .shell = std::move(shell)};
}

void ElementOverlay::SelectMadeWhenReady(edit::EditSession& session) {
    if (made_.session == 0)
        return;
    // Another document or level, or a view that never came, is not where the
    // shape was made: let it go rather than select something later by surprise.
    constexpr u32 kMadeFrames = 600;
    if (made_.session != session.Serial() || made_.level != session.Level() || ++made_.frames > kMadeFrames) {
        made_ = {};
        return;
    }
    if (preparing_ || session.HasLive())
        return;
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // A view of the mesh as it is now, not as it was before the shape went in.
    const auto ready = [&](u32 m) -> const edit::PreparedMesh* {
        const edit::PreparedMesh* view = views.Of(m);
        if (!view || m >= offered_.size() || !offered_[m] || m >= model.meshes.size())
            return nullptr;
        if ((m < views.wanted.size() && !(views.wanted[m] == view->key)) ||
            (m < views.preparing.size() && views.preparing[m]))
            return nullptr;
        return view;
    };
    const edit::MeshLevel level = made_.level;
    edit::ElementSelections& picks = session.ElementPicksToChange();
    if (made_.mesh != ~0u) {
        const edit::PreparedMesh* view = ready(made_.mesh);
        if (!view)
            return;
        picks.ClearAt(level);
        edit::RunElementCommand(picks.Of(made_.mesh), level, edit::ElementCommand::All,
                                view->View(model, made_.mesh), view->points);
        made_ = {};
        return;
    }
    // A shell: the faces of the mesh that took it whose every corner is one the
    // shape was made with -- its numbering is the view's, so it is found by place.
    for (u32 m = 0; m < offered_.size(); ++m)
        if (offered_[m] && !ready(m))
            return;
    Vector3f low = made_.shell.front();
    Vector3f high = low;
    for (const Vector3f& p : made_.shell) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const f32 slack = std::max((high - low).length() * 1e-5f, 1e-5f);
    const auto made = [&](const Vector3f& p) {
        if (p.x < low.x - slack || p.y < low.y - slack || p.z < low.z - slack || p.x > high.x + slack ||
            p.y > high.y + slack || p.z > high.z + slack)
            return false;
        for (const Vector3f& q : made_.shell)
            if (std::abs(p.x - q.x) <= slack && std::abs(p.y - q.y) <= slack && std::abs(p.z - q.z) <= slack)
                return true;
        return false;
    };
    for (u32 m = 0; m < offered_.size(); ++m) {
        if (!offered_[m])
            continue;
        const edit::PreparedMesh* view = ready(m);
        const wem::Mesh& seen = view->View(model, m);
        if (!seen.hasConnectivity())
            continue;
        const wem::geom::Topology& topology = seen.topology();
        const std::span<const Vector3f> at =
            seen.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        std::vector<u32> faces;
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            if (topology.isDeleted(wem::geom::FaceId(f)))
                continue;
            bool all = true;
            for (const wem::geom::HalfedgeId h : topology.fh(wem::geom::FaceId(f))) {
                const u32 v = topology.from(h).index();
                if (v >= at.size() || !made(at[v])) {
                    all = false;
                    break;
                }
            }
            if (all)
                faces.push_back(f);
        }
        if (faces.empty())
            continue;
        picks.ClearAt(level);
        edit::ElementSelection& selection = picks.Of(m);
        if (level == edit::MeshLevel::Polygon) {
            selection.polygons.SetAll(faces);
        } else {
            // As its polygons, taken to this level; the Polygon level's own
            // selection is left as it was.
            const edit::IndexSelection kept = selection.polygons;
            selection.polygons.SetAll(faces);
            edit::ConvertElementSelection(selection, edit::MeshLevel::Polygon, level, false, seen, view->points);
            selection.polygons = kept;
        }
        break;
    }
    made_ = {};
}

bool ElementOverlay::RunWeldRing(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    // The threshold is a distance in the model's own units, so draw the
    // distance (UX §5.3): a ring at every point it measures from, and one at
    // the middle to drag. Before this it was a number in a panel and the only
    // way to learn what it meant was to press Weld and read the vertex count.
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return false;
    const edit::MeshLevel level = session.Level();
    const edit::ElementScope scope = Scope(session);
    const edit::SelectionFrame frame = edit::FrameOfSelection(scope, level, false);
    if (!frame.any)
        return false;
    edit::ElementTools& tools = session.ElementToolState();

    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const Vector3f mapped = ::whiteout::transform_normal(Vector3f{0, 0, 1}, toRender);
    const f32 scale = mapped.length();
    if (!(scale > 1e-9f))
        return false;

    // The count, kept until the selection, the document or the threshold moves.
    if (weldSerial_ != session.SelectionSerial() || weldGeneration_ != session.Generation() ||
        weldFor_ != tools.weldThreshold) {
        weldSerial_ = session.SelectionSerial();
        weldGeneration_ = session.Generation();
        weldFor_ = tools.weldThreshold;
        weldCount_ = edit::CountWeld(scope, level, tools.weldThreshold);
    }
    // Zero means each mesh's own default, so the ring is drawn at what the
    // press would actually use rather than at nothing.
    const f32 radius = std::max(weldCount_.used, 0.0f) * scale;

    // Every point it measures from, thin, so the ring at the middle is not a
    // claim about one vertex. Capped: a thousand circles is a smear, not a
    // picture.
    constexpr usize kMostRings = 160;
    const std::vector<Vector3f> points = edit::SelectedPointPositions(scope, level);
    const f32 dpi = ImGuiDpiScale();
    constexpr ImU32 kFaint = IM_COL32(226, 232, 244, 90);
    for (usize i = 0; i < points.size() && i < kMostRings; ++i) {
        ImVec2 centre;
        ImVec2 edge;
        const Vector3f at = ::whiteout::transform_point(points[i], toRender);
        if (!tools::WorldToScreen(camera_, at, &centre))
            continue;
        // The radius measured on screen rather than assumed: a ring drawn at a
        // fixed pixel size would be a picture of a threshold nobody set.
        if (!tools::WorldToScreen(camera_, at + Vector3f{radius, 0, 0}, &edge))
            continue;
        const f32 px = std::hypot(edge.x - centre.x, edge.y - centre.y);
        if (px >= 1.5f)
            dl->AddCircle(centre, px, kFaint, 0, 1.0f * dpi);
        else
            dl->AddCircleFilled(centre, 1.5f * dpi, kFaint);
    }

    tools::HandleOptions h;
    h.owner = tools::GizmoOwner::Elements;
    h.dpiScale = dpi;
    h.inputEnabled = !blocked;
    h.shape = tools::HandleShape::Ring;
    h.origin = ::whiteout::transform_point(frame.origin, toRender);
    // Facing the eye, because a threshold has no plane of its own: it is a
    // sphere, and the ring is the circle of it the user can grab.
    h.direction = camera_.forward;
    h.radius = 0.0f;
    h.value = radius;
    h.low = 0.0f;
    h.high = std::max(frame.radius * 4.0f, radius * 4.0f) * scale;
    char readout[64];
    std::snprintf(readout, sizeof(readout), "%.3f", weldCount_.used);
    h.readout = readout;
    const tools::HandleResult r = tools::DrawHandle(dl, camera_, h);
    if (r.changed)
        tools.weldThreshold = std::max(r.value / scale, 0.0f);
    return r.hovered || r.dragging;
}

bool ElementOverlay::RunArmed(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor || armed_ == edit::ToolId::None)
        return false;
    // A right click drops it, as it cancels an open preview (§5.4): the same
    // button means the same thing whichever kind of tool is in flight, and the
    // wheel stands down while one is.
    if (!stepping_ && RightClicked(blocked)) {
        Disarm();
        return true;
    }
    if (armed_ == edit::ToolId::Weld)
        return RunWeldRing(dl, session, blocked);
    if (armed_ == edit::ToolId::Divide || armed_ == edit::ToolId::Primitive) {
        const Matrix44f toRender =
            edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
        if (armed_ == edit::ToolId::Divide) {
            DrawDivideTicks(dl, session, toRender);
            return false;
        }
        // The shape as the steps have measured it so far (UX §7.6). The clicks
        // are `RunPickStep`'s, as every other stepped tool's are; this draws.
        DrawPrimitive(dl, session, toRender);
        return false;
    }
    // To Polygons has its edges lit by `DrawDissolveEdges`, which runs for the
    // panel's hover too; Detach has nothing of its own to draw, and what both
    // were missing is the box, which `RunCaddy` puts up for any armed tool.
    // A construction tool's picture is its preview, which `Build` draws.
    if (armed_ == edit::ToolId::ToPolygons || armed_ == edit::ToolId::Detach || Constructs(armed_))
        return false;
    const edit::ElementTools& tools = session.ElementToolState();
    // A choice in the caddy moves the plane: picking Y is asking to see the Y
    // plane, not to be told about it.
    // Make Planar's plane is the selection's own, so another selection is
    // another plane.
    const u32 key = PlacementKey(armed_, tools);
    if (key != armedAxis_ && ShowsResult(armed_)) {
        // Not armed again: that would apply the preview.
        armedPlane_ = armed_ == edit::ToolId::Mirror ? MirrorStart(tools) : SymmetryStart(tools);
        armedAxis_ = key;
    } else if (key != armedAxis_ || (armed_ == edit::ToolId::MakePlanar && session.SelectionSerial() != armedSerial_)) {
        const edit::ToolId tool = armed_;
        armed_ = edit::ToolId::None; // so ArmTool re-places rather than applying
        ArmTool(tool);
        armedAxis_ = key;
    }
    if (!armedPlane_.any)
        return false;

    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    f32 scale = 1.0f;
    const tools::GizmoFrame g = RenderFrame(armedPlane_, toRender, &scale);
    const f32 radius = std::max(armedPlane_.radius, 1e-3f) * std::max(scale, 1e-6f);

    // The plane itself, and which half a Remove -- or a Symmetrize -- keeps.
    // With Each part there is a plane per part, drawn by the preview; the
    // gizmo still stands here and moves them all.
    if (Symmetric(armed_)) {
        PlacedSpan span = SpanOf(armedPlane_, placing_.low, placing_.high);
        for (u32 a = 0; a < 3; ++a) {
            span.low[a] *= scale;
            span.high[a] *= scale;
        }
        DrawSymmetryForm(dl, camera_, g, span, tools, armed_ == edit::ToolId::Symmetry);
    } else if (!(armed_ == edit::ToolId::MakePlanar && tools.planarEachPart)) {
        tools::DrawPlane(dl, camera_, g, radius, ImGuiDpiScale(),
                         armed_ == edit::ToolId::Slice && tools.sliceMode == 2, tools.sliceKeepPositive);
    }
    // What each one will do with it, drawn where it will happen.
    if (armed_ == edit::ToolId::Slice)
        DrawCutLine(dl, session, toRender);
    else if (armed_ == edit::ToolId::MakePlanar)
        DrawPlanarPreview(dl, session, toRender);

    // Every plane is placed the same way: the same gizmo, the same delta, the
    // same plane read back by the same Apply. Slice at the Mesh level stays a
    // press (§4.2); Symmetrize and Mirror are placed up there too.
    // While a step is still asking for something, the pointer is the step's
    // and the gizmo stands down: it comes back once the step is answered.
    if (stepping_)
        return true;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Elements;
    options.mode = session.Gizmo().tool == edit::TransformTool::Rotate ? tools::GizmoMode::Rotate
                                                                       : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius * 0.75f;
    options.dpiScale = ImGuiDpiScale();
    options.inputEnabled = !blocked;
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, g, options);
    if (result.changed || result.began) {
        // The delta is in render space: back into the document's, and applied to
        // the plane it was grabbed from rather than accumulated, because the
        // gizmo hands back the TOTAL since `began`.
        const Matrix44f toDoc = Matrix44f::inverse(toRender);
        const Matrix44f delta = toRender * result.delta * toDoc;
        if (result.began)
            planeAtGrab_ = armedPlane_;
        armedPlane_.origin = ::whiteout::transform_point(planeAtGrab_.origin, delta);
        for (i32 a = 0; a < 3; ++a) {
            const Vector3f moved = ::whiteout::transform_normal(planeAtGrab_.axis[a], delta);
            if (moved.length() > 1e-9f)
                armedPlane_.axis[a] = moved.normalized();
        }
    }
    if (ShowsResult(armed_)) {
        // The last one is at the hand's rest: the gizmo's, or a slider's.
        PreviewPlaced(session, !result.dragging && !ImGui::IsAnyItemActive());
        // A preview is up, and a click on it selects nothing.
        return placing_.shown || result.hovered || result.dragging;
    }
    return result.hovered || result.dragging;
}

void ElementOverlay::DrawCutLine(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender) {
    // Where the plane meets the surface, face by face: the cut before it is
    // made (UX §5.1). Two crossings per face is the ordinary case, and a face
    // the plane misses contributes none.
    const edit::MeshLevel level = session.Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(session) : Scope(session);
    const Vector3f normal = armedPlane_.axis[2];
    const f32 offset = normal.dot(armedPlane_.origin);
    constexpr ImU32 kCut = IM_COL32(255, 214, 92, 235);
    const f32 dpi = ImGuiDpiScale();
    for (const u32 m : edit::TopologyMeshes(scope, level)) {
        const edit::PreparedMesh* view = scope.views.Of(m);
        if (!view)
            continue;
        const wem::Mesh& mesh = view->View(session.Document().models[session.ModelIndex()], m);
        if (!mesh.hasConnectivity())
            continue;
        // At the Polygon level Slice cuts the SELECTED faces (§3.14), so the
        // line is drawn across those and no others: a line over a face the cut
        // will not reach is a picture of an edit that is not going to happen.
        const edit::ElementSelection* picks =
            level == edit::MeshLevel::Polygon ? session.ElementPicks().Find(m) : nullptr;
        const wem::geom::Topology& topology = mesh.topology();
        const std::vector<Vector3f>& at = view->cast.positions;
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            if (topology.isDeleted(wem::geom::FaceId(f)))
                continue;
            if (picks && !picks->polygons.Contains(f))
                continue;
            ImVec2 ends[2];
            u32 found = 0;
            for (const wem::geom::HalfedgeId h : topology.fh(wem::geom::FaceId(f))) {
                if (found == 2)
                    break;
                const u32 a = topology.from(h).value();
                const u32 b = topology.to(h).value();
                if (a >= at.size() || b >= at.size())
                    continue;
                const f32 da = normal.dot(at[a]) - offset;
                const f32 db = normal.dot(at[b]) - offset;
                if ((da > 0.0f) == (db > 0.0f) || std::abs(da - db) < 1e-12f)
                    continue;
                const f32 t = da / (da - db);
                const Vector3f cut = at[a] + (at[b] - at[a]) * t;
                if (tools::WorldToScreen(camera_, ::whiteout::transform_point(cut, toRender), &ends[found]))
                    ++found;
            }
            if (found == 2)
                dl->AddLine(ends[0], ends[1], kCut, 1.6f * dpi);
        }
    }
}

void ElementOverlay::RunCaddy(edit::EditSession& session) {
    // It belongs to the open gesture, so it needs no opening and no closing of
    // its own: it appears with the tool and goes with it, whether the ribbon,
    // a key or the wheel started it. That is the whole of UX §1.3's fix -- no
    // call site had to learn about it.
    const edit::LiveGesture* open = OpenTool(session);
    // An open gesture, else a press waiting with its plane up (§5). Both are a
    // tool in flight with something to set, which is all the box needs to know.
    const edit::ToolId tool = open ? edit::ToolOf(open->tool, open->level) : armed_;
    if (tool == edit::ToolId::None) {
        caddy_.Close();
        return;
    }
    // Only on the frame it appears: the anchor walks the selection, and a box
    // that re-placed itself every frame could not be dragged anywhere.
    if (caddy_.Tool() != tool) {
        f32 clear = 0.0f;
        const ImVec2 at = CaddyAnchor(session, &clear);
        caddy_.Open(tool, at, clear);
    }
    AmountRange amount;
    if (open) {
        amount.value = open->amount;
        const auto [low, high] = edit::LiveAmountRange(session);
        amount.low = low;
        amount.high = high;
        // A pixel of the field's drag is a pixel of the view's, at the
        // selection's depth: 0.01 a pixel crawled on a model a hundred units
        // across. A hinge's amount is degrees, and keeps the field's own.
        if (open->tool != edit::LiveTool::Hinge)
            amount.speed = WorldPerPixel(session);
    }
    // What the tool would do, where the tool is. Weld's is the one that turns
    // an unreadable distance into a sentence (UX §5.3).
    char note[128];
    const char* line = nullptr;
    bool lineLate = false;
    if (tool == edit::ToolId::Weld && !weldCount_.capped && weldCount_.of != 0) {
        i18n::Format(note, sizeof(note), "edit.mesh.tool.weld.count",
                     static_cast<int>(weldCount_.merging), static_cast<int>(weldCount_.of),
                     static_cast<int>(weldCount_.into));
        line = note;
    } else if (tool == edit::ToolId::ToPolygons) {
        const ShownCount counts = DissolveCounts();
        if (counts)
            i18n::Format(note, sizeof(note), "edit.mesh.tool.dissolved",
                         static_cast<int>(counts->joined), static_cast<int>(counts->of));
        line = counts ? note : ui::Awaited(counts.late);
        lineLate = counts && counts.late;
    } else if (tool == edit::ToolId::ControlGizmo && latticeOpen_) {
        // Points and not cells, since points are what the hand picks up.
        const wem::geom::Lattice& lattice = lattice_.lattice;
        i18n::Format(note, sizeof(note), "edit.mesh.tool.lattice.count",
                     static_cast<int>(lattice.points[0]), static_cast<int>(lattice.points[1]),
                     static_cast<int>(lattice.points[2]), static_cast<int>(latticePicks_.Count()));
        line = note;
    }
    std::string onto;
    if (tool == edit::ToolId::Conform) {
        onto = ConformOnto(session, session.ElementToolState().shape.conformTarget);
        line = onto.c_str();
    }
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    caddy_.Within(view.min, view.max);
    const ToolCaddy::Outcome out =
        caddy_.Build(session.Level(), session.ElementToolState(), amount, Refusal(), line, {}, lineLate);
    FieldEdited(out.edit);
    // A hand on the angle is asking which edges go (UX §7.5). An armed To
    // Polygons lights them anyway; this is what lets To Quads, which is a
    // gesture and not an armed tool, light them from its own rows.
    if (out.edit.hovered && (tool == edit::ToolId::ToQuads || tool == edit::ToolId::ToPolygons))
        AskDissolvePreview(tool);
    // After the fields: these three end the tool the fields were read from.
    if (out.cancel) {
        if (open) {
            CancelGesture();
        } else {
            // An armed tool's own Cancel ends it, STEPS AND ALL: steps left
            // standing would go on asking for clicks that have nothing left to
            // answer them, and the box they were writing into has gone.
            StopSteps();
            Disarm();
        }
    } else if (out.repeat) {
        if (open) {
            ApplyAndRepeat();
        } else {
            // A press has nothing to carry on from, so the "+" applies it and
            // STARTS it again on what it made -- started, not merely armed: a
            // tool that is placed or stepped out needs its steps back, and
            // armed alone it would stand there answering nothing.
            const edit::ToolId again = armed_;
            ApplyArmed();
            StartTool(again);
        }
    } else if (out.apply) {
        if (open) {
            ApplyGesture();
        } else {
            // Apply at whatever the steps had measured by then, and then down:
            // the same reason Cancel puts them down.
            ApplyArmed();
            StopSteps();
        }
    }
    // The pointer over the box is not the pointer over the view.
    wantsMouse_ = wantsMouse_ || out.hovered;
}

ImVec2 ElementOverlay::CaddyAnchor(edit::EditSession& session, f32* clear) {
    *clear = 0.0f;
    // Create's place is wherever the next click puts it, so a box opened at the
    // shape would stand on the spot being drawn on and take its clicks: it
    // waits in the view's top-left corner, under the viewport bar.
    if (armed_ == edit::ToolId::Primitive) {
        const ui::Rect view = ui::ViewportRect(ctx_.app);
        return ImVec2(view.min.x, view.min.y + ImGui::GetFontSize() * 8.5f);
    }
    // Where the tool is, which is where the user is looking. The pointer is the
    // fallback and not the rule: started from the ribbon it would be on a
    // button, and at the Mesh level there is no element frame to stand on.
    if (const model::Actor* actor = ctx_.app.Playback().FocusActor()) {
        edit::SelectionFrame frame = ToolFrame(session, false);
        // Nothing selected to stand on -- the Mesh level, or a tool started on
        // an empty selection -- and an armed tool has a place of its own: the
        // plane it put up, or the shape it is measuring out. That is still
        // "where the tool is", and it beats the pointer, which a headless shot
        // does not even have on screen.
        if (!frame.any && armed_ != edit::ToolId::None && armedPlane_.any)
            frame = armedPlane_;
        // A lattice reaches past what it bends, and its points are what the
        // hand goes for: the box stands clear of the whole cage.
        if (latticeOpen_ && !lattice_.lattice.controls.empty()) {
            Vector3f sum{0, 0, 0};
            for (const Vector3f& control : lattice_.lattice.controls)
                sum = sum + control;
            frame.origin = sum * (1.0f / static_cast<f32>(lattice_.lattice.controls.size()));
            frame.radius = 0.0f;
            for (const Vector3f& control : lattice_.lattice.controls)
                frame.radius = std::max(frame.radius, (control - frame.origin).length());
            frame.any = true;
        }
        // Circularize's cylinder the same, whose far side is off the selection.
        if (const edit::LiveGesture* open = session.Live(); open && open->tool == edit::LiveTool::Circularize) {
            const edit::ShapedCircle& circle = session.State<edit::ShapedCircle>();
            frame.origin = circle.stand;
            frame.radius = std::hypot(open->amount, std::max((circle.high - circle.low) * 0.5f, circle.fitted * 0.5f));
            Vector3f ahead, up;
            if (CameraInDocument(session, ahead, up))
                frame.axis[0] = cross(ahead, up).normalized();
            frame.any = true;
        }
        if (frame.any) {
            const Matrix44f toRender =
                edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
            ImVec2 at;
            ImVec2 edge;
            if (tools::WorldToScreen(camera_, ::whiteout::transform_point(frame.origin, toRender), &at)) {
                // How far it reaches on screen, measured rather than guessed:
                // one point of the selection's own radius, projected.
                const Vector3f out = frame.origin + frame.axis[0] * frame.radius;
                if (frame.radius > 0.0f &&
                    tools::WorldToScreen(camera_, ::whiteout::transform_point(out, toRender), &edge))
                    *clear = std::hypot(edge.x - at.x, edge.y - at.y);
                return at;
            }
        }
    }
    return ImGui::GetIO().MousePos;
}

void ElementOverlay::ReplanLive() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    if (!open)
        return;
    // Straight into the open gesture's own start, which re-plans it in place:
    // through `StartTool` it would be applied first and a second one opened
    // on what it made.
    const edit::ElementTools& tools = session->ElementToolState();
    switch (open->tool) {
    case edit::LiveTool::Extrude:
        Show(edit::BeginExtrude(Scope(*session), open->level, edit::ExtrudeParamsOf(tools)));
        break;
    case edit::LiveTool::ExtrudeBorder:
        Show(edit::BeginExtrudeBorder(Scope(*session), open->level, edit::EdgeExtrudeParamsOf(tools)));
        break;
    case edit::LiveTool::Inset:
        Show(InsetsEdges(*open)
                 ? edit::BeginInsetEdges(Scope(*session), open->level, edit::EdgeInsetParamsOf(tools))
                 : edit::BeginInset(Scope(*session), open->level, edit::InsetParamsOf(tools)));
        break;
    case edit::LiveTool::Chamfer:
        Show(edit::BeginChamfer(Scope(*session), open->level, edit::ChamferParamsOf(tools, open->level)));
        break;
    case edit::LiveTool::Connect:
        Connect();
        break;
    case edit::LiveTool::ToQuads:
        ToQuads();
        break;
    case edit::LiveTool::LoopCut: {
        if (loopCutEdge_ == ~0u)
            break;
        wem::geom::ConnectParams params;
        params.segments = std::max<u32>(1, session->ElementToolState().connectSegments);
        Show(edit::BeginLoopCut(Scope(*session), loopCutMesh_, loopCutEdge_, params));
        break;
    }
    // A new count is a new lattice (3ds Max's Set Number of Points).
    case edit::LiveTool::Lattice:
        RefitLatticeNow(false);
        break;
    case edit::LiveTool::Poke:
        Show(edit::BeginPoke(Scope(*session), open->level, edit::PokeParamsOf(tools)));
        break;
    case edit::LiveTool::Relax:
    case edit::LiveTool::SetFlow:
    case edit::LiveTool::Conform:
    case edit::LiveTool::Straighten:
    case edit::LiveTool::SpaceEvenly:
    case edit::LiveTool::Circularize:
    case edit::LiveTool::Solidify:
        PlanShape(*session, open->level, open->tool);
        break;
    // A hinge has no type, and a move and a cut have nothing to re-plan. A
    // symmetry is planned again by the frame that sees its settings differ.
    case edit::LiveTool::Symmetry:
    case edit::LiveTool::Symmetrize:
    case edit::LiveTool::Mirror:
    case edit::LiveTool::Hinge:
    case edit::LiveTool::Cut:
    case edit::LiveTool::Move:
        break;
    }
}

void ElementOverlay::ArmClickMode(ClickMode mode) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session)
        session->Settle();
    // A second press puts it down; either way it is the one tool in hand
    // (DRF-2), so whatever else was armed or stepping goes down with it.
    const ClickMode next = clickMode_ == mode ? ClickMode::None : mode;
    PutDownTool();
    clickMode_ = next;
    place_ = PlaceNow(session);
    refusal_ = nullptr;
}

void ElementOverlay::ArmTargetWeld() {
    if (ctx_.app.Edit().Session())
        ArmClickMode(ClickMode::TargetWeld);
}

void ElementOverlay::ArmTurn() {
    ArmClickMode(ClickMode::Turn);
}

f32 ElementOverlay::EdgeParameterAt(edit::EditSession& session, const edit::ElementPick& pick, ImVec2 at) {
    const edit::PreparedMesh* view = pick.Hit() ? Views(session).Of(pick.mesh) : nullptr;
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!view || !actor || pick.element * 2 + 1 >= view->cast.edgeVertex.size()) {
        return 0.5f;
    }
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const Vector3f first = view->cast.positions[view->cast.edgeVertex[pick.element * 2]];
    const Vector3f second = view->cast.positions[view->cast.edgeVertex[pick.element * 2 + 1]];
    ImVec2 a;
    ImVec2 b;
    if (!tools::WorldToScreen(camera_, ::whiteout::transform_point(first, toRender), &a) ||
        !tools::WorldToScreen(camera_, ::whiteout::transform_point(second, toRender), &b)) {
        return 0.5f;
    }
    // Where the pointer falls along the edge on screen, which is where the
    // click asked for the split.
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = dx * dx + dy * dy;
    if (length <= 1e-6f) {
        return 0.5f;
    }
    const f32 t = std::clamp(((at.x - a.x) * dx + (at.y - a.y) * dy) / length, 0.f, 1.f);
    // Undo the perspective divide before placing the point on the model.
    const auto clip = toRender * PickViewAt(at).viewProjection;
    const f32 wa = edit::ToClipPoint(clip, first).w, wb = edit::ToClipPoint(clip, second).w;
    return wa > 0 && wb > 0 ? t * wa / ((1.f - t) * wb + t * wa) : t;
}

void ElementOverlay::RunCutMode(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    if (cutting_ && !session.HasLive()) {
        PutDownTool(); // settled outside the viewport
        return;
    }
    if (blocked)
        return;
    if (cutting_ && !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
        if (cutSteps_.empty()) {
            CancelGesture();
            clickMode_ = ClickMode::Cut;
            SyncDraft(session);
            return;
        }
        if (Show(edit::ReplayCut(
                session, cutMesh_,
                std::span<const edit::CutStep>(cutSteps_).first(cutSteps_.size() - 1))))
            return;
        cutFrom_ = cutSteps_.back().from;
        cutFromAt_ = cutSteps_.back().start;
        cutSteps_.pop_back();
        cutHasSegments_ = !cutSteps_.empty();
        refusal_ = nullptr;
        UpdateViews(session, offered_);
        return;
    }
    // A right click leaves the tool at once, keeping what is cut: Esc is what
    // drops it.
    if (hotkeys::Pressed(hotkeys::Hotkey::Apply) || RightClicked(false)) {
        ApplyGesture();
        return;
    }

    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const auto project = [&](const Vector3f& pos, ImVec2& px) {
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(pos, toRender), &px);
    };
    const ImVec2 at = ImGui::GetIO().MousePos;
    const f32 dpi = ImGuiDpiScale();
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_PlotLinesHovered);
    const ImU32 rim = ImGui::GetColorU32(ImGuiCol_WindowBg);
    ImVec2 fromPx;
    const bool anchor = cutting_ && project(cutFromAt_, fromPx);
    if (anchor) {
        dl->AddCircleFilled(fromPx, 5 * dpi, rim);
        dl->AddCircleFilled(fromPx, 3.5f * dpi, ink);
    }

    const auto targets = Targets(session);
    const edit::PickView pick = PickViewAt(at);
    const auto& io = ImGui::GetIO();
    const auto cutPick =
        edit::PickCutTarget(targets, pick, dpi, io.KeyShift ? (io.KeyCtrl ? 4u : 10u) : 0u);
    const auto& hit = cutPick.hit;
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (!hit.Hit() || (cutting_ && hit.mesh != cutMesh_)) {
        if (anchor)
            dl->AddLine(fromPx, at, ImGui::GetColorU32(ImGuiCol_TextDisabled), dpi);
        refusal_ = hit.Hit() ? edit::RefusalKey(wem::geom::ModelRefusal::DifferentMeshes) : nullptr;
        cutGeneration_ = ~0u;
        return;
    }
    const edit::PreparedMesh* view = Views(session).Of(hit.mesh);
    if (!view)
        return;
    wem::geom::CutPoint point;
    Vector3f pointAt{0.0f, 0.0f, 0.0f};
    if (cutPick.vertex) {
        // The pick names a point of the view; the cut wants one of its members,
        // and the first is the one the fan walks from.
        const std::span<const u32> members = view->points.membersOf(hit.element);
        point.vertex = members.empty() ? hit.element : members.front();
        if (point.vertex < view->cast.positions.size())
            pointAt = view->cast.positions[point.vertex];
    } else {
        point.edge = hit.element;
        point.t = cutPick.t;
        if (static_cast<usize>(hit.element) * 2 + 1 < view->cast.edgeVertex.size()) {
            const Vector3f a = view->cast.positions[view->cast.edgeVertex[hit.element * 2]];
            const Vector3f b = view->cast.positions[view->cast.edgeVertex[hit.element * 2 + 1]];
            pointAt = a + (b - a) * point.t;
        }
    }
    ImVec2 snap;
    if (!project(pointAt, snap))
        return;
    Vector3f ray = camera_.forward;
    if (anchor)
        tools::ScreenToRay(camera_, fromPx, nullptr, &ray);
    const Vector3f plane = cross(::whiteout::transform_normal(ray, Matrix44f::inverse(toRender)),
                                 pointAt - cutFromAt_);
    if (anchor) {
        // Wait for the pointer to settle before planning a trial cut on a copy.
        if (cutGeneration_ != session.Generation() || cutCandidate_.vertex != point.vertex ||
            cutCandidate_.edge != point.edge || cutCandidate_.t != point.t ||
            !(cutPlane_ == plane)) {
            cutCandidate_ = point;
            cutGeneration_ = session.Generation();
            cutPlane_ = plane;
            cutCheckAt_ = ImGui::GetTime() + 0.12;
            refusal_ = nullptr;
        } else if (!clicked && cutCheckAt_ > 0 && ImGui::GetTime() >= cutCheckAt_) {
            auto trial = session.Document().models[session.ModelIndex()].meshes[hit.mesh];
            refusal_ = edit::RefusalKey(wem::geom::PlanCut(trial, cutFrom_, point, plane).refusal);
            cutCheckAt_ = 0;
        }
        dl->AddLine(fromPx, snap, rim, 4 * dpi);
        dl->AddLine(fromPx, snap,
                    refusal_ ? ui::kPointerRefused : ink, 2 * dpi);
    }
    if (!cutPick.vertex) {
        char percent[16];
        std::snprintf(percent, sizeof(percent), "%.1f%%", point.t * 100);
        ui::DrawPointerReadout(ImGui::GetForegroundDrawList(), percent);
    }
    // A round vertex and a square edge split stay distinct at every selection level.
    const int sides = cutPick.vertex ? 16 : 4;
    dl->AddCircle(snap, 6 * dpi, rim, sides, 4 * dpi);
    dl->AddCircle(snap, 6 * dpi, ink, sides, 2 * dpi);
    if (cutPick.midpoint) {
        dl->AddCircleFilled(snap, 3 * dpi, rim);
        dl->AddCircleFilled(snap, 2 * dpi, ink);
    }
    if (!clicked)
        return;
    refusal_ = nullptr;
    if (!cutting_) {
        const edit::ToolRefusal opened = edit::BeginCut(Scope(session), hit.mesh);
        if (opened.Refused()) {
            Show(opened);
            return;
        }
        cutting_ = true;
        edit::Advance(draft_);
        cutMesh_ = hit.mesh;

        cutFrom_ = point;
        cutFromAt_ = pointAt;
        return;
    }
    u32 end = wem::kInvalidIndex;
    const edit::ToolRefusal cut = edit::RunCutSegment(Scope(session), cutMesh_, cutFrom_, point, plane, &end);
    Show(cut);
    if (!cut.Refused()) {
        cutSteps_.push_back({cutFrom_, point, cutFromAt_, plane});
        // The next segment starts where this one ended, which the cut
        // renumbered: an edge click is now a vertex of its own.
        cutFrom_ = {};
        cutFrom_.vertex = end;
        cutHasSegments_ = true;
        cutFromAt_ = pointAt;
    }
    UpdateViews(session, offered_);
}

void ElementOverlay::RunPolygonMode(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    hovered_ = {};
    // An edit under the chain -- an Undo, another tool's press -- renumbers
    // what its corners name.
    if (!polygonCorners_.empty() && polygonGeneration_ != session.Generation()) {
        polygonCorners_.clear();
        polygonRefusal_ = nullptr;
    }
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const auto project = [&](const Vector3f& pos, ImVec2& px) {
        return tools::WorldToScreen(camera_, ::whiteout::transform_point(pos, toRender), &px);
    };
    const f32 dpi = ImGuiDpiScale();
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_PlotLinesHovered);
    const ImU32 rim = ImGui::GetColorU32(ImGuiCol_WindowBg);
    std::vector<ImVec2> placed;
    for (const wem::geom::PolygonCorner& corner : polygonCorners_) {
        ImVec2 px;
        if (!project(corner.at, px))
            break;
        placed.push_back(px);
    }
    const bool shown = placed.size() == polygonCorners_.size();

    // Where the next corner goes: back on the first, which closes; a vertex in
    // reach; the surface; else, once one stands, the view's plane through the
    // last. The reach is fixed, so what a click takes never depends on what
    // is lit.
    enum class Next : u8 { None, Close, Vertex, Surface, Space };
    Next next = Next::None;
    wem::geom::PolygonCorner corner;
    u32 mesh = polygonMesh_;
    const char* why = nullptr;
    const ImVec2 at = ImGui::GetIO().MousePos;
    const f32 reach = edit::kSnapPixels * dpi;
    if (!blocked) {
        if (shown && placed.size() >= 3 && std::hypot(at.x - placed[0].x, at.y - placed[0].y) <= reach) {
            next = Next::Close;
        } else {
            const std::vector<edit::PickTarget> targets = Targets(session);
            const edit::PickView view = PickViewAt(at);
            const edit::ElementPick point = edit::PickVertex(targets, view);
            Vector3f onSurface{0.0f, 0.0f, 0.0f};
            const edit::ElementPick face = edit::PickPolygon(targets, view, &onSurface);
            const edit::PreparedMesh* seen = point.Hit() ? Views(session).Of(point.mesh) : nullptr;
            const std::span<const u32> members = seen ? seen->points.membersOf(point.element) : std::span<const u32>{};
            Vector3f ahead;
            Vector3f up;
            if (seen && point.pixels <= reach && !members.empty() && members.front() < seen->cast.positions.size()) {
                next = Next::Vertex;
                mesh = point.mesh;
                corner.vertex = members.front();
                corner.at = seen->cast.positions[corner.vertex];
                for (const wem::geom::PolygonCorner& taken : polygonCorners_)
                    if (taken.vertex != wem::geom::kInvalidId && point.mesh == polygonMesh_ &&
                        seen->points.pointOfVertex(taken.vertex) == point.element)
                        why = edit::RefusalKey(wem::geom::ModelRefusal::WouldRepeatVertex);
            } else if (face.Hit()) {
                next = Next::Surface;
                mesh = face.mesh;
                corner.face = face.element;
                corner.at = onSurface;
            } else if (!polygonCorners_.empty() && CameraInDocument(session, ahead, up) &&
                       RayMeetsPlane(camera_, at, Matrix44f::inverse(toRender), polygonCorners_.back().at,
                                     ahead.normalized(), &corner.at)) {
                next = Next::Space;
            }
            if (next != Next::None && !polygonCorners_.empty() && mesh != polygonMesh_)
                why = edit::RefusalKey(wem::geom::ModelRefusal::DifferentMeshes);
        }
    }
    refusal_ = why ? why : polygonRefusal_;

    // The polygon as it would close: filled faintly, its sides drawn, the
    // side that closes it dashed.
    std::vector<ImVec2> outline = placed;
    ImVec2 candidate;
    const bool showsCandidate =
        shown && next != Next::None && next != Next::Close && project(corner.at, candidate);
    if (showsCandidate)
        outline.push_back(candidate);
    if (shown && outline.size() >= 3)
        dl->AddConcavePolyFilled(outline.data(), static_cast<int>(outline.size()),
                                 ImGui::GetColorU32(ImGuiCol_PlotLinesHovered, 0.18f));
    for (usize i = 0; shown && i + 1 < placed.size(); ++i) {
        dl->AddLine(placed[i], placed[i + 1], rim, 4 * dpi);
        dl->AddLine(placed[i], placed[i + 1], ink, 2 * dpi);
    }
    if (showsCandidate && !placed.empty())
        dl->AddLine(placed.back(), candidate, why ? ui::kPointerRefused : ink, 2 * dpi);
    if (shown && outline.size() >= 3) {
        const ImVec2 from = outline.back();
        const ImVec2 to = outline.front();
        const f32 length = std::hypot(to.x - from.x, to.y - from.y);
        const f32 dash = 6 * dpi;
        for (f32 s = 0; length > 0 && s < length; s += 2 * dash) {
            const f32 e = std::min(s + dash, length);
            dl->AddLine(ImVec2(from.x + (to.x - from.x) * s / length, from.y + (to.y - from.y) * s / length),
                        ImVec2(from.x + (to.x - from.x) * e / length, from.y + (to.y - from.y) * e / length), ink,
                        1.5f * dpi);
        }
    }
    for (usize i = 0; i < placed.size(); ++i) {
        const f32 size = i == 0 && next == Next::Close ? 7.0f : 4.5f;
        dl->AddCircleFilled(placed[i], (size + 1.5f) * dpi, rim);
        dl->AddCircleFilled(placed[i], size * dpi, ink);
    }
    // A round vertex, a square on the surface, a faint ring in space.
    if (showsCandidate) {
        const ImU32 colour = why                   ? ui::kPointerRefused
                             : next == Next::Space ? ImGui::GetColorU32(ImGuiCol_TextDisabled)
                                                   : ink;
        const int sides = next == Next::Surface ? 4 : 16;
        dl->AddCircle(candidate, 6 * dpi, rim, sides, 4 * dpi);
        dl->AddCircle(candidate, 6 * dpi, colour, sides, 2 * dpi);
    }

    if (blocked)
        return;
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && !polygonCorners_.empty()) {
        polygonCorners_.pop_back();
        polygonRefusal_ = nullptr;
        return;
    }
    if (hotkeys::Pressed(hotkeys::Hotkey::Apply)) {
        ClosePolygon(session);
        return;
    }
    // The way out never makes a polygon: the first corner and Enter do.
    if (RightClicked(false)) {
        PutDownTool();
        return;
    }
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    if (next == Next::Close) {
        ClosePolygon(session);
        return;
    }
    if (next == Next::None || why)
        return;
    if (polygonCorners_.empty())
        polygonMesh_ = mesh;
    polygonCorners_.push_back(corner);
    polygonGeneration_ = session.Generation();
    polygonRefusal_ = nullptr;
}

void ElementOverlay::ClosePolygon(edit::EditSession& session) {
    if (polygonCorners_.size() < 3) {
        polygonRefusal_ = edit::RefusalKey(wem::geom::ModelRefusal::CapTooShort);
        return;
    }
    // With no border to say which way it faces, it faces the view.
    Vector3f ahead;
    Vector3f up;
    if (!CameraInDocument(session, ahead, up))
        return;
    const edit::ToolRefusal made = edit::RunCreatePolygonAt(Scope(session), session.Level(), polygonMesh_,
                                                            polygonCorners_, ahead * -1.0f);
    // A refusal keeps the corners, so one can be taken back and tried again.
    if (Show(made)) {
        polygonRefusal_ = refusal_;
        return;
    }
    polygonCorners_.clear();
    polygonRefusal_ = nullptr;
    UpdateViews(session, offered_);
}

void ElementOverlay::ArmInsertVertex() {
    ArmClickMode(ClickMode::InsertVertex);
}

void ElementOverlay::ArmSwiftLoop() {
    if (LoopCutArmed() && !swift_)
        clickMode_ = ClickMode::None;
    ArmClickMode(ClickMode::LoopCut);
    swift_ = true;
    swiftDragging_ = false;
}

void ElementOverlay::ArmLoopCut() {
    if (SwiftArmed())
        clickMode_ = ClickMode::None;
    swift_ = false;
    ArmClickMode(ClickMode::LoopCut);
}

void ElementOverlay::ArmCut() {
    if (edit::EditSession* session = ctx_.app.Edit().Session()) {
        session->Settle();
        // A cut's points are placed in space, so it waits for rest too.
        if (clickMode_ != ClickMode::Cut && SyncedPose(*session)) {
            Show({.viewer = edit::ViewerRefusal::Posed});
            return;
        }
    }
    ArmClickMode(ClickMode::Cut);
}

void ElementOverlay::ArmEditTriangulation() {
    ArmClickMode(ClickMode::EditTriangulation);
}

void ElementOverlay::ToPolygons() {
    StartTool(edit::ToolId::ToPolygons);
}

void ElementOverlay::Retriangulate() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    Show(edit::RunRetriangulate(scope, level));
}

void ElementOverlay::Triangulate() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    Show(edit::RunTriangulate(scope, level));
}

namespace {

/// A document's counts lines (`EditSession::State`).
struct CountsHeld {
    edit::DerivedValue<ElementOverlay::CountKey, edit::JoinCount> join;
    edit::DerivedValue<ElementOverlay::CountKey, edit::JoinCount> dissolve;
    edit::DerivedValue<ElementOverlay::CountKey, u32> retopo;
};

} // namespace

template <class Plan>
ElementOverlay::ShownCount ElementOverlay::Counted(edit::DerivedValue<CountKey, edit::JoinCount>& counts,
                                                   edit::EditSession& session, const std::array<f32, 3>& params,
                                                   Plan plan) {
    const CountKey key{session.Generation(), session.SelectionSerial(), session.Level(),
                       session.MeshPicks().Items(), params};
    const ShownCount last = counts.Last(key);
    // None starts mid-drag: the count is of where the document comes to rest.
    if (last.fresh || last.working || Dragging())
        return last;
    // Of the views, at the Mesh level too: prepared once, off the frame, for
    // every count and for the level opened next.
    const std::vector<u8> offered = OfferedAt(session);
    UpdateViews(session, offered);
    if (preparing_)
        return last;
    return counts.Latest(
        key, session.Workers(),
        [&] { return edit::TakeCountInput({session, Views(session), offered}, session.Level()); }, plan);
}

ElementOverlay::ShownCount ElementOverlay::DissolveCounts() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return {};
    const edit::ElementTools& tools = session->ElementToolState();
    return Counted(session->State<CountsHeld>().dissolve, *session,
                   {tools.dissolveAngle, tools.dissolveFlagged ? 1.0f : 0.0f},
                   [params = edit::DissolveParamsOf(tools)](edit::CountInput input) {
                       return edit::CountToPolygons(std::move(input), params);
                   });
}

void ElementOverlay::Weld() {
    StartTool(edit::ToolId::Weld);
}

void ElementOverlay::WeldNow() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunWeld(Scope(*session), session->Level(), session->ElementToolState().weldThreshold));
}

void ElementOverlay::Collapse() {
    PressTool(edit::ToolId::Collapse);
}

void ElementOverlay::Remove() {
    PressTool(edit::ToolId::Remove);
}

void ElementOverlay::Delete() {
    PressTool(edit::ToolId::Delete);
}

void ElementOverlay::Cap() {
    PressTool(edit::ToolId::Cap);
}

void ElementOverlay::Flip() {
    PressTool(edit::ToolId::Flip);
}

void ElementOverlay::Sharpen(bool hard) {
    PressTool(hard ? edit::ToolId::Hard : edit::ToolId::Soft);
}

void ElementOverlay::PressTool(edit::ToolId tool) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // One tool in hand (DRF-5): a press is a start like any other, so whatever
    // was armed goes down; and with nothing selected it asks for its target,
    // then runs (`RunFinishedTool`), rather than refusing in another tool's
    // caddy. At a level it has no use at, the press says why itself.
    if (!edit::RunsAt(tool, session->Level())) {
        PutDownTool();
        refusal_ = nullptr;
        RunPress(*session, tool);
        return;
    }
    StartTool(tool);
}

void ElementOverlay::RunPress(edit::EditSession& session, edit::ToolId tool) {
    const edit::ElementScope scope = Scope(session);
    const edit::MeshLevel level = session.Level();
    switch (tool) {
    case edit::ToolId::Collapse:
        Show(edit::RunCollapse(scope, level));
        break;
    case edit::ToolId::Remove:
        Show(edit::RunRemove(scope, level));
        break;
    case edit::ToolId::Delete:
        Show(edit::RunDelete(scope, level));
        break;
    case edit::ToolId::Cap:
        Show(edit::RunCap(scope, level));
        break;
    case edit::ToolId::Flip:
        Show(edit::RunFlip(scope, level));
        break;
    case edit::ToolId::Duplicate:
        Show(edit::RunDuplicate(scope, level));
        break;
    case edit::ToolId::CreatePolygon:
        Show(edit::RunCreatePolygon(scope, level));
        break;
    case edit::ToolId::Hard:
    case edit::ToolId::Soft:
        Show(edit::RunSharpen(scope, level, tool == edit::ToolId::Hard));
        break;
    default:
        break;
    }
}

void ElementOverlay::Extrude() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    // The Border level extrudes its whole border and the Edge level the border
    // run it has picked; the Polygon level extrudes its faces. One button, and
    // the level says which (§5.3) -- so every way in (the ribbon, Shift+E, the
    // wheel, the caddy's repeat) gets the third meaning from this one line.
    const edit::MeshLevel level = session->Level();
    StartTool(level == edit::MeshLevel::Border || level == edit::MeshLevel::Edge
                  ? edit::ToolId::ExtrudeBorder
                  : edit::ToolId::Extrude);
}

void ElementOverlay::Inset() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    StartTool(edit::ToolId::Inset);
}

void ElementOverlay::Poke() {
    if (!ctx_.app.Edit().Session())
        return;
    refusal_ = nullptr;
    StartTool(edit::ToolId::Poke);
}

void ElementOverlay::Hinge() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    StartTool(edit::ToolId::Hinge);
}

void ElementOverlay::Chamfer() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    StartTool(edit::ToolId::Chamfer);
}

void ElementOverlay::DetachArmed() {
    StartTool(edit::ToolId::Detach);
}

void ElementOverlay::Detach(edit::DetachTo to) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunDetach(Scope(*session), session->Level(), to));
}

void ElementOverlay::Duplicate() {
    PressTool(edit::ToolId::Duplicate);
}

void ElementOverlay::CreatePolygon() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    session->Settle();
    refusal_ = nullptr;
    if (!PolygonArmed()) {
        // Loose vertices selected are a polygon already: Blender's F fills them.
        // At the Border level that is Cap's key, so there it always draws.
        if (session->Level() == edit::MeshLevel::Vertex &&
            session->ElementPicks().CountAt(edit::MeshLevel::Vertex).first >= 3) {
            PutDownTool();
            RunPress(*session, edit::ToolId::CreatePolygon);
            return;
        }
        // A corner may be placed in space, so it waits for the rest, as Cut does.
        if (SyncedPose(*session)) {
            Show({.viewer = edit::ViewerRefusal::Posed});
            return;
        }
    }
    ArmClickMode(ClickMode::CreatePolygon);
}

void ElementOverlay::Bridge() {
    StartTool(edit::ToolId::Bridge);
}

void ElementOverlay::Primitive(edit::PrimitiveKind kind) {
    // The button said which shape; the steps say where it goes and how big it
    // is, and the caddy says how round and how finely cut (UX §7.6). A shape is
    // measured out the way the node editor measures a collision shape -- click
    // to place it, move and click to size its base, move and click to raise it
    // -- because a box is a box whichever workspace makes one.
    if (armed_ == edit::ToolId::Primitive && armedKind_ == kind) {
        // The same shape again applies it, as every other armed tool does, at
        // whatever the steps had measured by then.
        StopSteps();
        ApplyArmed();
        return;
    }
    // A DIFFERENT shape re-arms with that one rather than making the last, and
    // takes that shape's steps: a sphere has a radius where a box has a base.
    armedKind_ = kind;
    if (armed_ == edit::ToolId::Primitive)
        armed_ = edit::ToolId::None;
    StartTool(edit::ToolId::Primitive);
}

void ElementOverlay::Symmetrize() {
    StartTool(edit::ToolId::Symmetrize);
}

bool ElementOverlay::SymmetryOn() const {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !edit::AnySymmetry(*session))
        return false;
    // Its own test and not `SymmetryMeshes`, which wants the views: a button
    // asks this every frame.
    const bool whole = session->Level() == edit::MeshLevel::Mesh;
    for (u32 m = 0; m < offered_.size(); ++m)
        if (offered_[m] && (!whole || session->MeshPicks().Contains(m)) && edit::SymmetryOf(*session, m))
            return true;
    return false;
}

void ElementOverlay::Symmetry() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // Its plane is up: the same button is Apply.
    if (armed_ != edit::ToolId::Symmetry && SymmetryOn()) {
        PutDownTool();
        refusal_ = nullptr;
        const edit::MeshLevel level = session->Level();
        Show(edit::EndSymmetry(PlacedScope(*session, edit::ToolId::Symmetry), level));
        return;
    }
    PlaceSymmetry();
}

void ElementOverlay::PlaceSymmetry() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session && session->Level() == edit::MeshLevel::Mesh && session->MeshPicks().Empty()) {
        Show({.model = wem::geom::ModelRefusal::EmptySelection});
        return;
    }
    StartTool(edit::ToolId::Symmetry);
}

void ElementOverlay::MakePlanar() {
    StartTool(edit::ToolId::MakePlanar);
}

void ElementOverlay::Connect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::ElementTools& tools = session->ElementToolState();
    wem::geom::ConnectParams params;
    params.segments = std::max<u32>(1, tools.connectSegments);
    // Before the start, which renumbers what the rail was read from. A re-plan
    // comes back through here, so the rail is taken again from the selection
    // the last one left -- the new edges, which is where the slide now is.
    if (session->Level() == edit::MeshLevel::Edge)
        HoldSlideRailFromSelection(*session);
    else
        slideRail_ = false;
    Show(edit::RunConnect(Scope(*session), session->Level(), params));
}

void ElementOverlay::Divide() {
    StartTool(edit::ToolId::Divide);
}

void ElementOverlay::Slice() {
    StartTool(edit::ToolId::Slice);
}

f32 ElementOverlay::Amount() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    return open ? open->amount : 0.0f;
}

void ElementOverlay::SetAmount(f32 amount) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !session->HasLive())
        return;
    edit::SetLiveAmount(*session, amount);
    livePending_ = true; // written this frame if the actor is up, else the next
}

void ElementOverlay::ApplyAndRepeat() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    if (!open)
        return;
    if (!OpenTool(*session)) { // a symmetry leaves nothing to start again on
        ApplyGesture();
        return;
    }
    const edit::LiveTool tool = open->tool;
    const f32 amount = open->amount;
    ApplyGesture();
    // The tool's output is selected, so starting it again works on what it
    // just made: 3ds Max's caddy "+". Its views are the ones Apply left.
    UpdateViews(*session, offered_);
    // Max's "+" keeps the settings, the height with them, so a row of the same
    // extrusions is one key each.
    const auto again = [&] {
        const edit::LiveGesture* next = session->Live();
        if (next && next->tool == tool)
            SetAmount(amount);
    };
    switch (tool) {
    case edit::LiveTool::Extrude:
    case edit::LiveTool::ExtrudeBorder:
        Extrude();
        again();
        break;
    case edit::LiveTool::Inset:
        Inset();
        again();
        break;
    case edit::LiveTool::Poke:
        Poke();
        again();
        break;
    case edit::LiveTool::Hinge:
        Hinge(); // asks for its edge again: the last one is inside the swing now
        break;
    case edit::LiveTool::Chamfer:
        Chamfer();
        break;
    case edit::LiveTool::Connect:
        Connect();
        break;
    case edit::LiveTool::LoopCut:
        ArmLoopCut(); // the next ring is a click away, as the first was
        break;
    case edit::LiveTool::Cut:
        ArmCut(); // another cut, elsewhere
        break;
    case edit::LiveTool::ToQuads:
        ToQuads();
        break;
    case edit::LiveTool::Relax:
    case edit::LiveTool::SetFlow:
    case edit::LiveTool::Conform:
    case edit::LiveTool::Straighten:
    case edit::LiveTool::SpaceEvenly:
    case edit::LiveTool::Circularize:
    case edit::LiveTool::Solidify:
        StartTool(edit::ToolOf(tool, session->Level()));
        again();
        break;
    // A fresh lattice round what the last one bent.
    case edit::LiveTool::Lattice:
        ControlGizmo();
        break;
    case edit::LiveTool::Symmetry:
    case edit::LiveTool::Symmetrize:
    case edit::LiveTool::Mirror:
    case edit::LiveTool::Move:
        break;
    }
}

void ElementOverlay::RepeatExtrude() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->HasLive())
        return;
    // The level's own Extrude, by its own last amount.
    const bool polygons = session->Level() == edit::MeshLevel::Polygon;
    const edit::ToolId tool = polygons ? edit::ToolId::Extrude : edit::ToolId::ExtrudeBorder;
    if (!edit::RunsAt(tool, session->Level()))
        return;
    refusal_ = nullptr;
    const edit::ElementTools& tools = session->ElementToolState();
    const f32 last = polygons ? tools.extrudeLast : tools.edgeLast;
    if (last == 0.0f)
        return;
    // On what is selected, never a pick: the key repeats, it does not ask.
    if (!HaveTarget(*session)) {
        Show({.model = wem::geom::ModelRefusal::EmptySelection});
        return;
    }
    StartTool(tool);
    const edit::LiveGesture* open = session->Live();
    if (!open || edit::ToolOf(open->tool) != tool)
        return;
    SetAmount(last);
    ApplyGesture();
}

edit::SelectionFrame ElementOverlay::ToolFrame(edit::EditSession& session, bool local) {
    edit::SelectionFrame frame = edit::FrameOfSelection(Scope(session), session.Level(), local);
    const edit::LiveGesture* open = session.Live();
    // What a strip or a rim leaves selected goes with the amount; where its
    // vertices started stands still.
    if (!open || (open->tool != edit::LiveTool::ExtrudeBorder && !InsetsEdges(*open)))
        return frame;
    Vector3f sum{0, 0, 0};
    f32 count = 0.0f;
    for (const wem::geom::ModelPlan& plan : open->plans)
        for (const wem::geom::VertexMotion& motion : plan.motions) {
            sum = sum + motion.base;
            count += 1.0f;
        }
    if (count == 0.0f)
        return frame;
    frame.any = true;
    frame.origin = sum * (1.0f / count);
    f32 reach = 0.0f;
    for (const wem::geom::ModelPlan& plan : open->plans)
        for (const wem::geom::VertexMotion& motion : plan.motions)
            reach += (motion.base - frame.origin).length();
    frame.radius = reach / count;
    return frame;
}

f32 ElementOverlay::WorldPerPixel(edit::EditSession& session) {
    const edit::SelectionFrame frame = ToolFrame(session, false);
    ImVec2 here;
    ImVec2 up;
    if (!frame.any || !tools::WorldToScreen(camera_, frame.origin, &here) ||
        !tools::WorldToScreen(camera_, frame.origin + camera_.up, &up)) {
        return 0.01f;
    }
    const f32 pixels = std::abs(up.y - here.y);
    return pixels > 1e-3f ? 1.0f / pixels : 0.01f;
}

void ElementOverlay::ToQuads() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    Show(edit::BeginToQuads(scope, level, edit::JoinParamsOf(session->ElementToolState())));
}

void ElementOverlay::Retopologize() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || retopoRunning_)
        return;
    refusal_ = nullptr;
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    session->Settle();
    const std::vector<u32> meshes = edit::TopologyMeshes(scope, level);
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    auto job = std::make_shared<edit::RetopoJob>(
        edit::PrepareRetopo(model, meshes, session->ElementToolState(), MakeRetopoQuantizer()));
    if (job->empty()) {
        refusal_ = "edit.mesh.retopo.nothing";
        return;
    }
    retopoRunning_ = true;
    retopoStatus_ = {};
    // By serial, not by pointer, as Heat does: a document closed while the
    // run is out can leave its address to the next one opened.
    const u64 owner = session->Serial();
    const u32 generation = session->Generation();
    const std::string title = i18n::tr("edit.mesh.retopo.task");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title, 0);
            edit::retopo::RetopoControl control;
            control.cancelled = [&monitor] { return monitor.Cancelled(); };
            control.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            edit::SolveRetopo(*job, control);
            return io::TaskResult::Ok();
        },
        [this, job, owner, generation](const io::TaskOutcome& outcome) {
            FinishRetopo(*job, owner, generation, outcome.ok, outcome.cancelled || job->cancelled);
        },
        /*cancellable=*/true, /*modal=*/true);
}

void ElementOverlay::FinishRetopo(const edit::RetopoJob& job, u64 owner, u32 generation, bool ok, bool cancelled) {
    using Outcome = RetopoStatus::Outcome;
    retopoRunning_ = false;
    retopoStatus_.seconds = job.seconds;
    retopoStatus_.summary = edit::SummarizeRetopo(job);
    const edit::RetopoSummary& summary = retopoStatus_.summary;
    std::printf("[viewer] Retopologize: %u mesh(es), %u quads, %u other faces, %u irregular, %u kept (%u no try "
                "held), %u by the patch layout, floor %u, %u failed, %.1f s%s\n",
                summary.meshes, summary.quads, summary.otherFaces, summary.irregular, summary.piecesKept,
                summary.piecesBroken, summary.fellBack, summary.floor, summary.failed, job.seconds,
                cancelled ? " (cancelled)" : "");
    if (cancelled) {
        retopoStatus_.outcome = Outcome::Cancelled;
        return;
    }
    if (!ok || retopoStatus_.summary.meshes == 0) {
        retopoStatus_.outcome = Outcome::Failed;
        return;
    }
    // The document it was taken from, as it was taken, or nothing: an undo,
    // a tab switch or a live write meanwhile moves the generation.
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session == nullptr || session->Serial() != owner || session->Generation() != generation) {
        retopoStatus_.outcome = Outcome::Stale;
        return;
    }
    edit::MeshGeometryEdit edit = edit::FinishRetopo(*session, job);
    retopoStatus_.outcome = edit.empty() ? Outcome::Failed : Outcome::Written;
    if (!edit.empty())
        session->Commit(std::move(edit));
}

u32 ElementOverlay::RetopoTriangles() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return 0;
    // The meshes the presses take, read without preparing a view: every one
    // offered at the Mesh level, those with picked polygons below it.
    const CountKey key{session->Generation(), session->SelectionSerial(), session->Level(),
                       session->MeshPicks().Items(), {}};
    return session->State<CountsHeld>().retopo.Now(key, [&] {
        const std::vector<u8> offered = OfferedAt(*session);
        const bool meshLevel = session->Level() == edit::MeshLevel::Mesh;
        std::vector<u32> meshes;
        for (u32 m = 0; m < offered.size(); ++m) {
            const edit::ElementSelection* picks = session->ElementPicks().Find(m);
            if (offered[m] && (meshLevel || (picks && !picks->At(edit::MeshLevel::Polygon).Empty())))
                meshes.push_back(m);
        }
        return edit::RetopoTriangles(session->Document().models[session->ModelIndex()], meshes);
    });
}

ElementOverlay::ShownCount ElementOverlay::JoinCounts() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return {};
    const edit::ElementTools& tools = session->ElementToolState();
    return Counted(session->State<CountsHeld>().join, *session,
                   {tools.joinFaceAngle, tools.joinShapeAngle, tools.joinFlagged ? 1.0f : 0.0f},
                   [params = edit::JoinParamsOf(tools)](edit::CountInput input) {
                       return edit::CountToQuads(std::move(input), params);
                   });
}

void ElementOverlay::ApplyGesture() {
    if (ShowsResult(armed_)) {
        ApplyArmed();
        StopSteps();
        return;
    }
    if (CutArmed() && cutting_ && !cutHasSegments_) {
        CancelGesture(); // A lone anchor should leave no Undo entry.
        return;
    }
    if (CutArmed())
        PutDownTool();
    // What the tool left (Q2) is still so once applied; a refusal is not.
    if (refusal_ != said_.c_str())
        refusal_ = nullptr;
    edit::EditSession* session = ctx_.app.Edit().Session();
    pickingAim_ = false;
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    const edit::LiveTool tool = open ? open->tool : edit::LiveTool::Move;
    const f32 amount = open ? open->amount : 0.0f;
    if (!session || !session->ApplyLive())
        return;
    if (const bool turning = std::exchange(aimDrag_, {}).on; std::exchange(circleDrag_, {}).on || turning)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    if (tool == edit::LiveTool::Extrude)
        session->ElementToolState().extrudeLast = amount;
    else if (tool == edit::LiveTool::ExtrudeBorder)
        session->ElementToolState().edgeLast = amount;
    else
        edit::KeepShapeAmount(session->ElementToolState().shape, tool, amount);
    // A finish that refused put the mesh back: a Chamfer at 0 says so (Q3).
    if (const edit::ToolRefusal applied = edit::AppliedOutcome(*session); applied.Refused())
        Show(applied);
}

void ElementOverlay::CancelGesture() {
    if (ShowsResult(armed_)) {
        StopSteps();
        Disarm();
        return;
    }
    if (CutArmed())
        PutDownTool();
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->CancelLive();
    if (moving_ && gizmoDrag_ && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        cancelHeld_ = true;
    amountDragging_ = false;
    pickingAim_ = false;
    circleDrag_ = {};
    aimDrag_ = {};
    // A move's gizmo or the tool's own handle, whichever is held.
    tools::ResetGizmo(tools::GizmoOwner::Elements);
    moving_ = false;
    gizmoDrag_ = false;
    hingeWaiting_ = false;
    drag_ = {};
    refusal_ = nullptr;
}

bool ElementOverlay::Escape() {
    if (pickingAim_) {
        pickingAim_ = false;
        return true;
    }
    if (auto* session = ctx_.app.Edit().Session()) {
        if (bool& picking = session->State<edit::TransformPivot>().picking) {
            picking = false;
            return true;
        }
    }
    if (stepping_) {
        // The whole tool, its plane, shape or preview with it: one press.
        StopSteps();
        Disarm();
        return true;
    }
    if (armed_ != edit::ToolId::None) {
        Disarm();
        return true;
    }
    if (clickMode_ != ClickMode::None) {
        if (CutArmed())
            CancelGesture();
        else
            PutDownTool();
        refusal_ = nullptr;
        return true;
    }
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (moving_ || (session && session->HasLive())) {
        CancelGesture();
        return true;
    }
    return false;
}

void ElementOverlay::MoveForShot(Vector3f by, bool end, bool weld, u8 gestures, bool rebuildLast) {
    shotMove_ = {1, by, end, weld, std::max<u8>(gestures, 1), rebuildLast};
    if (edit::EditSession* session = ctx_.app.Edit().Session()) {
        session->State<edit::ElementSnap>() = {weld, edit::SnapFeature::Vertex, weld};
    }
}

void ElementOverlay::ToQuadsForShot(bool apply) {
    shotQuads_ = apply ? 2 : 1;
}

void ElementOverlay::ExtrudeForShot(f32 amount, u8 apply) {
    shotExtrude_ = true;
    shotAmount_ = amount;
    shotExtrudeApply_ = apply;
}

void ElementOverlay::HingeForShot(f32 degrees) {
    shotHinge_ = true;
    shotAmount_ = degrees;
}

void ElementOverlay::ConnectForShot(f32 amount, u32 segments) {
    shotAmount_ = amount;
    shotConnect_ = std::max<u32>(1, segments);
}

void ElementOverlay::SelectBorderRunForShot() {
    shotEdgeRun_ = true;
}

void ElementOverlay::ExtrudeEdgeForShot(f32 amount) {
    shotEdgeRun_ = true;
    shotExtrudeEdge_ = true;
    shotAmount_ = amount;
}

void ElementOverlay::ChamferForShot(f32 amount) {
    shotChamfer_ = true;
    shotAmount_ = amount;
}

void ElementOverlay::RunShotMove(edit::EditSession& session) {
    const edit::ElementViews& views = Views(session);
    if (shotMove_.stage == 1) {
        // began, as the gizmo's: the first edit writes the view and asks for
        // the rebuild the live writes then wait for. The weld moves one point:
        // the first of the selection.
        const std::vector<u32> meshes = edit::SelectedMeshes(Scope(session), session.Level());
        if (meshes.empty()) {
            shotMove_.stage = 3;
            return;
        }
        const u32 mesh = meshes.front();
        const edit::PreparedMesh& view = *views.Of(mesh);
        u32 primary = session.ElementPicks().Find(mesh)->vertices.Items().front();
        if (shotMove_.weld) {
            const u32 point = view.points.pointOfVertex(primary);
            std::vector<u32> members(view.points.membersOf(point).begin(), view.points.membersOf(point).end());
            std::sort(members.begin(), members.end());
            edit::ElementSelections& picks = session.ElementPicksToChange();
            picks.ClearAt(edit::MeshLevel::Vertex);
            picks.Of(mesh).vertices.SetAll(members);
        }
        const model::Actor* actor = ctx_.app.Playback().FocusActor();
        dragFrame_ = edit::FrameOfSelection(Scope(session), session.Level(), false);
        if (!actor || Show(edit::BeginMove(Scope(session), session.Level(), drag_, mesh, primary))) {
            shotMove_.stage = 3;
            return;
        }
        docToRender_ = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
        renderToDoc_ = Matrix44f::inverse(docToRender_);
        dragDelta_ = Matrix44f::identity();
        moving_ = true;
        shotMove_.stage = 2;
        std::printf("[viewer] Mesh: shot move began on actor %u\n", actor->handle);
        return;
    }
    if (shotMove_.stage != 2)
        return;
    for (const edit::MoveDrag::Part& part : drag_.parts)
        if (part.mesh >= views.drawn.size() || views.drawn[part.mesh].empty())
            return; // the rebuilt actor's maps are not up yet
    Matrix44f delta = Matrix44f::translation(shotMove_.by);
    std::optional<Vector3f> snapTo;
    if (shotMove_.weld && !drag_.parts.empty()) {
        // Onto the nearest point along an edge from the primary: Weld on Snap
        // then closes that edge.
        const edit::PreparedMesh* view = views.Of(drag_.primaryMesh);
        if (view) {
            const wem::Mesh& mesh = view->View(session.Document().models[session.ModelIndex()], drag_.primaryMesh);
            const wem::geom::Topology& topology = mesh.topology();
            f32 nearest = std::numeric_limits<f32>::max();
            for (const wem::geom::HalfedgeId h : topology.voh(wem::geom::VertexId(drag_.primaryVertex))) {
                const Vector3f at = view->cast.positions[topology.to(h).value()];
                const f32 d = (at - drag_.primarySeen).length();
                if (d > 0.0f && d < nearest) {
                    nearest = d;
                    snapTo = at;
                }
            }
        }
        if (snapTo)
            delta = Matrix44f::translation(*snapTo - drag_.primarySeen);
    }
    edit::MoveTo(session, drag_, delta, snapTo, session.ElementToolState().recomputeNormals);
    dragDelta_ = delta;
    livePending_ = !LiveWrite(session);
    if (shotMove_.end) {
        const u32 before = session.Document().models[session.ModelIndex()].meshes[drag_.primaryMesh].vertexCount();
        const u32 mesh = drag_.primaryMesh;
        const u32 rebuilds = session.RebuildSerial();
        Show(edit::EndMove(Scope(session), drag_, shotMove_.weld && drag_.snapped));
        moving_ = false;
        gizmoDrag_ = false;
        const bool kept = session.RebuildSerial() == rebuilds && !session.Stale();
        const model::Actor* drawing = ctx_.app.Playback().FocusActor();
        std::printf("[viewer] Mesh: shot move ended on actor %u, mesh %u %u -> %u vertices, %zu entries, %s\n",
                    drawing ? drawing->handle : 0u, mesh, before,
                    session.Document().models[session.ModelIndex()].meshes[mesh].vertexCount(), session.JournalSize(),
                    kept ? "actor kept" : "redraw owed");
        if (shotMove_.gestures > 1) {
            --shotMove_.gestures;
            shotMove_.stage = 1;
            return;
        }
        if (shotMove_.rebuildLast)
            session.RequestRebuild();
    }
    shotMove_.stage = 3;
}

// ---- The Control Gizmo (3ds Max's FFD Box) ----------------------------------------

namespace {

/// Whether @p p is inside @p polygon (screen pixels), by the even-odd rule: a
/// marquee's four corners or a lasso's many.
bool InsidePolygon(std::span<const ImVec2> polygon, ImVec2 p) {
    bool inside = false;
    for (usize i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const ImVec2 a = polygon[i];
        const ImVec2 b = polygon[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            inside = !inside;
    }
    return inside;
}

} // namespace

void ElementOverlay::ControlGizmo() {
    // The same button twice is Apply, as it is for every armed tool: a lattice
    // put round the shape it just bent would start over from rest.
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session && LatticeAlive(*session)) {
        ApplyGesture();
        return;
    }
    StartTool(edit::ToolId::ControlGizmo);
}

void ElementOverlay::Boolean(u32 op) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::ElementTools& tools = session->ElementToolState();
    // The button of the operation already up applies it, as a plane tool's
    // does; another operation's switches it (the tool reads the setting).
    if (boolean_.IsOpen()) {
        if (tools.booleanOp == op)
            boolean_.Apply(*session);
        else
            tools.booleanOp = op;
        return;
    }
    tools.booleanOp = op;
    refusal_ = nullptr;
    session->Settle();
    StopSteps();
    Disarm();
    // Made at rest (D5): a pose shows none of what it would cut.
    if (PlacesInSpace(edit::ToolId::Boolean) && SyncedPose(*session)) {
        Show({.viewer = edit::ViewerRefusal::Posed});
        return;
    }
    if (const char* refused = boolean_.Start(*session))
        refusal_ = refused;
}

void ElementOverlay::ApplyBoolean() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        boolean_.Apply(*session);
}

void ElementOverlay::CancelBoolean() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        boolean_.Cancel(*session);
}

void ElementOverlay::Mirror() {
    StartTool(edit::ToolId::Mirror);
}

void ElementOverlay::BeginControlGizmo(edit::EditSession& session) {
    refusal_ = nullptr;
    const edit::MeshLevel level = session.Level();
    // Up there it bends the selected meshes, and there is nothing else it could.
    if (level == edit::MeshLevel::Mesh && session.MeshPicks().Empty()) {
        Show({.model = wem::geom::ModelRefusal::EmptySelection});
        return;
    }
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(session) : Scope(session);
    const edit::TransformOptions& opts = session.Gizmo();
    // The box stands on the axes the Space row names as it opens, as 3ds Max's
    // stands on its object's: World by default, the selection's own frame for
    // Local, the bone it hangs from for Parent, and the screen's for View.
    edit::SelectionFrame frame = edit::FrameOfSelection(scope, level, opts.space == edit::TransformSpace::Local);
    if (!frame.any) {
        Show({.model = wem::geom::ModelRefusal::EmptySelection});
        return;
    }
    edit::SelectionFrame bone;
    edit::AlignToBone(scope, level, bone);
    if (opts.space == edit::TransformSpace::Parent)
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = bone.axis[a];
    if (opts.space == edit::TransformSpace::View) {
        if (const model::Actor* actor = ctx_.app.Playback().FocusActor()) {
            tools::GizmoFrame view;
            tools::AlignToView(view, camera_);
            const Matrix44f toDocument = Matrix44f::inverse(
                edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space));
            for (i32 a = 0; a < 3; ++a)
                frame.axis[a] = ::whiteout::transform_normal(view.axis[a], toDocument);
        }
    }
    // Square and unit, which the lattice's coordinates assume; the third keeps
    // the side it had.
    Vector3f axes[3];
    axes[0] = frame.axis[0].length() > 1e-9f ? frame.axis[0].normalized() : Vector3f{1, 0, 0};
    axes[1] = frame.axis[1] - axes[0] * frame.axis[1].dot(axes[0]);
    axes[1] = axes[1].length() > 1e-6f ? axes[1].normalized() : cross(Vector3f{0, 0, 1}, axes[0]).normalized();
    axes[2] = cross(axes[0], axes[1]);
    if (axes[2].dot(frame.axis[2]) < 0.0f)
        axes[2] = axes[2] * -1.0f;
    CloseLattice();
    const edit::ElementTools& tools = session.ElementToolState();
    if (Show(edit::BeginLattice(scope, level, lattice_, axes, tools.latticeDivisions))) {
        lattice_ = {};
        return;
    }
    latticeOpen_ = true;
    latticeSession_ = session.Serial();
    for (u32 a = 0; a < 3; ++a) {
        latticeDivisions_[a] = tools.latticeDivisions[a];
        latticeParent_[a] = bone.axis[a];
    }
}

bool ElementOverlay::LatticeAlive(const edit::EditSession& session) const {
    const edit::LiveGesture* live = session.Live();
    return latticeOpen_ && live && live->tool == edit::LiveTool::Lattice && latticeSession_ == session.Serial();
}

void ElementOverlay::CloseLattice() {
    if (latticeMoving_)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    lattice_ = {};
    latticeOpen_ = false;
    latticeSession_ = 0;
    latticePicks_.Clear();
    latticeSelect_.Cancel();
    latticeMoving_ = false;
    latticeGrab_.clear();
}

void ElementOverlay::RefitLatticeNow(bool keepCount) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !LatticeAlive(*session) || latticeMoving_)
        return;
    const edit::ElementTools& tools = session->ElementToolState();
    if (!keepCount)
        for (u32 a = 0; a < 3; ++a)
            latticeDivisions_[a] = std::clamp<u32>(tools.latticeDivisions[a], 1, wem::geom::kMaxLatticePoints - 1);
    edit::RefitLattice(*session, lattice_, latticeDivisions_, tools.recomputeNormals);
    latticePicks_.Clear();
    livePending_ = !LiveWrite(*session);
}

void ElementOverlay::FieldEdited(const ToolFieldEdit& change) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::LiveGesture* open = session->Live();
    switch (change.param) {
    case edit::ToolParam::None:
        return;
    case edit::ToolParam::Amount:
        SetAmount(change.amount);
        return;
    case edit::ToolParam::LatticeReset:
        RefitLatticeNow(true);
        return;
    case edit::ToolParam::ExtrudePick:
        pickingAim_ = true;
        aimHover_ = {};
        return;
    case edit::ToolParam::ConformPick:
        if (open)
            StepBack(*session);
        return;
    case edit::ToolParam::CirclePick:
        pickingAim_ = open != nullptr;
        aimHover_ = {};
        return;
    case edit::ToolParam::CircleReset:
        edit::ReleaseCircle(session->ElementToolState().shape);
        [[fallthrough]];
    // The radius that fits, now by another measure or on another axis.
    case edit::ToolParam::CircleFit:
        ReplanLive();
        SetAmount(session->State<edit::ShapedCircle>().fitted);
        return;
    case edit::ToolParam::CircleAxis:
        HoldCircleWay(*session);
        break;
    // By hand begins at the way it was going, for the rings to turn from there.
    case edit::ToolParam::ExtrudeAim:
    case edit::ToolParam::EdgeAim: {
        const bool strips = change.param == edit::ToolParam::EdgeAim;
        edit::ElementTools& tools = session->ElementToolState();
        if (open && (strips ? tools.edgeAim : tools.extrudeAim) == edit::ExtrudeAim::Custom)
            (strips ? tools.edgePicked : tools.extrudePicked) = StripsWay(*open, ToolFrame(*session, true).axis[2]);
        break;
    }
    default:
        break;
    }
    // Conform waits for another try: what the last one could not do is no
    // longer so with this changed.
    if (!open && draft_.tool == edit::ToolId::Conform)
        refusal_ = nullptr;
    // A shape follows its slider; the tools that cut new surface wait until it
    // is let go (§5.4).
    if (open && change.replans && (change.released || edit::IsShapeTool(open->tool)))
        ReplanLive();
}

bool ElementOverlay::LatticeSelect(edit::ElementCommand command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !LatticeAlive(*session))
        return false;
    const u32 count = lattice_.lattice.count();
    std::vector<u32> points;
    switch (command) {
    case edit::ElementCommand::All:
        for (u32 c = 0; c < count; ++c)
            points.push_back(c);
        latticePicks_.SetAll(points);
        break;
    case edit::ElementCommand::None:
        latticePicks_.Clear();
        break;
    case edit::ElementCommand::Invert:
        for (u32 c = 0; c < count; ++c)
            if (!latticePicks_.Contains(c))
                points.push_back(c);
        latticePicks_.SetAll(points);
        break;
    default:
        break; // a loop or a grow means nothing on a box of points
    }
    return true;
}

bool ElementOverlay::RunLattice(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return false;
    // A right click puts it down, as it cancels any preview (§5.4).
    if (!latticeMoving_ && RightClicked(blocked)) {
        CancelGesture();
        CloseLattice();
        return true;
    }
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const Matrix44f toDoc = Matrix44f::inverse(toRender);
    wem::geom::Lattice& lattice = lattice_.lattice;
    const u32 count = lattice.count();
    const f32 dpi = ImGuiDpiScale();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    std::vector<ImVec2> px(count);
    std::vector<u8> seen(count, 0);
    for (u32 c = 0; c < count && c < lattice.controls.size(); ++c)
        seen[c] = tools::WorldToScreen(camera_, ::whiteout::transform_point(lattice.controls[c], toRender), &px[c]);

    // The cage and its points under, the gizmo and a marquee over.
    ImDrawListSplitter layers;
    layers.Split(dl, 2);
    layers.SetCurrentChannel(dl, 1);
    bool gizmoHas = false;
    if (!latticePicks_.Empty() || latticeMoving_) {
        const edit::TransformOptions& opts = session.Gizmo();
        edit::SelectionFrame frame = latticeFrame_;
        if (latticeMoving_) {
            // Where the drag has taken the points; its grab and delta are the
            // widget's own, from `began`.
            frame.origin = ::whiteout::transform_point(frame.origin, latticeDelta_);
            for (Vector3f& axis : frame.axis)
                axis = ::whiteout::transform_normal(axis, latticeDelta_);
        } else {
            frame = {};
            frame.any = true;
            Vector3f sum{0, 0, 0};
            for (const u32 c : latticePicks_.Items())
                sum = sum + lattice.controls[c];
            frame.origin = sum * (1.0f / static_cast<f32>(latticePicks_.Count()));
            // Local is the box's own axes: its points move along its edges.
            if (opts.space == edit::TransformSpace::Local)
                for (i32 a = 0; a < 3; ++a)
                    frame.axis[a] = lattice.axis[a];
            else if (opts.space == edit::TransformSpace::Parent)
                for (i32 a = 0; a < 3; ++a)
                    frame.axis[a] = latticeParent_[a];
            else if (opts.space == edit::TransformSpace::View) {
                tools::GizmoFrame view;
                tools::AlignToView(view, camera_);
                for (i32 a = 0; a < 3; ++a)
                    frame.axis[a] = ::whiteout::transform_normal(view.axis[a], toDoc);
            }
        }
        tools::GizmoFrame g;
        g.origin = ::whiteout::transform_point(frame.origin, toRender);
        for (i32 a = 0; a < 3; ++a) {
            const Vector3f axis = ::whiteout::transform_normal(frame.axis[a], toRender);
            g.axis[a] = axis.length() > 1e-12f ? axis.normalized() : g.axis[a];
        }
        // Ctrl inverts the grid snap for the drag, as everywhere else.
        const bool invert = io.KeyCtrl;
        tools::GizmoOptions options;
        options.owner = tools::GizmoOwner::Elements;
        options.mode = opts.tool == edit::TransformTool::Rotate  ? tools::GizmoMode::Rotate
                       : opts.tool == edit::TransformTool::Scale ? tools::GizmoMode::Scale
                                                                 : tools::GizmoMode::Move;
        options.pixelRadius = ui::kGizmoRadius;
        options.dpiScale = dpi;
        if (opts.snapTranslate != invert)
            options.translateSnap = std::max(opts.translateStep, 0.001f);
        if (opts.snapRotate != invert)
            options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * 3.14159265358979f / 180.0f;
        if (opts.snapScale != invert)
            options.scaleSnap = std::max(opts.scaleStepPct, 0.1f) / 100.0f;
        options.inputEnabled = !blocked || latticeMoving_;
        const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, g, options);
        if (result.began && !latticeMoving_) {
            latticeMoving_ = true;
            latticeGrab_ = lattice.controls;
            latticeFrame_ = frame;
            latticeDelta_ = Matrix44f::identity();
        }
        if (latticeMoving_ && (result.changed || result.began)) {
            // The drag is a delta in render space: back into the document's,
            // applied to where each point was at the grab.
            const Matrix44f delta = toRender * result.delta * toDoc;
            for (const u32 c : latticePicks_.Items())
                if (c < latticeGrab_.size() && c < lattice.controls.size())
                    lattice.controls[c] = ::whiteout::transform_point(latticeGrab_[c], delta);
            latticeDelta_ = delta;
            edit::DeformLattice(session, lattice_, session.ElementToolState().recomputeNormals);
            livePending_ = !LiveWrite(session);
        }
        const bool lostGrab =
            latticeMoving_ && !result.ended && !result.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (latticeMoving_ && (result.ended || lostGrab))
            latticeMoving_ = false;
        gizmoHas = result.hovered || result.dragging || latticeMoving_;
    }

    // The point under the pointer, and a click or a marquee that picks by the
    // editor's one rule (`CombineOf`).
    i32 hovered = -1;
    if (!blocked && !gizmoHas && ImGui::IsMousePosValid()) {
        f32 nearest = 9.0f * dpi;
        for (u32 c = 0; c < count; ++c) {
            if (!seen[c])
                continue;
            const f32 d = std::hypot(px[c].x - mouse.x, px[c].y - mouse.y);
            if (d < nearest) {
                nearest = d;
                hovered = static_cast<i32>(c);
            }
        }
    }
    if (!blocked && !gizmoHas && !latticeSelect_.Pressing() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        latticeSelect_.Press(mouse);
    if (latticeSelect_.Pressing() || latticeSelect_.Dragging()) {
        const ui::DragSelect::Step step =
            latticeSelect_.Track(mouse, ImGui::IsMouseDown(ImGuiMouseButton_Left), false, dl);
        std::vector<u32> items;
        if (step == ui::DragSelect::Step::Click) {
            if (hovered >= 0)
                items.push_back(static_cast<u32>(hovered));
            edit::CombineInto(latticePicks_, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click),
                              items);
        } else if (step == ui::DragSelect::Step::Drag) {
            const std::span<const ImVec2> polygon = latticeSelect_.Polygon();
            for (u32 c = 0; c < count; ++c)
                if (seen[c] && polygon.size() >= 3 && InsidePolygon(polygon, px[c]))
                    items.push_back(c);
            edit::CombineInto(latticePicks_, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag),
                              items);
        }
    }

    layers.SetCurrentChannel(dl, 0);
    constexpr ImU32 kCage = IM_COL32(148, 186, 245, 210);
    for (u32 k = 0; k < lattice.points[2]; ++k)
        for (u32 j = 0; j < lattice.points[1]; ++j)
            for (u32 i = 0; i < lattice.points[0]; ++i) {
                const u32 c = lattice.index(i, j, k);
                const u32 next[3] = {i + 1 < lattice.points[0] ? lattice.index(i + 1, j, k) : c,
                                     j + 1 < lattice.points[1] ? lattice.index(i, j + 1, k) : c,
                                     k + 1 < lattice.points[2] ? lattice.index(i, j, k + 1) : c};
                for (const u32 n : next)
                    if (n != c && seen[c] && seen[n])
                        dl->AddLine(px[c], px[n], kCage, 1.2f * dpi);
            }
    // Each point in the colour of its state, the node overlay's: the state
    // repaints the point.
    const f32 half = 3.5f * dpi;
    for (u32 c = 0; c < count; ++c) {
        if (!seen[c])
            continue;
        const bool picked = latticePicks_.Contains(c);
        const bool under = static_cast<i32>(c) == hovered;
        const ui::NodeColors& states = ui::Colors().nodes;
        const ImU32 colour = picked && under ? ui::Ink(states.selectedHovered)
                             : picked        ? ui::Ink(states.selected)
                             : under         ? ui::Ink(states.hovered)
                                             : IM_COL32(196, 216, 250, 255);
        const ImVec2 lo(px[c].x - half, px[c].y - half);
        const ImVec2 hi(px[c].x + half, px[c].y + half);
        dl->AddRectFilled(lo, hi, colour);
        dl->AddRect(lo, hi, IM_COL32(20, 22, 28, 220), 0.0f, 0, 1.0f * dpi);
    }
    layers.Merge(dl);
    // The pointer is the lattice's while it is open: nothing behind it selects.
    return true;
}

void ElementOverlay::RunShotLattice(edit::EditSession& session) {
    if (shotLattice_ == 1) {
        for (u32& d : session.ElementToolState().latticeDivisions)
            d = shotLatticeDivisions_;
        // A patch worth bending: the shot's loop grown twice, as Extrude's is.
        if (session.Level() == edit::MeshLevel::Polygon) {
            Run(edit::ElementCommand::Grow);
            Run(edit::ElementCommand::Grow);
        }
        ControlGizmo();
        shotLattice_ = latticeOpen_ ? 2 : 0;
        return;
    }
    if (shotLattice_ != 2 || !LatticeAlive(session))
        return;
    const edit::ElementViews& views = Views(session);
    for (const edit::LatticeDrag::Part& part : lattice_.parts)
        if (part.mesh >= views.drawn.size() || views.drawn[part.mesh].empty())
            return; // the rebuilt actor's maps are not up yet
    // The far top corner, pulled by the shot's amount in the box's own sizes.
    wem::geom::Lattice& lattice = lattice_.lattice;
    const u32 corner = lattice.index(lattice.points[0] - 1, lattice.points[1] - 1, lattice.points[2] - 1);
    Vector3f by{0, 0, 0};
    for (u32 a = 0; a < 3; ++a)
        by = by + lattice.axis[a] * (shotLatticePull_.data[a] * lattice.size.data[a]);
    lattice.controls[corner] = lattice.controls[corner] + by;
    latticePicks_.Set(corner);
    edit::DeformLattice(session, lattice_, session.ElementToolState().recomputeNormals);
    livePending_ = !LiveWrite(session);
    shotLattice_ = 0;
}

} // namespace whiteout::flakes

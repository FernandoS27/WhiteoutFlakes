#include "ui/workspaces/normals/normals_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_pick.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/select_combine.h"
#include "edit/transform_options.h"
#include "edit/uv_pick.h"
#include "imgui_gizmo.h"
#include "imgui_palette.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/color_theme.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace wem = ::whiteout::models::wem;
using edit::MeshLevel;
using edit::NormalsTool;

/// The most lines drawn at once: past it the model's own are left out, and the
/// selection's still draw. A whole HD unit is some 13,000 fans.
constexpr u32 kMostLines = 20000;

/// Neutral for an automatic normal, violet for a custom one, the theme's
/// selection colour for the selection's (ui/color_theme.h); a mirrored tangent
/// takes the custom colour.
constexpr Vector4f kLine{0.80f, 0.84f, 0.88f, 0.55f};
constexpr Vector4f kLineCustom{0.72f, 0.45f, 0.98f, 1.0f};
constexpr Vector4f kLinePreview{0.35f, 0.9f, 0.55f, 1.0f};

bool AtElements(MeshLevel level) {
    return level != MeshLevel::Mesh;
}

} // namespace

NormalsOverlay::NormalsOverlay(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes)
    : ctx_(ctx), elements_(elements), meshes_(meshes) {}

bool NormalsOverlay::Active() const {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Normals && app.Edit().Session() &&
           app.Playback().FocusActor();
}

edit::ElementScope NormalsOverlay::Scope(edit::EditSession& session) {
    return elements_.UvScope(session);
}

edit::NormalsViewOptions& NormalsOverlay::Options(edit::EditSession& session) const {
    return session.State<edit::NormalsViewOptions>();
}

void NormalsOverlay::Say(const edit::NormalsSaid& said) {
    notice_.clear();
    noticeRefused_ = said.refused;
    if (!said.key)
        return;
    notice_ = i18n::Formatted(said.key, said.numbers[0], said.numbers[1], said.numbers[2]);
}

bool NormalsOverlay::Run(const Command& command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    const edit::NormalsSaid said = command(Scope(*session), session->Level());
    Say(said);
    noticeGeneration_ = session->Generation();
    last_ = command;
    return !said.Refused();
}

void NormalsOverlay::RunLast() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    if (last_) {
        // A copy: running it writes over the one kept.
        const Command again = last_;
        Run(again);
        return;
    }
    Say({.key = "edit.repeat.nothing", .refused = true});
    noticeGeneration_ = session->Generation();
}

void NormalsOverlay::PreviewAngle() {
    angleFrame_ = ImGui::GetFrameCount();
}

void NormalsOverlay::Hard(bool hard) {
    Run([hard](const edit::ElementScope& s, MeshLevel level) { return edit::RunHardSoft(s, level, hard); });
}

void NormalsOverlay::Group() {
    Run([](const edit::ElementScope& s, MeshLevel level) { return edit::RunGroup(s, level); });
}

void NormalsOverlay::AutoSmooth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::NormalsViewOptions& options = Options(*session);
    const edit::AutoSmoothParams params{options.angle, options.keepHard, options.hardAtUvSeams};
    Run([params](const edit::ElementScope& s, MeshLevel level) { return edit::RunAutoSmooth(s, level, params); });
}

void NormalsOverlay::ReshadeAll() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const f32 angle = Options(*session).angle;
    Run([angle](const edit::ElementScope& s, MeshLevel) { return edit::RunReshadeAll(s, angle); });
}

void NormalsOverlay::Weighting(wem::geom::shading::Weighting weighting) {
    Run([weighting](const edit::ElementScope& s, MeshLevel) { return edit::RunWeighting(s, weighting); });
}

void NormalsOverlay::Favor() {
    Run([](const edit::ElementScope& s, MeshLevel level) { return edit::RunFavor(s, level); });
}

void NormalsOverlay::Keep() {
    Run([](const edit::ElementScope& s, MeshLevel level) { return edit::RunKeep(s, level); });
}

void NormalsOverlay::Reset() {
    Run([](const edit::ElementScope& s, MeshLevel level) { return edit::RunReset(s, level); });
}

void NormalsOverlay::Copy() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    const edit::ElementScope scope = Scope(*session);
    edit::NormalsViewOptions& options = Options(*session);
    Vector3f normal{0.0f, 0.0f, 1.0f};
    bool found = false;
    // Under the pointer first; else the selection's own.
    if (hovered_.Hit())
        found = edit::NormalOf(scope, hoverLevel_, hovered_.mesh, hovered_.element, normal);
    if (!found) {
        const edit::NormalsFrame frame = edit::FrameOfNormals(scope, session->Level());
        found = frame.any;
        normal = frame.mean;
    }
    if (!found) {
        Say({.key = "edit.normals.refused.empty", .refused = true});
        return;
    }
    options.copied = true;
    options.copy[0] = normal.x;
    options.copy[1] = normal.y;
    options.copy[2] = normal.z;
    Say({.key = "edit.normals.notice.copied"});
    noticeGeneration_ = session->Generation();
}

void NormalsOverlay::Paste() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::NormalsViewOptions& options = Options(*session);
    if (!options.copied) {
        Say({.key = "edit.normals.refused.nothing_copied", .refused = true});
        return;
    }
    const Vector3f normal{options.copy[0], options.copy[1], options.copy[2]};
    Run([normal](const edit::ElementScope& s, MeshLevel level) { return edit::RunPaste(s, level, normal); });
}

void NormalsOverlay::Flip() {
    Run([](const edit::ElementScope& s, MeshLevel level) {
        const edit::ToolRefusal refused = edit::RunFlip(s, level);
        if (refused.Refused())
            return edit::NormalsSaid{.key = edit::RefusalKey(refused), .refused = true};
        return edit::NormalsSaid{.key = "edit.normals.notice.flipped",
                                 .numbers = {static_cast<u32>(s.session.ElementPicks().CountAt(level).first), 0, 0}};
    });
}

void NormalsOverlay::Tangents() {
    Run([](const edit::ElementScope& s, MeshLevel level) { return edit::RunTangents(s, level); });
}

void NormalsOverlay::SetTool(NormalsTool tool) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    Options(*session).tool = tool;
    aimPlaced_ = false;
    preview_.clear();
}

void NormalsOverlay::SetLevel(MeshLevel level) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    Options(*session).autoLevel = false;
    session->SetLevel(level);
}

void NormalsOverlay::SetAuto() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    Options(*session).autoLevel = true;
    // Auto works over edges and polygons: from anywhere else, it starts at polygons.
    if (session->Level() != MeshLevel::Edge && session->Level() != MeshLevel::Polygon)
        session->SetLevel(MeshLevel::Polygon);
}

void NormalsOverlay::Select(edit::ElementCommand command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    if (AtElements(session->Level())) {
        elements_.Run(command);
        return;
    }
    // The Mesh level: over the meshes a click could pick.
    const std::vector<u8> pickable = elements_.PickableAt(*session);
    edit::MeshSelection& picks = session->MeshPicks();
    std::vector<u32> meshes;
    for (u32 m = 0; m < pickable.size(); ++m)
        if (pickable[m] && (command == edit::ElementCommand::All || !picks.Contains(m)))
            meshes.push_back(m);
    if (command == edit::ElementCommand::All || command == edit::ElementCommand::Invert)
        picks.SetAll(meshes);
    else if (command == edit::ElementCommand::None)
        picks.Clear();
}

void NormalsOverlay::SelectHardEdges() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    edit::SelectHardEdges(Scope(*session));
    SetLevel(MeshLevel::Edge);
}

void NormalsOverlay::SelectGroups() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    if (edit::SelectGroups(Scope(*session)) == 0)
        Say({.key = "edit.normals.refused.polygons", .refused = true});
}

void NormalsOverlay::SelectProblem(edit::NormalsRow row) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    const edit::ElementScope scope = Scope(*session);
    for (const edit::NormalsProblem& problem : edit::NormalsProblems(scope))
        if (problem.row == row && problem.level != MeshLevel::Mesh) {
            // A copy: selecting moves the session, and the rows with it.
            const edit::NormalsProblem found = problem;
            edit::SelectProblem(scope, found);
            Options(*session).autoLevel = false;
            return;
        }
}

void NormalsOverlay::FixProblem(edit::NormalsRow row) {
    Run([row](const edit::ElementScope& s, MeshLevel) { return edit::FixProblem(s, row); });
}

bool NormalsOverlay::FrameSelection() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active() || !AtElements(session->Level()))
        return false;
    const edit::ElementScope scope = Scope(*session);
    const MeshLevel level = session->Level();
    std::vector<std::vector<u32>> selected(scope.offered.size());
    for (u32 m = 0; m < selected.size(); ++m)
        if (const edit::ElementSelection* picks = session->ElementPicks().Find(m); picks && scope.offered[m])
            selected[m] = picks->At(level).Items();
    return elements_.FrameElements(*session, level, selected);
}

std::vector<u32> NormalsOverlay::MeshesInHand() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return {};
    std::vector<u32> out;
    if (AtElements(session->Level())) {
        const edit::ElementScope scope = Scope(*session);
        for (u32 m = 0; m < scope.offered.size(); ++m)
            if (const edit::ElementSelection* picks = session->ElementPicks().Find(m);
                picks && scope.offered[m] && !picks->At(session->Level()).Items().empty())
                out.push_back(m);
    }
    return out.empty() ? session->MeshPicks().Items() : out;
}

const edit::NormalsStatus& NormalsOverlay::Status(edit::EditSession& session) {
    const edit::ElementScope scope = Scope(session);
    const u32 stamp = edit::ViewsStamp(scope);
    if (statusGeneration_ != stamp || !std::ranges::equal(statusOffered_, scope.offered)) {
        statusGeneration_ = stamp;
        statusOffered_.assign(scope.offered.begin(), scope.offered.end());
        status_ = edit::StatusOf(scope);
    }
    return status_;
}

void NormalsOverlay::StandDown() {
    if (!active_)
        return;
    active_ = false;
    // The tint's sections go with it: the Mesh and UV cages draw none.
    if (const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor(); actor && groupsSent_ != ~0u) {
        if (edit::EditSession* session = ctx_.app.Edit().Session()) {
            const edit::ElementViews& views = Scope(*session).views;
            for (const std::vector<edit::DrawnMap>& maps : views.drawn)
                for (const edit::DrawnMap& map : maps)
                    ctx_.app.Service().SetGeosetFaceGroups(actor->handle, static_cast<i32>(map.geoset), {});
        }
    }
    groupsSent_ = ~0u;
    tools::ResetGizmo(tools::GizmoOwner::Normals);
    drag_.Cancel();
    dragging_ = false;
    aimPlaced_ = false;
    preview_.clear();
    lines_.clear();
    linesGeneration_ = ~0u;
    hovered_ = {};
    hoverElements_.clear();
    hoverAt_ = ImVec2(-1.0f, -1.0f);
    wantsMouse_ = false;
    statusGeneration_ = ~0u;
    hardGeneration_ = ~0u;
}

void NormalsOverlay::Build() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!Active() || !session) {
        StandDown();
        return;
    }
    if (!active_) {
        active_ = true;
        // There is no Border level here: a border loop is a double-click at Edge.
        if (session->Level() == MeshLevel::Border)
            session->SetLevel(MeshLevel::Edge);
        if (Options(*session).autoLevel)
            SetAuto();
    }
    // Retired by any change it did not come from: an undo, another edit.
    if (!notice_.empty() && session->Generation() != noticeGeneration_)
        ClearNotice();
    // The document's Clay is the rebuild's half of the option: the actor
    // without its normal maps, which Shading ▸ Normal Maps puts back under
    // the same grey.
    ctx_.app.Documents().ActiveState().clay = Options(*session).clay && !Options(*session).normalMaps;

    const edit::ElementScope scope = Scope(*session);
    const ImGuiIO& io = ImGui::GetIO();
    // Alt is the camera's; a panel over the pointer has it; so has the wheel.
    const bool blocked = io.WantCaptureMouse || io.KeyAlt || blockFrame_;
    blockFrame_ = false;
    if (!io.WantCaptureKeyboard && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        if (dragging_) {
            // The handle in hand goes back to where it was, and nothing is
            // written; the tool stays.
            tools::ResetGizmo(tools::GizmoOwner::Normals);
            dragging_ = false;
            aimPoint_ = aimStart_;
            preview_.clear();
        } else if (Options(*session).tool != NormalsTool::Select)
            SetTool(NormalsTool::Select);
        else
            ClearNotice();
    }
    const bool taken = RunGizmo(*session, scope, blocked);
    Interact(*session, scope, blocked || taken);
    wantsMouse_ = wantsMouse_ || taken;
    Publish(*session, scope);
    DrawLines(*session, scope);
    DrawStatus(*session);
}

MeshLevel NormalsOverlay::LevelAt(edit::EditSession& session, ImVec2 pointer, edit::ElementPick& pick) const {
    const ImGuiIO& io = ImGui::GetIO();
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    MeshLevel level = session.Level();
    // Auto: the edge within reach, else the polygon; a modifier keeps the kind
    // the selection already is, so a Shift-click never changes what it adds to.
    if (Options(session).autoLevel && !io.KeyCtrl && !io.KeyShift) {
        const edit::ElementPick face = edit::PickPolygon(targets, view);
        pick = edit::PickEdge(targets, view, false);
        // The edge's reach is a share of a small face, as UV's is, so a face
        // of a dense mesh keeps a middle to click.
        f32 reach = edit::kUvAutoEdgePixels;
        if (const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>(); face.Hit() && views)
            for (const edit::PickTarget& target : targets)
                if (const edit::PreparedMesh* mesh = target.mesh == face.mesh ? views->Of(face.mesh) : nullptr)
                    reach = edit::FaceEdgeReach(target,
                                                mesh->View(session.Document().models[session.ModelIndex()], face.mesh),
                                                face.element, view, reach);
        if (pick.Hit() && pick.pixels <= reach)
            return MeshLevel::Edge;
        pick = face;
        return MeshLevel::Polygon;
    }
    pick = level == MeshLevel::Vertex ? edit::PickVertex(targets, view)
           : level == MeshLevel::Edge ? edit::PickEdge(targets, view, false)
                                      : edit::PickPolygon(targets, view);
    return level;
}

void NormalsOverlay::Hover(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    const i32 modifiers = (io.KeyCtrl ? 1 : 0) | (io.KeyShift ? 2 : 0);
    const u32 serial = session.SelectionSerial() * 2654435761u ^ session.Generation();
    if (pointer.x == hoverAt_.x && pointer.y == hoverAt_.y && serial == hoverSerial_ && modifiers == hoverKeys_)
        return;
    hoverAt_ = pointer;
    hoverSerial_ = serial;
    hoverKeys_ = modifiers;
    hoverLevel_ = LevelAt(session, pointer, hovered_);
    hoverElements_.clear();
    if (!hovered_.Hit())
        return;
    if (const edit::PreparedMesh* view = scope.views.Of(hovered_.mesh))
        hoverElements_ = edit::ElementsOfPick(
            hoverLevel_, hovered_.element, view->View(session.Document().models[session.ModelIndex()], hovered_.mesh),
            view->points);
    // With Shift, the way a click would take there lights with it.
    const std::vector<u32> way = WayTo(session, hoverElements_);
    hoverElements_.insert(hoverElements_.end(), way.begin(), way.end());
}

std::vector<u32> NormalsOverlay::WayTo(edit::EditSession& session, const std::vector<u32>& clicked) const {
    const ImGuiIO& io = ImGui::GetIO();
    const edit::ElementSelection* picks = session.ElementPicks().Find(hovered_.mesh);
    if (!io.KeyShift || io.KeyCtrl || clicked.empty() || !picks)
        return {};
    return elements_.PathTo(session, hovered_.mesh, picks->At(session.Level()).Items(), clicked.front(), false);
}

void NormalsOverlay::SelectAt(edit::EditSession& session, const edit::ElementScope& scope, bool doubleClick) {
    const ImGuiIO& io = ImGui::GetIO();
    const MeshLevel level = hoverLevel_;
    const edit::SelectCombine how = edit::CombineOf(
        io.KeyCtrl, io.KeyShift, doubleClick ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);
    const bool back = doubleClick && io.KeyShift && shiftPath_.Current(session.SelectionSerial());
    edit::ElementSelections& picks = session.ElementPicksToChange();
    // A double-click's first click was a click: the way that one took goes back.
    if (back)
        picks.Of(shiftPath_.mesh).At(level) = std::move(shiftPath_.before);
    shiftPath_ = {};
    if (!hovered_.Hit()) {
        // Empty space: the selection goes, and the notice with it.
        if (how == edit::SelectCombine::Replace) {
            picks.ClearAt(session.Level());
            ClearNotice();
        }
        return;
    }
    const edit::PreparedMesh* view = scope.views.Of(hovered_.mesh);
    if (!view)
        return;
    const wem::Mesh& mesh = view->View(session.Document().models[session.ModelIndex()], hovered_.mesh);
    // A plain click sets the level it took (Auto's rule); a modifier never does.
    if (level != session.Level())
        session.SetLevel(level);
    if (how == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    const edit::SelectCombine each = edit::PerMeshCombine(how);
    if (doubleClick && level == MeshLevel::Polygon) {
        // A polygon's smooth group, which can reach into another mesh.
        const std::vector<std::vector<u32>> group = edit::GroupOfFace(scope, hovered_.mesh, hovered_.element);
        for (u32 m = 0; m < group.size(); ++m)
            if (!group[m].empty())
                edit::CombineElements(picks.Of(m), level, each, group[m]);
    } else {
        const std::vector<u32> elements = doubleClick
                                              ? edit::ElementsOfDoubleClick(level, hovered_.element, mesh, view->points)
                                              : edit::ElementsOfPick(level, hovered_.element, mesh, view->points);
        const std::vector<u32> way = doubleClick ? std::vector<u32>{} : WayTo(session, elements);
        edit::IndexSelection before = picks.Of(hovered_.mesh).At(level);
        if (!way.empty())
            edit::CombineElements(picks.Of(hovered_.mesh), level, edit::SelectCombine::Add, way);
        edit::CombineElements(picks.Of(hovered_.mesh), level, each, elements);
        if (!way.empty())
            shiftPath_ = {hovered_.mesh, session.SelectionSerial(), std::move(before)};
    }
    picks.primaryMesh = hovered_.mesh;
    picks.primaryElement = hovered_.element;
}

void NormalsOverlay::SelectIn(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    // Auto's drag is a marquee of polygons; with a modifier, of the kind selected.
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const MeshLevel level = Options(session).autoLevel && !modifier ? MeshLevel::Polygon : session.Level();
    const std::vector<Vector2f> polygon = elements_.UvNdc(drag_.Polygon());
    const std::vector<edit::ElementRegion> caught =
        edit::PickElementsInPolygon(elements_.UvTargets(session), elements_.UvPickViewAt(pointer), level, polygon);
    const edit::SelectCombine how = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
    edit::ElementSelections& picks = session.ElementPicksToChange();
    if (level != session.Level())
        session.SetLevel(level);
    if (how == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const edit::ElementRegion& region : caught) {
        const edit::PreparedMesh* view = scope.views.Of(region.mesh);
        if (!view)
            continue;
        const wem::Mesh& mesh = view->View(model, region.mesh);
        // Points select their members.
        std::vector<u32> elements;
        for (const u32 e : region.elements) {
            const std::vector<u32> of = edit::ElementsOfPick(level, e, mesh, view->points);
            elements.insert(elements.end(), of.begin(), of.end());
        }
        std::sort(elements.begin(), elements.end());
        elements.erase(std::unique(elements.begin(), elements.end()), elements.end());
        edit::CombineElements(picks.Of(region.mesh), level, edit::PerMeshCombine(how), elements);
        picks.primaryMesh = region.mesh;
    }
}

void NormalsOverlay::Interact(edit::EditSession& session, const edit::ElementScope& scope, bool blocked) {
    // The Mesh level's click picks meshes, and that is the Mesh overlay's.
    if (!AtElements(session.Level())) {
        wantsMouse_ = false;
        drag_.Cancel();
        hovered_ = {};
        hoverElements_.clear();
        hoverAt_ = ImVec2(-1.0f, -1.0f);
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    wantsMouse_ = !blocked || drag_.Pressing();
    if (blocked && !drag_.Pressing()) {
        hovered_ = {};
        hoverElements_.clear();
        hoverAt_ = ImVec2(-1.0f, -1.0f);
        return;
    }
    const ImVec2 pointer = io.MousePos;
    if (!drag_.Pressing())
        Hover(session, scope, pointer);
    if (!blocked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        drag_.Cancel();
        SelectAt(session, scope, true);
        return;
    }
    if (!blocked && !drag_.Pressing() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        drag_.Press(pointer);
    if (!drag_.Pressing())
        return;
    const ui::DragSelect::Step step = drag_.Track(pointer, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                  session.ElementToolState().lasso, ImGui::GetBackgroundDrawList());
    if (step == ui::DragSelect::Step::Click)
        SelectAt(session, scope, false);
    else if (step == ui::DragSelect::Step::Drag)
        SelectIn(session, scope, pointer);
}

bool NormalsOverlay::RunGizmo(edit::EditSession& session, const edit::ElementScope& scope, bool blocked) {
    edit::NormalsViewOptions& options = Options(session);
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (options.tool == NormalsTool::Select || !actor) {
        dragging_ = false;
        preview_.clear();
        return false;
    }
    const MeshLevel level = session.Level();
    const edit::NormalsFrame frame = edit::FrameOfNormals(scope, level);
    if (!frame.any) {
        // Nothing to aim: the tool waits for a selection, and the click selects.
        dragging_ = false;
        aimPlaced_ = false;
        preview_.clear();
        return false;
    }
    // The handle starts behind the selection, along what its normals already
    // say, and stays where it is dragged until the selection changes.
    const u32 serial = session.SelectionSerial();
    if (!aimPlaced_ || (aimSerial_ != serial && !dragging_)) {
        aimPlaced_ = true;
        aimSerial_ = serial;
        const f32 reach = std::max(frame.radius, 1e-3f) * 1.5f;
        aimPoint_ = frame.centre - frame.mean * reach;
    }
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    const Matrix44f toDocument = Matrix44f::inverse(toRender);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection camera =
        tools::MakeCameraProjection(ctx_.app.Service().Scene().Camera(), vp->Pos, vp->Size);

    const bool aim = options.tool == NormalsTool::Aim;
    tools::GizmoFrame g;
    g.origin = ::whiteout::transform_point(aim ? (dragging_ ? aimStart_ : aimPoint_) : frame.centre, toRender);
    tools::GizmoOptions gizmo;
    gizmo.owner = tools::GizmoOwner::Normals;
    gizmo.mode = aim ? tools::GizmoMode::Move : tools::GizmoMode::Rotate;
    gizmo.pixelRadius = ui::kGizmoRadius * (aim ? 0.6f : 1.0f);
    gizmo.dpiScale = ImGuiDpiScale();
    // The gizmos' own steps, and Ctrl the other way round, as everywhere else.
    const edit::TransformOptions& snap = session.Gizmo();
    const bool invert = ImGui::GetIO().KeyCtrl;
    if (aim && snap.snapTranslate != invert)
        gizmo.translateSnap = std::max(snap.translateStep, 0.001f);
    if (!aim && snap.snapRotate != invert)
        gizmo.rotateSnapRad = std::max(snap.rotateStepDeg, 0.1f) * 3.14159265358979f / 180.0f;
    gizmo.inputEnabled = !blocked || dragging_;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera, g, gizmo);

    if (result.began) {
        dragging_ = true;
        aimStart_ = aimPoint_;
    }
    edit::AimParams params;
    params.toward = options.aimToward;
    params.parallel = options.aimParallel;
    params.blend = options.aimBlend;
    Quaternion turn = Quaternion::identity();
    if (dragging_) {
        if (aim) {
            aimPoint_ = aimStart_ + ::whiteout::transform_normal(result.translation, toDocument);
        } else if (std::abs(result.rotationAngle) > 1e-6f) {
            const Vector3f axis = ::whiteout::transform_normal(result.rotationAxis, toDocument);
            if (axis.length() > 1e-12f)
                turn = Quaternion::from_axis_angle(axis.normalized(), result.rotationAngle);
        }
    }
    params.point = aimPoint_;
    // What letting go would write, drawn as lines while the handle moves: the
    // shading follows at the release, which is one entry.
    if (dragging_ || aim)
        preview_ = aim ? edit::PreviewAim(scope, level, params) : edit::PreviewRotate(scope, level, turn);
    else
        preview_.clear();
    if (result.ended && dragging_) {
        dragging_ = false;
        if (aim)
            Run([params](const edit::ElementScope& s, MeshLevel l) { return edit::RunAim(s, l, params); });
        else
            Run([turn](const edit::ElementScope& s, MeshLevel l) { return edit::RunRotate(s, l, turn); });
        aimSerial_ = session.SelectionSerial();
        if (!aim)
            preview_.clear();
    }
    return result.hovered || result.dragging;
}

edit::NormalsViewOptions NormalsOverlay::Shown(edit::EditSession& session) const {
    edit::NormalsViewOptions options = Options(session);
    // The viewport bar's eye is off: what Show lists is put away, and Clay,
    // which is the surface, stays.
    if (!ctx_.app.OverlaysShown()) {
        options.hardEdges = false;
        options.groups = false;
        options.lines = false;
        options.tangents = edit::TangentShow::Off;
    }
    return options;
}

void NormalsOverlay::Publish(edit::EditSession& session, const edit::ElementScope& scope) {
    const edit::NormalsViewOptions options = Shown(session);
    const MeshLevel level = session.Level();
    // The Mesh level's cage has no dots and no element selection: the Polygon
    // level's picture with nothing selected in it.
    const MeshLevel shown = AtElements(level) ? level : MeshLevel::Polygon;
    const u32 meshCount = static_cast<u32>(scope.offered.size());
    std::vector<std::vector<u32>> selected(meshCount);
    if (AtElements(level))
        for (u32 m = 0; m < meshCount; ++m)
            if (const edit::ElementSelection* picks = session.ElementPicks().Find(m); picks && scope.offered[m])
                selected[m] = picks->At(level).Items();

    // The hard edges, made again when the session moves.
    // Stamped, not by the generation: a large mesh's view lands frames late.
    const u32 stamp = edit::ViewsStamp(scope);
    if (hardGeneration_ != stamp || hard_.size() != meshCount) {
        hardGeneration_ = stamp;
        hard_ = edit::HardEdges(scope);
    }
    // While Auto smooth's angle is held, what it would leave hard, whether hard
    // edges are shown or not: they are what the drag is about.
    const bool angle = angleFrame_ >= ImGui::GetFrameCount() - 1;
    if (angle) {
        const u32 made = (stamp * 2654435761u) ^ (session.SelectionSerial() * 40503u) ^
                         static_cast<u32>(std::lround(options.angle)) ^ (options.keepHard ? 0x10000u : 0u) ^
                         (options.hardAtUvSeams ? 0x20000u : 0u) ^ (static_cast<u32>(level) << 20);
        if (made != previewKey_ || !previewMade_) {
            previewKey_ = made;
            previewMade_ = edit::PreviewAutoSmooth(
                scope, level, {std::round(options.angle), options.keepHard, options.hardAtUvSeams}, previewHard_);
        }
    } else if (previewMade_) {
        previewMade_ = false;
        previewHard_.clear();
    }
    const bool hardShown = options.hardEdges || previewMade_;
    ElementOverlay::UvMarks marks;
    if (hardShown)
        marks.cuts = previewMade_ ? previewHard_ : hard_;
    const bool mirrored = options.tangents == edit::TangentShow::Mirrored;
    const bool tint = options.groups || mirrored;
    const u32 serial = (session.SelectionSerial() * 2654435761u) ^ (stamp * 40503u) ^
                       (hardShown ? 0x9E3779B9u : 0u) ^ (previewMade_ ? previewKey_ : 0u) ^ static_cast<u32>(shown);
    elements_.PublishUv(session, shown, selected, marks, serial, hovered_.Hit() ? hovered_.mesh : ~0u, hoverElements_,
                        hoverLevel_, {.hardEdges = hardShown, .groups = tint});

    // The tint: a group a triangle, sent when the groups or the drawn maps move.
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return;
    // The maps by what they hold too: one is made after its view, on a frame
    // of its own.
    u32 drawn = scope.views.drawnGeneration;
    for (const std::vector<edit::DrawnMap>& maps : scope.views.drawn)
        for (const edit::DrawnMap& map : maps)
            drawn = (drawn ^ (map.geoset + 1u) ^ static_cast<u32>(map.faceOf.size() << 8)) * 16777619u;
    const u32 key = !tint ? 0u
                          : (stamp * 2654435761u) ^ (drawn * 40503u) ^ (mirrored ? 0x51ED270Bu : 0x2545F491u) ^
                                actor->handle;
    if (key == groupsSent_)
        return;
    groupsSent_ = key;
    const edit::NormalsStatus& status = Status(session);
    const std::vector<std::vector<u32>>& groups = mirrored ? status.mirrored : status.groupOf;
    for (u32 m = 0; m < scope.views.drawn.size(); ++m)
        for (const edit::DrawnMap& map : scope.views.drawn[m]) {
            std::vector<u32> perTriangle;
            if (tint && m < groups.size()) {
                perTriangle.resize(map.faceOf.size(), 0);
                for (usize t = 0; t < map.faceOf.size(); ++t)
                    perTriangle[t] = map.faceOf[t] < groups[m].size() ? groups[m][map.faceOf[t]] : 0u;
            }
            ctx_.app.Service().SetGeosetFaceGroups(actor->handle, static_cast<i32>(map.geoset), perTriangle);
        }
}

void NormalsOverlay::DrawLines(edit::EditSession& session, const edit::ElementScope& scope) {
    const edit::NormalsViewOptions options = Shown(session);
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    const bool tangents = options.tangents == edit::TangentShow::Lines;
    if (!actor || (!options.lines && !tangents && preview_.empty())) {
        linesCapped_ = false;
        return;
    }
    const MeshLevel level = session.Level();
    const u32 key = (options.lines ? 1u : 0u) | (tangents ? 2u : 0u) | (static_cast<u32>(level) << 2);
    const u32 stamp = edit::ViewsStamp(scope);
    if (linesGeneration_ != stamp || linesSerial_ != session.SelectionSerial() || linesKey_ != key) {
        linesGeneration_ = stamp;
        linesSerial_ = session.SelectionSerial();
        linesKey_ = key;
        lines_.clear();
        linesCapped_ = false;
        if (options.lines || tangents)
            lines_ = edit::NormalLines(scope, level, tangents && !options.lines, kMostLines, linesCapped_);
        // A line's length is a share of the model's size, so it reads the same
        // on a critter and a town hall. Measured on the points: nothing keeps a
        // mesh's stored bounds while it is edited.
        Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
        const wem::Model& model = session.Document().models[session.ModelIndex()];
        for (u32 m = 0; m < scope.offered.size() && m < model.meshes.size(); ++m) {
            if (!scope.offered[m])
                continue;
            for (const Vector3f& p :
                 model.meshes[m].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
                low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
        }
        linesSize_ = high.x >= low.x ? (high - low).length() : 0.0f;
    }
    const f32 length = std::max(linesSize_, 1e-3f) * options.lineLength;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const auto draw = [&](const edit::NormalLine& line, const Vector4f& colour) {
        const Vector3f a = ::whiteout::transform_point(line.at, toRender);
        const Vector3f b = ::whiteout::transform_point(line.at + line.normal * length, toRender);
        overlay.AddLine(a, b, colour);
    };
    const ui::Rgba& picked = ui::Colors().selected;
    const Vector4f selected{picked.r, picked.g, picked.b, 1.0f};
    // While a handle is out, its preview is the selection's lines.
    for (const edit::NormalLine& line : lines_)
        if (preview_.empty() || !line.selected)
            draw(line, line.selected ? selected : (line.custom ? kLineCustom : kLine));
    for (const edit::NormalLine& line : preview_)
        draw(line, kLinePreview);
}

void NormalsOverlay::DrawStatus(edit::EditSession& session) {
    // At the view's bottom left, where the other workspaces' hints sit.
    const ui::Rect view = ui::ViewportRectAboveTray(ctx_.app);
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    ImGui::SetNextWindowPos(ImVec2(view.min.x + pad * 2.0f, view.max.y - pad * 1.5f), ImGuiCond_Always,
                            ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(ui::kViewPlateAlpha);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##normalsstatus", nullptr, kFlags)) {
        const edit::NormalsViewOptions& options = Options(session);
        static constexpr const char* kLevels[] = {"edit.mesh.level.mesh", "edit.mesh.level.vertex", "edit.mesh.level.edge",
                                                  "edit.mesh.level.border", "edit.mesh.level.polygon"};
        const char* kind = options.tool == NormalsTool::Aim      ? "edit.normals.aim"
                           : options.tool == NormalsTool::Rotate ? "edit.normals.rotate"
                           : options.autoLevel && AtElements(session.Level())
                               ? "edit.normals.level.auto"
                               : kLevels[std::min<u32>(static_cast<u32>(session.Level()), 4u)];
        const char* hint = options.tool == NormalsTool::Aim      ? "edit.normals.hint.aim"
                           : options.tool == NormalsTool::Rotate ? "edit.normals.hint.rotate"
                           : options.autoLevel                   ? "edit.normals.hint.auto"
                                                                 : "edit.normals.hint.level";
        ImGui::TextUnformatted(i18n::tr(kind));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", hotkeys::Expand(i18n::tr(hint)).c_str());
        if (!notice_.empty())
            ImGui::TextColored(ui::ChromeInk(noticeRefused_ ? ImVec4(0.95f, 0.6f, 0.35f, 1.0f)
                                                            : ImVec4(0.55f, 0.85f, 0.6f, 1.0f)),
                               "%s", notice_.c_str());
        if (linesCapped_ && options.lines)
            ImGui::TextDisabled("%s", i18n::tr("edit.normals.view.lines_capped"));
    }
    ImGui::End();
}

} // namespace whiteout::flakes

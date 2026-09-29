#include "ui/uv_overlay.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/element_pick.h"
#include "edit/select_combine.h"
#include "localization.h"
#include "ui/element_overlay.h"
#include "ui/mesh_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>

#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

const wem::Mesh* ViewMesh(edit::EditSession& session, const edit::ElementScope& scope, u32 mesh) {
    const edit::PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return nullptr;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return mesh < model.meshes.size() ? &view->View(model, mesh) : nullptr;
}

/// The element level a UV level publishes at: a UV vertex marks its vertex, a
/// UV edge its edge, a face or an island its polygons.
edit::MeshLevel PublishLevel(edit::UvLevel level) {
    switch (level) {
    case edit::UvLevel::Vertex:
        return edit::MeshLevel::Vertex;
    case edit::UvLevel::Edge:
        return edit::MeshLevel::Edge;
    case edit::UvLevel::Face:
    case edit::UvLevel::Island:
        return edit::MeshLevel::Polygon;
    }
    return edit::MeshLevel::Vertex;
}

/// @p elements (corners, UV edges or faces) as the mesh elements a level
/// publishes.
std::vector<u32> MeshElementsOf(const wem::Mesh& view, edit::UvLevel level, const std::vector<u32>& elements) {
    std::vector<u32> out;
    if (!view.hasConnectivity())
        return out;
    const geom::Topology& topology = view.topology();
    for (const u32 e : elements) {
        if (level == edit::UvLevel::Face || level == edit::UvLevel::Island) {
            out.push_back(e);
        } else if (e < topology.halfedgeCount()) {
            const geom::HalfedgeId h(e);
            out.push_back(level == edit::UvLevel::Vertex ? topology.from(h).value() : geom::Topology::edge(h).value());
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace

UvOverlay::UvOverlay(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes)
    : ctx_(ctx), elements_(elements), meshes_(meshes) {}

bool UvOverlay::Active() const {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Uv && app.Edit().Session() &&
           app.Playback().FocusActor();
}

edit::ElementScope UvOverlay::Scope(edit::EditSession& session) {
    return elements_.UvScope(session);
}

std::vector<u8> UvOverlay::Pickable(edit::EditSession& session) const {
    return elements_.PickableAt(session);
}

bool UvOverlay::Run(const std::function<edit::UvRefusal(const edit::ElementScope&)>& command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    // The checks before, so an overlap or a ring the command makes is said
    // after it (R§14.5), where it happened.
    const edit::UvProblems before = edit::CachedProblems(Scope(*session));
    edit::UvRefusal said = command(Scope(*session));
    if (!said.Refused())
        said = edit::CheckNotice(Scope(*session), before);
    // Nothing is selected at the Mesh level because the UVs wait there, which
    // is what to say rather than to select something.
    if (said.Refused() && session->UvView().meshLevel &&
        std::string_view(said.key) == "edit.uv.refused.empty_selection")
        said.key = "edit.uv.refused.mesh_level";
    ClearNotice();
    noticeGeneration_ = session->Generation();
    if (!said.Refused())
        return true;
    // The sentence's placeholders filled in order -- the numbers, then the
    // name -- by hand: a translation is data, never a format string, and a
    // `%s` read as a number is a crash.
    const std::string text = i18n::tr(said.key);
    const u32 numbers[] = {said.count, said.other};
    u32 next = 0;
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size()) {
            const char spec = text[i + 1];
            if (spec == 'd' || spec == 'u') {
                notice_ += std::to_string(next < 2 ? numbers[next] : 0u);
                ++next;
                ++i;
                continue;
            }
            if (spec == 's') {
                notice_ += said.name;
                ++i;
                continue;
            }
            if (spec == '%') {
                notice_ += '%';
                ++i;
                continue;
            }
        }
        notice_ += text[i];
    }
    notice_ = hotkeys::Expand(notice_.c_str());
    next_ = said.next;
    return false;
}

bool UvOverlay::Run(const Command& command, std::string label, bool needsSelection) {
    const bool ran = Run(command);
    repeat_ = {command, std::move(label), needsSelection};
    return ran;
}

edit::UvProjectView UvOverlay::ProjectView(edit::EditSession& session) const {
    edit::UvProjectView view;
    Vector3f ahead, up;
    if (elements_.CameraInDocument(session, ahead, up)) {
        view.look = ahead;
        view.up = up;
    }
    return view;
}

void UvOverlay::SetMeshLevel(bool on) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::UvViewOptions& options = session->UvView();
    options.meshLevel = on;
    if (on)
        options.tool = edit::UvTool::Select;
}

void UvOverlay::Select(edit::ElementCommand command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    if (!session->UvView().meshLevel) {
        Run([command](const edit::ElementScope& s) { return edit::UvSelect(s, command); });
        return;
    }
    // Over the meshes a click could pick, as the Mesh workspace's list offers
    // them; the walks have nothing to walk between meshes.
    const std::vector<u8> pickable = Pickable(*session);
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

void UvOverlay::HoverMesh(u32 mesh) {
    meshes_.SetListHover(mesh);
}

u32 UvOverlay::ViewMeshHover() const {
    return meshes_.Hovered();
}

bool UvOverlay::EdgeUnder(ImVec2 pointer) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    return edit::PickEdge(elements_.UvTargets(*session), elements_.UvPickViewAt(pointer), false).Hit();
}

bool UvOverlay::SelectPathTo(ImVec2 pointer) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    u32 mesh = ~0u;
    std::vector<u32> sides;
    if (!PathTo(*session, Scope(*session), pointer, mesh, sides))
        return false;
    edit::UvSelections& picks = session->UvPicksToChange();
    picks.Of(mesh).edges.AddAll(sides);
    picks.primaryMesh = mesh;
    picks.primaryElement = sides.back();
    return true;
}

std::string UvOverlay::NextLabel() const {
    switch (next_.kind) {
    case edit::UvNextKind::Select:
        return hotkeys::Expand(i18n::tr("uv.next.select"));
    case edit::UvNextKind::Unlock:
        return hotkeys::Expand(i18n::tr("uv.next.unlock"));
    case edit::UvNextKind::Unwrap:
        return hotkeys::Expand(i18n::tr("uv.next.unwrap"));
    case edit::UvNextKind::CutRing:
        return hotkeys::Expand(i18n::tr("uv.next.cut_ring"));
    case edit::UvNextKind::Pack:
        return hotkeys::Expand(i18n::tr("uv.next.pack"));
    case edit::UvNextKind::None:
        break;
    }
    return {};
}

void UvOverlay::RunNext() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active() || !next_.Has())
        return;
    // Copied: the command it runs replaces the notice. What the notice names
    // is selected, and the button runs on that, never on whatever else was.
    const edit::UvNext next = next_;
    const edit::UvViewOptions& options = session->UvView();
    edit::SelectNext(Scope(*session), next);
    switch (next.kind) {
    case edit::UvNextKind::Unlock:
        Run([](const edit::ElementScope& s) { return edit::LockCmd(s); });
        break;
    case edit::UvNextKind::Unwrap:
        Run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
        break;
    case edit::UvNextKind::Pack: {
        const wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack, edit::UvPackScope::Selection); });
        break;
    }
    case edit::UvNextKind::CutRing:
        Run([](const edit::ElementScope& s) { return edit::CutRingCmd(s); });
        break;
    case edit::UvNextKind::Select:
    case edit::UvNextKind::None:
        ClearNotice();
        break;
    }
}

void UvOverlay::DrawNoticeRow() {
    if (notice_.empty())
        return;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.35f, 1.0f), "%s", notice_.c_str());
    ImGui::PopTextWrapPos();
    if (next_.Has()) {
        if (ImGui::SmallButton(NextLabel().c_str()))
            RunNext();
    }
}

void UvOverlay::StandDown() {
    if (!active_)
        return;
    active_ = false;
    // The checker was the workspace's; the view goes back to what it was.
    if (checkerSet_) {
        renderer::RenderSettings& settings = ctx_.app.Service().Settings();
        const DebugView view = settings.GetDebugView();
        if (view == DebugView::UvChecker || view == DebugView::UvChecker2)
            settings.SetDebugView(DebugView::Off);
        checkerSet_ = false;
    }
    marksKey_.clear();
    hover_ = {};
    dragMesh_ = ~0u;
    dragEdges_.clear();
    dragging_ = false;
    drag_.Cancel();
    wantsMouse_ = false;
    hoverMesh_ = ~0u;
    hoverElements_.clear();
    hoverAt_ = ImVec2(-1.0f, -1.0f);
    windowHover_ = {};
    pathMesh_ = ~0u;
    pathSides_.clear();
}

void UvOverlay::Build() {
    const bool blocked = blockFrame_;
    blockFrame_ = false;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!Active() || !session) {
        StandDown();
        return;
    }
    active_ = true;
    // Retired by any change it did not come from: an undo, another edit.
    if (!notice_.empty() && session->Generation() != noticeGeneration_)
        ClearNotice();
    const edit::ElementScope scope = Scope(*session);
    Interact(*session, scope, blocked);
    SyncChecker(*session);
    Publish(*session, scope);
    DrawStatus(*session);
}

void UvOverlay::SyncChecker(edit::EditSession& session) {
    renderer::RenderSettings& settings = ctx_.app.Service().Settings();
    const DebugView current = settings.GetDebugView();
    const bool checker = current == DebugView::UvChecker || current == DebugView::UvChecker2;
    if (session.UvView().backdrop == edit::UvBackdrop::Checker) {
        // Set 0 rides the first stream; any other set rides the second while
        // the workspace is up (§9.1).
        const DebugView want = session.UvView().set >= 1 ? DebugView::UvChecker2 : DebugView::UvChecker;
        // Never over a view the user picked: only over none, or our own.
        if (current != want && (current == DebugView::Off || checker)) {
            settings.SetDebugView(want);
            checkerSet_ = true;
        }
    } else if (checkerSet_ && checker) {
        settings.SetDebugView(DebugView::Off);
        checkerSet_ = false;
    }
}

void UvOverlay::LiveWrite(edit::EditSession& session, const edit::UvTransformGesture& gesture) {
    ViewerApp& app = ctx_.app;
    const renderer::model::Actor* actor = app.Playback().FocusActor();
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (!actor || !views)
        return;
    const DocumentState& state = app.Documents().ActiveState();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // The second slot carries the active set when it is past 0, else set 1.
    const u32 second = session.UvView().set >= 1 ? session.UvView().set : 1u;
    for (const edit::MeshGeometryEdit::Change& change : gesture.edit.changes) {
        if (!change.before || !geom::IsModelled(*change.before))
            continue;
        const u32 mesh = change.mesh;
        if (mesh >= views->drawn.size() || mesh >= model.meshes.size())
            continue;
        for (const edit::DrawnMap& map : views->drawn[mesh]) {
            if (map.geoset >= state.geosetElements.size())
                continue;
            const edit::LiveSpans spans =
                edit::FillLiveSpans(model.meshes[mesh], state.geosetElements[map.geoset], second);
            app.Service().SetGeosetGeometry(actor->handle, static_cast<i32>(map.geoset), spans.positions,
                                            spans.normals, spans.tangents, spans.uvs, spans.uvs1);
        }
    }
}

void UvOverlay::Interact(edit::EditSession& session, const edit::ElementScope& scope, bool blocked) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!notice_.empty() && !io.WantCaptureKeyboard && hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        ClearNotice();
    // The Mesh level's click picks meshes, and that is the Mesh overlay's.
    if (session.UvView().meshLevel) {
        wantsMouse_ = false;
        dragging_ = false;
        drag_.Cancel();
        hover_ = {};
        hoverMesh_ = ~0u;
        hoverElements_.clear();
        hoverAt_ = ImVec2(-1.0f, -1.0f);
        pathMesh_ = ~0u;
        pathSides_.clear();
        return;
    }
    // Alt is the camera's; a panel or the UV window over the pointer has it.
    const bool free = !blocked && !io.WantCaptureMouse && !io.KeyAlt;
    wantsMouse_ = free || drag_.Pressing();
    if (!free && !drag_.Pressing()) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            dragging_ = false;
        hover_ = {};
        hoverMesh_ = ~0u;
        hoverElements_.clear();
        hoverAt_ = ImVec2(-1.0f, -1.0f);
        return;
    }
    const ImVec2 pointer = io.MousePos;
    const bool pressed = free && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool doubleClick = free && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (session.UvView().tool == edit::UvTool::CutBrush) {
        SeamAt(session, scope, pointer, pressed, released, doubleClick);
        return;
    }
    if (PathAt(session, scope, pointer))
        return;
    // The Select tool: the Mesh levels' click, double-click, marquee and
    // lasso (R§6.4), at the level Auto picks or the one held.
    if (doubleClick) {
        drag_.Cancel();
        SelectAt(session, scope, pointer, true);
        return;
    }
    if (pressed)
        drag_.Press(pointer);
    if (!drag_.Pressing()) {
        HoverAt(session, scope, pointer);
        return;
    }
    const ui::DragSelect::Step step = drag_.Track(pointer, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                  session.ElementToolState().lasso, ImGui::GetBackgroundDrawList());
    if (step == ui::DragSelect::Step::Click)
        SelectAt(session, scope, pointer, false);
    else if (step == ui::DragSelect::Step::Drag)
        SelectIn(session, scope, drag_.Polygon(), pointer);
}

std::vector<edit::UvViewMesh> UvOverlay::ViewMeshes(edit::EditSession& session, const edit::ElementScope& scope) {
    const std::vector<u32> meshes = edit::UvMeshes(scope);
    // Every target made first: the cache grows as it is asked, and a pointer
    // taken before it grew would not survive it.
    for (const u32 m : meshes)
        edit::CachedUvTarget(scope, m);
    std::vector<edit::UvViewMesh> out(scope.offered.size());
    for (const u32 m : meshes) {
        const edit::PreparedMesh* prepared = scope.views.Of(m);
        if (prepared)
            out[m] = {ViewMesh(session, scope, m), &prepared->points, edit::CachedUvTarget(scope, m)};
    }
    return out;
}

void UvOverlay::SelectAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer,
                         bool doubleClick) {
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const ImGuiIO& io = ImGui::GetIO();
    edit::UvViewOptions& options = session.UvView();
    // Auto (R§14.4): an edge within reach wins, else the face; a modifier keeps
    // the kind already selected.
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const bool edgeInReach = options.autoLevel && !modifier && edit::PickEdge(targets, view, false).Hit();
    const edit::UvLevel level = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    const edit::UvPickResult pick =
        edit::PickUvInView(targets, view, ViewMeshes(session, scope), level, doubleClick);
    const edit::SelectCombine combine =
        edit::CombineOf(io.KeyCtrl, io.KeyShift, doubleClick ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);
    edit::UvSelections& picks = session.UvPicksToChange();
    if (pick.empty()) {
        // Empty space: the selection goes, and the notice with it.
        if (combine == edit::SelectCombine::Replace) {
            picks.ClearAt(options.level);
            ClearNotice();
        }
        return;
    }
    options.level = level;
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    edit::CombineInto(picks.Of(pick.mesh).At(level), edit::PerMeshCombine(combine), pick.elements);
    picks.primaryMesh = pick.mesh;
    picks.primaryElement = pick.primary;
}

void UvOverlay::SelectIn(edit::EditSession& session, const edit::ElementScope& scope, std::span<const ImVec2> polygon,
                         ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    edit::UvViewOptions& options = session.UvView();
    // Auto's drag is a marquee of faces; with a modifier, of the kind selected.
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const edit::UvLevel level = options.autoLevel && !modifier ? edit::UvLevel::Face : options.level;
    const std::vector<edit::UvPickResult> regions =
        edit::PickUvInViewPolygon(elements_.UvTargets(session), elements_.UvPickViewAt(pointer),
                                  ViewMeshes(session, scope), level, elements_.UvNdc(polygon));
    const edit::SelectCombine combine = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
    edit::UvSelections& picks = session.UvPicksToChange();
    options.level = level;
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    for (const edit::UvPickResult& region : regions) {
        edit::CombineInto(picks.Of(region.mesh).At(level), edit::PerMeshCombine(combine), region.elements);
        picks.primaryMesh = region.mesh;
        picks.primaryElement = region.primary;
    }
}

void UvOverlay::HoverAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const u32 serial = session.SelectionSerial() * 2654435761u ^ session.Generation();
    if (pointer.x == hoverAt_.x && pointer.y == hoverAt_.y && serial == hoverSerial_ && modifier == hoverModifier_)
        return;
    hoverAt_ = pointer;
    hoverSerial_ = serial;
    hoverModifier_ = modifier;
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::UvViewOptions& options = session.UvView();
    const bool edgeInReach = options.autoLevel && !modifier && edit::PickEdge(targets, view, false).Hit();
    hoverLevel_ = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    const edit::UvPickResult pick = edit::PickUvInView(targets, view, ViewMeshes(session, scope), hoverLevel_, false);
    hoverMesh_ = pick.empty() ? ~0u : pick.mesh;
    hoverElements_ = pick.elements;
}

bool UvOverlay::PathAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool held = !io.WantCaptureKeyboard && hotkeys::Down(hotkeys::Hotkey::UvPath);
    if (!held && pathMesh_ == ~0u)
        return false;
    edit::UvSelections& picks = session.UvPicksToChange();
    if (!held) {
        // Let go: the path joins the selection.
        if (!pathSides_.empty()) {
            picks.Of(pathMesh_).edges.AddAll(pathSides_);
            picks.primaryMesh = pathMesh_;
            picks.primaryElement = pathSides_.back();
        }
        pathMesh_ = ~0u;
        pathSides_.clear();
        return true;
    }
    pathMesh_ = ~0u;
    pathSides_.clear();
    PathTo(session, scope, pointer, pathMesh_, pathSides_);
    return true;
}

bool UvOverlay::PathTo(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, u32& mesh,
                       std::vector<u32>& sides) {
    // From the primary edge, which needs an edge selected, to the one under
    // the pointer, round the back of what the camera looks at (D§5.2).
    const edit::UvSelections& picks = session.UvPicks();
    if (session.UvView().level != edit::UvLevel::Edge || picks.primaryMesh == wem::kInvalidIndex ||
        picks.primaryElement == wem::kInvalidIndex)
        return false;
    const u32 from = picks.primaryMesh;
    const edit::UvPickTarget* target = edit::CachedUvTarget(scope, from);
    const wem::Mesh* at = ViewMesh(session, scope, from);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::ElementPick edge = edit::PickEdge(elements_.UvTargets(session), view, false);
    if (!target || !at || !at->hasConnectivity() || !edge.Hit() || edge.mesh != from ||
        picks.primaryElement >= at->topology().halfedgeCount())
        return false;
    const u32 start = geom::Topology::edge(geom::HalfedgeId(picks.primaryElement)).value();
    const std::vector<u32> path = edit::PreviewPath(scope, from, start, edge.element, view.direction * -1.0f);
    if (path.empty())
        return false;
    mesh = from;
    sides = edit::UvSidesOfEdges(*at, target->islands, path);
    return !sides.empty();
}

void UvOverlay::SeamAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, bool pressed,
                       bool released, bool doubleClick) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::ElementPick edge = edit::PickEdge(targets, view, false);
    // Ctrl clears instead of marks, with every gesture (§5.1).
    const bool mark = !io.KeyCtrl;

    // The hover: what a click would mark.
    hover_ = {};
    if (edge.Hit()) {
        hover_.mesh = edge.mesh;
        hover_.edge = edge.element;
        if (io.KeyShift && lastMesh_ == edge.mesh && lastEdge_ != ~0u) {
            // Round the back of what the camera looks at (§5.2).
            const Vector3f toward = view.direction * -1.0f;
            hover_.edges = edit::PreviewPath(scope, edge.mesh, lastEdge_, edge.element, toward);
        } else {
            hover_.edges = {edge.element};
        }
    }

    if (doubleClick && edge.Hit()) {
        const std::vector<u32> loop = edit::LoopOf(scope, edge.mesh, edge.element);
        Run([&](const edit::ElementScope& s) { return edit::MarkEdges(s, edge.mesh, loop, mark); });
        lastMesh_ = edge.mesh;
        lastEdge_ = edge.element;
        dragEdges_.clear();
        dragging_ = false;
        return;
    }
    if (pressed) {
        dragging_ = true;
        dragMesh_ = edge.Hit() ? edge.mesh : ~0u;
        dragEdges_.clear();
        if (edge.Hit())
            dragEdges_ = hover_.edges;
    }
    // A drag marks every edge the pointer crosses, on one mesh.
    if (dragging_ && ImGui::IsMouseDown(ImGuiMouseButton_Left) && edge.Hit() && !io.KeyShift) {
        if (dragMesh_ == ~0u)
            dragMesh_ = edge.mesh;
        if (edge.mesh == dragMesh_ && std::find(dragEdges_.begin(), dragEdges_.end(), edge.element) == dragEdges_.end())
            dragEdges_.push_back(edge.element);
    }
    if (released && dragging_) {
        dragging_ = false;
        if (dragMesh_ != ~0u && !dragEdges_.empty()) {
            const u32 mesh = dragMesh_;
            std::vector<u32> edges = dragEdges_;
            std::sort(edges.begin(), edges.end());
            edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
            Run([&](const edit::ElementScope& s) { return edit::MarkEdges(s, mesh, edges, mark); });
            lastMesh_ = mesh;
            lastEdge_ = dragEdges_.back();
        }
        dragMesh_ = ~0u;
        dragEdges_.clear();
    }
}

void UvOverlay::Publish(edit::EditSession& session, const edit::ElementScope& scope) {
    const bool seam = session.UvView().tool == edit::UvTool::CutBrush;
    // The Mesh level's cage has no dots: the Face level's picture, with no
    // selection in it.
    const edit::UvLevel level = seam                          ? edit::UvLevel::Edge
                                : session.UvView().meshLevel ? edit::UvLevel::Face
                                                             : session.UvView().level;
    const u32 meshCount = static_cast<u32>(scope.offered.size());
    const edit::UvViewOptions& options = session.UvView();

    // The cuts, the marks and the stretched faces, made again only when what
    // they are made from moves: the mesh's view, the set, the session, the
    // stretch toggle and its threshold.
    marksKey_.resize(meshCount, ~0ull);
    cuts_.resize(meshCount);
    marks_.resize(meshCount);
    flagged_.resize(meshCount);
    for (u32 m = 0; m < meshCount; ++m) {
        const edit::PreparedMesh* prepared = scope.views.Of(m);
        const wem::Mesh* at = ViewMesh(session, scope, m);
        u64 key = ~0ull;
        if (prepared && at && scope.offered[m]) {
            key = (static_cast<u64>(prepared->key.topology) << 40) ^ (static_cast<u64>(prepared->key.positions) << 20) ^
                  (static_cast<u64>(session.Generation()) << 4) ^ static_cast<u64>(options.set) ^
                  (options.stretch ? (static_cast<u64>(options.stretchThreshold * 1000.0f) << 52) : 0ull);
        }
        if (key == marksKey_[m])
            continue;
        marksKey_[m] = key;
        ++marksSerial_;
        cuts_[m].clear();
        marks_[m].clear();
        flagged_[m].clear();
        const edit::UvPickTarget* target = key != ~0ull ? edit::CachedUvTarget(scope, m) : nullptr;
        if (!target || !at->hasConnectivity())
            continue;
        const geom::Topology& topology = at->topology();
        const std::span<const u8> markBits =
            at->attributes.get<const u8>(geom::names::uvSeam(options.set), geom::Domain::Edge);
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(e), 1);
            if (topology.isDeleted(geom::EdgeId(e)) || !topology.face(h0).valid() || !topology.face(h1).valid())
                continue;
            const bool joined = target->islands.wedgeOf(h0) == target->islands.wedgeOf(topology.next(h1)) &&
                                target->islands.wedgeOf(topology.next(h0)) == target->islands.wedgeOf(h1);
            if (!joined)
                cuts_[m].push_back(e);
            if (e < markBits.size() && markBits[e] != 0)
                marks_[m].push_back(e);
        }
        if (options.stretch) {
            const std::vector<f32> stretch = uv::FaceStretch(*at, target->islands, options.set);
            for (u32 f = 0; f < stretch.size(); ++f)
                if (stretch[f] > options.stretchThreshold)
                    flagged_[m].push_back(f);
        }
    }
    std::vector<std::vector<u32>> selected(meshCount);
    for (u32 m = 0; m < meshCount; ++m) {
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        const wem::Mesh* at = ViewMesh(session, scope, m);
        if (picks && at)
            selected[m] = MeshElementsOf(*at, level, picks->At(level).Items());
    }
    // The hover, drawn before the button goes down: the Cut brush's edges,
    // `J`'s path, or what Auto would take -- an edge or a face, whichever the
    // level shows.
    u32 hoverMesh = ~0u;
    std::vector<u32> hover;
    edit::UvLevel hoverLevel = level;
    if (seam) {
        if (hover_.mesh != ~0u) {
            hoverMesh = hover_.mesh;
            hover = dragging_ && !dragEdges_.empty() ? dragEdges_ : hover_.edges;
        }
    } else if (pathMesh_ != ~0u) {
        if (const wem::Mesh* at = ViewMesh(session, scope, pathMesh_)) {
            hoverMesh = pathMesh_;
            hoverLevel = edit::UvLevel::Edge;
            hover = MeshElementsOf(*at, hoverLevel, pathSides_);
        }
    } else if (hoverMesh_ != ~0u && !drag_.Pressing()) {
        if (const wem::Mesh* at = ViewMesh(session, scope, hoverMesh_)) {
            hoverMesh = hoverMesh_;
            hoverLevel = hoverLevel_;
            hover = MeshElementsOf(*at, hoverLevel, hoverElements_);
        }
    }
    // Nothing hovered here: the island the window's pointer is over (R§6.3).
    const SharedHover shared = windowHover_;
    windowHover_ = {};
    if (hoverMesh == ~0u && shared.mesh != ~0u) {
        if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, shared.mesh)) {
            const u32 island = target->islands.islandOf(shared.face);
            if (island != wem::kInvalidIndex) {
                const std::span<const u32> faces = target->islands.facesOf(island);
                hoverMesh = shared.mesh;
                hoverLevel = edit::UvLevel::Face;
                hover.assign(faces.begin(), faces.end());
            }
        }
    }
    ElementOverlay::UvMarks decor{cuts_, marks_, flagged_};
    // Either serial moving sends everything again.
    const u32 serial = session.SelectionSerial() * 2654435761u ^ marksSerial_;
    elements_.PublishUv(session, PublishLevel(level), selected, decor, serial, hoverMesh, hover,
                        PublishLevel(hoverLevel));
}

UvOverlay::SharedHover UvOverlay::ViewHover(edit::EditSession& session) {
    SharedHover out;
    if (!active_)
        return out;
    const edit::ElementScope scope = Scope(session);
    // The Cut brush's edge, else what a click would take.
    const u32 mesh = hover_.mesh != ~0u ? hover_.mesh : hoverMesh_;
    const wem::Mesh* at = mesh != ~0u ? ViewMesh(session, scope, mesh) : nullptr;
    if (!at || !at->hasConnectivity())
        return out;
    const geom::Topology& topology = at->topology();
    const auto faceOfSide = [&](geom::HalfedgeId h) {
        if (!topology.face(h).valid())
            h = topology.opposite(h);
        return topology.face(h).valid() ? topology.face(h).value() : ~0u;
    };
    u32 face = ~0u;
    if (hover_.mesh != ~0u && hover_.edge < topology.edgeCount())
        face = faceOfSide(geom::Topology::halfedge(geom::EdgeId(hover_.edge), 0));
    else if (!hoverElements_.empty() && (hoverLevel_ == edit::UvLevel::Face || hoverLevel_ == edit::UvLevel::Island))
        face = hoverElements_.front();
    else if (!hoverElements_.empty() && hoverElements_.front() < topology.halfedgeCount())
        face = faceOfSide(geom::HalfedgeId(hoverElements_.front()));
    if (face != ~0u)
        out = {mesh, face};
    return out;
}

void UvOverlay::DrawStatus(edit::EditSession& session) {
    // At the view's bottom left, where Skin's hint sits (R§6.3): a window,
    // not a line of text, because the notice's button is clicked.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    ImGui::SetNextWindowPos(ImVec2(view.min.x + pad * 2.0f, view.max.y - pad * 1.5f), ImGuiCond_Always,
                            ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    // Short of the UV window, which has its own.
    const f32 wrap = statusLimit_ > view.min.x ? statusLimit_ - view.min.x - pad * 6.0f : 0.0f;
    statusLimit_ = 0.0f;
    if (ImGui::Begin("##uvstatus", nullptr, kFlags))
        StatusRow(session, std::max(wrap, 0.0f));
    ImGui::End();
}

void UvOverlay::StatusRow(edit::EditSession& session, f32 wrap) {
    const edit::UvViewOptions& options = session.UvView();
    const char* kind = nullptr;
    const char* hint = nullptr;
    if (options.tool == edit::UvTool::CutBrush) {
        kind = i18n::tr("uv.tool.cut_brush");
        hint = i18n::tr("uv.status.hint.cut");
    } else if (options.meshLevel) {
        kind = i18n::tr("uv.level.mesh");
        hint = i18n::tr("uv.status.hint.mesh");
    } else if (pathMesh_ != ~0u || (hotkeys::Down(hotkeys::Hotkey::UvPath) && !ImGui::GetIO().WantCaptureKeyboard)) {
        kind = i18n::tr("uv.level.edge");
        hint = i18n::tr("uv.status.hint.path");
    } else if (options.autoLevel) {
        const bool edges = options.level == edit::UvLevel::Edge;
        kind = i18n::tr(edges ? "uv.status.auto.edges" : "uv.status.auto.faces");
        hint = i18n::tr("uv.status.hint.auto");
    } else {
        static constexpr const char* kKinds[] = {"uv.level.vertex", "uv.level.edge", "uv.level.face", "uv.level.island"};
        static constexpr const char* kHints[] = {"uv.status.hint.vertex", "uv.status.hint.edge", "uv.status.hint.face",
                                                 "uv.status.hint.island"};
        kind = i18n::tr(kKinds[static_cast<u32>(options.level)]);
        hint = i18n::tr(kHints[static_cast<u32>(options.level)]);
    }
    if (wrap > 0.0f)
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    ImGui::TextUnformatted(kind);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", hotkeys::Expand(hint).c_str());
    if (!notice_.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.35f, 1.0f), "%s", notice_.c_str());
        if (next_.Has()) {
            ImGui::SameLine();
            if (ImGui::SmallButton(NextLabel().c_str()))
                RunNext();
        }
    }
    if (wrap > 0.0f)
        ImGui::PopTextWrapPos();
}

} // namespace whiteout::flakes

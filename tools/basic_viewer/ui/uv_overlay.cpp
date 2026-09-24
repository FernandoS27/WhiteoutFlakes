#include "ui/uv_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/element_pick.h"
#include "edit/select_combine.h"
#include "localization.h"
#include "ui/element_overlay.h"
#include "ui/ui_context.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>

#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"

#include <algorithm>
#include <cstdio>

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

UvOverlay::UvOverlay(UiContext& ctx, ElementOverlay& elements) : ctx_(ctx), elements_(elements) {}

bool UvOverlay::Active() const {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Uv && app.Edit().Session() &&
           app.Playback().FocusActor();
}

edit::ElementScope UvOverlay::Scope(edit::EditSession& session) {
    return elements_.UvScope(session);
}

bool UvOverlay::Run(const std::function<edit::UvRefusal(const edit::ElementScope&)>& command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    const edit::UvRefusal refused = command(Scope(*session));
    notice_.clear();
    if (!refused.Refused())
        return true;
    // The sentence's placeholders filled in order -- the numbers, then the
    // name -- by hand: a translation is data, never a format string, and a
    // `%s` read as a number is a crash.
    const std::string text = i18n::tr(refused.key);
    const u32 numbers[] = {refused.count, refused.other};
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
                notice_ += refused.name;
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
    return false;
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
    wantsMouse_ = false;
    hoverMesh_ = ~0u;
    hoverElements_.clear();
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
    const edit::ElementScope scope = Scope(*session);
    Interact(*session, scope, blocked);
    SyncChecker(*session);
    Publish(*session, scope);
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
    // Alt is the camera's; a panel or the UV window over the pointer has it.
    const bool free = !blocked && !io.WantCaptureMouse && !io.KeyAlt;
    wantsMouse_ = free;
    if (!free) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            dragging_ = false;
        return;
    }
    const ImVec2 pointer = io.MousePos;
    const bool pressed = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool doubleClick = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (session.UvView().tool == edit::UvTool::Seam) {
        SeamAt(session, scope, pointer, pressed, released, doubleClick);
        return;
    }
    // The Select tool: a click picks, through the face under the pointer; a
    // drag is the camera's or nothing's.
    if (pressed) {
        dragging_ = true;
        pressAt_ = pointer;
    }
    if (released && dragging_) {
        dragging_ = false;
        const f32 dx = pointer.x - pressAt_.x;
        const f32 dy = pointer.y - pressAt_.y;
        if (dx * dx + dy * dy <= io.MouseDragThreshold * io.MouseDragThreshold)
            SelectAt(session, scope, pointer, false);
    }
    if (doubleClick)
        SelectAt(session, scope, pointer, true);
}

void UvOverlay::SelectAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer,
                         bool doubleClick) {
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::UvLevel level = session.UvView().level;
    const ImGuiIO& io = ImGui::GetIO();
    const edit::SelectCombine combine =
        edit::CombineOf(io.KeyCtrl, io.KeyShift, doubleClick ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);

    // The face under the pointer names the island, at every level (§10.2).
    const edit::ElementPick face = edit::PickPolygon(targets, view);
    u32 mesh = face.Hit() ? face.mesh : ~0u;
    std::vector<u32> items;
    const edit::UvPickTarget* target = mesh != ~0u ? edit::CachedUvTarget(scope, mesh) : nullptr;
    const wem::Mesh* at = mesh != ~0u ? ViewMesh(session, scope, mesh) : nullptr;

    if (doubleClick && target && at) {
        // The island, at every level: the levels' "connected part".
        const u32 island = target->islands.islandOf(face.element);
        std::vector<u32> faces;
        for (const u32 f : target->islands.facesOf(island))
            faces.push_back(f);
        if (level == edit::UvLevel::Face || level == edit::UvLevel::Island) {
            items = faces;
        } else {
            const geom::Topology& topology = at->topology();
            for (const u32 f : faces)
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                    items.push_back(level == edit::UvLevel::Vertex ? h.value()
                                                                   : edit::UvEdgeSide(*at, target->islands, h.value()));
        }
    } else if (level == edit::UvLevel::Vertex) {
        const edit::ElementPick point = edit::PickVertex(targets, view);
        if (point.Hit()) {
            mesh = point.mesh;
            target = edit::CachedUvTarget(scope, mesh);
            at = ViewMesh(session, scope, mesh);
            const edit::PreparedMesh* prepared = scope.views.Of(mesh);
            if (target && at && prepared) {
                // The member of the point in the face under the pointer, and
                // that face's wedge there: the seam-vertex rule.
                u32 wedge = ~0u;
                for (const u32 v : prepared->points.membersOf(point.element)) {
                    if (face.Hit() && face.mesh == mesh)
                        wedge = edit::WedgeThroughFace(*at, target->islands, face.element, v);
                    if (wedge != ~0u)
                        break;
                }
                if (wedge == ~0u) {
                    // No face of the point's under the pointer: its first corner.
                    const geom::Topology& topology = at->topology();
                    for (const u32 v : prepared->points.membersOf(point.element)) {
                        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v)))
                            if (topology.face(h).valid()) {
                                wedge = target->islands.wedgeOf(h);
                                break;
                            }
                        if (wedge != ~0u)
                            break;
                    }
                }
                if (wedge != ~0u)
                    for (const u32 c : target->islands.cornersOf(wedge))
                        items.push_back(c);
            }
        }
    } else if (level == edit::UvLevel::Edge) {
        const edit::ElementPick edge = edit::PickEdge(targets, view, false);
        if (edge.Hit()) {
            mesh = edge.mesh;
            target = edit::CachedUvTarget(scope, mesh);
            at = ViewMesh(session, scope, mesh);
            if (target && at) {
                // The side whose face is under the pointer, else the side with
                // a face at all.
                const geom::Topology& topology = at->topology();
                geom::HalfedgeId side = geom::Topology::halfedge(geom::EdgeId(edge.element), 0);
                const geom::HalfedgeId other = topology.opposite(side);
                const bool otherUnder = face.Hit() && face.mesh == mesh && topology.face(other).valid() &&
                                        topology.face(other).value() == face.element;
                if (otherUnder || !topology.face(side).valid())
                    side = other;
                items.push_back(edit::UvEdgeSide(*at, target->islands, side.value()));
            }
        }
    } else if (face.Hit() && target) {
        if (level == edit::UvLevel::Face) {
            items.push_back(face.element);
        } else {
            // One island alone is a 3D-view click; a stack is the window's.
            for (const u32 f : target->islands.facesOf(target->islands.islandOf(face.element)))
                items.push_back(f);
        }
    }

    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    edit::UvSelections& picks = session.UvPicksToChange();
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    if (items.empty() || mesh == ~0u)
        return;
    edit::CombineInto(picks.Of(mesh).At(level), edit::PerMeshCombine(combine), items);
    picks.primaryMesh = mesh;
    picks.primaryElement = level == edit::UvLevel::Face || level == edit::UvLevel::Island ? face.element : items.front();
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
    const bool seam = session.UvView().tool == edit::UvTool::Seam;
    const edit::UvLevel level = seam ? edit::UvLevel::Edge : session.UvView().level;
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
        const edit::UvSelection* picks = session.UvPicks().Find(m);
        const wem::Mesh* at = ViewMesh(session, scope, m);
        if (picks && at)
            selected[m] = MeshElementsOf(*at, level, picks->At(level).Items());
    }
    // The Seam tool's hover is edges: what the click would mark, drawn before
    // the button goes down.
    hoverMesh_ = ~0u;
    hoverElements_.clear();
    if (seam && hover_.mesh != ~0u) {
        hoverMesh_ = hover_.mesh;
        hoverElements_ = dragging_ && !dragEdges_.empty() ? dragEdges_ : hover_.edges;
    }
    ElementOverlay::UvMarks decor{cuts_, marks_, flagged_};
    // Either serial moving sends everything again.
    const u32 serial = session.SelectionSerial() * 2654435761u ^ marksSerial_;
    elements_.PublishUv(session, PublishLevel(level), selected, decor, serial, hoverMesh_, hoverElements_);
}

} // namespace whiteout::flakes

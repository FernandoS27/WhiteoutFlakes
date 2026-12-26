#include "ui/services/mesh_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_selection.h"
#include "edit/hidden_faces.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_pose.h"
#include "edit/mesh_view.h"
#include "edit/select_combine.h"
#include "edit/uv_state.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/drag_select.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <whiteout/models/wem/skinning/deform.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

constexpr u32 kNoMesh = ~0u;
// The Nodes marquee's colours, so a drag reads the same in both workspaces.

bool InMesh(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh;
}

/// The UV workspace's Mesh level, which picks meshes as this workspace does.
bool InUvMeshLevel(const DocumentState& state, const edit::EditSession* session) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Uv && session &&
           session->UvView().meshLevel;
}

const std::vector<u32>& GeosetsOf(const DocumentState& state, u32 mesh) {
    static const std::vector<u32> kNone;
    return mesh < state.drawn->Parts().size() ? state.drawn->Parts()[mesh] : kNone;
}

bool Hidden(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.hiddenGeosets.begin(), state.hiddenGeosets.end(),
                              static_cast<i32>(geoset));
}

bool In(const std::vector<i32>& set, u32 geoset) {
    return std::binary_search(set.begin(), set.end(), static_cast<i32>(geoset));
}

/// @p set with every geoset of @p meshes added (@p add) or taken out.
void Mark(std::vector<i32>& set, const DocumentState& state, const std::vector<u32>& meshes, bool add) {
    for (const u32 m : meshes)
        for (const u32 g : GeosetsOf(state, m)) {
            if (add)
                set.push_back(static_cast<i32>(g));
            else
                std::erase(set, static_cast<i32>(g));
        }
    std::sort(set.begin(), set.end());
    set.erase(std::unique(set.begin(), set.end()), set.end());
}

} // namespace

MeshOverlay::MeshOverlay(UiContext& ctx) : ctx_(ctx) {}

void MeshOverlay::Build(bool grabbed) {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    // The UV workspace's Mesh level, and the Normals workspace's: both pick
    // meshes as this workspace does, and show nothing else of it.
    const bool uvMeshLevel =
        InUvMeshLevel(state, session) || (state.mode == ViewerMode::Edit && state.workspace == Workspace::Normals &&
                                          session && session->Level() == edit::MeshLevel::Mesh);
    const bool shown = (InMesh(state) || uvMeshLevel) && session && actor;
    // A colour drag's overrides, held past its release, let go once they no
    // longer show the document.
    ctx_.liveTint.Tick(app, session, InMesh(state));
    if (!shown) {
        hovered_ = kNoMesh;
        region_.Cancel();
        wantsMouse_ = false;
        absent_.clear();
        modelHidden_.clear();
        pickable_.clear();
        Publish(false, false);
        listHover_ = kNoMesh;
        return;
    }

    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const u32 meshCount = static_cast<u32>(model.meshes.size());
    // A merge renumbered the meshes the selection named; an index past the
    // end is one the undo of a merge has not given back yet.
    session->MeshPicks().Prune(meshCount);
    if (shotSeeThrough_ != kNoMesh && !GeosetsOf(state, shotSeeThrough_).empty()) {
        DocumentState& looked = app.Documents().ActiveState();
        Mark(looked.seeThroughGeosets, looked, {shotSeeThrough_}, true);
        shotSeeThrough_ = kNoMesh;
    }
    if (shotFrozen_ != kNoMesh && !GeosetsOf(state, shotFrozen_).empty()) {
        DocumentState& looked = app.Documents().ActiveState();
        Mark(looked.frozenGeosets, looked, {shotFrozen_}, true);
        shotFrozen_ = kNoMesh;
        app.Edit().RepaintGeosets();
    }

    // What each mesh is to the view this frame (§3.4): drawn, or absent and why.
    const bool ghosts = session->MeshView().hiddenMeshes;
    absent_.assign(meshCount, Absent::None);
    modelHidden_.assign(meshCount, 0);
    pickable_.assign(meshCount, 0);
    for (u32 m = 0; m < meshCount; ++m) {
        bool viewHidden = false;
        bool frozen = false;
        for (const u32 g : GeosetsOf(state, m)) {
            viewHidden = viewHidden || Hidden(state, g);
            frozen = frozen || In(state.frozenGeosets, g);
        }
        modelHidden_[m] = edit::MeshDrawnAtRest(model, m, session->Profile()) ? 0 : 1;
        absent_[m] = edit::WhyMeshAbsent(model, m, session->Profile(), viewHidden, ghosts);
        pickable_[m] = absent_[m] == Absent::None && !frozen ? 1 : 0;
    }
    SyncPosed(*session, InMesh(state));

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    // At an element level the element overlay picks and marks; this one keeps
    // only the ghosts (EDIT_MODE_MODELLING_DESIGN.md §4.1). And while that
    // overlay has the button at THIS level -- a shape being placed, a gizmo
    // handle under the pointer -- the click is its too (UX §7.5, §7.6). The
    // UV workspace's Mesh level has neither.
    const bool meshLevel = uvMeshLevel || session->Level() == edit::MeshLevel::Mesh;
    if (!meshLevel || (grabbed && !uvMeshLevel)) {
        hovered_ = kNoMesh;
        region_.Cancel();
        wantsMouse_ = false;
        Publish(true, meshLevel);
        listHover_ = kNoMesh;
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it (§7.1).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;
    Interact(*session, blocked);
    Publish(true, true);
    listHover_ = kNoMesh;
}

void MeshOverlay::Interact(edit::EditSession& session, bool blocked) {
    ViewerApp& app = ctx_.app;
    model::Actor* actor = app.Playback().FocusActor();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                     session.Document().space);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // The cast, again only when the pointer, the document, the pose or the
    // view moved: a zoom or a frame moves the picture under a still pointer.
    u64 view = 0xCBF29CE484222325ull;
    const auto fold = [&](const Matrix44f& m) {
        for (usize i = 0; i < sizeof(m.data); ++i)
            view = (view ^ reinterpret_cast<const u8*>(&m.data)[i]) * 0x100000001B3ull;
    };
    fold(camera_.viewProj);
    fold(toRender);
    if (!blocked && ImGui::IsMousePosValid()) {
        if (mouse.x != castAt_.x || mouse.y != castAt_.y || session.Generation() != castGeneration_ ||
            session.MeshNumbering() != castNumbering_ || posedKey_ != castPose_ || view != castView_) {
            Vector3f origin, direction;
            tools::ScreenToRay(camera_, mouse, &origin, &direction);
            const edit::MeshHit hit = edit::PickMesh(session, toRender, origin, direction, pickable_, posed_);
            hovered_ = hit.Hit() ? hit.mesh : kNoMesh;
            castAt_ = mouse;
            castGeneration_ = session.Generation();
            castNumbering_ = session.MeshNumbering();
            castPose_ = posedKey_;
            castView_ = view;
        }
    } else if (!region_.Pressing()) {
        hovered_ = kNoMesh;
        castAt_ = ImVec2(-1.0f, -1.0f);
    }
    wantsMouse_ = !blocked || region_.Pressing();

    edit::MeshSelection& picks = session.MeshPicks();
    if (!region_.Pressing() && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        region_.Press(mouse);
    // A press that moves is a marquee, from anywhere: nothing here moves, so a
    // drag that starts on a mesh has nothing else to mean (§3.2). A box or a
    // lasso, as the Selection group says.
    const ui::DragSelect::Step step =
        region_.Track(mouse, ImGui::IsMouseDown(ImGuiMouseButton_Left), session.ElementToolState().lasso,
                      ImGui::GetBackgroundDrawList());
    if (step == ui::DragSelect::Step::Idle || step == ui::DragSelect::Step::Held)
        return;

    if (step == ui::DragSelect::Step::Drag) {
        // The crossing rule is the pick's.
        const std::vector<Vector2f> outline =
            ui::PixelsToNdc(region_.Polygon(), ImVec2(camera_.origin.x, camera_.origin.y),
                            ImVec2(camera_.size.x, camera_.size.y));
        const std::vector<u32> caught =
            edit::PickMeshesInPolygon(model, toRender, camera_.viewProj, outline, pickable_, posed_);
        // The editor's one selection rule (EDIT_MODE_SKIN_UX_DESIGN.md §5.1):
        // Shift or Ctrl adds, both take away.
        const edit::SelectCombine combine =
            edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
        // The first caught in index order is the primary, as Nodes' marquee does.
        if (edit::CombineInto(picks, combine, caught))
            picks.Add(caught.front());
        return;
    }
    if (hovered_ == kNoMesh) {
        if (!io.KeyCtrl && !io.KeyShift)
            picks.Clear();
        return;
    }
    if (io.KeyCtrl && io.KeyShift)
        picks.Remove(hovered_);
    else if (io.KeyCtrl)
        picks.Toggle(hovered_);
    else if (io.KeyShift)
        picks.Add(hovered_);
    else
        picks.Set(hovered_);
}

void MeshOverlay::Publish(bool shown, bool atMeshLevel) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    // Marks set on another actor — the tab before, or the actor before a
    // rebuild that has not been freed — come off it first.
    if (markedActor_ != 0 && (markedActor_ != handle || !shown)) {
        service.SetGeosetMarks(markedActor_, {});
        service.SetGhostHiddenGeosets(markedActor_, false);
        markedActor_ = 0;
    }
    if (!shown || !actor)
        return;
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    std::vector<renderer::core::GeosetMark> marks;
    const auto mark = [&](u32 mesh, u8 flags) {
        for (const u32 g : GeosetsOf(state, mesh))
            marks.push_back({static_cast<i32>(g), flags});
    };
    // Whole-mesh marks are the Mesh level's: at an element level the elements
    // carry the state.
    if (atMeshLevel)
        for (const u32 m : session->MeshPicks().Items())
            mark(m, renderer::core::kMeshElementSelected);
    const u32 hover = shotHover_ != kNoMesh ? shotHover_ : listHover_ != kNoMesh ? listHover_ : hovered_;
    if (hover != kNoMesh && atMeshLevel)
        mark(hover, renderer::core::kMeshElementHovered);
    service.SetGeosetMarks(handle, marks);
    service.SetGhostHiddenGeosets(handle, session->MeshView().hiddenMeshes);
    markedActor_ = handle;
}

// ---- The view commands --------------------------------------------------------

void MeshOverlay::HideSelected() {
    if (const edit::EditSession* session = ctx_.app.Edit().Session())
        HideMeshes(std::vector<u32>(session->MeshPicks().Items()));
}

void MeshOverlay::HideMeshes(std::span<const u32> meshes) {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    for (const u32 m : meshes)
        for (const u32 g : GeosetsOf(state, m))
            state.hiddenGeosets.push_back(static_cast<i32>(g));
    std::sort(state.hiddenGeosets.begin(), state.hiddenGeosets.end());
    state.hiddenGeosets.erase(std::unique(state.hiddenGeosets.begin(), state.hiddenGeosets.end()),
                              state.hiddenGeosets.end());
    // What is hidden is out of the selection, as in Max and Blender, and as
    // Freeze leaves it: Delete, Merge and a material never reach a mesh that
    // cannot be seen (MSH-1). One view step takes both back.
    for (const u32 m : meshes)
        session->MeshPicks().Remove(m);
}

void MeshOverlay::IsolateSelected() {
    if (const edit::EditSession* session = ctx_.app.Edit().Session())
        IsolateMeshes(session->MeshPicks().Items());
}

void MeshOverlay::IsolateMeshes(std::span<const u32> meshes) {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!ctx_.app.Edit().Session() || meshes.empty())
        return;
    std::vector<i32> hidden;
    for (u32 m = 0; m < state.drawn->Parts().size(); ++m) {
        if (std::find(meshes.begin(), meshes.end(), m) != meshes.end())
            continue;
        for (const u32 g : state.drawn->Parts()[m])
            hidden.push_back(static_cast<i32>(g));
    }
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    state.hiddenGeosets = std::move(hidden);
}

void MeshOverlay::ShowAll() {
    ctx_.app.Documents().ActiveState().hiddenGeosets.clear();
    // And what is hidden inside them.
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        edit::ShowHiddenFaces(*session);
}

void MeshOverlay::FreezeSelected() {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->MeshPicks().Empty())
        return;
    Mark(state.frozenGeosets, state, session->MeshPicks().Items(), true);
    session->MeshPicks().Clear();
    ctx_.app.Edit().RepaintGeosets();
}

void MeshOverlay::UnfreezeAll() {
    ctx_.app.Documents().ActiveState().frozenGeosets.clear();
    ctx_.app.Edit().RepaintGeosets();
}

void MeshOverlay::ToggleSeeThrough() {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->MeshPicks().Empty())
        return;
    Mark(state.seeThroughGeosets, state, session->MeshPicks().Items(), !SelectionSeeThrough());
}

void MeshOverlay::ClearSeeThrough() {
    ctx_.app.Documents().ActiveState().seeThroughGeosets.clear();
}

bool MeshOverlay::AnyFrozen() const {
    return !ctx_.app.Documents().ActiveState().frozenGeosets.empty();
}

bool MeshOverlay::AnySeeThrough() const {
    return !ctx_.app.Documents().ActiveState().seeThroughGeosets.empty();
}

bool MeshOverlay::SelectionSeeThrough() const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->MeshPicks().Empty())
        return false;
    for (const u32 m : session->MeshPicks().Items()) {
        const std::vector<u32>& geosets = GeosetsOf(state, m);
        if (geosets.empty() || !In(state.seeThroughGeosets, geosets.front()))
            return false;
    }
    return true;
}

void MeshOverlay::SelectAll() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const u32 count = static_cast<u32>(session->Document().models[session->ModelIndex()].meshes.size());
    // Before a first Build has said which can be picked, all of them.
    const bool known = pickable_.size() == count;
    std::vector<u32> meshes;
    for (u32 m = 0; m < count; ++m)
        if (!known || pickable_[m])
            meshes.push_back(m);
    session->MeshPicks().SetAll(meshes);
}

void MeshOverlay::SelectNone() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->MeshPicks().Clear();
}

void MeshOverlay::SelectInvert() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const u32 count = static_cast<u32>(session->Document().models[session->ModelIndex()].meshes.size());
    const bool known = pickable_.size() == count;
    std::vector<u32> flipped;
    for (u32 m = 0; m < count; ++m)
        if ((!known || pickable_[m]) && !session->MeshPicks().Contains(m))
            flipped.push_back(m);
    session->MeshPicks().SetAll(flipped);
}

void MeshOverlay::FrameSelection() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    std::vector<u32> meshes = session->MeshPicks().Items();
    if (meshes.empty()) {
        const u32 count = static_cast<u32>(session->Document().models[session->ModelIndex()].meshes.size());
        for (u32 m = 0; m < count; ++m)
            meshes.push_back(m);
    }
    FrameMeshes(meshes);
}

bool MeshOverlay::FramePicked() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->MeshPicks().Empty())
        return false;
    FrameMeshes(session->MeshPicks().Items());
    return true;
}

void MeshOverlay::FrameMesh(u32 mesh) {
    FrameMeshes({mesh});
}

void MeshOverlay::SyncPosed(edit::EditSession& session, bool inMesh) {
    edit::SyncViewPose(pose_, session, inMesh);
    if (pose_.Rest()) {
        posed_.clear();
        posedKey_ = 0;
        return;
    }
    // The pose, and every mesh's own counters: a move or a rebuilt mesh poses
    // that mesh again. Never 0, which is rest.
    u64 key = pose_.key ^ (u64{session.MeshNumbering()} << 32);
    for (const u32 counter : session.PositionNumberings())
        key = (key ^ counter) * 0x100000001B3ull;
    for (const u32 counter : session.TopologyNumberings())
        key = (key ^ counter) * 0x100000001B3ull;
    for (const u8 p : pickable_)
        key = (key ^ p) * 0x100000001B3ull;
    key |= 1;
    if (key == posedKey_)
        return;
    posedKey_ = key;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    posed_.assign(model.meshes.size(), {});
    for (u32 m = 0; m < model.meshes.size() && m < pickable_.size(); ++m)
        if (pickable_[m] != 0)
            posed_[m] = wem::skinning::DeformMesh(model.meshes[m], pose_.skin);
}

void MeshOverlay::FrameMeshes(const std::vector<u32>& meshes) {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor || meshes.empty())
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                     session->Document().space);
    // The rest box's corners through the same map the pick uses: the box of
    // the positions, not the file's extent, which may be stale.
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(),
                std::numeric_limits<f32>::max()};
    Vector3f hi = -lo;
    bool any = false;
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            continue;
        // Where the view shows it: posed, under the workspace's pose.
        wem::Extent box = edit::MeshRestBox(model, m);
        if (m < posed_.size() && !posed_[m].empty()) {
            box.minimum = box.maximum = posed_[m].front();
            for (const Vector3f& p : posed_[m]) {
                box.minimum = Vector3f{std::min(box.minimum.x, p.x), std::min(box.minimum.y, p.y),
                                       std::min(box.minimum.z, p.z)};
                box.maximum = Vector3f{std::max(box.maximum.x, p.x), std::max(box.maximum.y, p.y),
                                       std::max(box.maximum.z, p.z)};
            }
        }
        if (!(box.minimum.x <= box.maximum.x))
            continue;
        for (i32 c = 0; c < 8; ++c) {
            const Vector3f corner{(c & 1) ? box.maximum.x : box.minimum.x,
                                  (c & 2) ? box.maximum.y : box.minimum.y,
                                  (c & 4) ? box.maximum.z : box.minimum.z};
            const Vector3f p = ::whiteout::transform_point(corner, toRender);
            lo = Vector3f{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = Vector3f{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            any = true;
        }
    }
    if (!any)
        return;
    ui::FrameWorldBounds(app, lo, hi);
}

} // namespace whiteout::flakes

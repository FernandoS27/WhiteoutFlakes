#include "ui/skin_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/mesh_pick.h"
#include "io/mdx_model_adapter.h"
#include "renderer/camera.h"
#include "renderer/core/weight_colour.h"
#include "renderer/core/weight_slots.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace core = renderer::core;
namespace wem = ::whiteout::models::wem;
namespace skinning = ::whiteout::models::wem::skinning;

constexpr u32 kNone = ~0u;
// The Nodes marquee's colours, so a drag reads the same in every workspace.
constexpr ImU32 kMarquee = IM_COL32(255, 160, 40, 230);
constexpr ImU32 kMarqueeFill = IM_COL32(255, 160, 40, 36);
constexpr ImU32 kHoverRing = IM_COL32(255, 235, 140, 235);
constexpr ImU32 kHoverDot = IM_COL32(255, 255, 255, 255);
/// The hovered point's dot and ring, in pixels (§4.3).
constexpr f32 kHoverRadius = 7.0f;

bool InSkin(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Skin;
}

const std::vector<u32>& GeosetsOf(const DocumentState& state, u32 mesh) {
    static const std::vector<u32> kNoGeosets;
    return mesh < state.geosetsOfMesh.size() ? state.geosetsOfMesh[mesh] : kNoGeosets;
}

bool Hidden(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.hiddenGeosets.begin(), state.hiddenGeosets.end(),
                              static_cast<i32>(geoset));
}

} // namespace

SkinOverlay::SkinOverlay(UiContext& ctx) : ctx_(ctx) {}

// ---- The frame ----------------------------------------------------------------

Vector3f SkinOverlay::EyeInDocument() const {
    return ::whiteout::transform_point(camera_.eye, Matrix44f::inverse(toRender_));
}

bool SkinOverlay::Prepare(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    model::Actor* actor = app.Playback().FocusActor();
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(mdl.meshes.size());
    session.SkinPicks().Resize(meshCount);

    // EDIT_MODE_MESH §3.4's filter, unchanged (§3.5).
    const bool ghosts = session.SkinView().hiddenMeshes;
    const i32 lod = actor->render.lastSelectedLod;
    pickable_.assign(meshCount, 0);
    for (u32 m = 0; m < meshCount; ++m) {
        bool viewHidden = false;
        for (const u32 g : GeosetsOf(state, m))
            viewHidden = viewHidden || Hidden(state, g);
        pickable_[m] = edit::WhyMeshAbsent(mdl, m, session.Profile(), lod, viewHidden, ghosts) ==
                               edit::MeshAbsence::None
                           ? 1
                           : 0;
    }

    // The on-screen map is refilled at a rebuild; the derived state follows it.
    if (state.geosetVertices.size() != mapSize_) {
        mapSize_ = state.geosetVertices.size();
        ++mapRevision_;
    }
    frame_.Refresh(session, state.geosetsOfMesh, state.geosetVertices, mapRevision_, std::nullopt);

    // The pose is Rest until the pose strip moves it (§11.1), and at Rest the
    // posed positions are the stored ones.
    cast_.Update(mdl, pickable_, pose_, session.MeshNumbering());
    return true;
}

i32 SkinOverlay::RendererNodeOf(u32 node) const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (node == wem::kInvalidNode || node >= state.nodeObjectId.size() || !actor)
        return -1;
    const u32 objectId = state.nodeObjectId[node];
    if (objectId == wem::kInvalidIndex)
        return -1;
    // A renderer hierarchy index is a node's place in the bones-then-helpers
    // order, which is not its objectId; the adapter holds the way across.
    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get());
    return adapter ? adapter->Hierarchy().ObjectIdToNodeIndex(static_cast<i32>(objectId)) : -1;
}

void SkinOverlay::RefreshForShot() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!InSkin(state) || !session)
        return;
    frame_.Refresh(*session, state.geosetsOfMesh, state.geosetVertices, mapRevision_, std::nullopt);
}

void SkinOverlay::Build() {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    const bool shown = InSkin(state) && session && actor;
    if (!shown) {
        hoverMesh_ = hoverPoint_ = kNone;
        pressing_ = marquee_ = lasso_ = false;
        wantsMouse_ = false;
        pickable_.clear();
        trail_.clear();
        cast_.Clear();
        frame_.Clear();
        Publish(false);
        return;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    toRender_ = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                       session->Document().space);
    Prepare(*session);

    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it (§2.6).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;
    Interact(*session, blocked);
    DrawHover();
    Publish(true);
    if (frameWanted_) {
        frameWanted_ = false;
        FrameSelection();
    }
}

// ---- The mouse ----------------------------------------------------------------

void SkinOverlay::Interact(edit::EditSession& session, bool blocked) {
    ViewerApp& app = ctx_.app;
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const std::span<const skinning::PointTable> points = session.AllPoints();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // The cast, again only when the pointer or the document moved.
    if (!blocked && ImGui::IsMousePosValid()) {
        if (mouse.x != castAt_.x || mouse.y != castAt_.y ||
            session.Generation() != castGeneration_ ||
            session.MeshNumbering() != castNumbering_) {
            Vector3f origin, direction;
            tools::ScreenToRay(camera_, mouse, &origin, &direction);
            const edit::SkinHit hit =
                edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
            hoverMesh_ = hit.Hit() ? hit.mesh : kNone;
            hoverPoint_ = hit.Hit() ? hit.point : kNone;
            castAt_ = mouse;
            castGeneration_ = session.Generation();
            castNumbering_ = session.MeshNumbering();
        }
    } else if (!pressing_) {
        hoverMesh_ = hoverPoint_ = kNone;
        castAt_ = ImVec2(-1.0f, -1.0f);
    }
    wantsMouse_ = !blocked || pressing_;

    edit::SkinSelection& picks = session.SkinPicks();
    if (!pressing_ && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pressing_ = true;
        marquee_ = false;
        // L held at the press makes the drag a lasso, and it stays one for the
        // whole drag however the key moves after (§3.3).
        lasso_ = ImGui::IsKeyDown(ImGuiKey_L);
        pressAt_ = mouse;
        trail_.clear();
        trail_.push_back(mouse);
    }
    if (!pressing_)
        return;

    // A press that moves is a region pick, from anywhere: nothing here moves,
    // so a drag that starts on a point has nothing else to mean.
    const f32 dx = mouse.x - pressAt_.x;
    const f32 dy = mouse.y - pressAt_.y;
    if (!marquee_ && std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
        marquee_ = true;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (marquee_ && lasso_) {
        // One point per few pixels: a free polygon, not every sample.
        const ImVec2 last = trail_.back();
        if (std::abs(mouse.x - last.x) + std::abs(mouse.y - last.y) > 3.0f)
            trail_.push_back(mouse);
        if (trail_.size() > 1)
            dl->AddPolyline(trail_.data(), static_cast<i32>(trail_.size()), kMarquee,
                            ImDrawFlags_None, 1.4f);
    } else if (marquee_) {
        const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
        const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
        dl->AddRectFilled(lo, hi, kMarqueeFill);
        dl->AddRect(lo, hi, kMarquee, 0.0f, 0, 1.4f);
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;

    pressing_ = false;
    const edit::SkinPickMode mode = static_cast<edit::SkinPickMode>(session.SkinView().mode);
    if (marquee_) {
        marquee_ = false;
        // Pixels to NDC, y up.
        const auto ndc = [&](ImVec2 p) {
            return Vector2f{((p.x - camera_.origin.x) / camera_.size.x) * 2.0f - 1.0f,
                            1.0f - ((p.y - camera_.origin.y) / camera_.size.y) * 2.0f};
        };
        std::vector<Vector2f> polygon;
        if (lasso_) {
            polygon.reserve(trail_.size());
            for (const ImVec2& p : trail_)
                polygon.push_back(ndc(p));
        } else {
            const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
            const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
            polygon = {ndc(lo), ndc(ImVec2(hi.x, lo.y)), ndc(hi), ndc(ImVec2(lo.x, hi.y))};
        }
        lasso_ = false;
        trail_.clear();
        const std::vector<edit::SkinRegionPick> caught = edit::PickSkinInPolygon(
            mdl, cast_, points, toRender_, camera_.viewProj, polygon, pickable_, mode,
            session.SkinView().visibleOnly, EyeInDocument());
        if (!io.KeyCtrl && !io.KeyShift)
            picks.Clear();
        for (const edit::SkinRegionPick& mesh : caught) {
            const std::vector<u32> vertices =
                edit::VerticesOfPoints(points[mesh.mesh], mesh.points);
            if (io.KeyCtrl)
                for (const u32 vertex : vertices)
                    picks.Of(mesh.mesh).Remove(vertex);
            else
                picks.Of(mesh.mesh).AddAll(vertices);
        }
        if (!caught.empty() && !io.KeyCtrl) {
            picks.primaryMesh = caught.front().mesh;
            const std::span<const u32> members =
                points[caught.front().mesh].membersOf(caught.front().points.front());
            picks.primaryVertex = members.empty() ? wem::kInvalidIndex : members.front();
        }
        return;
    }
    lasso_ = false;
    trail_.clear();
    if (hoverMesh_ == kNone || hoverPoint_ == kNone) {
        if (!io.KeyCtrl && !io.KeyShift)
            picks.Clear();
        return;
    }
    // A click at the mode's granularity (§3.3). The cast is repeated rather
    // than remembered: Face and Island need the FACE, which the hover keeps
    // only the point of, and a click happens once.
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
    const edit::SkinHit hit =
        edit::PickSkin(mdl, cast_, points, toRender_, origin, direction, pickable_);
    if (!hit.Hit())
        return;
    const std::vector<u32> selected =
        edit::PointsOfHit(mdl, points[hit.mesh], hit, mode);
    const std::vector<u32> vertices = edit::VerticesOfPoints(points[hit.mesh], selected);
    if (io.KeyCtrl) {
        for (const u32 vertex : vertices)
            picks.Of(hit.mesh).Remove(vertex);
    } else {
        if (!io.KeyShift)
            picks.Clear();
        picks.Of(hit.mesh).AddAll(vertices);
        picks.primaryMesh = hit.mesh;
        picks.primaryVertex = hit.vertex;
    }
}

void SkinOverlay::DrawHover() {
    const u32 mesh = shotMesh_ != kNone ? shotMesh_ : hoverMesh_;
    const u32 point = shotMesh_ != kNone ? shotPoint_ : hoverPoint_;
    if (mesh == kNone || point == kNone || !cast_.Ready(mesh))
        return;
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> points = session->AllPoints();
    if (mesh >= points.size())
        return;
    const std::span<const u32> members = points[mesh].membersOf(point);
    if (members.empty() || members.front() >= cast_.Of(mesh).posed.size())
        return;
    const Vector3f at =
        ::whiteout::transform_point(cast_.Of(mesh).posed[members.front()], toRender_);
    ImVec2 screen;
    f32 depth = 0.0f;
    if (!tools::WorldToScreen(camera_, at, &screen, &depth))
        return;
    // The host draws the hover rather than the element states: a flag change
    // repacks the geoset's whole buffer, and the pointer moves every frame
    // (§4.3, §4.5).
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCircle(screen, kHoverRadius, kHoverRing, 0, 1.6f);
    dl->AddCircleFilled(screen, 2.2f, kHoverDot);
}

// ---- What the renderer is told -------------------------------------------------

void SkinOverlay::Publish(bool shown) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    constexpr u8 kMask = core::kMeshElementSelected | core::kMeshElementLocked |
                         core::kMeshElementFlagged;
    // States set on another actor — the tab before, or the actor before a
    // rebuild that has not been freed — come off it first.
    if (markedActor_ != 0 && (markedActor_ != handle || !shown)) {
        service.ClearMeshElementFlags(markedActor_, kMask);
        service.SetWeightView(markedActor_, core::WeightView{});
        markedActor_ = 0;
        statesKey_ = ~0ull;
    }
    if (!shown || !actor)
        return;

    const edit::EditSession* session = app.Edit().Session();
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();

    // What the states are FOR: the selection, the problems, and the actor they
    // would be written to. A flag change repacks the geoset's whole buffer —
    // about 2 MB for an HD footman — so they are rewritten when one of those
    // moves rather than once a frame (§4.5).
    u64 key = static_cast<u64>(handle) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&](u64 value) { key = (key ^ value) * 0x100000001B3ull; };
    mix(picks.VertexCount());
    mix(picks.MeshCount());
    for (u32 m = 0; m < picks.meshes.size(); ++m) {
        const std::vector<u32>& items = picks.Of(m).Items();
        if (items.empty())
            continue;
        // The ends and the count pin a sorted set well enough to notice a
        // click; a full hash of a 60,000-vertex selection every frame would
        // cost more than the repack it is avoiding.
        mix((static_cast<u64>(m) << 32) | items.size());
        mix((static_cast<u64>(items.front()) << 32) | items.back());
    }
    mix(frame_.problems.flaggedVertices);
    mix(frame_.elements.meshes.size());
    if (key == statesKey_) {
        markedActor_ = handle;
        return PublishView(*session, handle);
    }

    // Every geoset the selection or a problem touches is rewritten, and every
    // other one cleared, so a deselect is not left on screen.
    service.ClearMeshElementFlags(handle, kMask);
    // A geoset the loader has not uploaded yet refuses the write. The key is
    // kept only once every write has landed, so the frames before the upload
    // are retried rather than remembered as done.
    bool landed = true;
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        const std::vector<u32>& selected = picks.Of(m).Items();
        if (!selected.empty()) {
            for (const edit::GeosetElements& g : edit::ElementsOf(frame_.elements, m, selected))
                landed &= service.SetMeshElementFlags(handle, g.geoset,
                                                      core::MeshElementKind::Vertex, g.elements,
                                                      core::kMeshElementSelected,
                                                      core::kMeshElementSelected);
        }
        const std::vector<u32> flagged = frame_.problems.VerticesOf(m, 0xFFu);
        if (!flagged.empty()) {
            for (const edit::GeosetElements& g : edit::ElementsOf(frame_.elements, m, flagged))
                landed &= service.SetMeshElementFlags(handle, g.geoset,
                                                      core::MeshElementKind::Vertex, g.elements,
                                                      core::kMeshElementFlagged,
                                                      core::kMeshElementFlagged);
        }
    }
    statesKey_ = landed ? key : ~0ull;

    markedActor_ = handle;
    PublishView(*session, handle);
}

void SkinOverlay::PublishView(const edit::EditSession& session, u32 handle) {
    // The weight picture is a per-draw constant and a 256-entry table, not a
    // vertex buffer, so it costs nothing to re-state every frame (§4.1).
    core::WeightView view;
    view.mode = static_cast<core::WeightViewMode>(session.SkinView().view);
    view.node = RendererNodeOf(session.PrimaryBone());
    view.opacity = session.SkinView().opacity;
    view.contours = session.SkinView().contours;
    view.limit = static_cast<u8>(wem::Profile(session.Profile()).maxBoneInfluences);
    view.points = static_cast<core::WeightPoints>(session.SkinView().points);
    ctx_.app.Service().SetWeightView(handle, view);
}

// ---- The Selection group -------------------------------------------------------

void SkinOverlay::SelectVertices(u32 mesh, const std::vector<u32>& vertices) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Of(mesh).SetAll(vertices);
    picks.primaryMesh = vertices.empty() ? wem::kInvalidIndex : mesh;
    picks.primaryVertex = vertices.empty() ? wem::kInvalidIndex : vertices.front();
}

void SkinOverlay::SelectAll() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (m >= pickable_.size() || pickable_[m] == 0)
            continue;
        const u32 count = static_cast<u32>(
            mdl.meshes[m]
                .attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size());
        std::vector<u32> all(count);
        for (u32 v = 0; v < count; ++v)
            all[v] = v;
        picks.Of(m).SetAll(all);
        if (picks.primaryMesh == wem::kInvalidIndex && count != 0) {
            picks.primaryMesh = m;
            picks.primaryVertex = 0;
        }
    }
}

void SkinOverlay::SelectNone() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->SkinPicks().Clear();
}

void SkinOverlay::SelectInvert() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (m >= pickable_.size() || pickable_[m] == 0) {
            picks.Of(m).Clear();
            continue;
        }
        const u32 count = static_cast<u32>(
            mdl.meshes[m]
                .attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)
                .size());
        picks.Of(m).Invert(count);
    }
    picks.primaryMesh = wem::kInvalidIndex;
    picks.primaryVertex = wem::kInvalidIndex;
}

namespace {

/// Grow or Shrink, through the welded ring (§3.3). Shrink drops every point
/// with a neighbour that is out, which is Grow's complement on the inverse.
void RingStep(const skinning::PointTable& table, std::vector<u32>& points, bool grow) {
    if (grow) {
        points = skinning::GrowPoints(table, points, 1);
        return;
    }
    std::vector<u8> in(table.pointCount, 0);
    for (const u32 p : points)
        if (p < in.size())
            in[p] = 1;
    std::vector<u32> kept;
    for (const u32 p : points) {
        bool edge = false;
        for (const u32 neighbour : table.ringOf(p))
            edge = edge || neighbour >= in.size() || in[neighbour] == 0;
        if (!edge)
            kept.push_back(p);
    }
    points = std::move(kept);
}

} // namespace

void SkinOverlay::Grow() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < tables.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        std::vector<u32> points = edit::PointsOfVertices(tables[m], picks.Of(m).Items());
        RingStep(tables[m], points, true);
        picks.Of(m).SetAll(edit::VerticesOfPoints(tables[m], points));
    }
}

void SkinOverlay::Shrink() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size() && m < tables.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        std::vector<u32> points = edit::PointsOfVertices(tables[m], picks.Of(m).Items());
        RingStep(tables[m], points, false);
        picks.Of(m).SetAll(edit::VerticesOfPoints(tables[m], points));
    }
}

void SkinOverlay::SelectByBone() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    const f32 threshold = session->SkinView().byBoneThreshold;
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    for (u32 m = 0; m < mdl.meshes.size(); ++m) {
        if (m >= pickable_.size() || pickable_[m] == 0)
            continue;
        const wem::Mesh& mesh = mdl.meshes[m];
        std::vector<u32> caught;
        for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
            for (const wem::geom::Influence& influence : mesh.skin.forVertex(v)) {
                if (influence.bone == bone && influence.weight > threshold) {
                    caught.push_back(v);
                    break;
                }
            }
        }
        if (caught.empty())
            continue;
        picks.Of(m).SetAll(caught);
        if (picks.primaryMesh == wem::kInvalidIndex) {
            picks.primaryMesh = m;
            picks.primaryVertex = caught.front();
        }
    }
}

void SkinOverlay::Eyedropper() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || hoverMesh_ == kNone || hoverPoint_ == kNone)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const std::span<const skinning::PointTable> tables = session->AllPoints();
    if (hoverMesh_ >= tables.size() || hoverMesh_ >= mdl.meshes.size())
        return;
    const wem::Mesh& mesh = mdl.meshes[hoverMesh_];
    // The dominant bone of the point: the heaviest over its members, which for
    // a point that agrees is simply the heaviest influence.
    u32 best = wem::kInvalidNode;
    f32 heaviest = 0.0f;
    for (const u32 vertex : tables[hoverMesh_].membersOf(hoverPoint_)) {
        if (vertex >= mesh.skin.vertexCount())
            continue;
        for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
            if (influence.weight > heaviest) {
                heaviest = influence.weight;
                best = influence.bone;
            }
        }
    }
    if (best != wem::kInvalidNode)
        session->SetPrimaryBone(best);
}

void SkinOverlay::SelectProblem(u8 kinds) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SkinSelection& picks = session->SkinPicks();
    picks.Clear();
    for (u32 m = 0; m < frame_.problems.meshes.size(); ++m) {
        const std::vector<u32> vertices = frame_.problems.VerticesOf(m, kinds);
        if (vertices.empty())
            continue;
        picks.Of(m).SetAll(vertices);
        if (picks.primaryMesh == wem::kInvalidIndex) {
            picks.primaryMesh = m;
            picks.primaryVertex = vertices.front();
        }
    }
}

// ---- The view commands ---------------------------------------------------------

void SkinOverlay::HideSelected() {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::SkinSelection& picks = session->SkinPicks();
    for (u32 m = 0; m < picks.meshes.size(); ++m) {
        if (picks.Of(m).Empty())
            continue;
        for (const u32 g : GeosetsOf(state, m))
            state.hiddenGeosets.push_back(static_cast<i32>(g));
    }
    std::sort(state.hiddenGeosets.begin(), state.hiddenGeosets.end());
    state.hiddenGeosets.erase(std::unique(state.hiddenGeosets.begin(), state.hiddenGeosets.end()),
                              state.hiddenGeosets.end());
}

void SkinOverlay::IsolateSelected() {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinPicks().Empty())
        return;
    const edit::SkinSelection& picks = session->SkinPicks();
    std::vector<i32> hidden;
    for (u32 m = 0; m < state.geosetsOfMesh.size(); ++m) {
        if (!picks.Of(m).Empty())
            continue;
        for (const u32 g : state.geosetsOfMesh[m])
            hidden.push_back(static_cast<i32>(g));
    }
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    state.hiddenGeosets = std::move(hidden);
}

void SkinOverlay::ShowAll() {
    ctx_.app.Documents().ActiveState().hiddenGeosets.clear();
}

void SkinOverlay::FrameSelection() {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor)
        return;
    const edit::SkinSelection& picks = session->SkinPicks();
    constexpr f32 kBig = std::numeric_limits<f32>::max();
    Vector3f lo{kBig, kBig, kBig};
    Vector3f hi = -lo;
    bool any = false;
    // The POSED positions, which is where the points are drawn (§3.5).
    const auto add = [&](const Vector3f& p) {
        const Vector3f at = ::whiteout::transform_point(p, toRender_);
        lo = Vector3f{std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
        hi = Vector3f{std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
        any = true;
    };
    for (u32 m = 0; m < cast_.MeshCount(); ++m) {
        if (!cast_.Ready(m))
            continue;
        const std::vector<u32>& selected = picks.Of(m).Items();
        if (picks.Empty()) {
            for (const Vector3f& p : cast_.Of(m).posed)
                add(p);
        } else {
            for (const u32 vertex : selected)
                if (vertex < cast_.Of(m).posed.size())
                    add(cast_.Of(m).posed[vertex]);
        }
    }
    if (!any)
        return;
    // The free camera is what moves: a model camera preset puts it in direct
    // mode, where a target does nothing.
    app.Playback().ActivateCameraPreset(std::nullopt);
    renderer::Camera& camera = app.Service().Scene().Camera();
    const Vector3f centre{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    const f32 radius = std::max(0.5f * (hi - lo).length(), 1.0f);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 aspect = vp->Size.y > 1.0f ? vp->Size.x / vp->Size.y : 1.0f;
    const f32 halfDiagonal = std::tan(camera.GetFovDiagonal() * 0.5f);
    const f32 halfVertical = halfDiagonal / std::sqrt(1.0f + aspect * aspect);
    const f32 halfNarrow = std::min(halfVertical, halfVertical * aspect);
    const f32 sinHalf = halfNarrow / std::sqrt(1.0f + halfNarrow * halfNarrow);
    camera.SetTarget(centre);
    camera.SetDistance(radius / std::max(sinHalf, 0.05f));
}

} // namespace whiteout::flakes

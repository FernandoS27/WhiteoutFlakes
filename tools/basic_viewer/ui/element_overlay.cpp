#include "ui/element_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/mesh_pick.h"
#include "edit/select_combine.h"
#include "edit/skin_print.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <whiteout/models/wem/geometry/modelling.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <limits>
#include <memory>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace core = renderer::core;
namespace wem = ::whiteout::models::wem;

// The Nodes marquee's colours, so a drag reads the same in every workspace.
constexpr ImU32 kMarquee = IM_COL32(255, 160, 40, 230);
constexpr ImU32 kMarqueeFill = IM_COL32(255, 160, 40, 36);
/// An unmodelled mesh with fewer faces is prepared on the spot: the task's
/// own cost is more than the prepare's.
constexpr u32 kPrepareOnTaskFaces = 2000;

bool AtLevel(const DocumentState& state, const edit::EditSession* session) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh && session &&
           session->Level() != edit::MeshLevel::Mesh;
}

const std::vector<u32>& GeosetsOf(const DocumentState& state, u32 mesh) {
    static const std::vector<u32> kNone;
    return mesh < state.geosetsOfMesh.size() ? state.geosetsOfMesh[mesh] : kNone;
}

bool Hidden(const DocumentState& state, u32 geoset) {
    return std::binary_search(state.hiddenGeosets.begin(), state.hiddenGeosets.end(),
                              static_cast<i32>(geoset));
}

core::MeshElementKind KindOf(edit::MeshLevel level) {
    return level == edit::MeshLevel::Vertex    ? core::MeshElementKind::Vertex
           : level == edit::MeshLevel::Polygon ? core::MeshElementKind::Face
                                               : core::MeshElementKind::Edge;
}

/// The drawn ids of @p map whose prepared element is in @p selected (sorted).
std::vector<u32> DrawnIds(const edit::DrawnMap& map, edit::MeshLevel level, const std::vector<u32>& selected) {
    const std::vector<u32>& of = level == edit::MeshLevel::Vertex    ? map.vertexOf
                                 : level == edit::MeshLevel::Polygon ? map.faceOf
                                                                     : map.edgeOf;
    std::vector<u32> ids;
    if (selected.empty())
        return ids;
    for (u32 i = 0; i < of.size(); ++i)
        if (of[i] != wem::kInvalidIndex && std::binary_search(selected.begin(), selected.end(), of[i]))
            ids.push_back(i);
    return ids;
}

} // namespace

ElementOverlay::ElementOverlay(UiContext& ctx) : ctx_(ctx) {}

edit::ElementViews& ElementOverlay::Views(edit::EditSession& session) {
    edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    return views ? *views : session.ElementCache().Set(new edit::ElementViews());
}

void ElementOverlay::StandDown() {
    // A drag cut short by a workspace or tab change: the session settles the
    // gesture, and the gizmo lets go of its grab.
    if (moving_)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    moving_ = false;
    gizmoDrag_ = false;
    drag_ = {};
    clickMode_ = ClickMode::None;
    clickElement_ = ~0u;
    previewPress_ = false;
    if (publishedActor_ != 0) {
        renderer::RenderService& service = ctx_.app.Service();
        service.ClearMeshElementFlags(publishedActor_,
                                      core::kMeshElementSelected | core::kMeshElementHovered);
        service.SetGeosetElementDisplay(publishedActor_, {});
        service.SetMeshHover(publishedActor_, -1, core::MeshElementKind::Vertex, {});
        publishedActor_ = 0;
    }
    flags_ = {};
    facesFor_ = ~0u;
    hovered_ = {};
    pressing_ = dragging_ = false;
    lasso_.clear();
    wantsMouse_ = false;
    preparing_ = false;
}

void ElementOverlay::Build() {
    // The Mesh wheel's claim on this frame, taken whether or not a level is up
    // so a request never outlives the frame that made it.
    const bool wheelBlocked = blockFrame_;
    blockFrame_ = false;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    if (!AtLevel(state, session) || !actor) {
        StandDown();
        return;
    }
    // The map for the actor on screen, made on entering a level (§4.2).
    app.Edit().EnsureGeosetElements();

    offered_ = OfferedAt(*session);
    // H, the Geosets checkboxes, Show ▸ Hidden Meshes: a change to the offered
    // meshes applies an open gesture, so no call site has to (§5.4).
    if (session->HasLive() && !moving_ && !offeredBefore_.empty() && offeredBefore_ != offered_)
        session->Settle();
    offeredBefore_ = offered_;
    UpdateViews(*session, offered_);
    UpdateDrawn(*session);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    if (shotLoop_)
        MakeShotLoop(*session);
    if (!shotLoop_ && shotMove_.stage != 0)
        RunShotMove(*session);
    if (!shotLoop_ && shotChamfer_) {
        // The loop's own edges, chamfered and left mid-amount.
        shotChamfer_ = false;
        Chamfer();
        SetAmount(shotAmount_);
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
    const edit::LiveGesture* live = session->Live();
    bool taken = false;
    if (live && live->tool != edit::LiveTool::Move && !moving_) {
        RunPreview(dl, *session, blocked);
        taken = true;
    } else if (clickMode_ != ClickMode::None) {
        RunClickMode(dl, *session, blocked);
        taken = true;
    } else {
        taken = RunTransform(dl, *session, blocked || pressing_);
    }
    Interact(*session, blocked || (taken && !pressing_));
    wantsMouse_ = wantsMouse_ || taken;
    if (moving_ && livePending_)
        livePending_ = !LiveWrite(*session);
    Publish(*session);
}

std::vector<u8> ElementOverlay::OfferedAt(edit::EditSession& session) const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(model.meshes.size());
    // What the Mesh level would let you pick (EDIT_MODE_MESH §3.4) and, when
    // meshes are selected there, only those (§4.2).
    const bool ghosts = session.MeshView().hiddenMeshes;
    const edit::MeshSelection& meshes = session.MeshPicks();
    std::vector<u8> offered(meshCount, 0);
    for (u32 m = 0; m < meshCount; ++m) {
        bool viewHidden = false;
        for (const u32 g : GeosetsOf(state, m))
            viewHidden = viewHidden || Hidden(state, g);
        const bool pickable =
            edit::WhyMeshAbsent(model, m, session.Profile(), viewHidden, ghosts) == edit::MeshAbsence::None;
        offered[m] = pickable && (meshes.Empty() || meshes.Contains(m)) ? 1 : 0;
    }
    return offered;
}

edit::ElementScope ElementOverlay::MeshLevelScope(edit::EditSession& session) {
    // The Mesh level's Topology section plans on the same views a level
    // would, prepared on the spot: it is a command, not a frame.
    offered_ = OfferedAt(session);
    const bool now = prepareNow_;
    prepareNow_ = true;
    UpdateViews(session, offered_);
    prepareNow_ = now;
    return {session, Views(session), offered_};
}

void ElementOverlay::UpdateViews(edit::EditSession& session, const std::vector<u8>& offered) {
    edit::ElementViews& views = Views(session);
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(model.meshes.size());
    // A merge or its undo renumbered the meshes: every view is of a mesh that
    // may have moved, and so is every selection (§4.3).
    if (views.meshNumbering != session.MeshNumbering()) {
        views = edit::ElementViews{};
        views.meshNumbering = session.MeshNumbering();
        session.ElementPicksToChange() = edit::ElementSelections{};
        ++mapsSerial_;
    }
    views.views.resize(meshCount);
    views.pending.resize(meshCount);
    views.preparing.resize(meshCount, 0);
    views.wanted.resize(meshCount);
    // The skin prints, which the weld reads, once per generation.
    if (printGeneration_ != session.Generation() || prints_.size() != meshCount) {
        const u64 skeleton = edit::SkeletonPrint(model.nodes);
        prints_.resize(meshCount);
        for (u32 m = 0; m < meshCount; ++m)
            prints_[m] = edit::SkinPrint(model.meshes[m], skeleton, session.TopologyNumbering(m));
        printGeneration_ = session.Generation();
    }
    preparing_ = false;
    // A view made again keeps its mesh's selection only where §4.3 says so.
    const auto stampedAt = [&](u32 m, const edit::ViewKey& key) {
        return session.SelectionStamp(m) == std::pair<u32, u32>{key.topology, key.positions};
    };
    const auto made = [&](u32 m, const edit::PreparedMesh* had, const edit::ViewKey& key, bool modelled) {
        if (!had || !edit::SelectionSurvives(had->key, key, modelled, stampedAt(m, key)))
            session.ElementPicksToChange().Of(m).Clear();
        ++mapsSerial_;
    };
    u32 prepared = 0;
    const auto started = std::chrono::steady_clock::now();
    for (u32 m = 0; m < meshCount; ++m) {
        if (!offered[m])
            continue;
        const edit::ViewKey key{session.MeshNumbering(), session.TopologyNumbering(m),
                                session.PositionNumbering(m), prints_[m]};
        views.wanted[m] = key;
        std::unique_ptr<edit::PreparedMesh>& have = views.views[m];
        if (have && have->key == key)
            continue;
        wem::Mesh& document = model.meshes[m];
        // A live drag moved only positions: the cast is refit and the point
        // table kept, since the drag's points were fixed at its start (§4.2).
        if (have && !have->copy && session.HasLive() && wem::geom::IsModelled(document) &&
            have->key.meshNumbering == key.meshNumbering && have->key.topology == key.topology &&
            have->key.skinPrint == key.skinPrint) {
            edit::RefitElementCast(have->cast, document);
            have->key = key;
            continue;
        }
        if (wem::geom::IsModelled(document)) {
            // Its own view, at once: nothing is prepared.
            std::unique_ptr<edit::PreparedMesh> had = std::move(have);
            have = std::make_unique<edit::PreparedMesh>(edit::ModelledView(document, key));
            made(m, had.get(), key, true);
            continue;
        }
        // Unmodelled: the view's numbering is the weld's, so a selection in it
        // survives only an unmoved key (§4.3).
        if (views.preparing[m] && views.pending[m] == key) {
            preparing_ = true;
            continue;
        }
        if (document.faceSet().faceCount() < kPrepareOnTaskFaces || prepareNow_) {
            std::unique_ptr<edit::PreparedMesh> had = std::move(have);
            have = std::make_unique<edit::PreparedMesh>(edit::PrepareView(document, key));
            made(m, had.get(), key, false);
            ++prepared;
            continue;
        }
        views.preparing[m] = 1;
        views.pending[m] = key;
        preparing_ = true;
        auto input = std::make_shared<wem::Mesh>(document);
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
            [this, input, result, owner, m, key](const io::TaskOutcome& outcome) {
                edit::EditSession* s = ctx_.app.Edit().Session();
                if (!s || s->Serial() != owner)
                    return;
                edit::ElementViews* v = s->ElementCache().Get<edit::ElementViews>();
                if (!v || m >= v->preparing.size() || !(v->pending[m] == key))
                    return;
                v->preparing[m] = 0;
                // Made for a key that has moved since: dropped, and the next
                // frame asks again.
                if (!outcome.ok || !(v->wanted[m] == key))
                    return;
                std::unique_ptr<edit::PreparedMesh> had = std::move(v->views[m]);
                v->views[m] = std::make_unique<edit::PreparedMesh>(std::move(*result));
                const bool stamped = s->SelectionStamp(m) == std::pair<u32, u32>{key.topology, key.positions};
                if (!had || !edit::SelectionSurvives(had->key, key, false, stamped))
                    s->ElementPicksToChange().Of(m).Clear();
                ++mapsSerial_;
            },
            /*cancellable=*/false, /*modal=*/false);
    }
    if (prepared > 0)
        std::printf("[viewer] Mesh: %u view(s) prepared on the frame in %.1f ms\n", prepared,
                    static_cast<double>(std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                                            std::chrono::steady_clock::now() - started)
                                            .count()));
}

void ElementOverlay::UpdateDrawn(edit::EditSession& session) {
    edit::ElementViews& views = Views(session);
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(views.views.size());
    views.drawn.resize(meshCount);
    views.drawnKeys.resize(meshCount);
    // The maps are keyed on the actor's build, not on positions: a live write
    // moves only the positions counter, so a drag never waits on its own
    // writes (§6.1). A view the actor was not built from gets no map, and so
    // nothing is published or live-written through it, until its rebuild lands.
    const auto mapKey = [](edit::ViewKey key) {
        key.positions = 0;
        return key;
    };
    const auto built = [&](u32 m, const edit::ViewKey& key) {
        return state.geosetElementsMeshNumbering == key.meshNumbering && m < state.geosetElementsTopology.size() &&
               state.geosetElementsTopology[m] == key.topology;
    };
    bool moved = views.drawnGeneration != state.geosetElementsSerial;
    for (u32 m = 0; m < meshCount && !moved; ++m) {
        const edit::PreparedMesh* view = views.views[m].get();
        const bool wantsMap = view && offered_[m] && built(m, view->key);
        moved = wantsMap != !views.drawn[m].empty() || (view && !(views.drawnKeys[m] == mapKey(view->key)));
    }
    if (!moved)
        return;
    for (u32 m = 0; m < meshCount; ++m) {
        views.drawn[m].clear();
        const edit::PreparedMesh* view = views.views[m].get();
        if (!view)
            continue;
        views.drawnKeys[m] = mapKey(view->key);
        if (!offered_[m] || !built(m, view->key))
            continue;
        const wem::Mesh& viewMesh = view->View(model, m);
        for (const u32 g : GeosetsOf(state, m))
            if (g < state.geosetElements.size())
                views.drawn[m].push_back(edit::MapDrawn(g, state.geosetElements[g], *view, viewMesh));
    }
    views.drawnGeneration = state.geosetElementsSerial;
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
            targets.push_back({m, &view->points, &view->cast});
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
    view.through = session->ElementToolState().through;
    return view;
}

void ElementOverlay::Interact(edit::EditSession& session, bool blocked) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const edit::MeshLevel level = session.Level();
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];

    // The cast, again only when the pointer or the selection moved.
    if (!blocked && ImGui::IsMousePosValid() && !dragging_) {
        if (mouse.x != castAt_.x || mouse.y != castAt_.y || session.SelectionSerial() != castSerial_) {
            const edit::PickView pick = PickViewAt(mouse);
            hovered_ = level == edit::MeshLevel::Vertex   ? edit::PickVertex(targets, pick)
                       : level == edit::MeshLevel::Edge   ? edit::PickEdge(targets, pick, false)
                       : level == edit::MeshLevel::Border ? edit::PickEdge(targets, pick, true)
                                                          : edit::PickPolygon(targets, pick);
            castAt_ = mouse;
            castSerial_ = session.SelectionSerial();
        }
    } else if (!pressing_) {
        hovered_ = {};
        castAt_ = ImVec2(-1.0f, -1.0f);
    }
    wantsMouse_ = !blocked || pressing_;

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
        combine(edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::DoubleClick), hovered_.mesh,
                elementsOf(hovered_, true), true);
        pressing_ = false;
        return;
    }
    if (!pressing_ && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pressing_ = true;
        dragging_ = false;
        pressAt_ = mouse;
        lasso_.assign(1, mouse);
    }
    if (!pressing_)
        return;

    const bool lasso = session.ElementToolState().lasso;
    const f32 dx = mouse.x - pressAt_.x;
    const f32 dy = mouse.y - pressAt_.y;
    if (!dragging_ && std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
        dragging_ = true;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
    const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
    if (dragging_) {
        if (lasso) {
            const ImVec2& last = lasso_.back();
            if (std::hypot(mouse.x - last.x, mouse.y - last.y) > 2.0f)
                lasso_.push_back(mouse);
            dl->AddPolyline(lasso_.data(), static_cast<int>(lasso_.size()), kMarquee, ImDrawFlags_Closed, 1.4f);
        } else {
            dl->AddRectFilled(lo, hi, kMarqueeFill);
            dl->AddRect(lo, hi, kMarquee, 0.0f, 0, 1.4f);
        }
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;

    pressing_ = false;
    if (dragging_) {
        dragging_ = false;
        // Pixels to NDC, y up.
        const auto ndc = [&](ImVec2 p) {
            return Vector2f{((p.x - camera_.origin.x) / camera_.size.x) * 2.0f - 1.0f,
                            1.0f - ((p.y - camera_.origin.y) / camera_.size.y) * 2.0f};
        };
        std::vector<Vector2f> polygon;
        if (lasso) {
            for (const ImVec2& p : lasso_)
                polygon.push_back(ndc(p));
        } else {
            polygon = {ndc(lo), ndc(ImVec2(hi.x, lo.y)), ndc(hi), ndc(ImVec2(lo.x, hi.y))};
        }
        lasso_.clear();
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
    // A click: the element under the pointer, or empty space.
    combine(edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click), hovered_.mesh,
            hovered_.Hit() ? elementsOf(hovered_, false) : std::vector<u32>{}, true);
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
        flags_ = {};
        facesFor_ = ~0u;
    }
    publishedActor_ = handle;
    if (!handle)
        return;
    const edit::MeshLevel level = session.Level();
    const edit::ElementViews& views = Views(session);

    // The cage of every offered geoset, its dots at the Vertex level, and
    // x-ray under Select Through (§6.2). Cheap to repeat.
    std::vector<core::GeosetElementDisplay> display;
    for (u32 m = 0; m < views.drawn.size(); ++m)
        for (const edit::DrawnMap& map : views.drawn[m])
            display.push_back({.geosetId = static_cast<i32>(map.geoset),
                               .cage = true,
                               .dots = level == edit::MeshLevel::Vertex ||
                                       clickMode_ == ClickMode::EditTriangulation,
                               // Turn picks a diagonal, so it has to see them (§3.4).
                               .diagonals = clickMode_ == ClickMode::Turn,
                               .xray = session.ElementToolState().through});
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
    // has taken it.
    if (flags_.Needs(session.SelectionSerial(), mapsSerial_, level)) {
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

    // The hover, in the one geoset that draws it first; a face is named by its
    // face id, which is the prepared face.
    i32 hoverGeoset = -1;
    std::vector<u32> hoverIds;
    if (clickMode_ == ClickMode::LoopCut) {
        // The ring the cut would cross, every edge of it at once (§3.14).
        if (!ringed_.empty() && hovered_.Hit() && hovered_.mesh < views.drawn.size()) {
            for (const edit::DrawnMap& map : views.drawn[hovered_.mesh]) {
                hoverIds = DrawnIds(map, edit::MeshLevel::Edge, ringed_);
                if (!hoverIds.empty()) {
                    hoverGeoset = static_cast<i32>(map.geoset);
                    break;
                }
            }
        }
        service.SetMeshHover(handle, hoverGeoset, core::MeshElementKind::Edge, hoverIds);
        return;
    }
    if (clickMode_ == ClickMode::Turn) {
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
    if (hovered_.Hit() && hovered_.mesh < views.drawn.size()) {
        const edit::PreparedMesh* view = views.Of(hovered_.mesh);
        std::vector<u32> elements;
        if (view)
            elements = edit::ElementsOfPick(level, hovered_.element,
                                            view->View(session.Document().models[session.ModelIndex()], hovered_.mesh),
                                            view->points);
        for (const edit::DrawnMap& map : views.drawn[hovered_.mesh]) {
            if (level == edit::MeshLevel::Polygon) {
                if (std::find(map.faceOf.begin(), map.faceOf.end(), hovered_.element) == map.faceOf.end())
                    continue;
                hoverIds = {hovered_.element};
            } else {
                hoverIds = DrawnIds(map, level, elements);
            }
            if (!hoverIds.empty()) {
                hoverGeoset = static_cast<i32>(map.geoset);
                break;
            }
        }
    }
    service.SetMeshHover(handle, hoverGeoset, KindOf(level), hoverIds);
}

void ElementOverlay::Run(edit::ElementCommand command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Level() == edit::MeshLevel::Mesh)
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

void ElementOverlay::Convert(edit::MeshLevel to, bool enclosed) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Level() == edit::MeshLevel::Mesh || to == edit::MeshLevel::Mesh)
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
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor || session->Level() == edit::MeshLevel::Mesh)
        return false;
    const edit::MeshLevel level = session->Level();
    const edit::ElementViews& views = Views(*session);
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = -lo;
    bool any = false;
    const auto take = [&](const Vector3f& p) {
        const Vector3f r = ::whiteout::transform_point(p, toRender);
        lo = Vector3f{std::min(lo.x, r.x), std::min(lo.y, r.y), std::min(lo.z, r.z)};
        hi = Vector3f{std::max(hi.x, r.x), std::max(hi.y, r.y), std::max(hi.z, r.z)};
        any = true;
    };
    for (u32 m = 0; m < views.views.size(); ++m) {
        const edit::PreparedMesh* view = views.views[m].get();
        const edit::ElementSelection* picks = session->ElementPicks().Find(m);
        if (!view || !picks)
            continue;
        const edit::ElementCast& c = view->cast;
        for (const u32 e : picks->At(level).Items()) {
            if (level == edit::MeshLevel::Vertex) {
                if (e < c.positions.size())
                    take(c.positions[e]);
            } else if (level == edit::MeshLevel::Polygon) {
                for (usize t = 0; t < c.triangleFace.size(); ++t)
                    if (c.triangleFace[t] == e)
                        for (u32 k = 0; k < 3; ++k)
                            take(c.positions[c.triangleVertex[t * 3 + k]]);
            } else if (e * 2 + 1 < c.edgeVertex.size()) {
                for (u32 k = 0; k < 2; ++k)
                    if (c.edgeVertex[e * 2 + k] < c.positions.size())
                        take(c.positions[c.edgeVertex[e * 2 + k]]);
            }
        }
    }
    (void)model;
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
    return {session, Views(session), offered_};
}

bool ElementOverlay::Show(const edit::ToolRefusal& refusal) {
    refusal_ = edit::RefusalKey(refusal);
    if (refusal_)
        std::printf("[viewer] Mesh: %s\n", i18n::tr(refusal_));
    return refusal.Refused();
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
    edit::SelectionFrame frame = moving_ ? dragFrame_ : edit::FrameOfSelection(Scope(session), level, local);
    if (!frame.any)
        return false;
    if (moving_) {
        frame.origin = ::whiteout::transform_point(frame.origin, dragDelta_);
        for (Vector3f& axis : frame.axis)
            axis = ::whiteout::transform_normal(axis, dragDelta_);
    }
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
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
    options.inputEnabled = !blocked || moving_;
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, g, options);

    if (result.began && !moving_) {
        // Shift held as the drag begins extrudes instead of moving, Maya's rule
        // (EDIT_MODE_MODELLING_DESIGN.md §5.2). The gizmo's own drag is dropped
        // so the selection is not also moved, and the SAME drag goes on to give
        // the new faces their amount: `RunPreview` takes it from this press's
        // origin next frame, and Enter, a click or Esc ends it like any other
        // preview. At the Border level it is the border that extrudes, as the
        // button's own two meanings are.
        if (ImGui::GetIO().KeyShift && opts.tool == edit::TransformTool::Move &&
            (level == edit::MeshLevel::Polygon || level == edit::MeshLevel::Border)) {
            tools::ResetGizmo(tools::GizmoOwner::Elements);
            Extrude();
            // Only once one opened: a refused extrude leaves the press alone.
            previewPress_ = session.HasLive();
            return true;
        }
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
        if (Show(edit::BeginMove(Scope(session), level, drag_, primaryMesh, primaryVertex))) {
            tools::ResetGizmo(tools::GizmoOwner::Elements);
            return true;
        }
        moving_ = true;
        gizmoDrag_ = true;
        dragFrame_ = frame;
        dragDelta_ = Matrix44f::identity();
        docToRender_ = toRender;
        renderToDoc_ = Matrix44f::inverse(toRender);
    }
    if (moving_ && (result.changed || result.began)) {
        // The drag is a world delta in render space: back into the document's.
        Matrix44f delta = docToRender_ * result.delta * renderToDoc_;
        std::optional<Vector3f> snapTo;
        if (tools.snapVertex && opts.tool == edit::TransformTool::Move) {
            // The points being moved are not their own target.
            std::vector<std::vector<u32>> moving(offered_.size());
            for (const edit::MoveDrag::Part& part : drag_.parts)
                if (part.mesh < moving.size())
                    moving[part.mesh] = part.vertices;
            for (std::vector<u32>& list : moving)
                std::sort(list.begin(), list.end());
            Vector3f at{0, 0, 0};
            const std::vector<edit::PickTarget> targets = Targets(session);
            if (edit::PickSnapPoint(targets, PickViewAt(ImGui::GetIO().MousePos), moving, at).Hit()) {
                snapTo = at;
                delta = Matrix44f::translation(at - drag_.primaryBase);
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
        const bool weld = tools.snapVertex && tools.weldOnSnap && drag_.snapped;
        refusal_ = nullptr;
        Show(edit::EndMove(Scope(session), drag_, weld));
        moving_ = false;
        gizmoDrag_ = false;
    }
    return result.hovered || result.dragging || moving_;
}

bool ElementOverlay::LiveWrite(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const model::Actor* actor = app.Playback().FocusActor();
    const DocumentState& state = app.Documents().ActiveState();
    if (!actor)
        return false;
    bool landed = true;
    const edit::ElementViews& views = Views(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const edit::MoveDrag::Part& part : drag_.parts) {
        // Only through a map of the actor on screen: until a first edit's
        // rebuild lands, there is none, and nothing is written (§6.1).
        if (part.mesh >= views.drawn.size() || views.drawn[part.mesh].empty()) {
            landed = false;
            continue;
        }
        for (const edit::DrawnMap& map : views.drawn[part.mesh]) {
            if (map.geoset >= state.geosetElements.size())
                continue;
            const edit::LiveSpans spans = edit::FillLiveSpans(model.meshes[part.mesh], state.geosetElements[map.geoset]);
            landed = app.Service().SetGeosetGeometry(actor->handle, static_cast<i32>(map.geoset), spans.positions,
                                                     spans.normals, spans.tangents, spans.uvs, spans.uvs1) &&
                     landed;
        }
    }
    return landed;
}

void ElementOverlay::RunClickMode(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    const edit::MeshLevel level = session.Level();
    const ImVec2 at = ImGui::GetIO().MousePos;
    if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        clickMode_ = ClickMode::None;
        clickElement_ = ~0u;
        return;
    }
    if (clickMode_ == ClickMode::Turn) {
        // One click on a diagonal turns it (§3.4).
        const std::vector<edit::PickTarget> targets = Targets(session);
        hovered_ = blocked ? edit::ElementPick{} : edit::PickDiagonal(targets, PickViewAt(at));
        dl->AddText(ImVec2(at.x + 16.0f, at.y + 16.0f), kMarquee, i18n::tr("edit.mesh.tool.hint.turn"));
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
            refusal_ = nullptr;
            Show(edit::RunTurn(Scope(session), hovered_.mesh, hovered_.element));
        }
        return;
    }
    if (clickMode_ == ClickMode::EditTriangulation) {
        // Two corners of one polygon (§3.4).
        const std::vector<edit::PickTarget> targets = Targets(session);
        hovered_ = blocked ? edit::ElementPick{} : edit::PickVertex(targets, PickViewAt(at));
        dl->AddText(ImVec2(at.x + 16.0f, at.y + 16.0f), kMarquee,
                    i18n::tr("edit.mesh.tool.hint.edit_triangulation"));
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
        dl->AddText(ImVec2(at.x + 16.0f, at.y + 16.0f), kMarquee,
                    i18n::tr("edit.mesh.tool.hint.insert_vertex"));
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
            refusal_ = nullptr;
            Show(edit::RunInsertVertex(Scope(session), hovered_.mesh, hovered_.element,
                                       EdgeParameterAt(session, hovered_, at)));
        }
        return;
    }
    if (clickMode_ == ClickMode::LoopCut) {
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
        dl->AddText(ImVec2(at.x + 16.0f, at.y + 16.0f), kMarquee,
                    i18n::tr("edit.mesh.tool.hint.loop_cut"));
        if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered_.Hit()) {
            refusal_ = nullptr;
            Show(edit::BeginLoopCut(Scope(session), hovered_.mesh, hovered_.element));
            clickMode_ = ClickMode::None;
            ringed_.clear();
        }
        return;
    }
    if (clickMode_ == ClickMode::Cut) {
        RunCutMode(dl, session, blocked);
        return;
    }
    if (level != edit::MeshLevel::Vertex && level != edit::MeshLevel::Border) {
        clickMode_ = ClickMode::None;
        return;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Esc, or a right click, ends it (§5.4).
    if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        clickMode_ = ClickMode::None;
        clickElement_ = ~0u;
        return;
    }
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::PickView pick = PickViewAt(mouse);
    hovered_ = blocked ? edit::ElementPick{}
                       : level == edit::MeshLevel::Vertex ? edit::PickVertex(targets, pick)
                                                          : edit::PickEdge(targets, pick, true);
    // The rubber band from the first click to the pointer.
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
                dl->AddLine(px, mouse, kMarquee, 1.6f);
        }
    }
    const char* hint = level == edit::MeshLevel::Vertex ? "edit.mesh.tool.hint.target_weld"
                                                        : "edit.mesh.tool.hint.target_weld_edge";
    dl->AddText(ImVec2(mouse.x + 16.0f, mouse.y + 16.0f), kMarquee, i18n::tr(hint));
    if (blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || !hovered_.Hit())
        return;
    if (clickElement_ == ~0u) {
        clickMesh_ = hovered_.mesh;
        clickElement_ = hovered_.element;
        refusal_ = nullptr;
        return;
    }
    // Weld is within one mesh: a crack between two is closed by merging them
    // first (§5.3).
    if (hovered_.mesh != clickMesh_)
        Show({.model = wem::geom::ModelRefusal::DifferentMeshes});
    else
        Show(edit::RunTargetWeld(Scope(session), level, clickMesh_, clickElement_, hovered_.element));
    clickElement_ = ~0u;
}

void ElementOverlay::RunPreview(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    (void)session;
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    dl->AddText(ImVec2(mouse.x + 16.0f, mouse.y + 16.0f), kMarquee, i18n::tr("edit.mesh.hint.preview"));
    if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        CancelGesture();
        return;
    }
    // A click without a drag applies the preview and is consumed: it selects
    // nothing, since Apply renumbers what its hit was taken against.
    if (!blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        previewPress_ = true;
    // A drag sets the amount instead, upwards for more, a pixel at a time at
    // the selection's own depth (§5.4 step 2). Only a tool with an amount has
    // one to set.
    const edit::LiveGesture* open = session.Live();
    const bool hasAmount = open && open->tool != edit::LiveTool::Move && open->tool != edit::LiveTool::ToQuads;
    if (hasAmount && previewPress_ &&
        ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::kMarqueeThreshold)) {
        if (!amountDragging_) {
            amountDragging_ = true;
            amountAtPress_ = open->amount;
        }
        const f32 by = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, ui::kMarqueeThreshold).y;
        SetAmount(amountAtPress_ - by * WorldPerPixel(session));
    }
    if (previewPress_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        previewPress_ = false;
        amountDragging_ = false;
        if (io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < ui::kMarqueeThreshold * ui::kMarqueeThreshold)
            ApplyGesture();
    }
}

void ElementOverlay::ArmTargetWeld() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    session->Settle();
    clickMode_ = clickMode_ == ClickMode::TargetWeld ? ClickMode::None : ClickMode::TargetWeld;
    clickElement_ = ~0u;
    refusal_ = nullptr;
}

void ElementOverlay::ArmTurn() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Settle();
    clickMode_ = clickMode_ == ClickMode::Turn ? ClickMode::None : ClickMode::Turn;
    clickElement_ = ~0u;
    refusal_ = nullptr;
}

f32 ElementOverlay::EdgeParameterAt(edit::EditSession& session, const edit::ElementPick& pick, ImVec2 at) {
    const edit::PreparedMesh* view = pick.Hit() ? Views(session).Of(pick.mesh) : nullptr;
    if (!view || pick.element * 2 + 1 >= view->cast.edgeVertex.size()) {
        return 0.5f;
    }
    const Vector3f first = view->cast.positions[view->cast.edgeVertex[pick.element * 2]];
    const Vector3f second = view->cast.positions[view->cast.edgeVertex[pick.element * 2 + 1]];
    ImVec2 a;
    ImVec2 b;
    if (!tools::WorldToScreen(camera_, first, &a) || !tools::WorldToScreen(camera_, second, &b)) {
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
    return std::clamp(((at.x - a.x) * dx + (at.y - a.y) * dy) / length, 0.0f, 1.0f);
}

void ElementOverlay::RunCutMode(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    const ImVec2 at = ImGui::GetIO().MousePos;
    dl->AddText(ImVec2(at.x + 16.0f, at.y + 16.0f), kMarquee,
                i18n::tr(cutting_ ? "edit.mesh.tool.hint.cut_open" : "edit.mesh.tool.hint.cut"));
    // A click takes a vertex first, then an edge: the pick's own order (§3.14).
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::PickView pick = PickViewAt(at);
    edit::ElementPick vertex = blocked ? edit::ElementPick{} : edit::PickVertex(targets, pick);
    edit::ElementPick edge = blocked || vertex.Hit() ? edit::ElementPick{} : edit::PickEdge(targets, pick, false);
    hovered_ = vertex.Hit() ? vertex : edge;
    if (blocked) {
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
        // What the chain committed stands as one entry; a trailing click that
        // reached no edge or vertex was never cut, and the hint says so.
        ApplyGesture();
        cutting_ = false;
        cutFrom_ = {};
        cutMesh_ = wem::kInvalidIndex;
        clickMode_ = ClickMode::None;
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (cutting_) {
            ApplyGesture();
        }
        cutting_ = false;
        cutFrom_ = {};
        cutMesh_ = wem::kInvalidIndex;
        clickMode_ = ClickMode::None;
        return;
    }
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || !hovered_.Hit()) {
        return;
    }
    wem::geom::CutPoint point;
    if (vertex.Hit()) {
        // The pick names a point of the view; the cut wants one of its members,
        // and the first is the one the fan walks from.
        const edit::PreparedMesh* view = Views(session).Of(vertex.mesh);
        const std::span<const u32> members = view ? view->points.membersOf(vertex.element) : std::span<const u32>{};
        point.vertex = members.empty() ? vertex.element : members.front();
    } else {
        point.edge = edge.element;
        point.t = EdgeParameterAt(session, edge, at);
    }
    refusal_ = nullptr;
    if (!cutting_) {
        const edit::ToolRefusal opened = edit::BeginCut(Scope(session), hovered_.mesh);
        if (opened.Refused()) {
            Show(opened);
            return;
        }
        cutting_ = true;
        cutMesh_ = hovered_.mesh;
        cutFrom_ = point;
        return;
    }
    if (hovered_.mesh != cutMesh_) {
        Show({.model = wem::geom::ModelRefusal::DifferentMeshes});
        return;
    }
    // The plane through the eye and the two clicks: in an orthographic view,
    // the one holding the view direction (§3.14).
    const Vector3f plane = camera_.forward;
    Show(edit::RunCutSegment(Scope(session), cutMesh_, cutFrom_, point, plane));
    cutFrom_ = point;
    cutFrom_.edge = wem::kInvalidIndex; // the split renumbered it: the vertex stands
    UpdateViews(session, offered_);
}

void ElementOverlay::ArmInsertVertex() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Settle();
    clickMode_ = clickMode_ == ClickMode::InsertVertex ? ClickMode::None : ClickMode::InsertVertex;
    clickElement_ = ~0u;
    refusal_ = nullptr;
}

void ElementOverlay::ArmLoopCut() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Settle();
    clickMode_ = clickMode_ == ClickMode::LoopCut ? ClickMode::None : ClickMode::LoopCut;
    clickElement_ = ~0u;
    refusal_ = nullptr;
}

void ElementOverlay::ArmCut() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Settle();
    clickMode_ = clickMode_ == ClickMode::Cut ? ClickMode::None : ClickMode::Cut;
    clickElement_ = ~0u;
    cutting_ = false;
    cutFrom_ = {};
    refusal_ = nullptr;
}

void ElementOverlay::ArmEditTriangulation() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Settle();
    clickMode_ = clickMode_ == ClickMode::EditTriangulation ? ClickMode::None : ClickMode::EditTriangulation;
    clickElement_ = ~0u;
    refusal_ = nullptr;
}

void ElementOverlay::ToPolygons() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    Show(edit::RunToPolygons(scope, level, edit::DissolveParamsOf(session->ElementToolState())));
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
    Show(edit::RunTriangulate(Scope(*session), session->Level()));
}

edit::JoinCount ElementOverlay::DissolveCounts() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return {};
    const edit::ElementTools& tools = session->ElementToolState();
    u64 params = static_cast<u64>(session->Level());
    for (const u32 mesh : session->MeshPicks().Items())
        params = (params ^ mesh) * 0x100000001B3ull;
    for (const f32 value : {tools.dissolveAngle, tools.dissolveFlagged ? 1.0f : 0.0f}) {
        u32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        params = (params ^ bits) * 0x100000001B3ull;
    }
    if (dissolveSerial_ != session->SelectionSerial() || dissolveGeneration_ != session->Generation() ||
        dissolveParams_ != params) {
        const edit::MeshLevel level = session->Level();
        const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
        dissolveCount_ = edit::CountToPolygons(scope, level, edit::DissolveParamsOf(tools));
        dissolveSerial_ = session->SelectionSerial();
        dissolveGeneration_ = session->Generation();
        dissolveParams_ = params;
    }
    return dissolveCount_;
}

void ElementOverlay::Weld() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunWeld(Scope(*session), session->Level(), session->ElementToolState().weldThreshold));
}

void ElementOverlay::Collapse() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunCollapse(Scope(*session), session->Level()));
}

void ElementOverlay::Remove() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunRemove(Scope(*session), session->Level()));
}

void ElementOverlay::Delete() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunDelete(Scope(*session), session->Level()));
}

void ElementOverlay::Cap() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunCap(Scope(*session), session->Level()));
}

void ElementOverlay::Flip() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunFlip(Scope(*session), session->Level()));
}

void ElementOverlay::Sharpen(bool hard) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunSharpen(Scope(*session), session->Level(), hard));
}

void ElementOverlay::Extrude() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::MeshLevel level = session->Level();
    // The Border level extrudes its border, the Polygon level its faces: one
    // button, the level says which (§5.3).
    Show(level == edit::MeshLevel::Border
             ? edit::BeginExtrudeBorder(Scope(*session), level)
             : edit::BeginExtrude(Scope(*session), level,
                                  edit::ExtrudeTypeOf(session->ElementToolState())));
}

void ElementOverlay::Inset() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::BeginInset(Scope(*session), session->Level(),
                          edit::InsetTypeOf(session->ElementToolState())));
}

void ElementOverlay::Chamfer() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::BeginChamfer(Scope(*session), session->Level()));
}

void ElementOverlay::Detach(edit::DetachTo to) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunDetach(Scope(*session), session->Level(), to));
}

void ElementOverlay::Duplicate() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunDuplicate(Scope(*session), session->Level()));
}

void ElementOverlay::CreatePolygon() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunCreatePolygon(Scope(*session), session->Level()));
}

void ElementOverlay::Bridge() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunBridge(Scope(*session), session->Level()));
}

void ElementOverlay::Primitive(edit::PrimitiveKind kind) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::ElementTools& tools = session->ElementToolState();
    wem::geom::PrimitiveParams params;
    params.size = {tools.primitiveSize, tools.primitiveSize, tools.primitiveSize};
    params.sides = std::max<u32>(3, tools.primitiveSides);
    params.segments = std::max<u32>(1, tools.primitiveSegments);
    // Where the gizmo stands, which is the selection's frame, or the origin.
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    const edit::SelectionFrame frame = edit::FrameOfSelection(scope, level, false);
    Show(edit::RunPrimitive(scope, kind, params, frame.any ? frame.origin : Vector3f{0, 0, 0}));
}

void ElementOverlay::Symmetrize() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::ElementTools& tools = session->ElementToolState();
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    Show(edit::RunSymmetrize(scope, level, tools.symmetryAxis, tools.symmetryFromPositive));
}

void ElementOverlay::MakePlanar() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunMakePlanar(Scope(*session), session->Level(), session->ElementToolState().planarAxis));
}

void ElementOverlay::Connect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::ElementTools& tools = session->ElementToolState();
    wem::geom::ConnectParams params;
    params.segments = std::max<u32>(1, tools.connectSegments);
    Show(edit::RunConnect(Scope(*session), session->Level(), params));
}

void ElementOverlay::Divide() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    Show(edit::RunDivide(Scope(*session), session->Level(),
                         std::max<u32>(2, session->ElementToolState().divideSegments)));
}

void ElementOverlay::Slice() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    refusal_ = nullptr;
    const edit::ElementTools& tools = session->ElementToolState();
    // The plane is the gizmo's frame (§3.14): its origin, and the axis the
    // panel picked as the normal.
    const edit::SelectionFrame frame =
        edit::FrameOfSelection(Scope(*session), session->Level(), tools.sliceLocal);
    wem::geom::SliceParams params;
    params.origin = frame.any ? frame.origin : Vector3f{0.0f, 0.0f, 0.0f};
    params.normal = frame.axis[std::min<u32>(tools.sliceAxis, 2)];
    params.mode = tools.sliceMode == 1   ? wem::geom::SliceMode::Split
                  : tools.sliceMode == 2 ? wem::geom::SliceMode::Remove
                                         : wem::geom::SliceMode::Cut;
    params.keepPositive = tools.sliceKeepPositive;
    const edit::MeshLevel level = session->Level();
    const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
    Show(edit::RunSlice(scope, level, params));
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
    const edit::LiveTool tool = open->tool;
    ApplyGesture();
    // The tool's output is selected, so starting it again works on what it
    // just made: 3ds Max's caddy "+". Its views are the ones Apply left.
    UpdateViews(*session, offered_);
    switch (tool) {
    case edit::LiveTool::Extrude:
    case edit::LiveTool::ExtrudeBorder:
        Extrude();
        break;
    case edit::LiveTool::Inset:
        Inset();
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
        break; // a chain of clicks, not a tool to repeat
    case edit::LiveTool::ToQuads:
        ToQuads();
        break;
    case edit::LiveTool::Move:
        break;
    }
}

f32 ElementOverlay::WorldPerPixel(edit::EditSession& session) {
    const edit::SelectionFrame frame = edit::FrameOfSelection(Scope(session), session.Level(), false);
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

edit::JoinCount ElementOverlay::JoinCounts() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return {};
    const edit::ElementTools& tools = session->ElementToolState();
    // The Mesh level's own selection decides which meshes are counted, and it
    // moves no element serial.
    u64 params = static_cast<u64>(session->Level());
    for (const u32 mesh : session->MeshPicks().Items())
        params = (params ^ mesh) * 0x100000001B3ull;
    for (const f32 value : {tools.joinFaceAngle, tools.joinShapeAngle, tools.joinFlagged ? 1.0f : 0.0f}) {
        u32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        params = (params ^ bits) * 0x100000001B3ull;
    }
    if (joinSerial_ != session->SelectionSerial() || joinGeneration_ != session->Generation() || joinParams_ != params) {
        const edit::MeshLevel level = session->Level();
        const edit::ElementScope scope = level == edit::MeshLevel::Mesh ? MeshLevelScope(*session) : Scope(*session);
        joinCount_ = edit::CountToQuads(scope, level, edit::JoinParamsOf(tools));
        joinSerial_ = session->SelectionSerial();
        joinGeneration_ = session->Generation();
        joinParams_ = params;
    }
    return joinCount_;
}

void ElementOverlay::ApplyGesture() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->ApplyLive();
    refusal_ = nullptr;
}

void ElementOverlay::CancelGesture() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->CancelLive();
    amountDragging_ = false;
    if (moving_)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    moving_ = false;
    gizmoDrag_ = false;
    drag_ = {};
    refusal_ = nullptr;
}

bool ElementOverlay::Escape() {
    if (clickMode_ != ClickMode::None) {
        // A Cut in flight has already written its segments into an open gesture,
        // and Esc drops the whole cut (§3.14). Ending the mode alone left that
        // gesture open, so the first press looked like it had undone the cut and
        // a second was needed to actually drop it.
        const bool cutting = clickMode_ == ClickMode::Cut && cutting_;
        clickMode_ = ClickMode::None;
        clickElement_ = ~0u;
        if (cutting) {
            cutting_ = false;
            cutFrom_ = {};
            cutMesh_ = wem::kInvalidIndex;
            CancelGesture();
        }
        return true;
    }
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (moving_ || (session && session->HasLive())) {
        CancelGesture();
        return true;
    }
    return false;
}

void ElementOverlay::MoveForShot(Vector3f by, bool end, bool weld) {
    shotMove_ = {1, by, end, weld};
    if (edit::EditSession* session = ctx_.app.Edit().Session()) {
        session->ElementToolState().snapVertex = weld;
        session->ElementToolState().weldOnSnap = weld;
    }
}

void ElementOverlay::ToQuadsForShot(bool apply) {
    shotQuads_ = apply ? 2 : 1;
}

void ElementOverlay::ExtrudeForShot(f32 amount) {
    shotExtrude_ = true;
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
                const f32 d = (at - drag_.primaryBase).length();
                if (d > 0.0f && d < nearest) {
                    nearest = d;
                    snapTo = at;
                }
            }
        }
        if (snapTo)
            delta = Matrix44f::translation(*snapTo - drag_.primaryBase);
    }
    edit::MoveTo(session, drag_, delta, snapTo, session.ElementToolState().recomputeNormals);
    dragDelta_ = delta;
    livePending_ = !LiveWrite(session);
    if (shotMove_.end) {
        const u32 before = session.Document().models[session.ModelIndex()].meshes[drag_.primaryMesh].vertexCount();
        const u32 mesh = drag_.primaryMesh;
        Show(edit::EndMove(Scope(session), drag_, shotMove_.weld && drag_.snapped));
        moving_ = false;
        gizmoDrag_ = false;
        std::printf("[viewer] Mesh: shot move ended, mesh %u %u -> %u vertices, %zu entries\n", mesh, before,
                    session.Document().models[session.ModelIndex()].meshes[mesh].vertexCount(), session.JournalSize());
    }
    shotMove_.stage = 3;
}

} // namespace whiteout::flakes

#include "ui/workspaces/workshop/fracture/fracture_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_selection.h"
#include "edit/fracture_draft.h"
#include "edit/fracture_edits.h"
#include "edit/mesh_pick.h"
#include "edit/node_shapes.h"
#include "edit/physics_forces.h"
#include "edit/select_combine.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/drag_select.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;
namespace fr = ::whiteout::models::wem::geom::fracture;

constexpr u32 kNone = ~0u;

bool InFracture(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::Fracture;
}

/// Whether the view shows the draft's pieces rather than the model's meshes.
bool ShowsDraft(const DocumentState& state) {
    const WorkshopState::Fracture& f = state.workshop->fracture;
    return f.draft && f.draft->result.ok() && state.workshop->builtPreview != 0 &&
           !state.workshop->previewDrawn.Parts().empty();
}

/// @p items into @p set by the editor's one rule (`CombineOf`).
void Combine(std::vector<u32>& set, edit::SelectCombine combine, const std::vector<u32>& items) {
    const auto has = [&](u32 x) { return std::find(set.begin(), set.end(), x) != set.end(); };
    switch (combine) {
    case edit::SelectCombine::Replace:
        set = items;
        break;
    case edit::SelectCombine::Add:
        for (const u32 x : items)
            if (!has(x))
                set.push_back(x);
        break;
    case edit::SelectCombine::Toggle: {
        const bool all = std::all_of(items.begin(), items.end(), has);
        for (const u32 x : items) {
            if (all)
                set.erase(std::remove(set.begin(), set.end(), x), set.end());
            else if (!has(x))
                set.push_back(x);
        }
        break;
    }
    case edit::SelectCombine::Remove:
        for (const u32 x : items)
            set.erase(std::remove(set.begin(), set.end(), x), set.end());
        break;
    }
    std::sort(set.begin(), set.end());
}

/// @p direction as a transform moves it, unit.
Vector3f Turned(const Vector3f& direction, const Matrix44f& transform) {
    const Vector3f moved = transform_point(direction, transform) - transform_point(Vector3f{0, 0, 0}, transform);
    const f32 length = moved.length();
    return length > 1e-12f ? moved * (1.0f / length) : direction;
}

/// @p rgba (ImGui's packing) as a colour at @p alpha.
Vector4f Ink(u32 rgba, f32 alpha) {
    return Vector4f{static_cast<f32>(rgba & 0xFFu) / 255.0f, static_cast<f32>((rgba >> 8) & 0xFFu) / 255.0f,
                    static_cast<f32>((rgba >> 16) & 0xFFu) / 255.0f, alpha};
}

/// A plane at rest: the cut's own blue. One that parts nothing: grey.
constexpr u32 kPlaneRgba = 0xFFFFD95Au;
constexpr u32 kIdlePlaneRgba = 0xFF9A948Eu;

/// @p loop, a convex polygon, as much of it as lies in the box from @p low to
/// @p high.
std::vector<Vector3f> InBox(std::vector<Vector3f> loop, const Vector3f& low, const Vector3f& high) {
    const f32 lows[3] = {low.x, low.y, low.z};
    const f32 highs[3] = {high.x, high.y, high.z};
    std::vector<Vector3f> kept;
    for (u32 side = 0; side < 6 && loop.size() >= 3; ++side) {
        const u32 axis = side / 2;
        // Inside is a positive distance.
        const auto distance = [&](const Vector3f& p) {
            const f32 x = axis == 0 ? p.x : axis == 1 ? p.y : p.z;
            return (side & 1) != 0 ? highs[axis] - x : x - lows[axis];
        };
        kept.clear();
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const Vector3f& a = loop[i];
            const Vector3f& b = loop[(i + 1) % loop.size()];
            const f32 da = distance(a);
            const f32 db = distance(b);
            if (da >= 0.0f)
                kept.push_back(a);
            if ((da < 0.0f) != (db < 0.0f))
                kept.push_back(a + (b - a) * (da / (da - db)));
        }
        loop.swap(kept);
    }
    if (loop.size() < 3)
        loop.clear();
    return loop;
}

/// @p v turned by @p angle about unit @p axis.
Vector3f TurnedAbout(const Vector3f& v, const Vector3f& axis, f32 angle) {
    const f32 c = std::cos(angle);
    const f32 s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (axis.dot(v) * (1.0f - c));
}

/// The meshes a fracture can break: faces, and no cloth or billboard (§4),
/// drawn in the rest pose the view holds: one hidden there would take the
/// click from the mesh in front of it.
std::vector<u8> Breakable(const wem::Model& model, wem::ProfileId profile) {
    std::vector<u8> out(model.meshes.size(), 0);
    for (u32 m = 0; m < model.meshes.size(); ++m)
        out[m] = fr::RefuseTarget(model, m) == fr::Refusal::None && edit::MeshDrawnAtRest(model, m, profile) ? 1 : 0;
    return out;
}

} // namespace

FractureOverlay::FractureOverlay(UiContext& ctx) : ctx_(ctx) {}

void FractureOverlay::Build() {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    if (!InFracture(state) || !session || !actor) {
        hovered_ = kNone;
        region_.Cancel();
        wantsMouse_ = false;
        EndDrag();
        Publish(false);
        return;
    }
    WorkshopState::Fracture& f = state.workshop->fracture;
    // The draft is drawn whichever the click picks; with none there are only
    // meshes to pick.
    const bool drawn = ShowsDraft(state);
    const bool pieces = drawn && !f.picking;
    const wem::Document& document = drawn ? f.draft->display : session->Document();
    const u32 modelIndex = drawn ? f.draft->model : session->ModelIndex();
    const wem::Model& model = document.models[modelIndex];
    const wem::Model& sessionModel = session->Document().models[session->ModelIndex()];
    // A display mesh's mesh in the session: a piece's is its target.
    const auto sourceOf = [&](u32 mesh) {
        if (!drawn)
            return mesh;
        return mesh < f.draft->sourceOfMesh.size() ? f.draft->sourceOfMesh[mesh] : kNone;
    };
    std::vector<u8> pickable;
    if (pieces) {
        pickable.assign(model.meshes.size(), 0);
        for (u32 m = 0; m < f.draft->pieceOfMesh.size() && m < pickable.size(); ++m)
            pickable[m] = f.draft->pieceOfMesh[m] != kNone ? 1 : 0;
    } else if (drawn) {
        // A piece stands for its mesh; the whole meshes the break hid do not pick.
        pickable = Breakable(model, session->Profile());
        for (u32 m = 0; m < pickable.size(); ++m) {
            const bool piece = m < f.draft->pieceOfMesh.size() && f.draft->pieceOfMesh[m] != kNone;
            pickable[m] = sourceOf(m) != kNone && (piece || pickable[m] != 0) ? 1 : 0;
        }
    } else {
        pickable = Breakable(model, session->Profile());
    }
    // Another fracture's mesh opens that fracture and is no target of this one.
    const auto anothers = [&](u32 mesh) {
        const u32 made = edit::FractureOfMesh(sessionModel, mesh);
        return made != wem::kInvalidIndex && sessionModel.physics.rigs[made].id != f.madeRig;
    };
    offered_.clear();
    for (u32 m = 0; m < pickable.size(); ++m)
        if (const u32 one = pickable[m] == 0 ? kNone : pieces ? f.draft->pieceOfMesh[m] : sourceOf(m);
            one != kNone && (pieces || (one < sessionModel.meshes.size() && !anothers(one))))
            offered_.push_back(one);
    std::sort(offered_.begin(), offered_.end());
    offered_.erase(std::unique(offered_.begin(), offered_.end()), offered_.end());

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space);
    ImGuiIO& io = ImGui::GetIO();
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;
    const ImVec2 mouse = io.MousePos;

    // The handles first: a press on one is not a pick.
    bool handled = false;
    if (drawn) {
        DrawCracks(*f.draft, f.exploded, f.posed, toRender);
        handled = BuildBlast(*session, toRender, blocked);
        handled = BuildHeight(toRender, blocked) || handled;
    } else if (drag_ != Drag::Plane) {
        EndDrag();
    }
    // The planes stand with no draft too: a break refused for too many pieces
    // is mended by moving them.
    handled = BuildPlanes(*session, toRender, blocked) || handled;

    hovered_ = kNone;
    if (!blocked && !handled && ImGui::IsMousePosValid()) {
        Vector3f origin, direction;
        tools::ScreenToRay(camera_, mouse, &origin, &direction);
        const edit::MeshHit hit = edit::PickMesh(model, toRender, origin, direction, pickable);
        if (hit.Hit())
            hovered_ = hit.mesh;
    }
    f.hovered = pieces && hovered_ != kNone ? f.draft->pieceOfMesh[hovered_] : kNone;
    wantsMouse_ = !blocked || region_.Pressing() || drag_ != Drag::None;

    if (!region_.Pressing() && !blocked && !handled && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        region_.Press(mouse);
    if (region_.Pressing()) {
        // A box or a lasso, as every workspace's drag (select_glyphs.h).
        const ui::DragSelect::Step step =
            region_.Track(mouse, ImGui::IsMouseDown(ImGuiMouseButton_Left), session->ElementToolState().lasso,
                          ImGui::GetBackgroundDrawList());
        if (step == ui::DragSelect::Step::Click || step == ui::DragSelect::Step::Drag) {
            std::vector<u32> caught;
            edit::SelectGesture gesture = edit::SelectGesture::Click;
            if (step == ui::DragSelect::Step::Drag) {
                gesture = edit::SelectGesture::Drag;
                const std::vector<Vector2f> outline =
                    ui::PixelsToNdc(region_.Polygon(), ImVec2(camera_.origin.x, camera_.origin.y),
                                    ImVec2(camera_.size.x, camera_.size.y));
                caught = edit::PickMeshesInPolygon(model, toRender, camera_.viewProj, outline, pickable);
            } else if (hovered_ != kNone) {
                caught = {hovered_};
            }
            const edit::SelectCombine combine = edit::CombineOf(io.KeyCtrl, io.KeyShift, gesture);
            // The session's meshes caught, each once: a target's pieces are one mesh.
            std::vector<u32> sources;
            for (const u32 m : caught) {
                const u32 source = sourceOf(m);
                if (source < sessionModel.meshes.size() &&
                    std::find(sources.begin(), sources.end(), source) == sources.end())
                    sources.push_back(source);
            }
            if (pieces) {
                std::vector<u32> picked;
                for (const u32 m : caught)
                    if (f.draft->pieceOfMesh[m] != kNone)
                        picked.push_back(f.draft->pieceOfMesh[m]);
                Combine(f.pieces, combine, picked);
            } else if (gesture == edit::SelectGesture::Click && sources.size() == 1 && anothers(sources.front())) {
                // A mesh a fracture made opens that fracture (§11.2).
                app.Edit().OpenFracture(edit::FractureOfMesh(sessionModel, sources.front()));
            } else if (combine == edit::SelectCombine::Replace && sources.empty()) {
                // The list stays when nothing is caught: Clear and Esc empty it.
            } else {
                // The meshes picked are the targets; a new one takes its share.
                std::vector<u32> meshes;
                for (const edit::FractureTargetRow& row : f.settings.targets)
                    meshes.push_back(row.mesh);
                Combine(meshes, combine, sources);
                SetTargets(*session, meshes);
            }
        }
    }
    Publish(true);
}

void FractureOverlay::SetTargets(const edit::EditSession& session, const std::vector<u32>& meshes) {
    edit::FractureSettings settings = ctx_.app.Edit().Workshop().fracture.settings;
    std::vector<edit::FractureTargetRow> rows;
    for (const u32 m : meshes) {
        const auto was = std::find_if(settings.targets.begin(), settings.targets.end(),
                                      [&](const edit::FractureTargetRow& r) { return r.mesh == m; });
        rows.push_back(was != settings.targets.end() ? *was : edit::FractureTargetRow{m});
    }
    settings.targets = std::move(rows);
    if (settings.name.empty() && !settings.targets.empty())
        settings.name =
            ui::MeshLabel(session.Document().models[session.ModelIndex()], settings.targets.front().mesh);
    ctx_.app.Edit().SetFractureSettings(settings);
}

void FractureOverlay::Take(edit::ElementCommand command) {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!InFracture(state) || !session)
        return;
    WorkshopState::Fracture& f = ctx_.app.Edit().Workshop().fracture;
    const bool pieces = ShowsDraft(state) && !f.picking;
    std::vector<u32> held;
    if (pieces)
        held = f.pieces;
    else
        for (const edit::FractureTargetRow& row : f.settings.targets)
            held.push_back(row.mesh);
    std::vector<u32> taken;
    if (command == edit::ElementCommand::All)
        taken = offered_;
    else if (command == edit::ElementCommand::Invert)
        std::copy_if(offered_.begin(), offered_.end(), std::back_inserter(taken),
                     [&](u32 one) { return std::find(held.begin(), held.end(), one) == held.end(); });
    if (pieces)
        f.pieces = std::move(taken);
    else
        SetTargets(*session, taken);
}

void FractureOverlay::DrawCracks(const edit::FractureDraft& draft, f32 exploded, std::span<const Matrix44f> posed,
                                 const Matrix44f& toRender) {
    // Dark, so they read on the tints and on the model's own textures alike.
    const Vector4f colour{0.04f, 0.04f, 0.05f, 0.9f};
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const Vector3f middle = (draft.low + draft.high) * 0.5f;
    for (u32 i = 0; i < draft.crackPiece.size(); ++i) {
        const u32 p = draft.crackPiece[i];
        if (p >= draft.result.pieces.size())
            continue;
        const fr::FracturePiece& piece = draft.result.pieces[p];
        Vector3f a = draft.cracks[2 * i];
        Vector3f b = draft.cracks[2 * i + 1];
        if (piece.node < posed.size() && 2 * i + 1 < draft.crackSkin.size()) {
            // A piece that kept its skin bends: each end by its own bones.
            const auto skinned = [&](const Vector3f& p, const std::array<wem::geom::Influence, 4>& skin) {
                Vector3f out{0, 0, 0};
                f32 total = 0.0f;
                for (const wem::geom::Influence& influence : skin)
                    if (influence.weight > 0.0f && influence.bone < posed.size()) {
                        out += transform_point(p, posed[influence.bone]) * influence.weight;
                        total += influence.weight;
                    }
                return total > 0.0f ? out * (1.0f / total) : transform_point(p, posed[piece.node]);
            };
            a = skinned(a, draft.crackSkin[2 * i]);
            b = skinned(b, draft.crackSkin[2 * i + 1]);
        } else if (piece.node < posed.size()) {
            // Simulate's pose, as `FeedFracture` gives the piece.
            a = transform_point(a, posed[piece.node]);
            b = transform_point(b, posed[piece.node]);
        } else {
            // The exploded view's offset.
            const Vector3f out = (piece.centroid - middle) * exploded;
            a = a + out;
            b = b + out;
        }
        overlay.AddLine(transform_point(a, toRender), transform_point(b, toRender), colour);
    }
}

void FractureOverlay::EndDrag() {
    if (drag_ == Drag::Centre || drag_ == Drag::Plane)
        tools::ResetGizmo(tools::GizmoOwner::Workshop);
    drag_ = Drag::None;
}

bool FractureOverlay::BuildPlanes(const edit::EditSession& session, const Matrix44f& toRender, bool blocked) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const bool mine = drag_ == Drag::Plane;
    if (f.settings.method == 0 || f.settings.planes.empty()) {
        if (mine)
            EndDrag();
        return false;
    }
    // The planes as they are, the one a drag holds as it goes.
    std::vector<edit::FracturePlane> planes = f.settings.planes;
    if (f.plane >= planes.size())
        f.plane = kNone;
    if (mine && livePlaneIndex_ < planes.size())
        planes[livePlaneIndex_] = livePlane_;

    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 dpi = ImGuiDpiScale();
    const bool pickable = !blocked && drag_ == Drag::None && ImGui::IsMousePosValid();
    // A plane wide enough to cut everything is far larger than the model: it
    // is drawn where it lies in the meshes' box, and a little past it.
    Vector3f low{0, 0, 0};
    Vector3f high{0, 0, 0};
    bool boxed = false;
    if (f.draft && f.draft->settings.targets == f.settings.targets && f.draft->high.x >= f.draft->low.x &&
        f.draft->result.refusal != fr::Refusal::Missing) {
        low = f.draft->low;
        high = f.draft->high;
        boxed = true;
    } else {
        boxed = edit::TargetBox(session.Document(), session.ModelIndex(), f.settings, low, high);
    }
    const Vector3f past = (high - low) * 0.08f + Vector3f{1, 1, 1} * (0.02f * (high - low).length());
    // Each plane's outline in the view, and its middle: what it is picked by.
    struct Seen {
        std::vector<Vector3f> corners;
        std::vector<ImVec2> flat;
        ImVec2 middle;
        bool whole = false;
        bool centred = false;
    };
    std::vector<Seen> seen(planes.size());
    u32 over = kNone;
    f32 nearest = 6.0f * dpi;
    for (u32 p = 0; p < planes.size(); ++p) {
        const edit::FracturePlane& plane = planes[p];
        const Vector3f along = plane.along * plane.width;
        const Vector3f across = plane.Across() * plane.height;
        std::vector<Vector3f> corners = {plane.centre - along - across, plane.centre + along - across,
                                         plane.centre + along + across, plane.centre - along + across};
        if (boxed) {
            // One wholly outside the box keeps its own rectangle: it has to be
            // seen to be brought back.
            std::vector<Vector3f> inside = InBox(corners, low - past, high + past);
            if (!inside.empty())
                corners = std::move(inside);
        }
        Seen& s = seen[p];
        s.whole = true;
        s.flat.resize(corners.size());
        for (std::size_t k = 0; k < corners.size(); ++k) {
            s.corners.push_back(transform_point(corners[k], toRender));
            s.whole = tools::WorldToScreen(camera_, s.corners[k], &s.flat[k]) && s.whole;
        }
        s.centred = tools::WorldToScreen(camera_, transform_point(plane.centre, toRender), &s.middle);
        if (!pickable)
            continue;
        if (s.centred) {
            const f32 dx = mouse.x - s.middle.x;
            const f32 dy = mouse.y - s.middle.y;
            // Its middle wins over any outline it lies on.
            if (dx * dx + dy * dy <= 49.0f * dpi * dpi) {
                over = p;
                nearest = -1.0f;
            }
        }
        for (std::size_t k = 0; k < s.flat.size() && s.whole; ++k) {
            const f32 d = tools::DistanceToSegment(mouse, s.flat[k], s.flat[(k + 1) % s.flat.size()]);
            if (d < nearest) {
                nearest = d;
                over = p;
            }
        }
    }
    // The draft of these planes says which of them parted something.
    const bool drafted = f.draft && f.draft->result.ok() && f.draft->settings.planes == planes;
    for (u32 p = 0; p < planes.size(); ++p) {
        const Seen& s = seen[p];
        const bool picked = p == f.plane;
        const bool hovered = p == over;
        const bool idle = drafted && p < f.draft->result.planeParts.size() && f.draft->result.planeParts[p] == 0;
        // The pick repaints it; one that parts nothing is grey.
        const u32 rgba = picked && hovered ? edit::SelectedHoveredRgba()
                         : picked          ? edit::SelectedRgba()
                         : hovered         ? edit::HoveredRgba()
                         : idle            ? kIdlePlaneRgba
                                           : kPlaneRgba;
        const bool lit = picked || hovered;
        for (std::size_t k = 0; k < s.corners.size(); ++k) {
            const Vector3f& a = s.corners[k];
            const Vector3f& b = s.corners[(k + 1) % s.corners.size()];
            overlay.AddLine(a, b, Ink(rgba, lit ? 0.95f : 0.6f));
            overlay.AddLine(a, b, Ink(rgba, lit ? 0.4f : 0.2f), renderer::OverlayDepth::Behind);
        }
        if (s.whole)
            dl->AddConvexPolyFilled(s.flat.data(), static_cast<int>(s.flat.size()),
                                    (rgba & 0x00FFFFFFu) | (static_cast<u32>(picked ? 40 : 16) << 24));
        if (s.centred) {
            const f32 half = (lit ? 4.5f : 3.5f) * dpi;
            dl->AddRectFilled(ImVec2(s.middle.x - half, s.middle.y - half), ImVec2(s.middle.x + half, s.middle.y + half),
                              rgba | 0xFF000000u);
            dl->AddRect(ImVec2(s.middle.x - half, s.middle.y - half), ImVec2(s.middle.x + half, s.middle.y + half),
                        IM_COL32(20, 20, 24, 220));
        }
    }

    // With the start open the gizmo is its centre's; the planes only pick.
    bool handled = false;
    if (!f.blastShown && (mine || f.plane != kNone)) {
        const edit::FracturePlane& base = mine ? planeFrom_ : f.settings.planes[f.plane];
        tools::GizmoFrame frame;
        frame.origin = mine ? dragFrom_ : transform_point(base.centre, toRender);
        frame.axis[0] = Turned(base.along, toRender);
        frame.axis[2] = Turned(base.normal, toRender);
        frame.axis[1] = cross(frame.axis[2], frame.axis[0]).normalized();
        tools::GizmoOptions options;
        options.owner = tools::GizmoOwner::Workshop;
        options.mode = f.planeTool == 1   ? tools::GizmoMode::Rotate
                       : f.planeTool == 2 ? tools::GizmoMode::Scale
                                          : tools::GizmoMode::Move;
        options.pixelRadius = ui::kGizmoRadius;
        options.dpiScale = dpi;
        options.inputEnabled = (!blocked && drag_ == Drag::None) || mine;
        const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
        if (result.began && drag_ == Drag::None) {
            drag_ = Drag::Plane;
            dragFrom_ = frame.origin;
            livePlaneIndex_ = f.plane;
            planeFrom_ = f.settings.planes[f.plane];
            livePlane_ = planeFrom_;
        }
        if (drag_ == Drag::Plane) {
            const Matrix44f fromRender = Matrix44f::inverse(toRender);
            livePlane_ = planeFrom_;
            if (options.mode == tools::GizmoMode::Move) {
                livePlane_.centre = planeFrom_.centre + transform_point(dragFrom_ + result.translation, fromRender) -
                                    transform_point(dragFrom_, fromRender);
            } else if (options.mode == tools::GizmoMode::Rotate) {
                const Vector3f normal =
                    Turned(TurnedAbout(frame.axis[2], result.rotationAxis, result.rotationAngle), fromRender);
                const Vector3f along =
                    Turned(TurnedAbout(frame.axis[0], result.rotationAxis, result.rotationAngle), fromRender);
                // Square again: the way back from the view rounds.
                const Vector3f flat = along - normal * along.dot(normal);
                if (flat.length() > 1e-6f) {
                    livePlane_.normal = normal;
                    livePlane_.along = flat.normalized();
                }
            } else {
                // Along its own two sides; the third axis has nothing to size.
                livePlane_.width = std::max(planeFrom_.width * result.scale.x, 1e-4f);
                livePlane_.height = std::max(planeFrom_.height * result.scale.y, 1e-4f);
            }
            if (result.ended || (!result.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
                drag_ = Drag::None;
                edit::FractureSettings settings = f.settings;
                if (livePlaneIndex_ < settings.planes.size())
                    settings.planes[livePlaneIndex_] = livePlane_;
                app.Edit().SetFractureSettings(settings);
            }
            return true;
        }
        handled = result.hovered;
    } else if (mine) {
        EndDrag();
    }
    // A click on a plane's outline or its middle picks it.
    if (over != kNone && !handled && drag_ == Drag::None) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            f.plane = over;
        handled = true;
    }
    return handled;
}

bool FractureOverlay::BuildBlast(const edit::EditSession& session, const Matrix44f& toRender, bool blocked) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const bool moving = drag_ == Drag::Centre || drag_ == Drag::Radius;
    // The centre is drawn while the start is shown and something reads it.
    if (!f.blastShown || !f.settings.UsesCentre()) {
        if (moving)
            EndDrag();
        return false;
    }
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    if (!edit::BlastOf(session.Document(), session.ModelIndex(), f.settings, f.draft.get(), centre, radius))
        return false;
    if (moving) {
        centre = liveCentre_;
        radius = liveRadius_;
    }
    const Matrix44f fromRender = Matrix44f::inverse(toRender);
    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    // The sphere: three rings, faint where the model hides them.
    const Vector4f ring{1.0f, 0.5f, 0.15f, 0.95f};
    const Vector4f hidden{1.0f, 0.5f, 0.15f, 0.3f};
    constexpr u32 kSteps = 64;
    for (u32 axis = 0; axis < 3; ++axis) {
        Vector3f last{0, 0, 0};
        for (u32 k = 0; k <= kSteps; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / static_cast<f32>(kSteps);
            const f32 u = std::cos(a) * radius;
            const f32 v = std::sin(a) * radius;
            const Vector3f q = transform_point(
                centre + (axis == 0 ? Vector3f{0, u, v} : axis == 1 ? Vector3f{u, 0, v} : Vector3f{u, v, 0}), toRender);
            if (k > 0) {
                overlay.AddLine(last, q, ring);
                overlay.AddLine(last, q, hidden, renderer::OverlayDepth::Behind);
            }
            last = q;
        }
    }
    // The push at rest: not over a recording that has moved the pieces.
    if (f.posed.empty() && f.settings.push != edit::FracturePush::None)
        DrawArrows(*f.draft, centre, radius, f.settings.strength * edit::OneG(session.Document()), f.settings.length,
                   f.exploded, f.settings.push == edit::FracturePush::Implode, toRender);

    // W's gizmo on the centre; its delta runs from the press.
    tools::GizmoFrame frame;
    frame.origin = drag_ == Drag::Centre ? dragFrom_ : transform_point(centre, toRender);
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Workshop;
    options.mode = tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    options.inputEnabled = (!blocked && drag_ == Drag::None) || drag_ == Drag::Centre;
    const tools::GizmoResult result = tools::DrawGizmo(ImGui::GetBackgroundDrawList(), camera_, frame, options);
    if (result.began && drag_ == Drag::None) {
        drag_ = Drag::Centre;
        dragFrom_ = frame.origin;
        liveRadius_ = radius;
    }
    if (drag_ == Drag::Centre) {
        liveCentre_ = transform_point(dragFrom_ + result.translation, fromRender);
        if (result.ended || (!result.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
            drag_ = Drag::None;
            app.Edit().SetFractureBlast(liveCentre_, liveRadius_);
        }
        return true;
    }

    // The radius: a handle on the rim left of the centre as the eye sees it,
    // away from the panels on the right.
    const Vector3f c = transform_point(centre, toRender);
    const f32 reachRender = (transform_point(centre + Vector3f{radius, 0, 0}, toRender) - c).length();
    ImVec2 handle;
    if (!tools::WorldToScreen(camera_, c - camera_.right * reachRender, &handle))
        return result.hovered || drag_ == Drag::Radius;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 reach = 9.0f * ImGuiDpiScale();
    const f32 dx = mouse.x - handle.x;
    const f32 dy = mouse.y - handle.y;
    const bool over = !blocked && drag_ == Drag::None && !result.hovered && dx * dx + dy * dy <= reach * reach;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 ink = over || drag_ == Drag::Radius ? IM_COL32(255, 190, 110, 255) : IM_COL32(255, 128, 38, 240);
    dl->AddCircleFilled(handle, 5.5f * ImGuiDpiScale(), ink);
    dl->AddCircle(handle, 5.5f * ImGuiDpiScale(), IM_COL32(20, 20, 24, 220), 0, 1.2f);
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag_ = Drag::Radius;
        liveCentre_ = centre;
        liveRadius_ = radius;
    }
    if (drag_ == Drag::Radius) {
        // The radius the pointer's ray passes the centre at.
        Vector3f origin, direction;
        tools::ScreenToRay(camera_, mouse, &origin, &direction);
        const f32 t = (c - origin).dot(direction) / std::max(direction.dot(direction), 1e-12f);
        const Vector3f q = transform_point(origin + direction * t, fromRender);
        liveRadius_ = std::max((q - centre).length(), 1e-3f);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            drag_ = Drag::None;
            app.Edit().SetFractureBlast(liveCentre_, liveRadius_);
        }
        return true;
    }
    return over || result.hovered;
}

void FractureOverlay::DrawArrows(const edit::FractureDraft& draft, const Vector3f& centre, f32 radius, f32 accel,
                                 f32 seconds, f32 exploded, bool inward, const Matrix44f& toRender) {
    // The push the pulse gives each dynamic piece at rest (§8.3), by the
    // field's law: away from the centre, or toward it, fading to nothing at
    // the radius. Drawn as far as that speed carries it in a quarter second.
    const f32 fastest = accel * seconds;
    if (!(fastest > 0.0f) || !(radius > 0.0f))
        return;
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const Vector3f middle = (draft.low + draft.high) * 0.5f;
    for (u32 p = 0; p < draft.result.pieces.size(); ++p) {
        if (p < draft.statics.size() && draft.statics[p] != 0)
            continue;
        const Vector3f at = draft.result.pieces[p].centroid;
        const Vector3f d = at - centre;
        const f32 distance = d.length();
        if (!(distance > 0.0f) || distance > radius)
            continue;
        const f32 speed = fastest * (1.0f - distance / radius);
        const Vector3f from = at + (at - middle) * exploded;
        const Vector3f a = transform_point(from, toRender);
        const Vector3f b = transform_point(from + d * ((inward ? -1.0f : 1.0f) * speed * 0.25f / distance), toRender);
        // Yellow to red as it is faster; strokes, so they read apart from the
        // sphere's lines.
        const f32 k = speed / fastest;
        const Vector4f colour{1.0f, 0.85f - 0.65f * k, 0.2f - 0.1f * k, 1.0f};
        const f32 half = tools::WorldSizeForPixels(camera_, a, 1.0f);
        const Vector3f toEye = camera_.eye - a;
        overlay.AddStroke(a, b, half, toEye, colour, renderer::OverlayDepth::Always);
        const Vector3f along = b - a;
        const f32 length = along.length();
        Vector3f side = cross(along, camera_.forward);
        if (length < 1e-6f || side.length() < 1e-9f)
            continue;
        side = side.normalized() * (length * 0.12f);
        const Vector3f back = b - along * 0.25f;
        overlay.AddStroke(b, back + side, half, toEye, colour, renderer::OverlayDepth::Always);
        overlay.AddStroke(b, back - side, half, toEye, colour, renderer::OverlayDepth::Always);
    }
}

bool FractureOverlay::BuildHeight(const Matrix44f& toRender, bool blocked) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (!f.heightArmed) {
        if (drag_ == Drag::Height)
            drag_ = Drag::None;
        return false;
    }
    const edit::FractureDraft& draft = *f.draft;
    const f32 height = drag_ == Drag::Height ? liveHeight_ : f.height;
    const Vector3f pad = (draft.high - draft.low) * 0.1f;
    const f32 x0 = draft.low.x - pad.x;
    const f32 x1 = draft.high.x + pad.x;
    const f32 y0 = draft.low.y - pad.y;
    const f32 y1 = draft.high.y + pad.y;
    const auto at = [&](f32 x, f32 y) { return transform_point(Vector3f{x, y, height}, toRender); };
    // The rim, and a grid across it, seen through the model.
    renderer::SceneOverlay& overlay = app.Service().Scene().Overlay();
    const Vector4f rim{0.95f, 0.75f, 0.2f, 0.95f};
    const Vector4f grid{0.95f, 0.75f, 0.2f, 0.35f};
    for (u32 k = 0; k <= 4; ++k) {
        const f32 u = static_cast<f32>(k) / 4.0f;
        const Vector4f& colour = k == 0 || k == 4 ? rim : grid;
        overlay.AddLine(at(x0 + (x1 - x0) * u, y0), at(x0 + (x1 - x0) * u, y1), colour, renderer::OverlayDepth::Always);
        overlay.AddLine(at(x0, y0 + (y1 - y0) * u), at(x1, y0 + (y1 - y0) * u), colour, renderer::OverlayDepth::Always);
    }
    // The handle: the plane's middle, which moves only up and down.
    const Vector3f middle = at((x0 + x1) * 0.5f, (y0 + y1) * 0.5f);
    ImVec2 screen;
    if (!tools::WorldToScreen(camera_, middle, &screen))
        return drag_ == Drag::Height;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 dpi = ImGuiDpiScale();
    const f32 reach = 9.0f * dpi;
    const f32 dx = mouse.x - screen.x;
    const f32 dy = mouse.y - screen.y;
    const bool over = !blocked && drag_ == Drag::None && dx * dx + dy * dy <= reach * reach;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 ink = over || drag_ == Drag::Height ? IM_COL32(255, 225, 110, 255) : IM_COL32(242, 191, 51, 235);
    const f32 s = 6.0f * dpi;
    dl->AddQuadFilled(ImVec2(screen.x, screen.y - s), ImVec2(screen.x + s, screen.y), ImVec2(screen.x, screen.y + s),
                      ImVec2(screen.x - s, screen.y), ink);
    dl->AddTriangleFilled(ImVec2(screen.x - s * 0.7f, screen.y - s * 1.4f), ImVec2(screen.x + s * 0.7f, screen.y - s * 1.4f),
                          ImVec2(screen.x, screen.y - s * 2.2f), ink);
    dl->AddTriangleFilled(ImVec2(screen.x - s * 0.7f, screen.y + s * 1.4f), ImVec2(screen.x, screen.y + s * 2.2f),
                          ImVec2(screen.x + s * 0.7f, screen.y + s * 1.4f), ink);
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag_ = Drag::Height;
        liveHeight_ = f.height;
    }
    if (drag_ != Drag::Height)
        return over;
    // Up and down, on the plane through the handle that faces the eye.
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
    const Vector3f up = (transform_point(Vector3f{0, 0, 1}, toRender) - transform_point(Vector3f{0, 0, 0}, toRender))
                            .normalized();
    Vector3f facing = camera_.forward - up * camera_.forward.dot(up);
    if (facing.length() < 1e-4f)
        facing = camera_.up - up * camera_.up.dot(up);
    Vector3f hit;
    if (facing.length() > 1e-6f && tools::RayPlane(origin, direction, middle, facing.normalized(), &hit))
        liveHeight_ = transform_point(hit, Matrix44f::inverse(toRender)).z;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        drag_ = Drag::None;
        app.Edit().SetFractureHeight(liveHeight_);
    }
    return true;
}

void FractureOverlay::Publish(bool shown) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    if (markedActor_ != 0 && (markedActor_ != handle || !shown)) {
        service.SetGeosetMarks(markedActor_, {});
        markedActor_ = 0;
    }
    if (!shown || !actor)
        return;
    const DocumentState& state = app.Documents().ActiveState();
    const WorkshopState::Fracture& f = state.workshop->fracture;
    std::vector<renderer::core::GeosetMark> marks;
    const auto mark = [&](const std::vector<std::vector<u32>>& geosets, u32 mesh, u8 flags) {
        if (mesh < geosets.size())
            for (const u32 g : geosets[mesh])
                marks.push_back({static_cast<i32>(g), flags});
    };
    if (ShowsDraft(state) && f.picking) {
        // Picking meshes over the draft: a hovered piece lights its whole
        // target, whose pieces already say it is one.
        const std::vector<u32>& source = f.draft->sourceOfMesh;
        if (hovered_ < source.size())
            for (u32 m = 0; m < source.size(); ++m)
                if (source[m] == source[hovered_])
                    mark(state.workshop->previewDrawn.Parts(), m, renderer::core::kMeshElementHovered);
    } else if (ShowsDraft(state)) {
        // A picked piece takes the selection colour, which replaces its tint.
        for (const u32 p : f.pieces)
            if (p < f.draft->meshesOfPiece.size())
                for (const u32 m : f.draft->meshesOfPiece[p])
                    mark(state.workshop->previewDrawn.Parts(), m, renderer::core::kMeshElementSelected);
        if (hovered_ != kNone)
            mark(state.workshop->previewDrawn.Parts(), hovered_, renderer::core::kMeshElementHovered);
    } else {
        for (const edit::FractureTargetRow& row : f.settings.targets)
            mark(state.drawn->Parts(), row.mesh, renderer::core::kMeshElementSelected);
        if (hovered_ != kNone)
            mark(state.drawn->Parts(), hovered_, renderer::core::kMeshElementHovered);
    }
    service.SetGeosetMarks(handle, marks);
    markedActor_ = handle;
}

void FractureOverlay::FrameTargets(ViewerApp& app) {
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = lo * -1.0f;
    for (const edit::FractureTargetRow& row : state.workshop->fracture.settings.targets) {
        if (row.mesh >= model.meshes.size())
            continue;
        const wem::Extent box = edit::MeshRestBox(model, row.mesh);
        if (!(box.minimum.x <= box.maximum.x))
            continue;
        for (const Vector3f& p : {box.minimum, box.maximum}) {
            const Vector3f q = transform_point(p, toRender);
            lo = Vector3f{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
            hi = Vector3f{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
        }
    }
    if (lo.x <= hi.x)
        ui::FrameWorldBounds(app, lo, hi);
}

void FractureOverlay::StepBack(ViewerApp& app) {
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (app.Edit().FractureBaking())
        app.Edit().CancelFractureBake();
    else if (f.simulate)
        f.simulate = f.playing = false;
    else if (!f.pieces.empty())
        f.pieces.clear();
    else if (f.heightArmed)
        f.heightArmed = false;
    else if (f.settings.method != 0 && f.plane < f.settings.planes.size())
        f.plane = kNone;
    else if (f.blastShown)
        f.blastShown = false;
    else if (!f.settings.targets.empty()) {
        edit::FractureSettings settings = f.settings;
        settings.targets.clear();
        app.Edit().SetFractureSettings(settings);
    }
}

bool FractureOverlay::DeletePlanes(ViewerApp& app) {
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (f.settings.method == 0 || f.plane >= f.settings.planes.size())
        return false;
    edit::FractureSettings settings = f.settings;
    f.planes.Follow(f.plane, settings.planes.size(), f.session);
    const std::vector<u32>& rows = f.planes.Rows();
    for (auto row = rows.rbegin(); row != rows.rend(); ++row)
        settings.planes.erase(settings.planes.begin() + *row);
    f.plane = kNone;
    app.Edit().SetFractureSettings(settings);
    return true;
}

void FractureOverlay::FrameBlast(ViewerApp& app) {
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor)
        return;
    const WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    if (!edit::BlastOf(session->Document(), session->ModelIndex(), f.settings, f.draft.get(), centre, radius))
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = lo * -1.0f;
    for (u32 k = 0; k < 8; ++k) {
        const Vector3f corner = centre + Vector3f{k & 1 ? radius : -radius, k & 2 ? radius : -radius,
                                                  k & 4 ? radius : -radius};
        const Vector3f q = transform_point(corner, toRender);
        lo = Vector3f{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
        hi = Vector3f{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
    }
    ui::FrameWorldBounds(app, lo, hi);
}

} // namespace whiteout::flakes

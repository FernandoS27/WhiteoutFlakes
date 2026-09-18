#include "ui/node_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/node_pick.h"
#include "edit/node_shapes.h"
#include "imgui_gizmo.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

constexpr f32 kPi = 3.14159265358979323846f;
constexpr u32 kNoNode = wem::kInvalidNode;

// ---- The marker vocabulary (§5.2) -------------------------------------------
// The kind and state colours live in node_shapes.h, beside the 3D bodies that
// wear them: a label and the shape it names must not be able to disagree.
constexpr ImU32 kSelected = IM_COL32(255, 150, 40, 255);
constexpr ImU32 kHovered = IM_COL32(255, 242, 170, 255);
constexpr ImU32 kLabel = IM_COL32(226, 228, 236, 235);
constexpr ImU32 kMarquee = IM_COL32(255, 200, 90, 220);
constexpr ImU32 kMarqueeFill = IM_COL32(255, 200, 90, 40);


bool KindVisible(const edit::NodeViewOptions& view, wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Bone:
        return view.showBones;
    case wem::NodeKind::Helper:
        return view.showHelpers;
    case wem::NodeKind::Attachment:
        return view.showAttachments;
    case wem::NodeKind::Light:
        return view.showLights;
    case wem::NodeKind::Camera:
        return view.showCameras;
    case wem::NodeKind::ParticleEmitter:
    case wem::NodeKind::RibbonEmitter:
    case wem::NodeKind::Wc3ParticleEmitter1:
    case wem::NodeKind::Wc3ParticleEmitter2:
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Sc2ParticleEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
        return view.showEmitters;
    case wem::NodeKind::Event:
        return view.showEvents;
    case wem::NodeKind::CollisionShape:
        return view.showCollision;
    case wem::NodeKind::Count:
        break;
    }
    return true;
}

/// A light or an emitter sitting on a bone wins a tie, because the bone is
/// reachable everywhere along its link and they are only reachable here.
i32 KindPriority(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Bone:
        return 0;
    case wem::NodeKind::Helper:
        return 1;
    default:
        break;
    }
    return 2;
}

ImU32 WithAlpha(ImU32 c, f32 scale) {
    const ImU32 a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * scale);
    return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

Vector3f RowOf(const Matrix44f& m, i32 row) {
    return Vector3f{m.data[row][0], m.data[row][1], m.data[row][2]};
}

Vector3f AxisOf(const Matrix44f& m, i32 row) {
    const Vector3f a = RowOf(m, row);
    return (a.length_squared() > 1e-10f) ? a.normalized() : Vector3f{0, 0, 1};
}

/// A screen-space ring of @p segments, projected from a circle in the plane
/// spanned by @p u and @p v. Used for light attenuation and collision spheres,
/// where the shape is a real 3D fact and a flat disc would lie about it.
void StrokeCircle(ImDrawList* dl, const tools::CameraProjection& cam, const Vector3f& centre,
                  const Vector3f& u, const Vector3f& v, f32 radius, ImU32 col, f32 thickness) {
    constexpr i32 kSegments = 40;
    ImVec2 previous;
    bool havePrevious = false;
    ImVec2 first;
    bool haveFirst = false;
    for (i32 i = 0; i < kSegments; ++i) {
        const f32 t = (static_cast<f32>(i) / kSegments) * 2.0f * kPi;
        ImVec2 p;
        if (!tools::WorldToScreen(cam, centre + u * (std::cos(t) * radius) +
                                           v * (std::sin(t) * radius),
                                  &p)) {
            havePrevious = false;
            continue;
        }
        if (!haveFirst) {
            first = p;
            haveFirst = true;
        }
        if (havePrevious)
            dl->AddLine(previous, p, col, thickness);
        previous = p;
        havePrevious = true;
    }
    if (havePrevious && haveFirst)
        dl->AddLine(previous, first, col, thickness);
}

} // namespace

NodeOverlay::NodeOverlay(UiContext& ctx) : ctx_(ctx) {}

// ---- Projection -------------------------------------------------------------

void NodeOverlay::Project(const wem::NodeTree& tree, const model::Actor& actor) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::NodeViewOptions& view = session->View();
    const Matrix44f toRender = edit::DocumentToRender(actor.worldTransform, actor.worldScale,
                                                     session->Document().space);

    points_.clear();
    points_.reserve(tree.size());
    byNode_.assign(tree.size(), kNoNode);
    for (u32 i = 0; i < tree.size(); ++i) {
        const wem::Node& node = tree.nodes[i];
        NodePoint point;
        point.node = i;
        // The rest position comes from the composed `local` chain, NOT from
        // `poseMatrixOf(authoritativePose)`: that is the SKINNING bind, and for
        // an `.m3` it is a shipped `IREF` that legitimately differs from the
        // rest chain by 2.2 units on Marine.m3. What the renderer draws with no
        // clip is the composed chain, so that is what the overlay composes.
        point.frame = wem::ToMatrix(tree.worldBind(i)) * toRender;
        point.world = RowOf(point.frame, 3);
        point.unit = std::max(
            tools::WorldSizeForPixels(camera_, point.world,
                                      ui::kNodeMarkerPixels * std::max(view.markerScale, 0.1f)),
            1e-4f);
        point.onScreen = tools::WorldToScreen(camera_, point.world, &point.screen, &point.depth);
        point.visible = KindVisible(view, node.kind);
        byNode_[i] = static_cast<u32>(points_.size());
        points_.push_back(point);
    }

    // The picker's view of the same points. A second pass, because a node's
    // parent slot is only known once every node has one.
    picks_.clear();
    picks_.reserve(points_.size());
    for (const NodePoint& point : points_) {
        edit::PickPoint pick;
        pick.node = point.node;
        pick.screen = point.screen;
        pick.depth = point.depth;
        pick.priority = KindPriority(tree.nodes[point.node].kind);
        pick.pickable = point.onScreen && point.visible;
        const u32 parent = tree.nodes[point.node].parent;
        pick.parentSlot = parent < tree.size() ? byNode_[parent] : edit::kNoPick;
        // A bone is clickable across the fin that is drawn for it, which is the
        // same width node_shapes builds — asked for rather than repeated.
        if (pick.parentSlot != edit::kNoPick &&
            tree.nodes[point.node].kind == wem::NodeKind::Bone) {
            const Vector3f from = points_[pick.parentSlot].world;
            const f32 length = (point.world - from).length();
            const Vector3f mid = (from + point.world) * 0.5f;
            pick.linkRadius =
                edit::BoneFinWidth(length, point.unit) * tools::PixelsPerUnit(camera_, mid);
        }
        picks_.push_back(pick);
    }
}

// ---- Drawing ----------------------------------------------------------------

void NodeOverlay::DrawMarkers(ImDrawList* dl, const wem::NodeTree& tree,
                              const edit::EditSession& session) {
    const edit::NodeViewOptions& view = session.View();
    const edit::NodeSelection& selection = session.Selection();
    const f32 size = 7.0f * std::max(view.markerScale, 0.1f);

    // Back to front by view depth, so overlapping symbols read correctly against
    // each other. The BODIES are in the scene now and its depth buffer sorts
    // those; this is only what is left over them.
    std::vector<u32> order;
    order.reserve(points_.size());
    for (u32 i = 0; i < points_.size(); ++i)
        if (points_[i].onScreen && points_[i].visible)
            order.push_back(i);
    std::sort(order.begin(), order.end(),
              [&](u32 a, u32 b) { return points_[a].depth > points_[b].depth; });

    for (const u32 index : order) {
        const NodePoint& point = points_[index];
        const wem::Node& node = tree.nodes[point.node];
        const bool isSelected = selection.Contains(point.node);
        const ImU32 col = edit::NodeStateColorRgba(node, isSelected, hovered_ == point.node);

        const ImVec2 c = point.screen;
        // Bones, helpers, attachments and collision shapes are 3D bodies in the
        // scene (node_shapes.h) and are deliberately absent here. What is left
        // is the four kinds whose marker is a SYMBOL rather than a shape: a
        // symbol drawn in perspective is a worse symbol, and a light is not a
        // volume in the model the way a collider is.
        // Every game's emitter system wears its family's glyph.
        const wem::NodeKind glyph = wem::IsParticleEmitterKind(node.kind) ? wem::NodeKind::ParticleEmitter
                                    : wem::IsRibbonEmitterKind(node.kind) ? wem::NodeKind::RibbonEmitter
                                                                         : node.kind;
        switch (glyph) {
        case wem::NodeKind::Light: {
            dl->AddCircleFilled(c, size * 0.55f, col, 0);
            for (i32 i = 0; i < 8; ++i) {
                const f32 a = static_cast<f32>(i) * (kPi / 4.0f);
                const f32 dx = std::cos(a);
                const f32 dy = std::sin(a);
                dl->AddLine(ImVec2(c.x + dx * size * 0.8f, c.y + dy * size * 0.8f),
                            ImVec2(c.x + dx * size * 1.5f, c.y + dy * size * 1.5f), col, 1.3f);
            }
            if (const auto* light = std::get_if<wem::LightPayload>(&node.payload)) {
                if (light->attenuationEnd > 0.0f)
                    StrokeCircle(dl, camera_, point.world, camera_.right, camera_.up,
                                 light->attenuationEnd, WithAlpha(col, 0.45f), 1.1f);
            }
            break;
        }
        case wem::NodeKind::Camera: {
            const ImVec2 wedge[3] = {ImVec2(c.x - size, c.y - size * 0.8f),
                                     ImVec2(c.x + size * 1.3f, c.y),
                                     ImVec2(c.x - size, c.y + size * 0.8f)};
            dl->AddPolyline(wedge, 3, col, ImDrawFlags_Closed, 1.6f);
            break;
        }
        case wem::NodeKind::ParticleEmitter: {
            for (i32 i = 0; i < 4; ++i) {
                const f32 a = -kPi * 0.5f + (static_cast<f32>(i) - 1.5f) * 0.35f;
                const f32 dx = std::cos(a);
                const f32 dy = std::sin(a);
                dl->AddLine(c, ImVec2(c.x + dx * size * 1.6f, c.y + dy * size * 1.6f), col, 1.6f);
            }
            break;
        }
        case wem::NodeKind::RibbonEmitter: {
            for (i32 i = 0; i < 8; ++i) {
                const f32 t0 = static_cast<f32>(i) / 8.0f;
                const f32 t1 = static_cast<f32>(i + 1) / 8.0f;
                const auto curve = [&](f32 t) {
                    return ImVec2(c.x + (t - 0.5f) * size * 3.0f,
                                  c.y + std::sin(t * kPi * 2.0f) * size * 0.7f);
                };
                dl->AddLine(curve(t0), curve(t1), col, 1.6f);
            }
            break;
        }
        case wem::NodeKind::Event: {
            const ImVec2 diamond[4] = {ImVec2(c.x, c.y - size), ImVec2(c.x + size, c.y),
                                       ImVec2(c.x, c.y + size), ImVec2(c.x - size, c.y)};
            dl->AddPolyline(diamond, 4, col, ImDrawFlags_Closed, 1.6f);
            break;
        }
        default:
            break;
        }

        if (view.showLabels && !node.name.empty())
            dl->AddText(ImVec2(c.x + size + 3.0f, c.y - ImGui::GetTextLineHeight() * 0.5f),
                        isSelected ? kSelected : kLabel, node.name.c_str());
    }
}

// The same nodes as world-space geometry, handed to the scene so its depth
// buffer decides what stands in front of what (§5.2). Rebuilt every frame: the
// tree is small, the camera moves, and a cache would have to be invalidated by
// every edit, every selection change and every rebuild anyway.
void NodeOverlay::SubmitShapes(const wem::NodeTree& tree, const edit::EditSession& session) {
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const edit::NodeViewOptions& view = session.View();

    shapeFrames_.clear();
    shapeFrames_.reserve(points_.size());
    for (const NodePoint& point : points_) {
        edit::NodeShapeFrame frame;
        frame.frame = point.frame;
        frame.unit = point.unit;
        frame.visible = point.visible;
        shapeFrames_.push_back(frame);
    }
    edit::BuildNodeShapes(tree, shapeFrames_, session.Selection(), hovered_, view, overlay);
}

// ---- The gizmo --------------------------------------------------------------

bool NodeOverlay::RunGizmo(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                           bool blocked) {
    const u32 primary = session.Selection().Primary();
    if (primary >= tree.size() || !points_[byNode_[primary]].onScreen)
        return false;

    const edit::TransformOptions& opts = session.Gizmo();
    const NodePoint& anchor = points_[byNode_[primary]];

    // §9.3: a rest ROTATION has nowhere to go on a `PivotRelative` leaf. It
    // still rotates a subtree's rest POSITIONS, which is real and exportable,
    // so the handle stays live for a node with children and is refused — with
    // the reason — for one without.
    const bool pivotRig = tree.rig == wem::RigConvention::PivotRelative;
    const bool rotating = opts.tool == edit::TransformTool::Rotate;
    const bool rotateIsInert = rotating && pivotRig && tree.children(primary).empty();
    if (rotateIsInert) {
        dl->AddText(ImVec2(anchor.screen.x + 14.0f, anchor.screen.y + 14.0f), kHovered,
                    i18n::tr("edit.node.no_rest_rotation"));
        return false;
    }

    tools::GizmoFrame frame;
    frame.origin = anchor.world;
    switch (opts.space) {
    case edit::TransformSpace::Local:
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(anchor.frame, a);
        break;
    case edit::TransformSpace::Parent: {
        const model::Actor* actor = ctx_.app.Playback().FocusActor();
        if (!actor)
            break;
        const Matrix44f parent =
            wem::ToMatrix(edit::EffectiveParentBind(tree, primary)) *
            edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                   session.Document().space);
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(parent, a);
        break;
    }
    case edit::TransformSpace::World:
        break;
    }

    // Ctrl overrides the snap per drag, in both directions: a snapped tool
    // steps freely and a free one snaps, which is the convention everywhere.
    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.mode = rotating ? tools::GizmoMode::Rotate : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
    options.inputEnabled = !blocked && (drag_ == Drag::None || drag_ == Drag::Gizmo);

    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
    if (result.began) {
        drag_ = Drag::Gizmo;
        moved_ = false;
        BeginDrag(tree, session);
    }
    if (drag_ == Drag::Gizmo) {
        moved_ = moved_ || result.changed;
        ApplyDrag(tree, result.delta);
        if (result.ended) {
            EndDrag(tree, session);
            drag_ = Drag::None;
        }
    }
    return result.hovered || result.dragging;
}

void NodeOverlay::BeginDrag(const wem::NodeTree& tree, const edit::EditSession& session) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    docToRender_ = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                 session.Document().space)
                         : Matrix44f::identity();
    renderToDoc_ = Matrix44f::inverse(docToRender_);

    // Every selected node whose ancestor is also selected is dropped: it would
    // otherwise be moved twice, once by its own delta and once by its parent's.
    dragRoots_.clear();
    for (const u32 node : session.Selection().Nodes()) {
        bool underSelected = false;
        for (u32 walk = tree.nodes[node].parent; walk < tree.size();
             walk = tree.nodes[walk].parent) {
            if (session.Selection().Contains(walk)) {
                underSelected = true;
                break;
            }
        }
        if (!underSelected)
            dragRoots_.push_back(node);
    }

    dragWorld_.clear();
    dragParentInv_.clear();
    for (const u32 node : dragRoots_) {
        dragWorld_.push_back(wem::ToMatrix(tree.worldBind(node)));
        dragParentInv_.push_back(
            Matrix44f::inverse(wem::ToMatrix(edit::EffectiveParentBind(tree, node))));
    }
    dragTouched_ = edit::NodesTouchedBy(tree, dragRoots_);
    dragBefore_ = edit::CaptureNodeRests(tree, dragTouched_);
}

void NodeOverlay::ApplyDrag(wem::NodeTree& tree, const Matrix44f& delta) {
    if (dragRoots_.empty())
        return;
    std::vector<wem::Transform> locals;
    locals.reserve(dragRoots_.size());
    for (usize i = 0; i < dragRoots_.size(); ++i) {
        // The drag is a world-space delta in RENDER space; bring it back into
        // the document's before asking what local it implies.
        const Matrix44f world = dragWorld_[i] * docToRender_ * delta * renderToDoc_;
        locals.push_back(wem::FromMatrix(world * dragParentInv_[i]));
    }
    edit::SetNodeLocals(tree, dragRoots_, locals);
}

void NodeOverlay::EndDrag(wem::NodeTree& tree, edit::EditSession& session) {
    if (moved_ && !dragTouched_.empty()) {
        // One drag is one journal entry: the preview wrote the tree every frame,
        // and this pairs the state before the first of those writes with the
        // state after the last.
        edit::NodeRestEdit entry;
        entry.before = dragBefore_;
        entry.after = edit::CaptureNodeRests(tree, dragTouched_);
        session.Commit(std::move(entry));
    }
    CancelDrag();
}

void NodeOverlay::CancelDrag() {
    dragRoots_.clear();
    dragWorld_.clear();
    dragParentInv_.clear();
    dragBefore_.clear();
    dragTouched_.clear();
    moved_ = false;
}

// ---- Markers, marquee and the drag-move -------------------------------------

void NodeOverlay::Interact(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                           bool blocked) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    edit::NodeSelection& selection = session.Selection();

    if (drag_ == Drag::None && !blocked)
        hovered_ = edit::PickAt(picks_, mouse, ui::kNodePickRadius,
                                ui::kNodeLinkPickRadius);
    else if (drag_ != Drag::None)
        hovered_ = kNoNode;

    if (blocked) {
        if (drag_ == Drag::Marquee)
            drag_ = Drag::None;
        return;
    }

    if (drag_ == Drag::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pressAt_ = mouse;
        moved_ = false;
        pressAdditive_ = io.KeyCtrl;
        if (hovered_ != kNoNode) {
            if (io.KeyCtrl) {
                selection.Toggle(hovered_);
            } else if (io.KeyShift) {
                std::vector<u32> under;
                for (const u32 node : tree.subtree(hovered_))
                    under.push_back(node);
                selection.AddAll(under);
                selection.Add(hovered_);
            } else if (!selection.Contains(hovered_)) {
                selection.Set(hovered_);
            } else {
                selection.Add(hovered_); // already in: make it the primary
            }
            // Press ON a marker and drag: the gizmo's screen handle without
            // having to aim at it (§7). Move only — a marker drag that rotated
            // would have no handle to say about what.
            if (session.Gizmo().tool == edit::TransformTool::Move && !selection.Empty()) {
                drag_ = Drag::Screen;
                BeginDrag(tree, session);
                grabOrigin_ = points_[byNode_[selection.Primary()]].world;
                Vector3f rayO, rayD;
                tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
                if (!tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &grabPoint_))
                    grabPoint_ = grabOrigin_;
            }
        } else {
            drag_ = Drag::Marquee;
        }
    }

    const f32 dx = mouse.x - pressAt_.x;
    const f32 dy = mouse.y - pressAt_.y;
    if (drag_ != Drag::None && drag_ != Drag::Gizmo &&
        std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
        moved_ = true;

    if (drag_ == Drag::Screen) {
        Vector3f rayO, rayD;
        tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
        Vector3f hit;
        // Degenerate rays hold the last good delta rather than snapping — this
        // is where naive gizmos throw a model across the scene.
        if (tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &hit)) {
            Vector3f d = hit - grabPoint_;
            const bool snap = session.Gizmo().snapTranslate != io.KeyCtrl;
            if (snap) {
                // Quantised along the camera's own axes, or a snapped drag
                // would step in whatever direction the ray happened to move.
                const f32 step = std::max(session.Gizmo().translateStep, 0.001f);
                d = camera_.right * tools::SnapDelta(d.dot(camera_.right), step) +
                    camera_.up * tools::SnapDelta(d.dot(camera_.up), step);
            }
            ApplyDrag(tree, Matrix44f::translation(d));
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            EndDrag(tree, session);
            drag_ = Drag::None;
        }
        return;
    }

    if (drag_ == Drag::Marquee) {
        const ImVec2 lo(std::min(pressAt_.x, mouse.x), std::min(pressAt_.y, mouse.y));
        const ImVec2 hi(std::max(pressAt_.x, mouse.x), std::max(pressAt_.y, mouse.y));
        if (moved_) {
            dl->AddRectFilled(lo, hi, kMarqueeFill);
            dl->AddRect(lo, hi, kMarquee, 0.0f, 0, 1.4f);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!moved_) {
                // A click on empty space clears, unless it was additive.
                if (!pressAdditive_)
                    selection.Clear();
            } else {
                const std::vector<u32> inside = edit::PickInRect(picks_, lo, hi);
                if (pressAdditive_)
                    selection.AddAll(inside);
                else
                    selection.SetAll(inside);
            }
            drag_ = Drag::None;
            moved_ = false;
        }
    }
}

// ---- The frame --------------------------------------------------------------

void NodeOverlay::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    model::Actor* actor = app.Playback().FocusActor();

    // Cleared whatever happens: the scene holds what the host last put in it,
    // so a workspace left behind would leave its rig standing in the viewport.
    app.Service().Scene().Overlay().Clear();

    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Nodes || !tree || !actor) {
        if (drag_ != Drag::None) {
            CancelDrag();
            drag_ = Drag::None;
        }
        tools::ResetGizmo();
        hovered_ = kNoNode;
        wantsMouse_ = false;
        points_.clear();
        byNode_.clear();
        picks_.clear();
        shapeFrames_.clear();
        return;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    Project(*tree, *actor);

    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it: the workspace
    // claims the left button for the marquee, and Alt is the way to use it as
    // the camera's anyway. Orbit (right), pan (middle) and the wheel are never
    // claimed at all, which is why the camera is still fully usable from inside
    // a selection (§7.1).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;

    // The background draw list, so the markers sit under every panel and over
    // the scene without the renderer knowing about them.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    DrawMarkers(dl, *tree, *session);
    SubmitShapes(*tree, *session);

    const bool gizmoOwns = RunGizmo(dl, *tree, *session, blocked);
    if (!gizmoOwns || drag_ == Drag::Screen || drag_ == Drag::Marquee)
        Interact(dl, *tree, *session, blocked || (gizmoOwns && drag_ == Drag::None));
    else
        hovered_ = kNoNode;

    wantsMouse_ = !blocked;
}

} // namespace whiteout::flakes

#include "ui/node_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/node_commands.h"
#include "edit/node_pick.h"
#include "edit/node_shapes.h"
#include "imgui_gizmo.h"
#include "io/mdx_model_adapter.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/node_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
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
// `kHovered` here is the POINTER's vocabulary — what Link and Create are
// waiting for — and it is the same cream a hovered node wears, which is not a
// coincidence: both mean "this is what you are pointing at".
constexpr ImU32 kHovered = IM_COL32(255, 242, 170, 255);
constexpr ImU32 kLabel = IM_COL32(226, 228, 236, 235);
constexpr ImU32 kMarquee = IM_COL32(255, 200, 90, 220);
constexpr ImU32 kMarqueeFill = IM_COL32(255, 200, 90, 40);
constexpr ImU32 kRefused = IM_COL32(255, 115, 90, 255);
constexpr ImU32 kHintPlate = IM_COL32(18, 22, 28, 215);


/// What to call a node in a sentence: its name, or its kind where the model
/// never gave it one. Half the nodes in a Warcraft III rig are unnamed.
const char* NameOrKind(const wem::Node& node) {
    return node.name.empty() ? wem::ToString(node.kind) : node.name.c_str();
}

/// Where a node hangs off and what hangs off it, for the hover plate's quieter
/// second line (§5) — R§12's relationship overlay, in one line and without a
/// panel.
void HoverRelation(const wem::NodeTree& tree, u32 node, char* out, usize size) {
    const wem::Node& here = tree.nodes[node];
    const char* parent = here.parent < tree.size()
                             ? NameOrKind(tree.nodes[here.parent])
                             : i18n::tr("edit.panel.parent.root");
    const usize kids = tree.children(node).size();
    // A leaf says only where it hangs off. "0 children" is a fact nobody
    // needed, in eleven languages.
    if (kids == 0)
        std::snprintf(out, size, "%s", parent);
    else if (kids == 1)
        std::snprintf(out, size, i18n::tr("edit.hover.child"), parent);
    else
        std::snprintf(out, size, i18n::tr("edit.hover.children"), parent,
                      static_cast<int>(kids));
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

/// The node Create has in hand, appended to the tree for one frame's drawing
/// and taken back out when that frame is done with it, so that nothing outside
/// it — the journal, a rebuild, an undo, the panels — sees a node that does not
/// exist yet.
class DraftInTree {
public:
    DraftInTree(wem::NodeTree& tree, const wem::Node* draft) : tree_(tree) {
        if (draft)
            index_ = tree.add(*draft);
    }
    ~DraftInTree() {
        if (index_ == kNoNode)
            return;
        tree_.nodes.pop_back();
        tree_.invalidateHierarchy();
    }
    DraftInTree(const DraftInTree&) = delete;
    DraftInTree& operator=(const DraftInTree&) = delete;

    u32 Index() const {
        return index_;
    }

private:
    wem::NodeTree& tree_;
    u32 index_ = kNoNode;
};

std::vector<u32> DragRootsOf(const wem::NodeTree& tree, const edit::NodeSelection& selection) {
    return edit::DragRoots(tree, selection.Nodes());
}

edit::KeyTool KeyToolOf(edit::TransformTool tool) {
    switch (tool) {
    case edit::TransformTool::Rotate:
        return edit::KeyTool::Rotate;
    case edit::TransformTool::Scale:
        return edit::KeyTool::Scale;
    default:
        return edit::KeyTool::Move;
    }
}

const char* ChannelWordKey(u8 kind) {
    switch (kind) {
    case edit::kTrsRotation:
        return "timeline.channel.rotation";
    case edit::kTrsScale:
        return "timeline.channel.scale";
    default:
        return "timeline.channel.translation";
    }
}

} // namespace

NodeOverlay::NodeOverlay(UiContext& ctx) : ctx_(ctx) {}

// ---- Projection -------------------------------------------------------------

void NodeOverlay::Project(const wem::NodeTree& tree, const model::Actor& actor) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::NodeViewOptions& view = session->View();
    const Matrix44f toRender = edit::DocumentToRender(actor.worldTransform, actor.worldScale,
                                                     session->Document().space);

    // In Animations a node stands where the pose at the playhead puts it:
    // `T(pivot) · PoseAt`, the renderer's own node frame, which is `worldBind`
    // at rest (EDIT_MODE_ANIMATIONS_DESIGN.md §4.3).
    const edit::NodePose* pose = animating_ ? &PoseAtPlayhead(*session, actor) : nullptr;

    // Skin's Focus node is the heat bone (EDIT_MODE_SKIN_DESIGN.md §2.6): its
    // selection is the skin's, and the node selection standing behind it is one
    // the user never made in this workspace. One bone, so `Set`.
    edit::NodeSelection skinFocus;
    if (skinning_ && session->PrimaryBone() < tree.size())
        skinFocus.Set(session->PrimaryBone());
    const edit::NodeSelection& focus = skinning_ ? skinFocus : session->Selection();

    // The tiers, before anything reads one (§4). Twice: the drawn picture
    // answers to the pointer, the hit areas do not.
    edit::ComputeEmphasis(tree, focus, hovered_, view, &emphasisDraw_);
    edit::ComputeEmphasis(tree, focus, kNoNode, view, &emphasisPick_);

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
        point.frame = (pose && i < pose->frame.size() ? pose->frame[i]
                                                      : wem::ToMatrix(tree.worldBind(i))) *
                      toRender;
        point.world = RowOf(point.frame, 3);
        point.unit = std::max(
            tools::WorldSizeForPixels(camera_, point.world,
                                      ui::kNodeMarkerPixels * std::max(view.markerScale, 0.1f)),
            1e-4f);
        point.onScreen = tools::WorldToScreen(camera_, point.world, &point.screen, &point.depth);
        // Isolate reads the PICK tier, so what the mode hides is what the
        // selection says and not what the pointer happens to be over.
        point.visible = edit::KindVisible(view, node.kind) && !view.hidden.Contains(i) &&
                        !edit::IsolatedAway(view, emphasisPick_[i]);
        point.emphasis = emphasisDraw_[i];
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
        // A FROZEN node is drawn — greyed — and cannot be picked (§3.2); a
        // hidden one is already out through `visible`.
        pick.pickable = point.onScreen && point.visible && !view.frozen.Contains(point.node);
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

void NodeOverlay::UpdateAnimMarks(const edit::EditSession& session, u32 nodes) {
    const edit::PoseTime when = ctx_.app.Edit().PlayheadTime();
    const AnimMarkKey key{&session, session.Generation(), when.clip, true};
    if (!(key == animMarkKey_)) {
        if (allNodes_.size() != nodes) {
            allNodes_.resize(nodes);
            for (u32 i = 0; i < nodes; ++i)
                allNodes_[i] = i;
        }
        keyColumns_ = edit::BuildTrackColumns(session.Document(), session.ModelIndex(), when.clip,
                                              allNodes_, edit::kTrsAll);
        channelMask_ = edit::TrsChannelMasks(keyColumns_, nodes);
        animMarkKey_ = key;
    }
    keyedNow_ = edit::KeyedAt(keyColumns_, nodes, when.ms);
}

const edit::NodePose& NodeOverlay::PoseAtPlayhead(const edit::EditSession& session,
                                                   const model::Actor&) {
    const edit::PoseTime when = ctx_.app.Edit().PlayheadTime();
    const PoseKey key{&session, session.Generation(), when.clip, when.ms, when.globalMs, true};
    if (!(key == poseKey_)) {
        pose_ = edit::PoseNodes(session.Document(), session.ModelIndex(), when);
        poseKey_ = key;
    }
    return pose_;
}

// ---- Drawing ----------------------------------------------------------------

namespace {

/// §10.5: three ticks under a marker for T, R and S, and a ring around it when
/// the node keys the playhead.
///
/// Nothing at all for a node this clip does not animate, which is the mark
/// that carries most of the information: an empty pivot says "this one is
/// still". A channel the clip does not key leaves its SLOT empty rather than
/// drawing a faint one, so T is told from S by where the tick sits and the
/// quiet nodes stay quiet.
///
/// @p keyedNow is decided by the caller, and it is deliberately not every node
/// that keys the playhead: a Warcraft III clip keys most of the rig at time
/// zero, so a ring on all of them was a rig wearing a chainmail of circles and
/// saying nothing. It belongs to the nodes being worked on, where it answers
/// the question Set Key is about to ask.
void DrawAnimMarks(ImDrawList* dl, ImVec2 at, f32 size, ImU32 col, u8 channels, bool keyedNow) {
    if (keyedNow)
        dl->AddCircle(at, size + 4.0f, col, 16, 1.6f);
    if (channels == 0)
        return;
    constexpr f32 kTickW = 2.0f;
    constexpr f32 kTickH = 4.0f;
    constexpr f32 kGap = 2.0f;
    const f32 span = kTickW * 3.0f + kGap * 2.0f;
    const f32 top = at.y + size + 3.0f;
    const u8 bits[3] = {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale};
    for (i32 i = 0; i < 3; ++i) {
        if ((channels & bits[i]) == 0)
            continue;
        const f32 x = at.x - span * 0.5f + static_cast<f32>(i) * (kTickW + kGap);
        dl->AddRectFilled(ImVec2(x, top), ImVec2(x + kTickW, top + kTickH), col);
    }
}

} // namespace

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
        const bool isFrozen = view.frozen.Contains(point.node);
        // The symbol takes its state's colour where it is in one, exactly as
        // the 3D bodies do, and its kind's where it is not.
        const ImU32 col = edit::NodeStateColorRgba(node, point.emphasis, isSelected,
                                                   hovered_ == point.node, isFrozen);

        const ImVec2 c = point.screen;
        // Bones, helpers, attachments, collision shapes, cameras and the two
        // Warcraft III emitters with an area of their own are 3D bodies in the
        // scene (node_shapes.h) and are deliberately absent here. What is left
        // is the kinds whose marker is a SYMBOL rather than a shape: a symbol
        // drawn in perspective is a worse symbol, and a light is not a volume
        // in the model the way a collider is. Every other emitter system wears
        // its family's glyph.
        const bool hasBody = node.kind == wem::NodeKind::Wc3ParticleEmitter2 ||
                             node.kind == wem::NodeKind::Wc3RibbonEmitter ||
                             node.kind == wem::NodeKind::Camera;
        if (!hasBody)
            ui::DrawNodeSymbol(dl, node.kind, c, size, col);
        // The attenuation ring is drawn at the light's REAL world radius, so
        // eight lights are eight circles across the whole viewport,
        // permanently. Under `Focused` it belongs to the lights the user is
        // working near and nowhere else (§3).
        const bool ringShown = view.detail == edit::NodeDetail::All ||
                               (!isFrozen && point.emphasis != edit::NodeEmphasis::Rest);
        if (const auto* light = std::get_if<wem::LightPayload>(&node.payload);
            ringShown && light && light->attenuationEnd > 0.0f)
            StrokeCircle(dl, camera_, point.world, camera_.right, camera_.up, light->attenuationEnd,
                         WithAlpha(col, 0.45f), 1.1f);

        // §10.5's two marks, in the Animations workspace and under the same
        // rule as the light's ring: a rig's worth of ticks is not a picture.
        // The ring narrows further, to the FOCUS tier — the selection and what
        // the pointer is on — for the reason `DrawAnimMarks` gives.
        if (animating_ && ringShown && point.node < channelMask_.size())
            DrawAnimMarks(dl, c, size, col, channelMask_[point.node],
                          point.emphasis == edit::NodeEmphasis::Focus &&
                              keyedNow_[point.node] != 0);

        if (view.showLabels && !node.name.empty())
            dl->AddText(ImVec2(c.x + size + 3.0f, c.y - ImGui::GetTextLineHeight() * 0.5f),
                        isSelected ? col : kLabel, node.name.c_str());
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
        frame.frozen = view.frozen.Contains(point.node);
        frame.emphasis = point.emphasis;
        // The two tiers disagree exactly where the POINTER is the only reason
        // this node is lit, which is what the builder must not turn into a hit
        // area (§5).
        frame.hoverPromoted = emphasisPick_[point.node] != point.emphasis;
        shapeFrames_.push_back(frame);
    }
    bodyEdges_.clear();
    edit::CameraShapeContext cameras;
    cameras.convention = edit::CameraConventionOf(session.Profile());
    cameras.aspect = camera_.size.x / camera_.size.y;
    edit::BuildNodeShapes(tree, shapeFrames_, session.Selection(), hovered_, view, overlay,
                          &bodyEdges_, cameras);

    // The picker's copy, on the screen. An edge with an end behind the eye is
    // dropped rather than clipped: it is a stroke nobody can see whole, and a
    // clipped projection is where a stray segment across the view comes from.
    bodyPicks_.clear();
    bodyPicks_.reserve(bodyEdges_.size());
    for (const edit::NodeBodyEdge& edge : bodyEdges_) {
        // A frozen collider is still drawn, so its wireframe is still here —
        // and it must not be clickable (§3.2). The markers' own filter is on
        // `pick.pickable`; a body has no such field, so it is dropped.
        if (view.frozen.Contains(edge.node))
            continue;
        edit::PickSegment pick;
        pick.node = edge.node;
        if (tools::WorldToScreen(camera_, edge.a, &pick.a) &&
            tools::WorldToScreen(camera_, edge.b, &pick.b))
            bodyPicks_.push_back(pick);
    }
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
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->MarkWritten();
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

// ---- The Animations workspace's key drag -------------------------------------

std::string NodeOverlay::KeyRefusalText(const edit::EditSession& session, edit::KeyTool tool) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return {};
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const u8 kind = edit::KindOf(tool);
    for (const u32 node : DragRootsOf(*tree, session.Selection())) {
        const edit::KeyGate gate = edit::CanKey(document, model, clip, node, kind);
        char line[320];
        switch (gate.refusal) {
        case edit::KeyRefusal::None:
            continue;
        case edit::KeyRefusal::NoAnimation:
            return i18n::tr("timeline.refused.no_animation");
        case edit::KeyRefusal::Camera:
            return i18n::tr("timeline.refused.camera");
        case edit::KeyRefusal::OnGlobalLoop:
            std::snprintf(line, sizeof(line), i18n::tr("timeline.refused.global"),
                          i18n::tr(ChannelWordKey(kind)), document.clips[gate.loop].name.c_str());
            return line;
        case edit::KeyRefusal::OnAnimations:
            std::snprintf(line, sizeof(line), i18n::tr("timeline.refused.sequence"),
                          i18n::tr(ChannelWordKey(kind)));
            return line;
        }
    }
    return {};
}

bool NodeOverlay::RunKeyGizmo(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                              bool blocked) {
    const u32 primary = session.Selection().Primary();
    if (primary >= tree.size() || !points_[byNode_[primary]].onScreen)
        return false;
    // Nothing edits while the animation plays: the gizmo is hidden (§4.5).
    if (ctx_.app.Edit().TimelinePlaying())
        return false;

    const edit::TransformOptions& opts = session.Gizmo();
    const edit::KeyTool tool = KeyToolOf(opts.tool);
    const NodePoint& anchor = points_[byNode_[primary]];
    const std::string refusal = keyDragging_ ? std::string() : KeyRefusalText(session, tool);

    // Scale is along the node's own axes whatever Space says (§5.2).
    tools::GizmoFrame frame;
    frame.origin = anchor.world;
    const edit::TransformSpace space =
        tool == edit::KeyTool::Scale ? edit::TransformSpace::Local : opts.space;
    if (space == edit::TransformSpace::Local) {
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(anchor.frame, a);
    } else if (space == edit::TransformSpace::Parent) {
        // The parent as it is posed now, which is what a child turns with.
        const u32 parent = tree.nodes[primary].parent;
        if (parent < tree.size())
            for (i32 a = 0; a < 3; ++a)
                frame.axis[a] = AxisOf(points_[byNode_[parent]].frame, a);
    }

    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.mode = tool == edit::KeyTool::Rotate  ? tools::GizmoMode::Rotate
                   : tool == edit::KeyTool::Scale ? tools::GizmoMode::Scale
                                                  : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
    if (opts.snapScale != invert)
        options.scaleSnap = std::max(opts.scaleStepPct, 1.0f) / 100.0f;
    options.dimmed = !refusal.empty();
    options.inputEnabled = !blocked && (drag_ == Drag::None || drag_ == Drag::Gizmo);

    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
    if (!refusal.empty()) {
        // Refused before the drag rather than after: the gizmo is dimmed, does
        // not grab, and says why (§5.7).
        const ImVec2 at(anchor.screen.x + 14.0f, anchor.screen.y + 14.0f);
        const ImVec2 size = ImGui::CalcTextSize(refusal.c_str());
        dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f),
                          kHintPlate, 3.0f);
        dl->AddText(at, kRefused, refusal.c_str());
        return result.hovered;
    }
    if (result.began) {
        drag_ = Drag::Gizmo;
        moved_ = false;
        BeginKeyDrag(session, tool);
    }
    if (drag_ == Drag::Gizmo && keyDragging_) {
        if (result.changed) {
            moved_ = true;
            ApplyKeyDrag(session, result.delta, result.scale);
        }
        if (result.ended) {
            EndKeyDrag(session);
            drag_ = Drag::None;
        }
    }
    return result.hovered || result.dragging;
}

void NodeOverlay::BeginKeyDrag(edit::EditSession& session, edit::KeyTool tool) {
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    docToRender_ = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space)
                         : Matrix44f::identity();
    renderToDoc_ = Matrix44f::inverse(docToRender_);
    keyTool_ = tool;
    dragRoots_ = DragRootsOf(*tree, session.Selection());

    // Captured on the press, detached for the first edit (§1.5), and each
    // frame writes over that base rather than over the last frame (§5.4).
    keyDrag_ = edit::BeginKeyDrag(document, model, session.Timeline().clip);
    session.MarkWritten();
    // The pose on the press: what the drag's total delta is measured from.
    const edit::NodePose pose = edit::PoseNodes(document, model, ctx_.app.Edit().PlayheadTime());
    const u8 kind = edit::KindOf(tool);
    keyFrames_.clear();
    keyBefore_.clear();
    for (const u32 node : dragRoots_) {
        const edit::NodeSolveFrame at = edit::SolveFrameOf(*tree, pose, node);
        keyFrames_.push_back(at);
        std::vector<u8> before(kind == edit::kTrsRotation ? sizeof(Quaternion) : sizeof(Vector3f));
        if (kind == edit::kTrsRotation)
            std::memcpy(before.data(), &at.r, sizeof(Quaternion));
        else
            std::memcpy(before.data(), kind == edit::kTrsScale ? &at.s : &at.t, sizeof(Vector3f));
        keyBefore_.push_back(std::move(before));
    }
    // The live mesh follows the roots (§5.5).
    ctx_.liveMesh.Begin(ctx_.app, session, dragRoots_);
    keyDragging_ = true;
}

void NodeOverlay::ApplyKeyDrag(edit::EditSession& session, const Matrix44f& delta, const Vector3f& factors) {
    if (!keyDragging_)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::ResetKeyDrag(document, model, keyDrag_);
    // The drag is a world delta in RENDER space; the keys are the document's.
    const Matrix44f inDocument = docToRender_ * delta * renderToDoc_;
    const u8 kind = edit::KindOf(keyTool_);
    const u32 ms = session.Timeline().ms;
    for (usize i = 0; i < dragRoots_.size(); ++i) {
        const std::vector<u8> value = edit::SolveKey(keyFrames_[i], keyTool_, inDocument, factors);
        edit::WriteKey(document, model, keyDrag_.clip, dragRoots_[i], kind, ms, value, keyBefore_[i]);
    }
    session.MarkWritten();
    // The markers' own pose, so mesh and markers agree.
    if (const model::Actor* actor = ctx_.app.Playback().FocusActor())
        ctx_.liveMesh.Write(ctx_.app, session, PoseAtPlayhead(session, *actor));
}

void NodeOverlay::EndKeyDrag(edit::EditSession& session) {
    if (!keyDragging_)
        return;
    if (moved_) {
        session.Commit(edit::DiffClips(session.Document(), session.ModelIndex(), keyDrag_.before));
    } else {
        edit::CancelKeyDrag(session.Document(), session.ModelIndex(), keyDrag_);
        ctx_.liveMesh.Clear(ctx_.app);
    }
    session.MarkWritten();
    // The mesh keeps the drag's pose until the rebuild takes over (§5.5): held
    // at the generation after the release's own write, or the next frame would
    // take that write for a newer edit and let them go.
    if (moved_)
        ctx_.liveMesh.Hold(session, ctx_.app.Edit().PlayheadTime());
    keyDragging_ = false;
    keyDrag_ = {};
    keyFrames_.clear();
    keyBefore_.clear();
    dragRoots_.clear();
    moved_ = false;
}

void NodeOverlay::CancelKeyDrag(edit::EditSession& session) {
    if (keyDragging_) {
        edit::CancelKeyDrag(session.Document(), session.ModelIndex(), keyDrag_);
        session.MarkWritten();
    }
    ctx_.liveMesh.Clear(ctx_.app);
    keyDragging_ = false;
    keyDrag_ = {};
    keyFrames_.clear();
    keyBefore_.clear();
    dragRoots_.clear();
    moved_ = false;
}

// ---- Markers, marquee and the drag-move -------------------------------------

void NodeOverlay::Interact(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                           bool blocked) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    edit::NodeSelection& selection = session.Selection();

    if (drag_ == Drag::None && !blocked) {
        // A frame with no pointer answers `kNoNode` here: `PickAt` tests for
        // one itself, because the miss is not free — see `Aimed` in
        // node_pick.cpp.
        hovered_ = edit::PickAt(picks_, bodyPicks_, mouse, ui::kNodePickRadius,
                                ui::kNodeLinkPickRadius, ui::kNodeBodyPickRadius);
        // §5: what the pointer is on, in words and in the cursor. The name is
        // drawn whatever `showLabels` says — one plate under the pointer is not
        // the clutter a label on every node is, and it is the answer to the
        // question the pointer is asking. In the hover cream the node itself
        // is now wearing, so the plate and the thing it names read as one.
        //
        // The hand is most of why picking felt unresponsive before the click
        // landed: Link's pick already sets it and the ordinary path did not.
        if (hovered_ != kNoNode) {
            char relation[192];
            HoverRelation(tree, hovered_, relation, sizeof(relation));
            DrawPointerHint(dl, NameOrKind(tree.nodes[hovered_]), kHovered, relation);
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    } else if (drag_ != Drag::None) {
        hovered_ = kNoNode;
    }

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
            const bool moving = session.Gizmo().tool == edit::TransformTool::Move && !selection.Empty();
            // In Animations it writes translation keys, when they can be written.
            const bool keys = animating_ && !ctx_.app.Edit().TimelinePlaying() &&
                              KeyRefusalText(session, edit::KeyTool::Move).empty();
            if (moving && (!animating_ || keys)) {
                drag_ = Drag::Screen;
                if (animating_)
                    BeginKeyDrag(session, edit::KeyTool::Move);
                else
                    BeginDrag(tree, session);
                lastScreenDelta_ = Vector3f{0, 0, 0};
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
            if (!animating_) {
                ApplyDrag(tree, Matrix44f::translation(d));
            } else if (d != lastScreenDelta_) {
                lastScreenDelta_ = d;
                ApplyKeyDrag(session, Matrix44f::translation(d), Vector3f{1, 1, 1});
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (animating_)
                EndKeyDrag(session);
            else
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

// ---- Link's pick ------------------------------------------------------------

void NodeOverlay::BeginLinkPick() {
    linkSession_ = ctx_.app.Edit().Session();
    linkPick_ = linkSession_ != nullptr;
    create_.Disarm();
}

void NodeOverlay::BeginCreate(edit::CreateTool tool) {
    linkPick_ = false;
    create_.Arm(tool, ctx_.app.Edit().Session());
}

void NodeOverlay::DrawPointerHint(ImDrawList* dl, const char* text, ImU32 col,
                                  const char* second) const {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // On a plate: the words sit over the model, and a textured mesh is the
    // worst background a line of text can have.
    const ImVec2 at(mouse.x + 16.0f, mouse.y + 14.0f);
    const ImVec2 first = ImGui::CalcTextSize(text);
    const ImVec2 under = second ? ImGui::CalcTextSize(second) : ImVec2(0.0f, 0.0f);
    const ImVec2 extent(std::max(first.x, under.x), first.y + under.y);
    dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f),
                      ImVec2(at.x + extent.x + 4.0f, at.y + extent.y + 2.0f), kHintPlate, 3.0f);
    dl->AddText(at, col, text);
    if (second)
        dl->AddText(ImVec2(at.x, at.y + first.y), kLabel, second);
}

void NodeOverlay::PickParent(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                             bool blocked) {
    const ImGuiIO& io = ImGui::GetIO();
    hovered_ = kNoNode;
    if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        linkPick_ = false;
        return;
    }
    // No pointer at all (a headless capture) is nothing to band to.
    if (blocked || !ImGui::IsMousePosValid())
        return;

    const ImVec2 mouse = io.MousePos;
    const u32 pick = edit::PickAt(picks_, bodyPicks_, mouse, ui::kNodePickRadius,
                                  ui::kNodeLinkPickRadius, ui::kNodeBodyPickRadius);
    const bool fits = pick != kNoNode && edit::CanLinkTo(tree, session.Selection().Nodes(), pick);
    // Only a node the selection can hang off lights up; the one it cannot is
    // said in words beside the pointer instead.
    if (fits)
        hovered_ = pick;

    // The rubber band 3ds Max draws: from the node being linked to the pointer.
    const u32 primary = session.Selection().Primary();
    if (primary < tree.size() && points_[byNode_[primary]].onScreen)
        dl->AddLine(points_[byNode_[primary]].screen, mouse, kMarquee, 1.5f);

    char hint[192];
    if (fits) {
        const wem::Node& target = tree.nodes[pick];
        std::snprintf(hint, sizeof(hint), i18n::tr("edit.link.to"),
                      target.name.empty() ? wem::ToString(target.kind) : target.name.c_str());
    } else {
        std::snprintf(hint, sizeof(hint), "%s",
                      i18n::tr(pick != kNoNode ? "edit.link.refused" : "edit.link.pick"));
    }
    DrawPointerHint(dl, hint, fits ? kHovered : (pick != kNoNode ? kRefused : kLabel));
    ImGui::SetMouseCursor(fits ? ImGuiMouseCursor_Hand
                               : (pick != kNoNode ? ImGuiMouseCursor_NotAllowed
                                                  : ImGuiMouseCursor_Arrow));

    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    // A refused node keeps the pick up, so the next click can be the right
    // one; empty space is "never mind".
    if (fits) {
        session.LinkSelected(pick);
        hovered_ = kNoNode;
        linkPick_ = false;
    } else if (pick == kNoNode) {
        linkPick_ = false;
    }
}

// ---- Framing ----------------------------------------------------------------

void NodeOverlay::FrameSelection() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // Nothing selected frames the lot, as the Mesh workspace's Z does.
    if (session->Selection().Empty())
        FrameAll();
    else
        FrameNodes(session->Selection().Nodes());
}

void NodeOverlay::FrameAll() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree)
        return;
    // What the view SHOWS: a rig whose bones are hidden frames on what is left,
    // which is the answer a user who has just hidden something expects.
    std::vector<u32> shown;
    for (u32 i = 0; i < tree->size(); ++i)
        if (edit::KindVisible(session->View(), tree->nodes[i].kind) &&
            !session->View().hidden.Contains(i))
            shown.push_back(i);
    FrameNodes(shown);
}

void NodeOverlay::FrameNodes(const std::vector<u32>& nodes) {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const model::Actor* actor = app.Playback().FocusActor();
    if (!tree || !actor || nodes.empty())
        return;
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                      session->Document().space);
    constexpr f32 kBig = std::numeric_limits<f32>::max();
    Vector3f lo{kBig, kBig, kBig};
    Vector3f hi = -lo;
    Vector3f allLo = lo;
    Vector3f allHi = hi;
    bool any = false;
    const auto grow = [](Vector3f& low, Vector3f& high, const Vector3f& p) {
        low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    };
    for (u32 i = 0; i < tree->size(); ++i)
        grow(allLo, allHi, RowOf(wem::ToMatrix(tree->worldBind(i)) * toRender, 3));
    for (const u32 node : nodes) {
        if (node >= tree->size())
            continue;
        grow(lo, hi, RowOf(wem::ToMatrix(tree->worldBind(node)) * toRender, 3));
        any = true;
    }
    if (!any)
        return;
    // A node is a point, and a chain of them is a line: the box is empty on at
    // least one axis whatever is framed. Padding by a fraction of the WHOLE rig
    // is what makes framing one bone land where framing a handful of them does,
    // instead of at the camera's minimum distance.
    const f32 pad = std::max(0.05f * (allHi - allLo).length(), 1e-3f);
    lo = Vector3f{lo.x - pad, lo.y - pad, lo.z - pad};
    hi = Vector3f{hi.x + pad, hi.y + pad, hi.z + pad};
    ui::FrameWorldBounds(app, lo, hi);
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

    // Overrides held past a release (§5.5): the rebuild's new actor never had
    // them, and an undo, a playhead move or leaving the workspace means they
    // no longer show the document. Whoever's drag wrote them.
    ctx_.liveMesh.Tick(app, session, state.workspace == Workspace::Animations && state.mode == ViewerMode::Edit);

    // Another document's buffer, or none: a pick waiting for a parent belongs
    // to the selection it was begun on.
    if (session != linkSession_)
        linkPick_ = false;

    // Skin draws the rig too — bones only, and in x-ray, because a rig is
    // inside the mesh it drives (EDIT_MODE_SKIN_DESIGN.md §2.2).
    const bool shown = state.workspace == Workspace::Nodes ||
                       state.workspace == Workspace::Animations ||
                       state.workspace == Workspace::Skin;
    if (state.mode != ViewerMode::Edit || !shown || !tree || !actor) {
        // A key drag has written the document; it goes back to the press.
        if (keyDragging_ && session)
            CancelKeyDrag(*session);
        keyDragging_ = false;
        if (drag_ != Drag::None) {
            CancelDrag();
            drag_ = Drag::None;
        }
        tools::ResetGizmo();
        hovered_ = kNoNode;
        wantsMouse_ = false;
        linkPick_ = false;
        create_.Disarm();
        points_.clear();
        byNode_.clear();
        picks_.clear();
        shapeFrames_.clear();
        bodyEdges_.clear();
        bodyPicks_.clear();
        poseKey_ = {};
        animMarkKey_ = {};
        animating_ = false;
        blockedByHost_ = false;
        return;
    }
    // Animations keys instead of editing the rest, and has no Create and no
    // Link (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3). A drag the workspace changed
    // under ends where it is.
    skinning_ = state.workspace == Workspace::Skin;
    const bool animating = state.workspace == Workspace::Animations;
    if (animating != animating_) {
        if (keyDragging_)
            CancelKeyDrag(*session);
        else if (drag_ == Drag::Gizmo || drag_ == Drag::Screen)
            EndDrag(*tree, *session);
        drag_ = Drag::None;
        tools::ResetGizmo();
    }
    animating_ = animating;
    if (animating_) {
        UpdateAnimMarks(*session, tree->size());
        create_.Disarm();
        linkPick_ = false;
        // Esc takes a key drag back to the press (§5.4).
        if (keyDragging_ && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            CancelKeyDrag(*session);
            drag_ = Drag::None;
            tools::ResetGizmo();
        }
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);

    ImGuiIO& io = ImGui::GetIO();
    // Alt+left falls through to the camera, which pans with it: the workspace
    // claims the left button for the marquee, and Alt is the way to use it as
    // the camera's anyway. Orbit (right), pan (middle) and the wheel are never
    // claimed at all, which is why the camera is still fully usable from inside
    // a selection (§7.1).
    const bool blocked = io.WantCaptureMouse || io.KeyAlt || blockedByHost_;
    blockedByHost_ = false;

    // Create first: a click can finish a node, and the node in hand is drawn
    // where this frame's pointer put it.
    if (create_.Armed()) {
        linkPick_ = false;
        hovered_ = kNoNode;
        const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                         session->Document().space);
        create_.Frame(*tree, *session, camera_, Matrix44f::inverse(toRender), blocked);
    }
    const DraftInTree draft(*tree, create_.Shown());

    Project(*tree, *actor);
    if (draft.Index() != kNoNode) {
        // Shown whatever the Display group hides, and lit: it is what the
        // pointer is holding.
        points_[byNode_[draft.Index()]].visible = true;
        hovered_ = draft.Index();
    }

    // The background draw list, so the markers sit under every panel and over
    // the scene without the renderer knowing about them.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    DrawMarkers(dl, *tree, *session);
    SubmitShapes(*tree, *session);

    // The Skin workspace draws the rig but does not work it: its left button is
    // the skin overlay's (EDIT_MODE_SKIN_DESIGN.md §2.6), and the transform
    // gizmo here writes a node's REST transform — an edit this workspace never
    // means to make. The Pose tool moves bones through its own overrides (§11.2),
    // which is SK3's.
    if (state.workspace == Workspace::Skin) {
        hovered_ = kNoNode;
        tools::ResetGizmo();
        wantsMouse_ = false;
        return;
    }

    if (create_.Armed()) {
        // In place of the gizmo and the picking, as Link's pick is: a click in
        // the view means "here".
        tools::ResetGizmo();
        hovered_ = kNoNode;
        if (!blocked && ImGui::IsMousePosValid())
            DrawPointerHint(dl, i18n::tr(create_.StepKey()), kHovered,
                            i18n::tr(create_.RightClickKey()));
        wantsMouse_ = !blocked;
        return;
    }

    if (linkPick_ && session->Selection().Empty())
        linkPick_ = false;
    if (linkPick_) {
        // Pressed from the ribbon, never mid-drag, so there is nothing to
        // cancel — only the gizmo's hover, which it would otherwise keep.
        tools::ResetGizmo();
        PickParent(dl, *tree, *session, blocked);
        wantsMouse_ = !blocked;
        return;
    }

    const bool gizmoOwns = animating_ ? RunKeyGizmo(dl, *tree, *session, blocked)
                                      : RunGizmo(dl, *tree, *session, blocked);
    if (!gizmoOwns || drag_ == Drag::Screen || drag_ == Drag::Marquee)
        Interact(dl, *tree, *session, blocked || (gizmoOwns && drag_ == Drag::None));
    else
        hovered_ = kNoNode;

    wantsMouse_ = !blocked;
}

} // namespace whiteout::flakes

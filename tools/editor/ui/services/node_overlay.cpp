#include "ui/hotkeys.h"
#include "ui/services/node_overlay.h"
#include "ui/services/rig_words.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "edit/anim_tween.h"
#include "edit/bone_reduce_tool.h"
#include "edit/camera_animate.h"
#include "edit/commands/command_registry.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_selection.h"
#include "edit/ghost_outline.h"
#include "edit/ik_goals.h"
#include "edit/key_reduce_tool.h"
#include "edit/node_commands.h"
#include "edit/node_limbs.h"
#include "edit/node_pick.h"
#include "edit/node_shapes.h"
#include "edit/pose_stage_edits.h"
#include "edit/rig_edits.h"
#include "edit/select_combine.h"
#include "edit/skin_edits.h"
#include "edit/skin_motion.h"
#include "edit/skin_pose.h"
#include "edit/timeline_state.h"
#include "edit/tpose_edits.h"
#include "edit/twist_shares.h"
#include "edit/viewport_profile.h"
#include "edit/wheel_commands.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "io/mdx_model_adapter.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/node_glyphs.h"
#include "ui/text_layout.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/profile.h>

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
// The POINTER's vocabulary — what Link and Create are waiting for — is the
// colour a hovered node wears (`ui::PointerWaiting`), which is not a
// coincidence: both mean "this is what you are pointing at".
constexpr ImU32 kLabel = IM_COL32(226, 228, 236, 235);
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
        i18n::Format(out, size, "edit.hover.children", parent, static_cast<int>(kids));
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

/// Where a light reaches: an omni's attenuation ring, a spot's falloff cone out
/// to it, a directional light's aim. Both of those shine down their node's -Z,
/// as the renderer lights them (`M3ModelAdapter::EvaluateLights`). @p docScale
/// takes a document length to render space: 100 under StarCraft II, where a
/// light reaches a fraction of a unit.
void DrawLightReach(ImDrawList* dl, const tools::CameraProjection& cam, const Matrix44f& frame, f32 unit,
                    const wem::LightPayload& light, f32 docScale, ImU32 col) {
    const Vector3f centre = RowOf(frame, 3);
    // A game light's range is its record's, sized by the node it rides on
    // (`M3ModelAdapter::EvaluateLights`).
    const f32 axis = std::max({RowOf(frame, 0).length(), RowOf(frame, 1).length(), RowOf(frame, 2).length()});
    const f32 reach = light.sc2 ? light.sc2->decay.initValue * axis : light.attenuationEnd * docScale;
    if (light.kind != wem::LightKind::Spot && light.kind != wem::LightKind::Directional) {
        if (reach > 0.0f)
            StrokeCircle(dl, cam, centre, cam.right, cam.up, reach, col, 1.1f);
        return;
    }
    const Vector3f aim = AxisOf(frame, 2) * -1.0f;
    ImVec2 from, to;
    if (!tools::WorldToScreen(cam, centre, &from))
        return;
    if (light.kind == wem::LightKind::Directional) {
        // It reaches everywhere, so an arrow a few markers long.
        if (!tools::WorldToScreen(cam, centre + aim * (unit * 6.0f), &to))
            return;
        dl->AddLine(from, to, col, 1.4f);
        const f32 dx = to.x - from.x, dy = to.y - from.y;
        const f32 length = std::sqrt(dx * dx + dy * dy);
        if (length > 1.0f) {
            const f32 hx = dx / length * 7.0f, hy = dy / length * 7.0f;
            dl->AddLine(to, ImVec2(to.x - hx - hy * 0.6f, to.y - hy + hx * 0.6f), col, 1.4f);
            dl->AddLine(to, ImVec2(to.x - hx + hy * 0.6f, to.y - hy - hx * 0.6f), col, 1.4f);
        }
        return;
    }
    // The falloff is the whole cone, as an `.m3` keeps it; its rim stands at
    // the reach from the apex.
    const f32 slant = reach > 0.0f ? reach : unit * 6.0f;
    const f32 half = std::clamp(light.falloff * 0.5f, 0.0f, 1.5f);
    const Vector3f u = AxisOf(frame, 0), v = AxisOf(frame, 1);
    const Vector3f base = centre + aim * (slant * std::cos(half));
    const f32 radius = slant * std::sin(half);
    StrokeCircle(dl, cam, base, u, v, radius, col, 1.1f);
    for (i32 i = 0; i < 4; ++i) {
        const f32 t = static_cast<f32>(i) * 0.5f * kPi;
        if (tools::WorldToScreen(cam, base + u * (std::cos(t) * radius) + v * (std::sin(t) * radius), &to))
            dl->AddLine(from, to, col, 1.1f);
    }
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

/// Why @p gate refuses a key, the channel named by @p wordKey; empty when it
/// does not.
std::string GateRefusal(const wem::Document& document, const edit::KeyGate& gate, const char* wordKey) {
    char line[320];
    switch (gate.refusal) {
    case edit::KeyRefusal::None:
        return {};
    case edit::KeyRefusal::NoAnimation:
        return i18n::tr("timeline.refused.no_animation");
    case edit::KeyRefusal::Camera:
        return i18n::tr("timeline.refused.camera");
    case edit::KeyRefusal::OnGlobalLoop:
        i18n::Format(line, sizeof(line), "timeline.refused.global", i18n::tr(wordKey),
                     document.clips[gate.loop].name.c_str());
        return line;
    case edit::KeyRefusal::OnAnimations:
        std::snprintf(line, sizeof(line), i18n::tr("timeline.refused.sequence"), i18n::tr(wordKey));
        return line;
    }
    return {};
}

} // namespace

NodeOverlay::NodeOverlay(UiContext& ctx) : ctx_(ctx) {}

// ---- Projection -------------------------------------------------------------

const edit::NodeViewOptions& NodeOverlay::DrawnView(const edit::EditSession& session) const {
    if (bonesOnly_ || !ctx_.app.OverlaysShown())
        return skinView_;
    return ctx_.wheelPreview ? ctx_.wheelPreview->view : session.View();
}

void NodeOverlay::Project(const wem::NodeTree& tree, const model::Actor& actor) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::NodeViewOptions& view = DrawnView(*session);
    // The wheel's pointed-at item, as the frame it would make: one frame late,
    // because the wheel is built after this and publishes as it draws (§11.4).
    const edit::WheelPreview* preview = bonesOnly_ ? nullptr : ctx_.wheelPreview;
    const Matrix44f toRender = edit::DocumentToRender(actor.worldTransform, actor.worldScale,
                                                     session->Document().space);
    toRender_ = toRender;

    // In Animations a node stands where the pose at the playhead puts it:
    // `T(pivot) · PoseAt`, the renderer's own node frame, which is `worldBind`
    // at rest (EDIT_MODE_ANIMATIONS_DESIGN.md §4.3).
    // In Nodes the pending repose poses them the same way while armed, so that
    // the markers, the gizmo and the mesh are all in one place; holding the
    // compare key poses the rest instead, constraints on.
    // In the Workshop the model plays, and the rig with it.
    const edit::NodePose* pose = animating_ || picking_ ? &PoseAtPlayhead(*session, actor)
                                 : reposePose_ ? &*reposePose_
                                              : nullptr;

    // Skin's Focus node is the heat bone (EDIT_MODE_SKIN_DESIGN.md §2.6): its
    // selection is the skin's, and the node selection standing behind it is one
    // the user never made in this workspace. One bone, so `Set`.
    edit::NodeSelection skinFocus;
    if (skinning_ && session->PrimaryBone() < tree.size())
        skinFocus.Set(session->PrimaryBone());
    // A previewed selection is the Focus set and nothing more: the real one
    // still decides the amber, the gizmo and the panel, so none of those
    // flicker while the pointer wanders the ring.
    const edit::NodeSelection& focus = skinning_  ? skinFocus
                                       : preview ? preview->selection
                                                 : session->Selection();

    // The tiers, before anything reads one (§4). Twice: the drawn picture
    // answers to the pointer, the hit areas do not.
    edit::ComputeEmphasis(tree, focus, hovered_, view, &emphasisDraw_);
    edit::ComputeEmphasis(tree, focus, kNoNode, view, &emphasisPick_);
    for (const u32 node : way_)
        if (node < tree.size())
            emphasisDraw_[node] = edit::NodeEmphasis::Focus;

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
        // clip is the composed chain, so that is what the overlay composes,
        // turned on a pivot rig by the node's bind frame, which neither the
        // chain nor a pose holds (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO5).
        point.frame =
            edit::NodeFrame(tree, i, pose && i < pose->frame.size() ? &pose->frame[i] : nullptr) * toRender;
        point.world = RowOf(point.frame, 3);
        point.unit = std::max(
            tools::WorldSizeForPixels(camera_, point.world,
                                      ui::kNodeMarkerPixels * std::max(view.markerScale, 0.1f)),
            1e-4f);
        point.onScreen = tools::WorldToScreen(camera_, point.world, &point.screen, &point.depth);
        // What a previewed Hide or Isolate would take away stays, at Rest ink:
        // the preview is for seeing WHAT goes before it goes, and a node that
        // had already vanished would show nothing of the kind.
        const bool leaving = preview && view.hidden.Contains(i) &&
                             !session->View().hidden.Contains(i);
        if (leaving)
            emphasisDraw_[i] = emphasisPick_[i] = edit::NodeEmphasis::Rest;
        // Isolate reads the PICK tier, so what the mode hides is what the
        // selection says and not what the pointer happens to be over.
        // A node the drawn profile does not hold is not in its file, and not
        // here; one standing in for nodes under it is the helper it is written as.
        const wem::NodePresence presence = session->PresenceOf(i);
        point.placement = presence == wem::NodePresence::Placement;
        point.visible = presence != wem::NodePresence::Absent &&
                        edit::KindVisible(view, edit::ShownKind(node, point.placement)) &&
                        (leaving || !view.hidden.Contains(i)) &&
                        !edit::IsolatedAway(view, emphasisPick_[i]);
        point.emphasis = emphasisDraw_[i];
        byNode_[i] = static_cast<u32>(points_.size());
        points_.push_back(point);
    }
    // A camera stands where its node frame does and looks where its Target
    // keys put the target, which its frame does not carry; one aimed by its
    // node looks down that frame, through the lens its keys give it.
    if (animating_) {
        const bool wc3 = wem::IsWc3(session->DrawnProfile());
        const bool aims = edit::CameraConventionOf(session->DrawnProfile()).aimsAtTarget;
        for (const CameraAt& at : camerasAt_) {
            if (at.node >= byNode_.size() || byNode_[at.node] == kNoNode)
                continue;
            NodePoint& point = points_[byNode_[at.node]];
            point.fov = at.fov;
            if (!aims)
                continue;
            point.target = ::whiteout::transform_point(at.target, toRender);
            // Warcraft III's rule for how the view rolls (`io::CameraViewRoll`).
            if (wc3)
                point.roll = io::CameraViewRoll(tree.nodes[at.node].name, point.world, *point.target, at.roll);
        }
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
        // A node no link joins to its parent has no segment to click
        // (EDIT_MODE_RIGGING_DESIGN.md §3).
        pick.parentSlot = parent < tree.size() && tree.nodes[point.node].display.linked ? byNode_[parent]
                                                                                         : edit::kNoPick;
        // The link is clicked as whoever node_shapes draws it for — the parent
        // when it is the parent's body — and a body is clickable across the
        // fin drawn for it: the same owner, the same width, asked for rather
        // than repeated.
        const edit::NodeSegment segment = edit::SegmentOf(tree, point.node);
        const bool helperEnd = point.placement || (pick.parentSlot != edit::kNoPick &&
                                                   points_[pick.parentSlot].placement);
        const u32 owner = edit::SegmentOwner(segment, point.node, helperEnd);
        if (owner != point.node && owner < tree.size())
            pick.linkOwner = owner;
        if (pick.parentSlot != edit::kNoPick && segment.body && !helperEnd) {
            const Vector3f from = points_[pick.parentSlot].world;
            const f32 length = (point.world - from).length();
            const Vector3f mid = (from + point.world) * 0.5f;
            const NodePoint& owner = points_[byNode_[segment.owner]];
            const f32 pixel = tools::WorldSizeForPixels(camera_, mid, 1.0f);
            pick.linkRadius = edit::BoneBodyWidth(tree.nodes[segment.owner], length, owner.unit,
                                                  edit::FrameScale(owner.frame), pixel) *
                              tools::PixelsPerUnit(camera_, mid);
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

void NodeOverlay::UpdateTrails(const edit::EditSession& session) {
    // §10.2's cap: the selection, at most four of it; past that the primary
    // alone, and the plate says why. A trail per bone is the web the rest of
    // this design exists to take away.
    constexpr usize kMaxTrails = 4;
    const std::vector<u32>& selected = session.Selection().Nodes();
    std::vector<u32> nodes;
    trailCapped_ = 0;
    if (selected.size() <= kMaxTrails) {
        nodes = selected;
    } else {
        trailCapped_ = selected.size();
        if (session.Selection().Primary() != kNoNode)
            nodes.push_back(session.Selection().Primary());
    }
    const edit::TrailKey key = edit::TrailKeyOf(session, nodes);
    if (key == trailKey_)
        return;
    trails_ = edit::SampleTrails(session.Document(), session.ModelIndex(), key.clip, nodes);
    trailKey_ = key;
}

void NodeOverlay::UpdateGhosts(const edit::EditSession& session) {
    const edit::NodeViewOptions& view = DrawnView(session);
    const std::vector<u32>& selected = session.Selection().Nodes();
    const u32 ms = session.Timeline().ms;
    const GhostKey key{edit::TrailKeyOf(session, selected), view.ghostPoses, view.ghostEvery, view.ghostStyle,
                       view.ghostEvery ? edit::SnapStepMs(session.Timeline()) : 0.0f};
    const wem::NodeTree* tree = session.Nodes();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = key.trail.clip;
    const bool outline = view.ghostStyle != edit::GhostStyle::Bones;
    const bool fresh = !(key == ghostKey_);
    if (fresh) {
        ghostKey_ = key;
        ghostNodes_.clear();
        ghostColumns_.clear();
        ghostOutline_.clear();
        ghostTimes_ = {};
        ghosts_.clear();
        if (view.ghostPoses == 0 || !tree || selected.empty() || model >= document.models.size())
            return;
        // The selection's subtree, not the rig: two more copies of a
        // hundred-node skeleton are the clutter the rest of this design removes.
        std::vector<u8> in(tree->size(), 0);
        for (const u32 node : selected)
            if (node < tree->size())
                for (const u32 under : tree->subtree(node))
                    in[under] = 1;
        for (u32 n = 0; n < tree->size(); ++n)
            if (in[n])
                ghostNodes_.push_back(n);
        // The neighbouring keys are the SELECTION's columns, the ones the track
        // bar draws, so a ghost is always a key the user can see on the bar.
        if (view.ghostEvery == 0)
            ghostColumns_ = edit::BuildTrackColumns(document, model, clip, selected, edit::kTrsAll);
        // The outline is the part of the mesh the subtree moves: a whole-body
        // mesh would otherwise draw the body for a hand.
        if (outline) {
            if (featureSession_ != &session || featureRevision_ != session.Revision() || featureModel_ != model) {
                featureEdges_ = edit::ModelFeatureEdges(document.models[model]);
                featureSession_ = &session;
                featureRevision_ = session.Revision();
                featureModel_ = model;
            }
            ghostOutline_ = edit::OutlineEdges(document.models[model], featureEdges_, in);
        }
    } else if (ghostNodes_.empty()) {
        return;
    }
    const edit::GhostTimes times =
        view.ghostEvery ? edit::GhostTimesStepped(ms, key.stepMs, view.ghostPoses,
                                                  edit::IsModelClip(document, model, clip)
                                                      ? edit::ClipMs(document.clips[clip])
                                                      : 0)
                        : edit::GhostTimesAround(ghostColumns_, ms, view.ghostPoses);
    if (!fresh && times == ghostTimes_)
        return;
    ghostTimes_ = times;
    ghosts_.clear();
    const auto pose = [&](u32 at, bool before) {
        const edit::NodePose posed =
            edit::PoseNodes(document, model, edit::PoseTime{clip, at, static_cast<i32>(at)});
        GhostPose& ghost = ghosts_.emplace_back(GhostPose{before, posed.frame, {}});
        if (outline)
            edit::SkinOutline(document.models[model], ghostOutline_, posed.skin, ghost.outline);
    };
    for (const u32 at : times.before)
        pose(at, true);
    for (const u32 at : times.after)
        pose(at, false);
}

void NodeOverlay::DrawTrails(ImDrawList* dl, const wem::NodeTree& tree,
                             const edit::EditSession& session) {
    bool billboarded = false;
    for (usize n = 0; n < trailKey_.nodes.size() && n < trails_.size(); ++n) {
        const u32 node = trailKey_.nodes[n];
        if (node >= tree.size())
            continue;
        const wem::Node& here = tree.nodes[node];
        billboarded |= wem::hasFlag(here.flags, wem::NodeFlags::Billboarded);
        const ImU32 ink = edit::NodeKindColorRgba(here);
        for (const edit::TrailSample& sample : trails_[n]) {
            ImVec2 at;
            if (!tools::WorldToScreen(camera_, ::whiteout::transform_point(sample.position, toRender_),
                                      &at))
                continue;
            // A key is a dot, and a handle; the fill between is a tick, so how
            // close the ticks crowd says how slowly the node is moving there.
            if (sample.isKey) {
                dl->AddCircleFilled(at, 3.5f, ink, 12);
                dl->AddCircle(at, 3.5f, IM_COL32(18, 20, 26, 200), 12, 1.0f);
                trailDots_.push_back({node, sample.ms, at});
            } else {
                dl->AddCircleFilled(at, 1.3f, WithAlpha(ink, 0.7f), 6);
            }
        }
    }

    // What the trail is NOT showing, beside the node it is about.
    char capped[128] = "";
    if (trailCapped_ != 0)
        std::snprintf(capped, sizeof(capped), i18n::tr("edit.anim.trail_capped"),
                      static_cast<int>(trailCapped_));
    const char* first = capped[0] ? capped : nullptr;
    // The pose leaves billboarding out (EDIT_MODE_ANIMATIONS_DESIGN.md §4.2),
    // so the path of a billboarded node is where it would be unturned.
    const char* second = billboarded ? i18n::tr("edit.anim.trail_billboard") : nullptr;
    if (!first) {
        first = second;
        second = nullptr;
    }
    const u32 primary = session.Selection().Primary();
    if (!first || primary >= byNode_.size() || byNode_[primary] == kNoNode)
        return;
    const NodePoint& anchor = points_[byNode_[primary]];
    if (!anchor.onScreen)
        return;
    const ImVec2 at(anchor.screen.x + 14.0f, anchor.screen.y + 12.0f);
    const ImVec2 top = ImGui::CalcTextSize(first);
    const ImVec2 under = second ? ImGui::CalcTextSize(second) : ImVec2(0.0f, 0.0f);
    dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f),
                      ImVec2(at.x + std::max(top.x, under.x) + 4.0f, at.y + top.y + under.y + 2.0f),
                      kHintPlate, 3.0f);
    dl->AddText(at, kLabel, first);
    if (second)
        dl->AddText(ImVec2(at.x, at.y + top.y), kLabel, second);
}

const edit::NodePose& NodeOverlay::PoseAtPlayhead(const edit::EditSession& session,
                                                   const model::Actor& actor) {
    const edit::PoseTime when = picking_ ? ctx_.app.Edit().ActorTime(ctx_.app.Documents().ActiveState(), actor)
                                         : ctx_.app.Edit().PlayheadTime();
    const PoseKey key{&session, session.Generation(), when.clip, when.ms, when.globalMs, when.holdLoopEnds,
                      when.holdTrackEnds, true, when.held};
    if (!(key == poseKey_)) {
        pose_ = edit::PoseNodes(session.Document(), session.ModelIndex(), when);
        camerasAt_.clear();
        if (const wem::NodeTree* tree = session.Nodes())
            for (u32 n = 0; n < tree->size(); ++n)
                if (tree->nodes[n].kind == wem::NodeKind::Camera && !tree->nodes[n].removed) {
                    const edit::CameraPose at =
                        edit::CameraPoseAt(session.Document(), session.ModelIndex(), n, when, &pose_);
                    camerasAt_.push_back({n, at.target, at.roll, at.fov});
                }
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
    const edit::NodeViewOptions& view = DrawnView(session);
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
    // Nodes' bind-pose row: a node's shipped bind, tied to its rest.
    const bool bindShown = view.showBind && !animating_ && !bonesOnly_ &&
                           tree.rig == wem::RigConvention::ExplicitBind &&
                           tree.authoritativePose < tree.poseSchema.size();

    for (const u32 index : order) {
        const NodePoint& point = points_[index];
        const wem::Node& node = tree.nodes[point.node];
        const bool isSelected = selection.Contains(point.node);
        const bool isFrozen = view.frozen.Contains(point.node);
        // The symbol takes its state's colour where it is in one, exactly as
        // the 3D bodies do, and its kind's where it is not.
        const bool lit = hovered_ == point.node || std::find(way_.begin(), way_.end(), point.node) != way_.end();
        ImU32 col = edit::NodeStateColorRgba(node, point.emphasis, isSelected, lit,
                                             isFrozen, point.placement);
        // See-through: half its alpha unless it is in a state, as its body is fainter.
        if (view.seeThrough.Contains(point.node) && !isSelected && !lit)
            col = (col & ~IM_COL32_A_MASK) | (((col & IM_COL32_A_MASK) >> 1) & IM_COL32_A_MASK);
        const wem::NodeKind kind = edit::ShownKind(node, point.placement);

        const ImVec2 c = point.screen;
        // A light or an attachment rides a bone and binds nothing of its own.
        ImVec2 bind;
        if (bindShown && (node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper) &&
            tree.authoritativePose < std::max(node.poses.size(), node.poseMatrices.size()) &&
            tools::WorldToScreen(camera_, RowOf(Matrix44f::inverse(tree.inverseBindMatrix(point.node)) * toRender_, 3),
                                 &bind, nullptr)) {
            const ImU32 ink = WithAlpha(col, 0.8f);
            const f32 r = size * 0.6f;
            if (std::abs(bind.x - c.x) + std::abs(bind.y - c.y) > 2.0f)
                dl->AddLine(c, bind, WithAlpha(col, 0.45f), 1.0f);
            dl->AddQuad(ImVec2(bind.x, bind.y - r), ImVec2(bind.x + r, bind.y), ImVec2(bind.x, bind.y + r),
                        ImVec2(bind.x - r, bind.y), ink, 1.4f);
        }
        // Bones, helpers, attachments, collision shapes, cameras, a FaceFX
        // actor's face, the Warcraft III emitters — PRE2's plane, PREM's
        // spray, CORN's burst and the ribbon's span — and StarCraft II's — a
        // system's shape, a ribbon's section or curve, a projector's volume —
        // are 3D bodies in the scene (node_shapes.h) and are deliberately
        // absent here. What is left
        // is the kinds whose marker is a SYMBOL rather than a shape: a symbol
        // drawn in perspective is a worse symbol, and a light is not a volume
        // in the model the way a collider is. Every other emitter system wears
        // its family's glyph.
        const bool hasBody = kind == wem::NodeKind::Wc3ParticleEmitter2 ||
                             kind == wem::NodeKind::Wc3ParticleEmitter1 ||
                             kind == wem::NodeKind::Wc3CornEmitter ||
                             kind == wem::NodeKind::Wc3RibbonEmitter ||
                             kind == wem::NodeKind::Sc2ParticleEmitter ||
                             kind == wem::NodeKind::Sc2RibbonEmitter ||
                             kind == wem::NodeKind::Wc3FaceFx || kind == wem::NodeKind::Camera ||
                             kind == wem::NodeKind::Projector;
        // The symbol thins with the rig (§8.1): a node far from the selection
        // keeps its occludable beacon in the scene, which says where it is,
        // and gives up the glyph that would say it over the model anyway.
        if (!hasBody && (point.emphasis != edit::NodeEmphasis::Rest ||
                         view.detail == edit::NodeDetail::All)) {
            // The node's own where it is drawn as what it is: which light,
            // and what an event plays.
            if (kind == node.kind)
                ui::DrawNodeSymbol(dl, node, c, size, col);
            else
                ui::DrawNodeSymbol(dl, kind, c, size, col);
        }
        // The attenuation ring is drawn at the light's REAL world radius, so
        // eight lights are eight circles across the whole viewport,
        // permanently. Under `Focused` it belongs to the lights the user is
        // working near and nowhere else (§3).
        const bool ringShown = view.detail == edit::NodeDetail::All ||
                               (!isFrozen && point.emphasis != edit::NodeEmphasis::Rest);
        if (const auto* light = std::get_if<wem::LightPayload>(&node.payload);
            ringShown && light && !point.placement)
            DrawLightReach(dl, camera_, point.frame, point.unit, *light, RowOf(toRender_, 0).length(),
                           WithAlpha(col, 0.45f));

        // §10.5's two marks, in the Animations workspace and under the same
        // rule as the light's ring: a rig's worth of ticks is not a picture.
        // The ring narrows further, to the FOCUS tier — the selection and what
        // the pointer is on — for the reason `DrawAnimMarks` gives.
        if (animating_ && ringShown && point.node < channelMask_.size())
            DrawAnimMarks(dl, c, size, col, view.channelPips ? channelMask_[point.node] : 0,
                          view.keyedRing && point.emphasis == edit::NodeEmphasis::Focus &&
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
    const edit::NodeViewOptions& view = DrawnView(session);

    // While Reposing is armed every posed joint wears where its delta came
    // from (R§4.1): the twin, the solve or a clip, or a hand.
    std::vector<u32> tints;
    // Reduce Keys wears each bone's share of the tolerance its reduction used
    // (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1), while the viewport shows it.
    const DocumentState& docState = ctx_.app.Documents().ActiveState();
    const edit::KeyReduceState& reduce = docState.workshop->reduce;
    const bool reducing = docState.workspace == Workspace::Workshop &&
                          docState.workshop->tool == WorkshopState::Tool::ReduceKeys && reduce.showReduced &&
                          edit::ShownRun(reduce.result, session.Serial(), session.Revision());
    // Fit Curves the same, from its own run (SC2_CURVE_LIFT_DESIGN.md §8.1).
    const edit::CurveFitState& fit = docState.workshop->fit;
    const bool fitting = docState.workspace == Workspace::Workshop &&
                         docState.workshop->tool == WorkshopState::Tool::FitCurves && fit.showFitted &&
                         edit::ShownRun(fit.result, session.Serial(), session.Revision());
    if (reducing && reduce.result.report.tolerance > 0.0f) {
        tints.assign(tree.size(), 0);
        for (const wem::KeyErrorRow& row : reduce.result.report.nodes) {
            if (row.index < tints.size())
                tints[row.index] = edit::KeyErrorRgba(row.maxError / reduce.result.report.tolerance);
        }
    } else if (fitting && fit.result.report.tolerance > 0.0f) {
        tints.assign(tree.size(), 0);
        for (const wem::CurveFitRow& row : fit.result.report.nodes) {
            if (row.index < tints.size())
                tints[row.index] = edit::KeyErrorRgba(row.maxError / fit.result.report.tolerance);
        }
    } else if (const edit::BoneReduceState& bones = docState.workshop->bones;
               picking_ && docState.workshop->tool == WorkshopState::Tool::ReduceBones && bones.result.plan &&
               bones.result.session == session.Serial() && bones.result.revision == session.Revision()) {
        // Reduce Bones marks the ones Apply would take out.
        tints.assign(tree.size(), 0);
        for (const u32 node : bones.result.plan->dropped)
            if (node < tints.size())
                tints[node] = edit::KeyErrorRgba(1.0f);
    } else if (Reposing(session)) {
        // From the sources, not from the turns: a node that was only moved is
        // yours as much as one that was turned (§0 row 9).
        const wem::Model& model = session.Document().models[session.ModelIndex()];
        tints.assign(tree.size(), 0);
        for (u32 n = 0; n < tints.size(); ++n) {
            const wem::TPoseSource source = edit::ReposeSourceOf(model, n);
            if (source == wem::TPoseSource::None)
                continue;
            tints[n] = source == wem::TPoseSource::Donor   ? edit::kTPoseTwinRgba
                       : source == wem::TPoseSource::You   ? edit::kTPoseYoursRgba
                       : source == wem::TPoseSource::Clips ? edit::kTPoseClipRgba
                                                           : edit::kTPoseSolvedRgba;
        }
    }
    shapeFrames_.clear();
    shapeFrames_.reserve(points_.size());
    for (const NodePoint& point : points_) {
        edit::NodeShapeFrame frame;
        frame.frame = point.frame;
        frame.unit = point.unit;
        frame.visible = point.visible;
        frame.frozen = view.frozen.Contains(point.node);
        frame.seeThrough = view.seeThrough.Contains(point.node);
        frame.emphasis = point.emphasis;
        frame.placement = point.placement;
        // The two tiers disagree exactly where the POINTER is the only reason
        // this node is lit: the builder picks it at the tier it has without (§5).
        if (emphasisPick_[point.node] != point.emphasis)
            frame.pickEmphasis = emphasisPick_[point.node];
        frame.pixel = tools::WorldSizeForPixels(camera_, point.world, 1.0f);
        if (point.node < tints.size())
            frame.tint = tints[point.node];
        frame.target = point.target;
        frame.roll = point.roll;
        frame.fov = point.fov;
        shapeFrames_.push_back(frame);
    }
    for (const u32 node : way_)
        if (node < byNode_.size() && byNode_[node] < shapeFrames_.size())
            shapeFrames_[byNode_[node]].lit = true;
    bodyEdges_.clear();
    edit::CameraShapeContext cameras;
    cameras.convention = edit::CameraConventionOf(session.DrawnProfile());
    cameras.aspect = camera_.size.x / camera_.size.y;
    cameras.eye = camera_.eye;
    cameras.hoveredTarget = targetHover_;
    edit::BuildNodeShapes(tree, shapeFrames_, session.Selection(), hovered_, view, overlay,
                          &bodyEdges_, cameras);
    // §10.2's paths, as scene lines like the bodies, so a trail that passes
    // behind the torso is drawn passing behind it.
    if (animating_ && view.motionTrail) {
        std::vector<Vector3f> path;
        for (usize n = 0; n < trailKey_.nodes.size() && n < trails_.size(); ++n) {
            const u32 node = trailKey_.nodes[n];
            if (node >= tree.size())
                continue;
            path.clear();
            for (const edit::TrailSample& sample : trails_[n])
                path.push_back(::whiteout::transform_point(sample.position, toRender_));
            edit::BuildTrailLines(tree.nodes[node], path, view, overlay);
        }
    }
    // §10.7: Copy Key's source pose while its window is up, on the
    // selection's subtree, in a tint of its own — neither the before nor the
    // after of §10.4, because it is neither: it is the pose about to arrive.
    if (animating_ && ctx_.createKeySource) {
        constexpr u32 kSource = IM_COL32(150, 235, 170, 255);
        // A hovered saved pose (P3) names its own nodes.
        const std::vector<u32>& selected = ctx_.createKeyNodes ? *ctx_.createKeyNodes : session.Selection().Nodes();
        std::vector<u8> in(tree.size(), 0);
        for (const u32 node : selected)
            if (node < tree.size())
                for (const u32 under : tree.subtree(node))
                    in[under] = 1;
        std::vector<u32> nodes;
        for (u32 n = 0; n < tree.size(); ++n)
            if (in[n])
                nodes.push_back(n);
        const std::vector<Matrix44f>& frames = ctx_.createKeySource->frame;
        std::vector<Matrix44f> inRender(frames.size());
        for (usize i = 0; i < frames.size(); ++i)
            inRender[i] = frames[i] * toRender_;
        edit::BuildGhostLinks(tree, inRender, nodes, kSource, view, overlay);
    }
    // §10.4: the neighbouring keys' poses, bone links only, cool before the
    // playhead and warm after — so the two never have to be told apart by
    // where they happen to stand.
    if (animating_ && view.ghostPoses > 0) {
        constexpr u32 kBefore = IM_COL32(120, 170, 255, 255);
        constexpr u32 kAfter = IM_COL32(255, 160, 90, 255);
        const bool links = view.ghostStyle != edit::GhostStyle::Outline;
        std::vector<Matrix44f> inRender;
        std::vector<Vector3f> ends;
        for (const GhostPose& ghost : ghosts_) {
            const u32 tint = ghost.before ? kBefore : kAfter;
            if (links) {
                inRender.resize(ghost.frames.size());
                for (usize i = 0; i < ghost.frames.size(); ++i)
                    inRender[i] = ghost.frames[i] * toRender_;
                edit::BuildGhostLinks(tree, inRender, ghostNodes_, tint, view, overlay);
            }
            if (!ghost.outline.empty()) {
                ends.resize(ghost.outline.size());
                for (usize i = 0; i < ghost.outline.size(); ++i)
                    ends[i] = ::whiteout::transform_point(ghost.outline[i], toRender_);
                edit::BuildGhostOutline(ends, tint, view, overlay);
            }
        }
    }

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
        pick.radius = edge.halfWidthPx;
        if (tools::WorldToScreen(camera_, edge.a, &pick.a) &&
            tools::WorldToScreen(camera_, edge.b, &pick.b))
            bodyPicks_.push_back(pick);
    }
}

// ---- A camera's target -------------------------------------------------------

void NodeOverlay::CollectTargets(const wem::NodeTree& tree, const edit::EditSession& session) {
    targets_.clear();
    if (bonesOnly_ || Reposing(session) || ReposeComparing())
        return;
    // The session's own view, as every pick reads: never the wheel's preview.
    const edit::NodeViewOptions& view = session.View();
    const edit::CameraConvention convention = edit::CameraConventionOf(session.DrawnProfile());
    for (const NodePoint& point : points_) {
        if (!point.visible || point.placement || view.frozen.Contains(point.node))
            continue;
        // Where it is drawn: a Rest camera is its body alone (node_shapes.cpp).
        // By the PICK tier, so a target the pointer lit is not one it can grab.
        if (view.detail == edit::NodeDetail::Focused && point.node < emphasisPick_.size() &&
            emphasisPick_[point.node] == edit::NodeEmphasis::Rest)
            continue;
        const std::optional<Vector3f> at =
            point.target ? point.target : edit::CameraTargetOf(tree, point.node, point.frame, convention);
        if (!at)
            continue;
        TargetHandle handle;
        handle.node = point.node;
        handle.world = *at;
        handle.onScreen = tools::WorldToScreen(camera_, *at, &handle.screen);
        targets_.push_back(handle);
    }
}

const NodeOverlay::TargetHandle* NodeOverlay::TargetOf(u32 node) const {
    for (const TargetHandle& handle : targets_)
        if (handle.node == node)
            return &handle;
    return nullptr;
}

edit::CameraPart NodeOverlay::PickedPart(const edit::EditSession& session) const {
    for (const u32 node : session.Selection().Nodes())
        if (TargetOf(node))
            return session.View().cameraPart;
    return edit::CameraPart::Body;
}

void NodeOverlay::PickCameraPart(edit::EditSession& session, edit::CameraPart part) {
    session.View().cameraPart = part;
    partSession_ = &session;
    partPrimary_ = session.Selection().Primary();
}

void NodeOverlay::PressTarget(edit::EditSession& session, u32 node, bool additive) {
    edit::NodeSelection& selection = session.Selection();
    edit::CameraPart& part = session.View().cameraPart;
    const bool had = selection.Contains(node);
    if (!additive) {
        // Already in with its camera: still both, so a drag takes the two, as
        // a press on any selected marker takes the whole selection.
        part = had && part == edit::CameraPart::Both ? edit::CameraPart::Both : edit::CameraPart::Target;
        if (had)
            selection.Add(node);
        else
            selection.Set(node);
    } else {
        // Added to its camera, and taken back by the same press.
        part = !had                                ? edit::CameraPart::Target
               : part == edit::CameraPart::Body   ? edit::CameraPart::Both
               : part == edit::CameraPart::Both   ? edit::CameraPart::Body
                                                  : edit::CameraPart::Target;
        selection.Add(node);
    }
    partSession_ = &session;
    partPrimary_ = selection.Primary();
}

bool NodeOverlay::PressBody(edit::EditSession& session, u32 node, bool additive) {
    edit::CameraPart& part = session.View().cameraPart;
    if (part == edit::CameraPart::Body)
        return false;
    const bool selected = session.Selection().Contains(node);
    const bool camera = selected && TargetOf(node);
    if (!additive) {
        // A plain press on a node outside the selection is a new pick, and on
        // a camera picked by its target it picks the camera instead. A press
        // on anything else selected keeps what is picked, as above.
        if (!selected || (camera && part == edit::CameraPart::Target))
            part = edit::CameraPart::Body;
        return false;
    }
    if (!camera)
        return false;
    part = part == edit::CameraPart::Target ? edit::CameraPart::Both : edit::CameraPart::Target;
    return true;
}

// ---- The gizmo --------------------------------------------------------------

bool NodeOverlay::RunGizmo(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                           bool blocked) {
    const u32 primary = session.Selection().Primary();
    if (primary >= tree.size())
        return false;

    const edit::TransformOptions& opts = session.Gizmo();
    const NodePoint& anchor = points_[byNode_[primary]];
    const bool rotating = opts.tool == edit::TransformTool::Rotate;
    const bool scaling = opts.tool == edit::TransformTool::Scale && edit::ScalesRests(session.Profile(), tree);
    // A camera picked by its target alone: the gizmo stands on that point,
    // which has no frame of its own and nothing to turn or size.
    const TargetHandle* aim =
        PickedPart(session) == edit::CameraPart::Target ? TargetOf(primary) : nullptr;
    if (aim ? rotating || scaling || !aim->onScreen : !anchor.onScreen)
        return false;

    // A turn of a node's own frame — a leaf's Rotate, or any Orient, which is
    // Rotate under Rigging — answers to the profile (the user's Q4,
    // EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4): the plate says why not, or what
    // the turn means for the file.
    const bool pivotRig = tree.rig == wem::RigConvention::PivotRelative;
    const ImVec2 plate(anchor.screen.x + 14.0f, anchor.screen.y + 14.0f);
    const f32 line = ImGui::GetTextLineHeightWithSpacing();
    // An IK goal or pole rests where its limb does (EDIT_MODE_LIMB_IK_DESIGN.md
    // §5.2): a rest edit of the limb moves it, and nothing else does.
    if ((opts.tool == edit::TransformTool::Move || rotating) && drag_ == Drag::None &&
        edit::IsIkControl(session.Document().models[session.ModelIndex()], primary)) {
        DrawPlate(dl, i18n::tr("edit.ik_control.rest"), plate, true);
        return false;
    }
    if (rotating && pivotRig && drag_ == Drag::None) {
        const edit::OrientVerdict verdict = TurnVerdict(tree, session);
        if (verdict.refused) {
            DrawPlate(dl, i18n::tr(verdict.refused), plate, true);
            return false;
        }
        f32 below = Rigging(session) ? line : 0.0f;
        for (const char* said : {verdict.note, verdict.aim})
            if (said)
                below += DrawPlate(dl, i18n::tr(said), ImVec2(plate.x, plate.y + below), false) + line -
                         ImGui::GetTextLineHeight();
    }
    // Rigging (EDIT_MODE_RIGGING_DESIGN.md §1): the plate says the children
    // stay, or why the press would do nothing.
    if (Rigging(session) && drag_ == Drag::None) {
        DrawRiggingPlate(dl, session, plate);
        if (RiggingRefusal(session))
            return false;
    }

    tools::GizmoFrame frame;
    frame.origin = aim ? aim->world : anchor.world;
    // A scale is along the node's own axes whatever the space: along any
    // others it is a shear, which a rest cannot hold.
    const edit::TransformSpace space = scaling ? edit::TransformSpace::Local : opts.space;
    switch (aim && space != edit::TransformSpace::View ? edit::TransformSpace::World : space) {
    case edit::TransformSpace::Local:
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(anchor.frame, a);
        break;
    case edit::TransformSpace::Parent: {
        const model::Actor* actor = ctx_.app.Playback().FocusActor();
        if (!actor)
            break;
        // A pivot rig's parent is turned by its bind frame, as it is drawn.
        const u32 above = tree.nodes[primary].parent;
        const Matrix44f parentFrame = pivotRig ? (above < tree.size() ? edit::NodeFrame(tree, above)
                                                                     : Matrix44f::identity())
                                               : wem::ToMatrix(edit::EffectiveParentBind(tree, primary));
        const Matrix44f parent =
            parentFrame * edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(parent, a);
        break;
    }
    case edit::TransformSpace::World:
        break;
    case edit::TransformSpace::View:
        tools::AlignToView(frame, camera_);
        break;
    }

    // Ctrl overrides the snap per drag, in both directions: a snapped tool
    // steps freely and a free one snaps, which is the convention everywhere.
    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Nodes;
    options.mode = rotating  ? tools::GizmoMode::Rotate
                   : scaling ? tools::GizmoMode::Scale
                             : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
    if (opts.snapScale != invert)
        options.scaleSnap = std::max(opts.scaleStepPct, 0.1f) / 100.0f;
    options.inputEnabled = !blocked && (drag_ == Drag::None || drag_ == Drag::Gizmo);

    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
    // What it covers, for the tools whose handles share the view with it.
    if (GizmoPrint print; tools::WorldToScreen(camera_, frame.origin, &print.centre)) {
        const f32 pixels = options.pixelRadius * options.dpiScale;
        const f32 reach = tools::WorldSizeForPixels(camera_, frame.origin, pixels);
        for (i32 a = 0; a < 3; ++a)
            if (!tools::WorldToScreen(camera_, frame.origin + frame.axis[a] * reach, &print.tips[a]))
                print.tips[a] = print.centre;
        print.rings = options.mode == tools::GizmoMode::Rotate;
        print.radius = pixels;
        gizmoPrint_ = print;
    }
    if (result.began) {
        drag_ = Drag::Gizmo;
        moved_ = false;
        BeginDrag(tree, session);
    }
    if (drag_ == Drag::Gizmo) {
        moved_ = moved_ || result.changed;
        ApplyDrag(tree, result.delta, result.scale);
        if (result.ended) {
            EndDrag(tree, session);
            drag_ = Drag::None;
        }
    }
    return result.hovered || result.dragging;
}

bool NodeOverlay::RunReposeGizmo(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                                 bool blocked) {
    const u32 primary = session.Selection().Primary();
    if (primary >= tree.size() || !points_[byNode_[primary]].onScreen)
        return false;
    const edit::TransformOptions& opts = session.Gizmo();
    const NodePoint& anchor = points_[byNode_[primary]];
    // What a press does is §4's table over the pending repose: with Auto IK
    // on, a role reaches, swivels, moves the Body with the feet planted, or
    // turns the chain above; everything else, and everything with it off,
    // moves or turns itself. Nothing is refused.
    const bool rotating = opts.tool == edit::TransformTool::Rotate;

    tools::GizmoFrame frame;
    frame.origin = anchor.world;
    if (opts.space == edit::TransformSpace::Local) {
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(anchor.frame, a);
    } else if (opts.space == edit::TransformSpace::Parent) {
        // The parent as the pose stands it, which is what a child turns with.
        const u32 parent = tree.nodes[primary].parent;
        if (parent < tree.size())
            for (i32 a = 0; a < 3; ++a)
                frame.axis[a] = AxisOf(points_[byNode_[parent]].frame, a);
    } else if (opts.space == edit::TransformSpace::View) {
        tools::AlignToView(frame, camera_);
    }
    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Nodes;
    options.mode = rotating ? tools::GizmoMode::Rotate : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
    options.inputEnabled = !blocked && (drag_ == Drag::None || drag_ == Drag::Gizmo);

    // Before the press, the plate names what it will do, where the refusal
    // used to stand, in the hint's colours; nothing over a press that does
    // nothing (a camera, or a tool Reposing has no gesture for), and the gizmo
    // is dimmed there, as a refused key drag's is.
    const bool idle = !reposeDragging_ && drag_ == Drag::None;
    // Rigging under the pose moves the joint alone (RIGGING §1), and takes no
    // plan: its plate is its own.
    const bool rigging = Rigging(session);
    const char* refusal = rigging ? RiggingRefusal(session) : nullptr;
    const edit::ReposeDrag plan = idle && !rigging ? PlanRepose(session, session.Selection().Nodes(), primary, false)
                                                   : edit::ReposeDrag{};
    options.dimmed = idle && (rigging ? refusal != nullptr : !plan.active());
    if (rigging && refusal)
        options.inputEnabled = false;
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
    if (rigging && idle)
        DrawRiggingPlate(dl, session, ImVec2(anchor.screen.x + 14.0f, anchor.screen.y + 14.0f));
    if (plan.active()) {
        static constexpr const char* kPlates[] = {"edit.repose.plate.reach", "edit.repose.plate.swivel",
                                                  "edit.repose.plate.body",  "edit.repose.plate.chain",
                                                  "edit.repose.plate.free",  "edit.repose.plate.turn"};
        const char* what = i18n::tr(kPlates[static_cast<u32>(plan.action())]);
        const ImVec2 at(anchor.screen.x + 14.0f, anchor.screen.y + 14.0f);
        const ImVec2 size = ImGui::CalcTextSize(what);
        dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f),
                          kHintPlate, 3.0f);
        dl->AddText(at, ui::PointerWaiting(), what);
    }
    if (result.began && (rigging ? BeginRigReposeDrag(session, session.Selection().Nodes())
                                 : BeginReposeDrag(session, session.Selection().Nodes(), primary))) {
        drag_ = Drag::Gizmo;
        moved_ = false;
    }
    if (drag_ == Drag::Gizmo && reposeDragging_) {
        if (result.changed) {
            moved_ = true;
            ApplyReposeDrag(session, result.delta);
        }
        if (result.ended) {
            EndReposeDrag(session);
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

    // What a selected camera is picked by is what of it moves: its target in
    // place of it, or with it.
    dragTargets_.clear();
    dragTargetAt_.clear();
    const edit::CameraPart part = PickedPart(session);
    if (part != edit::CameraPart::Body) {
        for (const u32 node : session.Selection().Nodes()) {
            const auto* camera = std::get_if<wem::CameraPayload>(&tree.nodes[node].payload);
            if (!camera || !TargetOf(node))
                continue;
            dragTargets_.push_back(node);
            dragTargetAt_.push_back(camera->target);
            if (part == edit::CameraPart::Target)
                std::erase(dragRoots_, node);
        }
    }

    // Rigging moves every node picked, each alone, and keeps every child that
    // is not (RIGGING §1): the roots are the whole pick, a camera picked by its
    // target alone left out as above.
    rigMove_ = {};
    if (Rigging(session)) {
        std::vector<u32> picked = session.Selection().Nodes();
        if (part == edit::CameraPart::Target)
            std::erase_if(picked, [&](u32 node) {
                return std::find(dragTargets_.begin(), dragTargets_.end(), node) != dragTargets_.end();
            });
        rigMove_ = edit::BeginRigMove(tree, picked);
        dragRoots_ = rigMove_.moved;
    }

    // A Rotate on a pivot rig turns frames (BO4): under Rigging each picked
    // node's own, and otherwise the subtrees with the turn.
    dragTurn_.reset();
    if (session.Gizmo().tool == edit::TransformTool::Rotate && tree.rig == wem::RigConvention::PivotRelative)
        dragTurn_ = Rigging(session) ? edit::TurnMode::Orient : edit::TurnMode::Rotate;

    dragScale_ = session.Gizmo().tool == edit::TransformTool::Scale && edit::ScalesRests(session.Profile(), tree);
    dragWorld_.clear();
    dragParentInv_.clear();
    dragLocal_.clear();
    for (const u32 node : dragRoots_) {
        dragWorld_.push_back(wem::ToMatrix(tree.worldBind(node)));
        dragParentInv_.push_back(
            Matrix44f::inverse(wem::ToMatrix(edit::EffectiveParentBind(tree, node))));
        dragLocal_.push_back(tree.nodes[node].local);
    }
    dragTouched_ = edit::NodesTouchedBy(tree, dragRoots_);
    for (const u32 node : dragTargets_)
        if (!std::binary_search(dragTouched_.begin(), dragTouched_.end(), node))
            dragTouched_.insert(std::upper_bound(dragTouched_.begin(), dragTouched_.end(), node), node);
    dragBefore_ = edit::CaptureNodeRests(tree, dragTouched_);
}

void NodeOverlay::ApplyDrag(wem::NodeTree& tree, const Matrix44f& delta, const Vector3f& factors) {
    if (dragRoots_.empty() && dragTargets_.empty())
        return;
    // The drag is a world-space delta in RENDER space; bring it back into the
    // document's before asking what it implies there.
    const Matrix44f inDocument = docToRender_ * delta * renderToDoc_;
    if (dragScale_) {
        // Each root along its own axes, from the press; one that may only
        // scale evenly takes the axis that moved most on all three.
        std::vector<wem::Transform> locals = dragLocal_;
        std::vector<Matrix44f> targets;
        for (usize i = 0; i < dragRoots_.size(); ++i) {
            Vector3f by = factors;
            if (tree.nodes[dragRoots_[i]].uniformScaleOnly) {
                f32 most = 1.0f;
                for (const f32 f : {factors.x, factors.y, factors.z})
                    if (std::abs(f - 1.0f) > std::abs(most - 1.0f))
                        most = f;
                by = Vector3f{most, most, most};
            }
            locals[i].scale = Vector3f{locals[i].scale.x * by.x, locals[i].scale.y * by.y, locals[i].scale.z * by.z};
            targets.push_back(Matrix44f::scaling(by) * dragWorld_[i]);
        }
        // Rigging keeps the children where they stand (RIGGING §1).
        if (!rigMove_.empty())
            edit::ApplyRigMove(tree, rigMove_, targets);
        else
            edit::SetNodeLocals(tree, dragRoots_, locals);
    } else if (dragTurn_) {
        // From the press each frame: a frame turned by the frame before's turn
        // would pile the turns up.
        edit::RestoreNodeRest(tree, dragBefore_);
        edit::TurnRests(tree, dragRoots_, inDocument, *dragTurn_);
    } else if (!rigMove_.empty()) {
        edit::ApplyRigMove(tree, rigMove_, inDocument);
    } else if (!dragRoots_.empty()) {
        std::vector<wem::Transform> locals;
        locals.reserve(dragRoots_.size());
        for (usize i = 0; i < dragRoots_.size(); ++i)
            locals.push_back(wem::FromMatrix(dragWorld_[i] * inDocument * dragParentInv_[i]));
        edit::SetNodeLocals(tree, dragRoots_, locals);
    }
    // A target is a model-space point, and follows the drag as one; a scale
    // sizes the rest and leaves it.
    for (usize i = 0; !dragScale_ && i < dragTargets_.size(); ++i)
        if (auto* camera = std::get_if<wem::CameraPayload>(&tree.nodes[dragTargets_[i]].payload))
            camera->target = whiteout::transform_point(dragTargetAt_[i], inDocument);
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->MarkWritten();
}

void NodeOverlay::EndDrag(wem::NodeTree& tree, edit::EditSession& session) {
    if (moved_ && !dragTouched_.empty()) {
        // One drag is one journal entry: the preview wrote the tree every frame,
        // and this pairs the state before the first of those writes with the
        // state after the last.
        session.Commit(edit::MakeRestEdit(dragBefore_, tree));
    } else if (!dragBefore_.empty()) {
        // A press that never became a drag still wrote what the pointer's
        // jitter was worth, and journals nothing: back to the press.
        edit::RestoreNodeRest(tree, dragBefore_);
        session.MarkWritten();
    }
    CancelDrag();
}

void NodeOverlay::CancelDrag() {
    rigMove_ = {};
    dragTurn_.reset();
    dragRoots_.clear();
    dragWorld_.clear();
    dragParentInv_.clear();
    dragScale_ = false;
    dragLocal_.clear();
    dragBefore_.clear();
    dragTouched_.clear();
    dragTargets_.clear();
    dragTargetAt_.clear();
    moved_ = false;
}

// ---- The Animations workspace's key drag -------------------------------------

std::string NodeOverlay::KeyRefusalText(const edit::EditSession& session, edit::KeyTool tool) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return {};
    const u8 kind = edit::KindOf(tool);
    for (const u32 node : DragRootsOf(*tree, session.Selection()))
        if (std::string why = KeyRefusalFor(session, node, kind); !why.empty())
            return why;
    return {};
}

std::string NodeOverlay::KeyRefusalFor(const edit::EditSession& session, u32 node, u8 kind) const {
    return KeyRefusalFor(session, session.Timeline().clip, node, kind);
}

std::string NodeOverlay::KeyRefusalFor(const edit::EditSession& session, u32 clip, u32 node, u8 kind) const {
    const wem::Document& document = session.Document();
    return GateRefusal(document, edit::CanKey(document, session.ModelIndex(), clip, node, kind), ChannelWordKey(kind));
}

std::string NodeOverlay::TargetRefusalFor(const edit::EditSession& session, u32 node) const {
    const wem::Document& document = session.Document();
    return GateRefusal(document,
                       edit::CanKeyCameraTarget(document, session.ModelIndex(), session.Timeline().clip, node),
                       "track.target");
}

std::string NodeOverlay::KeyDragRefusal(const edit::EditSession& session, edit::KeyTool tool) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return {};
    const edit::CameraPart part = PickedPart(session);
    const u8 kind = edit::KindOf(tool);
    for (const u32 node : DragRootsOf(*tree, session.Selection())) {
        const bool aimed = part != edit::CameraPart::Body && TargetOf(node);
        if (!aimed || part == edit::CameraPart::Both)
            if (std::string why = KeyRefusalFor(session, node, kind); !why.empty())
                return why;
        if (aimed && tool == edit::KeyTool::Move)
            if (std::string why = TargetRefusalFor(session, node); !why.empty())
                return why;
    }
    return {};
}

void NodeOverlay::ApplyTrailDrag(edit::EditSession& session, const Vector3f& renderDelta) {
    trailDelta_ = renderDelta;
    // The drag is a world delta in RENDER space; the key is the document's.
    const Matrix44f inDocument =
        docToRender_ * Matrix44f::translation(renderDelta) * renderToDoc_;
    edit::DragTrailKey(session.Document(), session.ModelIndex(), keyDrag_, trailNode_, trailMs_,
                       inDocument);
    session.MarkWritten();
}

void NodeOverlay::EndTrailDrag(edit::EditSession& session) {
    const Matrix44f inDocument =
        docToRender_ * Matrix44f::translation(trailDelta_) * renderToDoc_;
    edit::AnimEdit edit =
        edit::EndTrailDrag(session.Document(), session.ModelIndex(), keyDrag_, inDocument);
    const bool changed = !edit.empty();
    if (changed)
        session.Commit(std::move(edit));
    session.MarkWritten();
    keyDragging_ = false;
    keyDrag_ = {};
    dragRoots_.clear();
    trailNode_ = kNoNode;
    trailDelta_ = Vector3f{0, 0, 0};
}

bool NodeOverlay::RunKeyGizmo(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                              bool blocked) {
    const u32 primary = session.Selection().Primary();
    if (primary >= tree.size())
        return false;
    // Nothing edits while the animation plays: the gizmo is hidden (§4.5).
    if (ctx_.app.Edit().TimelinePlaying())
        return false;
    const edit::TransformOptions& opts = session.Gizmo();
    const edit::KeyTool tool = KeyToolOf(opts.tool);
    const NodePoint& anchor = points_[byNode_[primary]];
    // A camera picked by its target alone: the gizmo stands where the keys put
    // that point, which has nothing to turn or size, and keys its Target.
    const TargetHandle* aim =
        PickedPart(session) == edit::CameraPart::Target ? TargetOf(primary) : nullptr;
    if (aim ? tool != edit::KeyTool::Move || !aim->onScreen : !anchor.onScreen)
        return false;
    const ImVec2 at = aim ? aim->screen : anchor.screen;
    // With Auto IK live the gizmo stays, so Space, its handles and snapping
    // apply to IK drags, and its delta becomes the goal (the plan's A3). What
    // the press would do is decided here, and its refusal dims the gizmo the
    // way a key drag's does (§5.7).
    const std::vector<u32> selected = session.Selection().Nodes();
    std::optional<edit::AutoIkDrag> ik;
    std::string refusal;
    // A foot with a picked pivot rolls about it under Rotate (K6): the gizmo
    // stands there, and a press is a Reach that takes its whole turn.
    std::optional<RollPress> roll;
    if (!aim && opts.tool == edit::TransformTool::Rotate && AutoIkLive(session) && selected.size() == 1)
        roll = RollFor(session, primary);
    if (!keyDragging_ && roll) {
        edit::AutoIkDrag drag;
        if (edit::PlanFootRoll(tree, drag, primary, roll->pivot, roll->holdToes)) {
            drag.when = ctx_.app.Edit().PlayheadTime();
            edit::AttachIkHandle(session.Document(), session.ModelIndex(), drag, primary, opts.tool);
            refusal = AutoIkRefusal(session, drag);
            if (refusal.empty())
                ik = drag;
        } else {
            roll.reset();
        }
    }
    // A chain under IK takes its handle with Auto IK off too
    // (EDIT_MODE_LIMB_IK_DESIGN.md §4.2).
    const bool ikHandle = animating_ && !aim &&
                          edit::TakesIkHandle(session.Document(), session.ModelIndex(), selected, primary, opts.tool,
                                              ctx_.app.Edit().PlayheadTime());
    if (!keyDragging_ && !roll) {
        if ((AutoIkLive(session) || ikHandle) && !aim) {
            ik = KeyableAutoIk(session, selected, primary, ctx_.app.Edit().PlayheadTime(), &refusal);
            if (ik && ik->action == edit::AutoIkAction::Fk) {
                ik.reset();
                refusal = KeyDragRefusal(session, tool);
            }
        } else {
            refusal = KeyDragRefusal(session, tool);
        }
    }

    // Scale is along the node's own axes whatever Space says (§5.2), and a
    // target, which has no axes, moves along the world's or the view's.
    tools::GizmoFrame frame;
    frame.origin = aim ? aim->world : roll ? ::whiteout::transform_point(roll->pivot, toRender_) : anchor.world;
    edit::TransformSpace space = tool == edit::KeyTool::Scale ? edit::TransformSpace::Local : opts.space;
    if (aim && space != edit::TransformSpace::View)
        space = edit::TransformSpace::World;
    if (space == edit::TransformSpace::Local) {
        for (i32 a = 0; a < 3; ++a)
            frame.axis[a] = AxisOf(anchor.frame, a);
    } else if (space == edit::TransformSpace::Parent) {
        // The parent as it is posed now, which is what a child turns with.
        const u32 parent = tree.nodes[primary].parent;
        if (parent < tree.size())
            for (i32 a = 0; a < 3; ++a)
                frame.axis[a] = AxisOf(points_[byNode_[parent]].frame, a);
    } else if (space == edit::TransformSpace::View) {
        tools::AlignToView(frame, camera_);
    }

    const bool invert = ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Nodes;
    options.mode = tool == edit::KeyTool::Rotate  ? tools::GizmoMode::Rotate
                   : tool == edit::KeyTool::Scale ? tools::GizmoMode::Scale
                                                  : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
    if (opts.snapScale != invert)
        options.scaleSnap = std::max(opts.scaleStepPct, 1.0f) / 100.0f;
    options.dimmed = !refusal.empty();
    // A limb handle under the pointer takes the press instead (K6, K7).
    options.inputEnabled = !blocked && (drag_ == Drag::None || drag_ == Drag::Gizmo) &&
                           (hotHandle_ < 0 || drag_ == Drag::Gizmo);

    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
    if (!refusal.empty()) {
        // Refused before the drag rather than after: the gizmo is dimmed, does
        // not grab, and says why (§5.7).
        const ImVec2 plate(at.x + 14.0f, at.y + 14.0f);
        const ImVec2 size = ImGui::CalcTextSize(refusal.c_str());
        dl->AddRectFilled(ImVec2(plate.x - 4.0f, plate.y - 2.0f),
                          ImVec2(plate.x + size.x + 4.0f, plate.y + size.y + 2.0f), kHintPlate, 3.0f);
        dl->AddText(plate, kRefused, refusal.c_str());
        return result.hovered;
    }
    if (result.began) {
        drag_ = Drag::Gizmo;
        moved_ = false;
        if (ik)
            BeginAutoIkDrag(session, selected, primary, anchor.world, ctx_.app.Edit().PlayheadTime(),
                            ImGui::GetIO().MousePos);
        else
            BeginKeyDrag(session, tool);
    }
    if (drag_ == Drag::Gizmo && keyDragging_) {
        if (result.changed) {
            moved_ = true;
            if (autoIking_)
                ApplyAutoIkDrag(session, result.delta);
            else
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
    // Mirror Drag (K7): each root's partner across the figure takes the drag
    // seen across its plane, keyed in the same entry. A partner already moved,
    // itself or by a root above or below it, is left to that.
    mirrorFrom_ = dragRoots_.size();
    if (session.Gizmo().mirrorDrag) {
        const std::vector<wem::skinning::BoneMirror> mirror =
            wem::skinning::BuildBoneMirror(*tree, wem::skinning::MirrorAxis::Y);
        const auto under = [&](u32 node, u32 ancestor) {
            for (u32 steps = 0; node < tree->size() && steps <= tree->size(); ++steps) {
                if (node == ancestor)
                    return true;
                node = tree->nodes[node].parent;
            }
            return false;
        };
        const usize roots = dragRoots_.size();
        for (usize i = 0; i < roots; ++i) {
            const u32 partner = dragRoots_[i] < mirror.size() ? mirror[dragRoots_[i]].node : wem::kInvalidNode;
            if (partner >= tree->size() || partner == dragRoots_[i])
                continue;
            bool moved = false;
            for (const u32 root : dragRoots_)
                moved = moved || under(partner, root) || under(root, partner);
            if (!moved && KeyRefusalFor(session, partner, edit::KindOf(tool)).empty())
                dragRoots_.push_back(partner);
        }
        mirrorAcross_ = edit::MirrorNormalAt(document, model, pose);
    }
    const u8 kind = edit::KindOf(tool);
    // What a selected camera is picked by is what of it is keyed: its Target
    // in place of its Position, or with it. A move alone carries a target.
    dragTargets_.clear();
    dragTargetAt_.clear();
    if (const edit::CameraPart part = PickedPart(session); part != edit::CameraPart::Body && tool == edit::KeyTool::Move)
        for (const u32 node : session.Selection().Nodes()) {
            if (!TargetOf(node))
                continue;
            dragTargets_.push_back(node);
            dragTargetAt_.push_back(edit::CameraPoseAt(document, model, node, ctx_.app.Edit().PlayheadTime()).target);
            if (part == edit::CameraPart::Target)
                std::erase(dragRoots_, node);
        }
    keyFrames_.clear();
    keyBefore_.clear();
    keyBlend_.clear();
    keyBlendMs_ = ctx_.app.Edit().BlendMs();
    for (const u32 node : dragRoots_) {
        keyBlend_.push_back(edit::BlendKeysOf(document, model, keyDrag_.clip, node, kind,
                                              session.Timeline().ms, keyBlendMs_));
        const edit::NodeSolveFrame at = edit::SolveFrameOf(*tree, pose, node);
        keyFrames_.push_back(at);
        std::vector<u8> before(kind == edit::kTrsRotation ? sizeof(Quaternion) : sizeof(Vector3f));
        if (kind == edit::kTrsRotation)
            std::memcpy(before.data(), &at.r, sizeof(Quaternion));
        else
            std::memcpy(before.data(), kind == edit::kTrsScale ? &at.s : &at.t, sizeof(Vector3f));
        keyBefore_.push_back(std::move(before));
    }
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
    const Matrix44f across = edit::MirroredDelta(inDocument, mirrorAcross_);
    for (usize i = 0; i < dragRoots_.size(); ++i) {
        // A Mirror Drag partner takes the drag seen across the figure (K7).
        const Matrix44f& delta = i >= mirrorFrom_ ? across : inDocument;
        const std::vector<u8> value = edit::SolveKey(keyFrames_[i], keyTool_, delta, factors);
        edit::WriteKey(document, model, keyDrag_.clip, dragRoots_[i], kind, ms, value, keyBefore_[i], false,
                       session.Timeline().container);
        if (i < keyBlend_.size())
            edit::WriteBlendKeys(document, model, keyDrag_.clip, dragRoots_[i], keyTool_, keyBlend_[i], ms,
                                 keyBlendMs_, delta, factors);
    }
    // A target is a point, and follows the drag as one.
    for (usize i = 0; i < dragTargets_.size(); ++i)
        edit::WriteCameraTargetKey(document, model, keyDrag_.clip, dragTargets_[i], ms,
                                   ::whiteout::transform_point(dragTargetAt_[i], inDocument), dragTargetAt_[i],
                                   session.Timeline().container);
    session.MarkWritten();
}

void NodeOverlay::EndKeyDrag(edit::EditSession& session) {
    if (!keyDragging_)
        return;
    // Blend over the whole animation: the drag's last delta, now at every key
    // of every node it writes, plants solved at each (P4).
    if (moved_ && autoIking_ && ctx_.app.Edit().BlendMs() == edit::kBlendWhole)
        edit::ApplyAutoIk(session.Document(), session.ModelIndex(), keyDrag_, autoIk_, autoIkDelta_,
                          edit::kBlendWhole);
    if (moved_) {
        session.Commit(edit::DiffClips(session.Document(), session.ModelIndex(), keyDrag_.before));
    } else {
        edit::CancelKeyDrag(session.Document(), session.ModelIndex(), keyDrag_);
    }
    session.MarkWritten();
    keyDragging_ = false;
    autoIking_ = false;
    autoIk_ = {};
    keyDrag_ = {};
    keyFrames_.clear();
    keyBefore_.clear();
    keyBlend_.clear();
    dragRoots_.clear();
    dragTargets_.clear();
    dragTargetAt_.clear();
    moved_ = false;
}

bool NodeOverlay::Reposing(const edit::EditSession& session) const {
    // Armed means armed (§3): no slot is asked for. The first gesture makes it.
    const ReposeState& repose = ctx_.app.Edit().Repose();
    const wem::Document& document = session.Document();
    return !animating_ && !bonesOnly_ && repose.open && !repose.comparing &&
           session.ModelIndex() < document.models.size();
}

bool NodeOverlay::ReposeComparing() const {
    const ReposeState& repose = ctx_.app.Edit().Repose();
    return !animating_ && !bonesOnly_ && repose.open && repose.comparing;
}

edit::ReposeDrag NodeOverlay::PlanRepose(const edit::EditSession& session, std::span<const u32> nodes,
                                         u32 primary, bool atPress) const {
    const edit::TransformOptions& opts = session.Gizmo();
    return edit::PlanReposeIk(session.Document(), session.ModelIndex(), nodes, primary, opts.tool,
                              opts.chainLength, opts.reposeAutoIk, ctx_.app.Edit().Repose().mirrorDrag, atPress);
}

bool NodeOverlay::BeginReposeDrag(edit::EditSession& session, std::span<const u32> nodes, u32 primary) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || !session.Nodes())
        return false;
    const edit::TransformOptions& opts = session.Gizmo();
    reposeGesture_ = edit::BeginReposeGesture(document, model, nodes, primary, opts.tool, opts.chainLength,
                                              opts.reposeAutoIk, ctx_.app.Edit().Repose().mirrorDrag);
    if (!reposeGesture_.drag.active())
        return false;
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    docToRender_ = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space)
                         : Matrix44f::identity();
    renderToDoc_ = Matrix44f::inverse(docToRender_);
    reposeDragging_ = true;
    reposeSerial_ = session.Serial();
    ctx_.app.Edit().Repose().gesturing = true;
    return true;
}

bool NodeOverlay::Rigging(const edit::EditSession& session) const {
    return !animating_ && !bonesOnly_ && session.Gizmo().rigging;
}

const char* NodeOverlay::RiggingRefusal(const edit::EditSession& session) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return nullptr;
    // Off the pose, Rigging with Rotate is Orient (BO4), and Q4 rules on it.
    if (Reposing(session)) {
        if (session.Gizmo().tool == edit::TransformTool::Rotate)
            return "edit.rigging.no_turn";
        return edit::RigReposeRefusal(session.Document().models[session.ModelIndex()]);
    }
    return nullptr;
}

void NodeOverlay::DrawRiggingPlate(ImDrawList* dl, const edit::EditSession& session, ImVec2 at) const {
    const char* refusal = RiggingRefusal(session);
    DrawPlate(dl, i18n::tr(refusal ? refusal : "edit.rigging.plate"), at, refusal != nullptr);
}

f32 NodeOverlay::DrawPlate(ImDrawList* dl, const char* text, ImVec2 at, bool refused) const {
    // Short of the inspector, where the view ends.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const f32 right = std::min(dl->GetClipRectMax().x,
                               viewport->WorkPos.x + viewport->WorkSize.x - ui::InspectorWidth(ctx_.app));
    const f32 wrap =
        std::max(ImGui::GetFontSize() * 8.0f, std::min(ImGui::GetFontSize() * 18.0f, right - at.x - 12.0f));
    const ImVec2 size = ui::MeasureWrapped(text, wrap);
    dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f), kHintPlate,
                      3.0f);
    ui::AddWrappedText(dl, at, refused ? kRefused : ui::PointerWaiting(), text, wrap);
    return size.y;
}

edit::OrientVerdict NodeOverlay::TurnVerdict(const wem::NodeTree& tree, const edit::EditSession& session) const {
    const edit::TurnMode mode = Rigging(session) ? edit::TurnMode::Orient : edit::TurnMode::Rotate;
    edit::OrientVerdict out;
    for (const u32 node : session.Selection().Nodes()) {
        // A node under another picked one rides that one's turn, unless
        // Rigging turns each alone.
        bool carried = false;
        for (u32 up = tree.nodes[node].parent; mode == edit::TurnMode::Rotate && up < tree.size() && !carried;
             up = tree.nodes[up].parent)
            carried = session.Selection().Contains(up);
        if (carried || !edit::TurnsOwnFrame(tree, node, mode))
            continue;
        const edit::OrientVerdict verdict = edit::OrientRefusal(session.Document(), session.Profile(), tree, node);
        if (verdict.refused)
            return verdict;
        if (!out.note)
            out.note = verdict.note;
        if (!out.aim)
            out.aim = verdict.aim;
    }
    return out;
}

bool NodeOverlay::BeginRigReposeDrag(edit::EditSession& session, std::span<const u32> nodes) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size() || RiggingRefusal(session))
        return false;
    const edit::NodePose press = edit::PoseRepose(document, model);
    rigRepose_ = edit::BeginRigReposeMove(document.models[model], press, nodes);
    if (rigRepose_.rest.empty())
        return false;
    const wem::NodeTree& tree = document.models[model].nodes;
    rigReposeBefore_ = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, rigRepose_.rest.moved));
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    docToRender_ = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space)
                         : Matrix44f::identity();
    renderToDoc_ = Matrix44f::inverse(docToRender_);
    reposeDragging_ = true;
    rigReposing_ = true;
    reposeSerial_ = session.Serial();
    ctx_.app.Edit().Repose().gesturing = true;
    return true;
}

void NodeOverlay::ApplyReposeDrag(edit::EditSession& session, const Matrix44f& delta) {
    if (!reposeDragging_)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return;
    if (rigReposing_) {
        // The drag's own step, in the document: Rigging under the pose moves
        // and never turns.
        const Matrix44f inDocument = docToRender_ * delta * renderToDoc_;
        edit::ApplyRigReposeMove(document.models[model], rigRepose_,
                                 Vector3f{inDocument.data[3][0], inDocument.data[3][1], inDocument.data[3][2]});
        session.MarkWritten();
        return;
    }
    // PageUp and PageDown change a chain's length mid-drag, as in Animations:
    // planned again over the same press, which took the longest chain's joints.
    edit::AutoIkDrag& plan = reposeGesture_.drag.plan;
    if (plan.action == edit::AutoIkAction::ChainReach) {
        if (const wem::NodeTree* tree = session.Nodes()) {
            std::vector<u32> chain = edit::ChainAbove(*tree, plan.tip, session.Gizmo().chainLength);
            if (!chain.empty())
                plan.chain = std::move(chain);
        }
    }
    // The drag is a world delta in RENDER space; the pose is the document's.
    edit::ApplyReposeIk(document, model, reposeGesture_.drag, docToRender_ * delta * renderToDoc_);
    session.MarkWritten();
}

void NodeOverlay::EndReposeDrag(edit::EditSession& session) {
    if (!reposeDragging_)
        return;
    const u32 model = session.ModelIndex();
    if (!moved_ || session.Serial() != reposeSerial_ || model >= session.Document().models.size()) {
        CancelReposeDrag();
        return;
    }
    if (rigReposing_) {
        // The rest and the pose moved together, and undo together.
        wem::Model& owner = session.Document().models[model];
        edit::NodeRestEdit rest = edit::MakeRestEdit(std::move(rigReposeBefore_), owner.nodes);
        edit::SkinSetupEdit pose = edit::MakeSkinSetupEdit(owner, std::move(rigRepose_.capture));
        if (!rest.empty() || !pose.empty()) {
            session.BeginGroup(i18n::tr("edit.rigging"));
            session.Commit(std::move(rest));
            session.Commit(std::move(pose));
            session.EndGroup();
        }
        ctx_.app.Edit().ScoreTPose();
        session.MarkWritten();
        ForgetReposeDrag();
        return;
    }
    edit::SkinSetupEdit step = edit::EndReposeGesture(session.Document(), model, reposeGesture_);
    if (!step.empty())
        session.Commit(std::move(step));
    ctx_.app.Edit().ScoreTPose();
    session.MarkWritten();
    ForgetReposeDrag();
}

void NodeOverlay::CancelReposeDrag() {
    if (!reposeDragging_)
        return;
    if (Document* doc = ReposeDocument()) {
        edit::EditSession& session = *doc->state.edit;
        const u32 model = session.ModelIndex();
        if (model < session.Document().models.size() && rigReposing_) {
            // Rigging's: the rest and the deltas as the press found them.
            wem::Model& owner = session.Document().models[model];
            edit::RestoreNodeRest(owner.nodes, rigReposeBefore_);
            const edit::SkinSetupEdit pose = edit::MakeSkinSetupEdit(owner, std::move(rigRepose_.capture));
            if (!pose.empty())
                edit::Undo(session.Document(), pose, model);
            session.MarkWritten();
        } else if (model < session.Document().models.size()) {
            // Back to the press by the entry the gesture would have made,
            // undone: the capture is what was there, the slot a first
            // gesture made included.
            const edit::SkinSetupEdit step = edit::EndReposeGesture(session.Document(), model, reposeGesture_);
            if (!step.empty())
                edit::Undo(session.Document(), step, model);
            session.MarkWritten();
        }
    }
    ForgetReposeDrag();
}

void NodeOverlay::ForgetReposeDrag() {
    if (reposeDragging_)
        if (Document* doc = ReposeDocument())
            doc->state.repose->gesturing = false;
    reposeDragging_ = false;
    reposeGesture_ = {};
    rigReposing_ = false;
    rigRepose_ = {};
    rigReposeBefore_.clear();
    moved_ = false;
}

Document* NodeOverlay::ReposeDocument() {
    DocumentManager& documents = ctx_.app.Documents();
    for (i32 i = 0; i < documents.Count(); ++i) {
        Document* doc = documents.At(i);
        if (doc->state.edit && doc->state.edit->Serial() == reposeSerial_)
            return doc;
    }
    return nullptr;
}

void NodeOverlay::CancelKeyDrag(edit::EditSession& session) {
    CancelReposeDrag();
    if (keyDragging_) {
        edit::CancelKeyDrag(session.Document(), session.ModelIndex(), keyDrag_);
        session.MarkWritten();
    }
    keyDragging_ = false;
    autoIking_ = false;
    autoIk_ = {};
    keyDrag_ = {};
    keyFrames_.clear();
    keyBefore_.clear();
    keyBlend_.clear();
    dragRoots_.clear();
    dragTargets_.clear();
    dragTargetAt_.clear();
    moved_ = false;
    trailNode_ = kNoNode;
    trailDelta_ = Vector3f{0, 0, 0};
}

namespace {

/// How far the pointer travels for the whole way from one key to the other.
constexpr f32 kTweenTravelPx = 300.0f;

} // namespace

void NodeOverlay::BeginTween(edit::EditSession& session) {
    const edit::TimelineState& timeline = session.Timeline();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (tween_.active || keyDragging_ || drag_ != Drag::None || session.Selection().Empty() ||
        !edit::IsModelClip(document, model, timeline.clip) || ctx_.app.Edit().TimelinePlaying())
        return;
    tween_ = {};
    tween_.active = true;
    tween_.serial = session.Serial();
    tween_.startX = ImGui::GetIO().MousePos.x;
    tween_.clip = timeline.clip;
    tween_.ms = timeline.ms;
    tween_.filter = timeline.filter;
    tween_.nodes = session.Selection().Nodes();
    tween_.keys = edit::BeginKeyDrag(session.Document(), model, timeline.clip);
    tween_.amount = -1.0f; // Written on the first frame, at its middle.
}

void NodeOverlay::RunTween(ImDrawList* dl, edit::EditSession& session) {
    const ImGuiIO& io = ImGui::GetIO();
    if ((!io.WantTextInput && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        CancelTween(session);
        return;
    }
    const u32 model = session.ModelIndex();
    // The middle where it began; Ctrl steps by five, as a snapped drag does.
    const f32 raw = 0.5f + (io.MousePos.x - tween_.startX) / kTweenTravelPx;
    const f32 step = io.KeyCtrl ? 0.05f : 0.01f;
    const f32 amount = std::clamp(std::round(raw / step) * step, -0.5f, 1.5f);
    edit::TweenCount count;
    if (amount != tween_.amount) {
        edit::ResetKeyDrag(session.Document(), model, tween_.keys);
        edit::WriteTween(session.Document(), model, tween_.clip, tween_.nodes, tween_.filter, tween_.ms, amount,
                         &count);
        tween_.amount = amount;
        tween_.written = count.written > 0;
        session.MarkWritten();
    }
    char tag[64];
    std::snprintf(tag, sizeof(tag), i18n::tr("tween.tag"), static_cast<int>(std::lround(amount * 100.0f)));
    ui::DrawPointerHint(dl, tag, ui::PointerWaiting(), hotkeys::Expand(i18n::tr("tween.hint")).c_str());
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse) {
        if (tween_.written)
            session.Commit(edit::DiffClips(session.Document(), model, tween_.keys.before));
        else
            edit::CancelKeyDrag(session.Document(), model, tween_.keys);
        session.MarkWritten();
        tween_ = {};
    }
}

void NodeOverlay::CancelTween(edit::EditSession& session) {
    if (!tween_.active)
        return;
    edit::CancelKeyDrag(session.Document(), session.ModelIndex(), tween_.keys);
    session.MarkWritten();
    tween_ = {};
}

namespace {

/// How far from a limb handle a press takes it: the same lit or not.
constexpr f32 kHandlePx = 7.0f;

const char* PivotKey(edit::FootPivot pivot) {
    switch (pivot) {
    case edit::FootPivot::Heel:
        return "edit.auto_ik.pivot.heel";
    case edit::FootPivot::Ball:
        return "edit.auto_ik.pivot.ball";
    case edit::FootPivot::Toe:
        return "edit.auto_ik.pivot.toe";
    }
    return "edit.auto_ik.pivot.heel";
}

/// A rig's words for one of its joints on its side: "left knee".
std::string RigPart(const wem::NodeRig& rig, const char* word) {
    const char* side = rig.side == wem::RigSide::Left    ? "left"
                       : rig.side == wem::RigSide::Right ? "right"
                                                         : "centre";
    return i18n::tr((std::string("rig.part.") + side + "." + word).c_str());
}

/// The joint a swivel turns.
const char* SwivelJoint(const wem::NodeRig& rig) {
    const bool leg = rig.limb == wem::RigLimb::Leg;
    return rig.role == wem::RigRole::Upper   ? (leg ? "hip" : "shoulder")
           : rig.role == wem::RigRole::Lower ? (leg ? "knee" : "elbow")
                                             : "hock";
}

} // namespace

std::optional<NodeOverlay::RollPress> NodeOverlay::RollFor(edit::EditSession& session, u32 end) {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree || end >= tree->size() || pose_.frame.size() != tree->size() ||
        tree->nodes[end].rig.role != wem::RigRole::End || tree->nodes[end].rig.limb != wem::RigLimb::Leg)
        return std::nullopt;
    edit::RollPivots& roll = session.State<edit::RollPivots>();
    const auto picked = roll.picked.find(tree->nodes[end].name);
    if (picked == roll.picked.end())
        return std::nullopt;
    const std::optional<edit::FootPivots>& pivots =
        roll.Of(session.Document(), session.ModelIndex(), end, session.Revision());
    if (!pivots)
        return std::nullopt;
    return RollPress{edit::PivotAt(*tree, pose_.frame, end, pivots->at(picked->second)),
                     picked->second == edit::FootPivot::Ball};
}

void NodeOverlay::FindLimbHandles(edit::EditSession& session, bool blocked) {
    handles_.clear();
    hotHandle_ = -1;
    const wem::NodeTree* tree = session.Nodes();
    if (!tree || !animating_ || !AutoIkLive(session) || keyDragging_ || session.Selection().Count() != 1 ||
        pose_.frame.size() != tree->size())
        return;
    const u32 end = session.Selection().Primary();
    if (end >= tree->size() || tree->nodes[end].rig.role != wem::RigRole::End)
        return;
    const edit::TransformOptions& opts = session.Gizmo();
    const auto add = [&](LimbHandle handle, const Vector3f& inDocument) {
        handle.world = ::whiteout::transform_point(inDocument, toRender_);
        f32 depth = 0.0f;
        if (tools::WorldToScreen(camera_, handle.world, &handle.screen, &depth))
            handles_.push_back(handle);
    };
    // A foot's three dots on its sole, under Rotate (K6).
    if (opts.tool == edit::TransformTool::Rotate && tree->nodes[end].rig.limb == wem::RigLimb::Leg)
        if (const std::optional<edit::FootPivots>& pivots = session.State<edit::RollPivots>().Of(
                session.Document(), session.ModelIndex(), end, session.Revision()))
            for (const edit::FootPivot which : {edit::FootPivot::Heel, edit::FootPivot::Ball, edit::FootPivot::Toe})
                add(LimbHandle{LimbHandle::Kind::Pivot, which, end},
                    edit::PivotAt(*tree, pose_.frame, end, pivots->at(which)));
    // The knee's dot, out along the bend, under Move (K7). A limb whose stage
    // reads a pole has the pole for that.
    if (opts.tool == edit::TransformTool::Move)
        if (const std::optional<wem::Limb> limb = wem::LimbOf(*tree, end); limb && limb->end == end) {
            bool poled = false;
            for (const u32 s : edit::IkStagesOf(session.Document(), session.ModelIndex(), end))
                poled = poled || session.Document().models[session.ModelIndex()].poseStages[s].targets.size() > 1;
            const Vector3f upper = RowOf(pose_.frame[limb->upper], 3);
            const Vector3f lower = RowOf(pose_.frame[limb->lower], 3);
            const Vector3f tip = RowOf(pose_.frame[end], 3);
            const Vector3f line = tip - upper;
            const Vector3f across = line.length() > 1e-6f
                                        ? (lower - upper) - line.normalized() * (lower - upper).dot(line.normalized())
                                        : Vector3f{0, 0, 0};
            if (!poled && across.length() > 1e-3f * line.length()) {
                const f32 reach = (lower - upper).length() + (tip - lower).length();
                add(LimbHandle{LimbHandle::Kind::Swivel, edit::FootPivot::Heel, limb->lower},
                    lower + across.normalized() * (0.25f * reach));
            }
        }
    if (blocked || drag_ != Drag::None || !ImGui::IsMousePosValid())
        return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 radius = kHandlePx * ImGuiDpiScale();
    f32 best = radius * radius;
    for (usize i = 0; i < handles_.size(); ++i) {
        const f32 dx = handles_[i].screen.x - mouse.x;
        const f32 dy = handles_[i].screen.y - mouse.y;
        if (dx * dx + dy * dy <= best) {
            best = dx * dx + dy * dy;
            hotHandle_ = static_cast<i32>(i);
        }
    }
}

void NodeOverlay::RunLimbHandles(ImDrawList* dl, edit::EditSession& session) {
    if (handles_.empty())
        return;
    const wem::NodeTree* tree = session.Nodes();
    edit::RollPivots& roll = session.State<edit::RollPivots>();
    const f32 r = 4.5f * ImGuiDpiScale();
    for (usize i = 0; i < handles_.size(); ++i) {
        const LimbHandle& handle = handles_[i];
        const bool hot = static_cast<i32>(i) == hotHandle_;
        bool picked = false;
        if (handle.kind == LimbHandle::Kind::Pivot && tree) {
            const auto found = roll.picked.find(tree->nodes[handle.node].name);
            picked = found != roll.picked.end() && found->second == handle.pivot;
        }
        // State repaints the dot: picked takes the accent, the pointer's the
        // pointer's ink, and nothing is drawn beside it.
        const ImU32 fill = hot ? ui::PointerWaiting() : picked ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : IM_COL32(235, 235, 235, 255);
        if (handle.kind == LimbHandle::Kind::Pivot) {
            dl->AddCircleFilled(handle.screen, r, fill, 16);
            dl->AddCircle(handle.screen, r, IM_COL32(20, 20, 20, 220), 16, 1.0f);
        } else {
            const ImVec2 c = handle.screen;
            dl->AddQuadFilled(ImVec2(c.x, c.y - r * 1.3f), ImVec2(c.x + r * 1.3f, c.y), ImVec2(c.x, c.y + r * 1.3f),
                              ImVec2(c.x - r * 1.3f, c.y), fill);
            dl->AddQuad(ImVec2(c.x, c.y - r * 1.3f), ImVec2(c.x + r * 1.3f, c.y), ImVec2(c.x, c.y + r * 1.3f),
                        ImVec2(c.x - r * 1.3f, c.y), IM_COL32(20, 20, 20, 220), 1.0f);
        }
    }
    if (hotHandle_ < 0)
        return;
    const LimbHandle handle = handles_[static_cast<usize>(hotHandle_)];
    if (handle.kind == LimbHandle::Kind::Pivot) {
        const std::string& name = tree->nodes[handle.node].name;
        const auto found = roll.picked.find(name);
        const bool picked = found != roll.picked.end() && found->second == handle.pivot;
        ui::DrawPointerHint(dl, i18n::tr(picked ? "edit.auto_ik.pivot.ankle" : PivotKey(handle.pivot)),
                            ui::PointerWaiting());
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (picked)
                roll.picked.erase(name);
            else
                roll.picked[name] = handle.pivot;
        }
        return;
    }
    const wem::NodeRig& rig = tree->nodes[handle.node].rig;
    ui::DrawPointerHint(
        dl,
        i18n::Formatted("edit.auto_ik.swivel", RigPart(rig, SwivelJoint(rig)), rig_words::Source(rig.source))
            .c_str(),
        ui::PointerWaiting());
    // The swivel's own drag, on the knee: the selection stays the foot.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        BeginAutoIkDrag(session, std::span<const u32>(&handle.node, 1), handle.node, handle.world,
                        ctx_.app.Edit().PlayheadTime(), ImGui::GetIO().MousePos)) {
        drag_ = Drag::AutoIk;
        moved_ = false;
    }
}

bool NodeOverlay::AutoIkLive(const edit::EditSession& session) const {
    const edit::TransformOptions& opts = session.Gizmo();
    return animating_ && opts.autoIk &&
           (opts.tool == edit::TransformTool::Move || opts.tool == edit::TransformTool::Rotate) &&
           !ctx_.app.Edit().TimelinePlaying();
}

std::optional<edit::AutoIkDrag> NodeOverlay::KeyableAutoIk(const edit::EditSession& session,
                                                           std::span<const u32> nodes, u32 primary,
                                                           const edit::PoseTime& when,
                                                           std::string* why) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return std::nullopt;
    const edit::TransformOptions& opts = session.Gizmo();
    edit::AutoIkDrag drag = edit::PlanAutoIk(session.Document(), session.ModelIndex(), nodes, primary,
                                             opts.tool, opts.chainLength, when, false);
    if (drag.action == edit::AutoIkAction::Fk)
        return drag;
    // A bone with nothing above it to turn is refused, not moved: a bone moved
    // away from its parent is exactly what Auto IK never does.
    if (drag.action == edit::AutoIkAction::ChainReach && drag.chain.empty()) {
        if (why)
            *why = i18n::tr("edit.auto_ik.none");
        return std::nullopt;
    }
    if (std::string refusal = AutoIkRefusal(session, drag); !refusal.empty()) {
        if (why)
            *why = std::move(refusal);
        return std::nullopt;
    }
    return drag;
}

std::string NodeOverlay::AutoIkRefusal(const edit::EditSession& session, const edit::AutoIkDrag& drag) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return {};
    // Every node the drag keys has to take the key: rotations, a Body's
    // translation when it moves, and an IK goal's or pole's place and turn. A
    // chain IK holds at weight 1 takes none of its own.
    for (const u32 node : edit::AutoIkNodes(*tree, drag)) {
        const bool control = drag.ik && std::find(drag.ik->controls.begin(), drag.ik->controls.end(), node) !=
                                            drag.ik->controls.end();
        if (drag.ik && !control && !drag.ik->keysBones)
            continue;
        const bool steps = control || (!drag.turn && std::find(drag.bodies.begin(), drag.bodies.end(), node) !=
                                                         drag.bodies.end());
        std::string refusal = KeyRefusalFor(session, node, steps ? edit::kTrsTranslation : edit::kTrsRotation);
        if (refusal.empty() && control)
            refusal = KeyRefusalFor(session, node, edit::kTrsRotation);
        if (!refusal.empty())
            return refusal;
    }
    return {};
}

bool NodeOverlay::BeginAutoIkDrag(edit::EditSession& session, std::span<const u32> nodes, u32 primary,
                                  const Vector3f& origin, const edit::PoseTime& when, ImVec2 mouse) {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return false;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TransformOptions& opts = session.Gizmo();
    edit::AutoIkDrag drag;
    if (const std::optional<RollPress> roll = RollFor(session, primary); roll && opts.tool == edit::TransformTool::Rotate) {
        // A foot rolled about its picked pivot (K6): a Reach that takes the
        // gizmo's whole turn.
        drag.when = when;
        if (!edit::PlanFootRoll(*tree, drag, primary, roll->pivot, roll->holdToes))
            return false;
        edit::AttachIkHandle(document, model, drag, primary, opts.tool);
    } else {
        const std::optional<edit::AutoIkDrag> plan = KeyableAutoIk(session, nodes, primary, when, nullptr);
        if (!plan || plan->action == edit::AutoIkAction::Fk)
            return false;
        // The full plan, with the plants and riders found on the press, and
        // the other side's limbs with Mirror Drag on (K7).
        drag = edit::PlanAutoIk(document, model, nodes, primary, opts.tool, opts.chainLength, when, true,
                                opts.mirrorDrag);
    }
    // A forearm's twist bones take their shares (K5).
    drag.twistShares = edit::TwistShares(session);
    // One of those that cannot take its key is left where it is rather than
    // refusing the drag the user asked for.
    const auto keyable = [&](u32 node, u8 kind) { return KeyRefusalFor(session, node, kind).empty(); };
    std::erase_if(drag.holds, [&](const edit::Limb& limb) {
        return !keyable(limb.upper, edit::kTrsRotation) || !keyable(limb.lower, edit::kTrsRotation) ||
               !keyable(limb.end, edit::kTrsRotation);
    });
    std::erase_if(drag.riders, [&](u32 rider) {
        return !keyable(rider, edit::kTrsRotation) || !keyable(rider, edit::kTrsTranslation);
    });

    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    docToRender_ = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space)
                         : Matrix44f::identity();
    renderToDoc_ = Matrix44f::inverse(docToRender_);
    keyDrag_ = edit::BeginKeyDrag(document, model, session.Timeline().clip);
    session.MarkWritten();
    keyDragging_ = true;
    autoIking_ = true;
    keyTool_ = edit::KeyTool::Rotate;
    autoIk_ = std::move(drag);
    dragRoots_ = edit::AutoIkNodes(*tree, autoIk_);
    lastScreenDelta_ = Vector3f{0, 0, 0};
    // A marker is grabbed on the camera-facing plane through where it stands.
    grabOrigin_ = origin;
    Vector3f rayO, rayD;
    tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
    if (!tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &grabPoint_))
        grabPoint_ = grabOrigin_;
    return true;
}

void NodeOverlay::ApplyAutoIkDrag(edit::EditSession& session, const Matrix44f& delta) {
    if (!keyDragging_ || !autoIking_)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    // PageUp and PageDown change a chain's length mid-drag: the chain is
    // planned again over the same press. An IK stage's handle keeps its
    // stage's chain.
    if (autoIk_.action == edit::AutoIkAction::ChainReach && !autoIk_.ik) {
        if (const wem::NodeTree* tree = session.Nodes()) {
            std::vector<u32> chain = edit::ChainAbove(*tree, autoIk_.tip, session.Gizmo().chainLength);
            bool keyable = !chain.empty();
            for (const u32 node : chain)
                keyable = keyable && KeyRefusalFor(session, node, edit::kTrsRotation).empty();
            if (keyable && chain != autoIk_.chain) {
                autoIk_.chain = std::move(chain);
                dragRoots_ = edit::AutoIkNodes(*tree, autoIk_);
            }
        }
    }
    // The drag is a world delta in RENDER space; the keys are the document's.
    const Matrix44f inDocument = docToRender_ * delta * renderToDoc_;
    // Blend over the whole animation (P4) solves at the playhead while the
    // drag lasts, and at every key on release (`EndKeyDrag`).
    const u32 blend = ctx_.app.Edit().BlendMs();
    edit::ApplyAutoIk(document, model, keyDrag_, autoIk_, inDocument, blend == edit::kBlendWhole ? 0 : blend);
    autoIkDelta_ = inDocument;
    session.MarkWritten();
}

std::string NodeOverlay::AutoIkHint(const edit::EditSession& session, u32 node) const {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree || node >= tree->size())
        return {};
    std::string why;
    const edit::PoseTime when = ctx_.app.Edit().PlayheadTime();
    const std::optional<edit::AutoIkDrag> plan =
        KeyableAutoIk(session, std::span<const u32>(&node, 1), node, when, &why);
    if (!plan)
        return why;
    // The joint the press acts for: a hand's attachment reaches with the hand.
    const u32 acted = plan->tip < tree->size() ? plan->tip : node;
    const wem::NodeRig& rig = tree->nodes[acted].rig;
    const bool leg = rig.limb == wem::RigLimb::Leg;
    const std::string source = rig_words::Source(rig.source);
    char line[256] = {};
    switch (plan->action) {
    case edit::AutoIkAction::Reach:
        i18n::Format(line, sizeof(line), "edit.auto_ik.reach", RigPart(rig, leg ? "leg" : "arm"),
                     source);
        break;
    case edit::AutoIkAction::Swivel:
        i18n::Format(line, sizeof(line), "edit.auto_ik.swivel", RigPart(rig, SwivelJoint(rig)),
                     source);
        break;
    case edit::AutoIkAction::Body:
        std::snprintf(line, sizeof(line), "%s",
                      i18n::tr(plan->turn ? "edit.auto_ik.turn" : "edit.auto_ik.body"));
        break;
    case edit::AutoIkAction::ChainReach:
        std::snprintf(line, sizeof(line), i18n::tr("edit.auto_ik.chain"),
                      static_cast<unsigned>(plan->chain.size()));
        break;
    case edit::AutoIkAction::Fk:
        break;
    }
    std::string hint = line;
    // A planted End says so here and nowhere else: state repaints the node
    // rather than adding a mark beside it (the design's §6).
    if (rig.role == wem::RigRole::End) {
        const edit::NodePose pose = edit::PoseNodes(session.Document(), session.ModelIndex(), when);
        if (edit::Planted(*tree, acted, pose)) {
            char planted[160] = {};
            std::snprintf(planted, sizeof(planted), i18n::tr("edit.auto_ik.planted"),
                          RigPart(rig, leg ? "foot" : "hand").c_str());
            hint = hint.empty() ? std::string(planted) : hint + "  \xC2\xB7  " + planted;
        }
    }
    const auto add = [&hint](const char* key) {
        hint = hint.empty() ? std::string(i18n::tr(key)) : hint + "  \xC2\xB7  " + i18n::tr(key);
    };
    if (session.Gizmo().mirrorDrag)
        add("edit.auto_ik.mirrored");
    if (ctx_.app.Edit().BlendMs() == edit::kBlendWhole)
        add("edit.auto_ik.whole");
    return hint;
}

// ---- Markers, marquee and the drag-move -------------------------------------

void NodeOverlay::Interact(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                           bool blocked) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    edit::NodeSelection& selection = session.Selection();
    // Auto IK under Move (EDIT_MODE_AUTO_IK_DESIGN.md §4): a press on a marker
    // or a trail key reaches, swivels or moves the Body, and a node with
    // nothing above it to turn is refused rather than moved away from its
    // parent. Under Rotate a marker press only selects: the gizmo turns.
    const bool live = !picking_ && AutoIkLive(session);
    const bool reaching = live && session.Gizmo().tool == edit::TransformTool::Move;
    // Reposing armed, or held back for a look at the rest: the rest is not what
    // is being edited, so its own marker drag never starts (R§4.3).
    const bool reposeArmed = Reposing(session);
    const bool reposeHeld = reposeArmed || ReposeComparing();

    // §10.3: a trail's key dots, before the markers — the dot is the smaller
    // target, and whatever marker it sits on can be reached elsewhere.
    trailHover_ = -1;
    std::string trailRefusal;
    if (drag_ == Drag::None && !blocked && animating_ && ImGui::IsMousePosValid() &&
        !ctx_.app.Edit().TimelinePlaying()) {
        f32 best = ui::kNodePickRadius * ui::kNodePickRadius;
        for (usize d = 0; d < trailDots_.size(); ++d) {
            const f32 ddx = trailDots_[d].screen.x - mouse.x;
            const f32 ddy = trailDots_[d].screen.y - mouse.y;
            const f32 toDot = ddx * ddx + ddy * ddy;
            if (toDot > best)
                continue;
            // A dot only wins when the pointer is strictly nearer it than the
            // node's OWN marker. The key at the playhead's time sits exactly on
            // the marker — it IS the node, where the node is now — and letting
            // it take the press turned every drag of a selected marker at a key
            // into a trail drag, which Auto IK then never saw.
            const u32 slot = trailDots_[d].node < byNode_.size() ? byNode_[trailDots_[d].node] : kNoNode;
            if (slot != kNoNode && points_[slot].onScreen) {
                const f32 mdx = points_[slot].screen.x - mouse.x;
                const f32 mdy = points_[slot].screen.y - mouse.y;
                if (mdx * mdx + mdy * mdy <= toDot)
                    continue;
            }
            best = toDot;
            trailHover_ = static_cast<i32>(d);
        }
    }
    // A camera's target, before the markers too: a point of its own to aim
    // at, where a marker is reachable all along its body.
    const TargetHandle* aimed = nullptr;
    if (drag_ == Drag::None && !blocked && ImGui::IsMousePosValid()) {
        f32 best = ui::kNodePickRadius * ui::kNodePickRadius;
        for (const TargetHandle& handle : targets_) {
            const f32 tdx = handle.screen.x - mouse.x;
            const f32 tdy = handle.screen.y - mouse.y;
            if (!handle.onScreen || tdx * tdx + tdy * tdy > best)
                continue;
            best = tdx * tdx + tdy * tdy;
            aimed = &handle;
        }
    }
    targetHover_ = aimed ? aimed->node : kNoNode;
    // In Animations a target's drag keys its track: the plate says why it
    // would not, in the gizmo's words.
    const std::string targetRefusal =
        aimed && animating_ && session.Gizmo().tool == edit::TransformTool::Move ? TargetRefusalFor(session, aimed->node)
                                                                                : std::string();
    if (aimed) {
        ui::DrawPointerHint(dl, NameOrKind(tree.nodes[aimed->node]), ui::PointerWaiting(),
                            targetRefusal.empty() ? i18n::tr("edit.panel.target") : targetRefusal.c_str());
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        hovered_ = kNoNode;
    } else if (trailHover_ >= 0) {
        // The plate says which key this is — the node and the time — and,
        // when it cannot be moved, why, in the words the gizmo uses.
        const TrailDot& dot = trailDots_[static_cast<usize>(trailHover_)];
        // Under Auto IK the dot is the node at that key's time, and what the
        // press would do there is what the drag keys there.
        std::optional<edit::AutoIkDrag> dotPlan;
        if (reaching) {
            const edit::PoseTime at{session.Timeline().clip, dot.ms, static_cast<i32>(dot.ms)};
            dotPlan = KeyableAutoIk(session, std::span<const u32>(&dot.node, 1), dot.node, at,
                                    &trailRefusal);
        }
        if (!reaching || (dotPlan && dotPlan->action == edit::AutoIkAction::Fk))
            trailRefusal = KeyRefusalFor(session, dot.node, edit::kTrsTranslation);
        char when[96];
        std::snprintf(when, sizeof(when), "%s  %.3f s", NameOrKind(tree.nodes[dot.node]),
                      static_cast<double>(dot.ms) / 1000.0);
        ui::DrawPointerHint(dl, when, ui::PointerWaiting(), trailRefusal.empty() ? nullptr : trailRefusal.c_str());
        if (trailRefusal.empty())
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        hovered_ = kNoNode;
    } else if (drag_ == Drag::None && !blocked) {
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
            // With Auto IK live the plate says what a press would do and what
            // part of the rig says so, or why it would do nothing (§4, §5.7).
            const std::string hint = live ? AutoIkHint(session, hovered_) : std::string();
            ui::DrawPointerHint(dl, NameOrKind(tree.nodes[hovered_]), ui::PointerWaiting(),
                            hint.empty() ? relation : hint.c_str());
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    } else if (drag_ != Drag::None) {
        hovered_ = kNoNode;
    }
    // With Shift held, what the click would take, before it does.
    way_.clear();
    if (hovered_ != kNoNode && !blocked && io.KeyShift && !io.KeyCtrl)
        way_ = edit::NodeChain(tree, DrawnView(session), selection, hovered_);

    if (blocked) {
        if (drag_ == Drag::Marquee) {
            drag_ = Drag::None;
            region_.Cancel();
        }
        return;
    }

    if (drag_ == Drag::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && aimed) {
        pressAt_ = mouse;
        moved_ = false;
        pressAdditive_ = io.KeyCtrl || io.KeyShift;
        pressRemove_ = false;
        PressTarget(session, aimed->node, pressAdditive_);
        // The marker drag, on the target: Move's screen handle without the aim.
        // In Animations it keys, where everything it takes can be keyed.
        const bool keys = animating_ && !ctx_.app.Edit().TimelinePlaying() &&
                          KeyDragRefusal(session, edit::KeyTool::Move).empty();
        if (session.Gizmo().tool == edit::TransformTool::Move && (!animating_ || keys)) {
            drag_ = Drag::Screen;
            if (animating_)
                BeginKeyDrag(session, edit::KeyTool::Move);
            else
                BeginDrag(tree, session);
            lastScreenDelta_ = Vector3f{0, 0, 0};
            grabOrigin_ = aimed->world;
            Vector3f rayO, rayD;
            tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
            if (!tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &grabPoint_))
                grabPoint_ = grabOrigin_;
        }
    } else if (drag_ == Drag::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && trailHover_ >= 0) {
        // A refused dot does nothing on a press: a drag that grabbed and then
        // would not write is worse than one that never grabs (§5.7).
        pressAt_ = mouse;
        moved_ = false;
        const TrailDot& dot = trailDots_[static_cast<usize>(trailHover_)];
        // Where the dot's key puts the node, which is what the drag grabs.
        Vector3f dotAt = camera_.eye;
        for (usize n = 0; n < trailKey_.nodes.size() && n < trails_.size(); ++n)
            if (trailKey_.nodes[n] == dot.node)
                for (const edit::TrailSample& sample : trails_[n])
                    if (sample.ms == dot.ms)
                        dotAt = ::whiteout::transform_point(sample.position, toRender_);
        // Under Auto IK, keyed at the dot's own time — posed as the trail was
        // sampled, the global clock at the clip's own time, so the grab
        // starts exactly where the dot is drawn.
        const edit::PoseTime dotWhen{session.Timeline().clip, dot.ms, static_cast<i32>(dot.ms)};
        if (trailRefusal.empty() && reaching &&
            BeginAutoIkDrag(session, std::span<const u32>(&dot.node, 1), dot.node, dotAt, dotWhen,
                            mouse)) {
            drag_ = Drag::AutoIk;
        } else if (trailRefusal.empty()) {
            const model::Actor* actor = ctx_.app.Playback().FocusActor();
            wem::Document& document = session.Document();
            docToRender_ = actor ? edit::DocumentToRender(actor->worldTransform, actor->worldScale,
                                                          document.space)
                                 : Matrix44f::identity();
            renderToDoc_ = Matrix44f::inverse(docToRender_);
            keyDrag_ = edit::BeginKeyDrag(document, session.ModelIndex(), session.Timeline().clip);
            session.MarkWritten();
            keyDragging_ = true;
            keyTool_ = edit::KeyTool::Move;
            trailNode_ = dot.node;
            trailMs_ = dot.ms;
            trailDelta_ = Vector3f{0, 0, 0};
            dragRoots_ = {dot.node};
            // The screen plane through the dot's own point, as a marker drag
            // takes the plane through the marker.
            Vector3f rayO, rayD;
            tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
            grabOrigin_ = dotAt;
            if (!tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &grabPoint_))
                grabPoint_ = grabOrigin_;
            drag_ = Drag::Trail;
        }
    } else if (drag_ == Drag::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pressAt_ = mouse;
        moved_ = false;
        // The editor's one selection rule (EDIT_MODE_SKIN_UX_DESIGN.md §5.1):
        // Shift or Ctrl makes a marquee add, both make it take away.
        pressAdditive_ = io.KeyCtrl || io.KeyShift;
        pressRemove_ = io.KeyCtrl && io.KeyShift;
        if (hovered_ != kNoNode && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            // The node and all under it, in place of what the first click did.
            const std::vector<u32> branch = edit::NodeBranch(tree, DrawnView(session), hovered_);
            selection = beforeClick_;
            selection.Prune(tree.size());
            if (edit::CombineInto(selection, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::DoubleClick),
                                  branch))
                selection.Add(hovered_);
            partSession_ = &session;
            partPrimary_ = selection.Primary();
            return;
        }
        if (hovered_ != kNoNode) {
            beforeClick_ = selection;
            if (!picking_ && PressBody(session, hovered_, pressAdditive_)) {
                // A selected camera's other part, added or taken back.
            } else if (pressRemove_) {
                selection.Remove(hovered_);
            } else if (io.KeyCtrl) {
                selection.Toggle(hovered_);
            } else if (io.KeyShift) {
                selection.AddAll(edit::NodeChain(tree, DrawnView(session), selection, hovered_));
                selection.Add(hovered_);
            } else if (!selection.Contains(hovered_)) {
                selection.Set(hovered_);
            } else {
                selection.Add(hovered_); // already in: make it the primary
            }
            // `PressBody` has said what the press left picked.
            partSession_ = &session;
            partPrimary_ = selection.Primary();
            if (picking_)
                return;
            // Armed, a press on a selected marker under Move is a gesture on
            // the pending pose; under Rotate it only selects.
            if (reposeHeld) {
                // Rigging moves the posed joint alone (RIGGING §1).
                if (reposeArmed && session.Gizmo().tool == edit::TransformTool::Move && !pressRemove_ &&
                    selection.Contains(hovered_) &&
                    (Rigging(session) ? BeginRigReposeDrag(session, selection.Nodes())
                                      : BeginReposeDrag(session, selection.Nodes(), hovered_))) {
                    drag_ = Drag::Repose;
                    lastScreenDelta_ = Vector3f{0, 0, 0};
                    grabOrigin_ = points_[byNode_[hovered_]].world;
                    Vector3f rayO, rayD;
                    tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
                    if (!tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &grabPoint_))
                        grabPoint_ = grabOrigin_;
                }
                return;
            }
            // Auto IK: a press on a marker drags what the plan says. A node it
            // refuses is only selected, and the hover plate has already said
            // why; one it leaves to FK gets the plain marker drag below. A
            // chain under IK takes its handle with Auto IK off too.
            const bool ikHandle = animating_ && session.Gizmo().tool == edit::TransformTool::Move &&
                                  !ctx_.app.Edit().TimelinePlaying() && selection.Contains(hovered_) &&
                                  edit::TakesIkHandle(session.Document(), session.ModelIndex(), selection.Nodes(),
                                                      hovered_, edit::TransformTool::Move,
                                                      ctx_.app.Edit().PlayheadTime());
            if ((reaching || ikHandle) && !pressRemove_ && selection.Contains(hovered_)) {
                const std::vector<u32> nodes = selection.Nodes();
                std::string refusal;
                const std::optional<edit::AutoIkDrag> plan = KeyableAutoIk(
                    session, nodes, hovered_, ctx_.app.Edit().PlayheadTime(), &refusal);
                if (!plan)
                    return;
                if (plan->action != edit::AutoIkAction::Fk) {
                    if (BeginAutoIkDrag(session, nodes, hovered_, points_[byNode_[hovered_]].world,
                                        ctx_.app.Edit().PlayheadTime(), mouse))
                        drag_ = Drag::AutoIk;
                    return;
                }
            }
            // Press ON a marker and drag: the gizmo's screen handle without
            // having to aim at it (§7). Move only — a marker drag that rotated
            // would have no handle to say about what.
            const bool moving =
                session.Gizmo().tool == edit::TransformTool::Move && !selection.Empty();
            // In Animations it writes translation keys, when they can be written,
            // and a camera's Target ones where it is picked by its target too.
            const bool keys = animating_ && !ctx_.app.Edit().TimelinePlaying() &&
                              KeyDragRefusal(session, edit::KeyTool::Move).empty();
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
            region_.Press(mouse);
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
                ApplyDrag(tree, Matrix44f::translation(d), Vector3f{1, 1, 1});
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

    if (drag_ == Drag::AutoIk) {
        Vector3f rayO, rayD;
        tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
        Vector3f hit;
        // Nothing is written until the pointer has actually moved: a click on
        // a marker with Auto IK live is a selection, not a key. A degenerate
        // ray holds the last good delta, as the marker drag does.
        if (moved_ && tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &hit)) {
            Vector3f d = hit - grabPoint_;
            if (session.Gizmo().snapTranslate != io.KeyCtrl) {
                const f32 step = std::max(session.Gizmo().translateStep, 0.001f);
                d = camera_.right * tools::SnapDelta(d.dot(camera_.right), step) +
                    camera_.up * tools::SnapDelta(d.dot(camera_.up), step);
            }
            if (d != lastScreenDelta_) {
                lastScreenDelta_ = d;
                ApplyAutoIkDrag(session, Matrix44f::translation(d));
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // The key drag's own release: one entry when it moved, nothing when
            // it did not.
            EndKeyDrag(session);
            drag_ = Drag::None;
        }
        return;
    }

    if (drag_ == Drag::Repose) {
        Vector3f rayO, rayD;
        tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
        Vector3f hit;
        // As Auto IK's marker drag: nothing is written until the pointer has
        // moved, so a click is a selection and not a correction.
        if (moved_ && tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &hit)) {
            Vector3f d = hit - grabPoint_;
            if (session.Gizmo().snapTranslate != io.KeyCtrl) {
                const f32 step = std::max(session.Gizmo().translateStep, 0.001f);
                d = camera_.right * tools::SnapDelta(d.dot(camera_.right), step) +
                    camera_.up * tools::SnapDelta(d.dot(camera_.up), step);
            }
            if (d != lastScreenDelta_) {
                lastScreenDelta_ = d;
                ApplyReposeDrag(session, Matrix44f::translation(d));
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            EndReposeDrag(session);
            drag_ = Drag::None;
        }
        return;
    }

    if (drag_ == Drag::Trail) {
        Vector3f rayO, rayD;
        tools::ScreenToRay(camera_, mouse, &rayO, &rayD);
        Vector3f hit;
        // A degenerate ray holds the last good delta, as the marker drag does.
        if (tools::RayPlane(rayO, rayD, grabOrigin_, camera_.forward, &hit)) {
            Vector3f d = hit - grabPoint_;
            if (session.Gizmo().snapTranslate != io.KeyCtrl) {
                const f32 step = std::max(session.Gizmo().translateStep, 0.001f);
                d = camera_.right * tools::SnapDelta(d.dot(camera_.right), step) +
                    camera_.up * tools::SnapDelta(d.dot(camera_.up), step);
            }
            if (d != trailDelta_)
                ApplyTrailDrag(session, d);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            EndTrailDrag(session);
            drag_ = Drag::None;
        }
        return;
    }

    if (drag_ == Drag::Marquee) {
        // The editor's one drag: a box or a lasso as the Selection group says,
        // catching what it crosses as the Mesh workspace's does.
        const ui::DragSelect::Step step = region_.Track(mouse, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                        session.ElementToolState().lasso, dl);
        if (step == ui::DragSelect::Step::Click) {
            // A click on empty space clears, unless it was additive.
            if (!pressAdditive_)
                selection.Clear();
        } else if (step == ui::DragSelect::Step::Drag) {
            const std::vector<u32> inside = edit::PickInRegion(picks_, bodyPicks_, region_.Polygon());
            if (pressRemove_) {
                for (const u32 node : inside)
                    selection.Remove(node);
            } else if (pressAdditive_) {
                selection.AddAll(inside);
            } else {
                selection.SetAll(inside);
            }
        }
        if (step == ui::DragSelect::Step::Click || step == ui::DragSelect::Step::Drag) {
            drag_ = Drag::None;
            moved_ = false;
        }
    }
}

// ---- Link's pick ------------------------------------------------------------

void NodeOverlay::BeginRidePick() {
    BeginLinkPick();
    ridePick_ = linkPick_;
}

void NodeOverlay::BeginLinkPick() {
    linkSession_ = ctx_.app.Edit().Session();
    linkPick_ = linkSession_ != nullptr;
    ridePick_ = false;
    ask_.reset();
    create_.Disarm();
}

void NodeOverlay::BeginNodeAsk(NodeAsk ask) {
    linkSession_ = ctx_.app.Edit().Session();
    linkPick_ = linkSession_ != nullptr;
    ridePick_ = false;
    ask_ = std::move(ask);
}

void NodeOverlay::BeginCreate(edit::CreateTool tool) {
    linkPick_ = false;
    create_.Arm(tool, ctx_.app.Edit().Session());
}

u32 NodeOverlay::BoneUnder(ImVec2 at) const {
    if (!skinning_)
        return kNoNode;
    return edit::PickAt(picks_, bodyPicks_, at, ui::kNodePickRadius, ui::kNodeLinkPickRadius,
                        ui::kNodeBodyPickRadius);
}

void NodeOverlay::PickParent(ImDrawList* dl, wem::NodeTree& tree, edit::EditSession& session,
                             bool blocked) {
    const ImGuiIO& io = ImGui::GetIO();
    hovered_ = kNoNode;
    if (!io.WantTextInput && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        linkPick_ = false;
        return;
    }
    // No pointer at all (a headless capture) is nothing to band to.
    if (blocked || !ImGui::IsMousePosValid())
        return;

    const ImVec2 mouse = io.MousePos;
    const u32 pick = edit::PickAt(picks_, bodyPicks_, mouse, ui::kNodePickRadius,
                                  ui::kNodeLinkPickRadius, ui::kNodeBodyPickRadius);
    // A ride is on a bone or a helper that is not the rider itself, nor hangs
    // from it, nor rides it: a node cannot carry what carries it.
    const auto canRide = [&] {
        const wem::NodeKind kind = tree.nodes[pick].kind;
        if (kind != wem::NodeKind::Bone && kind != wem::NodeKind::Helper)
            return false;
        for (const u32 rider : session.Selection().Nodes()) {
            for (u32 up = pick; up < tree.size(); up = tree.nodes[up].parent)
                if (up == rider)
                    return false;
            if (wem::RidesOn(tree, pick, rider))
                return false;
        }
        return true;
    };
    const bool fits = pick != kNoNode && (ask_        ? ask_->fits(tree, pick)
                                          : ridePick_ ? canRide()
                                                      : edit::CanLinkTo(tree, session.Selection().Nodes(), pick));
    // Only a node the selection can hang off lights up; the one it cannot is
    // said in words beside the pointer instead.
    if (fits)
        hovered_ = pick;

    // The rubber band 3ds Max draws: from the node being linked to the pointer.
    // A node still to be made has no place to band from.
    const u32 primary = create_.Armed() ? kNoNode : session.Selection().Primary();
    if (primary < tree.size() && points_[byNode_[primary]].onScreen)
        dl->AddLine(points_[byNode_[primary]].screen, mouse, ui::MarqueeLine(), 1.5f);

    char hint[192];
    if (fits && (ask_ || ridePick_)) {
        const wem::Node& target = tree.nodes[pick];
        i18n::Format(hint, sizeof(hint), "app.label_value", i18n::tr(ask_ ? ask_->label : "edit.wheel.rig.rides"),
                     target.name.empty() ? wem::ToString(target.kind) : target.name.c_str());
    } else if (fits) {
        const wem::Node& target = tree.nodes[pick];
        std::snprintf(hint, sizeof(hint), i18n::tr("edit.link.to"),
                      target.name.empty() ? wem::ToString(target.kind) : target.name.c_str());
    } else if (ask_) {
        std::snprintf(hint, sizeof(hint), "%s", i18n::tr(pick != kNoNode ? ask_->refused : "edit.pick.view"));
    } else if (ridePick_) {
        std::snprintf(hint, sizeof(hint), "%s",
                      i18n::tr(pick != kNoNode ? "edit.wheel.rig.pick.refused" : "edit.wheel.rig.pick"));
    } else {
        std::snprintf(hint, sizeof(hint), "%s",
                      i18n::tr(pick != kNoNode ? "edit.link.refused" : "edit.link.pick"));
    }
    ui::DrawPointerHint(dl, hint, fits ? ui::PointerWaiting() : (pick != kNoNode ? kRefused : kLabel));
    ImGui::SetMouseCursor(fits ? ImGuiMouseCursor_Hand
                               : (pick != kNoNode ? ImGuiMouseCursor_NotAllowed
                                                  : ImGuiMouseCursor_Arrow));

    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    // A refused node keeps the pick up, so the next click can be the right
    // one; empty space is "never mind".
    if (fits) {
        if (ask_) {
            ask_->take(session, pick);
        } else if (ridePick_) {
            const std::vector<u32> riders = session.Selection().Nodes();
            session.Commit(edit::SetRig(session.Document().models[session.ModelIndex()], riders,
                                        edit::RigField::RidesWith, pick));
        } else {
            session.LinkSelected(pick);
        }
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

void NodeOverlay::CreateCameraFromView() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const model::Actor* actor = app.Playback().FocusActor();
    const edit::commands::CommandSpec* command = edit::commands::Registry().Get("node_camera");
    if (!tree || !actor || !command)
        return;
    // The view, taken into the document: the command speaks document space.
    const renderer::Camera& camera = app.Service().Scene().Camera();
    const Matrix44f renderToDoc = Matrix44f::inverse(
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space));
    const Vector3f eye = whiteout::transform_point(camera.GetOrbitSource(), renderToDoc);
    const Vector3f target = whiteout::transform_point(camera.GetTarget(), renderToDoc);
    // A clip plane is a distance along the view, so it scales as the view does
    // between the two spaces.
    const f32 along = (camera.GetTarget() - camera.GetSource()).length();
    const f32 scale = along > 1e-6f ? (target - eye).length() / along : 1.0f;
    // What the view shows now, which a `CAM_` camera fixes vertically.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const f32 fov = camera.DiagonalFovAt(viewport->Size.y > 1.0f ? viewport->Size.x / viewport->Size.y : 1.0f);

    namespace json = edit::commands::json;
    const auto point = [](const Vector3f& v) {
        json::Value list = json::Value::array();
        for (const f32 c : {v.x, v.y, v.z})
            list.push(json::Value::number(c));
        return list;
    };
    json::Value args = json::Value::object();
    args.set("eye", point(eye));
    args.set("target", point(target));
    args.set("fov_deg", json::Value::number(fov * 180.0 / 3.14159265358979));
    args.set("near", json::Value::number(camera.GetNearZ() * scale));
    args.set("far", json::Value::number(camera.GetFarZ() * scale));
    args.set("aspect", json::Value::number(viewport->Size.y > 1.0f ? viewport->Size.x / viewport->Size.y : 1.0f));
    const usize before = tree->size();
    edit::commands::CommandContext context{*session};
    if (!command->run(context, args).ok || tree->size() <= before)
        return;
    const u32 made = static_cast<u32>(tree->size() - 1);
    std::string name = tree->nodes[made].name;
    session->Selection().Set(made);
    // The drawn model lists the camera once it is rebuilt from the buffer, which
    // is asked for now, as Play asks: the picture is the same either way, and
    // the View plate names the camera from the next frame.
    app.Playback().StickToCamera(std::move(name));
    app.Edit().SyncIfStale();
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
        // In the frame the overlay draws it in, which on an explicit-bind rig
        // is not the skinning bind above.
        for (const Vector3f& corner : edit::ProjectorCorners(tree->nodes[node], edit::NodeFrame(*tree, node) * toRender))
            grow(lo, hi, corner);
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

void NodeOverlay::PoseReposePreview(edit::EditSession* session) {
    ViewerApp& app = ctx_.app;
    reposePose_.reset();
    const DocumentState& state = app.Documents().ActiveState();
    const ReposeState& repose = app.Edit().Repose();
    if (!session || state.workspace != Workspace::Nodes || state.mode != ViewerMode::Edit)
        return;
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (model >= document.models.size())
        return;
    // What the pose feed shows on the actor (`EditService::FeedPose`), posed
    // again for the markers so the gizmo stands where the mesh does: armed,
    // the pending repose; otherwise, and held for a look at the rest, the
    // rest with its constraints on.
    const std::vector<edit::NodeDelta> deltas =
        repose.open && !repose.comparing
            ? edit::TestPoseDeltas(document.models[model], edit::ReposeSlotOf(document.models[model]))
            : std::vector<edit::NodeDelta>{};
    if (deltas.empty() && !edit::Constrained(document, model))
        return;
    edit::PoseTime rest;
    rest.globals = false;
    rest.bind = true;
    edit::NodePose posed = edit::PoseNodes(document, model, rest, deltas);
    if (!posed.skin.empty())
        reposePose_ = std::move(posed);
}

bool NodeOverlay::RunShapeHandles(ImDrawList* dl, edit::EditSession& session, bool blocked, bool gizmoOwns) {
    // At rest only: Animations keys a pose, and Reposing poses one.
    if (animating_ || Reposing(session) || ReposeComparing()) {
        shapes_.Cancel(&session);
        return false;
    }
    const u32 primary = session.Selection().Primary();
    bodyFrames_.resize(shapeFrames_.size());
    for (usize i = 0; i < shapeFrames_.size(); ++i) {
        const edit::NodeShapeFrame& from = shapeFrames_[i];
        edit::BodyFrame& to = bodyFrames_[i];
        to.frame = from.frame;
        to.unit = from.unit;
        to.pixel = from.pixel;
        // A frozen node is out of the way: drawn, never sized.
        to.drawn = from.visible && !(i == primary && from.frozen);
        to.placement = from.placement;
    }
    const edit::TransformOptions& steps = session.Gizmo();
    ShapeHandlesTool::Frame frame;
    frame.session = &session;
    frame.camera = &camera_;
    frame.frames = bodyFrames_;
    frame.gizmo = gizmoPrint_ ? &*gizmoPrint_ : nullptr;
    frame.offered = !blocked && !gizmoOwns && drag_ == Drag::None;
    frame.snap = steps.snapTranslate != ImGui::GetIO().KeyCtrl;
    frame.step = steps.translateStep;
    return shapes_.Run(dl, frame);
}

void NodeOverlay::SettleShapeDrag(const edit::EditSession* session, bool inNodes) {
    if (!shapes_.Dragging() || (inNodes && session && session->Serial() == shapes_.Serial()))
        return;
    // Back to the press in the buffer it was made in, wherever the tabs are now.
    edit::EditSession* pressedIn = nullptr;
    DocumentManager& documents = ctx_.app.Documents();
    for (i32 i = 0; i < documents.Count(); ++i)
        if (Document* doc = documents.At(i); doc->state.edit && doc->state.edit->Serial() == shapes_.Serial())
            pressedIn = doc->state.edit.get();
    shapes_.Cancel(pressedIn);
}

void NodeOverlay::Build() {
    gizmoPrint_.reset();
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    model::Actor* actor = app.Playback().FocusActor();

    // A gesture outlives nothing it was pressed in: another tab come up under
    // the held button, the section disarmed, the workspace or the mode left.
    // Back to the press, in its own document, before anything else reads it.
    const bool inNodes = state.mode == ViewerMode::Edit && state.workspace == Workspace::Nodes;
    if (reposeDragging_ && (!session || session->Serial() != reposeSerial_ || !inNodes || !Reposing(*session))) {
        CancelReposeDrag();
        drag_ = Drag::None;
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
    }

    PoseReposePreview(session);
    SettleShapeDrag(session, inNodes);

    // A Tween likewise: back to its press in its own document.
    if (tween_.active && (!session || session->Serial() != tween_.serial || state.mode != ViewerMode::Edit ||
                          state.workspace != Workspace::Animations)) {
        DocumentManager& documents = app.Documents();
        for (i32 i = 0; i < documents.Count(); ++i)
            if (Document* doc = documents.At(i); doc->state.edit && doc->state.edit->Serial() == tween_.serial)
                CancelTween(*doc->state.edit);
        tween_ = {};
    }

    // Another document's buffer, or none: a pick waiting for a parent belongs
    // to the selection it was begun on.
    if (session != linkSession_)
        linkPick_ = false;

    // Skin draws the rig too — bones only, and in x-ray, because a rig is
    // inside the mesh it drives (EDIT_MODE_SKIN_DESIGN.md §2.2).
    const bool shown = state.workspace == Workspace::Nodes ||
                       state.workspace == Workspace::Animations ||
                       state.workspace == Workspace::Skin;
    // And the Workshop's tools that act on nodes, to pick them on.
    picking_ = state.workspace == Workspace::Workshop && WorkshopState::ShowsRig(state.workshop->tool);
    if (state.mode != ViewerMode::Edit || !(shown || picking_) || !tree || !actor) {
        // A key drag has written the document; it goes back to the press.
        if (keyDragging_ && session)
            CancelKeyDrag(*session);
        keyDragging_ = false;
        if (drag_ != Drag::None) {
            CancelDrag();
            drag_ = Drag::None;
        }
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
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
        trailKey_ = {};
        trails_.clear();
        trailDots_.clear();
        ghostKey_ = {};
        ghosts_.clear();
        animating_ = false;
        blockedByHost_ = false;
        picking_ = bonesOnly_ = false;
        way_.clear();
        return;
    }
    // Animations keys instead of editing the rest, and has no Create and no
    // Link (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3). A drag the workspace changed
    // under ends where it is.
    skinning_ = state.workspace == Workspace::Skin;
    bonesOnly_ = skinning_ || picking_;
    if (picking_)
        skinView_ = edit::WorkshopRigView(*session);
    if (skinning_) {
        skinView_ = edit::SkinRigView(*session);
        // Its one hover is the skin overlay's, which is built after this.
        hovered_ = std::exchange(litByHost_, kNoNode);
    }
    // The viewport bar's eye is off: no kind is drawn, and so none is picked.
    if (!ctx_.app.OverlaysShown()) {
        if (!bonesOnly_)
            skinView_ = session->View();
        for (u32 g = 0; g < static_cast<u32>(edit::NodeKindGroup::Count); ++g)
            edit::SetGroupShown(skinView_, static_cast<edit::NodeKindGroup>(g), false);
        skinView_.showLabels = false;
    }
    const bool animating = state.workspace == Workspace::Animations;
    if (animating != animating_) {
        if (keyDragging_)
            CancelKeyDrag(*session);
        else if (drag_ == Drag::Gizmo || drag_ == Drag::Screen)
            EndDrag(*tree, *session);
        drag_ = Drag::None;
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
    }
    animating_ = animating;
    if (animating_) {
        UpdateAnimMarks(*session, tree->size());
        UpdateTrails(*session);
        UpdateGhosts(*session);
        create_.Disarm();
        linkPick_ = false;
        // Esc takes a key drag back to the press (§5.4).
        if (keyDragging_ && !ImGui::GetIO().WantTextInput && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            CancelKeyDrag(*session);
            drag_ = Drag::None;
            tools::ResetGizmo(tools::GizmoOwner::Nodes);
        }
    }
    // And a repose drag, the same way.
    if (reposeDragging_ && !ImGui::GetIO().WantTextInput && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        CancelReposeDrag();
        drag_ = Drag::None;
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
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
    // Tween's key or the wheel's Pose ▸ Tween (P1).
    if (std::exchange(ctx_.tweenRequested, false) && animating_)
        BeginTween(*session);

    // Create first: a click can finish a node, and the node in hand is drawn
    // where this frame's pointer put it. The frame whose click finished a
    // shape and put the tool down is still Create's, or that click would go
    // on to pick past the new node.
    // A form's pick over an armed Create, its parent's, has the clicks first.
    const bool creating = create_.Armed() && !(linkPick_ && ask_);
    const Matrix44f docToRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    if (creating) {
        linkPick_ = false;
        hovered_ = kNoNode;
        create_.Frame(*tree, *session, camera_, Matrix44f::inverse(docToRender), blocked);
    }
    const DraftInTree draft(*tree, create_.Shown());

    Project(*tree, *actor);
    if (draft.Index() != kNoNode) {
        // Shown whatever the Display group hides, and lit: it is what the
        // pointer is holding.
        points_[byNode_[draft.Index()]].visible = true;
        hovered_ = draft.Index();
    }
    CollectTargets(*tree, *session);
    // A selection that moved on without a press here is of cameras whole.
    if (session != partSession_ || session->Selection().Primary() != partPrimary_) {
        session->View().cameraPart = edit::CameraPart::Body;
        partSession_ = session;
        partPrimary_ = session->Selection().Primary();
    }

    // The background draw list, so the markers sit under every panel and over
    // the scene without the renderer knowing about them.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    DrawIkCurves(dl, *tree, *session);
    DrawMarkers(dl, *tree, *session);
    // The blocking preview says it is on (T2): a drag starts from the held
    // pose, so the picture is not the curve.
    if (animating_ && session->Timeline().stepped && !session->Timeline().gamePreview) {
        const char* text = i18n::tr("timeline.stepped.plate");
        const ImVec2 size = ImGui::CalcTextSize(text);
        const ImVec2 at(std::floor(vp->Pos.x + (vp->Size.x - size.x) * 0.5f), std::floor(vp->Pos.y + 44.0f));
        dl->AddRectFilled(ImVec2(at.x - 8.0f, at.y - 4.0f), ImVec2(at.x + size.x + 8.0f, at.y + size.y + 4.0f),
                          kHintPlate, 4.0f);
        dl->AddText(at, IM_COL32_WHITE, text);
    }
    trailDots_.clear();
    if (animating_ && DrawnView(*session).motionTrail)
        DrawTrails(dl, *tree, *session);
    SubmitShapes(*tree, *session);

    // The Skin workspace draws the rig but does not work it: its left button is
    // the skin overlay's (EDIT_MODE_SKIN_DESIGN.md §2.6), and the transform
    // gizmo here writes a node's REST transform — an edit this workspace never
    // means to make. The Pose tool moves bones through its own overrides (§11.2),
    // which is SK3's.
    if (state.workspace == Workspace::Skin) {
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
        wantsMouse_ = false;
        return;
    }
    // The Workshop's is picked on and never moved.
    if (picking_) {
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
        const bool up = ctx_.app.OverlaysShown() && skinView_.showBones;
        if (up)
            Interact(dl, *tree, *session, blocked);
        else
            hovered_ = kNoNode;
        wantsMouse_ = up && !blocked;
        return;
    }

    // A Tween in hand takes the pointer, as Create does: the markers stay, the
    // gizmo and the picks wait.
    if (tween_.active) {
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
        hovered_ = kNoNode;
        RunTween(dl, *session);
        wantsMouse_ = true;
        return;
    }

    if (creating) {
        // In place of the gizmo and the picking, as Link's pick is: a click in
        // the view means "here".
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
        hovered_ = kNoNode;
        if (create_.Armed() && !blocked && ImGui::IsMousePosValid()) {
            create_.DrawMarks(dl, camera_, docToRender);
            ui::DrawPointerHint(dl, i18n::tr(create_.StepKey()), ui::PointerWaiting(),
                                i18n::tr(create_.RightClickKey()));
            ui::DrawPointerReadout(dl, create_.Readout().c_str());
        }
        wantsMouse_ = !blocked;
        return;
    }

    if (linkPick_ && !ask_ && session->Selection().Empty())
        linkPick_ = false;
    if (linkPick_) {
        // Pressed from the ribbon, never mid-drag, so there is nothing to
        // cancel — only the gizmo's hover, which it would otherwise keep.
        tools::ResetGizmo(tools::GizmoOwner::Nodes);
        PickParent(dl, *tree, *session, blocked);
        wantsMouse_ = !blocked;
        return;
    }

    // A foot's pivot dots and the knee's swivel dot (K6, K7): found first, so
    // the gizmo knows one is under the pointer; drawn over it after.
    handles_.clear();
    hotHandle_ = -1;
    if (animating_)
        FindLimbHandles(*session, blocked);
    // Armed, the pose is what the gizmo edits; held for a look at the rest,
    // nothing is.
    const bool gizmoOwns = animating_                  ? RunKeyGizmo(dl, *tree, *session, blocked)
                           : Reposing(*session)         ? RunReposeGizmo(dl, *tree, *session, blocked)
                           : ReposeComparing()         ? false
                                                       : RunGizmo(dl, *tree, *session, blocked || shapes_.Dragging());
    const bool handleOwns = (hotHandle_ >= 0 || RunShapeHandles(dl, *session, blocked, gizmoOwns)) && drag_ == Drag::None;
    RunLimbHandles(dl, *session);
    if (handleOwns)
        hovered_ = kNoNode;
    else if (!gizmoOwns || drag_ == Drag::Screen || drag_ == Drag::Marquee || drag_ == Drag::Trail ||
             drag_ == Drag::AutoIk)
        Interact(dl, *tree, *session, blocked || (gizmoOwns && drag_ == Drag::None));
    else
        hovered_ = kNoNode;

    wantsMouse_ = !blocked;
}

} // namespace whiteout::flakes

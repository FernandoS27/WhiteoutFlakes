#include "ui/hotkeys.h"
#include "ui/services/node_create_tool.h"

#include "edit/create_commit.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "imgui_theme.h"
#include "localization.h"
#include "edit/transform_options.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr u32 kNoNode = wem::kInvalidNode;

/// How far a press may wander and still be a click: a right drag is the orbit,
/// and a left one that placed a shape is sizing it.
constexpr f32 kSlop = ui::kMarqueeThreshold;

/// The yellow a step's marks wear, as Mesh Create's do.
constexpr ImU32 kMark = IM_COL32(255, 210, 96, 240);

/// The pointer's ray, and the camera it came from, in the document's space.
edit::CreateRay RayAt(const tools::CameraProjection& camera, const Matrix44f& renderToDoc,
                      ImVec2 pixel) {
    Vector3f origin;
    Vector3f direction;
    tools::ScreenToRay(camera, pixel, &origin, &direction);
    const auto toDoc = [&](const Vector3f& v) {
        const Vector3f d = whiteout::transform_normal(v, renderToDoc);
        return d.length_squared() > 1e-12f ? d.normalized() : v;
    };
    edit::CreateRay ray;
    ray.origin = whiteout::transform_point(origin, renderToDoc);
    ray.direction = toDoc(direction);
    ray.forward = toDoc(camera.forward);
    ray.up = toDoc(camera.up);
    return ray;
}

/// The Transform group's snap, turned the other way while Ctrl is held — as it
/// is for the gizmo.
f32 SnapStep(const edit::EditSession& session, const ImGuiIO& io) {
    const edit::TransformOptions& options = session.Gizmo();
    return options.snapTranslate != io.KeyCtrl ? std::max(options.translateStep, 0.001f) : 0.0f;
}

} // namespace

void NodeCreateTool::Arm(edit::CreateTool tool, const edit::EditSession* session) {
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree) {
        Disarm();
        return;
    }
    if (tool != tool_ && name_ == autoName_)
        name_.clear(); // the form seeds the new type's
    tool_ = tool;
    armed_ = true;
    session_ = session;
    chain_ = kNoNode;
    pressed_ = false;
    Restart(*tree, *session);
}

void NodeCreateTool::Disarm() {
    armed_ = false;
    session_ = nullptr;
    shown_ = false;
    chain_ = kNoNode;
    pressed_ = false;
    draft_ = {};
}

void NodeCreateTool::SyncForm(const wem::NodeTree& tree, const edit::EditSession& session) {
    // A renumbering edit moved every index the form holds, and the selection
    // was renumbered with the nodes, so the parent starts over from it.
    const u32 primary = session.Selection().Primary();
    if (primary != seenPrimary_ || session.Numbering() != formNumbering_) {
        seenPrimary_ = primary;
        formNumbering_ = session.Numbering();
        parent_ = primary;
    }
    if (parent_ >= tree.size())
        parent_ = kNoNode; // an undo took it away
    if (name_.empty()) {
        autoName_ = edit::DefaultNodeName(tool_, tree, session.DrawnProfile());
        name_ = autoName_;
    }
}

u32 NodeCreateTool::NextParent(const wem::NodeTree& tree) const {
    return edit::CreateParent(tool_, tree, chain_ < tree.size() ? chain_ : parent_);
}

void NodeCreateTool::SetSc2Shape(wem::Sc2EmitterShape shape, const wem::NodeTree& tree,
                                 const edit::EditSession& session) {
    sc2Shape_ = shape;
    if (armed_)
        Restart(tree, session);
}

void NodeCreateTool::SetHitShape(wem::native::M3HitTestShapeType shape, const wem::NodeTree& tree,
                                 const edit::EditSession& session) {
    hitShape_ = shape;
    if (armed_)
        Restart(tree, session);
}

void NodeCreateTool::Restart(const wem::NodeTree& tree, const edit::EditSession& session) {
    draft_ = edit::BeginDraft(tool_, tree, NextParent(tree), name_, session.DrawnProfile());
    edit::SeedSc2Shape(draft_, sc2Shape_);
    edit::SeedHitTestShape(draft_, hitShape_);
    // Not drawn until the pointer places it, not at its parent's origin.
    shown_ = false;
    aimed_ = false;
    revision_ = session.Revision();
    numbering_ = session.Numbering();
}

void NodeCreateTool::Frame(wem::NodeTree& tree, edit::EditSession& session,
                           const tools::CameraProjection& camera, const Matrix44f& renderToDoc,
                           bool blocked) {
    shown_ = false;
    if (!armed_)
        return;
    if (&session != session_) {
        Disarm();
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        Disarm();
        return;
    }
    // Something was edited behind the tool — an undo, a Delete, a button — and
    // the node in hand was placed against the tree as it stood, so it starts
    // over. A renumbering edit, or an undo that took the last joint away, ends
    // the chain as well: its index no longer names that joint.
    if (session.Revision() != revision_) {
        if (session.Numbering() != numbering_ || chain_ >= tree.size())
            chain_ = kNoNode;
        Restart(tree, session);
    }
    // Before it is placed, the node hangs wherever the form says now.
    if (draft_.step == 0 && draft_.node.parent != NextParent(tree))
        Restart(tree, session);
    if (!name_.empty())
        draft_.node.name = name_; // for the label, while it is drawn

    // Once placed it stays drawn wherever the pointer goes, at the size it
    // last had; before that it is drawn only where the pointer puts it.
    shown_ = draft_.step > 0;
    // Nothing to aim under a panel, nor with no pointer at all (a headless
    // capture).
    if (blocked || !ImGui::IsMousePosValid())
        return;
    const edit::CreateRay ray = RayAt(camera, renderToDoc, io.MousePos);
    aimed_ = edit::AimDraft(draft_, tree, ray, SnapStep(session, io));
    shown_ = shown_ || aimed_;

    // A right CLICK: a right drag is the orbit, and must not cost the node.
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] <= kSlop * kSlop && !hotkeys::Flew()) {
        if (draft_.step > 0) {
            Restart(tree, session); // the node in hand
        } else if (chain_ != kNoNode) {
            chain_ = kNoNode; // the chain
            Restart(tree, session);
        } else {
            Disarm(); // the tool
        }
        return;
    }

    const bool press = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    bool close = press;
    if (press) {
        pressAt_ = io.MousePos;
        // Only the press that places a shape drags. A later step's click that
        // wanders a few pixels must not close the next step as it lets go.
        pressed_ = draft_.step == 0 && edit::StepsOf(draft_).size() > 1;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        // Press, drag, release: the step that press opened closes where the
        // drag let go. A release that did not drag leaves it open for a click.
        const f32 dx = io.MousePos.x - pressAt_.x;
        const f32 dy = io.MousePos.y - pressAt_.y;
        if (!press && pressed_ && draft_.step > 0 && dx * dx + dy * dy > kSlop * kSlop)
            close = true;
        pressed_ = false;
    }
    // A placement needs the pointer on the plane; a size keeps what it last
    // measured, but a size of nothing waits for the pointer to move.
    if (!close || (draft_.step == 0 ? !aimed_ : !edit::StepSized(draft_)))
        return;
    if (edit::AdvanceDraft(draft_, ray))
        Finish(tree, session);
}

bool NodeCreateTool::Dragging() const {
    if (!pressed_ || draft_.step == 0 || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return false;
    const ImVec2 at = ImGui::GetIO().MousePos;
    const f32 dx = at.x - pressAt_.x;
    const f32 dy = at.y - pressAt_.y;
    return dx * dx + dy * dy > kSlop * kSlop;
}

void NodeCreateTool::Finish(wem::NodeTree& tree, edit::EditSession& session) {
    const bool stepped = edit::StepsOf(draft_).size() > 1;
    edit::NodeDraft draft = draft_;
    draft.node.name = name_.empty() ? edit::DefaultNodeName(tool_, tree, session.DrawnProfile()) : name_;
    const u32 made = edit::CommitCreated(session, std::move(draft), i18n::tr(edit::CreateToolNameKey(tool_)));
    if (made != kNoNode) {
        session.Selection().Set(made);
        seenPrimary_ = made; // the form's parent stays where it was
        name_.clear();       // and its name box takes the next default
        if (tool_ == edit::CreateTool::Bone)
            chain_ = made;
        // A shape sized in steps is done once it is made: the tool is put down
        // and the gizmo is on the new node, as Mesh Create leaves its shape. A
        // node placed in one click keeps the tool for the next, as 3ds Max
        // does -- a chain of bones most of all.
        if (stepped) {
            Disarm();
            return;
        }
    }
    Restart(tree, session);
}

const char* NodeCreateTool::StepKey() const {
    if (Dragging())
        return "edit.create.step.release";
    const std::span<const edit::CreateStep> steps = edit::StepsOf(draft_);
    const usize at = std::min<usize>(draft_.step, steps.size() - 1);
    switch (steps[at]) {
    case edit::CreateStep::Place:
        if (chain_ != kNoNode)
            return "edit.create.step.joint";
        if (steps.size() < 2)
            return "edit.create.step.place";
        // The first press is a click or the start of a drag: the words say
        // both, by what the step after it measures.
        switch (steps[1]) {
        case edit::CreateStep::Base:
            return "edit.create.step.corner";
        case edit::CreateStep::Plane:
            return "edit.create.step.corner.plane";
        case edit::CreateStep::Radius:
            return "edit.create.step.centre";
        case edit::CreateStep::Span:
            // A StarCraft II ribbon's span is its width.
            return tool_ == edit::CreateTool::Sc2Ribbon ? "edit.create.step.place.width"
                                                        : "edit.create.step.place.span";
        case edit::CreateStep::End:
            return "edit.create.step.start";
        default:
            return "edit.create.step.place";
        }
    case edit::CreateStep::Base:
        return "edit.create.step.base";
    case edit::CreateStep::Plane:
        return "edit.create.step.plane";
    case edit::CreateStep::Radius:
        return at + 1 < steps.size() ? "edit.create.step.radius" : "edit.create.step.radius.last";
    case edit::CreateStep::Height:
        return "edit.create.step.height";
    case edit::CreateStep::Span:
        return tool_ == edit::CreateTool::Sc2Ribbon ? "edit.create.step.width" : "edit.create.step.span";
    case edit::CreateStep::End:
        return "edit.create.step.end";
    }
    return "edit.create.step.place";
}

u32 NodeCreateTool::StepNumber() const {
    return std::min<u32>(draft_.step, StepCount() - 1) + 1;
}

u32 NodeCreateTool::StepCount() const {
    return static_cast<u32>(edit::StepsOf(draft_).size());
}

std::string NodeCreateTool::Readout() const {
    const std::span<const edit::CreateStep> steps = edit::StepsOf(draft_);
    if (!armed_ || draft_.step == 0 || draft_.step >= steps.size())
        return {};
    const wem::NodePayload& payload = draft_.node.payload;
    char line[160];
    const auto one = [&](const char* key, f32 value) {
        std::snprintf(line, sizeof(line), "%s %.2f", i18n::tr(key), value);
        return std::string(line);
    };
    const auto two = [&](const char* first, f32 a, const char* second, f32 b) {
        std::snprintf(line, sizeof(line), "%s %.2f  \xC2\xB7  %s %.2f", i18n::tr(first), a, i18n::tr(second), b);
        return std::string(line);
    };
    switch (steps[draft_.step]) {
    case edit::CreateStep::Base:
    case edit::CreateStep::Plane: {
        // The two sides in the plane it is drawn on, in the model's order: the
        // node stands between the corners. A PRE2 names them as its own form
        // does, length on X.
        const u32 n = steps[draft_.step] == edit::CreateStep::Plane ? 2u : draft_.plane.axis;
        const u32 u = n == 0 ? 1u : 0u;
        const u32 v = n == 2 ? 1u : 2u;
        const Vector3f half = draft_.anchor - draft_.corner;
        const f32 first = 2.0f * std::abs(half.data[u]);
        const f32 second = 2.0f * std::abs(half.data[v]);
        if (std::holds_alternative<wem::Wc3ParticleEmitter2Payload>(payload))
            return two("edit.panel.length", first, "edit.panel.width", second);
        return two("edit.panel.width", first, "edit.panel.length", second);
    }
    case edit::CreateStep::Radius:
        return one("edit.panel.radius", draft_.radius);
    case edit::CreateStep::Height:
        // A StarCraft II shape is centred on its node, so its height is twice
        // the rise; a collider's stands on its base, below it when negative.
        return one("edit.panel.height", edit::CentredOnNode(draft_) ? 2.0f * std::abs(draft_.rise) : draft_.rise);
    case edit::CreateStep::Span:
        if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&payload))
            return two("edit.field.height_above", ribbon->heightAbove, "edit.field.height_below",
                       ribbon->heightBelow);
        // A StarCraft II ribbon's Size, as its form names it: four times the
        // half width it is drawn at.
        if (const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&payload))
            return one("edit.field.size", ribbon->sizeAnimation.initValue.x);
        return {};
    case edit::CreateStep::End:
        return one("edit.panel.length", (draft_.end - draft_.anchor).length());
    case edit::CreateStep::Place:
        break;
    }
    return {};
}

void NodeCreateTool::DrawMarks(ImDrawList* dl, const tools::CameraProjection& camera,
                               const Matrix44f& docToRender) const {
    const std::span<const edit::CreateStep> steps = edit::StepsOf(draft_);
    // Only a shape sized in steps: a node placed in one click is its marker.
    if (!armed_ || !dl || steps.size() < 2 || draft_.step >= steps.size() || (draft_.step == 0 && !aimed_))
        return;
    const f32 dpi = ImGuiDpiScale();
    const auto screen = [&](const Vector3f& p, ImVec2* px) {
        return tools::WorldToScreen(camera, ::whiteout::transform_point(p, docToRender), px);
    };
    const auto dot = [&](const Vector3f& at) {
        ImVec2 centre;
        if (screen(at, &centre))
            dl->AddCircleFilled(centre, 3.0f * dpi, kMark);
    };
    switch (steps[draft_.step]) {
    case edit::CreateStep::Place: {
        // A ring lying in the construction plane, a few pixels across, so its
        // tilt says which plane the click lands on.
        dot(draft_.anchor);
        const u32 n = draft_.plane.axis;
        Vector3f u{0, 0, 0};
        Vector3f v{0, 0, 0};
        u.data[n == 0 ? 1 : 0] = 1.0f;
        v.data[n == 2 ? 1 : 2] = 1.0f;
        ImVec2 centre;
        ImVec2 alongU;
        ImVec2 alongV;
        const Vector3f eye = ::whiteout::transform_point(camera.eye, Matrix44f::inverse(docToRender));
        const f32 probe = std::max((draft_.anchor - eye).length() * 0.01f, 1e-4f);
        if (!screen(draft_.anchor, &centre) || !screen(draft_.anchor + u * probe, &alongU) ||
            !screen(draft_.anchor + v * probe, &alongV))
            return;
        const f32 perUnit = std::max(std::hypot(alongU.x - centre.x, alongU.y - centre.y),
                                     std::hypot(alongV.x - centre.x, alongV.y - centre.y)) /
                            probe;
        if (!(perUnit > 1e-6f))
            return;
        const f32 reach = 9.0f * dpi / perUnit;
        constexpr i32 kRound = 32;
        ImVec2 loop[kRound];
        for (i32 i = 0; i < kRound; ++i) {
            const f32 a = 6.28318530718f * static_cast<f32>(i) / static_cast<f32>(kRound);
            if (!screen(draft_.anchor + (u * std::cos(a) + v * std::sin(a)) * reach, &loop[i]))
                return;
        }
        dl->AddPolyline(loop, kRound, kMark, ImDrawFlags_Closed, 1.5f * dpi);
        return;
    }
    case edit::CreateStep::Base:
    case edit::CreateStep::Plane:
        // The corner it was placed at, and the one across from it under the
        // pointer: the node stands between them.
        dot(draft_.corner);
        dot(draft_.anchor * 2.0f - draft_.corner);
        return;
    case edit::CreateStep::Radius: {
        ImVec2 from;
        ImVec2 to;
        if (screen(draft_.anchor, &from) && screen(draft_.anchor + draft_.reach * draft_.radius, &to))
            dl->AddLine(from, to, kMark, 1.5f * dpi);
        dot(draft_.anchor);
        return;
    }
    case edit::CreateStep::End: {
        // The end point is made with the ribbon, so the node cannot draw its
        // curve yet: Create does, as it will be, both velocities with it.
        std::vector<ImVec2> px;
        for (const std::vector<Vector3f>& line : edit::SplineDraftLines(draft_)) {
            px.resize(line.size());
            bool seen = line.size() > 1;
            for (usize i = 0; seen && i < line.size(); ++i)
                seen = screen(line[i], &px[i]);
            if (seen)
                dl->AddPolyline(px.data(), static_cast<i32>(px.size()), kMark, ImDrawFlags_None, 1.5f * dpi);
        }
        dot(draft_.anchor);
        dot(draft_.end);
        return;
    }
    default:
        return; // the shape itself shows the rest
    }
}

const char* NodeCreateTool::RightClickKey() const {
    if (draft_.step > 0)
        return "edit.create.right.cancel";
    return chain_ != kNoNode ? "edit.create.right.chain" : "edit.create.right.exit";
}

} // namespace whiteout::flakes

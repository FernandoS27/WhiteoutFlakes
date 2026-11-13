#include "ui/node_create_tool.h"
#include "ui/hotkeys.h"

#include "edit/create_commit.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "localization.h"
#include "edit/transform_options.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr u32 kNoNode = wem::kInvalidNode;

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

void NodeCreateTool::Restart(const wem::NodeTree& tree, const edit::EditSession& session) {
    draft_ = edit::BeginDraft(tool_, tree, NextParent(tree), name_, session.DrawnProfile());
    edit::SeedSc2Shape(draft_, sc2Shape_);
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
    constexpr f32 kSlop = ui::kMarqueeThreshold;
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
        pressed_ = true;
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
    // measured.
    if (!close || (draft_.step == 0 && !aimed_))
        return;
    if (edit::AdvanceDraft(draft_, ray))
        Finish(tree, session);
}

void NodeCreateTool::Finish(wem::NodeTree& tree, edit::EditSession& session) {
    edit::NodeDraft draft = draft_;
    draft.node.name = name_.empty() ? edit::DefaultNodeName(tool_, tree, session.DrawnProfile()) : name_;
    const u32 made = edit::CommitCreated(session, std::move(draft), i18n::tr(edit::CreateToolNameKey(tool_)));
    if (made != kNoNode) {
        session.Selection().Set(made);
        seenPrimary_ = made; // the form's parent stays where it was
        name_.clear();       // and its name box takes the next default
        if (tool_ == edit::CreateTool::Bone)
            chain_ = made;
    }
    Restart(tree, session);
}

const char* NodeCreateTool::StepKey() const {
    const std::span<const edit::CreateStep> steps = edit::StepsOf(draft_);
    switch (steps[std::min<usize>(draft_.step, steps.size() - 1)]) {
    case edit::CreateStep::Place:
        if (chain_ != kNoNode)
            return "edit.create.step.joint";
        // A box and an emission plane are drawn corner to corner.
        return steps.size() > 1 && (steps[1] == edit::CreateStep::Base || steps[1] == edit::CreateStep::Plane)
                   ? "edit.create.step.corner"
                   : "edit.create.step.place";
    case edit::CreateStep::Base:
        return "edit.create.step.base";
    case edit::CreateStep::Plane:
        return "edit.create.step.plane";
    case edit::CreateStep::Radius:
        return "edit.create.step.radius";
    case edit::CreateStep::Height:
        return "edit.create.step.height";
    case edit::CreateStep::Span:
        return "edit.create.step.span";
    case edit::CreateStep::End:
        return "edit.create.step.end";
    }
    return "edit.create.step.place";
}

const char* NodeCreateTool::RightClickKey() const {
    if (draft_.step > 0)
        return "edit.create.right.cancel";
    return chain_ != kNoNode ? "edit.create.right.chain" : "edit.create.right.exit";
}

} // namespace whiteout::flakes

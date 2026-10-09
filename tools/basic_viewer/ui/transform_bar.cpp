#include "ui/transform_bar.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/node_shapes.h"
#include "edit/transform_options.h"
#include "localization.h"
#include "ui/element_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kDegToRad = 3.14159265358979323846f / 180.0f;
constexpr f32 kRadToDeg = 180.0f / 3.14159265358979323846f;

/// The gizmo's own axis colours, so a field reads as the handle it types for.
constexpr ImU32 kAxisColour[3] = {IM_COL32(226, 92, 92, 255), IM_COL32(112, 204, 116, 255),
                                  IM_COL32(104, 150, 236, 255)};

const char* T(const char* key) {
    return i18n::tr(key);
}

Vector3f Along(u32 axis, f32 amount) {
    return Vector3f{axis == 0 ? amount : 0.0f, axis == 1 ? amount : 0.0f, axis == 2 ? amount : 0.0f};
}

Vector3f EulerDegrees(const Quaternion& q) {
    return edit::EulerOf(q) * kRadToDeg;
}

/// The selected cameras whose TARGET Move moves, by the part they are picked
/// by (`edit::CameraPart`), and whether in place of the camera itself.
struct AimedCameras {
    std::vector<u32> nodes;
    bool alone = false;
};

AimedCameras AimedOf(const edit::EditSession& session) {
    AimedCameras aimed;
    const edit::CameraPart part = session.View().cameraPart;
    if (part == edit::CameraPart::Body || session.Gizmo().tool != edit::TransformTool::Move ||
        !edit::CameraConventionOf(session.DrawnProfile()).aimsAtTarget)
        return aimed;
    const wem::NodeTree& tree = *session.Nodes();
    for (const u32 node : session.Selection().Nodes())
        if (tree.nodes[node].kind == wem::NodeKind::Camera &&
            std::holds_alternative<wem::CameraPayload>(tree.nodes[node].payload))
            aimed.nodes.push_back(node);
    aimed.alone = part == edit::CameraPart::Target;
    return aimed;
}

} // namespace

void TransformBar::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const bool nodes = state.workspace == Workspace::Nodes;
    if (state.mode != ViewerMode::Edit || !session || (!nodes && state.workspace != Workspace::Mesh) ||
        (nodes && !session->Nodes())) {
        typing_ = false;
        return;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 height = ui::ChromeBottom(app);
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##transformbar", nullptr, kFlags)) {
        const edit::TransformTool tool = session->Gizmo().tool;
        f32 current[3] = {0.0f, 0.0f, 0.0f};
        const char* why = nullptr;
        const bool any = nodes ? ReadNodes(*session, current, &why) : ReadMesh(*session, current);
        if (!typing_)
            std::copy(current, current + 3, shown_);

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T(tool == edit::TransformTool::Rotate  ? "edit.rotate"
                                 : tool == edit::TransformTool::Scale ? "edit.scale"
                                                                      : "edit.move"));
        // Nodes' rotation is absolute; Mesh's rotation and scale are offsets.
        const char* tip = tool == edit::TransformTool::Move ? "transform_bar.move.tip"
                          : nodes                           ? "transform_bar.rotate.tip"
                          : tool == edit::TransformTool::Rotate ? "transform_bar.rotate_offset.tip"
                                                                : "transform_bar.scale_offset.tip";
        const char* format = tool == edit::TransformTool::Move     ? "%.3f"
                             : tool == edit::TransformTool::Rotate ? "%.2f\xC2\xB0"
                                                                   : "%.1f%%";
        bool typing = false;
        ImGui::BeginDisabled(!any);
        for (u32 axis = 0; axis < 3; ++axis) {
            ImGui::PushID(static_cast<int>(axis));
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, kAxisColour[axis]);
            ImGui::TextUnformatted(axis == 0 ? "X" : axis == 1 ? "Y" : "Z");
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            ImGui::InputFloat("##value", &shown_[axis], 0.0f, 0.0f, format);
            typing = typing || ImGui::IsItemActive();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(any ? tip : why ? why : "transform_bar.none"));
            // Enter, Tab or a click away; Escape puts the old value back, which
            // is no change.
            if (any && ImGui::IsItemDeactivatedAfterEdit() && std::isfinite(shown_[axis]) &&
                std::abs(shown_[axis] - current[axis]) > 1e-6f) {
                if (nodes)
                    WriteNodes(*session, axis, current[axis], shown_[axis]);
                else
                    WriteMesh(*session, axis, current[axis], shown_[axis]);
            }
            ImGui::PopID();
        }
        ImGui::EndDisabled();
        typing_ = typing;
    }
    ImGui::End();
}

// ---- Nodes --------------------------------------------------------------------

bool TransformBar::ReadNodes(const edit::EditSession& session, f32 out[3], const char** why) const {
    const wem::NodeTree& tree = *session.Nodes();
    const std::vector<u32>& selected = session.Selection().Nodes();
    const edit::TransformTool tool = session.Gizmo().tool;
    if (selected.empty() || tool == edit::TransformTool::Scale)
        return false;
    // The gizmo's refusal (§9.3): a rest rotation has nowhere to go on a
    // `PivotRelative` leaf.
    const u32 primary = session.Selection().Primary();
    if (tool == edit::TransformTool::Rotate && tree.rig == wem::RigConvention::PivotRelative &&
        primary < tree.size() && tree.children(primary).empty()) {
        *why = "edit.node.no_rest_rotation";
        return false;
    }
    // A camera picked by its target alone reads as that point.
    const AimedCameras aimed = AimedOf(session);
    Vector3f sum{0, 0, 0};
    for (const u32 node : selected) {
        const wem::Transform world = tree.worldBind(node);
        const bool target = aimed.alone && std::find(aimed.nodes.begin(), aimed.nodes.end(), node) != aimed.nodes.end();
        sum = sum + (tool == edit::TransformTool::Rotate ? EulerDegrees(world.rotation)
                     : target                            ? std::get<wem::CameraPayload>(tree.nodes[node].payload).target
                                                         : world.translation);
    }
    const Vector3f mean = sum * (1.0f / static_cast<f32>(selected.size()));
    out[0] = mean.x;
    out[1] = mean.y;
    out[2] = mean.z;
    return true;
}

void TransformBar::WriteNodes(edit::EditSession& session, u32 axis, f32 from, f32 to) {
    wem::NodeTree& tree = *session.Nodes();
    const bool rotating = session.Gizmo().tool == edit::TransformTool::Rotate;
    // Each root by the difference, which is the typed value outright for one
    // node; a selected node under another rides its ancestor. A camera picked
    // by its target moves that, in its place or with it, as a drag does.
    const AimedCameras aimed = AimedOf(session);
    std::vector<u32> roots = edit::DragRoots(tree, session.Selection().Nodes());
    if (aimed.alone)
        std::erase_if(roots, [&](u32 node) {
            return std::find(aimed.nodes.begin(), aimed.nodes.end(), node) != aimed.nodes.end();
        });
    std::vector<u32> touched = edit::NodesTouchedBy(tree, roots);
    touched.insert(touched.end(), aimed.nodes.begin(), aimed.nodes.end());
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    std::vector<edit::NodeRestState> before = edit::CaptureNodeRests(tree, touched);
    std::vector<wem::Transform> locals;
    locals.reserve(roots.size());
    for (const u32 node : roots) {
        wem::Transform world = tree.worldBind(node);
        if (rotating) {
            const Vector3f degrees = EulerDegrees(world.rotation) + Along(axis, to - from);
            world.rotation = edit::QuatOfEuler(degrees * kDegToRad);
        } else {
            world.translation = world.translation + Along(axis, to - from);
        }
        const Matrix44f parentInv = Matrix44f::inverse(wem::ToMatrix(edit::EffectiveParentBind(tree, node)));
        locals.push_back(wem::FromMatrix(wem::ToMatrix(world) * parentInv));
    }
    edit::SetNodeLocals(tree, roots, locals);
    for (const u32 node : aimed.nodes) {
        Vector3f& target = std::get<wem::CameraPayload>(tree.nodes[node].payload).target;
        target = target + Along(axis, to - from);
    }
    session.MarkWritten();
    session.Commit(edit::MakeRestEdit(std::move(before), tree));
}

// ---- Mesh ---------------------------------------------------------------------

bool TransformBar::ReadMesh(const edit::EditSession& session, f32 out[3]) const {
    if (!elements_.TypeInReady())
        return false;
    const Vector3f centre = elements_.TypeInCentre();
    switch (session.Gizmo().tool) {
    case edit::TransformTool::Move:
        out[0] = centre.x;
        out[1] = centre.y;
        out[2] = centre.z;
        break;
    case edit::TransformTool::Rotate:
        std::fill(out, out + 3, 0.0f);
        break;
    case edit::TransformTool::Scale:
        std::fill(out, out + 3, 100.0f);
        break;
    }
    return true;
}

void TransformBar::WriteMesh(const edit::EditSession& session, u32 axis, f32 from, f32 to) {
    const Vector3f centre = elements_.TypeInCentre();
    const Matrix44f toCentre = Matrix44f::translation(centre * -1.0f);
    const Matrix44f back = Matrix44f::translation(centre);
    switch (session.Gizmo().tool) {
    case edit::TransformTool::Move:
        elements_.TypeIn(Matrix44f::translation(Along(axis, to - from)));
        break;
    case edit::TransformTool::Rotate: {
        wem::Transform turn;
        turn.rotation = edit::QuatOfEuler(Along(axis, to * kDegToRad));
        elements_.TypeIn(toCentre * wem::ToMatrix(turn) * back);
        break;
    }
    case edit::TransformTool::Scale: {
        // A negative factor would turn the faces inside out.
        const Vector3f factors = Vector3f{1.0f, 1.0f, 1.0f} + Along(axis, std::max(to, 0.0f) / 100.0f - 1.0f);
        elements_.TypeIn(toCentre * Matrix44f::scaling(factors) * back);
        break;
    }
    }
}

} // namespace whiteout::flakes

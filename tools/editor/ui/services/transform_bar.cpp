#include "ui/services/transform_bar.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pose.h"
#include "edit/node_edits.h"
#include "edit/node_shapes.h"
#include "edit/transform_options.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/services/element_overlay.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kDegToRad = 3.14159265358979323846f / 180.0f;
constexpr f32 kRadToDeg = 180.0f / 3.14159265358979323846f;

using form_kit::T;

Vector3f Along(u32 axis, f32 amount) {
    return Vector3f{axis == 0 ? amount : 0.0f, axis == 1 ? amount : 0.0f, axis == 2 ? amount : 0.0f};
}

Vector3f EulerDegrees(const Quaternion& q) {
    return edit::EulerOf(q) * kRadToDeg;
}

/// What a node is turned to: on a pivot rig its bind frame's turn, which
/// holds every rest turn there (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4); on an
/// explicit bind its rest's.
Quaternion TurnOf(const wem::NodeTree& tree, u32 node) {
    return wem::FromMatrix(tree.bindFrame(node)).rotation;
}

/// What the bar turns: the selection with a node under another selected one
/// dropped, or every node alone under Rigging.
std::vector<u32> TurnRoots(const edit::EditSession& session) {
    const wem::NodeTree& tree = *session.Nodes();
    return session.Gizmo().rigging ? session.Selection().Nodes() : edit::DragRoots(tree, session.Selection().Nodes());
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
        const char* note = nullptr;
        const bool any = nodes ? ReadNodes(*session, current, &why, &note) : ReadMesh(*session, current);
        if (!typing_)
            std::copy(current, current + 3, shown_);

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T(tool == edit::TransformTool::Rotate  ? "edit.rotate"
                                 : tool == edit::TransformTool::Scale ? "edit.scale"
                                                                      : "edit.move"));
        // Nodes' rotation and scale are absolute; Mesh's are offsets.
        const char* tip = tool == edit::TransformTool::Move     ? "transform_bar.move.tip"
                          : nodes && tool == edit::TransformTool::Scale ? "transform_bar.scale.tip"
                          : nodes                               ? "transform_bar.rotate.tip"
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
            // The gizmo's own axis colour, so a field reads as the handle it types for.
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ui::Ink(ui::Colors().axis[axis])));
            ImGui::TextUnformatted(axis == 0 ? "X" : axis == 1 ? "Y" : "Z");
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            ImGui::InputFloat("##value", &shown_[axis], 0.0f, 0.0f, format);
            typing = typing || ImGui::IsItemActive();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (any && note)
                    ImGui::SetTooltip("%s\n\n%s", T(tip), T(note));
                else
                    ImGui::SetTooltip("%s", T(any ? tip : why ? why : "transform_bar.none"));
            }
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
        if (!nodes)
            BuildPose(*session);
    }
    ImGui::End();
}

void TransformBar::BuildPose(edit::EditSession& session) {
    // Where the meshes are edited (mesh_pose.h): Rest, or an animation at a
    // time, which the view then stands in and every edit is mapped back from.
    // Asked for with a mesh in hand; once a pose is up it can always be left.
    edit::MeshPose& pose = session.State<edit::MeshPose>();
    const wem::Document& document = session.Document();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, session.ModelIndex());
    const bool named = edit::PoseShown(session, pose);
    const bool open = (!session.MeshPicks().Empty() || named) &&
                      (!clips.animations.empty() || !clips.globalLoops.empty());
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("|");
    ImGui::SameLine();
    ImGui::BeginDisabled(!open);
    ImGui::TextUnformatted(T("transform_bar.pose"));
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 1.6f);
    if (ImGui::BeginCombo("##transformbar.pose", named ? document.clips[pose.clip].name.c_str() : T("skin.pose.rest"))) {
        if (ImGui::Selectable(T("skin.pose.rest"), !named))
            pose.rest = true;
        const auto row = [&](u32 clip) {
            if (clip >= document.clips.size())
                return;
            ImGui::PushID(static_cast<int>(clip));
            if (ImGui::Selectable(document.clips[clip].name.c_str(), named && clip == pose.clip)) {
                pose.rest = false;
                if (clip != pose.clip)
                    pose.ms = 0;
                pose.clip = clip;
            }
            ImGui::PopID();
        };
        for (const u32 clip : clips.animations)
            row(clip);
        for (const u32 clip : clips.globalLoops)
            row(clip);
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(open ? "transform_bar.pose.tip" : "transform_bar.pose.none"));
    if (named) {
        // The scrub, in seconds, as the Skin strip's and the timeline's read.
        const u32 duration = edit::ClipMs(document.clips[pose.clip]);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 5.0f,
                                         std::min(ImGui::GetFontSize() * 16.0f, ImGui::GetContentRegionAvail().x)));
        i32 ms = static_cast<i32>(std::min(pose.ms, duration));
        char label[32];
        std::snprintf(label, sizeof(label), "%.3f s", static_cast<double>(ms) / 1000.0);
        if (ImGui::SliderInt("##transformbar.pose.ms", &ms, 0, static_cast<i32>(duration), label))
            pose.ms = static_cast<u32>(std::max(ms, 0));
    }
    ImGui::EndDisabled();
}

// ---- Nodes --------------------------------------------------------------------

bool TransformBar::ReadNodes(const edit::EditSession& session, f32 out[3], const char** why,
                             const char** note) const {
    const wem::NodeTree& tree = *session.Nodes();
    const std::vector<u32>& selected = session.Selection().Nodes();
    const edit::TransformTool tool = session.Gizmo().tool;
    if (selected.empty())
        return false;
    // The rests' own scale, in percent, where the profile keeps one.
    if (tool == edit::TransformTool::Scale) {
        if (!edit::ScalesRests(session.Profile(), tree))
            return false;
        const std::vector<u32> roots = edit::DragRoots(tree, selected);
        Vector3f sum{0, 0, 0};
        for (const u32 node : roots)
            sum = sum + tree.nodes[node].local.scale;
        const Vector3f mean = sum * (100.0f / static_cast<f32>(std::max<usize>(roots.size(), 1)));
        out[0] = mean.x;
        out[1] = mean.y;
        out[2] = mean.z;
        return true;
    }
    // The gizmo's rule (the user's Q4): a turn of a node's own frame answers
    // to the profile, and what it means is said beside the tip.
    if (tool == edit::TransformTool::Rotate && tree.rig == wem::RigConvention::PivotRelative) {
        const edit::TurnMode mode = session.Gizmo().rigging ? edit::TurnMode::Orient : edit::TurnMode::Rotate;
        for (const u32 node : TurnRoots(session)) {
            if (!edit::TurnsOwnFrame(tree, node, mode))
                continue;
            const edit::OrientVerdict verdict = edit::OrientRefusal(session.Document(), session.Profile(), tree, node);
            if (verdict.refused) {
                *why = verdict.refused;
                return false;
            }
            for (const char* said : {verdict.note, verdict.aim})
                if (said && !*note)
                    *note = said;
        }
    }
    // A camera picked by its target alone reads as that point.
    const AimedCameras aimed = AimedOf(session);
    Vector3f sum{0, 0, 0};
    for (const u32 node : selected) {
        const wem::Transform world = tree.worldBind(node);
        const bool target = aimed.alone && std::find(aimed.nodes.begin(), aimed.nodes.end(), node) != aimed.nodes.end();
        sum = sum + (tool == edit::TransformTool::Rotate ? EulerDegrees(TurnOf(tree, node))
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
    if (session.Gizmo().tool == edit::TransformTool::Scale) {
        // Each root's by the ratio, which is the typed value outright for one
        // node. None of nothing: a rest scaled to zero loses its turn.
        if (std::abs(from) < 1e-6f || std::abs(to) < 1e-3f)
            return;
        const std::vector<u32> roots = edit::DragRoots(tree, session.Selection().Nodes());
        std::vector<edit::NodeRestState> before = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, roots));
        std::vector<wem::Transform> locals;
        locals.reserve(roots.size());
        for (const u32 node : roots) {
            wem::Transform local = tree.nodes[node].local;
            const f32 by = to / from;
            const bool even = tree.nodes[node].uniformScaleOnly;
            local.scale = Vector3f{local.scale.x * (even || axis == 0 ? by : 1.0f),
                                   local.scale.y * (even || axis == 1 ? by : 1.0f),
                                   local.scale.z * (even || axis == 2 ? by : 1.0f)};
            locals.push_back(local);
        }
        edit::SetNodeLocals(tree, roots, locals);
        session.MarkWritten();
        session.Commit(edit::MakeRestEdit(std::move(before), tree));
        return;
    }
    const bool rotating = session.Gizmo().tool == edit::TransformTool::Rotate;
    if (rotating && tree.rig == wem::RigConvention::PivotRelative) {
        // Each root's frame to the angles typed, about its own pivot: an
        // Orient under Rigging, else its subtree turns with it.
        const edit::TurnMode mode = session.Gizmo().rigging ? edit::TurnMode::Orient : edit::TurnMode::Rotate;
        const std::vector<u32> roots = TurnRoots(session);
        std::vector<edit::NodeRestState> before = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, roots));
        for (const u32 node : roots) {
            const Quaternion was = TurnOf(tree, node);
            const Quaternion now = edit::QuatOfEuler((EulerDegrees(was) + Along(axis, to - from)) * kDegToRad);
            wem::Transform turn;
            turn.rotation = now * was.inverse();
            const Vector3f at = tree.nodes[node].pivot;
            const Matrix44f delta =
                Matrix44f::translation(at * -1.0f) * wem::ToMatrix(turn) * Matrix44f::translation(at);
            edit::TurnRests(tree, {node}, delta, mode);
        }
        session.MarkWritten();
        session.Commit(edit::MakeRestEdit(std::move(before), tree));
        return;
    }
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

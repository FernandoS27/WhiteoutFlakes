#include "app/orbit_camera_input.h"
#include "documents/playback_controller.h"
#include "imgui_ribbon.h"
#include "number_fields.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/scene_rescale/scene_rescale_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pick.h"
#include "edit/scene_edits.h"
#include "localization.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

/// The model's rest size along X, Y and Z: its meshes' positions, or where its
/// nodes stand when it has no mesh.
Vector3f RestSize(const wem::Model& model) {
    Vector3f lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f hi = lo * -1.0f;
    const auto grow = [&](const Vector3f& p) {
        lo = Vector3f{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = Vector3f{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Extent box = edit::MeshRestBox(model, m);
        if (box.minimum.x <= box.maximum.x) {
            grow(box.minimum);
            grow(box.maximum);
        }
    }
    if (!(lo.x <= hi.x))
        for (u32 n = 0; n < model.nodes.size(); ++n)
            grow(edit::GroupOrigin(model.nodes, n));
    return lo.x <= hi.x ? hi - lo : Vector3f{0, 0, 0};
}

} // namespace

SceneRescaleEditor::SceneRescaleEditor(UiContext& ctx) : ctx_(ctx) {}

void SceneRescaleEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const Vector3f size = RestSize(model);
    ImGui::SeparatorText(T("rescale.size"));
    char line[160];
    i18n::Format(line, sizeof(line), "rescale.size.now", static_cast<double>(size.x),
                 static_cast<double>(size.y), static_cast<double>(size.z));
    ImGui::TextUnformatted(line);

    ImGui::SeparatorText(T("rescale.factor"));
    bool touched = false;
    // The factor as the fields show it: the one being typed, else the model's.
    const auto shown = [&] {
        if (typingFactor_)
            return typedFactor_;
        if (typingHeight_ && size.z > 0.0f)
            return typedHeight_ / size.z;
        return ws.rescaleFactor;
    };
    const auto valid = [](f32 v) { return std::isfinite(v) && v > 0.0f; };
    f32 factor = shown();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    const bool typedFactor = ui::InputFloat(T("rescale.factor.value"), &factor, 0.0f, 0.0f, "%.4g");
    if (ImGui::IsItemActivated())
        typedFactor_ = ws.rescaleFactor;
    if (typedFactor && valid(factor))
        typedFactor_ = factor;
    typingFactor_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && valid(typedFactor_)) {
        ws.rescaleFactor = typedFactor_;
        touched = true;
    }
    Tip("rescale.factor.tip");
    if (size.z > 0.0f) {
        f32 height = size.z * shown();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        const bool typedHeight = ui::InputFloat(T("rescale.height"), &height, 0.0f, 0.0f, "%.4g");
        if (ImGui::IsItemActivated())
            typedHeight_ = size.z * ws.rescaleFactor;
        if (typedHeight && valid(height))
            typedHeight_ = height;
        typingHeight_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() && valid(typedHeight_)) {
            ws.rescaleFactor = typedHeight_ / size.z;
            touched = true;
        }
        Tip("rescale.height.tip");
    }
    // Steps of the factor, as one presses them again and again, on as many
    // rows as the panel's width needs.
    const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const auto stepButton = [&](const char* label, bool first) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const f32 width = ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f;
        if (!first && ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
            ImGui::SameLine();
        return ImGui::Button(label);
    };
    bool first = true;
    for (const f32 step : {0.1f, 0.5f, 2.0f, 10.0f}) {
        char label[16];
        std::snprintf(label, sizeof(label), "x%g", static_cast<double>(step));
        if (stepButton(label, first)) {
            ws.rescaleFactor *= step;
            touched = true;
        }
        if (ImGui::IsItemHovered()) {
            std::snprintf(line, sizeof(line), T("rescale.factor.step.tip"), static_cast<double>(step));
            ui::Tooltip(line);
        }
        first = false;
    }
    if (ui::FlowButton("rescale.factor.reset", ui::Icon::Undo)) {
        ws.rescaleFactor = 1.0f;
        touched = true;
    }
    Tip("rescale.factor.reset.tip");
    const f32 after = shown();
    i18n::Format(line, sizeof(line), "rescale.size.after", static_cast<double>(size.x * after),
                 static_cast<double>(size.y * after), static_cast<double>(size.z * after));
    ImGui::TextDisabled("%s", line);

    touched |= ImGui::Checkbox(T("rescale.preview"), &ws.rescalePreview);
    Tip("rescale.preview.tip");
    if (touched)
        app.Edit().TouchWorkshop();

    foot.message = &ws.rescaleStatus;
    foot.main = {"rescale.apply", ui::Icon::Scale, "rescale.apply.tip",
                 ws.rescaleFactor > 0.0f && ws.rescaleFactor != 1.0f ? nullptr : "rescale.factor.set", false,
                 [&app, &ws] {
                     if (!app.Edit().RescaleScene(ws.rescaleFactor))
                         return;
                     // Ten times the size, the model is out of the view, or
                     // the view inside it.
                     app.Edit().SyncIfStale();
                     renderer::Camera& camera = app.Service().Scene().Camera();
                     const renderer::Camera before = camera;
                     app.Playback().FrameFocusActor();
                     app.CameraInput().GlideFrom(camera, before);
                 }};
}

} // namespace whiteout::flakes

#include "ui/scene_rescale_editor.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pick.h"
#include "localization.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

/// The model's rest size along X, Y and Z: its meshes' positions, or its
/// pivots when it has no mesh.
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
        for (const wem::Node& node : model.nodes.nodes)
            grow(node.pivot);
    return lo.x <= hi.x ? hi - lo : Vector3f{0, 0, 0};
}

} // namespace

SceneRescaleEditor::SceneRescaleEditor(UiContext& ctx) : ctx_(ctx) {}

void SceneRescaleEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    Note("rescale.intro");

    const Vector3f size = RestSize(model);
    ImGui::SeparatorText(T("rescale.size"));
    char line[160];
    std::snprintf(line, sizeof(line), T("rescale.size.now"), static_cast<double>(size.x),
                  static_cast<double>(size.y), static_cast<double>(size.z));
    ImGui::TextUnformatted(line);

    ImGui::SeparatorText(T("rescale.factor"));
    bool touched = false;
    f32 factor = ws.rescaleFactor;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    if (ImGui::InputFloat(T("rescale.factor.value"), &factor, 0.0f, 0.0f, "%.4g") && std::isfinite(factor) &&
        factor > 0.0f)
        ws.rescaleFactor = factor;
    touched |= ImGui::IsItemDeactivatedAfterEdit();
    Tip("rescale.factor.tip");
    // Steps of the factor, as one presses them again and again.
    for (const f32 step : {0.1f, 0.5f, 2.0f, 10.0f}) {
        ImGui::SameLine();
        char label[16];
        std::snprintf(label, sizeof(label), "x%g", static_cast<double>(step));
        if (ImGui::SmallButton(label)) {
            ws.rescaleFactor *= step;
            touched = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(T("rescale.factor.reset"))) {
        ws.rescaleFactor = 1.0f;
        touched = true;
    }
    if (size.z > 0.0f) {
        f32 height = size.z * ws.rescaleFactor;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        if (ImGui::InputFloat(T("rescale.height"), &height, 0.0f, 0.0f, "%.2f") && std::isfinite(height) &&
            height > 0.0f)
            ws.rescaleFactor = height / size.z;
        touched |= ImGui::IsItemDeactivatedAfterEdit();
        Tip("rescale.height.tip");
    }
    std::snprintf(line, sizeof(line), T("rescale.size.after"), static_cast<double>(size.x * ws.rescaleFactor),
                  static_cast<double>(size.y * ws.rescaleFactor), static_cast<double>(size.z * ws.rescaleFactor));
    ImGui::TextDisabled("%s", line);

    touched |= ImGui::Checkbox(T("rescale.preview"), &ws.rescalePreview);
    Tip("rescale.preview.tip");
    if (touched)
        app.Edit().TouchWorkshop();

    const bool ready = ws.rescaleFactor > 0.0f && ws.rescaleFactor != 1.0f;
    ImGui::BeginDisabled(!ready);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    if (ImGui::Button(T("rescale.apply"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
        app.Edit().RescaleScene(ws.rescaleFactor);
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    Tip("rescale.apply.tip");
    if (!ws.rescaleStatus.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", ws.rescaleStatus.c_str());
        ImGui::PopStyleColor();
    }
}

} // namespace whiteout::flakes

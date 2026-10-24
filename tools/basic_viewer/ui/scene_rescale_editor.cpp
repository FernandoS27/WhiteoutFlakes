#include "ui/scene_rescale_editor.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pick.h"
#include "edit/scene_edits.h"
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

void SceneRescaleEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // A StarCraft II model has no PopcornFX emitter; it has records that rescale.
    Note(wem::IsStarCraft(session.DrawnProfile()) ? "rescale.intro.sc2" : "rescale.intro");

    const Vector3f size = RestSize(model);
    ImGui::SeparatorText(T("rescale.size"));
    char line[160];
    std::snprintf(line, sizeof(line), T("rescale.size.now"), static_cast<double>(size.x),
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
    const bool typedFactor = ImGui::InputFloat(T("rescale.factor.value"), &factor, 0.0f, 0.0f, "%.4g");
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
        const bool typedHeight = ImGui::InputFloat(T("rescale.height"), &height, 0.0f, 0.0f, "%.4g");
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
        return ImGui::SmallButton(label);
    };
    bool first = true;
    for (const f32 step : {0.1f, 0.5f, 2.0f, 10.0f}) {
        char label[16];
        std::snprintf(label, sizeof(label), "x%g", static_cast<double>(step));
        if (stepButton(label, first)) {
            ws.rescaleFactor *= step;
            touched = true;
        }
        first = false;
    }
    if (stepButton(T("rescale.factor.reset"), false)) {
        ws.rescaleFactor = 1.0f;
        touched = true;
    }
    const f32 after = shown();
    std::snprintf(line, sizeof(line), T("rescale.size.after"), static_cast<double>(size.x * after),
                  static_cast<double>(size.y * after), static_cast<double>(size.z * after));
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

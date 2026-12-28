#include "ui/setting_rows.h"

#include "color_pack.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>

namespace whiteout::flakes::ui {

bool SettingCheckbox(renderer::RenderSettings& settings, const settings::BoolSetting& setting) {
    bool on = (settings.*setting.get)();
    const bool changed = ImGui::Checkbox(i18n::tr(setting.labelKey), &on);
    if (changed)
        (settings.*setting.set)(on);
    if (setting.tipKey && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr(setting.tipKey));
    return changed;
}

bool SettingSlider(renderer::RenderSettings& settings, const settings::FloatSetting& setting) {
    return SettingSlider(settings, setting, setting.min);
}

bool SettingSlider(renderer::RenderSettings& settings, const settings::FloatSetting& setting, f32 unset) {
    f32 value = (settings.*setting.get)();
    if (value < setting.min)
        value = unset;
    if (setting.fieldWidth)
        ImGui::SetNextItemWidth(kSettingsFieldWidth);
    if (!ui::SliderFloat(i18n::tr(setting.labelKey), &value, setting.min, setting.max, setting.format,
                         ImGuiSliderFlags_AlwaysClamp))
        return false;
    (settings.*setting.set)(value);
    return true;
}

bool BackgroundRow(renderer::RenderSettings& settings, bool swatchAlone) {
    tools::Rgb8 background = tools::UnpackBgr(settings.BackgroundColorRaw());
    const bool changed = ColorEditRgb8(i18n::tr("settings.general.background"), background,
                                       swatchAlone ? ImGuiColorEditFlags_NoInputs : ImGuiColorEditFlags_None);
    if (swatchAlone) {
        // The colour is often close to the menu's own, where the swatch is lost.
        const ImVec2 at = ImGui::GetItemRectMin();
        const f32 side = ImGui::GetFrameHeight();
        ImGui::GetWindowDrawList()->AddRect(at, ImVec2(at.x + side, at.y + side),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled), ImGui::GetStyle().FrameRounding);
    }
    if (!changed)
        return false;
    settings.SetBackgroundColor(background.r, background.g, background.b);
    return true;
}

bool ConversionOptimizeRows(ConversionOptimize& optimize) {
    bool changed = false;
    const auto row = [&changed](const char* label, const char* tip, bool& value) {
        changed |= ImGui::Checkbox(i18n::tr(label), &value);
        ImGui::SetItemTooltip("%s", i18n::tr(tip));
    };
    // Its own scope: Settings shows this group and the next at once, and two of
    // their rows are named alike.
    ImGui::PushID("conversion");
    row("settings.general.optimize_meshes", "settings.general.optimize_meshes_tip", optimize.meshes);
    ImGui::Indent();
    ImGui::BeginDisabled(!optimize.meshes);
    row("settings.general.optimize_blended", "settings.general.optimize_blended_tip", optimize.blended);
    ImGui::EndDisabled();
    ImGui::Unindent();
    row("settings.general.optimize_nodes", "settings.general.optimize_nodes_tip", optimize.nodes);
    ImGui::Indent();
    ImGui::BeginDisabled(!optimize.nodes);
    row("settings.general.optimize_keep_tpose", "settings.general.optimize_keep_tpose_tip", optimize.keepTPose);
    ImGui::EndDisabled();
    ImGui::Unindent();
    row("settings.general.optimize_materials", "settings.general.optimize_materials_tip", optimize.materials);
    row("settings.general.optimize_keys", "settings.general.optimize_keys_tip", optimize.keys);
    row("settings.general.optimize_ask", "settings.general.optimize_ask_tip", optimize.ask);
    ImGui::PopID();
    return changed;
}

bool Sc2EntryRows(Sc2EntryChoices& choices) {
    bool changed = false;
    const auto row = [&changed](const char* label, const char* tip, bool& value) {
        changed |= ImGui::Checkbox(i18n::tr(label), &value);
        ImGui::SetItemTooltip("%s", i18n::tr(tip));
    };
    ImGui::PushID("sc2entry");
    row("settings.general.sc2_drop_helpers", "settings.general.sc2_drop_helpers_tip", choices.dropHelpers);
    row("settings.general.optimize_keys", "settings.general.optimize_keys_tip", choices.exactKeys);
    row("settings.general.sc2_reduce_keys", "settings.general.sc2_reduce_keys_tip", choices.reduceKeys);
    row("settings.general.sc2_rebuild_limbs", "settings.general.sc2_rebuild_limbs_tip", choices.rebuildLimbs);
    row("settings.general.sc2_fit_curves", "settings.general.sc2_fit_curves_tip", choices.fitCurves);
    row("settings.general.optimize_ask", "settings.general.optimize_ask_tip", choices.ask);
    ImGui::PopID();
    return changed;
}

} // namespace whiteout::flakes::ui

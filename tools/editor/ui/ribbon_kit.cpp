#include "ui/ribbon_kit.h"

#include "localization.h"
#include "ui/hotkeys.h"

#include <imgui.h>

#include <algorithm>
#include <vector>

namespace whiteout::flakes::ribbon_kit {

using hotkeys::Hotkey;

std::string TipText(const char* text, Hotkey hotkey) {
    const std::string expanded = hotkeys::Expand(text);
    return hotkey == Hotkey::Count ? expanded : hotkeys::WithKeys(expanded.c_str(), hotkey);
}

void Tip(const char* key, Hotkey hotkey) {
    if (ImGui::IsItemHovered())
        ui::Tooltip(TipText(i18n::tr(key), hotkey).c_str());
}

f32 RowLabelWidth(const char* const* keys, i32 count) {
    f32 w = 0.0f;
    for (i32 i = 0; i < count; ++i)
        w = std::max(w, ImGui::CalcTextSize(i18n::tr(keys[i])).x);
    return w + ImGui::GetStyle().ItemSpacing.x;
}

f32 ColumnWidth(const char* const* keys, i32 count) {
    std::vector<const char*> labels;
    labels.reserve(static_cast<usize>(count));
    for (i32 i = 0; i < count; ++i)
        labels.push_back(i18n::tr(keys[i]));
    return ui::RibbonSmallButtonWidth(labels.data(), count);
}

ui::RibbonPress Pressed(bool first, const char* id, ui::Icon icon, bool enabled, bool active, bool menu) {
    if (!first)
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
    return ui::RibbonIconButton(id, icon, nullptr, enabled, active, menu);
}

ui::RibbonPress Live(bool first, const LevelCommand& c, bool enabled, bool active) {
    const ui::RibbonPress press = Pressed(first, c.id, c.icon, enabled, active, c.menu);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        std::string text = i18n::tr(c.nameKey);
        if (c.tipKey)
            text = text + "\n" + i18n::tr(c.tipKey);
        ui::Tooltip(TipText(text.c_str(), c.hotkey).c_str());
    }
    return press;
}

} // namespace whiteout::flakes::ribbon_kit

#pragma once

// What the Soft Body panel's files share (soft_editor.h).

#include "edit/hotkey.h"
#include "imgui_ribbon.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"

#include <imgui.h>

namespace whiteout::flakes::soft_ui {

/// The tip @p key of the item just drawn, with @p hotkey's keys.
inline void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(form_kit::T(key), hotkey).c_str());
}

/// A button lit while @p on.
inline bool Toggle(const char* key, bool on) {
    if (on)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(form_kit::Id(key).c_str());
    if (on)
        ImGui::PopStyleColor();
    return pressed;
}

} // namespace whiteout::flakes::soft_ui

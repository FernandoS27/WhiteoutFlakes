#pragma once

// What the Soft Body panel's files share (soft_editor.h).

#include "edit/hotkey.h"
#include "imgui_ribbon.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes::soft_ui {

/// The tip @p key of the item just drawn, with @p hotkey's keys.
inline void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(form_kit::T(key), hotkey).c_str());
}

/// A slider's tooltip, with the keys that take it down and up a step.
inline void StepTip(const char* key, hotkeys::Hotkey down, hotkeys::Hotkey up) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    std::string keys = hotkeys::Label(down);
    if (const std::string more = hotkeys::Label(up); !more.empty())
        keys += (keys.empty() ? "" : " / ") + more;
    std::string words = form_kit::T(key);
    if (!keys.empty())
        words += "\n" + keys;
    ui::Tooltip(words.c_str());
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

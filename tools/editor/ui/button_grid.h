#pragma once

// A panel's buttons, each its icon and its name: one on its own, a row that
// wraps, a switch, and the grid the Normals and UV panels lay their verbs out in.

#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <cmath>
#include <span>
#include <string>

namespace whiteout::flakes::ui {

/// @p key's words over the item just drawn, dim or not, with @p hotkey's keys
/// after them.
inline void VerbTip(const char* key, hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    const std::string words = hotkeys::Expand(i18n::tr(key));
    Tooltip(hotkey == hotkeys::Hotkey::Count ? words.c_str() : hotkeys::WithKeys(words.c_str(), hotkey).c_str());
}

/// The button named by @p key, which is its id too. @p lit: what it names is on.
inline bool KeyButton(const char* key, Icon icon, bool lit = false) {
    return IconButton(key, icon, i18n::tr(key), 0.0f, lit);
}

/// The same beside the last item where there is room for it, else under it.
inline bool FlowButton(const char* key, Icon icon, bool lit = false) {
    SameLineIfRoom(IconButtonWidth(i18n::tr(key)));
    return KeyButton(key, icon, lit);
}

struct SwitchOption {
    const char* key;
    Icon icon;
};

/// A row of buttons, the one that is @p value lit: a switch between @p options.
/// Each has the tip `<key>.tip`, its hotkeys as bound now.
inline bool IconSwitch(std::span<const SwitchOption> options, int& value) {
    bool changed = false;
    for (int i = 0; i < static_cast<int>(options.size()); ++i) {
        const SwitchOption& option = options[static_cast<usize>(i)];
        const bool lit = value == i;
        if ((i > 0 ? FlowButton(option.key, option.icon, lit) : KeyButton(option.key, option.icon, lit)) && !lit) {
            value = i;
            changed = true;
        }
        VerbTip((std::string(option.key) + ".tip").c_str());
    }
    return changed;
}

/// Buttons two to a row, the name whole in the tooltip where it is cut.
class ButtonGrid {
public:
    /// @p name's button, @p tip its sentence and @p hotkey its keys. @p lit:
    /// what it names is on.
    bool operator()(const char* name, Icon icon, const char* tip, hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count,
                    bool lit = false) {
        const f32 gap = ImGui::GetStyle().ItemSpacing.x;
        if (count_++ % 2 == 0)
            width_ = std::floor((ImGui::GetContentRegionAvail().x - gap) * 0.5f);
        else
            ImGui::SameLine();
        bool cut = false;
        const bool pressed = IconButton(name, icon, i18n::tr(name), width_, lit, &cut);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            const std::string words = (cut ? std::string(i18n::tr(name)) + "\n" : std::string()) +
                                      hotkeys::Expand(i18n::tr(tip));
            Tooltip(hotkey == hotkeys::Hotkey::Count ? words.c_str()
                                                     : hotkeys::WithKeys(words.c_str(), hotkey).c_str());
        }
        return pressed;
    }

private:
    u32 count_ = 0;
    f32 width_ = 0.0f;
};

/// A verb and the one amount it goes by, on a line: the button takes what the
/// field, `ImGui::GetFontSize() * 7` wide, leaves. The field is the next item,
/// its width set.
inline bool VerbWithAmount(const char* name, Icon icon, const char* tip,
                           hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count) {
    const f32 field = ImGui::GetFontSize() * 7.0f;
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    const f32 room = ImGui::GetContentRegionAvail().x - field - gap;
    bool cut = false;
    const bool pressed = IconButton(name, icon, i18n::tr(name), room > field ? std::floor(room) : field, false, &cut);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        const std::string words =
            (cut ? std::string(i18n::tr(name)) + "\n" : std::string()) + hotkeys::Expand(i18n::tr(tip));
        Tooltip(hotkey == hotkeys::Hotkey::Count ? words.c_str() : hotkeys::WithKeys(words.c_str(), hotkey).c_str());
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    return pressed;
}

} // namespace whiteout::flakes::ui

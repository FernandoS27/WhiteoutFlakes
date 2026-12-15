#pragma once

// The small helpers every panel writes its words and buttons with. A panel
// takes the ones it uses by name (`using form_kit::T;`); one that needs another
// behaviour declares its own and leaves the kit's out. The caution and error
// inks are ui/widgets.h's.

#include "localization.h"
#include "ui/text_layout.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes::form_kit {

/// @p key's text in the language in use.
inline const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id: two keys that read the same in
/// some language stay two items (Korean reads Looping and the Repeat mode both
/// as one word).
inline std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

/// Words already made, as a dimmed paragraph wrapped at @p wrapPosX, a
/// window-local x: 0 is the content region's edge.
inline void NoteText(const char* text, float wrapPosX = 0.0f) {
    ui::WrappedTextDisabled(text, wrapPosX);
}

/// @p key's text as a dimmed paragraph under a form's fields.
inline void Note(const char* key, float wrapPosX = 0.0f) {
    NoteText(T(key), wrapPosX);
}

/// @p key's text over the item just drawn, disabled or not.
inline void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

/// A button drawn lit while what it names is on.
inline bool LitButton(const char* label, bool lit, ImVec2 size) {
    if (lit)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(label, size);
    if (lit)
        ImGui::PopStyleColor();
    return pressed;
}

} // namespace whiteout::flakes::form_kit

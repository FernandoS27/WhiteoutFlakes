#pragma once

// The material forms' small widgets, shared by each game's forms
// (material_forms.cpp, material_forms_sc2.cpp).

#include "localization.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes::material_ui {

/// One named bit of a flag word, and its tooltip where it has one.
struct Bit {
    u32 mask;
    const char* key;
    const char* tip = nullptr;
};

inline bool BitCheckbox(const Bit& bit, u32& word) {
    bool on = (word & bit.mask) != 0;
    const bool pressed = ImGui::Checkbox(i18n::tr(bit.key), &on);
    if (bit.tip)
        ImGui::SetItemTooltip("%s", i18n::tr(bit.tip));
    if (!pressed)
        return false;
    word = on ? (word | bit.mask) : (word & ~bit.mask);
    return true;
}

/// The word itself, so a bit no checkbox names still round-trips.
inline bool HexWord(const char* label, u32& word) {
    return ImGui::InputScalar(label, ImGuiDataType_U32, &word, nullptr, nullptr, "%08X",
                              ImGuiInputTextFlags_CharsHexadecimal);
}

/// "keyed": a static value under a channel still plays outside the keys, so the
/// field stays editable and says why the model may not follow it (§7.5).
inline void KeyedBadge(bool keyed) {
    if (!keyed)
        return;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", i18n::tr("mat.field.keyed"));
    ImGui::SetItemTooltip("%s", i18n::tr("mat.field.keyed.tip"));
}

} // namespace whiteout::flakes::material_ui

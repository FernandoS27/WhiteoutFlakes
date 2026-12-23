#pragma once

// What mesh_panel.cpp and mesh_level_sections.cpp share.

#include "edit/mesh_stats.h"
#include "imgui_ribbon.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes::mesh_ui {

/// @p key's sentence, with @p hotkey's keys under it; a null @p key leaves
/// the keys alone.
inline void Tip(const char* key, hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    if (!key)
        ui::Tooltip(hotkeys::KeysLine(hotkey).c_str());
    else if (hotkey == hotkeys::Hotkey::Count)
        ui::Tooltip(form_kit::T(key));
    else
        ui::Tooltip(hotkeys::WithKeys(form_kit::T(key), hotkey).c_str());
}

inline u32 Triangles(const ::whiteout::models::wem::Mesh& mesh) {
    return edit::TriangleCount(mesh);
}

} // namespace whiteout::flakes::mesh_ui

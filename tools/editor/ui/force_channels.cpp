#include "ui/force_channels.h"

#include "edit/physics_forces.h"
#include "imgui_ribbon.h"
#include "localization.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::ui {

i32 ChannelGrid(u32 mask, const ChannelGridLook& look) {
    i32 clicked = -1;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const f32 avail = ImGui::GetContentRegionAvail().x;
    const auto cell = [&](u32 bit, const std::string& label, f32 width, const std::string& tip) {
        const bool on = (mask >> bit & 1u) != 0, differs = (look.mixed >> bit & 1u) != 0;
        // A lit label stays readable; its tooltip says when nothing answers.
        const bool quiet = (look.quiet >> bit & 1u) != 0 && !(on && !differs);
        ImGui::PushID(static_cast<i32>(bit));
        // Lit while on, as the Art Tools' check buttons are.
        if (on && !differs)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (quiet)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (ImGui::Button((differs ? "\xE2\x80\x94 " + label : label).c_str(), ImVec2(width, 0.0f)))
            clicked = static_cast<i32>(bit);
        ImGui::PopStyleColor((on && !differs ? 1 : 0) + (quiet ? 1 : 0));
        if (!tip.empty() && ImGui::IsItemHovered())
            Tooltip(tip.c_str());
        ImGui::PopID();
    };
    const auto tipOf = [&](u32 bit) { return look.tip ? look.tip(bit) : std::string(); };

    ImGui::TextUnformatted(i18n::tr(look.localKey));
    const u32 columns = std::max(look.localColumns, 1u);
    const f32 local = (avail - spacing * static_cast<f32>(columns - 1)) / static_cast<f32>(columns);
    for (u32 i = 0; i < edit::kLocalChannels; ++i) {
        if (i % columns != 0)
            ImGui::SameLine();
        std::string tip = tipOf(i);
        if (tip.empty()) {
            char text[64];
            std::snprintf(text, sizeof text, i18n::tr("physics.channels.local_n"), static_cast<int>(i + 1));
            tip = text;
        }
        cell(i, std::to_string(i + 1), local, tip);
    }
    ImGui::TextUnformatted(i18n::tr(look.worldKey));
    const f32 half = (avail - spacing) * 0.5f;
    for (u32 i = 0; i < edit::kWorldChannels; ++i) {
        if (i % 2 != 0)
            ImGui::SameLine();
        const u32 bit = edit::kFirstWorldChannel + i;
        cell(bit, i18n::tr(edit::WorldChannelKey(i)), half, tipOf(bit));
    }
    return clicked;
}

bool WorldProfileCombo(u32& channels) {
    const i32 current = edit::WorldProfileOf(channels);
    const char* shown =
        i18n::tr(current >= 0 ? edit::kWorldProfiles[static_cast<u32>(current)].key : "physics.profile.custom");
    bool changed = false;
    if (ImGui::BeginCombo(i18n::tr("physics.force.world_profile"), shown)) {
        for (u32 i = 0; i < edit::kWorldProfiles.size(); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::Selectable(i18n::tr(edit::kWorldProfiles[i].key), current == static_cast<i32>(i)) &&
                current != static_cast<i32>(i)) {
                channels = edit::WithWorldProfile(channels, i);
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        Tooltip(i18n::tr("physics.force.world_profile.tip"));
    return changed;
}

} // namespace whiteout::flakes::ui

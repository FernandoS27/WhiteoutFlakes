#include "ui/widgets.h"
#include "ui/hotkeys.h"

#include "localization.h"
#include "ui/ui_metrics.h"

#include <imgui_stdlib.h>
#include <nfd.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace whiteout::flakes::ui {

bool KeyCombo(const char* label, i32& index, std::span<const char* const> keys) {
    std::vector<const char*> items;
    items.reserve(keys.size());
    for (const char* key : keys)
        items.push_back(i18n::tr(key));
    return ImGui::Combo(label, &index, items.data(), static_cast<i32>(items.size()));
}

bool ColorEditRgb8(const char* label, tools::Rgb8& color, ImGuiColorEditFlags flags, bool round) {
    std::array<f32, 3> rgb = tools::ToUnitRgb(color);
    if (!ImGui::ColorEdit3(label, rgb.data(), flags))
        return false;
    color = round ? tools::FromUnitRgbRounded(rgb.data()) : tools::FromUnitRgbTruncated(rgb.data());
    return true;
}

bool PathRow(const PathRowSpec& spec, std::string& path, const std::string& resetTo) {
    bool commit = false;
    ImGui::SetNextItemWidth(-spec.reserve);
    ImGui::InputText(spec.inputId, &path);
    if (ImGui::IsItemDeactivatedAfterEdit())
        commit = true;
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr(spec.browseKey))) {
        NFD::UniquePathU8 outPath;
        nfdresult_t picked = NFD_CANCEL;
        if (spec.filterSpec) {
            nfdu8filteritem_t filter[1] = {{spec.filterName, spec.filterSpec}};
            picked = NFD::OpenDialog(outPath, filter, 1);
        } else {
            picked = NFD::PickFolder(outPath);
        }
        if (picked == NFD_OKAY) {
            path = outPath.get();
            commit = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr(spec.resetKey))) {
        path = resetTo;
        commit = true;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(spec.label);
    return commit;
}

void HelpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void Warn(ImU32 colour, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void ErrorText(const char* caption, const char* detail) {
    ImGui::TextColored(ImVec4(kErrorText.r, kErrorText.g, kErrorText.b, kErrorText.a), "%s: %s", caption, detail);
}

void DrawPointerHint(ImDrawList* dl, const char* rawText, ImU32 colour, const char* rawSecond) {
    if (!dl || !rawText || !ImGui::IsMousePosValid())
        return;
    // A hint that names a command's key names it as it is bound now.
    const std::string expanded = hotkeys::Expand(rawText);
    const std::string expandedSecond = rawSecond ? hotkeys::Expand(rawSecond) : std::string();
    const char* text = expanded.c_str();
    const char* second = rawSecond ? expandedSecond.c_str() : nullptr;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // On a plate: the words sit over the model, and a textured mesh is the
    // worst background a line of text can have.
    const ImVec2 at(mouse.x + 16.0f, mouse.y + 14.0f);
    const ImVec2 first = ImGui::CalcTextSize(text);
    const ImVec2 under = second ? ImGui::CalcTextSize(second) : ImVec2(0.0f, 0.0f);
    const ImVec2 extent(std::max(first.x, under.x), first.y + under.y);
    dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f),
                      ImVec2(at.x + extent.x + 4.0f, at.y + extent.y + 2.0f), kPointerPlate, 3.0f);
    dl->AddText(at, colour, text);
    if (second)
        dl->AddText(ImVec2(at.x, at.y + first.y), kPointerQuiet, second);
}

} // namespace whiteout::flakes::ui

#include "ui/interface_window.h"

#include "app/platform_window.h"
#include "documents/document.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

struct PanelRow {
    Workspace workspace;
    const char* key;
};
/// The rail's editing tabs in their default order (ui/ribbon.cpp), each with
/// a panel.
constexpr std::array<PanelRow, 11> kPanels = {{
    {Workspace::Nodes, "ribbon.mode.nodes"},
    {Workspace::Mesh, "ribbon.mode.mesh"},
    {Workspace::Uv, "ribbon.mode.uv"},
    {Workspace::Normals, "ribbon.mode.normals"},
    {Workspace::Skin, "ribbon.mode.skin"},
    {Workspace::Physics, "ribbon.mode.physics"},
    {Workspace::Materials, "ribbon.mode.materials"},
    {Workspace::Effects, "ribbon.mode.effects"},
    {Workspace::Animations, "ribbon.mode.animations"},
    {Workspace::Profiles, "ribbon.mode.profiles"},
    {Workspace::Workshop, "ribbon.mode.workshop"},
}};

std::string Where(const ui::PanelPlacement& placement) {
    if (placement.minimized)
        return T("interface.where.tray");
    if (placement.floating)
        return T("interface.where.floating");
    char line[96];
    std::snprintf(line, sizeof(line), T("interface.where.docked"), static_cast<int>(placement.width));
    return line;
}

/// The panel's name, where it is, and Reset while it is not as it started.
/// True when Reset is clicked.
bool Row(const char* id, const char* name, const ui::PanelPlacement& placement) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name);
    ImGui::TableNextColumn();
    const std::string where = Where(placement);
    if (placement.arranged)
        ImGui::TextUnformatted(where.c_str());
    else
        ImGui::TextDisabled("%s", where.c_str());
    ImGui::TableNextColumn();
    ImGui::PushID(id);
    ImGui::BeginDisabled(!placement.arranged);
    const bool reset = ImGui::SmallButton(T("interface.reset"));
    ImGui::EndDisabled();
    ImGui::PopID();
    return reset;
}

f32 ButtonWidth(const char* label, f32 least) {
    return std::max(least, ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f);
}

} // namespace

void InterfaceWindow::Build() {
    if (!open_)
        return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("interface.title")) + "###interface";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    // Wrapped at a fixed width: the window sizes itself to what it holds.
    const f32 wrap = ImGui::GetFontSize() * 28.0f;
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextUnformatted(T("interface.intro"));
    ImGui::PopTextWrapPos();
    BuildPanels();

    ImGui::SeparatorText(T("interface.rail"));
    const bool arranged = ui::RailArranged();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T(arranged ? "interface.rail.arranged" : "interface.rail.default"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!arranged);
    if (ImGui::SmallButton(T("rail.reset_order")))
        ui::SetRailOrder({});
    ImGui::EndDisabled();

    ImGui::SeparatorText(T("interface.windows"));
    const u32 waiting = ui::MinimizedWindowCount();
    char line[96];
    std::snprintf(line, sizeof(line), T("interface.windows.tray"), static_cast<int>(waiting));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(line);
    ImGui::SameLine();
    ImGui::BeginDisabled(waiting == 0);
    if (ImGui::SmallButton(T("interface.windows.restore")))
        ui::RestoreMinimizedWindows();
    ImGui::EndDisabled();
    if (ImGui::Button(T("interface.windows.reset")))
        ui::ResetWindowPlacements();
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(wrap);
        ImGui::TextUnformatted(T("interface.windows.reset.tip"));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    BuildMouse(wrap);

    ImGui::Separator();
    if (ImGui::Button(T("interface.reset_all")))
        askReset_ = true;
    BuildResetQuestion();
    ImGui::End();
}

void InterfaceWindow::BuildMouse(f32 wrap) {
    ImGui::SeparatorText(T("interface.mouse"));
    const bool left = LeftHandedMouse();
    bool want = left;
    if (ImGui::RadioButton(T("interface.mouse.right"), !left))
        want = false;
    ImGui::SameLine();
    if (ImGui::RadioButton(T("interface.mouse.left"), left))
        want = true;
    if (want != left) {
        SetLeftHandedMouse(want);
        SaveLeftHandedMouse(want);
    }
    ImGui::PushTextWrapPos(wrap);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(T("interface.mouse.tip"));
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

void InterfaceWindow::BuildPanels() {
    ImGui::SeparatorText(T("interface.panels"));
    if (!ImGui::BeginTable("##panels", 3, ImGuiTableFlags_SizingFixedFit))
        return;
    // In the rail's order, as the user has it.
    std::vector<Workspace> defaults;
    for (const PanelRow& row : kPanels)
        defaults.push_back(row.workspace);
    for (const Workspace w : ui::ArrangedRail(defaults)) {
        const auto row = std::find_if(kPanels.begin(), kPanels.end(), [w](const PanelRow& r) { return r.workspace == w; });
        if (Row(WorkspaceKey(w), T(row->key), ui::SidePanelPlacement(w)))
            ui::ResetSidePanel(w);
    }
    if (Row("uvwindow", T("uv.window.title"), ui::LeftPanelPlacement(ctx_.app)))
        ui::ResetLeftPanel();
    if (Row("tvanimwindow", T("tvanim.title"), ui::LeftPanelPlacement(ctx_.app, ui::LeftPanel::TvAnim)))
        ui::ResetLeftPanel(ui::LeftPanel::TvAnim);
    ImGui::EndTable();
}

void InterfaceWindow::BuildResetQuestion() {
    if (askReset_) {
        ImGui::OpenPopup("##interface.reset");
        askReset_ = false;
    }
    if (!ImGui::BeginPopupModal("##interface.reset", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(T("interface.reset_all.confirm"));
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    const char* reset = T("interface.reset");
    if (ImGui::Button(reset, ImVec2(ButtonWidth(reset, ui::kDialogButtonWidth), 0.0f))) {
        ui::ResetLayout();
        ui::ResetWindowPlacements();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    const char* cancel = T("app.cancel");
    if (ImGui::Button(cancel, ImVec2(ButtonWidth(cancel, ui::kDialogCancelWidth), 0.0f)) ||
        hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

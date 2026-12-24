#include "ui/mcp_log_window.h"

#include "app/viewer_app.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "mcp/mcp_host.h"

#include <imgui.h>

#include <cstdio>

namespace whiteout::flakes::ui {

void DrawMcpLog(ViewerApp& app, bool* open) {
    if (!open || !*open)
        return;
    ImGui::SetNextWindowSize(ImVec2(Dp(820.0f), Dp(320.0f)), ImGuiCond_FirstUseEver);
    if (!BeginToolWindow(i18n::tr("mcp.log.title"), open)) {
        ImGui::End();
        return;
    }
    mcp::McpHost* host = app.Mcp();
    if (!host) {
        ImGui::TextDisabled("%s", i18n::tr("mcp.log.off"));
        ImGui::End();
        return;
    }
    ImGui::BeginDisabled(!host->Busy());
    if (ImGui::Button(i18n::tr("mcp.log.stop")))
        host->StopCalls();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("mcp.log.stop.tip"));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("mcp.log.clear")))
        host->ClearLog();
    ImGui::Separator();

    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("##mcp.log", 6, kFlags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(i18n::tr("mcp.log.time"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(i18n::tr("mcp.log.client"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(i18n::tr("mcp.log.tool"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(i18n::tr("mcp.log.arguments"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(i18n::tr("mcp.log.result"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(i18n::tr("mcp.log.ms"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        const auto& rows = host->Log();
        // Newest first: what the user opens this to see is the last call.
        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
            const mcp::CallRecord& row = *it;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            // A script's row opens onto the commands it ran.
            ImGui::PushID(static_cast<int>(row.serial));
            bool open = false;
            if (row.children.empty())
                ImGui::TextUnformatted(row.time.c_str());
            else
                open = ImGui::TreeNodeEx("##row", ImGuiTreeNodeFlags_SpanAllColumns, "%s", row.time.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.client.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.tool.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.arguments.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", row.arguments.c_str());
            ImGui::TableNextColumn();
            if (row.error)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(0.94f, 0.45f, 0.40f, 1.0f)));
            ImGui::TextUnformatted(row.outcome.c_str());
            if (row.error)
                ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", row.outcome.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.0f", static_cast<double>(row.ms));
            if (open) {
                for (const mcp::ChildCall& child : row.children) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TableNextColumn();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(child.tool.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(child.arguments.c_str());
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", child.arguments.c_str());
                    ImGui::TableNextColumn();
                    if (child.error)
                        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(0.94f, 0.45f, 0.40f, 1.0f)));
                    ImGui::TextUnformatted(child.outcome.c_str());
                    if (child.error)
                        ImGui::PopStyleColor();
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", static_cast<double>(child.ms));
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

} // namespace whiteout::flakes::ui

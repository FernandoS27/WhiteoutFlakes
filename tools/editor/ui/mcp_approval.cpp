#include "ui/mcp_approval.h"

#include "app/viewer_app.h"
#include "imgui_palette.h"
#include "localization.h"
#include "mcp/mcp_host.h"
#include "mcp/mcp_token.h"
#include "settings_ini.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <string>

namespace whiteout::flakes::ui {

namespace {

constexpr const char* kApprovalPopup = "##mcp.approval";

std::string Fill(const char* key, std::string_view token, const std::string& value) {
    std::string text = i18n::tr(key);
    if (const usize at = text.find(token); at != std::string::npos)
        text.replace(at, token.size(), value);
    return text;
}

std::string ClaudeCommand(u16 port, const std::string& token) {
    return "claude mcp add --transport http whiteoutflakes http://127.0.0.1:" + std::to_string(port) +
           "/mcp --header \"Authorization: Bearer " + token + "\"";
}

} // namespace

void DrawMcpApproval(ViewerApp& app) {
    mcp::McpHost* host = app.Mcp();
    if (!host)
        return;
    const std::optional<std::string> client = host->PendingApproval();
    if (client && !ImGui::IsPopupOpen(kApprovalPopup))
        ImGui::OpenPopup(kApprovalPopup);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kApprovalPopup, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    // The ask timed out, or another answer already settled it.
    if (!client) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::TextUnformatted(i18n::tr("mcp.approval.title"));
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    ImGui::TextUnformatted(Fill("mcp.approval.body", "{client}", *client).c_str());
    ImGui::TextDisabled("%s", i18n::tr("mcp.approval.note"));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button(i18n::tr("mcp.approval.allow"))) {
        host->AnswerApproval(*client, mcp::Approval::Allowed);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("mcp.approval.always"))) {
        host->AnswerApproval(*client, mcp::Approval::Allowed);
        McpSettings settings = LoadMcpSettings();
        if (std::find(settings.allowed.begin(), settings.allowed.end(), *client) == settings.allowed.end()) {
            settings.allowed.push_back(*client);
            SaveMcpSettings(settings);
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("mcp.approval.deny"))) {
        host->AnswerApproval(*client, mcp::Approval::Denied);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

bool DrawMcpIndicator(ViewerApp& app) {
    mcp::McpHost* host = app.Mcp();
    if (!host || (!host->HttpRunning() && !host->Hidden()))
        return false;
    ImGui::SameLine();
    // A dot, green while serving and amber while a call runs or waits, drawn
    // rather than typed: the UI font need not carry a circle glyph.
    const bool busy = host->Busy();
    const ImU32 colour = ui::ChromeInk(busy ? IM_COL32(242, 191, 64, 255) : IM_COL32(89, 204, 115, 255));
    const f32 line = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(line + ImGui::CalcTextSize("MCP").x, line);
    const bool clicked = ImGui::InvisibleButton("##mcp.indicator", size);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(ImVec2(at.x + line * 0.4f, at.y + line * 0.5f), line * 0.26f, colour);
    draw->AddText(ImVec2(at.x + line, at.y), ImGui::GetColorU32(ImGuiCol_Text), "MCP");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        if (host->HttpRunning())
            ImGui::TextUnformatted(Fill("mcp.indicator.serving", "{port}", std::to_string(host->HttpPort())).c_str());
        else
            ImGui::TextUnformatted(i18n::tr("mcp.indicator.stdio"));
        if (host->Clients().empty()) {
            ImGui::TextDisabled("%s", i18n::tr("mcp.indicator.none"));
        } else {
            std::string clients;
            for (const std::string& c : host->Clients())
                clients += (clients.empty() ? "" : ", ") + c;
            ImGui::TextUnformatted(Fill("mcp.indicator.clients", "{clients}", clients).c_str());
        }
        if (!host->Log().empty()) {
            const mcp::CallRecord& last = host->Log().back();
            ImGui::TextUnformatted(Fill("mcp.indicator.last", "{call}", last.time + "  " + last.tool).c_str());
        }
        if (busy)
            ImGui::TextUnformatted(i18n::tr("mcp.indicator.busy"));
        ImGui::TextDisabled("%s", i18n::tr("mcp.indicator.open_log"));
        ImGui::EndTooltip();
    }
    return clicked;
}

void BuildMcpSection(ViewerApp& app) {
    // Read again whenever the page appears: the approval modal writes the
    // allowed clients behind this copy's back.
    static McpSettings settings = LoadMcpSettings();
    static std::string failure;
    static bool copied = false;
    if (ImGui::IsWindowAppearing())
        settings = LoadMcpSettings();
    // Every write starts from the ini as it stands, for the same reason.
    const auto save = [](const auto& change) {
        McpSettings fresh = LoadMcpSettings();
        change(fresh);
        SaveMcpSettings(fresh);
        settings = fresh;
    };
    mcp::McpHost* host = app.Mcp();
    const bool running = host && host->HttpRunning();

    ImGui::TextUnformatted(i18n::tr("settings.general.mcp"));
    bool enabled = settings.enabled;
    if (ImGui::Checkbox(i18n::tr("settings.general.mcp_enable"), &enabled)) {
        save([&](McpSettings& m) { m.enabled = enabled; });
        failure.clear();
        if (enabled) {
            if (!app.StartMcpHttp(settings.port, failure) && failure.empty())
                failure = "?";
        } else {
            app.StopMcpHttp();
        }
    }
    i32 port = settings.port;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (ImGui::InputInt(i18n::tr("settings.general.mcp_port"), &port, 0, 0,
                        ImGuiInputTextFlags_EnterReturnsTrue) &&
        port > 0 && port < 65536 && port != settings.port) {
        save([&](McpSettings& m) { m.port = static_cast<u16>(port); });
        if (running) {
            failure.clear();
            app.StartMcpHttp(settings.port, failure);
        }
    }

    const std::string token = mcp::LoadOrCreateToken();
    const u16 shownPort = running ? host->HttpPort() : settings.port;
    if (ImGui::Button(i18n::tr("settings.general.mcp_copy"))) {
        ImGui::SetClipboardText(ClaudeCommand(shownPort, token).c_str());
        copied = true;
    }
    if (copied && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("settings.general.mcp_copied"));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("settings.general.mcp_new_token"))) {
        mcp::RegenerateToken();
        copied = false;
        if (running) {
            failure.clear();
            app.StartMcpHttp(shownPort, failure);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("settings.general.mcp_forget"))) {
        save([](McpSettings& m) { m.allowed.clear(); });
        if (host)
            host->ForgetApprovals();
    }

    // The folders doc_save may write into, besides the document's own.
    static std::string roots;
    static bool seeded = false;
    if (!seeded || ImGui::IsWindowAppearing()) {
        seeded = true;
        roots.clear();
        for (const std::string& root : settings.roots)
            roots += (roots.empty() ? "" : "|") + root;
    }
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##mcp.roots", i18n::tr("settings.general.mcp_roots"), &roots,
                                 ImGuiInputTextFlags_EnterReturnsTrue) ||
        ImGui::IsItemDeactivatedAfterEdit()) {
        std::vector<std::string> list;
        usize start = 0;
        while (start <= roots.size()) {
            usize bar = roots.find('|', start);
            if (bar == std::string::npos)
                bar = roots.size();
            if (bar > start)
                list.push_back(roots.substr(start, bar - start));
            start = bar + 1;
        }
        save([&](McpSettings& m) { m.roots = list; });
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("settings.general.mcp_roots_hint"));

    ImGui::PushTextWrapPos(0.0f);
    if (running)
        ImGui::TextDisabled("%s", Fill("settings.general.mcp_running", "{port}", std::to_string(host->HttpPort())).c_str());
    else if (!failure.empty())
        ImGui::TextDisabled("%s", Fill("settings.general.mcp_failed", "{reason}", failure).c_str());
    if (!settings.allowed.empty()) {
        std::string list;
        for (const std::string& c : settings.allowed)
            list += (list.empty() ? "" : ", ") + c;
        ImGui::TextDisabled("%s", Fill("settings.general.mcp_allowed", "{clients}", list).c_str());
    }
    ImGui::TextDisabled("%s", i18n::tr("settings.general.mcp_note"));
    ImGui::PopTextWrapPos();
}

} // namespace whiteout::flakes::ui

#include "ui/text_layout.h"
#include "ui/update_window.h"

#include "imgui_palette.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "platform/app_update.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "wdx_version.h"

#include <imgui.h>

#include <cstdio>
#include <string>
#include <string_view>

namespace whiteout::flakes {

namespace {

using form_kit::Id;
using form_kit::T;

std::string Fill(std::string text, std::string_view token, const std::string& value) {
    if (const usize at = text.find(token); at != std::string::npos)
        text.replace(at, token.size(), value);
    return text;
}

std::string WithVersion(const char* key, const std::string& version) {
    return Fill(T(key), "{version}", version);
}

std::string Megabytes(u64 bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

void OpenInShell(const char* url) {
    const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    if (platform.Platform_OpenInShellFn)
        platform.Platform_OpenInShellFn(ImGui::GetCurrentContext(), url);
}

/// Why an update stopped or cannot be installed here; null for none.
const char* ProblemKey(update::Problem problem) {
    switch (problem) {
    case update::Problem::Network:
        return "update.failed.network";
    case update::Problem::Answer:
        return "update.failed.answer";
    case update::Problem::NoPackage:
        return "update.no_package";
    case update::Problem::Damaged:
        return "update.failed.damaged";
    case update::Problem::Disk:
        return "update.failed.disk";
    case update::Problem::ReadOnly:
        return "update.read_only";
    case update::Problem::DevBuild:
        return "update.dev_build";
    case update::Problem::OtherViewer:
        return "update.other_viewer";
    case update::Problem::Install:
        return "update.failed.install";
    case update::Problem::None:
        break;
    }
    return nullptr;
}

void Row(const char* label, const char* value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", label);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(value);
}

/// What the system said, under the window's own words; not translated.
void Detail(const std::string& detail, f32 wrap) {
    if (!detail.empty())
        ui::WrappedTextDisabled(detail, wrap);
}

/// The release's notes, beside the button before it. Its tooltip is the
/// address, as About's links have it.
void NotesLink(const std::string& page) {
    if (page.empty())
        return;
    ImGui::SameLine();
    if (ImGui::TextLink(Id("update.notes").c_str()))
        OpenInShell(page.c_str());
    ImGui::SetItemTooltip("%s", page.c_str());
}

void CheckNow() {
    update::Updater::Instance().Check(LoadUpdateSettings().nightly);
}

/// @p status, its words wrapped at @p wrap, a window-local x.
void BuildStatus(const update::Status& status, UiContext& ctx, f32 wrap) {
    const f32 width = wrap - ImGui::GetCursorPosX();
    using update::Phase;
    update::Updater& updater = update::Updater::Instance();
    switch (status.phase) {
    case Phase::Idle:
        if (ImGui::Button(Id("update.check").c_str()))
            CheckNow();
        break;
    case Phase::Checking:
        ui::WrappedText(T("update.checking"), wrap);
        break;
    case Phase::UpToDate:
        ui::WrappedText(T("update.up_to_date"), wrap);
        if (ImGui::Button(Id("update.check_again").c_str()))
            CheckNow();
        break;
    case Phase::Available:
        ui::WrappedText(WithVersion("update.available", status.version).c_str(), wrap);
        if (const char* key = ProblemKey(status.problem)) {
            ui::WrappedText(T(key), wrap);
            Detail(status.detail, wrap);
            // The one obstacle that closing a window clears: ask again then.
            if (status.problem == update::Problem::OtherViewer) {
                if (ImGui::Button(Id("update.check_again").c_str()))
                    CheckNow();
            } else if (ImGui::Button(Id("update.releases").c_str())) {
                OpenInShell(update::kReleasesPage);
            }
        } else if (ImGui::Button(Id("update.install").c_str())) {
            updater.Download();
        }
        NotesLink(status.page);
        break;
    case Phase::Downloading:
    case Phase::Unpacking: {
        if (status.phase == Phase::Unpacking)
            ui::WrappedText(T("update.unpacking"), wrap);
        else
            ui::WrappedText(WithVersion("update.downloading", status.version).c_str(), wrap);
        const f32 fraction = status.total != 0 ? static_cast<f32>(static_cast<f64>(status.received) /
                                                                  static_cast<f64>(status.total))
                                               : 0.0f;
        const std::string progress =
            Fill(Fill(T("update.progress"), "{done}", Megabytes(status.received)), "{total}",
                 Megabytes(status.total));
        ImGui::ProgressBar(fraction, ImVec2(width, 0.0f), progress.c_str());
        if (ImGui::Button(Id("update.cancel").c_str()))
            updater.Cancel();
        break;
    }
    case Phase::Ready:
        ui::WrappedText(WithVersion("update.ready", status.version).c_str(), wrap);
        // Through File ▸ Exit's prompt, which asks about unsaved edits first.
        if (ImGui::Button(Id("update.restart").c_str())) {
            updater.SetRelaunch(true);
            ctx.quitRequested = true;
        }
        NotesLink(status.page);
        break;
    case Phase::Failed: {
        const char* key = ProblemKey(status.problem);
        ui::WrappedText(T(key ? key : "update.failed.network"), wrap);
        Detail(status.detail, wrap);
        if (ImGui::Button(Id("update.check_again").c_str()))
            CheckNow();
        ImGui::SameLine();
        if (ImGui::Button(Id("update.releases").c_str()))
            OpenInShell(update::kReleasesPage);
        break;
    }
    }
}

} // namespace

void UpdateWindow::CheckFromHelp() {
    if constexpr (!update::kInstalls) {
        OpenInShell(update::kReleasesPage);
    } else {
        open_ = true;
        CheckNow();
    }
}

void UpdateWindow::QuitCancelled() {
    update::Updater::Instance().SetRelaunch(false);
}

void UpdateWindow::Build() {
    if constexpr (!update::kInstalls)
        return;
    const update::Status status = update::Updater::Instance().Snapshot();
    if (!failureShown_ && status.problem == update::Problem::Install) {
        failureShown_ = true;
        open_ = true;
    }
    if (!open_)
        return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("update.title")) + "###updates";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    // Wrapped at a fixed width: the window sizes itself to what it holds.
    const f32 wrap = ImGui::GetFontSize() * 26.0f;
    if (ImGui::BeginTable("##versions", 2, ImGuiTableFlags_SizingFixedFit)) {
        Row(T("update.this_version"), WDX_VERSION);
        if (!status.version.empty())
            Row(T("update.latest"), status.version.c_str());
        ImGui::EndTable();
    }
    ImGui::Separator();
    BuildStatus(status, ctx_, wrap);
    ImGui::Separator();
    ui::BuildUpdateSettingRows();
    ImGui::End();
}

void UpdateWindow::BuildIndicator() {
    const update::Status status = update::Updater::Instance().Snapshot();
    const char* key = nullptr;
    switch (status.phase) {
    case update::Phase::Available:
        key = "update.indicator.available";
        break;
    case update::Phase::Downloading:
    case update::Phase::Unpacking:
        key = "update.indicator.downloading";
        break;
    case update::Phase::Ready:
        key = "update.indicator.ready";
        break;
    default:
        return;
    }
    ImGui::SameLine();
    // A dot and a word, as the MCP indicator has them: green once ready.
    const char* label = T(key);
    const bool ready = status.phase == update::Phase::Ready;
    const ImU32 colour = ui::ChromeInk(ready ? IM_COL32(89, 204, 115, 255) : IM_COL32(242, 191, 64, 255));
    const f32 line = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    // Where nothing is installed here, the notice leads to the release's page.
    const bool installs = update::kInstalls;
    const ImVec2 size(line + ImGui::CalcTextSize(label).x, ImGui::GetFrameHeight());
    if (ImGui::InvisibleButton("##update.indicator", size)) {
        if (installs)
            open_ = true;
        else
            OpenInShell(status.page.empty() ? update::kReleasesPage : status.page.c_str());
    }
    ImGui::SetItemTooltip("%s",
                          WithVersion(installs ? "update.indicator.tip" : "update.indicator.tip.page", status.version)
                              .c_str());
    at.y += ImGui::GetStyle().FramePadding.y; // the menus' own line
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(ImVec2(at.x + line * 0.4f, at.y + line * 0.5f), line * 0.26f, colour);
    draw->AddText(ImVec2(at.x + line, at.y), ImGui::GetColorU32(ImGuiCol_Text), label);
}

namespace ui {

const char* UpdateCheckKey() {
    return update::kInstalls ? "settings.general.update_check" : "settings.general.update_notify";
}

const char* UpdateCheckTipKey() {
    return update::kInstalls ? "settings.general.update_check.tip" : "settings.general.update_notify.tip";
}

void BuildUpdateSettingRows() {
    // Read again as a window showing them appears: the other one may have
    // written the file since.
    static UpdateSettings settings = LoadUpdateSettings();
    if (ImGui::IsWindowAppearing())
        settings = LoadUpdateSettings();
    ImGui::TextUnformatted(T("settings.general.updates"));
    bool changed = false;
    if (ImGui::Checkbox(T(ui::UpdateCheckKey()), &settings.checkAtStartup))
        changed = true;
    ImGui::SetItemTooltip("%s", T(ui::UpdateCheckTipKey()));
    if (ImGui::Checkbox(T("settings.general.update_nightly"), &settings.nightly))
        changed = true;
    ImGui::SetItemTooltip("%s", T("settings.general.update_nightly.tip"));
    if (changed)
        SaveUpdateSettings(settings);
}

} // namespace ui

} // namespace whiteout::flakes

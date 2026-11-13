#include "ui/tab_bar.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "platform/platform_paths.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <filesystem>
#include <system_error>

namespace whiteout::flakes {

namespace {

/// Tab @p tab's right-click menu: closing it, the others, those to its right,
/// those without unsaved edits or all of them, and its file's path.
void BuildTabMenu(ViewerApp& app, i32 tab, bool hold, TabBarRequest& request) {
    if (hold) {
        ImGui::OpenPopup("##tabmenu", ImGuiPopupFlags_NoReopen);
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y));
    }
    if (!ImGui::BeginPopupContextItem("##tabmenu"))
        return;
    DocumentManager& documents = app.Documents();
    const i32 count = documents.Count();
    const auto closeAllBut = [&](auto keep) {
        for (i32 i = 0; i < count; ++i)
            if (!keep(i))
                request.close.push_back(i);
    };
    bool anySaved = false;
    for (i32 i = 0; i < count; ++i)
        anySaved = anySaved || !app.Edit().Unsaved(i);
    if (ImGui::MenuItem(i18n::tr("app.close")))
        request.close.push_back(tab);
    if (ImGui::MenuItem(i18n::tr("tab.close_others"), nullptr, false, count > 1))
        closeAllBut([tab](i32 i) { return i == tab; });
    if (ImGui::MenuItem(i18n::tr("tab.close_right"), nullptr, false, tab + 1 < count))
        closeAllBut([tab](i32 i) { return i <= tab; });
    if (ImGui::MenuItem(i18n::tr("tab.close_saved"), nullptr, false, anySaved))
        closeAllBut([&app](i32 i) { return app.Edit().Unsaved(i); });
    if (ImGui::MenuItem(i18n::tr("tab.close_all")))
        closeAllBut([](i32) { return false; });
    ImGui::Separator();
    // A model read out of a game archive has a path but no file to show.
    const std::filesystem::path& path = documents.At(tab)->state.modelPath;
    std::error_code error;
    const bool onDisk = !path.empty() && std::filesystem::is_regular_file(path, error);
    if (ImGui::MenuItem(i18n::tr("tab.copy_path"), nullptr, false, !path.empty()))
        ImGui::SetClipboardText(io::PathToUtf8(path).c_str());
    if (ImGui::MenuItem(i18n::tr("tab.reveal"), nullptr, false, onDisk))
        platform::RevealInFileBrowser(path);
    ImGui::EndPopup();
}

} // namespace

TabBarRequest BuildTabBar(ViewerApp& app, bool holdMenu) {
    TabBarRequest request;
    DocumentManager& documents = app.Documents();
    if (documents.Count() <= 0)
        return request;

    // Directly beneath the ribbon and right of its rail, over the top of the 3D
    // view: the tabs belong to the content area, not to the ribbon.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ui::RibbonLayout ribbon = ui::RibbonMetrics();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + ribbon.railW, vp->WorkPos.y + ribbon.topH));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x - ribbon.railW, ImGui::GetFrameHeight() + ui::kStripPadding));
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                          ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (!ImGui::Begin("##tabbar", nullptr, wf)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        return request;
    }

    ImGuiTabBarFlags tbFlags =
        ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll;
    if (ImGui::BeginTabBar("##documents", tbFlags)) {
        // After an app-driven change of the active tab (a command-line open,
        // File ▸ Open, a close handing focus to a neighbour) the tab bar would
        // default to its first tab. Force-select the app's tab for that one
        // frame, and skip following ImGui's selection, so a transient first-tab
        // selection cannot snap the active document back.
        const std::optional<i32> forceSelect = documents.ConsumePendingTabSelect();
        for (i32 i = 0; i < documents.Count(); ++i) {
            bool open = true;
            // No id pushed for the selected tab, so its menu has one id
            // whether it is selected or not.
            ImGuiTabItemFlags flags = ImGuiTabItemFlags_NoPushId;
            if (forceSelect == i)
                flags |= ImGuiTabItemFlags_SetSelected;
            // The dot, and the tab stays up when its close button is clicked:
            // the prompt decides whether it goes.
            if (app.Edit().Unsaved(i))
                flags |= ImGuiTabItemFlags_UnsavedDocument;
            // PushID disambiguates tabs whose labels (file stems) collide.
            ImGui::PushID(i);
            const bool selected = ImGui::BeginTabItem(documents.Title(i).c_str(), &open, flags);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Middle))
                open = false;
            BuildTabMenu(app, i, holdMenu && i == documents.ActiveIndex(), request);
            if (selected) {
                // True for the selected tab: follow the user's click.
                if (!forceSelect && documents.ActiveIndex() != i)
                    app.ActivateDocument(i);
                ImGui::EndTabItem();
            }
            ImGui::PopID();
            if (!open)
                request.close.push_back(i); // the (x) was clicked
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    return request;
}

} // namespace whiteout::flakes

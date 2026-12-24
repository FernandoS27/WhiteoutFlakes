#include "ui/backend_notice.h"

#include "app/platform_window.h"
#include "app/viewer_app.h"
#include "backend_names.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes {

using form_kit::Id;
using form_kit::T;

void BackendNotice::OpenAtLaunch(gfx::GfxApi chosen) {
    const tools::BackendTry& used = ctx_.app.Window().Backend();
    if (used.api == chosen && !used.software)
        return;
    std::string pair(tools::BackendNameOf(chosen).iniName);
    pair += '>';
    pair += used.software ? std::string_view("software") : tools::BackendNameOf(used.api).iniName;
    if (pair == LoadBackendNotice())
        return;
    SaveBackendNotice(pair);
    chosen_ = chosen;
    open_ = true;
}

void BackendNotice::Build() {
    if (!open_)
        return;
    const tools::BackendTry& used = ctx_.app.Window().Backend();
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("backend.notice.title")) + "###backend_notice";
    if (ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        const f32 wrap = ImGui::GetFontSize() * 26.0f;
        if (used.software)
            ui::WrappedText(T("backend.notice.software"), wrap);
        else
            ui::WrappedText(i18n::Formatted("backend.notice.other", tools::BackendNameOf(chosen_).label.data(),
                                            tools::BackendNameOf(used.api).label.data()),
                            wrap);
        ImGui::Spacing();
        if (ImGui::Button(Id("app.close").c_str()))
            open_ = false;
    }
    ImGui::End();
}

} // namespace whiteout::flakes

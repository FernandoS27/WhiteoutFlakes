#include "ui/game_names_ui.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "imgui_dp.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/widgets.h"
#include "whiteout/flakes/content_provider.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <array>
#include <cctype>

namespace whiteout::flakes::ui {

namespace {

namespace wem = ::whiteout::models::wem;

/// Whether the installed game's `.hash` files moved on from the ones the lists
/// were read with: read once per profile, the first time a list opens. A game
/// the provider cannot reach says nothing.
bool Stale(ViewerApp& app, wem::ProfileId profile) {
    static std::array<i8, static_cast<usize>(wem::ProfileId::Count)> known{};
    i8& state = known[static_cast<usize>(profile)];
    if (state != 0)
        return state > 0;
    state = -1;
    const Document* doc = app.Documents().Active();
    if (!doc || !doc->provider)
        return false;
    for (u32 l = 0; l < static_cast<u32>(edit::GameNameList::Count); ++l) {
        const auto list = static_cast<edit::GameNameList>(l);
        const std::optional<std::vector<u8>> text = doc->provider->ReadFile(edit::GameNamesHashPath(profile, list));
        if (!text)
            continue;
        const std::string hash =
            edit::ParseGameHash(std::string_view(reinterpret_cast<const char*>(text->data()), text->size()));
        if (!hash.empty() && hash != edit::GameNamesHash(profile, list))
            state = 1;
    }
    return state > 0;
}

bool Matches(const char* name, const std::string& filter) {
    const std::string_view text(name);
    if (filter.empty())
        return true;
    for (usize at = 0; at + filter.size() <= text.size(); ++at) {
        usize i = 0;
        while (i < filter.size() &&
               std::tolower(static_cast<unsigned char>(text[at + i])) ==
                   std::tolower(static_cast<unsigned char>(filter[i])))
            ++i;
        if (i == filter.size())
            return true;
    }
    return false;
}

} // namespace

bool GameNamePicker(ViewerApp& app, const char* id, std::string& value, wem::ProfileId profile,
                    edit::GameNameList list, bool word) {
    const std::span<const char* const> names = edit::GameNames(profile, list);
    if (names.empty())
        return false;
    ImGui::PushID(id);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    static std::string filter;
    if (ImGui::ArrowButton("##names", ImGuiDir_Down)) {
        filter.clear();
        ImGui::OpenPopup("##game_names");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ui::Tooltip(i18n::tr("edit.names.pick"));
    bool picked = false;
    if (ImGui::BeginPopup("##game_names")) {
        if (Stale(app, profile))
            ImGui::TextDisabled("%s", i18n::tr("edit.names.older"));
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ui::Dp(260.0f));
        ImGui::InputTextWithHint("##filter", i18n::tr("edit.names.filter"), &filter);
        if (ImGui::BeginChild("##list", ImVec2(ui::Dp(260.0f), ui::Dp(280.0f)))) {
            for (const char* name : names) {
                if (!Matches(name, filter))
                    continue;
                if (ImGui::Selectable(name)) {
                    if (word && !value.empty())
                        value += std::string(" ") + name;
                    else
                        value = name;
                    picked = true;
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return picked;
}

} // namespace whiteout::flakes::ui

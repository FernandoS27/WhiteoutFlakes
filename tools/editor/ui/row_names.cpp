#include "ui/row_names.h"

#include "localization.h"
#include "ui/hotkeys.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <cfloat>

namespace whiteout::flakes::ui {

void RowNames::Begin() {
    // A press anywhere takes the list's hold; the row it is on gives it back
    // as the button comes up.
    const int frame = ImGui::GetFrameCount();
    if (frame > frame_ + 1 || ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        held_ = false;
    frame_ = frame;
}

bool RowNames::Held() const {
    return held_ && ImGui::GetFrameCount() <= frame_ + 1;
}

void RowNames::Rename(u32 row, std::string_view name) {
    row_ = row;
    typed_ = was_ = std::string(name);
    focus_ = true;
}

std::optional<std::string> RowNames::Field(f32 width, const std::function<const char*(const std::string&)>& why) {
    if (focus_) {
        ImGui::SetKeyboardFocusHere();
        focus_ = false;
    }
    const char* refusal = typed_.empty() ? "field.name.empty" : why ? why(typed_) : nullptr;
    if (refusal) {
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.85f, 0.25f, 0.25f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    }
    ImGui::SetNextItemWidth(width > 0.0f ? width : -FLT_MIN);
    ImGui::InputText("##rename", &typed_, ImGuiInputTextFlags_AutoSelectAll);
    if (refusal) {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", i18n::tr(refusal));
    }
    if (!ImGui::IsItemDeactivated())
        return std::nullopt;
    const bool dropped = ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (!dropped && refusal) {
        focus_ = true;
        return std::nullopt;
    }
    row_ = kNone;
    return dropped || typed_ == was_ ? std::nullopt : std::optional<std::string>(typed_);
}

RowNames::Asked RowNames::Menu(const char* removeKey, bool renames, bool removes) {
    Asked asked;
    asked.open = ImGui::BeginPopupContextItem("##rowmenu");
    if (!asked.open)
        return asked;
    Pick();
    if (renames)
        asked.rename = ImGui::MenuItem(i18n::tr("hotkey.rename"), hotkeys::Label(hotkeys::Hotkey::Rename).c_str());
    if (removes)
        asked.remove = ImGui::MenuItem(i18n::tr(removeKey), hotkeys::Label(hotkeys::Hotkey::Delete).c_str());
    return asked;
}

void RowNames::EndMenu() {
    ImGui::EndPopup();
}

} // namespace whiteout::flakes::ui

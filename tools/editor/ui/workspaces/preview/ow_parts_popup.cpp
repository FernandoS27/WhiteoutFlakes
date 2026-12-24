#include "ui/workspaces/preview/ow_parts_popup.h"

#include "localization.h"

#include <imgui.h>

#include <string>

namespace whiteout::flakes {

namespace {

void Box(OwParts& parts, const OwParts::Row& row, const std::string& label) {
    ImGui::PushID(static_cast<int>(row.part));
    bool shown = row.shown;
    if (ImGui::Checkbox(label.c_str(), &shown))
        parts.SetShown(row, shown);
    ImGui::PopID();
}

} // namespace

void BuildOwPartsPopup(OwParts& parts, const OwParts::Rows& rows) {
    if (!rows.carried.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.carried"));
        for (const OwParts::Row& row : rows.carried)
            Box(parts, row, i18n::Formatted("toolbar.ow_parts.carried.row", row.number, row.id));
    }
    if (!rows.groups.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.groups"));
        for (const OwParts::Row& row : rows.groups)
            Box(parts, row, i18n::Formatted("toolbar.ow_parts.groups.row", row.number, row.id));
    }
}

} // namespace whiteout::flakes

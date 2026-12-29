#include "ui/workspaces/preview/ow_parts_popup.h"

#include "localization.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace whiteout::flakes {

namespace {

void Box(OwParts& parts, const OwParts::Row& row, const std::string& label) {
    ImGui::PushID(static_cast<int>(row.part));
    bool shown = row.shown;
    if (ImGui::Checkbox(label.c_str(), &shown))
        parts.SetShown(row, shown);
    if (!row.listed.empty())
        ImGui::SetItemTooltip("%s", row.listed.c_str());
    ImGui::PopID();
}

/// A list of @p count rows of its own height, to scroll in past ten: a basic shape has up to
/// eighty looks, and hundreds of skins share a model.
bool BeginList(const char* id, usize count) {
    const f32 height = ImGui::GetFrameHeightWithSpacing() * static_cast<f32>(std::min<usize>(count, 10));
    return ImGui::BeginChild(id, {ImGui::GetFontSize() * 20.0f, height});
}

} // namespace

void BuildOwPartsPopup(OwParts& parts, const OwParts::Rows& rows) {
    if (!rows.skins.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.skins"));
        if (BeginList("##skins", rows.skins.size())) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(rows.skins.size()), ImGui::GetFrameHeightWithSpacing());
            while (clipper.Step())
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const OwParts::Skin& skin = rows.skins[static_cast<usize>(i)];
                    ImGui::PushID(i);
                    if (ImGui::RadioButton(skin.name.c_str(), skin.worn))
                        parts.Wear(skin);
                    ImGui::PopID();
                }
        }
        ImGui::EndChild();
    }
    if (!rows.looks.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.looks"));
        if (BeginList("##looks", rows.looks.size())) {
            for (const OwParts::Look& look : rows.looks) {
                const std::string label =
                    look.onMaps != 0
                        ? i18n::Formatted("toolbar.ow_parts.looks.on_maps", look.id, look.onMaps)
                        : look.id;
                ImGui::PushID(look.id.c_str());
                if (ImGui::RadioButton(label.c_str(), look.worn))
                    parts.Wear(look);
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    if (!rows.carried.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.carried"));
        for (const OwParts::Row& row : rows.carried)
            Box(parts, row,
                !row.name.empty()
                    ? row.name
                    : i18n::Formatted("toolbar.ow_parts.carried.row", row.number, row.id));
    }
    if (!rows.groups.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.groups"));
        for (const OwParts::Row& row : rows.groups)
            Box(parts, row,
                !row.name.empty()
                    ? row.name
                    : i18n::Formatted("toolbar.ow_parts.groups.row", row.number, row.id));
    }
    if (!rows.unseen.empty() || !rows.noShader.empty()) {
        ImGui::SeparatorText(i18n::tr("toolbar.ow_parts.left"));
        for (const OwParts::Row& row : rows.unseen)
            Box(parts, row, i18n::tr("toolbar.ow_parts.left.unseen"));
        for (const OwParts::Row& row : rows.noShader)
            Box(parts, row, i18n::tr("toolbar.ow_parts.left.no_shader"));
    }
}

} // namespace whiteout::flakes

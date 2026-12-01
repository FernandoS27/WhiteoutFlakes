#include "ui/workspaces/preview/d2r_parts_popup.h"

#include "localization.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace {

/// Items listed per location combo; the filter reaches the rest.
constexpr usize kItemPickerRows = 200;

const char* LocationKey(i32 location) {
    switch (location) {
    case 0:
        return "toolbar.d2r_parts.head";
    case 5:
        return "toolbar.d2r_parts.rhand";
    case 6:
        return "toolbar.d2r_parts.lhand";
    default:
        return "toolbar.d2r_parts.shield";
    }
}

std::string StemOf(const std::string& path) {
    const usize slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    return name.substr(0, name.rfind('.'));
}

} // namespace

void D2rPartsPopup::Build(D2rParts& parts, const std::vector<D2rParts::SlotRow>& slots,
                          const std::optional<D2rParts::AnimationRow>& animation) {
    // A variant per slot. The names are the unit file's own (`lit`, `hvy`,
    // the classic component codes), which is what a modder looks them up by.
    for (const auto& slot : slots) {
        if (slot.variants.empty())
            continue;
        const bool none =
            slot.selected < 0 || static_cast<usize>(slot.selected) >= slot.variants.size();
        const char* preview =
            none ? i18n::tr("toolbar.equip.item.none") : slot.variants[slot.selected].c_str();
        char id[96];
        std::snprintf(id, sizeof(id), "%s##d2rslot%u", slot.name.c_str(), slot.slot);
        ImGui::SetNextItemWidth(ui::kWardrobeItemComboWidth);
        if (ImGui::BeginCombo(id, preview)) {
            if (slot.canBeEmpty && ImGui::Selectable(i18n::tr("toolbar.equip.item.none"), none))
                parts.SetVariant(slot.slot, -1);
            for (usize v = 0; v < slot.variants.size(); ++v) {
                const bool isSel = !none && static_cast<usize>(slot.selected) == v;
                char row[96];
                std::snprintf(row, sizeof(row), "%s##v%zu", slot.variants[v].c_str(), v);
                // A variant whose files are not shipped has nothing to show.
                const ImGuiSelectableFlags flags =
                    slot.drawn[v] ? 0 : ImGuiSelectableFlags_Disabled;
                if (ImGui::Selectable(row, isSel, flags))
                    parts.SetVariant(slot.slot, static_cast<i32>(v));
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    BuildItems(parts);
    if (animation)
        BuildAnimation(parts, *animation);
}

void D2rPartsPopup::BuildAnimation(D2rParts& parts, const D2rParts::AnimationRow& row) {
    ImGui::Separator();
    // Weapon classes and clip names are the game's own codes (`1hs`, `walk2`).
    if (row.weaponClasses.size() > 1) {
        const i32 sel =
            std::clamp(row.weaponClass, 0, static_cast<i32>(row.weaponClasses.size()) - 1);
        char id[96];
        std::snprintf(id, sizeof(id), "%s##d2rclass", i18n::tr("toolbar.d2r_parts.weapon_class"));
        ImGui::SetNextItemWidth(ui::kWardrobeItemComboWidth);
        if (ImGui::BeginCombo(id, row.weaponClasses[static_cast<usize>(sel)].c_str())) {
            for (usize c = 0; c < row.weaponClasses.size(); ++c) {
                const bool isSel = static_cast<i32>(c) == sel;
                if (ImGui::Selectable(row.weaponClasses[c].c_str(), isSel))
                    parts.SetWeaponClass(row.weaponClasses[c]);
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("toolbar.d2r_parts.weapon_class.tip"));
    }
    if (row.clips.size() > 1) {
        const i32 sel = std::clamp(row.clip, 0, static_cast<i32>(row.clips.size()) - 1);
        char id[96];
        std::snprintf(id, sizeof(id), "%s##d2rclip", i18n::tr("toolbar.d2r_parts.clip"));
        ImGui::SetNextItemWidth(ui::kWardrobeItemComboWidth);
        if (ImGui::BeginCombo(id, row.clips[static_cast<usize>(sel)].c_str())) {
            for (usize c = 0; c < row.clips.size(); ++c) {
                const bool isSel = static_cast<i32>(c) == sel;
                char clipId[128];
                std::snprintf(clipId, sizeof(clipId), "%s##c%zu", row.clips[c].c_str(), c);
                if (ImGui::Selectable(clipId, isSel))
                    parts.SetClip(static_cast<i32>(c));
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("toolbar.d2r_parts.clip.tip"));
    }
    bool travels = row.travels;
    if (ImGui::Checkbox(i18n::tr("toolbar.d2r_parts.travel"), &travels))
        parts.SetTravels(travels);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("toolbar.d2r_parts.travel.tip"));
}

void D2rPartsPopup::BuildItems(D2rParts& parts) {
    // A player carries what is chosen here, in bind pose (§6 Q5).
    const auto rows = parts.ItemRows();
    if (rows.empty())
        return;
    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("toolbar.d2r_parts.all_items"), &allItems_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("toolbar.d2r_parts.all_items.tip"));
    for (const auto& row : rows) {
        char id[96];
        std::snprintf(id, sizeof(id), "%s##d2ritem%d", i18n::tr(LocationKey(row.location)),
                      row.location);
        const std::string stem = StemOf(row.equipped);
        const char* preview =
            row.equipped.empty() ? i18n::tr("toolbar.equip.item.none") : stem.c_str();
        ImGui::SetNextItemWidth(ui::kOutfitItemComboWidth);
        if (ImGui::BeginCombo(id, preview)) {
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##d2ritemfilter", i18n::tr("toolbar.equip.item.search"),
                                     &itemFilter_);
            if (ImGui::Selectable(i18n::tr("toolbar.equip.item.none"), row.equipped.empty()))
                parts.SetItem(row.location, "");
            for (const auto& entry :
                 parts.ItemEntries(row.location, itemFilter_, kItemPickerRows, allItems_)) {
                char rowId[256];
                std::snprintf(rowId, sizeof(rowId), "%s##%s", entry.label.c_str(),
                              entry.path.c_str());
                if (ImGui::Selectable(rowId, entry.path == row.equipped))
                    parts.SetItem(row.location, entry.path);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", entry.path.c_str());
            }
            ImGui::EndCombo();
        }
    }
}

} // namespace whiteout::flakes

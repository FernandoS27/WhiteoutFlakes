#include "ui/workspaces/preview/d4_wardrobe_popup.h"

#include "localization.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>

namespace whiteout::flakes {

namespace {

/// Items listed per slot combo; the filter reaches the rest.
constexpr usize kItemPickerRows = 200;

const char* SlotKey(i32 slot) {
    switch (slot) {
    case D4Wardrobe::kChest:
        return "toolbar.d4_wardrobe.chest";
    case D4Wardrobe::kLegs:
        return "toolbar.d4_wardrobe.legs";
    case D4Wardrobe::kGloves:
        return "toolbar.d4_wardrobe.gloves";
    case D4Wardrobe::kBoots:
        return "toolbar.d4_wardrobe.boots";
    case D4Wardrobe::kHelm:
        return "toolbar.d4_wardrobe.helm";
    case D4Wardrobe::kMainHand:
        return "toolbar.d4_wardrobe.main_hand";
    case D4Wardrobe::kOffHand:
        return "toolbar.d4_wardrobe.off_hand";
    default:
        return "toolbar.d4_wardrobe.barding";
    }
}

const char* LookKey(D4Wardrobe::Look look) {
    switch (look) {
    case D4Wardrobe::Look::Face:
        return "toolbar.d4_wardrobe.face";
    case D4Wardrobe::Look::Hair:
        return "toolbar.d4_wardrobe.hair";
    case D4Wardrobe::Look::Beard:
        return "toolbar.d4_wardrobe.beard";
    default:
        return "toolbar.d4_wardrobe.jewelry";
    }
}

/// By io::D4Form.
constexpr const char* kFormKeys[] = {"toolbar.d4_wardrobe.form.human", "toolbar.d4_wardrobe.form.werebear",
                                     "toolbar.d4_wardrobe.form.werewolf"};

} // namespace

void D4WardrobePopup::Build(D4Wardrobe& wardrobe, const std::vector<D4Wardrobe::SlotRow>& slots) {
    if (slots.empty()) {
        BuildNpcLooks(wardrobe);
        return;
    }
    if (wardrobe.Form() >= 0) {
        BuildForm(wardrobe);
        ImGui::Separator();
    }
    BuildOutfits(wardrobe);
    ImGui::Separator();
    bool hands = false;
    for (const D4Wardrobe::SlotRow& row : slots) {
        BuildSlot(wardrobe, row);
        hands |= !row.dyed && row.item.snoId >= 0;
    }
    if (hands) {
        bool sheathed = wardrobe.Sheathed();
        if (ImGui::Checkbox(i18n::tr("toolbar.equip.sheathe"), &sheathed))
            wardrobe.SetSheathed(sheathed);
    }
    BuildLooks(wardrobe);
    // What the worn styles lack in the game's own data: the game logs these and
    // shows the slot's plain piece instead, as this does.
    const std::vector<std::string> missing = wardrobe.Missing();
    if (!missing.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("%s", i18n::tr("toolbar.d4_wardrobe.missing"));
        for (const std::string& m : missing)
            ImGui::TextDisabled("  %s", m.c_str());
    }
}

void D4WardrobePopup::BuildNpcLooks(D4Wardrobe& wardrobe) {
    // Numbered from 1: the game keeps their names as hashes.
    const i32 count = static_cast<i32>(wardrobe.NpcLookCount());
    const i32 sel = std::clamp(wardrobe.NpcLook(), 0, count - 1);
    char id[96];
    std::snprintf(id, sizeof(id), "%s##d4npclook", i18n::tr("toolbar.d4_wardrobe.npc_look"));
    ImGui::SetNextItemWidth(ui::kWardrobeItemComboWidth);
    if (ImGui::BeginCombo(id, std::to_string(sel + 1).c_str())) {
        for (i32 l = 0; l < count; ++l) {
            const bool isSel = l == sel;
            if (ImGui::Selectable(std::to_string(l + 1).c_str(), isSel))
                wardrobe.SetNpcLook(l);
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("toolbar.d4_wardrobe.npc_look.tip"));
}

void D4WardrobePopup::BuildForm(D4Wardrobe& wardrobe) {
    constexpr i32 count = static_cast<i32>(std::size(kFormKeys));
    const i32 sel = std::clamp(wardrobe.Form(), 0, count - 1);
    char id[96];
    std::snprintf(id, sizeof(id), "%s##d4form", i18n::tr("toolbar.d4_wardrobe.form"));
    ImGui::SetNextItemWidth(ui::kWardrobeItemComboWidth);
    if (ImGui::BeginCombo(id, i18n::tr(kFormKeys[sel]))) {
        for (i32 f = 0; f < count; ++f) {
            const bool isSel = f == sel;
            char rowId[96];
            std::snprintf(rowId, sizeof(rowId), "%s##d4form%d", i18n::tr(kFormKeys[f]), f);
            if (ImGui::Selectable(rowId, isSel))
                wardrobe.SetForm(f);
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("toolbar.d4_wardrobe.form.tip"));
}

void D4WardrobePopup::BuildOutfits(D4Wardrobe& wardrobe) {
    // The class's own outfits, numbered: the game names them by string hash.
    if (const usize tiers = wardrobe.TierCount(); tiers > 0) {
        ImGui::SetNextItemWidth(ui::kOutfitPresetComboWidth);
        if (ImGui::BeginCombo("##d4tier", i18n::tr("toolbar.d4_wardrobe.outfit"))) {
            for (usize t = 0; t < tiers; ++t) {
                char label[96];
                std::snprintf(label, sizeof(label), i18n::tr("toolbar.d4_wardrobe.outfit.entry"),
                              static_cast<int>(t + 1));
                char id[128];
                std::snprintf(id, sizeof(id), "%s##d4tier%zu", label, t);
                if (ImGui::Selectable(id, false))
                    wardrobe.WearTier(t);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("toolbar.d4_wardrobe.outfit.tip"));
        ImGui::SameLine();
    }
    if (ImGui::Button(i18n::tr("toolbar.d4_wardrobe.undress")))
        wardrobe.Undress();

    // Presets: a whole outfit by name, saved as SNO names.
    ImGui::SetNextItemWidth(ui::kOutfitPresetComboWidth);
    if (ImGui::BeginCombo("##d4preset", i18n::tr("toolbar.equip.preset"))) {
        for (const std::string& p : wardrobe.PresetNames())
            if (ImGui::Selectable(p.c_str(), false))
                wardrobe.LoadPreset(p);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui::kOutfitPresetNameWidth);
    ImGui::InputTextWithHint("##d4presetname", i18n::tr("toolbar.equip.preset.name"), &presetName_);
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("toolbar.equip.preset.save")) && !presetName_.empty())
        wardrobe.SavePreset(presetName_);
}

void D4WardrobePopup::BuildSlot(D4Wardrobe& wardrobe, const D4Wardrobe::SlotRow& row) {
    char id[128];
    std::snprintf(id, sizeof(id), "%s##d4slot%d", i18n::tr(SlotKey(row.slot)), row.slot);
    const char* preview = row.item.snoId < 0 ? i18n::tr("toolbar.equip.item.none") : row.item.label.c_str();
    ImGui::SetNextItemWidth(ui::kOutfitItemComboWidth);
    if (ImGui::BeginCombo(id, preview)) {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##d4itemfilter", i18n::tr("toolbar.equip.item.search"), &itemFilter_);
        if (ImGui::Selectable(i18n::tr("toolbar.equip.item.none"), row.item.snoId < 0))
            wardrobe.SetItem(row.slot, -1);
        for (const D4Wardrobe::Entry& e : wardrobe.Items(row.slot, itemFilter_, kItemPickerRows)) {
            char rowId[160];
            std::snprintf(rowId, sizeof(rowId), "%s##%d", e.label.c_str(), e.snoId);
            if (ImGui::Selectable(rowId, e.snoId == row.item.snoId))
                wardrobe.SetItem(row.slot, e.snoId);
        }
        ImGui::EndCombo();
    }
    if (!row.dyed)
        return;
    ImGui::SameLine();
    std::snprintf(id, sizeof(id), "##d4dye%d", row.slot);
    const char* dyeLabel = row.dye.snoId < 0 ? i18n::tr("toolbar.equip.item.undyed") : row.dye.label.c_str();
    ImGui::SetNextItemWidth(ui::kOutfitDyeComboWidth);
    if (ImGui::BeginCombo(id, dyeLabel)) {
        if (ImGui::Selectable(i18n::tr("toolbar.equip.item.undyed"), row.dye.snoId < 0))
            wardrobe.SetDye(row.slot, -1);
        for (const D4Wardrobe::Entry& e : wardrobe.Dyes()) {
            char rowId[160];
            std::snprintf(rowId, sizeof(rowId), "%s##d4dye%d_%d", e.label.c_str(), row.slot, e.snoId);
            if (ImGui::Selectable(rowId, e.snoId == row.dye.snoId))
                wardrobe.SetDye(row.slot, e.snoId);
        }
        ImGui::EndCombo();
    }
}

void D4WardrobePopup::BuildLooks(D4Wardrobe& wardrobe) {
    const std::vector<D4Wardrobe::LookRow> looks = wardrobe.Looks();
    if (looks.empty())
        return;
    ImGui::Separator();
    for (const D4Wardrobe::LookRow& row : looks) {
        // A face and a hairstyle are always worn; a beard and jewellery may not be.
        const bool optional = row.look == D4Wardrobe::Look::Beard || row.look == D4Wardrobe::Look::Jewelry;
        const char* preview = i18n::tr("toolbar.equip.item.none");
        for (const D4Wardrobe::Entry& e : row.choices)
            if (e.snoId == row.selected)
                preview = e.label.c_str();
        char id[96];
        std::snprintf(id, sizeof(id), "%s##d4look%d", i18n::tr(LookKey(row.look)), static_cast<int>(row.look));
        ImGui::SetNextItemWidth(ui::kOutfitItemComboWidth);
        if (ImGui::BeginCombo(id, preview)) {
            if (optional && ImGui::Selectable(i18n::tr("toolbar.equip.item.none"), row.selected < 0))
                wardrobe.SetLook(row.look, -1);
            for (const D4Wardrobe::Entry& e : row.choices) {
                char rowId[160];
                std::snprintf(rowId, sizeof(rowId), "%s##%d", e.label.c_str(), e.snoId);
                if (ImGui::Selectable(rowId, e.snoId == row.selected))
                    wardrobe.SetLook(row.look, e.snoId);
                if (e.snoId == row.selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }
}

} // namespace whiteout::flakes

#include "ui/workspaces/preview/d4_inventory_panel.h"

#include "app/viewer_app.h"
#include "documents/d4_wardrobe_state.h"
#include "documents/document_manager.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/icon_cache.h"
#include "ui/icon_grid.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/preview/d4_wardrobe_kit.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes {

namespace {

using Cell = D4Wardrobe::Cell;
using Slot = D4Wardrobe::Slot;
using hotkeys::Hotkey;

const char* SlotKey(i32 slot) {
    switch (slot) {
    case D4Wardrobe::kHelm:
        return "d4_wardrobe.helm";
    case D4Wardrobe::kChest:
        return "d4_wardrobe.chest";
    case D4Wardrobe::kGloves:
        return "d4_wardrobe.gloves";
    case D4Wardrobe::kLegs:
        return "d4_wardrobe.legs";
    case D4Wardrobe::kBoots:
        return "d4_wardrobe.boots";
    case D4Wardrobe::kMainHand:
        return "d4_wardrobe.main_hand";
    case D4Wardrobe::kOffHand:
        return "d4_wardrobe.off_hand";
    case D4Wardrobe::kBludgeoning:
        return "d4_wardrobe.bludgeoning";
    case D4Wardrobe::kSlashing:
        return "d4_wardrobe.slashing";
    case D4Wardrobe::kRanged:
        return "d4_wardrobe.ranged";
    case D4Wardrobe::kDualMain:
        return "d4_wardrobe.dual_main";
    case D4Wardrobe::kDualOff:
        return "d4_wardrobe.dual_off";
    case D4Wardrobe::kBack:
        return "d4_wardrobe.back";
    case D4Wardrobe::kBarding:
        return "d4_wardrobe.barding";
    default:
        return "d4_wardrobe.trophy";
    }
}

/// The tab of a player's slot: armour, weapons, the back.
i32 TabOf(const Slot& slot) {
    return slot.weapon ? 1 : slot.id == D4Wardrobe::kBack ? 2 : 0;
}

const char* WornName(const Cell& cell) {
    return cell.id < 0 ? i18n::tr("d4_wardrobe.none") : D4CellName(cell).c_str();
}

} // namespace

void D4InventoryPanel::Build(D4Wardrobe& wardrobe) {
    if (!ui::BeginSidePanel(ctx_.app, Workspace::Preview, i18n::tr("d4_wardrobe.title"))) {
        ImGui::End();
        return;
    }
    D4WardrobeState& state = *ctx_.app.Documents().ActiveState().d4Wardrobe;
    const std::vector<Slot> slots = wardrobe.Slots();
    if (slots.empty()) {
        ImGui::End();
        return;
    }
    auto at = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.id == state.slot; });
    // Another character may lack the slot: the first of armour is every one's.
    if (at == slots.end()) {
        at = std::find_if(slots.begin(), slots.end(), [](const Slot& s) { return s.id == D4Wardrobe::kChest; });
        at = at == slots.end() ? slots.begin() : at;
        state.slot = at->id;
    }
    BuildTools(wardrobe, state);
    BuildOutfits(wardrobe);
    const bool read = D4LooksRead(wardrobe);
    BuildSlots(wardrobe, state, slots);
    if (read)
        BuildLooks(wardrobe, state, *at);
    BuildWorn(wardrobe, *at);
    ImGui::End();
}

void D4InventoryPanel::BuildTools(D4Wardrobe& wardrobe, const D4WardrobeState& state) {
    const auto tool = [](const char* id, ui::Icon icon, Hotkey key, bool enabled) {
        return ui::RibbonIconButton(id, icon, hotkeys::WithKeys(hotkeys::Name(key).c_str(), key).c_str(), enabled) ==
               ui::RibbonPress::Main;
    };
    if (tool("##d4undo", ui::Icon::Undo, Hotkey::Undo, wardrobe.CanUndo()))
        wardrobe.Undo();
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    if (tool("##d4redo", ui::Icon::Redo, Hotkey::Redo, wardrobe.CanRedo()))
        wardrobe.Redo();
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    D4FollowButton(ctx_, wardrobe, state.slot);
    ImGui::SameLine();
    // The class's plain outfits go by number: the game keeps their names as hashes.
    const char* undress = i18n::tr("d4_wardrobe.undress");
    const f32 off = ImGui::CalcTextSize(undress).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    if (const usize tiers = wardrobe.TierCount(); tiers > 0) {
        ImGui::SetNextItemWidth(
            std::max(ImGui::GetContentRegionAvail().x - off - ImGui::GetStyle().ItemSpacing.x, off));
        if (ImGui::BeginCombo("##d4tier", i18n::tr("d4_wardrobe.plain"))) {
            for (usize t = 0; t < tiers; ++t) {
                char label[96];
                std::snprintf(label, sizeof(label), i18n::tr("d4_wardrobe.plain.entry"), static_cast<int>(t + 1));
                ImGui::PushID(static_cast<int>(t));
                if (ImGui::Selectable(label))
                    wardrobe.WearTier(t);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("d4_wardrobe.plain.tip"));
        ImGui::SameLine();
    }
    if (ImGui::Button(undress))
        wardrobe.Undress();
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("d4_wardrobe.undress.tip"));
}

// ---- Saved outfits ---------------------------------------------------------------

void D4InventoryPanel::BuildOutfits(D4Wardrobe& wardrobe) {
    if (!ui::Section("d4_wardrobe.outfits", ui::Icon::None))
        return;
    const std::vector<Cell>& saved = wardrobe.Presets();
    const f32 side = D4LookCell(ImGui::GetContentRegionAvail().x).x;
    ui::IconGridSpec grid;
    grid.id = "##d4outfits";
    grid.count = static_cast<i32>(saved.size()) + 1;
    grid.cell = ImVec2(side, side);
    // The empty cell last, where the next one goes.
    grid.at = [&](i32 i) {
        if (i == static_cast<i32>(saved.size())) {
            ui::GridCell add;
            add.icon = ui::Icon::Add;
            return add;
        }
        const Cell& outfit = saved[static_cast<usize>(i)];
        ui::GridCell cell = D4GridCell(icons_, outfit, D4Wardrobe::kNoneIcon);
        cell.frame = 0;
        cell.text = outfit.name.c_str();
        return cell;
    };
    bool menu = false;
    grid.tip = [&](i32 i) {
        if (i == static_cast<i32>(saved.size())) {
            ui::Tooltip(i18n::tr("d4_wardrobe.outfits.save.tip"));
            return;
        }
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            outfit_ = saved[static_cast<usize>(i)].name;
            menu = true;
        }
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(saved[static_cast<usize>(i)].name.c_str());
        ImGui::TextDisabled("%s", i18n::tr("d4_wardrobe.outfits.tip"));
        ImGui::EndTooltip();
    };
    const f32 room = ImGui::GetContentRegionAvail().x;
    constexpr f32 kMostRows = 2.4f;
    const bool box = static_cast<f32>(ui::IconGridRows(grid.count, side, room)) > kMostRows;
    if (box)
        ImGui::BeginChild("##d4outfitbox", ImVec2(0.0f, ui::IconGridHeight(side, kMostRows)));
    const i32 picked = ui::IconGrid(grid);
    if (box)
        ImGui::EndChild();
    if (picked == static_cast<i32>(saved.size())) {
        outfit_.clear();
        name_.clear();
        ImGui::OpenPopup("##d4name");
    } else if (picked >= 0) {
        wardrobe.LoadPreset(std::string(saved[static_cast<usize>(picked)].name));
    }
    if (menu)
        ImGui::OpenPopup("##d4outfit");
    BuildOutfitMenus(wardrobe);
}

void D4InventoryPanel::BuildOutfitMenus(D4Wardrobe& wardrobe) {
    bool rename = false;
    if (ImGui::BeginPopup("##d4outfit")) {
        ImGui::TextDisabled("%s", outfit_.c_str());
        ImGui::Separator();
        rename = ImGui::MenuItem(i18n::tr("d4_wardrobe.outfits.rename"));
        if (ImGui::MenuItem(i18n::tr("d4_wardrobe.outfits.replace")))
            wardrobe.SavePreset(outfit_);
        if (ImGui::MenuItem(i18n::tr("d4_wardrobe.outfits.delete")))
            wardrobe.RemovePreset(outfit_);
        ImGui::EndPopup();
    }
    if (rename) {
        name_ = outfit_;
        ImGui::OpenPopup("##d4name");
    }
    // A new outfit's name, or another for `outfit_`.
    if (!ImGui::BeginPopup("##d4name"))
        return;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
    const bool entered = ImGui::InputTextWithHint("##name", i18n::tr("d4_wardrobe.outfits.name"), &name_,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    const bool named = name_.find_first_not_of(' ') != std::string::npos;
    const std::vector<Cell>& saved = wardrobe.Presets();
    const bool taken = name_ != outfit_ && std::any_of(saved.begin(), saved.end(),
                                                       [&](const Cell& c) { return c.name == name_; });
    // A new one may take the place of one of its name; a renamed one may not.
    const bool allowed = named && (outfit_.empty() || !taken);
    ImGui::SameLine();
    ImGui::BeginDisabled(!allowed);
    const char* verb = !outfit_.empty() ? "d4_wardrobe.outfits.rename"
                       : taken          ? "d4_wardrobe.outfits.replace"
                                        : "app.save";
    const bool pressed = ImGui::Button(i18n::tr(verb));
    ImGui::EndDisabled();
    if (allowed && (pressed || entered)) {
        if (outfit_.empty())
            wardrobe.SavePreset(name_);
        else if (name_ != outfit_)
            wardrobe.RenamePreset(outfit_, name_);
        ImGui::CloseCurrentPopup();
    }
    if (taken)
        ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.outfits.taken"), ImGui::GetFontSize() * 18.0f);
    ImGui::EndPopup();
}

// ---- Slots and looks -------------------------------------------------------------

void D4InventoryPanel::BuildSlots(D4Wardrobe& wardrobe, D4WardrobeState& state, const std::vector<Slot>& slots) {
    const auto at = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.id == state.slot; });
    const bool player = wardrobe.Who() == D4Wardrobe::Kind::Player;
    const i32 tab = TabOf(*at);
    const auto pick = [&](const Slot& slot) {
        state.slot = slot.id;
        D4FollowChoice(ctx_, wardrobe, slot.id);
    };
    if (player) {
        static constexpr const char* kTabs[] = {"d4_wardrobe.tab.armour", "d4_wardrobe.tab.weapons",
                                                "d4_wardrobe.tab.back"};
        const f32 gap = ImGui::GetStyle().ItemSpacing.x;
        const f32 each = std::floor((ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f);
        for (i32 t = 0; t < 3; ++t) {
            if (t > 0)
                ImGui::SameLine();
            ImGui::PushID(t);
            if (ui::SoftButton(i18n::tr(kTabs[t]), ImVec2(each, 0.0f), t == tab) && t != tab) {
                // What it wears there, else its first.
                const auto first = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return TabOf(s) == t; });
                const auto worn = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) {
                    return TabOf(s) == t && s.worn.id >= 0;
                });
                if (worn != slots.end() || first != slots.end())
                    pick(worn != slots.end() ? *worn : *first);
            }
            ImGui::PopID();
        }
    }
    std::vector<const Slot*> shown;
    for (const Slot& s : slots)
        if (!player || TabOf(s) == tab)
            shown.push_back(&s);
    ui::IconGridSpec grid;
    grid.id = "##d4slots";
    grid.count = static_cast<i32>(shown.size());
    grid.chosen = static_cast<i32>(std::find(shown.begin(), shown.end(), &*at) - shown.begin());
    grid.cell = D4LookCell(ImGui::GetContentRegionAvail().x);
    grid.at = [&](i32 i) { return D4GridCell(icons_, shown[static_cast<usize>(i)]->worn, shown[static_cast<usize>(i)]->glyph); };
    grid.tip = [&](i32 i) {
        const Slot& s = *shown[static_cast<usize>(i)];
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(
            i18n::Formatted("app.label_value", i18n::tr(SlotKey(s.id)), WornName(s.worn)).c_str());
        if (s.dye.id >= 0)
            ImGui::TextDisabled(
                "%s", i18n::Formatted("app.label_value", i18n::tr("d4_wardrobe.pigment"), D4CellName(s.dye)).c_str());
        if (s.drawn && s.worn.id >= 0)
            ImGui::TextDisabled("%s", i18n::tr("d4_wardrobe.in_hand"));
        ImGui::EndTooltip();
    };
    if (const i32 picked = ui::IconGrid(grid); picked >= 0 && picked != grid.chosen)
        pick(*shown[static_cast<usize>(picked)]);
}

void D4InventoryPanel::BuildSources(D4WardrobeState& state) {
    const u32 all = D4Wardrobe::kAllOrigins;
    const char* label = i18n::tr("d4_wardrobe.sources");
    if (ui::SoftButton(label, ImVec2(0.0f, 0.0f), (state.origins & all) != all))
        ImGui::OpenPopup("##d4sources");
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("d4_wardrobe.sources.tip"));
    if (!ImGui::BeginPopup("##d4sources"))
        return;
    if (ImGui::Selectable(i18n::tr("d4_wardrobe.sources.all"), false, ImGuiSelectableFlags_NoAutoClosePopups))
        state.origins = all;
    ImGui::Separator();
    for (usize o = 0; o < D4Wardrobe::kOrigins; ++o) {
        u32 on = state.origins & all;
        if (ImGui::CheckboxFlags(i18n::tr(D4OriginKey(static_cast<D4Wardrobe::Origin>(o))), &on, 1u << o))
            state.origins = on;
    }
    ImGui::EndPopup();
}

void D4InventoryPanel::BuildLooks(D4Wardrobe& wardrobe, D4WardrobeState& state, const Slot& slot) {
    const u32 origins = state.origins & D4Wardrobe::kAllOrigins;
    const std::vector<Cell>& looks = wardrobe.Looks(slot.id, state.search, origins);
    const bool filtered = !state.search.empty() || origins != D4Wardrobe::kAllOrigins;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(i18n::tr(SlotKey(slot.id)));
    ImGui::SameLine();
    char count[96];
    std::snprintf(count, sizeof(count), i18n::tr("d4_wardrobe.looks"), static_cast<int>(looks.size()));
    ImGui::TextDisabled("%s", count);

    const f32 sources = ImGui::CalcTextSize(i18n::tr("d4_wardrobe.sources")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(
        std::max(ImGui::GetContentRegionAvail().x - sources - ImGui::GetStyle().ItemSpacing.x, sources));
    ImGui::InputTextWithHint("##d4search", i18n::tr("d4_wardrobe.search"), &state.search);
    ImGui::SameLine();
    BuildSources(state);

    ui::IconGridSpec grid;
    grid.id = "##d4looks";
    // None first, unless a search is after something.
    const i32 none = filtered ? 0 : 1;
    grid.count = static_cast<i32>(looks.size()) + none;
    const auto worn = std::find_if(looks.begin(), looks.end(), [&](const Cell& c) { return c.id == slot.look; });
    grid.chosen = slot.worn.id < 0 ? (none != 0 ? 0 : -1)
                  : slot.look >= 0 && worn != looks.end() ? static_cast<i32>(worn - looks.begin()) + none
                                                          : -1;
    grid.cell = D4LookCell(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize);
    grid.at = [&](i32 i) {
        return i < none ? D4NoneCell(icons_) : D4GridCell(icons_, looks[static_cast<usize>(i - none)], slot.glyph);
    };
    grid.tip = [&](i32 i) {
        if (i < none)
            ui::Tooltip(i18n::tr("d4_wardrobe.none"));
        else
            D4CellTip(looks[static_cast<usize>(i - none)], D4CellName(looks[static_cast<usize>(i - none)]).c_str());
    };
    // What is worn stays in sight under the list, which takes the rest.
    const f32 height = std::max(ImGui::GetContentRegionAvail().y - worn_ - ImGui::GetStyle().ItemSpacing.y,
                                ui::IconGridHeight(grid.cell.y, 2.4f));
    i32 picked = -1;
    if (ImGui::BeginChild("##d4lookbox", ImVec2(0.0f, height))) {
        std::string list = wardrobe.Female() ? "f" : "m";
        for (const i32 part : {wardrobe.Class(), slot.id, static_cast<i32>(origins)})
            list += "," + std::to_string(part);
        list += "," + state.search;
        grid.reveal = list != shown_;
        shown_ = std::move(list);
        if (looks.empty() && filtered)
            ui::WrappedTextDisabled(i18n::tr("edit.list.none_found"));
        picked = ui::IconGrid(grid);
    }
    ImGui::EndChild();
    if (picked >= 0 && picked != grid.chosen)
        wardrobe.SetItem(slot.id, picked < none ? -1 : looks[static_cast<usize>(picked - none)].id);
}

// ---- What is worn ----------------------------------------------------------------

void D4InventoryPanel::BuildWorn(D4Wardrobe& wardrobe, const Slot& slot) {
    const f32 top = ImGui::GetCursorPosY();
    ImGui::Separator();
    ui::NameText(WornName(slot.worn));
    const bool player = wardrobe.Who() == D4Wardrobe::Kind::Player;
    if (slot.weapon) {
        ImGui::BeginDisabled(slot.worn.id < 0 || (slot.drawn && !wardrobe.Sheathed()));
        if (ImGui::Button(i18n::tr("d4_wardrobe.draw")))
            wardrobe.Draw(slot.id);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(i18n::tr("d4_wardrobe.draw.tip"));
        ImGui::SameLine();
        bool sheathed = wardrobe.Sheathed();
        if (ImGui::Checkbox(i18n::tr("toolbar.equip.sheathe"), &sheathed))
            wardrobe.SetSheathed(sheathed);
        ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.pigment.weapon"));
    } else if (player && slot.id != D4Wardrobe::kBack) {
        const auto set = wardrobe.SetOf(slot.id);
        const char* wear = i18n::tr("d4_wardrobe.set.wear");
        const f32 button = ImGui::CalcTextSize(wear).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::AlignTextToFramePadding();
        const std::string line = set ? i18n::Formatted("d4_wardrobe.set", set->name, set->worn, set->count)
                                     : std::string(slot.worn.id < 0 ? "" : i18n::tr("d4_wardrobe.set.none"));
        const f32 room = ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x;
        const f32 left = ImGui::GetCursorPosX();
        ImGui::TextDisabled("%s", ui::FitName(line, room).c_str());
        if (set && ImGui::IsItemHovered())
            ui::Tooltip(line.c_str());
        ImGui::SameLine(left + std::max(room, 0.0f) + ImGui::GetStyle().ItemSpacing.x);
        ImGui::BeginDisabled(!set || set->worn == set->count);
        if (ImGui::Button(wear))
            wardrobe.WearSet(slot.id);
        ImGui::EndDisabled();
    }
    if (slot.dyed)
        BuildPigments(wardrobe, slot);
    if (player && !slot.weapon) {
        bool hide = wardrobe.HideHelm();
        if (ImGui::Checkbox(i18n::tr("d4_wardrobe.hide_helm"), &hide))
            wardrobe.SetHideHelm(hide);
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("d4_wardrobe.hide_helm.tip"));
    }
    // What the worn styles lack in the game's own data: the game logs these and
    // shows the slot's plain piece instead, as this does.
    if (const std::vector<std::string> missing = wardrobe.Missing(); !missing.empty()) {
        ImGui::TextDisabled("%s", i18n::tr("d4_wardrobe.missing"));
        for (const std::string& m : missing)
            ImGui::TextDisabled("  %s", m.c_str());
    }
    worn_ = ImGui::GetCursorPosY() - top;
}

void D4InventoryPanel::BuildPigments(D4Wardrobe& wardrobe, const Slot& slot) {
    const std::vector<Cell>& pigments = wardrobe.Pigments();
    if (pigments.empty())
        return;
    const char* own = i18n::tr("d4_wardrobe.pigment.none");
    ImGui::TextUnformatted(i18n::Formatted("app.label_value", i18n::tr("d4_wardrobe.pigment"),
                                           slot.dye.id < 0 ? std::string(own) : D4CellName(slot.dye))
                               .c_str());
    const auto at = std::find_if(pigments.begin(), pigments.end(), [&](const Cell& c) { return c.id == slot.dye.id; });
    const f32 side = std::floor(ImGui::GetFontSize() * 1.9f);
    ui::IconGridSpec grid;
    grid.id = "##d4pigments";
    grid.count = static_cast<i32>(pigments.size()) + 1;
    grid.chosen = slot.dye.id < 0 ? 0 : at != pigments.end() ? static_cast<i32>(at - pigments.begin()) + 1 : -1;
    grid.cell = ImVec2(side, side);
    grid.at = [&](i32 i) { return i == 0 ? D4NoneCell(icons_) : D4GridCell(icons_, pigments[static_cast<usize>(i - 1)]); };
    grid.tip = [&](i32 i) {
        if (i == 0)
            ui::Tooltip(own);
        else
            D4CellTip(pigments[static_cast<usize>(i - 1)], D4CellName(pigments[static_cast<usize>(i - 1)]).c_str());
    };
    ImGui::BeginDisabled(slot.worn.id < 0);
    if (const i32 picked = ui::IconGrid(grid); picked >= 0 && picked != grid.chosen)
        wardrobe.SetDye(slot.id, picked == 0 ? -1 : pigments[static_cast<usize>(picked - 1)].id);
    if (wardrobe.Who() == D4Wardrobe::Kind::Player) {
        if (ImGui::Button(i18n::tr("d4_wardrobe.pigment.all")))
            wardrobe.DyeAll(slot.dye.id);
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("d4_wardrobe.pigment.all.tip"));
        ImGui::SameLine();
    }
    ImGui::EndDisabled();
}

} // namespace whiteout::flakes

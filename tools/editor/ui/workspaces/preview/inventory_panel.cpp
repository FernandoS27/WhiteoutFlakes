#include "ui/workspaces/preview/inventory_panel.h"

#include "app/viewer_app.h"
#include "documents/wardrobe_state.h"
#include "imgui_palette.h"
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
#include "ui/workspaces/preview/wardrobe_kit.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace whiteout::flakes {

namespace {

using Cell = Wardrobe::Cell;
using Slot = Wardrobe::Slot;
using hotkeys::Hotkey;

const char* WornName(const Cell& cell) {
    return cell.id < 0 ? i18n::tr("wardrobe.none") : WardrobeName(cell).c_str();
}

/// How wide a button of the word @p label is.
f32 ButtonWidth(const char* label) {
    return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

/// The next item beside the last one where a line has the room for its @p width.
void BesideIfFits(f32 width) {
    const f32 end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= end)
        ImGui::SameLine();
}

u32 KindsOf(const Wardrobe::Traits& has) {
    return (1u << has.kinds.size()) - 1;
}

/// Whether its slots are parted: a mount has too few.
bool Tabbed(const Wardrobe& wardrobe) {
    return wardrobe.Has().tabs[0] != nullptr && wardrobe.Who() == Wardrobe::Kind::Player;
}

} // namespace

void InventoryPanel::Build(Wardrobe& wardrobe, ui::IconCache& icons) {
    icons_ = &icons;
    if (!ui::BeginSidePanel(ctx_.app, Workspace::Preview, i18n::tr("wardrobe.title"))) {
        ImGui::End();
        return;
    }
    WardrobeView& view = WardrobeViewOf(ctx_.app);
    const std::vector<Slot> slots = wardrobe.Slots();
    if (slots.empty()) {
        ImGui::End();
        return;
    }
    auto at = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.id == view.slot; });
    // Another character may lack the slot: the first of armour is every one's.
    if (at == slots.end()) {
        at = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.id == wardrobe.Has().firstSlot; });
        at = at == slots.end() ? slots.begin() : at;
        view.slot = at->id;
    }
    if (wardrobe.Has().who)
        WardrobeWho(ctx_, icons, wardrobe, false);
    BuildTools(wardrobe, view);
    BuildOutfits(wardrobe);
    const bool read = WardrobeRead(wardrobe);
    BuildTabs(wardrobe, view, slots);
    if (view.sets && wardrobe.Has().setsTab) {
        if (read)
            sets_.Build(wardrobe, view, icons);
        ImGui::End();
        return;
    }
    BuildSlots(wardrobe, view, slots);
    if (read)
        BuildLooks(wardrobe, view, *at);
    BuildWorn(wardrobe, *at);
    ImGui::End();
}

void InventoryPanel::BuildTools(Wardrobe& wardrobe, const WardrobeView& view) {
    const Wardrobe::Traits& has = wardrobe.Has();
    const auto tool = [](const char* id, ui::Icon icon, Hotkey key, bool enabled) {
        return ui::RibbonIconButton(id, icon, hotkeys::WithKeys(hotkeys::Name(key).c_str(), key).c_str(), enabled) ==
               ui::RibbonPress::Main;
    };
    if (tool("##undo", ui::Icon::Undo, Hotkey::Undo, wardrobe.CanUndo()))
        wardrobe.Undo();
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    if (tool("##redo", ui::Icon::Redo, Hotkey::Redo, wardrobe.CanRedo()))
        wardrobe.Redo();
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    WardrobeFollowButton(ctx_, wardrobe, view.slot);
    ImGui::SameLine();
    const char* undress = i18n::tr("wardrobe.undress");
    const f32 off = ButtonWidth(undress);
    if (const std::vector<std::string> bundles = has.bundles ? wardrobe.Bundles() : std::vector<std::string>{};
        !bundles.empty()) {
        ImGui::SetNextItemWidth(
            std::max(ImGui::GetContentRegionAvail().x - off - ImGui::GetStyle().ItemSpacing.x, off));
        if (ImGui::BeginCombo("##bundles", i18n::tr(has.bundles))) {
            for (usize b = 0; b < bundles.size(); ++b) {
                ImGui::PushID(static_cast<int>(b));
                if (ImGui::Selectable(bundles[b].c_str()))
                    wardrobe.WearBundle(b);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (has.bundlesTip && ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr(has.bundlesTip));
        ImGui::SameLine();
    }
    if (ImGui::Button(undress))
        wardrobe.Undress();
    if (has.undressTip && ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr(has.undressTip));
    if (has.copyTip && has.pasteTip)
        BuildGameText(wardrobe);
}

// The outfit as the game copies and pastes one.
void InventoryPanel::BuildGameText(Wardrobe& wardrobe) {
    const Wardrobe::Traits& has = wardrobe.Has();
    ImGui::SameLine();
    if (ui::RibbonIconButton("##copyoutfit", ui::Icon::Copy, i18n::tr(has.copyTip)) == ui::RibbonPress::Main) {
        ImGui::SetClipboardText(wardrobe.GameText().c_str());
        refused_ = nullptr;
    }
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    if (ui::RibbonIconButton("##pasteoutfit", ui::Icon::Paste, i18n::tr(has.pasteTip)) == ui::RibbonPress::Main) {
        const char* text = ImGui::GetClipboardText();
        std::vector<std::string> issues;
        refused_ = !text || !wardrobe.SetGameText(text, issues) ? "wow_wardrobe.paste.none"
                   : !issues.empty()                            ? "wow_wardrobe.paste.some"
                                                                : nullptr;
    }
    ui::RefusedUnder(refused_);
}

// ---- Saved outfits ---------------------------------------------------------------

void InventoryPanel::BuildOutfits(Wardrobe& wardrobe) {
    if (!ui::Section("wardrobe.outfits", ui::Icon::None))
        return;
    const std::vector<Cell>& saved = wardrobe.Presets();
    // Wide enough for their names.
    const f32 side = ui::IconGridSide(ImGui::GetFontSize() * 4.2f, 5, ImGui::GetContentRegionAvail().x);
    ui::IconGridSpec grid;
    grid.id = "##outfits";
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
        ui::GridCell cell = WardrobeCell(*icons_, outfit, wardrobe.Has().noneIcon);
        cell.frame = 0;
        cell.text = outfit.name.c_str();
        return cell;
    };
    bool menu = false;
    grid.tip = [&](i32 i) {
        if (i == static_cast<i32>(saved.size())) {
            ui::Tooltip(i18n::tr(wardrobe.Has().saveTip));
            return;
        }
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            outfit_ = saved[static_cast<usize>(i)].name;
            menu = true;
        }
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(saved[static_cast<usize>(i)].name.c_str());
        ImGui::TextDisabled("%s", i18n::tr("wardrobe.outfits.tip"));
        ImGui::EndTooltip();
    };
    const f32 room = ImGui::GetContentRegionAvail().x;
    constexpr f32 kMostRows = 2.4f;
    const bool box = static_cast<f32>(ui::IconGridRows(grid.count, side, room)) > kMostRows;
    if (box)
        ImGui::BeginChild("##outfitbox", ImVec2(0.0f, ui::IconGridHeight(side, kMostRows)));
    const i32 picked = ui::IconGrid(grid);
    if (box)
        ImGui::EndChild();
    if (picked == static_cast<i32>(saved.size())) {
        outfit_.clear();
        name_.clear();
        ImGui::OpenPopup("##outfitname");
    } else if (picked >= 0) {
        wardrobe.LoadPreset(std::string(saved[static_cast<usize>(picked)].name));
    }
    if (menu)
        ImGui::OpenPopup("##outfit");
    BuildOutfitMenus(wardrobe);
}

void InventoryPanel::BuildOutfitMenus(Wardrobe& wardrobe) {
    bool rename = false;
    if (ImGui::BeginPopup("##outfit")) {
        ImGui::TextDisabled("%s", outfit_.c_str());
        ImGui::Separator();
        rename = ImGui::MenuItem(i18n::tr("wardrobe.outfits.rename"));
        if (ImGui::MenuItem(i18n::tr("wardrobe.outfits.replace")))
            wardrobe.SavePreset(outfit_);
        if (ImGui::MenuItem(i18n::tr("wardrobe.outfits.delete")))
            wardrobe.RemovePreset(outfit_);
        ImGui::EndPopup();
    }
    if (rename) {
        name_ = outfit_;
        ImGui::OpenPopup("##outfitname");
    }
    // A new outfit's name, or another for `outfit_`.
    if (!ImGui::BeginPopup("##outfitname"))
        return;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
    const bool entered = ImGui::InputTextWithHint("##name", i18n::tr("wardrobe.outfits.name"), &name_,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    const bool named = name_.find_first_not_of(' ') != std::string::npos;
    const std::vector<Cell>& saved = wardrobe.Presets();
    const bool taken = name_ != outfit_ && std::any_of(saved.begin(), saved.end(),
                                                       [&](const Cell& c) { return c.name == name_; });
    // A new one may take the place of one of its name; a renamed one may not.
    const bool allowed = named && (outfit_.empty() || !taken);
    ImGui::SameLine();
    ImGui::BeginDisabled(!allowed);
    const char* verb = !outfit_.empty() ? "wardrobe.outfits.rename"
                       : taken          ? "wardrobe.outfits.replace"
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
        ui::WrappedTextDisabled(i18n::tr("wardrobe.outfits.taken"), ImGui::GetFontSize() * 18.0f);
    ImGui::EndPopup();
}

// ---- Slots and looks -------------------------------------------------------------

void InventoryPanel::BuildTabs(const Wardrobe& wardrobe, WardrobeView& view, const std::vector<Slot>& slots) {
    if (!Tabbed(wardrobe))
        return;
    const Wardrobe::Traits& has = wardrobe.Has();
    std::vector<const char*> tabs;
    std::copy_if(has.tabs.begin(), has.tabs.end(), std::back_inserter(tabs), [](const char* t) { return t; });
    const i32 sets = has.setsTab ? static_cast<i32>(tabs.size()) : -1;
    if (has.setsTab)
        tabs.push_back(has.setsTab);
    const auto at = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.id == view.slot; });
    const i32 t = WardrobeSegments("##tabs", tabs.data(), static_cast<i32>(tabs.size()),
                                   view.sets && sets >= 0 ? sets : at->tab, ImGui::GetContentRegionAvail().x);
    if (t < 0)
        return;
    view.sets = t == sets;
    if (view.sets) {
        WardrobeFollow(ctx_, wardrobe, Wardrobe::kNoSlot);
        return;
    }
    // What it wears there, else its first.
    const auto first = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.tab == t; });
    const auto worn =
        std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.tab == t && s.worn.id >= 0; });
    if (worn == slots.end() && first == slots.end())
        return;
    view.slot = worn != slots.end() ? worn->id : first->id;
    WardrobeFollow(ctx_, wardrobe, view.slot);
}

void InventoryPanel::BuildSlots(Wardrobe& wardrobe, WardrobeView& view, const std::vector<Slot>& slots) {
    const auto at = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.id == view.slot; });
    const Wardrobe::Traits& has = wardrobe.Has();
    // A slot, and beside it what goes on what is in it (Traits::colourSlots).
    struct Shown {
        const Slot* slot;
        bool colour = false;
    };
    std::vector<Shown> shown;
    for (const Slot& s : slots) {
        if (Tabbed(wardrobe) && s.tab != at->tab)
            continue;
        shown.push_back({&s});
        if (has.colourSlots && s.dyed)
            shown.push_back({&s, true});
    }
    ui::IconGridSpec grid;
    grid.id = "##slots";
    grid.count = static_cast<i32>(shown.size());
    grid.chosen = static_cast<i32>(
        std::find_if(shown.begin(), shown.end(), [&](const Shown& s) { return s.slot == &*at; }) - shown.begin());
    grid.cell = WardrobeLookSize(wardrobe, ImGui::GetContentRegionAvail().x);
    // Every place of a character in one row.
    if (const f32 width = ImGui::GetContentRegionAvail().x; has.squareLooks && ui::IconGridRows(grid.count, grid.cell.x, width) > 1)
        grid.cell.x = grid.cell.y = ui::IconGridSide(grid.cell.x, grid.count, width);
    grid.at = [&](i32 i) {
        const Slot& s = *shown[static_cast<usize>(i)].slot;
        if (shown[static_cast<usize>(i)].colour) {
            ui::GridCell colour = WardrobeCell(*icons_, s.dye, s.dyeGlyph);
            if (s.dye.id < 0 && s.dyeGlyph == 0)
                colour.text = i18n::tr(has.colour);
            return colour;
        }
        ui::GridCell cell = WardrobeCell(*icons_, s.worn, s.glyph);
        // Nothing worn, and a game that has no picture for that.
        if (s.worn.id < 0 && s.glyph == 0)
            cell.text = i18n::tr(s.key);
        return cell;
    };
    grid.tip = [&](i32 i) {
        const Slot& s = *shown[static_cast<usize>(i)].slot;
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(i18n::Formatted("app.label_value", i18n::tr(s.key), WornName(s.worn)).c_str());
        if (s.dye.id >= 0)
            ImGui::TextDisabled(
                "%s",
                i18n::Formatted("app.label_value", i18n::tr(wardrobe.Has().colour), WardrobeName(s.dye)).c_str());
        if (s.drawn && s.worn.id >= 0)
            ImGui::TextDisabled("%s", i18n::tr("d4_wardrobe.in_hand"));
        ImGui::EndTooltip();
    };
    if (const i32 picked = ui::IconGrid(grid); picked >= 0 && shown[static_cast<usize>(picked)].slot != &*at) {
        view.slot = shown[static_cast<usize>(picked)].slot->id;
        WardrobeFollow(ctx_, wardrobe, view.slot);
    }
}

void InventoryPanel::BuildKinds(const Wardrobe& wardrobe, WardrobeView& view) {
    const Wardrobe::Traits& has = wardrobe.Has();
    const u32 all = KindsOf(has);
    const u32 first = has.kindsAtFirst & all;
    u32 on = view.kinds.value_or(first) & all;
    if (ui::SoftButton(i18n::tr(has.kindsKey), ImVec2(0.0f, 0.0f), on != first))
        ImGui::OpenPopup("##kinds");
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr(has.kindsTip));
    if (!ImGui::BeginPopup("##kinds"))
        return;
    if (ImGui::Selectable(i18n::tr("wardrobe.kinds.all"), false, ImGuiSelectableFlags_NoAutoClosePopups))
        view.kinds = all;
    ImGui::Separator();
    for (usize k = 0; k < has.kinds.size(); ++k)
        if (ImGui::CheckboxFlags(i18n::tr(has.kinds[k]), &on, 1u << k))
            view.kinds = on;
    ImGui::EndPopup();
}

void InventoryPanel::BuildLooks(Wardrobe& wardrobe, WardrobeView& view, const Slot& slot) {
    const Wardrobe::Traits& has = wardrobe.Has();
    const u32 first = has.kindsAtFirst & KindsOf(has);
    const u32 kinds = slot.kinds ? view.kinds.value_or(first) & KindsOf(has) : Wardrobe::kAllKinds;
    // As the looks are listed by: the field below may change it.
    const std::string search = view.search;
    const std::vector<Cell>& looks = wardrobe.Looks(slot.id, search, kinds);
    const bool filtered = !search.empty() || (kinds & first) != first;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(i18n::tr(slot.key));
    ImGui::SameLine();
    char count[96];
    std::snprintf(count, sizeof(count), i18n::tr("wardrobe.looks"), static_cast<int>(looks.size()));
    ImGui::TextDisabled("%s", count);
    const std::string menus = WardrobeFilters(wardrobe, slot.id);

    const f32 button = slot.kinds ? ButtonWidth(i18n::tr(has.kindsKey)) + ImGui::GetStyle().ItemSpacing.x : 0.0f;
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - button, button));
    ImGui::InputTextWithHint("##search", i18n::tr("wardrobe.search"), &view.search);
    if (slot.kinds) {
        ImGui::SameLine();
        BuildKinds(wardrobe, view);
    }

    ui::IconGridSpec grid;
    grid.id = "##looks";
    // None first, unless a search is after something.
    const i32 none = filtered ? 0 : 1;
    grid.count = static_cast<i32>(looks.size()) + none;
    const auto worn = std::find_if(looks.begin(), looks.end(), [&](const Cell& c) { return c.id == slot.look; });
    grid.chosen = slot.worn.id < 0 ? (none != 0 ? 0 : -1)
                  : slot.look >= 0 && worn != looks.end() ? static_cast<i32>(worn - looks.begin()) + none
                                                          : -1;
    grid.cell = WardrobeLookSize(wardrobe, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize);
    grid.at = [&](i32 i) {
        return i < none ? WardrobeNone(*icons_, wardrobe)
                        : WardrobeCell(*icons_, looks[static_cast<usize>(i - none)], slot.glyph);
    };
    grid.tip = [&](i32 i) {
        if (i < none)
            ui::Tooltip(i18n::tr("wardrobe.none"));
        else
            WardrobeTip(wardrobe, wardrobe.Told(looks[static_cast<usize>(i - none)]),
                        WardrobeName(looks[static_cast<usize>(i - none)]).c_str());
    };
    // What is worn stays in sight under the list, which takes the rest.
    const f32 height = std::max(ImGui::GetContentRegionAvail().y - worn_ - ImGui::GetStyle().ItemSpacing.y,
                                ui::IconGridHeight(grid.cell.y, 2.4f));
    i32 picked = -1;
    if (ImGui::BeginChild("##lookbox", ImVec2(0.0f, height))) {
        std::string list = has.tip;
        list += wardrobe.Female() ? ",f" : ",m";
        for (const i32 part : {wardrobe.Class(), slot.id, static_cast<i32>(kinds)})
            list += "," + std::to_string(part);
        list += "," + menus + "," + search;
        grid.reveal = list != shown_;
        shown_ = std::move(list);
        if (grid.reveal && grid.chosen < 0)
            ImGui::SetScrollY(0.0f);
        if (looks.empty() && filtered)
            ui::WrappedTextDisabled(i18n::tr("edit.list.none_found"));
        picked = ui::IconGrid(grid);
    }
    ImGui::EndChild();
    if (picked >= 0 && picked != grid.chosen)
        wardrobe.SetItem(slot.id, picked < none ? -1 : looks[static_cast<usize>(picked - none)].id);
}

// ---- What is worn ----------------------------------------------------------------

void InventoryPanel::BuildWorn(Wardrobe& wardrobe, const Slot& slot) {
    const Wardrobe::Traits& has = wardrobe.Has();
    const f32 top = ImGui::GetCursorPosY();
    ImGui::Separator();
    if (const ImU32 ink = has.told ? WardrobeInk(slot.worn.quality) : 0; ink != 0 && slot.worn.id >= 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ink));
        ui::NameText(WornName(slot.worn));
        ImGui::PopStyleColor();
    } else {
        ui::NameText(WornName(slot.worn));
    }
    if (has.saysKind && slot.kinds && slot.worn.id >= 0) {
        const ImU32 ink = WardrobeInk(slot.worn.quality);
        const std::string& note = slot.worn.note;
        const char* kind = slot.worn.kind < has.kinds.size() ? i18n::tr(has.kinds[slot.worn.kind]) : "";
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, ink != 0 && note.empty() ? ink : ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(note.empty() ? kind : note.c_str());
        ImGui::PopStyleColor();
    }
    if (slot.weapon && has.arms) {
        ImGui::BeginDisabled(slot.worn.id < 0 || (slot.drawn && !wardrobe.Sheathed()));
        if (ImGui::Button(i18n::tr("d4_wardrobe.draw")))
            wardrobe.Draw(slot.id);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(i18n::tr("d4_wardrobe.draw.tip"));
        ImGui::SameLine();
        bool sheathed = wardrobe.Sheathed();
        if (ImGui::Checkbox(i18n::tr("wardrobe.sheathe"), &sheathed))
            wardrobe.SetSheathed(sheathed);
    } else {
        BuildSet(wardrobe, slot);
    }
    if (has.told && slot.worn.id >= 0)
        BuildTold(wardrobe, slot);
    if (slot.dyed)
        BuildColours(wardrobe, slot);
    else if (slot.weapon && has.weaponUncoloured)
        ui::WrappedTextDisabled(i18n::tr(has.weaponUncoloured));
    if (has.hideHelm && wardrobe.Who() == Wardrobe::Kind::Player && !slot.weapon) {
        bool hide = wardrobe.HideHelm();
        if (ImGui::Checkbox(i18n::tr("d4_wardrobe.hide_helm"), &hide))
            wardrobe.SetHideHelm(hide);
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("d4_wardrobe.hide_helm.tip"));
    }
    BuildOptions(wardrobe, slot, false, slot.dyed && has.colourAllTip && !has.hideHelm);
    // What the worn styles lack in the game's own data: the game logs these and
    // shows the slot's plain piece instead, as this does.
    if (const std::vector<std::string> missing = wardrobe.Missing(); !missing.empty()) {
        ImGui::TextDisabled("%s", i18n::tr("d4_wardrobe.missing"));
        for (const std::string& m : missing)
            ImGui::TextDisabled("  %s", m.c_str());
    }
    BuildOptions(wardrobe, slot, true, false);
    worn_ = ImGui::GetCursorPosY() - top;
}

void InventoryPanel::BuildSet(Wardrobe& wardrobe, const Slot& slot) {
    if (wardrobe.Who() != Wardrobe::Kind::Player || !slot.inSets)
        return;
    const auto set = wardrobe.SetOf(slot.id);
    const char* wear = i18n::tr("wardrobe.set.wear");
    const f32 button = ButtonWidth(wear);
    ImGui::AlignTextToFramePadding();
    const std::string line = set ? i18n::Formatted("wardrobe.set", set->name, set->worn, set->count)
                                 : std::string(slot.worn.id < 0 ? "" : i18n::tr("wardrobe.set.none"));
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

void InventoryPanel::BuildTold(Wardrobe& wardrobe, const Slot& slot) {
    for (const std::string& fact : slot.worn.facts)
        ImGui::TextDisabled("%s", ui::FitName(fact, ImGui::GetContentRegionAvail().x).c_str());
    if (!slot.worn.also.empty()) {
        std::string line;
        for (const std::string& name : slot.worn.also)
            line += (line.empty() ? "" : ", ") + name;
        line = i18n::Formatted("app.label_value", i18n::tr("wardrobe.also"), line);
        ImGui::TextDisabled("%s", ui::FitName(line, ImGui::GetContentRegionAvail().x).c_str());
        if (ImGui::IsItemHovered())
            WardrobeTip(wardrobe, slot.worn, WornName(slot.worn));
    }
    if (const i32 to = WardrobeVersions(wardrobe, *icons_, wardrobe.Versions(slot.id), slot.worn.id); to >= 0)
        wardrobe.SetItem(slot.id, to);
}

void InventoryPanel::BuildColours(Wardrobe& wardrobe, const Slot& slot) {
    const Wardrobe::Traits& has = wardrobe.Has();
    const std::vector<Cell>& colours = wardrobe.Colours(slot.id);
    if (colours.empty())
        return;
    const char* own = i18n::tr(has.colourSlots ? "wardrobe.none" : "wardrobe.colour.own");
    ImGui::TextUnformatted(i18n::Formatted("app.label_value", i18n::tr(has.colour),
                                           slot.dye.id < 0 ? std::string(own) : WardrobeName(slot.dye))
                               .c_str());
    const auto at = std::find_if(colours.begin(), colours.end(), [&](const Cell& c) { return c.id == slot.dye.id; });
    const f32 side = std::floor(ImGui::GetFontSize() * 1.9f);
    ui::IconGridSpec grid;
    grid.id = "##colours";
    grid.count = static_cast<i32>(colours.size()) + 1;
    grid.chosen = slot.dye.id < 0 ? 0 : at != colours.end() ? static_cast<i32>(at - colours.begin()) + 1 : -1;
    grid.cell = ImVec2(side, side);
    grid.at = [&](i32 i) {
        return i == 0 ? WardrobeNone(*icons_, wardrobe) : WardrobeCell(*icons_, colours[static_cast<usize>(i - 1)]);
    };
    grid.tip = [&](i32 i) {
        if (i == 0)
            ui::Tooltip(own);
        else
            WardrobeTip(wardrobe, colours[static_cast<usize>(i - 1)],
                        WardrobeName(colours[static_cast<usize>(i - 1)]).c_str());
    };
    ImGui::BeginDisabled(slot.worn.id < 0);
    // As many as a list of looks scroll in a box of their own.
    constexpr f32 kMostRows = 2.4f;
    const bool box = has.colourSlots &&
                     static_cast<f32>(ui::IconGridRows(grid.count, side, ImGui::GetContentRegionAvail().x)) > kMostRows;
    if (box) {
        ImGui::BeginChild("##colourbox", ImVec2(0.0f, ui::IconGridHeight(side, kMostRows)));
        grid.reveal = ImGui::IsWindowAppearing();
    }
    const i32 picked = ui::IconGrid(grid);
    if (box)
        ImGui::EndChild();
    if (picked >= 0 && picked != grid.chosen)
        wardrobe.SetDye(slot.id, picked == 0 ? -1 : colours[static_cast<usize>(picked - 1)].id);
    if (wardrobe.Who() == Wardrobe::Kind::Player && has.colourAllTip) {
        if (ImGui::Button(i18n::tr("wardrobe.colour.all")))
            wardrobe.DyeAll(slot.dye.id);
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr(has.colourAllTip));
        if (has.hideHelm)
            ImGui::SameLine();
    }
    ImGui::EndDisabled();
}

void InventoryPanel::BuildOptions(Wardrobe& wardrobe, const Slot& slot, bool more, bool beside) {
    std::vector<Wardrobe::Option> options = wardrobe.Options();
    std::erase_if(options, [&](const auto& o) { return o.slots != ~0u && (o.slots >> slot.id & 1u) == 0; });
    if (std::none_of(options.begin(), options.end(), [&](const auto& o) { return o.more == more; }))
        return;
    if (more && !ui::Section("wardrobe.more", ui::Icon::None, false))
        return;
    const ImGuiStyle& style = ImGui::GetStyle();
    for (const Wardrobe::Option& option : options) {
        if (option.more != more)
            continue;
        ImGui::PushID(option.id);
        const f32 label = ImGui::CalcTextSize(option.label.c_str()).x;
        if (option.names.empty()) {
            if (beside)
                BesideIfFits(ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + label);
            bool on = option.now != 0;
            if (ImGui::Checkbox(option.label.c_str(), &on))
                wardrobe.SetOption(option.id, on ? 1 : 0);
        } else if (option.beside) {
            ImGui::BeginGroup();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(option.label.c_str());
            ImGui::SameLine();
            std::vector<const char*> names;
            for (const std::string& name : option.names)
                names.push_back(name.c_str());
            if (const i32 to = WardrobeSegments("##option", names.data(), static_cast<i32>(names.size()), option.now,
                                                ImGui::GetContentRegionAvail().x, /*translated=*/true, option.offered);
                to >= 0)
                wardrobe.SetOption(option.id, to);
            ImGui::EndGroup();
        } else {
            const f32 combo = ImGui::GetFontSize() * 11.5f;
            if (beside)
                BesideIfFits(label + style.ItemSpacing.x + combo);
            ImGui::BeginGroup();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(option.label.c_str());
            ImGui::SameLine();
            const usize now = std::min(static_cast<usize>(std::max(option.now, 0)), option.names.size() - 1);
            ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, combo));
            if (ImGui::BeginCombo("##option", option.names[now].c_str())) {
                for (usize n = 0; n < option.names.size(); ++n) {
                    ImGui::PushID(static_cast<int>(n));
                    if (ImGui::Selectable(option.names[n].c_str(), n == now) && n != now)
                        wardrobe.SetOption(option.id, static_cast<i32>(n));
                    if (n == now)
                        ImGui::SetItemDefaultFocus();
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::EndGroup();
        }
        if (!option.tip.empty() && ImGui::IsItemHovered())
            ui::Tooltip(option.tip.c_str());
        beside = !more;
        ImGui::PopID();
    }
}

} // namespace whiteout::flakes

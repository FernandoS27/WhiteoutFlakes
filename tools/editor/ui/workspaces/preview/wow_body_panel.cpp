#include "ui/workspaces/preview/wow_body_panel.h"

#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/icon_cache.h"
#include "ui/icon_grid.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/preview/body_panel.h"
#include "ui/workspaces/preview/wardrobe_kit.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

using BodyOption = WowWardrobe::BodyOption;
using Cell = Wardrobe::Cell;

/// How the choices of an option are told apart.
enum class Shown : u8 { Colours, Names, Numbers };

Shown ShownBy(const BodyOption& option) {
    if (std::any_of(option.choices.begin(), option.choices.end(), [](const Cell& c) { return c.swatches > 0; }))
        return Shown::Colours;
    return std::any_of(option.choices.begin(), option.choices.end(), [](const Cell& c) { return !c.name.empty(); })
               ? Shown::Names
               : Shown::Numbers;
}

} // namespace

void WowBodyPanel::Build(WowWardrobe& wardrobe) {
    if (ui::BeginLeftPanel(ctx_.app, i18n::tr("wow_wardrobe.body"), 0, ui::LeftPanel::Body) && WardrobeRead(wardrobe)) {
        BuildWho(wardrobe);
        BuildForms(wardrobe);
        const std::vector<WowWardrobe::Group> groups = wardrobe.Groups();
        BuildGroups(groups, wardrobe);
        // A choice made below makes the list anew.
        const std::vector<BodyOption> options = wardrobe.BodyOptions();
        u32 last = 0;
        for (const BodyOption& option : options) {
            const bool first = option.group != last;
            last = option.group;
            if (go_ && first && option.group == group_) {
                ImGui::SetScrollHereY(0.0f);
                go_ = false;
            }
            const auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.id == option.group; });
            BuildOption(wardrobe, option, group != groups.end() && group->head);
        }
    }
    ImGui::End();
}

void WowBodyPanel::BuildWho(WowWardrobe& wardrobe) {
    const i32 race = wardrobe.Race();
    const bool body2 = wardrobe.Body2();
    const std::vector<WowWardrobe::RaceRow> races = wardrobe.Races();
    std::vector<WardrobeMenuRow> rows;
    for (const WowWardrobe::RaceRow& row : races)
        rows.push_back({row.id, row.name.c_str(), row.portrait});
    const auto now = std::find_if(races.begin(), races.end(), [&](const auto& r) { return r.id == race; });

    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 sign = std::floor(ImGui::GetFontSize() * 2.4f);
    const f32 side = std::floor(ImGui::GetFrameHeight() * 2.0f + sign + style.ItemSpacing.y * 2.0f);
    const ImVec2 lo = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    if (now != races.end())
        if (const ui::GridPicture picture = icons_.Find(now->portrait); picture.width > 0)
            ui::DrawGridPicture(ImGui::GetWindowDrawList(), picture, lo, ImVec2(lo.x + side, lo.y + side));
    ImGui::SameLine();
    ImGui::BeginGroup();
    const f32 width = ImGui::GetContentRegionAvail().x;
    const f32 button = ImGui::GetFrameHeight() + style.ItemSpacing.x;
    if (const i32 to = WardrobeMenu("##wowrace", icons_, rows, race, width - button); to >= 0)
        wardrobe.SetBody(to, body2);
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("wow_wardrobe.race.tip"));
    ImGui::SameLine();
    WardrobeFollowButton(ctx_, wardrobe, -1);

    // The game has no name for the two but its signs.
    static constexpr const char* kBodies[] = {"wardrobe.male", "wardrobe.female"};
    ui::IconGridSpec signs;
    signs.id = "##wowbody";
    signs.count = 2;
    signs.chosen = body2 ? 1 : 0;
    signs.cell = ImVec2(sign, sign);
    signs.at = [&](i32 i) {
        ui::GridCell cell;
        cell.picture = icons_.Find(wardrobe.BodySign(i == 1, i == signs.chosen));
        cell.text = cell.picture.width == 0 ? i18n::tr(kBodies[i]) : nullptr;
        return cell;
    };
    signs.tip = [](i32 i) { ui::Tooltip(i18n::tr(kBodies[i])); };
    // Also where the two share a body: a Dracthyr's Visage goes by it.
    if (const i32 to = ui::IconGrid(signs); to >= 0 && to != signs.chosen)
        wardrobe.SetBody(race, to == 1);

    rows.clear();
    const std::vector<Wardrobe::ClassRow> classes = wardrobe.Classes();
    for (const Wardrobe::ClassRow& row : classes)
        rows.push_back({row.id, row.name.c_str(), row.crest});
    if (const i32 to = WardrobeMenu("##wowclass", icons_, rows, wardrobe.Class(), width); to >= 0)
        wardrobe.Become(to, body2);
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("wow_wardrobe.class.tip"));
    ImGui::EndGroup();
}

void WowBodyPanel::BuildForms(WowWardrobe& wardrobe) {
    const std::vector<WowWardrobe::FormRow> forms = wardrobe.Forms();
    if (!forms.empty()) {
        const std::string form = wardrobe.Form();
        const auto at = std::find_if(forms.begin(), forms.end(), [&](const auto& f) { return f.word == form; });
        ui::IconGridSpec grid;
        grid.id = "##wowforms";
        grid.count = static_cast<i32>(forms.size());
        grid.chosen = at != forms.end() ? static_cast<i32>(at - forms.begin()) : -1;
        const f32 side = std::floor(ImGui::GetFontSize() * 2.6f);
        grid.cell = ImVec2(side, side);
        grid.at = [&](i32 i) {
            const WowWardrobe::FormRow& row = forms[static_cast<usize>(i)];
            ui::GridCell cell;
            cell.picture = icons_.Find(row.icon);
            cell.text = cell.picture.width == 0 ? row.name.c_str() : nullptr;
            return cell;
        };
        grid.tip = [&](i32 i) {
            ui::Tooltip(i18n::Formatted("app.label_value", i18n::tr("wow_wardrobe.form"), forms[static_cast<usize>(i)].name)
                            .c_str());
        };
        if (const i32 picked = ui::IconGrid(grid); picked >= 0 && picked != grid.chosen)
            wardrobe.SetForm(forms[static_cast<usize>(picked)].word);
    }
    if (ui::IconButton("##wowrandom", ui::Icon::Auto, i18n::tr("wow_wardrobe.random")))
        wardrobe.Randomize();
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("wow_wardrobe.random.tip"));
    ImGui::SameLine();
    if (ui::IconButton("##wowreset", ui::Icon::Nothing, i18n::tr("wow_wardrobe.reset")))
        wardrobe.ResetBody();
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("wow_wardrobe.reset.tip"));
}

void WowBodyPanel::BuildGroups(const std::vector<WowWardrobe::Group>& groups, WowWardrobe& wardrobe) {
    if (groups.size() < 2)
        return;
    const auto at = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.id == group_; });
    ui::IconGridSpec grid;
    grid.id = "##wowgroups";
    grid.count = static_cast<i32>(groups.size());
    grid.chosen = at != groups.end() ? static_cast<i32>(at - groups.begin()) : -1;
    const f32 side = std::floor(ImGui::GetFontSize() * 2.6f);
    grid.cell = ImVec2(side, side);
    grid.at = [&](i32 i) {
        const WowWardrobe::Group& group = groups[static_cast<usize>(i)];
        ui::GridCell cell;
        cell.picture = icons_.Find(i == grid.chosen && group.iconChosen != 0 ? group.iconChosen : group.icon);
        cell.text = cell.picture.width == 0 ? group.name.c_str() : nullptr;
        return cell;
    };
    grid.tip = [&](i32 i) { ui::Tooltip(groups[static_cast<usize>(i)].name.c_str()); };
    if (const i32 picked = ui::IconGrid(grid); picked >= 0) {
        const WowWardrobe::Group& group = groups[static_cast<usize>(picked)];
        group_ = group.id;
        go_ = true;
        WardrobeFollow(ctx_, wardrobe, group.head ? -1 : Wardrobe::kNoSlot);
    }
}

void WowBodyPanel::BuildOption(WowWardrobe& wardrobe, const BodyOption& option, bool head) {
    ImGui::PushID(static_cast<int>(option.id));
    i32 to = -1;
    if (option.toggle) {
        bool on = option.now == 1;
        if (ImGui::Checkbox(option.name.c_str(), &on))
            to = on ? 1 : 0;
    } else {
        const std::vector<Cell>& cells = option.choices;
        const Shown shown = ShownBy(option);
        // The few without a colour or a name of their own go by their place.
        const auto nameOf = [&](usize i) { return cells[i].name.empty() ? std::to_string(i + 1) : cells[i].name; };
        BodyRow row;
        // One fold for every race's own.
        const std::string key = "wow_wardrobe.option." + option.name;
        row.key = key.c_str();
        row.heading = option.now < 0 ? option.name
                                     : i18n::Formatted("app.label_value", option.name, nameOf(static_cast<usize>(option.now)));
        row.side = shown == Shown::Colours ? 1.9f : 2.4f;
        const f32 around = std::floor(ImGui::GetFontSize() * 0.5f);
        // A pattern or a "None" among the colours is a word, and has room for one.
        if (shown == Shown::Colours)
            for (const Cell& c : cells)
                if (c.swatches == 0)
                    row.side = std::max(row.side, std::min((ImGui::CalcTextSize(c.name.c_str()).x + around) /
                                                               ImGui::GetFontSize(), 3.6f));
        row.counted = true;
        if (shown == Shown::Names) {
            f32 widest = 0.0f;
            for (const Cell& c : cells)
                widest = std::max(widest, ImGui::CalcTextSize(c.name.c_str()).x);
            const f32 room = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize;
            const f32 beside = ImGui::GetStyle().ItemSpacing.x * 2.0f;
            row.columns = widest + beside <= room / 3.0f ? 3 : 2;
            f32 tallest = ImGui::GetTextLineHeight();
            for (const Cell& c : cells)
                tallest = std::max(tallest, ui::MeasureWrapped(c.name, room * 0.5f - beside).y);
            row.lines = static_cast<i32>(std::lround(tallest / ImGui::GetTextLineHeight()));
        }
        ui::IconGridSpec grid;
        grid.id = "##choices";
        grid.count = static_cast<i32>(cells.size());
        grid.chosen = option.now;
        std::string words; // Read by the grid before the next cell is asked for.
        grid.at = [&](i32 i) {
            const Cell& c = cells[static_cast<usize>(i)];
            ui::GridCell cell;
            cell.swatches = c.swatches;
            for (usize s = 0; s < c.swatches; ++s)
                cell.swatch[s] = IM_COL32(c.swatch[s][0], c.swatch[s][1], c.swatch[s][2], 255);
            if (c.swatches == 0) {
                words = nameOf(static_cast<usize>(i));
                if (shown == Shown::Colours)
                    words = ui::FitName(words.c_str(), row.side * ImGui::GetFontSize() - around);
                cell.text = words.c_str();
            }
            return cell;
        };
        grid.tip = [&](i32 i) { ui::Tooltip(nameOf(static_cast<usize>(i)).c_str()); };
        to = BuildBodyRow(row, std::move(grid));
    }
    if (to >= 0) {
        wardrobe.SetBodyOption(option.id, option.choices[static_cast<usize>(to)].id);
        WardrobeFollow(ctx_, wardrobe, head ? -1 : Wardrobe::kNoSlot);
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes

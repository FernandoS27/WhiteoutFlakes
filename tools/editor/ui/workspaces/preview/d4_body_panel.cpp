#include "ui/workspaces/preview/d4_body_panel.h"

#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/icon_cache.h"
#include "ui/icon_grid.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/preview/d4_wardrobe_kit.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

using Body = D4Wardrobe::Body;
using Cell = D4Wardrobe::Cell;

/// A long list scrolls in a box of its own past this many rows, the last of
/// them cut to say so.
constexpr f32 kMostRows = 4.5f;

/// The buttons of one choice side by side, each its share of the width.
/// Returns the one pressed that is not @p on, or -1.
i32 Segments(const char* id, const char* const* keys, i32 count, i32 on, f32 width) {
    i32 pressed = -1;
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    const f32 each = std::floor((width - gap * static_cast<f32>(count - 1)) / static_cast<f32>(count));
    ImGui::PushID(id);
    for (i32 i = 0; i < count; ++i) {
        if (i > 0)
            ImGui::SameLine();
        ImGui::PushID(i);
        if (ui::SoftButton(i18n::tr(keys[i]), ImVec2(each, 0.0f), i == on) && i != on)
            pressed = i;
        ImGui::PopID();
    }
    ImGui::PopID();
    return pressed;
}

} // namespace

struct D4BodyPanel::Row {
    Body body;
    const char* key;
    f32 side;     ///< A cell's, in font sizes
    bool numbers; ///< The game has no names for them: they go by their place
    bool colour;  ///< None of it is the game's own fallback, not nothing
    bool head;    ///< On the head, which the camera goes to
    bool open;
};

// The game's order, creation's screen by screen.
const D4BodyPanel::Row D4BodyPanel::kRows[] = {
    {Body::Face, "d4_wardrobe.face", 2.4f, true, false, true, true},
    {Body::Skin, "d4_wardrobe.skin", 1.9f, true, true, false, true},
    {Body::Hair, "d4_wardrobe.hair", 3.6f, false, false, true, true},
    {Body::HairColor, "d4_wardrobe.hair_color", 1.9f, false, true, true, true},
    {Body::Eyes, "d4_wardrobe.eyes", 1.9f, false, true, true, true},
    {Body::Beard, "d4_wardrobe.beard", 3.6f, false, false, true, true},
    {Body::Marking, "d4_wardrobe.marking", 3.6f, false, false, false, false},
    {Body::MarkingColor, "d4_wardrobe.marking_color", 1.9f, false, true, false, false},
    {Body::Makeup, "d4_wardrobe.makeup", 3.6f, false, false, true, false},
    {Body::Jewelry, "d4_wardrobe.jewelry", 3.6f, false, false, true, false},
};

void D4BodyPanel::Build(D4Wardrobe& wardrobe) {
    if (ui::BeginLeftPanel(ctx_.app, i18n::tr("d4_wardrobe.body"), 0, ui::LeftPanel::D4Body)) {
        const bool read = D4LooksRead(wardrobe);
        BuildClass(wardrobe);
        if (read) {
            BuildReadyMade(wardrobe);
            if (!wardrobe.DrawsColours())
                ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.plain_shading"));
            for (const Row& row : kRows)
                BuildRow(wardrobe, row);
        }
        BuildForm(wardrobe);
    }
    ImGui::End();
}

void D4BodyPanel::BuildClass(D4Wardrobe& wardrobe) {
    const std::vector<D4Wardrobe::ClassRow> classes = wardrobe.Classes();
    const i32 now = wardrobe.Class();
    const bool female = wardrobe.Female();
    const auto at = std::find_if(classes.begin(), classes.end(), [&](const auto& c) { return c.id == now; });
    const f32 crest = std::floor(ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.y);
    if (at != classes.end()) {
        const ui::GridPicture picture = icons_.Find(at->crest);
        const ImVec2 lo = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(crest, crest));
        if (picture.width > 0)
            ui::DrawGridPicture(ImGui::GetWindowDrawList(), picture, lo, ImVec2(lo.x + crest, lo.y + crest));
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    const f32 follow = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    const f32 width = ImGui::GetContentRegionAvail().x;
    if (at != classes.end()) {
        ImGui::SetNextItemWidth(width - follow);
        if (ImGui::BeginCombo("##d4class", at->name.c_str())) {
            const f32 line = ImGui::GetTextLineHeight();
            for (const D4Wardrobe::ClassRow& row : classes) {
                ImGui::PushID(row.id);
                const ImVec2 lo = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##class", row.id == now) && row.id != now)
                    wardrobe.Become(row.id, female);
                if (row.id == now)
                    ImGui::SetItemDefaultFocus();
                if (const ui::GridPicture picture = icons_.Find(row.crest); picture.width > 0)
                    ui::DrawGridPicture(ImGui::GetWindowDrawList(), picture, lo, ImVec2(lo.x + line, lo.y + line));
                ImGui::GetWindowDrawList()->AddText(ImVec2(lo.x + line * 1.4f, lo.y), ImGui::GetColorU32(ImGuiCol_Text),
                                                    row.name.c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("d4_wardrobe.class.tip"));
        ImGui::SameLine();
    }
    D4FollowButton(ctx_, wardrobe, -1);
    static constexpr const char* kGenders[] = {"d4_wardrobe.male", "d4_wardrobe.female"};
    if (const i32 gender = Segments("##d4gender", kGenders, 2, female ? 1 : 0, width); gender >= 0)
        wardrobe.Become(now, gender == 1);
    ImGui::EndGroup();
}

void D4BodyPanel::BuildReadyMade(D4Wardrobe& wardrobe) {
    if (!ui::Section("d4_wardrobe.ready_made", ui::Icon::None))
        return;
    const std::vector<Cell>& looks = wardrobe.Iconic();
    ui::IconGridSpec grid;
    grid.id = "##d4iconic";
    grid.count = static_cast<i32>(looks.size());
    const f32 side = ui::IconGridSide(ImGui::GetFontSize() * 3.6f, 4, ImGui::GetContentRegionAvail().x);
    grid.cell = ImVec2(side, side);
    // Their hair in its colour, before their skin's: they are not told apart by
    // what they wear.
    grid.at = [&](i32 i) {
        ui::GridCell cell = D4GridCell(icons_, looks[static_cast<usize>(i)], D4Wardrobe::kNoneIcon);
        cell.tint = cell.swatch[0];
        cell.ground = cell.swatch[1];
        cell.swatches = 0;
        return cell;
    };
    grid.tip = [&](i32 i) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(D4CellName(looks[static_cast<usize>(i)]).c_str());
        ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.ready_made.tip"), ImGui::GetFontSize() * 20.0f);
        ImGui::EndTooltip();
    };
    if (const i32 picked = ui::IconGrid(grid); picked >= 0)
        wardrobe.WearIconic(looks[static_cast<usize>(picked)].id);
    if (ui::IconButton("##d4random", ui::Icon::Auto, i18n::tr("d4_wardrobe.random")))
        wardrobe.Randomize();
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("d4_wardrobe.random.tip"));
}

void D4BodyPanel::BuildRow(D4Wardrobe& wardrobe, const Row& row) {
    const std::vector<Cell>& cells = wardrobe.Choices(row.body);
    if (cells.empty())
        return;
    const i32 worn = wardrobe.Chosen(row.body);
    const auto at = std::find_if(cells.begin(), cells.end(), [&](const Cell& c) { return c.id == worn; });
    const i32 none = D4Wardrobe::Optional(row.body) ? 1 : 0;
    const char* noneName = i18n::tr(row.colour ? "d4_wardrobe.default" : "d4_wardrobe.none");
    const auto nameOf = [&](usize i) { return row.numbers ? std::to_string(i + 1) : D4CellName(cells[i]); };

    // A woman's "beards" are brows, and the game says so.
    const char* key = row.body == Body::Beard && wardrobe.Female() ? "d4_wardrobe.brows" : row.key;
    std::string heading = i18n::tr(key);
    if (at != cells.end())
        heading = i18n::Formatted("app.label_value", heading, nameOf(static_cast<usize>(at - cells.begin())));
    else if (worn < 0 && none != 0)
        heading = i18n::Formatted("app.label_value", heading, noneName);
    if (!ui::Section(row.key, ui::Icon::None, row.open, heading.c_str()))
        return;

    ui::IconGridSpec grid;
    grid.id = row.key;
    grid.count = static_cast<i32>(cells.size()) + none;
    grid.chosen = at != cells.end() ? static_cast<i32>(at - cells.begin()) + none : worn < 0 && none != 0 ? 0 : -1;
    std::string number; // Read by the grid before the next cell is asked for.
    grid.at = [&](i32 i) {
        if (i < none)
            return D4NoneCell(icons_);
        ui::GridCell cell = D4GridCell(icons_, cells[static_cast<usize>(i - none)], D4Wardrobe::kNoneIcon);
        if (row.numbers && cell.swatches == 0) {
            number = std::to_string(i - none + 1);
            cell.glyph = {};
            cell.text = number.c_str();
        }
        return cell;
    };
    grid.tip = [&](i32 i) {
        if (i < none)
            ui::Tooltip(noneName);
        else
            D4CellTip(cells[static_cast<usize>(i - none)], nameOf(static_cast<usize>(i - none)).c_str());
    };

    const f32 room = ImGui::GetContentRegionAvail().x;
    f32 side = ui::IconGridSide(ImGui::GetFontSize() * row.side, 4, room);
    const bool box = static_cast<f32>(ui::IconGridRows(grid.count, side, room)) > kMostRows;
    if (box)
        side = ui::IconGridSide(ImGui::GetFontSize() * row.side, 4, room - ImGui::GetStyle().ScrollbarSize);
    grid.cell = ImVec2(side, side);
    if (box) {
        ImGui::BeginChild(row.key, ImVec2(0.0f, ui::IconGridHeight(side, kMostRows)));
        grid.reveal = ImGui::IsWindowAppearing();
    }
    const i32 picked = ui::IconGrid(grid);
    if (box)
        ImGui::EndChild();
    if (picked < 0 || picked == grid.chosen)
        return;
    wardrobe.SetBody(row.body, picked < none ? -1 : cells[static_cast<usize>(picked - none)].id);
    D4FollowChoice(ctx_, wardrobe, row.head ? -1 : D4Wardrobe::kNoSlot);
}

void D4BodyPanel::BuildForm(D4Wardrobe& wardrobe) {
    const i32 form = wardrobe.Form();
    if (form < 0 || !ui::Section("d4_wardrobe.form", ui::Icon::None))
        return;
    static constexpr const char* kForms[] = {"d4_wardrobe.form.human", "d4_wardrobe.form.werebear",
                                             "d4_wardrobe.form.werewolf"};
    if (const i32 to = Segments("##d4form", kForms, 3, form, ImGui::GetContentRegionAvail().x); to >= 0)
        wardrobe.SetForm(to);
    ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.form.tip"));
}

} // namespace whiteout::flakes

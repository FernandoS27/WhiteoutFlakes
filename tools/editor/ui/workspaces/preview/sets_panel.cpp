#include "ui/workspaces/preview/sets_panel.h"

#include "documents/wardrobe_state.h"
#include "icon_paint.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/icon_cache.h"
#include "ui/icon_grid.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/preview/wardrobe_kit.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

using Entry = Wardrobe::SetEntry;
using Cell = Wardrobe::Cell;

/// The buttons of a set's versions in a line.
constexpr usize kVersionsInLine = 4;

f32 Pad() {
    return std::floor(ImGui::GetFontSize() * 0.3f);
}

/// A row without its versions' buttons: two lines of words beside a picture.
f32 RowHead() {
    return ImGui::GetTextLineHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.y + Pad() * 2.0f;
}

const Cell& VersionOf(const Entry& set, i32 version) {
    const auto at = std::find_if(set.versions.begin(), set.versions.end(), [&](const Cell& c) { return c.id == version; });
    return at != set.versions.end() ? *at : set.versions.front();
}

/// The version of @p sets the character wears most of, if it is half of one.
void PickWorn(const Wardrobe& wardrobe, const std::vector<Entry>& sets, WardrobeView& view) {
    std::ptrdiff_t most = 0;
    for (const Entry& set : sets)
        for (const Cell& version : set.versions) {
            const std::vector<Wardrobe::SetPiece> pieces = wardrobe.SetPieces(version.id);
            const auto worn = std::count_if(pieces.begin(), pieces.end(), [](const auto& p) { return p.worn; });
            if (worn <= most || worn * 2 < static_cast<std::ptrdiff_t>(pieces.size()))
                continue;
            most = worn;
            view.set = set.id;
            view.setVersion = version.id;
        }
}

} // namespace

void SetsPanel::Build(Wardrobe& wardrobe, WardrobeView& view, ui::IconCache& icons) {
    icons_ = &icons;
    const std::string menus = WardrobeFilters(wardrobe, Wardrobe::kSets);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::InputTextWithHint("##setsearch", i18n::tr("wardrobe.search"), &view.search);

    const std::vector<Entry>& sets = wardrobe.Sets(view.search);
    std::string list = std::to_string(wardrobe.Class()) + "," + menus + "," + view.search;
    const bool another = list != shown_;
    shown_ = std::move(list);
    if (view.set < 0 && another)
        PickWorn(wardrobe, sets, view);
    usize versions = 0;
    for (const Entry& set : sets)
        versions += set.versions.size();
    ImGui::TextDisabled("%s", i18n::Formatted("wow_wardrobe.sets.count", static_cast<int>(sets.size()),
                                              static_cast<int>(versions))
                                  .c_str());

    const f32 height = std::max(ImGui::GetContentRegionAvail().y - chosen_ - ImGui::GetStyle().ItemSpacing.y,
                                RowHead() * 2.4f);
    if (ImGui::BeginChild("##setbox", ImVec2(0.0f, height))) {
        if (sets.empty())
            ui::WrappedTextDisabled(i18n::tr("edit.list.none_found"));
        BuildList(sets, view, another);
    }
    ImGui::EndChild();

    const f32 top = ImGui::GetCursorPosY();
    ImGui::Separator();
    if (const auto at = std::find_if(sets.begin(), sets.end(), [&](const Entry& s) { return s.id == view.set; });
        at != sets.end())
        BuildChosen(wardrobe, view, *at);
    else
        ui::WrappedTextDisabled(i18n::tr("wow_wardrobe.sets.pick"));
    chosen_ = ImGui::GetCursorPosY() - top;
}

f32 SetsPanel::RowHeight(const Entry& set, bool chosen) {
    if (!chosen || set.versions.size() < 2)
        return RowHead();
    const usize lines = (set.versions.size() + kVersionsInLine - 1) / kVersionsInLine;
    return RowHead() + static_cast<f32>(lines) * (ImGui::GetFrameHeight() + Pad());
}

void SetsPanel::BuildList(const std::vector<Entry>& sets, WardrobeView& view, bool reveal) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 width = ImGui::GetContentRegionAvail().x;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const f32 above = ImGui::GetWindowPos().y, below = above + ImGui::GetWindowHeight();
    const i32 chosen = view.set; // A press in a row picks another for the next frame.
    f32 y = start.y;
    // Only those on screen are drawn: there are hundreds.
    const auto seen = [&](f32 tall) { return y + tall >= above && y <= below; };
    for (usize i = 0; i < sets.size(); ++i) {
        const Entry& set = sets[i];
        if (i == 0 || set.heading != sets[i - 1].heading) {
            const f32 tall = ImGui::GetTextLineHeight() + Pad();
            if (seen(tall))
                ImGui::GetWindowDrawList()->AddText(ImVec2(start.x, y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                    set.heading.c_str());
            y += tall;
        }
        const f32 tall = RowHeight(set, set.id == chosen);
        if (reveal && set.id == chosen)
            ImGui::SetScrollFromPosY(y + tall * 0.5f - above, 0.5f);
        if (seen(tall))
            BuildRow(set, view, ImVec2(start.x, y), width);
        y += tall + style.ItemSpacing.y;
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, std::max(y - start.y - style.ItemSpacing.y, 1.0f)));
}

void SetsPanel::BuildRow(const Entry& set, WardrobeView& view, ImVec2 lo, f32 width) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool chosen = set.id == view.set;
    const f32 pad = Pad(), head = RowHead();
    const ImVec2 hi(lo.x + width, lo.y + RowHeight(set, chosen));
    ImGui::PushID(set.id);
    ImGui::SetCursorScreenPos(lo);
    const bool pressed = ImGui::InvisibleButton("##set", ImVec2(width, head));
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, ui::WellColor(), style.FrameRounding);
    if (chosen)
        dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ui::PickedRowColor()), style.FrameRounding);
    else if (hovered)
        dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBgHovered, 0.5f), style.FrameRounding);

    const f32 side = head - pad * 2.0f;
    const ImVec2 icon(lo.x + pad, lo.y + pad);
    if (const ui::GridPicture picture = icons_->Find(set.icon); picture.width > 0)
        ui::DrawGridPicture(dl, picture, icon, ImVec2(icon.x + side, icon.y + side));

    // The versions' colours from the right edge, as many as leave the name half.
    const f32 wide = std::floor(side * 0.75f), tall = std::floor(side * 0.75f), step = wide + pad;
    const usize fits = static_cast<usize>(std::max(width * 0.45f / step, 1.0f));
    const usize count = std::min(set.versions.size(), fits);
    const f32 first = hi.x - pad - step * static_cast<f32>(count) + pad;
    const f32 topOf = std::floor(lo.y + (head - tall) * 0.5f);
    const i32 now = VersionOf(set, view.setVersion).id;
    const Cell* under = nullptr;
    for (usize v = 0; v < count; ++v) {
        const Cell& version = set.versions[v];
        const ImVec2 a(first + step * static_cast<f32>(v), topOf), b(a.x + wide, a.y + tall);
        if (const ui::GridPicture picture = icons_->Find(version.icon); picture.width > 0)
            dl->AddImage(static_cast<ImTextureID>(static_cast<u64>(picture.texture)), a, b);
        const bool on = chosen && version.id == now;
        dl->AddRect(a, b, ImGui::GetColorU32(on ? ImGuiCol_Text : ImGuiCol_Border), style.FrameRounding, 0,
                    on ? 2.0f : 1.0f);
        if (hovered && ImGui::IsMouseHoveringRect(a, b))
            under = &version;
    }

    const f32 left = icon.x + side + style.ItemSpacing.x;
    const f32 room = std::max(first - style.ItemSpacing.x - left, 1.0f);
    dl->AddText(ImVec2(left, icon.y), ImGui::GetColorU32(ImGuiCol_Text), ui::FitName(set.name, room).c_str());
    dl->AddText(ImVec2(left, icon.y + ImGui::GetTextLineHeight() + style.ItemSpacing.y),
                ImGui::GetColorU32(ImGuiCol_TextDisabled), ui::FitName(set.place, room).c_str());
    if (hovered)
        ui::Tooltip(under ? under->name.c_str() : set.name.c_str());
    if (pressed) {
        view.setVersion = under ? under->id : now;
        view.set = set.id;
    }

    if (chosen && set.versions.size() > 1) {
        const f32 each = std::floor((width - pad * static_cast<f32>(kVersionsInLine + 1)) / static_cast<f32>(kVersionsInLine));
        for (usize v = 0; v < set.versions.size(); ++v) {
            const Cell& version = set.versions[v];
            ImGui::SetCursorScreenPos(
                ImVec2(lo.x + pad + (each + pad) * static_cast<f32>(v % kVersionsInLine),
                       lo.y + head + (ImGui::GetFrameHeight() + pad) * static_cast<f32>(v / kVersionsInLine)));
            ImGui::PushID(version.id);
            const std::string words = ui::FitName(version.name, each - style.FramePadding.x * 2.0f);
            if (ui::SoftButton((words + "###version").c_str(), ImVec2(each, 0.0f), version.id == now))
                view.setVersion = version.id;
            if (words != version.name && ImGui::IsItemHovered())
                ui::Tooltip(version.name.c_str());
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}

void SetsPanel::BuildChosen(Wardrobe& wardrobe, WardrobeView& view, const Entry& set) {
    const Cell& version = VersionOf(set, view.setVersion);
    // A version may have a name of its own.
    const std::string& name = version.set.empty() ? set.name : version.set;
    ImGui::TextUnformatted(ui::FitName(name, ImGui::GetContentRegionAvail().x).c_str());
    const std::string where = set.place.empty() ? set.heading : set.place + ", " + set.heading;
    ImGui::TextDisabled("%s", ui::FitName(where, ImGui::GetContentRegionAvail().x).c_str());

    const std::vector<Wardrobe::SetPiece> pieces = wardrobe.SetPieces(version.id);
    ui::IconGridSpec grid;
    grid.id = "##pieces";
    grid.count = static_cast<i32>(pieces.size());
    grid.cell = WardrobeLookSize(wardrobe, ImGui::GetContentRegionAvail().x);
    if (const f32 width = ImGui::GetContentRegionAvail().x; ui::IconGridRows(grid.count, grid.cell.x, width) > 1)
        grid.cell.x = grid.cell.y = ui::IconGridSide(grid.cell.x, grid.count, width);
    grid.at = [&](i32 i) {
        const Wardrobe::SetPiece& piece = pieces[static_cast<usize>(i)];
        ui::GridCell cell = WardrobeCell(*icons_, piece.cell);
        cell.on = piece.worn;
        cell.count = 0;
        return cell;
    };
    grid.tip = [&](i32 i) {
        const Wardrobe::SetPiece& piece = pieces[static_cast<usize>(i)];
        WardrobeTip(wardrobe, wardrobe.Told(piece.cell),
                    i18n::Formatted("app.label_value", i18n::tr(piece.key), WardrobeName(piece.cell)).c_str());
    };
    if (const i32 picked = ui::IconGrid(grid); picked >= 0 && !pieces[static_cast<usize>(picked)].worn)
        wardrobe.SetItem(pieces[static_cast<usize>(picked)].slot, pieces[static_cast<usize>(picked)].cell.id);

    const auto worn = std::count_if(pieces.begin(), pieces.end(), [](const auto& p) { return p.worn; });
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", i18n::Formatted("wow_wardrobe.sets.worn", static_cast<int>(worn),
                                              static_cast<int>(pieces.size()))
                                  .c_str());
    const char* wear = i18n::tr("wardrobe.set.wear");
    const f32 button = ImGui::CalcTextSize(wear).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(std::max(ImGui::GetWindowContentRegionMax().x - button, 0.0f));
    if (ImGui::Button(wear))
        wardrobe.WearSetWhole(version.id, view.setLeaves);
    ImGui::Checkbox(i18n::tr(wardrobe.Has().setsLeave), &view.setLeaves);
}

} // namespace whiteout::flakes

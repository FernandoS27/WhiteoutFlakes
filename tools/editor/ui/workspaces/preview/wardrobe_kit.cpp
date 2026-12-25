#include "ui/workspaces/preview/wardrobe_kit.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/wardrobe_state.h"
#include "edit/edit_document.h"
#include "features/game_features.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/icon_cache.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace whiteout::flakes {

WardrobeView& WardrobeViewOf(const ViewerApp& app) {
    return *app.Documents().ActiveState().wardrobe;
}

Wardrobe* WardrobeUp(const ViewerApp& app) {
    if (app.Documents().Count() == 0 || !WardrobeViewOf(app).open ||
        app.Edit().ActiveWorkspace() != Workspace::Preview)
        return nullptr;
    return app.Features().Dressing();
}

bool WardrobeRead(Wardrobe& wardrobe) {
    const Wardrobe::Catalogue read = wardrobe.Read();
    if (read.stage == Wardrobe::Stage::Ready)
        return true;
    if (read.stage == Wardrobe::Stage::Failed) {
        ui::WrappedTextDisabled(i18n::tr("wardrobe.unread"));
        return false;
    }
    ui::WrappedTextDisabled(i18n::tr("wardrobe.reading"));
    if (read.fraction >= 0.0f)
        ImGui::ProgressBar(read.fraction, ImVec2(-1.0f, std::floor(ImGui::GetFrameHeight() * 0.35f)), "");
    return false;
}

ImU32 WardrobeInk(i32 quality) {
    switch (quality) {
    case 1:
        return IM_COL32(198, 117, 48, 255); // legendary
    case 2:
        return IM_COL32(183, 154, 104, 255); // unique
    case 3:
        return IM_COL32(74, 156, 74, 255); // set
    case 4:
        return IM_COL32(149, 88, 170, 255); // mythic
    // World of Warcraft's, common for the style's own.
    case 10:
        return IM_COL32(157, 157, 157, 255); // poor
    case 12:
        return IM_COL32(30, 255, 0, 255); // uncommon
    case 13:
        return IM_COL32(0, 112, 221, 255); // rare
    case 14:
        return IM_COL32(163, 53, 238, 255); // epic
    case 15:
        return IM_COL32(255, 128, 0, 255); // legendary
    case 16:
        return IM_COL32(230, 204, 128, 255); // artifact
    case 17:
        return IM_COL32(0, 204, 255, 255); // heirloom
    default:
        return 0;
    }
}

const std::string& WardrobeName(const Wardrobe::Cell& cell) {
    return cell.name.empty() ? cell.file : cell.name;
}

ui::GridCell WardrobeCell(ui::IconCache& icons, const Wardrobe::Cell& cell, u32 glyph) {
    ui::GridCell out;
    out.picture = icons.Find(cell.icon);
    if (out.picture.width == 0)
        out.glyph = icons.Find(glyph);
    out.swatches = cell.swatches;
    for (usize s = 0; s < cell.swatches; ++s)
        out.swatch[s] = IM_COL32(cell.swatch[s][0], cell.swatch[s][1], cell.swatch[s][2], 255);
    out.frame = WardrobeInk(cell.quality);
    out.count = cell.versions > 1 ? cell.versions : 0;
    // A few items have no icon in their game.
    if (cell.id >= 0 && cell.icon == 0 && glyph == 0 && cell.swatches == 0)
        out.text = WardrobeName(cell).c_str();
    return out;
}

ui::GridCell WardrobeNone(ui::IconCache& icons, const Wardrobe& wardrobe) {
    ui::GridCell out;
    if (const u32 none = wardrobe.Has().noneIcon; none != 0)
        out.glyph = icons.Find(none);
    else
        out.icon = ui::Icon::Nothing;
    return out;
}

void WardrobeTip(const Wardrobe& wardrobe, const Wardrobe::Cell& cell, const char* title) {
    // Some looks are shared by dozens of items.
    constexpr usize kMostNames = 10;
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(title);
    if (!cell.set.empty() && cell.set != title)
        ImGui::TextUnformatted(cell.set.c_str());
    const auto kinds = wardrobe.Has().kinds;
    if (cell.kind > 0 && cell.kind < kinds.size())
        ImGui::TextDisabled("%s", i18n::tr(kinds[cell.kind]));
    if (!cell.note.empty())
        ImGui::TextDisabled("%s", cell.note.c_str());
    for (const std::string& fact : cell.facts)
        ImGui::TextDisabled("%s", fact.c_str());
    if (!cell.also.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("%s", i18n::tr("wardrobe.also"));
        for (usize i = 0; i < std::min(cell.also.size(), kMostNames); ++i)
            ImGui::TextUnformatted(cell.also[i].c_str());
        if (cell.also.size() > kMostNames)
            ImGui::TextDisabled("+%d", static_cast<int>(cell.also.size() - kMostNames));
    }
    // What a mod or another tool calls it.
    if (!cell.file.empty() && cell.file != title)
        ImGui::TextDisabled("%s", cell.file.c_str());
    ImGui::EndTooltip();
}

ImVec2 WardrobeLookSize(const Wardrobe& wardrobe, f32 width) {
    if (wardrobe.Has().squareLooks) {
        const f32 square = ui::IconGridSide(ImGui::GetFontSize() * 2.9f, 8, width);
        return ImVec2(square, square);
    }
    const f32 side = ui::IconGridSide(ImGui::GetFontSize() * 4.2f, 5, width);
    return ImVec2(side, std::floor(side * 1.5f));
}

namespace {

i32 Menu(const char* id, ui::IconCache* icons, std::span<const WardrobeMenuRow> rows, i32 now, f32 width) {
    i32 picked = -1;
    const auto at = std::find_if(rows.begin(), rows.end(), [&](const WardrobeMenuRow& r) { return r.id == now; });
    ImGui::SetNextItemWidth(width);
    const f32 room = width - ImGui::GetFrameHeight() - ImGui::GetStyle().FramePadding.x * 2.0f;
    if (!ImGui::BeginCombo(id, at != rows.end() ? ui::FitName(at->name, room).c_str() : ""))
        return -1;
    const f32 line = ImGui::GetTextLineHeight();
    for (const WardrobeMenuRow& row : rows) {
        ImGui::PushID(row.id);
        const ImVec2 lo = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##row", row.id == now) && row.id != now)
            picked = row.id;
        if (row.id == now)
            ImGui::SetItemDefaultFocus();
        if (const ui::GridPicture picture = icons ? icons->Find(row.picture) : ui::GridPicture{}; picture.width > 0)
            ui::DrawGridPicture(ImGui::GetWindowDrawList(), picture, lo, ImVec2(lo.x + line, lo.y + line));
        const f32 indent = row.picture != 0 ? line * 1.4f : 0.0f;
        ImGui::GetWindowDrawList()->AddText(ImVec2(lo.x + indent, lo.y), ImGui::GetColorU32(ImGuiCol_Text), row.name);
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return picked;
}

} // namespace

i32 WardrobeMenu(const char* id, ui::IconCache& icons, std::span<const WardrobeMenuRow> rows, i32 now, f32 width) {
    return Menu(id, &icons, rows, now, width);
}

i32 WardrobeSegments(const char* id, const char* const* keys, i32 count, i32 on, f32 width, bool translated,
                     u32 offered) {
    i32 pressed = -1;
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    const f32 each = std::floor((width - gap * static_cast<f32>(count - 1)) / static_cast<f32>(count));
    ImGui::PushID(id);
    for (i32 i = 0; i < count; ++i) {
        if (i > 0)
            ImGui::SameLine();
        ImGui::PushID(i);
        const char* words = translated ? keys[i] : i18n::tr(keys[i]);
        ImGui::BeginDisabled((offered >> i & 1u) == 0);
        if (ui::SoftButton(words, ImVec2(each, 0.0f), i == on) && i != on)
            pressed = i;
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::PopID();
    return pressed;
}

std::string WardrobeFilters(Wardrobe& wardrobe, i32 slot) {
    std::string stand;
    const std::vector<Wardrobe::Filter> filters = wardrobe.Filters(slot);
    if (filters.empty())
        return stand;
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    const f32 count = static_cast<f32>(filters.size());
    const f32 each = std::floor((ImGui::GetContentRegionAvail().x - gap * (count - 1.0f)) / count);
    ImGui::PushID("##filters");
    for (const Wardrobe::Filter& filter : filters) {
        if (&filter != &filters.front())
            ImGui::SameLine();
        std::vector<WardrobeMenuRow> rows;
        for (usize n = 0; n < filter.names.size(); ++n)
            rows.push_back({static_cast<i32>(n), filter.names[n].c_str()});
        ImGui::PushID(filter.id);
        if (const i32 to = Menu("##filter", nullptr, rows, filter.now, each); to >= 0)
            wardrobe.SetFilter(slot, filter.id, to);
        if (filter.tip && ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr(filter.tip));
        ImGui::PopID();
        stand += std::to_string(filter.now) + ";";
    }
    ImGui::PopID();
    return stand;
}

i32 WardrobeVersions(const Wardrobe& wardrobe, ui::IconCache& icons, const std::vector<Wardrobe::Cell>& versions, i32 now) {
    if (versions.size() < 2)
        return -1;
    i32 pressed = -1;
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 room = ImGui::GetContentRegionAvail().x;
    const f32 line = ImGui::GetFrameHeight();
    const f32 strip = std::floor(ImGui::GetFontSize() * 2.0f), deep = std::floor(ImGui::GetFontSize() * 0.5f);
    const auto widthOf = [&](const Wardrobe::Cell& c) {
        return std::min(room, strip + style.ItemInnerSpacing.x + ImGui::CalcTextSize(c.name.c_str()).x +
                                  style.FramePadding.x * 2.0f);
    };
    // Past two lines and a half they scroll in a box.
    f32 at = 0.0f;
    i32 lines = 1;
    for (const Wardrobe::Cell& c : versions) {
        const f32 width = widthOf(c);
        if (at > 0.0f && at + width > room - style.ScrollbarSize) {
            ++lines;
            at = 0.0f;
        }
        at += width + style.ItemSpacing.x;
    }
    constexpr f32 kMostLines = 2.4f;
    const bool box = static_cast<f32>(lines) > kMostLines;
    ImGui::PushID("##versions");
    if (box)
        ImGui::BeginChild("##box", ImVec2(0.0f, std::floor((line + style.ItemSpacing.y) * kMostLines)));
    const f32 end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    for (usize v = 0; v < versions.size(); ++v) {
        const Wardrobe::Cell& c = versions[v];
        const f32 width = widthOf(c);
        if (v > 0 && ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= end)
            ImGui::SameLine();
        ImGui::PushID(static_cast<int>(v));
        const bool on = c.id == now;
        if (ui::SoftButton("##version", ImVec2(width, line), on) && !on)
            pressed = c.id;
        const ImU32 ink = ui::SoftButtonPaint(on).ink;
        ImGui::PopID();
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const f32 left = lo.x + style.FramePadding.x, middle = std::floor((lo.y + hi.y) * 0.5f);
        if (const ui::GridPicture picture = icons.Find(c.icon); picture.width > 0)
            dl->AddImage(static_cast<ImTextureID>(static_cast<u64>(picture.texture)),
                         ImVec2(left, middle - deep * 0.5f), ImVec2(left + strip, middle + deep * 0.5f));
        else
            dl->AddRect(ImVec2(left, middle - deep * 0.5f), ImVec2(left + strip, middle + deep * 0.5f),
                        ImGui::GetColorU32(ImGuiCol_Border));
        dl->PushClipRect(lo, hi, true);
        dl->AddText(ImVec2(left + strip + style.ItemInnerSpacing.x, lo.y + style.FramePadding.y), ink,
                    c.name.c_str());
        dl->PopClipRect();
        if (ImGui::IsItemHovered()) {
            const Wardrobe::Cell told = wardrobe.Told(c);
            WardrobeTip(wardrobe, told, told.set.empty() || !told.facts.empty() ? c.name.c_str() : told.set.c_str());
        }
    }
    if (box)
        ImGui::EndChild();
    ImGui::PopID();
    return pressed;
}

void WardrobeWho(UiContext& ctx, ui::IconCache& icons, Wardrobe& wardrobe, bool follow) {
    const Wardrobe::Traits& has = wardrobe.Has();
    const std::vector<Wardrobe::ClassRow> classes = wardrobe.Classes();
    const i32 now = wardrobe.Class();
    const bool female = wardrobe.Female();
    const auto at = std::find_if(classes.begin(), classes.end(), [&](const auto& c) { return c.id == now; });
    const f32 lines = has.genders ? 2.0f : 1.0f;
    const f32 crest = std::floor(ImGui::GetFrameHeight() * lines + ImGui::GetStyle().ItemSpacing.y * (lines - 1.0f));
    if (at != classes.end() && at->crest != 0) {
        const ui::GridPicture picture = icons.Find(at->crest);
        const ImVec2 lo = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(crest, crest));
        if (picture.width > 0)
            ui::DrawGridPicture(ImGui::GetWindowDrawList(), picture, lo, ImVec2(lo.x + crest, lo.y + crest));
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    const f32 button = follow ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
    const f32 width = ImGui::GetContentRegionAvail().x;
    if (at != classes.end()) {
        std::vector<WardrobeMenuRow> rows;
        for (const Wardrobe::ClassRow& row : classes)
            rows.push_back({row.id, row.name.c_str(), row.crest});
        if (const i32 to = WardrobeMenu("##wardrobeclass", icons, rows, now, width - button); to >= 0)
            wardrobe.Become(to, female);
        if (has.classTip && ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr(has.classTip));
        if (follow)
            ImGui::SameLine();
    }
    if (follow)
        WardrobeFollowButton(ctx, wardrobe, -1);
    static constexpr const char* kGenders[] = {"wardrobe.male", "wardrobe.female"};
    if (has.genders)
        if (const i32 gender = WardrobeSegments("##wardrobegender", kGenders, 2, female ? 1 : 0, width); gender >= 0)
            wardrobe.Become(now, gender == 1);
    ImGui::EndGroup();
}

void WardrobeFollow(UiContext& ctx, const Wardrobe& wardrobe, i32 slot) {
    if (!WardrobeViewOf(ctx.app).follow)
        return;
    Vector3f lo, hi;
    if (wardrobe.Bounds(slot, lo, hi))
        ui::FrameWorldBounds(ctx.app, lo, hi);
    else
        ctx.app.Playback().FrameFocusActor(true);
}

void WardrobeFollowButton(UiContext& ctx, const Wardrobe& wardrobe, i32 slot) {
    WardrobeView& view = WardrobeViewOf(ctx.app);
    if (ui::RibbonIconButton("##wardrobefollow", ui::Icon::FrameSelected, i18n::tr("wardrobe.follow.tip"), true,
                             view.follow) != ui::RibbonPress::Main)
        return;
    view.follow = !view.follow;
    if (view.follow)
        WardrobeFollow(ctx, wardrobe, slot);
    else
        ctx.app.Playback().FrameFocusActor(true);
}

} // namespace whiteout::flakes

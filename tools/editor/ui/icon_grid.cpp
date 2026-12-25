#include "ui/icon_grid.h"

#include "icon.h"
#include "icon_paint.h"
#include "imgui_palette.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <utility>

namespace whiteout::flakes::ui {

namespace {

/// How long the arrows rest on a cell before it is picked.
constexpr f64 kRest = 0.3;

/// The grid the arrow keys move in: the one last clicked.
struct Keys {
    ImGuiID grid = 0;
    /// Where they moved to and have not picked yet, -1 for nowhere.
    i32 at = -1;
    f64 moved = 0.0;
};
Keys s_keys;

f32 Gap() {
    return std::max(2.0f, std::floor(ImGui::GetStyle().ItemSpacing.x * 0.5f));
}

i32 Columns(f32 cell, f32 width) {
    return std::max(1, static_cast<i32>(std::floor((width + Gap()) / (cell + Gap()))));
}

void Draw(ImDrawList* dl, const GridCell& cell, ImVec2 lo, ImVec2 hi, bool chosen, bool hovered) {
    // Every colour through the style's alpha, which a disabled grid lowers.
    const auto dim = [](ImU32 colour) { return ImGui::GetColorU32(colour); };
    const f32 rounding = ImGui::GetStyle().FrameRounding;
    const f32 edge = std::max(1.0f, std::floor(ImGui::GetFontSize() / 13.0f));
    dl->AddRectFilled(lo, hi, dim(WellColor()), rounding);
    const f32 pad = std::floor(edge * 2.0f);
    const ImVec2 a(lo.x + pad, lo.y + pad), b(hi.x - pad, hi.y - pad);
    const ImVec2 mid((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
    const f32 side = std::min(b.x - a.x, b.y - a.y);
    if (chosen)
        dl->AddRectFilled(lo, hi, ImGui::GetColorU32(PickedRowColor()), rounding);
    else if (hovered)
        dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBgHovered, 0.5f), rounding);
    if (cell.picture.width > 0) {
        if (cell.ground != 0)
            dl->AddRectFilled(a, b, dim(cell.ground));
        DrawGridPicture(dl, cell.picture, a, b, dim(cell.tint));
    } else if (cell.swatches > 0) {
        const f32 each = (b.x - a.x) / static_cast<f32>(cell.swatches);
        for (u32 s = 0; s < cell.swatches; ++s)
            dl->AddRectFilled(ImVec2(std::floor(a.x + each * static_cast<f32>(s)), a.y),
                              ImVec2(std::floor(a.x + each * static_cast<f32>(s + 1)), b.y), dim(cell.swatch[s]));
    } else if (cell.glyph.width > 0) {
        DrawGridPicture(dl, cell.glyph, ImVec2(mid.x - side * 0.36f, mid.y - side * 0.36f),
                        ImVec2(mid.x + side * 0.36f, mid.y + side * 0.36f), dim(IM_COL32(255, 255, 255, chosen ? 230 : 110)));
    } else if (cell.icon != Icon::None) {
        DrawIcon(dl, cell.icon, mid, std::min(side * 0.6f, IconLarge()), IconPaint::InkOn(WellColor(), WellInkQuiet()));
    } else if (cell.text != nullptr) {
        const ImVec2 size = MeasureWrapped(cell.text, b.x - a.x);
        dl->PushClipRect(a, b, true);
        AddWrappedText(dl, ImVec2(std::floor(mid.x - size.x * 0.5f), std::max(a.y, std::floor(mid.y - size.y * 0.5f))),
                       dim(chosen ? WellInk() : WellInkQuiet()), cell.text, b.x - a.x);
        dl->PopClipRect();
    }
    if (cell.text != nullptr && (cell.picture.width > 0 || cell.glyph.width > 0)) {
        const f32 line = ImGui::GetTextLineHeight();
        const std::string name = FitName(cell.text, b.x - a.x - 4.0f);
        dl->AddRectFilled(ImVec2(a.x, b.y - line), b, (WellColor() & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 190));
        dl->AddText(ImVec2(std::floor(mid.x - ImGui::CalcTextSize(name.c_str()).x * 0.5f), b.y - line), WellInk(),
                    name.c_str());
    }
    if (cell.count > 0) {
        const std::string number = std::to_string(cell.count);
        ImFont* font = ImGui::GetFont();
        const f32 size = std::floor(ImGui::GetFontSize() * 0.8f);
        const ImVec2 words = font->CalcTextSizeA(size, FLT_MAX, 0.0f, number.c_str());
        const ImVec2 at(b.x - words.x - pad, b.y - words.y);
        dl->AddRectFilled(ImVec2(at.x - pad, at.y), b, (WellColor() & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 200));
        dl->AddText(font, size, at, dim(WellInk()), number.c_str());
    }
    // The choice's colour in place of the cell's own.
    const ImU32 own = cell.frame != 0 ? cell.frame : ImGui::GetColorU32(ImGuiCol_Border);
    dl->AddRect(lo, hi, dim(chosen ? AccentInk(0.35f) : own), rounding, 0, chosen ? edge * 2.0f : edge);
}

} // namespace

void DrawGridPicture(ImDrawList* dl, const GridPicture& p, ImVec2 lo, ImVec2 hi, ImU32 tint) {
    const f32 scale = std::min((hi.x - lo.x) / static_cast<f32>(p.width), (hi.y - lo.y) / static_cast<f32>(p.height));
    const ImVec2 half(static_cast<f32>(p.width) * scale * 0.5f, static_cast<f32>(p.height) * scale * 0.5f);
    const ImVec2 mid((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
    dl->AddImage(static_cast<ImTextureID>(static_cast<u64>(p.texture)), ImVec2(mid.x - half.x, mid.y - half.y),
                 ImVec2(mid.x + half.x, mid.y + half.y), ImVec2(0, 0), ImVec2(1, 1), tint);
}

f32 IconGridSide(f32 wish, i32 least, f32 width) {
    const f32 columns = static_cast<f32>(std::max(least, Columns(wish, width)));
    return std::max(1.0f, std::floor((width + Gap()) / columns - Gap()));
}

f32 IconGridHeight(f32 cell, f32 rows) {
    return rows <= 0.0f ? 0.0f : std::floor(rows * cell + (std::ceil(rows) - 1.0f) * Gap());
}

i32 IconGridRows(i32 count, f32 cell, f32 width) {
    const i32 columns = Columns(cell, width);
    return (count + columns - 1) / columns;
}

i32 IconGrid(const IconGridSpec& spec) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImGuiID id = window->GetID(spec.id);
    const f32 gap = Gap();
    const f32 width = ImGui::GetContentRegionAvail().x;
    const i32 columns = Columns(spec.cell.x, width);
    const i32 rows = (spec.count + columns - 1) / columns;
    const ImVec2 step(spec.cell.x + gap, spec.cell.y + gap);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const auto cornerOf = [&](i32 i) {
        return ImVec2(origin.x + step.x * static_cast<f32>(i % columns), origin.y + step.y * static_cast<f32>(i / columns));
    };
    const auto reveal = [&](i32 i, ImGuiScrollFlags also) {
        const ImVec2 lo = cornerOf(i);
        ImGui::ScrollToRect(window, ImRect(lo, ImVec2(lo.x + spec.cell.x, lo.y + spec.cell.y)),
                            ImGuiScrollFlags_KeepVisibleEdgeY | also);
    };

    i32 picked = -1;
    const bool mine = s_keys.grid == id;
    if (mine && s_keys.at >= spec.count)
        s_keys.at = -1;
    if (mine && spec.count > 0 && ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput) {
        for (const auto& [key, by] : {std::pair{ImGuiKey_LeftArrow, -1}, std::pair{ImGuiKey_RightArrow, 1},
                                      std::pair{ImGuiKey_UpArrow, -columns}, std::pair{ImGuiKey_DownArrow, columns}}) {
            // Not the navigation's, which would leave the grid.
            ImGui::SetKeyOwner(key, id);
            if (!ImGui::IsKeyPressed(key, ImGuiInputFlags_Repeat, id))
                continue;
            const i32 from = s_keys.at >= 0 ? s_keys.at : spec.chosen;
            const i32 to = from < 0 ? 0 : from + by;
            if (to < 0 || to >= spec.count)
                continue;
            s_keys.at = to;
            s_keys.moved = ImGui::GetTime();
            reveal(to, 0);
        }
    }
    if (mine && s_keys.at >= 0 && ImGui::GetTime() - s_keys.moved >= kRest) {
        if (s_keys.at != spec.chosen)
            picked = s_keys.at;
        s_keys.at = -1;
    }
    if (spec.reveal && spec.chosen >= 0 && spec.chosen < spec.count)
        reveal(spec.chosen, ImGuiScrollFlags_NoScrollParent);
    const i32 chosen = mine && s_keys.at >= 0 ? s_keys.at : picked >= 0 ? picked : spec.chosen;

    const ImRect clip = window->ClipRect;
    const i32 first = std::clamp(static_cast<i32>(std::floor((clip.Min.y - origin.y) / step.y)), 0, rows);
    const i32 last = std::clamp(static_cast<i32>(std::ceil((clip.Max.y - origin.y) / step.y)), first, rows);
    ImGui::PushID(spec.id);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    for (i32 i = first * columns; i < std::min(last * columns, spec.count); ++i) {
        const ImVec2 lo = cornerOf(i);
        ImGui::SetCursorScreenPos(lo);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##cell", spec.cell)) {
            s_keys = {id, -1, 0.0};
            picked = i;
        }
        const bool hovered = ImGui::IsItemHovered();
        const GridCell cell = spec.at(i);
        Draw(window->DrawList, cell, lo, ImVec2(lo.x + spec.cell.x, lo.y + spec.cell.y), cell.on || i == chosen,
             hovered);
        if (hovered && spec.tip)
            spec.tip(i);
        ImGui::PopID();
    }
    ImGui::PopItemFlag();
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(std::min(width, step.x * static_cast<f32>(std::min(columns, spec.count)) - gap),
                        std::max(0.0f, step.y * static_cast<f32>(rows) - gap)));
    return picked;
}

} // namespace whiteout::flakes::ui

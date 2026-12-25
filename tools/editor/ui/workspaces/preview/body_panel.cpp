#include "ui/workspaces/preview/body_panel.h"

#include "icon.h"
#include "ui/widgets.h"
#include "ui/workspaces/preview/wardrobe_kit.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

/// A long list scrolls in a box of its own past this many rows, the last of
/// them cut to say so.
constexpr f32 kMostRows = 4.5f;

} // namespace

bool BodyPanelUp(const ViewerApp& app) {
    const Wardrobe* up = WardrobeUp(app);
    return up && !up->Has().who && up->Who() == Wardrobe::Kind::Player;
}

i32 BuildBodyRow(const BodyRow& row, ui::IconGridSpec grid) {
    const bool open = ui::Section(row.key, ui::Icon::None, row.open, row.heading.c_str());
    if (row.counted) {
        const std::string count = std::to_string(grid.count);
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        const f32 pad = ImGui::GetStyle().FramePadding.x;
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(hi.x - ImGui::CalcTextSize(count.c_str()).x - pad, lo.y + ImGui::GetStyle().FramePadding.y),
            ImGui::GetColorU32(ImGuiCol_TextDisabled), count.c_str());
    }
    if (!open)
        return -1;
    const f32 room = ImGui::GetContentRegionAvail().x;
    // Names stand in as many columns as asked, pictures in four at least.
    const auto cellIn = [&](f32 width) {
        if (row.columns > 0)
            return ImVec2(ui::IconGridSide(width / static_cast<f32>(row.columns), row.columns, width),
                          ImGui::GetFrameHeight() + ImGui::GetTextLineHeight() * static_cast<f32>(row.lines - 1));
        const f32 side = ui::IconGridSide(ImGui::GetFontSize() * row.side, 4, width);
        return ImVec2(side, side);
    };
    grid.cell = cellIn(room);
    const bool box = static_cast<f32>(ui::IconGridRows(grid.count, grid.cell.x, room)) > kMostRows;
    if (box) {
        grid.cell = cellIn(room - ImGui::GetStyle().ScrollbarSize);
        ImGui::BeginChild(row.key, ImVec2(0.0f, ui::IconGridHeight(grid.cell.y, kMostRows)));
        grid.reveal = ImGui::IsWindowAppearing();
    }
    const i32 picked = ui::IconGrid(grid);
    if (box)
        ImGui::EndChild();
    return picked == grid.chosen ? -1 : picked;
}

} // namespace whiteout::flakes

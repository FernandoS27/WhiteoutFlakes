#include "imgui_wheel.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::tools {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kTwoPi = 6.28318530717958647692f;

/// The plate the ring sits on, so a pale model behind it does not swallow the
/// labels. Slightly darker than a popup's, because this one has no border.
constexpr ImU32 kPlate = IM_COL32(20, 23, 29, 225);
constexpr ImU32 kWedge = IM_COL32(255, 150, 40, 62);
constexpr ImU32 kWedgeEdge = IM_COL32(255, 150, 40, 170);
constexpr ImU32 kSpoke = IM_COL32(150, 152, 162, 70);
constexpr ImU32 kRefusal = IM_COL32(255, 115, 90, 255);
constexpr ImU32 kHintPlate = IM_COL32(18, 22, 28, 215);

f32 Wrapped(f32 angle) {
    while (angle < 0.0f)
        angle += kTwoPi;
    while (angle >= kTwoPi)
        angle -= kTwoPi;
    return angle;
}

/// The direction sector @p index points, on the screen: North is up, which is
/// -Y, and the ring runs clockwise from there.
ImVec2 DirectionOf(i32 index, i32 count) {
    const f32 angle = kTwoPi * static_cast<f32>(index) / static_cast<f32>(count);
    return ImVec2(std::sin(angle), -std::cos(angle));
}

ImU32 Faded(ImU32 col, f32 by) {
    const f32 a = static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) * by;
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
}

void CentredText(ImDrawList* dl, ImVec2 at, const char* text, ImU32 col) {
    const ImVec2 size = ImGui::CalcTextSize(text);
    dl->AddText(ImVec2(at.x - size.x * 0.5f, at.y - size.y * 0.5f), col, text);
}

/// A toggle's state at @p at: filled for on, an open ring for off. Nothing for
/// `None`, which is what keeps a ring of plain commands pixel-identical.
void CheckPip(ImDrawList* dl, ImVec2 at, f32 radius, WheelCheck check, ImU32 col) {
    if (check == WheelCheck::On)
        dl->AddCircleFilled(at, radius, col, 12);
    else if (check == WheelCheck::Off)
        dl->AddCircle(at, radius, col, 12, 1.4f);
}

} // namespace

i32 SectorAt(ImVec2 centre, ImVec2 pointer, i32 count, f32 deadZone) {
    if (count <= 0)
        return kNoSector;
    const f32 dx = pointer.x - centre.x;
    const f32 dy = pointer.y - centre.y;
    if (dx * dx + dy * dy <= deadZone * deadZone)
        return kNoSector;
    // Zero at North, growing clockwise — the order the sectors are drawn in.
    const f32 step = kTwoPi / static_cast<f32>(count);
    const f32 angle = Wrapped(std::atan2(dx, -dy) + step * 0.5f);
    const i32 sector = static_cast<i32>(angle / step);
    // A pointer exactly on 2π lands one past the end after the rounding above.
    return sector >= count ? 0 : sector;
}

i32 SectorInReach(ImVec2 centre, ImVec2 pointer, i32 count, const WheelStyle& style) {
    const f32 dx = pointer.x - centre.x;
    const f32 dy = pointer.y - centre.y;
    const f32 edge = style.radius + style.reach;
    if (dx * dx + dy * dy > edge * edge)
        return kNoSector;
    return SectorAt(centre, pointer, count, style.deadZone);
}

i32 WheelHit(ImVec2 centre, ImVec2 pointer, i32 count, const WheelStyle& style, bool hasCentre) {
    const f32 dx = pointer.x - centre.x;
    const f32 dy = pointer.y - centre.y;
    if (hasCentre && dx * dx + dy * dy <= style.deadZone * style.deadZone)
        return kCentre;
    return SectorInReach(centre, pointer, count, style);
}

WheelLayout LayoutWheel(i32 sectorCount, i32 listRows, const WheelStyle& style) {
    const f32 row = style.rowHeight > 0.0f ? style.rowHeight : ImGui::GetFrameHeight();
    const f32 outer = style.radius + style.reach;
    WheelLayout layout;
    layout.centre = ImVec2(outer, outer);
    layout.size = ImVec2(std::max(outer * 2.0f, style.rowWidth),
                         outer * 2.0f + (listRows > 0 ? row * static_cast<f32>(listRows) + 6.0f
                                                      : 0.0f));
    if (sectorCount <= 0)
        layout.centre.y = outer * 0.25f;
    layout.centre.x = layout.size.x * 0.5f;
    return layout;
}

i32 DrawWheel(ImDrawList* dl, ImVec2 centre, std::span<const WheelItem> items, i32 sectorCount,
              const WheelStyle& style, i32* hovered, const WheelItem* centreItem) {
    if (hovered)
        *hovered = kNoSector;
    if (!dl || items.empty())
        return kNoSector;
    sectorCount = std::clamp(sectorCount, 0, static_cast<i32>(items.size()));

    const ImGuiIO& io = ImGui::GetIO();
    const f32 fade = style.dimmed ? 0.35f : 1.0f;
    const bool live = !style.dimmed && ImGui::IsMousePosValid();
    const f32 outer = style.radius + style.reach;
    const f32 row = style.rowHeight > 0.0f ? style.rowHeight : ImGui::GetFrameHeight();
    // The glyph's BOX is generous — the ribbon's icons put their ink in the
    // middle 60 % of it, and at one line high that reads as a smudge — while
    // the label's offsets stay in font sizes, so a bigger box does not push the
    // sectors apart.
    const f32 line = ImGui::GetFontSize();
    const f32 iconSize = line * 1.7f;
    // Off the ring's own size rather than a constant of its own, so a wheel
    // styled larger carries its pips up with it.
    const f32 pip = style.radius * 0.05f;

    const ImU32 text = Faded(ImGui::GetColorU32(ImGuiCol_Text), fade);
    const ImU32 disabled = Faded(ImGui::GetColorU32(ImGuiCol_TextDisabled), fade);

    // Where the overflow list will go, needed before the ring is drawn: a
    // pointer on a ROW fires that row, so the ring must not also light a wedge
    // behind it. Two things lit and one of them live is a picture that lies
    // about what the click will do.
    const i32 listRows = static_cast<i32>(items.size()) - sectorCount;
    const ImVec2 rowTop(centre.x - style.rowWidth * 0.5f, centre.y + outer + 4.0f);
    const ImVec2 rowEnd(rowTop.x + style.rowWidth, rowTop.y + row * static_cast<f32>(listRows));
    const bool inRows = live && listRows > 0 && io.MousePos.x >= rowTop.x &&
                        io.MousePos.x < rowEnd.x && io.MousePos.y >= rowTop.y &&
                        io.MousePos.y < rowEnd.y;

    // ---- The ring ----
    i32 pick = kNoSector;
    if (sectorCount > 0) {
        dl->AddCircleFilled(centre, outer, Faded(kPlate, fade), 64);
        const i32 under = live && !inRows
                              ? SectorInReach(centre, io.MousePos, sectorCount, style)
                              : kNoSector;
        const f32 step = kTwoPi / static_cast<f32>(sectorCount);
        // ImGui's arcs measure from +X counter-clockwise on a Y-down screen,
        // which reads as clockwise; North is -90 degrees there.
        for (i32 i = 0; i < sectorCount; ++i) {
            const f32 from = -kPi * 0.5f + step * (static_cast<f32>(i) - 0.5f);
            if (i == under && items[static_cast<usize>(i)].enabled) {
                dl->PathArcTo(centre, style.deadZone, from, from + step, 16);
                dl->PathArcTo(centre, outer, from + step, from, 16);
                dl->PathFillConvex(Faded(kWedge, fade));
                dl->PathArcTo(centre, style.deadZone, from, from + step, 16);
                dl->PathArcTo(centre, outer, from + step, from, 16);
                dl->PathStroke(Faded(kWedgeEdge, fade), ImDrawFlags_Closed, 1.2f);
            }
            const ImVec2 spoke = ImVec2(std::cos(from), std::sin(from));
            dl->AddLine(ImVec2(centre.x + spoke.x * style.deadZone,
                               centre.y + spoke.y * style.deadZone),
                        ImVec2(centre.x + spoke.x * outer, centre.y + spoke.y * outer),
                        Faded(kSpoke, fade), 1.0f);
        }
        dl->AddCircle(centre, style.deadZone, Faded(kSpoke, fade), 24, 1.0f);
        if (centreItem) {
            const bool inCentre = live && !inRows &&
                                  WheelHit(centre, io.MousePos, sectorCount, style, true) == kCentre;
            if (inCentre && centreItem->enabled)
                dl->AddCircleFilled(centre, style.deadZone, Faded(kWedge, fade), 24);
            // The label on a plate of its own: wider than the dead zone, and
            // read over the spokes.
            const ImVec2 size = ImGui::CalcTextSize(centreItem->label);
            dl->AddRectFilled(ImVec2(centre.x - size.x * 0.5f - 4.0f, centre.y - size.y * 0.5f - 2.0f),
                              ImVec2(centre.x + size.x * 0.5f + 4.0f, centre.y + size.y * 0.5f + 2.0f),
                              Faded(kPlate, fade), 3.0f);
            CentredText(dl, centre, centreItem->label, centreItem->enabled ? text : disabled);
            if (inCentre)
                pick = kCentre;
        }

        for (i32 i = 0; i < sectorCount; ++i) {
            const WheelItem& item = items[static_cast<usize>(i)];
            const ImVec2 dir = DirectionOf(i, sectorCount);
            const ImVec2 at(centre.x + dir.x * style.radius, centre.y + dir.y * style.radius);
            const ImU32 col = item.enabled ? text : disabled;
            if (item.icon != ui::Icon::None)
                ui::DrawIcon(dl, item.icon, ImVec2(at.x, at.y - line * 0.7f), iconSize, col);
            const f32 labelY = at.y + line * 0.55f;
            CentredText(dl, ImVec2(at.x, labelY), item.label, col);
            if (item.check != WheelCheck::None) {
                const f32 half = ImGui::CalcTextSize(item.label).x * 0.5f;
                CheckPip(dl, ImVec2(at.x - half - pip - 4.0f, labelY), pip, item.check, col);
            }
            if (item.swatch != 0) {
                const f32 half = ImGui::CalcTextSize(item.label).x * 0.5f;
                dl->AddCircleFilled(ImVec2(at.x + half + pip * 1.3f + 4.0f, labelY), pip * 1.3f,
                                    Faded(item.swatch, fade), 12);
            }
            if (item.submenu)
                CentredText(dl, ImVec2(at.x, at.y + line * 1.55f), ">", col);
        }
        if (under != kNoSector)
            pick = under;
    }

    // ---- The overflow list, under the ring ----
    if (listRows > 0)
        dl->AddRectFilled(rowTop, rowEnd, Faded(kPlate, fade), 4.0f);
    for (i32 r = 0; r < listRows; ++r) {
        const WheelItem& item = items[static_cast<usize>(sectorCount + r)];
        const ImVec2 lo(rowTop.x, rowTop.y + row * static_cast<f32>(r));
        const ImVec2 hi(rowTop.x + style.rowWidth, lo.y + row);
        const bool on = live && io.MousePos.x >= lo.x && io.MousePos.x < hi.x &&
                        io.MousePos.y >= lo.y && io.MousePos.y < hi.y;
        if (on) {
            if (item.enabled)
                dl->AddRectFilled(lo, hi, Faded(kWedge, fade), 3.0f);
            pick = sectorCount + r;
        }
        const ImU32 col = item.enabled ? text : disabled;
        const f32 textY = lo.y + (row - ImGui::GetFontSize()) * 0.5f;
        // The pip takes the icon's slot: a row that toggles is read for
        // WHETHER, not for what, and nothing reflows when one of a list has a
        // picture and its neighbour a state.
        if (item.check != WheelCheck::None)
            CheckPip(dl, ImVec2(lo.x + 12.0f, lo.y + row * 0.5f), pip, item.check, col);
        else if (item.icon != ui::Icon::None)
            ui::DrawIcon(dl, item.icon, ImVec2(lo.x + 12.0f, lo.y + row * 0.5f), line * 1.6f, col);
        else if (item.swatch != 0)
            dl->AddCircleFilled(ImVec2(lo.x + 12.0f, lo.y + row * 0.5f), pip * 1.3f, Faded(item.swatch, fade), 12);
        dl->AddText(ImVec2(lo.x + 24.0f, textY), col, item.label);
        if (item.submenu)
            dl->AddText(ImVec2(hi.x - 14.0f, textY), col, ">");
    }

    if (hovered)
        *hovered = pick;
    if (pick == kNoSector || style.dimmed)
        return kNoSector;

    // The hovered item says its piece beside the pointer, the way a refused key
    // drag does — a sector that does nothing and explains nothing is a dead
    // button, and one that quietly does less than its name says is worse.
    const WheelItem& item = pick == kCentre ? *centreItem : items[static_cast<usize>(pick)];
    if (item.note && *item.note) {
        const ImVec2 size = ImGui::CalcTextSize(item.note);
        const ImVec2 at(io.MousePos.x + 16.0f, io.MousePos.y + 16.0f);
        dl->AddRectFilled(ImVec2(at.x - 5.0f, at.y - 3.0f),
                          ImVec2(at.x + size.x + 5.0f, at.y + size.y + 3.0f), kHintPlate, 3.0f);
        dl->AddText(at, item.enabled ? text : kRefusal, item.note);
    }
    if (!item.enabled)
        return kNoSector;
    // The wheel opened on a RELEASE, so the click that opened it cannot also
    // fire a sector (§6).
    return ImGui::IsMouseClicked(ImGuiMouseButton_Left) ? pick : kNoSector;
}

} // namespace whiteout::flakes::tools

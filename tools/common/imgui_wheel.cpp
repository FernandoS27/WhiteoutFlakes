#include "imgui_wheel.h"

#include "imgui_palette.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace whiteout::flakes::tools {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kTwoPi = 6.28318530717958647692f;

/// The band the sectors sit on. All but opaque: the model under the wheel is
/// white lines on colour, and at a plate's usual alpha they ran through every
/// label on it.
constexpr ImU32 kPlate = IM_COL32(22, 26, 33, 252);
/// The dead zone at the centre, left half clear: what was clicked is under it.
constexpr ImU32 kHub = IM_COL32(22, 26, 33, 140);
constexpr ImU32 kRim = IM_COL32(255, 255, 255, 30);
constexpr ImU32 kTick = IM_COL32(255, 255, 255, 40);
/// A dark line round the band, so it keeps an edge over a dark model too.
constexpr ImU32 kShade = IM_COL32(0, 0, 0, 90);
constexpr ImU32 kRefusal = IM_COL32(255, 115, 90, 255);
/// How far a sector under the pointer swells past the ring, and the room
/// @ref LayoutWheel leaves round the ring for that and for a submenu's tab.
constexpr f32 kSwell = 5.0f;
constexpr f32 kBleed = 12.0f;
/// The gap a lit sector keeps from its neighbours, each side.
constexpr f32 kGap = 1.5f;
/// Between the ring and the list under it: clear of a swollen sector and of a
/// submenu tab at the foot of the ring.
constexpr f32 kListGap = 12.0f;
/// How long a sector takes to light, and a ring to open, in seconds.
constexpr f32 kLight = 0.09f;
constexpr f32 kOpen = 0.14f;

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
    const f32 a = static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) * std::clamp(by, 0.0f, 1.0f);
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
}

ImU32 Mixed(ImU32 a, ImU32 b, f32 t) {
    const ImVec4 from = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 to = ImGui::ColorConvertU32ToFloat4(b);
    t = std::clamp(t, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
                                                 from.z + (to.z - from.z) * t, from.w + (to.w - from.w) * t));
}

/// @p text up to @p end (all of it when null), centred on @p at.
void CentredText(ImDrawList* dl, ImVec2 at, const char* text, const char* end, ImU32 col) {
    const ImVec2 size = ImGui::CalcTextSize(text, end);
    dl->AddText(ImVec2(std::floor(at.x - size.x * 0.5f), std::floor(at.y - size.y * 0.5f)), col, text, end);
}

/// Where @p label breaks into two lines: the space that leaves the wider of
/// the two as narrow as it can be. Null when it fits @p width as it is, or has
/// no space to break at.
const char* BreakOf(const char* label, f32 width) {
    if (ImGui::CalcTextSize(label).x <= width)
        return nullptr;
    const char* best = nullptr;
    f32 bestWide = FLT_MAX;
    for (const char* s = label; *s != '\0'; ++s) {
        if (*s != ' ')
            continue;
        const f32 wide = std::max(ImGui::CalcTextSize(label, s).x, ImGui::CalcTextSize(s + 1).x);
        if (wide < bestWide) {
            bestWide = wide;
            best = s;
        }
    }
    return best;
}

/// A toggle's state at @p at: filled for on, an open ring for off. Nothing for
/// `None`, so a ring of plain commands carries no pips.
void CheckPip(ImDrawList* dl, ImVec2 at, f32 radius, WheelCheck check, ImU32 on, ImU32 off) {
    if (check == WheelCheck::On)
        dl->AddCircleFilled(at, radius * 1.15f, on, 12);
    else if (check == WheelCheck::Off)
        dl->AddCircle(at, radius, off, 12, 1.4f);
}

/// A chevron at @p at pointing along @p dir: there is more that way.
void Chevron(ImDrawList* dl, ImVec2 at, ImVec2 dir, f32 size, ImU32 col) {
    const ImVec2 side(-dir.y, dir.x);
    const ImVec2 tip(at.x + dir.x * size * 0.5f, at.y + dir.y * size * 0.5f);
    const ImVec2 tail(at.x - dir.x * size * 0.5f, at.y - dir.y * size * 0.5f);
    dl->AddLine(ImVec2(tail.x + side.x * size, tail.y + side.y * size), tip, col, 1.6f);
    dl->AddLine(ImVec2(tail.x - side.x * size, tail.y - side.y * size), tip, col, 1.6f);
}

/// How far a thing is lit, 0-1, one frame nearer @p on. Kept in the window's
/// storage under @p key, and settled at once when the chrome does not ease.
f32 Lit(ImGuiID key, bool on) {
    ImGuiStorage* memory = ImGui::GetStateStorage();
    const f32 target = on ? 1.0f : 0.0f;
    f32 value = memory->GetFloat(key, 0.0f);
    if (!ui::Motion()) {
        value = target;
    } else {
        const f32 step = ImGui::GetIO().DeltaTime / kLight;
        value = target > value ? std::min(target, value + step) : std::max(target, value - step);
    }
    memory->SetFloat(key, value);
    return value * value * (3.0f - 2.0f * value);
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
    layout.size = ImVec2(std::max(outer * 2.0f, style.rowWidth) + kBleed * 2.0f,
                         outer * 2.0f + kBleed * 2.0f +
                             (listRows > 0 ? row * static_cast<f32>(listRows) + kListGap : 0.0f));
    layout.centre = ImVec2(layout.size.x * 0.5f, sectorCount > 0 ? outer + kBleed : outer * 0.25f);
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
    const bool live = !style.dimmed && ImGui::IsMousePosValid();
    const f32 outer = style.radius + style.reach;
    const f32 row = style.rowHeight > 0.0f ? style.rowHeight : ImGui::GetFrameHeight();
    const f32 line = ImGui::GetFontSize();
    const f32 iconSize = ui::IconLarge();
    // Off the ring's own size rather than a constant of its own, so a wheel
    // styled larger carries its pips up with it.
    const f32 pip = style.radius * 0.05f;

    // ---- What moves ----
    // A ring opens out of its centre, and what the pointer is on lights rather
    // than switching on. Kept by ring, so a second ring opens while the first
    // sits still; a ring that was not drawn last frame is one that just opened.
    ImGuiStorage* memory = ImGui::GetStateStorage();
    const ImGuiID ring = ImGui::GetID("##wheel") + static_cast<ImGuiID>(style.radius) * 257u;
    const auto lightOf = [&](usize index) { return ring + 2u + static_cast<ImGuiID>(index); };
    const i32 frame = ImGui::GetFrameCount();
    if (memory->GetInt(ring, -2) != frame - 1) {
        memory->SetFloat(ring + 1u, 0.0f);
        for (usize i = 0; i <= items.size(); ++i)
            memory->SetFloat(lightOf(i), 0.0f);
    }
    memory->SetInt(ring, frame);
    const f32 opened =
        ui::Motion() ? std::min(1.0f, memory->GetFloat(ring + 1u, 0.0f) + io.DeltaTime / kOpen) : 1.0f;
    memory->SetFloat(ring + 1u, opened);
    const f32 eased = 1.0f - (1.0f - opened) * (1.0f - opened) * (1.0f - opened);
    const f32 grown = 0.86f + 0.14f * eased;
    const f32 show = std::min(1.0f, opened * 1.8f);
    // A dimmed ring is the one a second ring was opened from: it keeps its
    // band, and what is on it stands back.
    const f32 back = style.dimmed ? 0.32f : 1.0f;

    const ImU32 accent = style.accent != 0 ? (style.accent | IM_COL32_A_MASK) : ImGui::GetColorU32(ImGuiCol_ButtonActive);
    // The plate is dark under either interface, so its inks are a well's.
    const ImU32 plain = ui::WellInk();
    const ImU32 grey = ui::WellInkQuiet();
    const ImU32 solid = kPlate | IM_COL32_A_MASK;
    // What a lit sector or row is filled with: the plate, well on its way to
    // the accent. Mixed, not washed over the plate — the hosts blend in linear
    // light, where a wash comes out several times as strong as it is written.
    const ImU32 wedge = Mixed(solid, accent, 0.46f);
    const ImU32 ice = Mixed(accent, IM_COL32_WHITE, 0.55f);
    // An icon's mark goes as its sector lights: on the accent it would be one
    // colour on another.
    const auto paintOf = [&](const WheelItem& item, f32 glow, f32 fade) {
        const ui::IconPaint paint =
            item.enabled ? ui::IconPaint::Between(ui::IconPaint::On(solid, plain),
                                                  ui::IconPaint::InkOn(wedge, IM_COL32_WHITE), glow)
                         : ui::IconPaint::InkOn(solid, grey);
        return paint.Faded(fade);
    };

    // Where the overflow list will go, needed before the ring is drawn: a
    // pointer on a ROW fires that row, so the ring must not also light a wedge
    // behind it. Two things lit and one of them live is a picture that lies
    // about what the click will do.
    const i32 listRows = static_cast<i32>(items.size()) - sectorCount;
    const ImVec2 rowTop(centre.x - style.rowWidth * 0.5f, centre.y + outer + kListGap);
    const ImVec2 rowEnd(rowTop.x + style.rowWidth, rowTop.y + row * static_cast<f32>(listRows));
    const bool inRows = live && listRows > 0 && io.MousePos.x >= rowTop.x &&
                        io.MousePos.x < rowEnd.x && io.MousePos.y >= rowTop.y &&
                        io.MousePos.y < rowEnd.y;

    // ---- The ring ----
    i32 pick = kNoSector;
    if (sectorCount > 0) {
        const i32 under = live && !inRows
                              ? SectorInReach(centre, io.MousePos, sectorCount, style)
                              : kNoSector;
        const f32 inner = style.deadZone * grown;
        const f32 rim = outer * grown;
        const f32 depth = rim - inner;
        dl->AddCircle(centre, rim + 1.5f, Faded(kShade, show), 96, 3.0f);
        dl->AddCircle(centre, (inner + rim) * 0.5f, Faded(kPlate, show), 96, depth);
        // A second ring's dead zone is the first ring, which it leaves alone.
        if (!style.nested)
            dl->AddCircleFilled(centre, inner, Faded(kHub, show), 48);
        dl->AddCircle(centre, rim, Faded(kRim, show), 96, 1.0f);
        dl->AddCircle(centre, inner, Faded(kRim, show), 48, 1.0f);

        const f32 step = kTwoPi / static_cast<f32>(sectorCount);
        std::vector<f32> lit(static_cast<usize>(sectorCount));
        // ImGui's arcs measure from +X counter-clockwise on a Y-down screen,
        // which reads as clockwise; North is -90 degrees there.
        for (i32 i = 0; i < sectorCount; ++i) {
            const WheelItem& item = items[static_cast<usize>(i)];
            const f32 from = -kPi * 0.5f + step * (static_cast<f32>(i) - 0.5f);
            // A tick off the hub where two sectors meet: enough to say where
            // one ends, and short of the labels, which may run past it.
            if (sectorCount > 1) {
                const ImVec2 spoke(std::cos(from), std::sin(from));
                const f32 tip = inner + depth * 0.22f;
                dl->AddLine(ImVec2(centre.x + spoke.x * inner, centre.y + spoke.y * inner),
                            ImVec2(centre.x + spoke.x * tip, centre.y + spoke.y * tip), Faded(kTick, show * back),
                            1.0f);
            }
            // Lit under the pointer; and on the ring behind, held lit for the
            // sector the second ring came out of.
            const bool on = (i == under && item.enabled) || (style.dimmed && i == style.held);
            const f32 glow = Lit(lightOf(static_cast<usize>(i)), on);
            lit[static_cast<usize>(i)] = glow;
            if (glow <= 0.0f)
                continue;
            const f32 edge = rim + (style.dimmed ? 0.0f : kSwell * glow);
            const f32 gapIn = std::asin(std::min(1.0f, kGap / std::max(inner, 1.0f)));
            const f32 gapOut = std::asin(std::min(1.0f, kGap / edge));
            dl->PathArcTo(centre, inner, from + gapIn, from + step - gapIn);
            dl->PathArcTo(centre, edge, from + step - gapOut, from + gapOut);
            dl->PathFillConcave(Faded(wedge, show * glow));
            dl->PathArcTo(centre, edge - 1.0f, from + gapOut, from + step - gapOut);
            dl->PathStroke(Faded(accent, show * glow), ImDrawFlags_None, 2.0f);
        }

        // Which way the pointer lies, on the hub's rim: a ring is aimed at
        // rather than pointed into, and this is the aim.
        if (live && !inRows) {
            const f32 dx = io.MousePos.x - centre.x;
            const f32 dy = io.MousePos.y - centre.y;
            const f32 away = std::sqrt(dx * dx + dy * dy);
            if (away > style.deadZone && away <= outer) {
                const ImVec2 dir(dx / away, dy / away);
                const ImVec2 side(-dir.y, dir.x);
                const ImVec2 foot(centre.x + dir.x * (inner + 2.0f), centre.y + dir.y * (inner + 2.0f));
                dl->AddTriangleFilled(ImVec2(foot.x + side.x * 5.0f, foot.y + side.y * 5.0f),
                                      ImVec2(foot.x + dir.x * 8.0f, foot.y + dir.y * 8.0f),
                                      ImVec2(foot.x - side.x * 5.0f, foot.y - side.y * 5.0f), Faded(ice, show));
            }
        }

        if (centreItem) {
            const bool inCentre = live && !inRows &&
                                  WheelHit(centre, io.MousePos, sectorCount, style, true) == kCentre;
            const f32 glow = Lit(lightOf(items.size()), inCentre && centreItem->enabled);
            if (glow > 0.0f)
                dl->AddCircleFilled(centre, inner, Faded(wedge, show * glow), 48);
            // The label on a plate of its own: it is wider than the dead zone.
            const ImVec2 size = ImGui::CalcTextSize(centreItem->label);
            dl->AddRectFilled(ImVec2(centre.x - size.x * 0.5f - 5.0f, centre.y - size.y * 0.5f - 3.0f),
                              ImVec2(centre.x + size.x * 0.5f + 5.0f, centre.y + size.y * 0.5f + 3.0f),
                              Faded(Mixed(solid, wedge, glow), show), 4.0f);
            CentredText(dl, centre, centreItem->label, nullptr, Faded(centreItem->enabled ? plain : grey, show));
            if (inCentre)
                pick = kCentre;
        }

        for (i32 i = 0; i < sectorCount; ++i) {
            const WheelItem& item = items[static_cast<usize>(i)];
            const f32 glow = lit[static_cast<usize>(i)];
            // The ring behind keeps its pictures and gives up its words, all
            // but the one that says which way the second ring came.
            const bool kept = style.dimmed && i == style.held;
            const f32 fade = show * (kept ? 1.0f : back);
            const ImVec2 dir = DirectionOf(i, sectorCount);
            const ImVec2 at(centre.x + dir.x * style.radius * grown, centre.y + dir.y * style.radius * grown);
            const ImU32 col = Faded(item.enabled ? Mixed(plain, IM_COL32_WHITE, glow) : grey, fade);
            // A label wider than its sector takes two lines. Across the top
            // and bottom of the ring the room is the sector's chord, and at
            // its sides, where a label runs along the band, the band.
            const f32 chord = 2.0f * style.radius * std::sin(std::min(step, kPi) * 0.5f) - 8.0f;
            const f32 room = chord + (std::max(chord, style.reach * 2.0f - 12.0f) - chord) * std::abs(dir.x);
            const char* cut = BreakOf(item.label, std::max(room, line * 3.0f));
            // Icon and label are one block, the sector's middle at its own.
            const f32 labelY = at.y + (cut ? line * 0.15f : line * 0.65f) + 2.0f;
            const f32 iconY = labelY - line * 0.5f - 3.0f - iconSize * 0.5f;
            if (item.icon != ui::Icon::None)
                ui::DrawIcon(dl, item.icon, ImVec2(at.x, iconY), iconSize, paintOf(item, glow, fade));
            if (!style.dimmed || kept) {
                CentredText(dl, ImVec2(at.x, labelY), item.label, cut, col);
                if (cut)
                    CentredText(dl, ImVec2(at.x, labelY + line), cut + 1, nullptr, col);
                const f32 half = ImGui::CalcTextSize(item.label, cut).x * 0.5f;
                if (item.check != WheelCheck::None)
                    CheckPip(dl, ImVec2(at.x - half - pip - 5.0f, labelY), pip, item.check, Faded(ice, fade),
                             Faded(grey, fade));
                if (item.swatch != 0)
                    dl->AddCircleFilled(ImVec2(at.x + half + pip * 1.3f + 5.0f, labelY), pip * 1.3f,
                                        Faded(item.swatch, fade), 12);
            }
            // A sector that opens another ring wears a tab on the rim, pointing
            // out to where that ring will be.
            if (item.submenu) {
                const f32 edge = rim + (style.dimmed ? 0.0f : kSwell * glow);
                const ImVec2 tab(centre.x + dir.x * (edge + 1.0f), centre.y + dir.y * (edge + 1.0f));
                dl->AddCircleFilled(tab, 8.0f, Faded(Mixed(solid, wedge, glow), fade), 20);
                dl->AddCircle(tab, 8.0f, Faded(Mixed(kRim, accent, glow), fade), 20, 1.0f);
                Chevron(dl, tab, dir, 3.6f, col);
            }
        }
        if (under != kNoSector)
            pick = under;
    }

    // ---- The overflow list, under the ring ----
    // Not under the ring behind: a second ring hangs its own list there.
    if (listRows > 0 && !style.dimmed) {
        const f32 drop = (1.0f - eased) * 8.0f;
        dl->AddRectFilled(ImVec2(rowTop.x, rowTop.y - drop), ImVec2(rowEnd.x, rowEnd.y - drop), Faded(kPlate, show),
                          6.0f);
        dl->AddRect(ImVec2(rowTop.x, rowTop.y - drop), ImVec2(rowEnd.x, rowEnd.y - drop), Faded(kRim, show), 6.0f);
        for (i32 r = 0; r < listRows; ++r) {
            const usize index = static_cast<usize>(sectorCount + r);
            const WheelItem& item = items[index];
            const ImVec2 lo(rowTop.x, rowTop.y + row * static_cast<f32>(r));
            const ImVec2 hi(rowTop.x + style.rowWidth, lo.y + row);
            const bool on = live && io.MousePos.x >= lo.x && io.MousePos.x < hi.x &&
                            io.MousePos.y >= lo.y && io.MousePos.y < hi.y;
            if (on)
                pick = sectorCount + r;
            const f32 glow = Lit(lightOf(index), on && item.enabled);
            const f32 y = lo.y - drop;
            if (glow > 0.0f)
                dl->AddRectFilled(ImVec2(lo.x + 2.0f, y + 1.0f), ImVec2(hi.x - 2.0f, y + row - 1.0f),
                                  Faded(wedge, show * glow), 4.0f);
            const ImU32 col = Faded(item.enabled ? Mixed(plain, IM_COL32_WHITE, glow) : grey, show);
            const f32 textY = std::floor(y + (row - ImGui::GetFontSize()) * 0.5f);
            // The pip takes the icon's slot: a row that toggles is read for
            // WHETHER, not for what, and nothing reflows when one of a list has
            // a picture and its neighbour a state.
            const ImVec2 slot(lo.x + 15.0f, y + row * 0.5f);
            if (item.check != WheelCheck::None)
                CheckPip(dl, slot, pip, item.check, Faded(ice, show), Faded(grey, show));
            else if (item.icon != ui::Icon::None)
                ui::DrawIcon(dl, item.icon, slot, ui::IconSmall(), paintOf(item, glow, show));
            else if (item.swatch != 0)
                dl->AddCircleFilled(slot, pip * 1.3f, Faded(item.swatch, show), 12);
            dl->AddText(ImVec2(lo.x + 30.0f, textY), col, item.label);
            if (item.submenu)
                Chevron(dl, ImVec2(hi.x - 13.0f, y + row * 0.5f), ImVec2(1.0f, 0.0f), 3.6f, col);
        }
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
        const ImVec2 lo(at.x - 7.0f, at.y - 4.0f);
        const ImVec2 hi(at.x + size.x + 7.0f, at.y + size.y + 4.0f);
        // Over everything rather than on the wheel's own list: it hangs off
        // the pointer, which can be at the edge of the wheel's window.
        ImDrawList* over = ImGui::GetForegroundDrawList();
        over->AddRectFilled(lo, hi, kPlate, 4.0f);
        over->AddRect(lo, hi, kRim, 4.0f);
        over->AddText(at, item.enabled ? plain : kRefusal, item.note);
    }
    if (!item.enabled)
        return kNoSector;
    // The wheel opened on a RELEASE, so the click that opened it cannot also
    // fire a sector (§6).
    return ImGui::IsMouseClicked(ImGuiMouseButton_Left) ? pick : kNoSector;
}

} // namespace whiteout::flakes::tools

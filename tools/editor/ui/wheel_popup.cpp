#include "ui/wheel_popup.h"
#include "ui/hotkeys.h"

#include "ui/theme_ink.h"
#include "ui/ui_metrics.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes {

namespace {

/// The drawable half of an entry list: the widget takes items, the host keeps
/// what each one runs beside it at the same index.
std::vector<tools::WheelItem> ItemsOf(std::span<const WheelEntry> entries) {
    std::vector<tools::WheelItem> items;
    items.reserve(entries.size());
    for (const WheelEntry& entry : entries)
        items.push_back(entry.item);
    return items;
}

} // namespace

namespace {

/// The frame whose right click a tool took (`TakeRightClick`).
i32 takenFrame = -1;

} // namespace

void WheelPopup::TakeRightClick() {
    takenFrame = ImGui::GetFrameCount();
}

bool WheelPopup::QuickRightClick() {
    // `MouseDragMaxDistanceSqr` is the furthest the pointer got over the WHOLE
    // press, so this is "pressed and released without moving" in one term
    // (node_create_tool.cpp's own rule).
    constexpr f32 kSlop = ui::kMarqueeThreshold;
    return takenFrame != ImGui::GetFrameCount() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
           ImGui::GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] <= kSlop * kSlop &&
           !hotkeys::Flew();
}

void WheelPopup::Open(ImVec2 centre, bool harness) {
    centre_ = centre;
    harness_ = harness;
    submenu_ = 0;
    open_ = true;
    // `NoReopen` because the harness asks every frame: a window appearing
    // takes focus and closes popups, and a second `OpenPopup` on one that
    // is already up would reset it (`ViewportMenu::HoldOpenForShot`).
    ImGui::OpenPopup(id_, harness ? ImGuiPopupFlags_NoReopen : 0);
}

WheelPopup::Outcome WheelPopup::Build(std::span<const WheelEntry> first, i32 firstSectors,
                                      std::span<const WheelEntry> child, i32 childSectors,
                                      const tools::WheelStyle& given, const WheelEntry* centreEntry) {
    Outcome out;
    if (!open_)
        return out;
    // Every wheel lights in the colour theme's accent; one with no alpha is
    // the chrome's own, which is what the widget takes a zero for.
    tools::WheelStyle style = given;
    if (const ui::Rgba& accent = ui::Colors().accent; accent.a > 0.0f)
        style.accent = ui::Ink(accent);
    // A second ring is concentric with the first and outside it, so the parent
    // stays legible behind it and the pointer near the centre still chooses
    // nothing.
    tools::WheelStyle outer = style;
    outer.deadZone = style.radius + style.reach * 0.5f;
    outer.radius = outer.deadZone + style.radius * 0.55f;
    outer.nested = true;

    const bool nested = submenu_ != 0;
    const tools::WheelStyle& live = nested ? outer : style;
    // A submenu can have a list too (the node wheel's `Show ▸` has ten rows
    // under its eight sectors). Its rows hang below the OUTER ring, which is
    // the one being aimed at.
    const std::span<const WheelEntry> listed = nested ? child : first;
    const i32 liveSectors = nested ? childSectors : firstSectors;
    const i32 listRows = static_cast<i32>(listed.size()) - liveSectors;
    const tools::WheelLayout layout = tools::LayoutWheel(liveSectors, listRows, live);
    // Clamped into the viewport by hand. ImGui clamps a popup it places
    // itself, but not one given an explicit position, and `Show ▸`'s ten list
    // rows are what made that visible: the last row fell off the bottom of a
    // 1280x800 view with the ring at its centre. The ring is redrawn at
    // wherever the window actually landed (below), so it slides with it.
    const ImGuiViewport& viewport = *ImGui::GetMainViewport();
    const auto fit = [](f32 want, f32 lo, f32 span, f32 size) {
        return std::max(lo, std::min(want, lo + std::max(span - size, 0.0f)));
    };
    ImGui::SetNextWindowPos(
        ImVec2(fit(centre_.x - layout.centre.x, viewport.WorkPos.x, viewport.WorkSize.x, layout.size.x),
               fit(centre_.y - layout.centre.y, viewport.WorkPos.y, viewport.WorkSize.y, layout.size.y)));
    ImGui::SetNextWindowSize(layout.size);
    ImGui::SetNextWindowBgAlpha(0.0f);
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
    const bool up = ImGui::BeginPopup(id_, kFlags);
    ImGui::PopStyleVar(2);
    if (!up) {
        // Esc steps back ONE ring rather than closing both (§6). ImGui handles
        // Escape at the top of the frame, so by the time this runs the popup is
        // already gone: the parent ring is opened again rather than the wheel
        // closing. Anything else — a click outside — closed it for good.
        if (nested && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            submenu_ = 0;
            ImGui::OpenPopup(id_);
            return out;
        }
        open_ = false;
        return out;
    }

    // Where the ring ACTUALLY is: a popup opened near the edge of the screen is
    // clamped into the viewport, and a ring drawn at the click would then be
    // cut off by its own window. Taken from the window, so the wheel slides
    // away from the edge the way every menu does.
    const ImVec2 origin = ImGui::GetWindowPos();
    const ImVec2 ringCentre(origin.x + layout.centre.x, origin.y + layout.centre.y);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    // A right click closes it with nothing chosen, as Esc and a click outside
    // do: the button that opens the wheel is the button that dismisses it.
    // (It opened on a RELEASE, so the press that opened it cannot close it.)
    if (!harness_ && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        open_ = false;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return out;
    }
    const std::vector<tools::WheelItem> firstItems = ItemsOf(first);
    i32 chosen = tools::kNoSector;
    i32 hovered = tools::kNoSector;
    if (!nested) {
        chosen = tools::DrawWheel(dl, ringCentre, firstItems, firstSectors, style, &hovered,
                                  centreEntry ? &centreEntry->item : nullptr);
        if (chosen == tools::kCentre) {
            out.fired = tools::kCentre;
            open_ = false;
            ImGui::CloseCurrentPopup();
        } else if (chosen != tools::kNoSector) {
            const WheelEntry& entry = first[static_cast<usize>(chosen)];
            if (entry.opens != 0) {
                submenu_ = entry.opens;
            } else {
                out.fired = chosen;
                // The Skin wheel's Smooth is a first-ring sector that stays
                // up: three clicks, three passes.
                if (!entry.sticky) {
                    open_ = false;
                    ImGui::CloseCurrentPopup();
                }
            }
        }
    } else {
        tools::WheelStyle behind = style;
        behind.dimmed = true;
        // The sector this ring came out of stays lit on the one behind.
        for (i32 i = 0; i < firstSectors && i < static_cast<i32>(first.size()); ++i)
            if (first[static_cast<usize>(i)].opens == submenu_)
                behind.held = i;
        tools::DrawWheel(dl, ringCentre, firstItems, firstSectors, behind);
        chosen = tools::DrawWheel(dl, ringCentre, ItemsOf(child), childSectors, outer, &hovered);
        if (chosen != tools::kNoSector) {
            out.fired = chosen;
            out.ring = submenu_;
            // A sticky entry leaves the ring up, and the next frame rebuilds
            // the submenu — so the pip under the pointer has already flipped.
            // It fires once per click whatever the button does, because
            // `DrawWheel` answers on a click and not on a hold.
            if (!child[static_cast<usize>(chosen)].sticky) {
                open_ = false;
                ImGui::CloseCurrentPopup();
            }
        }
    }
    // A left click past the live ring's edge is a click AWAY from the wheel
    // (EDIT_MODE_WHEEL_PLAN.md §6): nothing fires — `SectorInReach` answers
    // none out there — and the wheel closes. ImGui closes it for a click
    // outside the window already; this is the window's four corners, which
    // are square around a round ring.
    if (!harness_ && open_ && chosen == tools::kNoSector && hovered == tools::kNoSector &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const ImVec2 pointer = ImGui::GetIO().MousePos;
        const f32 dx = pointer.x - ringCentre.x;
        const f32 dy = pointer.y - ringCentre.y;
        const f32 edge = live.radius + live.reach;
        if (dx * dx + dy * dy > edge * edge) {
            open_ = false;
            ImGui::CloseCurrentPopup();
        }
    }
    if (open_ && hovered != tools::kNoSector && chosen == tools::kNoSector) {
        out.hovered = hovered;
        out.ring = submenu_;
    }
    ImGui::EndPopup();
    return out;
}

} // namespace whiteout::flakes

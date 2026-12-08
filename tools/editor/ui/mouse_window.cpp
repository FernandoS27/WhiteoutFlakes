#include "ui/mouse_window.h"

#include "imgui_window_chrome.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"

#include <imgui.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>

namespace whiteout::flakes {

namespace {

using mouse::Area;
using mouse::Button;
using mouse::Hand;
using mouse::Part;

using form_kit::T;

constexpr const char* kButtonKeys[mouse::kButtons] = {"mouse.button.left", "mouse.button.right", "mouse.button.middle",
                                                      "mouse.button.back", "mouse.button.forward"};
constexpr const char* kAreaKeys[mouse::kAreas] = {"mouse.panels", "mouse.view"};

struct Row {
    const char* key;
    const char* tip;
};
constexpr Row kPartRows[mouse::kAreas][mouse::kParts] = {
    {{"mouse.panels.click", "mouse.panels.click.tip"},
     {"mouse.panels.menu", "mouse.panels.menu.tip"},
     {"mouse.panels.pan", "mouse.panels.pan.tip"}},
    {{"mouse.view.select", "mouse.view.select.tip"},
     {"mouse.view.orbit", "mouse.view.orbit.tip"},
     {"mouse.view.pan", "mouse.view.pan.tip"}},
};
constexpr Row kZoomRows[mouse::kAreas] = {{"mouse.zoom", "mouse.panels.zoom.tip"}, {"mouse.zoom", nullptr}};

void WrappedTip(const char* text) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

/// A row's name, with its tip on hover.
void RowLabel(const Row& row) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T(row.key));
    if (row.tip)
        WrappedTip(T(row.tip));
    ImGui::TableNextColumn();
}

/// The button @p part of @p area is on. A button another part of the area
/// has shows that part beside it, and picking it trades the two.
bool ButtonCombo(mouse::Map& map, Area area, Part part, f32 width) {
    const auto& buttons = map.areas[static_cast<usize>(area)].buttons;
    ImGui::SetNextItemWidth(width);
    if (!ImGui::BeginCombo("##button", T(kButtonKeys[static_cast<usize>(buttons[static_cast<usize>(part)])])))
        return false;
    bool changed = false;
    for (usize b = 0; b < mouse::kParts; ++b) {
        const auto holder = static_cast<usize>(std::find(buttons.begin(), buttons.end(), Button(b)) - buttons.begin());
        const bool on = holder == static_cast<usize>(part);
        const char* holds = on ? nullptr : T(kPartRows[static_cast<usize>(area)][holder].key);
        if (ImGui::MenuItem(T(kButtonKeys[b]), holds, on) && !on) {
            mouse::Assign(map, area, part, Button(b));
            changed = true;
        }
    }
    ImGui::EndCombo();
    return changed;
}

bool DragCombo(f32 width) {
    ImGui::SetNextItemWidth(width);
    const mouse::Drag drag = mouse::ViewDrag();
    if (!ImGui::BeginCombo("##drag", T(drag == mouse::Drag::Look ? "mouse.view.drag.look" : "mouse.view.drag.orbit")))
        return false;
    bool changed = false;
    for (const mouse::Drag pick : {mouse::Drag::Orbit, mouse::Drag::Look})
        if (ImGui::Selectable(T(pick == mouse::Drag::Look ? "mouse.view.drag.look" : "mouse.view.drag.orbit"),
                              drag == pick) &&
            drag != pick) {
            mouse::SetViewDrag(pick);
            changed = true;
        }
    ImGui::EndCombo();
    return changed;
}

bool ZoomCombo(bool& reverse, f32 width) {
    ImGui::SetNextItemWidth(width);
    if (!ImGui::BeginCombo("##zoom", T(reverse ? "mouse.zoom.out" : "mouse.zoom.in")))
        return false;
    bool changed = false;
    for (const bool reversed : {false, true})
        if (ImGui::Selectable(T(reversed ? "mouse.zoom.out" : "mouse.zoom.in"), reverse == reversed) &&
            reverse != reversed) {
            reverse = reversed;
            changed = true;
        }
    ImGui::EndCombo();
    return changed;
}

/// What a side button runs: nothing, or a command under its heading. The
/// button holds it as its key would, so a mode held on a key holds here too.
bool CommandCombo(std::optional<hotkeys::Hotkey>& command, f32 width) {
    ImGui::SetNextItemWidth(width);
    const std::string label = command ? hotkeys::Name(*command) : std::string(T("mouse.nothing"));
    if (!ImGui::BeginCombo("##runs", label.c_str(), ImGuiComboFlags_HeightLarge))
        return false;
    bool changed = false;
    if (ImGui::Selectable(T("mouse.nothing"), !command) && command) {
        command.reset();
        changed = true;
    }
    ImGui::SeparatorText(T("mouse.commands"));
    const std::span<const hotkeys::Command> commands = hotkeys::Commands();
    for (usize g = 0; g < static_cast<usize>(hotkeys::Group::Count); ++g) {
        const auto inGroup = [g](const hotkeys::Command& c) { return static_cast<usize>(c.group) == g; };
        if (std::none_of(commands.begin(), commands.end(), inGroup))
            continue;
        if (!ImGui::BeginMenu(T(hotkeys::GroupKey(static_cast<hotkeys::Group>(g)))))
            continue;
        for (const hotkeys::Command& c : commands) {
            if (!inGroup(c))
                continue;
            const bool on = command == c.id;
            if (ImGui::MenuItem(hotkeys::Name(c.id).c_str(), hotkeys::Label(c.id).c_str(), on) && !on) {
                command = c.id;
                changed = true;
            }
        }
        ImGui::EndMenu();
    }
    ImGui::EndCombo();
    return changed;
}

/// A two-column table whose names are @p nameWidth wide, so that the three
/// tables' combos line up.
bool BeginRows(const char* id, f32 nameWidth) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg))
        return false;
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed, nameWidth);
    ImGui::TableSetupColumn("##pick");
    return true;
}

} // namespace

void MouseWindow::Build() {
    if (!open_)
        return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("mouse.title")) + "###mouse";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    // Wrapped at a fixed width: the window sizes itself to what it holds.
    const f32 wrap = ImGui::GetFontSize() * 28.0f;
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextUnformatted(T("mouse.intro"));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    bool changed = false;
    const Hand hand = mouse::ActiveHand();
    Hand want = hand;
    if (ImGui::RadioButton(T("mouse.right"), hand == Hand::Right))
        want = Hand::Right;
    ImGui::SameLine();
    if (ImGui::RadioButton(T("mouse.left"), hand == Hand::Left))
        want = Hand::Left;
    ImGui::SameLine();
    if (ImGui::RadioButton(T("mouse.custom"), hand == Hand::Custom))
        want = Hand::Custom;
    if (want != hand) {
        mouse::SetHand(want);
        changed = true;
    }

    f32 nameWidth = 0.0f;
    const auto widen = [&nameWidth](const char* key) {
        nameWidth = (std::max)(nameWidth, ImGui::CalcTextSize(T(key)).x);
    };
    for (const auto& rows : kPartRows)
        for (const Row& row : rows)
            widen(row.key);
    widen("mouse.zoom");
    widen("mouse.view.drag");
    widen("mouse.button.back");
    widen("mouse.button.forward");
    const f32 comboWidth = ImGui::GetFontSize() * 14.0f;

    // Every setup is shown; Custom's alone can be changed.
    mouse::Map map = mouse::Active();
    ImGui::BeginDisabled(mouse::ActiveHand() != Hand::Custom);
    for (usize a = 0; a < mouse::kAreas; ++a) {
        ImGui::SeparatorText(T(kAreaKeys[a]));
        ImGui::PushID(static_cast<int>(a));
        if (BeginRows("##area", nameWidth)) {
            for (usize p = 0; p < mouse::kParts; ++p) {
                ImGui::PushID(static_cast<int>(p));
                RowLabel(kPartRows[a][p]);
                changed |= ButtonCombo(map, Area(a), Part(p), comboWidth);
                ImGui::PopID();
            }
            RowLabel(kZoomRows[a]);
            changed |= ZoomCombo(map.areas[a].reverseZoom, comboWidth);
            // Not the hand's, so open whichever is picked.
            if (Area(a) == Area::View) {
                ImGui::EndDisabled();
                RowLabel({"mouse.view.drag", "mouse.view.drag.tip"});
                changed |= DragCombo(comboWidth);
                ImGui::BeginDisabled(mouse::ActiveHand() != Hand::Custom);
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }
    ImGui::SeparatorText(T("mouse.side"));
    if (BeginRows("##side", nameWidth)) {
        for (usize i = 0; i < mouse::kSideButtons; ++i) {
            ImGui::PushID(static_cast<int>(i));
            RowLabel({kButtonKeys[mouse::kParts + i], nullptr});
            changed |= CommandCombo(map.side[i], comboWidth);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    if (map != mouse::Active())
        mouse::SetCustom(map);

    ImGui::Spacing();
    ImGui::PushTextWrapPos(wrap);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(T("mouse.tip"));
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();

    if (changed)
        mouse::Save(SettingsIniPath());
    ImGui::End();
}

} // namespace whiteout::flakes

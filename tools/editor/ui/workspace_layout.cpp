#include "ui/workspace_layout.h"

#include "app/viewer_app.h"
#include "imgui_ribbon.h"
#include "imgui_saved_sizes.h"
#include "imgui_theme.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <string>

namespace whiteout::flakes::ui {

namespace {

/// The edge a panel docks against: a workspace's the right, the UV window's
/// the left.
enum class Edge : u8 { Right, Left };

struct PanelState {
    /// Docked; 0 is the default.
    f32 width = 0.0f;
    bool floating = false;
    /// Where it floats, and whether the next Begin puts it there: it was just
    /// torn off, docked, or read from the settings file.
    ImVec2 pos{0, 0};
    ImVec2 size{0, 0};
    bool placePos = false;
    bool placeSize = false;
    /// Being dragged within reach of its edge: let go, it docks.
    bool nearEdge = false;
    /// Changed by a drag still held: saved when the button comes up.
    bool unsaved = false;
};

/// Each workspace's panel at the workspace's index, the left-hand windows
/// after them in `LeftPanel`'s order.
constexpr u32 kLeftPanel = kWorkspaceCount;
constexpr u32 kLeftPanels = 3;
constexpr const char* kLeftPanelKeys[kLeftPanels] = {"uvwindow", "tvanimwindow", "d4bodywindow"};
constexpr const char* kLeftPanelIds[kLeftPanels] = {"###uvwindow", "###tvanimwindow", "###d4bodywindow"};

constexpr u32 IndexOf(LeftPanel which) {
    return kLeftPanel + static_cast<u32>(which);
}

std::array<PanelState, kWorkspaceCount + kLeftPanels> s_panels;
std::vector<Workspace> s_rail;
bool s_loaded = false;
bool s_persist = true;

const char* KeyOf(u32 panel) {
    return panel >= kLeftPanel ? kLeftPanelKeys[panel - kLeftPanel] : WorkspaceKey(static_cast<Workspace>(panel));
}

std::string IdOf(Workspace workspace) {
    return std::string("###sidepanel.") + WorkspaceKey(workspace);
}

ImGuiID WindowIdOf(Workspace workspace) {
    return ImHashStr(IdOf(workspace).c_str());
}

ImGuiID WindowIdOf(u32 panel) {
    return panel >= kLeftPanel ? ImHashStr(kLeftPanelIds[panel - kLeftPanel])
                               : WindowIdOf(static_cast<Workspace>(panel));
}

f32 DefaultWidth(Workspace workspace) {
    // Preview's is the wardrobe's, whose grid takes what the window can spare.
    if (workspace == Workspace::Preview)
        return std::floor(ImGui::GetMainViewport()->WorkSize.x * kWardrobePanelShare);
    return workspace == Workspace::Workshop ? kWorkshopPanelWidth : kNodePanelWidth;
}

/// Never so narrow its forms fold over, never more than most of the window.
f32 ClampWidth(f32 width) {
    const f32 most = ImGui::GetMainViewport()->WorkSize.x * kSidePanelMaxShare;
    return std::clamp(width, f32{kSidePanelMinWidth}, std::max(f32{kSidePanelMinWidth}, most));
}

f32 WidthOf(Workspace workspace) {
    const PanelState& panel = s_panels[static_cast<u32>(workspace)];
    return ClampWidth(panel.width > 0.0f ? panel.width : DefaultWidth(workspace));
}

/// Between the rail and the right-hand panel: what the UV window shares with
/// the 3D view.
f32 LeftRoom(const ViewerApp& app) {
    return ImGui::GetMainViewport()->WorkSize.x - RibbonMetrics().railW - InspectorWidth(app);
}

/// Never so wide the view beside it is narrower than a panel. Whole pixels,
/// so the view starts where the window ends.
f32 ClampLeftWidth(f32 width, f32 room) {
    const f32 least = kSidePanelMinWidth;
    return std::floor(std::clamp(width, least, std::max(least, room - least)));
}

/// Half the room by default; the Body panel its share of the window.
f32 LeftWidthOf(const ViewerApp& app, LeftPanel which) {
    const f32 room = LeftRoom(app);
    const PanelState& panel = s_panels[IndexOf(which)];
    const f32 fresh =
        which == LeftPanel::D4Body ? ImGui::GetMainViewport()->WorkSize.x * kBodyPanelShare : room * 0.5f;
    return ClampLeftWidth(panel.width > 0.0f ? panel.width : fresh, room);
}

void Save() {
    if (!s_persist)
        return;
    UiLayoutSettings layout;
    layout.scale = ImGuiDpiScale();
    for (const Workspace w : s_rail)
        layout.rail.emplace_back(WorkspaceKey(w));
    for (u32 i = 0; i < s_panels.size(); ++i) {
        const PanelState& p = s_panels[i];
        if (p.width <= 0.0f && !p.floating && p.size.x <= 0.0f)
            continue;
        UiLayoutSettings::Panel out;
        out.workspace = KeyOf(i);
        out.width = p.width;
        out.floating = p.floating;
        out.x = p.pos.x;
        out.y = p.pos.y;
        out.w = p.size.x;
        out.h = p.size.y;
        layout.panels.push_back(std::move(out));
    }
    SaveUiLayout(layout);
}

void EnsureLoaded() {
    if (s_loaded)
        return;
    s_loaded = true;
    const UiLayoutSettings layout = LoadUiLayout();
    // One saved on a display of another scale keeps its size to the eye.
    const f32 grown = layout.scale > 0.0f ? ImGuiDpiScale() / layout.scale : 1.0f;
    for (const std::string& name : layout.rail)
        if (const std::optional<Workspace> w = WorkspaceFromKey(name))
            s_rail.push_back(*w);
    for (const UiLayoutSettings::Panel& saved : layout.panels) {
        u32 index = static_cast<u32>(s_panels.size());
        for (u32 left = 0; left < kLeftPanels; ++left)
            if (saved.workspace == kLeftPanelKeys[left])
                index = kLeftPanel + left;
        if (index == s_panels.size()) {
            const std::optional<Workspace> w = WorkspaceFromKey(saved.workspace);
            if (!w)
                continue;
            index = static_cast<u32>(*w);
        }
        PanelState& p = s_panels[index];
        p.width = saved.width * grown;
        p.floating = saved.floating;
        p.pos = ImVec2(saved.x * grown, saved.y * grown);
        p.size = ImVec2(saved.w * grown, saved.h * grown);
        p.placePos = p.placeSize = p.floating && saved.w > 0.0f && saved.h > 0.0f;
    }
}

/// Off the edge into a window of its own. @p grab: the title bar is being
/// dragged, and the drag carries on moving the new window.
void Float(PanelState& panel, ImGuiWindow* window, bool grab, Edge edge) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    panel.floating = true;
    panel.size = ImVec2(window->Size.x, std::min(window->Size.y, vp->WorkSize.y * 0.75f));
    panel.placeSize = true;
    if (grab) {
        ImGui::GetCurrentContext()->MovingWindow = window;
    } else {
        // Clear of the edge it came off, so it reads as lifted.
        const f32 step = ImGui::GetFrameHeight() * 1.5f;
        panel.pos = ImVec2(window->Pos.x + (edge == Edge::Right ? -step : step), window->Pos.y + step);
        panel.placePos = true;
    }
    Save();
}

void Dock(PanelState& panel) {
    panel.floating = false;
    panel.nearEdge = false;
    Save();
}

/// The docked panel's inner edge -- a right-hand panel's left, the UV
/// window's right -- dragged to change its width, which @p clamp bounds.
void Splitter(PanelState& panel, ImGuiWindow* window, Edge edge, const std::function<f32(f32)>& clamp) {
    ImGuiContext& g = *GImGui;
    const f32 grip = std::max(4.0f, std::floor(6.0f * ImGuiDpiScale()));
    const f32 x = edge == Edge::Right ? window->Pos.x : window->Pos.x + window->Size.x - grip;
    const ImRect bb(ImVec2(x, window->Pos.y), ImVec2(x + grip, window->Pos.y + window->Size.y));
    const ImGuiID id = window->GetID("##panel.splitter");
    ImGui::PushClipRect(window->Pos, ImVec2(window->Pos.x + window->Size.x, window->Pos.y + window->Size.y), false);
    ImGui::ItemAdd(bb, id, nullptr, ImGuiItemFlags_NoNav);
    bool hovered = false;
    bool held = false;
    ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (hovered || held) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        // The half of the grip against the view.
        const f32 half = std::floor(grip * 0.5f);
        const ImVec2 lo = edge == Edge::Right ? bb.Min : ImVec2(bb.Max.x - half, bb.Min.y);
        const ImVec2 hi = edge == Edge::Right ? ImVec2(bb.Min.x + half, bb.Max.y) : bb.Max;
        window->DrawList->AddRectFilled(lo, hi,
                                        ImGui::GetColorU32(held ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered));
    }
    ImGui::PopClipRect();
    if (held) {
        // Where the grip's near side has been dragged to.
        const f32 grabbed = g.IO.MousePos.x - g.ActiveIdClickOffset.x;
        const f32 width = clamp(edge == Edge::Right ? window->Pos.x + window->Size.x - grabbed
                                                    : grabbed + grip - window->Pos.x);
        if (width != panel.width) {
            panel.width = width;
            panel.unsaved = true;
        }
    } else if (panel.unsaved) {
        panel.unsaved = false;
        Save();
    }
}

/// Pinned at @p dock: Float and Minimize in its title bar, the title dragged
/// off to float it, the inner edge dragged to size it.
bool BeginDocked(PanelState& panel, const std::string& name, ImGuiID id, ImGuiWindowFlags flags, Edge edge,
                 const ImRect& dock, const std::function<f32(f32)>& clamp) {
    ImGuiContext& g = *GImGui;
    if (IsWindowMinimized(id)) {
        ListInTray(name.c_str(), false);
        HideNextWindow(name.c_str());
        ImGui::Begin(name.c_str(), nullptr, flags);
        return false;
    }
    ImGui::SetNextWindowPos(dock.Min);
    ImGui::SetNextWindowSize(dock.GetSize());
    flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ImGui::Begin(name.c_str(), nullptr, flags))
        return false;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    // Both buttons before the double click is read, which a button takes.
    const bool lift = TitleBarButton("##panel.float", TitleIcon::Float, 0, i18n::tr("panel.float"));
    const bool minimize = TitleBarButton("##panel.minimize", TitleIcon::Minimize, 1, i18n::tr("window.minimize"));
    if (lift || TitleBarDoubleClicked())
        Float(panel, window, false, edge);
    else if (minimize)
        SetWindowMinimized(id, true);
    // Torn off: the title bar dragged clear of where it was pressed.
    else if (g.ActiveId == window->MoveId && window->TitleBarRect().Contains(g.IO.MouseClickedPos[0]) &&
             ImGui::IsMouseDragging(ImGuiMouseButton_Left, ImGui::GetFrameHeight()))
        Float(panel, window, true, edge);
    if (!panel.floating)
        Splitter(panel, window, edge, clamp);
    return true;
}

/// A window of its own, with Dock beside Maximize and Minimize; dragged to
/// its edge, @p dock is shown and taken on release.
bool BeginFloating(PanelState& panel, const std::string& name, ImGuiWindowFlags flags, Edge edge, const ImRect& dock) {
    ImGuiContext& g = *GImGui;
    // All of it on the screen, whatever the screen did since it was saved.
    const ImVec2 size = panel.size.x > 0.0f && panel.size.y > 0.0f ? FitWindowSize(panel.size) : panel.size;
    if (panel.placePos) {
        ImGui::SetNextWindowPos(FitWindowPos(panel.pos, size), ImGuiCond_Always);
        panel.placePos = false;
    }
    ImGui::SetNextWindowSize(size, panel.placeSize ? ImGuiCond_Always : ImGuiCond_Appearing);
    panel.placeSize = false;
    if (!BeginToolWindow(name.c_str(), nullptr, flags | ImGuiWindowFlags_NoSavedSettings))
        return false;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    // Left of BeginToolWindow's Maximize and Minimize.
    if (TitleBarButton("##panel.dock", edge == Edge::Right ? TitleIcon::Dock : TitleIcon::DockLeft, 2,
                       i18n::tr(edge == Edge::Right ? "panel.dock" : "panel.dock_left"))) {
        Dock(panel);
        return true;
    }
    if (!IsWindowMaximized(window->ID)) {
        const ImVec2 size = window->SizeFull;
        if (window->Pos.x != panel.pos.x || window->Pos.y != panel.pos.y || size.x != panel.size.x ||
            size.y != panel.size.y) {
            panel.pos = window->Pos;
            panel.size = size;
            panel.unsaved = true;
        }
    }
    // Dragged to the edge: shown where it would dock, docked on release.
    const bool moving = g.MovingWindow && g.MovingWindow->RootWindow == window;
    if (moving) {
        const f32 reach = kSidePanelDockReach;
        panel.nearEdge = edge == Edge::Right ? g.IO.MousePos.x >= dock.Max.x - reach : g.IO.MousePos.x <= dock.Min.x + reach;
        if (panel.nearEdge)
            ImGui::GetForegroundDrawList()->AddRectFilled(dock.Min, dock.Max,
                                                          ImGui::GetColorU32(ImGuiCol_ButtonActive, 0.25f));
    } else if (panel.nearEdge && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        Dock(panel);
    } else if (panel.unsaved && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        panel.unsaved = false;
        Save();
    }
    return true;
}

PanelPlacement PlacementOf(u32 index, f32 width) {
    const PanelState& panel = s_panels[index];
    PanelPlacement out;
    out.width = width;
    out.floating = panel.floating;
    out.minimized = IsWindowMinimized(WindowIdOf(index));
    out.arranged = panel.width > 0.0f || panel.floating || out.minimized;
    return out;
}

void Reset(u32 index) {
    s_panels[index] = {};
    ForgetWindow(WindowIdOf(index));
}

} // namespace

bool BeginSidePanel(const ViewerApp& app, Workspace workspace, const char* title, ImGuiWindowFlags flags) {
    EnsureLoaded();
    PanelState& panel = s_panels[static_cast<u32>(workspace)];
    const std::string name = std::string(title) + IdOf(workspace);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 right = vp->WorkPos.x + vp->WorkSize.x;
    const ImRect dock(ImVec2(right - WidthOf(workspace), vp->WorkPos.y + ChromeTop(app)),
                      ImVec2(right, vp->WorkPos.y + vp->WorkSize.y));
    if (panel.floating)
        return BeginFloating(panel, name, flags, Edge::Right, dock);
    return BeginDocked(panel, name, WindowIdOf(workspace), flags, Edge::Right, dock, ClampWidth);
}

bool BeginLeftPanel(const ViewerApp& app, const char* title, ImGuiWindowFlags flags, LeftPanel which) {
    EnsureLoaded();
    PanelState& panel = s_panels[IndexOf(which)];
    const std::string name = std::string(title) + kLeftPanelIds[static_cast<u32>(which)];
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 left = vp->WorkPos.x + RibbonMetrics().railW;
    const ImRect dock(ImVec2(left, vp->WorkPos.y + ChromeTop(app)),
                      ImVec2(left + LeftWidthOf(app, which), vp->WorkPos.y + vp->WorkSize.y - ChromeBottom(app)));
    if (panel.floating)
        return BeginFloating(panel, name, flags, Edge::Left, dock);
    const f32 room = LeftRoom(app);
    return BeginDocked(panel, name, WindowIdOf(IndexOf(which)), flags, Edge::Left, dock,
                       [room](f32 width) { return ClampLeftWidth(width, room); });
}

f32 DockedPanelWidth(Workspace workspace) {
    EnsureLoaded();
    if (s_panels[static_cast<u32>(workspace)].floating || IsWindowMinimized(WindowIdOf(workspace)))
        return 0.0f;
    return WidthOf(workspace);
}

f32 DockedLeftPanelWidth(const ViewerApp& app, LeftPanel which) {
    EnsureLoaded();
    if (s_panels[IndexOf(which)].floating || IsWindowMinimized(WindowIdOf(IndexOf(which))))
        return 0.0f;
    return LeftWidthOf(app, which);
}

void RevealLeftPanel(LeftPanel which) {
    SetWindowMinimized(WindowIdOf(IndexOf(which)), false);
}

void RevealSidePanel(Workspace workspace) {
    SetWindowMinimized(WindowIdOf(workspace), false);
}

std::vector<Workspace> ArrangedRail(std::span<const Workspace> defaults) {
    EnsureLoaded();
    std::vector<Workspace> out;
    for (const Workspace w : s_rail)
        if (std::find(defaults.begin(), defaults.end(), w) != defaults.end() &&
            std::find(out.begin(), out.end(), w) == out.end())
            out.push_back(w);
    for (usize i = 0; i < defaults.size(); ++i) {
        if (std::find(out.begin(), out.end(), defaults[i]) != out.end())
            continue;
        const auto after = i == 0 ? out.end() : std::find(out.begin(), out.end(), defaults[i - 1]);
        out.insert(after == out.end() ? (i == 0 ? out.begin() : out.end()) : after + 1, defaults[i]);
    }
    return out;
}

void SetRailOrder(std::vector<Workspace> order) {
    EnsureLoaded();
    s_rail = std::move(order);
    Save();
}

bool RailArranged() {
    EnsureLoaded();
    return !s_rail.empty();
}

PanelPlacement SidePanelPlacement(Workspace workspace) {
    EnsureLoaded();
    return PlacementOf(static_cast<u32>(workspace), WidthOf(workspace));
}

PanelPlacement LeftPanelPlacement(const ViewerApp& app, LeftPanel which) {
    EnsureLoaded();
    return PlacementOf(IndexOf(which), LeftWidthOf(app, which));
}

void ResetSidePanel(Workspace workspace) {
    EnsureLoaded();
    Reset(static_cast<u32>(workspace));
    Save();
}

void ResetLeftPanel(LeftPanel which) {
    EnsureLoaded();
    Reset(IndexOf(which));
    Save();
}

void ResetLayout() {
    EnsureLoaded();
    for (u32 i = 0; i < s_panels.size(); ++i)
        Reset(i);
    s_rail.clear();
    Save();
}

void UseDefaultLayoutForShot() {
    s_loaded = true;
    s_persist = false;
    s_panels = {};
    s_rail.clear();
}

void ArrangePanelForShot(Workspace workspace, f32 width, bool floating, bool minimized, ImVec2 pos, ImVec2 size) {
    PanelState& panel = s_panels[static_cast<u32>(workspace)];
    panel.width = width;
    panel.floating = floating;
    panel.pos = pos;
    panel.size = size;
    panel.placePos = panel.placeSize = floating;
    SetWindowMinimized(WindowIdOf(workspace), minimized);
}

void ArrangeLeftPanelForShot(f32 width, bool floating, bool minimized, ImVec2 pos, ImVec2 size, LeftPanel which) {
    PanelState& panel = s_panels[IndexOf(which)];
    panel.width = width;
    panel.floating = floating;
    panel.pos = pos;
    panel.size = size;
    panel.placePos = panel.placeSize = floating;
    SetWindowMinimized(WindowIdOf(IndexOf(which)), minimized);
}

} // namespace whiteout::flakes::ui

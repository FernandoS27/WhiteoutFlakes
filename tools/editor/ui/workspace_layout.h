#pragma once

// ============================================================================
// How the user arranged the editor: each workspace's right-edge panel, the UV
// window against the left edge, and the mode rail's order. The viewer's, not a
// tab's, and kept in the settings file (`[Layout]`).
//
// A panel is docked against its edge at the width its inner edge was dragged
// to, or torn off by its title bar into a window of its own; it docks again
// when dragged back to the edge or by its Dock button. Either way it can be
// minimized to the tray (imgui_window_chrome.h), which gives the view back the
// room it took.
// ============================================================================

#include "documents/document.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes {
class ViewerApp;
}

namespace whiteout::flakes::ui {

/// ImGui::Begin for @p workspace's panel, titled @p title (translated; the
/// window's id is the workspace's, so a language change keeps its place). Pair
/// it with ImGui::End() as Begin is paired. False while minimized.
bool BeginSidePanel(const ViewerApp& app, Workspace workspace, const char* title, ImGuiWindowFlags flags = 0);

/// What @p workspace's panel takes off the right of the view: its width while
/// docked, 0 while it floats or waits in the tray.
f32 DockedPanelWidth(Workspace workspace);

/// The windows that dock against the view's left, right of the rail: the UV
/// workspace's (ui/workspaces/uv/uv_window.h) and the Animations workspace's TVAnim Editor
/// (ui/workspaces/animations/tvanim_window.h), and the body beside Preview's
/// wardrobe (ui/workspaces/preview/body_panel.h). One is up at a time, and each
/// keeps a placement of its own.
enum class LeftPanel : u8 { Uv, TvAnim, Body };

/// The same for a left-hand window, by default half the room the right-hand
/// panel leaves; the Body panel a share of the window.
bool BeginLeftPanel(const ViewerApp& app, const char* title, ImGuiWindowFlags flags = 0,
                    LeftPanel which = LeftPanel::Uv);
f32 DockedLeftPanelWidth(const ViewerApp& app, LeftPanel which = LeftPanel::Uv);
/// Bring it back from the tray.
void RevealLeftPanel(LeftPanel which);

/// Bring @p workspace's panel back from the tray: a jump into the workspace
/// shows what it jumped to.
void RevealSidePanel(Workspace workspace);

/// The rail's tabs in the user's order: @p defaults, reordered as saved. A
/// workspace the save does not name keeps its place after its default
/// neighbour.
std::vector<Workspace> ArrangedRail(std::span<const Workspace> defaults);
/// The order the user dragged the tabs into; an empty one is the default.
void SetRailOrder(std::vector<Workspace> order);
/// The rail is in an order the user dragged it into.
bool RailArranged();

/// Where a panel is, for Preferences > Interface.
struct PanelPlacement {
    /// How wide it is docked: the default's width until its edge is dragged.
    f32 width = 0.0f;
    bool floating = false;
    bool minimized = false;
    /// Not as it started: dragged wider, floated or minimized.
    bool arranged = false;
};
PanelPlacement SidePanelPlacement(Workspace workspace);
PanelPlacement LeftPanelPlacement(const ViewerApp& app, LeftPanel which = LeftPanel::Uv);
/// Back as it started: docked at its default width, out of the tray.
void ResetSidePanel(Workspace workspace);
void ResetLeftPanel(LeftPanel which = LeftPanel::Uv);
/// Every panel and the rail as they started.
void ResetLayout();

/// The `--ui-shot` harness: every panel docked at its default width, the rail
/// in its default order, and nothing written back.
void UseDefaultLayoutForShot();
/// And one panel otherwise: docked @p width wide (0, the default), floating
/// at @p pos, @p size, or minimized.
void ArrangePanelForShot(Workspace workspace, f32 width, bool floating, bool minimized, ImVec2 pos = ImVec2(0, 0),
                         ImVec2 size = ImVec2(0, 0));
/// And a left-hand window.
void ArrangeLeftPanelForShot(f32 width, bool floating, bool minimized, ImVec2 pos = ImVec2(0, 0),
                             ImVec2 size = ImVec2(0, 0), LeftPanel which = LeftPanel::Uv);

} // namespace whiteout::flakes::ui

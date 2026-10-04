#pragma once

// ============================================================================
// Minimize, Maximize and Close for a host's floating windows, as an operating
// system's windows have them, plus the tray a minimized window waits in.
//
// `BeginToolWindow` replaces the `ImGui::Begin` call alone: a minimized window
// is still begun, hidden for the frame, so every `ImGui::End()` the caller
// already pairs with it stays where it is. The buttons are drawn into the
// window's own title bar in place of ImGui's close cross and collapse arrow.
//
// Host-agnostic, as the ribbon is: the host hands over the words (its
// translations), the rectangle a maximized window fills, and where the tray
// goes. The lower-level pieces — a title-bar button, the minimized registry —
// are public so a host's docked panels can wear the same chrome.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes::ui {

/// The tooltips the chrome's buttons and tray wear, already translated.
struct WindowChromeText {
    const char* minimize = "Minimize";
    const char* maximize = "Maximize";
    const char* restore = "Restore";
    const char* close = "Close";
    const char* trayRestore = "Restore";
    const char* trayClose = "Close";
};

/// Once a frame, before the windows: the words, and the rectangle a maximized
/// window fills (the host's free view).
void SetWindowChrome(const WindowChromeText& text, const ImVec2& areaMin, const ImVec2& areaMax);

/// What a window's title bar offers beyond Close, which @p open decides.
enum ToolWindowChrome : u32 {
    ToolWindowChrome_None = 0,
    ToolWindowChrome_NoMinimize = 1u << 0,
    ToolWindowChrome_NoMaximize = 1u << 1,
};

/// ImGui::Begin with Minimize, Maximize and — when @p open is given — Close in
/// the title bar; a double click on the title maximizes and restores. A
/// minimized window is begun hidden and this returns false. Pair it with
/// ImGui::End() exactly as ImGui::Begin is paired. A window that sizes itself
/// (`AlwaysAutoResize`, `NoResize`) has no Maximize.
bool BeginToolWindow(const char* name, bool* open, ImGuiWindowFlags flags = 0, u32 chrome = 0);

/// The tray: a button a minimized window, along the bottom of the rectangle
/// @p min..@p max, after every window of the frame. A click brings the window
/// back; a right click offers Close for one that has it.
void DrawWindowTray(const ImVec2& min, const ImVec2& max);
/// The strip the tray took last frame, 0 while nothing is minimized: what a
/// maximized window leaves it.
f32 WindowTrayHeight();

/// How many windows wait in the tray.
u32 MinimizedWindowCount();
/// Every window in the tray brought back.
void RestoreMinimizedWindows();
/// The chrome and the window places forgotten, as a fresh settings file would
/// have them: nothing minimized or maximized, and each window put where it
/// first opened, at its first size, the next time it is begun.
void ResetWindowPlacements();

// ---- The pieces, for a host's own windows ----

/// `Dock` docks against the right edge, `DockLeft` against the left.
enum class TitleIcon : u8 { Minimize, Maximize, Restore, Close, Float, Dock, DockLeft };

/// A button in the current window's title bar, @p slot buttons in from its
/// right edge (0 is the rightmost). It covers the title text under it. True
/// when clicked.
bool TitleBarButton(const char* id, TitleIcon icon, i32 slot, const char* tooltip);
/// The current window's title bar, not one of its buttons, double-clicked.
bool TitleBarDoubleClicked();

/// The registry the tray lists, keyed by window id (ImGui's hash of its name).
bool IsWindowMinimized(ImGuiID id);
void SetWindowMinimized(ImGuiID id, bool minimized);
/// Filling the host's free view, by `BeginToolWindow`'s Maximize.
bool IsWindowMaximized(ImGuiID id);
void SetWindowMaximized(ImGuiID id, bool maximized);
/// Neither, and no rectangle to go back to.
void ForgetWindow(ImGuiID id);
/// Hide window @p name for the frame: its next ImGui::Begin returns false.
void HideNextWindow(const char* name);
/// A minimized window waiting this frame, @p name its ImGui name. The tray
/// offers Close only when @p closable; `TakeTrayClose` reports that it was
/// picked.
void ListInTray(const char* name, bool closable);
bool TakeTrayClose(ImGuiID id);

} // namespace whiteout::flakes::ui

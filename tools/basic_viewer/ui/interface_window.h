#pragma once

// ============================================================================
// Preferences ▸ Interface: where each panel is -- docked and how wide,
// floating, or in the tray -- the mode rail's order and the windows' places,
// each put back as it started on its own or all at once
// (ui/workspace_layout.h, imgui_window_chrome.h); and which hand holds the
// mouse (app/platform_window.h), which no reset touches.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

class InterfaceWindow {
public:
    explicit InterfaceWindow(UiContext& ctx) : ctx_(ctx) {}

    void Open() {
        open_ = true;
    }
    void Build();

    /// The `--ui-shot` harness: open, with Reset Interface's question up.
    void AskResetForShot() {
        open_ = true;
        askReset_ = true;
    }

private:
    void BuildPanels();
    void BuildMouse(f32 wrap);
    void BuildResetQuestion();

    UiContext& ctx_;
    bool open_ = false;
    bool askReset_ = false;
};

} // namespace whiteout::flakes

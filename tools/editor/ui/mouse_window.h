#pragma once

// ============================================================================
// Preferences ▸ Mouse: a right hand's setup, a left hand's, or Custom, where
// the panels and the viewport each pick a button for each of their three
// parts and a way to zoom, and each side button a command (ui/mouse_setup.h).
// Each change is written to the settings ini at once.
// ============================================================================

namespace whiteout::flakes {

class MouseWindow {
public:
    void Open() {
        open_ = true;
    }
    void Build();

private:
    bool open_ = false;
};

} // namespace whiteout::flakes

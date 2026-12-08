#pragma once

// ============================================================================
// Help ▸ Check for Updates (platform/app_update.h): this build's version, the
// newest release GitHub has, and the download's progress; Restart Now once it
// is ready. While the window is shut, the strip's indicator says an update is
// on its way. On macOS and Linux, Help opens the releases page instead, and
// the indicator says a release is out and opens its page.
// ============================================================================

namespace whiteout::flakes {

struct UiContext;

class UpdateWindow {
public:
    explicit UpdateWindow(UiContext& ctx) : ctx_(ctx) {}

    /// Help's item: the window, checking unless a check has answered or an
    /// update is on its way; the releases page where updates are not installed.
    void CheckFromHelp();
    /// The window as it stands, checking nothing (the `--ui-shot` harness).
    void Open() {
        open_ = true;
    }
    void Build();
    /// On the menu strip: a dot and a word while an update is found, coming or
    /// ready. A click opens the window.
    void BuildIndicator();
    /// The quit was called off at the unsaved prompt: Restart Now's restart
    /// goes with it, or the next quit of any kind would restart.
    void QuitCancelled();

private:
    UiContext& ctx_;
    bool open_ = false;
    /// The last install's failure opens the window once.
    bool failureShown_ = false;
};

namespace ui {

/// Check at startup, and the nightly channel; saved as they change. Under
/// Preferences ▸ General and in the window.
void BuildUpdateSettingRows();
/// The startup check's box and its tip, as this platform has it: a download
/// on Windows, a notice that a release is out on macOS and Linux.
const char* UpdateCheckKey();
const char* UpdateCheckTipKey();

} // namespace ui

} // namespace whiteout::flakes

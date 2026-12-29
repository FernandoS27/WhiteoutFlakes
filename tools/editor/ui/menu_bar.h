#pragma once

// ============================================================================
// The ribbon's menus: Tools, Preferences, Language and Help along its slim top row, and the File
// items behind the rail's application tile. What the view shows is the
// viewport's own menu (ui/viewport_menu.h).
// ============================================================================

namespace whiteout::flakes {

class AboutWindow;
class AnimationManager;
class CurveEditor;
class ExportDialogs;
class ExportWindow;
class HotkeysWindow;
class InterfaceWindow;
class LanguagePacks;
class MouseWindow;
class ThemesWindow;
class OpenDialog;
class SettingsWindow;
class UpdateWindow;
class WelcomeWindow;
class WhatsNewWindow;
struct UiContext;

class MenuBar {
public:
    MenuBar(UiContext& ctx, OpenDialog& openDialog, ExportDialogs& exportDialogs, ExportWindow& exportWindow,
            SettingsWindow& settings, AnimationManager& animationManager, CurveEditor& curveEditor,
            HotkeysWindow& hotkeys, MouseWindow& mouse, InterfaceWindow& interfaceWindow, ThemesWindow& themes,
            AboutWindow& about, UpdateWindow& update, WelcomeWindow& welcome, WhatsNewWindow& whatsNew,
            LanguagePacks& languagePacks);

    /// Inside the ribbon's menu row.
    void BuildStrip();
    /// Inside the popup the ribbon's File tile opens. The items only, so the
    /// tile owns the popup and the strip owns the row.
    void BuildFileItems();

    /// Tools ▸ Log Console; the console's own close button writes it back.
    bool& ShowLogConsole() {
        return showLogConsole_;
    }
    /// Tools ▸ MCP Log, beside it (MCP_SERVER_PLAN.md M1.8).
    bool& ShowMcpLog() {
        return showMcpLog_;
    }

    /// The `--ui-shot` harness: hold the menu labelled by @p key open.
    void HoldMenuOpen(const char* key) {
        shotMenuKey_ = key;
    }

private:
    /// That the processor draws, for as long as it does.
    void BuildSoftwareSign();

    UiContext& ctx_;
    OpenDialog& openDialog_;
    ExportDialogs& exportDialogs_;
    ExportWindow& exportWindow_;
    SettingsWindow& settings_;
    AnimationManager& animationManager_;
    CurveEditor& curveEditor_;
    HotkeysWindow& hotkeys_;
    MouseWindow& mouse_;
    InterfaceWindow& interfaceWindow_;
    ThemesWindow& themes_;
    AboutWindow& about_;
    UpdateWindow& update_;
    WelcomeWindow& welcome_;
    WhatsNewWindow& whatsNew_;
    LanguagePacks& languagePacks_;
    bool showLogConsole_ = false;
    bool showMcpLog_ = false;
    const char* shotMenuKey_ = nullptr;
};

} // namespace whiteout::flakes

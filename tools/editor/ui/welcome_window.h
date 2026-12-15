#pragma once

// ============================================================================
// The welcome wizard (WELCOME_WIZARD_DESIGN.md): six pages a first launch goes
// through -- the language, the look, the mouse, the guide, updates at startup
// and what to open. Each choice is made through the window it comes from, and
// saved as it is clicked, so the wizard and the menus never disagree; Skip
// keeps everything as it stands.
//
// It opens on an interactive launch whose settings file has never had it
// closed (`[Viewer] Welcomed`), and from Help ▸ Welcome. A modal that does not
// dim the program, which is what the Look page is judged against; another
// modal (a load's progress, a question) takes its place until it is answered.
//
// The mouse hand waits for the wizard to close: traded at the click, the click
// that picked Left hand would be the left button's last, with Next still to
// press.
// ============================================================================

#include "ui/mouse_setup.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>

namespace whiteout::flakes {

class OpenDialog;
class SettingsWindow;
class ThemesWindow;
class ViewerUI;
struct UiContext;

class WelcomeWindow {
public:
    WelcomeWindow(UiContext& ctx, ThemesWindow& themes, SettingsWindow& settings, OpenDialog& openDialog)
        : ctx_(ctx), themes_(themes), settings_(settings), openDialog_(openDialog) {}

    /// On its first page, each choice as it stands. @p launch: the launch's
    /// own, which held the startup update check for it to run on closing.
    void Open(bool launch = false);
    /// The `--ui-shot` harness: on the page @p page names (`language`,
    /// `look`, ...); nothing is written. False for no such page.
    bool OpenForShot(std::string_view page);
    /// Among the modals, before the progress window.
    void Build();
    /// The viewer is closing with the wizard up: that counts as closing it.
    void Shutdown();

private:
    enum class Page : u8 { Language, Look, Mouse, Guide, Updates, Start, Count };
    /// What a Start card asked for, done once the wizard has closed.
    enum class Then : u8 { Nothing, Storage, Settings, OpenModel };

    void BuildRail(f32 height);
    void BuildPage(f32 width);
    void BuildFooter();
    void BuildLanguage(f32 width);
    void BuildLook(f32 width);
    void BuildMouse(f32 width);
    void BuildGuide(f32 width);
    void BuildUpdates(f32 width);
    void BuildStart(f32 width);
    /// The wizard is done, by Skip, Finish, its cross or a Start card: the
    /// hand picked starts, the key is written and a held check runs.
    void Finish(Then then);

    UiContext& ctx_;
    ThemesWindow& themes_;
    SettingsWindow& settings_;
    OpenDialog& openDialog_;
    /// Up, or waiting under another modal to come back.
    bool wanted_ = false;
    bool launch_ = false;
    bool shot_ = false;
    Page page_ = Page::Language;
    /// The page scrolls to its top when it changes.
    bool turned_ = false;
    /// The hand picked here, started as the wizard closes.
    mouse::Hand hand_ = mouse::Hand::Right;
    /// Custom was the hand in use when the wizard opened: its card is shown.
    bool hadCustom_ = false;
    /// Where the page's words wrap, a window-local x (BuildPage).
    f32 wrap_ = 0.0f;
    /// The code of a language clicked, worn at the top of the next frame: the
    /// catalog's strings are not swapped under the frame that is using them.
    std::string wantLanguage_;
    /// `[Update]` as the Updates page shows it, read as the wizard opens.
    bool check_ = true;
    bool nightly_ = false;
    /// What the Start page names, read as the wizard opens.
    std::string games_;
    std::string formats_;
    Then then_ = Then::Nothing;
};

/// An interactive launch: the wizard over the first frame when the settings
/// file has never had it closed. True when it opens, so the startup update
/// check waits for it. Defined beside ViewerUI, which holds the window.
bool OpenWelcomeAtLaunch(ViewerUI& ui);

} // namespace whiteout::flakes

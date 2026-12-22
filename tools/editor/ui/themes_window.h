#pragma once

// ============================================================================
// Preferences ▸ Themes: the interface's two grounds (imgui_theme.h), a card
// each with a window in its colours, and the colour themes (ui/color_theme.h),
// one card each with pictures of what it colours -- the timeline's three
// lanes, a patch of mesh with a face selected and one under the pointer, the
// gizmo with a handle in hand, and a rig. Any of one goes with any of the
// other; a click wears the choice and saves it.
//
// It also keeps told whoever holds colours of its own: a mesh's selection and
// the ground's lines are the renderer's to draw, the gizmo and the icons are
// shared widgets and the nodes' inks are the edit layer's, so the theme is
// handed to each whenever it is another (`Wear`).
//
// The cards are ui/theme_cards.h's, which the welcome wizard shows too; a
// click on either window's comes here (`Pick`).
// ============================================================================

#include "ui/color_theme.h"

#include <optional>

namespace whiteout::flakes {

enum class InterfaceTheme : unsigned char; // imgui_theme.h
struct UiContext;

class ThemesWindow {
public:
    /// Wears the theme the settings name, or the default, and icons with or
    /// without their colours as they say.
    explicit ThemesWindow(UiContext& ctx);

    void Open() {
        open_ = true;
    }
    /// Every frame, open or not: what `Wear` hands over comes first.
    void Build();

    /// The interface's two cards and the colour themes', under their
    /// headings, @p width wide; a click picks.
    void BuildCards(f32 width);
    /// A card's click: the theme worn and saved.
    void Pick(ui::ColorTheme theme);
    /// The interface worn at the top of the next frame, and saved then: a
    /// style is not changed under a window that is being drawn with it.
    void Pick(InterfaceTheme theme) {
        wantInterface_ = theme;
    }

private:
    /// Hands @p theme to everything that holds colours of its own: the
    /// renderer's marks and ground lines, the gizmo, the icons and the nodes'
    /// inks.
    void Wear(ui::ColorTheme theme);

    UiContext& ctx_;
    bool open_ = false;
    /// The theme last handed over; none before the first frame.
    std::optional<ui::ColorTheme> applied_;
    /// The interface a click asked for, worn before the next frame is built.
    std::optional<InterfaceTheme> wantInterface_;
};

} // namespace whiteout::flakes

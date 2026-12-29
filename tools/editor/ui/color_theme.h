#pragma once

// ============================================================================
// The colour themes (Preferences ▸ Themes): what the things the viewer colours
// in are painted with. A key's kind on the timeline, which a curve's X, Y and
// Z wear in the Curve Editor; the gizmo's axes and the handle in hand; a
// selection and what the pointer is on, on a mesh and on a node; the nodes'
// own inks; the one part of an icon that wears a colour; and what the wheel
// lights. The chrome's own colours are no theme's to change.
//
// Aurora is the default and the others are measured against it: Traditional is
// the red, green and blue the viewer had, four are there for their look, and
// three are for the three kinds of colour blindness, each picked so that its colours stay apart as that eye
// sees them (tests/color_theme_test.cpp holds them to it).
//
// Device-free: a theme is colours as numbers, and its user converts.
// ============================================================================

#include "ui/ui_metrics.h"

#include <optional>
#include <string_view>

namespace whiteout::flakes::ui {

enum class ColorTheme : u8 {
    Aurora,      ///< Ice blue, teal and violet. The default.
    Traditional, ///< Max's red, green and blue, and an orange selection.
    Columbine,   ///< The flower's purple and gold on a blue sky.
    Blossom,     ///< Quince in spring: coral, leaf green, pale yellow.
    Lotus,       ///< Pink, yellow and violet.
    Ember,       ///< Fire: red, orange, yellow, and the blue at its root for the handle in hand.
    Daybreak,    ///< For protanopia: sky blue, orange, pale yellow. No colour is a red, which that eye sees dark.
    Canyon,      ///< For deuteranopia: sky blue, brick red, yellow. Nothing rests on telling red from green.
    Coral,       ///< For tritanopia: crimson, teal, shell pink. Nothing rests on telling blue from green.
};
inline constexpr ColorTheme kColorThemes[] = {ColorTheme::Aurora,  ColorTheme::Traditional, ColorTheme::Columbine,
                                              ColorTheme::Blossom, ColorTheme::Lotus,       ColorTheme::Ember,
                                              ColorTheme::Daybreak, ColorTheme::Canyon,     ColorTheme::Coral};

/// What a node is drawn in (edit/node_shapes.h): its kind's ink, or its state's
/// where it is in one. Shape says which kind a node is before colour does, so
/// only the rig's three (bone, helper, attachment) and the states are held
/// apart for a theme's eye; the rest keep clear of the states.
struct NodeColors {
    Rgba bone;
    Rgba helper;
    Rgba attachment;
    Rgba light; ///< One whose file gives it no colour of its own.
    Rgba camera;
    Rgba emitter;
    Rgba corn;
    Rgba ribbon;
    Rgba event;
    Rgba collision;
    Rgba forceField;
    Rgba vertexWarp;
    Rgba faceFx;
    /// A line to a parent that is no bone's body, and a frozen node.
    Rgba link;
    Rgba frozen;
    Rgba selected;
    Rgba hovered;
    /// Selected and under the pointer: the selection's colour, lit.
    Rgba selectedHovered;
};

/// What the coloured part of an icon wears (tools/common/icon_paint.h), by what
/// its command leaves behind it: more, as much or less.
struct MarkColors {
    Rgba add;
    Rgba adjust;
    Rgba remove;
};

struct ThemeColors {
    /// The three kinds a transform is keyed in (EDIT_MODE_ANIMATIONS_DESIGN.md
    /// §6.3), and a curve's first three components.
    Rgba translation;
    Rgba rotation;
    Rgba scale;
    /// A mesh's selected elements, and the one under the pointer.
    Rgba selected;
    Rgba hovered;
    /// X, Y and Z: the gizmo's handles, the ground's two lines and the view
    /// cube's faces.
    Rgba axis[3];
    /// The handle the pointer is on or holds, on any axis.
    Rgba active;
    /// What the wheel lights a sector with. No alpha leaves the chrome's own.
    Rgba accent;
    NodeColors nodes;
    /// The key colours, or near them, as a shape a few pixels wide needs them
    /// on a dark button and on a pale one.
    MarkColors marksOnDark;
    MarkColors marksOnPale;
    /// Move, Rotate and Scale wear their key's colour, which is one of the
    /// three: this one.
    Rgba MarkColors::*transformMark[3];
};

const ThemeColors& ColorsOf(ColorTheme theme);

/// The theme in use: Aurora until another is set.
ColorTheme ActiveColorTheme();
void SetColorTheme(ColorTheme theme);
/// The active theme's colours.
const ThemeColors& Colors();

/// A theme as the settings file names it, and back. A name no theme has is
/// none, so a file from a later build falls back to the default. `ember` is
/// Canyon, which had that name up to 4.0.0: who picked it did so for their
/// eyes, and must not be given a red beside an orange. Ember's own is `fire`.
const char* ColorThemeKey(ColorTheme theme);
std::optional<ColorTheme> ColorThemeFromKey(std::string_view key);

/// Whether a letter on @p ground is better dark than light: whichever ink has
/// the higher contrast against it. A theme's colours run from a brick red to a
/// pale yellow, so no one ink reads on all of them.
bool ReadsDarkOn(const Rgba& ground);

/// @p c packed r | g << 8 | b << 16, as the renderer takes a colour.
constexpr u32 PackRgb(const Rgba& c) {
    const auto byte = [](f32 v) { return static_cast<u32>((v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v) * 255.0f + 0.5f); };
    return byte(c.r) | (byte(c.g) << 8) | (byte(c.b) << 16);
}

} // namespace whiteout::flakes::ui

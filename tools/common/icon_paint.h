#pragma once

// What an icon is drawn in: its ink, the quiet ink of what stands round the
// subject, and the mark, the one part of it that wears a colour of the theme's.
// ICON_ART_DIRECTION.md holds the rules; the short of them is that the colour
// says what a command does to the model, and that a button which is lit or
// disabled, or that names a place rather than a command, has none.

#include "icon.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes::ui {

/// What a command leaves behind it, which is what picks its mark's colour:
/// more, as much, or less. Move, Rotate and Scale wear their keys' colours.
enum class IconRole : u8 {
    None,   ///< Nothing to point at: all ink.
    Add,    ///< More: a new face, edge, point, key or copy.
    Adjust, ///< As much: picked, moved, turned or reshaped.
    Remove, ///< Less: deleted, merged or dissolved.
    Move,
    Rotate,
    Scale,
    Count,
};
IconRole IconRoleOf(Icon icon);

/// A colour a role, for a mark on a dark ground and for one on a pale ground.
/// `IconRole::None` has a slot nothing reads.
struct IconMarks {
    ImU32 dark[static_cast<usize>(IconRole::Count)];
    ImU32 light[static_cast<usize>(IconRole::Count)];
};
/// The marks every icon wears from now on: the colour theme's, handed over by
/// whoever holds it. Until then they are Aurora's.
void SetIconMarks(const IconMarks& marks);

/// Whether icons wear their marks at all (Preferences > Themes). On by default;
/// off, every icon is drawn in ink.
void SetColouredIcons(bool on);
bool ColouredIcons();

struct IconPaint {
    ImU32 ink = 0;
    ImU32 quiet = 0;
    /// By role; the ink where the icon is to have no colour.
    ImU32 mark[static_cast<usize>(IconRole::Count)] = {};

    IconPaint() = default;
    /// Ink alone, on the window's own ground.
    IconPaint(ImU32 ink);

    /// Ink and marks for a button whose face is @p ground. The ground picks the
    /// marks, not the interface: a dark plate takes the dark ones under both.
    static IconPaint On(ImU32 ground, ImU32 ink);
    /// Ink alone on @p ground: a button lit or disabled, a tab, a list's row.
    static IconPaint InkOn(ImU32 ground, ImU32 ink);

    /// @p a on its way to @p b, for a button whose face fades from one to the other.
    static IconPaint Between(const IconPaint& a, const IconPaint& b, f32 t);
    /// All of it at @p alpha of its strength, for what fades in or out.
    IconPaint Faded(f32 alpha) const;
};

/// An icon's two sizes, in pixels at the current frame height: the box its ink
/// fills. Always even, so a glyph has a middle that falls between two pixels.
/// Small is for a button one row high, Large for a ribbon's tall buttons, the
/// rail and the wheel.
f32 IconSmall();
f32 IconLarge();

/// @p size is the box the ink fills, centred on @p centre. Both land on whole
/// pixels, so a glyph moves and grows by steps rather than blurring between them.
void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, const IconPaint& paint);

} // namespace whiteout::flakes::ui

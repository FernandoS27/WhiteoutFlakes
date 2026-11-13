#pragma once

// ============================================================================
// Where the TVAnim Editor is looking, per document
// (EDIT_MODE_TVANIM_DESIGN.md §2.3, §9): the chosen layer, the gizmo and what
// it works about, and the canvas's options. Held in a session slot
// (`EditSession::State<TvAnimState>()`) and not journalled: it records where
// the user is, not what the model is.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>
#include <whiteout/vector_types.h>

namespace whiteout::flakes::edit {

/// What Rotate and Scale work about (§5.2).
enum class TvPivot : u8 {
    Texture, ///< The game's own: one track per key.
    Set,     ///< The set's centre, where the gizmo stands; writes Translation with it.
    Cursor,  ///< The 2D cursor; the same.
};

/// No gizmo, all of it on the one box, or one of the three alone.
enum class TvGizmoMode : u8 { None, All, Move, Rotate, Scale };

struct TvAnimState {
    /// The window is up in the Animations workspace.
    bool open = false;
    /// The chosen layer: a slot and the ordinal that stands for it. It follows
    /// the texture animation by @ref feature when a Materials edit renumbers
    /// the layers, and falls back to the material's first layer when that is
    /// gone.
    u32 slot = ::whiteout::models::wem::kInvalidIndex;
    u32 ordinal = ::whiteout::models::wem::kInvalidIndex;
    u32 feature = ::whiteout::models::wem::kInvalidIndex;
    TvGizmoMode gizmo = TvGizmoMode::All;
    /// The set's own centre: a gizmo turns what it stands on (USER, 2026-10-09).
    TvPivot pivot = TvPivot::Set;
    Vector2f cursor{0.5f, 0.5f};
    /// Move to a cell of the grid, Rotate to 15 degrees, Scale to 10 %; Ctrl
    /// inverts it for one drag (§5.3).
    bool snap = false;
    u32 cells = 8;
    /// The set's own UVs, dashed, under the set at the playhead (§4.1).
    bool ghost = true;
};

} // namespace whiteout::flakes::edit

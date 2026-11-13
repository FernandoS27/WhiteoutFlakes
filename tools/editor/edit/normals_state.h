#pragma once

// ============================================================================
// The Normals workspace's per-document state (EDIT_MODE_NORMALS_DESIGN.md §6):
// what its view shows and how its tools behave. Held in a session slot
// (`EditSession::State<NormalsViewOptions>()`), so the session's header does
// not name it. The level and the selection are the Mesh workspace's own.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// What the left button does in the 3D view: select, or drag one of the two
/// gizmos that set normals (§8).
enum class NormalsTool : u8 { Select, Aim, Rotate };

/// Tangents ▸ Show (§6.3).
enum class TangentShow : u8 { Off, Lines, Mirrored };

struct NormalsViewOptions {
    /// Auto, the level the workspace opens in: a plain click takes the edge
    /// within reach, else the polygon. Cleared by a level key, set by `5`.
    bool autoLevel = true;
    NormalsTool tool = NormalsTool::Select;

    /// Auto smooth (§7): degrees, and its two switches.
    f32 angle = 60.0f;
    bool keepHard = false;
    bool hardAtUvSeams = false;

    /// Aim (§8): toward the handle instead of away, one direction for all, and
    /// how much of it replaces what was there.
    bool aimToward = false;
    bool aimParallel = false;
    f32 aimBlend = 1.0f;

    /// The views (§6.3). Clay is on when the workspace is first entered.
    bool clay = true;
    /// Clay with the model's normal maps left in: off, the actor is built
    /// without them, so the grey shades by the vertex normals alone.
    bool normalMaps = false;
    bool hardEdges = true;
    bool groups = false;
    bool lines = false;
    /// A line's length, as a share of the model's size.
    f32 lineLength = 0.015f;
    TangentShow tangents = TangentShow::Off;

    /// Check's faint-edge angle, degrees (§10).
    f32 faintAngle = 15.0f;

    /// Copy's normal, in document space; Paste writes it.
    bool copied = false;
    f32 copy[3] = {0.0f, 0.0f, 1.0f};
};

} // namespace whiteout::flakes::edit

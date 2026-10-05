#pragma once

// ============================================================================
// The Workshop's Fracture settings (EDIT_MODE_FRACTURE_DESIGN.md §3.2): what
// the panel edits and the draft is made of. Apart from the draft so the
// document's state can hold them without the geometry behind them.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/model.h>

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A mesh the fracture breaks, and into how many pieces: 1 is Whole.
struct FractureTargetRow {
    u32 mesh = wem::kInvalidIndex;
    u16 pieces = 16;
    bool operator==(const FractureTargetRow&) const = default;
};

/// The Stays rules (§7.2), each one action on every piece. `Below` is the
/// height plane's.
enum class StayRule : u8 { Below, OutsideBlast, Ground, AllDynamic, Invert };

/// What a recording of the draft's blast clip says (§10).
struct FractureReadout {
    /// Seconds into the clip every dynamic piece came to rest at, under the
    /// engine's sleep thresholds (0.05 m/s, 5°/s); negative when one is still
    /// moving at the clip's end.
    f32 settledAt = -1.0f;
    u32 movingAtEnd = 0;
    u32 belowFloor = 0;  ///< Ended with its centroid under the grid.
    u32 flewFar = 0;     ///< Ended past three radii of the blast.
    f32 clipEnd = 0.0f;
};

/// Everything the panel sets (§3.2): the break's, then the physics'.
struct FractureSettings {
    std::string name;
    std::vector<FractureTargetRow> targets;
    u32 seed = 1;
    f32 nearBlast = 0.4f;
    f32 even = 0.5f;
    u8 grain = 0; ///< None, X, Y, Z.
    f32 stretch = 3.0f;
    f32 smallest = 0.1f;
    u8 openParts = 0; ///< Solid where enclosed, Thicken.
    f32 thickness = 0.0f;
    u32 inside = wem::kInvalidIndex;
    f32 uvScale = 1.0f;
    bool keepWhole = true;
    // The physics (§8, §9).
    u32 material = 3;
    u32 hullPoints = 16;
    bool splitHollow = true;
    /// The blast's place and reach; unset, they are the targets' (§8.1).
    bool blastSet = false;
    Vector3f blastCentre{0, 0, 0};
    f32 blastRadius = 0.0f;
    f32 strength = 10.0f;
    f32 length = 0.1f;
    u32 clip = wem::kInvalidIndex;
    f32 at = 0.0f;
    /// The blast clip's length when it should be longer than it is, seconds:
    /// *Lengthen the clip* (§10). 0 keeps it.
    f32 clipSeconds = 0.0f;
    bool decayFollows = true;
    /// Every seed of the last break, static or not (§7.3): a piece is static
    /// when the seed nearest its centroid was.
    std::vector<Vector3f> staticPlaces;
    std::vector<Vector3f> freePlaces;

    bool operator==(const FractureSettings&) const = default;
    /// Whether @p other breaks the meshes the same way, so a change between the
    /// two touches only the physics and keeps the pieces (§11.2).
    bool SameBreak(const FractureSettings& other) const;
};

} // namespace whiteout::flakes::edit

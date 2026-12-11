#pragma once

// ============================================================================
// The Workshop's Fracture settings (EDIT_MODE_FRACTURE_DESIGN.md §3.2, and the
// next round's, EDIT_MODE_FRACTURE_NEXT_DESIGN.md): what the panel edits and
// the draft is made of. Apart from the draft so the document's state can hold
// them without the geometry behind them.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/model.h>

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A mesh the fracture breaks. `pieces` is its own count when pinned, 1 for
/// Whole; 0 takes its share of the total by size (NEXT §2.2).
struct FractureTargetRow {
    u32 mesh = wem::kInvalidIndex;
    u16 pieces = 0;
    bool operator==(const FractureTargetRow&) const = default;
};

/// A plane *Slices* cuts along (NEXT §12.1), placed on its own: a rectangle
/// about `centre` facing `normal`, `width` to each side along `along` and
/// `height` across it. It parts what it cuts all the way through, and leaves
/// the rest of the model as it is.
struct FracturePlane {
    Vector3f centre{0, 0, 0};
    Vector3f normal{0, 0, 1}; ///< Unit.
    Vector3f along{1, 0, 0};  ///< Unit, square to the normal.
    f32 width = 0.0f;         ///< Halves, model units.
    f32 height = 0.0f;
    bool operator==(const FracturePlane&) const = default;

    /// The way its height runs.
    Vector3f Across() const {
        return cross(normal, along);
    }
};

/// How the pieces start (NEXT §4.2): what pushes them, and when each lets go.
enum class FracturePush : u8 { Blast, Implode, None };
enum class FractureRelease : u8 { AllAtOnce, BottomUp, TopDown, Outward };

/// What a model draws until its fracture starts, and in every other clip
/// (NEXT §11): the pieces, each riding one bone, or the whole mesh, which the
/// pieces take the place of at the start. *Auto* is the whole mesh for a
/// target skinned to several bones, which rigid pieces cannot follow.
enum class FractureBefore : u8 { Auto, Whole, Pieces };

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
    /// *Break*: 0 Fracture, along cells of drawn seeds; 1 Slices, along planes.
    u8 method = 0;
    /// *Pieces*: what the targets with no count of their own share.
    u16 total = 16;
    /// *Slices*' planes (NEXT §12.1).
    std::vector<FracturePlane> planes;
    /// *Cut the skeleton* (NEXT §12.3): a sliced piece keeps its skin, on
    /// copies of the bones it rode, so it moves on with the animation.
    bool cutSkeleton = false;
    /// *Cut the ragdoll with it* (NEXT §12.5): the bodies the model has on the
    /// bones cut are stated again on each piece's copies, so a piece ragdolls
    /// by itself. Read with the skeleton cut alone.
    bool cutRagdoll = true;
    u32 seed = 1;
    f32 nearBlast = 0.4f;
    f32 even = 0.5f;
    u8 grain = 0; ///< None, X, Y, Z.
    f32 stretch = 3.0f;
    f32 smallest = 0.1f;
    u8 openParts = 0; ///< Solid where enclosed, Thicken.
    f32 thickness = 0.0f;
    /// The filling (NEXT §5): `inside` is a slot of the model's, or none for
    /// the outside's own. `filling` makes one instead: 1 a copy of the
    /// outside's, 2 one over `fillingTexture`.
    u32 inside = wem::kInvalidIndex;
    u8 filling = 0;
    u32 fillingTexture = wem::kInvalidIndex;
    /// The opened fracture made the `inside` slot, so it goes with it.
    bool insideMade = false;
    u8 fillingUvs = 0; ///< Tiled, One square.
    u32 mapSize = 1024;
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
    /// *Start* (NEXT §4.2): the push, the release, and a staggered release's
    /// time in seconds.
    FracturePush push = FracturePush::Blast;
    FractureRelease release = FractureRelease::AllAtOnce;
    f32 over = 1.0f;
    /// *Loosen*: how much smaller each piece's hull is than the piece. At 0
    /// the pieces lock together, and a stacked mass stands with no push.
    f32 loosen = 0.0f;
    u32 clip = wem::kInvalidIndex;
    f32 at = 0.0f;
    /// How fast the pieces move once they let go, against the clip: 0.5 is
    /// slow motion. The bake's alone: StarCraft II runs its own.
    f32 timeScale = 1.0f;
    FractureBefore before = FractureBefore::Auto;
    /// The blast clip's length when it should be longer than it is, seconds:
    /// *Lengthen the clip* (§10). 0 keeps it.
    f32 clipSeconds = 0.0f;
    bool decayFollows = true;
    /// Every seed of the last break, static or not (§7.3): a piece is static
    /// when the seed nearest its centroid was.
    std::vector<Vector3f> staticPlaces;
    std::vector<Vector3f> freePlaces;

    bool operator==(const FractureSettings&) const = default;
    /// Whether the pieces keep their skin: *Slices*' alone.
    bool SkeletonCut() const {
        return method != 0 && cutSkeleton;
    }
    /// Whether anything reads the centre and its reach (NEXT §4.2): the push,
    /// an *Outward* release, or pieces smaller near it.
    bool UsesCentre() const {
        return push != FracturePush::None || release == FractureRelease::Outward ||
               (method == 0 && nearBlast > 0.0f);
    }
    /// Whether @p other breaks the meshes the same way, so a change between the
    /// two touches only the physics and keeps the pieces (§11.2).
    bool SameBreak(const FractureSettings& other) const;
};

} // namespace whiteout::flakes::edit

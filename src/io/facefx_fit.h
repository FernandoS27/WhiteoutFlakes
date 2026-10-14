#pragma once

// ============================================================================
// A FaceFX actor fitted to a model whose bones changed
// (FACEFX_WRITER_DESIGN.md §2).
//
// The game binds each actor bone to the model node of its name, and poses it
// in its model parent's bind frame, the model's `BPOS`:
//
//   world[X] = Bind[X]^-1 . L . Bind[parent] . world[parent]   (row vectors)
//
// So when bones are deleted, added or renamed, the fit keeps the face where it
// was rather than re-deriving it from the model (shipped actors do not sit at
// their model's bind):
//   - a bone the model no longer has is dropped: one missing bone, and the
//     game plays no face at all;
//   - a bone whose node was renamed is renamed;
//   - a bone whose parent is another node now (one above it deleted or added)
//     has its rest and pose deltas carried into the new parent's frame,
//     L' = L . C, C = Bind[old parent] . Bind[new parent]^-1.
// That carry is exact for a rigid or uniformly scaled C. A shear or a per-axis
// scale has no TRS; the fit is then the nearest one, and says so.
//
// A bind frame that moved under the same parent is not carried: Make Rest
// moves the mesh with it, and the actor fits as it is.
// ============================================================================

#include "facefx_archive.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

/// A bind frame as `BPOS` stores it: a row-major 3x3, then a position. Row
/// vectors, model axes.
using FaceFxBindFrame = std::array<f64, 12>;
inline constexpr FaceFxBindFrame kFaceFxIdentityFrame{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
inline constexpr u32 kFaceFxNoParent = 0xFFFFFFFFu;

/// A model node as the game binds an actor by it.
struct FaceFxRigNode {
    std::string name;
    u32 parent = kFaceFxNoParent; ///< Index into `FaceFxRig::nodes`.
    FaceFxBindFrame bind = kFaceFxIdentityFrame;
    /// What the node is known by across a rename (an `.mdx` object id); -1
    /// for none.
    i64 id = -1;
};

struct FaceFxRig {
    std::vector<FaceFxRigNode> nodes;

    /// The first node named @p name, as the game looks one up; or
    /// kFaceFxNoParent.
    u32 Find(std::string_view name) const;
};

/// What fitting does to one actor bone.
struct FaceFxBoneFit {
    std::string bone;     ///< As the actor names it.
    std::string node;     ///< The model node the game looks it up as.
    std::string newName;  ///< The entry's name after the fit.
    bool missing = false; ///< Not in the model by name, nor renamed: dropped.
    bool renamed = false; ///< Its node is there under `renamedTo`.
    std::string renamedTo;
    bool reparented = false; ///< Its node hangs under another one now.
    std::string oldParent, newParent; ///< Empty for the root.
    /// False where the carry is the nearest TRS rather than the same face: a
    /// sheared or unevenly scaled frame change, or a bound parent gone.
    bool exact = true;
    bool parentLost = false; ///< Its old parent was a bound bone the model lost.
    /// C, in FaceFX axes, applied as `L' = L . C`.
    FaceFxBindFrame carry = kFaceFxIdentityFrame;

    bool Changes() const {
        return missing || renamed || reparented;
    }
};

struct FaceFxFit {
    std::vector<FaceFxBoneFit> bones; ///< One per actor bone, in the actor's order.

    /// Nothing to change: the actor fits the model as it stands.
    bool Fits() const;
    u32 Missing() const;
    u32 Renamed() const;
    u32 Reparented() const;
    u32 Inexact() const;
};

/// What fitting an actor with @p actorBones, last fitted to @p before, to
/// @p after takes. Nodes are matched by the game's name rule
/// (`WarcraftFaceFxBoneName`), then by `id` for one renamed since.
FaceFxFit PlanFaceFxFit(std::span<const std::string> actorBones, const FaceFxRig& before,
                        const FaceFxRig& after);

/// @p fit applied to @p archive's bone list: entries dropped, renamed and
/// carried into their new parents' frames. Nothing else in an actor names a
/// bone. False, and nothing changed, when @p fit was planned for other bones.
bool ApplyFaceFxFit(FaceFxArchive& archive, const FaceFxFit& fit);

} // namespace whiteout::flakes::io

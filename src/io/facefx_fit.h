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
// A bind frame that moved under the same parent (Orient, Rotate or Move in
// Nodes) is carried for the model's own actor only, from the frames it was
// fitted at (`FaceFxRigNode::fitted`, which Make Rest moves with the mesh):
//   L' = lead . L . carry, lead = Bind'[X] . Bind[X]^-1, carry = Bind[P] . Bind'[P]^-1.
// The lead is exact while the bone's own origin stays (an Orient, or the turned
// root of a Rotate); where it moved it is the nearest fit at rest. A shipped
// actor is left alone, and its face turns with the bone
// (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO7, the user's Q3).
// ============================================================================

#include "facefx_archive.h"

#include <array>
#include <optional>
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
    /// The frame the model's own actor was last fitted at, where the model
    /// remembers one; the bind where it does not.
    std::optional<FaceFxBindFrame> fitted;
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
    /// Its bind frame, or its parent's, moved since the actor was fitted, and
    /// the actor is the model's own: carried.
    bool rebound = false;
    /// The same for an actor that is not the model's own, which is left alone:
    /// its face turns with the bone.
    bool turnsWithBone = false;
    std::string oldParent, newParent; ///< Empty for the root.
    /// False where the carry is the nearest TRS rather than the same face: a
    /// sheared or unevenly scaled frame change, or a bound parent gone.
    bool exact = true;
    bool parentLost = false; ///< Its old parent was a bound bone the model lost.
    /// C, in FaceFX axes, applied as `L' = L . C`.
    FaceFxBindFrame carry = kFaceFxIdentityFrame;
    /// The re-bound bone's own frame change, in FaceFX axes, applied as
    /// `L' = lead . L`.
    FaceFxBindFrame lead = kFaceFxIdentityFrame;

    bool Changes() const {
        return missing || renamed || reparented || rebound;
    }
};

struct FaceFxFit {
    std::vector<FaceFxBoneFit> bones; ///< One per actor bone, in the actor's order.

    /// Nothing to change: the actor fits the model as it stands.
    bool Fits() const;
    u32 Missing() const;
    u32 Renamed() const;
    u32 Reparented() const;
    u32 Rebound() const;
    u32 TurnsWithBones() const;
    u32 Inexact() const;
};

/// What fitting an actor with @p actorBones, last fitted to @p before, to
/// @p after takes. Nodes are matched by the game's name rule
/// (`WarcraftFaceFxBoneName`), then by `id` for one renamed since. With
/// @p rebinds, the actor is the model's own, and a bind frame that moved from
/// the one it was fitted at (`fitted`) is carried; without, it is counted.
FaceFxFit PlanFaceFxFit(std::span<const std::string> actorBones, const FaceFxRig& before,
                        const FaceFxRig& after, bool rebinds = false);

/// @p bone's rest (its `bind`) in the model's axes, as a row-vector frame: the
/// turn and place its model node takes relative to its model parent's frame,
/// `Bind[X] . Bind[parent]^-1`, for the actor to sit at the bind.
FaceFxBindFrame FaceFxRestInModel(const FaceFxBone& bone);

/// @p fit applied to @p archive's bone list: entries dropped, renamed and
/// carried into their new parents' frames. Nothing else in an actor names a
/// bone. False, and nothing changed, when @p fit was planned for other bones.
bool ApplyFaceFxFit(FaceFxArchive& archive, const FaceFxFit& fit);

} // namespace whiteout::flakes::io

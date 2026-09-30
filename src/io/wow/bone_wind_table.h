#pragma once

// ============================================================================
// BoneWindModifiers → the per-model sway of a bone-wind `.m2` (global 0x40000).
//
// `CM2Shared_Initialize` (12.1 0x1418DF8F3) starts a wind model at multipliers
// (1, 1, 1) and a phase period of 3500, then folds in every
// `BoneWindModifierModel` row keyed by the model's FileDataID: each row's
// `BoneWindModifiers.Multiplier` multiplies in, and its `PhaseMultiplier`
// divides the period when it lies in (0, 3500]. A row naming no modifier is
// skipped. 694 of the 971 game models with the flag have no row and run on the
// defaults. See M2_FLAGS_RE.md §3.14.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <span>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

/// One `BoneWindModifiers` row.
struct BoneWindModifier {
    Vector3f multiplier = {1.0f, 1.0f, 1.0f};
    f32 phaseMultiplier = 1.0f;
};

/// What a wind model sways with.
struct BoneWindParams {
    Vector3f multiplier = {1.0f, 1.0f, 1.0f}; ///< `M[0..2]`, per axis
    f32 period = 3500.0f;                     ///< phase advances by `dtMs · speed / period`
};

/// 12.1's fold of a model's modifier rows, in row order.
BoneWindParams CombineBoneWind(std::span<const BoneWindModifier> modifiers);

/// `BoneWindModifiers.db2` and `BoneWindModifierModel.db2`, parsed.
class BoneWindTable {
public:
    /// Read both tables through @p provider. Idempotent after a success.
    bool Load(IContentProvider& provider);

    bool Loaded() const noexcept {
        return loaded_;
    }

    /// The parameters for the model with FileDataID @p fileDataId; the defaults
    /// when it has no row or the tables are not loaded.
    BoneWindParams ForModel(u32 fileDataId) const;

    usize ModifierCount() const noexcept {
        return modifiers_.size();
    }

private:
    bool loaded_ = false;
    std::unordered_map<u32, BoneWindModifier> modifiers_;
    /// Modifier ids per model FileDataID, in `BoneWindModifierModel` row order.
    std::unordered_map<u32, std::vector<u32>> byModel_;
};

} // namespace whiteout::flakes::io::wow

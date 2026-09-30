#pragma once

// ============================================================================
// AnimationData → the one flag 12.1's unit path reads from it.
//
// `CGUnit_C::UpdateWorldTransform` (sub_142054BC0) forces full ground alignment
// when the row of bone 0's sequence id, taken through its BehaviorID, has
// `Flags[0] & 0x200` (64 rows: 550-563, 618-649, 702, 730, 731). Layout
// BBF66A3C, FDID 1375431: Fallback, BehaviorTier, BehaviorID, Flags[2].
// See M2_FLAGS_RE.md §3.1.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <unordered_map>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

class AnimationDataTable {
public:
    bool Load(IContentProvider& provider);
    bool Loaded() const noexcept {
        return loaded_;
    }

    /// Whether a sequence with animation id @p animationId forces the unit
    /// path's full ground alignment.
    bool ForcesGroundAlignment(u32 animationId) const;

private:
    struct Row {
        u32 behaviorId = 0;
        u32 flags0 = 0;
    };
    bool loaded_ = false;
    std::unordered_map<u32, Row> rows_;
};

} // namespace whiteout::flakes::io::wow

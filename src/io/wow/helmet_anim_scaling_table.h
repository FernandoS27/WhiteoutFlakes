#pragma once

// ============================================================================
// HelmetAnimScaling → how much a helmet lets a body's flagged bones move.
//
// `HelmetAnimScaling_ApplyToHelmet(comp, key)` (12.1 0x1402DEF40) works on the
// character BODY: for a body with global 0x200, the row whose relation is `key`
// (a HelmetGeosetVisDataID) and whose RaceID is the body's race (or ChrRaces'
// `HelmetAnimScalingRaceID` stand-in) sets the blend modificator of every bone
// flagged 0x1000 — a Pandaren's ears under a helmet. 12.1's callers pass 0 or
// 1, which no row carries, so in 12.1 nothing is ever scaled. M2_FLAGS_RE.md §3.7.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <unordered_map>
#include <vector>

namespace whiteout {
namespace m2 {
struct Model;
}
} // namespace whiteout

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

struct HelmetAnimScalingRow {
    u32 raceId = 0;
    f32 amount = 1.0f;
    u32 helmetGeosetVisDataId = 0; ///< The relation the client looks rows up by.
};

/// `HelmetAnimScaling.db2` and `ChrRaces.HelmetAnimScalingRaceID`, parsed.
class HelmetAnimScalingTable {
public:
    bool Load(IContentProvider& provider);
    bool Loaded() const noexcept {
        return loaded_;
    }
    const std::vector<HelmetAnimScalingRow>& Rows() const noexcept {
        return rows_;
    }
    /// The race a body's rows are looked up by: ChrRaces' stand-in, else the race.
    u32 LookupRace(u32 race) const;

private:
    bool loaded_ = false;
    std::vector<HelmetAnimScalingRow> rows_;
    std::unordered_map<u32, u32> raceStandIn_;
};

/// 12.1's `HelmetAnimScaling_ApplyToHelmet` on @p body for @p race and relation
/// @p key. On a match every 0x1000 bone's entry of @p blendModificators (sized
/// to the body's bones, 1 where unset) becomes the row's Amount, or 1 for key
/// 0. Returns whether a row matched.
bool ApplyHelmetAnimScaling(const HelmetAnimScalingTable& table, u32 race, u32 key,
                            const ::whiteout::m2::Model& body,
                            std::vector<f32>& blendModificators);

} // namespace whiteout::flakes::io::wow

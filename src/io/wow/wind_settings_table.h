#pragma once

// ============================================================================
// WindSettings → the rows 12.1's MapWind sources are made of.
//
// A zone's wind is `AreaTable.WindSettingsID` and the weather's (falling back
// to `Map.WindSettingsID`); each names one of these rows, and a source then
// random-walks inside it (profiles/wow/wow_wind.h). Layout from the client's
// meta (0x143BC6D10, FDID 943871); `Frequency` and `Duration` are never read.
// See M2_FLAGS_RE.md §3.14.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

/// One `WindSettings` row.
struct WindSettingsRow {
    u32 id = 0;
    Vector3f baseDir = {0.0f, 0.0f, 0.0f};
    Vector3f varianceDir = {0.0f, 0.0f, 0.0f};
    Vector3f maxStepDir = {0.0f, 0.0f, 0.0f};
    f32 baseMag = 0.0f;
    f32 varianceMagOver = 0.0f;
    f32 varianceMagUnder = 0.0f;
    f32 maxStepMag = 0.0f; ///< Clamped to 0.5 at load, as the client does.
    i32 flags = 0;
};

/// `WindSettings.db2`, parsed, in file order.
class WindSettingsTable {
public:
    bool Load(IContentProvider& provider);

    bool Loaded() const noexcept {
        return loaded_;
    }

    const std::vector<WindSettingsRow>& Rows() const noexcept {
        return rows_;
    }

    /// The row with id @p id, or null.
    const WindSettingsRow* Find(u32 id) const;

private:
    bool loaded_ = false;
    std::vector<WindSettingsRow> rows_;
};

} // namespace whiteout::flakes::io::wow

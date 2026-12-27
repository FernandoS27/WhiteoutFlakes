#pragma once

// ============================================================================
// A model's effects in one PopcornFX file (step 3 of
// WOW_CORN_EFFECT_REUSE_DESIGN.md).
//
// The file has one root, which reads the row its node names and starts only the
// effect that row is of. Each emitter keeps its CORN node, on its own bone.
// ============================================================================

#include "corn_effect_table.h"

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct CornPack {
    CfxBundle bundle;
    /// By bundle of the tables: whether it is in the pack.
    std::vector<bool> packed;
};

/// Every bundle of @p tables that names rows on @p lane, as one named @p name.
/// One whose root is not in the libraries' form stays out, as does one in
/// another frame than the first; nothing when fewer than two are left.
std::optional<CornPack> PackCornEffects(const CornTables& tables, CornLane lane, const std::string& name);

} // namespace whiteout::flakes

#pragma once

// Where the looks of Overwatch's models are said: a map's lists name a model or
// an entity with each look it has there, and an effect names those it draws.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>
#include <whiteout/models/ow/placement.h>

#include <map>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;
class ProgressMonitor;

/// How often something is so in the game.
struct OwPlacedCount {
    u32 onMaps = 0;
    u32 byEffects = 0;
};
/// By the model or entity and its look, 0 for an entity's own.
using OwPlacedLooks = std::map<std::pair<models::ow::Guid, models::ow::Guid>, OwPlacedCount>;

/// @brief Whether @p guid is a map's list or an effect, one of those read below.
bool OwPlacesModels(models::ow::Guid guid);

/// @brief Read @p files, each of which OwPlacesModels. Some 600 MB of them, in
///        a few seconds.
OwPlacedLooks OwReadPlacements(IContentProvider& provider, std::span<const models::ow::Guid> files,
                               ProgressMonitor* progress);

} // namespace whiteout::flakes::io

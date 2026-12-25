#pragma once

// ============================================================================
// What a game's models are read with beside their own files: World of
// Warcraft's client tables, StarCraft II's GameData, Diablo IV's CoreTOC,
// Overwatch's entities. One function a game; StorageSession reads the result on
// the task thread with the storage, whoever opened that.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <functional>
#include <optional>

namespace whiteout::flakes::io {
class FileContentProvider;
class ProgressMonitor;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

struct CatalogRead {
    const char* title = "";
    /// Beside the open of the storage, which is 70.
    u64 weight = 0;
    /// On the task thread, into tables of its own: it spreads over the workers
    /// itself, so it is no worker's.
    std::function<void(io::ProgressMonitor&)> read;
    /// On the host thread after it, where a spawn that came first may have read
    /// its own.
    std::function<void()> adopt;
};

/// What @p provider's game still has to read before a model of it spawns
/// without waiting. Nothing when that is in hand, or the game has none. Host
/// thread.
std::optional<CatalogRead> UnreadCatalog(renderer::RenderService& service, io::FileContentProvider& provider);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// Fetching what the asset manager is asked for: reading each needed file from
// where its scene reads, and handing it to the manager decoded.
//
// A need says everything its read depends on (file, art tier, provider), so
// many are fetched at once, on whichever threads. Making the graphics objects
// stays with AssetManager::CommitPrepared.
// ============================================================================

#include "renderer/assets/asset_manager.h"

#include <span>

namespace whiteout::interfaces {
class WorkerPool;
}
namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::renderer::assets {

/// One need and the provider its scene reads through.
struct AssetFetch {
    AssetManager::NeedInfo need;
    io::IContentProvider* provider = nullptr;
};

/// Fetch every one of @p fetches into @p assets and return when all are there
/// or marked missing. @p workers (null for none) share the files of providers
/// that read directly. The calling thread, which must be the scenes', takes
/// files too, and it alone reads from other providers, opens an install and
/// builds child models.
void FetchAssets(AssetManager& assets, std::span<const AssetFetch> fetches, interfaces::WorkerPool* workers);

} // namespace whiteout::flakes::renderer::assets

#include "io/d4/d4_asset_cache.h"

#include "io/d4/d4_player.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/sno/d4/game.h>

#include <chrono>
#include <cstdio>

namespace whiteout::flakes::io {

D4AssetCache::D4AssetCache(IContentProvider* provider) : provider_(provider) {}
D4AssetCache::~D4AssetCache() = default;

void D4AssetCache::SetContentProvider(IContentProvider* provider) {
    if (provider_ == provider)
        return;
    provider_ = provider;
    Clear();
}

void D4AssetCache::Clear() {
    game_.reset();
    tried_ = false;
    outfits_.clear();
}

const D4PlayerDesc* D4AssetCache::OutfitFor(i32 actorId) const {
    const auto it = outfits_.find(actorId);
    return it == outfits_.end() ? nullptr : it->second.get();
}

void D4AssetCache::SetOutfit(i32 actorId, const D4PlayerDesc& outfit) {
    outfits_[actorId] = std::make_shared<const D4PlayerDesc>(outfit);
}

std::unique_ptr<sno::d4::Game> D4AssetCache::OpenGame(IContentProvider* provider) {
    if (!provider)
        return nullptr;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::string> issues;
    auto game = sno::d4::Game::open(
        [provider](const std::string& path) { return provider->ReadFile(path); }, &issues);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] %s\n", issue.c_str());
    if (!game) {
        std::fprintf(stderr, "[d4] no Diablo IV CoreTOC in this storage\n");
        return nullptr;
    }
    std::fprintf(stderr, "[d4] CoreTOC: %zu files, opened in %.0f ms\n", game->toc().size(), ms);
    return std::make_unique<sno::d4::Game>(std::move(*game));
}

void D4AssetCache::Adopt(std::unique_ptr<sno::d4::Game> game) {
    game_ = std::move(game);
    tried_ = true;
}

const sno::d4::Game* D4AssetCache::Game() {
    if (!tried_ && provider_)
        Adopt(OpenGame(provider_));
    return game_.get();
}

} // namespace whiteout::flakes::io

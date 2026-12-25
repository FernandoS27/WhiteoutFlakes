#include "io/d4/d4_asset_cache.h"

#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/sno/d4/game.h>

#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

namespace {

std::shared_ptr<const sno::d4::Game> ReadGame(
    std::function<std::optional<std::vector<u8>>(const std::string&)> read) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::string> issues;
    auto game = sno::d4::Game::open(std::move(read), &issues);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] %s\n", issue.c_str());
    if (!game) {
        std::fprintf(stderr, "[d4] no Diablo IV CoreTOC in this storage\n");
        return nullptr;
    }
    std::fprintf(stderr, "[d4] CoreTOC: %zu files, opened in %.0f ms\n", game->toc().size(), ms);
    return std::make_shared<const sno::d4::Game>(std::move(*game));
}

} // namespace

D4AssetCache::D4AssetCache(IContentProvider* provider) : provider_(provider) {}
D4AssetCache::~D4AssetCache() = default;

void D4AssetCache::SetContentProvider(IContentProvider* provider) {
    const InstallRef from(provider);
    if (provider_ == provider && from.Same(install_))
        return;
    provider_ = provider;
    install_ = from;
    moved_ = tried_;
}

void D4AssetCache::Clear() {
    game_.reset();
    tried_ = false;
    moved_ = false;
    gameLights_.reset();
    gameLightsTried_ = false;
}

std::shared_ptr<const renderer::profiles::diablo4::D4GameLightPrograms> D4AssetCache::GameLights() {
    if (!gamePrograms_ || gameLightsTried_)
        return gameLights_;
    const sno::d4::Game* game = Game();
    if (!game)
        return nullptr;
    gameLightsTried_ = true;
    std::string why;
    gameLights_ = renderer::profiles::diablo4::BuildD4GameLightPrograms(*game, &why);
    if (!gameLights_)
        std::fprintf(stderr, "[d4] route B: no lights: %s\n", why.c_str());
    return gameLights_;
}

std::shared_ptr<const sno::d4::Game> D4AssetCache::OpenGame(IContentProvider* provider) {
    if (!provider)
        return nullptr;
    IContentProvider::StorageView view = provider->ViewStorage(ProductId::D4);
    if (!view.id)
        return ReadGame([provider](const std::string& path) { return provider->ReadFile(path); });

    // One per install. A Game's reads hold its storage, so while it lives the
    // storage's address is no other's.
    struct Slot {
        std::mutex mu;
        std::weak_ptr<const sno::d4::Game> game;
    };
    static std::mutex mu;
    static std::map<const void*, std::shared_ptr<Slot>> slots;
    std::shared_ptr<Slot> slot;
    {
        const std::lock_guard lock(mu);
        std::erase_if(slots, [](const auto& s) { return s.second.use_count() == 1 && s.second->game.expired(); });
        std::shared_ptr<Slot>& s = slots[view.id.get()];
        if (!s)
            s = std::make_shared<Slot>();
        slot = s;
    }
    const std::lock_guard open(slot->mu);
    if (std::shared_ptr<const sno::d4::Game> game = slot->game.lock())
        return game;
    std::shared_ptr<const sno::d4::Game> game = ReadGame(std::move(view.read));
    slot->game = game;
    return game;
}

std::shared_ptr<const sno::d4::Game> D4AssetCache::LooseGame() const {
    if (!provider_)
        return nullptr;
    return ReadGame([provider = provider_](const std::string& path) { return provider->ReadFile(path); });
}

void D4AssetCache::Adopt(std::shared_ptr<const sno::d4::Game> game, const IContentProvider* provider) {
    if (game != game_)
        Clear();
    game_ = std::move(game);
    tried_ = true;
    moved_ = provider != provider_;
}

const std::shared_ptr<const sno::d4::Game>& D4AssetCache::SharedGame() {
    if ((!tried_ || moved_) && provider_)
        Adopt(OpenGame(provider_), provider_);
    return game_;
}

} // namespace whiteout::flakes::io

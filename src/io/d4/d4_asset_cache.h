#pragma once

// D4AssetCache — Diablo IV's install, as the SNO files see it.
//
// It owns the one d4::Game per storage: the CoreTOC that names all 886k files,
// the reader set up with the game's format hashes and type layouts, and the
// parsed files by id that every actor shares. Opening the Game takes 0.5-0.9 s,
// so a host reads it on a task once the storage is open (OpenGame) and hands
// it over (Adopt); a spawn that comes first opens it itself, and either open is
// timed in the log.
//
// Single-threaded, as D2rAssetCache is: the loader owns it and the spawn path
// is its only caller. OpenGame touches no cache state and may run anywhere.

#include "whiteout/flakes/types.h"

#include <map>
#include <memory>
#include <optional>

namespace whiteout::sno::d4 {
class Game;
}
namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4GameLightPrograms;
}

namespace whiteout::flakes::io {

class IContentProvider;
struct D4PlayerDesc;

class D4AssetCache {
public:
    explicit D4AssetCache(IContentProvider* provider);
    ~D4AssetCache();

    /// @brief Re-point at another provider. Implies @ref Clear: one install's
    ///        files are not another's.
    void SetContentProvider(IContentProvider* provider);
    void Clear();

    /// @brief The install's Game, opened on the first ask; null when the
    ///        storage has no Diablo IV CoreTOC (remembered, and logged once).
    const sno::d4::Game* Game();

    IContentProvider* Provider() const {
        return provider_;
    }

    /// @brief Whether the Game was opened or found missing for this provider.
    bool Loaded() const {
        return tried_;
    }

    /// @brief Open @p provider's Game, timed and logged; null when its storage
    ///        has no Diablo IV CoreTOC. Reads through the provider and nothing
    ///        else, so a host task may call it.
    static std::unique_ptr<sno::d4::Game> OpenGame(IContentProvider* provider);

    /// @brief Take a Game OpenGame read for this cache's provider.
    void Adopt(std::unique_ptr<sno::d4::Game> game);

    /// @brief What player actor @p actorId wears when it loads; null: bare.
    ///        Another install forgets them.
    const D4PlayerDesc* OutfitFor(i32 actorId) const;
    void SetOutfit(i32 actorId, const D4PlayerDesc& outfit);

    /// @brief Whether a model reads route B's programs with its materials
    ///        (D4_ROUTE_B_PLAN.md P12). A change applies to the next load.
    bool GamePrograms() const {
        return gamePrograms_;
    }
    void SetGamePrograms(bool on) {
        gamePrograms_ = on;
    }
    /// @brief Route B's light programs (P13), read on the first ask once
    ///        GamePrograms is on; null without them (logged once).
    std::shared_ptr<const renderer::profiles::diablo4::D4GameLightPrograms> GameLights();

private:
    IContentProvider* provider_ = nullptr;
    bool gamePrograms_ = false;
    std::shared_ptr<const renderer::profiles::diablo4::D4GameLightPrograms> gameLights_;
    bool gameLightsTried_ = false;
    std::unique_ptr<sno::d4::Game> game_;
    bool tried_ = false;
    std::map<i32, std::shared_ptr<const D4PlayerDesc>> outfits_;
};

} // namespace whiteout::flakes::io

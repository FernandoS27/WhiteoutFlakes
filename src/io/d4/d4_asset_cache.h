#pragma once

// D4AssetCache — Diablo IV's install, as the SNO files see it.
//
// It points at the one d4::Game of the install its provider reads: the CoreTOC
// that names all 886k files, the reader set up with the game's format hashes
// and type layouts, and the parsed files by id that every actor shares. The
// Game is one per install for the whole process, held by whoever uses it, so
// tabs on their own providers share it. Opening it takes 0.5-0.9 s, so a host
// reads it on a task once the storage is open (OpenGame) and hands it over
// (Adopt); a spawn that comes first opens it itself, and either open is timed
// in the log.
//
// Single-threaded, as D2rAssetCache is: the loader owns it and the spawn path
// is its only caller. OpenGame touches no cache state and may run anywhere.

#include "io/install_ref.h"
#include "whiteout/flakes/types.h"

#include <memory>

namespace whiteout::sno::d4 {
class Game;
}
namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4GameLightPrograms;
}

namespace whiteout::flakes::io {

class IContentProvider;

class D4AssetCache {
public:
    explicit D4AssetCache(IContentProvider* provider);
    ~D4AssetCache();

    /// @brief Re-point at another provider. The Game stays when that provider
    ///        reads the same install, which the next @ref Game settles.
    void SetContentProvider(IContentProvider* provider);
    void Clear();

    /// @brief The install's Game, opened on the first ask; null when the
    ///        storage has no Diablo IV CoreTOC (remembered, and logged once).
    const sno::d4::Game* Game() {
        return SharedGame().get();
    }
    /// @brief The same, to hold: a model keeps its install's Game while it
    ///        lives, whatever the cache moves on to.
    const std::shared_ptr<const sno::d4::Game>& SharedGame();
    /// @brief A Game of its own, whose reads take the loose files beside the
    ///        model first: what a file opened from disk is read with.
    std::shared_ptr<const sno::d4::Game> LooseGame() const;

    IContentProvider* Provider() const {
        return provider_;
    }

    /// @brief Whether the Game was opened or found missing for this provider.
    bool Loaded() const {
        return tried_ && !moved_;
    }

    /// @brief Whether a Game was asked for since the last Clear, whichever
    ///        provider it was: asking again then opens one only for an install
    ///        nothing else has open.
    bool Asked() const {
        return tried_;
    }

    /// @brief The Game of @p provider's install: the one already open, or
    ///        opened here, timed and logged. Null when its storage has no
    ///        Diablo IV CoreTOC. A host task may call it.
    static std::shared_ptr<const sno::d4::Game> OpenGame(IContentProvider* provider);

    /// @brief Take the Game OpenGame read for @p provider. Kept whichever
    ///        provider this cache is on: one that reads the same install finds
    ///        it, and any other opens its own.
    void Adopt(std::shared_ptr<const sno::d4::Game> game, const IContentProvider* provider);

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
    InstallRef install_; ///< The provider's when it was set: a host re-points one.
    bool gamePrograms_ = false;
    std::shared_ptr<const renderer::profiles::diablo4::D4GameLightPrograms> gameLights_;
    bool gameLightsTried_ = false;
    std::shared_ptr<const sno::d4::Game> game_;
    bool tried_ = false;
    /// The provider changed since game_ was read.
    bool moved_ = false;
};

} // namespace whiteout::flakes::io

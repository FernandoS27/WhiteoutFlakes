#pragma once

// ============================================================================
// The game storages the viewer reads through, and the profile it is working in.
//
// A profile is a settings page and an ini section; nothing about it opens
// anything. The provider's active product is a separate fact, moved only by
// content that needs it (FollowModelGame). A storage and its game's catalog
// (game_catalogs.h) are read on the task thread, whoever asked for them.
// ============================================================================

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

namespace whiteout::flakes::io {
class FileContentProvider;
class IContentProvider;
class LoadTaskRunner;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class StorageSession {
public:
    StorageSession(renderer::RenderService& service, io::LoadTaskRunner& tasks);

    /// The provider every document reads through: the default scene's.
    io::FileContentProvider& Provider();
    /// The same provider, aliased without ownership so every document scene
    /// shares one CASC/MPQ/install set.
    std::shared_ptr<io::IContentProvider> SharedProvider();

    // ---- Profile ----
    ProductId SettingsProfile() const {
        return settingsProfile_;
    }
    /// Picked in Settings: persisted, because the next launch should come back
    /// to it, and applied to nothing.
    void SetSettingsProfile(ProductId game);
    /// The page shown without persisting it (the `--ui-shot` harness).
    void ShowSettingsProfile(ProductId game) {
        settingsProfile_ = game;
    }
    /// Load @p game's ini settings into the provider's slot for it and serve that
    /// product. Once per product per session unless @p force: re-applying
    /// overwrites session-only state and invalidates a storage that is open and
    /// correct. `force` is for an explicit settings edit, which must reach the
    /// live storage so it reopens.
    void ApplyProfile(ProductId game, bool force);
    /// Runs when a profile's ini settings are about to be (re)applied to its
    /// slot: whatever was read from the previous install goes stale.
    void SetOnProfileApplying(std::function<void(ProductId)> fn) {
        onProfileApplying_ = std::move(fn);
    }

    /// Point the shared provider at the game a document belongs to, so its
    /// textures have a storage to resolve against. @p wemProfile decides for the
    /// interchange formats, whose suffix says nothing.
    void FollowModelGame(const std::filesystem::path& path, ::whiteout::models::wem::ProfileId wemProfile);

    // ---- Storage opens ----
    /// Open the active game's storages as a background task, then read its
    /// catalog behind no bar.
    void OpenStoragesAsync();
    /// Whether opening a model through @p provider would wait: its storage is
    /// not settled, or its game's catalog is not in hand.
    bool WouldWait(const std::shared_ptr<io::IContentProvider>& provider);
    /// What a model needs before this thread can open it through @p provider
    /// without stalling, the storage and its game's catalog, as ONE task so
    /// that one bar covers both. @p then runs on this thread whatever came of
    /// it.
    void PrepareAsync(std::shared_ptr<io::IContentProvider> provider, std::function<void()> then);
    /// The same behind no bar, for a storage the user only looks at.
    void PrepareQuietly(std::shared_ptr<io::IContentProvider> provider, std::function<void()> then);
    /// Runs on the host thread when a game's catalog was read, behind models
    /// that may have been spawned without it.
    void SetOnCatalogRead(std::function<void(ProductId)> fn) {
        onCatalogRead_ = std::move(fn);
    }

private:
    enum class Behind : u8 {
        Bar,   ///< The user asked for what waits.
        NoBar, ///< Nobody did; the status line says what runs.
    };
    void Prepare(std::shared_ptr<io::IContentProvider> provider, bool catalogToo, Behind behind,
                 std::function<void()> then);

    void AdoptNearbyWowKeys(const std::filesystem::path& modelPath);

    renderer::RenderService& service_;
    io::LoadTaskRunner& tasks_;
    std::shared_ptr<io::IContentProvider> sharedProvider_;

    /// Seeded from the ini at startup.
    ProductId settingsProfile_ = ProductId::Wc3;
    /// Products whose ini settings were loaded into their slot this session.
    std::set<ProductId> appliedProfiles_;
    std::function<void(ProductId)> onProfileApplying_;
    std::function<void(ProductId)> onCatalogRead_;

    /// The catalogs asked for, by game and install: false while a task reads
    /// one, true when it was read, or tried. Not asked of the tables
    /// themselves: an install that cannot serve them leaves them empty forever,
    /// and that would read them again for every model opened.
    std::map<std::pair<ProductId, std::string>, bool> catalogs_;
};

} // namespace whiteout::flakes

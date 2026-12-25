#pragma once

// OwCatalog — which of Overwatch's files go together.
//
// A model file names no materials and no clips, and nothing in it says who
// does: entities name a model, its look and its clips, and a look says only
// which material keys it has. So answering "how is this model drawn" takes the
// whole install's entities and looks: some 55,000 small files, read once and
// kept in a file until the install is another build.

#include "io/ow/ow_heroes.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;
class ProgressMonitor;

class OwCatalog {
public:
    using Guid = models::ow::Guid;

    /// An entity that draws a model.
    struct Use {
        Guid model = 0;
        Guid entity = 0;
        Guid look = 0;         ///< 0 for none.
        Guid blendTreeSet = 0; ///< 0 for none.
        Guid animation = 0;    ///< A single clip, on entities without a set.
    };
    /// A look and the material keys it has.
    struct LookKeys {
        Guid look = 0;
        std::vector<u64> keys;
    };

    OwCatalog(std::vector<Use> uses, std::span<const LookKeys> looks,
              std::vector<OwHeroEntry> heroes = {});

    /// @brief Read @p provider's install, on the terms of OwReadFiles; null when
    ///        it has no Overwatch storage or @p progress was cancelled.
    /// @param kept Where it is kept between runs: taken from there when that is
    ///        of this install's build, written there otherwise. Empty for nowhere.
    static std::unique_ptr<OwCatalog> Read(IContentProvider& provider,
                                           ProgressMonitor* progress = nullptr,
                                           const std::filesystem::path& kept = {});

    /// @brief Write the catalog to @p file, as of @p stamp. False when it cannot.
    bool Save(const std::filesystem::path& file, std::string_view stamp) const;
    /// @brief The catalog Save wrote to @p file as of @p stamp; null for a file of
    ///        another stamp, of another version of this program, or damaged.
    static std::unique_ptr<OwCatalog> Load(const std::filesystem::path& file,
                                           std::string_view stamp);

    /// @brief The entities that draw @p model, by GUID. Empty for most models:
    ///        those are parts of maps.
    std::span<const Use> UsesOf(Guid model) const;

    /// @brief The look to draw @p model with when nothing says which: the first
    ///        of its entities', else one with exactly its @p keys, else the one
    ///        with most of them. The lowest GUID of equals; 0 when none has any.
    Guid LookFor(Guid model, std::span<const u64> keys) const;

    /// @brief The name of hero @p guid in the install's language, or null.
    const std::string* HeroName(Guid guid) const;
    /// @brief The hero whose body in a match is @p model, one a player picks before
    ///        the others; 0 for none.
    Guid HeroOf(Guid model) const;

    usize UseCount() const {
        return uses_.size();
    }
    usize LookCount() const {
        return looks_.size();
    }

private:
    OwCatalog() = default;

    struct KeyEntry {
        u64 key;
        u32 look; ///< Into looks_.
    };
    struct LookEntry {
        Guid guid;
        u32 keyCount;
    };

    std::vector<Use> uses_;        ///< By model, then entity.
    std::vector<LookEntry> looks_; ///< By GUID.
    std::vector<KeyEntry> keys_;   ///< By key, then look.
    std::vector<OwHeroEntry> heroes_; ///< By GUID.
};

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// Which install a provider reads, and as which game: what a cache of game data
// is kept by. Every document and panel has a provider of its own, and all of
// them on one install read the same files.
// ============================================================================

#include <string>

namespace whiteout::flakes::io {

class IContentProvider;

struct InstallRef {
    InstallRef() = default;
    explicit InstallRef(IContentProvider* from);

    IContentProvider* provider = nullptr;
    /// FileContentProvider::InstallKey; empty for a provider that cannot say,
    /// which is then only the same as itself.
    std::string key;

    bool Same(const InstallRef& other) const {
        return key == other.key && (!key.empty() || provider == other.provider);
    }
};

} // namespace whiteout::flakes::io

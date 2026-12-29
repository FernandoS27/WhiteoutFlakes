#pragma once

// ============================================================================
// Which install a provider reads, and as which game: what a cache of game data
// is kept by. Every document and panel has a provider of its own, and all of
// them on one install read the same files.
// ============================================================================

#include "whiteout/flakes/types.h"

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

/// Which build of its game @p provider reads: 0 for one no product code names, else
/// a hash of the code. For what is asked every time a file is wanted: InstallKey
/// takes a lock and builds a text.
u64 BuildStampOf(const IContentProvider* provider);

} // namespace whiteout::flakes::io

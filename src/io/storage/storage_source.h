#pragma once

// ============================================================================
// One place content can come from: a CASC install, an MPQ archive.
//
// A source owns exactly one opened storage and everything about how that
// storage spells a path. It is deliberately narrow — the fallback order across
// several sources belongs to GameStorage, and the disk search path belongs to
// the provider, because neither is a property of a storage.
// ============================================================================

#include "whiteout/flakes/enums.h" // Wc3ArtTier
#include "whiteout/flakes/types.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

// What a hit produced. `actualExt` is lowercase and includes the dot; it can
// differ from the extension that was asked for (a Reforged install answers a
// `.blp` request with a `.dds`), and consumers decode by it.
struct SourceRead {
    std::vector<u8> data;
    std::string actualExt;
    // The entry that answered, as the source spells it: a CASC one with the
    // mod chain that held it ("war3.w3mod:_hd.w3mod:units\...").
    std::string storedPath;
};

class IStorageSource {
public:
    virtual ~IStorageSource() = default;

    // `path` is as the caller wrote it; each source normalises to its own
    // spelling. `tier` is the Warcraft III art the read leads with, which only
    // a source with a mod chain has a use for. Returns false without touching
    // `out` on a miss.
    virtual bool Read(const std::string& path, Wc3ArtTier tier, SourceRead& out) const = 0;

    // The same in one language, by its locale ("deDE"). A miss is final: no
    // other language and no extension is tried.
    virtual bool ReadLocale(const std::string& path, std::string_view locale, SourceRead& out) const {
        (void)path;
        (void)locale;
        (void)out;
        return false;
    }

    // Only a source whose manifest is id-keyed overrides this. There is no
    // path to fall back to and no extension to probe, so a miss is a miss.
    virtual bool ReadById(u32 fileId, SourceRead& out) const {
        (void)fileId;
        (void)out;
        return false;
    }

    // The manifest's id for `path`, 0 when this source has no id for it (or no
    // ids at all). Same requirement as List: a WoW root only knows names once a
    // listfile has been loaded.
    virtual u32 FileIdForPath(const std::string& path) const {
        (void)path;
        return 0;
    }

    // The other direction. A manifest that can name an id answers; one that
    // cannot returns empty rather than spelling the id back as a path.
    virtual std::string PathForFileId(u32 fileId) const {
        (void)fileId;
        return {};
    }

    // Hands over every entry as it is stored, in no order; the view lasts for
    // the call. Sources that cannot enumerate — a WoW root with no listfile —
    // hand over nothing.
    virtual void ForEach(const std::function<void(std::string_view)>& each) const = 0;

    // Whether another Warcraft III tileset can answer `path` with another file:
    // some tileset's overlay holds it (see Wc3ModChain).
    virtual bool VariesByTileset(const std::string& path) const {
        (void)path;
        return false;
    }

    // The opened storage behind this source: one object for every source that
    // shares the open. Null when the source is not shared.
    virtual std::shared_ptr<const void> Identity() const {
        return {};
    }

    // Where this source was opened from, for status display and diagnostics.
    virtual const std::string& Root() const = 0;
};

} // namespace whiteout::flakes::io

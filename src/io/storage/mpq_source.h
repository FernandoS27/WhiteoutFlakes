#pragma once

// ============================================================================
// One opened MPQ archive.
//
// Simpler than CASC in every way: paths are stored as the archive author
// typed them, there is no mod chain and no id manifest. Load order across
// several archives is GameStorage's business, not this one's.
// ============================================================================

#include "storage_source.h"

#if WHITEOUT_HAS_MPQ

#include <whiteout/storages/mpq/storage.h>
#include <whiteout/utils/simple_thread_pool.h>

#include <memory>

namespace whiteout::flakes::io {

class MpqSource final : public IStorageSource {
public:
    // `file` is the archive's full path. Returns null when it will not open;
    // `error` says why.
    static std::unique_ptr<MpqSource> Open(std::string file, std::string& error);

    bool Read(const std::string& path, Wc3ArtTier tier, SourceRead& out) const override;
    void ForEach(const std::function<void(std::string_view)>& each) const override;
    const std::string& Root() const override {
        return file_;
    }

private:
    MpqSource(std::string file, std::shared_ptr<whiteout::utils::SimpleThreadPool> pool,
              whiteout::storages::mpq::Storage storage);

    std::string file_;
    // The storage points at the pool without owning it: declared first, so
    // it is destroyed last.
    std::shared_ptr<whiteout::utils::SimpleThreadPool> pool_;
    whiteout::storages::mpq::Storage storage_;
};

} // namespace whiteout::flakes::io

#endif // WHITEOUT_HAS_MPQ

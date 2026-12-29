#pragma once

// ============================================================================
// Tables read from installs that are not the current one, kept for when one is
// again. The storage browser draws a game and its test realms side by side, so
// the current install can be another with every thumbnail, and these are a
// second's reading each.
// ============================================================================

#include "io/install_ref.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

template <typename Tables>
class InstallShelf {
public:
    /// Keep @p tables of @p from. Nothing is kept of an install that has no key:
    /// it could not be told from the next one at the same address.
    void Put(const io::InstallRef& from, Tables&& tables) {
        if (from.key.empty())
            return;
        if (Tables* had = Find(from)) {
            *had = std::move(tables);
            return;
        }
        if (kept_.size() == kMost)
            kept_.erase(kept_.begin());
        kept_.push_back({from, std::move(tables)});
    }
    /// What is kept of @p from, no longer kept; new tables when nothing is.
    Tables Take(const io::InstallRef& from) {
        for (auto it = kept_.begin(); it != kept_.end(); ++it)
            if (it->from.Same(from)) {
                Tables out = std::move(it->tables);
                kept_.erase(it);
                return out;
            }
        return {};
    }
    Tables* Find(const io::InstallRef& from) {
        for (Kept& kept : kept_)
            if (kept.from.Same(from))
                return &kept.tables;
        return nullptr;
    }
    void Clear() {
        kept_.clear();
    }

private:
    static constexpr usize kMost = 3;

    struct Kept {
        io::InstallRef from;
        Tables tables;
    };
    std::vector<Kept> kept_; ///< The latest last.
};

} // namespace whiteout::flakes::renderer::profiles::wow

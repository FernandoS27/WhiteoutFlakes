#pragma once

#include <cornflakes/interface/core/types.hpp>
#include <cornflakes/interface/sim/particle_page.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace whiteout::cornflakes {

/// A layer's particles, by slot. The slots are counted, not stored: a slot's
/// number seeds its particle, so which slot a birth takes is part of the
/// picture, but only a page with a living particle takes memory.
class ParticlePool {
public:
    static constexpr std::size_t kMaxSlots = std::size_t{1} << 17U;

    /// @p cellsPerParticle: the layer's fields and lasting registers.
    explicit ParticlePool(std::size_t cellsPerParticle = 0U) : cellsPerParticle_(cellsPerParticle) {}

    std::size_t size() const noexcept {
        return slots_;
    }
    void setSize(std::size_t slots);

    std::size_t livingCount() const noexcept;

    /// The first slot from @p from on, then from 0, that holds no living
    /// particle; none when all do.
    std::optional<std::size_t> freeSlot(std::size_t from) const noexcept;

    /// A newborn in @p slot, with nothing of the slot's last one but its fields,
    /// which its init sets.
    ParticleRef birth(std::size_t slot);

    /// The living particle of a slot, or none.
    const ParticlePage* livingPage(std::size_t slot) const noexcept {
        const ParticlePage* page = slot < slots_ ? pages_[slot / kPageSlots].get() : nullptr;
        return page != nullptr && page->lives(slot % kPageSlots) ? page : nullptr;
    }

    /// In slot order. @p f takes the page and the lane in it.
    template <class F>
    void forEachLiving(F&& f) const {
        for (const auto& page : pages_) {
            if (page != nullptr) {
                const ParticlePage& p = *page;
                forEachLane(p.living(), [&](u32 lane) { f(p, lane); });
            }
        }
    }

    template <class F>
    void forEachPage(F&& f) {
        for (const auto& page : pages_) {
            if (page != nullptr) {
                f(*page);
            }
        }
    }

    /// Ends every particle; the slots stay counted.
    void clear() noexcept;

    /// Takes back the pages in which nothing lives any more. A few are kept for
    /// the next births.
    void sweep();

private:
    std::size_t cellsPerParticle_ = 0U;
    std::size_t slots_ = 0U;
    std::vector<std::unique_ptr<ParticlePage>> pages_; ///< Null where nothing lives.
    std::vector<std::unique_ptr<ParticlePage>> spare_;
};

}

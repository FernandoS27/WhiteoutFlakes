#include <cornflakes/interface/sim/particle_pool.hpp>

#include <algorithm>
#include <bit>
#include <utility>

namespace whiteout::cornflakes {

void ParticlePool::setSize(std::size_t slots) {
    slots_ = slots;
    pages_.resize((slots + kPageSlots - 1U) / kPageSlots);
    if (const std::size_t used = slots % kPageSlots; used != 0U && pages_.back() != nullptr) {
        pages_.back()->clear(~0U << used);
    }
}

std::size_t ParticlePool::livingCount() const noexcept {
    std::size_t n = 0U;
    for (const auto& page : pages_) {
        n += page != nullptr ? static_cast<std::size_t>(std::popcount(page->living())) : 0U;
    }
    return n;
}

std::optional<std::size_t> ParticlePool::freeSlot(std::size_t from) const noexcept {
    if (slots_ == 0U) {
        return std::nullopt;
    }
    from %= slots_;
    // The page @p from lies in comes twice: its slots from there on, and last those before.
    std::size_t first = from % kPageSlots;
    for (std::size_t k = 0, at = from / kPageSlots; k <= pages_.size(); ++k) {
        const u32 taken = pages_[at] != nullptr ? pages_[at]->living() : 0U;
        const u32 open = ~taken & (~0U << first);
        const std::size_t slot = at * kPageSlots + static_cast<std::size_t>(std::countr_zero(open));
        if (open != 0U && slot < slots_) {
            return slot;
        }
        first = 0U;
        at = at + 1U < pages_.size() ? at + 1U : 0U;
    }
    return std::nullopt;
}

ParticleRef ParticlePool::birth(std::size_t slot) {
    auto& page = pages_[slot / kPageSlots];
    if (page == nullptr) {
        if (spare_.empty()) {
            page = std::make_unique<ParticlePage>(cellsPerParticle_);
        } else {
            page = std::move(spare_.back());
            spare_.pop_back();
        }
    }
    const ParticleRef born{page.get(), static_cast<u32>(slot % kPageSlots)};
    born.state() = ParticleState{};
    page->setLifeRatio(born.lane, 0.0F);
    return born;
}

void ParticlePool::clear() noexcept {
    forEachPage([](ParticlePage& page) { page.clear(~0U); });
}

void ParticlePool::sweep() {
    const auto inUse = [](const std::unique_ptr<ParticlePage>& page) {
        return page != nullptr && (page->living() | page->waiting()) != 0U;
    };
    const auto used = static_cast<std::size_t>(std::count_if(pages_.begin(), pages_.end(), inUse));
    const std::size_t keep = 1U + used / 4U;
    for (auto& page : pages_) {
        if (page == nullptr || inUse(page)) {
            continue;
        }
        page->clear(~0U);
        if (spare_.size() < keep) {
            spare_.push_back(std::move(page));
        }
        page.reset();
    }
    spare_.resize(std::min(spare_.size(), keep));
}

}

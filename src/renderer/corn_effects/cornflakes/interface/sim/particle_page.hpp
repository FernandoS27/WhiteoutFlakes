#pragma once

#include <cornflakes/interface/core/fast_rand.hpp>
#include <cornflakes/interface/core/types.hpp>
#include <cornflakes/interface/sim/spawn_event.hpp>
#include <cornflakes/interface/vm/register_value.hpp>
#include <cornflakes/interface/vm/strided_cells.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <vector>

namespace whiteout::cornflakes {

/// What of a particle outlives a step, besides its fields: its clock, its
/// identity and what it was born with.
struct ParticleState {
    TFastRandU32 rng{};
    f32 lifeRatio = 0.0F;
    f32 step = 0.0F; ///< How long it runs in this step.
    /// Local fix (B2): the time a newborn lives in its spawn frame, from its
    /// birth to the frame's end; negative once it has had its first frame.
    f32 newbornStep = -1.0F;
    u64 selfId = 0U;
    SpawnEvent birth{};
};

/// The particles of kPageSlots neighbouring slots. A page exists only while one
/// of them lives or waits (`ParticlePool`).
class ParticlePage {
public:
    explicit ParticlePage(std::size_t cellsPerParticle) : cells_(cellsPerParticle * kPageSlots) {}

    ParticleState& state(std::size_t lane) noexcept {
        return states_[lane];
    }
    const ParticleState& state(std::size_t lane) const noexcept {
        return states_[lane];
    }

    /// Cell 0 of a particle; its next one is kPageSlots further.
    RegisterValue* cells(std::size_t lane) noexcept {
        return cells_.data() + lane;
    }
    const RegisterValue* cells(std::size_t lane) const noexcept {
        return cells_.data() + lane;
    }

    u32 living() const noexcept {
        return living_;
    }
    bool lives(std::size_t lane) const noexcept {
        return ((living_ >> lane) & 1U) != 0U;
    }

    /// Particles whose script set their clock below 0. They are not drawn, run
    /// no script and hold no slot, and live again once the clock is past 0.
    u32 waiting() const noexcept {
        return waiting_;
    }

    /// Particles `self.kill` ended that evolve once more (Local fix B1).
    u32 owing() const noexcept {
        return owing_;
    }
    void clearOwing() noexcept {
        owing_ = 0U;
    }

    /// The particle's clock: at 1 it is dead, below 0 it waits.
    void setLifeRatio(std::size_t lane, f32 ratio) noexcept {
        states_[lane].lifeRatio = ratio;
        const u32 bit = 1U << lane;
        const u32 bits = std::bit_cast<u32>(ratio);
        living_ = bits < 0x3F800000U ? (living_ | bit) : (living_ & ~bit);
        waiting_ = (bits >> 31U) != 0U ? (waiting_ | bit) : (waiting_ & ~bit);
    }

    /// @p owesEvolve: its layer evolves a killed particle once more. One that
    /// was dead already does not ask for another.
    void kill(std::size_t lane, bool owesEvolve) noexcept {
        if (owesEvolve && lives(lane)) {
            owing_ |= 1U << lane;
        }
        setLifeRatio(lane, 1.0F);
    }

    void clear(u32 lanes) noexcept {
        living_ &= ~lanes;
        waiting_ &= ~lanes;
        owing_ &= ~lanes;
    }

private:
    u32 living_ = 0U;
    u32 waiting_ = 0U;
    u32 owing_ = 0U;
    std::array<ParticleState, kPageSlots> states_{};
    std::vector<RegisterValue> cells_;
};

struct ParticleRef {
    ParticlePage* page = nullptr;
    u32 lane = 0U;

    ParticleState& state() const noexcept {
        return page->state(lane);
    }
    RegisterValue* cells() const noexcept {
        return page->cells(lane);
    }
    bool lives() const noexcept {
        return page->lives(lane);
    }
};

template <class F>
void forEachLane(u32 lanes, F&& f) {
    for (; lanes != 0U; lanes &= lanes - 1U) {
        f(static_cast<u32>(std::countr_zero(lanes)));
    }
}

}

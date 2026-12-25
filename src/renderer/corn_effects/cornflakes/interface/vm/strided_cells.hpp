#pragma once

#include <cornflakes/interface/vm/register_value.hpp>

#include <cstddef>
#include <type_traits>

namespace whiteout::cornflakes {

/// Particles are stored in pages of this many, side by side: a value of a
/// page's particles is this many cells in a row (`ParticlePage`).
inline constexpr std::size_t kPageSlots = 32U;

/// One particle's values in its page, by slot.
template <class Value>
struct StridedCells {
    Value* first = nullptr;
    std::size_t count = 0U;

    std::size_t size() const noexcept {
        return count;
    }
    bool empty() const noexcept {
        return count == 0U;
    }
    Value& operator[](std::size_t slot) const noexcept {
        return first[slot * kPageSlots];
    }
    void set(std::size_t slot, const RegisterValue& v) const noexcept
        requires(!std::is_const_v<Value>)
    {
        first[slot * kPageSlots] = v;
    }
};

using ExternalView = StridedCells<RegisterValue>;
using ConstExternalView = StridedCells<const RegisterValue>;

}

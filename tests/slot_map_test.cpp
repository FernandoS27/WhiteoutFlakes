// The gfx handle table every backend keeps its resources in: a stale handle
// must never resolve, not even after the slot's 16-bit generation runs out.

#include <catch2/catch_test_macros.hpp>

#include "gfx/common/slot_map.h"

using whiteout::flakes::u32;
using whiteout::flakes::u64;
using whiteout::flakes::gfx::HandleGen;
using whiteout::flakes::gfx::HandleIndex;
using whiteout::flakes::gfx::SlotMap;

TEST_CASE("A stale handle fails after its slot is reused", "[slot_map]") {
    SlotMap<int> map;
    const u64 a = map.Insert(1);
    REQUIRE(map.Get(a) != nullptr);
    map.Remove(a);
    CHECK(map.Get(a) == nullptr);

    const u64 b = map.Insert(2);
    REQUIRE(HandleIndex(b) == HandleIndex(a));
    CHECK(map.Get(a) == nullptr);
    REQUIRE(map.Get(b) != nullptr);
    CHECK(*map.Get(b) == 2);

    // Removing through the stale handle leaves the live entry alone.
    map.Remove(a);
    CHECK(map.Get(b) != nullptr);
}

TEST_CASE("A slot at the last generation is retired, never wrapped", "[slot_map]") {
    SlotMap<int> map;
    const u64 first = map.Insert(0);
    const u32 slot = HandleIndex(first);

    u64 h = first;
    while (HandleGen(h) != SlotMap<int>::kLastGeneration) {
        map.Remove(h);
        h = map.Insert(0);
        REQUIRE(HandleIndex(h) == slot);
    }
    map.Remove(h);

    // Every later insert takes a fresh slot, so no earlier handle of the
    // retired one can match again.
    for (int i = 0; i < 4; ++i) {
        const u64 next = map.Insert(int{i});
        CHECK(HandleIndex(next) != slot);
        CHECK(map.Get(first) == nullptr);
        CHECK(map.Get(h) == nullptr);
    }
}

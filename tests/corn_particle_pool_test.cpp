// The effect runtime's particle storage: slots are counted, pages exist where
// something lives, and the slot a birth takes is the one a plain search finds.

#include "renderer/corn_effects/depth_order.h"

#include <cornflakes/interface/sim/particle_pool.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <optional>
#include <random>
#include <vector>

using namespace whiteout::cornflakes;

namespace {

std::vector<std::size_t> LivingSlots(const ParticlePool& pool) {
    std::vector<std::size_t> out;
    for (std::size_t s = 0; s < pool.size(); ++s)
        if (pool.livingPage(s))
            out.push_back(s);
    return out;
}

} // namespace

TEST_CASE("corn pool: a birth takes the slot a plain search finds") {
    std::mt19937 rng(7);
    for (const std::size_t slots : {1u, 31u, 32u, 33u, 100u, 257u}) {
        ParticlePool pool(2);
        pool.setSize(slots);
        std::vector<bool> lives(slots, false);
        for (int step = 0; step < 4000; ++step) {
            const std::size_t at = rng() % slots;
            if (rng() % 3 == 0) {
                if (lives[at])
                    pool.forEachPage([&](ParticlePage& page) {
                        if (pool.livingPage(at) == &page)
                            page.kill(at % kPageSlots, false);
                    });
                lives[at] = false;
            } else {
                std::optional<std::size_t> expected;
                for (std::size_t k = 0; k < slots && !expected; ++k)
                    if (!lives[(at + k) % slots])
                        expected = (at + k) % slots;
                REQUIRE(pool.freeSlot(at) == expected);
                if (expected) {
                    pool.birth(*expected);
                    lives[*expected] = true;
                }
            }
            if (rng() % 50 == 0)
                pool.sweep();
        }
        std::vector<std::size_t> expected;
        for (std::size_t s = 0; s < slots; ++s)
            if (lives[s])
                expected.push_back(s);
        CHECK(LivingSlots(pool) == expected);
        CHECK(pool.livingCount() == expected.size());
    }
}

TEST_CASE("corn pool: a newborn has nothing of the slot's last particle") {
    ParticlePool pool(1);
    pool.setSize(32);
    const ParticleRef first = pool.birth(5);
    first.state().rng = TFastRandU32{99};
    first.state().selfId = 42;
    first.state().step = 0.25f;
    first.page->setLifeRatio(first.lane, 0.5f);
    first.page->kill(first.lane, true);
    CHECK(first.page->owing() == 1u << 5);
    CHECK_FALSE(pool.livingPage(5));

    const ParticleRef second = pool.birth(5);
    CHECK(second.lives());
    CHECK(second.state().selfId == 0);
    CHECK(second.state().step == 0.0f);
    CHECK(second.state().lifeRatio == 0.0f);
    CHECK(second.state().newbornStep < 0.0f);
}

TEST_CASE("corn pool: a page goes when nothing in it lives, and growth keeps the rest") {
    ParticlePool pool(4);
    pool.setSize(64 * kPageSlots);
    std::size_t pages = 0;
    const auto count = [&] {
        pages = 0;
        pool.forEachPage([&](ParticlePage&) { ++pages; });
        return pages;
    };
    CHECK(count() == 0);
    for (std::size_t p = 0; p < 64; ++p)
        pool.birth(p * kPageSlots + 3).cells()->lanes[0] = static_cast<f32>(p);
    CHECK(count() == 64);

    pool.setSize(200 * kPageSlots);
    CHECK(pool.livingCount() == 64);
    std::size_t p = 0;
    pool.forEachLiving([&](const ParticlePage& page, u32 lane) {
        CHECK(lane == 3);
        CHECK(page.cells(lane)->lanes[0] == static_cast<f32>(p++));
    });

    pool.forEachPage([](ParticlePage& page) {
        if (page.cells(3)->lanes[0] != 10.0f)
            page.kill(3, false);
    });
    pool.sweep();
    CHECK(count() == 1);
    CHECK(LivingSlots(pool) == std::vector<std::size_t>{10 * kPageSlots + 3});

    // One that waits keeps its page, and its slot is free to a birth.
    pool.forEachPage([](ParticlePage& page) { page.setLifeRatio(3, -0.5f); });
    pool.sweep();
    CHECK(count() == 1);
    CHECK(pool.livingCount() == 0);
    CHECK(pool.freeSlot(10 * kPageSlots + 3) == 10 * kPageSlots + 3);
    CHECK(pool.birth(10 * kPageSlots + 3).page->waiting() == 0u);

    // A smaller pool ends what lies past its end.
    pool.birth(1);
    pool.setSize(2);
    CHECK(LivingSlots(pool) == std::vector<std::size_t>{1});
    pool.clear();
    CHECK(pool.livingCount() == 0);
    CHECK(pool.size() == 2);
}

TEST_CASE("corn pool: a clock at 1 or past it is a dead particle, one below 0 a waiting one") {
    ParticlePage page(0);
    const auto at = [&](f32 ratio) {
        page.setLifeRatio(0, ratio);
        return page.lives(0) ? 'l' : page.waiting() != 0u ? 'w' : 'd';
    };
    CHECK(at(0.0f) == 'l');
    CHECK(at(0.999f) == 'l');
    CHECK(at(1.0f) == 'd');
    CHECK(at(1.5f) == 'd');
    CHECK(at(-0.1f) == 'w');
    CHECK(at(1.0f) == 'd');
    // Only one that lived evolves once more.
    page.kill(0, true);
    CHECK(page.owing() == 0);
}

TEST_CASE("corn quads: the farthest first, and at one depth in the order they came") {
    using whiteout::flakes::renderer::corn_effects::DepthOrder;
    std::mt19937 rng(11);
    DepthOrder order;
    for (const u32 count : {0u, 1u, 2u, 300u, 511u, 512u, 20000u}) {
        std::vector<f32> depths(count);
        for (f32& d : depths) {
            // Many share a depth, zeros of both signs among them.
            const int kind = static_cast<int>(rng() % 8);
            d = kind == 0   ? 0.0F
                : kind == 1 ? -0.0F
                : kind == 2 ? static_cast<f32>(static_cast<int>(rng() % 21) - 10)
                : kind == 3 ? std::numeric_limits<f32>::infinity()
                            : std::uniform_real_distribution<f32>(-5000.0F, 20000.0F)(rng);
        }
        std::vector<u32> expected(count);
        order.Clear();
        for (u32 i = 0; i < count; ++i) {
            expected[i] = i;
            order.Add(depths[i], i % 7, i);
        }
        std::stable_sort(expected.begin(), expected.end(), [&](u32 a, u32 b) { return depths[a] > depths[b]; });
        std::vector<u32> found;
        for (const DepthOrder::Item& item : order.Sorted()) {
            CHECK(item.packet == item.particle % 7);
            found.push_back(item.particle);
        }
        CHECK(found == expected);
    }
}

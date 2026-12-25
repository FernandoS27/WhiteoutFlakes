// An answer kept with what it was made from (tools/editor/edit/derived_value.h):
// a command's is always the one for the key it asks for, a view's is the last one
// there is while the next is worked out, and neither is ever another key's by
// mistake.

#include "edit/derived_value.h"

#include <whiteout/utils/simple_thread_pool.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace edit = whiteout::flakes::edit;
using whiteout::utils::SimpleThreadPool;

namespace {

using Value = edit::DerivedValue<int, int>;

/// Asks until @p value has the answer for @p key.
template <class Ask>
bool Lands(Ask ask) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < until) {
        if (ask())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

} // namespace

TEST_CASE("a command's answer is made once for a key", "[derived_value]") {
    Value value;
    int made = 0;
    const auto ask = [&](int key) { return value.Now(key, [&] { return ++made, key * 10; }); };
    CHECK(ask(1) == 10);
    CHECK(ask(1) == 10);
    CHECK(made == 1);
    CHECK(ask(2) == 20);
    CHECK(ask(1) == 10); // one is held, not a history
    CHECK(made == 3);
    value.Forget();
    CHECK(ask(1) == 10);
    CHECK(made == 4);
}

TEST_CASE("without a pool a view's answer is made on the spot", "[derived_value]") {
    Value value;
    const auto shown = value.Latest(3, nullptr, [] { return 3; }, [](int input) { return input * 10; });
    REQUIRE(shown);
    CHECK(*shown.value == 30);
    CHECK(shown.fresh);
    CHECK_FALSE(shown.working);
    CHECK_FALSE(shown.late);
}

TEST_CASE("a view keeps the last answer while the next is made", "[derived_value]") {
    SimpleThreadPool pool(2);
    Value value;
    std::atomic<bool> go{true};
    int taken = 0;
    const auto ask = [&](int key) {
        return value.Latest(
            key, &pool, [&, key] { return ++taken, key; },
            [&go](int input) {
                while (!go)
                    std::this_thread::yield();
                return input * 10;
            });
    };
    go = false;
    CHECK_FALSE(ask(1)); // never one yet
    CHECK(ask(1).working);
    CHECK(taken == 1);
    go = true;
    REQUIRE(Lands([&] { return ask(1).fresh; }));
    CHECK(*ask(1).value == 10);
    CHECK(taken == 1);

    go = false;
    auto shown = ask(2);
    REQUIRE(shown);
    CHECK(*shown.value == 10);
    CHECK(*shown.key == 1);
    CHECK_FALSE(shown.fresh);
    CHECK_FALSE(shown.late); // quick ones never show as outdated
    // The key moves on while the run is out: one run at a time.
    CHECK_FALSE(ask(3).fresh);
    CHECK(taken == 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(260));
    CHECK(ask(3).late);
    go = true;
    REQUIRE(Lands([&] { return ask(3).fresh; }));
    CHECK(*ask(3).value == 30);
    CHECK_FALSE(ask(3).late);
    CHECK(taken == 3);
}

TEST_CASE("a command waits for the run that is out for its key, and overrules another's", "[derived_value]") {
    SimpleThreadPool pool(1);
    Value value;
    std::atomic<int> made{0};
    const auto make = [&made](int input) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        return ++made, input * 10;
    };
    value.Latest(1, &pool, [] { return 1; }, make);
    CHECK(value.Now(1, [] { return -1; }) == 10); // the run's, not made twice
    CHECK(made == 1);

    value.Latest(2, &pool, [] { return 2; }, make);
    CHECK(value.Now(3, [] { return 33; }) == 33);
    // Key 2's run lands on nothing.
    pool.waitIdle();
    CHECK(value.Last(3).fresh);
    CHECK(*value.Last(3).value == 33);
}

TEST_CASE("forgetting drops the answer and what a run would bring", "[derived_value]") {
    SimpleThreadPool pool(1);
    Value value;
    std::atomic<bool> go{false};
    const auto wait = [&go](int input) {
        while (!go)
            std::this_thread::yield();
        return input * 10;
    };
    value.Latest(1, &pool, [] { return 1; }, wait);
    value.Forget();
    go = true;
    pool.waitIdle();
    CHECK_FALSE(value.Last(1));
    // And the same key is made anew.
    REQUIRE(Lands([&] { return value.Latest(1, &pool, [] { return 5; }, wait).fresh; }));
    CHECK(*value.Last(1).value == 50);
}

TEST_CASE("a value goes without waiting for its run", "[derived_value]") {
    SimpleThreadPool pool(1);
    std::atomic<bool> go{false};
    std::atomic<bool> started{false};
    std::atomic<int> ran{0};
    {
        Value first, second;
        first.Latest(1, &pool, [] { return 1; }, [&](int input) {
            started = true;
            while (!go)
                std::this_thread::yield();
            return ++ran, input;
        });
        // Behind the first on the one worker, so not started: it never is.
        second.Latest(1, &pool, [] { return 1; }, [&](int input) { return ran += 100, input; });
        while (!started)
            std::this_thread::yield();
    }
    go = true;
    pool.waitIdle();
    CHECK(ran == 1);
}

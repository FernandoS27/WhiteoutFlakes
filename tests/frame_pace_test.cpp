// ============================================================================
// When the viewer draws its next frame (tools/editor/app/frame_pace.h): each row
// of the table in specs/LOW_CORE_PERFORMANCE_PLAN.md §2.1, and the pacer over
// frames of a made-up cost, on a made-up clock.
// ============================================================================

#include "app/frame_pace.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using Catch::Approx;

namespace {

constexpr u32 kCores = 4;
constexpr f64 kThirty = 1.0 / 30.0;
constexpr f64 kTwelve = 1.0 / 12.0;

/// A model playing in front, untouched for a while.
FrameSituation Watching(bool software) {
    FrameSituation s;
    s.software = software;
    s.playing = true;
    s.sinceInput = 10.0;
    return s;
}

f64 Rate(const FrameSituation& s, FrameRate rate = FrameRate::Automatic, f64 cost = 0.0) {
    return FrameInterval(s, rate, cost, kCores);
}

/// Frames that take @p busy seconds and @p cost of processor time each, over
/// @p seconds: the start of every one.
std::vector<f64> Run(FramePacer& pacer, const FrameSituation& s, f64 busy, f64 cost, f64 seconds, f64 oversleep = 0.0) {
    static f64 now = 100.0;
    static f64 cpu = 0.0;
    std::vector<f64> starts;
    for (const f64 until = now + seconds; now < until;) {
        if (const f64 left = pacer.Left(now, s); left > 0.0)
            now += left + oversleep;
        pacer.Begin(now, cpu, s);
        starts.push_back(now);
        now += busy;
        cpu += cost;
    }
    return starts;
}

f64 PerSecond(const std::vector<f64>& starts) {
    return static_cast<f64>(starts.size() - 1) / (starts.back() - starts.front());
}

} // namespace

TEST_CASE("work brings the screen's rate at once", "[pace]") {
    for (const bool playing : {false, true})
        for (const bool focused : {false, true}) {
            FrameSituation s = Watching(false);
            s.playing = playing;
            s.focused = focused;
            s.sinceInput = 0.0;
            CHECK(Rate(s) == 0.0);
            // In software 60 at most, so that a stream of mouse moves is no more.
            s.software = true;
            CHECK(Rate(s) == Approx(0.016));
            CHECK(Rate(s, FrameRate::Automatic, 5.0) == Approx(0.016));
        }
}

TEST_CASE("a model playing in front of the user", "[pace]") {
    CHECK(Rate(Watching(false)) == 0.0);
    // Software: 30, less where that is over half the processor, 12 at least.
    CHECK(Rate(Watching(true)) == Approx(kThirty));
    CHECK(Rate(Watching(true), FrameRate::Automatic, 0.040) == Approx(kThirty));
    CHECK(Rate(Watching(true), FrameRate::Automatic, 0.107) == Approx(0.0535));
    CHECK(Rate(Watching(true), FrameRate::Automatic, 1.0) == Approx(kTwelve));
    CHECK(FrameInterval(Watching(true), FrameRate::Automatic, 0.107, 8) == Approx(kThirty));
}

TEST_CASE("behind another program, paused or empty", "[pace]") {
    for (const bool software : {false, true}) {
        const f64 idle = software ? kTwelve : kThirty;
        FrameSituation behind = Watching(software);
        behind.focused = false;
        CHECK(Rate(behind) == Approx(idle));
        FrameSituation still = Watching(software);
        still.playing = false;
        CHECK(Rate(still) == Approx(idle));
        // A second after the last input, so that a panel has eased into place.
        still.sinceInput = 0.9;
        CHECK(Rate(still) < idle);
        still.sinceInput = 1.1;
        CHECK(Rate(still) == Approx(idle));
    }
}

TEST_CASE("nothing to be seen", "[pace]") {
    for (const FrameRate rate : kFrameRates)
        for (const bool software : {false, true}) {
            FrameSituation s = Watching(software);
            s.shown = false;
            CHECK(Rate(s, rate) == Approx(0.05));
        }
}

TEST_CASE("work under way is never kept waiting", "[pace]") {
    for (const FrameRate rate : kFrameRates)
        for (const bool software : {false, true})
            for (const bool playing : {false, true}) {
                FrameSituation s = Watching(software);
                s.playing = playing;
                s.busy = true;
                CHECK(Rate(s, rate, 1.0) == 0.0);
                // No frame is presented, so nothing else would hold the loop.
                s.shown = false;
                CHECK(Rate(s, rate, 1.0) == Approx(0.001));
            }
}

TEST_CASE("physics and cloth never run in slow motion", "[pace]") {
    for (const bool software : {false, true})
        for (const bool focused : {false, true})
            for (const FrameRate rate : kFrameRates) {
                FrameSituation s = Watching(software);
                s.focused = focused;
                s.simulating = true;
                CHECK(Rate(s, rate, 1.0) < kThirty);
            }
}

TEST_CASE("the setting", "[pace]") {
    FrameSituation behind = Watching(false);
    behind.focused = false;
    CHECK(Rate(behind, FrameRate::Screen) == 0.0);
    CHECK(Rate(Watching(true), FrameRate::Screen, 1.0) == 0.0);
    FrameSituation working = Watching(false);
    working.sinceInput = 0.0;
    CHECK(Rate(working, FrameRate::Most60) == Approx(0.016));
    CHECK(Rate(working, FrameRate::Most30) == Approx(kThirty));
    CHECK(Rate(behind, FrameRate::Most60) == Approx(kThirty));
    CHECK(Rate(Watching(true), FrameRate::Most30, 1.0) == Approx(kTwelve));

    for (const FrameRate rate : kFrameRates)
        CHECK(FrameRateFromKey(FrameRateKey(rate)) == rate);
    CHECK_FALSE(FrameRateFromKey("").has_value());
    CHECK_FALSE(FrameRateFromKey("144").has_value());
}

TEST_CASE("frames come at the rate asked for, a late wake or not", "[pace]") {
    FramePacer pacer(kCores);
    CHECK(PerSecond(Run(pacer, Watching(true), 0.010, 0.020, 10.0)) == Approx(30.0).margin(0.1));
    CHECK(PerSecond(Run(pacer, Watching(true), 0.010, 0.020, 10.0, 0.001)) == Approx(30.0).margin(0.1));
    // Slower than the rate: each as soon as the last is done, and none hurried
    // after to catch up.
    CHECK(PerSecond(Run(pacer, Watching(true), 0.050, 0.050, 10.0)) == Approx(20.0).margin(0.1));
    const std::vector<f64> after = Run(pacer, Watching(true), 0.010, 0.020, 2.0);
    for (usize i = 2; i < after.size(); ++i)
        CHECK(after[i] - after[i - 1] > 0.030);
}

TEST_CASE("a software frame's cost settles the rate and does not swing it", "[pace]") {
    // The laptop of the report: 30 frames a second at 80% of four cores.
    FramePacer pacer(kCores);
    const FrameSituation s = Watching(true);
    Run(pacer, s, 0.030, 0.107, 5.0);
    CHECK(pacer.FrameCost() == Approx(0.107).epsilon(0.02));
    const std::vector<f64> starts = Run(pacer, s, 0.030, 0.107, 10.0);
    CHECK(PerSecond(starts) == Approx(18.7).margin(0.2));
    for (usize i = 1; i < starts.size(); ++i)
        CHECK(starts[i] - starts[i - 1] == Approx(0.0535).margin(0.002));
}

TEST_CASE("the dear seconds after a load do not hold the rate down", "[pace]") {
    FramePacer pacer(kCores);
    const FrameSituation s = Watching(true);
    Run(pacer, s, 0.020, 0.160, 2.5);
    REQUIRE(pacer.FrameCost() == Approx(0.160).epsilon(0.02));
    Run(pacer, s, 0.010, 0.040, 2.5);
    CHECK(pacer.FrameCost() == Approx(0.040).epsilon(0.02));
}

TEST_CASE("a load is not what a frame costs", "[pace]") {
    FramePacer pacer(kCores);
    const FrameSituation s = Watching(true);
    Run(pacer, s, 0.010, 0.040, 5.0);
    const f64 before = pacer.FrameCost();
    REQUIRE(before == Approx(0.040).epsilon(0.02));
    // One long frame, then a task's.
    Run(pacer, s, 3.0, 10.0, 1.0);
    FrameSituation loading = s;
    loading.busy = true;
    Run(pacer, loading, 0.020, 0.080, 5.0);
    CHECK(pacer.FrameCost() == Approx(before).epsilon(0.02));
}

TEST_CASE("this process's own time is read", "[pace]") {
    CHECK(ProcessCores() >= 1);
    const f64 before = ProcessCpuSeconds();
    volatile f64 sum = 0.0;
    while (ProcessCpuSeconds() - before < 0.05)
        for (i32 i = 0; i < 100'000; ++i)
            sum = sum + 1.0;
    CHECK(ProcessCpuSeconds() > before);
}

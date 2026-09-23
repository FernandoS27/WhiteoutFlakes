// Lifetime curves and cell-animation tracks. These are what decide a
// particle's colour/alpha/size over its life, so an endpoint or hint
// regression here is visible on every emitter in the game.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/particle/base/particle_curve.h"
#include "renderer/particle/particle_adapters.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>

#include <cmath>
#include <vector>

using namespace whiteout::flakes::renderer::particle;
using whiteout::flakes::f32;
using whiteout::flakes::i32;
using whiteout::flakes::u32;
using Catch::Approx;

namespace {

// Rises to a peak at the midpoint then falls — non-monotonic on purpose so
// interpolation modes are distinguishable.
ParticleCurve<f32> MakeRamp(Interp mode) {
    ParticleCurve<f32> c;
    c.SetInterp(mode);
    c.AddKey(0.0f, 0.0f);
    c.AddKey(0.5f, 10.0f);
    c.AddKey(1.0f, 4.0f);
    return c;
}

constexpr Interp kAllModes[] = {Interp::Step, Interp::Linear, Interp::Hermite, Interp::Bezier,
                                Interp::CatmullRom};

} // namespace

TEST_CASE("An unbiased curve reproduces its first and last key exactly") {
    // Anything else pops the particle's colour at birth or death.
    for (Interp mode : kAllModes) {
        const auto c = MakeRamp(mode);
        REQUIRE(c.Evaluate(0.0f) == Approx(0.0f).margin(1e-6));
        REQUIRE(c.Evaluate(1.0f) == Approx(4.0f).margin(1e-6));
    }
}

TEST_CASE("Evaluation clamps outside the key range") {
    for (Interp mode : kAllModes) {
        const auto c = MakeRamp(mode);
        REQUIRE(c.Evaluate(-5.0f) == Approx(0.0f).margin(1e-6));
        REQUIRE(c.Evaluate(37.0f) == Approx(4.0f).margin(1e-6));
    }
}

TEST_CASE("Evaluation is independent of the cursor hint") {
    // The hint is a search optimisation only. A mismatched forward/backward
    // comparison in FindSegment used to make it observable exactly on the key
    // times, so sweep across them.
    for (Interp mode : kAllModes) {
        const auto c = MakeRamp(mode);
        for (i32 i = 0; i <= 200; ++i) {
            const f32 t = static_cast<f32>(i) / 200.0f;
            const f32 ref = c.Evaluate(t, 0);
            for (u32 hint = 0; hint < 5; ++hint)
                REQUIRE(c.Evaluate(t, hint) == ref);
        }
    }
}

TEST_CASE("A sample exactly on a key resolves to the earlier segment") {
    // Matters most for cell animation, where the two sides of a boundary
    // select very different sprite cells.
    const std::vector<CurveKey<f32>> keys{
        {0.0f, 0.0f, 0.0f, 0.0f}, {0.5f, 1.0f, 0.0f, 0.0f}, {1.0f, 2.0f, 0.0f, 0.0f}};
    for (u32 hint = 0; hint < 4; ++hint)
        REQUIRE(FindSegment(keys, 0.5f, hint) == 0u);

    // Observable through Step, which returns the segment's left key.
    REQUIRE(MakeRamp(Interp::Step).Evaluate(0.5f) == Approx(0.0f).margin(1e-6));
}

TEST_CASE("Linear interpolation hits the arithmetic midpoint") {
    auto c = MakeRamp(Interp::Linear);
    REQUIRE(c.Evaluate(0.25f) == Approx(5.0f).margin(1e-5));
    REQUIRE(c.Evaluate(0.75f) == Approx(7.0f).margin(1e-5));
}

TEST_CASE("Step interpolation holds the left key across the segment") {
    auto c = MakeRamp(Interp::Step);
    REQUIRE(c.Evaluate(0.25f) == Approx(0.0f).margin(1e-6));
    REQUIRE(c.Evaluate(0.49f) == Approx(0.0f).margin(1e-6));
    REQUIRE(c.Evaluate(0.75f) == Approx(10.0f).margin(1e-6));
}

TEST_CASE("A rising linear ramp is monotonic") {
    ParticleCurve<f32> c;
    c.SetInterp(Interp::Linear);
    c.AddKey(0.0f, 0.0f);
    c.AddKey(1.0f, 1.0f);

    f32 prev = -1.0f;
    for (i32 i = 0; i <= 100; ++i) {
        const f32 v = c.Evaluate(static_cast<f32>(i) / 100.0f);
        REQUIRE(v >= prev - 1e-6f);
        prev = v;
    }
}

TEST_CASE("Degenerate curves are well-defined") {
    SECTION("no keys evaluates to a zeroed value") {
        const ParticleCurve<f32> empty;
        REQUIRE(empty.Empty());
        REQUIRE(empty.SegmentCount() == 0u);
        REQUIRE(empty.Evaluate(0.5f) == Approx(0.0f).margin(1e-6));
    }
    SECTION("one key is a constant, whatever its time") {
        ParticleCurve<f32> one;
        one.AddKey(0.3f, 7.0f);
        REQUIRE(one.SegmentCount() == 0u);
        REQUIRE(one.Evaluate(0.0f) == Approx(7.0f).margin(1e-6));
        REQUIRE(one.Evaluate(0.3f) == Approx(7.0f).margin(1e-6));
        REQUIRE(one.Evaluate(1.0f) == Approx(7.0f).margin(1e-6));
    }
    SECTION("a zero-width segment does not divide by zero") {
        ParticleCurve<f32> flat;
        flat.AddKey(0.5f, 1.0f);
        flat.AddKey(0.5f, 2.0f);
        const f32 v = flat.Evaluate(0.5f);
        REQUIRE(std::isfinite(v));
    }
}

TEST_CASE("Vector curves interpolate component-wise") {
    ParticleCurve<whiteout::flakes::Vector3f> c;
    c.SetInterp(Interp::Linear);
    c.AddKey(0.0f, {1.0f, 0.0f, 0.0f});
    c.AddKey(1.0f, {0.0f, 1.0f, 2.0f});

    const auto mid = c.Evaluate(0.5f);
    REQUIRE(mid.x == Approx(0.5f).margin(1e-5));
    REQUIRE(mid.y == Approx(0.5f).margin(1e-5));
    REQUIRE(mid.z == Approx(1.0f).margin(1e-5));
}

TEST_CASE("ApplyBias reproduces WC3's segment inset") {
    // WC3 samples each segment over [bias, 1-bias] rather than [0, 1].
    REQUIRE(ApplyBias(0.0f, 0.005f) == Approx(0.005f).margin(1e-6));
    REQUIRE(ApplyBias(1.0f, 0.005f) == Approx(0.995f).margin(1e-6));
    REQUIRE(ApplyBias(0.5f, 0.005f) == Approx(0.5f).margin(1e-6));

    SECTION("zero bias is the identity") {
        REQUIRE(ApplyBias(0.25f, 0.0f) == Approx(0.25f).margin(1e-6));
    }
    SECTION("out-of-range input is clamped first") {
        REQUIRE(ApplyBias(-1.0f, 0.0f) == Approx(0.0f).margin(1e-6));
        REQUIRE(ApplyBias(2.0f, 0.0f) == Approx(1.0f).margin(1e-6));
    }
}

TEST_CASE("A cell track stays inside its declared cell range") {
    CellAnimTrack track;
    track.AddSegment(0.5f, 0, 3, 1);
    track.AddSegment(1.0f, 4, 7, 1);

    for (i32 i = 0; i <= 100; ++i) {
        const f32 t = static_cast<f32>(i) / 100.0f;
        const i32 cell = track.Evaluate(t);
        REQUIRE(cell >= 0);
        REQUIRE(cell <= 7);
    }

    REQUIRE(track.Evaluate(0.0f) == 0);
    REQUIRE(track.Evaluate(1.0f) == 7); // clamped, not stepped past `end`
}

TEST_CASE("A cell track sweeps its segment in order") {
    CellAnimTrack track;
    track.AddSegment(1.0f, 0, 3, 1);

    REQUIRE(track.Evaluate(0.0f) == 0);
    REQUIRE(track.Evaluate(0.3f) == 1);
    REQUIRE(track.Evaluate(0.6f) == 2);
    REQUIRE(track.Evaluate(0.9f) == 3);
}

TEST_CASE("A descending cell track counts down") {
    CellAnimTrack track;
    track.AddSegment(1.0f, 3, 0, 1);

    REQUIRE(track.Evaluate(0.0f) == 3);
    REQUIRE(track.Evaluate(0.99f) == 0);
    for (i32 i = 0; i <= 100; ++i) {
        const i32 cell = track.Evaluate(static_cast<f32>(i) / 100.0f);
        REQUIRE(cell >= 0);
        REQUIRE(cell <= 3);
    }
}

TEST_CASE("Cell track evaluation is independent of the cursor hint") {
    CellAnimTrack track;
    track.AddSegment(0.25f, 0, 3, 1);
    track.AddSegment(0.75f, 4, 7, 2);
    track.AddSegment(1.0f, 8, 9, 1);

    for (i32 i = 0; i <= 200; ++i) {
        const f32 t = static_cast<f32>(i) / 200.0f;
        const i32 ref = track.Evaluate(t, 0);
        for (u32 hint = 0; hint < 5; ++hint)
            REQUIRE(track.Evaluate(t, hint) == ref);
    }
}

TEST_CASE("An empty cell track evaluates to cell zero") {
    const CellAnimTrack track;
    REQUIRE(track.Empty());
    REQUIRE(track.Evaluate(0.5f) == 0);
}

TEST_CASE("A WoW cell track interpolates and rounds as the client does") {
    // Retail `InterpolateTrackU16`: linear between the keys `FindTrackKeys`
    // picks, then cvtss2si -- nearest, ties to even. Held, Dimensius'
    // 0 4 12 30 63 showed five cells of an 8x8 sheet; truncated, every cell
    // came half a step late.
    const std::vector<f32> times = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    const std::vector<u32> cells = {0, 4, 12, 30, 63};
    CellAnimTrack track;
    for (std::size_t i = 0; i < times.size(); ++i)
        track.AddKey(times[i], static_cast<i32>(cells[i]));
    REQUIRE_FALSE(track.Empty());
    CHECK(track.Evaluate(0.1f) == 2);    // 1.6
    CHECK(track.Evaluate(0.375f) == 8);  // between 4 and 12
    CHECK(track.Evaluate(0.875f) == 46); // 46.5, ties to even
    CHECK(track.Evaluate(1.0f) == 63);

    // The crossing's copy (`cross::M2CellAt`) reads every shape the same:
    // two keys take t as is, three split at the middle key, more search.
    const std::vector<std::vector<f32>> shapes = {{0.0f}, {0.0f, 0.6f}, {0.0f, 0.3f, 1.0f}, times};
    const std::vector<std::vector<u32>> values = {{5}, {0, 7}, {2, 9, 1}, cells};
    for (std::size_t s = 0; s < shapes.size(); ++s) {
        CellAnimTrack keyed;
        for (std::size_t i = 0; i < shapes[s].size(); ++i)
            keyed.AddKey(shapes[s][i], static_cast<i32>(values[s][i]));
        for (u32 k = 0; k <= 200; ++k) {
            const f32 t = static_cast<f32>(k) / 200.0f;
            INFO("shape " << s << " t " << t);
            CHECK(keyed.Evaluate(t) ==
                  ::whiteout::models::cross::M2CellAt(shapes[s], values[s], t));
        }
    }
}

// ---------------------------------------------------------------------------
// The client's simple cell path (M2_CORN_EMITTER_PLAN P0.5). An emitter that
// `DetermineIfSimple` (0x141967180) accepts reads its cells through
// `InterpolateAllTracks_Simple`: 16.16, truncated, the second segment starting
// at c0 + slope 1. `cross::M2IsSimple` / `M2CellReader` is the crossing's copy,
// the renderer's is `DescFromM2Config`'s; the two are checked against each
// other on every fixture.
// ---------------------------------------------------------------------------

namespace {

namespace cross = ::whiteout::models::cross;
namespace wem = ::whiteout::models::wem;

// A simple emitter by default: one key on colour, alpha and scale, the head
// cells the caller gives.
struct CellFixture {
    std::vector<f32> colorTimes = {0.0f};
    std::vector<f32> alphaTimes = {0.0f};
    std::vector<f32> scaleTimes = {0.0f};
    std::vector<whiteout::flakes::Vector2f> scales = {{1.0f, 1.0f}};
    std::vector<f32> headTimes;
    std::vector<u32> headCells;
    std::vector<f32> tailTimes;
    std::vector<u32> tailCells;
    f32 lifespanVariation = 0.0f;
    whiteout::flakes::Vector2f scaleVariation{0.0f, 0.0f};
    bool chooseRandomTexture = false;

    wem::M2ParticleEmitterPayload Payload() const {
        wem::M2ParticleEmitterPayload p;
        p.colorTimes = colorTimes;
        p.colors.assign(colorTimes.size(), {1.0f, 1.0f, 1.0f});
        p.alphaTimes = alphaTimes;
        p.alphas.assign(alphaTimes.size(), 1.0f);
        p.scaleTimes = scaleTimes;
        p.scales = scales;
        p.headCellTimes = headTimes;
        p.headCells = headCells;
        p.tailCellTimes = tailTimes;
        p.tailCells = tailCells;
        p.lifespanVariation = lifespanVariation;
        p.scaleVariation = scaleVariation;
        if (chooseRandomTexture)
            p.flags |= static_cast<u32>(whiteout::m2::ParticleFlag::ChooseRandomTexture);
        return p;
    }

    whiteout::flakes::renderer::M2ParticleEmitterConfig Config() const {
        whiteout::flakes::renderer::M2ParticleEmitterConfig c;
        c.rows = 8;
        c.cols = 8;
        c.colorTimes = colorTimes;
        c.colorValues.assign(colorTimes.size(), {1.0f, 1.0f, 1.0f});
        c.alphaTimes = alphaTimes;
        c.alphaValues.assign(alphaTimes.size(), 1.0f);
        c.scaleTimes = scaleTimes;
        c.scaleValues = scales;
        c.headCellTimes = headTimes;
        for (const u32 v : headCells)
            c.headCellValues.push_back(static_cast<f32>(v));
        c.tailCellTimes = tailTimes;
        for (const u32 v : tailCells)
            c.tailCellValues.push_back(static_cast<f32>(v));
        c.lifespanVariation = lifespanVariation;
        c.scaleVariation = scaleVariation;
        c.chooseRandomTexture = chooseRandomTexture;
        return c;
    }
};

// Both copies read the fixture the same at every t.
void CheckCopiesAgree(const CellFixture& f, u32 steps) {
    const wem::M2ParticleEmitterPayload payload = f.Payload();
    const cross::M2CellReader head = cross::M2CellReader::Head(payload);
    const cross::M2CellReader tail = cross::M2CellReader::Tail(payload);
    const auto desc = DescFromM2Config(f.Config(), false);
    REQUIRE(desc);
    for (u32 k = 0; k <= steps; ++k) {
        const f32 t = static_cast<f32>(k) / static_cast<f32>(steps);
        INFO("t " << t);
        REQUIRE(desc->curves.headCells.Evaluate(t) == head.at(t));
        REQUIRE(desc->curves.tailCells.Evaluate(t) == tail.at(t));
    }
}

CellFixture StepFixture() {
    // `0 7 | 8 16`, the step at the middle: 1,212 corpus emitters.
    CellFixture f;
    f.headTimes = {0.0f, 0.5f, 0.5f, 1.0f};
    f.headCells = {0, 7, 8, 16};
    return f;
}

} // namespace

TEST_CASE("the simple-path predicate is the client's, one condition at a time") {
    const CellFixture base = StepFixture();
    REQUIRE(cross::M2IsSimple(base.Payload()));

    CellFixture f = base;
    f.colorTimes = {0.0f, 0.25f, 0.5f, 1.0f}; // four colour keys
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.colorTimes.clear(); // none
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.alphaTimes = {0.0f, 0.2f, 0.4f, 1.0f};
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.scaleTimes = {0.0f, 0.2f, 0.4f, 1.0f};
    f.scales.assign(4, {1.0f, 1.0f});
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.headTimes = {0.0f, 0.4f, 0.5f, 1.0f}; // four cell keys, middle two apart
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.headTimes = {0.0f, 0.2f, 0.5f, 0.7f, 1.0f};
    f.headCells = {0, 1, 2, 3, 4};
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.tailTimes = {0.0f, 0.4f, 0.5f, 1.0f};
    f.tailCells = {0, 1, 2, 3};
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.lifespanVariation = 0.1f;
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.headTimes.clear();
    f.headCells.clear();
    REQUIRE(cross::M2IsSimple(f.Payload()));
    f.chooseRandomTexture = true; // an empty head track and a random cell
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.chooseRandomTexture = true; // a keyed head track: the flag is not read
    CHECK(cross::M2IsSimple(f.Payload()));
    f = base;
    f.scaleVariation = {0.0f, 0.2f};
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.scales = {{1.0f, 1.5f}}; // not square
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f = base;
    f.colorTimes = {0.0f, 0.3f, 1.0f}; // a three-key track split elsewhere than the cells
    CHECK_FALSE(cross::M2IsSimple(f.Payload()));
    f.colorTimes = {0.0f, 0.5f, 1.0f}; // ... and at the same time
    CHECK(cross::M2IsSimple(f.Payload()));
    CHECK(cross::M2SimpleMiddle(f.Payload()) == Approx(0.5f).margin(1e-4));

    // The renderer's copy agrees on every one: a general reading of the step
    // track differs from the simple one, so a disagreeing predicate shows.
    for (const bool random : {false, true}) {
        f = base;
        f.chooseRandomTexture = random;
        CheckCopiesAgree(f, 400);
    }
    f = base;
    f.lifespanVariation = 0.1f;
    CheckCopiesAgree(f, 400);
    f = base;
    f.scales = {{1.0f, 1.5f}};
    CheckCopiesAgree(f, 400);
    f = base;
    f.colorTimes = {0.0f, 0.3f, 1.0f};
    CheckCopiesAgree(f, 400);
}

TEST_CASE("the simple path walks 0 7 | 8 16 as the client does") {
    const cross::M2CellReader head = cross::M2CellReader::Head(StepFixture().Payload());
    REQUIRE(head.simple());
    // 0..6 over the first half, 7..14 over the second, 15 only at the end. The
    // general reading sweeps 8..16 in the second half and ends on 16.
    for (u32 k = 0; k < 1000; ++k) {
        const f32 t = static_cast<f32>(k) / 1000.0f;
        const i32 cell = head.at(t);
        INFO("t " << t);
        if (t < 0.5f) {
            CHECK(cell == static_cast<i32>(7.0f * t / 0.5f));
        } else if (t == 0.5f) {
            // The key is at 16384/32767, a hair past a half: still segment 1.
            CHECK(cell == 6);
        } else {
            CHECK(cell >= 7);
            CHECK(cell <= 14);
        }
    }
    CHECK(head.at(0.4999f) == 6);
    CHECK(head.at(0.5001f) == 7);
    CHECK(head.at(0.9999f) == 14);
    CHECK(head.at(1.0f) == 15);
    CHECK(cross::M2CellAt(StepFixture().headTimes, StepFixture().headCells, 1.0f) == 16);
}

TEST_CASE("the simple path rounds a two-key track's slopes and truncates the cell") {
    // Two cell keys split at a colour track's middle time: the slopes are
    // (c1-c0)*m and (c1-c0)*(1-m), ROUNDED (cvtss2si) -- 1.49998 and 3.50002
    // for 0..5 at 0.3, so 1 and 4, ending on 5. Truncated they would be 1 and
    // 3, ending on 4.
    CellFixture f;
    f.colorTimes = {0.0f, 0.3f, 1.0f};
    f.headTimes = {0.0f, 1.0f};
    f.headCells = {0, 5};
    const cross::M2CellReader head = cross::M2CellReader::Head(f.Payload());
    REQUIRE(head.simple());
    CHECK(head.simpleKeys().slope[0] == 1);
    CHECK(head.simpleKeys().slope[1] == 4);
    CHECK(head.at(0.29f) == 0);
    CHECK(head.at(1.0f) == 5);
    CheckCopiesAgree(f, 400);
}

TEST_CASE("the simple path splits a three-key track where the key is, not at half") {
    // 2 -> 9 -> 1 at 0.3: segment 2 starts at c0 + slope 1 = 9 and falls.
    CellFixture f;
    f.headTimes = {0.0f, 0.3f, 1.0f};
    f.headCells = {2, 9, 1};
    const cross::M2CellReader head = cross::M2CellReader::Head(f.Payload());
    REQUIRE(head.simple());
    CHECK(head.at(0.0f) == 2);
    // Halfway up the rise sits at 5.5: truncated to 5 where the general path
    // rounds it to 6.
    CHECK(head.at(0.15f) == 5);
    CHECK(cross::M2CellAt(f.headTimes, f.headCells, 0.15f) == 6);
    CHECK(head.at(1.0f) == 1);
    CheckCopiesAgree(f, 400);
}

TEST_CASE("an unkeyed track on the simple path still reads, so the base cell applies") {
    CellFixture f;
    const cross::M2CellReader head = cross::M2CellReader::Head(f.Payload());
    REQUIRE(head.simple());
    CHECK_FALSE(head.empty());
    CHECK(head.at(0.7f) == 0);
    const auto desc = DescFromM2Config(f.Config(), false);
    CHECK_FALSE(desc->curves.headCells.Empty());

    f.lifespanVariation = 0.5f; // general: nothing to read, no base cell
    CHECK(cross::M2CellReader::Head(f.Payload()).empty());
    CHECK(DescFromM2Config(f.Config(), false)->curves.headCells.Empty());
}

TEST_CASE("the library and renderer cell readers agree at 10,000 values of t") {
    std::vector<CellFixture> fixtures;
    fixtures.push_back(StepFixture());
    CellFixture f;
    f.headTimes = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}; // general: five keys
    f.headCells = {0, 4, 12, 30, 63};
    fixtures.push_back(f);
    f = {};
    f.alphaTimes = {0.0f, 0.62f, 1.0f};
    f.headTimes = {0.0f, 0.62f, 0.62f, 1.0f};
    f.headCells = {0, 15, 16, 31};
    f.tailTimes = {0.0f, 1.0f};
    f.tailCells = {40, 47};
    fixtures.push_back(f);
    f = {};
    f.headTimes = {0.0f, 1.0f};
    f.headCells = {9, 3}; // falling, two keys, no middle
    fixtures.push_back(f);
    for (std::size_t k = 0; k < fixtures.size(); ++k) {
        INFO("fixture " << k);
        CheckCopiesAgree(fixtures[k], 10000);
    }
}

// ============================================================================
// World of Warcraft bone wind (global flag 0x40000), as 12.1 runs it
// (M2_FLAGS_RE.md §3.14): the per-model modifiers, the zone's wind source, and
// the sway the vertex shader adds.
//
// Pure: no device, no corpus. The generator and the walk are pinned against a
// port of the client's code (the session's wind_sim.py), so a C++ port that
// drifts shows up as a number, not as a tree that sways a little differently.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/wow/bone_wind_table.h"
#include "renderer/profiles/wow/wow_wind.h"

#include <cmath>
#include <vector>

using Catch::Approx;
using whiteout::f32;
using whiteout::Matrix44f;
using whiteout::u32;
using whiteout::Vector3f;
namespace io = whiteout::flakes::io::wow;
namespace ww = whiteout::flakes::renderer::profiles::wow;

namespace {

io::WindSettingsRow Row12() {
    // The Map wind of the Legion-on maps.
    io::WindSettingsRow r;
    r.id = 12;
    r.baseDir = {-1.0f, 10.0f, 0.0f};
    r.varianceDir = {6.0f, 9.5f, 0.5f};
    r.maxStepDir = {0.25f, 0.5f, 0.025f};
    r.baseMag = 2.0f;
    r.varianceMagOver = 1.0f;
    r.varianceMagUnder = 1.8f;
    r.maxStepMag = 0.3f;
    return r;
}

} // namespace

TEST_CASE("bone wind modifiers combine by multiplication", "[wow][wind]") {
    const std::vector<io::BoneWindModifier> two = {{{0.4f, 0.4f, 0.21f}, 5.0f},
                                                   {{0.5f, 2.0f, 1.0f}, 2.0f}};
    const io::BoneWindParams p = io::CombineBoneWind(two);
    CHECK(p.multiplier.x == Approx(0.2f));
    CHECK(p.multiplier.y == Approx(0.8f));
    CHECK(p.multiplier.z == Approx(0.21f));
    CHECK(p.period == Approx(350.0f)); // 3500 / (5 · 2)

    // A PhaseMultiplier outside (0, 3500] leaves the period alone; the multipliers still apply.
    const std::vector<io::BoneWindModifier> odd = {{{2.0f, 2.0f, 2.0f}, 0.0f},
                                                   {{1.0f, 1.0f, 1.0f}, 4000.0f},
                                                   {{1.0f, 1.0f, 1.0f}, -3.0f}};
    const io::BoneWindParams q = io::CombineBoneWind(odd);
    CHECK(q.multiplier.x == Approx(2.0f));
    CHECK(q.period == Approx(3500.0f));

    // No row: 12.1's defaults.
    const io::BoneWindParams none = io::CombineBoneWind({});
    CHECK(none.multiplier.x == 1.0f);
    CHECK(none.multiplier.y == 1.0f);
    CHECK(none.multiplier.z == 1.0f);
    CHECK(none.period == 3500.0f);
}

TEST_CASE("the wind generator is 12.1's", "[wow][wind]") {
    ww::WowWindRng rng(0);
    CHECK(rng.Next() == 0x16BE8AA9u);
    CHECK(rng.Next() == 0xBA39C860u);
    CHECK(rng.Next() == 0xB1DFD560u);
    CHECK(rng.Next() == 0x6BBD62DFu);

    ww::WowWindRng signedRng(0);
    CHECK(signedRng.SignedUnit() == Approx(-0.5113934278488159f));
    CHECK(signedRng.SignedUnit() == Approx(0.5485725402832031f));
}

TEST_CASE("a wind source walks inside its band from the bottom", "[wow][wind]") {
    ww::WowWindSource source;
    CHECK(source.Speed() == 0.0f); // no row, no wind
    source.SetRow(Row12());
    CHECK(source.Speed() == 0.0f);

    // The magnitude starts at 0, so the first step lands on BaseMag - VarianceMagUnder.
    source.Step(1.0f / 60.0f);
    CHECK(source.Magnitude() == Approx(0.2f));
    CHECK(source.Speed() == Approx(0.2f));

    for (int i = 0; i < 5; ++i)
        source.Step(1.0f / 60.0f);
    CHECK(source.Magnitude() == Approx(0.21225100755691528f));

    // Every later step moves at most one frame's dt, and never leaves [0.2, 3].
    f32 last = source.Magnitude();
    for (int i = 0; i < 20000; ++i) {
        source.Step(1.0f / 60.0f);
        CHECK(source.Magnitude() >= 0.2f - 1e-6f);
        CHECK(source.Magnitude() <= 3.0f + 1e-6f);
        CHECK(std::abs(source.Magnitude() - last) <= 1.0f / 60.0f + 1e-6f);
        last = source.Magnitude();
    }
}

TEST_CASE("a wind source steps no more often than every 150 ms", "[wow][wind]") {
    ww::WowWindSource source;
    source.SetRow(Row12());
    source.Update(100, 0.1f);
    CHECK(source.Magnitude() == 0.0f);
    source.Update(150, 0.05f);
    CHECK(source.Magnitude() == Approx(0.2f));
    const f32 after = source.Magnitude();
    source.Update(299, 0.149f); // 149 ms after the step
    CHECK(source.Magnitude() == after);
}

TEST_CASE("wind falloff and scale follow 12.1's constants", "[wow][wind]") {
    CHECK(ww::WowWindFalloff(0.0f) == 1.0f);
    CHECK(ww::WowWindFalloff(127.5f) == Approx(1.0f));
    CHECK(ww::WowWindFalloff(212.5f) == Approx(0.5f));
    CHECK(ww::WowWindFalloff(297.5f) == Approx(0.0f).margin(1e-6f));
    CHECK(ww::WowWindFalloff(500.0f) == 0.0f);
    CHECK(ww::WowWindScale(0.5f) == 0.5f);
    CHECK(ww::WowWindScale(3.0f) == 1.25f);
}

TEST_CASE("the wind palette entry and the shader's sway agree with the hand values",
          "[wow][wind]") {
    ww::WowWindPhase phase;
    const Matrix44f entry = ww::WowWindPaletteEntry(1.0f, 1.0f, {2.0f, 3.0f, 4.0f}, phase);
    // The rows as the CPU writes them.
    CHECK(entry.data[1][0] == 1.0f);
    CHECK(entry.data[1][1] == Approx(0.325f));
    CHECK(entry.data[1][2] == Approx(0.15f));
    CHECK(entry.data[2][0] == 3.0f); // X and Y swapped
    CHECK(entry.data[2][1] == 2.0f);
    CHECK(entry.data[2][2] == 4.0f);

    // dx = w·S·F·0.325·M[1]·sin(x+P), dy = w·S·F·0.325·M[0]·cos(y+P), dz = w·S·F·0.15·M[2]·cos(z+P).
    const f32 halfPi = 1.5707963f;
    const Vector3f d = ww::WowWindOffset(entry, {halfPi, 0.0f, 0.0f}, 0.5f);
    CHECK(d.x == Approx(0.4875f));
    CHECK(d.y == Approx(0.325f));
    CHECK(d.z == Approx(0.3f));

    // A phase moves the sway; with no falloff the phase row is zero and nothing moves.
    phase.Advance(halfPi);
    const Vector3f moved =
        ww::WowWindOffset(ww::WowWindPaletteEntry(1.0f, 1.0f, {2.0f, 3.0f, 4.0f}, phase),
                          {0.0f, 0.0f, 0.0f}, 1.0f);
    CHECK(moved.x == Approx(0.975f));
    CHECK(moved.y == Approx(0.0f).margin(1e-6f));
    const Matrix44f still = ww::WowWindPaletteEntry(1.0f, 0.0f, {2.0f, 3.0f, 4.0f}, phase);
    CHECK(still.data[3][0] == 0.0f);
    const Vector3f none = ww::WowWindOffset(still, {0.3f, 0.2f, 0.1f}, 1.0f);
    CHECK(none.x == 0.0f);
    CHECK(none.y == 0.0f);
    CHECK(none.z == 0.0f);
}

TEST_CASE("the wind phase wraps each lane at its own multiple of 2 pi", "[wow][wind]") {
    ww::WowWindPhase phase;
    phase.Advance(20.0f);
    CHECK(phase.p[0] == Approx(20.0f));
    phase.Advance(20.0f);
    CHECK(phase.p[0] == Approx(40.0f - 31.415928f)); // 10π
    CHECK(phase.p[1] == Approx(40.0f));              // 16π is 50.27
    CHECK(phase.p[2] == Approx(40.0f - 2.0f * 18.849556f)); // 6π
}

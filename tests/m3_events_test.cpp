// ============================================================================
// Discrete keyframe events (design B13, plan P-A6).
//
// Two halves, and the split is deliberate.
//
// The *crossing* half tests `event_crossing.h`, which is format-neutral and was
// previously locked in `EventEmitterPool`'s anonymous namespace with no test at
// all — the loop-wrap branch in particular, which is the one that decides
// whether a looping animation keeps firing its events after the first cycle.
//
// The *decode* half tests `.m3`'s side: which SDEV keys become dispatchable
// configs, and — the part that is genuinely surprising — that a config is
// stamped with the sequence it came from, because M3 authors events inside a
// sub-track container and every container's track restarts at zero.
// ============================================================================

#include "io/m3/m3_model_adapter.h"
#include "m3_anim_builders.h"
#include "renderer/effects/event_crossing.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
using whiteout::flakes::renderer::effects::CrossedKeyCount;
using whiteout::flakes::renderer::effects::KeysInHalfOpen;
using Catch::Approx;

namespace {

// A sequence window of [0, 1000] with keys at 100, 500 and 900.
const std::vector<u32> kKeys{100, 500, 900};
constexpr i32 kLo = 0;
constexpr i32 kHi = 1000;

// An SDEV key. The trailing NUL is the point: `Ref<CHAR>` keeps the terminator,
// so a name built the obvious way in a test would NOT reproduce what the parser
// hands the decoder, and a decoder bug that only bites on real files would slip
// through green.
m3::Event Ev(const char* name, u16 bone, const char* option = "") {
    m3::Event e;
    e.name = std::string(name) + '\0';
    e.optionString = std::string(option) + '\0';
    e.boneIndex = bone;
    e.eventType = 2;
    return e;
}

} // namespace

// ---------------------------------------------------------------------------
// Crossing (B13)
// ---------------------------------------------------------------------------

TEST_CASE("Crossing is half-open: a key fires on arrival, once", "[m3events]") {
    // (prev, now] — the key at 500 belongs to the frame that reached it.
    REQUIRE(CrossedKeyCount(kKeys, 400, 500, kLo, kHi) == 1);
    // The next frame starts where that one ended and must not re-fire it.
    REQUIRE(CrossedKeyCount(kKeys, 500, 600, kLo, kHi) == 0);
    // A cursor that did not move crosses nothing, however long it sits there.
    REQUIRE(CrossedKeyCount(kKeys, 500, 500, kLo, kHi) == 0);
}

TEST_CASE("A frame spanning several keys reports all of them", "[m3events]") {
    REQUIRE(CrossedKeyCount(kKeys, 0, 1000, kLo, kHi) == 3);
    REQUIRE(CrossedKeyCount(kKeys, 99, 901, kLo, kHi) == 3);
    REQUIRE(CrossedKeyCount(kKeys, 100, 900, kLo, kHi) == 2);
}

TEST_CASE("A loop wrap emits the tail then the head", "[m3events]") {
    // 900 -> 150 across the loop point. Both the tail (nothing after 900) and
    // the head (the key at 100) are crossed.
    REQUIRE(CrossedKeyCount(kKeys, 900, 150, kLo, kHi) == 1);
    // 800 -> 150 crosses 900 in the tail and 100 in the head.
    REQUIRE(CrossedKeyCount(kKeys, 800, 150, kLo, kHi) == 2);
    // Treating the wrap as one interval `(800, 150]` would report zero, which
    // is what "the events stopped after the first cycle" looks like.
    REQUIRE(KeysInHalfOpen(kKeys, 800, 150, kLo, kHi) == 0);
}

TEST_CASE("A key on the window's first millisecond is not swallowed", "[m3events]") {
    // The pool seeds `lastFrame` to windowLo - 1 precisely so this fires. A
    // seed of windowLo would lose any key authored at the very start.
    const std::vector<u32> atZero{0, 400};
    REQUIRE(CrossedKeyCount(atZero, kLo - 1, 10, kLo, kHi) == 1);
    REQUIRE(CrossedKeyCount(atZero, kLo, 10, kLo, kHi) == 0);
}

TEST_CASE("Keys outside the sequence window never fire", "[m3events]") {
    // A shared track with keys belonging to other sequences: the window is what
    // selects them, which is how MDX events work.
    const std::vector<u32> shared{50, 500, 5000};
    REQUIRE(CrossedKeyCount(shared, 0, 1000, kLo, kHi) == 2);
    REQUIRE(CrossedKeyCount(shared, 0, 6000, kLo, kHi) == 2); // 5000 is out of window
    REQUIRE(CrossedKeyCount(shared, 1999, 6000, 2000, 6000) == 1);
}

TEST_CASE("A global-clock track wraps on its own duration", "[m3events]") {
    // Global sequences give the pool a window of [0, dur-1] and a frame of
    // `globalTime % dur`, so the same wrap branch covers them; there is no
    // separate path to get wrong.
    const std::vector<u32> g{0, 250};
    constexpr i32 gLo = 0, gHi = 499;
    REQUIRE(CrossedKeyCount(g, -1, 100, gLo, gHi) == 1);
    // 400 -> 100 wraps but crosses only the key at 0: 250 sits *behind* the
    // cursor at 400 and was consumed last cycle.
    REQUIRE(CrossedKeyCount(g, 400, 100, gLo, gHi) == 1);
    // 400 -> 300 wraps past the end and back over both keys.
    REQUIRE(CrossedKeyCount(g, 400, 300, gLo, gHi) == 2);
}

// ---------------------------------------------------------------------------
// `.m3` decode
// ---------------------------------------------------------------------------

TEST_CASE("Evt_Sound becomes a dispatchable config; Simulate and SeqEnd do not",
          "[m3events]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    mb.StaticBone("muzzle", 0);

    // The game places a key by its own matrix and never reads the bone.
    m3::Event sound = Ev("Evt_Sound", 1, "Terran_ExplosionLarge");
    sound.transform = Matrix44f::translation({1.0f, 2.0f, 3.0f});
    m3fix::StcBuilder stc("all", 1, false);
    stc.Event(900, m3fix::Block<m3::Event>({0, 500, 900}, {sound, Ev("Evt_Simulate", 1), Ev("Evt_SeqEnd", 0xFFFF)}));
    mb.Sequence("Death", 0, 1000, {mb.AddStc(stc.Build())});

    M3ModelAdapter a(mb.Build());
    const auto evts = a.GetEventObjects();

    REQUIRE(evts.size() == 1);
    REQUIRE(evts[0].kind == renderer::model::EventObjectConfig::Kind::Sc2);
    REQUIRE(evts[0].name == "Evt_Sound");
    REQUIRE(evts[0].id == "Terran_ExplosionLarge");
    REQUIRE(evts[0].nodeIndex == -1);
    CHECK(evts[0].placement.data[3][0] == 1.0f);
    CHECK(evts[0].placement.data[3][2] == 3.0f);
    REQUIRE(evts[0].eventTrackTimes == std::vector<u32>{0});
}

TEST_CASE("Splat, Spawn and the Movie events fire; the actor's and the unplayable ones do not",
          "[m3events]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder stc("all", 1, false);
    stc.Event(900, m3fix::Block<m3::Event>(
                       {0, 100, 200, 300, 400, 500, 600, 700},
                       {Ev("Evt_Splat 01", 0, "Splat_X/Splat_X.m3"), Ev("Evt_Spawn", 0, "Assets/Units/X.m3"),
                        Ev("Evt_MovieRestart", 0, "TV.ogv"), Ev("Evt_MoviePause", 0), Ev("Evt_MoviePlay", 0),
                        Ev("Evt_FootPrintLeft", 0), Ev("Evt_RTT", 0, "CAM_A 1"), Ev("Evt_Fog", 0, "Out")}));
    mb.Sequence("Stand", 0, 1000, {mb.AddStc(stc.Build())});

    M3ModelAdapter a(mb.Build());
    auto evts = a.GetEventObjects();
    std::sort(evts.begin(), evts.end(), [](const auto& x, const auto& y) { return x.eventTrackTimes < y.eventTrackTimes; });
    REQUIRE(evts.size() == 5);
    // The game reads a name to its first space.
    CHECK(evts[0].name == "Evt_Splat");
    CHECK(evts[0].id == "Splat_X/Splat_X.m3");
    CHECK(evts[1].name == "Evt_Spawn");
    CHECK(evts[2].name == "Evt_MovieRestart");
    CHECK(evts[2].id == "TV.ogv");
    CHECK(evts[3].name == "Evt_MoviePause");
    CHECK(evts[4].name == "Evt_MoviePlay");
}

TEST_CASE("Evt_Light and Evt_Fade are read off the play's clock", "[m3events]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    // The events loop on the block's end frame, which a shipped file sets to
    // the sequence's end.
    auto keys = m3fix::Block<m3::Event>({100, 300, 400, 600},
                                        {Ev("Evt_Light", 0, "Dusk 200"), Ev("Evt_Fade", 0, "OUT 100 FF804020"),
                                         Ev("Evt_Light", 0, "Night"), Ev("Evt_Fade", 0, "IN 200")});
    keys.endFrame = 1000;
    m3fix::StcBuilder stc("all", 1, false);
    stc.Event(900, std::move(keys));
    mb.Sequence("Cine", 0, 1000, {mb.AddStc(stc.Build())});
    M3ModelAdapter a(mb.Build());
    // Neither fires through the pool.
    CHECK(a.GetEventObjects().empty());

    const auto at = [&](i32 ms) {
        flakes::ClipRef clip;
        clip.sequence = 0;
        clip.timeMs = ms;
        clip.elapsedMs = ms;
        return a.Evaluate(flakes::PoseRequest::OneClip(clip));
    };
    const auto before = at(50);
    CHECK(before.sc2LightTo.empty());
    CHECK(before.screenFade.w == 0.0f);

    // Halfway through Dusk's 200 ms blend from the host's light.
    const auto dusk = at(200);
    CHECK(dusk.sc2LightTo == "Dusk");
    CHECK(dusk.sc2LightFrom.empty());
    CHECK(dusk.sc2LightBlend == Approx(0.5f));

    // Halfway out to the key's colour; then all the way, and Night at once.
    const auto out = at(350);
    CHECK(out.screenFade.x == Approx(128.0f / 255.0f));
    CHECK(out.screenFade.w == Approx(0.5f));
    const auto night = at(500);
    CHECK(night.sc2LightTo == "Night");
    CHECK(night.sc2LightFrom == "Dusk");
    CHECK(night.sc2LightBlend == 1.0f);
    CHECK(night.screenFade.w == Approx(1.0f));

    // IN fades the same colour away again.
    const auto in = at(700);
    CHECK(in.screenFade.y == Approx(64.0f / 255.0f));
    CHECK(in.screenFade.w == Approx(0.5f));
}

TEST_CASE("A config is stamped with the sequence its container drives", "[m3events]") {
    // The reason `sequenceIndex` exists. Both containers key their sound at
    // t=200; without the stamp, playing Walk would fire Attack's cue too,
    // because both tracks start at zero.
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);

    m3fix::StcBuilder walk("walk", 1, false);
    walk.Event(900, m3fix::Block<m3::Event>({200}, {Ev("Evt_Sound", 0, "Footstep")}));
    m3fix::StcBuilder attack("attack", 1, false);
    attack.Event(900, m3fix::Block<m3::Event>({200}, {Ev("Evt_Sound", 0, "Swing")}));

    const u32 w = mb.AddStc(walk.Build());
    const u32 t = mb.AddStc(attack.Build());
    mb.Sequence("Walk", 0, 1000, {w});
    mb.Sequence("Attack", 0, 1000, {t});

    M3ModelAdapter a(mb.Build());
    auto evts = a.GetEventObjects();
    REQUIRE(evts.size() == 2);
    std::sort(evts.begin(), evts.end(),
              [](const auto& x, const auto& y) { return x.id < y.id; });

    REQUIRE(evts[0].id == "Footstep");
    REQUIRE(evts[0].sequenceIndex == 0);
    REQUIRE(evts[1].id == "Swing");
    REQUIRE(evts[1].sequenceIndex == 1);
}

TEST_CASE("Distinct payloads become distinct configs; repeats share one",
          "[m3events]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder stc("all", 1, false);
    stc.Event(900, m3fix::Block<m3::Event>({100, 300, 700},
                                           {Ev("Evt_Sound", 0, "Step"),
                                            Ev("Evt_Sound", 0, "Clang"),
                                            Ev("Evt_Sound", 0, "Step")}));
    mb.Sequence("Walk", 0, 1000, {mb.AddStc(stc.Build())});

    M3ModelAdapter a(mb.Build());
    auto evts = a.GetEventObjects();
    REQUIRE(evts.size() == 2);
    std::sort(evts.begin(), evts.end(),
              [](const auto& x, const auto& y) { return x.id < y.id; });

    REQUIRE(evts[0].id == "Clang");
    REQUIRE(evts[0].eventTrackTimes == std::vector<u32>{300});
    // One config, two firing times — not two configs.
    REQUIRE(evts[1].id == "Step");
    REQUIRE(evts[1].eventTrackTimes == std::vector<u32>{100, 700});
}

TEST_CASE("An unrecognised event name is ignored, not dispatched", "[m3events]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder stc("all", 1, false);
    stc.Event(900, m3fix::Block<m3::Event>({100}, {Ev("Evt_SomethingNew", 0, "x")}));
    mb.Sequence("Walk", 0, 1000, {mb.AddStc(stc.Build())});

    M3ModelAdapter a(mb.Build());
    REQUIRE(a.GetEventObjects().empty());
}

TEST_CASE("The name comparison survives the trailing NUL", "[m3events]") {
    // `Ref<CHAR>` keeps the terminator, so `name.size()` is one past the text
    // and `name == "Evt_Sound"` is false for a real parsed key. The decoder
    // round-trips through c_str(); this pins that, because the failure mode is
    // silent — the strings print identically and every event just vanishes.
    m3::Event e = Ev("Evt_Sound", 0, "Cue");
    REQUIRE(e.name.size() == std::string("Evt_Sound").size() + 1);
    REQUIRE_FALSE(e.name == "Evt_Sound");

    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder stc("all", 1, false);
    stc.Event(900, m3fix::Block<m3::Event>({100}, {e}));
    mb.Sequence("Walk", 0, 1000, {mb.AddStc(stc.Build())});

    M3ModelAdapter a(mb.Build());
    REQUIRE(a.GetEventObjects().size() == 1);
}

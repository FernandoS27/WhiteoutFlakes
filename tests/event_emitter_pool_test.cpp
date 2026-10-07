// ============================================================================
// EventEmitterPool — when a jump of the clock fires, and when it does not.
//
// A play fires every key it crosses; a seek (`Seek`, a rest pose) lands the
// cursor without firing what it skipped, and a global-sequence event plays on
// the actor's pinned clock when it has one. Observed through SND, the one kind
// that needs no GPU: a counting `ISoundEmitter` is the whole fixture, behind
// one AnimSounds row served by a fake provider.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "renderer/effects/event_emitter_pool.h"
#include "renderer/model/model_instance.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/sound_emitter.h"

#include <string>
#include <vector>

namespace wio = ::whiteout::flakes::io;
namespace wfx = ::whiteout::flakes::renderer::effects;
namespace wmodel = ::whiteout::flakes::renderer::model;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::Matrix44f;
using ::whiteout::flakes::Vector3f;
using ::whiteout::flakes::Wc3ArtTier;
using ::whiteout::flakes::i32;
using ::whiteout::flakes::u32;

namespace {

/// `AnimSounds.slk` with the one row the events below name, and an empty table
/// for every other file the loader asks for.
class SoundProvider final : public wio::IContentProvider {
public:
    wio::RequestId Request(const ContentRef& ref, wio::CompletionCallback cb) override {
        wio::RequestResult r;
        r.ok = true;
        r.actualExt = ".slk";
        std::string body = "ID;PWXL;N;E\nE\n";
        if (!ref.IsFileId() && ref.path == "UI\\SoundInfo\\AnimSounds.slk") {
            body = "ID;PWXL;N;E\n"
                   "C;Y1;X1;K\"AnimationEventCode\"\n"
                   "C;X2;K\"FileNames\"\n"
                   "C;Y2;X1;K\"DEAT\"\n"
                   "C;X2;K\"Sound\\Death.wav\"\n"
                   "E\n";
        }
        r.data.assign(reinterpret_cast<const whiteout::u8*>(body.data()),
                      reinterpret_cast<const whiteout::u8*>(body.data() + body.size()));
        cb(std::move(r));
        return 1;
    }
    void Wait(wio::RequestId) override {}
    void Cancel(wio::RequestId) override {}
    void Pump() override {}
    void SetArtTier(Wc3ArtTier) override {}
    Wc3ArtTier ArtTier() const override {
        return Wc3ArtTier::Classic;
    }
};

class CountingSounds final : public ::whiteout::flakes::renderer::ISoundEmitter {
public:
    void Play(const wio::SndEntry&, const Vector3f&) override {
        ++plays;
    }
    int plays = 0;
};

void LoadSounds() {
    static SoundProvider cp;
    wio::LoadEventDataFiles(&cp, /*force=*/false);
    REQUIRE(wio::FindSnd("DEAT") != nullptr);
}

wmodel::EventObjectConfig Death(std::vector<u32> times, u32 globalSequence = 0xFFFFFFFFu) {
    wmodel::EventObjectConfig c;
    c.name = "SNDxDEAT";
    c.kind = wmodel::EventObjectConfig::Kind::SND;
    c.id = "DEAT";
    c.globalSequenceId = globalSequence;
    c.eventTrackTimes = std::move(times);
    return c;
}

/// One pool on one actor, ticked in sequence 0's window [0, 1000].
struct Rig {
    wmodel::Actor actor;
    wfx::EventEmitterPool pool;
    CountingSounds sounds;
    std::vector<Matrix44f> bones;

    /// How many sounds this tick played.
    int At(i32 localMs, i32 sceneMs = 0) {
        const int before = sounds.plays;
        pool.Tick(actor, bones, 0, localMs, sceneMs, 0, 1000, nullptr, nullptr, &sounds);
        return sounds.plays - before;
    }
};

} // namespace

TEST_CASE("event pool: a play fires the keys it crosses", "[events]") {
    LoadSounds();
    Rig r;
    r.pool.Reset({Death({0, 500})}, {});
    // The window's first millisecond fires on the very first tick.
    CHECK(r.At(0) == 1);
    CHECK(r.At(400) == 0);
    CHECK(r.At(600) == 1);
    // Backwards is a loop: the tail and the head, 500 among them.
    CHECK(r.At(550) == 1);
}

TEST_CASE("event pool: a seek fires nothing it jumped over", "[events]") {
    LoadSounds();
    Rig r;
    r.pool.Reset({Death({500})}, {});
    CHECK(r.At(600) == 1);

    // Back over 500: a play would read it as a loop and fire.
    r.pool.Seek();
    CHECK(r.At(550) == 0);
    CHECK(r.At(700) == 0);

    // Forward over 500, then a play across it again.
    r.pool.Seek();
    CHECK(r.At(400) == 0);
    r.pool.Seek();
    CHECK(r.At(900) == 0);
    r.pool.Seek();
    CHECK(r.At(400) == 0);
    CHECK(r.At(600) == 1);
}

TEST_CASE("event pool: a play fires the key it starts on", "[events]") {
    LoadSounds();
    Rig r;
    r.pool.Reset({Death({0, 500})}, {});
    // Posed on the clip's first millisecond, and standing there: nothing.
    r.pool.Seek();
    CHECK(r.At(0) == 0);
    CHECK(r.At(0) == 0);
    // The play from it, whatever its first step lands on.
    r.pool.PlayFrom(0);
    CHECK(r.At(16) == 1);
    CHECK(r.At(400) == 0);

    // From the middle: the key under the playhead and none before it, even on
    // a tick that has not moved yet.
    r.pool.Seek();
    CHECK(r.At(500) == 0);
    r.pool.PlayFrom(500);
    CHECK(r.At(500) == 1);
    CHECK(r.At(600) == 0);

    // A seek after it takes the play back.
    r.pool.PlayFrom(0);
    r.pool.Seek();
    CHECK(r.At(100) == 0);
}

TEST_CASE("event pool: a new pool sought mid-window starts at the clock", "[events]") {
    LoadSounds();
    // What a rebuild hands over: the actor is already past 500, and the old
    // one fired it.
    Rig fresh;
    fresh.pool.Reset({Death({500})}, {});
    CHECK(fresh.At(800) == 1);

    Rig rebuilt;
    rebuilt.pool.Reset({Death({500})}, {});
    rebuilt.pool.Seek();
    CHECK(rebuilt.At(800) == 0);
    CHECK(rebuilt.At(900) == 0);
}

TEST_CASE("event pool: a global-sequence event plays on the pinned clock", "[events]") {
    LoadSounds();
    Rig r;
    r.pool.Reset({Death({500}, /*globalSequence=*/0)}, {1000});

    // Pinned: the scene's clock runs on and nothing fires.
    r.actor.globalClockMs = 200;
    CHECK(r.At(0, 0) == 0);
    CHECK(r.At(0, 600) == 0);
    CHECK(r.At(0, 1700) == 0);
    // The pin moves across 500.
    r.actor.globalClockMs = 600;
    CHECK(r.At(0, 1800) == 1);

    // Free: the scene's clock drives it again.
    r.actor.globalClockMs.reset();
    r.pool.Seek();
    CHECK(r.At(0, 2100) == 0);
    CHECK(r.At(0, 2400) == 0);
    CHECK(r.At(0, 2600) == 1);

    // A play's start is the sequence's own. Releasing the pin for it is still
    // a jump of this clock, 200 to 600 here, and 500 is not played through.
    r.actor.globalClockMs = 200;
    r.pool.Seek();
    CHECK(r.At(0, 2700) == 0);
    r.actor.globalClockMs.reset();
    r.pool.PlayFrom(0);
    CHECK(r.At(0, 3600) == 0);
    CHECK(r.At(0, 3700) == 0);
}

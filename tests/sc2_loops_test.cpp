// ============================================================================
// StarCraft II's `GL*` sequences as the loops they are (`export/sc2_loops.h`):
// marked where the viewer plays them as loops, and every channel one shares
// with the animations left on a single clock.
// ============================================================================

#include "export/sc2_loops.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/document.h>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::models::wem;

namespace {

struct Fixture {
    Document document;

    Fixture() {
        document.models.emplace_back();
        for (const char* name : {"spear", "ring"}) {
            Node bone;
            bone.name = name;
            bone.kind = NodeKind::Bone;
            document.models[0].nodes.add(bone);
        }
    }

    u32 channel(u32 node, Channel what) {
        AnimChannel entry;
        entry.id = document.models[0].animChannels.nextFreeId();
        entry.target.kind = TrackTarget::Kind::Node;
        entry.target.node = node;
        entry.target.channel = what;
        entry.valueType = geom::AttrType::F32x3;
        return document.models[0].animChannels.add(entry);
    }

    u32 clip(const char* name, f32 duration, bool concurrent, i32 priority) {
        Clip made;
        made.name = name;
        made.model = 0;
        made.duration = duration;
        made.native.set("m3SeqFlags", 0);
        made.containers.emplace_back();
        made.containers[0].concurrent = concurrent;
        made.containers[0].priority = priority;
        document.clips.push_back(std::move(made));
        return static_cast<u32>(document.clips.size() - 1);
    }

    /// Keys @p channel from 0 to @p top over @p clip.
    void key(u32 clip, u32 channel, f32 top) {
        const std::vector<f32> values = {0, 0, 0, 0, 0, top};
        SubTrack track;
        track.channel = channel;
        track.interp = Interpolation::Linear;
        track.times = {0.0f, document.clips[clip].duration};
        track.values.resize(values.size() * sizeof(f32));
        std::memcpy(track.values.data(), values.data(), track.values.size());
        document.clips[clip].containers[0].subTracks.push_back(std::move(track));
    }

    const SubTrack* track(u32 clip, u32 channel) const {
        return FindSubTrack(document.clips[clip], channel);
    }

    void state() {
        Diagnostics diagnostics;
        StateSc2Loops(document, diagnostics);
    }
};

} // namespace

TEST_CASE("A GL sequence is a loop beside the animations", "[export][sc2]") {
    Fixture f;
    const u32 falls = f.channel(0, Channel::Translation);
    const u32 turns = f.channel(1, Channel::Translation);
    const u32 loop = f.clip("GLstand", 3.0f, true, 12);
    const u32 stand = f.clip("Stand", 2.0f, false, 3);
    const u32 birth = f.clip("Birth", 0.5f, false, 7);
    const u32 glow = f.clip("Glow", 1.0f, false, 3);
    f.key(loop, falls, 5.0f);
    f.key(stand, turns, 1.0f);
    f.state();
    CHECK(IsGlobalLoop(f.document.clips[loop]));
    for (const u32 animation : {stand, birth, glow}) {
        CHECK_FALSE(IsGlobalLoop(f.document.clips[animation]));
        CHECK(f.track(animation, falls) == nullptr);
    }
    REQUIRE(f.track(loop, falls) != nullptr);
    CHECK(f.track(stand, turns) != nullptr);
}

TEST_CASE("A model of nothing but a GL sequence plays it", "[export][sc2]") {
    Fixture f;
    const u32 only = f.clip("GLstand", 3.0f, true, 12);
    f.key(only, f.channel(0, Channel::Translation), 5.0f);
    f.state();
    CHECK_FALSE(IsGlobalLoop(f.document.clips[only]));
}

TEST_CASE("A channel a loop shares runs on the clock of the higher layer", "[export][sc2]") {
    SECTION("the loop's, over every animation") {
        Fixture f;
        const u32 falls = f.channel(0, Channel::Translation);
        const u32 loop = f.clip("GLstand", 1.0f, true, 12);
        const u32 stand = f.clip("Stand", 2.0f, false, 3);
        f.key(loop, falls, 5.0f);
        f.key(stand, falls, 1.0f);
        f.state();
        CHECK(f.track(loop, falls) != nullptr);
        CHECK(f.track(stand, falls) == nullptr);
    }
    SECTION("the animations', which play the loop's turns where they key none") {
        Fixture f;
        const u32 falls = f.channel(0, Channel::Translation);
        const u32 loop = f.clip("GLstand", 1.0f, true, 12);
        const u32 stand = f.clip("Stand", 2.0f, false, 3);
        const u32 death = f.clip("Death", 1.0f, false, 13);
        f.key(loop, falls, 5.0f);
        f.key(death, falls, 1.0f);
        f.state();
        CHECK(f.track(loop, falls) == nullptr);
        REQUIRE(f.track(death, falls) != nullptr);
        CHECK(f.track(death, falls)->times.size() == 2);
        // Two turns of a second in the two of Stand.
        REQUIRE(f.track(stand, falls) != nullptr);
        CHECK(f.track(stand, falls)->times.size() >= 4);
        CHECK(f.track(stand, falls)->times.back() <= 2.0f);
    }
    SECTION("a node's three are on one") {
        Fixture f;
        const u32 falls = f.channel(0, Channel::Translation);
        const u32 grows = f.channel(0, Channel::Scale);
        const u32 loop = f.clip("GLstand", 1.0f, true, 12);
        const u32 stand = f.clip("Stand", 2.0f, false, 3);
        f.key(loop, falls, 5.0f);
        f.key(stand, grows, 1.0f);
        f.state();
        CHECK(f.track(loop, falls) == nullptr);
        CHECK(f.track(stand, falls) != nullptr);
        CHECK(f.track(stand, grows) != nullptr);
    }
}

TEST_CASE("Of two equal loops that key a channel the last plays it", "[export][sc2]") {
    // The Tempest's lightning: one loop moves the strands and holds them hidden,
    // the next one of the file shows them in turn.
    Fixture f;
    const u32 shown = f.channel(0, Channel::Translation);
    const u32 moves = f.clip("GLstand B", 6.0f, true, 0);
    const u32 blinks = f.clip("GLstand C", 8.0f, true, 0);
    const u32 stand = f.clip("Stand", 2.0f, false, 0);
    f.key(moves, shown, 0.0f);
    f.key(blinks, shown, 1.0f);
    f.key(stand, f.channel(1, Channel::Translation), 1.0f);
    f.state();
    CHECK(f.track(moves, shown) == nullptr);
    CHECK(f.track(blinks, shown) != nullptr);
}

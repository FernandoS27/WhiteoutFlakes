// ============================================================================
// The mix (WEM_ANIMATION_RUNTIME_DESIGN.md §7.4; plan §8): split body shows
// only where the authoring says so, and *Bake mix as clip* writes what the mix
// showed.
//
// Walk keys the whole body at priority 5 and plays its LowerBody set at 10;
// Attack keys the whole body at 9. Mixed, the lower body is Walk's — its set
// outranks Attack — and the rest Attack's, which outranks Walk's remainder.
// ============================================================================

#include "edit/anim_mix.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/document.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

struct Body {
    wem::Document document;
    u32 hips = 0, chest = 0;     // Nodes.
    u32 hipsT = 0, chestT = 0;   // Their translation channels.
    u32 walk = 0, attack = 0;    // Clips.
};

wem::SubTrack Line(u32 channel, f32 x0, f32 x1) {
    wem::SubTrack track;
    track.channel = channel;
    track.times = {0.0f, 1.0f};
    for (const Vector3f& v : {Vector3f{x0, 0, 0}, Vector3f{x1, 0, 0}}) {
        const u8* bytes = reinterpret_cast<const u8*>(&v);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(v));
    }
    return track;
}

Body MakeBody() {
    Body b;
    b.document.declare(wem::ProfileId::Wc3Reforged);
    b.document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = b.document.models.emplace_back();
    for (const char* name : {"hips", "chest"}) {
        wem::Node node;
        node.name = name;
        node.kind = wem::NodeKind::Bone;
        model.nodes.add(node);
    }
    b.hips = 0;
    b.chest = 1;
    for (const u32 node : {b.hips, b.chest}) {
        wem::AnimChannel channel;
        channel.id = model.animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = node;
        channel.target.channel = wem::Channel::Translation;
        channel.valueType = wem::geom::AttrType::F32x3;
        (node == b.hips ? b.hipsT : b.chestT) = model.animChannels.add(channel);
    }
    wem::TrackSet lower;
    lower.name = "LowerBody";
    lower.channels = {b.hipsT};
    model.trackSets.push_back(lower);

    const auto clip = [&](const char* name, i32 priority, f32 x) {
        wem::Clip made;
        made.name = name;
        made.model = 0;
        made.duration = 1.0f;
        made.looping = true;
        wem::SubTrackContainer& body = made.containers.emplace_back();
        body.priority = priority;
        body.subTracks.push_back(Line(b.hipsT, 0, x));
        body.subTracks.push_back(Line(b.chestT, 0, x));
        b.document.clips.push_back(made);
        return static_cast<u32>(b.document.clips.size() - 1);
    };
    b.walk = clip("Walk", 5, 10.0f);
    b.attack = clip("Attack", 9, 20.0f);
    b.document.clips[b.walk].trackSets.push_back(wem::ClipTrackSet{0, 10});
    return b;
}

} // namespace

TEST_CASE("a mix shows split body where the authoring asks for it", "[mix]") {
    Body b = MakeBody();
    edit::TimelineState timeline;
    timeline.clip = b.attack;
    timeline.extra.push_back(edit::MixPlay{b.walk, "Walk"});
    const wem::Mix mix = edit::TimelineMix(b.document, 0, timeline, 500, 500);
    edit::PoseTime at{b.attack, 500, 500};
    at.mix = &mix;
    const edit::NodePose pose = edit::PoseNodes(b.document, 0, at);
    CHECK(pose.t[b.hips].x == Catch::Approx(5.0f));   // Walk's LowerBody, at 10.
    CHECK(pose.t[b.chest].x == Catch::Approx(10.0f)); // Attack's body, at 9.

    // Without the set, Attack's opaque body covers all of Walk.
    b.document.clips[b.walk].trackSets.clear();
    const wem::Mix covered = edit::TimelineMix(b.document, 0, timeline, 500, 500);
    at.mix = &covered;
    CHECK(edit::PoseNodes(b.document, 0, at).t[b.hips].x == Catch::Approx(10.0f));
}

TEST_CASE("Bake mix as clip writes what the mix shows", "[mix]") {
    Body b = MakeBody();
    edit::TimelineState timeline;
    timeline.clip = b.attack;
    timeline.extra.push_back(edit::MixPlay{b.walk, "Walk", 0.6f, 120});
    wem::Diagnostics report;
    const edit::ClipAddEdit made = edit::BakeMixClip(b.document, 0, timeline, "Attack Mix", &report);
    REQUIRE_FALSE(made.empty());
    const u32 baked = static_cast<u32>(b.document.clips.size() - 1);
    CHECK(b.document.clips[baked].name == "Attack Mix");
    CHECK(b.document.clips[baked].containers.size() == 1u);
    CHECK(report.countOf(wem::DiagCode::AnimLayersFlattened) == 1u);
    for (const u32 ms : {0u, 130u, 400u, 700u, 999u}) {
        INFO("at " << ms);
        const wem::Mix mix = edit::TimelineMix(b.document, 0, timeline, ms, static_cast<i32>(ms));
        edit::PoseTime mixed{b.attack, ms, static_cast<i32>(ms)};
        mixed.mix = &mix;
        const edit::NodePose want = edit::PoseNodes(b.document, 0, mixed);
        const edit::NodePose have = edit::PoseNodes(b.document, 0, edit::PoseTime{baked, ms, static_cast<i32>(ms)});
        for (const u32 node : {b.hips, b.chest}) {
            CHECK(std::fabs(want.t[node].x - have.t[node].x) < 0.01f);
            CHECK(std::fabs(want.t[node].y - have.t[node].y) < 0.01f);
        }
    }
}

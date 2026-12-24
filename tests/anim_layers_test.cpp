// ============================================================================
// The Workshop's Anim Layers (edit/anim_layers.h): the weight curve, a layer
// laid over the main on the tracks it lays and nowhere else, its bar — where
// it starts, past a cycle, rescaled, reversed, blended and mirrored — a
// rotation and a visibility at a part weight, the bake against the pose it
// bakes, a constrained node in the view against the baked clip playing, and
// the strip's arithmetic (imgui_clip_bars.h).
//
// Walk moves the hips and chest from 0 to 10 over a second and Attack from 0
// to 20; the LowerBody set is the hips. The chest also turns and the hips have
// a visibility, Walk's upright and seen, Attack's turned a quarter and hidden.
// ============================================================================

#include "edit/anim_clips.h"
#include "edit/anim_layers.h"
#include "edit/anim_layers_cache.h"
#include "edit/anim_mirror.h"
#include "edit/edit_session.h"
#include "edit/index_follower.h"
#include "edit/tool_history.h"
#include "edit/workshop_steps.h"
#include "imgui_clip_bars.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

struct Body {
    wem::Document document;
    u32 hips = 0, chest = 0;             // Nodes.
    u32 hipsT = 0, chestT = 0;           // Their translation channels, by index.
    u32 chestR = 0, hipsV = 0;           // The chest's rotation, the hips' visibility.
    u32 walk = 0, attack = 0;            // Clips.
};

template <class T>
void Append(std::vector<u8>& out, const T& value) {
    const u8* bytes = reinterpret_cast<const u8*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

wem::SubTrack Line(u32 channel, f32 x0, f32 x1) {
    wem::SubTrack track;
    track.channel = channel;
    track.times = {0.0f, 1.0f};
    Append(track.values, Vector3f{x0, 0, 0});
    Append(track.values, Vector3f{x1, 0, 0});
    return track;
}

wem::SubTrack Held(u32 channel, const Quaternion& q) {
    wem::SubTrack track;
    track.channel = channel;
    track.interp = wem::Interpolation::Slerp;
    track.times = {0.0f, 1.0f};
    Append(track.values, q);
    Append(track.values, q);
    return track;
}

wem::SubTrack Seen(u32 channel, f32 alpha) {
    wem::SubTrack track;
    track.channel = channel;
    track.interp = wem::Interpolation::Step;
    track.times = {0.0f};
    Append(track.values, alpha);
    return track;
}

Quaternion QuarterTurn() {
    return Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 3.14159265f * 0.5f);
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
    const auto channel = [&](u32 node, wem::Channel which, wem::geom::AttrType type) {
        wem::AnimChannel made;
        made.id = model.animChannels.nextFreeId();
        made.target.kind = wem::TrackTarget::Kind::Node;
        made.target.node = node;
        made.target.channel = which;
        made.valueType = type;
        return model.animChannels.add(made);
    };
    b.hipsT = channel(b.hips, wem::Channel::Translation, wem::geom::AttrType::F32x3);
    b.chestT = channel(b.chest, wem::Channel::Translation, wem::geom::AttrType::F32x3);
    b.chestR = channel(b.chest, wem::Channel::Rotation, wem::geom::AttrType::Quat);
    b.hipsV = channel(b.hips, wem::Channel::Visibility, wem::geom::AttrType::F32);
    const auto id = [&](u32 index) { return model.animChannels.channels[index].id; };
    wem::TrackSet lower;
    lower.name = "LowerBody";
    lower.channels = {id(b.hipsT)};
    model.trackSets.push_back(lower);

    const auto clip = [&](const char* name, f32 x, const Quaternion& turn, f32 alpha) {
        wem::Clip made;
        made.name = name;
        made.model = 0;
        made.duration = 1.0f;
        made.looping = true;
        wem::SubTrackContainer& body = made.containers.emplace_back();
        body.subTracks.push_back(Line(id(b.hipsT), 0, x));
        body.subTracks.push_back(Line(id(b.chestT), 0, x));
        body.subTracks.push_back(Held(id(b.chestR), turn));
        body.subTracks.push_back(Seen(id(b.hipsV), alpha));
        b.document.clips.push_back(made);
        return static_cast<u32>(b.document.clips.size() - 1);
    };
    b.walk = clip("Walk", 10.0f, Quaternion::identity(), 1.0f);
    b.attack = clip("Attack", 20.0f, QuarterTurn(), 0.0f);
    return b;
}

edit::AnimLayering Layering(const Body& b, edit::LayerTracks tracks, f32 weight) {
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(b.document, b.walk);
    edit::AnimLayer layer = edit::NewLayer(b.document, b.attack);
    layer.tracks = tracks;
    edit::SetWeightKeys(layer.weight, {edit::WeightKey{0, weight}}, edit::WeightCurve::Linear);
    layering.layers.push_back(layer);
    return layering;
}

const edit::LayerTracks kLowerBody{edit::LayerTracks::Kind::TrackSet, 0};

template <class T>
T ValueOf(const wem::Pose& pose, u32 channel) {
    T value{};
    REQUIRE(pose.channelValues[channel].size() == sizeof(T));
    std::memcpy(&value, pose.channelValues[channel].data(), sizeof(T));
    return value;
}

f32 X(const wem::Pose& pose, u32 channel) {
    return ValueOf<Vector3f>(pose, channel).x;
}

wem::Pose Sampled(const Body& b, const edit::AnimLayering& layering, u32 ms) {
    const edit::LayerMixer mixer(b.document, 0, layering);
    wem::Pose pose;
    mixer.Sample(ms, pose, false, false);
    return pose;
}

} // namespace

TEST_CASE("a layer weight reads as its curve", "[workshop][layers]") {
    CHECK(edit::LayerWeightAt(edit::DefaultWeight(), 700.0f) == Catch::Approx(1.0f));
    CHECK(edit::LayerWeightAt(wem::SubTrack{}, 700.0f) == Catch::Approx(1.0f));

    wem::SubTrack weight;
    const std::vector<edit::WeightKey> ramp{{0, 0.0f}, {1000, 1.0f}};
    edit::SetWeightKeys(weight, ramp, edit::WeightCurve::Linear);
    CHECK(edit::LayerWeightAt(weight, 250.0f) == Catch::Approx(0.25f));
    CHECK(edit::LayerWeightAt(weight, 1500.0f) == Catch::Approx(1.0f));
    // Eased: a smoothstep between the two keys, flat at both.
    edit::SetWeightKeys(weight, ramp, edit::WeightCurve::Ease);
    CHECK(edit::WeightCurveOf(weight) == edit::WeightCurve::Ease);
    CHECK(edit::LayerWeightAt(weight, 250.0f) == Catch::Approx(0.15625f));
    CHECK(edit::LayerWeightAt(weight, 500.0f) == Catch::Approx(0.5f));
    edit::SetWeightKeys(weight, ramp, edit::WeightCurve::Step);
    CHECK(edit::LayerWeightAt(weight, 999.0f) == Catch::Approx(0.0f));
    CHECK(edit::LayerWeightAt(weight, 1000.0f) == Catch::Approx(1.0f));

    // Clamped, sorted, and one key a millisecond: the last of a tie wins.
    edit::SetWeightKeys(weight, {{500, 2.0f}, {100, -1.0f}, {500, 0.75f}}, edit::WeightCurve::Linear);
    const std::vector<edit::WeightKey> keys = edit::WeightKeys(weight);
    REQUIRE(keys.size() == 2u);
    CHECK(keys[0].ms == 100u);
    CHECK(keys[0].value == Catch::Approx(0.0f));
    CHECK(keys[1].ms == 500u);
    CHECK(keys[1].value == Catch::Approx(0.75f));
}

TEST_CASE("a layer lays only the tracks it names and keys", "[workshop][layers]") {
    Body b = MakeBody();
    // The lower body's: the hips are Attack's, the chest still Walk's.
    wem::Pose pose = Sampled(b, Layering(b, kLowerBody, 1.0f), 500);
    CHECK(X(pose, b.hipsT) == Catch::Approx(10.0f));
    CHECK(X(pose, b.chestT) == Catch::Approx(5.0f));
    CHECK(edit::LaidChannels(b.document, 0, Layering(b, kLowerBody, 1.0f).layers[0]).size() == 1u);

    // Half way, in a straight line.
    pose = Sampled(b, Layering(b, kLowerBody, 0.5f), 500);
    CHECK(X(pose, b.hipsT) == Catch::Approx(7.5f));

    // Every track, and a track Attack does not key left to Walk.
    pose = Sampled(b, Layering(b, edit::LayerTracks{}, 1.0f), 500);
    CHECK(X(pose, b.chestT) == Catch::Approx(10.0f));
    b.document.clips[b.attack].containers[0].subTracks.erase(
        b.document.clips[b.attack].containers[0].subTracks.begin() + 1);
    pose = Sampled(b, Layering(b, edit::LayerTracks{}, 1.0f), 500);
    CHECK(X(pose, b.chestT) == Catch::Approx(5.0f));
    CHECK(X(pose, b.hipsT) == Catch::Approx(10.0f));

    // Off, it lays nothing.
    edit::AnimLayering off = Layering(b, edit::LayerTracks{}, 1.0f);
    off.layers[0].enabled = false;
    CHECK(X(Sampled(b, off, 500), b.hipsT) == Catch::Approx(5.0f));
}

TEST_CASE("a bar plays its clip from where it starts and repeats or holds to its end", "[workshop][layers]") {
    const Body b = MakeBody();
    edit::AnimLayering layering = Layering(b, kLowerBody, 1.0f);
    layering.main.bar.lengthMs = 2000;
    edit::LayerBar& bar = layering.layers[0].bar;
    bar.startMs = 400;
    // Before its start, Walk's; after, Attack's own time.
    CHECK(X(Sampled(b, layering, 200), b.hipsT) == Catch::Approx(2.0f));
    CHECK(X(Sampled(b, layering, 600), b.hipsT) == Catch::Approx(4.0f));
    // One cycle, then nothing: Walk's second cycle shows through.
    CHECK(X(Sampled(b, layering, 1600), b.hipsT) == Catch::Approx(6.0f));
    // A longer bar holds its last frame, or starts again.
    bar.lengthMs = 1500;
    bar.repeat = false;
    CHECK(X(Sampled(b, layering, 1600), b.hipsT) == Catch::Approx(20.0f));
    bar.repeat = true;
    CHECK(X(Sampled(b, layering, 1600), b.hipsT) == Catch::Approx(4.0f));
    // A cycle's last instant is the clip's last frame.
    CHECK(X(Sampled(b, layering, 1400), b.hipsT) == Catch::Approx(20.0f));
    // The main holds the same way, and past its bar is the rest.
    CHECK(X(Sampled(b, layering, 1300), b.chestT) == Catch::Approx(3.0f));
    layering.main.bar.repeat = false;
    CHECK(X(Sampled(b, layering, 1300), b.chestT) == Catch::Approx(10.0f));
    layering.main.bar.lengthMs = 0;
    CHECK(X(Sampled(b, layering, 1300), b.chestT) == Catch::Approx(0.0f));
    // The output reaches the last bar's end until it is given a length.
    CHECK(edit::LayeringMs(b.document, layering) == 1900u);
    layering.lengthMs = 1200;
    CHECK(edit::LayeringMs(b.document, layering) == 1200u);
    // A negative start begins it part way in.
    bar.startMs = -250;
    bar.lengthMs = 0;
    CHECK(X(Sampled(b, layering, 0), b.hipsT) == Catch::Approx(5.0f));
}

TEST_CASE("a bar rescales reverses and blends its clip", "[workshop][layers]") {
    const Body b = MakeBody();
    edit::AnimLayering layering = Layering(b, kLowerBody, 1.0f);
    edit::LayerBar& bar = layering.layers[0].bar;
    // Twice as long, half as fast.
    bar.scale = 2.0f;
    CHECK(edit::BarMs(bar, 1000) == 2000u);
    CHECK(X(Sampled(b, layering, 500), b.hipsT) == Catch::Approx(5.0f));
    // Backwards.
    bar.scale = 1.0f;
    bar.reversed = true;
    CHECK(X(Sampled(b, layering, 250), b.hipsT) == Catch::Approx(15.0f));
    // Where a key of the clip is reached, cycle after cycle, either way.
    edit::LayerBar placed;
    placed.startMs = 100;
    placed.lengthMs = 2000;
    const std::vector<f64> forward = edit::BarTimesOf(placed, 1000, 250.0, 5000);
    REQUIRE(forward.size() == 2u);
    CHECK(forward[0] == Catch::Approx(350.0));
    CHECK(forward[1] == Catch::Approx(1350.0));
    placed.reversed = true;
    const std::vector<f64> backward = edit::BarTimesOf(placed, 1000, 250.0, 5000);
    REQUIRE(backward.size() == 2u);
    CHECK(backward[0] == Catch::Approx(850.0));
    // A key at the clip's start is not reached again at the bar's very end.
    placed.reversed = false;
    CHECK(edit::BarTimesOf(placed, 1000, 0.0, 5000).size() == 2u);
    // Blended in: half way up at half the blend, eased.
    bar.reversed = false;
    bar.blendInMs = 200;
    CHECK(edit::BarBlendAt(bar, 1000, 100.0) == Catch::Approx(0.5f));
    CHECK(edit::BarBlendAt(bar, 1000, 50.0) == Catch::Approx(0.15625f));
    CHECK(X(Sampled(b, layering, 100), b.hipsT) == Catch::Approx(1.5f));
    bar.blendOutMs = 400;
    CHECK(edit::BarBlendAt(bar, 1000, 800.0) == Catch::Approx(0.5f));
    CHECK(edit::LayerStrengthAt(b.document, layering.layers[0], 1100.0) == Catch::Approx(0.0f));
}

TEST_CASE("a rotation lays along the short arc and a visibility switches at one half", "[workshop][layers]") {
    const Body b = MakeBody();
    wem::Pose pose = Sampled(b, Layering(b, edit::LayerTracks{}, 0.5f), 500);
    const Quaternion half = ValueOf<Quaternion>(pose, b.chestR);
    const Quaternion want = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 3.14159265f * 0.25f);
    CHECK(std::fabs(std::fabs(half.dot(want)) - 1.0f) < 1e-4f);
    CHECK(ValueOf<f32>(pose, b.hipsV) == Catch::Approx(0.0f));
    pose = Sampled(b, Layering(b, edit::LayerTracks{}, 0.4f), 500);
    CHECK(ValueOf<f32>(pose, b.hipsV) == Catch::Approx(1.0f));
}

TEST_CASE("the bake plays what the layers show", "[workshop][layers]") {
    Body b = MakeBody();
    b.document.clips[b.walk].events.push_back(wem::ClipEvent{0.1f, b.hips, "FSTP", 0});
    b.document.clips[b.attack].events.push_back(wem::ClipEvent{0.1f, b.chest, "SWNG", 0});
    b.document.clips[b.attack].events.push_back(wem::ClipEvent{0.9f, b.chest, "SWNG", 1});
    edit::AnimLayering layering = Layering(b, edit::LayerTracks{}, 1.0f);
    layering.lengthMs = 1000;
    edit::AnimLayer& layer = layering.layers[0];
    layer.bar.startMs = 200;
    // Faded in over 0.4 s, eased, and out again at the end.
    edit::SetWeightKeys(layer.weight, {{200, 0.0f}, {600, 1.0f}, {900, 1.0f}, {1000, 0.2f}},
                        edit::WeightCurve::Ease);
    CHECK(edit::LayerBakeRefusal(b.document, 0, layering, "") != nullptr);
    REQUIRE(edit::LayerBakeRefusal(b.document, 0, layering, "Walk Attack") == nullptr);

    const usize before = b.document.clips.size();
    const edit::ClipAddEdit made = edit::BakeLayers(b.document, 0, layering, "Walk Attack");
    REQUIRE_FALSE(made.empty());
    REQUIRE(b.document.clips.size() == before + 1);
    const u32 baked = static_cast<u32>(before);
    const wem::Clip& clip = b.document.clips[baked];
    CHECK(clip.name == "Walk Attack");
    CHECK(clip.duration == Catch::Approx(1.0f));
    CHECK(clip.containers.size() == 1u);
    CHECK(clip.containers[0].subTracks.size() == 4u);

    // The baked clip alone against the layers, every 10 ms.
    const wem::Animator animator(b.document, 0);
    for (u32 ms = 0; ms <= 1000; ms += 10) {
        INFO("at " << ms);
        const wem::Pose want = Sampled(b, layering, ms);
        wem::Mix alone;
        alone.globals = false;
        alone.plays.push_back(wem::Play{baked, static_cast<f32>(ms) / 1000.0f, 1.0f, false});
        wem::Pose have;
        animator.sample(alone, have);
        CHECK(std::fabs(X(want, b.hipsT) - X(have, b.hipsT)) < 0.02f);
        CHECK(std::fabs(X(want, b.chestT) - X(have, b.chestT)) < 0.02f);
        CHECK(std::fabs(ValueOf<Quaternion>(want, b.chestR).dot(ValueOf<Quaternion>(have, b.chestR))) > 0.9999f);
        CHECK(ValueOf<f32>(want, b.hipsV) == ValueOf<f32>(have, b.hipsV));
    }

    // Walk's event, and Attack's where it weighs at least a half: at 300 it
    // weighs under one, at 1100 it is past the end.
    REQUIRE(clip.events.size() == 1u);
    CHECK(clip.events[0].name == "FSTP");
    layer.bar.startMs = 0;
    edit::SetWeightKeys(layer.weight, {{0, 1.0f}}, edit::WeightCurve::Linear);
    const edit::ClipAddEdit again = edit::BakeLayers(b.document, 0, layering, "Walk Attack 2");
    REQUIRE_FALSE(again.empty());
    const std::vector<wem::ClipEvent>& events = b.document.clips.back().events;
    REQUIRE(events.size() == 3u);
    CHECK(events[0].time == Catch::Approx(0.1f));
    CHECK(events[2].name == "SWNG");
    CHECK(events[2].value == 1u);
}

TEST_CASE("a layering finds its clips again after they renumber", "[workshop][layers]") {
    Body b = MakeBody();
    edit::AnimLayering layering = Layering(b, kLowerBody, 1.0f);
    b.document.clips.erase(b.document.clips.begin());
    edit::ResolveLayering(b.document, 0, layering);
    CHECK(layering.main.clip == wem::kInvalidIndex);
    CHECK(layering.layers[0].clip == 0u);
    CHECK(edit::LayerBakeRefusal(b.document, 0, layering, "x") != nullptr);
}

namespace {

/// Two arms a mirror pairs by name; Idle holds both still, Wave moves the
/// left alone: up the Y axis and turned about X.
struct Arms {
    wem::Document document;
    u32 leftT = 0, rightT = 0, leftR = 0, rightR = 0;
    u32 idle = 0, wave = 0;
};

Arms MakeArms() {
    Arms a;
    a.document.declare(wem::ProfileId::Wc3Reforged);
    a.document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = a.document.models.emplace_back();
    for (const char* name : {"Arm_L", "Arm_R"}) {
        wem::Node node;
        node.name = name;
        node.kind = wem::NodeKind::Bone;
        model.nodes.add(node);
    }
    const auto channel = [&](u32 node, wem::Channel which, wem::geom::AttrType type) {
        wem::AnimChannel made;
        made.id = model.animChannels.nextFreeId();
        made.target.kind = wem::TrackTarget::Kind::Node;
        made.target.node = node;
        made.target.channel = which;
        made.valueType = type;
        return model.animChannels.add(made);
    };
    a.leftT = channel(0, wem::Channel::Translation, wem::geom::AttrType::F32x3);
    a.rightT = channel(1, wem::Channel::Translation, wem::geom::AttrType::F32x3);
    a.leftR = channel(0, wem::Channel::Rotation, wem::geom::AttrType::Quat);
    a.rightR = channel(1, wem::Channel::Rotation, wem::geom::AttrType::Quat);
    const auto id = [&](u32 index) { return model.animChannels.channels[index].id; };
    const auto still = [&](u32 channel, const Vector3f& v) {
        wem::SubTrack track;
        track.channel = id(channel);
        track.times = {0.0f, 1.0f};
        Append(track.values, v);
        Append(track.values, v);
        return track;
    };
    const auto clip = [&](const char* name) {
        wem::Clip made;
        made.name = name;
        made.model = 0;
        made.duration = 1.0f;
        made.looping = true;
        made.containers.emplace_back();
        a.document.clips.push_back(made);
        return static_cast<u32>(a.document.clips.size() - 1);
    };
    a.idle = clip("Idle");
    for (const u32 c : {a.leftT, a.rightT})
        a.document.clips[a.idle].containers[0].subTracks.push_back(still(c, Vector3f{0, 0, 0}));
    for (const u32 c : {a.leftR, a.rightR})
        a.document.clips[a.idle].containers[0].subTracks.push_back(Held(id(c), Quaternion::identity()));
    a.wave = clip("Wave");
    a.document.clips[a.wave].containers[0].subTracks.push_back(still(a.leftT, Vector3f{1, 5, 2}));
    a.document.clips[a.wave].containers[0].subTracks.push_back(
        Held(id(a.leftR), Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 3.14159265f * 0.5f)));
    return a;
}

} // namespace

TEST_CASE("a mirrored bar lays each node's motion on its mirror", "[workshop][layers]") {
    const Arms a = MakeArms();
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(a.document, a.idle);
    layering.layers.push_back(edit::NewLayer(a.document, a.wave));
    const auto sampled = [&](u32 ms) {
        const edit::LayerMixer mixer(a.document, 0, layering);
        wem::Pose pose;
        mixer.Sample(ms, pose, false, false);
        return pose;
    };
    // As it is: the left arm waves.
    wem::Pose pose = sampled(500);
    CHECK(ValueOf<Vector3f>(pose, a.leftT).y == Catch::Approx(5.0f));
    CHECK(ValueOf<Vector3f>(pose, a.rightT).y == Catch::Approx(0.0f));

    // Mirrored across Y: the right arm waves, reflected, and the left is still.
    layering.layers[0].bar.mirrored = true;
    const std::vector<edit::LaidChannel> laid = edit::LaidChannels(a.document, 0, layering.layers[0]);
    REQUIRE(laid.size() == 2u);
    CHECK(laid[0].channel == a.rightT);
    CHECK(laid[0].source == a.leftT);
    pose = sampled(500);
    const Vector3f right = ValueOf<Vector3f>(pose, a.rightT);
    CHECK(right.x == Catch::Approx(1.0f));
    CHECK(right.y == Catch::Approx(-5.0f));
    CHECK(right.z == Catch::Approx(2.0f));
    CHECK(ValueOf<Vector3f>(pose, a.leftT).y == Catch::Approx(0.0f));
    const Quaternion turned = ValueOf<Quaternion>(pose, a.rightR);
    const Quaternion want = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, -3.14159265f * 0.5f);
    CHECK(std::fabs(std::fabs(turned.dot(want)) - 1.0f) < 1e-4f);
    CHECK(std::fabs(std::fabs(ValueOf<Quaternion>(pose, a.leftR).w) - 1.0f) < 1e-4f);

    // The main mirrors whole.
    layering.layers.clear();
    layering.main = edit::NewLayer(a.document, a.wave);
    layering.main.bar.mirrored = true;
    pose = sampled(500);
    CHECK(ValueOf<Vector3f>(pose, a.rightT).y == Catch::Approx(-5.0f));
}

TEST_CASE("Sequences' Mirror mirrors several clips as one undoable edit", "[workshop][layers]") {
    Arms a = MakeArms();
    const wem::Document before = a.document;
    const std::vector<u32> both{a.idle, a.wave};
    const edit::AnimEdit mirrored = edit::MirrorClips(a.document, 0, both, wem::skinning::MirrorAxis::Y);
    REQUIRE_FALSE(mirrored.empty());
    // The wave's left arm is the right's now, reflected across Y.
    const u32 right = a.document.models[0].animChannels.channels[a.rightT].id;
    const wem::SubTrack* track = a.document.clips[a.wave].containers[0].find(right);
    REQUIRE(track);
    Vector3f v;
    std::memcpy(&v, track->values.data(), sizeof(v));
    CHECK(v.x == Catch::Approx(1.0f));
    CHECK(v.y == Catch::Approx(-5.0f));
    CHECK(v.z == Catch::Approx(2.0f));
    edit::Undo(a.document, mirrored, 0);
    CHECK(wem::SameReflected(a.document, before));
    edit::Redo(a.document, mirrored, 0);
    CHECK(a.document.clips[a.wave].containers[0].find(right));
}

TEST_CASE("the bake plays a rescaled reversed repeated bar", "[workshop][layers]") {
    Body b = MakeBody();
    edit::AnimLayering layering = Layering(b, edit::LayerTracks{}, 1.0f);
    layering.main.bar.lengthMs = 1600;
    edit::LayerBar& bar = layering.layers[0].bar;
    bar.startMs = 150;
    bar.scale = 0.6f;
    bar.reversed = true;
    bar.lengthMs = 1300;
    bar.blendInMs = 120;
    bar.blendOutMs = 200;
    REQUIRE(edit::LayeringMs(b.document, layering) == 1600u);
    const edit::ClipAddEdit made = edit::BakeLayers(b.document, 0, layering, "Walk Attack");
    REQUIRE_FALSE(made.empty());
    const u32 baked = static_cast<u32>(b.document.clips.size() - 1);
    const wem::Animator animator(b.document, 0);
    for (u32 ms = 0; ms <= 1600; ms += 10) {
        INFO("at " << ms);
        const wem::Pose want = Sampled(b, layering, ms);
        wem::Mix alone;
        alone.globals = false;
        alone.plays.push_back(wem::Play{baked, static_cast<f32>(ms) / 1000.0f, 1.0f, false});
        wem::Pose have;
        animator.sample(alone, have);
        CHECK(std::fabs(X(want, b.hipsT) - X(have, b.hipsT)) < 0.02f);
        CHECK(std::fabs(X(want, b.chestT) - X(have, b.chestT)) < 0.02f);
        CHECK(ValueOf<f32>(want, b.hipsV) == ValueOf<f32>(have, b.hipsV));
    }
}

TEST_CASE("a bar of any length draws and lays no more than ten minutes", "[workshop][layers]") {
    Body b = MakeBody();
    edit::AnimLayering layering = Layering(b, edit::LayerTracks{}, 1.0f);
    layering.layers[0].bar.lengthMs = 1000000000;
    layering.layers[0].bar.repeat = true;
    CHECK(edit::LayeringMs(b.document, layering) == edit::kLongestClipMs);
    layering.lengthMs = 4000000000u;
    CHECK(edit::LayeringMs(b.document, layering) == edit::kLongestClipMs);
    // A main longer than that keeps its length.
    b.document.clips[b.walk].duration = 900.0f;
    CHECK(edit::LayeringMs(b.document, layering) == 900000u);

    // In sight: 400 pixels over two seconds, a repeat every 100 ms.
    const tools::clipbars::View view{100.0f, 500.0f, 5000.0, 7000.0};
    const std::vector<f64> ends = tools::clipbars::CycleEnds(view, 50.0, 1e9, 100.0);
    REQUIRE(ends.size() == 20u);
    CHECK(ends.front() == 5050.0);
    CHECK(ends.back() == 6950.0);
    // Inside the bar alone, its own end not among them.
    CHECK(tools::clipbars::CycleEnds(view, 5000.0, 5300.0, 100.0) == std::vector<f64>{5100.0, 5200.0});
    // Too close to tell apart, and no cycle at all.
    CHECK(tools::clipbars::CycleEnds(view, 0.0, 1e9, 10.0).empty());
    CHECK(tools::clipbars::CycleEnds(view, 0.0, 1e9, 0.0).empty());
    // A ruler over any span keeps its labels apart.
    const tools::clipbars::View wide{0.0f, 400.0f, 0.0, 1e9};
    CHECK(tools::clipbars::MajorStepMs(wide, 60.0f) >= 1e9 * 60.0 / 400.0);
}

// ---- Constraints -------------------------------------------------------------------

namespace {

/// A hand, a spear a Link hands to it, and a charm a Position keeps on it; all
/// roots. The Link is off until a clip keys it on. Walk moves the hand along X
/// and keys no Link; Throw moves it along Y and turns the Link on at 0.4 s.
struct Thrower {
    wem::Document document;
    u32 hand = 0, spear = 1, charm = 2;
    u32 walk = 0, throwing = 0;
};

Thrower MakeThrower() {
    Thrower t;
    t.document.declare(wem::ProfileId::Wc3Reforged);
    t.document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = t.document.models.emplace_back();
    const std::pair<const char*, Vector3f> bones[] = {{"hand", {3, 0, 0}}, {"spear", {0, 0, 5}}, {"charm", {0, 0, 9}}};
    for (const auto& [name, pivot] : bones) {
        wem::Node node;
        node.name = name;
        node.kind = wem::NodeKind::Bone;
        node.pivot = pivot;
        model.nodes.add(node);
    }
    const auto channel = [&](u32 node, wem::Channel which, wem::geom::AttrType type, u32 sub) {
        wem::AnimChannel made;
        made.id = model.animChannels.nextFreeId();
        made.target.kind = wem::TrackTarget::Kind::Node;
        made.target.node = node;
        made.target.channel = which;
        made.target.sub = sub;
        made.valueType = type;
        return model.animChannels.add(made);
    };
    const u32 handT = channel(t.hand, wem::Channel::Translation, wem::geom::AttrType::F32x3, 0);
    const u32 enabled =
        channel(t.spear, wem::Channel::StageSourceEnabled, wem::geom::AttrType::F32, wem::StageSub(1, 1));

    wem::PoseStage link;
    link.id = 1;
    link.name = "spear in hand";
    link.kind = wem::StageKind::Link;
    link.driven = {t.spear};
    link.sources = {wem::StageSource{1, t.hand, 0.0f}};
    model.poseStages.push_back(link);
    wem::PoseStage position;
    position.id = 2;
    position.name = "charm on hand";
    position.kind = wem::StageKind::Position;
    position.driven = {t.charm};
    position.sources = {wem::StageSource{1, t.hand, 1.0f}};
    model.poseStages.push_back(position);

    const auto clip = [&](const char* name, const Vector3f& to) {
        wem::Clip made;
        made.name = name;
        made.model = 0;
        made.duration = 1.0f;
        made.looping = true;
        wem::SubTrack hand;
        hand.channel = handT;
        hand.times = {0.0f, 1.0f};
        Append(hand.values, Vector3f{0, 0, 0});
        Append(hand.values, to);
        made.containers.emplace_back().subTracks.push_back(hand);
        t.document.clips.push_back(made);
        return static_cast<u32>(t.document.clips.size() - 1);
    };
    t.walk = clip("Walk", Vector3f{10, 0, 0});
    t.throwing = clip("Throw", Vector3f{0, 20, 0});
    wem::SubTrack on;
    on.channel = enabled;
    on.interp = wem::Interpolation::Step;
    on.times = {0.0f, 0.4f};
    Append(on.values, 0.0f);
    Append(on.values, 1.0f);
    t.document.clips[t.throwing].containers[0].subTracks.push_back(on);
    return t;
}

Vector3f At(const edit::NodePose& pose, u32 node) {
    const Matrix44f& frame = pose.frame[node];
    return Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
}

/// The farthest @p node ever stands in the tool's view from where the baked
/// animation plays it, every 10 ms of the output. The view is posed frame by
/// frame with what it keeps between frames, and again with nothing kept, back
/// from the end: both show the same.
f32 ShownOffBaked(Thrower& t, const edit::AnimLayering& layering, u32 node) {
    const u32 length = edit::LayeringMs(t.document, layering);
    std::vector<Vector3f> shown;
    edit::LayerPoseCache kept;
    kept.Match(1, 0, layering);
    for (u32 ms = 0; ms <= length; ms += 10)
        shown.push_back(At(edit::PoseLayers(t.document, 0, layering, ms, &kept), node));
    f32 parted = 0.0f;
    for (u32 ms = length - length % 10;; ms -= 10) {
        parted = std::max(parted, (At(edit::PoseLayers(t.document, 0, layering, ms), node) - shown[ms / 10]).length());
        if (ms == 0)
            break;
    }
    CHECK(parted < 1e-4f);
    REQUIRE_FALSE(edit::BakeLayers(t.document, 0, layering, "Baked").empty());
    const u32 baked = static_cast<u32>(t.document.clips.size() - 1);
    f32 worst = 0.0f;
    for (u32 ms = 0; ms <= length; ms += 10) {
        const edit::NodePose played = edit::PoseNodes(t.document, 0, edit::PoseTime{baked, ms, static_cast<i32>(ms)});
        worst = std::max(worst, (At(played, node) - shown[ms / 10]).length());
    }
    t.document.clips.pop_back();
    return worst;
}

} // namespace

TEST_CASE("a Link a layer turns on leaves its node where the layers have it", "[workshop][layers]") {
    Thrower t = MakeThrower();
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(t.document, t.walk);
    layering.main.bar.lengthMs = 2000;
    edit::AnimLayer thrown = edit::NewLayer(t.document, t.throwing);
    thrown.bar.startMs = 200;
    layering.layers.push_back(thrown);
    // Throw turns the Link on 0.4 s into it, 0.6 s into the output: the spear
    // stays where it stood and rides the hand from there, not from its rest.
    const auto spear = [&](u32 ms) { return At(edit::PoseLayers(t.document, 0, layering, ms), t.spear); };
    CHECK((spear(500) - Vector3f{0, 0, 5}).length() < 1e-3f);
    CHECK((spear(600) - Vector3f{0, 0, 5}).length() < 1e-3f);
    CHECK((spear(900) - Vector3f{0, 6, 5}).length() < 1e-3f);
    CHECK(ShownOffBaked(t, layering, t.spear) < 0.05f);
    CHECK(ShownOffBaked(t, layering, t.charm) < 0.05f);
}

TEST_CASE("a Link the main turns on reads its carriers where the layers have them", "[workshop][layers]") {
    Thrower t = MakeThrower();
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(t.document, t.throwing);
    layering.layers.push_back(edit::NewLayer(t.document, t.walk));
    // The switch is Throw's, at 0.4 s, and the hand is Walk's: 4 along X then.
    const edit::NodePose pose = edit::PoseLayers(t.document, 0, layering, 900);
    CHECK((At(pose, t.spear) - Vector3f{5, 0, 5}).length() < 1e-3f);
    CHECK(ShownOffBaked(t, layering, t.spear) < 0.05f);
}

TEST_CASE("a Link plays as it bakes under a bar that blends, rescales, reverses and repeats", "[workshop][layers]") {
    Thrower t = MakeThrower();
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(t.document, t.walk);
    layering.main.bar.lengthMs = 3000;
    edit::AnimLayer thrown = edit::NewLayer(t.document, t.throwing);
    thrown.bar.startMs = 150;
    thrown.bar.blendInMs = 300;
    thrown.bar.blendOutMs = 250;
    edit::SetWeightKeys(thrown.weight, {{0, 1.0f}, {900, 1.0f}, {1100, 0.2f}}, edit::WeightCurve::Ease);
    layering.layers.push_back(thrown);
    SECTION("blended in and faded") {
    }
    SECTION("rescaled") {
        layering.layers[0].bar.scale = 1.7f;
    }
    SECTION("reversed") {
        layering.layers[0].bar.reversed = true;
    }
    SECTION("repeated") {
        layering.layers[0].bar.lengthMs = 2600;
        layering.layers[0].bar.scale = 0.6f;
        edit::SetWeightKeys(layering.layers[0].weight, {{0, 1.0f}}, edit::WeightCurve::Linear);
    }
    SECTION("the main's own switch, repeated") {
        layering.main = edit::NewLayer(t.document, t.throwing);
        layering.main.bar.lengthMs = 2500;
        layering.layers[0] = edit::NewLayer(t.document, t.walk);
        layering.layers[0].bar.startMs = 300;
        layering.layers[0].bar.blendInMs = 200;
    }
    CHECK(ShownOffBaked(t, layering, t.spear) < 0.05f);
    CHECK(ShownOffBaked(t, layering, t.charm) < 0.05f);
}

TEST_CASE("what a view keeps of a layering goes when the layering or the document changes", "[workshop][layers]") {
    const Thrower t = MakeThrower();
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(t.document, t.walk);
    layering.layers.push_back(edit::NewLayer(t.document, t.throwing));
    edit::LayerPoseCache kept;
    const auto posed = [&](u64 written) {
        kept.Match(written, 0, layering);
        edit::PoseLayers(t.document, 0, layering, 900, &kept);
        return !kept.carries.offsets.empty() && kept.switches.has_value();
    };
    REQUIRE(posed(1));
    // The same again keeps it; a moved bar, a weight key or a write empties it.
    kept.Match(1, 0, layering);
    CHECK_FALSE(kept.carries.offsets.empty());
    layering.layers[0].bar.startMs = 100;
    kept.Match(1, 0, layering);
    CHECK(kept.carries.offsets.empty());
    CHECK_FALSE(kept.switches.has_value());
    REQUIRE(posed(1));
    edit::SetWeightKeys(layering.layers[0].weight, {{0, 0.75f}}, edit::WeightCurve::Linear);
    kept.Match(1, 0, layering);
    CHECK(kept.carries.offsets.empty());
    REQUIRE(posed(1));
    kept.Match(2, 0, layering);
    CHECK(kept.carries.offsets.empty());
}

TEST_CASE("the layer strip maps time to the screen and snaps to edges", "[workshop][layers]") {
    namespace bars = tools::clipbars;
    bars::View view{100.0f, 1100.0f, 0.0, 1000.0};
    CHECK(bars::MsToX(view, 500.0) == Catch::Approx(600.0f));
    CHECK(bars::XToMs(view, 600.0f) == Catch::Approx(500.0));
    // A zoom keeps the time under the pointer where it is.
    const f32 before = bars::MsToX(view, 250.0);
    bars::Zoom(view, 250.0, 0.5);
    CHECK(bars::MsToX(view, 250.0) == Catch::Approx(before));
    CHECK(view.t1 - view.t0 == Catch::Approx(500.0));
    bars::Pan(view, 100.0f);
    CHECK(view.t0 == Catch::Approx(125.0 - 50.0));
    // A magnet pulls within its radius, and to the nearest edge.
    bars::View flat{0.0f, 1000.0f, 0.0, 1000.0};
    const std::vector<f64> edges{0.0, 480.0, 494.0, 1000.0};
    CHECK(bars::Magnet(flat, 490.0, edges, 8.0f).ms == Catch::Approx(494.0));
    CHECK(bars::Magnet(flat, 470.0, edges, 8.0f).ms == Catch::Approx(470.0));
    CHECK(bars::Magnet(flat, 470.0, edges, 8.0f).px < 0.0f);
    // The ruler's step leaves room for its labels.
    CHECK(bars::MajorStepMs(flat, 60.0f) == Catch::Approx(100.0));
}

TEST_CASE("removing a layer leaves the picked one picked", "[workshop][layers]") {
    edit::AnimLayering layering;
    for (const char* name : {"a", "b", "c", "d"}) {
        edit::AnimLayer layer;
        layer.name = name;
        layering.layers.push_back(layer);
    }
    const auto picked = [&](i32 at) { return layering.layers[static_cast<usize>(at)].name; };
    i32 selected = 2;
    // One above it goes: the same layer, one place up.
    edit::RemoveLayer(layering, selected, 0);
    REQUIRE(selected == 1);
    CHECK(picked(selected) == "c");
    // One below it goes: nothing moves.
    edit::RemoveLayer(layering, selected, 2);
    REQUIRE(selected == 1);
    CHECK(picked(selected) == "c");
    // Itself, and it was the last: the one over it. Then the main.
    edit::RemoveLayer(layering, selected, 1);
    REQUIRE(selected == 0);
    CHECK(picked(selected) == "b");
    // A copy lies right over the one it is of, and is the one picked.
    edit::DuplicateLayer(layering, selected, 0);
    REQUIRE(layering.layers.size() == 2);
    REQUIRE(selected == 1);
    CHECK(picked(0) == "b");
    CHECK(picked(1) == "b");
    // Moved, a layer keeps its pick; so does the one it changed places with.
    layering.layers[1].name = "copy";
    CHECK(edit::MoveLayer(layering, selected, 1, -1));
    CHECK(selected == 0);
    CHECK(picked(0) == "copy");
    CHECK(edit::MoveLayer(layering, selected, 1, -1));
    CHECK(selected == 1);
    CHECK_FALSE(edit::MoveLayer(layering, selected, 1, 1));
    CHECK_FALSE(edit::MoveLayer(layering, selected, 0, -1));
    edit::RemoveLayer(layering, selected, 1);
    edit::RemoveLayer(layering, selected, 0);
    CHECK(selected == -1);
    edit::RemoveLayer(layering, selected, 0);
    CHECK(layering.layers.empty());
}

TEST_CASE("a layering follows its animations through a rename, a deletion and their undo", "[workshop][layers]") {
    const Thrower made = MakeThrower();
    edit::EditSession session(made.document, wem::ProfileId::Wc3Reforged);
    edit::AnimLayering layering;
    layering.main = edit::NewLayer(session.Document(), made.walk);
    layering.layers.push_back(edit::NewLayer(session.Document(), made.throwing));
    edit::IndexFollower follower;
    edit::FollowLayering(follower, session, layering);
    CHECK(layering.main.clip == made.walk);

    // Renamed, the main is still the main, under its new name.
    const std::string was = layering.main.name;
    REQUIRE(session.Commit(edit::SetClipName(session.Document(), 0, made.walk, "Walk Fast")));
    edit::FollowLayering(follower, session, layering);
    CHECK(layering.main.clip == made.walk);
    CHECK(layering.main.name == "Walk Fast");
    REQUIRE(session.Undo());
    edit::FollowLayering(follower, session, layering);
    CHECK(layering.main.name == was);

    // Deleted, a layer keeps its name and nothing else takes its place; undone,
    // it is found again.
    const std::string layer = layering.layers[0].name;
    REQUIRE(session.Commit(edit::RemoveClip(session.Document(), 0, made.throwing)));
    edit::FollowLayering(follower, session, layering);
    CHECK(layering.layers[0].clip == wem::kInvalidIndex);
    CHECK(layering.layers[0].name == layer);
    REQUIRE(session.Undo());
    edit::FollowLayering(follower, session, layering);
    CHECK(layering.layers[0].clip == made.throwing);
}

TEST_CASE("the layers and the bakes step back in one order", "[workshop][layers]") {
    Thrower t = MakeThrower();
    edit::EditSession session(t.document, wem::ProfileId::Wc3Reforged);
    edit::LayersStep now;
    edit::WatchedHistory<edit::LayersStep> steps;
    const auto look = [&](u64 press = 0) { steps.Look(now, session.Clock(), press); };
    const auto follow = [&] {
        look();
        edit::FollowLayering(now.follow, session, now.layering);
        steps.Moved(now);
    };
    const auto undo = [&] {
        follow();
        if (steps.NextUndo(session.Clock()) != edit::StepOwner::Tool)
            return session.Undo();
        const bool stepped = steps.Step(now, session.Clock(), true);
        follow();
        return stepped;
    };
    const auto redo = [&] {
        follow();
        if (steps.NextRedo(session.Clock()) != edit::StepOwner::Tool)
            return session.Redo();
        const bool stepped = steps.Step(now, session.Clock(), false);
        follow();
        return stepped;
    };

    now.layering.main = edit::NewLayer(session.Document(), t.walk);
    now.layering.layers.push_back(edit::NewLayer(session.Document(), t.throwing));
    follow();
    const usize clips = session.Document().clips.size();
    REQUIRE(session.Commit(edit::BakeLayers(session.Document(), 0, now.layering, "Walk Throw")));
    follow();
    REQUIRE(session.Document().clips.size() == clips + 1);

    // One drag of the bar, over several frames.
    for (const u32 ms : {40u, 90u, 150u}) {
        now.layering.layers[0].bar.startMs = ms;
        look(5);
    }
    REQUIRE(undo());
    CHECK(now.layering.layers[0].bar.startMs == 0);
    CHECK(session.Document().clips.size() == clips + 1);
    REQUIRE(undo());
    CHECK(session.Document().clips.size() == clips);
    CHECK(now.layering.layers.size() == 1);
    REQUIRE(redo());
    CHECK(session.Document().clips.size() == clips + 1);
    CHECK(now.layering.layers[0].bar.startMs == 0);
    REQUIRE(redo());
    CHECK(now.layering.layers[0].bar.startMs == 150);
    CHECK_FALSE(redo());

    // The mirror's axis is Skin's: turning it is no step of the layers.
    now.layering.mirrorAxis = wem::skinning::MirrorAxis::X;
    look();
    REQUIRE(undo());
    CHECK(now.layering.layers[0].bar.startMs == 0);
}

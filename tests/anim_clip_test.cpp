// ============================================================================
// A6 — animations (EDIT_MODE_ANIMATIONS_DESIGN.md §7, §8, §14).
//
// New, Duplicate, Delete and every field, each through the session's journal
// and back: an undo must leave the document byte-identical under reflection,
// and a redo must bring the edit back the same. Then the numbering: a delete
// moves the timeline's clip and the `AnimSet` rows, and the export map still
// names the sequence each clip became.
//
// Device-free.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_pose.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/timeline_state.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/transition.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

template <class T>
mdx::Track<T> MakeTrack(mdx::InterpolationType interp, std::vector<u32> times, std::vector<T> keys) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

/// Stand, Walk and Attack on one timeline, a bone keyed through all three with
/// bracket keys between them, an event, and a global loop.
mdx::Model Fixture() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "a6";
    // Not the 150 a clip falls back on, so an import is told from a default.
    model.blendTime = 300;
    for (const auto& [name, start] :
         {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}, std::pair{"Attack", 4000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        sequence.moveSpeed = 270.0f;
        model.sequences.push_back(sequence);
    }
    model.globalSequences = {1500};
    mdx::Texture texture;
    texture.fileName = "textures/body.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);
    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    model.geosets.push_back(geoset);

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.node.translationTracks = MakeTrack<Vector3f>(
        mdx::InterpolationType::Hermite, {300, 1600, 2400, 3300, 4500},
        {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 5}, Vector3f{2, 2, 0},
         Vector3f{0, 0, 1}, Vector3f{0, 3, 0}, Vector3f{1, 0, 1}, Vector3f{0, 0, 2}, Vector3f{4, 0, 0},
         Vector3f{1, 1, 1}, Vector3f{0, 2, 0}, Vector3f{0, 0, 9}, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}});
    mdx::Bone spinner;
    spinner.node.name = "spinner";
    spinner.node.objectId = 1;
    spinner.node.parentId = 0;
    spinner.node.rotationTracks =
        MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {0, 1500},
                              {Quaternion{0, 0, 0, 1}, Quaternion{0, 0, 0.70710678f, 0.70710678f}});
    spinner.node.rotationTracks.globalSequenceId = 0;
    model.bones.push_back(root);
    model.bones.push_back(spinner);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 20}};

    mdx::EventObject event;
    event.node.name = "SNDxWALK";
    event.node.objectId = 2;
    event.node.parentId = 0;
    event.eventTrackTimes = {2500};
    model.eventObjects.push_back(event);
    model.pivotPoints.push_back(Vector3f{0, 0, 0});
    return model;
}

edit::EditSession Session() {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(Fixture());
    REQUIRE(result.ok());
    return edit::EditSession(std::move(*result.value), wem::ProfileId::Wc3Classic);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

/// @p command committed, undone and redone: the undo lands byte-identical on
/// the document before it, and the redo on the document after.
void RoundTrip(edit::EditSession& session, const std::function<edit::EditStep(wem::Document&)>& command) {
    const wem::Document before = session.Document();
    edit::EditStep step = command(session.Document());
    REQUIRE_FALSE(edit::Empty(step));
    const wem::Document after = session.Document();
    REQUIRE_FALSE(wem::SameReflected(before, after));
    REQUIRE(session.Commit(std::move(step)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), after));
}

/// The export's sequences, by the export map: each non-loop clip's sequence
/// carries the clip's own name.
void CheckSequenceNames(const wem::Document& document) {
    wem::MdxConverter converter;
    const wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, wem::ProfileId::Wc3Classic);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        INFO("clip " << c << " '" << document.clips[c].name << "'");
        if (edit::IsGlobalLoop(document.clips[c])) {
            CHECK(map.clipSequence[c] == wem::kInvalidIndex);
            continue;
        }
        REQUIRE(map.clipSequence[c] < exported->sequences.size());
        CHECK(exported->sequences[map.clipSequence[c]].name == document.clips[c].name);
    }
}

/// Every channel @p clip keys, read as its rule plays it at each whole
/// millisecond of it, as floats by channel.
std::map<u32, std::vector<f32>> Played(const wem::Document& document, u32 model, u32 clip) {
    const wem::Clip& source = document.clips[clip];
    std::vector<i32> times(edit::ClipMs(source) + 1);
    std::iota(times.begin(), times.end(), 0);
    std::map<u32, std::vector<f32>> out;
    for (const wem::SubTrackContainer& container : source.containers) {
        for (const wem::SubTrack& track : container.subTracks) {
            const wem::AnimChannel* channel = document.models[model].animChannels.find(track.channel);
            REQUIRE(channel);
            const std::vector<u8> fallback(wem::geom::AttrTypeSize(channel->valueType), 0);
            const std::vector<u8> bytes =
                wem::SampleSubTrackBatch(source, track, channel->valueType, times, fallback);
            std::vector<f32>& floats = out[track.channel];
            floats.resize(bytes.size() / sizeof(f32));
            std::memcpy(floats.data(), bytes.data(), floats.size() * sizeof(f32));
        }
    }
    return out;
}

/// @p after at each millisecond `ms` of `[from, to]` reads what @p before read
/// at `end - ms`, but where @p skip says a held value changes there: a hold is
/// half open, `[key, next)`, so its mirror flips one millisecond apart.
void CheckMirrored(const std::map<u32, std::vector<f32>>& before, const std::map<u32, std::vector<f32>>& after,
                   u32 end, u32 from, u32 to, const std::function<bool(u32)>& skip = {}) {
    REQUIRE(before.size() == after.size());
    for (const auto& [channel, was] : before) {
        INFO("channel " << channel);
        REQUIRE(after.count(channel) == 1u);
        const std::vector<f32>& now = after.at(channel);
        REQUIRE(now.size() == was.size());
        const usize width = was.size() / (end + 1);
        for (u32 ms = from; ms <= to; ++ms) {
            if (skip && skip(ms))
                continue;
            for (usize c = 0; c < width; ++c) {
                INFO("ms " << ms << " component " << c);
                CHECK(std::abs(now[ms * width + c] - was[(end - ms) * width + c]) < 1e-4f);
            }
        }
    }
}

/// A clip @p seconds long whose only sub-track holds the root's translation from
/// key to key: @p a from 200 ms, @p b from 500.
u32 HeldClip(edit::EditSession& session, f32 seconds, const Vector3f& a, const Vector3f& b) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    REQUIRE(session.Commit(edit::AddClip(document, model, {"Held", seconds, false, true})));
    const u32 clip = static_cast<u32>(document.clips.size() - 1);
    const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], 0, edit::kTrsTranslation);
    REQUIRE(channel);
    wem::SubTrack track;
    track.channel = channel->id;
    track.interp = wem::Interpolation::Step;
    track.times = {0.2f, 0.5f};
    track.values.resize(2 * sizeof(Vector3f));
    std::memcpy(track.values.data(), &a, sizeof(Vector3f));
    std::memcpy(track.values.data() + sizeof(Vector3f), &b, sizeof(Vector3f));
    document.clips[clip].containers[0].subTracks.push_back(track);
    return clip;
}

/// A clip a second long whose root moves in a straight line from @p a at 0 to
/// @p b at its end, and whose event node fires at 0, 300 and the end.
u32 RampClip(edit::EditSession& session, const Vector3f& a, const Vector3f& b) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    REQUIRE(session.Commit(edit::AddClip(document, model, {"Ramp", 1.0f, false, true})));
    const u32 clip = static_cast<u32>(document.clips.size() - 1);
    const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], 0, edit::kTrsTranslation);
    REQUIRE(channel);
    wem::SubTrack track;
    track.channel = channel->id;
    track.interp = wem::Interpolation::Linear;
    track.times = {0.0f, 1.0f};
    track.values.resize(2 * sizeof(Vector3f));
    std::memcpy(track.values.data(), &a, sizeof(Vector3f));
    std::memcpy(track.values.data() + sizeof(Vector3f), &b, sizeof(Vector3f));
    document.clips[clip].containers[0].subTracks.push_back(track);
    for (const f32 t : {0.0f, 0.3f, 1.0f})
        document.clips[clip].events.push_back({t, 2, "", 0});
    return clip;
}

/// @p after at each millisecond of `[0, total]` reads what @p before read at
/// the same point of its pass: `ms` in `(k·end, (k+1)·end]` reads `ms - k·end`.
void CheckRepeated(const std::map<u32, std::vector<f32>>& before, const std::map<u32, std::vector<f32>>& after,
                   u32 end, u32 total) {
    REQUIRE(before.size() == after.size());
    for (const auto& [channel, was] : before) {
        INFO("channel " << channel);
        REQUIRE(after.count(channel) == 1u);
        const std::vector<f32>& now = after.at(channel);
        const usize width = was.size() / (end + 1);
        REQUIRE(now.size() == (total + 1) * width);
        for (u32 ms = 0; ms <= total; ++ms) {
            const u32 pass = ms == 0 ? 0 : (ms - 1) / end;
            for (usize c = 0; c < width; ++c) {
                INFO("ms " << ms << " component " << c);
                CHECK(std::abs(now[ms * width + c] - was[(ms - pass * end) * width + c]) < 1e-4f);
            }
        }
    }
}

} // namespace

TEST_CASE("every clip command undoes and redoes to the byte", "[anim][a6]") {
    edit::EditSession session = Session();
    const u32 model = session.ModelIndex();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    REQUIRE(walk != wem::kInvalidIndex);

    SECTION("new animation") {
        RoundTrip(session, [&](wem::Document& d) {
            return edit::AddClip(d, model, {"Dance", 2.5f, false, true});
        });
        const wem::Clip& made = document.clips.back();
        CHECK(made.name == "Dance");
        CHECK(edit::ClipMs(made) == 2500u);
        CHECK_FALSE(edit::IsGlobalLoop(made));
        REQUIRE(made.containers.size() == 1u);
        CHECK(made.containers[0].subTracks.empty());
        CHECK_FALSE(edit::OnImportedTimeline(made));
    }
    SECTION("new global loop") {
        RoundTrip(session, [&](wem::Document& d) { return edit::AddClip(d, model, {"Blink", 0.8f, true, true}); });
        CHECK(edit::IsGlobalLoop(document.clips.back()));
        CHECK(document.clips.back().native.value("globalSequenceId", -1) == -1);
    }
    SECTION("duplicate") {
        RoundTrip(session, [&](wem::Document& d) { return edit::DuplicateClip(d, model, walk, "Walk Copy"); });
        const wem::Clip& copy = document.clips.back();
        CHECK(copy.name == "Walk Copy");
        // An editor clip from the start: no window, no key outside it.
        CHECK_FALSE(edit::OnImportedTimeline(copy));
        for (const wem::SubTrack& track : copy.containers[0].subTracks)
            for (const f32 t : track.times)
                CHECK((t >= 0.0f && t <= copy.duration + 1e-6f));
        // The original is untouched.
        CHECK(edit::OnImportedTimeline(document.clips[walk]));
    }
    SECTION("delete") {
        RoundTrip(session, [&](wem::Document& d) { return edit::RemoveClip(d, model, walk); });
        CHECK(ClipNamed(document, "Walk") == wem::kInvalidIndex);
    }
    SECTION("each field") {
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipName(d, model, walk, "Walk - 2"); });
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipLooping(d, model, walk, false); });
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipMoveSpeed(d, model, walk, 190.5f); });
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipRarity(d, model, walk, 3.0f); });
        CHECK(wem::ClipMoveSpeed(document.clips[walk]) == 190.5f);
        // The properties touch no key and do not detach (§7.5).
        CHECK(edit::OnImportedTimeline(document.clips[walk]));
    }
    // EDIT_MODE_SC2_PROFILE_PLAN.md S6.4, both ways.
    SECTION("StarCraft II's sequence fields") {
        edit::Sc2SequenceFields fields = edit::Sc2FieldsOf(document.clips[walk]);
        CHECK(fields.blendInMs == 300u);
        CHECK(fields.blendOutMs == wem::kDefaultClipBlendMs);
        CHECK(fields.frequency == 100u);
        CHECK_FALSE(fields.alwaysGlobal);
        fields.alwaysGlobal = true;
        fields.globalInPreviewer = true;
        fields.blendInMs = 250;
        fields.blendOutMs = 90;
        fields.frequency = 40;
        fields.replayEnd = 3;
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipSc2Fields(d, model, walk, fields); });
        const edit::Sc2SequenceFields set = edit::Sc2FieldsOf(document.clips[walk]);
        CHECK(set.alwaysGlobal);
        CHECK(set.globalInPreviewer);
        CHECK(set.blendInMs == 250u);
        CHECK(set.blendOutMs == 90u);
        CHECK(set.frequency == 40u);
        CHECK(set.replayEnd == 3u);
        fields.alwaysGlobal = false;
        fields.globalInPreviewer = false;
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipSc2Fields(d, model, walk, fields); });
        CHECK_FALSE(edit::Sc2FieldsOf(document.clips[walk]).alwaysGlobal);
        CHECK_FALSE(edit::Sc2FieldsOf(document.clips[walk]).globalInPreviewer);
        CHECK(edit::SetClipSc2Fields(document, model, walk, fields).empty());
    }
    // S6.5: what a firing hands the game.
    SECTION("an event's fields") {
        u32 clip = wem::kInvalidIndex;
        for (u32 c = 0; c < document.clips.size() && clip == wem::kInvalidIndex; ++c)
            if (!document.clips[c].events.empty())
                clip = c;
        REQUIRE(clip != wem::kInvalidIndex);
        const wem::ClipEvent& firing = document.clips[clip].events[0];
        const edit::EventRef event{firing.node, edit::Milliseconds(firing.time)};
        std::optional<edit::EventFields> fields = edit::EventFieldsOf(document, clip, event);
        REQUIRE(fields);
        CHECK(fields->name == firing.name);
        fields->name = "Evt_Fade";
        fields->option = "Hold";
        fields->value = 7;
        fields->extra = 2;
        RoundTrip(session, [&](wem::Document& d) { return edit::SetEventFields(d, model, clip, event, *fields); });
        const wem::ClipEvent& set = document.clips[clip].events[0];
        CHECK(set.name == "Evt_Fade");
        CHECK(set.option == "Hold");
        CHECK(set.value == 7u);
        CHECK(set.extra == 2u);
        CHECK(edit::SetEventFields(document, model, clip, {event.node, event.ms + 1}, *fields).empty());
    }
    SECTION("duration, trimmed and stretched") {
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipDuration(d, model, walk, 0.6f, false); });
        CHECK(edit::ClipMs(document.clips[walk]) == 600u);
        CHECK_FALSE(edit::OnImportedTimeline(document.clips[walk]));
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipDuration(d, model, walk, 1.8f, true); });
        CHECK(edit::ClipMs(document.clips[walk]) == 1800u);
        RoundTrip(session, [&](wem::Document& d) {
            return edit::SetClipDuration(d, model, walk, 4.5f, edit::DurationMode::Repeat);
        });
        CHECK(edit::ClipMs(document.clips[walk]) == 4500u);
    }
    SECTION("reverse") {
        RoundTrip(session, [&](wem::Document& d) { return edit::ReverseClip(d, model, walk); });
        CHECK_FALSE(edit::OnImportedTimeline(document.clips[walk]));
    }
    SECTION("a duration past the longest stops there, and a longer file keeps its own") {
        const auto longest = edit::kLongestClipMs;
        for (const auto mode : {edit::DurationMode::Extend, edit::DurationMode::Stretch, edit::DurationMode::Repeat}) {
            wem::Document made = document;
            edit::PreviewDuration(made, model, walk, 1e9f, mode);
            edit::SetClipDuration(made, model, walk, 1e9f, mode);
            CHECK(edit::ClipMs(made.clips[walk]) == longest);
        }
        document.clips[walk].duration = 1200.0f;
        edit::SetClipDuration(document, model, walk, 1e9f, edit::DurationMode::Extend);
        CHECK(edit::ClipMs(document.clips[walk]) == 1200000u);
    }
    // Undoing a field puts every field back, the read rule and the bake's
    // settings among them (CLIP v4, v5).
    SECTION("a field edit keeps the read rule and the bake settings") {
        document.clips[walk].readRule = wem::ReadRule::Sc2;
        document.clips[walk].physics.emplace().preheat = 5;
        RoundTrip(session, [&](wem::Document& d) { return edit::SetClipName(d, model, walk, "Walk - 2"); });
        CHECK(document.clips[walk].readRule == wem::ReadRule::Sc2);
        REQUIRE(document.clips[walk].physics.has_value());
        CHECK(document.clips[walk].physics->preheat == 5);
    }
    SECTION("a field set to what it holds is no entry") {
        CHECK(edit::SetClipName(document, model, walk, "Walk").empty());
        CHECK(edit::SetClipDuration(document, model, walk, document.clips[walk].duration, true).empty());
    }
}

TEST_CASE("reverse plays every track backwards", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();

    SECTION("an animation on its imported window, Hermite with bracket keys") {
        const u32 walk = ClipNamed(document, "Walk");
        const auto before = Played(document, model, walk);
        const u32 end = edit::ClipMs(document.clips[walk]);
        const std::vector<wem::ClipEvent> events = document.clips[walk].events;
        REQUIRE(session.Commit(edit::ReverseClip(document, model, walk)));
        CheckMirrored(before, Played(document, model, walk), end, 0, end);
        REQUIRE(document.clips[walk].events.size() == events.size());
        for (usize e = 0; e < events.size(); ++e)
            CHECK(edit::Milliseconds(document.clips[walk].events[e].time) ==
                  end - edit::Milliseconds(events[e].time));
    }
    SECTION("a global loop whose kept window wraps") {
        const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
        REQUIRE(clips.globalLoops.size() == 1u);
        const u32 loop = clips.globalLoops.front();
        const auto before = Played(document, model, loop);
        const u32 end = edit::ClipMs(document.clips[loop]);
        REQUIRE(session.Commit(edit::ReverseClip(document, model, loop)));
        // A loop reads its end as its start, so the ends are the one frame.
        CheckMirrored(before, Played(document, model, loop), end, 1, end - 1);
    }
    SECTION("held keys hold over the mirror of their span") {
        const u32 held = HeldClip(session, 1.0f, Vector3f{1, 2, 3}, Vector3f{7, 8, 9});
        const auto before = Played(document, model, held);
        REQUIRE(session.Commit(edit::ReverseClip(document, model, held)));
        CheckMirrored(before, Played(document, model, held), 1000, 0, 1000,
                      [](u32 ms) { return ms == 800 || ms == 500; });
    }
    SECTION("held keys on a wrapping window carry the last value round") {
        const u32 held = HeldClip(session, 1.5f, Vector3f{1, 2, 3}, Vector3f{7, 8, 9});
        document.clips[held].flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
        document.clips[held].native.set("globalSequenceId", i64{1});
        const auto before = Played(document, model, held);
        REQUIRE(session.Commit(edit::ReverseClip(document, model, held)));
        CheckMirrored(before, Played(document, model, held), 1500, 1, 1499,
                      [](u32 ms) { return ms == 1300 || ms == 1000; });
    }
    SECTION("twice is the clip it was, and the key selection follows") {
        const u32 walk = ClipNamed(document, "Walk");
        REQUIRE(session.Commit(edit::ReverseClip(document, model, walk)));
        const auto once = Played(document, model, walk);
        const wem::Document reversed = document;
        const wem::SubTrack& track = document.clips[walk].containers[0].subTracks.front();
        const u32 first = edit::Milliseconds(track.times.front());
        const wem::AnimChannel* channel = document.models[model].animChannels.find(track.channel);
        REQUIRE(channel);
        // The key selection names the selected nodes' keys only.
        session.Selection().Set(channel->target.node);
        session.Timeline().clip = walk;
        session.Timeline().keys = {{track.channel, first}};
        REQUIRE(session.Commit(edit::ReverseClip(document, model, walk)));
        REQUIRE(session.Commit(edit::ReverseClip(document, model, walk)));
        CHECK(wem::SameReflected(document, reversed));
        CHECK(Played(document, model, walk) == once);
        REQUIRE(session.Undo());
        REQUIRE(session.Timeline().keys.size() == 1u);
        CHECK(session.Timeline().keys[0].ms == edit::ClipMs(document.clips[walk]) - first);
        REQUIRE(session.Undo());
        CHECK(session.Timeline().keys[0].ms == first);
    }
}

TEST_CASE("repeat plays the clip again past its old end", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();

    SECTION("an animation on its imported window, its ends keyed by the detach") {
        const u32 walk = ClipNamed(document, "Walk");
        REQUIRE(session.Commit(edit::DuplicateClip(document, model, walk, "Walk Copy")));
        const u32 copy = static_cast<u32>(document.clips.size() - 1);
        const auto before = Played(document, model, copy);
        REQUIRE(session.Commit(edit::SetClipDuration(document, model, walk, 2.5f, edit::DurationMode::Repeat)));
        CHECK(edit::ClipMs(document.clips[walk]) == 2500u);
        CheckRepeated(before, Played(document, model, walk), 1000, 2500);
    }
    SECTION("held keys on an editor clip, its ends held") {
        const u32 held = HeldClip(session, 1.0f, Vector3f{1, 2, 3}, Vector3f{7, 8, 9});
        const auto before = Played(document, model, held);
        REQUIRE(session.Commit(edit::SetClipDuration(document, model, held, 2.5f, edit::DurationMode::Repeat)));
        CheckRepeated(before, Played(document, model, held), 1000, 2500);
    }
    SECTION("ends of two values, and the events again in every pass") {
        const u32 ramp = RampClip(session, Vector3f{0, 0, 0}, Vector3f{10, 20, -30});
        const auto before = Played(document, model, ramp);
        REQUIRE(session.Commit(edit::SetClipDuration(document, model, ramp, 2.5f, edit::DurationMode::Repeat)));
        CheckRepeated(before, Played(document, model, ramp), 1000, 2500);
        // One firing where a pass's end is the next one's start.
        std::vector<u32> fired;
        for (const wem::ClipEvent& event : document.clips[ramp].events)
            fired.push_back(edit::Milliseconds(event.time));
        std::sort(fired.begin(), fired.end());
        CHECK(fired == std::vector<u32>{0, 300, 1000, 1300, 2000, 2300});
    }
    SECTION("shorter, it trims as Extend does") {
        const u32 walk = ClipNamed(document, "Walk");
        const wem::Document start = document;
        const edit::DurationEffect repeat =
            edit::PreviewDuration(document, model, walk, 0.6f, edit::DurationMode::Repeat);
        const edit::DurationEffect extend =
            edit::PreviewDuration(document, model, walk, 0.6f, edit::DurationMode::Extend);
        CHECK(repeat.erased == extend.erased);
        REQUIRE(session.Commit(edit::SetClipDuration(document, model, walk, 0.6f, edit::DurationMode::Repeat)));
        const wem::Document repeated = document;
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(document, start));
        REQUIRE(session.Commit(edit::SetClipDuration(document, model, walk, 0.6f, edit::DurationMode::Extend)));
        CHECK(wem::SameReflected(document, repeated));
    }
}

TEST_CASE("an animation's blend: the model's, 150 by default, and an edit that draws nothing", "[anim][a6]") {
    edit::EditSession session = Session();
    const u32 model = session.ModelIndex();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    REQUIRE(walk != wem::kInvalidIndex);
    CHECK(wem::ModelBlendIn(document, model) == 300u);

    SECTION("a new or duplicated Warcraft III animation takes the model's") {
        REQUIRE(session.Commit(edit::AddClip(document, model, {"Dance", 1.0f, false, true})));
        CHECK(wem::ClipBlendIn(document.clips.back()) == 300u);
        REQUIRE(session.Commit(edit::DuplicateClip(document, model, walk, "Walk Copy")));
        CHECK(wem::ClipBlendIn(document.clips.back()) == 300u);
        // A global loop is no sequence: it states none.
        REQUIRE(session.Commit(edit::AddClip(document, model, {"Blink", 0.5f, true, true})));
        CHECK(document.clips.back().native.value("blendTime", -1) == -1);
    }
    SECTION("a new StarCraft II animation takes the play default") {
        document.defaultProfile = wem::ProfileId::Sc2;
        REQUIRE(session.Commit(edit::AddClip(document, model, {"Dance", 1.0f, false, true})));
        CHECK(wem::ClipBlendIn(document.clips.back()) == wem::kDefaultClipBlendMs);
        CHECK(wem::ClipBlendOut(document.clips.back()) == wem::kDefaultClipBlendMs);
    }
    SECTION("the model's blend time sets every animation's and is exported") {
        RoundTrip(session, [&](wem::Document& d) { return edit::SetModelBlend(d, model, 450); });
        for (const wem::Clip& clip : document.clips)
            if (!edit::IsGlobalLoop(clip))
                CHECK(wem::ClipBlendIn(clip) == 450u);
        CHECK(wem::ModelBlendIn(document, model) == 450u);
        const wem::Result<mdx::Model> exported = wem::MdxConverter().toMdx(document, wem::ProfileId::Wc3Classic);
        REQUIRE(exported.ok());
        CHECK(exported->blendTime == 450u);
        // Nothing to rebuild for, and setting it again is no edit.
        CHECK(edit::DrawsNothing(edit::SetModelBlend(document, model, 500)));
        CHECK(edit::SetModelBlend(document, model, 500).empty());
    }
    SECTION("a StarCraft II blend edit draws nothing; any other field does") {
        edit::Sc2SequenceFields fields = edit::Sc2FieldsOf(document.clips[walk]);
        fields.blendInMs = 120;
        fields.blendOutMs = 80;
        const edit::AnimEdit blends = edit::SetClipSc2Fields(document, model, walk, fields);
        CHECK(blends.blendsOnly);
        CHECK(edit::BlendsOnly(blends));
        fields.replayEnd = 2;
        const edit::AnimEdit replay = edit::SetClipSc2Fields(document, model, walk, fields);
        REQUIRE_FALSE(replay.empty());
        CHECK_FALSE(replay.blendsOnly);
    }
}

TEST_CASE("a global loop cannot be duplicated", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, session.ModelIndex());
    REQUIRE(clips.globalLoops.size() == 1u);
    const usize count = document.clips.size();
    const edit::ClipAddEdit refused =
        edit::DuplicateClip(document, session.ModelIndex(), clips.globalLoops.front(), "Loop Copy");
    CHECK(refused.empty());
    CHECK(document.clips.size() == count);
    CHECK_FALSE(session.Commit(refused));
}

TEST_CASE("a new animation starts from another's pose in one undoable press", "[anim][a7]") {
    // G-A7, EDIT_MODE_READABILITY_DESIGN.md §10.8. One ClipAddEdit whose clip
    // ALREADY holds the keys: one undo takes the animation and its pose
    // together, and the channel table is the length it was, which is what lets
    // a ClipAddEdit's undo — drop the last clip — be the whole of it.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 root = 0;
    const usize channels = document.models[model].animChannels.channels.size();
    const usize clipCount = document.clips.size();
    const wem::Document before = document;
    const edit::NodePose source = edit::PoseNodes(document, model, edit::PoseTime{walk, 400, 400});

    edit::NewClip spec;
    spec.name = "Lunge";
    spec.duration = 0.8f;
    edit::ClipAddEdit add = edit::AddClipFromPose(document, model, spec, walk, 400);
    REQUIRE_FALSE(add.empty());
    REQUIRE(document.clips.size() == clipCount + 1);
    CHECK(document.models[model].animChannels.channels.size() == channels);
    // It starts where Walk was at 400.
    const u32 lunge = static_cast<u32>(document.clips.size() - 1);
    const edit::NodePose start = edit::PoseNodes(document, model, edit::PoseTime{lunge, 0, 0});
    CHECK((start.t[root] - source.t[root]).length() < 1e-5f);
    // And the edit carries the clip WITH its keys, so a redo brings both back.
    CHECK(wem::SameReflected(add.clip, document.clips[lunge]));

    REQUIRE(session.Commit(std::move(add)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(session.Document().clips.size() == clipCount + 1);
}

TEST_CASE("seeding keys only what the source animates, and never a global loop", "[anim][a7]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 walk = ClipNamed(document, "Walk");
    // The event node animates nothing: no key for it, not a key of its rest.
    u32 event = wem::kInvalidNode;
    const wem::NodeTree& tree = document.models[model].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Event)
            event = n;
    REQUIRE(event != wem::kInvalidNode);

    edit::NewClip spec;
    spec.name = "Seeded";
    edit::ClipAddEdit add = edit::AddClipFromPose(document, model, spec, walk, 400);
    REQUIRE_FALSE(add.empty());
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels) {
        if (channel.target.node != event)
            continue;
        INFO("channel " << channel.id);
        CHECK(edit::FindSubTrack(add.clip, channel.id) == nullptr);
    }

    // A loop is neither a source nor a thing to seed, and refusing touches nothing.
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    REQUIRE(clips.globalLoops.size() == 1u);
    const usize count = document.clips.size();
    CHECK(edit::AddClipFromPose(document, model, spec, clips.globalLoops.front(), 0).empty());
    edit::NewClip loop = spec;
    loop.globalLoop = true;
    CHECK(edit::AddClipFromPose(document, model, loop, walk, 400).empty());
    CHECK(document.clips.size() == count);
}

TEST_CASE("delete renumbers the timeline's clip and the anim set rows", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 walk = ClipNamed(document, "Walk");
    const u32 attack = ClipNamed(document, "Attack");
    wem::AnimSet set;
    set.name = "tags";
    set.byTag = {{1, stand}, {2, walk}, {3, attack}};
    document.animSets.push_back(set);

    SECTION("the timeline on a clip after the deleted one follows it down") {
        session.Timeline().clip = attack;
        REQUIRE(session.Commit(edit::RemoveClip(document, model, walk)));
        CHECK(session.Timeline().clip == attack - 1);
        CHECK(document.clips[session.Timeline().clip].name == "Attack");
        CHECK(session.ClipNumbering() == 1u);
        // The row that named Walk is gone; Attack's row names Attack's new index.
        REQUIRE(document.animSets[0].byTag.size() == 2u);
        CHECK(document.animSets[0].byTag[1].clip == attack - 1);
        REQUIRE(session.Undo());
        CHECK(session.Timeline().clip == attack);
        CHECK(document.animSets[0].byTag.size() == 3u);
        CHECK(session.ClipNumbering() == 2u);
    }
    SECTION("the timeline on the deleted clip moves to the next animation") {
        session.Timeline().clip = walk;
        session.Timeline().ms = 400;
        REQUIRE(session.Commit(edit::RemoveClip(document, model, walk)));
        REQUIRE(session.Timeline().clip < document.clips.size());
        CHECK(document.clips[session.Timeline().clip].name == "Attack");
        CHECK(session.Timeline().ms == 0u);
    }
    SECTION("an undone add takes the timeline off the clip it made") {
        REQUIRE(session.Commit(edit::AddClip(document, model, {"Dance", 1.0f, false, true})));
        session.Timeline().clip = static_cast<u32>(document.clips.size() - 1);
        REQUIRE(session.Undo());
        CHECK(session.Timeline().clip == wem::kInvalidIndex);
    }
}

TEST_CASE("the export map names each clip's sequence after adds and deletes", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    CheckSequenceNames(document);
    // A global loop between the animations and one after them, an animation
    // added at the end, one duplicated, one deleted from the middle.
    session.Commit(edit::AddClip(document, model, {"Blink", 0.5f, true, true}));
    session.Commit(edit::AddClip(document, model, {"Dance", 2.0f, false, true}));
    session.Commit(edit::DuplicateClip(document, model, ClipNamed(document, "Stand"), "Stand Copy"));
    session.Commit(edit::RemoveClip(document, model, ClipNamed(document, "Walk")));
    CheckSequenceNames(document);
    REQUIRE(session.Undo());
    CheckSequenceNames(document);
}

namespace {

/// @p track's keys inside @p model's sequence @p name, each by its time in the
/// window and its bytes: what that sequence plays, wherever it sits.
template <class T>
std::vector<std::pair<u32, std::vector<u8>>> WindowKeys(const mdx::Model& model, const std::string& name,
                                                        const mdx::Track<T>& track) {
    const auto sequence = std::find_if(model.sequences.begin(), model.sequences.end(),
                                       [&](const mdx::Sequence& s) { return s.name == name; });
    REQUIRE(sequence != model.sequences.end());
    std::vector<std::pair<u32, std::vector<u8>>> out;
    const usize perKey = track.timestamps.empty() ? 0 : track.keys_data.size() / track.timestamps.size();
    for (usize k = 0; k < track.timestamps.size(); ++k) {
        const u32 t = track.timestamps[k];
        if (t < sequence->intervalStart || t > sequence->intervalEnd)
            continue;
        const u8* bytes = reinterpret_cast<const u8*>(track.keys_data.data() + k * perKey);
        out.emplace_back(t - sequence->intervalStart, std::vector<u8>(bytes, bytes + perKey * sizeof(T)));
    }
    return out;
}

} // namespace

TEST_CASE("reordered animations export in the order listed, laid out afresh", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 walk = ClipNamed(document, "Walk");
    const u32 attack = ClipNamed(document, "Attack");
    wem::AnimSet set;
    set.name = "tags";
    set.byTag = {{1, stand}, {2, walk}, {3, attack}};
    document.animSets.push_back(set);
    document.models[model].testPoses.push_back({"crouch", walk, 400.0f});
    session.Timeline().clip = walk;
    wem::MdxConverter converter;

    const std::vector<u32> order{attack, stand, walk, edit::ListTimelineClips(document, model).globalLoops.at(0)};
    RoundTrip(session, [&](wem::Document& d) { return edit::EditStep(edit::ReorderClips(d, model, order)); });
    const std::vector<std::string> listed{"Attack", "Stand", "Walk"};
    std::vector<std::string> names;
    for (const u32 c : edit::ListTimelineClips(document, model).animations)
        names.push_back(document.clips[c].name);
    CHECK(names == listed);
    // What names a clip by index follows it.
    CHECK(document.clips[session.Timeline().clip].name == "Walk");
    CHECK(document.clips[document.animSets[0].byTag[1].clip].name == "Walk");
    CHECK(document.clips[document.models[model].testPoses[0].clip].name == "Walk");
    CheckSequenceNames(document);

    // The SEQS in the list's order, from 1000 ms with 1000 ms between them,
    // each playing the keys it played in the file read in: those inside its
    // window, at the same place in it.
    const wem::Result<mdx::Model> now = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(now.ok());
    REQUIRE(now->sequences.size() == listed.size());
    u32 next = 1000;
    for (usize s = 0; s < listed.size(); ++s) {
        const mdx::Sequence& sequence = now->sequences[s];
        INFO("sequence " << s);
        CHECK(sequence.name == listed[s]);
        CHECK(sequence.intervalStart == next);
        next = sequence.intervalEnd + 1000;
    }
    const mdx::Model source = Fixture();
    REQUIRE(now->bones.size() == source.bones.size());
    for (const std::string& name : listed) {
        INFO(name);
        CHECK(WindowKeys(*now, name, now->bones[0].node.translationTracks) ==
              WindowKeys(source, name, source.bones[0].node.translationTracks));
    }
    // Read back, the file lists them so again.
    const wem::Result<wem::Document> reread = converter.fromMdx(*now);
    REQUIRE(reread.ok());
    names.clear();
    for (const u32 c : edit::ListTimelineClips(*reread.value, 0).animations)
        names.push_back(reread.value->clips[c].name);
    CHECK(names == listed);

    REQUIRE(session.Undo());
    CHECK(session.Timeline().clip == walk);
    CHECK(document.animSets[0].byTag[1].clip == walk);
    CHECK(document.models[model].testPoses[0].clip == walk);
}

TEST_CASE("global loops reorder among themselves and export numbered as listed", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    REQUIRE(session.Commit(edit::AddClip(document, model, {"Blink", 0.5f, true, true})));
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    REQUIRE(clips.globalLoops.size() == 2u);
    const u32 spin = clips.globalLoops[0];
    const u32 blink = clips.globalLoops[1];
    std::vector<u32> order = clips.animations;
    order.push_back(blink);
    order.push_back(spin);
    RoundTrip(session, [&](wem::Document& d) { return edit::EditStep(edit::ReorderClips(d, model, order)); });
    // The animations kept their places; the loops traded theirs.
    const edit::TimelineClips after = edit::ListTimelineClips(document, model);
    CHECK(after.animations == clips.animations);
    CHECK(document.clips[after.globalLoops[0]].name == "Blink");

    wem::MdxConverter converter;
    const wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    // The spinner rides the loop listed second, its cycle whole.
    const mdx::Track<Quaternion>& spinner = exported->bones[1].node.rotationTracks;
    REQUIRE(spinner.globalSequenceId < exported->globalSequences.size());
    CHECK(exported->globalSequences[spinner.globalSequenceId] == 1500u);
    CHECK(spinner.timestamps.front() == 0u);
    CHECK(spinner.timestamps.back() == 1500u);
}

TEST_CASE("a reorder takes the model's whole list, and the list helpers move runs", "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    REQUIRE(clips.animations.size() == 3u);
    REQUIRE(clips.globalLoops.size() == 1u);
    const u32 a = clips.animations[0];
    const u32 b = clips.animations[1];
    const u32 c = clips.animations[2];
    const u32 loop = clips.globalLoops[0];
    CHECK(edit::ReorderClips(document, model, clips.all()).empty());
    CHECK(edit::ReorderClips(document, model, std::vector<u32>{c, b, a}).empty());
    CHECK(edit::ReorderClips(document, model, std::vector<u32>{b, a, a, loop}).empty());
    // Each kind fills its own places, however the two are interleaved.
    REQUIRE_FALSE(edit::ReorderClips(document, model, std::vector<u32>{loop, c, b, a}).empty());
    CHECK(edit::ListTimelineClips(document, model).globalLoops == clips.globalLoops);
    CHECK(document.clips[a].name == "Attack");

    const std::vector<u32> list{10, 11, 12, 13, 14};
    CHECK(edit::MovedOrder(list, std::vector<u32>{13}, 0) == std::vector<u32>{13, 10, 11, 12, 14});
    CHECK(edit::MovedOrder(list, std::vector<u32>{10, 12}, 5) == std::vector<u32>{11, 13, 14, 10, 12});
    CHECK(edit::MovedOrder(list, std::vector<u32>{11, 13}, 3) == std::vector<u32>{10, 12, 11, 13, 14});
    CHECK(edit::NudgedOrder(list, std::vector<u32>{11, 12}, -1) == std::vector<u32>{11, 12, 10, 13, 14});
    CHECK(edit::NudgedOrder(list, std::vector<u32>{10, 12}, -1) == std::vector<u32>{10, 12, 11, 13, 14});
    CHECK(edit::NudgedOrder(list, std::vector<u32>{13, 14}, 1) == list);
    CHECK(edit::NudgedOrder(list, std::vector<u32>{10, 13}, 1) == std::vector<u32>{11, 10, 12, 14, 13});
}

TEST_CASE("a new animation on the footman survives a save and a reopen", "[anim][a6][corpus]") {
    const char* path = "C:/Projects/WhiteoutLib/Corpus/MDL/war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        WARN("no footman at " << path);
        return;
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    edit::EditSession session(std::move(*imported.value), wem::ProfileId::Wc3Reforged);
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    u32 lastEnd = 0;
    for (const wem::Clip& clip : document.clips)
        lastEnd = std::max(lastEnd, static_cast<u32>(std::max<i64>(clip.native.value("intervalEnd", 0), 0)));

    // New "Test"; then Duplicate Stand, delete the original, and undo and redo both.
    REQUIRE(session.Commit(edit::AddClip(document, model, {"Test", 1.25f, false, true})));
    const u32 stand = ClipNamed(document, "Stand 1");
    REQUIRE(stand != wem::kInvalidIndex);
    REQUIRE(session.Commit(edit::DuplicateClip(document, model, stand, "Stand 1 Copy")));
    REQUIRE(session.Commit(edit::RemoveClip(document, model, stand)));
    const wem::Document edited = document;
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    REQUIRE(session.Redo());
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(document, edited));

    const wem::Result<std::vector<u8>> saved =
        converter.exportToBytes(document, wem::ProfileId::Wc3Reforged, 0);
    REQUIRE(saved.ok());
    const wem::Result<wem::Document> reopened =
        converter.importFromBytes(std::span<const u8>(saved.value->data(), saved.value->size()));
    REQUIRE(reopened.ok());
    const u32 test = ClipNamed(*reopened.value, "Test");
    REQUIRE(test != wem::kInvalidIndex);
    CHECK(edit::ClipMs(reopened->clips[test]) == 1250u);
    CHECK(reopened->clips[test].native.value("intervalStart", -1) > static_cast<i64>(lastEnd));
    CHECK(ClipNamed(*reopened.value, "Stand 1") == wem::kInvalidIndex);
    CHECK(ClipNamed(*reopened.value, "Stand 1 Copy") != wem::kInvalidIndex);
}

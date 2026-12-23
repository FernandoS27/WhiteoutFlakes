// The Effects workspace's device-free gates (EDIT_MODE_EFFECTS_PLAN.md): the
// helpers the stage, the panel and the keyed drags share.

#include "edit/anim_channels.h"
#include "edit/anim_sample.h"
#include "edit/effect_clock.h"
#include "edit/effect_edits.h"
#include "edit/effect_stage_doc.h"
#include "edit/material_preview.h"
#include "edit/sc2_effect_fields.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_approx.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

std::optional<wem::Document> Load(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok())
        return std::nullopt;
    return std::move(*imported.value);
}

std::vector<u32> ChannelsOf(const wem::Clip& clip) {
    std::vector<u32> ids;
    for (const wem::SubTrackContainer& container : clip.containers)
        for (const wem::SubTrack& track : container.subTracks)
            ids.push_back(track.channel);
    std::sort(ids.begin(), ids.end());
    return ids;
}

/// G1 for one effect under one options set: what fails, or empty.
std::string CheckStage(const wem::Document& source, u32 effect, const edit::StageOptions& options) {
    const wem::ProfileId profile = source.defaultProfile;
    const std::optional<edit::StageDocument> built = edit::BuildEffectStageDocument(source, 0, profile, effect, options);
    if (!built)
        return "no stage document";
    const wem::Document& stage = built->document;
    for (const wem::Diagnostic& entry : wem::Validate(stage, wem::ValidateLevel::Profile).all())
        if (entry.severity == wem::Severity::Error)
            return "invalid: " + entry.message;
    const wem::MdxConverter converter;
    if (!converter.toMdx(stage, profile, 800).ok())
        return "toMdx refused it";
    // The emitter's payload is the source's, a ribbon's slot aside (it is 0).
    u32 at = wem::kInvalidNode;
    for (const edit::StageDocument::Emitter& e : built->emitters)
        if (e.source == effect)
            at = e.stage;
    if (at == wem::kInvalidNode)
        return "the effect is not on the stage";
    wem::Node copied = stage.models[0].nodes.nodes[at];
    const wem::Node& original = source.models[0].nodes.nodes[effect];
    if (auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&copied.payload)) {
        const auto& from = std::get<wem::Wc3RibbonEmitterPayload>(original.payload);
        if (from.materialSlot != wem::kInvalidIndex && wem::Resolve(source.models[0], from.materialSlot, profile)) {
            if (ribbon->materialSlot != 0 || stage.models[0].materialSlots.empty() ||
                stage.models[0].materialSlots[0] != source.models[0].materialSlots[from.materialSlot])
                return "the ribbon's material is not at slot 0";
            ribbon->materialSlot = from.materialSlot;
        }
    }
    // Whole nodes, the parent and what the stage drops aside: the payload by reflection.
    wem::Node expected = original;
    expected.parent = copied.parent;
    expected.skin = {};
    expected.rig = {};
    if (!wem::SameReflected(copied, expected))
        return "the payload differs";
    // The texture table, whole and in order.
    for (u32 t = 0; t < source.textures.size(); ++t)
        if (t >= stage.textures.size() || !wem::SameReflected(stage.textures[t], source.textures[t]))
            return "texture " + std::to_string(t) + " moved";
    // Animation n keys what the model's animation n keys, of what was copied.
    std::vector<u32> kept;
    for (const wem::AnimChannel& channel : stage.models[0].animChannels.channels)
        kept.push_back(channel.id);
    std::vector<const wem::Clip*> clips;
    for (const wem::Clip& clip : source.clips)
        if (clip.model == 0)
            clips.push_back(&clip);
    if (clips.size() != stage.clips.size())
        return "the clip count differs";
    for (usize c = 0; c < clips.size(); ++c) {
        if (stage.clips[c].readRule != clips[c]->readRule || stage.clips[c].name != clips[c]->name)
            return "clip " + std::to_string(c) + " is not the model's";
        std::vector<u32> want;
        for (const u32 id : ChannelsOf(*clips[c]))
            if (std::find(kept.begin(), kept.end(), id) != kept.end())
                want.push_back(id);
        if (ChannelsOf(stage.clips[c]) != want)
            return "clip " + std::to_string(c) + " keys other tracks";
    }
    return {};
}

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

/// The plan's sample set (EDIT_MODE_EFFECTS_PLAN.md §0.4): three in the corpus,
/// which must be there, and three extracted ones, which may not.
std::vector<fs::path> Samples() {
    const fs::path corpus = CorpusRoot();
    return {corpus / "Guldan/Guldan.mdx", corpus / "arthas_portrait.mdx", corpus / "Gargoyle/Gargoyle.mdx",
            "D:/PKBs/war3.w3mod__de.w3mod_abilities/weapons/flamingarrow/flamingarrowmissile.mdx",
            "D:/PKBs/war3.w3mod__hd.w3mod_abilities/weapons/wyvernspear/wyvernspearmissile.mdx",
            "D:/PKBs/war3.w3mod__de.w3mod_abilities/spells/nightelf/moonwell/moonwelltarget.mdx"};
}

wem::SubTrack Keys(u32 channel, std::vector<f32> times) {
    wem::SubTrack track;
    track.channel = channel;
    track.interp = wem::Interpolation::Linear;
    track.times = std::move(times);
    track.values.assign(track.times.size() * sizeof(f32), 0);
    return track;
}

wem::Clip MakeClip(const char* name, f32 duration, wem::ClipFlags flags = wem::ClipFlags::None) {
    wem::Clip clip;
    clip.name = name;
    clip.model = 0;
    clip.duration = duration;
    clip.flags = flags;
    clip.containers.emplace_back();
    return clip;
}

} // namespace

TEST_CASE("ClipsKeying counts a clip once, by its window, and lists loops apart", "[effects]") {
    constexpr u32 kChannel = 7;
    wem::Document document;
    document.models.emplace_back();

    // Two keys inside, plus the next animation's bracket key past the end.
    wem::Clip stand = MakeClip("Stand", 1.0f);
    stand.containers[0].subTracks.push_back(Keys(kChannel, {0.0f, 0.5f, 2.0f}));
    // Only the previous animation's bracket key: it keys nothing of its own.
    wem::Clip walk = MakeClip("Walk", 1.0f);
    walk.containers[0].subTracks.push_back(Keys(kChannel, {-0.5f}));
    // Keys in two containers count together, once for the clip.
    wem::Clip attack = MakeClip("Attack", 2.0f);
    attack.containers[0].subTracks.push_back(Keys(kChannel, {0.25f}));
    attack.containers.emplace_back();
    attack.containers[1].subTracks.push_back(Keys(kChannel, {1.0f, 1.5f}));
    // Another channel's keys are not this one's.
    wem::Clip death = MakeClip("Death", 1.0f);
    death.containers[0].subTracks.push_back(Keys(kChannel + 1, {0.5f}));
    // A global loop: every key counts, and it is listed apart.
    wem::Clip loop = MakeClip("loop", 1.0f, wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked);
    loop.containers[0].subTracks.push_back(Keys(kChannel, {0.0f, 3.0f}));
    // Another model's clip never counts.
    wem::Clip other = MakeClip("Other", 1.0f);
    other.model = 1;
    other.containers[0].subTracks.push_back(Keys(kChannel, {0.5f}));

    document.clips = {stand, walk, attack, death, loop, other};
    const edit::ChannelKeying keying = edit::ClipsKeying(document, 0, kChannel);

    REQUIRE(keying.animations.size() == 2);
    CHECK(keying.animations[0].clip == 0);
    CHECK(keying.animations[0].keys == 2);
    CHECK(keying.animations[1].clip == 2);
    CHECK(keying.animations[1].keys == 3);
    REQUIRE(keying.loops.size() == 1);
    CHECK(keying.loops[0].clip == 4);
    CHECK(keying.loops[0].keys == 2);
    CHECK(keying.Keys() == 7);
    CHECK(keying.Keyed());
    CHECK_FALSE(edit::ClipsKeying(document, 0, 99).Keyed());
}

TEST_CASE("The stage clock steps whole milliseconds that add up to whole seconds", "[effects]") {
    for (const u32 rate : edit::kEffectTickRates) {
        i64 sum = 0;
        for (u64 i = 0; i < rate; ++i) {
            const i32 ms = edit::EffectStepMs(rate, i);
            CHECK(ms >= static_cast<i32>(1000 / rate));
            CHECK(ms <= static_cast<i32>(1000 / rate) + 1);
            sum += ms;
        }
        CHECK(sum == 1000);
        CHECK(edit::EffectTimeAfter(rate, 3 * rate) == 3000);
        CHECK(edit::EffectStepsTo(rate, 1000) == rate);
        CHECK(edit::EffectTimeAfter(rate, edit::EffectStepsTo(rate, 1234)) >= 1234);
    }
}

TEST_CASE("The stage clock caps a frame at eight steps and replays to a step", "[effects]") {
    edit::EffectClock clock;
    clock.SetRate(60);
    std::vector<i32> steps;
    clock.Owe(1.0f, steps); // a one-second stall
    CHECK(steps.size() == edit::kMaxStepsPerFrame);
    CHECK(clock.Steps() == edit::kMaxStepsPerFrame);

    // Half speed: 60 frames of 1/60 s owe half a second.
    clock.Restart();
    clock.SetSpeed(0.5f);
    steps.clear();
    for (int f = 0; f < 60; ++f)
        clock.Owe(1.0f / 60.0f, steps);
    CHECK(clock.TimeMs() >= 483);
    CHECK(clock.TimeMs() <= 500);

    // Paused, nothing is owed; Step takes one.
    clock.SetPlaying(false);
    steps.clear();
    clock.Owe(1.0f, steps);
    CHECK(steps.empty());
    const u64 before = clock.Steps();
    clock.Step();
    CHECK(clock.Steps() == before + 1);

    // A replay to step n advances exactly the first n steps.
    const std::vector<i32> replay = clock.ReplayTo(61);
    REQUIRE(replay.size() == 61);
    i64 total = 0;
    for (const i32 ms : replay)
        total += ms;
    CHECK(total == edit::EffectTimeAfter(60, 61));
    CHECK(clock.TimeMs() == total);
}

TEST_CASE("G1: every sample effect's stage document is the model's, through toMdx", "[effects][g1]") {
    u32 models = 0;
    u32 checked = 0;
    for (const fs::path& path : Samples()) {
        const std::optional<wem::Document> source = Load(path);
        if (!source) {
            if (path.string().find("Corpus") != std::string::npos)
                FAIL("missing " << path.string());
            WARN("skipped " << path.string());
            continue;
        }
        ++models;
        for (const u32 effect : edit::EffectNodes(*source, 0, source->defaultProfile)) {
            for (const edit::EffectMotion motion : {edit::EffectMotion::Still, edit::EffectMotion::Model}) {
                edit::StageOptions options;
                options.motion = motion;
                options.checker = 256.0f;
                INFO(path.filename().string() << " node " << effect << " motion " << static_cast<int>(motion));
                CHECK(CheckStage(*source, effect, options).empty());
                ++checked;
            }
        }
    }
    CHECK(models >= 3);
    CHECK(checked > 0);
}

TEST_CASE("Emit Always drops the effects' visibility", "[effects][g1]") {
    const std::optional<wem::Document> source = Load(Samples().front());
    REQUIRE(source);
    u32 tested = 0;
    for (const u32 effect : edit::EffectNodes(*source, 0, source->defaultProfile)) {
        edit::StageOptions options;
        options.emit = edit::EffectEmit::Always;
        const std::optional<edit::StageDocument> built =
            edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, effect, options);
        REQUIRE(built);
        for (const edit::StageDocument::Emitter& e : built->emitters)
            for (const wem::AnimChannel& channel : built->document.models[0].animChannels.channels)
                if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == e.stage)
                    CHECK(channel.target.channel != wem::Channel::Visibility);
        ++tested;
    }
    CHECK(tested > 0);
}

TEST_CASE("Selecting another effect changes no emitter id", "[effects][g1]") {
    const std::optional<wem::Document> source = Load(Samples().front());
    REQUIRE(source);
    const std::vector<u32> effects = edit::EffectNodes(*source, 0, source->defaultProfile);
    REQUIRE(effects.size() >= 2);
    edit::StageOptions options;
    options.show = edit::EffectShow::All;
    const auto a = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, effects[0], options);
    const auto b = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, effects[1], options);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(a->emitters.size() == b->emitters.size());
    for (usize i = 0; i < a->emitters.size(); ++i) {
        CHECK(a->emitters[i].source == b->emitters[i].source);
        CHECK(a->emitters[i].stage == b->emitters[i].stage);
    }
}

TEST_CASE("Selected shows every effect picked", "[effects][g1]") {
    const std::optional<wem::Document> source = Load(Samples().front());
    REQUIRE(source);
    const std::vector<u32> effects = edit::EffectNodes(*source, 0, source->defaultProfile);
    REQUIRE(effects.size() >= 2);
    const auto shown = [&](const std::vector<u32>& picked) {
        edit::StageOptions options;
        options.picked = picked;
        const auto built = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, effects[0], options);
        REQUIRE(built);
        std::vector<u32> sources;
        for (const edit::StageDocument::Emitter& e : built->emitters)
            sources.push_back(e.source);
        std::sort(sources.begin(), sources.end());
        return sources;
    };
    CHECK(shown({}) == std::vector<u32>{effects[0]});
    CHECK(shown({effects[0], effects[1]}) == std::vector<u32>{effects[0], effects[1]});
}

TEST_CASE("Effects that hang from different nodes cannot share a carrier", "[effects]") {
    wem::NodeTree tree;
    for (const u32 parent : {wem::kInvalidNode, 0u, 0u, 1u}) {
        wem::Node node;
        node.parent = parent;
        tree.nodes.push_back(node);
    }
    CHECK_FALSE(edit::HangApart(tree, std::vector<u32>{}));
    CHECK_FALSE(edit::HangApart(tree, std::vector<u32>{3}));
    CHECK_FALSE(edit::HangApart(tree, std::vector<u32>{1, 2}));
    CHECK(edit::HangApart(tree, std::vector<u32>{1, 3}));
}

TEST_CASE("The workspace opens on the primary effect, one under it, or the first", "[effects]") {
    const std::optional<wem::Document> source = Load(Samples().front());
    REQUIRE(source);
    const wem::ProfileId profile = source->defaultProfile;
    const std::vector<u32> effects = edit::EffectNodes(*source, 0, profile);
    REQUIRE(!effects.empty());
    CHECK(edit::ResolveEffect(*source, 0, profile, effects.back()) == effects.back());
    const u32 parent = source->models[0].nodes.nodes[effects.back()].parent;
    if (parent != wem::kInvalidNode) {
        const u32 under = edit::ResolveEffect(*source, 0, profile, parent);
        CHECK(std::find(effects.begin(), effects.end(), under) != effects.end());
        CHECK(source->models[0].nodes.nodes[under].parent == parent);
    }
    CHECK(edit::ResolveEffect(*source, 0, profile, wem::kInvalidNode) == effects.front());
}

TEST_CASE("Every corpus effect's stage document converts", "[.effect-corpus]") {
    const fs::path root = CorpusRoot();
    REQUIRE(fs::exists(root));
    u32 effects = 0;
    u32 failed = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end;
         it.increment(ec)) {
        if (!it->is_regular_file() || it->path().extension() != ".mdx")
            continue;
        const std::optional<wem::Document> source = Load(it->path());
        if (!source || source->models.empty())
            continue;
        for (const u32 effect : edit::EffectNodes(*source, 0, source->defaultProfile)) {
            ++effects;
            const std::string why = CheckStage(*source, effect, edit::StageOptions{});
            if (!why.empty()) {
                ++failed;
                std::cout << it->path().string() << " node " << effect << ": " << why << "\n";
            }
        }
    }
    std::cout << effects << " effects, " << failed << " failed\n";
    CHECK(effects > 0);
    CHECK(failed == 0);
}


TEST_CASE("The stage's checker exports the tint that makes it a checker", "[effects][g1]") {
    const std::optional<wem::Document> source = Load(Samples().front());
    REQUIRE(source);
    const std::vector<u32> effects = edit::EffectNodes(*source, 0, source->defaultProfile);
    REQUIRE(!effects.empty());
    edit::StageOptions options;
    options.checker = 256.0f;
    const std::optional<edit::StageDocument> built =
        edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, effects.front(), options);
    REQUIRE(built);
    const wem::MdxConverter converter;
    const auto exported = converter.toMdx(built->document, source->defaultProfile, 800);
    REQUIRE(exported.ok());
    const auto& mdx = *exported.value;
    INFO(mdx.geosets.size() << " geosets, " << mdx.geosetAnimations.size() << " geoset animations");
    // Two geosets of the backdrop, dark and light, each tinted by its GEOA.
    std::vector<f32> greys;
    for (const auto& animation : mdx.geosetAnimations)
        greys.push_back(animation.color.x);
    std::sort(greys.begin(), greys.end());
    REQUIRE(greys.size() == 2);
    CHECK(greys[0] == edit::kCheckerDark);
    CHECK(greys[1] == edit::kCheckerLight);
}

namespace {

/// The model's first ribbon, by tree order, in arthas_portrait (it has one).
std::optional<wem::Document> RibbonModel(u32& ribbon) {
    std::optional<wem::Document> source = Load(CorpusRoot() / "arthas_portrait.mdx");
    ribbon = wem::kInvalidNode;
    if (source)
        for (const u32 n : edit::EffectNodes(*source, 0, source->defaultProfile))
            if (source->models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3RibbonEmitter && ribbon == wem::kInvalidNode)
                ribbon = n;
    return source;
}

/// The stage loop's keys of @p channel, as floats.
std::pair<std::vector<f32>, std::vector<f32>> LoopKeys(const edit::StageDocument& stage, wem::Channel channel) {
    const wem::Clip& loop = stage.document.clips[stage.stageLoop];
    for (const wem::SubTrack& track : loop.containers[0].subTracks) {
        const wem::AnimChannel* c = stage.document.models[0].animChannels.find(track.channel);
        if (c && c->target.channel == channel) {
            std::vector<f32> values(track.values.size() / sizeof(f32));
            std::memcpy(values.data(), track.values.data(), values.size() * sizeof(f32));
            return {track.times, values};
        }
    }
    return {};
}

} // namespace

TEST_CASE("QuatFromBasis turns the axes onto the basis, as from_axis_angle does", "[effects][paths]") {
    const Quaternion q = edit::QuatFromBasis({0, 1, 0}, {-1, 0, 0}, {0, 0, 1});
    const Quaternion r = Quaternion::from_axis_angle({0, 0, 1}, 1.5707963267948966f);
    for (const Vector3f v : {Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0.3f, -0.2f, 0.9f}})
        CHECK((q.rotate_vector(v) - r.rotate_vector(v)).length() < 1e-5f);
}

TEST_CASE("Orbit's radius and period are exact, and the loop closes", "[effects][paths]") {
    u32 ribbon = 0;
    const std::optional<wem::Document> source = RibbonModel(ribbon);
    REQUIRE(source);
    REQUIRE(ribbon != wem::kInvalidNode);
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Orbit;
    options.radius = 100.0f;
    options.period = 2.0f;
    const auto built = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, ribbon, options);
    REQUIRE(built);
    REQUIRE(built->stageLoop != wem::kInvalidIndex);
    const wem::Clip& loop = built->document.clips[built->stageLoop];
    CHECK(wem::IsGlobalLoop(loop));
    CHECK(loop.duration == 2.0f);
    // After the model's clips: animation n is still the model's n.
    CHECK(built->stageLoop >= static_cast<u32>(std::count_if(source->clips.begin(), source->clips.end(),
                                                               [](const wem::Clip& c) { return c.model == 0; })));
    const auto [times, offsets] = LoopKeys(*built, wem::Channel::Translation);
    REQUIRE(times.size() == 121); // a key a step of 2 s at 60 Hz, and the closing one
    CHECK(times.front() == 0.0f);
    CHECK(times.back() == 2.0f);
    for (usize k = 0; k < times.size(); ++k) {
        const Vector3f o{offsets[k * 3], offsets[k * 3 + 1], offsets[k * 3 + 2]};
        CHECK(o.length() == Catch::Approx(100.0f).margin(1e-3));
        CHECK(o.z == 0.0f);
    }
    for (int i = 0; i < 3; ++i)
        CHECK(offsets[i] == Catch::Approx(offsets[offsets.size() - 3 + i]).margin(1e-3));
    // The stage document still goes through toMdx.
    const wem::MdxConverter converter;
    CHECK(converter.toMdx(built->document, source->defaultProfile, 800).ok());
}

TEST_CASE("Turn to travel stands the span upright on Orbit and along the arm on Swing", "[effects][paths]") {
    u32 ribbon = 0;
    const std::optional<wem::Document> source = RibbonModel(ribbon);
    REQUIRE(source);
    REQUIRE(ribbon != wem::kInvalidNode);
    for (const edit::EffectMotion motion : {edit::EffectMotion::Orbit, edit::EffectMotion::Swing}) {
        INFO("motion " << static_cast<int>(motion));
        edit::StageOptions options;
        options.motion = motion;
        options.radius = 80.0f;
        options.period = 1.0f;
        const auto built = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, ribbon, options);
        REQUIRE(built);
        const auto [times, offsets] = LoopKeys(*built, wem::Channel::Translation);
        const auto [turnTimes, turns] = LoopKeys(*built, wem::Channel::Rotation);
        REQUIRE(turnTimes.size() == times.size());
        for (usize k = 0; k < times.size(); ++k) {
            const Quaternion q{turns[k * 4], turns[k * 4 + 1], turns[k * 4 + 2], turns[k * 4 + 3]};
            const Vector3f o{offsets[k * 3], offsets[k * 3 + 1], offsets[k * 3 + 2]};
            const Vector3f span = q.rotate_vector({0, 1, 0});
            if (motion == edit::EffectMotion::Orbit) {
                CHECK(span.z == Catch::Approx(1.0f).margin(1e-4));
                CHECK(std::abs(q.rotate_vector({1, 0, 0}).dot(o)) < 1e-2f);
            } else {
                const Vector3f arm = o * (1.0f / o.length());
                CHECK(span.dot(arm) == Catch::Approx(1.0f).margin(1e-4));
            }
        }
    }
}

TEST_CASE("A Hand stroke loops from where it was let go, without a jump", "[effects][paths]") {
    u32 ribbon = 0;
    const std::optional<wem::Document> source = RibbonModel(ribbon);
    REQUIRE(source);
    REQUIRE(ribbon != wem::kInvalidNode);
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Hand;
    f32 largest = 0.0f;
    for (int i = 0; i < 30; ++i) {
        const f32 a = 0.1f * static_cast<f32>(i);
        options.stroke.push_back({40.0f * std::cos(a), 30.0f * std::sin(2.0f * a), 5.0f * a});
        if (i > 0)
            largest = std::max(largest, (options.stroke[i] - options.stroke[i - 1]).length());
    }
    const auto built = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, ribbon, options);
    REQUIRE(built);
    CHECK(built->period == Catch::Approx(0.966f)); // 58 steps at 60 Hz, in whole milliseconds
    const auto [times, offsets] = LoopKeys(*built, wem::Channel::Translation);
    REQUIRE(times.size() > 2);
    // It starts at the release point and steps no further than the stroke did.
    const Vector3f release = options.stroke.back();
    CHECK((Vector3f{offsets[0], offsets[1], offsets[2]} - release).length() < 1e-4f);
    for (usize k = 1; k < times.size(); ++k) {
        const Vector3f a{offsets[(k - 1) * 3], offsets[(k - 1) * 3 + 1], offsets[(k - 1) * 3 + 2]};
        const Vector3f b{offsets[k * 3], offsets[k * 3 + 1], offsets[k * 3 + 2]};
        CHECK((b - a).length() <= largest * 1.001f + 1e-4f);
    }
    const usize last = times.size() - 1;
    CHECK((Vector3f{offsets[last * 3], offsets[last * 3 + 1], offsets[last * 3 + 2]} - release).length() < 1e-3f);
}

TEST_CASE("How far each ribbon moves a 1/30 s, per clip", "[.ribbon-moves]") {
    for (const fs::path& path : Samples()) {
        const std::optional<wem::Document> source = Load(path);
        if (!source)
            continue;
        for (const u32 n : edit::EffectNodes(*source, 0, source->defaultProfile)) {
            if (source->models[0].nodes.nodes[n].kind != wem::NodeKind::Wc3RibbonEmitter)
                continue;
            const std::vector<u8> emits = edit::EmitsIn(*source, 0, n);
            for (u32 c = 0; c < source->clips.size(); ++c) {
                if (source->clips[c].model != 0 || wem::IsGlobalLoop(source->clips[c]))
                    continue;
                f32 most = 0.0f;
                std::optional<Vector3f> last;
                const u32 durationMs = static_cast<u32>(source->clips[c].duration * 1000.0f);
                for (u32 ms = 0; ms <= durationMs; ms += 33) {
                    edit::PoseTime when;
                    when.clip = c;
                    when.ms = ms;
                    when.globalMs = static_cast<i32>(ms);
                    const edit::NodePose pose = edit::PoseNodes(*source, 0, when, {}, false);
                    const Vector3f at{pose.frame[n].data[3][0], pose.frame[n].data[3][1], pose.frame[n].data[3][2]};
                    if (last)
                        most = std::max(most, (at - *last).length());
                    last = at;
                }
                std::cout << path.filename().string() << " node " << n << " clip " << c << " '" << source->clips[c].name
                          << "' emits " << int(emits[c]) << " most " << most << "\n";
            }
        }
    }
}

TEST_CASE("Ribbons a clip both lays and carries, under a folder", "[.ribbon-scan]") {
    const char* root = std::getenv("WDX_RIBBON_SCAN");
    if (!root)
        return;
    usize printed = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
        if (printed >= 20)
            break;
        if (!entry.is_regular_file() || entry.path().extension() != ".mdx")
            continue;
        const std::optional<wem::Document> source = Load(entry.path());
        if (!source || source->models.empty())
            continue;
        for (const u32 n : edit::EffectNodes(*source, 0, source->defaultProfile)) {
            if (source->models[0].nodes.nodes[n].kind != wem::NodeKind::Wc3RibbonEmitter)
                continue;
            const std::vector<u8> emits = edit::EmitsIn(*source, 0, n);
            const std::vector<u8> moves = edit::MovesIn(*source, 0, n);
            for (u32 c = 0; c < emits.size(); ++c)
                if (emits[c] && c < moves.size() && moves[c]) {
                    std::cout << entry.path().string() << " node " << n << " clip '" << source->clips[c].name << "'\n";
                    ++printed;
                    break;
                }
        }
    }
}

TEST_CASE("The host sampler carries the emitter along its path", "[effects][paths]") {
    u32 ribbon = 0;
    const std::optional<wem::Document> source = RibbonModel(ribbon);
    REQUIRE(source);
    REQUIRE(ribbon != wem::kInvalidNode);
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Orbit;
    options.radius = 100.0f;
    options.period = 2.0f;
    const auto built = edit::BuildEffectStageDocument(*source, 0, source->defaultProfile, ribbon, options);
    REQUIRE(built);
    const Vector3f pivot = built->document.models[0].nodes.nodes[built->carrier].pivot;
    for (const i32 ms : {0, 250, 700, 1500}) {
        INFO("at " << ms << " ms");
        edit::PoseTime when;
        when.clip = 0;
        when.ms = 0;
        when.globalMs = ms;
        const edit::NodePose pose = edit::PoseNodes(built->document, 0, when, {}, /*constrain=*/false);
        REQUIRE(built->carrier < pose.frame.size());
        const Vector3f at{pose.frame[built->carrier].data[3][0], pose.frame[built->carrier].data[3][1],
                          pose.frame[built->carrier].data[3][2]};
        const edit::PathPose want = edit::PathAt(options.motion, options, 100.0f, 2.0f, true, ms * 0.001f);
        CHECK((at - (pivot + want.offset)).length() < 0.5f);
    }
}

TEST_CASE("A ribbon node's rig and flags", "[.ribbon-node]") {
    u32 ribbon = 0;
    const std::optional<wem::Document> source = RibbonModel(ribbon);
    REQUIRE(source);
    const wem::NodeTree& tree = source->models[0].nodes;
    std::cout << "rig " << static_cast<int>(tree.rig) << " node " << ribbon << " flags 0x" << std::hex
              << static_cast<u32>(tree.nodes[ribbon].flags) << std::dec << " parent " << tree.nodes[ribbon].parent << "\n";
    for (u32 up = tree.nodes[ribbon].parent; up != wem::kInvalidNode && up < tree.size(); up = tree.nodes[up].parent)
        std::cout << "  up " << up << " '" << tree.nodes[up].name << "' flags 0x" << std::hex
                  << static_cast<u32>(tree.nodes[up].flags) << std::dec << "\n";
}

// ---- StarCraft II (EDIT_MODE_SC2_EFFECTS_PLAN.md X0) ----------------------------------

TEST_CASE("A PARC's stage draws its source through the source's own material", "[effects][x0]") {
    // C15: the stage remapped the shown effects' slots alone, so a named node
    // -- a copy's source, a trail -- kept the model's slot number.
    namespace m3 = ::whiteout::m3;
    m3::Model model;
    model.name = "sc2";
    for (const char* name : {"first", "second"}) {
        m3::StandardMaterial standard;
        standard.name = name;
        standard.flags = m3::MaterialFlag::GeometryVisible;
        m3::TextureLayer diffuse;
        diffuse.texturePath = std::string(name) + ".dds";
        diffuse.mapAlpha.initValue = 1.0f;
        diffuse.rgbMultiply.initValue = 1.0f;
        standard.diffuseLayer = diffuse;
        model.standardMaterials.push_back(standard);
        m3::MaterialMap entry;
        entry.materialType = m3::MaterialType::Standard;
        entry.materialIndex = static_cast<u32>(model.materialMaps.size());
        model.materialMaps.push_back(entry);
    }
    m3::Bone bone;
    bone.name = "root";
    bone.parentIndex = 0xFFFFu;
    bone.rotation.initValue = Quaternion{0, 0, 0, 1};
    bone.scale.initValue = Vector3f{1, 1, 1};
    model.bones.push_back(bone);
    m3::InitialReference reference;
    reference.matrix = Matrix44f::identity();
    model.initialReference.push_back(reference);
    m3::ParticleEmitter source;
    source.boneIndex = 0;
    source.materialIndex = 1;
    source.copyIndices = {0};
    model.particleEmitters.push_back(source);
    m3::ParticleEmitterCopy copy;
    copy.boneIndex = 0;
    model.particleEmitterCopies.push_back(copy);
    wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(imported.ok());
    const wem::Document& document = *imported.value;
    const wem::NodeTree& tree = document.models[0].nodes;
    u32 copyNode = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[n].payload); p && p->isCopy())
            copyNode = n;
    REQUIRE(copyNode != wem::kInvalidNode);
    const u32 sourceNode = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[copyNode].payload).copyOf;
    const u32 sourceSlot = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[sourceNode].payload).materialSlot;
    REQUIRE(sourceSlot == 1u);

    edit::StageOptions options;
    options.emit = edit::EffectEmit::Always;
    const std::optional<edit::StageDocument> stage =
        edit::BuildEffectStageDocument(document, 0, wem::ProfileId::Sc2, copyNode, options);
    REQUIRE(stage);
    const wem::Model& staged = stage->document.models[0];
    u32 stagedSource = wem::kInvalidNode;
    for (u32 n = 0; n < staged.nodes.size(); ++n)
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&staged.nodes.nodes[n].payload); p && !p->isCopy())
            stagedSource = n;
    REQUIRE(stagedSource != wem::kInvalidNode);
    const u32 slot = std::get<wem::Sc2ParticleEmitterPayload>(staged.nodes.nodes[stagedSource].payload).materialSlot;
    REQUIRE(slot < staged.materialSlots.size());
    CHECK(staged.materialSlots[slot] == document.models[0].materialSlots[sourceSlot]);
}

TEST_CASE("Emit Always holds a StarCraft II ribbon's Active on when a clip turns it on", "[effects][x8]") {
    m3::Model model;
    model.name = "sc2";
    m3::StandardMaterial standard;
    standard.name = "trail";
    model.standardMaterials.push_back(standard);
    m3::MaterialMap entry;
    entry.materialType = m3::MaterialType::Standard;
    model.materialMaps.push_back(entry);
    m3::Bone bone;
    bone.name = "root";
    bone.parentIndex = 0xFFFFu;
    bone.rotation.initValue = Quaternion{0, 0, 0, 1};
    bone.scale.initValue = Vector3f{1, 1, 1};
    model.bones.push_back(bone);
    m3::InitialReference reference;
    reference.matrix = Matrix44f::identity();
    model.initialReference.push_back(reference);
    model.ribbonEmitters.resize(2);
    wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(imported.ok());
    wem::Document document = *imported.value;
    wem::Model& target = document.models[0];
    std::vector<u32> ribbons;
    for (u32 n = 0; n < target.nodes.size(); ++n)
        if (std::holds_alternative<wem::Sc2RibbonEmitterPayload>(target.nodes.nodes[n].payload))
            ribbons.push_back(n);
    REQUIRE(ribbons.size() == 2);

    // The first is keyed off then on in Stand; the second only ever off.
    const u32 activeSub = wem::EmitterPropertySub(static_cast<u32>(wem::Sc2RibbonProperty::Active));
    wem::Clip stand = MakeClip("Stand", 1.0f);
    std::vector<u32> channels;
    for (usize r = 0; r < ribbons.size(); ++r) {
        std::get<wem::Sc2RibbonEmitterPayload>(target.nodes.nodes[ribbons[r]].payload).active.initValue = 0;
        wem::AnimChannel channel;
        channel.id = target.animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = ribbons[r];
        channel.target.channel = wem::Channel::EmitterProperty;
        channel.target.sub = activeSub;
        channel.valueType = wem::geom::AttrType::U32;
        channels.push_back(target.animChannels.add(channel));
        wem::SubTrack track = Keys(channels.back(), {0.0f, 0.5f});
        track.interp = wem::Interpolation::Step;
        const u32 values[2] = {0u, r == 0 ? 1u : 0u};
        track.values.assign(sizeof values, 0);
        std::memcpy(track.values.data(), values, sizeof values);
        stand.containers[0].subTracks.push_back(track);
    }
    document.clips.push_back(stand);

    for (usize r = 0; r < ribbons.size(); ++r) {
        edit::StageOptions options;
        options.emit = edit::EffectEmit::Always;
        const std::optional<edit::StageDocument> stage =
            edit::BuildEffectStageDocument(document, 0, wem::ProfileId::Sc2, ribbons[r], options);
        REQUIRE(stage);
        const wem::Model& staged = stage->document.models[0];
        for (const edit::StageDocument::Emitter& e : stage->emitters) {
            const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&staged.nodes.nodes[e.stage].payload);
            REQUIRE(ribbon);
            CHECK(ribbon->active.initValue == (r == 0 ? 1u : 0u));
            for (const wem::AnimChannel& channel : staged.animChannels.channels)
                CHECK_FALSE((channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == e.stage &&
                             channel.target.channel == wem::Channel::EmitterProperty && channel.target.sub == activeSub));
        }
    }
}

TEST_CASE("A spline ribbon's end stands on the stage where the model has it", "[effects][x8]") {
    // Every shipped one: the emitter on one bone, its end on another's child.
    // Moved under the carrier, the end read its local from the emitter's bone.
    m3::Model model;
    model.name = "sc2";
    m3::StandardMaterial standard;
    standard.name = "bolt";
    model.standardMaterials.push_back(standard);
    m3::MaterialMap entry;
    entry.materialType = m3::MaterialType::Standard;
    model.materialMaps.push_back(entry);
    const auto addBone = [&](const char* name, u16 parent, const Vector3f& local, const Vector3f& world) {
        m3::Bone bone;
        bone.name = name;
        bone.parentIndex = parent;
        bone.position.initValue = local;
        bone.rotation.initValue = Quaternion{0, 0, 0, 1};
        bone.scale.initValue = Vector3f{1, 1, 1};
        model.bones.push_back(bone);
        m3::InitialReference reference;
        reference.matrix = Matrix44f::identity();
        reference.matrix.data[3][0] = -world.x;
        reference.matrix.data[3][1] = -world.y;
        reference.matrix.data[3][2] = -world.z;
        model.initialReference.push_back(reference);
    };
    addBone("root", 0xFFFFu, {0, 0, 0}, {0, 0, 0});
    addBone("hand", 0, {-1, 0, 1}, {-1, 0, 1});
    addBone("arm", 0, {2, 0, 0}, {2, 0, 0});
    addBone("tip", 2, {0, 0, 1}, {2, 0, 1});
    m3::RibbonEmitter ribbon;
    ribbon.boneIndex = 1;
    m3::SplineRibbon spline;
    spline.boneIndex = 3;
    spline.emissionVector = {0, 0, 1};
    spline.endTangent = {0, 0, 1};
    ribbon.splineRibbons.push_back(spline);
    model.ribbonEmitters.push_back(ribbon);
    const wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(imported.ok());
    const wem::NodeTree& tree = imported.value->models[0].nodes;
    u32 effect = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (std::holds_alternative<wem::Sc2RibbonEmitterPayload>(tree.nodes[n].payload))
            effect = n;
    REQUIRE(effect != wem::kInvalidNode);
    const u32 end = std::get<wem::Sc2RibbonEmitterPayload>(tree.nodes[effect].payload).splinePoints[0].node;
    REQUIRE(end < tree.size());
    const Vector3f modelFrom = tree.worldBind(effect).translation;
    const Vector3f modelTo = tree.worldBind(end).translation;
    // The fixture is what it says: three units apart (the record's basis is
    // turned on import, so no one axis is named here).
    REQUIRE((modelTo - modelFrom).length() == Catch::Approx(3.0f));

    // Still, the default: the emitter and its end where the model has them.
    const std::optional<edit::StageDocument> stage =
        edit::BuildEffectStageDocument(*imported.value, 0, wem::ProfileId::Sc2, effect, edit::StageOptions{});
    REQUIRE(stage);
    const wem::NodeTree& staged = stage->document.models[0].nodes;
    REQUIRE(stage->emitters.size() == 1);
    const u32 stagedEffect = stage->emitters[0].stage;
    const u32 stagedEnd = std::get<wem::Sc2RibbonEmitterPayload>(staged.nodes[stagedEffect].payload).splinePoints[0].node;
    REQUIRE(stagedEnd < staged.size());
    const Vector3f from = staged.worldBind(stagedEffect).translation;
    const Vector3f to = staged.worldBind(stagedEnd).translation;
    CHECK((from - modelFrom).length() == Catch::Approx(0.0f).margin(1e-4));
    CHECK((to - modelTo).length() == Catch::Approx(0.0f).margin(1e-4));
}

TEST_CASE("G-X5: Mid off writes the Art Tools' 0.996, on gives the last time back, and past 0.9959 reads as off",
          "[effects][x0]") {
    edit::Sc2MidMemory memory;
    CHECK(edit::ToggleMid(memory, 4, 0, 0.3f, false) == edit::kMidOff);
    CHECK(edit::MidIsOff(edit::kMidOff));
    CHECK(edit::ToggleMid(memory, 4, 0, edit::kMidOff, true) == 0.3f);
    // Another lane, or a shipped system that opened off, comes back at 0.5.
    CHECK(edit::ToggleMid(memory, 4, 1, edit::kMidOff, true) == 0.5f);
    CHECK(edit::MidIsOff(0.997f));
    CHECK_FALSE(edit::MidIsOff(0.9959f));
    // A drag of a Mid that is on stays on.
    CHECK_FALSE(edit::MidIsOff(edit::MidOnTime(1.0f)));
}

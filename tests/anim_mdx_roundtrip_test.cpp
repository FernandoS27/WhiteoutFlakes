// ============================================================================
// A3 — the MDX round trip (EDIT_MODE_ANIMATIONS_DESIGN.md §1.5, §7.5, §14).
//
// An animation the editor has touched leaves the timeline it was imported
// with, and the export places it and keys its edges on its own. Every arm here
// reads the result the way the renderer does — `io::EvaluateTrack*` on what
// `toMdx` wrote, at every millisecond — because a detach that changed the
// picture would pass any test that only looked at the keys.
//
// Device-free: converters and the renderer's track arithmetic, no GPU.
// ============================================================================

#include "edit/anim_edits.h"
#include "io/mdx_animation.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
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

f32 Noise(u32 seed) {
    seed = seed * 747796405u + 2891336453u;
    seed = ((seed >> ((seed >> 28u) + 4u)) ^ seed) * 277803737u;
    return static_cast<f32>((seed >> 8) & 0xFFFF) / 32768.0f - 1.0f;
}

Vector3f NoiseVec(u32 seed, f32 scale) {
    return {Noise(seed * 3) * scale, Noise(seed * 3 + 1) * scale, Noise(seed * 3 + 2) * scale};
}

Quaternion NoiseQuat(u32 seed) {
    Quaternion q{Noise(seed * 4) * 0.5f, Noise(seed * 4 + 1) * 0.5f, Noise(seed * 4 + 2) * 0.5f, 1.0f};
    return q.normalized();
}

/// Three windows — A [0,1000], B [2000,3000], C [4000,5000] — and two bones:
/// "moving" keyed at @p times with @p interp, and "outside" keyed only outside
/// B, so B's slice of it holds bracket keys and nothing else.
mdx::Model Fixture(mdx::InterpolationType interp, const std::vector<u32>& times) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "a3";
    for (const auto& [name, start] : {std::pair{"A", 0u}, std::pair{"B", 2000u}, std::pair{"C", 4000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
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

    const bool smooth = mdx::isSmoothInterpolation(interp);
    mdx::Bone moving;
    moving.node.name = "moving";
    moving.node.objectId = 0;
    moving.node.parentId = mdx::Node::NO_PARENT;
    std::vector<Vector3f> t;
    std::vector<Vector3f> s;
    std::vector<Quaternion> r;
    for (usize k = 0; k < times.size(); ++k) {
        const u32 at = static_cast<u32>(k) * 11 + 5;
        t.push_back(NoiseVec(at, 30.0f));
        s.push_back(Vector3f{1, 1, 1} + NoiseVec(at + 1, 0.5f));
        r.push_back(NoiseQuat(at));
        if (smooth) {
            // Bezier handles are positions: put them near the value, as an
            // exporter would, so the curve is a curve and not a tangle.
            const bool bezier = interp == mdx::InterpolationType::Bezier;
            t.push_back((bezier ? t[t.size() - 1] : Vector3f{0, 0, 0}) + NoiseVec(at + 2, 10.0f));
            t.push_back((bezier ? t[t.size() - 2] : Vector3f{0, 0, 0}) + NoiseVec(at + 3, 10.0f));
            s.push_back((bezier ? s[s.size() - 1] : Vector3f{0, 0, 0}) + NoiseVec(at + 4, 0.2f));
            s.push_back((bezier ? s[s.size() - 2] : Vector3f{0, 0, 0}) + NoiseVec(at + 5, 0.2f));
            r.push_back(NoiseQuat(at + 1));
            r.push_back(NoiseQuat(at + 2));
        }
    }
    moving.node.translationTracks = MakeTrack<Vector3f>(interp, times, t);
    moving.node.scalingTracks = MakeTrack<Vector3f>(interp, times, s);
    // Rotation is kept Linear: squad's control points are derived, and the
    // detach's split of a squad span is not exact (§12).
    std::vector<Quaternion> rLinear;
    for (usize k = 0; k < times.size(); ++k)
        rLinear.push_back(NoiseQuat(static_cast<u32>(k) * 11 + 5));
    moving.node.rotationTracks = MakeTrack<Quaternion>(mdx::InterpolationType::Linear, times, rLinear);
    model.bones.push_back(moving);

    mdx::Bone outside;
    outside.node.name = "outside";
    outside.node.objectId = 1;
    outside.node.parentId = 0;
    outside.node.translationTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {1500, 3500}, {NoiseVec(90, 5), NoiseVec(91, 5)});
    model.bones.push_back(outside);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 10}};
    return model;
}

wem::Document Import(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

mdx::Model Export(const wem::Document& document) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, document.defaultProfile);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    FAIL("no clip named " << name);
    return wem::kInvalidIndex;
}

/// What the renderer shows for one bone of the export, every channel.
struct Sample {
    Vector3f t{0, 0, 0};
    Quaternion r{0, 0, 0, 1};
    Vector3f s{1, 1, 1};
};

/// The renderer's reading of @p clip's sequence in @p exported, at every
/// millisecond of it, for the bone named @p bone.
std::vector<Sample> Played(const wem::Document& document, const mdx::Model& exported, u32 clip,
                           const std::string& bone, u32 stretch = 1) {
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    REQUIRE(map.clipSequence[clip] < exported.sequences.size());
    const mdx::Sequence& sequence = exported.sequences[map.clipSequence[clip]];
    const mdx::Node* node = nullptr;
    for (const mdx::Bone& b : exported.bones)
        if (b.node.name == bone)
            node = &b.node;
    REQUIRE(node != nullptr);
    const i32 start = static_cast<i32>(sequence.intervalStart);
    const i32 end = static_cast<i32>(sequence.intervalEnd);
    std::vector<Sample> out;
    for (i32 ms = 0; ms <= end - start; ms += static_cast<i32>(stretch)) {
        Sample sample;
        sample.t = io::EvaluateTrackVec3(node->translationTracks, start + ms, start, end, Vector3f{0, 0, 0});
        sample.r = io::EvaluateTrackQuat(node->rotationTracks, start + ms, start, end, Quaternion{0, 0, 0, 1});
        sample.s = io::EvaluateTrackVec3(node->scalingTracks, start + ms, start, end, Vector3f{1, 1, 1});
        out.push_back(sample);
    }
    return out;
}

f32 Gap(const Vector3f& a, const Vector3f& b) {
    return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)});
}

f32 Gap(const Quaternion& a, const Quaternion& b) {
    const f32 sign = a.dot(b) < 0.0f ? -1.0f : 1.0f;
    return std::max({std::abs(a.x - sign * b.x), std::abs(a.y - sign * b.y), std::abs(a.z - sign * b.z),
                     std::abs(a.w - sign * b.w)});
}

/// How many milliseconds of @p after differ from @p before, and the first.
///
/// A rotation is held to @p rotationEps, which may be looser than @p eps: the
/// engine's slerp takes a normalised lerp when two keys are close, and a span
/// of that is not split exactly by any key put inside it (§12).
u32 Differences(const std::vector<Sample>& before, const std::vector<Sample>& after, f32 eps,
                std::string& first, f32 rotationEps = -1.0f) {
    if (rotationEps < 0.0f)
        rotationEps = eps;
    u32 wrong = 0;
    const usize n = std::min(before.size(), after.size());
    for (usize ms = 0; ms < n; ++ms) {
        const f32 gap = std::max(Gap(before[ms].t, after[ms].t), Gap(before[ms].s, after[ms].s));
        const f32 turn = Gap(before[ms].r, after[ms].r);
        if ((gap > eps || turn > rotationEps) && wrong++ == 0)
            first = "at " + std::to_string(ms) + " ms, off by " + std::to_string(gap) + " (rotation " +
                    std::to_string(turn) + ")";
    }
    if (before.size() != after.size())
        ++wrong;
    return wrong;
}

} // namespace

// ---------------------------------------------------------------------------
// Detach: the picture does not move
// ---------------------------------------------------------------------------

TEST_CASE("detaching an animation leaves what the renderer shows alone", "[anim][a3]") {
    struct Case {
        const char* name;
        std::vector<u32> times;
    };
    const std::vector<Case> cases = {
        {"no key at either edge: the wrap is split", {1500, 2200, 2500, 2800, 3500}},
        {"a key at the start only", {1500, 2000, 2400, 2700, 3500}},
        {"a key at the end only", {1500, 2300, 2600, 3000, 3500}},
        {"one key inside", {1500, 2400, 3500}},
        {"keys on both edges", {1500, 2000, 2500, 3000, 3500}},
    };
    const std::vector<std::pair<const char*, mdx::InterpolationType>> interps = {
        {"step", mdx::InterpolationType::None},
        {"linear", mdx::InterpolationType::Linear},
        {"hermite", mdx::InterpolationType::Hermite},
        {"bezier", mdx::InterpolationType::Bezier},
    };
    for (const Case& shape : cases) {
        for (const auto& [interpName, interp] : interps) {
            INFO(shape.name << ", " << interpName);
            wem::Document document = Import(Fixture(interp, shape.times));
            const u32 a = ClipNamed(document, "A");
            const u32 b = ClipNamed(document, "B");
            const u32 c = ClipNamed(document, "C");
            const mdx::Model before = Export(document);
            const std::vector<Sample> beforeB = Played(document, before, b, "moving");
            const std::vector<Sample> beforeA = Played(document, before, a, "moving");
            const std::vector<Sample> beforeC = Played(document, before, c, "moving");

            edit::Detach(document, 0, b);
            REQUIRE_FALSE(edit::OnImportedTimeline(document.clips[b]));
            const mdx::Model after = Export(document);

            std::string first;
            CHECK(Differences(beforeB, Played(document, after, b, "moving"), 1e-4f, first, 2e-3f) == 0u);
            INFO(first);
            CHECK(first.empty());
            // The neighbours keep their bracket copies and play exactly as before.
            first.clear();
            CHECK(Differences(beforeA, Played(document, after, a, "moving"), 1e-6f, first) == 0u);
            CHECK(Differences(beforeC, Played(document, after, c, "moving"), 1e-6f, first) == 0u);

            // Nothing is left outside the clip, and a sub-track with no key
            // inside it is gone: the renderer played the default there before,
            // and plays it now.
            for (const wem::SubTrack& track : document.clips[b].containers[0].subTracks)
                for (const f32 t : track.times)
                    CHECK((t >= 0.0f && t <= document.clips[b].duration + 1e-6f));
            const std::vector<Sample> outsideBefore = Played(document, before, b, "outside");
            const std::vector<Sample> outsideAfter = Played(document, after, b, "outside");
            CHECK(Differences(outsideBefore, outsideAfter, 1e-6f, first) == 0u);
            // The window moved after every stored one, overlapping none.
            for (usize i = 0; i < after.sequences.size(); ++i)
                for (usize j = i + 1; j < after.sequences.size(); ++j)
                    CHECK((after.sequences[i].intervalEnd < after.sequences[j].intervalStart ||
                           after.sequences[j].intervalEnd < after.sequences[i].intervalStart));
        }
    }
}

TEST_CASE("detaching an animation leaves a late flipbook alone", "[anim][a3]") {
    // An integer track holds its last key before its first (CURVE §8), so the
    // detach keys B's start with the LAST key inside, not the first.
    for (const mdx::InterpolationType interp : {mdx::InterpolationType::None, mdx::InterpolationType::Linear}) {
        INFO(static_cast<int>(interp));
        mdx::Model model = Fixture(mdx::InterpolationType::Linear, {1500, 2500, 3500});
        model.materials[0].layers[0].textureIdTracks =
            MakeTrack<u32>(interp, {500, 2300, 2600, 2800, 4200}, {9u, 1u, 2u, 3u, 8u});
        wem::Document document = Import(model);
        const u32 b = ClipNamed(document, "B");
        const auto flipbook = [&](const mdx::Model& exported) {
            const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
            REQUIRE(map.clipSequence[b] < exported.sequences.size());
            const mdx::Sequence& sequence = exported.sequences[map.clipSequence[b]];
            const i32 start = static_cast<i32>(sequence.intervalStart);
            const i32 end = static_cast<i32>(sequence.intervalEnd);
            const mdx::Track<u32>& track = exported.materials[0].layers[0].textureIdTracks;
            REQUIRE(track.isUsed);
            std::vector<u32> out;
            for (i32 ms = 0; ms <= end - start; ++ms)
                out.push_back(io::EvaluateTrackU32(track, start + ms, start, end, 77u));
            return out;
        };
        const std::vector<u32> before = flipbook(Export(document));
        REQUIRE(before.size() == 1001u);
        CHECK(before[0] == 3u); // the last frame, held before the first key
        edit::Detach(document, 0, b);
        const std::vector<u32> after = flipbook(Export(document));
        REQUIRE(after.size() == before.size());
        u32 wrong = 0;
        for (usize ms = 0; ms < before.size(); ++ms)
            wrong += before[ms] != after[ms] ? 1u : 0u;
        CHECK(wrong == 0u);
    }
}

TEST_CASE("a detached clip's unkeyed end is written as a hold", "[anim][a3]") {
    // L1's hold fix as the renderer shows it: a smooth stream with no key at
    // the end holds its last key past it, rather than overshooting on the
    // neighbour's tangent or bending toward the origin.
    for (const mdx::InterpolationType interp : {mdx::InterpolationType::Hermite, mdx::InterpolationType::Bezier}) {
        INFO(static_cast<int>(interp));
        wem::Document document = Import(Fixture(interp, {2000, 2300, 2600}));
        const u32 b = ClipNamed(document, "B");
        edit::Detach(document, 0, b);
        // Take the detach's own end key away again: what is left is the shape
        // §5.3 leaves after a first key, a stream that stops before the end.
        wem::SubTrackContainer& container = document.clips[b].containers[0];
        for (wem::SubTrack& track : container.subTracks) {
            if (track.times.size() < 2)
                continue;
            const usize stride = track.values.size() / track.times.size();
            track.times.pop_back();
            track.values.resize(track.values.size() - stride);
        }
        const std::vector<Sample> played = Played(document, Export(document), b, "moving");
        REQUIRE(played.size() == 1001u);
        for (usize ms = 601; ms <= 1000; ++ms) {
            INFO(ms << " ms");
            CHECK(Gap(played[ms].t, played[600].t) < 1e-5f);
            CHECK(Gap(played[ms].s, played[600].s) < 1e-5f);
        }
    }
}

// ---------------------------------------------------------------------------
// Stretch and trim
// ---------------------------------------------------------------------------

TEST_CASE("a trimmed animation plays as before up to its new end", "[anim][a3]") {
    for (const mdx::InterpolationType interp :
         {mdx::InterpolationType::Linear, mdx::InterpolationType::Hermite, mdx::InterpolationType::Bezier}) {
        INFO(static_cast<int>(interp));
        wem::Document document = Import(Fixture(interp, {1500, 2000, 2350, 2700, 3000, 3500}));
        const u32 b = ClipNamed(document, "B");
        const std::vector<Sample> before = Played(document, Export(document), b, "moving");
        const edit::DurationEffect preview = edit::PreviewDuration(document, 0, b, 0.6f, false);
        const edit::AnimEdit edit = edit::SetClipDuration(document, 0, b, 0.6f, false);
        REQUIRE_FALSE(edit.empty());
        CHECK(edit::ClipMs(document.clips[b]) == 600u);
        CHECK(preview.erased > 0u);
        const std::vector<Sample> after = Played(document, Export(document), b, "moving");
        REQUIRE(after.size() == 601u);
        std::string first;
        const std::vector<Sample> head(before.begin(), before.begin() + 601);
        CHECK(Differences(head, after, 1e-4f, first, 2e-3f) == 0u);
        INFO(first);
        for (const wem::SubTrack& track : document.clips[b].containers[0].subTracks)
            for (const f32 t : track.times)
                CHECK(edit::Milliseconds(t) <= 600u);
    }
}

TEST_CASE("a stretched animation plays the same curve over the new length", "[anim][a3]") {
    for (const mdx::InterpolationType interp :
         {mdx::InterpolationType::Linear, mdx::InterpolationType::Hermite, mdx::InterpolationType::Bezier}) {
        INFO(static_cast<int>(interp));
        wem::Document document = Import(Fixture(interp, {1500, 2000, 2350, 2700, 3000, 3500}));
        const u32 b = ClipNamed(document, "B");
        document.clips[b].events.push_back(wem::ClipEvent{0.25f, 0, "SNDx", 0});
        const std::vector<Sample> before = Played(document, Export(document), b, "moving");
        edit::SetClipDuration(document, 0, b, 2.0f, true);
        CHECK(edit::ClipMs(document.clips[b]) == 2000u);
        CHECK(edit::Milliseconds(document.clips[b].events.front().time) == 500u);
        // Every other millisecond of the new length is one of the old.
        const std::vector<Sample> after = Played(document, Export(document), b, "moving", 2);
        std::string first;
        CHECK(Differences(before, after, 1e-4f, first) == 0u);
        INFO(first);
    }
}

TEST_CASE("keys a stretch lands on one millisecond merge and the earlier is kept", "[anim][a3]") {
    wem::Document document = Import(Fixture(mdx::InterpolationType::Linear, {2000, 2001, 2002, 2500, 3000}));
    const u32 b = ClipNamed(document, "B");
    edit::Detach(document, 0, b);
    const wem::AnimChannelTable& table = document.models[0].animChannels;
    const wem::SubTrack* before = nullptr;
    for (const wem::SubTrack& track : document.clips[b].containers[0].subTracks)
        if (table.find(track.channel)->target.channel == wem::Channel::Translation &&
            table.find(track.channel)->target.node == 0)
            before = &track;
    REQUIRE(before != nullptr);
    const std::vector<u8> firstValue(before->values.begin(), before->values.begin() + 12);
    const edit::DurationEffect preview = edit::PreviewDuration(document, 0, b, 0.2f, true);
    CHECK(preview.merged > 0u);
    edit::SetClipDuration(document, 0, b, 0.2f, true);
    for (const wem::SubTrack& track : document.clips[b].containers[0].subTracks) {
        if (table.find(track.channel)->target.channel != wem::Channel::Translation ||
            table.find(track.channel)->target.node != 0)
            continue;
        // 0, 1 and 2 ms all land on 0: the one at 0 was first and stays.
        CHECK(std::vector<u8>(track.values.begin(), track.values.begin() + 12) == firstValue);
        for (usize k = 1; k < track.times.size(); ++k)
            CHECK(edit::Milliseconds(track.times[k]) > edit::Milliseconds(track.times[k - 1]));
    }
}

// ---------------------------------------------------------------------------
// The trap (§1.5)
// ---------------------------------------------------------------------------

TEST_CASE("an edit to the middle animation's first key survives the export", "[anim][a3]") {
    // Stand's past-the-end bracket key is a copy of Walk's first key. Were Walk
    // still on its imported window, Stand's copy would claim that millisecond
    // first and the edit would be dropped without a word.
    wem::Document document = Import(Fixture(mdx::InterpolationType::Linear, {0, 1000, 2000, 2500, 3000, 4000, 5000}));
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");
    const mdx::Model before = Export(document);
    const std::vector<Sample> beforeA = Played(document, before, a, "moving");

    const Vector3f edited{11, -22, 33};
    std::vector<u8> value(sizeof(Vector3f));
    std::memcpy(value.data(), &edited, sizeof(Vector3f));
    edit::WriteKey(document, 0, b, 0, edit::kTrsTranslation, 0, value, value);

    wem::MdxConverter converter;
    const wem::Result<std::vector<u8>> saved = converter.exportToBytes(document, document.defaultProfile, 0);
    REQUIRE(saved.ok());
    const wem::Result<wem::Document> reopened =
        converter.importFromBytes(std::span<const u8>(saved.value->data(), saved.value->size()));
    REQUIRE(reopened.ok());
    const u32 b2 = ClipNamed(*reopened.value, "B");
    const u32 a2 = ClipNamed(*reopened.value, "A");
    const mdx::Model after = Export(*reopened.value);
    const std::vector<Sample> playedB = Played(*reopened.value, after, b2, "moving");
    // The edit is there...
    CHECK(Gap(playedB.front().t, edited) < 1e-4f);
    // ...and the first animation plays as it did.
    std::string first;
    CHECK(Differences(beforeA, Played(*reopened.value, after, a2, "moving"), 1e-5f, first) == 0u);
    INFO(first);
}

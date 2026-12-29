// ============================================================================
// A1 — the host sampler matches the renderer (EDIT_MODE_ANIMATIONS_DESIGN.md
// §4.2, §14).
//
// The Animations workspace draws its markers from the DOCUMENT, and the mesh
// under them from the actor the renderer built. They land together only if the
// host's evaluation of a clip is the renderer's evaluation of the `.mdx` that
// `toMdx` writes of it. Everything here is checked against that file: the
// synthetic tracks at every millisecond, a rig with every don't-inherit flag
// against `MdxHierarchy`'s matrices, and the corpus.
//
// Device-free: parsers, converters and arithmetic, no GPU.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "io/mdx_animation.h"
#include "io/mdx_model_adapter.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/anim/rests.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;

namespace {

// ---- Fixtures -------------------------------------------------------------------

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

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parent, u32 flags = 0) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    node.flags = static_cast<mdx::Node::NodeFlag>(flags);
    return node;
}

/// A deterministic value in [-1, 1).
f32 Noise(u32 seed) {
    seed = seed * 747796405u + 2891336453u;
    seed = ((seed >> ((seed >> 28u) + 4u)) ^ seed) * 277803737u;
    return static_cast<f32>((seed >> 8) & 0xFFFF) / 32768.0f - 1.0f;
}

Vector3f NoiseVec(u32 seed, f32 scale) {
    return {Noise(seed * 3) * scale, Noise(seed * 3 + 1) * scale, Noise(seed * 3 + 2) * scale};
}

Quaternion NoiseQuat(u32 seed) {
    Quaternion q{Noise(seed * 4), Noise(seed * 4 + 1), Noise(seed * 4 + 2), 1.5f + Noise(seed * 4 + 3)};
    return q.normalized();
}

/// A model with a mesh and material, so `fromMdx` has everything it expects,
/// and three windows on the timeline: A [0,1000], B [2000,3000], C [4000,5000].
mdx::Model ThreeWindows() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "a1";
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
    mdx::Bone root;
    root.node = MakeNode("root", 0, mdx::Node::NO_PARENT);
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    return model;
}

/// Keys at @p times on @p bone: translation, rotation and scale, with tangents
/// on the smooth modes.
void KeyBone(mdx::Model& model, u32 bone, mdx::InterpolationType interp,
             const std::vector<u32>& times, u32 seed) {
    const bool smooth = mdx::isSmoothInterpolation(interp);
    std::vector<Vector3f> t;
    std::vector<Quaternion> r;
    std::vector<Vector3f> s;
    for (usize k = 0; k < times.size(); ++k) {
        const u32 at = seed * 97 + static_cast<u32>(k) * 13;
        t.push_back(NoiseVec(at, 20.0f));
        r.push_back(NoiseQuat(at));
        s.push_back(Vector3f{1, 1, 1} + NoiseVec(at + 7, 0.4f));
        if (smooth) {
            t.push_back(NoiseVec(at + 1, 20.0f));
            t.push_back(NoiseVec(at + 2, 20.0f));
            r.push_back(NoiseQuat(at + 1));
            r.push_back(NoiseQuat(at + 2));
            s.push_back(NoiseVec(at + 3, 0.5f));
            s.push_back(NoiseVec(at + 4, 0.5f));
        }
    }
    mdx::Node& node = model.bones[bone].node;
    node.translationTracks = MakeTrack<Vector3f>(interp, times, t);
    node.rotationTracks = MakeTrack<Quaternion>(interp, times, r);
    node.scalingTracks = MakeTrack<Vector3f>(interp, times, s);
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

bool Close(const Matrix44f& a, const Matrix44f& b, f32 eps) {
    for (i32 r = 0; r < 4; ++r) {
        for (i32 c = 0; c < 4; ++c) {
            const f32 scale = std::max(1.0f, std::max(std::abs(a.data[r][c]), std::abs(b.data[r][c])));
            if (std::abs(a.data[r][c] - b.data[r][c]) > eps * scale)
                return false;
        }
    }
    return true;
}

/// The renderer's rest frame on a pivot rig: the pivot, and no turn or scale.
Matrix44f PivotFrame(const wem::Node& node) {
    Matrix44f m = Matrix44f::identity();
    m.data[3][0] = node.pivot.x;
    m.data[3][1] = node.pivot.y;
    m.data[3][2] = node.pivot.z;
    return m;
}

std::string Describe(const Matrix44f& m) {
    std::string out;
    char cell[32];
    for (i32 r = 0; r < 4; ++r) {
        out += "[";
        for (i32 c = 0; c < 4; ++c) {
            std::snprintf(cell, sizeof(cell), c ? " %.4f" : "%.4f", static_cast<double>(m.data[r][c]));
            out += cell;
        }
        out += "]";
    }
    return out;
}

/// Every transform channel of @p clip in @p document, sampled at every
/// millisecond and compared with the renderer's reading of the export.
/// Returns how many samples disagreed.
u32 CompareClipEveryMs(const wem::Document& document, u32 clip, std::string& firstMiss) {
    const mdx::Model exported = Export(document);
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    REQUIRE(map.clipSequence[clip] < exported.sequences.size());
    const mdx::Sequence& sequence = exported.sequences[map.clipSequence[clip]];
    const i32 start = static_cast<i32>(sequence.intervalStart);
    const i32 end = static_cast<i32>(sequence.intervalEnd);
    const mdx::Node& node = exported.bones[0].node;

    const wem::Model& model = document.models[0];
    u32 misses = 0;
    for (i32 ms = 0; ms <= end - start; ++ms) {
        const edit::PoseTime when{clip, static_cast<u32>(ms), ms};
        for (const wem::AnimChannel& channel : model.animChannels.channels) {
            const std::vector<u8> host = edit::SampleChannel(document, 0, channel, when);
            f32 want[4] = {};
            usize count = 3;
            switch (channel.target.channel) {
            case wem::Channel::Translation: {
                const Vector3f v = io::EvaluateTrackVec3(node.translationTracks, start + ms, start, end,
                                                         Vector3f{0, 0, 0});
                std::memcpy(want, &v, sizeof(v));
                break;
            }
            case wem::Channel::Rotation: {
                const Quaternion q = io::EvaluateTrackQuat(node.rotationTracks, start + ms, start, end,
                                                           Quaternion{0, 0, 0, 1});
                std::memcpy(want, &q, sizeof(q));
                count = 4;
                break;
            }
            case wem::Channel::Scale: {
                const Vector3f v = io::EvaluateTrackVec3(node.scalingTracks, start + ms, start, end,
                                                         Vector3f{1, 1, 1});
                std::memcpy(want, &v, sizeof(v));
                break;
            }
            default:
                continue;
            }
            REQUIRE(host.size() == count * sizeof(f32));
            f32 got[4] = {};
            std::memcpy(got, host.data(), host.size());
            for (usize i = 0; i < count; ++i) {
                if (std::abs(got[i] - want[i]) > 1e-5f * std::max(1.0f, std::abs(want[i]))) {
                    if (misses++ == 0)
                        firstMiss = std::string(wem::ToString(channel.target.channel)) + " at " +
                                    std::to_string(ms) + " ms: host " + std::to_string(got[i]) +
                                    ", renderer " + std::to_string(want[i]);
                    break;
                }
            }
        }
    }
    return misses;
}

/// The rig: a turned, non-uniformly scaled root and, under it, one node for
/// each don't-inherit flag and each pair of them, with a child under one of
/// them so the strip is composed through, and a bone on a global loop.
mdx::Model FlaggedRig() {
    mdx::Model model = ThreeWindows();
    using NF = mdx::Node::NodeFlag;
    const u32 kT = static_cast<u32>(NF::DontInheritTranslation);
    const u32 kR = static_cast<u32>(NF::DontInheritRotation);
    const u32 kS = static_cast<u32>(NF::DontInheritScaling);
    const std::vector<std::pair<const char*, u32>> flagged = {
        {"t", kT}, {"r", kR}, {"s", kS}, {"tr", kT | kR}, {"ts", kT | kS}, {"rs", kR | kS}, {"trs", kT | kR | kS}};
    u32 id = 1;
    for (const auto& [name, flags] : flagged) {
        mdx::Bone bone;
        bone.node = MakeNode(name, id, 0, flags);
        model.bones.push_back(bone);
        model.pivotPoints.push_back(NoiseVec(id + 50, 40.0f));
        ++id;
    }
    mdx::Bone grandchild;
    grandchild.node = MakeNode("under_tr", id, 4); // under "tr"
    model.bones.push_back(grandchild);
    model.pivotPoints.push_back(NoiseVec(id + 50, 40.0f));
    ++id;
    mdx::Bone looped;
    looped.node = MakeNode("looped", id, 0);
    model.bones.push_back(looped);
    model.pivotPoints.push_back(NoiseVec(id + 50, 40.0f));
    model.pivotPoints[0] = Vector3f{3, -2, 10};

    // The root turns and scales, non-uniformly, through every window; each
    // flagged node moves on its own keys.
    model.bones[0].node.translationTracks = MakeTrack<Vector3f>(
        mdx::InterpolationType::Linear, {0, 500, 1000, 2000, 3000, 4000, 5000},
        {NoiseVec(1, 10), NoiseVec(2, 10), NoiseVec(3, 10), NoiseVec(4, 10), NoiseVec(5, 10), NoiseVec(6, 10), NoiseVec(7, 10)});
    model.bones[0].node.rotationTracks = MakeTrack<Quaternion>(
        mdx::InterpolationType::Linear, {0, 500, 1000, 2000, 3000, 4000, 5000},
        {NoiseQuat(1), NoiseQuat(2), NoiseQuat(3), NoiseQuat(4), NoiseQuat(5), NoiseQuat(6), NoiseQuat(7)});
    model.bones[0].node.scalingTracks = MakeTrack<Vector3f>(
        mdx::InterpolationType::Linear, {0, 1000, 2000, 3000, 4000, 5000},
        {Vector3f{1.5f, 0.8f, 1.2f}, Vector3f{0.7f, 1.3f, 1.0f}, Vector3f{1.1f, 1.1f, 0.6f},
         Vector3f{1.4f, 0.9f, 1.3f}, Vector3f{0.8f, 1.2f, 1.1f}, Vector3f{1.0f, 1.0f, 1.0f}});
    for (u32 b = 1; b < model.bones.size() - 1; ++b)
        KeyBone(model, b, b % 2 ? mdx::InterpolationType::Hermite : mdx::InterpolationType::Linear,
                {0, 400, 1000, 2000, 2600, 3000, 4000, 4300, 5000}, b);
    model.globalSequences = {1700};
    KeyBone(model, static_cast<u32>(model.bones.size() - 1), mdx::InterpolationType::Linear,
            {0, 600, 1700}, 99);
    auto& loop = model.bones.back().node;
    loop.translationTracks.globalSequenceId = 0;
    loop.rotationTracks.globalSequenceId = 0;
    loop.scalingTracks.globalSequenceId = 0;
    return model;
}

/// PoseAt against `MdxHierarchy::Evaluate` on the export, every node joined
/// through the export map, at @p times on @p clip with the global clock at
/// @p globalMs. Returns the disagreements.
u32 ComparePose(const wem::Document& document, u32 clip, const std::vector<u32>& times, i32 globalMs,
                u32& compared, u32& skipped, std::string& firstMiss) {
    const mdx::Model exported = Export(document);
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    io::MdxHierarchy hierarchy;
    hierarchy.Build(exported);
    const wem::NodeTree& tree = document.models[0].nodes;

    i32 start = 0;
    i32 end = 0;
    if (wem::kInvalidIndex != clip && clip < map.clipSequence.size() &&
        map.clipSequence[clip] < exported.sequences.size()) {
        start = static_cast<i32>(exported.sequences[map.clipSequence[clip]].intervalStart);
        end = static_cast<i32>(exported.sequences[map.clipSequence[clip]].intervalEnd);
    }
    u32 misses = 0;
    for (const u32 ms : times) {
        std::vector<Matrix44f> bones;
        std::vector<Matrix44f> all;
        hierarchy.Evaluate(start + static_cast<i32>(ms), start, end, exported.globalSequences, bones,
                           all, nullptr, globalMs);
        const std::vector<Matrix44f> host = edit::PoseAt(document, 0, {clip, ms, globalMs});
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 id = map.nodeObjectId[n];
            const i32 h = id == wem::kInvalidIndex ? -1 : hierarchy.ObjectIdToNodeIndex(static_cast<i32>(id));
            // Cameras are not in the hierarchy, and a billboard turns with the
            // camera, not the animation (§4.2): both left out, and counted.
            if (h < 0 || edit::Billboarded(tree, n)) {
                ++skipped;
                continue;
            }
            ++compared;
            if (!Close(host[n], all[static_cast<usize>(h)], 1e-3f)) {
                if (misses++ == 0)
                    firstMiss = tree.nodes[n].name + " at " + std::to_string(ms) + " ms: host " +
                                Describe(host[n]) + " renderer " + Describe(all[static_cast<usize>(h)]);
            }
        }
    }
    return misses;
}

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::vector<u8> ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

} // namespace

// ---------------------------------------------------------------------------
// Synthetic tracks: every interpolation, every window case, every millisecond
// ---------------------------------------------------------------------------

TEST_CASE("the sampler reads a clip the way the renderer reads its export", "[anim][a1]") {
    struct Case {
        const char* name;
        std::vector<u32> times;
    };
    // All in B's window [2000,3000], or around it.
    const std::vector<Case> cases = {
        {"no key at either edge (the wrap)", {2200, 2500, 2800}},
        {"one key", {2500}},
        {"no key inside (only brackets)", {1500, 3500}},
        {"bracket keys that must not be read", {1800, 2300, 2700, 3200}},
        {"keys on both edges", {2000, 2400, 3000}},
    };
    const std::vector<std::pair<const char*, mdx::InterpolationType>> interps = {
        {"step", mdx::InterpolationType::None},
        {"linear", mdx::InterpolationType::Linear},
        {"hermite", mdx::InterpolationType::Hermite},
        {"bezier", mdx::InterpolationType::Bezier},
    };
    for (const Case& shape : cases) {
        for (const auto& [interpName, interp] : interps) {
            for (const bool windowless : {false, true}) {
                INFO(shape.name << ", " << interpName << (windowless ? ", without a window" : ", with a window"));
                mdx::Model model = ThreeWindows();
                KeyBone(model, 0, interp, shape.times, static_cast<u32>(shape.times.size()) + static_cast<u32>(interp));
                wem::Document document = Import(model);
                const u32 b = ClipNamed(document, "B");
                if (windowless)
                    document.clips[b].native = wem::NativeBag{};
                std::string miss;
                CHECK(CompareClipEveryMs(document, b, miss) == 0u);
                if (!miss.empty())
                    UNSCOPED_INFO(miss);
                CHECK(miss.empty());
            }
        }
    }
}

TEST_CASE("a held pose between keys is the key before, on every channel", "[anim][stepped]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md T2: the blocking preview reads each
    // track held whatever its controller says.
    mdx::Model model = ThreeWindows();
    KeyBone(model, 0, mdx::InterpolationType::Hermite, {2000, 2400, 2700, 3000}, 11);
    const wem::Document document = Import(model);
    const u32 b = ClipNamed(document, "B");
    for (const auto& [between, key] : {std::pair{200u, 0u}, std::pair{550u, 400u}, std::pair{999u, 700u}}) {
        INFO(between << " ms holds the key at " << key);
        edit::PoseTime held{b, between, static_cast<i32>(between)};
        held.held = true;
        const edit::NodePose at = edit::PoseNodes(document, 0, held);
        const edit::NodePose keyed = edit::PoseNodes(document, 0, edit::PoseTime{b, key, static_cast<i32>(key)});
        const edit::NodePose smooth =
            edit::PoseNodes(document, 0, edit::PoseTime{b, between, static_cast<i32>(between)});
        f32 apart = 0.0f;
        f32 moved = 0.0f;
        for (u32 r = 0; r < 4; ++r)
            for (u32 c = 0; c < 4; ++c) {
                apart = std::max(apart, std::abs(at.frame[0].data[r][c] - keyed.frame[0].data[r][c]));
                moved = std::max(moved, std::abs(smooth.frame[0].data[r][c] - keyed.frame[0].data[r][c]));
            }
        CHECK(apart < 1e-5f);
        CHECK(moved > 1e-3f); // Not held, the curve has moved on.
    }
}

// ---------------------------------------------------------------------------
// The rig: PoseAt against MdxHierarchy, every don't-inherit flag
// ---------------------------------------------------------------------------

TEST_CASE("PoseAt is the renderer's allNodeMatrices on a flagged rig", "[anim][a1]") {
    const wem::Document document = Import(FlaggedRig());
    for (const char* name : {"A", "B", "C"}) {
        INFO("clip " << name);
        u32 compared = 0;
        u32 skipped = 0;
        std::string miss;
        const u32 clip = ClipNamed(document, name);
        CHECK(ComparePose(document, clip, {0, 1, 137, 400, 401, 500, 777, 999, 1000}, 0, compared,
                          skipped, miss) == 0u);
        INFO(miss);
        CHECK(miss.empty());
        CHECK(compared > 0u);
    }
}

TEST_CASE("a global loop answers at the pinned clock and not at the sequence's", "[anim][a1]") {
    // The playhead pins every global loop (§4.1): the looped bone moves with the
    // global clock and holds still against the sequence time.
    const wem::Document document = Import(FlaggedRig());
    const u32 clip = ClipNamed(document, "B");
    for (const i32 global : {0, 250, 1234, 1699, 1700, 5000}) {
        INFO("global clock " << global);
        u32 compared = 0;
        u32 skipped = 0;
        std::string miss;
        CHECK(ComparePose(document, clip, {300, 700}, global, compared, skipped, miss) == 0u);
        INFO(miss);
        CHECK(miss.empty());
    }
    // And the clock matters: the looped bone is somewhere else a moment later.
    const std::vector<Matrix44f> early = edit::PoseAt(document, 0, {clip, 300, 100});
    const std::vector<Matrix44f> late = edit::PoseAt(document, 0, {clip, 300, 900});
    const wem::NodeTree& tree = document.models[0].nodes;
    u32 looped = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == "looped")
            looped = n;
    REQUIRE(looped != wem::kInvalidNode);
    CHECK_FALSE(Close(early[looped], late[looped], 1e-3f));
}

TEST_CASE("a still clock on a global loop's timeline reads the loop's end at its end", "[anim][a1]") {
    // The game wraps a loop's clock, so its length reads as 0 and a key on the
    // last frame is never the picture. A paused playhead on the loop's own
    // timeline holds the end (§4.1), in the sampler and the renderer alike.
    const wem::Document document = Import(FlaggedRig());
    const mdx::Model exported = Export(document);
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    io::MdxHierarchy hierarchy;
    hierarchy.Build(exported);
    const wem::NodeTree& tree = document.models[0].nodes;
    u32 looped = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == "looped")
            looped = n;
    REQUIRE(looped != wem::kInvalidNode);
    u32 loop = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (edit::IsGlobalLoop(document.clips[c]))
            loop = c;
    REQUIRE(loop != wem::kInvalidIndex);
    const u32 clip = ClipNamed(document, "B");
    const i32 bone = hierarchy.ObjectIdToNodeIndex(static_cast<i32>(map.nodeObjectId[looped]));
    REQUIRE(bone >= 0);
    // B's window in the file, on the timeline the writer lays out.
    REQUIRE(map.clipSequence[clip] < exported.sequences.size());
    const mdx::Sequence& window = exported.sequences[map.clipSequence[clip]];
    const auto renderer = [&](i32 global, bool hold) {
        std::vector<Matrix44f> bones;
        std::vector<Matrix44f> all;
        const i32 start = static_cast<i32>(window.intervalStart);
        hierarchy.Evaluate(start + 300, start, static_cast<i32>(window.intervalEnd), exported.globalSequences, bones,
                           all, nullptr, global, false, {}, {}, hold);
        return all[static_cast<usize>(bone)];
    };

    edit::PoseTime held{clip, 300, 1700};
    held.holdLoopEnds = true;
    const Matrix44f start = edit::PoseAt(document, 0, {clip, 300, 0})[looped];
    const Matrix44f end = edit::PoseAt(document, 0, held)[looped];
    CHECK(Close(edit::PoseAt(document, 0, {clip, 300, 1700})[looped], start, 1e-3f));
    CHECK_FALSE(Close(end, start, 1e-3f));
    CHECK(Close(renderer(1700, false), start, 1e-3f));
    CHECK(Close(renderer(1700, true), end, 1e-3f));
    // Only the end: anywhere else the hold reads what the wrap reads.
    held.globalMs = 900;
    CHECK(Close(edit::PoseAt(document, 0, held)[looped], edit::PoseAt(document, 0, {clip, 300, 900})[looped], 1e-3f));
    CHECK(Close(renderer(900, true), renderer(900, false), 1e-3f));

    // The value a key drag starts from: the last key's, and the first's only by
    // the wrap. A time on the loop's own timeline holds without being asked.
    const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], looped, edit::kTrsTranslation);
    REQUIRE(channel);
    const wem::SubTrack* track = edit::FindSubTrack(document.clips[loop], channel->id);
    REQUIRE(track);
    REQUIRE(track->values.size() == track->times.size() * sizeof(Vector3f));
    const std::vector<u8> first(track->values.begin(), track->values.begin() + sizeof(Vector3f));
    const std::vector<u8> last(track->values.end() - sizeof(Vector3f), track->values.end());
    REQUIRE(first != last);
    held.globalMs = 1700;
    CHECK(edit::SampleChannel(document, 0, *channel, {clip, 300, 1700}) == first);
    CHECK(edit::SampleChannel(document, 0, *channel, held) == last);
    CHECK(edit::SampleChannel(document, 0, *channel, {loop, 1700, 1700}) == last);
    // The Curve Editor's read, which puts a key's dot on its curve.
    const i32 at[] = {1700};
    CHECK(edit::SampleSubTrackBatch(document.clips[loop], *track, channel->valueType, at, first) == first);
    CHECK(edit::SampleSubTrackBatch(document.clips[loop], *track, channel->valueType, at, first, false, true) == last);
}

TEST_CASE("at rest every marker frame is worldBind", "[anim][a1]") {
    wem::Document document = Import(FlaggedRig());
    document.clips.clear();
    const edit::NodePose pose = edit::PoseNodes(document, 0, {});
    const wem::NodeTree& tree = document.models[0].nodes;
    u32 onFlaggedChain = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        INFO(tree.nodes[n].name);
        // The renderer's rest, whatever the flags: the pivot. And WEM's own
        // rest agrees on a DontInheritTranslation chain too, because the import
        // keeps such a node's pivot whole (what the Nodes markers stand on).
        CHECK(Close(pose.frame[n], PivotFrame(tree.nodes[n]), 1e-4f));
        CHECK(Close(pose.skin[n], Matrix44f::identity(), 1e-5f));
        CHECK(Close(pose.frame[n], wem::ToMatrix(tree.worldBind(n)), 1e-4f));
        for (u32 at = n, guard = 0; at < tree.size() && guard <= tree.size(); at = tree.nodes[at].parent, ++guard)
            if (wem::hasFlag(tree.nodes[at].flags, wem::NodeFlags::DontInheritTranslation)) {
                ++onFlaggedChain;
                break;
            }
    }
    // The rig's flagged chains: t, tr, ts, trs and the one under tr.
    CHECK(onFlaggedChain == 5u);
}

// ---------------------------------------------------------------------------
// The corpus: every sequence of every Warcraft III model, at five times
// ---------------------------------------------------------------------------

TEST_CASE("the sampler matches the renderer across the corpus", "[anim][a1][corpus]") {
    const fs::path root = CorpusRoot();
    // Unlike edit_space_test's arm, a missing corpus FAILS here: a gate that
    // passes on nothing is the one most likely to be trusted by mistake (§14).
    REQUIRE(fs::exists(root));
    // Every model by default; WDX_A1_CORPUS_LIMIT caps it for a quick look.
    u32 limit = ~0u;
    if (const char* v = std::getenv("WDX_A1_CORPUS_LIMIT"); v && *v)
        limit = static_cast<u32>(std::strtoul(v, nullptr, 10));
    u32 models = 0;
    u32 sequences = 0;
    u32 compared = 0;
    u32 skipped = 0;
    u32 misses = 0;
    u32 restMisses = 0;
    u32 restOffPivot = 0;
    u32 restFlagged = 0;
    std::vector<std::string> failing;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && models < limit; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".mdx")
            continue;
        const std::vector<u8> bytes = ReadFile(it->path());
        if (bytes.empty())
            continue;
        wem::MdxConverter converter;
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        if (!imported.ok() || imported->models.empty())
            continue;
        const wem::Document& document = *imported.value;
        const edit::TimelineClips clips = edit::ListTimelineClips(document, 0);
        if (clips.animations.empty())
            continue;
        ++models;
        for (const u32 clip : clips.animations) {
            ++sequences;
            const u32 duration = edit::ClipMs(document.clips[clip]);
            std::vector<u32> times;
            for (u32 k = 0; k < 5; ++k)
                times.push_back(duration * k / 4);
            std::string miss;
            const u32 wrong = ComparePose(document, clip, times, static_cast<i32>(duration / 3), compared,
                                          skipped, miss);
            misses += wrong;
            if (wrong && failing.size() < 8)
                failing.push_back(it->path().filename().string() + " '" + document.clips[clip].name +
                                  "': " + miss);
        }
        // At rest every marker stands on worldBind, on a flagged chain too: the
        // import keeps a DontInheritTranslation or ModelSpace node's pivot whole.
        wem::Document rest = document;
        rest.clips.clear();
        const edit::NodePose pose = edit::PoseNodes(rest, 0, {});
        const wem::NodeTree& tree = rest.models[0].nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            if (tree.nodes[n].kind == wem::NodeKind::Camera)
                continue;
            if (!Close(pose.frame[n], PivotFrame(tree.nodes[n]), 1e-3f))
                ++restOffPivot;
            if (wem::hasFlag(tree.nodes[n].flags, wem::NodeFlags::ModelSpace) ||
                wem::hasFlag(tree.nodes[n].flags, wem::NodeFlags::DontInheritTranslation))
                ++restFlagged;
            if (!Close(pose.frame[n], wem::ToMatrix(tree.worldBind(n)), 1e-3f)) {
                if (restMisses++ < 6)
                    failing.push_back("rest: " + it->path().filename().string() + " '" + tree.nodes[n].name +
                                      "' flags " + std::to_string(static_cast<u32>(tree.nodes[n].flags)) +
                                      " pose " + Describe(pose.frame[n]) + " worldBind " +
                                      Describe(wem::ToMatrix(tree.worldBind(n))));
            }
        }
    }
    std::cout << "A1 corpus: " << models << " models, " << sequences << " sequences, " << compared
              << " node poses compared, " << skipped << " skipped (camera or billboard), " << misses
              << " disagreeing, " << restOffPivot << " rest frames off the pivot, " << restMisses
              << " off worldBind (" << restFlagged << " nodes flagged ModelSpace or DontInheritTranslation)"
              << std::endl;
    for (const std::string& line : failing)
        std::cout << "  " << line << std::endl;
    REQUIRE(models > 0u);
    CHECK(misses == 0u);
    CHECK(restOffPivot == 0u);
    CHECK(restMisses == 0u);
    CHECK(restFlagged > 0u);
}

// ---------------------------------------------------------------------------
// C1 — every track's sampler matches the renderer
// (EDIT_MODE_CURVE_EDITOR_DESIGN.md §16)
// ---------------------------------------------------------------------------

namespace {

using FrameState = renderer::model::FrameState;

/// Keys of @p interp at @p times, key k's value from @p value(k), with tangents
/// on the smooth modes.
template <class T, class Fn>
mdx::Track<T> Keys(mdx::InterpolationType interp, std::vector<u32> times, Fn value) {
    std::vector<T> data;
    for (usize k = 0; k < times.size(); ++k) {
        data.push_back(value(k));
        if (mdx::isSmoothInterpolation(interp)) {
            data.push_back(value(k + 7));
            data.push_back(value(k + 13));
        }
    }
    return MakeTrack<T>(interp, std::move(times), std::move(data));
}

/// Keyed in A and B, never in C: C plays every track's keyed-elsewhere rest.
const std::vector<u32> kAB = {100, 500, 900, 2200, 2600};

f32 Positive(u32 seed, f32 scale) {
    return (1.5f + Noise(seed)) * scale;
}

/// One of everything §1.2 names, every attribute keyed in A and B and none in
/// C, with statics that are not the keyed-elsewhere defaults so the two rests
/// differ; a PRE2 with its squirt flag; and a geoset nothing keys.
mdx::Model EveryTrack() {
    mdx::Model model = ThreeWindows();
    model.version = 1200;
    model.modelName = "c1";
    for (u32 t = 1; t < 6; ++t) {
        mdx::Texture texture;
        texture.fileName = "textures/slot" + std::to_string(t) + ".dds";
        model.textures.push_back(texture);
    }
    const auto lin = mdx::InterpolationType::Linear;
    const auto step = mdx::InterpolationType::None;
    const auto hermite = mdx::InterpolationType::Hermite;
    const auto f = [](u32 seed, f32 scale) {
        return [=](usize k) { return Positive(seed + static_cast<u32>(k), scale); };
    };
    const auto v3 = [](u32 seed) {
        return [=](usize k) {
            const u32 s = seed + static_cast<u32>(k) * 5;
            return Vector3f{0.5f + 0.4f * Noise(s), 0.5f + 0.4f * Noise(s + 1), 0.5f + 0.4f * Noise(s + 2)};
        };
    };

    // Material 0, classic: alpha, a flipbook and a texture animation.
    mdx::TextureAnimation uv;
    uv.translationTracks = Keys<Vector3f>(lin, kAB, v3(10));
    uv.rotationTracks = Keys<Quaternion>(lin, kAB, [](usize k) { return NoiseQuat(static_cast<u32>(k) + 20); });
    uv.scalingTracks = Keys<Vector3f>(lin, kAB, v3(30));
    model.textureAnimations.push_back(uv);
    {
        mdx::Layer& layer = model.materials[0].layers[0];
        layer.shader = mdx::Layer::ShaderType::SD;
        layer.textureAnimationId = 0;
        layer.alpha = 0.8f;
        layer.alphaTracks = Keys<f32>(lin, kAB, f(40, 0.3f));
        mdx::Layer::SubTexture sub;
        sub.textureId = 1;
        sub.tracks = Keys<u32>(step, kAB, [](usize k) { return static_cast<u32>((k * 3) % 6); });
        layer.subTextures.push_back(sub);
    }
    // Material 1, HD: alpha, emissive gain, the three fresnel values, a flipbook.
    {
        mdx::Material material;
        mdx::Layer layer;
        layer.filterMode = mdx::Layer::FilterMode::None;
        layer.shader = mdx::Layer::ShaderType::HD;
        layer.is_hd = true;
        layer.textureAnimationId = 0xFFFFFFFF;
        layer.alpha = 0.7f;
        layer.emissiveGain = 1.5f;
        layer.fresnelColor = Vector3f{0.2f, 0.4f, 0.8f};
        layer.fresnelOpacity = 0.5f;
        layer.fresnelTeamColor = 0.25f;
        for (u32 s = 0; s < 6; ++s) {
            mdx::Layer::SubTexture sub;
            sub.textureId = s;
            sub.slot = static_cast<mdx::Layer::SlotType>(s);
            layer.subTextures.push_back(sub);
        }
        layer.subTextures[0].tracks = Keys<u32>(step, kAB, [](usize k) { return static_cast<u32>((k + 2) % 6); });
        layer.alphaTracks = Keys<f32>(hermite, kAB, f(50, 0.3f));
        layer.emissiveGainTracks = Keys<f32>(lin, kAB, f(60, 1.0f));
        layer.fresnelColorTracks = Keys<Vector3f>(lin, kAB, v3(70));
        layer.fresnelAlphaTracks = Keys<f32>(lin, kAB, f(80, 0.3f));
        layer.fresnelTeamColorTracks = Keys<f32>(lin, kAB, f(90, 0.3f));
        material.layers.push_back(layer);
        model.materials.push_back(material);
    }
    // Three geosets: one keyed, one on the classic material that nothing keys,
    // one on the HD material.
    mdx::Geoset second = model.geosets[0];
    model.geosets.push_back(second);
    mdx::Geoset hd = model.geosets[0];
    hd.materialId = 1;
    model.geosets.push_back(hd);
    mdx::GeosetAnimation keyed;
    keyed.geosetId = 0;
    keyed.alpha = 0.5f;
    keyed.color = Vector3f{0.3f, 0.6f, 0.9f};
    keyed.alphaTracks = Keys<f32>(lin, kAB, f(100, 0.3f));
    keyed.colorTracks = Keys<Vector3f>(lin, kAB, v3(110));
    model.geosetAnimations.push_back(keyed);
    mdx::GeosetAnimation still;
    still.geosetId = 1;
    still.alpha = 0.4f;
    still.color = Vector3f{0.9f, 0.8f, 0.7f};
    model.geosetAnimations.push_back(still);

    u32 id = 1;
    const auto node = [&](const std::string& name) {
        model.pivotPoints.push_back(NoiseVec(id + 200, 20.0f));
        return MakeNode(name, id++, 0);
    };
    const auto visibility = [&]() {
        return Keys<f32>(step, kAB, [](usize k) { return k == 2 ? 0.0f : 1.0f; });
    };

    mdx::Light light;
    light.node = node("light");
    light.color = Vector3f{1.0f, 0.5f, 0.25f};
    light.intensity = 2.0f;
    light.attenuationStart = 80.0f;
    light.attenuationEnd = 300.0f;
    light.ambientColor = Vector3f{0.2f, 0.3f, 0.4f};
    light.ambientIntensity = 0.6f;
    light.colorTracks = Keys<Vector3f>(lin, kAB, v3(120));
    light.intensityTracks = Keys<f32>(hermite, kAB, f(130, 1.0f));
    light.ambientColorTracks = Keys<Vector3f>(lin, kAB, v3(140));
    light.ambientIntensityTracks = Keys<f32>(lin, kAB, f(150, 0.5f));
    light.attenuationStartTracks = Keys<f32>(lin, kAB, f(155, 50.0f));
    light.quadraticFalloff = 0.002f;
    light.quadraticFalloffTracks = Keys<f32>(lin, kAB, f(157, 0.001f));
    light.visibilityTracks = Keys<f32>(step, kAB, [](usize) { return 1.0f; });
    model.lights.push_back(light);

    mdx::Attachment attachment;
    attachment.node = node("attachment");
    attachment.visibilityTracks = visibility();
    model.attachments.push_back(attachment);

    mdx::ParticleEmitter pe1;
    pe1.node = node("pe1");
    pe1.emissionRate = 3.0f;
    pe1.gravity = 1.0f;
    pe1.longitude = 0.4f;
    pe1.latitude = 0.3f;
    pe1.lifespan = 2.0f;
    pe1.initialVelocity = 10.0f;
    pe1.emissionRateTracks = Keys<f32>(lin, kAB, f(160, 2.0f));
    pe1.gravityTracks = Keys<f32>(lin, kAB, f(165, 2.0f));
    pe1.longitudeTracks = Keys<f32>(lin, kAB, f(170, 0.5f));
    pe1.latitudeTracks = Keys<f32>(hermite, kAB, f(175, 0.5f));
    pe1.lifespanTracks = Keys<f32>(lin, kAB, f(180, 1.0f));
    pe1.speedTracks = Keys<f32>(lin, kAB, f(185, 5.0f));
    pe1.visibilityTracks = visibility();
    model.particleEmitters.push_back(pe1);

    for (const bool squirt : {false, true}) {
        mdx::ParticleEmitter2 pe2;
        pe2.node = node(squirt ? "pe2_squirt" : "pe2");
        pe2.speed = 40.0f;
        pe2.variation = 0.2f;
        pe2.latitude = 30.0f;
        pe2.gravity = 5.0f;
        pe2.emissionRate = 12.0f;
        pe2.width = 8.0f;
        pe2.length = 9.0f;
        pe2.squirt = squirt ? 1u : 0u;
        pe2.textureId = 0;
        pe2.speedTracks = Keys<f32>(lin, kAB, f(190, 20.0f));
        pe2.variationTracks = Keys<f32>(lin, kAB, f(195, 0.2f));
        pe2.latitudeTracks = Keys<f32>(lin, kAB, f(200, 20.0f));
        pe2.gravityTracks = Keys<f32>(hermite, kAB, f(205, 3.0f));
        pe2.emissionRateTracks = Keys<f32>(lin, kAB, f(210, 10.0f));
        pe2.widthTracks = Keys<f32>(lin, kAB, f(215, 5.0f));
        pe2.lengthTracks = Keys<f32>(lin, kAB, f(220, 5.0f));
        pe2.visibilityTracks = visibility();
        model.particleEmitters2.push_back(pe2);
    }

    mdx::RibbonEmitter ribbon;
    ribbon.node = node("ribbon");
    ribbon.heightAbove = 12.0f;
    ribbon.heightBelow = 6.0f;
    ribbon.alpha = 0.9f;
    ribbon.color = Vector3f{0.1f, 0.7f, 0.3f};
    ribbon.textureSlot = 2;
    ribbon.rows = 2;
    ribbon.columns = 2;
    ribbon.materialId = 0;
    ribbon.heightAboveTracks = Keys<f32>(lin, kAB, f(230, 10.0f));
    ribbon.heightBelowTracks = Keys<f32>(lin, kAB, f(235, 10.0f));
    ribbon.alphaTracks = Keys<f32>(lin, kAB, f(240, 0.3f));
    ribbon.colorTracks = Keys<Vector3f>(lin, kAB, v3(245));
    ribbon.textureSlotTracks = Keys<u32>(step, kAB, [](usize k) { return static_cast<u32>(k % 4); });
    ribbon.visibilityTracks = visibility();
    model.ribbonEmitters.push_back(ribbon);

    // Every multiplier keyed, the colour included: a KPPC key is stored blue
    // first like KRCO's, and the renderer has to read it that way to agree.
    mdx::CornEmitter corn;
    corn.node = node("corn");
    corn.lifeSpan = 1.5f;
    corn.emissionRate = 0.75f;
    corn.speed = 2.0f;
    corn.color = Vector3f{0.9f, 0.6f, 0.3f};
    corn.alpha = 0.8f;
    corn.path = "fx/corn.pkb";
    corn.lifeSpanTracks = Keys<f32>(lin, kAB, f(250, 1.0f));
    corn.emissionRateTracks = Keys<f32>(hermite, kAB, f(255, 1.0f));
    corn.speedTracks = Keys<f32>(lin, kAB, f(260, 2.0f));
    corn.alphaTracks = Keys<f32>(lin, kAB, f(265, 0.5f));
    corn.colorTracks = Keys<Vector3f>(lin, kAB, v3(270));
    corn.visibilityTracks = visibility();
    model.cornEmitters.push_back(corn);
    return model;
}

template <class R>
i32 RecordOf(const std::vector<R>& records, u32 objectId) {
    for (usize i = 0; i < records.size(); ++i)
        if (records[i].node.objectId == objectId)
            return static_cast<i32>(i);
    return -1;
}

/// What the renderer did with a row at one moment.
enum class Read : u8 {
    Value,     ///< In `Expect::want`, with the clamp the renderer applies.
    NotPlayed, ///< The renderer reads no track for it, or reports none.
    Hidden,    ///< Its node is hidden, and the other fields were not filled.
};

struct Expect {
    enum class Clamp : u8 { None, Floor0, Unit };
    Read read = Read::NotPlayed;
    std::vector<f32> want;
    Clamp clamp = Clamp::None;
};

struct RendererView {
    const wem::Document& document;
    const mdx::Model& exported;
    const wem::MdxExportMap& map;
    const FrameState& fs;
    i32 time = 0;
    i32 start = 0;
    i32 end = 0;
    i32 globalMs = 0;

    /// @p track read as `MdxModelAdapter::Evaluate`'s `effectiveTime` reads it:
    /// a global track in its own loop at the global clock, any other in the
    /// sequence's window.
    template <class T, class Fn>
    auto Read(const mdx::Track<T>& track, Fn evaluate) const {
        if (track.globalSequenceId != mdx::Track<f32>::kNoGlobalSequence &&
            track.globalSequenceId < exported.globalSequences.size()) {
            const u32 duration = exported.globalSequences[track.globalSequenceId];
            if (duration == 0)
                return evaluate(track, 0, 0, 0x3FFFFFFF);
            const i32 t = static_cast<i32>(std::fmod(static_cast<f32>(globalMs), static_cast<f32>(duration)));
            return evaluate(track, t, 0, static_cast<i32>(duration));
        }
        return evaluate(track, time, start, end);
    }
    /// A visibility as its track plays, before the renderer multiplies in the
    /// gate of a bone its geoset hides (C9: a folded field is read off the
    /// exported track, with the adapter's own default).
    Expect Visibility(const mdx::Track<f32>& track) const;
};

Expect Of(std::initializer_list<f32> values, Expect::Clamp clamp);

Expect RendererView::Visibility(const mdx::Track<f32>& track) const {
    return Of({Read(track, [](const mdx::Track<f32>& t, i32 ms, i32 s, i32 e) {
                  return io::EvaluateTrackF32(t, ms, s, e, 1.0f);
              })},
              Expect::Clamp::None);
}

Expect Of(std::initializer_list<f32> values, Expect::Clamp clamp = Expect::Clamp::None) {
    Expect out;
    out.read = Read::Value;
    out.want = values;
    out.clamp = clamp;
    return out;
}

Expect Of(const Vector3f& v, Expect::Clamp clamp = Expect::Clamp::None) {
    return Of({v.x, v.y, v.z}, clamp);
}

Expect HiddenNode() {
    Expect out;
    out.read = Read::Hidden;
    return out;
}

/// The renderer's value for @p row, unfolded where `FrameState` folds it (C9):
/// a light's colour out of its diffuse, a PRE2 latitude out of its cone angle,
/// a texture animation from the exported track with the adapter's own default.
Expect Renderer(const RendererView& view, const edit::TrackRow& row) {
    using wem::Channel;
    using P1 = wem::Wc3Particle1Property;
    using P2 = wem::Wc3Particle2Property;
    using PR = wem::Wc3RibbonProperty;
    const wem::TrackTarget& t = row.target;
    const FrameState& fs = view.fs;
    if (t.channel == Channel::Translation || t.channel == Channel::Rotation || t.channel == Channel::Scale)
        return {}; // A1's.
    switch (t.kind) {
    case wem::TrackTarget::Kind::Node: {
        if (t.node >= view.map.nodeObjectId.size())
            return {};
        const u32 objectId = view.map.nodeObjectId[t.node];
        const u32 property = wem::EmitterPropertyOf(t.sub);
        if (const i32 i = RecordOf(view.exported.lights, objectId); i >= 0) {
            const FrameState::LightState& ls = fs.lights[static_cast<usize>(i)];
            if (t.channel == Channel::Visibility)
                return view.Visibility(view.exported.lights[static_cast<usize>(i)].visibilityTracks);
            if (!ls.enabled)
                return HiddenNode();
            if (t.channel == Channel::Color && t.sub == 0)
                return ls.dirIntensity > 1e-3f ? Of(ls.diffuse * (1.0f / ls.dirIntensity)) : Expect{};
            if (t.channel == Channel::Intensity && t.sub == 0)
                return Of({ls.dirIntensity}, Expect::Clamp::Floor0);
            if (t.channel == Channel::Color && t.sub == 1)
                return Of(ls.ambientColor, Expect::Clamp::Unit);
            if (t.channel == Channel::Intensity && t.sub == 1)
                return Of({ls.ambIntensity}, Expect::Clamp::Floor0);
            // Attenuation, and 3.0's shadow range and falloff: neither the game
            // nor the renderer animates them.
            return {};
        }
        if (const i32 i = RecordOf(view.exported.attachments, objectId); i >= 0) {
            if (t.channel == Channel::Visibility)
                return view.Visibility(view.exported.attachments[static_cast<usize>(i)].visibilityTracks);
            return {};
        }
        if (const i32 i = RecordOf(view.exported.particleEmitters, objectId); i >= 0) {
            const FrameState::PE1FrameState& pe = fs.pe1States[static_cast<usize>(i)];
            if (t.channel == Channel::Visibility)
                return view.Visibility(view.exported.particleEmitters[static_cast<usize>(i)].visibilityTracks);
            switch (static_cast<P1>(property)) {
            case P1::EmissionRate: return Of({pe.emissionRate});
            case P1::Gravity: return Of({pe.gravity});
            case P1::Longitude: return Of({pe.longitude});
            case P1::Latitude: return Of({pe.latitude});
            case P1::Speed: return Of({pe.speed});
            case P1::Lifespan: return Of({pe.lifespan});
            default: return {};
            }
        }
        if (const i32 i = RecordOf(view.exported.particleEmitters2, objectId); i >= 0) {
            const FrameState::ParticleFrameState& pe = fs.particleStates[static_cast<usize>(i)];
            if (t.channel == Channel::Visibility)
                return view.Visibility(view.exported.particleEmitters2[static_cast<usize>(i)].visibilityTracks);
            switch (static_cast<P2>(property)) {
            case P2::Speed: return Of({pe.speed});
            case P2::Variation: return Of({pe.variation});
            case P2::Latitude: return Of({pe.coneAngle / (3.14159265358979323846f / 180.0f)});
            case P2::Gravity: return Of({pe.gravity});
            case P2::EmissionRate: return Of({pe.emissionRate});
            case P2::Width: return Of({pe.width});
            case P2::Length: return Of({pe.length});
            default: return {};
            }
        }
        if (const i32 i = RecordOf(view.exported.ribbonEmitters, objectId); i >= 0) {
            const FrameState::RibbonFrameState& rs = fs.ribbonStates[static_cast<usize>(i)];
            switch (t.channel) {
            case Channel::Visibility:
                return view.Visibility(view.exported.ribbonEmitters[static_cast<usize>(i)].visibilityTracks);
            case Channel::Color: return Of(rs.color);
            case Channel::Alpha: return Of({rs.alpha});
            case Channel::TextureIndex: return Of({static_cast<f32>(rs.slot)});
            case Channel::EmitterProperty:
                return static_cast<PR>(property) == PR::HeightAbove ? Of({rs.above}) : Of({rs.below});
            default: return {};
            }
        }
        if (const i32 i = RecordOf(view.exported.cornEmitters, objectId); i >= 0) {
            const FrameState::CornFrameState& cs = fs.cornStates[static_cast<usize>(i)];
            using PC = wem::Wc3CornProperty;
            switch (t.channel) {
            case Channel::Color: return Of(Vector3f{cs.color.x, cs.color.y, cs.color.z});
            case Channel::Alpha: return Of({cs.color.w});
            case Channel::EmitterProperty:
                switch (static_cast<PC>(property)) {
                case PC::Lifespan: return Of({cs.lifeSpanMul});
                case PC::EmissionRate: return Of({cs.emissionRateMul});
                case PC::Speed: return Of({cs.speedMul});
                default: return {};
                }
            default: return {}; // KPPV: the renderer gates a CORN on its bone chain alone.
            }
        }
        return {};
    }
    case wem::TrackTarget::Kind::MaterialLayer: {
        const i32 material = static_cast<i32>(t.material.slot);
        const i32 layer = static_cast<i32>(t.sub);
        if (t.channel == Channel::Alpha) {
            for (const FrameState::LayerAlphaState& a : fs.layerAlphas)
                if (a.materialId == material && a.layerIndex == layer)
                    return Of({a.alpha});
        } else if (t.channel == Channel::TextureIndex) {
            for (const FrameState::LayerTextureIdState& a : fs.layerTextureIds)
                if (a.materialId == material && a.layerIndex == layer && a.slot == FrameState::LayerTexSlot::Diffuse)
                    return Of({static_cast<f32>(a.textureId)});
        } else if (t.channel == Channel::Emissive) {
            for (const FrameState::LayerFresnelState& a : fs.layerFresnels)
                if (a.materialId == material && a.layerIndex == layer)
                    return Of({a.emissiveGain});
        }
        return {};
    }
    case wem::TrackTarget::Kind::MaterialFeature: {
        const wem::Material* source = wem::Resolve(view.document.models[0], t.material.slot, t.material.profile);
        if (!source)
            return {};
        const wem::MaterialFeature* feature = nullptr;
        for (const wem::MaterialFeature& candidate : source->Common().features)
            if (candidate.id == t.sub)
                feature = &candidate;
        if (!feature)
            return {};
        const i32 material = static_cast<i32>(t.material.slot);
        const i32 layer = static_cast<i32>(feature->layer);
        if (feature->kind() == wem::FeatureKind::Fresnel) {
            for (const FrameState::LayerFresnelState& a : fs.layerFresnels) {
                if (a.materialId != material || a.layerIndex != layer)
                    continue;
                if (t.channel == Channel::Color)
                    return Of(a.fresnelColor);
                if (t.channel == Channel::Alpha)
                    return Of({a.fresnelOpacity});
                if (t.channel == Channel::Weight)
                    return Of({a.fresnelTeamColor});
            }
            return {};
        }
        // A texture animation is a matrix in `FrameState`: read the exported
        // track the adapter reads, with the adapter's own defaults (C9).
        if (static_cast<usize>(material) >= view.exported.materials.size() ||
            static_cast<usize>(layer) >= view.exported.materials[material].layers.size())
            return {};
        const u32 txan = view.exported.materials[material].layers[layer].textureAnimationId;
        if (txan >= view.exported.textureAnimations.size())
            return {};
        const mdx::TextureAnimation& ta = view.exported.textureAnimations[txan];
        const auto vec3 = [](Vector3f fallback) {
            return [fallback](const mdx::Track<Vector3f>& track, i32 ms, i32 s, i32 e) {
                return io::EvaluateTrackVec3(track, ms, s, e, fallback);
            };
        };
        if (t.channel == Channel::UvTranslate)
            return Of(view.Read(ta.translationTracks, vec3({0, 0, 0})));
        if (t.channel == Channel::UvScale)
            return Of(view.Read(ta.scalingTracks, vec3({1, 1, 1})));
        if (t.channel == Channel::UvRotate) {
            const Quaternion q = view.Read(ta.rotationTracks, [](const mdx::Track<Quaternion>& track, i32 ms, i32 s, i32 e) {
                return io::EvaluateTrackQuat(track, ms, s, e, Quaternion{0, 0, 0, 1});
            });
            return Of({q.x, q.y, q.z, q.w});
        }
        return {};
    }
    case wem::TrackTarget::Kind::Section: {
        // One geoset per mesh for an `.mdx` import (C7), numbered as the export
        // map numbers it: not always the mesh's own index.
        if (t.mesh >= view.map.geosetsOfMesh.size() || view.map.geosetsOfMesh[t.mesh].empty())
            return {};
        const u32 geoset = view.map.geosetsOfMesh[t.mesh].front();
        if (geoset >= fs.geosetAlphas.size())
            return {};
        if (t.channel == Channel::Alpha)
            return Of({fs.geosetAlphas[geoset]});
        if (t.channel == Channel::Color)
            return Of(fs.geosetColors[geoset]);
        return {};
    }
    default:
        return {};
    }
}

/// The host's value for @p row: its channel sampled, or its rest when it has
/// none, which is what the renderer plays for a track nothing keys.
std::vector<f32> Host(const wem::Document& document, const edit::TrackRow& row, const edit::PoseTime& when) {
    std::vector<u8> bytes;
    if (row.channel != edit::kNoChannel) {
        const wem::AnimChannel* channel = document.models[0].animChannels.find(row.channel);
        bytes = edit::SampleChannel(document, 0, *channel, when);
    } else {
        bytes = edit::RestValue(document, 0, row);
    }
    std::vector<f32> out;
    if (row.type == wem::geom::AttrType::U32) {
        u32 v = 0;
        std::memcpy(&v, bytes.data(), sizeof(v));
        out.push_back(static_cast<f32>(v));
        return out;
    }
    out.resize(bytes.size() / sizeof(f32));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(f32));
    return out;
}

f32 Clamped(f32 v, Expect::Clamp clamp) {
    switch (clamp) {
    case Expect::Clamp::Floor0:
        return std::max(0.0f, v);
    case Expect::Clamp::Unit:
        return std::clamp(v, 0.0f, 1.0f);
    default:
        return v;
    }
}

struct C1Tally {
    u32 compared = 0;
    u32 notPlayed = 0;
    u32 misses = 0;
    /// Rows two channels claim — two records with one object id in the file
    /// (C2 finds the same): which of them the renderer's record carries is the
    /// export's to pick, so they are counted rather than compared.
    u32 ambiguous = 0;
    std::map<std::string, u32> byRow;
    std::map<std::string, u32> missesByRow;
    std::vector<std::string> failing;
};

/// Every row of @p document drawn as @p profile, sampled by the host and read by
/// the renderer from the export, at @p times of each of @p clips: one export
/// and one adapter for them all.
void CompareRows(const wem::Document& document, wem::ProfileId profile, const std::vector<u32>& clips,
                 const std::vector<std::vector<u32>>& times, C1Tally& tally, const std::string& label) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, profile);
    if (!result.ok())
        return;
    const mdx::Model& exported = *result.value;
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, profile);
    const io::MdxModelAdapter adapter(exported);

    std::vector<edit::TrackRow> rows;
    const wem::Model& model = document.models[0];
    for (u32 n = 0; n < model.nodes.size(); ++n)
        for (const edit::TrackRow& row : edit::NodeTracks(document, 0, n))
            rows.push_back(row);
    for (u32 slot = 0; slot < model.materialSlots.size(); ++slot)
        for (const edit::TrackRow& row : edit::MaterialTracks(document, 0, profile, slot))
            rows.push_back(row);
    for (u32 mesh = 0; mesh < model.meshes.size(); ++mesh)
        for (const edit::TrackRow& row : edit::GeosetTracks(document, 0, mesh))
            rows.push_back(row);
    std::erase_if(rows, [&](const edit::TrackRow& row) {
        u32 claims = 0;
        for (const wem::AnimChannel& channel : model.animChannels.channels)
            claims += edit::SameTarget(channel.target, row.target) ? 1u : 0u;
        tally.ambiguous += claims > 1 ? 1u : 0u;
        return claims > 1;
    });

    for (usize c = 0; c < clips.size(); ++c) {
    const u32 clip = clips[c];
    if (clip >= map.clipSequence.size() || map.clipSequence[clip] >= exported.sequences.size())
        continue;
    const u32 sequence = map.clipSequence[clip];
    const i32 start = static_cast<i32>(exported.sequences[sequence].intervalStart);
    const i32 end = static_cast<i32>(exported.sequences[sequence].intervalEnd);
    for (const u32 ms : times[c]) {
        if (static_cast<i32>(ms) > end - start)
            continue;
        ClipRef ref;
        ref.sequence = static_cast<i32>(sequence);
        ref.timeMs = start + static_cast<i32>(ms);
        PoseRequest request = PoseRequest::OneClip(ref);
        request.globalTimeMs = static_cast<i32>(ms);
        request.world = Matrix44f::identity();
        const FrameState fs = adapter.Evaluate(request);
        const RendererView view{document, exported, map, fs, start + static_cast<i32>(ms), start, end,
                                static_cast<i32>(ms)};
        for (const edit::TrackRow& row : rows) {
            const Expect expect = Renderer(view, row);
            if (expect.read != Read::Value) {
                tally.notPlayed += expect.read == Read::NotPlayed ? 1u : 0u;
                continue;
            }
            const std::vector<f32> host = Host(document, row, {clip, ms, static_cast<i32>(ms)});
            ++tally.compared;
            ++tally.byRow[row.nameKey];
            bool same = host.size() == expect.want.size();
            for (usize i = 0; same && i < host.size(); ++i) {
                const f32 got = Clamped(host[i], expect.clamp);
                same = std::abs(got - expect.want[i]) <= 1e-4f * std::max(1.0f, std::abs(expect.want[i]));
            }
            // A rotation is the same turn either way round.
            if (!same && row.type == wem::geom::AttrType::Quat && host.size() == 4 && expect.want.size() == 4) {
                same = true;
                for (usize i = 0; same && i < 4; ++i)
                    same = std::abs(host[i] + expect.want[i]) <= 1e-4f;
            }
            if (!same) {
                ++tally.misses;
                ++tally.missesByRow[row.nameKey];
                if (tally.failing.size() < 24) {
                    std::string line = label + " '" + document.clips[clip].name + "' " + edit::DescribeTarget(row.target) + " (" + row.nameKey +
                                       ") at " + std::to_string(ms) + " ms: host";
                    for (const f32 v : host)
                        line += " " + std::to_string(v);
                    line += ", renderer";
                    for (const f32 v : expect.want)
                        line += " " + std::to_string(v);
                    // The clip the host reads the channel in.
                    if (row.channel != edit::kNoChannel)
                        if (const wem::Clip* owner = wem::ClockOwner(document, 0, row.channel))
                            line += "; host keys it in '" + owner->name + "'";
                    tally.failing.push_back(line);
                }
            }
        }
    }
    }
}

} // namespace

TEST_CASE("every track samples as the renderer plays it keyed and at rest", "[anim][curves][c1]") {
    const wem::Document document = Import(EveryTrack());
    const wem::Model& model = document.models[0];
    REQUIRE(model.setFor(wem::ProfileId::Wc3Classic) != nullptr);
    REQUIRE(model.setFor(wem::ProfileId::Wc3Reforged) != nullptr);
    // Every row is keyed but the geosets nothing keys: C, which keys none of
    // them, plays each keyed row's keyed-elsewhere rest.
    C1Tally tally;
    std::vector<u32> every;
    for (u32 ms = 0; ms <= 1000; ++ms)
        every.push_back(ms);
    const std::vector<u32> abc = {ClipNamed(document, "A"), ClipNamed(document, "B"), ClipNamed(document, "C")};
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged})
        CompareRows(document, profile, abc, {every, every, every}, tally, wem::ToString(profile));
    std::cout << "C1: " << tally.compared << " samples compared, " << tally.notPlayed << " not played, "
              << tally.misses << " disagreeing" << std::endl;
    for (const std::string& line : tally.failing)
        std::cout << "  " << line << std::endl;
    CHECK(tally.misses == 0u);
    // Every kind of row reached: the light's four, both emitters', the
    // ribbon's, the PopcornFX emitter's (its lifespan: no other row the
    // renderer reports is one), the layers', the fresnel's, the texture
    // animation's and the geosets'.
    for (const char* key : {"edit.panel.color", "edit.panel.intensity", "track.ambient_color",
                            "track.ambient_intensity", "edit.field.emission_rate", "edit.field.longitude",
                            "edit.field.variation", "edit.field.height_above", "edit.field.texture_slot",
                            "edit.field.lifespan", "track.alpha", "track.texture", "track.emissive", "track.fresnel_color",
                            "track.fresnel_team", "track.uv_rotation", "track.color", "track.visibility"}) {
        INFO(key);
        CHECK(tally.byRow[key] > 0u);
    }
}

TEST_CASE("a keyed track rests at the game default and not the static", "[anim][curves][c1]") {
    // The asymmetry of §7.2, for every track that has it: in C, which keys none
    // of them, each keyed track plays its keyed-elsewhere rest, and that is not
    // what it played before anything keyed it.
    const wem::Document document = Import(EveryTrack());
    const u32 c = ClipNamed(document, "C");
    u32 differing = 0;
    for (const edit::TrackRow& row : edit::AllTracks(document, 0)) {
        if (row.channel == edit::kNoChannel)
            continue;
        const wem::AnimChannel* channel = document.models[0].animChannels.find(row.channel);
        REQUIRE(channel != nullptr);
        const edit::TrackRests rests = edit::RestsOf(document, 0, row.target, row.type);
        INFO(edit::DescribeTarget(row.target));
        CHECK(edit::RestValue(document, 0, *channel) == rests.keyedElsewhere);
        CHECK(edit::SampleChannel(document, 0, *channel, {c, 500, 500}) == rests.keyedElsewhere);
        differing += rests.differ() ? 1u : 0u;
    }
    CHECK(differing > 20u);
    // And the geoset nothing keys rests at its static alpha.
    for (const edit::TrackRow& row : edit::GeosetTracks(document, 0, 1)) {
        if (row.target.channel != wem::Channel::Alpha)
            continue;
        f32 alpha = 0;
        const std::vector<u8> rest = edit::RestValue(document, 0, row);
        REQUIRE(rest.size() == sizeof(f32));
        std::memcpy(&alpha, rest.data(), sizeof(alpha));
        CHECK(std::abs(alpha - 0.4f) < 1e-6f);
    }
}

TEST_CASE("every attribute track samples as the renderer plays it across the corpus",
          "[anim][curves][c1][corpus]") {
    const fs::path root = CorpusRoot();
    REQUIRE(fs::exists(root));
    u32 limit = ~0u;
    if (const char* v = std::getenv("WDX_C1_CORPUS_LIMIT"); v && *v)
        limit = static_cast<u32>(std::strtoul(v, nullptr, 10));
    u32 models = 0;
    u32 sequences = 0;
    C1Tally tally;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && models < limit; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".mdx")
            continue;
        const std::vector<u8> bytes = ReadFile(it->path());
        if (bytes.empty())
            continue;
        wem::MdxConverter converter;
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        if (!imported.ok() || imported->models.empty())
            continue;
        const wem::Document& document = *imported.value;
        const edit::TimelineClips clips = edit::ListTimelineClips(document, 0);
        if (clips.animations.empty())
            continue;
        ++models;
        std::vector<std::vector<u32>> times;
        for (const u32 clip : clips.animations) {
            ++sequences;
            const u32 duration = edit::ClipMs(document.clips[clip]);
            times.emplace_back();
            for (u32 k = 0; k < 5; ++k)
                times.back().push_back(duration * k / 4);
        }
        CompareRows(document, document.defaultProfile, clips.animations, times, tally, it->path().filename().string());
    }
    std::cout << "C1 corpus: " << models << " models, " << sequences << " sequences, " << tally.compared
              << " attribute samples compared, " << tally.notPlayed << " not played, " << tally.misses
              << " disagreeing, " << tally.ambiguous << " rows two channels claim" << std::endl;
    for (const auto& [key, count] : tally.byRow)
        std::cout << "  " << key << ": " << count << " compared, "
                  << (tally.missesByRow.count(key) ? tally.missesByRow.at(key) : 0u) << " disagreeing" << std::endl;
    for (const std::string& line : tally.failing)
        std::cout << "  " << line << std::endl;
    REQUIRE(models > 0u);
    REQUIRE(tally.compared > 0u);
    CHECK(tally.misses == 0u);
}

// ---------------------------------------------------------------------------
// A clip of another game reads by its own rule (WEM_ANIMATION_RUNTIME_DESIGN.md
// §7.1): the one intended change to what the editor shows
// ---------------------------------------------------------------------------

TEST_CASE("an .m3 clip in a Warcraft III document previews as StarCraft II plays it", "[anim][rule]") {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    wem::Node bone;
    bone.name = "bone";
    bone.kind = wem::NodeKind::Bone;
    model.nodes.add(bone);
    wem::AnimChannel channel;
    channel.id = 1;
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = 0;
    channel.target.channel = wem::Channel::Translation;
    channel.valueType = wem::geom::AttrType::F32x3;
    model.animChannels.add(channel);

    // A looping 1 s clip whose only track stops at 0.5 s.
    wem::Clip clip;
    clip.name = "Walk";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.looping = true;
    clip.native.set("sequenceId", 0);
    wem::SubTrack track;
    track.channel = 1;
    track.times = {0.0f, 0.5f};
    for (const Vector3f& v : {Vector3f{0, 0, 0}, Vector3f{10, 0, 0}}) {
        const u8* bytes = reinterpret_cast<const u8*>(&v);
        track.values.insert(track.values.end(), bytes, bytes + sizeof(v));
    }
    clip.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(clip);

    // Either rule holds the track past its last key. On the clip's end
    // StarCraft II is back at the start; read as Warcraft III, the clip held.
    document.clips[0].readRule = wem::ReadRule::Sc2;
    CHECK(edit::PoseNodes(document, 0, edit::PoseTime{0, 750, 750}).t[0].x == Catch::Approx(10.0f));
    CHECK(edit::PoseNodes(document, 0, edit::PoseTime{0, 1000, 1000}).t[0].x == Catch::Approx(0.0f).margin(1e-6));
    document.clips[0].readRule = wem::ReadRule::Wc3;
    CHECK(edit::PoseNodes(document, 0, edit::PoseTime{0, 750, 750}).t[0].x == Catch::Approx(10.0f));
    CHECK(edit::PoseNodes(document, 0, edit::PoseTime{0, 1000, 1000}).t[0].x == Catch::Approx(10.0f));
}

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

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "io/mdx_animation.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>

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

/// Whether WEM's own rest (`worldBind`) is known to part from the renderer's
/// for @p node: an MDX particle-space bit imported as `NodeFlags::ModelSpace`,
/// which `worldBind` reads as "local is world", or a `DontInheritTranslation`
/// node, whose parent's pivot `worldBind` drops and the renderer adds back. On
/// such a chain the renderer's rest is still the pivot; `worldBind` is not.
bool WemRestParts(const wem::NodeTree& tree, u32 node) {
    for (u32 at = node, guard = 0; at < tree.size() && guard <= tree.size(); at = tree.nodes[at].parent, ++guard)
        if (wem::hasFlag(tree.nodes[at].flags, wem::NodeFlags::ModelSpace) ||
            wem::hasFlag(tree.nodes[at].flags, wem::NodeFlags::DontInheritTranslation))
            return true;
    return false;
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

TEST_CASE("at rest every marker frame is worldBind", "[anim][a1]") {
    wem::Document document = Import(FlaggedRig());
    document.clips.clear();
    const edit::NodePose pose = edit::PoseNodes(document, 0, {});
    const wem::NodeTree& tree = document.models[0].nodes;
    u32 parted = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        INFO(tree.nodes[n].name);
        // The renderer's rest, whatever the flags: the pivot.
        CHECK(Close(pose.frame[n], PivotFrame(tree.nodes[n]), 1e-4f));
        CHECK(Close(pose.skin[n], Matrix44f::identity(), 1e-5f));
        if (WemRestParts(tree, n)) {
            ++parted;
            continue;
        }
        CHECK(Close(pose.frame[n], wem::ToMatrix(tree.worldBind(n)), 1e-4f));
    }
    // The rig's flagged nodes: t, tr, ts, trs and the one under tr.
    CHECK(parted == 5u);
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
    u32 restParted = 0;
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
        // At rest every marker stands on worldBind.
        wem::Document rest = document;
        rest.clips.clear();
        const edit::NodePose pose = edit::PoseNodes(rest, 0, {});
        const wem::NodeTree& tree = rest.models[0].nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            if (tree.nodes[n].kind == wem::NodeKind::Camera)
                continue;
            if (!Close(pose.frame[n], PivotFrame(tree.nodes[n]), 1e-3f))
                ++restOffPivot;
            if (WemRestParts(tree, n)) {
                ++restParted;
                continue;
            }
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
              << " off worldBind (" << restParted
              << " nodes on a ModelSpace or DontInheritTranslation chain, where worldBind is known "
                 "to part from the renderer, not compared)"
              << std::endl;
    for (const std::string& line : failing)
        std::cout << "  " << line << std::endl;
    REQUIRE(models > 0u);
    CHECK(misses == 0u);
    CHECK(restOffPivot == 0u);
    CHECK(restMisses == 0u);
}

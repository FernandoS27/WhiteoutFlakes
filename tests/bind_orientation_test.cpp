// ============================================================================
// BO3 — a carrier's bind turn reaches an `.mdx` as keys
// (EDIT_MODE_BIND_ORIENTATION_DESIGN.md §3; EDIT_MODE_BIND_ORIENTATION_PLAN.md
// BO3).
//
// The game never reads an attachment's, an emitter's, a light's, an event's or
// a collision shape's `BPOS` frame (§8.1), so a turn the document gives one at
// rest is written into its rotation track, applied first, and every node under
// it takes the turn back so it stays where it stood.
//
// Witnessed the way the claim is about: both exports, before and after the
// turns, read back by `MdxHierarchy` — the renderer's own evaluator — and
// stepped a millisecond at a time through every sequence and the global loop.
// A turned carrier's frame must be the unturned one turned by `O` first; every
// other node's frame must not move. At 800 (Classic) and at 1800 alike.
// ============================================================================

#include "io/mdx_animation.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/mdx_math.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/optimize.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr u32 kNoGlobal = mdx::Track<f32>::kNoGlobalSequence;

Quaternion AxisAngle(Vector3f axis, f32 degrees) {
    return Quaternion::from_axis_angle(axis.normalized(), degrees * 3.14159265f / 180.0f);
}

mdx::Track<Quaternion> Turns(std::vector<u32> times, std::vector<Quaternion> keys,
                             u32 global = kNoGlobal) {
    mdx::Track<Quaternion> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.globalSequenceId = global;
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    track.keyCount = track.timestamps.size();
    return track;
}

/// Hermite: each key is a value and two DERIVATIVES, the case whose tangents
/// take only the turn.
mdx::Track<Vector3f> HermiteMoves(std::vector<u32> times, std::vector<Vector3f> keys) {
    mdx::Track<Vector3f> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Hermite;
    track.globalSequenceId = kNoGlobal;
    track.timestamps = std::move(times);
    for (const Vector3f& key : keys) {
        track.keys_data.push_back(key);
        track.keys_data.push_back(Vector3f{1.5f, -2.0f, 4.0f});
        track.keys_data.push_back(Vector3f{-3.0f, 0.5f, 2.0f});
    }
    track.keyCount = track.timestamps.size();
    return track;
}

mdx::Track<Vector3f> Moves(std::vector<u32> times, std::vector<Vector3f> keys) {
    mdx::Track<Vector3f> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.globalSequenceId = kNoGlobal;
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    track.keyCount = track.timestamps.size();
    return track;
}

mdx::Node Named(const char* name, u32 id, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = id;
    node.parentId = parent;
    return node;
}

/// Three sequences and a global loop. Under a keyed root bone: an attachment
/// with no track, one keyed in sequences 1 and 3 of 3, one on the loop, an
/// emitter with an attachment and a bone under it, a billboarded attachment
/// and one with a non-uniform scale track.
mdx::Model Fixture() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "carriers";
    for (const auto& [name, start] : {std::pair{"Stand", 0u}, {"Walk", 2000u}, {"Attack", 4000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    model.globalSequences = {1500};
    const u32 none = mdx::Node::NO_PARENT;
    model.pivotPoints.assign(9, Vector3f{0, 0, 0});
    const auto at = [&](u32 id, Vector3f p) { model.pivotPoints[id] = p; };

    mdx::Bone root;
    root.node = Named("root", 0, none);
    root.node.rotationTracks =
        Turns({0, 500, 2000, 3000}, {Quaternion{0, 0, 0, 1}, AxisAngle({0, 0, 1}, 30.0f),
                                     AxisAngle({1, 0, 0}, 20.0f), Quaternion{0, 0, 0, 1}});
    model.bones.push_back(root);
    mdx::Bone tip;
    tip.node = Named("tip", 1, 8);
    model.bones.push_back(tip);
    at(0, {0, 0, 0});
    at(1, {5, 9, 65});

    mdx::Attachment still;
    still.node = Named("Still Ref", 2, 0);
    model.attachments.push_back(still);
    at(2, {10, 0, 50});
    mdx::Attachment keyed;
    keyed.node = Named("Keyed Ref", 3, 0);
    keyed.node.rotationTracks =
        Turns({0, 1000, 4000, 5000}, {Quaternion{0, 0, 0, 1}, AxisAngle({0, 1, 0}, 60.0f),
                                      AxisAngle({1, 1, 0}, -40.0f), Quaternion{0, 0, 0, 1}});
    model.attachments.push_back(keyed);
    at(3, {-10, 5, 40});
    mdx::Attachment loop;
    loop.node = Named("Loop Ref", 4, 0);
    loop.node.rotationTracks =
        Turns({0, 750, 1500}, {Quaternion{0, 0, 0, 1}, AxisAngle({0, 1, 0}, 90.0f), Quaternion{0, 0, 0, 1}}, 0);
    model.attachments.push_back(loop);
    at(4, {0, 10, 30});
    mdx::Attachment child;
    child.node = Named("Child Ref", 5, 8);
    child.node.translationTracks = Moves({2000, 3000}, {Vector3f{0, 0, 0}, Vector3f{3, 0, 0}});
    child.node.rotationTracks = Turns({0, 1000}, {Quaternion{0, 0, 0, 1}, AxisAngle({0, 0, 1}, 45.0f)});
    model.attachments.push_back(child);
    at(5, {8, 5, 70});
    mdx::Attachment board;
    board.node = Named("Board Ref", 6, 0);
    board.node.flags = mdx::Node::NodeFlag::Billboarded;
    model.attachments.push_back(board);
    at(6, {0, -10, 50});
    mdx::Attachment squash;
    squash.node = Named("Squash Ref", 7, 0);
    squash.node.scalingTracks = Moves({0, 1000}, {Vector3f{1, 1, 1}, Vector3f{2, 1, 1}});
    model.attachments.push_back(squash);
    at(7, {0, 0, 20});

    mdx::ParticleEmitter2 spray;
    spray.node = Named("Spray", 8, 0);
    spray.node.translationTracks =
        HermiteMoves({2000, 2500, 3000}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 10}, Vector3f{0, 0, 0}});
    spray.node.rotationTracks = Turns({0, 1000}, {AxisAngle({1, 0, 0}, 10.0f), AxisAngle({0, 1, 0}, -25.0f)});
    model.particleEmitters2.push_back(spray);
    at(8, {5, 5, 60});
    return model;
}

u32 NodeNamed(const wem::NodeTree& tree, const std::string& name) {
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

/// The renderer's frame of every node at @p ms in @p sequence: rows 0..2 its
/// axes, row 3 its pivot.
std::vector<Matrix44f> FramesAt(const io::MdxHierarchy& hierarchy, const mdx::Model& file,
                                const mdx::Sequence& sequence, i32 ms) {
    std::vector<Matrix44f> bones, all;
    hierarchy.Evaluate(ms, static_cast<i32>(sequence.intervalStart), static_cast<i32>(sequence.intervalEnd),
                       file.globalSequences, bones, all, nullptr, ms);
    for (usize i = 0; i < all.size(); ++i)
        all[i] = wem::FrameFromSkin(all[i], hierarchy.Nodes()[i].pivot);
    return all;
}

f32 Gap(const Matrix44f& a, const Matrix44f& b, f32 size) {
    f32 worst = 0;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            worst = std::max(worst, std::fabs(a.data[r][c] - b.data[r][c]));
    for (int c = 0; c < 3; ++c)
        worst = std::max(worst, std::fabs(a.data[3][c] - b.data[3][c]) / size);
    return worst;
}

} // namespace

TEST_CASE("a carrier's bind turn is played by its keys, and its children stay", "[bpos][orient][render]") {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(Fixture());
    REQUIRE(imported.ok());
    wem::Document before = std::move(*imported.value);
    wem::NodeTree& tree = before.models.front().nodes;
    wem::SeedBindFrames(tree);
    const u32 entry = tree.bindFrameEntry();
    REQUIRE(entry != wem::kInvalidIndex);

    // Each carrier oriented on its own, about its pivot: what Orient writes.
    const std::map<std::string, Quaternion> turns = {
        {"Still Ref", AxisAngle({0, 0, 1}, 90.0f)},   {"Keyed Ref", AxisAngle({1, 0, 0}, -35.0f)},
        {"Loop Ref", AxisAngle({1, 1, 1}, 50.0f)},    {"Spray", AxisAngle({0, 1, 0}, 70.0f)},
        {"Child Ref", AxisAngle({1, 0, 0}, 25.0f)},   {"Board Ref", AxisAngle({0, 0, 1}, 45.0f)},
        {"Squash Ref", AxisAngle({0, 1, 0}, 30.0f)},
    };
    wem::Document after = before;
    wem::NodeTree& turned = after.models.front().nodes;
    for (const auto& [name, o] : turns) {
        const u32 n = NodeNamed(turned, name);
        REQUIRE(n != wem::kInvalidNode);
        REQUIRE(entry < turned.nodes[n].poses.size());
        turned.nodes[n].poses[entry].rotation = o;
    }

    const std::vector<u32> ids = wem::MdxExportMapOf(after, 0, after.defaultProfile).nodeObjectId;
    for (const u32 version : {800u, 1800u}) {
        INFO("version " << version);
        wem::Result<mdx::Model> wasFile = converter.toMdx(before, before.defaultProfile, version);
        wem::Result<mdx::Model> nowFile = converter.toMdx(after, after.defaultProfile, version);
        REQUIRE(wasFile.ok());
        REQUIRE(nowFile.ok());

        // Two warnings: the billboarded node is left alone, and the squashed
        // one's turn is played after its scale.
        u32 billboard = 0, squash = 0;
        for (const wem::Diagnostic& said : nowFile.diagnostics.all()) {
            billboard += said.code == wem::DiagCode::FeatureDropped &&
                         said.where.index == NodeNamed(turned, "Board Ref");
            squash += said.code == wem::DiagCode::AnimTrackApproximated &&
                      said.where.index == NodeNamed(turned, "Squash Ref");
        }
        CHECK(billboard == 1);
        CHECK(squash == 1);

        // The file's frames for carriers are the identity, the turn being the
        // keys'; read by nothing in the game, written where the chunk is.
        if (version >= 900) {
            REQUIRE(nowFile.value->bindPoses.size() >= nowFile.value->pivotPoints.size());
            for (const auto& [name, o] : turns) {
                const std::array<f32, 12>& frame = nowFile.value->bindPoses[ids[NodeNamed(turned, name)]];
                CHECK(frame[0] == 1.0f);
                CHECK(frame[4] == 1.0f);
                CHECK(frame[8] == 1.0f);
                CHECK(frame[1] == 0.0f);
            }
        } else {
            CHECK(nowFile.value->bindPoses.empty());
        }

        io::MdxHierarchy was, now;
        was.Build(*wasFile.value);
        now.Build(*nowFile.value);
        const f32 size = 100.0f;
        f32 worstTurned = 0, worstStill = 0;
        u64 sampled = 0;
        for (const mdx::Sequence& sequence : nowFile.value->sequences) {
            for (i32 ms = static_cast<i32>(sequence.intervalStart); ms <= static_cast<i32>(sequence.intervalEnd);
                 ++ms) {
                const std::vector<Matrix44f> a = FramesAt(was, *wasFile.value, sequence, ms);
                const std::vector<Matrix44f> b = FramesAt(now, *nowFile.value, sequence, ms);
                for (u32 n = 0; n < turned.size(); ++n) {
                    if (ids[n] == wem::kInvalidIndex)
                        continue;
                    const i32 i = was.ObjectIdToNodeIndex(static_cast<i32>(ids[n]));
                    const i32 j = now.ObjectIdToNodeIndex(static_cast<i32>(ids[n]));
                    REQUIRE(i >= 0);
                    REQUIRE(j >= 0);
                    const std::string& name = turned.nodes[n].name;
                    if (name == "Squash Ref")
                        continue; // approximated, and said so
                    const auto turn = turns.find(name);
                    const bool kept = turn == turns.end() || name == "Board Ref";
                    // Turned first: `M(O) . F`, the frame's axes turned in place.
                    wem::Transform o;
                    if (!kept)
                        o.rotation = turn->second;
                    const Matrix44f expected = wem::ToMatrix(o) * a[static_cast<usize>(i)];
                    const f32 gap = Gap(b[static_cast<usize>(j)], expected, size);
                    (kept ? worstStill : worstTurned) = std::max(kept ? worstStill : worstTurned, gap);
                    ++sampled;
                }
            }
        }
        std::printf("[orient] v%u: %llu frames; worst turned carrier %.3e, worst kept node %.3e\n", version,
                    static_cast<unsigned long long>(sampled), static_cast<double>(worstTurned),
                    static_cast<double>(worstStill));
        CHECK(sampled > 20000);
        CHECK(worstTurned < 1e-5f);
        CHECK(worstStill < 1e-5f);
    }
}

TEST_CASE("the bones the game aims are named as its tokenizer finds them", "[bpos][lookat]") {
    // BO6: `SetUnitLookAt` names the head or the chest, the attack turns the
    // turret; each found as a token of the name, without case.
    for (const char* name : {"bone_head", "Bone_Head", "BONE_CHEST", "Bone_Turret", "Bone_Head Ref", "x;bone_chest"})
        CHECK(wem::IsWarcraftLookAtBoneName(name));
    for (const char* name : {"bone_hand", "bone_foot", "bone_head_jnt", "head", "Bone_Head2", ""})
        CHECK_FALSE(wem::IsWarcraftLookAtBoneName(name));
}

TEST_CASE("a turned bone the game aims is said at export", "[bpos][lookat]") {
    // Classic aims model +X whatever the frame is; 3.0 aims the frame's +X.
    mdx::Model source = Fixture();
    source.bones[0].node.name = "Bone_Head";
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::NodeTree& tree = document.models.front().nodes;
    wem::SeedBindFrames(tree);
    const u32 head = NodeNamed(tree, "Bone_Head");
    REQUIRE(head != wem::kInvalidNode);
    const auto said = [&](u32 version, wem::Severity severity) {
        wem::Result<mdx::Model> file = converter.toMdx(document, document.defaultProfile, version);
        REQUIRE(file.ok());
        u32 count = 0;
        for (const wem::Diagnostic& d : file.diagnostics.all())
            count += d.where.kind == wem::ElementKind::Node && d.where.index == head && d.severity == severity &&
                     d.message.find("+X") != std::string::npos;
        return count;
    };
    // Unturned, nothing is said.
    CHECK(said(800, wem::Severity::Warning) == 0);
    CHECK(said(1800, wem::Severity::Info) == 0);
    // Under a degree, still nothing.
    tree.nodes[head].poses[tree.bindFrameEntry()].rotation = AxisAngle({0, 0, 1}, 0.5f);
    CHECK(said(800, wem::Severity::Warning) == 0);
    tree.nodes[head].poses[tree.bindFrameEntry()].rotation = AxisAngle({0, 0, 1}, 20.0f);
    CHECK(said(800, wem::Severity::Warning) == 1);
    CHECK(said(1800, wem::Severity::Info) == 1);
    CHECK(said(1800, wem::Severity::Warning) == 0);
}

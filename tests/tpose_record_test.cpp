// ============================================================================
// T3 — the stored T-pose (EDIT_MODE_TPOSE_DESIGN.md §7; EDIT_MODE_TPOSE_PLAN.md
// §6.2).
//
// A recovered pose is a `TestPose` like any other, with each node's turn in its
// own `poseDeltas` and, beside it, where that turn came from. What this holds:
// the pair round-trips through a `.wem`; a `NODE` written before v12 reads with
// no sources and a `MODL` before v5 with no T-pose; removing a node takes its
// delta AND its source; a re-solve keeps every joint a person set; and no
// exporter writes a byte of any of it.
//
// Built in memory, so it needs no corpus.
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/models/wem/writer.h>

#include "whiteout/models/wem/chunk_tags.h"

#include "edit/tpose_edits.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    return node;
}

/// An HD-named figure with two arms and two legs, bent at every joint, and one
/// clip that bends the elbows and knees about one axis — enough for the record
/// to name the limbs and for the hinge to be measured.
mdx::Model Figure() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "tpose";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);

    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},  // 0
        {"spine_02_bind_jnt", 0, Vector3f{0, 0, 80}},                   // 1
        {"L_upr_arm_bind_jnt", 1, Vector3f{0, 10, 95}},                 // 2
        {"L_lwr_arm_bind_jnt", 2, Vector3f{8, 22, 88}},                 // 3
        {"bone_hand_left", 3, Vector3f{14, 30, 80}},                    // 4
        {"R_upr_arm_bind_jnt", 1, Vector3f{0, -10, 95}},                // 5
        {"R_lwr_arm_bind_jnt", 5, Vector3f{8, -22, 88}},                // 6
        {"bone_hand_right", 6, Vector3f{14, -30, 80}},                  // 7
        {"L_leg_01_bind_jnt", 0, Vector3f{0, 6, 55}},                   // 8
        {"L_leg_02_bind_jnt", 8, Vector3f{6, 6, 30}},                   // 9
        {"bone_foot_left", 9, Vector3f{2, 6, 4}},                       // 10
        {"R_leg_01_bind_jnt", 0, Vector3f{0, -6, 55}},                  // 11
        {"R_leg_02_bind_jnt", 11, Vector3f{6, -6, 30}},                 // 12
        {"bone_foot_right", 12, Vector3f{2, -6, 4}},                    // 13
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node = MakeNode(std::get<0>(bones[b]), b, std::get<1>(bones[b]));
        // Every elbow and knee bends about +Y, by six turns: the hinge is
        // measured, so it has to be there to be measured.
        if (b == 3 || b == 6 || b == 9 || b == 12) {
            mdx::Track<Quaternion>& turn = bone.node.rotationTracks;
            turn.isUsed = true;
            turn.interpolationType = mdx::InterpolationType::Linear;
            for (u32 k = 0; k < 6; ++k) {
                const f32 half =
                    (10.0f + 10.0f * static_cast<f32>(k)) * 3.14159265358979323846f / 360.0f;
                turn.timestamps.push_back(k * 100);
                turn.keys_data.push_back(Quaternion{0, std::sin(half), 0, std::cos(half)});
            }
            turn.keyCount = turn.timestamps.size();
        }
        model.bones.push_back(bone);
        model.pivotPoints.push_back(std::get<2>(bones[b]));
    }
    return model;
}

wem::Document Import() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(Figure());
    REQUIRE(result.ok());
    wem::EnsureRig(result.value->models.front());
    return std::move(*result.value);
}

wem::Document ReadBack(const std::vector<u8>& bytes) {
    wem::Parser parser;
    std::optional<wem::Document> read =
        parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
    REQUIRE(read.has_value());
    return std::move(*read);
}

u32 NodeNamed(const wem::Document& document, const std::string& name) {
    const wem::NodeTree& tree = document.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

/// The chunk data's end: the next chunk's offset, or the index table's.
u32 ChunkEnd(const wem::WEMHeader& header, const std::vector<wem::IndexEntry>& entries,
             const wem::IndexEntry& entry, std::size_t size) {
    u32 end = header.indexOffset > entry.offset ? header.indexOffset : static_cast<u32>(size);
    for (const wem::IndexEntry& other : entries)
        if (other.offset > entry.offset && other.offset < end)
            end = other.offset;
    return end;
}

} // namespace

namespace {

/// The rules these cases solve under: a strict T, band off. They test the
/// mechanics on rigs already in HD's pose, which the default canon (R§2)
/// would leave alone.
wem::TPoseRules Tee() {
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    return rules;
}

} // namespace

TEST_CASE("a solved T-pose round-trips through a .wem", "[tpose][record]") {
    wem::Document document = Import();
    wem::Model& model = document.models.front();
    const wem::TPoseResult result = wem::SolveTPose(document, 0, Tee());
    REQUIRE_FALSE(result.empty());

    const edit::SkinSetupEdit step = edit::StoreTPose(model, result);
    REQUIRE_FALSE(step.empty());
    REQUIRE(model.tPose != wem::kInvalidIndex);
    REQUIRE(model.testPoses[model.tPose].name == std::string(edit::kReposeName));
    // Rest is the base: a T-pose is what the rig SHOULD rest in.
    CHECK(model.testPoses[model.tPose].clip == wem::kInvalidIndex);

    // Every source value, one node each, so an enum written short shows.
    for (u32 n = 0; n < model.nodes.size(); ++n)
        model.nodes.nodes[n].skin.poseSources[model.tPose] =
            static_cast<wem::TPoseSource>(n % 6);

    CHECK_FALSE(wem::Validate(document, wem::ValidateLevel::Structural).hasErrors());

    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(document);
    REQUIRE_FALSE(bytes.empty());
    const wem::Document read = ReadBack(bytes);
    REQUIRE(read.models.size() == 1u);
    const wem::Model& back = read.models.front();
    CHECK(back.tPose == model.tPose);
    REQUIRE(back.testPoses.size() == model.testPoses.size());
    CHECK(back.testPoses[back.tPose].name == model.testPoses[model.tPose].name);
    REQUIRE(back.nodes.size() == model.nodes.size());
    for (u32 n = 0; n < back.nodes.size(); ++n) {
        CAPTURE(n);
        CHECK(back.nodes.nodes[n].skin.poseDeltas == model.nodes.nodes[n].skin.poseDeltas);
        CHECK(back.nodes.nodes[n].skin.poseSources == model.nodes.nodes[n].skin.poseSources);
    }

    // And the stored pose reads back as the solve handed it over: every row,
    // in the solve's own shape, whatever order the tree walk finds them in.
    const wem::TPoseResult stored = edit::StoredTPose(back);
    REQUIRE(stored.joints.size() == result.joints.size());
    for (const wem::TPoseJoint& solved : result.joints) {
        CAPTURE(solved.node);
        const auto read = std::find_if(stored.joints.begin(), stored.joints.end(),
                                       [&](const wem::TPoseJoint& one) { return one.node == solved.node; });
        REQUIRE(read != stored.joints.end());
        const Quaternion a = read->turn, b = solved.turn;
        CHECK(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) > 1.0f - 1e-5f);
    }
}

TEST_CASE("a MODL written before v5 has no T-pose", "[tpose][record]") {
    // `tPose` is the model record's v5 field, and every field after it came
    // later still, so a build without it wrote the record up to it and no
    // further. Cut from it to the chunk's end and stamp the chunk v4: this is
    // the file such a build would have produced.
    wem::Document document = Import();
    wem::Model& model = document.models.front();
    model.testPoses.push_back(wem::TestPose{});
    model.tPose = 0x7B05E123u; // Recognisable in the bytes.

    wem::Writer writer;
    std::vector<u8> bytes = writer.write(document);
    REQUIRE_FALSE(bytes.empty());
    wem::WEMHeader header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    std::vector<wem::IndexEntry> entries(header.indexCount);
    std::memcpy(entries.data(), bytes.data() + header.indexOffset,
                entries.size() * sizeof(wem::IndexEntry));

    bool cut = false;
    u32 gone = 0;
    for (u32 i = 0; i < header.indexCount && !cut; ++i) {
        wem::IndexEntry& entry = entries[i];
        if (entry.tag != wem::ChunkTagTraits<wem::Model>::value)
            continue;
        REQUIRE(entry.count == 1u);
        const u32 end = ChunkEnd(header, entries, entry, bytes.size());
        for (u32 at = entry.offset; at + 4 <= end; ++at) {
            u32 word = 0;
            std::memcpy(&word, bytes.data() + at, 4);
            if (word != 0x7B05E123u)
                continue;
            gone = end - at;
            bytes.erase(bytes.begin() + at, bytes.begin() + end);
            entry.version = 4;
            cut = true;
            break;
        }
        // The index and the header both move with the bytes that went.
        if (cut) {
            for (wem::IndexEntry& other : entries)
                if (other.offset > entry.offset)
                    other.offset -= gone;
            header.indexOffset -= gone;
            std::memcpy(bytes.data(), &header, sizeof(header));
            std::memcpy(bytes.data() + header.indexOffset, entries.data(),
                        entries.size() * sizeof(wem::IndexEntry));
        }
    }
    REQUIRE(cut);

    const wem::Document read = ReadBack(bytes);
    REQUIRE(read.models.size() == 1u);
    CHECK(read.models.front().tPose == wem::kInvalidIndex);
    CHECK(read.models.front().nodes.size() == document.models.front().nodes.size());
}

TEST_CASE("removing a node takes its delta and its source", "[tpose][record]") {
    wem::Document document = Import();
    wem::Model& model = document.models.front();
    edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee()));
    const u32 slot = model.tPose;
    REQUIRE(slot != wem::kInvalidIndex);
    const u32 hand = NodeNamed(document, "bone_hand_right");
    REQUIRE(hand != wem::kInvalidNode);
    model.nodes.nodes[hand].skin.poseSources[slot] = wem::TPoseSource::You;

    const std::size_t was = model.nodes.size();
    const std::vector<std::string> names = [&] {
        std::vector<std::string> out;
        for (const wem::Node& node : model.nodes.nodes)
            if (node.name != "bone_hand_right")
                out.push_back(node.name);
        return out;
    }();
    wem::Diagnostics out;
    REQUIRE(wem::RemoveNode(model.nodes, hand, wem::RemovePolicy::ReparentChildren,
                            wem::SkinPolicy::Refuse, false)
                .removed);
    wem::CompactNodes(model.nodes, {}, out);
    REQUIRE(model.nodes.size() == was - 1);
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        CAPTURE(n);
        CHECK(model.nodes.nodes[n].name == names[n]);
        // Whatever it kept, the two lists still agree: the record went with the
        // node rather than being left behind under a shifted index.
        const wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        CHECK(skin.poseSources.size() == skin.poseDeltas.size());
        CHECK(skin.poseSources[slot] != wem::TPoseSource::You);
    }
    CHECK_FALSE(wem::Validate(document, wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("a re-solve keeps what you set by hand", "[tpose][record]") {
    wem::Document document = Import();
    wem::Model& model = document.models.front();
    edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee()));
    const u32 slot = model.tPose;
    REQUIRE(slot != wem::kInvalidIndex);

    const u32 elbow = NodeNamed(document, "L_lwr_arm_bind_jnt");
    REQUIRE(elbow != wem::kInvalidNode);
    const Quaternion mine = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.4f);
    REQUIRE(edit::WriteReposeDelta(model, elbow, wem::PoseDelta{mine, Vector3f{0, 0, 0}}));
    CHECK(model.nodes.nodes[elbow].skin.poseSources[slot] == wem::TPoseSource::You);

    wem::TPoseInputs inputs;
    inputs.keep = slot;
    const wem::TPoseResult again = wem::SolveTPose(document, 0, Tee(), inputs);
    bool kept = false;
    for (const wem::TPoseJoint& joint : again.joints) {
        if (joint.node != elbow)
            continue;
        kept = true;
        CHECK(joint.source == wem::TPoseSource::You);
        CHECK(std::fabs(joint.turn.w - mine.w) < 1e-6f);
    }
    CHECK(kept);
    // And the limb it belongs to is left alone rather than solved round it.
    const u32 hand = NodeNamed(document, "bone_hand_left");
    for (const wem::TPoseLimb& row : again.limbs)
        if (row.end == hand)
            CHECK(row.turnDeg == 0.0f);
}

TEST_CASE("validation refuses a source list the deltas do not match",
          "[tpose][record]") {
    wem::Document document = Import();
    wem::Model& model = document.models.front();
    edit::StoreTPose(model, wem::SolveTPose(document, 0, Tee()));
    model.nodes.nodes[0].skin.poseSources.push_back(wem::TPoseSource::You);
    CHECK(wem::Validate(document, wem::ValidateLevel::Structural).hasErrors());

    wem::Document other = Import();
    other.models.front().tPose = 9;
    CHECK(wem::Validate(other, wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("no exporter writes a byte of the stored pose", "[tpose][record]") {
    wem::Document empty = Import();
    for (const wem::ProfileId to : {wem::ProfileId::Wc3Reforged, wem::ProfileId::Wow,
                                    wem::ProfileId::Sc2, wem::ProfileId::Generic})
        wem::DeriveProfile(empty, wem::ProfileId::Wc3Classic, to);
    wem::Document filled = empty;
    edit::StoreTPose(filled.models.front(), wem::SolveTPose(filled, 0, Tee()));
    REQUIRE(filled.models.front().tPose != wem::kInvalidIndex);

    const auto same = [&](const wem::FormatConverter& converter, wem::ProfileId profile) {
        const wem::Result<std::vector<u8>> a = converter.exportToBytes(empty, profile);
        const wem::Result<std::vector<u8>> b = converter.exportToBytes(filled, profile);
        CAPTURE(converter.formatId(), static_cast<u32>(profile));
        REQUIRE(a.ok() == b.ok());
        if (a.ok())
            CHECK(*a.value == *b.value);
        return a.ok();
    };
    CHECK(same(wem::MdxConverter{}, wem::ProfileId::Wc3Classic));
    same(wem::MdxConverter{}, wem::ProfileId::Wc3Reforged);
    same(wem::GltfConverter{}, wem::ProfileId::Generic);
}

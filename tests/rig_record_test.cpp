// ============================================================================
// A2 — the rig record in WEM (EDIT_MODE_AUTO_IK_DESIGN.md §3.3;
// EDIT_MODE_AUTO_IK_PLAN.md §4.1).
//
// WEM keeps how a rig is worked on, so a model reopened next week has the rig
// the user left. What that costs is asserted here: the record round-trips
// through a `.wem`; a `NODE` written before it reads with every record empty;
// `ridesWith` is a row of the referencer table, so a removal clears or shifts
// it with no code of its own; validation refuses a ride on the wrong kind of
// node, on itself or round a loop; and no exporter writes a byte of it.
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/record.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/models/wem/writer.h>

#include "whiteout/models/wem/chunk_tags.h"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace whiteout;
namespace wem = ::whiteout::models::wem;

namespace {

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    return node;
}

/// An HD-named figure: a pelvis and a turret on one point, a leg with a
/// kneecap, an arm with a twist bone, a hand attachment and a weapon root.
/// One animation, and one geoset bound to the pelvis.
mdx::Model Figure() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "rig";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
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
    geoset.vertexPositions = {Vector3f{0, 0, 60}, Vector3f{10, 0, 60}, Vector3f{10, 10, 60}};
    geoset.vertexNormals.assign(3, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    geoset.matrixIndices = {0};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(3, 0);
    model.geosets.push_back(geoset);

    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},   // 0
        {"L_leg_01_bind_jnt", 0, Vector3f{0, 10, 55}},                  // 1
        {"L_leg_02_bind_jnt", 1, Vector3f{4, 10, 30}},                  // 2
        {"bone_leg_left", 2, Vector3f{0, 10, 5}},                       // 3
        {"L_kneecap_bind_jnt", 1, Vector3f{5, 10, 30}},                 // 4
        {"bone_turret", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},       // 5
        {"L_upr_arm_bind_jnt", 5, Vector3f{0, 20, 100}},                // 6
        {"L_lwr_arm_bind_jnt", 6, Vector3f{-3, 22, 80}},                // 7
        {"L_lwr_arm_twist_01_bind_jnt", 7, Vector3f{-1, 22, 70}},       // 8
        {"bone_hand_left", 8, Vector3f{1, 22, 60}},                     // 9
        {"weapon_bind_jnt", mdx::Node::NO_PARENT, Vector3f{2, 24, 58}}, // 10
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node = MakeNode(std::get<0>(bones[b]), b, std::get<1>(bones[b]));
        model.bones.push_back(bone);
        model.pivotPoints.push_back(std::get<2>(bones[b]));
    }
    mdx::Attachment hand;
    hand.node = MakeNode("Hand Left Ref", static_cast<u32>(bones.size()), 9);
    model.attachments.push_back(hand);
    model.pivotPoints.push_back(Vector3f{1, 22, 58});
    return model;
}

wem::Document Import() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(Figure());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

u32 NodeNamed(const wem::Document& document, const std::string& name) {
    const wem::NodeTree& tree = document.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

/// A record with every field away from its default.
wem::NodeRig Filled(u32 ridesWith) {
    wem::NodeRig rig;
    rig.role = wem::RigRole::Prop;
    rig.side = wem::RigSide::Left;
    rig.limb = wem::RigLimb::Arm;
    rig.ridesWith = ridesWith;
    rig.plant = wem::RigPlant::Always;
    rig.twistShare = 0.375f;
    rig.source = wem::RigSource::You;
    rig.ridesSource = wem::RigSource::Name;
    return rig;
}

wem::Document ReadBack(const std::vector<u8>& bytes) {
    wem::Parser parser;
    std::optional<wem::Document> read = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
    REQUIRE(read.has_value());
    return std::move(*read);
}

} // namespace

TEST_CASE("a rig record round-trips through a .wem", "[rig][record]") {
    wem::Document document = Import();
    wem::NodeTree& tree = document.models[0].nodes;
    const u32 weapon = NodeNamed(document, "weapon_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    REQUIRE(weapon != wem::kInvalidNode);
    REQUIRE(hand != wem::kInvalidNode);
    tree.nodes[weapon].rig = Filled(hand);
    // Every role, side, limb, plant and source value, one node each, so an
    // enum written short or read back wrong shows.
    for (u32 n = 0; n < tree.size(); ++n) {
        if (n == weapon)
            continue;
        wem::NodeRig& rig = tree.nodes[n].rig;
        rig.role = static_cast<wem::RigRole>(n % 14);
        rig.side = static_cast<wem::RigSide>(n % 3);
        rig.limb = static_cast<wem::RigLimb>((n + 1) % 3);
        rig.plant = static_cast<wem::RigPlant>(n % 4);
        rig.source = static_cast<wem::RigSource>(n % 6);
        rig.ridesSource = static_cast<wem::RigSource>((n + 2) % 6);
        rig.twistShare = 0.125f * static_cast<f32>(n);
    }
    // And the two roles past the fourteen: an IK goal and its pole
    // (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2).
    tree.nodes[weapon == 0 ? 1 : 0].rig.role = wem::RigRole::Goal;
    tree.nodes[weapon == 2 ? 3 : 2].rig.role = wem::RigRole::Pole;
    CHECK(std::string(wem::ToString(wem::RigRole::Goal)) == "goal");
    CHECK(std::string(wem::ToString(wem::RigRole::Pole)) == "pole");
    // And a finger's joint, appended after them (EDIT_MODE_TPOSE_NEXT_PLAN.md N1).
    tree.nodes[weapon == 4 ? 5 : 4].rig.role = wem::RigRole::Digit;
    CHECK(std::string(wem::ToString(wem::RigRole::Digit)) == "digit");

    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(document);
    REQUIRE_FALSE(bytes.empty());
    const wem::Document read = ReadBack(bytes);
    REQUIRE(read.models.size() == 1u);
    const wem::NodeTree& back = read.models[0].nodes;
    REQUIRE(back.size() == tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        CAPTURE(n);
        CHECK(back.nodes[n].rig == tree.nodes[n].rig);
    }
    CHECK(back.nodes[weapon].rig.ridesWith == hand);
}

TEST_CASE("a NODE chunk written before the record reads with every record empty",
          "[rig][record]") {
    // Forged as `wem_skin_setup_test` forges its v5 file: what each node gained
    // after v9 is cut out of it and the chunk is stamped v9, so this is the file
    // a build without the record would have written. A v10 field read off the
    // end of a v9 record would take every node after it with it.
    //
    // Bones alone: a bone gained nothing after v9 before its skin setup's
    // `poseSources` (v12), and everything from there to the next node is newer
    // still -- the record (v10), the profile mask (v16), the display record
    // (v20) and StarCraft II's lists (v22). An attachment's payload holds v22
    // fields of its own, in its middle.
    mdx::Model figure = Figure();
    figure.attachments.clear();
    figure.pivotPoints.pop_back();
    wem::Result<wem::Document> imported = wem::MdxConverter{}.fromMdx(figure);
    REQUIRE(imported.ok());
    wem::Document original = std::move(*imported.value);
    wem::NodeTree& tree = original.models[0].nodes;
    REQUIRE(tree.size() >= 2);
    // Recognisable in the bytes: each record, and the pivot each node's bytes
    // open the same distance before.
    for (u32 n = 0; n < tree.size(); ++n) {
        REQUIRE(tree.nodes[n].kind == wem::NodeKind::Bone);
        tree.nodes[n].rig.ridesWith = 0x5EA80000u + n;
        tree.nodes[n].pivot.x = std::bit_cast<f32>(0x5EB00000u + n);
    }

    wem::Writer writer;
    std::vector<u8> bytes = writer.write(original);
    REQUIRE_FALSE(bytes.empty());
    wem::WEMHeader header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    std::vector<wem::IndexEntry> entries(header.indexCount);
    std::memcpy(entries.data(), bytes.data() + header.indexOffset,
                entries.size() * sizeof(wem::IndexEntry));

    // A record is 14 bytes: role, side and limb, `ridesWith`, plant,
    // `twistShare`, and the two sources. Asserted rather than assumed: if the
    // encoding moves, this says so instead of cutting the wrong bytes.
    constexpr u32 kRecordBytes = 1 + 1 + 1 + 4 + 1 + 4 + 1 + 1;
    // And `NodeSkinSetup::poseSources` is `NODE` v12, so a v9 file has none of
    // it either: an empty vector is a null `Reference`, twelve zero bytes, and
    // it sits immediately before the record (EDIT_MODE_TPOSE_PLAN.md T3).
    constexpr u32 kSourcesBytes = 12;
    bool cut = false;
    for (u32 i = 0; i < header.indexCount; ++i) {
        wem::IndexEntry& entry = entries[i];
        if (entry.tag != wem::ChunkTagTraits<wem::Node>::value)
            continue;
        u32 end = header.indexOffset > entry.offset ? header.indexOffset : static_cast<u32>(bytes.size());
        for (const wem::IndexEntry& other : entries)
            if (other.offset > entry.offset && other.offset < end)
                end = other.offset;
        const auto find = [&](u32 word) {
            for (u32 at = entry.offset; at + 4 <= end; ++at)
                if (std::memcmp(bytes.data() + at, &word, 4) == 0)
                    return at;
            return end;
        };
        std::vector<u32> pivots, records;
        for (u32 n = 0; n < tree.size(); ++n) {
            pivots.push_back(find(0x5EB00000u + n));
            records.push_back(find(0x5EA80000u + n));
            REQUIRE(pivots.back() < end);
            REQUIRE(records.back() < end);
        }
        // The chunk opens on the first node, and every node opens as far
        // before its pivot. What follows a record is the same size in every
        // bone, which the second node's opening measures.
        const u32 lead = pivots[0] - entry.offset;
        const u32 recordEnd = records[0] + kRecordBytes - 3;
        REQUIRE(pivots[1] - lead >= recordEnd);
        const u32 tail = pivots[1] - lead - recordEnd;
        std::vector<std::pair<u32, u32>> cuts;
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 at = records[n];
            REQUIRE(at >= entry.offset + 3 + kSourcesBytes);
            for (u32 k = 1; k <= 3; ++k)
                CHECK(bytes[at - k] == 0); // role None, side Centre, limb Other
            for (u32 k = 4; k <= 3 + kSourcesBytes; ++k)
                CHECK(bytes[at - k] == 0); // the null `poseSources` reference
            for (u32 k = 0; k < 7; ++k)
                CHECK(bytes[at + 4 + k] == 0); // plant, twistShare 0.0f, the two sources
            const u32 to = at + kRecordBytes - 3 + tail;
            REQUIRE(to <= end);
            if (n + 1 < tree.size())
                REQUIRE(to == pivots[n + 1] - lead);
            cuts.emplace_back(at - 3 - kSourcesBytes, to);
        }
        u32 used = end;
        for (auto range = cuts.rbegin(); range != cuts.rend(); ++range) {
            std::memmove(bytes.data() + range->first, bytes.data() + range->second, used - range->second);
            used -= range->second - range->first;
        }
        std::memset(bytes.data() + used, 0xAA, end - used);
        entry.version = 9;
        std::memcpy(bytes.data() + header.indexOffset + i * sizeof(wem::IndexEntry), &entry,
                    sizeof(wem::IndexEntry));
        cut = true;
    }
    REQUIRE(cut);

    const wem::Document read = ReadBack(bytes);
    const wem::NodeTree& back = read.models[0].nodes;
    REQUIRE(back.size() == tree.size());
    for (u32 n = 0; n < back.size(); ++n) {
        CAPTURE(n);
        CHECK(back.nodes[n].name == tree.nodes[n].name);
        CHECK(back.nodes[n].parent == tree.nodes[n].parent);
        CHECK(back.nodes[n].rig.empty());
    }
}

TEST_CASE("removing what a node rides clears the ride, and removing one before it shifts it",
          "[rig][record]") {
    // `ridesWith` is a row of `ForEachNodeLink`, so `CompactNodes` remaps it
    // and clears it without a line of its own.
    wem::Document document = Import();
    wem::NodeTree& tree = document.models[0].nodes;
    const u32 weapon = NodeNamed(document, "weapon_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    const u32 kneecap = NodeNamed(document, "L_kneecap_bind_jnt");
    REQUIRE(kneecap < hand);
    tree.nodes[weapon].rig.ridesWith = hand;

    wem::Diagnostics out;
    REQUIRE(wem::RemoveNode(tree, kneecap, wem::RemovePolicy::ReparentChildren).removed);
    wem::CompactNodes(tree, {}, out);
    const u32 handNow = NodeNamed(document, "bone_hand_left");
    const u32 weaponNow = NodeNamed(document, "weapon_bind_jnt");
    CHECK(handNow == hand - 1);
    CHECK(tree.nodes[weaponNow].rig.ridesWith == handNow);

    REQUIRE(wem::RemoveNode(tree, handNow, wem::RemovePolicy::ReparentChildren).removed);
    wem::CompactNodes(tree, {}, out);
    CHECK(tree.nodes[NodeNamed(document, "weapon_bind_jnt")].rig.ridesWith == wem::kInvalidNode);
}

TEST_CASE("validation refuses a ride on the wrong kind of node, on itself or round a loop",
          "[rig][record]") {
    const auto rideErrors = [](const wem::Document& document) {
        // Held in a local: `all()` is a view into the report, which a range-for
        // over the temporary would outlive.
        const wem::Diagnostics report = wem::Validate(document, wem::ValidateLevel::Structural);
        u32 count = 0;
        for (const wem::Diagnostic& d : report.all())
            if (d.message.find("rig.ridesWith") != std::string::npos)
                ++count;
        return count;
    };
    wem::Document document = Import();
    wem::NodeTree& tree = document.models[0].nodes;
    const u32 weapon = NodeNamed(document, "weapon_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    const u32 attachment = NodeNamed(document, "Hand Left Ref");
    REQUIRE(attachment != wem::kInvalidNode);
    CHECK(rideErrors(document) == 0u);

    tree.nodes[weapon].rig.ridesWith = hand; // A bone: fine.
    CHECK(rideErrors(document) == 0u);
    tree.nodes[weapon].rig.ridesWith = attachment;
    CHECK(rideErrors(document) > 0u);
    tree.nodes[weapon].rig.ridesWith = weapon;
    CHECK(rideErrors(document) > 0u);
    // A loop through two nodes.
    tree.nodes[weapon].rig.ridesWith = hand;
    tree.nodes[hand].rig.ridesWith = weapon;
    CHECK(rideErrors(document) > 0u);
}

TEST_CASE("rides in a loop lose one link each, the user's own last", "[rig][record]") {
    using wem::RigSource;
    // Who rides whom, and who said so; what is left of it.
    const auto settled = [](std::vector<std::pair<u32, RigSource>> rides) {
        wem::NodeTree tree;
        for (const auto& [host, source] : rides) {
            wem::Node node;
            node.kind = wem::NodeKind::Bone;
            node.rig.ridesWith = host;
            node.rig.ridesSource = host == wem::kInvalidNode ? RigSource::None : source;
            tree.nodes.push_back(node);
        }
        wem::Diagnostics out;
        const u32 broken = wem::BreakRideLoops(tree, out);
        CHECK((out.size() == 1u) == (broken != 0));
        wem::Diagnostics report;
        wem::CheckEmitterLinks(tree, report);
        CHECK_FALSE(report.hasErrors());
        std::vector<u32> left;
        for (const wem::Node& node : tree.nodes)
            left.push_back(node.rig.ridesWith);
        return std::pair(broken, left);
    };
    using Left = std::pair<u32, std::vector<u32>>;
    constexpr u32 none = wem::kInvalidNode;
    const RigSource name = RigSource::Name;
    const RigSource you = RigSource::You;
    CHECK(settled({{1, name}, {none, name}, {1, name}}) == Left{0, {1, none, 1}});
    CHECK(settled({{0, name}}) == Left{1, {none}});
    CHECK(settled({{1, name}, {0, name}}) == Left{1, {none, 0}});
    CHECK(settled({{1, you}, {0, name}}) == Left{1, {1, none}});
    CHECK(settled({{1, you}, {0, you}}) == Left{1, {none, 0}});
    CHECK(settled({{1, you}, {2, you}, {0, name}}) == Left{1, {1, 2, none}});
    // Two loops, and one that rides into the first of them.
    CHECK(settled({{1, name}, {2, name}, {1, name}, {4, name}, {3, name}}) == Left{2, {1, none, 1, none, 3}});
}

TEST_CASE("a file saved with rides in a loop opens without one", "[rig][record]") {
    wem::Document document = Import();
    wem::NodeTree& tree = document.models[0].nodes;
    const u32 weapon = NodeNamed(document, "weapon_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    tree.nodes[weapon].rig.ridesWith = hand;
    tree.nodes[hand].rig.ridesWith = weapon;
    CHECK(wem::RidesOn(tree, hand, weapon));

    wem::Parser parser;
    const std::optional<wem::Document> back = parser.parse(wem::Writer().write(document));
    REQUIRE(back);
    const wem::NodeTree& opened = back->models[0].nodes;
    CHECK_FALSE((opened.nodes[weapon].rig.ridesWith == hand && opened.nodes[hand].rig.ridesWith == weapon));
    CHECK((opened.nodes[weapon].rig.ridesWith == hand || opened.nodes[hand].rig.ridesWith == weapon));
}

TEST_CASE("bones merged into each other's figures leave no ride in a loop", "[rig][record]") {
    // Two figures, each riding a bone of the other: with those bones merged
    // into their roots, each rode the other.
    wem::NodeTree tree;
    for (const u32 parent : {wem::kInvalidNode, 0u, wem::kInvalidNode, 2u}) {
        wem::Node node;
        node.kind = wem::NodeKind::Bone;
        node.parent = parent;
        tree.nodes.push_back(node);
    }
    tree.nodes[0].rig.ridesWith = 3;
    tree.nodes[2].rig.ridesWith = 1;
    std::vector<wem::Node> kept{tree.nodes[0], tree.nodes[2]};
    tree.nodes = std::move(kept);
    tree.invalidateHierarchy();
    wem::Diagnostics out;
    wem::RemapNodeReferencers(tree, std::vector<u32>{0, 0, 1, 1}, {}, out);
    CHECK(tree.nodes[0].rig.ridesWith == wem::kInvalidNode);
    CHECK(tree.nodes[1].rig.ridesWith == 0u);
}

TEST_CASE("no exporter writes a byte of the rig record", "[rig][record]") {
    // The record is authoring state, like the skin setup: every exporter
    // ignores `Node::rig`. Diablo III's converter exports no bytes at all
    // (`exportToBytes` refuses by design), so it has nothing to compare.
    // Every profile's material set is derived first, so each exporter has the
    // set it writes from rather than refusing the figure outright.
    wem::Document empty = Import();
    for (const wem::ProfileId to : {wem::ProfileId::Wc3Reforged, wem::ProfileId::Wow, wem::ProfileId::Sc2,
                                    wem::ProfileId::Generic})
        wem::DeriveProfile(empty, wem::ProfileId::Wc3Classic, to);
    wem::Document filled = empty;
    wem::NodeTree& tree = filled.models[0].nodes;
    const u32 weapon = NodeNamed(filled, "weapon_bind_jnt");
    const u32 hand = NodeNamed(filled, "bone_hand_left");
    for (u32 n = 0; n < tree.size(); ++n) {
        tree.nodes[n].rig = Filled(n == weapon ? hand : wem::kInvalidNode);
        tree.nodes[n].rig.role = static_cast<wem::RigRole>(n % 14);
    }
    // Each exporter that can write this figure writes the same bytes with and
    // without the record; one that refuses it refuses both, and says so.
    std::string wrote;
    const auto same = [&](const wem::FormatConverter& converter, wem::ProfileId profile) {
        const wem::Result<std::vector<u8>> a = converter.exportToBytes(empty, profile);
        const wem::Result<std::vector<u8>> b = converter.exportToBytes(filled, profile);
        CAPTURE(converter.formatId(), static_cast<u32>(profile));
        REQUIRE(a.ok() == b.ok());
        if (a.ok())
            CHECK(*a.value == *b.value);
        wrote += converter.formatId() + "/" + std::to_string(static_cast<u32>(profile)) +
                 (a.ok() ? " wrote " + std::to_string(a.value->size()) + " bytes; " : " refused; ");
        return a.ok();
    };
    CHECK(same(wem::MdxConverter{}, wem::ProfileId::Wc3Classic));
    same(wem::MdxConverter{}, wem::ProfileId::Wc3Reforged);
    same(wem::M2Converter{}, wem::ProfileId::Wow);
    same(wem::M3Converter{}, wem::ProfileId::Sc2);
    same(wem::GltfConverter{}, wem::ProfileId::Generic);
    WARN(wrote);
}

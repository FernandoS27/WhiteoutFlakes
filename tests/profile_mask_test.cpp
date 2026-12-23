// ============================================================================
// Profile masks on nodes and meshes (wem/nodes/presence.h, edit/profile_mask.h),
// the node trees' filter (edit/node_filter.h) and the two emitter gizmos
// (edit/node_shapes.h).
//
// A profile writes what its mask holds: a node outside it is left out, or
// written as a helper while a node under it is in; a section outside it has no
// geoset. The export map numbers from the same answer, the derive carries the
// masks to the profile it makes, the mask edit is one journal entry undone to
// the byte, and the session drops what the drawn profile stops holding from
// its selections.
//
// Device-free.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_filter.h"
#include "edit/node_shapes.h"
#include "edit/profile_mask.h"
#include "renderer/scene_overlay.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/nodes/presence.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr wem::ProfileId kClassic = wem::ProfileId::Wc3Classic;
constexpr wem::ProfileId kReforged = wem::ProfileId::Wc3Reforged;

mdx::Node MakeNode(const std::string& name, u32 id, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = id;
    node.parentId = parent;
    return node;
}

/// A classic unit: Root, Arm and Hand bones, an FX helper on the root, a
/// weapon attachment in the hand, a body skinned to the root and a cape to
/// the arm, and a camera.
mdx::Model Unit() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "unit";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::Texture texture;
    texture.fileName = "textures/unit.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Geoset body;
    body.lodName = "body";
    body.vertexPositions = {Vector3f{-10, 0, 0}, Vector3f{10, 0, 0}, Vector3f{0, 0, 40}};
    std::vector<Vector2f> uv;
    for (usize v = 0; v < body.vertexPositions.size(); ++v) {
        body.vertexNormals.push_back(Vector3f{1, 0, 0});
        uv.push_back(Vector2f{0.5f, 0.5f});
        body.vertexGroups.push_back(0);
    }
    body.textureCoordinateSets.push_back(uv);
    body.faces = {0, 1, 2};
    body.matrixGroups = {1};
    body.matrixIndices = {0};
    body.materialId = 0;
    model.geosets.push_back(body);
    mdx::Geoset cape = body;
    cape.lodName = "cape";
    cape.vertexPositions = {Vector3f{-10, -5, 30}, Vector3f{10, -5, 30}, Vector3f{0, -5, 0}};
    cape.matrixIndices = {1};
    model.geosets.push_back(cape);

    mdx::Bone root;
    root.node = MakeNode("Root", 0, mdx::Node::NO_PARENT);
    model.bones.push_back(root);
    mdx::Bone arm;
    arm.node = MakeNode("Arm", 1, 0);
    model.bones.push_back(arm);
    mdx::Bone hand;
    hand.node = MakeNode("Hand", 2, 1);
    model.bones.push_back(hand);
    mdx::Helper fx;
    fx.node = MakeNode("FX_Hold", 3, 0);
    model.helpers.push_back(fx);
    mdx::Attachment weapon;
    weapon.node = MakeNode("Weapon Ref", 4, 2);
    model.attachments.push_back(weapon);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 10, 30}, Vector3f{0, 20, 30}, Vector3f{0, 0, 50},
                         Vector3f{0, 22, 30}};

    mdx::Camera camera;
    camera.name = "Portrait";
    camera.position = Vector3f{200, 0, 30};
    camera.targetPosition = Vector3f{0, 0, 30};
    camera.fieldOfView = 0.7854f;
    camera.nearClippingPlane = 8.0f;
    camera.farClippingPlane = 1000.0f;
    model.cameras.push_back(camera);
    return model;
}

u32 NodeNamed(const wem::Model& model, const std::string& name) {
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == name)
            return n;
    FAIL("no node named " << name);
    return wem::kInvalidNode;
}

u32 MeshNamed(const wem::Model& model, const std::string& name) {
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (model.meshes[m].name == name)
            return m;
    FAIL("no mesh named " << name);
    return wem::kInvalidIndex;
}

void Exclude(wem::ProfileMask& mask, wem::ProfileId profile) {
    mask &= ~wem::ProfileBit(profile);
}

/// The unit carrying both Warcraft III profiles, with masks: the arm is
/// Reforged's alone (its hand is in both), the weapon Reforged's, the FX
/// helper Classic's, and the cape Reforged's.
wem::Document Masked() {
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(Unit());
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    REQUIRE(wem::DeriveProfile(document, kClassic, kReforged).ok);
    wem::Model& model = document.models.front();
    Exclude(model.nodes.nodes[NodeNamed(model, "Arm")].profiles, kClassic);
    Exclude(model.nodes.nodes[NodeNamed(model, "Weapon Ref")].profiles, kClassic);
    Exclude(model.nodes.nodes[NodeNamed(model, "FX_Hold")].profiles, kReforged);
    for (wem::MeshSection& section : model.meshes[MeshNamed(model, "cape")].sections)
        Exclude(section.profiles, kClassic);
    return document;
}

mdx::Model Export(const wem::Document& document, wem::ProfileId profile) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, profile);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

std::vector<u8> Bytes(const wem::Document& document) {
    wem::Writer writer;
    return writer.write(document);
}

std::vector<std::string> Names(const auto& records) {
    std::vector<std::string> out;
    for (const auto& record : records)
        out.push_back(record.node.name);
    return out;
}

} // namespace

TEST_CASE("a node outside a profile is a helper while one under it is in, and gone otherwise",
          "[profile-mask]") {
    const wem::Document document = Masked();
    const wem::Model& model = document.models.front();
    const wem::NodeTree& tree = model.nodes;

    const std::vector<wem::NodePresence> classic = wem::NodePresenceIn(tree, kClassic);
    CHECK(classic[NodeNamed(model, "Root")] == wem::NodePresence::Present);
    CHECK(classic[NodeNamed(model, "Arm")] == wem::NodePresence::Placement);
    CHECK(classic[NodeNamed(model, "Hand")] == wem::NodePresence::Present);
    CHECK(classic[NodeNamed(model, "FX_Hold")] == wem::NodePresence::Present);
    CHECK(classic[NodeNamed(model, "Weapon Ref")] == wem::NodePresence::Absent);
    const std::vector<wem::NodePresence> reforged = wem::NodePresenceIn(tree, kReforged);
    CHECK(reforged[NodeNamed(model, "Arm")] == wem::NodePresence::Present);
    CHECK(reforged[NodeNamed(model, "FX_Hold")] == wem::NodePresence::Absent);

    // The classic file: the arm is a helper the hand still hangs from, the
    // weapon and the cape are not in it.
    const mdx::Model sd = Export(document, kClassic);
    CHECK(Names(sd.bones) == std::vector<std::string>{"Root", "Hand"});
    CHECK(Names(sd.helpers) == std::vector<std::string>{"Arm", "FX_Hold"});
    CHECK(sd.attachments.empty());
    REQUIRE(sd.geosets.size() == 1);
    CHECK(sd.geosets.front().lodName == "body");
    const auto armId = sd.helpers.front().node.objectId;
    CHECK(sd.bones[1].node.parentId == armId);
    CHECK(sd.cameras.size() == 1);

    // The Reforged one holds the arm as a bone, the weapon and the cape, and
    // not the FX helper.
    const mdx::Model hd = Export(document, kReforged);
    CHECK(Names(hd.bones) == std::vector<std::string>{"Root", "Arm", "Hand"});
    CHECK(hd.helpers.empty());
    CHECK(Names(hd.attachments) == std::vector<std::string>{"Weapon Ref"});
    CHECK(hd.geosets.size() == 2);

    // The map numbers from the same answer.
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, kClassic);
    CHECK(map.nodeObjectId[NodeNamed(model, "Weapon Ref")] == wem::kInvalidIndex);
    CHECK(map.nodeObjectId[NodeNamed(model, "Arm")] == armId);
    CHECK(map.geosetsOfMesh[MeshNamed(model, "cape")].empty());
    CHECK(map.sectionsOfMesh[MeshNamed(model, "body")] == std::vector<u32>{0});
    CHECK(wem::MdxGeosetElements(document, 0, kClassic).size() == 1);
}

TEST_CASE("an IK goal or pole is in no written file and still in the editor", "[profile-mask][ik-goal]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md K2: the rig calls the FX helper a goal
    // and the weapon a pole.
    wem::Document document = Masked();
    wem::Model& model = document.models.front();
    const u32 fx = NodeNamed(model, "FX_Hold");
    const u32 weapon = NodeNamed(model, "Weapon Ref");
    const u32 hand = NodeNamed(model, "Hand");
    model.nodes.nodes[fx].rig.role = wem::RigRole::Goal;
    model.nodes.nodes[weapon].rig.role = wem::RigRole::Pole;
    for (const wem::ProfileId profile : {kClassic, kReforged}) {
        const std::vector<wem::NodePresence> presence = wem::NodePresenceIn(model.nodes, profile);
        CHECK(presence[fx] == wem::NodePresence::Absent);
        CHECK(presence[weapon] == wem::NodePresence::Absent);
        CHECK(presence[hand] == wem::NodePresence::Present);
    }
    const mdx::Model hd = Export(document, kReforged);
    CHECK(hd.helpers.empty());
    CHECK(hd.attachments.empty());
    CHECK(wem::MdxExportMapOf(document, 0, kReforged).nodeObjectId[fx] == wem::kInvalidIndex);
    // A written node under a goal keeps it as a placement: the weapon, written
    // again, under the hand made a goal.
    model.nodes.nodes[weapon].rig.role = wem::RigRole::None;
    model.nodes.nodes[hand].rig.role = wem::RigRole::Goal;
    const std::vector<wem::NodePresence> held = wem::NodePresenceIn(model.nodes, kReforged);
    CHECK(held[hand] == wem::NodePresence::Placement);
    CHECK(held[weapon] == wem::NodePresence::Present);
    model.nodes.nodes[hand].rig.role = wem::RigRole::End;
    model.nodes.nodes[weapon].rig.role = wem::RigRole::Pole;

    // The editor shows and edits them as any node of the profile.
    const edit::EditSession session(wem::Document(document), kReforged);
    CHECK(session.PresenceOf(fx) == wem::NodePresence::Absent); // Out of Reforged's mask, goal or not.
    CHECK(session.PresenceOf(weapon) == wem::NodePresence::Present);

    // A writer of every node drops them, keys and all, and keeps the rest.
    wem::Document interchange = document;
    CHECK(wem::DropAuthoringNodes(interchange) == 2u);
    CHECK(interchange.models.front().nodes.size() == model.nodes.size() - 2);
    for (const wem::Node& node : interchange.models.front().nodes.nodes)
        CHECK_FALSE(wem::IsAuthoringNode(node));
}

TEST_CASE("a bone left out of a profile hands its skin to the nearest one written", "[profile-mask]") {
    // The body skinned to the hand alone, and the hand and the arm out of
    // Classic: the weapon under them is still in, so both stand in as helpers,
    // and Warcraft III skins to bones -- the weight goes up to the root.
    mdx::Model file = Unit();
    file.geosets[0].matrixIndices = {2};
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(file);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::Model& model = document.models.front();
    for (const char* name : {"Hand", "Arm"})
        Exclude(model.nodes.nodes[NodeNamed(model, name)].profiles, kClassic);

    const mdx::Model sd = Export(document, kClassic);
    CHECK(Names(sd.bones) == std::vector<std::string>{"Root"});
    CHECK(Names(sd.helpers) == std::vector<std::string>{"Arm", "Hand", "FX_Hold"});
    REQUIRE(sd.geosets.size() == 2);
    // Every vertex of both geosets binds the root, the one bone left above.
    for (const mdx::Geoset& geoset : sd.geosets) {
        CHECK(geoset.matrixIndices == std::vector<u32>{sd.bones.front().node.objectId});
        CHECK(!geoset.vertexPositions.empty());
    }

    // The weapon out as well: nothing under the arm is in, so neither is in
    // the file, and the weight still lands on the root.
    Exclude(model.nodes.nodes[NodeNamed(model, "Weapon Ref")].profiles, kClassic);
    const mdx::Model bare = Export(document, kClassic);
    CHECK(Names(bare.helpers) == std::vector<std::string>{"FX_Hold"});
    for (const mdx::Geoset& geoset : bare.geosets)
        CHECK(geoset.matrixIndices == std::vector<u32>{bare.bones.front().node.objectId});
}

TEST_CASE("a derive carries the masks, and a NODE keeps its own", "[profile-mask]") {
    wem::Document document = Masked();
    wem::Model& model = document.models.front();
    const u32 fx = NodeNamed(model, "FX_Hold");
    const u32 arm = NodeNamed(model, "Arm");
    // Classic again, derived from Reforged: what Reforged holds, it holds.
    REQUIRE(wem::DeriveProfile(document, kReforged, kClassic).ok);
    CHECK(!wem::HasProfile(model.nodes.nodes[fx].profiles, kClassic));
    CHECK(wem::HasProfile(model.nodes.nodes[arm].profiles, kClassic));
    for (const wem::MeshSection& section : model.meshes[MeshNamed(model, "cape")].sections)
        CHECK(wem::HasProfile(section.profiles, kClassic));

    // Written and read back: the mask is a v16 field of the node.
    const wem::Document masked = Masked();
    const std::vector<u8> bytes = Bytes(masked);
    wem::Parser parser;
    const std::optional<wem::Document> read = parser.parse(bytes);
    REQUIRE(read.has_value());
    REQUIRE(read->models.front().nodes.size() == masked.models.front().nodes.size());
    for (u32 n = 0; n < masked.models.front().nodes.size(); ++n)
        CHECK(read->models.front().nodes.nodes[n].profiles == masked.models.front().nodes.nodes[n].profiles);
}

TEST_CASE("a mask edit is one entry, undone to the byte", "[profile-mask]") {
    wem::Document document = Masked();
    const wem::Model& model = document.models.front();
    const std::vector<u8> before = Bytes(document);
    const std::vector<u32> nodes = {NodeNamed(model, "Root"), NodeNamed(model, "Arm")};

    // Arm is already out of Classic: only Root changes.
    edit::ProfileMaskEdit edit =
        edit::SetNodeProfiles(document, 0, nodes, wem::ProfileBit(kClassic), false);
    REQUIRE(edit.nodes.size() == 1);
    CHECK(edit.nodes.front().node == nodes.front());
    const std::vector<u32> meshes = {MeshNamed(model, "body")};
    const edit::ProfileMaskEdit meshEdit =
        edit::SetMeshProfiles(document, 0, meshes, wem::ProfileBit(kReforged), false);
    REQUIRE(meshEdit.sections.size() == 1);
    const std::vector<u8> after = Bytes(document);
    CHECK(after != before);

    edit::Undo(document, meshEdit, 0);
    edit::Undo(document, edit, 0);
    CHECK(Bytes(document) == before);
    edit::Redo(document, edit, 0);
    edit::Redo(document, meshEdit, 0);
    CHECK(Bytes(document) == after);
    // Nothing to change is no edit.
    CHECK(edit::SetNodeProfiles(document, 0, nodes, wem::ProfileBit(kClassic), false).empty());

    const std::vector<wem::ProfileMask> masks = {wem::kAllProfiles, wem::ProfileBit(kReforged)};
    CHECK(edit::ShareOf(masks, wem::ProfileBit(kReforged)) == edit::MaskShare::All);
    CHECK(edit::ShareOf(masks, wem::ProfileBit(kClassic)) == edit::MaskShare::Some);
    CHECK(edit::ShareOf(std::vector<wem::ProfileMask>{wem::ProfileBit(kReforged)}, wem::ProfileBit(kClassic)) ==
          edit::MaskShare::None);

    // Generic is drawn as Reforged: while the document does not carry that,
    // the box writes both, so the view reads what the box says.
    wem::Document generic;
    generic.declare(wem::ProfileId::Generic);
    CHECK(edit::ProfileMaskBits(generic, wem::ProfileId::Generic) ==
          (wem::ProfileBit(wem::ProfileId::Generic) | wem::ProfileBit(kReforged)));
    generic.declare(kReforged);
    CHECK(edit::ProfileMaskBits(generic, wem::ProfileId::Generic) == wem::ProfileBit(wem::ProfileId::Generic));
}

TEST_CASE("what a profile leaves out is listed, and put back it is not", "[profile-mask]") {
    wem::Document document = Masked();
    const u32 body = MeshNamed(document.models.front(), "body");
    // Every mask set by hand, so the case does not lean on the fixture's own.
    for (wem::Node& node : document.models.front().nodes.nodes)
        node.profiles = wem::kAllProfiles;
    for (wem::Mesh& mesh : document.models.front().meshes)
        for (wem::MeshSection& section : mesh.sections)
            section.profiles = wem::kAllProfiles;
    CHECK(edit::LeftOutOf(document, 0, kClassic).count() == 0);

    const u32 root = NodeNamed(document.models.front(), "Root");
    const u32 arm = NodeNamed(document.models.front(), "Arm");
    Exclude(document.models.front().nodes.nodes[root].profiles, kClassic);
    Exclude(document.models.front().meshes[body].sections.front().profiles, kClassic);
    edit::LeftOutOfProfile out = edit::LeftOutOf(document, 0, kClassic);
    REQUIRE(out.meshes == std::vector<u32>{body});
    REQUIRE(out.nodes.size() == 1);
    // What hangs under it is held, so its place is kept as a helper.
    CHECK(out.nodes.front().node == root);
    CHECK(out.nodes.front().helper);
    CHECK(edit::LeftOutOf(document, 0, kReforged).count() == 0);

    // With nothing held under it, it is not written at all.
    const wem::NodeRange under = document.models.front().nodes.subtree(arm);
    for (const u32 node : std::vector<u32>(under.begin(), under.end()))
        Exclude(document.models.front().nodes.nodes[node].profiles, kClassic);
    out = edit::LeftOutOf(document, 0, kClassic);
    REQUIRE(out.nodes.size() > 1);
    const auto row = std::find_if(out.nodes.begin(), out.nodes.end(), [&](const auto& left) { return left.node == arm; });
    REQUIRE(row != out.nodes.end());
    CHECK_FALSE(row->helper);
    document.models.front().nodes.nodes[arm].removed = true;
    CHECK(edit::LeftOutOf(document, 0, kClassic).nodes.size() == out.nodes.size() - 1);

    // Added back, neither is listed.
    const wem::ProfileMask bits = edit::ProfileMaskBits(document, kClassic);
    edit::SetMeshProfiles(document, 0, std::vector<u32>{body}, bits, true);
    edit::SetNodeProfiles(document, 0, std::vector<u32>{root}, bits, true);
    out = edit::LeftOutOf(document, 0, kClassic);
    CHECK(out.meshes.empty());
    CHECK(std::none_of(out.nodes.begin(), out.nodes.end(), [&](const auto& left) { return left.node == root; }));
    CHECK(edit::LeftOutOf(document, 7, kClassic).count() == 0);
}

TEST_CASE("the session drops what the drawn profile stops holding", "[profile-mask]") {
    edit::EditSession session(Masked(), kClassic);
    wem::Model& model = session.Document().models.front();
    const u32 root = NodeNamed(model, "Root");
    const u32 arm = NodeNamed(model, "Arm");
    const u32 hand = NodeNamed(model, "Hand");
    const u32 body = MeshNamed(model, "body");
    CHECK(session.PresenceOf(arm) == wem::NodePresence::Placement);
    CHECK(!session.MeshInProfile(MeshNamed(model, "cape")));

    session.Selection().SetAll({root, hand});
    session.MeshPicks().Set(body);
    const u32 rebuild = session.RebuildSerial();
    // The hand out of Classic: nothing under the arm is left in it either.
    const std::vector<u32> nodes = {hand};
    REQUIRE(session.Commit(edit::SetNodeProfiles(session.Document(), 0, nodes, wem::ProfileBit(kClassic), false)));
    CHECK(session.PresenceOf(hand) == wem::NodePresence::Absent);
    CHECK(session.PresenceOf(arm) == wem::NodePresence::Absent);
    CHECK(session.Selection().Nodes() == std::vector<u32>{root});
    CHECK(session.RebuildSerial() != rebuild);
    CHECK(session.AbsentNodes()[arm] == 1);

    const std::vector<u32> meshes = {body};
    REQUIRE(session.Commit(edit::SetMeshProfiles(session.Document(), 0, meshes, wem::ProfileBit(kClassic), false)));
    CHECK(!session.MeshInProfile(body));
    CHECK(session.MeshPicks().Empty());

    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(session.PresenceOf(hand) == wem::NodePresence::Present);
    CHECK(session.PresenceOf(arm) == wem::NodePresence::Placement);
    CHECK(session.MeshInProfile(body));
}

TEST_CASE("the node trees' filter keeps a match with the nodes it hangs from", "[node-filter]") {
    const wem::Document document = Masked();
    const wem::Model& model = document.models.front();
    const wem::NodeTree& tree = model.nodes;
    const u32 root = NodeNamed(model, "Root");
    const u32 arm = NodeNamed(model, "Arm");
    const u32 hand = NodeNamed(model, "Hand");
    const u32 fx = NodeNamed(model, "FX_Hold");
    const u32 weapon = NodeNamed(model, "Weapon Ref");

    CHECK(edit::FindName("Weapon Ref", "pON r") == 3);
    CHECK(edit::FindName("Hand", "") == 0);
    CHECK(edit::FindName("Hand", "foot") == std::string_view::npos);

    edit::NodeFilter filter;
    CHECK(!filter.Active());
    std::vector<edit::FilterRow> rows = edit::FilterNodeTree(tree, filter);
    CHECK(std::all_of(rows.begin(), rows.end(), [](edit::FilterRow row) { return row == edit::FilterRow::Match; }));

    filter.text = "HAN";
    rows = edit::FilterNodeTree(tree, filter);
    CHECK(rows[hand] == edit::FilterRow::Match);
    CHECK(rows[arm] == edit::FilterRow::Context);
    CHECK(rows[root] == edit::FilterRow::Context);
    CHECK(rows[fx] == edit::FilterRow::Hidden);
    CHECK(rows[weapon] == edit::FilterRow::Hidden);

    // By kind: the attachments alone, found under the bones they ride.
    filter.text.clear();
    filter.families = edit::NodeFamilyBit(edit::NodeFamily::Attachment);
    rows = edit::FilterNodeTree(tree, filter);
    CHECK(rows[weapon] == edit::FilterRow::Match);
    CHECK(rows[hand] == edit::FilterRow::Context);
    CHECK(rows[fx] == edit::FilterRow::Hidden);

    // A node the tree does not list is never a row, and one listed as
    // another kind is filtered as that kind.
    std::vector<u8> listed(tree.size(), 1);
    listed[weapon] = 0;
    std::vector<wem::NodeKind> kinds(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        kinds[n] = tree.nodes[n].kind;
    kinds[arm] = wem::NodeKind::Helper;
    rows = edit::FilterNodeTree(tree, filter, {listed, kinds, {}});
    CHECK(std::none_of(rows.begin(), rows.end(), [](edit::FilterRow row) { return row != edit::FilterRow::Hidden; }));
    filter.families = edit::NodeFamilyBit(edit::NodeFamily::Helper);
    rows = edit::FilterNodeTree(tree, filter, {listed, kinds, {}});
    CHECK(rows[arm] == edit::FilterRow::Match);
    CHECK(rows[fx] == edit::FilterRow::Match);
    const auto counts = edit::FamilyCounts(tree, {listed, kinds, {}});
    CHECK(counts[static_cast<usize>(edit::NodeFamily::Helper)] == 2);
    CHECK(counts[static_cast<usize>(edit::NodeFamily::Attachment)] == 0);

    // Another name the row shows finds it too (the Workshop's donor column).
    filter = {};
    filter.text = "pelvis";
    std::vector<u8> donor(tree.size(), 0);
    donor[root] = 1;
    rows = edit::FilterNodeTree(tree, filter, {{}, {}, donor});
    CHECK(rows[root] == edit::FilterRow::Match);
    CHECK(rows[hand] == edit::FilterRow::Hidden);

    CHECK(edit::FamilyOf(wem::NodeKind::Wc3CornEmitter) == edit::NodeFamily::Particles);
    CHECK(edit::FamilyOf(wem::NodeKind::Sc2RibbonEmitter) == edit::NodeFamily::Ribbons);
    CHECK(edit::FamilyOf(wem::NodeKind::VertexWarp) == edit::NodeFamily::Fields);
}

namespace {

/// One emitter of @p kind on a root, drawn alone at unit size, and every
/// point its body holds.
std::vector<Vector3f> EmitterBody(wem::NodeKind kind, bool reduced, f32 latitude = 0.4f, f32 longitude = 3.0f) {
    wem::NodeTree tree;
    wem::Node node;
    node.name = "emitter";
    node.kind = kind;
    node.resetPayloadForKind();
    if (auto* pe1 = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload)) {
        pe1->latitude = latitude;
        pe1->longitude = longitude;
    }
    tree.add(node);
    std::vector<edit::NodeShapeFrame> frames(1);
    frames[0].visible = true;
    frames[0].unit = 1.0f;
    frames[0].emphasis = reduced ? edit::NodeEmphasis::Rest : edit::NodeEmphasis::Focus;
    edit::NodeViewOptions view;
    view.detail = edit::NodeDetail::Focused;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, edit::NodeSelection{}, wem::kInvalidNode, view, overlay);
    std::vector<Vector3f> points;
    for (const renderer::OverlayVertex& v : overlay.Occluded())
        points.push_back(v.position);
    return points;
}

f32 Reach(const std::vector<Vector3f>& points) {
    f32 reach = 0.0f;
    for (const Vector3f& p : points)
        reach = std::max(reach, p.length());
    return reach;
}

} // namespace

TEST_CASE("a PopcornFX emitter is a burst and a particle emitter 1 a spray", "[node-shapes]") {
    // The burst flies out every way, past the old fan's half unit.
    const std::vector<Vector3f> blast = EmitterBody(wem::NodeKind::Wc3CornEmitter, false);
    REQUIRE(!blast.empty());
    CHECK(Reach(blast) > 1.5f);
    CHECK(std::any_of(blast.begin(), blast.end(), [](const Vector3f& p) { return p.z < -1.0f; }));
    CHECK(std::any_of(blast.begin(), blast.end(), [](const Vector3f& p) { return p.z > 1.0f; }));
    // Reduced, a smaller ring round the core.
    const std::vector<Vector3f> quiet = EmitterBody(wem::NodeKind::Wc3CornEmitter, true);
    CHECK(!quiet.empty());
    CHECK(Reach(quiet) < 1.0f);

    // The spray opens up the node's +Z by its latitude: its rim stands that
    // far off the axis, and nothing but the nozzle is behind the node.
    constexpr f32 kLatitude = 0.4f;
    const std::vector<Vector3f> spray = EmitterBody(wem::NodeKind::Wc3ParticleEmitter1, false, kLatitude);
    REQUIRE(!spray.empty());
    f32 widest = 0.0f;
    for (const Vector3f& p : spray) {
        CHECK(p.z > -0.75f);
        // The rim, out past every droplet.
        if (p.length() > 3.2f)
            widest = std::max(widest, std::atan2(std::sqrt(p.x * p.x + p.y * p.y), p.z));
    }
    CHECK(std::abs(widest - kLatitude) < 0.02f);
    // A longitude of zero fans in the node's XZ plane.
    const std::vector<Vector3f> fan = EmitterBody(wem::NodeKind::Wc3ParticleEmitter1, false, kLatitude, 0.0f);
    for (const Vector3f& p : fan)
        if (p.z > 1.0f)
            CHECK(std::abs(p.y) < 0.15f);
    // A node standing in as a helper is drawn as one: a box of twelve lines.
    wem::NodeTree tree;
    wem::Node node;
    node.kind = wem::NodeKind::Wc3CornEmitter;
    node.resetPayloadForKind();
    tree.add(node);
    std::vector<edit::NodeShapeFrame> frames(1);
    frames[0].visible = true;
    frames[0].placement = true;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, edit::NodeSelection{}, wem::kInvalidNode, view, overlay);
    CHECK(overlay.Occluded().size() == 24);
}

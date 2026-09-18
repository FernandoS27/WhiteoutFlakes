// ============================================================================
// G10 — Link and Unlink (EDIT_MODE_DESIGN.md §11.7, §15).
//
// A link changes one field per node and is the other edit that can renumber
// the tree, so it is held to both halves of what that means:
//
//   (a) every relinked node stays where it was — a node with an inherit bit or
//       `ModelSpace` included — and its subtree rides along untouched;
//   (b) a parent that would close a loop is refused before anything is written;
//   (c) a node linked under one that comes after it moves, with its subtree, to
//       after that one ("parents precede children", tree.h), and every §10.6
//       referencer follows it: skin, a section's rigid node and gate, channels,
//       this model's clip events, an emitter's link to another emitter;
//   (d) undo and redo put back exactly what was there, and the selection stays
//       on the same nodes through the renumbering both ways.
//
// Device-free: a document built in memory, no renderer, no GPU, no corpus.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/document.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kEps = 1e-3f;

wem::Transform Trs(Vector3f t, Quaternion r = Quaternion{0, 0, 0, 1}) {
    wem::Transform out;
    out.translation = t;
    out.rotation = r;
    out.scale = Vector3f{1, 1, 1};
    return out;
}

Quaternion AxisAngle(Vector3f axis, f32 degrees) {
    return Quaternion::from_axis_angle(axis.normalized(), degrees * 3.14159265f / 180.0f);
}

void CheckClose(const Matrix44f& a, const Matrix44f& b, f32 eps = kEps) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK(a.data[r][c] == Catch::Approx(b.data[r][c]).margin(eps));
}

wem::Node MakeNode(const char* name, u32 parent, wem::NodeKind kind = wem::NodeKind::Bone) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = kind;
    node.resetPayloadForKind();
    return node;
}

u32 Find(const wem::NodeTree& tree, const std::string& name) {
    for (u32 i = 0; i < tree.size(); ++i)
        if (tree.nodes[i].name == name)
            return i;
    return wem::kInvalidNode;
}

enum : u32 { kRoot, kHip, kThigh, kShin, kSparks, kLamp, kSpray, kMist };

/// G9's leg — root -> hip -> thigh -> {shin, sparks}, a lamp on the root, one
/// skinned mesh, three channels, a clip here and one for another model — plus
/// two StarCraft II emitters, the mist trailing the spray on the thigh, so an
/// emitter's link to another node is in the table too.
///
/// The hip is turned; the shin ignores its parent's rotation and the sparks
/// their parent altogether, which is what a plain recompose gets wrong.
wem::Document BuildDocument() {
    wem::Document document;
    document.models.emplace_back();
    wem::Model& model = document.models[0];
    wem::NodeTree& tree = model.nodes;
    tree.rig = wem::RigConvention::PivotRelative;
    tree.add(MakeNode("root", wem::kInvalidNode));
    tree.add(MakeNode("hip", kRoot));
    tree.add(MakeNode("thigh", kHip));
    tree.add(MakeNode("shin", kThigh));
    tree.add(MakeNode("sparks", kThigh, wem::NodeKind::Wc3ParticleEmitter2));
    tree.add(MakeNode("lamp", kRoot, wem::NodeKind::Light));
    tree.add(MakeNode("spray", kThigh, wem::NodeKind::Sc2ParticleEmitter));
    tree.add(MakeNode("mist", kRoot, wem::NodeKind::Sc2ParticleEmitter));
    std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[kMist].payload).trailLink = kSpray;
    tree.nodes[kHip].local = Trs({0, 0, 40}, AxisAngle({0, 0, 1}, 30.0f));
    tree.nodes[kThigh].local = Trs({5, 0, -10}, AxisAngle({1, 0, 0}, -20.0f));
    tree.nodes[kShin].local = Trs({0, 2, -25});
    tree.nodes[kShin].flags = wem::NodeFlags::DontInheritRotation;
    tree.nodes[kSparks].local = Trs({7, 3, 20});
    tree.nodes[kSparks].flags = wem::NodeFlags::ModelSpace;
    tree.nodes[kLamp].local = Trs({3, 3, 9}, AxisAngle({0, 1, 0}, 45.0f));
    tree.nodes[kSpray].local = Trs({1, 0, -4});
    tree.nodes[kMist].local = Trs({-6, 2, 30});
    edit::ConformPivots(tree);

    wem::Mesh mesh;
    mesh.name = "leg";
    mesh.skin.offsets = {0, 2, 3, 5};
    mesh.skin.influences = {{kHip, 0.5f}, {kThigh, 0.5f}, {kThigh, 1.0f}, {kShin, 0.7f},
                            {kThigh, 0.3f}};
    mesh.sections.resize(2);
    mesh.sections[0].rigidNode = kShin;
    mesh.sections[1].native.set(wem::kSectionVisibilityNode, static_cast<i64>(kLamp));
    model.meshes.push_back(std::move(mesh));

    for (const u32 node : {kThigh, kShin, kLamp}) {
        wem::AnimChannel channel;
        channel.id = node;
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = node;
        model.animChannels.channels.push_back(channel);
    }

    wem::Clip mine;
    mine.name = "stand";
    mine.model = 0;
    mine.events.push_back({0.0f, kLamp, "flash", 0});
    mine.events.push_back({0.5f, kThigh, "step", 0});
    wem::Clip theirs;
    theirs.name = "other";
    theirs.model = 1;
    theirs.events.push_back({0.0f, kShin, "elsewhere", 0});
    document.clips.push_back(mine);
    document.clips.push_back(theirs);
    return document;
}

/// Every index-bearing value in the model, by NAME rather than by index — so a
/// picture taken before a reorder and one taken after compare equal exactly
/// when every reference followed its node — plus each node's world and pivot.
struct Picture {
    std::vector<std::string> names; ///< In list order; the one thing a reorder may change.
    std::vector<std::pair<std::string, std::string>> parents;
    std::vector<std::pair<std::string, Matrix44f>> worlds;
    std::vector<std::pair<std::string, Vector3f>> pivots;
    std::vector<std::pair<std::string, f32>> influences;
    std::string rigid;
    std::string gate;
    std::vector<std::string> channels;
    std::vector<std::string> events;
    std::vector<u32> otherEvents; ///< Another model's: raw, and never touched.
    std::string trail;
};

std::string NameOf(const wem::NodeTree& tree, u64 node) {
    return node < tree.size() ? tree.nodes[node].name : std::string("-");
}

Picture Take(const wem::Document& document) {
    Picture p;
    const wem::Model& model = document.models[0];
    const wem::NodeTree& tree = model.nodes;
    for (u32 i = 0; i < tree.size(); ++i) {
        const wem::Node& node = tree.nodes[i];
        p.names.push_back(node.name);
        p.parents.emplace_back(node.name, NameOf(tree, node.parent));
        p.worlds.emplace_back(node.name, wem::ToMatrix(tree.worldBind(i)));
        p.pivots.emplace_back(node.name, node.pivot);
    }
    for (const wem::geom::Influence& influence : model.meshes[0].skin.influences)
        p.influences.emplace_back(NameOf(tree, influence.bone), influence.weight);
    const std::optional<u32> rigid = model.meshes[0].sections[0].rigidNode;
    p.rigid = rigid ? NameOf(tree, *rigid) : "none";
    p.gate = NameOf(tree, static_cast<u64>(
                              model.meshes[0].sections[1].native.value(wem::kSectionVisibilityNode, -1)));
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        p.channels.push_back(NameOf(tree, channel.target.node));
    for (const wem::ClipEvent& event : document.clips[0].events)
        p.events.push_back(NameOf(tree, event.node));
    for (const wem::ClipEvent& event : document.clips[1].events)
        p.otherEvents.push_back(event.node);
    const u32 mist = Find(tree, "mist");
    p.trail = NameOf(tree, std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[mist].payload).trailLink);
    return p;
}

/// Sorted by name, so two pictures of the same nodes in a different list order
/// line up.
template <class T>
std::vector<std::pair<std::string, T>> ByName(std::vector<std::pair<std::string, T>> rows) {
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return rows;
}

/// The same model: every reference to the same node, every node where it was.
/// @p sameParents off for a pair either side of the link itself.
void CheckSame(const Picture& a, const Picture& b, bool sameParents = true) {
    if (sameParents)
        CHECK(ByName(a.parents) == ByName(b.parents));
    const auto wa = ByName(a.worlds);
    const auto wb = ByName(b.worlds);
    REQUIRE(wa.size() == wb.size());
    for (usize i = 0; i < wa.size(); ++i) {
        CHECK(wa[i].first == wb[i].first);
        CheckClose(wa[i].second, wb[i].second);
    }
    const auto pa = ByName(a.pivots);
    const auto pb = ByName(b.pivots);
    for (usize i = 0; i < pa.size() && i < pb.size(); ++i)
        for (int k = 0; k < 3; ++k)
            CHECK(pa[i].second.data[k] == Catch::Approx(pb[i].second.data[k]).margin(kEps));
    CHECK(a.influences == b.influences);
    CHECK(a.rigid == b.rigid);
    CHECK(a.gate == b.gate);
    CHECK(a.channels == b.channels);
    CHECK(a.events == b.events);
    CHECK(a.otherEvents == b.otherEvents);
    CHECK(a.trail == b.trail);
}

std::string ParentOf(const wem::NodeTree& tree, const std::string& name) {
    return NameOf(tree, tree.nodes[Find(tree, name)].parent);
}

} // namespace

TEST_CASE("a linked node keeps its place, and its subtree rides along", "[edit][link]") {
    wem::Document document = BuildDocument();
    const Picture before = Take(document);

    // The lamp under the thigh: the thigh comes first, so nothing moves in the
    // list and nothing but the node list is captured to undo it.
    const edit::NodeLinkEdit edit = edit::LinkNodes(document, 0, {kLamp}, kThigh);
    REQUIRE_FALSE(edit.empty());
    CHECK(edit.nodes == std::vector<u32>{kLamp});
    CHECK(edit.parent == kThigh);
    CHECK(edit.remap.empty());
    CHECK(edit.before.skins.empty());
    CHECK(edit.after.channelNodes.empty());

    const wem::NodeTree& tree = document.models[0].nodes;
    CHECK(tree.nodes[kLamp].parent == kThigh);
    CheckSame(Take(document), before, /*sameParents=*/false);
    // Where it is did not change; what it is relative to did.
    CHECK(tree.nodes[kLamp].local.translation !=
          BuildDocument().models[0].nodes.nodes[kLamp].local.translation);
}

TEST_CASE("a node that drops its parent's rotation, or its parent, stays put too", "[edit][link]") {
    wem::Document document = BuildDocument();
    const Picture before = Take(document);

    // Onto the turned hip: composed onto the hip's plain world, the shin would
    // swing 30 degrees and the sparks would move by the hip's whole offset.
    REQUIRE_FALSE(edit::LinkNodes(document, 0, {kShin, kSparks}, kHip).empty());
    const wem::NodeTree& tree = document.models[0].nodes;
    CHECK(tree.nodes[kShin].parent == kHip);
    CHECK(tree.nodes[kSparks].parent == kHip);
    CheckSame(Take(document), before, /*sameParents=*/false);
    // The sparks live in model space: their local IS their world, whoever the
    // parent is.
    CHECK(tree.nodes[kSparks].local.translation.z == Catch::Approx(20.0f).margin(kEps));
}

TEST_CASE("unlinked nodes are roots, where they were", "[edit][link]") {
    edit::EditSession session(BuildDocument(), wem::ProfileId::Wc3Classic);
    const Picture before = Take(session.Document());

    session.Selection().SetAll({kThigh, kLamp});
    REQUIRE(session.UnlinkSelected());
    // To the root never breaks the order, so no index moved.
    CHECK(session.Numbering() == 0);
    const wem::NodeTree& tree = *session.Nodes();
    CHECK(tree.nodes[kThigh].parent == wem::kInvalidNode);
    CHECK(tree.nodes[kLamp].parent == wem::kInvalidNode);
    // The thigh's children are still the thigh's.
    CHECK(tree.nodes[kShin].parent == kThigh);
    CheckSame(Take(session.Document()), before, /*sameParents=*/false);

    // Nothing left to unlink is not an edit.
    CHECK_FALSE(session.UnlinkSelected());
    CHECK(session.JournalSize() == 1);
}

TEST_CASE("a link under a later node reorders the tree, and every reference follows", "[edit][link]") {
    wem::Document document = BuildDocument();
    const Picture before = Take(document);

    // The hip under the lamp: the lamp comes after the hip, so the hip and its
    // subtree move to after it.
    const edit::NodeLinkEdit edit = edit::LinkNodes(document, 0, {kHip}, kLamp);
    REQUIRE_FALSE(edit.empty());
    const wem::NodeTree& tree = document.models[0].nodes;
    CHECK(tree.parentsPrecedeChildren());
    CHECK(Take(document).names == std::vector<std::string>{"root", "lamp", "mist", "hip", "thigh",
                                                           "shin", "sparks", "spray"});
    CHECK(edit.remap == std::vector<u32>{0, 3, 4, 5, 6, 1, 7, 2});
    CHECK(ParentOf(tree, "hip") == "lamp");
    CHECK(ParentOf(tree, "thigh") == "hip");
    // Skin, rigid node, gate, channels, this model's events and the mist's
    // trail all name the same nodes they named before; another model's clip
    // is left alone. And the whole leg is where it was.
    CheckSame(Take(document), before, /*sameParents=*/false);
    CHECK(document.models[0].meshes[0].sections[1].native.value(wem::kSectionVisibilityNode, -1) ==
          1);
    // A renumbering link captures the referencers it rewrote, to undo them.
    CHECK(edit.before.skins.size() == 1);
    CHECK(edit.after.channelNodes.size() == 3);
}

TEST_CASE("a node and its child linked together both hang off the new parent", "[edit][link]") {
    wem::Document document = BuildDocument();
    const Picture before = Take(document);
    REQUIRE_FALSE(edit::LinkNodes(document, 0, {kShin, kThigh}, kLamp).empty());
    const wem::NodeTree& tree = document.models[0].nodes;
    CHECK(tree.parentsPrecedeChildren());
    CHECK(ParentOf(tree, "thigh") == "lamp");
    CHECK(ParentOf(tree, "shin") == "lamp");
    CHECK(ParentOf(tree, "sparks") == "thigh");
    CheckSame(Take(document), before, /*sameParents=*/false);
}

TEST_CASE("a parent that would close a loop is refused", "[edit][link]") {
    const wem::Document built = BuildDocument();
    const wem::NodeTree& tree = built.models[0].nodes;
    CHECK(edit::CanLinkTo(tree, {kHip}, kLamp));
    CHECK(edit::CanLinkTo(tree, {kHip}, wem::kInvalidNode));
    CHECK_FALSE(edit::CanLinkTo(tree, {kHip}, kHip));    // itself
    CHECK_FALSE(edit::CanLinkTo(tree, {kHip}, kShin));   // its grandchild
    CHECK_FALSE(edit::CanLinkTo(tree, {kLamp, kThigh}, kSparks)); // under one of them
    CHECK_FALSE(edit::CanLinkTo(tree, {kLamp}, 99));
    CHECK(edit::CanLinkTo(tree, {kShin}, kSparks)); // a sibling is fine

    wem::Document document = BuildDocument();
    const Picture before = Take(document);
    CHECK(edit::LinkNodes(document, 0, {kHip}, kShin).empty());
    CHECK(edit::LinkNodes(document, 0, {kLamp, kThigh}, kThigh).empty());
    CheckSame(Take(document), before);
    CHECK(Take(document).names == before.names);
}

TEST_CASE("a link that changes no parent is nothing", "[edit][link]") {
    wem::Document document = BuildDocument();
    const Picture before = Take(document);
    CHECK(edit::LinkNodes(document, 0, {kThigh}, kHip).empty());
    CHECK(edit::LinkNodes(document, 0, {kRoot}, wem::kInvalidNode).empty());
    CHECK(edit::LinkNodes(document, 0, {}, kHip).empty());
    CHECK(edit::LinkNodes(document, 2, {kLamp}, kHip).empty());
    CheckSame(Take(document), before);

    edit::EditSession session(BuildDocument(), wem::ProfileId::Wc3Classic);
    CHECK_FALSE(session.LinkSelected(kLamp));
    CHECK_FALSE(session.UnlinkSelected());
    CHECK(session.JournalSize() == 0);
}

TEST_CASE("a link is exactly undone and redone, and the selection follows its nodes", "[edit][link]") {
    edit::EditSession session(BuildDocument(), wem::ProfileId::Wc3Classic);
    const Picture original = Take(session.Document());

    // The mist last, so it is the primary.
    session.Selection().Set(kHip);
    session.Selection().Add(kMist);
    REQUIRE(session.LinkSelected(kLamp));
    const Picture linked = Take(session.Document());
    const wem::NodeTree* tree = session.Nodes();
    CHECK(session.Selection().Nodes() == std::vector<u32>{Find(*tree, "mist"), Find(*tree, "hip")});
    CHECK(session.Selection().Primary() == Find(*tree, "mist"));
    CHECK(session.Numbering() == 1);

    REQUIRE(session.Undo());
    CheckSame(Take(session.Document()), original);
    CHECK(Take(session.Document()).names == original.names);
    CHECK(session.Selection().Nodes() == std::vector<u32>{kHip, kMist});
    CHECK(session.Selection().Primary() == kMist);
    CHECK(session.Numbering() == 2);

    REQUIRE(session.Redo());
    CheckSame(Take(session.Document()), linked);
    CHECK(Take(session.Document()).names == linked.names);
    CHECK(session.Selection().Primary() == Find(*session.Nodes(), "mist"));
    CHECK(session.Numbering() == 3);

    // In the journal with the other kinds of edit.
    tree = session.Nodes();
    REQUIRE(session.Commit(edit::SetNodeLocal(*session.Nodes(), Find(*tree, "shin"), Trs({1, 2, 3}))));
    REQUIRE(session.Commit(edit::AddNode(*session.Nodes(), MakeNode("tail", Find(*tree, "hip")))));
    session.Selection().Set(Find(*session.Nodes(), "tail"));
    REQUIRE(session.UnlinkSelected());
    for (int i = 0; i < 3; ++i)
        CHECK(session.Undo());
    CHECK(session.Numbering() == 3);
    CHECK(session.Undo());
    CHECK(session.Numbering() == 4);
    CHECK_FALSE(session.CanUndo());
    CheckSame(Take(session.Document()), original);
    CHECK(Take(session.Document()).names == original.names);
}

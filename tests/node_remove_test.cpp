// ============================================================================
// G9 — removing nodes (EDIT_MODE_DESIGN.md §11.6, §15).
//
// A removal is the one edit that renumbers the tree, so it is the one that can
// break things far from the node it took:
//
//   (a) a removed node's children go to its parent and stay where they were —
//       including a child with an inherit bit or `ModelSpace`, which WEM's own
//       recompose gets wrong because it composes onto the parent's plain world;
//   (b) every §10.6 referencer is renumbered past it — skin influences, a
//       section's rigid node and its visibility gate, animation channels, clip
//       events — and one that named it is reassigned (a bone's weights, up to
//       its parent) or invalidated (a channel), never left pointing at whatever
//       node slid into its slot;
//   (c) undo puts back exactly what was there, merged weights included, and
//       the selection follows the renumbering both ways.
//
// Device-free: a document built in memory, no renderer, no GPU, no corpus.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/remove.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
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

/// The node called @p name, wherever the removal left it.
u32 Find(const wem::NodeTree& tree, const std::string& name) {
    for (u32 i = 0; i < tree.size(); ++i)
        if (tree.nodes[i].name == name)
            return i;
    return wem::kInvalidNode;
}

enum : u32 { kRoot, kHip, kThigh, kShin, kSparks, kLamp };

/// root -> hip -> thigh -> {shin, sparks}, and a lamp on the root; one mesh
/// skinned to the leg, two animated channels and two clips — one of them for
/// another model, which a removal here must not touch.
///
/// The hip is turned, so a child re-solved against the wrong parent frame
/// lands somewhere else. The shin ignores its parent's rotation and the
/// sparks (a `PRE2` with particles in model space) ignore the parent entirely:
/// the two cases a plain recompose gets wrong.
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
    tree.nodes[kHip].local = Trs({0, 0, 40}, AxisAngle({0, 0, 1}, 30.0f));
    tree.nodes[kThigh].local = Trs({5, 0, -10}, AxisAngle({1, 0, 0}, -20.0f));
    tree.nodes[kShin].local = Trs({0, 2, -25});
    tree.nodes[kShin].flags = wem::NodeFlags::DontInheritRotation;
    tree.nodes[kSparks].local = Trs({7, 3, 20});
    tree.nodes[kSparks].flags = wem::NodeFlags::ModelSpace;
    tree.nodes[kLamp].local = Trs({3, 3, 9});
    edit::ConformPivots(tree);

    // Three vertices: one shared between hip and thigh (the merge), one on the
    // thigh alone (the move), one mostly on the shin (the renumbering).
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

std::vector<Matrix44f> Worlds(const wem::NodeTree& tree) {
    std::vector<Matrix44f> out;
    for (u32 i = 0; i < tree.size(); ++i)
        out.push_back(wem::ToMatrix(tree.worldBind(i)));
    return out;
}

/// Everything a removal can touch, flattened to values a CHECK can compare.
struct Picture {
    std::vector<std::string> names;
    std::vector<u32> parents;
    std::vector<Matrix44f> worlds;
    std::vector<Vector3f> pivots;
    std::vector<u32> offsets;
    std::vector<std::pair<u32, f32>> influences;
    std::optional<u32> rigid;
    i64 gate = -1;
    std::vector<u32> channels;
    std::vector<u32> events;
    std::vector<u32> otherEvents;
};

Picture Take(const wem::Document& document) {
    Picture p;
    const wem::Model& model = document.models[0];
    for (u32 i = 0; i < model.nodes.size(); ++i) {
        p.names.push_back(model.nodes.nodes[i].name);
        p.parents.push_back(model.nodes.nodes[i].parent);
        p.pivots.push_back(model.nodes.nodes[i].pivot);
    }
    p.worlds = Worlds(model.nodes);
    p.offsets = model.meshes[0].skin.offsets;
    for (const wem::geom::Influence& influence : model.meshes[0].skin.influences)
        p.influences.emplace_back(influence.bone, influence.weight);
    p.rigid = model.meshes[0].sections[0].rigidNode;
    p.gate = model.meshes[0].sections[1].native.value(wem::kSectionVisibilityNode, -1);
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        p.channels.push_back(channel.target.node);
    for (const wem::ClipEvent& event : document.clips[0].events)
        p.events.push_back(event.node);
    for (const wem::ClipEvent& event : document.clips[1].events)
        p.otherEvents.push_back(event.node);
    return p;
}

void CheckSame(const Picture& a, const Picture& b) {
    CHECK(a.names == b.names);
    CHECK(a.parents == b.parents);
    REQUIRE(a.worlds.size() == b.worlds.size());
    for (usize i = 0; i < a.worlds.size(); ++i)
        CheckClose(a.worlds[i], b.worlds[i]);
    CHECK(a.pivots == b.pivots);
    CHECK(a.offsets == b.offsets);
    CHECK(a.influences == b.influences);
    CHECK(a.rigid == b.rigid);
    CHECK(a.gate == b.gate);
    CHECK(a.channels == b.channels);
    CHECK(a.events == b.events);
    CHECK(a.otherEvents == b.otherEvents);
}

} // namespace

TEST_CASE("a removed node's children go to its parent and stay where they are", "[edit][remove]") {
    wem::Document document = BuildDocument();
    const std::vector<Matrix44f> before = Worlds(document.models[0].nodes);

    const edit::NodeRemoveEdit edit = edit::RemoveNodes(document, 0, {kThigh});
    REQUIRE_FALSE(edit.empty());
    CHECK(edit.removed == std::vector<u32>{kThigh});

    const wem::NodeTree& tree = document.models[0].nodes;
    REQUIRE(tree.size() == 5);
    CHECK(tree.parentsPrecedeChildren());
    CHECK(Find(tree, "thigh") == wem::kInvalidNode);

    const u32 shin = Find(tree, "shin");
    const u32 sparks = Find(tree, "sparks");
    CHECK(shin == edit.remap[kShin]);
    CHECK(tree.nodes[shin].parent == kHip);
    CHECK(tree.nodes[sparks].parent == kHip);
    // Where they were — the shin, which drops its parent's rotation, and the
    // sparks, which drop their parent altogether, included. The pivot is what
    // `toMdx` writes, so it has to agree too.
    CheckClose(wem::ToMatrix(tree.worldBind(shin)), before[kShin]);
    CheckClose(wem::ToMatrix(tree.worldBind(sparks)), before[kSparks]);
    CheckClose(wem::ToMatrix(tree.worldBind(Find(tree, "lamp"))), before[kLamp]);
    CHECK(tree.nodes[shin].pivot.z == Catch::Approx(before[kShin].data[3][2]).margin(kEps));
}

TEST_CASE("the flagged children are what WEM's own recompose moves", "[edit][remove]") {
    // The contrast, so the case above is known to exercise something: through
    // `RemoveNode`'s own `preserveWorld`, the two flagged children move.
    wem::Document document = BuildDocument();
    wem::NodeTree& tree = document.models[0].nodes;
    const std::vector<Matrix44f> before = Worlds(tree);
    wem::RemoveNode(tree, kThigh, wem::RemovePolicy::ReparentChildren,
                    wem::SkinPolicy::ReassignToParent, /*preserveWorld=*/true);
    const auto moved = [&](u32 node) {
        const Matrix44f now = wem::ToMatrix(tree.worldBind(node));
        f32 far = 0.0f;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                far = std::max(far, std::abs(now.data[r][c] - before[node].data[r][c]));
        return far;
    };
    CHECK(moved(kShin) > 0.1f);
    CHECK(moved(kSparks) > 0.1f);
}

TEST_CASE("a removed bone's skin goes to its parent, and every index after it moves", "[edit][remove]") {
    wem::Document document = BuildDocument();
    const edit::NodeRemoveEdit edit = edit::RemoveNodes(document, 0, {kThigh});
    REQUIRE_FALSE(edit.empty());
    CHECK(edit.reassigned == 3);

    const wem::Model& model = document.models[0];
    const u32 shin = Find(model.nodes, "shin");
    const u32 lamp = Find(model.nodes, "lamp");
    const wem::geom::SkinBinding& skin = model.meshes[0].skin;
    REQUIRE(skin.offsets.size() == 4);
    // v0: hip 0.5 + thigh 0.5 merge into one hip influence of 1.0.
    REQUIRE(skin.offsets[1] - skin.offsets[0] == 1);
    CHECK(skin.influences[skin.offsets[0]].bone == kHip);
    CHECK(skin.influences[skin.offsets[0]].weight == Catch::Approx(1.0f));
    // v1: the thigh alone goes to the hip.
    REQUIRE(skin.offsets[2] - skin.offsets[1] == 1);
    CHECK(skin.influences[skin.offsets[1]].bone == kHip);
    // v2: the shin keeps its share under its new index; the thigh's goes up.
    REQUIRE(skin.offsets[3] - skin.offsets[2] == 2);
    CHECK(skin.influences[skin.offsets[2]].bone == shin);
    CHECK(skin.influences[skin.offsets[2]].weight == Catch::Approx(0.7f));
    CHECK(skin.influences[skin.offsets[2] + 1].bone == kHip);

    CHECK(model.meshes[0].sections[0].rigidNode == shin);
    CHECK(model.meshes[0].sections[1].native.value(wem::kSectionVisibilityNode, -1) ==
          static_cast<i64>(lamp));

    // The thigh's own channel is invalidated, not handed to the node that took
    // its slot; the others follow their nodes.
    const std::vector<wem::AnimChannel>& channels = model.animChannels.channels;
    CHECK(channels[0].target.node == wem::kInvalidNode);
    CHECK(channels[1].target.node == shin);
    CHECK(channels[2].target.node == lamp);
    // This model's clip follows; another model's clip is not this tree's.
    CHECK(document.clips[0].events[0].node == lamp);
    CHECK(document.clips[0].events[1].node == wem::kInvalidNode);
    CHECK(document.clips[1].events[0].node == kShin);
}

TEST_CASE("a parent and its child removed together", "[edit][remove]") {
    wem::Document document = BuildDocument();
    const std::vector<Matrix44f> before = Worlds(document.models[0].nodes);
    const edit::NodeRemoveEdit edit = edit::RemoveNodes(document, 0, {kThigh, kHip});
    CHECK(edit.removed == std::vector<u32>{kHip, kThigh});

    const wem::NodeTree& tree = document.models[0].nodes;
    REQUIRE(tree.size() == 4);
    const u32 shin = Find(tree, "shin");
    CHECK(tree.nodes[shin].parent == kRoot);
    CheckClose(wem::ToMatrix(tree.worldBind(shin)), before[kShin]);
    CheckClose(wem::ToMatrix(tree.worldBind(Find(tree, "sparks"))), before[kSparks]);
    // Both bones' weights end on the root, the one ancestor left.
    for (const wem::geom::Influence& influence : document.models[0].meshes[0].skin.influences)
        CHECK((influence.bone == kRoot || influence.bone == shin));
}

TEST_CASE("a removed root leaves its children as roots, where they were", "[edit][remove]") {
    wem::Document document = BuildDocument();
    const std::vector<Matrix44f> before = Worlds(document.models[0].nodes);
    REQUIRE_FALSE(edit::RemoveNodes(document, 0, {kRoot}).empty());

    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 hip = Find(tree, "hip");
    const u32 lamp = Find(tree, "lamp");
    CHECK(tree.nodes[hip].parent == wem::kInvalidNode);
    CHECK(tree.nodes[lamp].parent == wem::kInvalidNode);
    CheckClose(wem::ToMatrix(tree.worldBind(hip)), before[kHip]);
    CheckClose(wem::ToMatrix(tree.worldBind(Find(tree, "shin"))), before[kShin]);
}

TEST_CASE("naming nothing that exists removes nothing", "[edit][remove]") {
    wem::Document document = BuildDocument();
    const Picture before = Take(document);
    CHECK(edit::RemoveNodes(document, 0, {}).empty());
    CHECK(edit::RemoveNodes(document, 0, {99}).empty());
    CHECK(edit::RemoveNodes(document, 3, {kHip}).empty());
    CheckSame(Take(document), before);
}

TEST_CASE("a removal is exactly undone and redone, and the selection follows", "[edit][remove]") {
    edit::EditSession session(BuildDocument(), wem::ProfileId::Wc3Classic);
    const Picture original = Take(session.Document());

    session.Selection().Set(kThigh);
    REQUIRE(session.RemoveSelected());
    REQUIRE(session.JournalSize() == 1);
    // Every index past the thigh moved, and so does the numbering that tells
    // an index held elsewhere (Select from List's picks) that it is stale.
    CHECK(session.Numbering() == 1);
    const Picture removed = Take(session.Document());
    CHECK(removed.names.size() == original.names.size() - 1);
    CHECK(session.Selection().Empty());

    REQUIRE(session.Undo());
    // Merged weights, renumbered channels, the invalidated one: all of it back,
    // and the node that came back is selected again.
    CheckSame(Take(session.Document()), original);
    CHECK(session.Selection().Nodes() == std::vector<u32>{kThigh});
    CHECK(session.Numbering() == 2);

    // A redo meets whatever is selected by then: the thigh goes, and the lamp
    // stays selected under the index it slides down to.
    session.Selection().Add(kLamp);
    REQUIRE(session.Redo());
    CheckSame(Take(session.Document()), removed);
    CHECK(session.Selection().Nodes() == std::vector<u32>{kLamp - 1});
    CHECK(session.Selection().Primary() == kLamp - 1);
    CHECK(session.Numbering() == 3);

    // And a removal sits in the journal with the other kinds of edit.
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, Find(*tree, "shin"), Trs({1, 2, 3}))));
    REQUIRE(session.Commit(edit::AddNode(*tree, MakeNode("tail", kHip))));
    // A move and a creation renumber nothing, stepped either way.
    for (int i = 0; i < 2; ++i)
        CHECK(session.Undo());
    CHECK(session.Numbering() == 3);
    CHECK(session.Undo());
    CHECK(session.Numbering() == 4);
    CHECK_FALSE(session.CanUndo());
    CheckSame(Take(session.Document()), original);
}

TEST_CASE("a node removed with nothing selected is not a removal", "[edit][remove]") {
    edit::EditSession session(BuildDocument(), wem::ProfileId::Wc3Classic);
    CHECK_FALSE(session.RemoveSelected());
    CHECK(session.JournalSize() == 0);
}

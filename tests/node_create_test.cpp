// ============================================================================
// G8 — the two edits the inspector added: create a node, and set the values on
// one that are not its transform (EDIT_MODE_DESIGN.md §11, §15).
//
// What is actually at risk here is not the fields. It is that the journal now
// holds three different kinds of entry and has to step through them in order,
// in both directions, and that two of those three can change the SHAPE of the
// tree rather than the numbers in it:
//
//   (a) an add is undone by dropping the last node — which is only sound while
//       the added node IS the last one, and the journal is what guarantees that;
//   (b) an inherit flag is a property that moves the model: it changes what
//       `EffectiveParentBind` composes, so the node's world bind moves with no
//       `local` touched, and §9.3's pivot and §9.2's poses have to follow it;
//   (c) undo can delete a node the selection is pointing at.
//
// Device-free: a tree built in memory, no renderer, no GPU, no corpus.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/document.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kEps = 1e-4f;

wem::Transform Trs(Vector3f t, Quaternion r = Quaternion{0, 0, 0, 1},
                   Vector3f s = Vector3f{1, 1, 1}) {
    wem::Transform out;
    out.translation = t;
    out.rotation = r;
    out.scale = s;
    return out;
}

Quaternion AxisAngle(Vector3f axis, f32 degrees) {
    return Quaternion::from_axis_angle(axis.normalized(), degrees * 3.14159265f / 180.0f);
}

void CheckClose(const Vector3f& a, const Vector3f& b, f32 eps = kEps) {
    CHECK(a.x == Catch::Approx(b.x).margin(eps));
    CHECK(a.y == Catch::Approx(b.y).margin(eps));
    CHECK(a.z == Catch::Approx(b.z).margin(eps));
}

wem::Node MakeNode(const char* name, u32 parent, wem::NodeKind kind = wem::NodeKind::Bone) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = kind;
    node.resetPayloadForKind();
    return node;
}

/// root -> hip -> thigh, plus a lamp on the root so a payload form has a kind
/// with values worth writing.
wem::NodeTree BuildTree(wem::RigConvention rig = wem::RigConvention::PivotRelative) {
    wem::NodeTree tree;
    tree.rig = rig;
    tree.add(MakeNode("root", wem::kInvalidNode));              // 0
    tree.add(MakeNode("hip", 0));                               // 1
    tree.add(MakeNode("thigh", 1));                             // 2
    tree.add(MakeNode("lamp", 0, wem::NodeKind::Light));        // 3

    tree.nodes[0].local = Trs({0, 0, 0});
    tree.nodes[1].local = Trs({0, 0, 40}, AxisAngle({0, 0, 1}, 12.0f));
    tree.nodes[2].local = Trs({5, 0, -10}, AxisAngle({1, 0, 0}, -20.0f));
    tree.nodes[3].local = Trs({3, 3, 9});

    if (rig == wem::RigConvention::PivotRelative) {
        edit::ConformPivots(tree);
        return tree;
    }
    wem::PoseSchema bind;
    bind.name = "bind";
    bind.space = wem::PoseSpace::Model;
    bind.inverse = true;
    bind.storage = wem::PoseStorage::Matrix;
    tree.poseSchema.push_back(bind);
    tree.authoritativePose = 0;
    for (u32 i = 0; i < tree.size(); ++i) {
        wem::Node& node = tree.nodes[i];
        node.poses.assign(1, wem::Inverse(tree.worldBind(i)));
        node.poseMatrices.assign(1, wem::ToMatrix(node.poses[0]));
    }
    return tree;
}

/// Every node's composed rest, as the one value the whole tree can be compared
/// on without caring which field carries it.
std::vector<Vector3f> Worlds(const wem::NodeTree& tree) {
    std::vector<Vector3f> out;
    for (u32 i = 0; i < tree.size(); ++i)
        out.push_back(tree.worldBind(i).translation);
    return out;
}

edit::NodeProps LampProps(const wem::NodeTree& tree, u32 node) {
    edit::NodeProps props = edit::CaptureNodeProps(tree, node);
    wem::LightPayload& light = std::get<wem::LightPayload>(props.payload);
    light.color = Vector3f{0.2f, 0.9f, 0.4f};
    light.intensity = 3.5f;
    light.attenuationEnd = 120.0f;
    return props;
}

wem::Document DocumentWith(wem::NodeTree tree) {
    wem::Document document;
    document.models.emplace_back();
    document.models[0].nodes = std::move(tree);
    return document;
}

} // namespace

TEST_CASE("a created node lands under its parent, at it", "[edit][create]") {
    wem::NodeTree tree = BuildTree();
    const u32 before = tree.size();

    edit::NodeAddEdit add = edit::AddNode(tree, MakeNode("hand", 2, wem::NodeKind::Attachment));

    REQUIRE_FALSE(add.empty());
    CHECK(add.node == before);
    CHECK(tree.size() == before + 1);
    CHECK(tree.parentsPrecedeChildren());
    CHECK(tree.nodes[add.node].parent == 2);
    CHECK(tree.nodes[add.node].kind == wem::NodeKind::Attachment);
    CHECK(tree.nodes[add.node].payloadMatchesKind());
    // An identity local means it lands exactly on its parent, and §9.3's pivot
    // is what an exporter writes — so the two have to agree the moment it
    // exists, not after the first drag.
    CheckClose(tree.worldBind(add.node).translation, tree.worldBind(2).translation);
    CheckClose(tree.nodes[add.node].pivot, tree.worldBind(add.node).translation);
}

TEST_CASE("a parent that does not exist creates nothing", "[edit][create]") {
    wem::NodeTree tree = BuildTree();
    const u32 before = tree.size();

    // The tree's one order invariant is "parents precede children". A forward
    // reference would break one-pass evaluation for every reader.
    const edit::NodeAddEdit add = edit::AddNode(tree, MakeNode("orphan", 99));

    CHECK(add.empty());
    CHECK(tree.size() == before);
    CHECK(tree.parentsPrecedeChildren());
}

TEST_CASE("an added node is exactly undone and exactly redone", "[edit][create]") {
    wem::NodeTree tree = BuildTree();
    const u32 before = tree.size();
    const std::vector<Vector3f> worlds = Worlds(tree);

    edit::NodeEdit entry = edit::AddNode(tree, MakeNode("tail", 1));
    REQUIRE_FALSE(edit::Empty(entry));

    edit::UndoEdit(tree, entry);
    REQUIRE(tree.size() == before);
    CHECK(Worlds(tree) == worlds);

    edit::RedoEdit(tree, entry);
    REQUIRE(tree.size() == before + 1);
    CHECK(tree.nodes[before].name == "tail");
    CHECK(tree.nodes[before].parent == 1);
    CHECK(tree.parentsPrecedeChildren());
}

TEST_CASE("a new bone gets one bind pose per schema row", "[edit][create]") {
    // Nothing in the Warcraft III scope has a schema at all; this is the arm
    // that stops a StarCraft II bone being created with no `IREF` to skin by.
    wem::NodeTree tree = BuildTree(wem::RigConvention::ExplicitBind);
    REQUIRE(tree.poseSchema.size() == 1);

    const edit::NodeAddEdit add = edit::AddNode(tree, MakeNode("extra", 1));
    REQUIRE_FALSE(add.empty());

    const wem::Node& created = tree.nodes[add.node];
    REQUIRE(created.poses.size() == 1);
    REQUIRE(created.poseMatrices.size() == 1);
    // The row is an inverse model-space bind, so the skinning matrix it implies
    // is the identity at rest — which is what "bound where it stands" means.
    const Matrix44f skin = tree.inverseBindMatrix(add.node) * wem::ToMatrix(tree.worldBind(add.node));
    const Matrix44f identity = Matrix44f::identity();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK(skin.data[r][c] == Catch::Approx(identity.data[r][c]).margin(1e-3f));
}

TEST_CASE("a property edit is exactly invertible", "[edit][props]") {
    wem::NodeTree tree = BuildTree();
    const wem::Node original = tree.nodes[3];

    edit::NodeProps props = LampProps(tree, 3);
    props.name = "torch";
    props.flags = wem::NodeFlags::Hidden;
    edit::NodeEdit entry = edit::SetNodeProps(tree, 3, props);
    REQUIRE_FALSE(edit::Empty(entry));

    CHECK(tree.nodes[3].name == "torch");
    CHECK(wem::hasFlag(tree.nodes[3].flags, wem::NodeFlags::Hidden));
    CHECK(std::get<wem::LightPayload>(tree.nodes[3].payload).intensity == Catch::Approx(3.5f));

    edit::UndoEdit(tree, entry);
    CHECK(tree.nodes[3].name == original.name);
    CHECK(tree.nodes[3].flags == original.flags);
    CHECK(std::get<wem::LightPayload>(tree.nodes[3].payload).intensity ==
          Catch::Approx(std::get<wem::LightPayload>(original.payload).intensity));

    edit::RedoEdit(tree, entry);
    CHECK(tree.nodes[3].name == "torch");
    CHECK(std::get<wem::LightPayload>(tree.nodes[3].payload).attenuationEnd ==
          Catch::Approx(120.0f));
}

TEST_CASE("a property edit that changes nothing journals nothing", "[edit][props]") {
    wem::NodeTree tree = BuildTree();
    const edit::NodePropsEdit same = edit::SetNodeProps(tree, 3, edit::CaptureNodeProps(tree, 3));
    CHECK(same.empty());

    // And the payload half of that has to be a real comparison, not a "the
    // fields I remembered to list" one.
    edit::NodeProps nudged = edit::CaptureNodeProps(tree, 3);
    std::get<wem::LightPayload>(nudged.payload).falloff += 1.0f;
    CHECK_FALSE(edit::SetNodeProps(tree, 3, nudged).empty());
}

TEST_CASE("an inherit flag moves the node, and the pivot follows", "[edit][props]") {
    wem::NodeTree tree = BuildTree();
    const Vector3f hipWorld = tree.worldBind(1).translation;
    const Vector3f thighWorld = tree.worldBind(2).translation;

    edit::NodeProps props = edit::CaptureNodeProps(tree, 2);
    props.flags = wem::NodeFlags::DontInheritTranslation;
    edit::NodeEdit entry = edit::SetNodeProps(tree, 2, props);
    REQUIRE_FALSE(edit::Empty(entry));

    // The flag drops the parent's translation out of the composition, so the
    // node moves although no `local` was written.
    const Vector3f moved = tree.worldBind(2).translation;
    CHECK((moved - thighWorld).length() > 1.0f);
    CHECK(tree.worldBind(1).translation.x == Catch::Approx(hipWorld.x).margin(kEps));
    // §9.3: the pivot is what `toMdx` writes, so it has to agree with where the
    // node now is — the whole reason a flag goes through the same machinery a
    // move does.
    CheckClose(tree.nodes[2].pivot, moved);

    edit::UndoEdit(tree, entry);
    CheckClose(tree.worldBind(2).translation, thighWorld);
    CheckClose(tree.nodes[2].pivot, thighWorld);
}

TEST_CASE("a gesture that ends where it started journals nothing", "[edit][props]") {
    wem::NodeTree tree = BuildTree();
    const std::vector<u32> touched = edit::NodesTouchedBy(tree, {1});
    std::vector<edit::NodeRestState> before = edit::CaptureNodeRests(tree, touched);

    // What a form field does while it is held: write, write, write back.
    edit::SetNodeLocal(tree, 1, Trs({0, 0, 55}));
    edit::SetNodeLocal(tree, 1, Trs({0, 0, 40}, AxisAngle({0, 0, 1}, 12.0f)));
    CHECK(edit::MakeRestEdit(before, tree).empty());

    edit::SetNodeLocal(tree, 1, Trs({0, 0, 55}));
    const edit::NodeRestEdit moved = edit::MakeRestEdit(std::move(before), tree);
    REQUIRE_FALSE(moved.empty());
    CHECK(moved.before.size() == moved.after.size());
    CHECK(moved.before.size() == touched.size());
}

TEST_CASE("the journal steps through all three kinds of edit", "[edit][journal]") {
    edit::EditSession session(DocumentWith(BuildTree()), wem::ProfileId::Wc3Classic);
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(tree != nullptr);

    const u32 count = tree->size();
    const std::vector<Vector3f> worlds = Worlds(*tree);
    const std::string lampName = tree->nodes[3].name;

    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Trs({0, 0, 70}))));
    edit::NodeProps props = LampProps(*tree, 3);
    props.name = "torch";
    REQUIRE(session.Commit(edit::SetNodeProps(*tree, 3, props)));
    REQUIRE(session.Commit(edit::AddNode(*tree, MakeNode("tail", 1))));

    REQUIRE(session.JournalSize() == 3);
    REQUIRE(tree->size() == count + 1);

    // Backwards through three different kinds of entry, in order.
    for (int i = 0; i < 3; ++i)
        CHECK(session.Undo());
    CHECK_FALSE(session.CanUndo());
    CHECK(tree->size() == count);
    CHECK(Worlds(*tree) == worlds);
    CHECK(tree->nodes[3].name == lampName);

    for (int i = 0; i < 3; ++i)
        CHECK(session.Redo());
    CHECK_FALSE(session.CanRedo());
    CHECK(tree->size() == count + 1);
    CHECK(tree->nodes[3].name == "torch");
    CHECK(tree->nodes[count].name == "tail");
}

TEST_CASE("undoing a creation drops it from the selection", "[edit][journal]") {
    edit::EditSession session(DocumentWith(BuildTree()), wem::ProfileId::Wc3Classic);
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(tree != nullptr);

    edit::NodeAddEdit add = edit::AddNode(*tree, MakeNode("tail", 1));
    const u32 created = add.node;
    REQUIRE(session.Commit(std::move(add)));
    session.Selection().Add(2);
    session.Selection().Add(created);
    REQUIRE(session.Selection().Count() == 2);
    REQUIRE(session.Selection().Primary() == created);

    REQUIRE(session.Undo());

    // A selection holding an index the tree no longer has is a crash waiting
    // for the next frame that projects it.
    CHECK(session.Selection().Count() == 1);
    CHECK(session.Selection().Contains(2));
    CHECK(session.Selection().Primary() < tree->size());
}

TEST_CASE("a redo branch walked away from is gone", "[edit][journal]") {
    edit::EditSession session(DocumentWith(BuildTree()), wem::ProfileId::Wc3Classic);
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(tree != nullptr);
    const u32 count = tree->size();

    REQUIRE(session.Commit(edit::AddNode(*tree, MakeNode("first", 1))));
    REQUIRE(session.Undo());
    REQUIRE(tree->size() == count);

    // The new entry replaces the undone one, so redo cannot resurrect a node
    // that would now land at an index the tree has given to something else.
    REQUIRE(session.Commit(edit::AddNode(*tree, MakeNode("second", 0))));
    CHECK_FALSE(session.CanRedo());
    CHECK(session.JournalSize() == 1);
    CHECK(tree->size() == count + 1);
    CHECK(tree->nodes[count].name == "second");
}

TEST_CASE("a particle-space bit is written in place, and undone in place", "[edit][props]") {
    // On a Warcraft III PRE2, ModelSpace is the space the PARTICLES live in; the
    // game's hierarchy never reads it to place the emitter. WEM reads it as
    // "detached from the parent", so written like an inherit bit it would move
    // the node — and with it the pivot `toMdx` writes. In place, the node's
    // local is re-solved instead and nothing that reaches the file moves.
    wem::NodeTree tree = BuildTree();
    const u32 emitter = tree.add(MakeNode("sparks", 1, wem::NodeKind::Wc3ParticleEmitter2));
    tree.nodes[emitter].local = Trs({5, -2, 3});
    edit::ConformPivots(tree);
    const wem::Transform localBefore = tree.nodes[emitter].local;
    const Vector3f world = tree.worldBind(emitter).translation;
    const Vector3f pivot = tree.nodes[emitter].pivot;

    edit::NodeProps props = edit::CaptureNodeProps(tree, emitter);
    props.flags = wem::NodeFlags::ModelSpace;

    // The contrast first, on a copy: the plain write moves the emitter.
    {
        wem::NodeTree moved = tree;
        CHECK_FALSE(edit::SetNodeProps(moved, emitter, props).empty());
        CHECK((moved.worldBind(emitter).translation - world).length() > 1.0f);
    }

    edit::NodeEdit entry = edit::SetNodePropsInPlace(tree, emitter, props);
    REQUIRE_FALSE(edit::Empty(entry));
    CHECK(wem::hasFlag(tree.nodes[emitter].flags, wem::NodeFlags::ModelSpace));
    CheckClose(tree.worldBind(emitter).translation, world);
    CheckClose(tree.nodes[emitter].pivot, pivot);
    // Detached, so the local IS the world now — which is what "in place" means
    // for a node that no longer composes onto anything.
    CheckClose(tree.nodes[emitter].local.translation, world);

    edit::UndoEdit(tree, entry);
    CHECK_FALSE(wem::hasFlag(tree.nodes[emitter].flags, wem::NodeFlags::ModelSpace));
    CheckClose(tree.nodes[emitter].local.translation, localBefore.translation);
    CheckClose(tree.worldBind(emitter).translation, world);

    edit::RedoEdit(tree, entry);
    CHECK(wem::hasFlag(tree.nodes[emitter].flags, wem::NodeFlags::ModelSpace));
    CheckClose(tree.worldBind(emitter).translation, world);

    // And back off again, in place: the local is re-solved against the hip.
    props.flags = wem::NodeFlags::None;
    CHECK_FALSE(edit::SetNodePropsInPlace(tree, emitter, props).empty());
    CheckClose(tree.worldBind(emitter).translation, world);
    CheckClose(tree.nodes[emitter].local.translation, localBefore.translation);
}

TEST_CASE("Create offers a game's own emitters, not the generic ones", "[edit][create]") {
    // The generic kinds name an effect file WEM does not hold — a Reforged
    // PopcornFX emitter imports as one, so Warcraft III still CARRIES them.
    // Made by hand, one would be an emitter of nothing.
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged}) {
        CHECK(wem::CarriesNodeKind(profile, wem::NodeKind::ParticleEmitter));
        CHECK_FALSE(edit::CreatableNodeKind(profile, wem::NodeKind::ParticleEmitter));
        CHECK_FALSE(edit::CreatableNodeKind(profile, wem::NodeKind::RibbonEmitter));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3ParticleEmitter1));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3ParticleEmitter2));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3RibbonEmitter));
        CHECK_FALSE(edit::CreatableNodeKind(profile, wem::NodeKind::Sc2ParticleEmitter));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Helper));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::CollisionShape));
    }
    // A game with no system of its own keeps the generic kind: it is the only
    // emitter that game has.
    if (wem::CarriesNodeKind(wem::ProfileId::Generic, wem::NodeKind::ParticleEmitter))
        CHECK(edit::CreatableNodeKind(wem::ProfileId::Generic, wem::NodeKind::ParticleEmitter));
}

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

#include "edit/anim_channels.h"
#include "edit/anim_key_write.h"
#include "edit/create_commit.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/physics_forces.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string>
#include <utility>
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

    edit::EditStep entry = edit::AddNode(tree, MakeNode("tail", 1));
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
    edit::EditStep entry = edit::SetNodeProps(tree, 3, props);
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
    edit::EditStep entry = edit::SetNodeProps(tree, 2, props);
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

    edit::EditStep entry = edit::SetNodePropsInPlace(tree, emitter, props);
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
    // The generic kinds are a name and a node — a Reforged PopcornFX emitter
    // imported as one before it had a kind of its own, so Warcraft III still
    // CARRIES them. Made by hand, one would be an emitter of nothing.
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged}) {
        CHECK(wem::CarriesNodeKind(profile, wem::NodeKind::ParticleEmitter));
        CHECK_FALSE(edit::CreatableNodeKind(profile, wem::NodeKind::ParticleEmitter));
        CHECK_FALSE(edit::CreatableNodeKind(profile, wem::NodeKind::RibbonEmitter));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3ParticleEmitter1));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3ParticleEmitter2));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3RibbonEmitter));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Wc3CornEmitter));
        CHECK_FALSE(edit::CreatableNodeKind(profile, wem::NodeKind::Sc2ParticleEmitter));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::Helper));
        CHECK(edit::CreatableNodeKind(profile, wem::NodeKind::CollisionShape));
    }
    // A game with no system of its own keeps the generic kind: it is the only
    // emitter that game has.
    if (wem::CarriesNodeKind(wem::ProfileId::Generic, wem::NodeKind::ParticleEmitter))
        CHECK(edit::CreatableNodeKind(wem::ProfileId::Generic, wem::NodeKind::ParticleEmitter));
}

// ---- Create's types and clicks (§11.9) ---------------------------------------

namespace {

/// A pointer straight down at (@p x, @p y), from a camera looking straight
/// down with +Y up the screen: the Top view.
edit::CreateRay FromAbove(f32 x, f32 y) {
    edit::CreateRay ray;
    ray.origin = Vector3f{x, y, 500.0f};
    ray.direction = Vector3f{0, 0, -1};
    ray.forward = Vector3f{0, 0, -1};
    ray.up = Vector3f{0, 1, 0};
    return ray;
}

/// A pointer along +Y at (@p x, @p z), from a camera looking along +Y with +Z
/// up the screen: the Front view.
edit::CreateRay FromFront(f32 x, f32 z) {
    edit::CreateRay ray;
    ray.origin = Vector3f{x, -500.0f, z};
    ray.direction = Vector3f{0, 1, 0};
    ray.forward = Vector3f{0, 1, 0};
    ray.up = Vector3f{0, 0, 1};
    return ray;
}

/// @p tool clicked at each ray in turn — the first places it, each after that
/// closes a step where it points — until it is a finished node.
wem::Node Drafted(const wem::NodeTree& tree, edit::CreateTool tool, u32 parent,
                  std::initializer_list<edit::CreateRay> clicks) {
    edit::NodeDraft draft = edit::BeginDraft(tool, tree, parent, {});
    for (const edit::CreateRay& ray : clicks) {
        REQUIRE(edit::AimDraft(draft, tree, ray, 0.0f));
        if (edit::AdvanceDraft(draft, ray))
            return draft.node;
    }
    FAIL("the clicks ran out before the node was finished");
    return draft.node;
}

/// The same, added the way the tool adds it.
u32 CreateBy(wem::NodeTree& tree, edit::CreateTool tool, u32 parent,
             std::initializer_list<edit::CreateRay> clicks) {
    return edit::AddNode(tree, Drafted(tree, tool, parent, clicks)).node;
}

const wem::CollisionShapeDesc& ShapeOf(const wem::NodeTree& tree, u32 node) {
    return std::get<wem::CollisionPayload>(tree.nodes[node].payload).shape;
}

} // namespace

TEST_CASE("Create's types are the tab's five categories", "[edit][create][tool]") {
    using Tool = edit::CreateTool;
    using Category = edit::CreateCategory;
    const std::pair<Tool, Category> expected[] = {
        {Tool::Bone, Category::Skeleton},       {Tool::Helper, Category::Skeleton},
        {Tool::Attachment, Category::InGame},   {Tool::Event, Category::InGame},
        {Tool::OmniLight, Category::Scene},     {Tool::Camera, Category::Scene},
        {Tool::Box, Category::Collision},       {Tool::Sphere, Category::Collision},
        {Tool::Cylinder, Category::Collision},  {Tool::Particle, Category::Effects},
        {Tool::Particle2, Category::Effects},   {Tool::Ribbon, Category::Effects},
        {Tool::Corn, Category::Effects},        {Tool::FaceFx, Category::InGame},
    };
    // StarCraft II's, offered under it alone (EDIT_MODE_SC2_PROFILE_PLAN.md S5.6, S7.1).
    const std::pair<Tool, Category> starcraft[] = {
        {Tool::Sc2Particle, Category::Effects}, {Tool::Sc2Ribbon, Category::Effects},
        {Tool::Sc2SplineRibbon, Category::Effects}, {Tool::ForceField, Category::Effects},
        {Tool::VertexWarp, Category::Effects},  {Tool::HitTest, Category::Collision},
        {Tool::Projector, Category::Scene},     {Tool::SpotLight, Category::Scene},
        {Tool::DirectionalLight, Category::Scene}};
    STATIC_REQUIRE(std::size(expected) + std::size(starcraft) == static_cast<usize>(Tool::Count));
    for (const auto& [tool, category] : starcraft) {
        CHECK(edit::CategoryOf(tool) == category);
        CHECK(edit::ToolOffered(wem::ProfileId::Sc2, tool));
        CHECK(edit::ToolOffered(wem::ProfileId::Heroes, tool));
        CHECK_FALSE(edit::ToolOffered(wem::ProfileId::Wc3Reforged, tool));
        CHECK(edit::StepsOf(tool).front() == edit::CreateStep::Place);
    }
    // Warcraft III's colliders are not StarCraft II's hit tests.
    CHECK_FALSE(edit::ToolOffered(wem::ProfileId::Sc2, Tool::Box));
    CHECK(edit::KindOf(Tool::Sc2SplineRibbon) == wem::NodeKind::Sc2RibbonEmitter);
    CHECK(edit::StepsOf(Tool::Sc2SplineRibbon).back() == edit::CreateStep::End);
    for (const auto& [tool, category] : expected) {
        CHECK(edit::CategoryOf(tool) == category);
        // Every one of them is Warcraft III's to make, and none is a generic
        // emitter (`CreatableNodeKind`).
        CHECK(edit::ToolOffered(wem::ProfileId::Wc3Classic, tool));
        CHECK(edit::ToolOffered(wem::ProfileId::Wc3Reforged, tool));
        CHECK(edit::StepsOf(tool).front() == edit::CreateStep::Place);
    }
    CHECK(edit::KindOf(Tool::Particle) == wem::NodeKind::Wc3ParticleEmitter1);
    CHECK(edit::KindOf(Tool::Particle2) == wem::NodeKind::Wc3ParticleEmitter2);
    CHECK(edit::KindOf(Tool::Ribbon) == wem::NodeKind::Wc3RibbonEmitter);
    CHECK(edit::KindOf(Tool::Corn) == wem::NodeKind::Wc3CornEmitter);
    CHECK(edit::KindOf(Tool::FaceFx) == wem::NodeKind::Wc3FaceFx);
    CHECK_FALSE(edit::ToolOffered(wem::ProfileId::Sc2, Tool::FaceFx));
    CHECK_FALSE(edit::ToolOffered(wem::ProfileId::Sc2, Tool::Particle2));
    CHECK_FALSE(edit::ToolOffered(wem::ProfileId::Sc2, Tool::Corn));

    // The steps each type was asked to take.
    using Step = edit::CreateStep;
    const auto steps = [](Tool tool) {
        const std::span<const Step> s = edit::StepsOf(tool);
        return std::vector<Step>(s.begin(), s.end());
    };
    CHECK(steps(Tool::OmniLight) == std::vector<Step>{Step::Place});
    CHECK(steps(Tool::Bone) == std::vector<Step>{Step::Place});
    CHECK(steps(Tool::Particle2) == std::vector<Step>{Step::Place, Step::Plane});
    CHECK(steps(Tool::Ribbon) == std::vector<Step>{Step::Place, Step::Span});
    CHECK(steps(Tool::Corn) == std::vector<Step>{Step::Place});
    CHECK(steps(Tool::Box) == std::vector<Step>{Step::Place, Step::Base, Step::Height});
    CHECK(steps(Tool::Sphere) == std::vector<Step>{Step::Place, Step::Radius});
    CHECK(steps(Tool::Cylinder) == std::vector<Step>{Step::Place, Step::Radius, Step::Height});
}

TEST_CASE("a created node starts as one that works", "[edit][create][tool]") {
    const wem::NodeTree tree = BuildTree();
    const auto payload = [&](edit::CreateTool tool) {
        return edit::BeginDraft(tool, tree, wem::kInvalidNode, {}).node.payload;
    };

    const auto light = std::get<wem::LightPayload>(payload(edit::CreateTool::OmniLight));
    CHECK(light.kind == wem::LightKind::Omni);
    CHECK(light.intensity > 0.0f);
    CHECK(light.color.length() > 0.0f);
    CHECK(light.attenuationStart > 0.0f);
    CHECK(light.attenuationEnd > light.attenuationStart); // a reach that reaches

    // StarCraft II's are the Art Tools' export of 3ds Max's new light: its
    // reach in the `.m3`'s unit, a spot's cone whole, in radians.
    const auto sc2 = [&](edit::CreateTool tool) {
        return std::get<wem::LightPayload>(
            edit::BeginDraft(tool, tree, wem::kInvalidNode, {}, wem::ProfileId::Sc2).node.payload);
    };
    CHECK(sc2(edit::CreateTool::OmniLight).kind == wem::LightKind::Omni);
    CHECK(sc2(edit::CreateTool::OmniLight).attenuationEnd == Catch::Approx(light.attenuationEnd * 0.01f));
    const wem::LightPayload spot = sc2(edit::CreateTool::SpotLight);
    CHECK(spot.kind == wem::LightKind::Spot);
    CHECK(spot.attenuationStart == Catch::Approx(0.8f));
    CHECK(spot.attenuationEnd == Catch::Approx(2.0f));
    CHECK(spot.hotSpot == Catch::Approx(43.0f * 3.14159265f / 180.0f));
    CHECK(spot.falloff == Catch::Approx(45.0f * 3.14159265f / 180.0f));
    CHECK(sc2(edit::CreateTool::DirectionalLight).kind == wem::LightKind::Directional);

    const auto camera = std::get<wem::CameraPayload>(payload(edit::CreateTool::Camera));
    CHECK(camera.fov > 0.0f);
    CHECK(camera.fov < 3.14159f); // radians, as MDX stores it
    CHECK(camera.nearClip > 0.0f);
    CHECK(camera.farClip > camera.nearClip);

    // An event's id is its track's global sequence, and zero names one.
    CHECK(std::get<wem::EventPayload>(payload(edit::CreateTool::Event)).id == wem::kInvalidIndex);
    // StarCraft II's fires the game's sound event, named as the Art Tools name one.
    CHECK(edit::ToolOffered(wem::ProfileId::Sc2, edit::CreateTool::Event));
    const wem::Node sc2Event =
        edit::BeginDraft(edit::CreateTool::Event, tree, wem::kInvalidNode, {}, wem::ProfileId::Sc2).node;
    CHECK(std::get<wem::EventPayload>(sc2Event.payload).sc2Event == "Evt_Sound");
    CHECK(std::get<wem::EventPayload>(sc2Event.payload).category == wem::EventCategory::None);
    CHECK(sc2Event.name == "Evt_Sound");

    const auto prem = std::get<wem::Wc3ParticleEmitter1Payload>(payload(edit::CreateTool::Particle));
    CHECK(prem.emissionRate > 0.0f);
    CHECK(prem.lifespan > 0.0f);
    CHECK(prem.speed > 0.0f);
    CHECK(prem.usesMdl);

    const auto pe2 = std::get<wem::Wc3ParticleEmitter2Payload>(payload(edit::CreateTool::Particle2));
    CHECK(pe2.emissionRate > 0.0f);
    CHECK(pe2.lifespan > 0.0f);
    CHECK(pe2.speed > 0.0f);
    CHECK(pe2.start.alpha > 0);
    CHECK(pe2.middle.alpha > 0);
    for (const wem::Wc3ParticleSegment* segment : {&pe2.start, &pe2.middle, &pe2.end}) {
        CHECK(segment->scaling > 0.0f);
        CHECK(segment->color.length() > 0.0f);
    }
    CHECK(pe2.rows >= 1);
    CHECK(pe2.columns >= 1);
    CHECK(pe2.headLife.repeat >= 1);
    // The one thing it cannot have without asking: the export draws the first.
    CHECK(pe2.texture == wem::kInvalidIndex);

    const auto ribbon = std::get<wem::Wc3RibbonEmitterPayload>(payload(edit::CreateTool::Ribbon));
    CHECK(ribbon.emissionRate > 0);
    CHECK(ribbon.lifespan > 0.0f);
    CHECK(ribbon.alpha > 0.0f);
    CHECK(ribbon.materialSlot == wem::kInvalidIndex);

    // The effect as it was authored: every multiplier at one, and no effect
    // until the Edit tab names one.
    const auto corn = std::get<wem::Wc3CornEmitterPayload>(payload(edit::CreateTool::Corn));
    CHECK(corn.lifespan == 1.0f);
    CHECK(corn.emissionRate == 1.0f);
    CHECK(corn.speed == 1.0f);
    CHECK(corn.alpha == 1.0f);
    CHECK(corn.color.x == 1.0f);
    CHECK(corn.color.y == 1.0f);
    CHECK(corn.color.z == 1.0f);
    CHECK(corn.effect.path.empty());

    CHECK(std::get<wem::CollisionPayload>(payload(edit::CreateTool::Box)).shape.kind ==
          wem::CollisionShapeKind::Box);
    CHECK(std::get<wem::CollisionPayload>(payload(edit::CreateTool::Sphere)).shape.kind ==
          wem::CollisionShapeKind::Sphere);
    CHECK(std::get<wem::CollisionPayload>(payload(edit::CreateTool::Cylinder)).shape.kind ==
          wem::CollisionShapeKind::Cylinder);

    // A camera is a root whatever parent is asked for: MDX gives it none. So
    // is a FaceFX actor, which has no node chunk at all.
    CHECK(edit::BeginDraft(edit::CreateTool::Camera, tree, 1, {}).node.parent ==
          wem::kInvalidNode);
    CHECK(edit::BeginDraft(edit::CreateTool::FaceFx, tree, 1, {}).node.parent == wem::kInvalidNode);
    CHECK(std::get<wem::Wc3FaceFxPayload>(payload(edit::CreateTool::FaceFx)).actor.path.empty());
    CHECK(edit::BeginDraft(edit::CreateTool::Helper, tree, 1, {}).node.parent == 1);
    CHECK(edit::BeginDraft(edit::CreateTool::Helper, tree, 99, {}).node.parent ==
          wem::kInvalidNode);
}

TEST_CASE("a created node gets a name nothing has yet", "[edit][create][tool]") {
    wem::NodeTree tree = BuildTree();
    // A FaceFX actor is "Node", as every shipped file's is, until one is.
    CHECK(edit::DefaultNodeName(edit::CreateTool::FaceFx, tree) == "Node");
    {
        wem::NodeTree named = BuildTree();
        named.add(MakeNode("Node", wem::kInvalidNode, wem::NodeKind::Wc3FaceFx));
        CHECK(edit::DefaultNodeName(edit::CreateTool::FaceFx, named) == "Node01");
    }
    CHECK(edit::DefaultNodeName(edit::CreateTool::Bone, tree) == "Bone01");
    CHECK(edit::DefaultNodeName(edit::CreateTool::Box, tree) == "Collision Box01");
    tree.add(MakeNode("Bone01", 0));
    CHECK(edit::DefaultNodeName(edit::CreateTool::Bone, tree) == "Bone02");

    // An attachment is found by name, so it takes an attachment point's.
    CHECK(edit::DefaultNodeName(edit::CreateTool::Attachment, tree) == "Origin Ref");
    tree.add(MakeNode("Origin Ref", 0, wem::NodeKind::Attachment));
    CHECK(edit::DefaultNodeName(edit::CreateTool::Attachment, tree) == "Overhead Ref");
    // StarCraft II's are the game's own (EDIT_MODE_SC2_PROFILE_PLAN.md S7.7).
    CHECK(edit::DefaultNodeName(edit::CreateTool::Attachment, tree, wem::ProfileId::Sc2) == "Ref_Origin");
    CHECK(edit::DefaultNodeName(edit::CreateTool::Attachment, tree, wem::ProfileId::Heroes) == "Ref_Origin");

    // A name the user typed wins.
    CHECK(edit::BeginDraft(edit::CreateTool::Bone, tree, 0, "Spine").node.name == "Spine");
}

TEST_CASE("the construction plane faces the view", "[edit][create][tool]") {
    const Vector3f at{1, 2, 3};
    // The ground, from anywhere that looks down on it at all — the viewer's
    // own camera, thirty degrees up, included.
    CHECK(edit::FacingPlane(at, {0.1f, 0.2f, -0.97f}).axis == 2);
    CHECK(edit::FacingPlane(at, {0.6f, 0.6f, -0.5f}).axis == 2);
    CHECK(edit::FacingPlane(at, {0.1f, 0.9f, 0.4f}).axis == 2); // from below too
    // A view too level to hit it well draws on the upright plane it faces.
    CHECK(edit::FacingPlane(at, {0.1f, 0.95f, -0.3f}).axis == 1); // the front
    CHECK(edit::FacingPlane(at, {-0.95f, 0.2f, -0.2f}).axis == 0); // the side
    CheckClose(edit::FacingPlane(at, {0, 0, -1}).origin, at);
    // An upright plane faces the eye; the ground faces up, from above or below.
    CHECK(edit::FacingPlane(at, {0.1f, 0.95f, -0.3f}).toward == -1.0f);
    CHECK(edit::FacingPlane(at, {-0.95f, 0.2f, -0.2f}).toward == 1.0f);
    CHECK(edit::FacingPlane(at, {0.1f, 0.9f, 0.4f}).toward == 1.0f);
}

TEST_CASE("a click places the node on the plane through its parent", "[edit][create][tool]") {
    wem::NodeTree tree = BuildTree();
    // The hip stands 40 up, turned 12 degrees: the new node's local has to be
    // solved against that turn, or it lands off the pointer.
    const u32 made = CreateBy(tree, edit::CreateTool::Helper, 1, {FromAbove(7.0f, -3.0f)});
    REQUIRE(made == 4);
    CHECK(tree.nodes[made].parent == 1);
    CheckClose(tree.worldBind(made).translation, Vector3f{7, -3, 40});
    CheckClose(tree.nodes[made].pivot, Vector3f{7, -3, 40}); // §9.3, conformed on add

    // From the front the plane stands up, still through the parent.
    const u32 front = CreateBy(tree, edit::CreateTool::Helper, 1, {FromFront(4.0f, 55.0f)});
    CheckClose(tree.worldBind(front).translation, Vector3f{4, 0, 55});

    // A root's plane goes through the model's origin.
    const u32 root = CreateBy(tree, edit::CreateTool::OmniLight, wem::kInvalidNode,
                              {FromAbove(2.0f, 3.0f)});
    CheckClose(tree.worldBind(root).translation, Vector3f{2, 3, 0});

    // Snapped from the plane's origin, in the plane only.
    edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Helper, tree, 1, {});
    REQUIRE(edit::AimDraft(draft, tree, FromAbove(7.0f, -3.0f), 5.0f));
    CheckClose(draft.anchor, Vector3f{5, -5, 40});

    // A ray that runs along the plane gives it no answer, and moves nothing.
    edit::CreateRay grazing = FromAbove(7.0f, -3.0f);
    grazing.direction = Vector3f{1, 0, 0};
    CHECK_FALSE(edit::AimDraft(draft, tree, grazing, 0.0f));
    CheckClose(draft.anchor, Vector3f{5, -5, 40});
}

TEST_CASE("each step measures what its type sizes", "[edit][create][tool]") {
    wem::NodeTree tree = BuildTree();
    const u32 root = wem::kInvalidNode;

    SECTION("a box: its base corner to corner, then its height") {
        const u32 box = CreateBy(tree, edit::CreateTool::Box, root,
                                 {FromAbove(10, 10), FromAbove(16, 2), FromAbove(0, 12)});
        const wem::CollisionShapeDesc& shape = ShapeOf(tree, box);
        // The node stands between the two corners, and the box's corners are
        // around it (§5.2); the height is how far the pointer moved UP from
        // where the step began — here 10, from y 2 to y 12.
        CheckClose(tree.worldBind(box).translation, Vector3f{13, 6, 0});
        CheckClose(shape.box.minimum, Vector3f{-3, -4, 0});
        CheckClose(shape.box.maximum, Vector3f{3, 4, 10});
        // Down is a box that hangs below its node.
        const u32 low = CreateBy(tree, edit::CreateTool::Box, root,
                                 {FromAbove(0, 0), FromAbove(4, 4), FromAbove(0, -1)});
        CheckClose(tree.worldBind(low).translation, Vector3f{2, 2, 0});
        CheckClose(ShapeOf(tree, low).box.minimum, Vector3f{-2, -2, -5});
        CheckClose(ShapeOf(tree, low).box.maximum, Vector3f{2, 2, 0});
    }
    SECTION("a sphere: its centre where it was placed, in model space") {
        const u32 sphere = CreateBy(tree, edit::CreateTool::Sphere, 1,
                                    {FromAbove(10, 10), FromAbove(13, 14)});
        const wem::CollisionShapeDesc& shape = ShapeOf(tree, sphere);
        CheckClose(shape.sphere.center, Vector3f{10, 10, 40});
        CHECK(shape.sphere.radius == Catch::Approx(5.0f));
    }
    SECTION("a cylinder stands on Z, whatever the view") {
        const u32 top = CreateBy(tree, edit::CreateTool::Cylinder, root,
                                 {FromAbove(0, 0), FromAbove(3, 4), FromAbove(0, 12)});
        CHECK(ShapeOf(tree, top).sphere.radius == Catch::Approx(5.0f));
        CheckClose(ShapeOf(tree, top).box.minimum, Vector3f{0, 0, 0});
        CheckClose(ShapeOf(tree, top).box.maximum, Vector3f{0, 0, 8});
        // From the front too: a Warcraft III file holds a base, a height and a
        // radius, so a cylinder drawn towards the viewer could not be written.
        // Its base is edge on there, and the radius is how far the pointer is
        // from the axis across the view.
        const u32 front = CreateBy(tree, edit::CreateTool::Cylinder, root,
                                   {FromFront(0, 0), FromFront(2, 5), FromFront(2, 12)});
        CHECK(ShapeOf(tree, front).sphere.radius == Catch::Approx(2.0f));
        CheckClose(ShapeOf(tree, front).box.maximum, Vector3f{0, 0, 7});
    }
    SECTION("a cylinder has its axis before its height") {
        // While only the radius is measured it is a disc, but a disc square to
        // the axis it will grow along, so its ring is drawn in the right plane.
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Cylinder, tree, root, {});
        REQUIRE(edit::AimDraft(draft, tree, FromFront(0, 0), 0.0f));
        CHECK_FALSE(edit::AdvanceDraft(draft, FromFront(0, 0)));
        const auto& shape = std::get<wem::CollisionPayload>(draft.node.payload).shape;
        CHECK(shape.box.maximum.z > 0.0f);
        CHECK(shape.box.maximum.x == 0.0f);
        CHECK(shape.box.maximum.y == 0.0f);
    }
    SECTION("a PRE2's plane is its own, whatever the view") {
        const u32 pe2 = CreateBy(tree, edit::CreateTool::Particle2, root,
                                 {FromAbove(0, 0), FromAbove(12, -4)});
        const auto& payload = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[pe2].payload);
        CheckClose(tree.worldBind(pe2).translation, Vector3f{6, -2, 0});
        // LENGTH on the node's X and WIDTH on its Y, as §5.2 draws them.
        CHECK(payload.length == Catch::Approx(12.0f));
        CHECK(payload.width == Catch::Approx(4.0f));
        // Placed from the front, it is still sized in the horizontal plane.
        edit::CreateRay tilted = FromFront(0, 0);
        tilted.direction = Vector3f{0.0f, 0.95f, -0.3122f};
        tilted.forward = tilted.direction;
        tilted.origin = Vector3f{0, -40, 30};
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Particle2, tree, root, {});
        REQUIRE(edit::AimDraft(draft, tree, tilted, 0.0f));
        CHECK(draft.plane.axis == 1);
        CHECK_FALSE(edit::AdvanceDraft(draft, tilted));
        edit::CreateRay down = tilted;
        down.origin = draft.anchor + Vector3f{6, 10, 10};
        down.direction = Vector3f{0, 0, -1};
        REQUIRE(edit::AimDraft(draft, tree, down, 0.0f));
        const auto& drawn = std::get<wem::Wc3ParticleEmitter2Payload>(draft.node.payload);
        CHECK(drawn.length == Catch::Approx(6.0f));
        CHECK(drawn.width == Catch::Approx(10.0f));
    }
    SECTION("a ribbon's height is the same above and below") {
        const u32 ribbon = CreateBy(tree, edit::CreateTool::Ribbon, root,
                                    {FromAbove(0, 0), FromAbove(3, 4)});
        const auto& payload = std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[ribbon].payload);
        CHECK(payload.heightAbove == Catch::Approx(5.0f));
        CHECK(payload.heightBelow == Catch::Approx(5.0f));
    }
    SECTION("a size snaps to the grid step") {
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Box, tree, root, {});
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(0, 0), 2.0f));
        CHECK_FALSE(edit::AdvanceDraft(draft, FromAbove(0, 0)));
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(5.9f, 8.2f), 2.0f));
        const auto& shape = std::get<wem::CollisionPayload>(draft.node.payload).shape;
        CheckClose(shape.box.maximum, Vector3f{3, 4, 0});
        CheckClose(draft.anchor, Vector3f{3, 4, 0});
    }
}

namespace {

/// A pointer at @p target from a camera at @p eye looking along @p forward.
edit::CreateRay Toward(const Vector3f& eye, const Vector3f& forward, const Vector3f& up, const Vector3f& target) {
    edit::CreateRay ray;
    ray.origin = eye;
    ray.direction = (target - eye).normalized();
    ray.forward = forward.normalized();
    ray.up = up.normalized();
    return ray;
}

} // namespace

TEST_CASE("a height rises with the corner under the pointer", "[edit][create][tool]") {
    wem::NodeTree tree = BuildTree();
    const u32 root = wem::kInvalidNode;
    // Forty-five degrees down on the origin: a height read up the screen would
    // lag behind the pointer by the cosine of that.
    const Vector3f eye{0, -40, 40};
    const Vector3f forward{0, 1, -1};
    const Vector3f up{0, 1, 1};
    const auto at = [&](f32 x, f32 y, f32 z) { return Toward(eye, forward, up, Vector3f{x, y, z}); };

    SECTION("a box: the far corner of its base goes where the pointer goes") {
        const u32 box = CreateBy(tree, edit::CreateTool::Box, root, {at(0, 0, 0), at(4, 6, 0), at(4, 6, 5)});
        CheckClose(ShapeOf(tree, box).box.minimum, Vector3f{-2, -3, 0});
        CheckClose(ShapeOf(tree, box).box.maximum, Vector3f{2, 3, 5});
    }
    SECTION("a cylinder: its rim does") {
        const u32 cylinder =
            CreateBy(tree, edit::CreateTool::Cylinder, root, {at(0, 0, 0), at(3, 4, 0), at(3, 4, 7)});
        CHECK(ShapeOf(tree, cylinder).sphere.radius == Catch::Approx(5.0f));
        CheckClose(ShapeOf(tree, cylinder).box.maximum, Vector3f{0, 0, 7});
    }
    SECTION("a StarCraft II box, centred on its node, stands twice the rise") {
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Sc2Particle, tree, root, {});
        edit::SeedSc2Shape(draft, wem::Sc2EmitterShape::Box);
        for (const edit::CreateRay& ray : {at(0, 0, 0), at(4, 6, 0)}) {
            REQUIRE(edit::AimDraft(draft, tree, ray, 0.0f));
            REQUIRE_FALSE(edit::AdvanceDraft(draft, ray));
        }
        REQUIRE(edit::AimDraft(draft, tree, at(4, 6, 3), 0.0f));
        CHECK(std::get<wem::Sc2ParticleEmitterPayload>(draft.node.payload).shapeOuter.initValue.z ==
              Catch::Approx(6.0f));
    }
    SECTION("a camera turned past the end-on view keeps the height it has") {
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Box, tree, root, {});
        for (const edit::CreateRay& ray : {at(0, 0, 0), at(4, 6, 0)}) {
            REQUIRE(edit::AimDraft(draft, tree, ray, 0.0f));
            REQUIRE_FALSE(edit::AdvanceDraft(draft, ray));
        }
        REQUIRE(edit::AimDraft(draft, tree, at(4, 6, 5), 0.0f));
        CHECK(draft.rise == Catch::Approx(5.0f));
        // Now from straight above: the height takes hold again where it was,
        // and reads up the screen from there.
        edit::CreateRay above = FromAbove(4, 6);
        REQUIRE(edit::AimDraft(draft, tree, above, 0.0f));
        CHECK(draft.rise == Catch::Approx(5.0f));
        above = FromAbove(4, 8);
        REQUIRE(edit::AimDraft(draft, tree, above, 0.0f));
        CHECK(draft.rise == Catch::Approx(7.0f));
    }
}

TEST_CASE("a box drawn on a level view grows toward the eye", "[edit][create][tool]") {
    wem::NodeTree tree = BuildTree();
    // From the front, looking along +Y: the base on the wall, up the screen
    // out of it toward the viewer, as on 3ds Max's Front grid.
    const u32 box = CreateBy(tree, edit::CreateTool::Box, wem::kInvalidNode,
                             {FromFront(0, 0), FromFront(4, 6), FromFront(4, 9)});
    CheckClose(tree.worldBind(box).translation, Vector3f{2, 0, 3});
    CheckClose(ShapeOf(tree, box).box.minimum, Vector3f{-2, -3, -3});
    CheckClose(ShapeOf(tree, box).box.maximum, Vector3f{2, 0, 3});
}

TEST_CASE("a step with no size yet waits for the pointer", "[edit][create][tool]") {
    wem::NodeTree tree = BuildTree();
    const u32 root = wem::kInvalidNode;
    SECTION("a box's base") {
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Box, tree, root, {});
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(2, 2), 0.0f));
        CHECK(edit::StepSized(draft)); // a placement always closes
        REQUIRE_FALSE(edit::AdvanceDraft(draft, FromAbove(2, 2)));
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(2, 2), 0.0f));
        CHECK_FALSE(edit::StepSized(draft));
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(6, 2), 0.0f));
        CHECK_FALSE(edit::StepSized(draft)); // a line is not a base
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(6, 5), 0.0f));
        CHECK(edit::StepSized(draft));
        REQUIRE_FALSE(edit::AdvanceDraft(draft, FromAbove(6, 5)));
        CHECK(edit::StepSized(draft)); // a flat box is a box
    }
    SECTION("a sphere's radius, and the way it was measured") {
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Sphere, tree, root, {});
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(0, 0), 0.0f));
        REQUIRE_FALSE(edit::AdvanceDraft(draft, FromAbove(0, 0)));
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(0, 0), 0.0f));
        CHECK_FALSE(edit::StepSized(draft));
        REQUIRE(edit::AimDraft(draft, tree, FromAbove(0, -3), 0.0f));
        CHECK(edit::StepSized(draft));
        CheckClose(draft.reach, Vector3f{0, -1, 0});
    }
    SECTION("a PRE2's plane and a ribbon's span") {
        edit::NodeDraft plane = edit::BeginDraft(edit::CreateTool::Particle2, tree, root, {});
        REQUIRE(edit::AimDraft(plane, tree, FromAbove(0, 0), 0.0f));
        REQUIRE_FALSE(edit::AdvanceDraft(plane, FromAbove(0, 0)));
        REQUIRE(edit::AimDraft(plane, tree, FromAbove(0, 0), 0.0f));
        CHECK_FALSE(edit::StepSized(plane));
        edit::NodeDraft ribbon = edit::BeginDraft(edit::CreateTool::Ribbon, tree, root, {});
        REQUIRE(edit::AimDraft(ribbon, tree, FromAbove(0, 0), 0.0f));
        REQUIRE_FALSE(edit::AdvanceDraft(ribbon, FromAbove(0, 0)));
        REQUIRE(edit::AimDraft(ribbon, tree, FromAbove(0, 0), 0.0f));
        CHECK_FALSE(edit::StepSized(ribbon));
        REQUIRE(edit::AimDraft(ribbon, tree, FromAbove(0, 2), 0.0f));
        CHECK(edit::StepSized(ribbon));
    }
}

TEST_CASE("a created node is one journal entry, and exports as it was drawn",
          "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Wc3Classic);
    document.defaultProfile = wem::ProfileId::Wc3Classic;
    edit::EditSession session(std::move(document), wem::ProfileId::Wc3Classic);
    wem::NodeTree& tree = *session.Nodes();
    const u32 before = tree.size();

    // What the tool does with a finished node: `AddNode`, one `Commit`.
    const auto create = [&](edit::CreateTool tool, u32 parent,
                            std::initializer_list<edit::CreateRay> clicks) {
        edit::NodeAddEdit add = edit::AddNode(tree, Drafted(tree, tool, parent, clicks));
        const u32 made = add.node;
        REQUIRE(session.Commit(std::move(add)));
        return made;
    };
    const u32 cylinder = create(edit::CreateTool::Cylinder, 1,
                                {FromAbove(10, 0), FromAbove(13, 4), FromAbove(0, 10)});
    create(edit::CreateTool::Ribbon, 1, {FromAbove(-5, 0), FromAbove(-5, 7)});
    const u32 camera = create(edit::CreateTool::Camera, 1, {FromAbove(20, 30)});
    CHECK(tree.nodes[camera].parent == wem::kInvalidNode);
    REQUIRE(tree.size() == before + 3);

    const auto values = [&](u32 node) {
        const auto& shape = ShapeOf(tree, node);
        return std::vector<f32>{shape.box.maximum.z, shape.sphere.radius, tree.nodes[node].pivot.x,
                                tree.nodes[node].pivot.z};
    };
    const std::vector<f32> cylinderBefore = values(cylinder);
    for (i32 i = 0; i < 3; ++i)
        REQUIRE(session.Undo());
    CHECK(tree.size() == before);
    for (i32 i = 0; i < 3; ++i)
        REQUIRE(session.Redo());
    REQUIRE(tree.size() == before + 3);
    CHECK(values(cylinder) == cylinderBefore);

    // And the file says what the view drew: a cylinder's two end centres
    // around its pivot and its radius, a ribbon's heights, a camera where it
    // was put.
    const wem::MdxConverter converter;
    const auto exported = converter.toMdx(session.Document(), wem::ProfileId::Wc3Classic, 800);
    REQUIRE(exported.ok());
    REQUIRE(exported->collisionShapes.size() == 1);
    const mdx::CollisionShape& clid = exported->collisionShapes[0];
    CHECK(clid.type == mdx::CollisionShape::ShapeType::Cylinder);
    REQUIRE(clid.vertices.size() == 2);
    CheckClose(clid.vertices[0], Vector3f{0, 0, 0});
    CheckClose(clid.vertices[1], Vector3f{0, 0, 6});
    CHECK(clid.radius == Catch::Approx(5.0f));
    REQUIRE(clid.node.objectId < exported->pivotPoints.size());
    CheckClose(exported->pivotPoints[clid.node.objectId], Vector3f{10, 0, 40});
    REQUIRE(exported->ribbonEmitters.size() == 1);
    CHECK(exported->ribbonEmitters[0].heightAbove == Catch::Approx(7.0f));
    CHECK(exported->ribbonEmitters[0].heightBelow == Catch::Approx(7.0f));
    REQUIRE(exported->cameras.size() == 1);
    CheckClose(exported->cameras[0].position, Vector3f{20, 30, 0});
}

TEST_CASE("a created projector exports as one the game draws", "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    edit::EditSession session(std::move(document), wem::ProfileId::Sc2);
    // As the Create tab and MCP's node_add commit it: with its material.
    edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Projector, *session.Nodes(), 1, {}, wem::ProfileId::Sc2);
    // A corner, the other corner, its height.
    for (const edit::CreateRay& ray : {FromAbove(0, 0), FromAbove(1, 1), FromAbove(1, 2)}) {
        REQUIRE(edit::AimDraft(draft, *session.Nodes(), ray, 0.0f));
        if (edit::AdvanceDraft(draft, ray))
            break;
    }
    REQUIRE(draft.step == edit::StepsOf(draft).size());
    const u32 made = edit::CommitCreated(session, std::move(draft), "Add Projector");
    REQUIRE(made != wem::kInvalidNode);
    const auto& payload = std::get<wem::ProjectorPayload>(session.Nodes()->nodes[made].payload);
    // A slot of its own, not the model's first material by default.
    CHECK(payload.materialSlot != wem::kInvalidIndex);
    // `PROJ` v5, as shipped: the writer states the version the record holds.
    CHECK(payload.record.sourceVersion == 5);

    const wem::Result<m3::Model> written = wem::M3Converter{}.toM3(session.Document(), wem::ProfileId::Sc2);
    REQUIRE(written.ok());
    REQUIRE(written.value->projections.size() == 1);
    const m3::Projector& p = written.value->projections[0];
    CHECK(p.getVersion() == 5);
    CHECK(p.materialReferenceIndex == payload.materialSlot);
    // On, and fading in to whole, as most shipped projectors do.
    CHECK(p.alphaInit == 0.0f);
    CHECK(p.alphaMid == 1.0f);
    CHECK(p.alphaEnd == 0.0f);
    CHECK(p.active.initValue == 1);
    // Front below back, as on all 10,908 shipped ones; otherwise it mirrors.
    CHECK(p.boxOffsetYFront.initValue < p.boxOffsetYBack.initValue);
    CHECK(p.boxOffsetXLeft.initValue < p.boxOffsetXRight.initValue);
    CHECK(p.boxOffsetZBottom.initValue < p.boxOffsetZTop.initValue);
    // The game builds no box from an edge at its null (`sub_1025DDE60`).
    for (const m3::AnimRef<f32>* edge : {&p.boxOffsetXLeft, &p.boxOffsetXRight, &p.boxOffsetYFront,
                                         &p.boxOffsetYBack, &p.boxOffsetZBottom, &p.boxOffsetZTop})
        CHECK(edge->nullValue != edge->initValue);
    // Not a terrain bake: it has no STBM.
    CHECK((static_cast<u32>(p.flags) & 0x4u) == 0);
}

TEST_CASE("a projector's switch and box are rows in Animations, and a key there reaches its PROJ",
          "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Clip stand;
    stand.name = "Stand";
    stand.model = 0;
    stand.duration = 1.0f;
    stand.containers.emplace_back();
    document.clips.push_back(stand);
    edit::EditSession session(std::move(document), wem::ProfileId::Sc2);
    edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Projector, *session.Nodes(), 1, {}, wem::ProfileId::Sc2);
    // A corner, the other corner, its height.
    for (const edit::CreateRay& ray : {FromAbove(0, 0), FromAbove(1, 1), FromAbove(1, 2)}) {
        REQUIRE(edit::AimDraft(draft, *session.Nodes(), ray, 0.0f));
        if (edit::AdvanceDraft(draft, ray))
            break;
    }
    REQUIRE(draft.step == edit::StepsOf(draft).size());
    const u32 made = edit::CommitCreated(session, std::move(draft), "Add Projector");
    REQUIRE(made != wem::kInvalidNode);

    wem::Document keyed = session.Document();
    const std::vector<edit::TrackRow> rows = edit::NodeTracks(keyed, 0, made);
    const auto rowOf = [&](wem::ProjectorProperty property) -> const edit::TrackRow* {
        const u32 sub = wem::EmitterPropertySub(static_cast<u32>(property));
        for (const edit::TrackRow& row : rows)
            if (row.target.channel == wem::Channel::EmitterProperty && row.target.sub == sub)
                return &row;
        return nullptr;
    };
    for (const wem::ProjectorProperty property :
         {wem::ProjectorProperty::Active, wem::ProjectorProperty::ZBottom, wem::ProjectorProperty::ZTop,
          wem::ProjectorProperty::XLeft, wem::ProjectorProperty::XRight, wem::ProjectorProperty::YFront,
          wem::ProjectorProperty::YBack})
        CHECK(rowOf(property) != nullptr);
    const edit::TrackRow* active = rowOf(wem::ProjectorProperty::Active);
    REQUIRE(active != nullptr);
    // Named as its form field, so the field's keyed chip finds it.
    CHECK(std::string(active->nameKey) == "edit.panel.projector_active");

    // Off at half a second, keyed as the Curve Editor keys it.
    const f32 on = 1.0f, off = 0.0f;
    std::vector<u8> value(sizeof(f32)), before(sizeof(f32));
    std::memcpy(value.data(), &off, sizeof(f32));
    std::memcpy(before.data(), &on, sizeof(f32));
    edit::WriteTrackKey(keyed, 0, 0, active->target, active->type, 500, value, before);

    const wem::Result<m3::Model> written = wem::M3Converter{}.toM3(keyed, wem::ProfileId::Sc2);
    REQUIRE(written.ok());
    REQUIRE(written.value->projections.size() == 1);
    const m3::AnimRef<u32>& ref = written.value->projections[0].active;
    CHECK(ref.animId != 0u);
    CHECK((ref.flags & 0x2u) != 0u);
    // On, then off: a flag track, in SDFG as shipped switches are.
    const m3::AnimBlock<m3::Flag>* block = nullptr;
    for (const m3::SubTrackContainer& stc : written.value->subTrackCollections)
        for (std::size_t i = 0; i < stc.animIds.size(); ++i)
            if (stc.animIds[i] == ref.animId && (stc.animRefs[i] >> 16) == 11u)
                block = &stc.sdfg[stc.animRefs[i] & 0xFFFFu];
    REQUIRE(block != nullptr);
    REQUIRE(block->keys.size() >= 2u);
    CHECK(block->keys.front().value == 1u);
    CHECK(block->keys.back().value == 0u);
}

TEST_CASE("a created PopcornFX emitter exports as a CORN", "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    edit::EditSession session(std::move(document), wem::ProfileId::Wc3Reforged);
    wem::NodeTree& tree = *session.Nodes();

    // One click, and the effect the Edit tab would name.
    wem::Node node = Drafted(tree, edit::CreateTool::Corn, 1, {FromAbove(4, -3)});
    CHECK(node.name == "PopcornFX01");
    std::get<wem::Wc3CornEmitterPayload>(node.payload).effect.path = "fx\\corn.pkb";
    edit::NodeAddEdit add = edit::AddNode(tree, std::move(node));
    const u32 made = add.node;
    REQUIRE(session.Commit(std::move(add)));
    CHECK(tree.nodes[made].kind == wem::NodeKind::Wc3CornEmitter);

    const wem::MdxConverter converter;
    const auto exported = converter.toMdx(session.Document(), wem::ProfileId::Wc3Reforged, 1800);
    REQUIRE(exported.ok());
    CHECK(exported->particleEmitters2.empty()); // a CORN, not an empty PRE2
    REQUIRE(exported->cornEmitters.size() == 1);
    const mdx::CornEmitter& out = exported->cornEmitters[0];
    CHECK(out.node.name == "PopcornFX01");
    CHECK(out.path == "fx\\corn.pkb");
    CHECK(out.lifeSpan == 1.0f);
    CHECK(out.emissionRate == 1.0f);
    CHECK(out.speed == 1.0f);
    CHECK(out.alpha == 1.0f);
    REQUIRE(out.node.objectId < exported->pivotPoints.size());
    CheckClose(exported->pivotPoints[out.node.objectId], Vector3f{4, -3, 40});
}

TEST_CASE("a created FaceFX actor exports as the model's FAFX entry", "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    edit::EditSession session(std::move(document), wem::ProfileId::Wc3Reforged);
    wem::NodeTree& tree = *session.Nodes();
    const wem::MdxConverter converter;
    const auto without = converter.toMdx(session.Document(), wem::ProfileId::Wc3Reforged, 1800);
    REQUIRE(without.ok());
    CHECK(without->faceEffects.empty());

    wem::Node node = Drafted(tree, edit::CreateTool::FaceFx, 1, {FromAbove(4, -3)});
    CHECK(node.name == "Node");
    CHECK(node.parent == wem::kInvalidNode);
    std::get<wem::Wc3FaceFxPayload>(node.payload).actor.path = "Units/Human/Footman/Footman.facefx";
    edit::NodeAddEdit add = edit::AddNode(tree, std::move(node));
    REQUIRE(session.Commit(std::move(add)));
    CHECK(wem::FaceFxActorPath(session.Document().models[session.ModelIndex()]) ==
          "Units/Human/Footman/Footman.facefx");

    // An entry of its own chunk, and no node chunk: nothing else in the file
    // grows by it, and no object id is spent on it.
    const auto exported = converter.toMdx(session.Document(), wem::ProfileId::Wc3Reforged, 1800);
    REQUIRE(exported.ok());
    REQUIRE(exported->faceEffects.size() == 1);
    CHECK(exported->faceEffects[0].name == "Node");
    CHECK(exported->faceEffects[0].path == "Units/Human/Footman/Footman.facefx");
    CHECK(exported->helpers.size() == without->helpers.size());
    CHECK(exported->bones.size() == without->bones.size());
    CHECK(exported->pivotPoints.size() == without->pivotPoints.size());
    // The game reads a bound node's `BPOS` frame when the face plays, and a
    // file with no chunk is a null read there: a made model gets the identity
    // at each pivot (EDIT_MODE_BIND_ORIENTATION_DESIGN.md §8.2).
    CHECK(without->bindPoses.empty());
    REQUIRE(exported->bindPoses.size() == exported->pivotPoints.size() + exported->cameras.size());
    for (usize i = 0; i < exported->pivotPoints.size(); ++i) {
        const Vector3f& at = exported->pivotPoints[i];
        const std::array<f32, 12> identity{1, 0, 0, 0, 1, 0, 0, 0, 1, at.x, at.y, at.z};
        CHECK(exported->bindPoses[i] == identity);
    }

    // Classic's reader has no FAFX.
    const auto classic = converter.toMdx(session.Document(), wem::ProfileId::Wc3Reforged, 800);
    REQUIRE(classic.ok());
    CHECK(classic->faceEffects.empty());

    REQUIRE(session.Undo());
    const auto undone = converter.toMdx(session.Document(), wem::ProfileId::Wc3Reforged, 1800);
    REQUIRE(undone.ok());
    CHECK(undone->faceEffects.empty());
}

TEST_CASE("a camera's target is part of its rest state", "[edit][props][camera]") {
    // What lets a drag of the target, alone or with its camera, be the one
    // journal entry a move is (`NodeRestState::cameraTarget`).
    wem::NodeTree tree = BuildTree();
    wem::Node made = MakeNode("camera", wem::kInvalidNode, wem::NodeKind::Camera);
    made.local.translation = Vector3f{0, -50, 10};
    std::get<wem::CameraPayload>(made.payload).target = Vector3f{0, 0, 10};
    const u32 camera = edit::AddNode(tree, std::move(made)).node;
    REQUIRE(camera < tree.size());
    const auto target = [&] { return std::get<wem::CameraPayload>(tree.nodes[camera].payload).target; };

    // A move leaves the target where it is: a model-space point.
    std::vector<edit::NodeRestState> before = edit::CaptureNodeRests(tree, {camera});
    edit::SetNodeLocal(tree, camera, Trs({20, -50, 10}));
    CheckClose(target(), Vector3f{0, 0, 10});
    const edit::NodeRestEdit moved = edit::MakeRestEdit(before, tree);
    REQUIRE_FALSE(moved.empty());

    // The target alone, dragged: a rest edit all the same, undone and redone.
    before = edit::CaptureNodeRests(tree, {camera});
    std::get<wem::CameraPayload>(tree.nodes[camera].payload).target = Vector3f{5, 6, 7};
    const edit::NodeRestEdit aimed = edit::MakeRestEdit(std::move(before), tree);
    REQUIRE_FALSE(aimed.empty());
    edit::Undo(tree, aimed);
    CheckClose(target(), Vector3f{0, 0, 10});
    CheckClose(tree.nodes[camera].local.translation, Vector3f{20, -50, 10});
    edit::Redo(tree, aimed);
    CheckClose(target(), Vector3f{5, 6, 7});

    // And put back where it was, it is no edit.
    before = edit::CaptureNodeRests(tree, {camera});
    std::get<wem::CameraPayload>(tree.nodes[camera].payload).target = Vector3f{1, 1, 1};
    std::get<wem::CameraPayload>(tree.nodes[camera].payload).target = Vector3f{5, 6, 7};
    CHECK(edit::MakeRestEdit(std::move(before), tree).empty());
}

TEST_CASE("a camera from the view stands at the eye and looks where the view looks",
          "[edit][create][camera]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Wc3Classic);
    document.defaultProfile = wem::ProfileId::Wc3Classic;
    edit::EditSession session(std::move(document), wem::ProfileId::Wc3Classic);
    wem::NodeTree& tree = *session.Nodes();

    // A document drawn at twice its size and moved along X, so a camera that
    // copied the render-space view would stand in the wrong place and clip at
    // the wrong depth.
    const Matrix44f docToRender =
        Matrix44f::scaling(Vector3f{2, 2, 2}) * Matrix44f::translation(Vector3f{40, 0, 0});
    edit::ViewCamera view;
    view.eye = Vector3f{240, -100, 140};
    view.target = Vector3f{40, 0, 60};
    view.fov = 0.8f;
    view.nearClip = 2.0f;
    view.farClip = 8000.0f;
    const wem::Node node = edit::CameraFromView(tree, view, Matrix44f::inverse(docToRender));

    CHECK(node.kind == wem::NodeKind::Camera);
    CHECK(node.parent == wem::kInvalidNode);
    CHECK(node.name == "Camera01");
    CheckClose(node.local.translation, Vector3f{100, -50, 70});
    const auto& camera = std::get<wem::CameraPayload>(node.payload);
    CheckClose(camera.target, Vector3f{0, 0, 30});
    CHECK(camera.fov == 0.8f); // an angle, the same in both spaces
    CHECK(camera.nearClip == Catch::Approx(1.0f));
    CHECK(camera.farClip == Catch::Approx(4000.0f));

    // One journal entry, and the file looks where the view did.
    edit::NodeAddEdit add = edit::AddNode(tree, node);
    REQUIRE(session.Commit(std::move(add)));
    const wem::MdxConverter converter;
    const auto exported = converter.toMdx(session.Document(), wem::ProfileId::Wc3Classic, 800);
    REQUIRE(exported.ok());
    REQUIRE(exported->cameras.size() == 1);
    const mdx::Camera& out = exported->cameras[0];
    CHECK(out.name == "Camera01");
    CheckClose(out.position, Vector3f{100, -50, 70});
    CheckClose(out.targetPosition, Vector3f{0, 0, 30});
    CHECK(out.fieldOfView == 0.8f);
    CHECK(out.farClippingPlane == Catch::Approx(4000.0f));
}

TEST_CASE("X2: a StarCraft II system is drawn by its shape's steps", "[edit][create][tool][x2]") {
    using S = wem::Sc2EmitterShape;
    using St = edit::CreateStep;
    const auto steps = [](S shape) {
        const std::span<const St> s = edit::StepsOf(edit::CreateTool::Sc2Particle, shape);
        return std::vector<St>(s.begin(), s.end());
    };
    CHECK(steps(S::Point) == std::vector<St>{St::Place});
    CHECK(steps(S::Sphere) == std::vector<St>{St::Place, St::Radius});
    CHECK(steps(S::Disc) == std::vector<St>{St::Place, St::Radius});
    CHECK(steps(S::Cylinder) == std::vector<St>{St::Place, St::Radius, St::Height});
    CHECK(steps(S::Box) == std::vector<St>{St::Place, St::Base, St::Height});
    CHECK(steps(S::Plane) == std::vector<St>{St::Place, St::Plane});

    // Drawn, each lands in the shape's own record, centred on the node.
    wem::NodeTree tree = BuildTree();
    const auto draw = [&](S shape, std::initializer_list<edit::CreateRay> clicks) {
        edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Sc2Particle, tree, wem::kInvalidNode, {});
        edit::SeedSc2Shape(draft, shape);
        for (const edit::CreateRay& ray : clicks) {
            REQUIRE(edit::AimDraft(draft, tree, ray, 0.0f));
            if (edit::AdvanceDraft(draft, ray))
                return draft;
        }
        FAIL("the clicks ran out before the system was finished");
        return draft;
    };
    const auto par = [](const edit::NodeDraft& d) { return std::get<wem::Sc2ParticleEmitterPayload>(d.node.payload); };
    const edit::NodeDraft box = draw(S::Box, {FromAbove(10, 10), FromAbove(16, 2), FromAbove(0, 12)});
    CheckClose(box.node.local.translation, Vector3f{13, 6, 0});
    CheckClose(par(box).shapeOuter.initValue, Vector3f{6, 8, 20});
    const edit::NodeDraft sphere = draw(S::Sphere, {FromAbove(10, 10), FromAbove(13, 14)});
    CHECK(par(sphere).outerRadius.initValue == Catch::Approx(5.0f));
    const edit::NodeDraft cylinder = draw(S::Cylinder, {FromAbove(0, 0), FromAbove(3, 4), FromAbove(0, 12)});
    CHECK(par(cylinder).outerRadius.initValue == Catch::Approx(5.0f));
    CHECK(par(cylinder).shapeOuter.initValue.z == Catch::Approx(16.0f));
    const edit::NodeDraft plane = draw(S::Plane, {FromAbove(0, 0), FromAbove(4, 6)});
    CHECK(par(plane).shapeOuter.initValue.x == Catch::Approx(4.0f));
    CHECK(par(plane).shapeOuter.initValue.y == Catch::Approx(6.0f));
    const edit::NodeDraft point = draw(S::Point, {FromAbove(3, 3)});
    CheckClose(point.node.local.translation, Vector3f{3, 3, 0});
}

namespace {

/// @p draft clicked at each ray in turn, each click closing a step with a size.
edit::NodeDraft Clicked(const wem::NodeTree& tree, edit::NodeDraft draft,
                        std::initializer_list<edit::CreateRay> clicks) {
    for (const edit::CreateRay& ray : clicks) {
        REQUIRE(edit::AimDraft(draft, tree, ray, 0.0f));
        REQUIRE(edit::StepSized(draft));
        if (edit::AdvanceDraft(draft, ray))
            return draft;
    }
    FAIL("the clicks ran out before the node was finished");
    return draft;
}

std::vector<edit::CreateStep> StepList(const edit::NodeDraft& draft) {
    const std::span<const edit::CreateStep> s = edit::StepsOf(draft);
    return std::vector<edit::CreateStep>(s.begin(), s.end());
}

edit::NodeDraft HitTestDraft(const wem::NodeTree& tree, wem::native::M3HitTestShapeType shape) {
    edit::NodeDraft draft =
        edit::BeginDraft(edit::CreateTool::HitTest, tree, wem::kInvalidNode, {}, wem::ProfileId::Sc2);
    edit::SeedHitTestShape(draft, shape);
    return draft;
}

const wem::native::M3HitTest& HitRecord(const edit::NodeDraft& draft) {
    return *std::get<wem::CollisionPayload>(draft.node.payload).shape.sc2;
}

} // namespace

TEST_CASE("StarCraft II's nodes are drawn by steps, centred on the node", "[edit][create][tool]") {
    using St = edit::CreateStep;
    using H = wem::native::M3HitTestShapeType;
    const wem::NodeTree tree = BuildTree();
    const auto begin = [&](edit::CreateTool tool) {
        return edit::BeginDraft(tool, tree, wem::kInvalidNode, {}, wem::ProfileId::Sc2);
    };

    SECTION("a hit test, by the shape picked for it") {
        CHECK(StepList(HitTestDraft(tree, H::Sphere)) == std::vector<St>{St::Place, St::Radius});
        CHECK(StepList(HitTestDraft(tree, H::Box)) == std::vector<St>{St::Place, St::Base, St::Height});
        CHECK(StepList(HitTestDraft(tree, H::Capsule)) == std::vector<St>{St::Place, St::Radius, St::Height});
        CHECK(StepList(HitTestDraft(tree, H::Cylinder)) == std::vector<St>{St::Place, St::Radius, St::Height});

        const edit::NodeDraft sphere = Clicked(tree, HitTestDraft(tree, H::Sphere), {FromAbove(10, 10), FromAbove(13, 14)});
        CheckClose(sphere.node.local.translation, Vector3f{10, 10, 0});
        CHECK(HitRecord(sphere).sizeX == Catch::Approx(5.0f));
        // A box's half sizes, WEM's ground axes the record's two swapped, and
        // the shape around it as the import fills one.
        const edit::NodeDraft box =
            Clicked(tree, HitTestDraft(tree, H::Box), {FromAbove(10, 10), FromAbove(16, 2), FromAbove(0, 12)});
        CheckClose(box.node.local.translation, Vector3f{13, 6, 0});
        CHECK(HitRecord(box).shapeType == H::Box);
        CHECK(HitRecord(box).sizeY == Catch::Approx(3.0f));
        CHECK(HitRecord(box).sizeX == Catch::Approx(4.0f));
        CHECK(HitRecord(box).sizeZ == Catch::Approx(10.0f));
        const wem::CollisionShapeDesc& around = std::get<wem::CollisionPayload>(box.node.payload).shape;
        CHECK(around.kind == wem::CollisionShapeKind::Box);
        CheckClose(around.box.maximum, Vector3f{3, 4, 10});
        // A tube's length up Z, end centre to end centre.
        const edit::NodeDraft capsule =
            Clicked(tree, HitTestDraft(tree, H::Capsule), {FromAbove(0, 0), FromAbove(3, 4), FromAbove(0, 12)});
        CHECK(HitRecord(capsule).sizeX == Catch::Approx(5.0f));
        CHECK(HitRecord(capsule).sizeY == Catch::Approx(16.0f));
    }
    SECTION("a projector, its box: the record's X along WEM's Y, its Y along WEM's X") {
        CHECK(StepList(begin(edit::CreateTool::Projector)) == std::vector<St>{St::Place, St::Base, St::Height});
        const edit::NodeDraft drawn =
            Clicked(tree, begin(edit::CreateTool::Projector), {FromAbove(0, 0), FromAbove(4, 6), FromAbove(0, 11)});
        CheckClose(drawn.node.local.translation, Vector3f{2, 3, 0});
        const wem::native::M3Projector& r = std::get<wem::ProjectorPayload>(drawn.node.payload).record;
        CHECK(r.boxOffsetXLeft.initValue == Catch::Approx(-3.0f));
        CHECK(r.boxOffsetXRight.initValue == Catch::Approx(3.0f));
        CHECK(r.boxOffsetYFront.initValue == Catch::Approx(-2.0f));
        CHECK(r.boxOffsetYBack.initValue == Catch::Approx(2.0f));
        CHECK(r.boxOffsetZBottom.initValue == Catch::Approx(-5.0f));
        CHECK(r.boxOffsetZTop.initValue == Catch::Approx(5.0f));
    }
    SECTION("a ribbon, its width: drawn a quarter of its size either side") {
        CHECK(StepList(begin(edit::CreateTool::Sc2Ribbon)) == std::vector<St>{St::Place, St::Span});
        const edit::NodeDraft drawn = Clicked(tree, begin(edit::CreateTool::Sc2Ribbon), {FromAbove(0, 0), FromAbove(0, 3)});
        CheckClose(std::get<wem::Sc2RibbonEmitterPayload>(drawn.node.payload).sizeAnimation.initValue,
                   Vector3f{12, 12, 12});
    }
    SECTION("a force field, its reach") {
        CHECK(StepList(begin(edit::CreateTool::ForceField)) == std::vector<St>{St::Place, St::Radius});
        const edit::NodeDraft drawn = Clicked(tree, begin(edit::CreateTool::ForceField), {FromAbove(0, 0), FromAbove(3, 4)});
        CHECK(std::get<wem::ForceFieldPayload>(drawn.node.payload).width == Catch::Approx(5.0f));
    }
    SECTION("a box on a level view stands on the plane facing it") {
        edit::NodeDraft draft = begin(edit::CreateTool::Sc2Particle);
        edit::SeedSc2Shape(draft, wem::Sc2EmitterShape::Box);
        const edit::NodeDraft drawn = Clicked(tree, draft, {FromFront(0, 0), FromFront(4, 6), FromFront(4, 9)});
        CheckClose(drawn.node.local.translation, Vector3f{2, 0, 3});
        CheckClose(std::get<wem::Sc2ParticleEmitterPayload>(drawn.node.payload).shapeOuter.initValue,
                   Vector3f{4, 6, 6});
    }
    SECTION("a projector or a hit test of no height, or a ribbon of no width, waits") {
        for (edit::NodeDraft draft : {begin(edit::CreateTool::Projector), HitTestDraft(tree, H::Box)}) {
            for (const edit::CreateRay& ray : {FromAbove(0, 0), FromAbove(4, 6)}) {
                REQUIRE(edit::AimDraft(draft, tree, ray, 0.0f));
                REQUIRE_FALSE(edit::AdvanceDraft(draft, ray));
            }
            REQUIRE(edit::AimDraft(draft, tree, FromAbove(4, 6), 0.0f));
            CHECK_FALSE(edit::StepSized(draft));
        }
        edit::NodeDraft ribbon = begin(edit::CreateTool::Sc2Ribbon);
        REQUIRE(edit::AimDraft(ribbon, tree, FromAbove(0, 0), 0.0f));
        REQUIRE_FALSE(edit::AdvanceDraft(ribbon, FromAbove(0, 0)));
        REQUIRE(edit::AimDraft(ribbon, tree, FromAbove(0, 0), 0.0f));
        CHECK_FALSE(edit::StepSized(ribbon));
    }
}

TEST_CASE("a hit test drawn by steps exports where it was drawn, at its size", "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    edit::EditSession session(std::move(document), wem::ProfileId::Sc2);
    const edit::NodeDraft drawn = Clicked(*session.Nodes(), HitTestDraft(*session.Nodes(), wem::native::M3HitTestShapeType::Box),
                                          {FromAbove(10, 10), FromAbove(16, 2), FromAbove(0, 12)});
    REQUIRE(edit::CommitCreated(session, drawn, "Add Hit Test") != wem::kInvalidNode);

    const wem::Result<m3::Model> written = wem::M3Converter{}.toM3(session.Document(), wem::ProfileId::Sc2);
    REQUIRE(written.ok());
    REQUIRE(written.value->fuzzyHitTestObjects.size() == 1);
    const m3::HitTestShape& shape = written.value->fuzzyHitTestObjects[0];
    CHECK(shape.shapeType == m3::HitTestShapeType::Box);
    CHECK(shape.sizeX == Catch::Approx(4.0f));
    CHECK(shape.sizeY == Catch::Approx(3.0f));
    CHECK(shape.sizeZ == Catch::Approx(10.0f));
    // Read back, it stands where it was drawn.
    const wem::Result<wem::Document> back = wem::M3Converter{}.fromM3(*written.value, wem::ProfileId::Sc2);
    REQUIRE(back.ok());
    const wem::NodeTree& tree = back.value->models[0].nodes;
    bool found = false;
    for (u32 i = 0; i < tree.size(); ++i) {
        const auto* collision = std::get_if<wem::CollisionPayload>(&tree.nodes[i].payload);
        if (!collision || collision->shape.hitTest != wem::Sc2HitTest::Fuzzy)
            continue;
        found = true;
        CheckClose(tree.worldBind(i).translation, Vector3f{13, 6, 0});
    }
    CHECK(found);
}

TEST_CASE("a spline ribbon is made as the Art Tools make one: an arch up to its end point", "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    edit::EditSession session(std::move(document), wem::ProfileId::Sc2);
    edit::NodeDraft draft = edit::BeginDraft(edit::CreateTool::Sc2SplineRibbon, *session.Nodes(), wem::kInvalidNode,
                                             "Bolt", wem::ProfileId::Sc2);

    // Both ends leave straight up at the Art Tools' speed 100, the factors at
    // 1 and the norms one over the speed, as every shipped SRIB holds them.
    const auto& seeded = std::get<wem::Sc2RibbonEmitterPayload>(draft.node.payload);
    REQUIRE(seeded.splinePoints.size() == 1);
    const wem::Sc2RibbonSplinePoint& point = seeded.splinePoints[0];
    CheckClose(point.emissionVector, Vector3f{0, 0, 1});
    CheckClose(point.endTangent, Vector3f{0, 0, 1});
    CHECK(point.velocityBaseFactor.initValue == 1.0f);
    CHECK(point.velocityEndFactor.initValue == 1.0f);
    CHECK(point.emissionVectorNormFactor == Catch::Approx(0.01f));
    CHECK(point.velocityNormFactor == Catch::Approx(0.01f));
    CHECK(seeded.cullMethod == wem::Sc2RibbonCull::Length); // Infinite

    // Placed, and the end under the pointer: Create draws the arch it will be.
    REQUIRE(edit::AimDraft(draft, *session.Nodes(), FromAbove(0, 0), 0.0f));
    REQUIRE_FALSE(edit::AdvanceDraft(draft, FromAbove(0, 0)));
    REQUIRE(edit::AimDraft(draft, *session.Nodes(), FromAbove(4, 0), 0.0f));
    CheckClose(draft.end, Vector3f{4, 0, 0});
    const std::vector<std::vector<Vector3f>> lines = edit::SplineDraftLines(draft);
    const auto curve = std::find_if(lines.begin(), lines.end(), [](const auto& l) { return l.size() == 33; });
    REQUIRE(curve != lines.end());
    CheckClose(curve->front(), Vector3f{0, 0, 0});
    CheckClose(curve->back(), Vector3f{4, 0, 0});
    // B(1/2) = (C0 + 3 C1 + 3 C2 + C3) / 8: three quarters of the speed up.
    CheckClose((*curve)[16], Vector3f{2, 0, 0.75f});
    REQUIRE(edit::AdvanceDraft(draft, FromAbove(4, 0)));

    const u32 made = edit::CommitCreated(session, draft, "Add Spline Ribbon");
    REQUIRE(made != wem::kInvalidNode);
    const wem::NodeTree& tree = *session.Nodes();
    const u32 end = std::get<wem::Sc2RibbonEmitterPayload>(tree.nodes[made].payload).splinePoints[0].node;
    REQUIRE(end < tree.size());
    CHECK(tree.nodes[end].name == "Bolt.EndPoint");
    CheckClose(tree.worldBind(end).translation, Vector3f{4, 0, 0});

    // Written as the Art Tools write it, and the norms follow a tangent edited.
    auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[made].payload);
    ribbon.splinePoints[0].endTangent = {0, 0, 2};
    const wem::Result<m3::Model> written = wem::M3Converter{}.toM3(session.Document(), wem::ProfileId::Sc2);
    REQUIRE(written.ok());
    REQUIRE(written.value->ribbonEmitters.size() == 1);
    REQUIRE(written.value->ribbonEmitters[0].splineRibbons.size() == 1);
    const m3::SplineRibbon& srib = written.value->ribbonEmitters[0].splineRibbons[0];
    CheckClose(srib.emissionVector, Vector3f{0, 0, 1});
    CheckClose(srib.endTangent, Vector3f{0, 0, 2});
    CheckClose(srib.endOffset, Vector3f{0, 0, 0});
    CHECK(srib.emissionVectorNormFactor == Catch::Approx(0.01f));
    CHECK(srib.velocityNormFactor == Catch::Approx(0.005f));
    CHECK(srib.velocityBaseFactor.initValue == 1.0f);

    // Read back, it bends to the same end point.
    const wem::Result<wem::Document> back = wem::M3Converter{}.fromM3(*written.value, wem::ProfileId::Sc2);
    REQUIRE(back.ok());
    const wem::NodeTree& read = back.value->models[0].nodes;
    bool found = false;
    for (u32 i = 0; i < read.size(); ++i) {
        const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&read.nodes[i].payload);
        if (!r || r->splinePoints.empty())
            continue;
        found = true;
        REQUIRE(r->splinePoints[0].node < read.size());
        CheckClose(read.worldBind(r->splinePoints[0].node).translation, Vector3f{4, 0, 0});
    }
    CHECK(found);
}

TEST_CASE("a force field is made, shaped and exported as the Art Tools' SC2Force", "[edit][create][tool]") {
    wem::Document document = DocumentWith(BuildTree());
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    edit::EditSession session(std::move(document), wem::ProfileId::Sc2);
    const edit::NodeDraft draft =
        edit::BeginDraft(edit::CreateTool::ForceField, *session.Nodes(), wem::kInvalidNode, {}, wem::ProfileId::Sc2);
    const u32 made = edit::CommitCreated(session, draft, "Add Force Field");
    REQUIRE(made != wem::kInvalidNode);
    const auto exported = [&] {
        const wem::Result<m3::Model> written = wem::M3Converter{}.toM3(session.Document(), wem::ProfileId::Sc2);
        REQUIRE(written.ok());
        REQUIRE(written.value->forces.size() == 1);
        return written.value->forces[0];
    };

    // Max's helper as made -- Radial, a sphere of 10, 10 high and 10 long,
    // pushing 1000 on Local 1, particles and bodies -- through the exporter:
    // x0.01, a height and a length halved (`ExportForceField`).
    m3::Force record = exported();
    CHECK(record.forceType == m3::ForceType::Radial);
    CHECK(record.forceShape == m3::ForceShape::Sphere);
    CHECK(record.strength.initValue == Catch::Approx(10.0f));
    CHECK(record.width.initValue == Catch::Approx(0.1f));
    CHECK(record.height.initValue == Catch::Approx(0.05f));
    CHECK(record.length.initValue == Catch::Approx(0.05f));
    CHECK(static_cast<u32>(record.flags) == 0x18u);
    CHECK(record.localChannels == 0x1u);

    // A World profile sets the World channels and keeps the Local ones.
    CHECK(edit::WithWorldProfile(0x00170001u, 0) == 0x00C10001u);
    CHECK(edit::WorldProfileOf(0x00C10001u) == 0);
    CHECK(edit::WorldProfileOf(0x00010001u) == -1);

    // Unbounded, it is written with the Art Tools' sizes: 100000 Max units,
    // a cone's angle past 180 degrees.
    auto& live = std::get<wem::ForceFieldPayload>(session.Nodes()->nodes[made].payload);
    live.unbounded = true;
    record = exported();
    CHECK(static_cast<u32>(record.flags) == 0x1Cu);
    CHECK(record.width.initValue == Catch::Approx(1000.0f));
    CHECK(record.height.initValue == Catch::Approx(500.0f));
    CHECK(record.length.initValue == Catch::Approx(100000.0f));
    live.volume = wem::ForceVolume::Cone;
    CHECK(exported().height.initValue == Catch::Approx(-1.0f));
    // Its own sizes stay on the node.
    CHECK(live.width == Catch::Approx(0.1f));
}

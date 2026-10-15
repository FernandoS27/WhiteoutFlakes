// ============================================================================
// G1 — the edit kernel: "set a node's rest transform", and what it must leave
// alone (EDIT_MODE_DESIGN.md §15, G1).
//
// The important one. Four invariants, checked for BOTH rig conventions —
// including the one no profile in this build can open:
//
//   (a) `worldBind` of every node OUTSIDE the moved subtree is unchanged;
//   (b) `worldBind` of the edited node is what was asked for;
//   (c) `inverseBindMatrix(d) * worldBind(d)` — the skinning matrix — is
//       unchanged for every `d` in the subtree, which is the invariant §9.2's
//       delta exists to hold;
//   (d) on a `PivotRelative` tree every subtree pivot equals its composed rest
//       translation, so `toMdx` writes what the overlay drew — and a collision
//       sphere's centre, which MDX keeps in model space, rides along with it.
//
// (d) is the live one in this build. The rest stand in for profiles that cannot
// be opened yet and are the reason the delta is implemented rather than left as
// a call to `conformPoses()`, which would replace a shipped `.m3` `IREF`'s shear
// with a shear-free approximation of it — and produce a model that renders.
//
// Device-free: a tree built in memory, no renderer, no GPU, no corpus.
// ============================================================================

#include "edit/node_edits.h"
#include "edit/skin_motion.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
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

void CheckClose(const Matrix44f& a, const Matrix44f& b, f32 eps = kEps) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK(a.data[r][c] == Catch::Approx(b.data[r][c]).margin(eps));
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

// root -> hip -> {thigh -> shin, tail}, plus a sibling arm that must not move.
//
// The shape matters: an interior node with a subtree under it and a branch
// beside it is the smallest tree in which (a) and (c) can both be wrong.
wem::NodeTree BuildTree(wem::RigConvention rig) {
    wem::NodeTree tree;
    tree.rig = rig;
    tree.add(MakeNode("root", wem::kInvalidNode));                 // 0
    tree.add(MakeNode("hip", 0));                                  // 1
    tree.add(MakeNode("thigh", 1));                                // 2
    tree.add(MakeNode("shin", 2));                                 // 3
    tree.add(MakeNode("tail", 1, wem::NodeKind::Helper));          // 4
    tree.add(MakeNode("arm", 0));                                  // 5

    tree.nodes[0].local = Trs({0, 0, 0});
    tree.nodes[1].local = Trs({0, 0, 40}, AxisAngle({0, 0, 1}, 12.0f));
    tree.nodes[2].local = Trs({5, 0, -10}, AxisAngle({1, 0, 0}, -20.0f));
    tree.nodes[3].local = Trs({0, 0, -25});
    tree.nodes[4].local = Trs({-8, 2, 3}, AxisAngle({0, 1, 0}, 35.0f));
    tree.nodes[5].local = Trs({0, 14, 55}, AxisAngle({0, 1, 0}, -8.0f), {1.2f, 1.2f, 1.2f});

    if (rig == wem::RigConvention::PivotRelative) {
        // What `fromMdx` produces: the pivot is the rest and `local` is the
        // pivot difference. Derived rather than typed, which is also what
        // ConformPivots has to reproduce.
        edit::ConformPivots(tree);
        return tree;
    }

    // `.m3`'s shape: one inverse model-space bind matrix per bone, shipped
    // beside the rest chain and NOT derivable from it.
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
    // One bone carries shear, which no TRS can reproduce: 23 of 250 corpus
    // `.m3` files do, up to 30.7 units. If the delta ever becomes a
    // recomputation this is the entry that notices.
    tree.nodes[2].poseMatrices[0].data[0][1] += 0.35f;
    tree.nodes[2].poseMatrices[0].data[2][0] -= 0.21f;
    return tree;
}

bool CarriesShear(const Matrix44f& m) {
    // A matrix a TRS can hold survives a decompose/recompose round trip; one
    // carrying shear does not.
    const Matrix44f trs = wem::ToMatrix(wem::FromMatrix(m));
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (std::abs(trs.data[r][c] - m.data[r][c]) > 1e-3f)
                return true;
    return false;
}

struct Snapshot {
    std::vector<Matrix44f> world;
    std::vector<Matrix44f> skin;
};

Snapshot Capture(const wem::NodeTree& tree) {
    Snapshot out;
    for (u32 i = 0; i < tree.size(); ++i) {
        out.world.push_back(wem::ToMatrix(tree.worldBind(i)));
        out.skin.push_back(tree.inverseBindMatrix(i) * out.world.back());
    }
    return out;
}

} // namespace

TEST_CASE("a node edit moves its subtree and nothing else", "[edit]") {
    for (const wem::RigConvention rig :
         {wem::RigConvention::PivotRelative, wem::RigConvention::ExplicitBind}) {
        INFO(wem::ToString(rig));
        wem::NodeTree tree = BuildTree(rig);
        const Snapshot before = Capture(tree);

        // An interior node: "hip", with thigh/shin/tail under it and arm beside.
        constexpr u32 kEdited = 1;
        const wem::Transform wanted = Trs({3, -6, 52}, AxisAngle({0, 1, 0}, 25.0f));
        const edit::NodeRestEdit edit = edit::SetNodeLocals(tree, {kEdited}, {wanted});
        REQUIRE_FALSE(edit.empty());

        // (a) Everything outside the subtree is where it was.
        for (const u32 outside : {0u, 5u}) {
            INFO("outside " << tree.nodes[outside].name);
            CheckClose(wem::ToMatrix(tree.worldBind(outside)), before.world[outside]);
        }

        // (b) The edited node is where it was asked to be.
        const wem::Transform expected =
            wem::Compose(edit::EffectiveParentBind(tree, kEdited), wanted);
        CheckClose(wem::ToMatrix(tree.worldBind(kEdited)), wem::ToMatrix(expected));

        // (c) The skinning matrix is unchanged all the way down the subtree —
        // the invariant §9.2's delta exists to hold. "The rig moves, the skin
        // stays."
        for (const u32 node : tree.subtree(kEdited)) {
            INFO("subtree " << tree.nodes[node].name);
            CheckClose(tree.inverseBindMatrix(node) * wem::ToMatrix(tree.worldBind(node)),
                       before.skin[node], 1e-3f);
        }

        // ...and the descendants really did move, or (c) would be vacuous.
        bool moved = false;
        for (const u32 node : tree.subtree(kEdited))
            moved = moved || std::abs(wem::ToMatrix(tree.worldBind(node)).data[3][0] -
                                      before.world[node].data[3][0]) > 0.5f;
        CHECK(moved);

        // (d) On a pivot rig the exporter reads `pivot`, so the pivot has to
        // agree with the chain that was just rewritten.
        if (rig == wem::RigConvention::PivotRelative) {
            for (u32 i = 0; i < tree.size(); ++i) {
                INFO("pivot " << tree.nodes[i].name);
                CheckClose(tree.nodes[i].pivot, tree.worldBind(i).translation);
            }
        }
    }
}

TEST_CASE("a shipped bind's shear survives the delta", "[edit]") {
    // The gate standing in for a profile that cannot yet be opened. `conformPoses`
    // fills an entry from `worldBind`, which is right for a NEW entry and wrong
    // for an existing one: it would quietly replace a shipped `IREF` with a
    // shear-free approximation of it, and the model would still render.
    wem::NodeTree tree = BuildTree(wem::RigConvention::ExplicitBind);
    REQUIRE(CarriesShear(tree.nodes[2].poseMatrices[0]));
    const Matrix44f poseBefore = tree.nodes[2].poseMatrices[0];
    const Matrix44f worldBefore = wem::ToMatrix(tree.worldBind(2));

    edit::SetNodeLocals(tree, {1u}, {Trs({3, -6, 52}, AxisAngle({0, 1, 0}, 25.0f))});

    const Matrix44f worldAfter = wem::ToMatrix(tree.worldBind(2));
    // §9.2's row: Model + inverse holds `skin = P * W` fixed.
    CheckClose(tree.nodes[2].poseMatrices[0],
               poseBefore * worldBefore * Matrix44f::inverse(worldAfter), 1e-3f);
    CHECK(CarriesShear(tree.nodes[2].poseMatrices[0]));
    // The TRS beside the matrix is its decomposition, refreshed rather than
    // left stale beside the matrix that moved.
    CheckClose(wem::ToMatrix(tree.nodes[2].poses[0]),
               wem::ToMatrix(wem::FromMatrix(tree.nodes[2].poseMatrices[0])), 1e-3f);
}

TEST_CASE("an edit is exactly invertible", "[edit]") {
    for (const wem::RigConvention rig :
         {wem::RigConvention::PivotRelative, wem::RigConvention::ExplicitBind}) {
        INFO(wem::ToString(rig));
        wem::NodeTree tree = BuildTree(rig);
        const wem::NodeTree original = tree;

        const edit::NodeRestEdit edit =
            edit::SetNodeLocals(tree, {1u, 5u},
                                {Trs({3, -6, 52}), Trs({1, 1, 1}, AxisAngle({0, 0, 1}, 90.0f))});
        REQUIRE_FALSE(edit.empty());
        edit::RestoreNodeRest(tree, edit.before);

        for (u32 i = 0; i < tree.size(); ++i) {
            INFO(tree.nodes[i].name);
            CheckClose(tree.nodes[i].pivot, original.nodes[i].pivot, 0.0f);
            CheckClose(wem::ToMatrix(tree.nodes[i].local),
                       wem::ToMatrix(original.nodes[i].local), 0.0f);
            REQUIRE(tree.nodes[i].poseMatrices.size() == original.nodes[i].poseMatrices.size());
            for (usize p = 0; p < tree.nodes[i].poseMatrices.size(); ++p)
                CheckClose(tree.nodes[i].poseMatrices[p], original.nodes[i].poseMatrices[p], 0.0f);
        }
    }
}

TEST_CASE("an edit that changes nothing journals nothing", "[edit]") {
    // A drag that ended where it started.
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);
    const edit::NodeRestEdit edit = edit::SetNodeLocal(tree, 1, tree.nodes[1].local);
    CHECK(edit.empty());
}

TEST_CASE("the inherit flags decide what a node hangs off", "[edit]") {
    // `worldBind` stops at a ModelSpace node and drops the parent's components
    // a DontInherit bit names, so the local a drag computes has to be measured
    // against the same effective parent — getting this wrong is invisible until
    // a model uses one of the flags.
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);

    tree.nodes[2].flags |= wem::NodeFlags::DontInheritRotation;
    const wem::Transform parent = edit::EffectiveParentBind(tree, 2);
    CHECK(parent.rotation.x == Catch::Approx(0.0f).margin(kEps));
    CHECK(parent.rotation.w == Catch::Approx(1.0f).margin(kEps));
    CheckClose(wem::Compose(parent, tree.nodes[2].local).translation, tree.worldBind(2).translation);

    tree.nodes[4].flags |= wem::NodeFlags::ModelSpace;
    CheckClose(edit::EffectiveParentBind(tree, 4).translation, Vector3f{0, 0, 0});
    CheckClose(tree.worldBind(4).translation, tree.nodes[4].local.translation);
}

TEST_CASE("moving a parent and its child in one edit moves the child once", "[edit]") {
    // What the overlay guarantees by dropping any selected node whose ancestor
    // is also selected; this pins what the kernel does when it is handed both
    // anyway, so the two cannot silently disagree about it.
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);
    const wem::Transform hip = Trs({0, 0, 60});
    const wem::Transform thigh = Trs({5, 0, -10});
    edit::SetNodeLocals(tree, {1u, 2u}, {hip, thigh});
    // The child's local is exactly what was asked for, composed onto the
    // parent's new world — not onto the old one, and not twice.
    CheckClose(wem::ToMatrix(tree.worldBind(2)),
               wem::ToMatrix(wem::Compose(tree.worldBind(1), thigh)));
}

TEST_CASE("a collision sphere's centre rides its node, off the pivot as it is", "[edit]") {
    // MDX writes a sphere's centre in MODEL space, free of the pivot (arthas2's
    // chest sphere is 65 units off its node). A move writes `local` and the
    // pivot; the centre has to come along, or the marker moves and the sphere
    // the game selects by stays where it was.
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);
    const u32 chest = tree.add(MakeNode("chest", 2, wem::NodeKind::CollisionShape));
    tree.nodes[chest].local = Trs({0, -6, 4});
    edit::ConformPivots(tree);
    auto centreOf = [&]() -> Vector3f& {
        return std::get<wem::CollisionPayload>(tree.nodes[chest].payload).shape.sphere.center;
    };
    std::get<wem::CollisionPayload>(tree.nodes[chest].payload).shape.kind =
        wem::CollisionShapeKind::Sphere;
    centreOf() = tree.worldBind(chest).translation + Vector3f{0, 6, 0};
    const Vector3f original = centreOf();
    // The centre in the node's own frame: what a rigid move has to keep.
    const auto inNode = [&] {
        return whiteout::transform_point(
            centreOf(), Matrix44f::inverse(wem::ToMatrix(tree.worldBind(chest))));
    };
    const Vector3f held = inNode();

    // Its own node moved, and an ancestor turned: either way it rides along.
    const edit::NodeRestEdit own = edit::SetNodeLocal(tree, chest, Trs({3, -6, 9}));
    REQUIRE_FALSE(own.empty());
    CheckClose(inNode(), held);
    CHECK((centreOf() - original).length() > 1.0f);
    const edit::NodeRestEdit turned =
        edit::SetNodeLocal(tree, 1, Trs({0, 0, 40}, AxisAngle({0, 0, 1}, 70.0f)));
    REQUIRE_FALSE(turned.empty());
    CheckClose(inNode(), held);

    // And it is part of the rest state, so undo puts it back.
    edit::RestoreNodeRest(tree, turned.before);
    edit::RestoreNodeRest(tree, own.before);
    CheckClose(centreOf(), original, 0.0f);
    edit::RestoreNodeRest(tree, own.after);
    CheckClose(inNode(), held);
}

TEST_CASE("a collider that becomes a sphere gets its centre on its node", "[edit]") {
    // The centre is a MODEL-space point no other kind reads, so an imported box
    // carries none and it sits at the model origin; switched to a sphere as it
    // was, the sphere would land at the model's feet rather than on the thigh.
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);
    const u32 hitbox = tree.add(MakeNode("hitbox", 2, wem::NodeKind::CollisionShape));
    tree.nodes[hitbox].local = Trs({0, -6, 4});
    edit::ConformPivots(tree);
    wem::CollisionShapeDesc shape = std::get<wem::CollisionPayload>(tree.nodes[hitbox].payload).shape;
    REQUIRE(shape.kind == wem::CollisionShapeKind::Box);
    REQUIRE(shape.sphere.center == Vector3f(0, 0, 0));
    const Vector3f at = tree.worldBind(hitbox).translation;
    REQUIRE(at.length() > 1.0f);

    edit::SetCollisionKind(tree, hitbox, shape, wem::CollisionShapeKind::Sphere);
    CHECK(shape.kind == wem::CollisionShapeKind::Sphere);
    CheckClose(shape.sphere.center, at, 0.0f);

    // A sphere's own centre is the file's, off the pivot or not: re-picking
    // Sphere, or leaving for another kind, does not touch it.
    shape.sphere.center = at + Vector3f{0, 65, 0};
    edit::SetCollisionKind(tree, hitbox, shape, wem::CollisionShapeKind::Sphere);
    CheckClose(shape.sphere.center, at + Vector3f{0, 65, 0}, 0.0f);
    edit::SetCollisionKind(tree, hitbox, shape, wem::CollisionShapeKind::Cylinder);
    CHECK(shape.kind == wem::CollisionShapeKind::Cylinder);
    CheckClose(shape.sphere.center, at + Vector3f{0, 65, 0}, 0.0f);
}

TEST_CASE("a pivot tree's rest turns move into its bind frames and its pivots stay", "[edit][bind]") {
    // What Rotate left on a Warcraft III tree before the bind frame: turns in
    // `local.rotation`, which no pivot rig writer reads. Entering Edit Mode
    // seeds the bind frame row and folds them into it
    // (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO2).
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);
    std::vector<Vector3f> pivots;
    std::vector<Matrix44f> worlds;
    for (u32 i = 0; i < tree.size(); ++i) {
        pivots.push_back(tree.nodes[i].pivot);
        worlds.push_back(wem::ToMatrix(tree.worldBind(i)));
    }
    REQUIRE(tree.bindFrameEntry() == wem::kInvalidIndex);
    wem::SeedBindFrames(tree);
    REQUIRE(tree.bindFrameEntry() != wem::kInvalidIndex);
    wem::FoldPivotRotations(tree);
    for (u32 i = 0; i < tree.size(); ++i) {
        INFO(tree.nodes[i].name);
        CHECK(tree.nodes[i].local.rotation == Quaternion(0, 0, 0, 1));
        CheckClose(tree.nodes[i].pivot, pivots[i], 0.0f);
        CheckClose(tree.worldBind(i).translation, pivots[i]);
        // The turn, and the uniform scale, are the frame's now.
        CheckClose(tree.bindFrame(i), worlds[i]);
    }
    // Done twice, it is what it was.
    const wem::NodeTree once = tree;
    wem::SeedBindFrames(tree);
    wem::FoldPivotRotations(tree);
    for (u32 i = 0; i < tree.size(); ++i)
        CheckClose(tree.bindFrame(i), once.bindFrame(i), 0.0f);

    // Folded first, there is no turn left to seed from.
    wem::NodeTree late = BuildTree(wem::RigConvention::PivotRelative);
    wem::FoldPivotRotations(late);
    wem::SeedBindFrames(late);
    const Matrix44f thigh = late.bindFrame(2);
    CHECK(thigh.data[1][1] == Catch::Approx(1.0f).margin(kEps));
    CHECK(thigh.data[1][2] == Catch::Approx(0.0f).margin(kEps));
    CHECK(worlds[2].data[1][1] < 0.99f);
}

namespace {

/// The tree as Edit Mode enters it: the bind frame row seeded, no rest turn
/// left in a local (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO2).
wem::NodeTree Entered() {
    wem::NodeTree tree = BuildTree(wem::RigConvention::PivotRelative);
    wem::SeedBindFrames(tree);
    wem::FoldPivotRotations(tree);
    return tree;
}

Matrix44f TurnAbout(Quaternion turn, Vector3f at) {
    return Matrix44f::translation(at * -1.0f) * wem::ToMatrix(Trs({0, 0, 0}, turn)) * Matrix44f::translation(at);
}

} // namespace

TEST_CASE("a leaf's Rotate turns its frame and nothing else", "[edit][bind]") {
    wem::NodeTree tree = Entered();
    const wem::NodeTree was = tree;
    constexpr u32 kShin = 3;
    REQUIRE(tree.children(kShin).empty());
    const Matrix44f delta = TurnAbout(AxisAngle({1, 0, 0}, 30.0f), tree.nodes[kShin].pivot);
    const edit::NodeRestEdit edit = edit::TurnRests(tree, {kShin}, delta, edit::TurnMode::Rotate);
    REQUIRE_FALSE(edit.empty());
    // A bone's frame is read by no renderer: nothing is rebuilt for it.
    CHECK(edit.drawsNothing);
    for (u32 i = 0; i < tree.size(); ++i) {
        INFO(tree.nodes[i].name);
        CheckClose(tree.nodes[i].pivot, was.nodes[i].pivot);
        CHECK(tree.nodes[i].local.rotation == Quaternion(0, 0, 0, 1));
        CheckClose(tree.bindFrame(i), i == kShin ? was.bindFrame(i) * delta : was.bindFrame(i));
    }
}

TEST_CASE("an Orient turns the joint and leaves its children where they stand", "[edit][bind]") {
    wem::NodeTree tree = Entered();
    const wem::NodeTree was = tree;
    constexpr u32 kThigh = 2;
    REQUIRE_FALSE(tree.children(kThigh).empty());
    const Quaternion turn = AxisAngle({0, 1, 1}, -45.0f);
    // Wherever the gesture's anchor was, an Orient turns the frame about its
    // own pivot.
    const edit::NodeRestEdit edit =
        edit::TurnRests(tree, {kThigh}, TurnAbout(turn, Vector3f{40, 0, 0}), edit::TurnMode::Orient);
    REQUIRE_FALSE(edit.empty());
    REQUIRE(edit.before.size() == 1);
    CheckClose(tree.bindFrame(kThigh), was.bindFrame(kThigh) * TurnAbout(turn, was.nodes[kThigh].pivot));
    for (u32 i = 0; i < tree.size(); ++i) {
        if (i == kThigh)
            continue;
        INFO(tree.nodes[i].name);
        CheckClose(tree.nodes[i].pivot, was.nodes[i].pivot, 0.0f);
        CheckClose(wem::ToMatrix(tree.nodes[i].local), wem::ToMatrix(was.nodes[i].local), 0.0f);
        CheckClose(tree.bindFrame(i), was.bindFrame(i), 0.0f);
    }
}

TEST_CASE("a Rotate turns the subtree about the anchor and leaves no rest turn", "[edit][bind]") {
    wem::NodeTree tree = Entered();
    const wem::NodeTree was = tree;
    constexpr u32 kHip = 1;
    const Matrix44f delta = TurnAbout(AxisAngle({1, 2, 0}, 33.0f), Vector3f{4, -2, 30});
    const edit::NodeRestEdit edit = edit::TurnRests(tree, {kHip}, delta, edit::TurnMode::Rotate);
    REQUIRE_FALSE(edit.empty());
    CHECK_FALSE(edit.drawsNothing);
    std::vector<u8> under(tree.size(), 0);
    for (const u32 n : tree.subtree(kHip))
        under[n] = 1;
    for (u32 i = 0; i < tree.size(); ++i) {
        INFO(tree.nodes[i].name);
        CHECK(tree.nodes[i].local.rotation == Quaternion(0, 0, 0, 1));
        CheckClose(tree.worldBind(i).translation, tree.nodes[i].pivot);
        if (under[i]) {
            CheckClose(tree.nodes[i].pivot, whiteout::transform_point(was.nodes[i].pivot, delta));
            CheckClose(tree.bindFrame(i), was.bindFrame(i) * delta);
        } else {
            CheckClose(tree.nodes[i].pivot, was.nodes[i].pivot, 0.0f);
            CheckClose(tree.bindFrame(i), was.bindFrame(i), 0.0f);
        }
    }
}

TEST_CASE("a turn in many steps is the turn made once", "[edit][bind]") {
    // The gizmo replays a drag from the press every frame, so no frame piles
    // its turn on the last; the turns themselves must also compose.
    for (const edit::TurnMode mode : {edit::TurnMode::Rotate, edit::TurnMode::Orient}) {
        wem::NodeTree once = Entered();
        wem::NodeTree steps = once;
        const Vector3f at = once.nodes[1].pivot;
        edit::TurnRests(once, {1u}, TurnAbout(AxisAngle({0, 0, 1}, 60.0f), at), mode);
        for (int i = 0; i < 12; ++i)
            edit::TurnRests(steps, {1u}, TurnAbout(AxisAngle({0, 0, 1}, 5.0f), at), mode);
        for (u32 i = 0; i < once.size(); ++i) {
            INFO(once.nodes[i].name);
            CheckClose(steps.nodes[i].pivot, once.nodes[i].pivot, 1e-3f);
            CheckClose(steps.bindFrame(i), once.bindFrame(i), 1e-4f);
        }
    }
}

TEST_CASE("a turn undoes and redoes exactly, and the frame alone journals", "[edit][bind]") {
    wem::NodeTree tree = Entered();
    const wem::NodeTree was = tree;
    const std::vector<edit::NodeRestState> before = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, {2u}));
    edit::TurnRests(tree, {2u}, TurnAbout(AxisAngle({1, 0, 0}, 20.0f), tree.nodes[2].pivot), edit::TurnMode::Orient);
    const wem::NodeTree turned = tree;
    // Only the frame row moved, and that is still an edit.
    const edit::NodeRestEdit edit = edit::MakeRestEdit(before, tree);
    REQUIRE_FALSE(edit.empty());
    CHECK(edit.drawsNothing);
    const auto same = [](const wem::NodeTree& a, const wem::NodeTree& b) {
        for (u32 i = 0; i < a.size(); ++i) {
            INFO(a.nodes[i].name);
            CheckClose(a.nodes[i].pivot, b.nodes[i].pivot, 0.0f);
            CheckClose(wem::ToMatrix(a.nodes[i].local), wem::ToMatrix(b.nodes[i].local), 0.0f);
            REQUIRE(a.nodes[i].poses.size() == b.nodes[i].poses.size());
            for (usize p = 0; p < a.nodes[i].poses.size(); ++p)
                CheckClose(wem::ToMatrix(a.nodes[i].poses[p]), wem::ToMatrix(b.nodes[i].poses[p]), 0.0f);
        }
    };
    edit::Undo(tree, edit);
    same(tree, was);
    edit::Redo(tree, edit);
    same(tree, turned);

    // A carrier's turn is its keys': the model is rebuilt for it.
    wem::NodeTree carried = Entered();
    const u32 hook = carried.add(MakeNode("Hand Ref", 3, wem::NodeKind::Attachment));
    edit::ConformPivots(carried, {hook});
    const edit::NodeRestEdit keys =
        edit::TurnRests(carried, {hook}, TurnAbout(AxisAngle({0, 1, 0}, 15.0f), carried.nodes[hook].pivot),
                        edit::TurnMode::Orient);
    REQUIRE_FALSE(keys.empty());
    CHECK_FALSE(keys.drawsNothing);
}

TEST_CASE("Classic orients a bone only beside an HD profile, and says so", "[edit][bind][q4]") {
    // The user's Q4 (EDIT_MODE_BIND_ORIENTATION_PLAN.md).
    wem::NodeTree tree = Entered();
    const u32 hook = tree.add(MakeNode("Hand Ref", 0, wem::NodeKind::Attachment));
    wem::Node board = MakeNode("board", 1, wem::NodeKind::Helper);
    board.flags = wem::NodeFlags::Billboarded;
    const u32 billboard = tree.add(std::move(board));
    const u32 camera = tree.add(MakeNode("Portrait", wem::kInvalidNode, wem::NodeKind::Camera));
    constexpr u32 kBone = 3, kHelper = 4;

    wem::Document classic, reforged, definitive;
    classic.declare(wem::ProfileId::Wc3Classic);
    reforged.declare(wem::ProfileId::Wc3Classic);
    reforged.declare(wem::ProfileId::Wc3Reforged);
    definitive.declare(wem::ProfileId::Wc3Classic);
    definitive.declare(wem::ProfileId::Wc3Definitive);
    const auto said = [](const char* key) { return std::string(key ? key : ""); };

    for (const u32 node : {kBone, kHelper}) {
        INFO(tree.nodes[node].name);
        const edit::OrientVerdict alone = edit::OrientRefusal(classic, wem::ProfileId::Wc3Classic, tree, node);
        CHECK(said(alone.refused) == "edit.node.orient_needs_hd");
        for (const wem::Document* both : {&reforged, &definitive}) {
            const edit::OrientVerdict noted = edit::OrientRefusal(*both, wem::ProfileId::Wc3Classic, tree, node);
            CHECK(said(noted.refused).empty());
            CHECK(said(noted.note) == "edit.node.orient_classic_note");
        }
        const edit::OrientVerdict hd = edit::OrientRefusal(reforged, wem::ProfileId::Wc3Reforged, tree, node);
        CHECK(said(hd.refused).empty());
        CHECK(said(hd.note).empty());
    }
    // A carrier's turn is its keys', in Classic too.
    const edit::OrientVerdict keys = edit::OrientRefusal(classic, wem::ProfileId::Wc3Classic, tree, hook);
    CHECK(said(keys.refused).empty());
    CHECK(said(keys.note).empty());
    CHECK(said(edit::OrientRefusal(reforged, wem::ProfileId::Wc3Reforged, tree, billboard).refused) ==
          "edit.node.orient_billboarded");
    CHECK(said(edit::OrientRefusal(reforged, wem::ProfileId::Wc3Reforged, tree, camera).refused) ==
          "edit.node.orient_camera");
    // Only a turn of the node's own frame is ruled on: a Rotate of a joint
    // with children carries them, and moves places Classic keeps.
    CHECK(edit::TurnsOwnFrame(tree, kBone, edit::TurnMode::Rotate));
    CHECK_FALSE(edit::TurnsOwnFrame(tree, 1, edit::TurnMode::Rotate));
    CHECK(edit::TurnsOwnFrame(tree, 1, edit::TurnMode::Orient));

    // A bone the game aims says where it will look, wherever the turn is kept.
    tree.nodes[kBone].name = "Bone_Head";
    CHECK(said(edit::OrientRefusal(reforged, wem::ProfileId::Wc3Reforged, tree, kBone).aim) == "edit.node.lookat_note");
    CHECK(said(edit::OrientRefusal(reforged, wem::ProfileId::Wc3Classic, tree, kBone).aim) == "edit.node.lookat_note");
    CHECK(said(edit::OrientRefusal(classic, wem::ProfileId::Wc3Classic, tree, kBone).aim).empty());
}

namespace {

template <class T>
void Append(std::vector<u8>& out, const T& value) {
    const u8* bytes = reinterpret_cast<const u8*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

template <class T>
T KeyOf(const wem::SubTrack& track, usize key) {
    T out;
    std::memcpy(&out, track.values.data() + key * sizeof(T), sizeof(T));
    return out;
}

/// @p tree in a document with one clip that keys the thigh's translation,
/// rotation and scale, and the arm's translation. Each thigh track's first key
/// is the thigh's rest.
wem::Document KeyedDocument(wem::NodeTree tree) {
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Model& model = document.models.emplace_back();
    model.nodes = std::move(tree);
    const auto channel = [&](u32 node, wem::Channel which, wem::geom::AttrType type) {
        wem::AnimChannel made;
        made.id = model.animChannels.nextFreeId();
        made.target.kind = wem::TrackTarget::Kind::Node;
        made.target.node = node;
        made.target.channel = which;
        made.valueType = type;
        return model.animChannels.channels[model.animChannels.add(made)].id;
    };
    const wem::Transform& rest = model.nodes.nodes[2].local;
    wem::Clip clip;
    clip.name = "Walk";
    clip.model = 0;
    clip.duration = 1.0f;
    wem::SubTrackContainer& body = clip.containers.emplace_back();
    const auto track = [&](u32 id, wem::Interpolation interp) -> wem::SubTrack& {
        wem::SubTrack& made = body.subTracks.emplace_back();
        made.channel = id;
        made.interp = interp;
        made.times = {0.0f, 1.0f};
        return made;
    };
    wem::SubTrack& t = track(channel(2, wem::Channel::Translation, wem::geom::AttrType::F32x3), wem::Interpolation::Linear);
    Append(t.values, rest.translation);
    Append(t.values, rest.translation + Vector3f{0, 3, 1});
    wem::SubTrack& r = track(channel(2, wem::Channel::Rotation, wem::geom::AttrType::Quat), wem::Interpolation::Slerp);
    Append(r.values, rest.rotation);
    Append(r.values, (AxisAngle({0, 0, 1}, 30.0f) * rest.rotation).normalized());
    wem::SubTrack& sc = track(channel(2, wem::Channel::Scale, wem::geom::AttrType::F32x3), wem::Interpolation::Linear);
    Append(sc.values, rest.scale);
    Append(sc.values, Vector3f{1.5f, 1.5f, 1.5f});
    wem::SubTrack& arm = track(channel(5, wem::Channel::Translation, wem::geom::AttrType::F32x3), wem::Interpolation::Linear);
    Append(arm.values, Vector3f{0, 14, 55});
    Append(arm.values, Vector3f{0, 20, 55});
    document.clips.push_back(std::move(clip));
    return document;
}

void CheckClose(const Quaternion& a, const Quaternion& b) {
    // q and -q are one turn.
    const f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    CHECK(std::abs(dot) == Catch::Approx(1.0f).margin(kEps));
}

} // namespace

TEST_CASE("an explicit rig's keys take its rest's move, and undo with it", "[edit][sc2]") {
    // EDIT_MODE_SC2_PROFILE_PLAN.md S3.3: an `.m3` channel holds the whole
    // local, so a key that stood at the rest stands at the moved rest.
    wem::Document document = KeyedDocument(BuildTree(wem::RigConvention::ExplicitBind));
    const wem::Clip was = document.clips[0];
    wem::NodeTree& tree = document.models[0].nodes;
    const wem::Transform wanted = Trs({7, -2, -12}, AxisAngle({0, 1, 0}, 25.0f), {1.1f, 1.1f, 1.1f});
    edit::NodeRestEdit edit = edit::SetNodeLocal(tree, 2, wanted);
    REQUIRE_FALSE(edit.empty());
    edit::FollowRestChannels(document, 0, edit);
    CHECK(edit.followed.size() == 3u);

    const std::vector<wem::SubTrack>& tracks = document.clips[0].containers[0].subTracks;
    CheckClose(KeyOf<Vector3f>(tracks[0], 0), wanted.translation);
    CheckClose(KeyOf<Quaternion>(tracks[1], 0), wanted.rotation);
    CheckClose(KeyOf<Vector3f>(tracks[2], 0), wanted.scale);
    // A later key takes the same move: the step added, the turn applied.
    REQUIRE(edit.before[0].node == 2u);
    const wem::Transform rest = edit.before[0].local;
    const Quaternion turn = (wanted.rotation * rest.rotation.inverse()).normalized();
    CheckClose(KeyOf<Vector3f>(tracks[0], 1), wanted.translation + Vector3f{0, 3, 1});
    CheckClose(KeyOf<Quaternion>(tracks[1], 1),
               (turn * (AxisAngle({0, 0, 1}, 30.0f) * rest.rotation).normalized()).normalized());
    // A node the edit did not move keeps its keys.
    CHECK(tracks[3].values == was.containers[0].subTracks[3].values);

    // One step: the rest and its keys go back and come again together.
    const wem::Clip moved = document.clips[0];
    edit::Undo(document, edit, 0);
    for (usize t = 0; t < tracks.size(); ++t)
        CHECK(tracks[t].values == was.containers[0].subTracks[t].values);
    edit::Redo(document, edit, 0);
    for (usize t = 0; t < tracks.size(); ++t)
        CHECK(tracks[t].values == moved.containers[0].subTracks[t].values);

    // A pivot rig's channel is an offset from the rest, which follows it already.
    wem::Document pivot = KeyedDocument(BuildTree(wem::RigConvention::PivotRelative));
    const wem::Clip kept = pivot.clips[0];
    edit::NodeRestEdit offset = edit::SetNodeLocal(pivot.models[0].nodes, 2, wanted);
    edit::FollowRestChannels(pivot, 0, offset);
    CHECK(offset.followed.empty());
    for (usize t = 0; t < kept.containers[0].subTracks.size(); ++t)
        CHECK(pivot.clips[0].containers[0].subTracks[t].values == kept.containers[0].subTracks[t].values);
}

TEST_CASE("a mirrored key on an explicit rig lands where the source's reflection stands", "[edit][sc2]") {
    // MirrorKeyFrame: the shin's key, reflected, put on the tail, whose parent
    // chain is another. The tail's world is the reflection of the shin's.
    const wem::NodeTree tree = BuildTree(wem::RigConvention::ExplicitBind);
    constexpr u32 kFrom = 3, kOnto = 4;
    const wem::Transform key = Trs({2, -3, 7}, AxisAngle({1, 2, 3}, 40.0f));
    for (const edit::MirrorAxis axis : {edit::MirrorAxis::X, edit::MirrorAxis::Y, edit::MirrorAxis::Z}) {
        INFO(static_cast<int>(axis));
        const std::optional<wem::Transform> frame = edit::MirrorKeyFrame(tree, kFrom, kOnto, axis);
        REQUIRE(frame.has_value());
        const wem::Transform landed =
            wem::Compose(edit::EffectiveParentBind(tree, kOnto), wem::Compose(*frame, edit::MirroredTransform(key, axis)));
        const wem::Transform wanted =
            edit::MirroredTransform(wem::Compose(edit::EffectiveParentBind(tree, kFrom), key), axis);
        CheckClose(wem::ToMatrix(landed), wem::ToMatrix(wanted));
    }
    // A pivot rig's key is an offset, mirrored as it is.
    CHECK_FALSE(
        edit::MirrorKeyFrame(BuildTree(wem::RigConvention::PivotRelative), kFrom, kOnto, edit::MirrorAxis::X).has_value());
}

TEST_CASE("an explicit rig's bone points at its child bone's bind", "[edit][sc2]") {
    // Its pivots are unset: Skin's segment reads the bind frames.
    const wem::NodeTree tree = BuildTree(wem::RigConvention::ExplicitBind);
    const Vector3f gap = tree.worldBind(3).translation - tree.worldBind(2).translation;
    CheckClose(edit::BoneSegment(tree, 2), gap.normalized());
}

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

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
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

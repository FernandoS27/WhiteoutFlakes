// G-U4 (EDIT_MODE_SKIN_UX_PLAN.md): the bone palette as a tree.
//
// EDIT_MODE_SKIN_UX_DESIGN.md §6 over one small rig whose index order is not
// its preorder, so a list that read the nodes in index order would show a bone
// away from its parent:
//
//   0 Root            Bone     10 points
//   ├ 1 Helper_Mid    Helper    0        (a helper a bone hangs from)
//   │ └ 3 Arm_R       Bone      0
//   ├ 2 Spine         Bone      0
//   │ ├ 4 Head        Bone     20
//   │ │ └ 6 Attach    Helper    0        (takes no weight: never a row)
//   │ └ 7 Weighted    Helper    3        (a helper some vertex names)
//   └ 5 arm_L         Bone      7
//
// Index order is 0 1 2 3 4 5 6 7; the tree's is 0 1 3 2 4 7 5.

#include "edit/skin_bone_tree.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using edit::BoneOrder;
using edit::BoneRow;
using edit::BoneStep;

namespace {

wem::NodeTree Rig() {
    struct Spec {
        const char* name;
        u32 parent;
        wem::NodeKind kind;
    };
    const Spec specs[] = {
        {"Root", wem::kInvalidNode, wem::NodeKind::Bone}, {"Helper_Mid", 0, wem::NodeKind::Helper},
        {"Spine", 0, wem::NodeKind::Bone},                {"Arm_R", 1, wem::NodeKind::Bone},
        {"Head", 2, wem::NodeKind::Bone},                 {"arm_L", 0, wem::NodeKind::Bone},
        {"Attach", 4, wem::NodeKind::Helper},             {"Weighted", 2, wem::NodeKind::Helper},
    };
    wem::NodeTree tree;
    for (const Spec& spec : specs) {
        wem::Node node;
        node.name = spec.name;
        node.parent = spec.parent;
        node.kind = spec.kind;
        node.resetPayloadForKind();
        tree.add(std::move(node));
    }
    REQUIRE(tree.parentsPrecedeChildren());
    return tree;
}

const std::vector<u32> kPoints = {10, 0, 0, 0, 20, 7, 0, 3};

std::vector<u32> NodesOf(const std::vector<BoneRow>& rows) {
    std::vector<u32> out;
    for (const BoneRow& row : rows)
        out.push_back(row.node);
    return out;
}

std::vector<u32> PathsOf(const std::vector<BoneRow>& rows) {
    std::vector<u32> out;
    for (const BoneRow& row : rows)
        if (row.path)
            out.push_back(row.node);
    return out;
}

/// @p node's row; a missing one comes back at depth 255 and a path, which no
/// check below expects.
BoneRow RowOf(const std::vector<BoneRow>& rows, u32 node) {
    for (const BoneRow& row : rows)
        if (row.node == node)
            return row;
    return BoneRow{wem::kInvalidNode, 255, true, false};
}

} // namespace

TEST_CASE("U4 a node takes weight when it is a Bone or a vertex names it", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    CHECK(edit::TakesWeight(tree, 3, kPoints)); // a Bone with no points yet
    CHECK(edit::TakesWeight(tree, 7, kPoints)); // a Helper some vertex names
    CHECK_FALSE(edit::TakesWeight(tree, 1, kPoints));
    CHECK_FALSE(edit::TakesWeight(tree, 6, kPoints));
}

TEST_CASE("U4 the tree lists every bone under its parent, in the tree's own order", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    const std::vector<BoneRow> rows = edit::BuildBoneRows(tree, kPoints, {});
    // Arm_R (3) sits under the helper, before Spine (2), though its index is
    // after it; Attach (6) takes no weight and has nothing under it to lead to.
    CHECK(NodesOf(rows) == std::vector<u32>{0, 1, 3, 2, 4, 7, 5});
    // The helper is only the way to Arm_R.
    CHECK(PathsOf(rows) == std::vector<u32>{1});
    CHECK(RowOf(rows, 0).depth == 0);
    CHECK(RowOf(rows, 1).depth == 1);
    CHECK(RowOf(rows, 3).depth == 2);
    CHECK(RowOf(rows, 2).depth == 1);
    CHECK(RowOf(rows, 4).depth == 2);
    CHECK(RowOf(rows, 7).depth == 2);
    CHECK(RowOf(rows, 5).depth == 1);
    // What can fold: a row with a row under it. Head's only child is not one.
    CHECK(RowOf(rows, 0).branch);
    CHECK(RowOf(rows, 1).branch);
    CHECK(RowOf(rows, 2).branch);
    CHECK_FALSE(RowOf(rows, 4).branch);
    CHECK_FALSE(RowOf(rows, 5).branch);
}

TEST_CASE("U4 Used hides what moves nothing and keeps the path to what does", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    edit::BoneTreeOptions options;
    options.usedOnly = true;
    const std::vector<BoneRow> rows = edit::BuildBoneRows(tree, kPoints, options);
    // Spine moves nothing, but Head and Weighted hang from it, so it stays as
    // their path; Arm_R and its helper go.
    CHECK(NodesOf(rows) == std::vector<u32>{0, 2, 4, 7, 5});
    CHECK(PathsOf(rows) == std::vector<u32>{2});
    CHECK(RowOf(rows, 4).depth == 2);
}

TEST_CASE("U4 the filter ignores case, keeps the path and unfolds", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    std::vector<u8> folded(tree.size(), 0);
    folded[0] = 1; // folded at the root, which would hide everything
    edit::BoneTreeOptions options;
    options.filter = "ARM";
    options.folded = folded;
    const std::vector<BoneRow> rows = edit::BuildBoneRows(tree, kPoints, options);
    CHECK(NodesOf(rows) == std::vector<u32>{0, 1, 3, 5});
    CHECK(PathsOf(rows) == std::vector<u32>{0, 1});

    // Without the filter the fold holds.
    options.filter = {};
    CHECK(NodesOf(edit::BuildBoneRows(tree, kPoints, options)) == std::vector<u32>{0});
}

TEST_CASE("U4 a fold hides a row's descendants and not the row", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    std::vector<u8> folded(tree.size(), 0);
    folded[2] = 1;
    edit::BoneTreeOptions options;
    options.folded = folded;
    const std::vector<BoneRow> rows = edit::BuildBoneRows(tree, kPoints, options);
    CHECK(NodesOf(rows) == std::vector<u32>{0, 1, 3, 2, 5});
    // Still a branch: the arrow that unfolds it is still drawn.
    CHECK(RowOf(rows, 2).branch);
}

TEST_CASE("U4 only lists the named nodes, with their path", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    const std::vector<u32> only = {3};
    edit::BoneTreeOptions options;
    options.only = only;
    const std::vector<BoneRow> rows = edit::BuildBoneRows(tree, kPoints, options);
    CHECK(NodesOf(rows) == std::vector<u32>{0, 1, 3});
    CHECK(PathsOf(rows) == std::vector<u32>{0, 1});
}

TEST_CASE("U4 flat by name or by points, with no path rows", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    edit::BoneTreeOptions options;
    options.order = BoneOrder::Name;
    const std::vector<BoneRow> byName = edit::BuildBoneRows(tree, kPoints, options);
    // arm_L before Arm_R: the case is ignored, and "l" < "r".
    CHECK(NodesOf(byName) == std::vector<u32>{5, 3, 4, 0, 2, 7});
    CHECK(PathsOf(byName).empty());
    for (const BoneRow& row : byName)
        CHECK(row.depth == 0);

    options.order = BoneOrder::Points;
    // Most first; the two with none keep their index order.
    CHECK(NodesOf(edit::BuildBoneRows(tree, kPoints, options)) == std::vector<u32>{4, 0, 5, 7, 2, 3});
}

TEST_CASE("U4 revealing a bone unfolds its ancestors and nothing else", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    // Shorter than the tree, as a list that has never been folded is: it grows.
    std::vector<u8> folded = {1, 0, 1};
    edit::RevealBone(tree, 4, folded);
    REQUIRE(folded.size() == tree.size());
    CHECK(folded[0] == 0);
    CHECK(folded[2] == 0);
    CHECK(NodesOf(edit::BuildBoneRows(tree, kPoints, {.folded = folded})) ==
          std::vector<u32>{0, 1, 3, 2, 4, 7, 5});

    // Head itself, and a fold beside the path, keep what they were: revealing
    // a row is not opening it.
    std::vector<u8> other(tree.size(), 0);
    other[4] = 1;
    other[1] = 1;
    edit::RevealBone(tree, 4, other);
    CHECK(other[4] == 1);
    CHECK(other[1] == 1);
}

TEST_CASE("U4 the arrows walk the Bones and step over helpers", "[skin][bone_tree]") {
    const wem::NodeTree tree = Rig();
    // Up from Arm_R skips the helper it hangs from.
    CHECK(edit::WalkBone(tree, 3, BoneStep::Parent) == 0);
    CHECK(edit::WalkBone(tree, 0, BoneStep::Parent) == 0);
    // Down from the root goes through the helper to Arm_R, the first bone in
    // the tree's order.
    CHECK(edit::WalkBone(tree, 0, BoneStep::Child) == 3);
    CHECK(edit::WalkBone(tree, 2, BoneStep::Child) == 4);
    CHECK(edit::WalkBone(tree, 4, BoneStep::Child) == 4); // Attach is not a bone
    // Beside: the root's bones are Arm_R, Spine, arm_L, in that order.
    CHECK(edit::WalkBone(tree, 3, BoneStep::Next) == 2);
    CHECK(edit::WalkBone(tree, 2, BoneStep::Next) == 5);
    CHECK(edit::WalkBone(tree, 5, BoneStep::Next) == 5);
    CHECK(edit::WalkBone(tree, 2, BoneStep::Previous) == 3);
    CHECK(edit::WalkBone(tree, 3, BoneStep::Previous) == 3);
    // From nothing, or from a helper, the first root bone.
    CHECK(edit::WalkBone(tree, wem::kInvalidNode, BoneStep::Child) == 0);
    CHECK(edit::WalkBone(tree, 7, BoneStep::Next) == 0);
}

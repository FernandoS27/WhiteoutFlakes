// ============================================================================
// G-R1 — the emphasis chokepoint (EDIT_MODE_READABILITY_DESIGN.md §4).
//
// Every reader downstream — colour, depth tier, detail, hit radius, the motion
// trail — asks `ComputeEmphasis` and nothing else, so this is the one place
// "near the selection" is defined and the one place it can be got wrong.
//
// The case that is easy to lose and expensive to find is the LAST one: the
// picture counts the hovered node as focused and the PICKING does not. A hit
// area that grew under the pointer would grow the very thing that put the
// pointer there, and the two would chase each other at frame rate.
//
// Device-free: a tree in memory, a `NodeViewOptions` and a selection.
// ============================================================================

#include "edit/node_emphasis.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

wem::Node MakeNode(const char* name, u32 parent, wem::NodeKind kind = wem::NodeKind::Bone) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = kind;
    node.resetPayloadForKind();
    return node;
}

// A spine with two arms, so every relationship the tiers name is in one tree:
//
//   0 root
//   1   chest
//   2     armL        <- sibling of armR, two hops from it
//   3       handL
//   4     armR
//   5       handR
//   6   tail          <- one hop from root, three from armL
//
// `chest` is the interesting seed: its parent is root, its children are the two
// arms, and the hands are two hops away — which is what separates radius 1 from
// radius 2 without needing a deep rig.
wem::NodeTree BuildTree() {
    wem::NodeTree tree;
    tree.add(MakeNode("root", wem::kInvalidNode)); // 0
    tree.add(MakeNode("chest", 0));                // 1
    tree.add(MakeNode("armL", 1));                 // 2
    tree.add(MakeNode("handL", 2));                // 3
    tree.add(MakeNode("armR", 1));                 // 4
    tree.add(MakeNode("handR", 4));                // 5
    tree.add(MakeNode("tail", 0, wem::NodeKind::Helper)); // 6
    return tree;
}

using edit::NodeEmphasis;

/// The tiers as one string, one character per node, so a whole rig's answer is
/// one readable expectation: F focus, N near, `.` rest.
std::string Tiers(const wem::NodeTree& tree, const edit::NodeSelection& selection, u32 hovered,
                  const edit::NodeViewOptions& view) {
    std::vector<NodeEmphasis> out;
    edit::ComputeEmphasis(tree, selection, hovered, view, &out);
    REQUIRE(out.size() == tree.size());
    std::string text;
    for (const NodeEmphasis tier : out)
        text += tier == NodeEmphasis::Focus ? 'F' : (tier == NodeEmphasis::Near ? 'N' : '.');
    return text;
}

/// Which nodes survive focus mode, one character each: `o` still there, `x`
/// gone. This is the overlay's own composition — the tier from the PICK pass,
/// then the one predicate that feeds both the picture and the hit areas — so a
/// change to either half shows up here.
///
/// It takes no hovered node on purpose. That is the rule, not an omission.
std::string Kept(const wem::NodeTree& tree, const edit::NodeSelection& selection,
                 const edit::NodeViewOptions& view) {
    std::vector<NodeEmphasis> tiers;
    edit::ComputeEmphasis(tree, selection, wem::kInvalidNode, view, &tiers);
    std::string text;
    for (const NodeEmphasis tier : tiers)
        text += edit::IsolatedAway(view, tier) ? 'x' : 'o';
    return text;
}

edit::NodeSelection SelectionOf(std::vector<u32> nodes) {
    edit::NodeSelection selection;
    selection.SetAll(std::move(nodes));
    return selection;
}

constexpr u32 kNone = wem::kInvalidNode;

} // namespace

TEST_CASE("the selection and the hovered node are both focused") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 0;

    // Selected alone, hovered alone, and one of each: all three are Focus, and
    // with radius 0 nothing else is promoted.
    REQUIRE(Tiers(tree, SelectionOf({3}), kNone, view) == "...F...");
    REQUIRE(Tiers(tree, SelectionOf({3}), 5, view) == "...F.F.");
    // Hovered with NOTHING selected is the one asymmetry, and it is the point:
    // the rig stays at the one weight it has when nobody has chosen anything,
    // and the pointer adds a focus rather than dimming the other six.
    REQUIRE(Tiers(tree, SelectionOf({}), 3, view) == "NNNFNNN");
    // A multi-node selection focuses every one of them, not just the primary.
    REQUIRE(Tiers(tree, SelectionOf({0, 6}), kNone, view) == "F.....F");
}

TEST_CASE("radius one reaches the parent and the children, not the siblings") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;

    // chest: root above, armL and armR below. The HANDS are two hops and the
    // tail is two (up through root and down), so both stay Rest.
    REQUIRE(Tiers(tree, SelectionOf({1}), kNone, view) == "NFN.N..");
    // armL: chest above, handL below. armR is its SIBLING — two hops, through
    // the parent — and must not be picked up, or "near" would mean the whole
    // limb the moment anything branched.
    REQUIRE(Tiers(tree, SelectionOf({2}), kNone, view) == ".NFN...");
    // A root has no parent to reach: up is simply nothing, not a wrap-around.
    REQUIRE(Tiers(tree, SelectionOf({0}), kNone, view) == "FN....N");
}

TEST_CASE("radius two reaches the siblings and the grandchildren") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 2;

    // From armL: chest and handL at one, then root, armR and nothing else at
    // two. The tail is THREE hops (armL -> chest -> root -> tail).
    REQUIRE(Tiers(tree, SelectionOf({2}), kNone, view) == "NNFNN..");
    // From chest: the hands arrive at two, the tail at two as well.
    REQUIRE(Tiers(tree, SelectionOf({1}), kNone, view) == "NFNNNNN");
}

TEST_CASE("the radius is clamped, so a hand-set value cannot walk a whole rig") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 200;
    // Clamped to kMaxHierarchyRadius, which is two: the tail is still three
    // hops from armL and still Rest. Without the clamp this would be all N.
    REQUIRE(Tiers(tree, SelectionOf({2}), kNone, view) == "NNFNN..");
    REQUIRE(edit::kMaxHierarchyRadius == 2);
}

TEST_CASE("nothing focused makes every node near, not every node rest") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;
    // A user who has not clicked yet is shown the rig at one weight — the
    // picture that existed before emphasis did. Dimming everything against
    // nothing would punish not having chosen.
    REQUIRE(Tiers(tree, SelectionOf({}), kNone, view) == "NNNNNNN");

    // And the empty tree answers with an empty vector rather than reaching for
    // a node zero that is not there.
    const wem::NodeTree empty;
    std::vector<NodeEmphasis> out;
    edit::ComputeEmphasis(empty, SelectionOf({}), kNone, view, &out);
    REQUIRE(out.empty());
}

TEST_CASE("a frozen node is never focused, but can still be near") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;
    view.frozen.Add(2); // armL

    // A selection made before the freeze outlives it. armL stays out of Focus:
    // a highlight on a bone nothing can move points at a dead end. With it the
    // ONLY thing selected, nothing is focused at all, and the no-focus rule
    // puts the rig back at one weight rather than dimming it against nothing.
    REQUIRE(Tiers(tree, SelectionOf({2}), kNone, view) == "NNNNNNN");
    // Frozen is refused Focus, not Near: selecting the hand still lights the
    // frozen arm it hangs off, which is what keeps the neighbourhood readable.
    REQUIRE(Tiers(tree, SelectionOf({3}), kNone, view) == "..NF...");
    // Hover is refused for the same reason — and a frozen node is not pickable,
    // so this is belt and braces on a state the overlay should never produce.
    REQUIRE(Tiers(tree, SelectionOf({}), 2, view) == "NNNNNNN");
}

TEST_CASE("the picking pass ignores hover") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;
    const edit::NodeSelection selection = SelectionOf({0});

    // What the overlay does twice per frame. The drawn tiers answer to the
    // pointer; the picked ones do not, so hovering a node cannot change the
    // hit area that produced the hover.
    // Hovering handL focuses it AND pulls armL in as its parent: two cells
    // differ, so this would still catch a pick pass that quietly folded hover
    // in under a different name.
    const std::string draw = Tiers(tree, selection, 3, view);
    const std::string pick = Tiers(tree, selection, kNone, view);
    REQUIRE(draw == "FNNF..N");
    REQUIRE(pick == "FN....N");
    REQUIRE(draw != pick);
}

TEST_CASE("hover only ever promotes") {
    // The defect this rule exists for: hover used to be seeded alongside the
    // selection, so a pointer crossing a bone meant there WAS a focused node,
    // the "nothing chosen, everything Near" rule stopped firing, and the whole
    // rig dropped to Rest. Every collider in the model collapsed to a pivot and
    // sprang back as the mouse moved (§3 reduces a Rest node).
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;

    // Nothing selected: hovering lights one node and leaves the rest alone.
    REQUIRE(Tiers(tree, SelectionOf({}), 3, view) == "NNNFNNN");

    // With a selection, hover ADDS to it and takes nothing away. Every cell
    // that was Focus or Near without the pointer is still at least that with
    // it — asserted cell by cell, so a future reordering cannot demote one
    // quietly.
    const edit::NodeSelection selection = SelectionOf({6});
    const std::string without = Tiers(tree, selection, kNone, view);
    const std::string with = Tiers(tree, selection, 3, view);
    REQUIRE(without.size() == with.size());
    const auto rank = [](char c) { return c == 'F' ? 2 : (c == 'N' ? 1 : 0); };
    for (usize i = 0; i < with.size(); ++i) {
        INFO("node " << i << ": without=" << without[i] << " with=" << with[i]);
        REQUIRE(rank(with[i]) >= rank(without[i]));
    }
    REQUIRE(with[3] == 'F');
}

TEST_CASE("a hovered node out of range is simply nothing") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 0;
    // kInvalidNode is the usual one, but any index past the end answers the
    // same rather than reading off the end of the tier vector.
    REQUIRE(Tiers(tree, SelectionOf({1}), kNone, view) == ".F.....");
    REQUIRE(Tiers(tree, SelectionOf({1}), 999, view) == ".F.....");
}

// ---- G-R5: focus mode, and the switch that turns the dimming off ----------

TEST_CASE("focus mode takes away exactly what the selection is not near") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;
    view.isolateFocus = true;
    const edit::NodeSelection selection = SelectionOf({2}); // armL

    // The neighbourhood stays and the other arm, the tail and the root go.
    REQUIRE(Kept(tree, selection, view) == "xoooxxx");

    // And the pointer cannot bring any of it back. Hovering the chest promotes
    // the root and the other arm in the DRAWN tiers -- that is what hover is
    // for -- but isolate reads the selection's tiers, so what is on screen to
    // be looked at does not change as the mouse moves over it. A viewport that
    // grew a limb back under the pointer would be unusable.
    REQUIRE(Tiers(tree, selection, 1, view) == "NFFNN..");
    REQUIRE(Tiers(tree, selection, kNone, view) == ".NFN...");
    REQUIRE(Kept(tree, selection, view) == "xoooxxx");
}

TEST_CASE("focus mode with nothing chosen hides nothing") {
    // Design revision 5: isolate with an empty selection would hide the whole
    // rig, and there would then be nothing left to click to get it back. The
    // guard is not a special case here -- it falls out of the rule above it:
    // with nothing focused every node is Near, so there is no Rest tier for
    // isolate to take away.
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;
    view.isolateFocus = true;
    REQUIRE(Kept(tree, SelectionOf({}), view) == "ooooooo");

    // A selection of nothing but frozen nodes is the same nothing: it focuses
    // no node, so it isolates no node either.
    view.frozen.Add(2);
    REQUIRE(Kept(tree, SelectionOf({2}), view) == "ooooooo");
}

TEST_CASE("the dim switch off reports the whole rig near") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hierarchyRadius = 1;
    view.dimUnrelated = false;

    // The selection is still focused -- it is what the gizmo is on -- but the
    // rest of the rig reads as one weight, which is the picture that existed
    // before emphasis did.
    REQUIRE(Tiers(tree, SelectionOf({2}), kNone, view) == "NNFNNNN");
    REQUIRE(Kept(tree, SelectionOf({2}), view) == "ooooooo");

    // Held together with isolate, the removal wins: a key held down that did
    // nothing at all would be worse than either answer.
    view.isolateFocus = true;
    REQUIRE(Tiers(tree, SelectionOf({2}), kNone, view) == ".NFN...");
    REQUIRE(Kept(tree, SelectionOf({2}), view) == "xoooxxx");
}

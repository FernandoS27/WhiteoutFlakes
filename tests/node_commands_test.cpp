// ============================================================================
// G-W1 — the node command layer (EDIT_MODE_WHEEL_PLAN.md §3, §5).
//
// The one thing that makes hidden and frozen worth having: SELECTABLE. Select
// All and Select Inverse run over the nodes a click could have reached — the
// kind filter passed, not hidden, not frozen — rather than over every index, so
// freezing a rig actually keeps it out of the way.
//
// Device-free: a tree built in memory, a `NodeViewOptions` and a selection. No
// ImGui, no session, no renderer — which is the point of the layer.
// ============================================================================

#include "edit/node_commands.h"
#include "edit/node_emphasis.h"
#include "edit/wheel_commands.h"
#include "edit/viewport_profile.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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

// root -> hip -> {thigh -> shin -> foot, tail}, plus an arm chain off the root
// and two nodes of other kinds.
//
//   0 root
//   1   hip
//   2     thigh          (branches: shin and tail hang off hip/thigh)
//   3       shin
//   4         foot
//   5     tail    (helper)
//   6   arm
//   7     hand
//   8   light   (light)
//   9   attach  (attachment)
//
// The shape matters: an unbranched run (arm -> hand, thigh -> shin -> foot) for
// Expand Chain to walk, and a branch (hip has thigh and tail) for it to stop at.
wem::NodeTree BuildTree() {
    wem::NodeTree tree;
    tree.add(MakeNode("root", wem::kInvalidNode));             // 0
    tree.add(MakeNode("hip", 0));                              // 1
    tree.add(MakeNode("thigh", 1));                            // 2
    tree.add(MakeNode("shin", 2));                             // 3
    tree.add(MakeNode("foot", 3));                             // 4
    tree.add(MakeNode("tail", 1, wem::NodeKind::Helper));      // 5
    tree.add(MakeNode("arm", 0));                              // 6
    tree.add(MakeNode("hand", 6));                             // 7
    tree.add(MakeNode("light", 0, wem::NodeKind::Light));      // 8
    tree.add(MakeNode("attach", 0, wem::NodeKind::Attachment)); // 9
    return tree;
}

std::vector<u32> Selected(const edit::NodeSelection& selection) {
    return selection.Nodes();
}

} // namespace

TEST_CASE("Select All takes the selectable nodes and nothing else", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    edit::SelectAll(tree, view, selection);
    CHECK(selection.Count() == tree.size());

    // A kind the Display group has turned off is not selectable.
    view.showLights = false;
    edit::SelectAll(tree, view, selection);
    CHECK(selection.Count() == tree.size() - 1);
    CHECK_FALSE(selection.Contains(8));

    // Nor is one the view hides, nor a frozen one.
    view.hidden.Add(5);
    view.frozen.Add(6);
    edit::SelectAll(tree, view, selection);
    CHECK(selection.Count() == tree.size() - 3);
    CHECK_FALSE(selection.Contains(5));
    CHECK_FALSE(selection.Contains(6));
    CHECK(selection.Contains(7)); // a frozen node's CHILD is still selectable
}

TEST_CASE("Select Inverse runs over the selectable set", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.hidden.Add(5);
    view.frozen.Add(8);
    edit::NodeSelection selection;
    selection.SetAll({0, 1});

    edit::SelectInverse(tree, view, selection);
    // Everything selectable that was not selected: not 0 or 1, and not the
    // hidden or the frozen one — which is what would make freezing useless.
    CHECK(Selected(selection) == std::vector<u32>{2, 3, 4, 6, 7, 9});

    // Inverting twice does NOT return the original selection when something is
    // hidden, and it must not resurrect it either.
    edit::SelectInverse(tree, view, selection);
    CHECK(Selected(selection) == std::vector<u32>{0, 1});
}

TEST_CASE("Select Subtree adds what is under each selected node", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;
    selection.Set(2);
    edit::SelectSubtree(tree, view, selection);
    CHECK(Selected(selection) == std::vector<u32>{2, 3, 4});
    // The gizmo does not jump to whichever leaf came last.
    CHECK(selection.Primary() == 2);

    // A hidden node in the subtree is skipped, and so is everything a kind
    // filter hides.
    view.hidden.Add(3);
    edit::NodeSelection second;
    second.Set(2);
    edit::SelectSubtree(tree, view, second);
    CHECK(Selected(second) == std::vector<u32>{2, 4});
}

TEST_CASE("Select by Kind takes one family", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;
    edit::SelectByKind(tree, view, edit::NodeKindGroup::Helpers, selection);
    CHECK(Selected(selection) == std::vector<u32>{5});
    edit::SelectByKind(tree, view, edit::NodeKindGroup::Bones, selection);
    CHECK(Selected(selection) == std::vector<u32>{0, 1, 2, 3, 4, 6, 7});
    // A family the filter hides is not selectable, so asking for it selects
    // nothing rather than selecting what cannot be seen.
    view.showLights = false;
    edit::SelectByKind(tree, view, edit::NodeKindGroup::Lights, selection);
    CHECK(selection.Empty());
}

TEST_CASE("Expand Chain walks up an unbranched run and stops at a branch", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    // foot -> shin -> thigh, then STOP: hip has two children (thigh and tail),
    // so which way up is a question rather than an answer.
    selection.Set(4);
    edit::ExpandChain(tree, view, selection);
    CHECK(Selected(selection) == std::vector<u32>{2, 3, 4});
    CHECK(selection.Primary() == 4);

    // Idempotent by construction, which is the property that lets a user press
    // it twice without thinking.
    edit::ExpandChain(tree, view, selection);
    CHECK(Selected(selection) == std::vector<u32>{2, 3, 4});

    // The root ends a walk: arm's parent is the root, which has four children.
    edit::NodeSelection arm;
    arm.Set(7);
    edit::ExpandChain(tree, view, arm);
    CHECK(Selected(arm) == std::vector<u32>{6, 7});
    edit::ExpandChain(tree, view, arm);
    CHECK(Selected(arm) == std::vector<u32>{6, 7});

    // What RIDES a joint does not branch it (edit/node_limbs.h): an attachment
    // point on the arm goes where the arm goes, and is no second way up.
    wem::NodeTree carried = BuildTree();
    carried.add(MakeNode("Hand Ref", 6, wem::NodeKind::Attachment)); // 10
    edit::NodeSelection hand;
    hand.Set(7);
    edit::ExpandChain(carried, view, hand);
    CHECK(Selected(hand) == std::vector<u32>{6, 7});
}

TEST_CASE("Expand Chain does not pick up a hidden or frozen parent", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.frozen.Add(3);
    edit::NodeSelection selection;
    selection.Set(4);
    edit::ExpandChain(tree, view, selection);
    CHECK(Selected(selection) == std::vector<u32>{4});
}

TEST_CASE("Hide and Freeze clear the selection", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    selection.SetAll({2, 3});
    edit::HideSelected(view, selection);
    CHECK(selection.Empty());
    CHECK(view.hidden.Nodes() == std::vector<u32>{2, 3});

    selection.SetAll({6});
    edit::FreezeSelected(view, selection);
    CHECK(selection.Empty());
    CHECK(view.frozen.Nodes() == std::vector<u32>{6});

    // Hiding again adds to the set rather than replacing it.
    selection.SetAll({9});
    edit::HideSelected(view, selection);
    CHECK(view.hidden.Nodes() == std::vector<u32>{2, 3, 9});

    edit::UnhideAll(view);
    CHECK(view.hidden.Empty());
    CHECK_FALSE(view.frozen.Empty()); // one command, one set
    edit::UnfreezeAll(view);
    CHECK(view.frozen.Empty());
}

TEST_CASE("Isolate hides the complement of the selection and nothing else", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;
    selection.SetAll({2, 3, 4});
    edit::IsolateSelected(tree, view, selection);
    CHECK(view.hidden.Nodes() == std::vector<u32>{0, 1, 5, 6, 7, 8, 9});
    // The selection stays: it is what the user is now alone with.
    CHECK(Selected(selection) == std::vector<u32>{2, 3, 4});

    // Isolating with nothing selected would hide the whole model, so it does
    // nothing at all.
    edit::NodeViewOptions fresh;
    edit::NodeSelection none;
    edit::IsolateSelected(tree, fresh, none);
    CHECK(fresh.hidden.Empty());
}

TEST_CASE("the kind filter has one chokepoint", "[commands]") {
    edit::NodeViewOptions view;
    // Every kind answers through its group, and every group through the view's
    // own toggle — so the menu, the wheel's Show ring and `Selectable` cannot
    // disagree about what is shown.
    for (u32 k = 0; k < static_cast<u32>(wem::NodeKind::Count); ++k) {
        const auto kind = static_cast<wem::NodeKind>(k);
        const edit::NodeKindGroup group = edit::GroupOf(kind);
        CHECK(edit::KindVisible(view, kind));
        edit::SetGroupShown(view, group, false);
        CHECK_FALSE(edit::GroupShown(view, group));
        CHECK_FALSE(edit::KindVisible(view, kind));
        edit::SetGroupShown(view, group, true);
    }
    // The seven emitter kinds are one row, as the Display group draws them.
    CHECK(edit::GroupOf(wem::NodeKind::Wc3ParticleEmitter2) == edit::NodeKindGroup::Emitters);
    CHECK(edit::GroupOf(wem::NodeKind::Sc2RibbonEmitter) == edit::NodeKindGroup::Emitters);
}

// ---- G-A1: the pick-walk (EDIT_MODE_READABILITY_DESIGN.md §10.1) ---------
//
// Six of the nine steps of posing a limb are aiming at the next bone. These
// four keys are the answer, so what they are worth is entirely in where they
// land: a walk that stopped at the first hidden helper, or that cleared the
// selection at the top of a chain, would be abandoned after one use.

TEST_CASE("the pick-walk moves one hop from the primary", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    // Up is the parent, and the next hop carries on from where the last one
    // LANDED rather than from where the walk started — shin, thigh, hip is
    // two presses of one key.
    selection.Set(3);
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{2});
    CHECK(selection.Primary() == 2);
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{1});

    // Down is the FIRST child in tree order: hip's are thigh and tail.
    edit::PickWalk(tree, view, edit::WalkDirection::Child, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{2});
    CHECK(selection.Primary() == 2);

    // Left and right are the row thigh and tail share, in tree order.
    edit::PickWalk(tree, view, edit::WalkDirection::NextSibling, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{5});
    edit::PickWalk(tree, view, edit::WalkDirection::PreviousSibling, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{2});
}

TEST_CASE("a pick-walk that runs out changes nothing", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    // At a root, up is nothing — and nothing means the selection STAYS. A key
    // that emptied it at the top of a chain is a key the user has to watch.
    selection.Set(0);
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{0});
    // A root's row is the roots, and this tree has one of those.
    edit::PickWalk(tree, view, edit::WalkDirection::NextSibling, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{0});

    // Nothing hangs below a leaf, and nothing follows the last of a row.
    selection.Set(4);
    edit::PickWalk(tree, view, edit::WalkDirection::Child, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{4});
    selection.Set(9);
    edit::PickWalk(tree, view, edit::WalkDirection::NextSibling, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{9});

    // No selection is no primary, and no primary is no hop: the arrows do not
    // conjure one out of an empty view.
    selection.Clear();
    edit::PickWalk(tree, view, edit::WalkDirection::Child, false, selection);
    CHECK(selection.Empty());
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, false, selection);
    CHECK(selection.Empty());
}

TEST_CASE("the pick-walk goes THROUGH what the view refuses", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    // A hidden thigh is not a wall: shin's parent is hip as far as a walk is
    // concerned, which is what makes the keys usable on a filtered rig at all.
    view.hidden.Add(2);
    selection.Set(3);
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{1});

    // Down is pre-order for the same reason: with shin hidden, what hangs off
    // it is still below thigh.
    view.hidden.Clear();
    view.hidden.Add(3);
    selection.Set(2);
    edit::PickWalk(tree, view, edit::WalkDirection::Child, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{4});

    // Frozen is refused the same way — root's row is hip, arm, light, attach.
    view.hidden.Clear();
    view.frozen.Add(6);
    selection.Set(1);
    edit::PickWalk(tree, view, edit::WalkDirection::NextSibling, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{8});

    // And so is a kind the Display filter has turned off: the walk and the
    // click ask `Selectable`, so they cannot disagree about what is there.
    view.frozen.Clear();
    view.showLights = false;
    selection.Set(6);
    edit::PickWalk(tree, view, edit::WalkDirection::NextSibling, false, selection);
    CHECK(Selected(selection) == std::vector<u32>{9});
}

TEST_CASE("Ctrl adds the hop instead of replacing", "[commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection selection;

    // Walking up a limb with Ctrl held gathers it, and the primary follows the
    // walk so the gizmo stands on the node that just arrived.
    selection.Set(3);
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, true, selection);
    CHECK(Selected(selection) == std::vector<u32>{2, 3});
    CHECK(selection.Primary() == 2);
    edit::PickWalk(tree, view, edit::WalkDirection::Parent, true, selection);
    CHECK(Selected(selection) == std::vector<u32>{1, 2, 3});
    CHECK(selection.Primary() == 1);
}

// ---- G-W2: the view setters (EDIT_MODE_READABILITY_DESIGN.md §6) ----------

namespace {

/// Every scalar of the view, so a setter that moved something it was not asked
/// to move is caught by name rather than by the one field a test happened to
/// look at. The two index sets are compared by their items.
struct ViewFields {
    bool bones, helpers, attachments, lights, cameras, emitters, events, collision, labels, solid;
    edit::SkeletonDepth depth;
    f32 markerScale;
    u8 hierarchyRadius;
    edit::NodeDetail detail;
    bool dimUnrelated, isolateFocus;
    bool motionTrail;
    u8 ghostPoses, ghostEvery;
    edit::GhostStyle ghostStyle;
    bool channelPips, keyedRing;
    std::vector<u32> hidden, frozen, seeThrough;

    bool operator==(const ViewFields&) const = default;
};

ViewFields Fields(const edit::NodeViewOptions& v) {
    return ViewFields{v.showBones,   v.showHelpers,  v.showAttachments,
                      v.showLights,  v.showCameras,  v.showEmitters,
                      v.showEvents,  v.showCollision, v.showLabels,
                      v.solidBones,  v.depth,        v.markerScale,  v.hierarchyRadius,
                      v.detail,      v.dimUnrelated, v.isolateFocus,
                      v.motionTrail, v.ghostPoses,   v.ghostEvery,
                      v.ghostStyle,  v.channelPips,  v.keyedRing,
                      v.hidden.Items(), v.frozen.Items(), v.seeThrough.Items()};
}

} // namespace

TEST_CASE("the view setters are one chokepoint for three surfaces", "[commands]") {
    // The wheel's `Show >` rows, the viewport menu's `Nodes >` and the two keys
    // all write the view through these, so "X cycles to Ghost" and "the menu
    // row Ghost" have to be the same state and not merely the same word.
    edit::NodeViewOptions view;

    // The cycle is the order the menu lists, which is the order of how much rig
    // is on screen: a key that shuffled would be a key nobody could aim with.
    view.depth = edit::SkeletonDepth::Occlude;
    edit::CycleDepth(view);
    CHECK(view.depth == edit::SkeletonDepth::Ghost);
    edit::CycleDepth(view);
    CHECK(view.depth == edit::SkeletonDepth::Always);
    edit::CycleDepth(view);
    CHECK(view.depth == edit::SkeletonDepth::Occlude);

    // The two surfaces, field for field. Cycling off Occlude and picking Ghost
    // from a menu leave a view nothing downstream can tell apart.
    edit::NodeViewOptions keyed;
    edit::NodeViewOptions picked;
    keyed.depth = picked.depth = edit::SkeletonDepth::Occlude;
    edit::CycleDepth(keyed);
    edit::SetSkeletonDepth(picked, edit::SkeletonDepth::Ghost);
    CHECK(Fields(keyed) == Fields(picked));

    // Clamped HERE as well as in `ComputeEmphasis`, so a menu cannot show a
    // number the picture does not honour.
    edit::SetHierarchyRadius(view, 99);
    CHECK(view.hierarchyRadius == edit::kMaxHierarchyRadius);
    edit::SetHierarchyRadius(view, 0);
    CHECK(view.hierarchyRadius == 0);

    // Each one moves its own field and nothing else. A setter that also reset a
    // kind filter would pass every assertion above and lose the user's rig.
    const auto only = [](auto&& write, auto&& reads) {
        edit::NodeViewOptions before;
        before.hidden.Add(3);
        before.frozen.Add(4);
        edit::NodeViewOptions after = before;
        write(after);
        ViewFields want = Fields(before);
        reads(want);
        CHECK(Fields(after) == want);
    };
    only([](edit::NodeViewOptions& v) { edit::SetSkeletonDepth(v, edit::SkeletonDepth::Always); },
         [](ViewFields& f) { f.depth = edit::SkeletonDepth::Always; });
    only([](edit::NodeViewOptions& v) { edit::SetNodeDetail(v, edit::NodeDetail::All); },
         [](ViewFields& f) { f.detail = edit::NodeDetail::All; });
    only([](edit::NodeViewOptions& v) { edit::SetHierarchyRadius(v, 2); },
         [](ViewFields& f) { f.hierarchyRadius = 2; });
    only([](edit::NodeViewOptions& v) { edit::SetDimUnrelated(v, false); },
         [](ViewFields& f) { f.dimUnrelated = false; });
    only([](edit::NodeViewOptions& v) { edit::SetIsolateFocus(v, true); },
         [](ViewFields& f) { f.isolateFocus = true; });
    only([](edit::NodeViewOptions& v) { edit::SetMotionTrail(v, false); },
         [](ViewFields& f) { f.motionTrail = false; });
    only([](edit::NodeViewOptions& v) { edit::SetGhostPoses(v, 9); },
         [](ViewFields& f) { f.ghostPoses = edit::kMaxGhostPoses; });
    only([](edit::NodeViewOptions& v) { edit::SetGhostEvery(v, 200); },
         [](ViewFields& f) { f.ghostEvery = edit::kMaxGhostEvery; });
    only([](edit::NodeViewOptions& v) { edit::SetGhostStyle(v, edit::GhostStyle::Both); },
         [](ViewFields& f) { f.ghostStyle = edit::GhostStyle::Both; });
    only([](edit::NodeViewOptions& v) { edit::SetChannelPips(v, false); },
         [](ViewFields& f) { f.channelPips = false; });
    only([](edit::NodeViewOptions& v) { edit::SetKeyedRing(v, false); },
         [](ViewFields& f) { f.keyedRing = false; });

    // Both toggles are written as a value, not flipped, so the menu row, the
    // wheel row and a held key can each say what they mean rather than each
    // assuming what the last one left behind.
    edit::NodeViewOptions toggles;
    edit::SetIsolateFocus(toggles, true);
    edit::SetIsolateFocus(toggles, true);
    CHECK(toggles.isolateFocus);
    edit::SetIsolateFocus(toggles, false);
    CHECK_FALSE(toggles.isolateFocus);
}

// ---- G-W3: the wheel's preview (EDIT_MODE_READABILITY_DESIGN.md §11.4) ------

namespace {

std::vector<edit::NodeEmphasis> Tiers(const wem::NodeTree& tree, const edit::NodeViewOptions& view,
                                      const edit::NodeSelection& selection) {
    std::vector<edit::NodeEmphasis> tiers;
    edit::ComputeEmphasis(tree, selection, wem::kInvalidNode, view, &tiers);
    return tiers;
}

} // namespace

TEST_CASE("a preview is the frame firing would make, and it writes nothing", "[commands]") {
    // The overlay draws a preview by running `ComputeEmphasis` over the
    // speculative view and selection. That is only honest if they are what
    // the click would leave behind — so the preview and the fire go through
    // one function, and this holds them to each other command by command.
    const wem::NodeTree tree = BuildTree();
    using edit::wheel::Menu;
    struct Case {
        Menu menu;
        u32 id;
        const char* name;
    };
    const Case cases[] = {
        {Menu::Ring, edit::wheel::kExpandChain, "Expand Chain"},
        {Menu::Ring, edit::wheel::kSelectSubtree, "Select Subtree"},
        {Menu::Ring, edit::wheel::kSelectInverse, "Select Inverse"},
        {Menu::Ring, edit::wheel::kSelectParent, "Select Parent"},
        {Menu::Ring, edit::wheel::kHide, "Hide"},
        {Menu::Ring, edit::wheel::kIsolate, "Isolate"},
        {Menu::Ring, edit::wheel::kFreeze, "Freeze"},
        {Menu::Ring, edit::wheel::kSeeThrough, "See-Through"},
        {Menu::SelectByKind, static_cast<u32>(edit::NodeKindGroup::Helpers), "by Kind"},
        {Menu::Show, static_cast<u32>(edit::NodeKindGroup::Bones), "Show Bones"},
        {Menu::Show, edit::wheel::kShowDepthXray, "Show X-Ray"},
        {Menu::Show, edit::wheel::kShowFocus, "Show Focus"},
        {Menu::Show, edit::wheel::kShowHierarchy0 + 2, "Show Hierarchy 2"},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        edit::NodeViewOptions view;
        view.frozen.Add(9);
        edit::NodeSelection selection;
        selection.Set(3);
        const ViewFields viewBefore = Fields(view);
        const std::vector<u32> selectionBefore = selection.Nodes();

        const std::optional<edit::WheelPreview> preview =
            edit::PreviewCommand(tree, c.menu, c.id, view, selection);
        REQUIRE(preview);
        // Nothing written: the pointer can leave the sector with nothing to undo.
        CHECK(Fields(view) == viewBefore);
        CHECK(selection.Nodes() == selectionBefore);

        // And what it shows is what the click leaves.
        REQUIRE(edit::ApplyViewCommand(tree, c.menu, c.id, view, selection));
        CHECK(Fields(preview->view) == Fields(view));
        CHECK(preview->selection.Nodes() == selection.Nodes());
        CHECK(Tiers(tree, preview->view, preview->selection) == Tiers(tree, view, selection));
    }
}

TEST_CASE("only the view and the selection preview", "[commands]") {
    // The rule is one line — a sector previews exactly when firing it changes
    // only view state or the selection — and this is the list it produces, so
    // a command added later has to be put on it deliberately rather than
    // joining it because a switch fell through the wrong way.
    const wem::NodeTree tree = BuildTree();
    using namespace edit::wheel;
    edit::NodeViewOptions view;
    edit::NodeSelection selection;
    selection.Set(3);

    std::vector<u32> previews;
    for (u32 id = 0; id < kCommandCount; ++id)
        if (edit::PreviewCommand(tree, Menu::Ring, id, view, selection))
            previews.push_back(id);
    CHECK(previews == std::vector<u32>{kExpandChain, kSelectSubtree, kSelectInverse, kSelectAll,
                                       kSelectNone, kSelectParent, kSelectChild, kHide, kIsolate,
                                       kFreeze, kUnhideAll, kUnfreezeAll, kSeeThrough,
                                       kClearSeeThrough});

    // What writes the document, arms a tool, opens a window or moves the
    // camera, by name — the half a preview would be a lie about.
    for (const u32 never : {kCopyPlain, kCopyMirrorY, kDelete, kLink, kUnlink, kSelectList,
                            kFrameSelection, kFrameAll, kGroup})
        CHECK_FALSE(edit::PreviewCommand(tree, Menu::Ring, never, view, selection));
    // Copy's mirrors and Create's tools share ids with the ring; the menu is
    // what says they are not the ring's.
    for (u32 id = 0; id < 4; ++id) {
        CHECK_FALSE(edit::PreviewCommand(tree, Menu::Copy, id, view, selection));
        CHECK_FALSE(edit::PreviewCommand(tree, Menu::Create, id, view, selection));
    }

    // Every row of Show and Select by Kind is a view or a selection, and the
    // id one past each list is nothing at all.
    for (u32 id = 0; id < kShowRowEnd; ++id)
        CHECK(edit::PreviewCommand(tree, Menu::Show, id, view, selection));
    CHECK_FALSE(edit::PreviewCommand(tree, Menu::Show, kShowRowEnd, view, selection));
    const u32 groups = static_cast<u32>(edit::NodeKindGroup::Count);
    for (u32 id = 0; id < groups; ++id)
        CHECK(edit::PreviewCommand(tree, Menu::SelectByKind, id, view, selection));
    CHECK_FALSE(edit::PreviewCommand(tree, Menu::SelectByKind, groups, view, selection));

    // The Animations workspace's two (§11.2): every posing aid is view state
    // and previews — point at Ghost Poses: 2 and they are drawn — and nothing
    // of Pose does, which keys, pastes, deletes, copies or opens a dialog.
    for (u32 id = 0; id < kAnimateCommandCount; ++id)
        CHECK(edit::PreviewCommand(tree, Menu::Animate, id, view, selection));
    CHECK_FALSE(edit::PreviewCommand(tree, Menu::Animate, kAnimateCommandCount, view, selection));
    for (u32 id = 0; id <= kPoseCommandCount; ++id)
        CHECK_FALSE(edit::PreviewCommand(tree, Menu::Pose, id, view, selection));
    // And the ghost rows are a radio, not three switches.
    const std::optional<edit::WheelPreview> two =
        edit::PreviewCommand(tree, Menu::Animate, kAnimateGhosts2, view, selection);
    REQUIRE(two);
    CHECK(two->view.ghostPoses == 2);
    CHECK(edit::PreviewCommand(tree, Menu::Animate, kAnimateGhosts0, two->view, selection)
              ->view.ghostPoses == 0);
}

TEST_CASE("a kneecap does not make the hip branch", "[commands][auto-ik]") {
    // EDIT_MODE_AUTO_IK_PLAN.md A2: the rig record's Pad hangs off its joint and
    // is no second limb (edit/node_limbs.h). Without the record the kneecap on
    // the thigh stops Expand Chain at the shin; with it the walk goes on up.
    const edit::NodeViewOptions view;
    wem::NodeTree tree = BuildTree();
    const u32 kneecap = tree.add(MakeNode("kneecap", 2)); // 10, on the thigh
    edit::NodeSelection before;
    before.Set(4);
    edit::ExpandChain(tree, view, before);
    CHECK(Selected(before) == std::vector<u32>{3, 4});

    tree.nodes[kneecap].rig.role = wem::RigRole::Pad;
    edit::NodeSelection after;
    after.Set(4);
    edit::ExpandChain(tree, view, after);
    CHECK(Selected(after) == std::vector<u32>{2, 3, 4});
}

TEST_CASE("Show's list holds every row the viewport bar gives the node wheel", "[commands][viewport]") {
    // VIEWPORT_MENU_REDESIGN.md §9.3. One function lists the rows -- the node
    // wheel draws it, under the eight kinds -- so the wheel cannot lack a row
    // the bar has, as it lacked Names.
    using namespace edit::wheel;
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    const std::vector<edit::ShowListRow> rows = edit::ShowRows(view);
    const auto listed = [&](u32 id) {
        for (const edit::ShowListRow& row : rows)
            if (row.id == id)
                return true;
        return false;
    };
    for (const Workspace workspace : {Workspace::Nodes, Workspace::Animations}) {
        for (const edit::ViewRow row : edit::RowsOf(workspace)) {
            if (!edit::InfoOf(row).wheel)
                continue;
            INFO(edit::InfoOf(row).key);
            switch (row) {
            case edit::ViewRow::NodeKinds: {
                // The ring's eight sectors: each a filter the click flips.
                edit::NodeSelection selection;
                for (u32 g = 0; g < static_cast<u32>(edit::NodeKindGroup::Count); ++g) {
                    edit::NodeViewOptions flipped;
                    REQUIRE(edit::ApplyViewCommand(tree, Menu::Show, g, flipped, selection));
                    CHECK_FALSE(edit::GroupShown(flipped, static_cast<edit::NodeKindGroup>(g)));
                }
                break;
            }
            case edit::ViewRow::Names:
                CHECK(listed(kShowNames));
                break;
            case edit::ViewRow::SolidBones:
                CHECK(listed(kShowSolidBones));
                break;
            case edit::ViewRow::Depth:
                CHECK(listed(kShowDepthOcclude));
                CHECK(listed(kShowDepthGhost));
                CHECK(listed(kShowDepthXray));
                break;
            case edit::ViewRow::Detail:
                CHECK(listed(kShowDetailFocused));
                CHECK(listed(kShowDetailAll));
                break;
            case edit::ViewRow::Hierarchy:
                for (u32 hops = 0; hops <= edit::kMaxHierarchyRadius; ++hops)
                    CHECK(listed(kShowHierarchy0 + hops));
                break;
            case edit::ViewRow::DimUnrelated:
                CHECK(listed(kShowDimUnrelated));
                break;
            case edit::ViewRow::FocusSelection:
                CHECK(listed(kShowFocus));
                break;
            // The posing aids are Animate ▸'s (EDIT_MODE_ANIMATION_NEXT_PLAN.md
            // P5): a sector or a list row each, writing the field the bar writes.
            case edit::ViewRow::MotionTrail:
            case edit::ViewRow::ChannelPips:
            case edit::ViewRow::KeyedRing: {
                const u32 id = row == edit::ViewRow::MotionTrail ? kAnimateTrail
                               : row == edit::ViewRow::ChannelPips ? kAnimatePips
                                                                   : kAnimateRing;
                edit::NodeViewOptions flipped;
                edit::NodeSelection selection;
                REQUIRE(edit::ApplyViewCommand(tree, Menu::Animate, id, flipped, selection));
                CHECK(!(Fields(flipped) == Fields(view)));
                break;
            }
            case edit::ViewRow::Ghosts:
            case edit::ViewRow::GhostEvery:
            case edit::ViewRow::GhostStyle: {
                const std::vector<edit::ShowListRow> animate = edit::AnimateRows(view);
                const auto inList = [&](u32 id) {
                    for (const edit::ShowListRow& r : animate)
                        if (r.id == id)
                            return true;
                    return false;
                };
                edit::NodeSelection selection;
                if (row == edit::ViewRow::Ghosts) {
                    // Off, 1 and 2 are sectors; 3 and 4 list rows.
                    for (u32 n = 0; n <= edit::kMaxGhostPoses; ++n) {
                        edit::NodeViewOptions set;
                        REQUIRE(edit::ApplyViewCommand(tree, Menu::Animate, kAnimateGhosts0 + n, set, selection));
                        CHECK(set.ghostPoses == n);
                        if (n > 2)
                            CHECK(inList(kAnimateGhosts0 + n));
                    }
                } else if (row == edit::ViewRow::GhostEvery) {
                    for (u32 i = 0; i < std::size(edit::kGhostEveryChoices); ++i) {
                        edit::NodeViewOptions set;
                        set.ghostEvery = 99;
                        REQUIRE(edit::ApplyViewCommand(tree, Menu::Animate, kAnimateEvery0 + i, set, selection));
                        CHECK(set.ghostEvery == edit::kGhostEveryChoices[i]);
                        CHECK(inList(kAnimateEvery0 + i));
                    }
                } else {
                    for (u32 i = 0; i < 3; ++i) {
                        edit::NodeViewOptions set;
                        REQUIRE(edit::ApplyViewCommand(tree, Menu::Animate, kAnimateStyle0 + i, set, selection));
                        CHECK(set.ghostStyle == static_cast<edit::GhostStyle>(i));
                        CHECK(inList(kAnimateStyle0 + i));
                    }
                }
                break;
            }
            default:
                FAIL("no row on the node wheel for this one");
            }
        }
    }
    // Every row the list offers is one the click can run, and running it is
    // what the row's tick then says.
    for (const edit::ShowListRow& row : rows) {
        edit::NodeViewOptions after;
        edit::NodeSelection selection;
        REQUIRE(edit::ApplyViewCommand(tree, Menu::Show, row.id, after, selection));
        bool on = false;
        for (const edit::ShowListRow& now : edit::ShowRows(after))
            if (now.id == row.id)
                on = now.on;
        // A toggle flips; a pick's row is on once it is picked.
        CHECK(on == (row.group != nullptr || row.number >= 0 ? true : !row.on));
    }
    // Names is the bar's row, flipped by the same field.
    edit::NodeViewOptions named;
    edit::NodeSelection selection;
    REQUIRE(edit::ApplyViewCommand(tree, Menu::Show, kShowNames, named, selection));
    CHECK(named.showLabels);
}

TEST_CASE("a Shift-click takes the chain from the nearest selected node", "[node-commands]") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    edit::NodeSelection picks;
    // Nothing selected: the one clicked.
    CHECK(edit::NodeChain(tree, view, picks, 4) == std::vector<u32>{4});
    // Down one limb, and back up it.
    picks.Set(1);
    CHECK(edit::NodeChain(tree, view, picks, 4) == std::vector<u32>{1, 2, 3, 4});
    picks.Set(4);
    CHECK(edit::NodeChain(tree, view, picks, 1) == std::vector<u32>{4, 3, 2, 1});
    // Across, through the parent the two share.
    CHECK(edit::NodeChain(tree, view, picks, 7) == std::vector<u32>{4, 3, 2, 1, 0, 6, 7});
    // From the nearest, and from the primary where two are as near.
    picks.Set(4);
    picks.Add(6);
    CHECK(edit::NodeChain(tree, view, picks, 7) == std::vector<u32>{6, 7});
    picks.Set(2);
    picks.Add(5);
    CHECK(edit::NodeChain(tree, view, picks, 1) == std::vector<u32>{5, 1});
    picks.Add(2);
    CHECK(edit::NodeChain(tree, view, picks, 1) == std::vector<u32>{2, 1});
    // One already selected is itself.
    CHECK(edit::NodeChain(tree, view, picks, 2) == std::vector<u32>{2});
}

TEST_CASE("the chain passes over what the view hides, and stops at another root", "[node-commands]") {
    wem::NodeTree tree = BuildTree();
    tree.add(MakeNode("apart", wem::kInvalidNode));
    const u32 apart = tree.size() - 1;
    edit::NodeViewOptions view;
    edit::NodeSelection picks;
    picks.Set(1);
    view.hidden.Add(3);
    view.frozen.Add(2);
    CHECK(edit::NodeChain(tree, view, picks, 4) == std::vector<u32>{1, 4});
    CHECK(edit::NodeChain(tree, view, picks, apart) == std::vector<u32>{apart});
    CHECK(edit::NodeChain(tree, view, picks, apart + 5).empty());
    // The branch under a node, less what a click could not reach.
    std::vector<u32> branch = edit::NodeBranch(tree, view, 1);
    std::sort(branch.begin(), branch.end());
    CHECK(branch == std::vector<u32>{1, 4, 5});
}

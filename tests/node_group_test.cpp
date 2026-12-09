// ============================================================================
// Node groups (EDIT_MODE_NODE_GROUPS_DESIGN.md): a named set of nodes, as 3ds
// Max groups objects. Made, renamed, joined, left and ungrouped, each one edit
// that undoes whole; named Group001, Group002 as Max names them; shown, hidden,
// frozen and seen through as one by writing the members into the view's own
// sets; and, since nothing outside the editor reads a group, a group step
// keeps the actor on screen built.
//
// Device-free: a tree built in memory, and a session over a new document.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/model_create.h"
#include "edit/node_commands.h"
#include "edit/node_edits.h"
#include "edit/node_group_edits.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

wem::Node MakeNode(const char* name, u32 parent) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = wem::NodeKind::Bone;
    node.resetPayloadForKind();
    return node;
}

//   0 root
//   1   hip
//   2     thigh
//   3       shin
//   4         foot
//   5   arm
wem::NodeTree BuildTree() {
    wem::NodeTree tree;
    tree.add(MakeNode("root", wem::kInvalidNode));
    tree.add(MakeNode("hip", 0));
    tree.add(MakeNode("thigh", 1));
    tree.add(MakeNode("shin", 2));
    tree.add(MakeNode("foot", 3));
    tree.add(MakeNode("arm", 0));
    return tree;
}

using Nodes = std::vector<u32>;

} // namespace

TEST_CASE("a group is made, renamed, joined, left and ungrouped", "[groups]") {
    wem::NodeTree tree = BuildTree();
    const Nodes leg{2, 3, 4};
    u32 made = wem::kInvalidIndex;
    const edit::NodeGroupEdit make = edit::MakeGroup(tree, leg, {}, &made);
    REQUIRE_FALSE(make.empty());
    REQUIRE(made == 0);
    CHECK(tree.groups[0].name == "Group001");
    CHECK(edit::GroupMembers(tree, 0) == leg);
    CHECK(edit::NodeGroupOf(tree, 3) == 0);
    CHECK(edit::NodeGroupOf(tree, 1) == wem::kInvalidIndex);

    // Undone whole, and redone.
    edit::Undo(tree, make);
    CHECK(tree.groups.empty());
    CHECK(edit::NodeGroupOf(tree, 3) == wem::kInvalidIndex);
    edit::Redo(tree, make);
    CHECK(edit::GroupMembers(tree, 0) == leg);

    // A node is in one group at most: grouping the foot takes it from the leg.
    CHECK(edit::UniqueGroupName(tree) == "Group002");
    const edit::NodeGroupEdit second = edit::MakeGroup(tree, Nodes{4, 5}, {}, &made);
    REQUIRE(made == 1);
    CHECK(tree.groups[1].name == "Group002");
    CHECK(edit::GroupMembers(tree, 0) == Nodes{2, 3});
    CHECK(edit::GroupMembers(tree, 1) == Nodes{4, 5});
    // No nodes, no group.
    CHECK(edit::MakeGroup(tree, Nodes{}).empty());
    CHECK(edit::MakeGroup(tree, Nodes{99}).empty());
    CHECK(tree.groups.size() == 2);

    // Names are unique; a taken one counts on from its own number.
    CHECK(edit::RenameGroup(tree, 1, "Arms").changed);
    CHECK(tree.groups[1].name == "Arms");
    CHECK(edit::RenameGroup(tree, 1, "Group001").changed);
    CHECK(tree.groups[1].name == "Group002");
    // Counted on to its own name, which renames nothing.
    CHECK(edit::RenameGroup(tree, 0, "Group002").empty());
    CHECK(tree.groups[0].name == "Group001");
    CHECK(edit::RenameGroup(tree, 0, "").empty());
    CHECK(edit::FindGroup(tree, "Group001") == 0);
    CHECK(edit::FindGroup(tree, "Nothing") == wem::kInvalidIndex);

    // Attach moves a node in; Detach takes it out of whatever group it is in.
    CHECK(edit::AttachToGroup(tree, Nodes{1, 4}, 0).changed);
    CHECK(edit::GroupMembers(tree, 0) == Nodes{1, 2, 3, 4});
    CHECK(edit::GroupMembers(tree, 1) == Nodes{5});
    CHECK(edit::AttachToGroup(tree, Nodes{1}, 0).empty());
    CHECK(edit::DetachFromGroup(tree, Nodes{5}).changed);
    // An empty group stays until it is ungrouped, as Max's does.
    CHECK(tree.groups.size() == 2);
    CHECK(edit::GroupMembers(tree, 1).empty());
    CHECK(edit::DetachFromGroup(tree, Nodes{0}).empty());

    // Ungrouping the first renumbers the one after it.
    CHECK(edit::AttachToGroup(tree, Nodes{5}, 1).changed);
    const edit::NodeGroupEdit gone = edit::Ungroup(tree, 0);
    REQUIRE(gone.changed);
    REQUIRE(tree.groups.size() == 1);
    CHECK(tree.groups[0].name == "Group002");
    CHECK(edit::GroupMembers(tree, 0) == Nodes{5});
    CHECK(edit::NodeGroupOf(tree, 2) == wem::kInvalidIndex);
    edit::Undo(tree, gone);
    CHECK(edit::GroupMembers(tree, 0) == Nodes{1, 2, 3, 4});
    CHECK(edit::GroupMembers(tree, 1) == Nodes{5});
}

TEST_CASE("a group is shown, hidden, frozen and seen through as one", "[groups]") {
    wem::NodeTree tree = BuildTree();
    edit::MakeGroup(tree, Nodes{2, 3, 4});
    edit::NodeViewOptions view;
    edit::NodeSelection selection;
    selection.SetAll(Nodes{1, 3});

    CHECK(edit::ShareOf(view.hidden, edit::GroupMembers(tree, 0)) == edit::GroupShare::None);
    // Hiding the group takes its members out of the selection, as Hide does.
    edit::SetGroupHidden(tree, 0, true, view, selection);
    CHECK(view.hidden.Items() == Nodes{2, 3, 4});
    CHECK(selection.Nodes() == Nodes{1});
    view.hidden.Remove(3);
    CHECK(edit::ShareOf(view.hidden, edit::GroupMembers(tree, 0)) == edit::GroupShare::Some);
    edit::SetGroupHidden(tree, 0, false, view, selection);
    CHECK(view.hidden.Empty());

    // A hidden node outside the group stays hidden when the group is shown.
    view.hidden.Add(5);
    edit::SetGroupFrozen(tree, 0, true, view, selection);
    CHECK(view.frozen.Items() == Nodes{2, 3, 4});
    edit::SetGroupHidden(tree, 0, false, view, selection);
    CHECK(view.hidden.Items() == Nodes{5});
    // Frozen members are not selectable, so Select Members takes none of them.
    edit::SelectGroup(tree, view, 0, selection);
    CHECK(selection.Empty());
    edit::SetGroupFrozen(tree, 0, false, view, selection);
    edit::SelectGroup(tree, view, 0, selection);
    CHECK(selection.Nodes() == Nodes{2, 3, 4});

    // See-through keeps the selection: a see-through node is still moved.
    edit::SetGroupSeeThrough(tree, 0, true, view);
    CHECK(view.seeThrough.Items() == Nodes{2, 3, 4});
    CHECK(selection.Nodes() == Nodes{2, 3, 4});
    CHECK(edit::ShareOf(view.seeThrough, edit::GroupMembers(tree, 0)) == edit::GroupShare::All);
    edit::SetGroupSeeThrough(tree, 0, false, view);
    CHECK(view.seeThrough.Empty());
}

TEST_CASE("See-Through toggles the selection as one", "[groups]") {
    edit::NodeViewOptions view;
    edit::NodeSelection selection;
    edit::ToggleSeeThrough(view, selection);
    CHECK(view.seeThrough.Empty());
    CHECK_FALSE(edit::SelectionSeeThrough(view, selection));

    selection.SetAll(Nodes{1, 2});
    view.seeThrough.Add(2);
    // Any not see-through: on for all.
    CHECK_FALSE(edit::SelectionSeeThrough(view, selection));
    edit::ToggleSeeThrough(view, selection);
    CHECK(view.seeThrough.Items() == Nodes{1, 2});
    CHECK(edit::SelectionSeeThrough(view, selection));
    CHECK(selection.Nodes() == Nodes{1, 2});
    // All of them: off for all, and a node outside the selection keeps it.
    view.seeThrough.Add(4);
    edit::ToggleSeeThrough(view, selection);
    CHECK(view.seeThrough.Items() == Nodes{4});
    edit::ClearSeeThrough(view);
    CHECK(view.seeThrough.Empty());
}

TEST_CASE("the view's see-through set follows the nodes", "[groups]") {
    edit::NodeViewOptions view;
    view.seeThrough.SetAll(Nodes{1, 3});
    view.hidden.Add(3);
    // Node 1 removed: 2 -> 1, 3 -> 2.
    edit::RemapNodeSets(view, Nodes{0, wem::kInvalidNode, 1, 2});
    CHECK(view.seeThrough.Items() == Nodes{2});
    CHECK(view.hidden.Items() == Nodes{2});
    edit::PruneNodeSets(view, 2);
    CHECK(view.seeThrough.Empty());
}

TEST_CASE("a group step asks for no rebuild", "[groups]") {
    CHECK(edit::ReadsNothing(edit::EditStep{edit::NodeGroupEdit{}}));
    CHECK(edit::DrawsNothing(edit::EditStep{edit::NodeGroupEdit{}}));
    CHECK_FALSE(edit::ReadsNothing(edit::EditStep{edit::NodePropsEdit{}}));

    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "groups";
    edit::EditSession session(edit::NewModelDocument(spec), spec.profile);
    REQUIRE(session.Nodes());
    REQUIRE_FALSE(session.Stale());

    // Nothing outside the editor reads a group: the built actor stays built,
    // through Undo and Redo too.
    REQUIRE(session.Commit(edit::MakeGroup(*session.Nodes(), Nodes{0})));
    CHECK_FALSE(session.Stale());
    REQUIRE(session.Undo());
    CHECK_FALSE(session.Stale());
    REQUIRE(session.Redo());
    CHECK_FALSE(session.Stale());
    CHECK(session.Nodes()->groups.size() == 1);

    // A rename is read by the actor and its export: a rebuild is owed, and a
    // group step after it leaves it owed.
    edit::NodeProps props = edit::CaptureNodeProps(*session.Nodes(), 0);
    props.name = "Base";
    REQUIRE(session.Commit(edit::SetNodeProps(*session.Nodes(), 0, std::move(props))));
    CHECK(session.Stale());
    REQUIRE(session.Commit(edit::RenameGroup(*session.Nodes(), 0, "Body")));
    CHECK(session.PendingEdits() == 2);
    session.MarkBuilt();
    REQUIRE(session.Undo());
    CHECK_FALSE(session.Stale());
}

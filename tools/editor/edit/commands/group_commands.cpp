// Node groups as commands (EDIT_MODE_NODE_GROUPS_DESIGN.md): made, renamed,
// joined and left as the Nodes panel's Groups tab does, and a group shown,
// hidden, frozen and seen through as one. A group is named by its name.

#include "edit/commands/command_args.h"

#include "edit/node_commands.h"
#include "edit/node_group_edits.h"

namespace whiteout::flakes::edit::commands {

namespace {

const char* ShareName(GroupShare share) {
    switch (share) {
    case GroupShare::None:
        return "none";
    case GroupShare::Some:
        return "some";
    case GroupShare::All:
        return "all";
    }
    return "none";
}

/// The group the @p key argument names, or `kInvalidIndex` with @p args failed.
u32 GroupArg(const wem::NodeTree& tree, Args& args, std::string_view key) {
    const std::string name = args.String(key);
    if (!args.Ok())
        return wem::kInvalidIndex;
    const u32 group = FindGroup(tree, name);
    if (group == wem::kInvalidIndex)
        args.Fail("No group is called '" + name + "'; group_list lists them.");
    return group;
}

json::Value GroupSummary(const EditSession& session, u32 group) {
    const wem::NodeTree& tree = *session.Nodes();
    const NodeViewOptions& view = session.View();
    const std::vector<u32> members = GroupMembers(tree, group);
    json::Value out = json::Value::object();
    out.set("name", Str(tree.groups[group].name));
    out.set("members", HandleList(session, HandleKind::Node, members));
    out.set("hidden", Str(ShareName(ShareOf(view.hidden, members))));
    out.set("frozen", Str(ShareName(ShareOf(view.frozen, members))));
    out.set("see_through", Str(ShareName(ShareOf(view.seeThrough, members))));
    return out;
}

CommandResult GroupList(CommandContext& context, const json::Value&) {
    const EditSession& session = context.session;
    const wem::NodeTree& tree = *session.Nodes();
    json::Value groups = json::Value::array();
    for (u32 group = 0; group < tree.groups.size(); ++group)
        groups.push(GroupSummary(session, group));
    CommandResult result;
    result.text = std::to_string(tree.groups.size()) + " group(s).";
    result.data.set("groups", std::move(groups));
    return result;
}

CommandResult GroupCreate(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    const std::string name = args.String("name");
    if (!args.Ok())
        return args.Failed();
    u32 made = wem::kInvalidIndex;
    NodeGroupEdit edit = MakeGroup(*session.Nodes(), nodes, name, &made);
    if (edit.empty() || made == wem::kInvalidIndex)
        return CommandResult::Fail("No group was made: name at least one node.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = GroupSummary(session, made);
    result.text = "Grouped " + std::to_string(nodes.size()) + " node(s) as '" + session.Nodes()->groups[made].name + "'.";
    return result;
}

CommandResult GroupRename(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 group = GroupArg(*session.Nodes(), args, "group");
    const std::string name = args.String("name");
    if (!args.Ok())
        return args.Failed();
    if (name.empty())
        return CommandResult::Fail("name is empty; a group needs one.");
    const std::string old = session.Nodes()->groups[group].name;
    NodeGroupEdit edit = RenameGroup(*session.Nodes(), group, name);
    if (edit.empty())
        return CommandResult::Fail("'" + old + "' is already called that.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = GroupSummary(session, group);
    result.text = "Renamed '" + old + "' to '" + session.Nodes()->groups[group].name + "'.";
    return result;
}

CommandResult GroupAttach(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 group = GroupArg(*session.Nodes(), args, "group");
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    NodeGroupEdit edit = AttachToGroup(*session.Nodes(), nodes, group);
    if (edit.empty())
        return CommandResult::Fail("Those nodes are already in that group.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = GroupSummary(session, group);
    result.text = "Attached " + std::to_string(nodes.size()) + " node(s) to '" + session.Nodes()->groups[group].name +
                  "'; a node in another group left it.";
    return result;
}

CommandResult GroupDetach(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    NodeGroupEdit edit = DetachFromGroup(*session.Nodes(), nodes);
    if (edit.empty())
        return CommandResult::Fail("None of those nodes is in a group.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Detached the node(s) from their groups; a group left empty stays until it is ungrouped.";
    return result;
}

CommandResult GroupUngroup(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 group = GroupArg(*session.Nodes(), args, "group");
    if (!args.Ok())
        return args.Failed();
    const std::string name = session.Nodes()->groups[group].name;
    session.Commit(Ungroup(*session.Nodes(), group));
    CommandResult result;
    result.text = "Ungrouped '" + name + "'; its nodes are in no group.";
    return result;
}

CommandResult GroupDisplay(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 group = GroupArg(*session.Nodes(), args, "group");
    if (!args.Ok())
        return args.Failed();
    if (!args.Has("hidden") && !args.Has("frozen") && !args.Has("see_through"))
        return CommandResult::Fail("Set at least one of hidden, frozen and see_through.");
    const wem::NodeTree& tree = *session.Nodes();
    // View state, as the tab's boxes write it: one undo step, never saved.
    session.SetSelectionAsStep([&] {
        NodeViewOptions& view = session.View();
        if (args.Has("hidden"))
            SetGroupHidden(tree, group, args.Bool("hidden", false), view, session.Selection());
        if (args.Has("frozen"))
            SetGroupFrozen(tree, group, args.Bool("frozen", false), view, session.Selection());
        if (args.Has("see_through"))
            SetGroupSeeThrough(tree, group, args.Bool("see_through", false), view);
    });
    CommandResult result;
    result.data = GroupSummary(session, group);
    result.text = "Set how '" + tree.groups[group].name + "' is shown; hiding or freezing it deselected its nodes.";
    return result;
}

} // namespace

void RegisterGroupCommands(CommandRegistry& r) {
    r.Add("group_list", "List the model's node groups (3ds Max's groups): each one's name, its nodes, and whether "
                        "they are hidden, frozen and seen through (none, some or all).",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false}, GroupList);
    r.Add("group_create", "Group nodes under a name, made unique (Group001 when omitted). A node is in one group at "
                          "most: one in another group leaves it.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "name":{"type":"string"}},"required":["nodes"],"additionalProperties":false})",
          {}, GroupCreate);
    r.Add("group_rename", "Rename a group; the name is made unique among the others.",
          R"({"type":"object","properties":{"group":{"type":"string"},"name":{"type":"string"}},
            "required":["group","name"],"additionalProperties":false})",
          {false, false, true, false}, GroupRename);
    r.Add("group_attach", "Add nodes to a group; one in another group leaves it.",
          R"({"type":"object","properties":{"group":{"type":"string"},
            "nodes":{"description":"A node handle or a list."}},"required":["group","nodes"],"additionalProperties":false})",
          {false, false, true, false}, GroupAttach);
    r.Add("group_detach", "Take nodes out of whatever group they are in. A group left empty stays.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."}},
            "required":["nodes"],"additionalProperties":false})",
          {false, false, true, false}, GroupDetach);
    r.Add("group_ungroup", "Take a group away; its nodes stay, in no group.",
          R"({"type":"object","properties":{"group":{"type":"string"}},"required":["group"],"additionalProperties":false})",
          {false, true, false, false}, GroupUngroup);
    r.Add("group_display", "Hide, freeze or see through a group's nodes, or undo any of these, as one. View state as "
                           "the wheel's Hide is: one undo step, not saved. Hiding or freezing deselects them.",
          R"({"type":"object","properties":{"group":{"type":"string"},"hidden":{"type":"boolean"},
            "frozen":{"type":"boolean"},"see_through":{"type":"boolean"}},
            "required":["group"],"additionalProperties":false})",
          {false, false, true, false}, GroupDisplay);
}

} // namespace whiteout::flakes::edit::commands

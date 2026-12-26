#include "edit/node_commands.h"

#include "edit/node_emphasis.h" // kMaxHierarchyRadius, which the setter clamps to
#include "edit/node_group_edits.h"
#include "edit/node_limbs.h"

#include <algorithm>

namespace whiteout::flakes::edit {

NodeKindGroup GroupOf(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Bone:
        return NodeKindGroup::Bones;
    case wem::NodeKind::Helper:
        return NodeKindGroup::Helpers;
    case wem::NodeKind::Attachment:
        return NodeKindGroup::Attachments;
    case wem::NodeKind::Light:
        return NodeKindGroup::Lights;
    case wem::NodeKind::Camera:
        return NodeKindGroup::Cameras;
    case wem::NodeKind::ParticleEmitter:
    case wem::NodeKind::RibbonEmitter:
    case wem::NodeKind::Wc3ParticleEmitter1:
    case wem::NodeKind::Wc3ParticleEmitter2:
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Wc3CornEmitter:
    case wem::NodeKind::Sc2ParticleEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
    case wem::NodeKind::M2ParticleEmitter:
    case wem::NodeKind::M2RibbonEmitter:
    // What a force field pushes and a warp bends are the emitters' particles,
    // and a projector casts an effect of its own.
    case wem::NodeKind::ForceField:
    case wem::NodeKind::VertexWarp:
    case wem::NodeKind::Projector:
        return NodeKindGroup::Emitters;
    case wem::NodeKind::Event:
    // The other thing the game plays on the model by name: its lip sync.
    case wem::NodeKind::Wc3FaceFx:
        return NodeKindGroup::Events;
    case wem::NodeKind::CollisionShape:
        return NodeKindGroup::Collision;
    case wem::NodeKind::Count:
        break;
    }
    // A kind added to WEM without a row here shows and picks like a helper,
    // which is the harmless answer: it is drawn and can be turned off.
    return NodeKindGroup::Helpers;
}

bool GroupShown(const NodeViewOptions& view, NodeKindGroup group) {
    switch (group) {
    case NodeKindGroup::Bones:
        return view.showBones;
    case NodeKindGroup::Helpers:
        return view.showHelpers;
    case NodeKindGroup::Attachments:
        return view.showAttachments;
    case NodeKindGroup::Lights:
        return view.showLights;
    case NodeKindGroup::Cameras:
        return view.showCameras;
    case NodeKindGroup::Emitters:
        return view.showEmitters;
    case NodeKindGroup::Events:
        return view.showEvents;
    case NodeKindGroup::Collision:
        return view.showCollision;
    case NodeKindGroup::Count:
        break;
    }
    return true;
}

void SetGroupShown(NodeViewOptions& view, NodeKindGroup group, bool shown) {
    switch (group) {
    case NodeKindGroup::Bones:
        view.showBones = shown;
        return;
    case NodeKindGroup::Helpers:
        view.showHelpers = shown;
        return;
    case NodeKindGroup::Attachments:
        view.showAttachments = shown;
        return;
    case NodeKindGroup::Lights:
        view.showLights = shown;
        return;
    case NodeKindGroup::Cameras:
        view.showCameras = shown;
        return;
    case NodeKindGroup::Emitters:
        view.showEmitters = shown;
        return;
    case NodeKindGroup::Events:
        view.showEvents = shown;
        return;
    case NodeKindGroup::Collision:
        view.showCollision = shown;
        return;
    case NodeKindGroup::Count:
        return;
    }
}

bool KindVisible(const NodeViewOptions& view, wem::NodeKind kind) {
    return GroupShown(view, GroupOf(kind));
}

bool Selectable(const wem::NodeTree& tree, const NodeViewOptions& view, u32 node) {
    return node < tree.size() && KindVisible(view, tree.nodes[node].kind) &&
           !view.hidden.Contains(node) && !view.frozen.Contains(node);
}

std::vector<u32> SelectableNodes(const wem::NodeTree& tree, const NodeViewOptions& view) {
    std::vector<u32> nodes;
    nodes.reserve(tree.size());
    for (u32 i = 0; i < tree.size(); ++i)
        if (Selectable(tree, view, i))
            nodes.push_back(i);
    return nodes;
}

// ---- Making a selection -----------------------------------------------------

namespace {

/// Put the primary back where it was. `Add` on a node already in the set costs
/// nothing but moves the primary to it, which is exactly what is wanted; a
/// primary that is no longer selectable is left to whatever the add chose.
void KeepPrimary(NodeSelection& selection, u32 primary) {
    if (primary != wem::kInvalidNode && selection.Contains(primary))
        selection.Add(primary);
}

} // namespace

void SelectAll(const wem::NodeTree& tree, const NodeViewOptions& view, NodeSelection& selection) {
    selection.SetAll(SelectableNodes(tree, view));
}

void SelectNone(NodeSelection& selection) {
    selection.Clear();
}

void SelectInverse(const wem::NodeTree& tree, const NodeViewOptions& view,
                   NodeSelection& selection) {
    std::vector<u32> flipped;
    for (const u32 node : SelectableNodes(tree, view))
        if (!selection.Contains(node))
            flipped.push_back(node);
    selection.SetAll(flipped);
}

void SelectSubtree(const wem::NodeTree& tree, const NodeViewOptions& view,
                   NodeSelection& selection) {
    const u32 primary = selection.Primary();
    std::vector<u32> under;
    for (const u32 root : selection.Nodes())
        for (const u32 node : tree.subtree(root))
            if (Selectable(tree, view, node))
                under.push_back(node);
    selection.AddAll(under);
    KeepPrimary(selection, primary);
}

std::vector<u32> NodeBranch(const wem::NodeTree& tree, const NodeViewOptions& view, u32 clicked) {
    std::vector<u32> branch;
    if (clicked < tree.size())
        for (const u32 node : tree.subtree(clicked))
            if (Selectable(tree, view, node))
                branch.push_back(node);
    return branch;
}

std::vector<u32> NodeChain(const wem::NodeTree& tree, const NodeViewOptions& view, const NodeSelection& selection,
                           u32 clicked) {
    if (clicked >= tree.size())
        return {};
    // How far above the clicked node each of its ancestors is.
    std::vector<u32> above(tree.size(), wem::kInvalidNode);
    u32 steps = 0;
    for (u32 node = clicked; node < tree.size() && above[node] == wem::kInvalidNode; node = tree.nodes[node].parent)
        above[node] = steps++;
    u32 start = wem::kInvalidNode;
    u32 shared = wem::kInvalidNode;
    u32 best = wem::kInvalidNode;
    for (const u32 from : selection.Nodes()) {
        u32 climbed = 0;
        u32 node = from;
        while (node < tree.size() && above[node] == wem::kInvalidNode && climbed <= tree.size()) {
            node = tree.nodes[node].parent;
            ++climbed;
        }
        if (node >= tree.size() || above[node] == wem::kInvalidNode)
            continue;
        const u32 length = climbed + above[node];
        if (length < best || (length == best && from == selection.Primary())) {
            best = length;
            start = from;
            shared = node;
        }
    }
    if (start == wem::kInvalidNode)
        return {clicked};
    std::vector<u32> chain;
    for (u32 node = start; node != shared; node = tree.nodes[node].parent)
        chain.push_back(node);
    std::vector<u32> down;
    for (u32 node = clicked; node != shared; node = tree.nodes[node].parent)
        down.push_back(node);
    chain.push_back(shared);
    chain.insert(chain.end(), down.rbegin(), down.rend());
    std::erase_if(chain, [&](u32 node) { return node != clicked && !Selectable(tree, view, node); });
    return chain;
}

void SelectByKind(const wem::NodeTree& tree, const NodeViewOptions& view, NodeKindGroup group,
                  NodeSelection& selection) {
    std::vector<u32> nodes;
    for (const u32 node : SelectableNodes(tree, view))
        if (GroupOf(tree.nodes[node].kind) == group)
            nodes.push_back(node);
    selection.SetAll(nodes);
}

void ExpandChain(const wem::NodeTree& tree, const NodeViewOptions& view, NodeSelection& selection) {
    const u32 primary = selection.Primary();
    std::vector<u32> added;
    for (const u32 start : selection.Nodes()) {
        u32 node = start;
        for (;;) {
            const u32 parent = node < tree.size() ? tree.nodes[node].parent : wem::kInvalidNode;
            if (parent >= tree.size())
                break; // the root
            // It branches: which way up is a question, not an answer. Limbs
            // only — an attachment riding the joint is not a second way up.
            if (BranchesAway(tree, parent, node))
                break;
            if (selection.Contains(parent) || !Selectable(tree, view, parent))
                break;
            added.push_back(parent);
            node = parent;
        }
    }
    selection.AddAll(added);
    KeepPrimary(selection, primary);
}

namespace {

/// @p node's row in the tree: its parent's children, or the roots when it has
/// none. The two cases differ only in where the list comes from, so a sibling
/// walk should not have to know which one it is in.
wem::NodeRange SiblingsOf(const wem::NodeTree& tree, u32 node) {
    const u32 parent = tree.nodes[node].parent;
    return parent < tree.size() ? tree.children(parent) : tree.roots();
}

} // namespace

void PickWalk(const wem::NodeTree& tree, const NodeViewOptions& view, WalkDirection direction,
              bool extend, NodeSelection& selection) {
    const u32 from = selection.Primary();
    if (from >= tree.size())
        return;

    u32 landed = wem::kInvalidNode;
    switch (direction) {
    case WalkDirection::Parent:
        for (u32 up = tree.nodes[from].parent; up < tree.size(); up = tree.nodes[up].parent)
            if (Selectable(tree, view, up)) {
                landed = up;
                break;
            }
        break;
    case WalkDirection::Child: {
        const wem::NodeRange under = tree.subtree(from);
        for (usize i = 1; i < under.size(); ++i)
            if (Selectable(tree, view, under[i])) {
                landed = under[i];
                break;
            }
        break;
    }
    case WalkDirection::PreviousSibling:
    case WalkDirection::NextSibling: {
        const wem::NodeRange row = SiblingsOf(tree, from);
        usize at = 0;
        while (at < row.size() && row[at] != from)
            ++at;
        if (at == row.size())
            break;
        const i64 step = direction == WalkDirection::NextSibling ? 1 : -1;
        const i64 end = static_cast<i64>(row.size());
        for (i64 i = static_cast<i64>(at) + step; i >= 0 && i < end; i += step)
            if (Selectable(tree, view, row[static_cast<usize>(i)])) {
                landed = row[static_cast<usize>(i)];
                break;
            }
        break;
    }
    }

    if (landed >= tree.size())
        return;
    // Either way the hop becomes the primary, which is what makes the next one
    // carry on from here rather than from wherever the walk started.
    if (extend)
        selection.Add(landed);
    else
        selection.Set(landed);
}

// ---- The view's own sets ----------------------------------------------------

void HideSelected(NodeViewOptions& view, NodeSelection& selection) {
    if (selection.Empty())
        return;
    view.hidden.AddAll(selection.Nodes());
    selection.Clear();
}

void IsolateSelected(const wem::NodeTree& tree, NodeViewOptions& view,
                     const NodeSelection& selection) {
    if (selection.Empty())
        return;
    std::vector<u32> hidden;
    hidden.reserve(tree.size());
    for (u32 i = 0; i < tree.size(); ++i)
        if (!selection.Contains(i))
            hidden.push_back(i);
    view.hidden.SetAll(hidden);
}

void UnhideAll(NodeViewOptions& view) {
    view.hidden.Clear();
}

void FreezeSelected(NodeViewOptions& view, NodeSelection& selection) {
    if (selection.Empty())
        return;
    view.frozen.AddAll(selection.Nodes());
    selection.Clear();
}

void UnfreezeAll(NodeViewOptions& view) {
    view.frozen.Clear();
}

void ToggleSeeThrough(NodeViewOptions& view, const NodeSelection& selection) {
    if (selection.Empty())
        return;
    if (SelectionSeeThrough(view, selection))
        for (const u32 node : selection.Nodes())
            view.seeThrough.Remove(node);
    else
        view.seeThrough.AddAll(selection.Nodes());
}

bool SelectionSeeThrough(const NodeViewOptions& view, const NodeSelection& selection) {
    return !selection.Empty() && ShareOf(view.seeThrough, selection.Nodes()) == GroupShare::All;
}

void ClearSeeThrough(NodeViewOptions& view) {
    view.seeThrough.Clear();
}

GroupShare ShareOf(const IndexSelection& set, const std::vector<u32>& members) {
    const usize held = static_cast<usize>(
        std::count_if(members.begin(), members.end(), [&](u32 node) { return set.Contains(node); }));
    return held == 0 ? GroupShare::None : held == members.size() ? GroupShare::All : GroupShare::Some;
}

namespace {

/// @p group's members into @p set when @p on, out of it when not.
void WriteMembers(const wem::NodeTree& tree, u32 group, bool on, IndexSelection& set) {
    const std::vector<u32> members = GroupMembers(tree, group);
    if (on)
        set.AddAll(members);
    else
        for (const u32 node : members)
            set.Remove(node);
}

/// What Hide and Freeze do to the selection, for the members only.
void Deselect(const wem::NodeTree& tree, u32 group, NodeSelection& selection) {
    for (const u32 node : GroupMembers(tree, group))
        selection.Remove(node);
}

} // namespace

void SetGroupHidden(const wem::NodeTree& tree, u32 group, bool hidden, NodeViewOptions& view,
                    NodeSelection& selection) {
    WriteMembers(tree, group, hidden, view.hidden);
    if (hidden)
        Deselect(tree, group, selection);
}

void SetGroupFrozen(const wem::NodeTree& tree, u32 group, bool frozen, NodeViewOptions& view,
                    NodeSelection& selection) {
    WriteMembers(tree, group, frozen, view.frozen);
    if (frozen)
        Deselect(tree, group, selection);
}

void SetGroupSeeThrough(const wem::NodeTree& tree, u32 group, bool on, NodeViewOptions& view) {
    WriteMembers(tree, group, on, view.seeThrough);
}

void SelectGroup(const wem::NodeTree& tree, const NodeViewOptions& view, u32 group,
                 NodeSelection& selection) {
    std::vector<u32> members = GroupMembers(tree, group);
    std::erase_if(members, [&](u32 node) { return !Selectable(tree, view, node); });
    selection.SetAll(members);
}

void SetSkeletonDepth(NodeViewOptions& view, SkeletonDepth depth) {
    view.depth = depth;
}

void CycleDepth(NodeViewOptions& view) {
    switch (view.depth) {
    case SkeletonDepth::Occlude:
        view.depth = SkeletonDepth::Ghost;
        return;
    case SkeletonDepth::Ghost:
        view.depth = SkeletonDepth::Always;
        return;
    case SkeletonDepth::Always:
        view.depth = SkeletonDepth::Occlude;
        return;
    }
}

void SetNodeDetail(NodeViewOptions& view, NodeDetail detail) {
    view.detail = detail;
}

void SetHierarchyRadius(NodeViewOptions& view, u32 hops) {
    view.hierarchyRadius = static_cast<u8>(std::min<u32>(hops, kMaxHierarchyRadius));
}

void SetDimUnrelated(NodeViewOptions& view, bool dim) {
    view.dimUnrelated = dim;
}

void SetIsolateFocus(NodeViewOptions& view, bool isolate) {
    view.isolateFocus = isolate;
}

void SetMotionTrail(NodeViewOptions& view, bool on) {
    view.motionTrail = on;
}

void SetGhostPoses(NodeViewOptions& view, u32 count) {
    view.ghostPoses = static_cast<u8>(std::min<u32>(count, kMaxGhostPoses));
}

void SetGhostEvery(NodeViewOptions& view, u32 steps) {
    view.ghostEvery = static_cast<u8>(std::min<u32>(steps, kMaxGhostEvery));
}

void SetGhostStyle(NodeViewOptions& view, GhostStyle style) {
    view.ghostStyle = style;
}

void SetChannelPips(NodeViewOptions& view, bool on) {
    view.channelPips = on;
}

void SetKeyedRing(NodeViewOptions& view, bool on) {
    view.keyedRing = on;
}

} // namespace whiteout::flakes::edit

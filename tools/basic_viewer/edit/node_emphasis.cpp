#include "edit/node_emphasis.h"

#include <algorithm>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

void ComputeEmphasis(const wem::NodeTree& tree, const NodeSelection& selection, u32 hovered,
                     const NodeViewOptions& view, std::vector<NodeEmphasis>* out) {
    if (!out)
        return;
    const u32 count = tree.size();
    out->assign(count, NodeEmphasis::Rest);
    if (count == 0)
        return;

    const u32 radius = std::min<u32>(view.hierarchyRadius, kMaxHierarchyRadius);

    // Breadth-first over BOTH edges at once, so the hop count is real tree
    // distance: a parent is one, a sibling is two (up, then down). Walking
    // children alone would make a selected wrist's own elbow as far away as the
    // other arm's.
    //
    // Only a Rest node is ever claimed, which is what makes this shortest
    // distance rather than last-writer-wins — and what makes the hover pass
    // below incapable of taking anything away.
    const auto spread = [&](std::vector<u32> frontier) {
        std::vector<u32> next;
        for (u32 hop = 0; hop < radius && !frontier.empty(); ++hop) {
            next.clear();
            for (const u32 node : frontier) {
                const auto reach = [&](u32 other) {
                    if (other >= count || (*out)[other] != NodeEmphasis::Rest)
                        return;
                    (*out)[other] = NodeEmphasis::Near;
                    next.push_back(other);
                };
                reach(tree.nodes[node].parent);
                for (const u32 child : tree.children(node))
                    reach(child);
            }
            frontier.swap(next);
        }
    };

    // A frozen node is not pickable (EDIT_MODE_WHEEL_PLAN.md §3.2), so it
    // cannot be hovered — but a selection made before the freeze outlives it,
    // and a rig lit at a bone nothing can move is a rig pointing at a dead end.
    std::vector<u32> chosen;
    for (const u32 node : selection.Nodes()) {
        if (node >= count || view.frozen.Contains(node))
            continue;
        NodeEmphasis& tier = (*out)[node];
        if (tier == NodeEmphasis::Focus)
            continue;
        tier = NodeEmphasis::Focus;
        chosen.push_back(node);
    }

    if (chosen.empty())
        out->assign(count, NodeEmphasis::Near);
    else
        spread(chosen);

    // Hover is a SECOND pass, and it only ever promotes.
    //
    // Folding the pointer in with the selection looks equivalent and is not:
    // with a hover there is always a focused node, so the "nothing chosen,
    // everything Near" rule stops firing and the whole rig drops to Rest the
    // moment the pointer crosses a bone. Every collider in the model would
    // collapse to a pivot and spring back as the mouse moved — a far louder
    // flicker than the one §5 was written to prevent. Hovering lights a
    // neighbourhood up; it does not put the rest of the model away.
    if (hovered < count && !view.frozen.Contains(hovered)) {
        (*out)[hovered] = NodeEmphasis::Focus;
        spread({hovered});
    }

    // `dimUnrelated` off says the far half of the rig should read like the near
    // half, so there is simply no Rest tier to hand out — every reader below
    // gets the answer without learning the option exists.
    //
    // Isolate is the exception, and it has to be: it removes exactly the Rest
    // tier, so collapsing under it would leave the key doing nothing at all.
    // Asked to stop dimming and to hide, hiding wins — it is the one the user
    // is holding a key down for.
    if (!view.dimUnrelated && !view.isolateFocus)
        for (NodeEmphasis& tier : *out)
            if (tier == NodeEmphasis::Rest)
                tier = NodeEmphasis::Near;
}

} // namespace whiteout::flakes::edit

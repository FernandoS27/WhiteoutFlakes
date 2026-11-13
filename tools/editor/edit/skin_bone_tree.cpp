#include "edit/skin_bone_tree.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

namespace {

bool Contains(std::span<const u32> set, u32 node) {
    return std::find(set.begin(), set.end(), node) != set.end();
}

/// @p name holds @p filter, ignoring case (ASCII: bone names are).
bool Matches(const std::string& name, std::string_view filter) {
    if (filter.empty())
        return true;
    const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    const auto at = std::search(name.begin(), name.end(), filter.begin(), filter.end(),
                                [&](char a, char b) { return lower(a) == lower(b); });
    return at != name.end();
}

/// Per node, its children in index order: the order the Nodes list shows
/// them, since parents precede children in every tree (`NodeTree`).
std::vector<std::vector<u32>> ChildrenOf(const wem::NodeTree& tree) {
    std::vector<std::vector<u32>> children(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 parent = tree.nodes[n].parent;
        if (parent < tree.size())
            children[parent].push_back(n);
    }
    return children;
}

bool IsBone(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() && tree.nodes[node].kind == wem::NodeKind::Bone;
}

/// The nearest Bone above @p node, or kInvalidNode.
u32 BoneParent(const wem::NodeTree& tree, u32 node) {
    u32 at = node < tree.size() ? tree.nodes[node].parent : wem::kInvalidNode;
    while (at < tree.size() && !IsBone(tree, at))
        at = tree.nodes[at].parent;
    return at < tree.size() ? at : wem::kInvalidNode;
}

/// The Bones whose nearest Bone above is @p parent (kInvalidNode: the roots),
/// in the order the tree lists them: a preorder walk down from @p parent that
/// stops at the first Bone on every path, so a bone hanging from a helper sits
/// where the helper does.
std::vector<u32> BoneChildren(const wem::NodeTree& tree, u32 parent) {
    const std::vector<std::vector<u32>> children = ChildrenOf(tree);
    std::vector<u32> stack;
    if (parent < tree.size()) {
        stack.assign(children[parent].rbegin(), children[parent].rend());
    } else {
        for (u32 n = tree.size(); n-- > 0;)
            if (tree.nodes[n].parent >= tree.size())
                stack.push_back(n);
    }
    std::vector<u32> out;
    while (!stack.empty()) {
        const u32 node = stack.back();
        stack.pop_back();
        if (IsBone(tree, node)) {
            out.push_back(node);
            continue;
        }
        stack.insert(stack.end(), children[node].rbegin(), children[node].rend());
    }
    return out;
}

} // namespace

bool TakesWeight(const wem::NodeTree& tree, u32 node, std::span<const u32> pointsPerBone) {
    if (IsBone(tree, node))
        return true;
    return node < pointsPerBone.size() && pointsPerBone[node] != 0;
}

std::vector<BoneRow> BuildBoneRows(const wem::NodeTree& tree, std::span<const u32> pointsPerBone,
                                   const BoneTreeOptions& options) {
    const u32 count = tree.size();
    const auto points = [&](u32 node) { return node < pointsPerBone.size() ? pointsPerBone[node] : 0u; };
    // The rows in their own right: they take weight, pass Used, the filter and
    // the `only` set.
    std::vector<u8> own(count, 0);
    for (u32 n = 0; n < count; ++n) {
        if (!TakesWeight(tree, n, pointsPerBone))
            continue;
        if (n < options.absent.size() && options.absent[n] != 0)
            continue;
        if (options.usedOnly && points(n) == 0)
            continue;
        if (!options.only.empty() && !Contains(options.only, n))
            continue;
        if (!Matches(tree.nodes[n].name, options.filter))
            continue;
        own[n] = 1;
    }

    std::vector<BoneRow> rows;
    if (options.order != BoneOrder::Tree) {
        for (u32 n = 0; n < count; ++n)
            if (own[n] != 0)
                rows.push_back(BoneRow{n, 0, false, false});
        if (options.order == BoneOrder::Name) {
            std::stable_sort(rows.begin(), rows.end(), [&](const BoneRow& a, const BoneRow& b) {
                const std::string& x = tree.nodes[a.node].name;
                const std::string& y = tree.nodes[b.node].name;
                return std::lexicographical_compare(x.begin(), x.end(), y.begin(), y.end(), [](char p, char q) {
                    return std::tolower(static_cast<unsigned char>(p)) < std::tolower(static_cast<unsigned char>(q));
                });
            });
        } else {
            std::stable_sort(rows.begin(), rows.end(),
                             [&](const BoneRow& a, const BoneRow& b) { return points(a.node) > points(b.node); });
        }
        return rows;
    }

    // The tree: every row's ancestors come along as the path, so no row is
    // ever shown out of its place.
    std::vector<u8> shown = own;
    for (u32 n = 0; n < count; ++n) {
        if (own[n] == 0)
            continue;
        for (u32 at = tree.nodes[n].parent; at < count && shown[at] == 0; at = tree.nodes[at].parent)
            shown[at] = 1;
    }
    const std::vector<std::vector<u32>> children = ChildrenOf(tree);
    // A filter unfolds everything: a match hidden under a fold is a match the
    // user cannot see.
    const bool unfold = !options.filter.empty();
    const auto folded = [&](u32 node) {
        return !unfold && node < options.folded.size() && options.folded[node] != 0;
    };
    // Preorder, iteratively: a rig can be deep, and a stack of frames per bone
    // is a stack nobody sized.
    struct Frame {
        u32 node;
        u8 depth;
    };
    std::vector<Frame> stack;
    for (u32 n = count; n-- > 0;)
        if (tree.nodes[n].parent >= count && shown[n] != 0)
            stack.push_back(Frame{n, 0});
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();
        bool branch = false;
        for (const u32 child : children[frame.node])
            branch = branch || shown[child] != 0;
        rows.push_back(BoneRow{frame.node, frame.depth, own[frame.node] == 0, branch});
        if (folded(frame.node))
            continue;
        const std::vector<u32>& under = children[frame.node];
        for (auto it = under.rbegin(); it != under.rend(); ++it)
            if (shown[*it] != 0)
                stack.push_back(Frame{*it, static_cast<u8>(std::min<u32>(frame.depth + 1u, 255u))});
    }
    return rows;
}

void RevealBone(const wem::NodeTree& tree, u32 bone, std::vector<u8>& folded) {
    if (folded.size() < tree.size())
        folded.resize(tree.size(), 0);
    if (bone >= tree.size())
        return;
    for (u32 at = tree.nodes[bone].parent; at < tree.size(); at = tree.nodes[at].parent)
        folded[at] = 0;
}

u32 ParentBone(const wem::NodeTree& tree, u32 node) {
    return BoneParent(tree, node);
}

std::vector<u32> ChildBones(const wem::NodeTree& tree, u32 bone) {
    return bone < tree.size() ? BoneChildren(tree, bone) : std::vector<u32>{};
}

u32 WalkBone(const wem::NodeTree& tree, u32 bone, BoneStep step) {
    if (!IsBone(tree, bone)) {
        const std::vector<u32> roots = BoneChildren(tree, wem::kInvalidNode);
        return roots.empty() ? bone : roots.front();
    }
    switch (step) {
    case BoneStep::Parent: {
        const u32 parent = BoneParent(tree, bone);
        return parent != wem::kInvalidNode ? parent : bone;
    }
    case BoneStep::Child: {
        const std::vector<u32> under = BoneChildren(tree, bone);
        return under.empty() ? bone : under.front();
    }
    case BoneStep::Previous:
    case BoneStep::Next: {
        const std::vector<u32> siblings = BoneChildren(tree, BoneParent(tree, bone));
        const auto at = std::find(siblings.begin(), siblings.end(), bone);
        if (at == siblings.end())
            return bone;
        if (step == BoneStep::Previous)
            return at == siblings.begin() ? bone : *(at - 1);
        return at + 1 == siblings.end() ? bone : *(at + 1);
    }
    }
    return bone;
}

} // namespace whiteout::flakes::edit

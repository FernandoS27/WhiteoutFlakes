//===----------------------------------------------------------------------===//
// snowball/aabb_tree.h -- one broadphase tree: a fattened-AABB dynamic tree.
//
// Modern Domino's dmDynamicTree, and its *exact* topology is contract: the node table after a
// given sequence of operations is pinned, and so is the order a query visits leaves in, which
// callers observe through pair creation order and world-query result order. Four rules make
// the topology, and "improving" any of them is a contract break rather than a cleanup:
//
//   * **Insertion descends by surface-area cost**, stopping where a new parent is cheapest; a
//     child whose box already contains the leaf costs nothing, and when both do the nearer
//     centre wins.
//   * **Balancing is by tree rotation**, not AVL height difference: at each ancestor the
//     rotation (of up to four) that most reduces child surface area is applied, subject to a
//     height guard. Removal refits and does not rebalance.
//   * **The tree keeps optimising between steps.** `Optimize` walks a cursor over the node
//     array, rotating and shuffling grandchildren a few nodes per call, so a tree that is left
//     alone still changes shape step after step.
//   * **Queries walk depth-first, second child first.**
//
// Surface area is `2(x(z + y) + zy)`, evaluated in exactly that order: the costs compare
// against each other, and a reassociated area moves which branch a tie takes.
//===----------------------------------------------------------------------===//
#pragma once


#include "snowball/common_types.h"
#include "snowball/transform.h"
#include "snowball/alloc.h"

namespace snowball {

inline constexpr i32 kNullNode = -1;

struct TreeNode {
    Aabb aabb{};
    u64 userData{0};
    i32 parent{kNullNode};   ///< doubles as the free-list link while this node is unused
    i32 child1{kNullNode};
    i32 child2{kNullNode};
    i32 height{-1};          ///< 0 at a leaf, -1 while free

    bool IsLeaf() const { return height == 0; }
};

class AabbTree {
public:
    /// @brief Insert a proxy fattened by `margin` on every side. Returns the node index, or -1
    /// if the AABB is inverted or non-finite on any axis.
    i32 CreateProxy(const Aabb& aabb, f32 margin, u64 userData = 0);

    void DestroyProxy(i32 proxy);

    /// @brief Re-fit a proxy whose shape has moved. Returns true if it was re-inserted.
    ///
    /// Nothing happens while the tight box stays inside the fat one *and* the fat one has not
    /// grown more than four margins past it on any side; either failing re-inserts the proxy
    /// at the tight box plus one margin.
    bool MoveProxy(i32 proxy, const Aabb& aabb, f32 margin);

    /// @brief `iterations` steps of the incremental optimiser, advancing its cursor.
    void Optimize(i32 iterations);

    /// @brief Call `visit(node)` for every leaf whose fat AABB overlaps `aabb`, depth-first
    /// with the second child first.
    template <typename Visitor>
    void Query(const Aabb& aabb, Visitor&& visit) const;

    const Aabb& ProxyAabb(i32 proxy) const { return nodes_[static_cast<usize>(proxy)].aabb; }
    u64 UserData(i32 proxy) const { return nodes_[static_cast<usize>(proxy)].userData; }

    i32 ProxyCount() const { return proxyCount_; }
    i32 Root() const { return root_; }

    /// The node array up to its capacity, free slots included -- tests compare it node for
    /// node.
    const Vector<TreeNode>& Nodes() const { return nodes_; }

private:
    i32 AllocateNode();
    void FreeNode(i32 node);
    void InsertLeaf(i32 leaf);
    void RemoveLeaf(i32 leaf);
    void Balance(i32 index);
    void Shuffle(i32 index);
    void Refit(i32 index);

    Vector<TreeNode> nodes_;
    i32 nodeCount_{0};
    i32 root_{kNullNode};
    i32 freeList_{kNullNode};
    i32 proxyCount_{0};
    i32 path_{0};  ///< the optimiser's cursor
};

bool Overlaps(const Aabb& a, const Aabb& b);

template <typename Visitor>
void AabbTree::Query(const Aabb& aabb, Visitor&& visit) const {
    if (root_ == kNullNode) {
        return;
    }
    Vector<i32> stack;
    stack.reserve(64);
    stack.push_back(root_);
    while (!stack.empty()) {
        const i32 index = stack.back();
        stack.pop_back();
        const TreeNode& node = nodes_[static_cast<usize>(index)];
        if (!Overlaps(node.aabb, aabb)) {
            continue;
        }
        if (node.IsLeaf()) {
            visit(index);
        } else {
            stack.push_back(node.child1);
            stack.push_back(node.child2);
        }
    }
}

}  // namespace snowball

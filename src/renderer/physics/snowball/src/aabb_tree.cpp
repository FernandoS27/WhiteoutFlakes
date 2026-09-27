#include "snowball/aabb_tree.h"

#include <algorithm>
#include <cmath>

namespace snowball {
namespace {

bool Finite(const Vec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// Half the surface area, `x(z + y) + zy`, in the order the engine evaluates it; callers
/// double it with a self-add, as the engine does.
f32 HalfArea(const Vec4& lower, const Vec4& upper) {
    const Vec4 e = upper - lower;
    return e.x * (e.z + e.y) + e.z * e.y;
}

f32 Area(const Vec4& lower, const Vec4& upper) {
    const f32 half = HalfArea(lower, upper);
    return half + half;
}

Vec4 Min3(const Vec4& a, const Vec4& b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z), std::min(a.w, b.w)};
}

Vec4 Max3(const Vec4& a, const Vec4& b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z), std::max(a.w, b.w)};
}

bool Contains(const Aabb& outer, const Vec4& lower, const Vec4& upper) {
    return outer.lower.x <= lower.x && outer.lower.y <= lower.y && outer.lower.z <= lower.z &&
           upper.x <= outer.upper.x && upper.y <= outer.upper.y && upper.z <= outer.upper.z;
}

constexpr i32 kFreeChild = 111111111;  // what a free node's child slots hold

}  // namespace

bool Overlaps(const Aabb& a, const Aabb& b) {
    return !(b.lower.x > a.upper.x || b.upper.x < a.lower.x || b.lower.y > a.upper.y ||
             b.upper.y < a.lower.y || b.lower.z > a.upper.z || b.upper.z < a.lower.z);
}

i32 AabbTree::AllocateNode() {
    if (freeList_ == kNullNode) {
        // Grow by half, from eight, and thread the new slots onto the free list in order.
        const i32 capacity = static_cast<i32>(nodes_.size());
        const i32 grown = std::max(8, capacity / 2 + capacity);
        nodes_.resize(static_cast<usize>(grown));
        for (i32 i = nodeCount_; i < grown; ++i) {
            TreeNode& n = nodes_[static_cast<usize>(i)];
            n = TreeNode{};
            n.parent = i + 1;
            n.child1 = kFreeChild;
            n.child2 = kFreeChild;
            n.height = -1;
        }
        nodes_[static_cast<usize>(grown - 1)].parent = kNullNode;
        freeList_ = nodeCount_;
    }
    const i32 node = freeList_;
    TreeNode& n = nodes_[static_cast<usize>(node)];
    freeList_ = n.parent;
    n.parent = kNullNode;
    n.child1 = kNullNode;
    n.child2 = kNullNode;
    n.height = 0;
    n.userData = 0;
    ++nodeCount_;
    return node;
}

void AabbTree::FreeNode(i32 node) {
    if (nodeCount_ == 0) {
        return;
    }
    TreeNode& n = nodes_[static_cast<usize>(node)];
    n.parent = freeList_;
    n.child1 = kFreeChild;
    n.child2 = kFreeChild;
    n.height = -1;
    n.userData = 0;
    --nodeCount_;
    freeList_ = node;
}

i32 AabbTree::CreateProxy(const Aabb& aabb, f32 margin, u64 userData) {
    if (!(aabb.lower.x <= aabb.upper.x && aabb.lower.y <= aabb.upper.y &&
          aabb.lower.z <= aabb.upper.z) ||
        !Finite(aabb.lower) || !Finite(aabb.upper)) {
        return kNullNode;
    }
    const i32 proxy = AllocateNode();
    TreeNode& node = nodes_[static_cast<usize>(proxy)];
    const Vec4 fat = Vec4::Splat(margin);
    node.aabb.lower = aabb.lower - fat;
    node.aabb.upper = fat + aabb.upper;
    node.userData = userData;
    node.height = 0;
    InsertLeaf(proxy);
    ++proxyCount_;
    return proxy;
}

void AabbTree::DestroyProxy(i32 proxy) {
    RemoveLeaf(proxy);
    FreeNode(proxy);
    --proxyCount_;
}

bool AabbTree::MoveProxy(i32 proxy, const Aabb& aabb, f32 margin) {
    if (!(aabb.lower.x <= aabb.upper.x && aabb.lower.y <= aabb.upper.y &&
          aabb.lower.z <= aabb.upper.z) ||
        !Finite(aabb.lower) || !Finite(aabb.upper) || proxy < 0 ||
        proxy >= static_cast<i32>(nodes_.size()) ||
        nodes_[static_cast<usize>(proxy)].height != 0) {
        return false;
    }
    TreeNode& node = nodes_[static_cast<usize>(proxy)];
    if (Contains(node.aabb, aabb.lower, aabb.upper)) {
        // Still inside: stay put unless the fat box has grown past four margins.
        const Vec4 reach = Vec4::Splat(margin * 4.0f);
        const Vec4 far = reach + aabb.upper;
        const Vec4 near = aabb.lower - reach;
        if (node.aabb.upper.x <= far.x && node.aabb.upper.y <= far.y &&
            node.aabb.upper.z <= far.z && near.x <= node.aabb.lower.x &&
            near.y <= node.aabb.lower.y && near.z <= node.aabb.lower.z) {
            return false;
        }
    }
    RemoveLeaf(proxy);
    const Vec4 fat = Vec4::Splat(margin);
    nodes_[static_cast<usize>(proxy)].aabb.lower = aabb.lower - fat;
    nodes_[static_cast<usize>(proxy)].aabb.upper = fat + aabb.upper;
    InsertLeaf(proxy);
    return true;
}

void AabbTree::Refit(i32 index) {
    TreeNode& n = nodes_[static_cast<usize>(index)];
    const TreeNode& c1 = nodes_[static_cast<usize>(n.child1)];
    const TreeNode& c2 = nodes_[static_cast<usize>(n.child2)];
    n.aabb.lower = Min3(c1.aabb.lower, c2.aabb.lower);
    n.aabb.upper = Max3(c1.aabb.upper, c2.aabb.upper);
    n.height = std::max(c1.height, c2.height) + 1;
}

void AabbTree::InsertLeaf(i32 leaf) {
    TreeNode* nodes = nodes_.data();
    if (root_ == kNullNode) {
        root_ = leaf;
        nodes[leaf].parent = kNullNode;
        return;
    }
    const Vec4 lower = nodes[leaf].aabb.lower;
    const Vec4 upper = nodes[leaf].aabb.upper;

    // Descend by cost: stop where a new parent is cheaper than either child.
    i32 index = root_;
    while (nodes[index].height > 0) {
        const TreeNode& node = nodes[index];
        const i32 child1 = node.child1;
        const i32 child2 = node.child2;
        const f32 combined = Area(Min3(node.aabb.lower, lower), Max3(node.aabb.upper, upper));
        const f32 inherit = combined - Area(node.aabb.lower, node.aabb.upper);

        const auto childCost = [&](i32 child, bool& contains) {
            const TreeNode& c = nodes[child];
            contains = false;
            if (c.height == 0) {
                return Area(Min3(c.aabb.lower, lower), Max3(c.aabb.upper, upper)) + inherit;
            }
            if (Contains(c.aabb, lower, upper)) {
                contains = true;
                return 0.0f;
            }
            return ((Area(Min3(c.aabb.lower, lower), Max3(c.aabb.upper, upper)) -
                     Area(c.aabb.lower, c.aabb.upper)) +
                    inherit) +
                   Area(lower, upper);
        };
        bool in1 = false;
        bool in2 = false;
        const f32 cost1 = childCost(child1, in1);
        const f32 cost2 = childCost(child2, in2);

        if (in1 && in2) {
            // Both contain it: the nearer centre wins, ties to the second child.
            const Vec4 centre = (upper + lower) * 0.5f;
            const Vec4 d1 = (nodes[child1].aabb.upper + nodes[child1].aabb.lower) * 0.5f - centre;
            const Vec4 d2 = (nodes[child2].aabb.lower + nodes[child2].aabb.upper) * 0.5f - centre;
            index = LengthSquared3(d1) < LengthSquared3(d2) ? child1 : child2;
        } else {
            if (combined < std::fmin(cost2, cost1)) {
                break;
            }
            index = cost2 > cost1 ? child1 : child2;
        }
    }

    const i32 sibling = index;
    const i32 oldParent = nodes[sibling].parent;
    const i32 newParent = AllocateNode();
    nodes = nodes_.data();
    TreeNode& parent = nodes[newParent];
    parent.parent = oldParent;
    parent.userData = 0;
    parent.aabb.lower = Min3(lower, nodes[sibling].aabb.lower);
    parent.aabb.upper = Max3(upper, nodes[sibling].aabb.upper);
    parent.height = nodes[sibling].height + 1;
    parent.child1 = sibling;
    parent.child2 = leaf;
    if (oldParent == kNullNode) {
        nodes[sibling].parent = newParent;
        nodes[leaf].parent = newParent;
        root_ = newParent;
    } else {
        if (nodes[oldParent].child1 == sibling) {
            nodes[oldParent].child1 = newParent;
        } else {
            nodes[oldParent].child2 = newParent;
        }
        nodes[sibling].parent = newParent;
        nodes[leaf].parent = newParent;
    }

    // Refit and rotate every ancestor, starting at the new parent.
    for (i32 i = newParent; i != kNullNode;) {
        Refit(i);
        Balance(i);
        i = nodes_[static_cast<usize>(i)].parent;
    }
}

void AabbTree::RemoveLeaf(i32 leaf) {
    if (leaf < 0 || leaf >= static_cast<i32>(nodes_.size()) ||
        nodes_[static_cast<usize>(leaf)].height != 0) {
        return;
    }
    if (leaf == root_) {
        root_ = kNullNode;
        return;
    }
    TreeNode* nodes = nodes_.data();
    const i32 parent = nodes[leaf].parent;
    const i32 grandParent = nodes[parent].parent;
    const i32 sibling = nodes[parent].child1 == leaf ? nodes[parent].child2 : nodes[parent].child1;
    if (grandParent == kNullNode) {
        root_ = sibling;
        nodes[sibling].parent = kNullNode;
        FreeNode(parent);
        return;
    }
    if (nodes[grandParent].child1 == parent) {
        nodes[grandParent].child1 = sibling;
    } else {
        nodes[grandParent].child2 = sibling;
    }
    nodes[sibling].parent = grandParent;
    FreeNode(parent);
    // Refit only: removal does not rebalance.
    for (i32 i = grandParent; i != kNullNode; i = nodes_[static_cast<usize>(i)].parent) {
        Refit(i);
    }
}

void AabbTree::Balance(i32 a) {
    TreeNode* nodes = nodes_.data();
    TreeNode& A = nodes[a];
    if (A.height < 2) {
        return;
    }
    const i32 b = A.child1;
    const i32 c = A.child2;
    TreeNode& B = nodes[b];
    TreeNode& C = nodes[c];

    if (B.height == 0) {
        // B is a leaf and C is not: swap B with one of C's children.
        const i32 f = C.child1;
        const i32 g = C.child2;
        TreeNode& F = nodes[f];
        TreeNode& G = nodes[g];
        const f32 costBase = Area(C.aabb.lower, C.aabb.upper);
        const Vec4 bgLower = Min3(B.aabb.lower, G.aabb.lower);
        const Vec4 bgUpper = Max3(B.aabb.upper, G.aabb.upper);
        const f32 costBF = Area(bgLower, bgUpper);  // C becomes B + G, F moves up
        const Vec4 fbLower = Min3(F.aabb.lower, B.aabb.lower);
        const Vec4 fbUpper = Max3(F.aabb.upper, B.aabb.upper);
        const f32 costBG = Area(fbLower, fbUpper);  // C becomes F + B, G moves up
        if (costBase < std::fmin(costBG, costBF)) {
            return;
        }
        if (costBF >= costBG) {
            A.child1 = g;
            C.child2 = b;
            B.parent = c;
            G.parent = a;
            C.aabb.lower = fbLower;
            C.aabb.upper = fbUpper;
            C.height = std::max(F.height, B.height) + 1;
            A.height = std::max(C.height, G.height) + 1;
        } else {
            A.child1 = f;
            C.child1 = b;
            B.parent = c;
            F.parent = a;
            C.aabb.lower = bgLower;
            C.aabb.upper = bgUpper;
            C.height = std::max(G.height, B.height) + 1;
            A.height = std::max(C.height, F.height) + 1;
        }
        return;
    }

    const i32 d = B.child1;
    const i32 e = B.child2;
    TreeNode& D = nodes[d];
    TreeNode& E = nodes[e];
    if (C.height == 0) {
        // C is a leaf and B is not: swap C with one of B's children.
        const f32 costBase = Area(B.aabb.lower, B.aabb.upper);
        const Vec4 ceLower = Min3(C.aabb.lower, E.aabb.lower);
        const Vec4 ceUpper = Max3(C.aabb.upper, E.aabb.upper);
        const f32 costCD = Area(ceLower, ceUpper);  // B becomes C + E, D moves up
        const Vec4 cdLower = Min3(C.aabb.lower, D.aabb.lower);
        const Vec4 cdUpper = Max3(C.aabb.upper, D.aabb.upper);
        const f32 costCE = Area(cdLower, cdUpper);  // B becomes C + D, E moves up
        if (costBase < std::fmin(costCE, costCD)) {
            return;
        }
        if (costCD >= costCE) {
            A.child2 = e;
            B.child2 = c;
            C.parent = b;
            E.parent = a;
            B.aabb.lower = cdLower;
            B.aabb.upper = cdUpper;
            B.height = std::max(C.height, D.height) + 1;
            A.height = std::max(B.height, E.height) + 1;
        } else {
            A.child2 = d;
            B.child1 = c;
            C.parent = b;
            D.parent = a;
            B.aabb.lower = ceLower;
            B.aabb.upper = ceUpper;
            B.height = std::max(E.height, C.height) + 1;
            A.height = std::max(B.height, D.height) + 1;
        }
        return;
    }

    // Both internal: four candidate rotations, each guarded by a height limit.
    const i32 f = C.child1;
    const i32 g = C.child2;
    TreeNode& F = nodes[f];
    TreeNode& G = nodes[g];
    const f32 areaB = Area(B.aabb.lower, B.aabb.upper);
    const f32 areaC = Area(C.aabb.lower, C.aabb.upper);
    const Vec4 bfLower = Min3(B.aabb.lower, F.aabb.lower);
    const Vec4 bfUpper = Max3(B.aabb.upper, F.aabb.upper);
    const Vec4 bgLower = Min3(B.aabb.lower, G.aabb.lower);
    const Vec4 bgUpper = Max3(B.aabb.upper, G.aabb.upper);
    const Vec4 cdLower = Min3(C.aabb.lower, D.aabb.lower);
    const Vec4 cdUpper = Max3(C.aabb.upper, D.aabb.upper);
    const Vec4 ceLower = Min3(C.aabb.lower, E.aabb.lower);
    const Vec4 ceUpper = Max3(C.aabb.upper, E.aabb.upper);
    const f32 costBF = Area(bgLower, bgUpper) + areaB;  // swap B and F: C becomes B + G
    const f32 costBG = Area(bfLower, bfUpper) + areaB;  // swap B and G: C becomes B + F
    const f32 costCD = Area(ceLower, ceUpper) + areaC;  // swap C and D: B becomes C + E
    const f32 costCE = Area(cdLower, cdUpper) + areaC;  // swap C and E: B becomes C + D

    i32 rotation = 0;
    f32 best = areaC + areaB;
    if (costBF < best && B.height < F.height + 3) {
        best = costBF;
        rotation = 1;
    }
    if (costBG < best && B.height < G.height + 3) {
        best = costBG;
        rotation = 2;
    }
    if (costCD < best && C.height < D.height + 3) {
        best = costCD;
        rotation = 3;
    }
    if (costCE < best && C.height < E.height + 3) {
        rotation = 4;
    }

    switch (rotation) {
        case 1:  // B <-> F
            A.child1 = f;
            C.child1 = b;
            B.parent = c;
            F.parent = a;
            C.aabb.lower = bgLower;
            C.aabb.upper = bgUpper;
            C.height = std::max(G.height, B.height) + 1;
            A.height = std::max(C.height, F.height) + 1;
            break;
        case 2:  // B <-> G
            A.child1 = g;
            C.child2 = b;
            B.parent = c;
            G.parent = a;
            C.aabb.lower = bfLower;
            C.aabb.upper = bfUpper;
            C.height = std::max(F.height, B.height) + 1;
            A.height = std::max(C.height, G.height) + 1;
            break;
        case 3:  // C <-> D
            A.child2 = d;
            B.child1 = c;
            C.parent = b;
            D.parent = a;
            B.aabb.lower = ceLower;
            B.aabb.upper = ceUpper;
            B.height = std::max(E.height, C.height) + 1;
            A.height = std::max(B.height, D.height) + 1;
            break;
        case 4:  // C <-> E
            A.child2 = e;
            B.child2 = c;
            C.parent = b;
            E.parent = a;
            B.aabb.lower = cdLower;
            B.aabb.upper = cdUpper;
            B.height = std::max(C.height, D.height) + 1;
            A.height = std::max(B.height, E.height) + 1;
            break;
        default:
            break;
    }
}

void AabbTree::Shuffle(i32 a) {
    TreeNode* nodes = nodes_.data();
    TreeNode& A = nodes[a];
    if (A.height < 2) {
        return;
    }
    const i32 b = A.child1;
    const i32 c = A.child2;
    TreeNode& B = nodes[b];
    TreeNode& C = nodes[c];
    if (B.height == 0 || C.height == 0) {
        return;
    }
    // Trade grandchildren across the two subtrees if that shrinks the children's area.
    const i32 d = B.child1;
    const i32 e = B.child2;
    const i32 f = C.child1;
    const i32 g = C.child2;
    TreeNode& D = nodes[d];
    TreeNode& E = nodes[e];
    TreeNode& F = nodes[f];
    TreeNode& G = nodes[g];
    const f32 current = Area(C.aabb.lower, C.aabb.upper) + Area(B.aabb.lower, B.aabb.upper);
    const Vec4 efLower = Min3(E.aabb.lower, F.aabb.lower);
    const Vec4 efUpper = Max3(E.aabb.upper, F.aabb.upper);
    const Vec4 dgLower = Min3(D.aabb.lower, G.aabb.lower);
    const Vec4 dgUpper = Max3(D.aabb.upper, G.aabb.upper);
    const Vec4 egLower = Min3(E.aabb.lower, G.aabb.lower);
    const Vec4 egUpper = Max3(E.aabb.upper, G.aabb.upper);
    const Vec4 dfLower = Min3(D.aabb.lower, F.aabb.lower);
    const Vec4 dfUpper = Max3(D.aabb.upper, F.aabb.upper);
    const f32 costDF = Area(dgLower, dgUpper) + Area(efLower, efUpper);  // D <-> F
    const f32 costDG = Area(dfLower, dfUpper) + Area(egLower, egUpper);  // D <-> G
    const f32 best = std::min(current, costDF);
    if (costDG < best) {
        // B becomes E + G, C becomes D + F.
        B.child1 = g;
        C.child2 = d;
        D.parent = c;
        G.parent = b;
        B.aabb.lower = egLower;
        B.aabb.upper = egUpper;
        C.aabb.lower = dfLower;
        C.aabb.upper = dfUpper;
        B.height = std::max(E.height, G.height) + 1;
        C.height = std::max(D.height, F.height) + 1;
    } else if (costDF < current) {
        // B becomes E + F, C becomes D + G.
        B.child1 = f;
        C.child1 = d;
        D.parent = c;
        F.parent = b;
        B.aabb.lower = efLower;
        B.aabb.upper = efUpper;
        C.aabb.lower = dgLower;
        C.aabb.upper = dgUpper;
        B.height = std::max(E.height, F.height) + 1;
        C.height = std::max(D.height, G.height) + 1;
    }
}

void AabbTree::Optimize(i32 iterations) {
    if (root_ == kNullNode || iterations <= 0) {
        return;
    }
    const i32 capacity = static_cast<i32>(nodes_.size());
    for (i32 k = 0; k < iterations; ++k) {
        while (nodes_[static_cast<usize>(path_)].height == -1) {
            path_ = (path_ + 1) % capacity;
        }
        Balance(path_);
        Shuffle(path_);
        // Heights above the cursor, re-derived; the boxes did not change.
        for (i32 i = nodes_[static_cast<usize>(path_)].parent; i != kNullNode;
             i = nodes_[static_cast<usize>(i)].parent) {
            TreeNode& n = nodes_[static_cast<usize>(i)];
            n.height = std::max(nodes_[static_cast<usize>(n.child2)].height,
                                nodes_[static_cast<usize>(n.child1)].height) +
                       1;
        }
        path_ = (path_ + 1) % capacity;
    }
}

}  // namespace snowball

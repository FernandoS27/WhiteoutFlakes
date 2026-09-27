#include "snowball/broadphase.h"

#include <algorithm>

namespace snowball {

i32 BroadPhase::CreateProxy(const Aabb& aabb, f32 margin, ProxyTree tree, u64 userData) {
    const i32 node = trees_[static_cast<usize>(tree)].CreateProxy(aabb, margin, userData);
    if (node == kNullNode) {
        return kNullNode;
    }
    ++proxyCount_;
    const i32 proxy = static_cast<i32>(tree) | (node << 2);
    moveBuffer_.push_back(proxy);
    return proxy;
}

void BroadPhase::DestroyProxy(i32 proxy) {
    // A buffered move for a proxy that no longer exists is voided in place, not erased.
    for (i32& moved : moveBuffer_) {
        if (moved == proxy) {
            moved = kNullNode;
        }
    }
    trees_[static_cast<usize>(proxy & 3)].DestroyProxy(proxy >> 2);
    --proxyCount_;
}

bool BroadPhase::MoveProxy(i32 proxy, const Aabb& aabb, f32 margin) {
    if (!trees_[static_cast<usize>(proxy & 3)].MoveProxy(proxy >> 2, aabb, margin)) {
        return false;
    }
    moveBuffer_.push_back(proxy);
    return true;
}

void BroadPhase::BuildPairs() {
    pairs_.clear();
    for (const i32 query : moveBuffer_) {
        if (query == kNullNode) {
            continue;
        }
        const i32 tree = query & 3;
        const Aabb& fat = trees_[static_cast<usize>(tree)].ProxyAabb(query >> 2);
        const auto collect = [&](i32 searched) {
            trees_[static_cast<usize>(searched)].Query(fat, [&](i32 node) {
                const i32 other = (node << 2) | searched;
                if (other == query) {
                    return;
                }
                pairs_.emplace_back(std::min(other, query), std::max(other, query));
            });
        };
        if (tree == static_cast<i32>(ProxyTree::Kinematic)) {
            collect(static_cast<i32>(ProxyTree::Dynamic));
            collect(static_cast<i32>(ProxyTree::Other));
        } else if (tree != static_cast<i32>(ProxyTree::Static)) {
            collect(static_cast<i32>(ProxyTree::Dynamic));
            collect(static_cast<i32>(ProxyTree::Kinematic));
            collect(static_cast<i32>(ProxyTree::Static));
            collect(static_cast<i32>(ProxyTree::Other));
        }
    }
    moveBuffer_.clear();
    // dmPairLessThan compares each pair as ONE u64, `max << 32 | min` (WoW 0x1434A2060): the
    // larger proxy id leads. Proxy ids are non-negative, so comparing the halves is the same.
    std::sort(pairs_.begin(), pairs_.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second < b.second : a.first < b.first;
    });
}

void BroadPhase::Optimize() {
    trees_[static_cast<usize>(ProxyTree::Static)].Optimize(10);
    trees_[static_cast<usize>(ProxyTree::Dynamic)].Optimize(4);
    trees_[static_cast<usize>(ProxyTree::Kinematic)].Optimize(4);
    trees_[static_cast<usize>(ProxyTree::Other)].Optimize(4);
}

}  // namespace snowball

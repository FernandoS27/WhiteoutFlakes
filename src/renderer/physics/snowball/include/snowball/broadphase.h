//===----------------------------------------------------------------------===//
// snowball/broadphase.h -- four trees, one per body type, and the pairs they produce.
//
// Modern Domino files every proxy in the tree of its owner's type -- static, kinematic,
// dynamic, and a fourth for the world's other owners -- and names it `node << 2 | tree`. What
// is observable is which pairs come out and in what order, so three rules are contract:
//
//   * **Only moved proxies look for partners**, and which trees they search depends on their
//     own: a kinematic proxy searches the dynamic tree and the fourth; a dynamic one (or one of
//     the fourth kind) searches dynamic, kinematic, static and the fourth; a static proxy
//     searches nothing, because the dynamic ones will find it.
//   * **Pairs are sorted** by the u64 `max << 32 | min` of their proxy ids -- the larger id
//     leads -- and handed out once each, whatever order the queries found them in. This
//     decides contact creation order.
//   * Every tree is **optimised a little at the end of each step** (`Optimize`), ten
//     iterations for the static tree and four for the others.
//===----------------------------------------------------------------------===//
#pragma once

#include <utility>

#include "snowball/aabb_tree.h"
#include "snowball/common_types.h"
#include "snowball/alloc.h"

namespace snowball {

enum class ProxyTree : i32 { Static = 0, Kinematic = 1, Dynamic = 2, Other = 3 };

inline constexpr i32 kProxyTreeCount = 4;

class BroadPhase {
public:
    /// @brief A proxy in `tree`, fattened by `margin`. Returns `node << 2 | tree`, or -1.
    i32 CreateProxy(const Aabb& aabb, f32 margin, ProxyTree tree, u64 userData);
    void DestroyProxy(i32 proxy);

    /// @brief Re-fit a proxy; a proxy that was re-inserted goes into the move buffer.
    bool MoveProxy(i32 proxy, const Aabb& aabb, f32 margin);

    /// @brief Queue a proxy for pairing next step without moving it.
    void TouchProxy(i32 proxy) { moveBuffer_.push_back(proxy); }

    /// @brief Call `addPair(userDataA, userDataB)` for every new pair, in pair order.
    template <typename AddPair>
    void UpdatePairs(AddPair&& addPair);

    void Optimize();

    const AabbTree& Tree(ProxyTree tree) const { return trees_[static_cast<usize>(tree)]; }
    AabbTree& Tree(ProxyTree tree) { return trees_[static_cast<usize>(tree)]; }
    const Aabb& FatAabb(i32 proxy) const {
        return trees_[static_cast<usize>(proxy & 3)].ProxyAabb(proxy >> 2);
    }
    u64 UserData(i32 proxy) const {
        return trees_[static_cast<usize>(proxy & 3)].UserData(proxy >> 2);
    }
    i32 ProxyCount() const { return proxyCount_; }

private:
    void BuildPairs();

    AabbTree trees_[kProxyTreeCount];
    Vector<i32> moveBuffer_;
    Vector<std::pair<i32, i32>> pairs_;
    i32 proxyCount_{0};
};

template <typename AddPair>
void BroadPhase::UpdatePairs(AddPair&& addPair) {
    BuildPairs();
    for (usize i = 0; i < pairs_.size();) {
        const std::pair<i32, i32> pair = pairs_[i];
        addPair(UserData(pair.first), UserData(pair.second));
        ++i;
        while (i < pairs_.size() && pairs_[i] == pair) {
            ++i;
        }
    }
}

}  // namespace snowball

#include "io/ow/ow_clip_roles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

using Kind = ow::BlendNode::Kind;
using Test = ow::TreeTest;

/// The category variable that says how a body moves.
constexpr u32 kMovement = 0x18;

struct NumberAtRest {
    u32 variable;
    f32 value;
};
// Of a body that has been at it for a while; all others are 0. Seconds, but for the
// speed and for the input, forward and in all.
constexpr f32 kLong = 1000.0f;
constexpr NumberAtRest kStanding[] = {{11, kLong}, {147, kLong}};
constexpr NumberAtRest kMoving[] = {{12, kLong}, {147, kLong}, {26, 5.0f}, {7, 1.0f}, {10, 1.0f}};
constexpr NumberAtRest kInTheAir[] = {{71, 1.0f}, {163, 1.0f}, {147, kLong}};

struct Movement {
    u32 category;
    std::array<u32, 2> above; ///< The categories it is below; 0 for none.
    std::span<const NumberAtRest> numbers;
};
/// A clip that several of them may show goes with the first.
constexpr Movement kMovements[] = {
    {9, {}, kStanding},        // idle
    {5, {}, kMoving},          //
    {102, {9, 493}, kStanding}, // crouching
    {101, {5, 493}, kMoving},
    {6, {}, kInTheAir},
};

class Walk {
public:
    Walk(const ow::BlendTreeSet& set, const std::unordered_map<ow::Guid, ow::BlendTree>& trees,
         const std::function<bool(ow::Guid)>& fullBody, const OwWorn& worn)
        : set_(set), trees_(trees), fullBody_(fullBody), worn_(worn) {}

    OwClipRoles Roles() {
        Timing();
        const ow::BlendTreeItem* root = set_.find(set_.root);
        std::map<const Movement*, ow::Guid> stands;
        std::set<const ow::BlendTreeItem*> inRoot;
        for (const Movement& movement : kMovements) {
            Begin(movement);
            if (!root)
                continue;
            stands[&movement] = Shown(*root).clip;
            Reach(*root, 0);
            for (const auto& [at, node] : reached_)
                inRoot.insert(at);
        }
        out_.idle = stands[&kMovements[0]];
        // What only a script has played, over what the body does meanwhile.
        for (const Movement& movement : kMovements) {
            Begin(movement);
            for (const ow::BlendTreeItem& item : set_.items)
                if (!inRoot.contains(&item))
                    Reach(item, stands[&movement]);
        }
        return std::move(out_);
    }

private:
    using At = std::pair<const ow::BlendTreeItem*, u32>; ///< A node of the item's tree.
    struct Stand {
        ow::Guid clip = 0; ///< 0 for none.
        bool stays = false; ///< It goes on and on, so nothing comes after it.
    };

    void Begin(const Movement& movement) {
        movement_ = &movement;
        shown_.clear();
        reached_.clear();
    }

    const ow::BlendTree* TreeOf(const ow::BlendTreeItem& item) const {
        const auto it = trees_.find(item.tree);
        return it == trees_.end() || it->second.nodes.empty() ? nullptr : &it->second;
    }

    /// What every item has its clips be made for, and whether anything plays them on.
    void Timing() {
        std::unordered_map<ow::Guid, bool> loops;
        const auto meet = [&](const ow::BlendTreeItem& item, ow::Guid clip, bool on) {
            clip = worn_(clip);
            if (clip == 0)
                return;
            loops[clip] |= on;
            OwClipRole& role = out_.clips[clip];
            if (role.skeleton == 0)
                role.skeleton = item.skeleton != 0 ? item.skeleton : set_.skeleton;
        };
        for (const ow::BlendTreeItem& item : set_.items)
            if (const ow::BlendTree* tree = TreeOf(item))
                for (const ow::BlendNode& node : tree->nodes)
                    meet(item, node.clip.of(item.clips), node.loops);
        for (auto& [clip, role] : out_.clips)
            role.once = !loops[clip];
    }

    bool Is(u32 category, bool exact) const {
        return movement_->category == category ||
               (!exact && category != 0 &&
                std::ranges::find(movement_->above, category) != movement_->above.end());
    }

    f32 Number(u32 variable) const {
        const auto it = std::ranges::find(movement_->numbers, variable, &NumberAtRest::variable);
        return it == movement_->numbers.end() ? 0.0f : it->value;
    }

    /// Whether @p index of @p tests holds; nothing when that is not known, which with
    /// @p guess is taken from a body at rest that no script plays anything on.
    std::optional<bool> Holds(const std::vector<Test>& tests, usize index,
                              const ow::BlendTreeItem& item, bool guess, int depth = 0) const {
        constexpr int kDeepest = 16;
        if (index >= tests.size() || depth > kDeepest)
            return guess ? std::optional(false) : std::nullopt;
        const Test& test = tests[index];
        const u32 asked = test.operands[0].value.of(item.variables);
        std::optional<bool> holds;
        switch (test.kind) {
        case Test::Kind::Combine: {
            bool unknown = false;
            for (const Test::Part& part : test.parts) {
                const auto one = Holds(tests, part.test, item, guess, depth + 1);
                unknown |= !one;
                if (one && (*one != part.negated) == test.any)
                    return test.any != test.negated;
            }
            return unknown ? std::nullopt : std::optional(test.any == test.negated);
        }
        case Test::Kind::Switch:
            holds = test.operands[0].value.of(item.switches) != 0;
            break;
        case Test::Kind::Category: {
            const u32 category = test.operands[1].value.of(item.categories);
            if (asked == kMovement)
                holds = Is(category, test.exact);
            else if (guess)
                holds = category == 0;
            break;
        }
        case Test::Kind::Alias:
            if (guess)
                holds = test.operands[1].value.of(item.aliases) == 0;
            break;
        case Test::Kind::Number:
            if (guess)
                holds = Compared(Number(asked), test.operands[1].number(item.numbers), test);
            break;
        default:
            if (guess)
                holds = false;
            break;
        }
        return holds ? std::optional(*holds != test.negated) : std::nullopt;
    }

    static bool Compared(f32 a, f32 b, const Test& test) {
        const bool same = std::fabs(a - b) <= test.tolerance;
        switch (test.compare) {
        case Test::Compare::Equal:
            return same;
        case Test::Compare::Unequal:
            return !same;
        case Test::Compare::Less:
            return a < b;
        case Test::Compare::Greater:
            return a > b;
        case Test::Compare::AtMost:
            return a <= b;
        case Test::Compare::AtLeast:
            return a >= b;
        }
        return false;
    }

    std::optional<bool> Enters(const ow::BlendTreeItem& item, const ow::BlendTree& tree,
                               const ow::BlendNode::Child& child, bool guess) const {
        const i32 test = child.condition.value_or(1);
        if (!child.condition || test == 0)
            return child.condition ? false : true;
        return test > 0 ? Holds(tree.tests, static_cast<usize>(test) - 1, item, guess)
                        : Holds(set_.tests, static_cast<usize>(-test) - 1, item, guess);
    }

    const ow::BlendTreeItem* Answers(const ow::BlendTreeItem& item,
                                     const ow::BlendNode& node) const {
        return set_.find(node.alias.of(item.aliases));
    }

    /// Whether a ByCategory @p node plays @p child, when it plays none before it.
    std::optional<bool> Picks(const ow::BlendTreeItem& item, const ow::BlendNode& node,
                              const ow::BlendNode::Child& child, bool guess) const {
        const u32 category = static_cast<u32>(child.category.of(item.categories));
        if (category == 0)
            return true;
        if (static_cast<u32>(node.variable.of(item.variables)) == kMovement)
            return Is(category, child.exact);
        return guess ? std::optional(false) : std::nullopt;
    }

    Stand Shown(const ow::BlendTreeItem& item) {
        const ow::BlendTree* tree = TreeOf(item);
        return tree ? Shown(item, *tree, 0) : Stand{};
    }

    /// The full-body clip that @p index, of an item's tree, has a body at rest play.
    Stand Shown(const ow::BlendTreeItem& item, const ow::BlendTree& tree, u32 index) {
        // None for as long as it is looked for, should it lead back here.
        const auto [at, fresh] = shown_.try_emplace(At(&item, index));
        if (!fresh)
            return at->second;
        const ow::BlendNode& node = tree.nodes[index];
        const std::vector<ow::BlendNode::Child>& children = node.children;
        Stand stand;
        const auto take = [&](const ow::BlendNode::Child& child) {
            stand = Shown(item, tree, child.node);
        };
        switch (node.kind) {
        case Kind::Clip:
        case Kind::Poses:
            stand = {worn_(node.clip.of(item.clips)), node.loops};
            if (stand.clip != 0 && !fullBody_(stand.clip))
                stand = {};
            break;
        case Kind::StateMachine: {
            auto child = std::ranges::find_if(children, [&](const auto& c) {
                return Enters(item, tree, c, true) == true;
            });
            if (child == children.end() && !children.empty())
                --child;
            if (child != children.end())
                take(*child);
            break;
        }
        case Kind::ByCategory: {
            const auto child = std::ranges::find_if(children, [&](const auto& c) {
                return Picks(item, node, c, true) == true;
            });
            if (child != children.end())
                take(*child);
            break;
        }
        case Kind::Alias:
            if (const ow::BlendTreeItem* other = Answers(item, node))
                stand = Shown(*other);
            break;
        case Kind::Sequence:
            // The first that is never over, or else the last.
            for (const ow::BlendNode::Child& child : children) {
                if (const Stand step = Shown(item, tree, child.node); step.clip != 0)
                    stand = step;
                if (stand.stays)
                    break;
            }
            break;
        case Kind::Other: {
            std::vector<const ow::BlendNode::Child*> nearest;
            for (const ow::BlendNode::Child& child : children)
                nearest.push_back(&child);
            std::ranges::stable_sort(nearest, {}, &ow::BlendNode::Child::away);
            for (usize c = 0; c < nearest.size() && stand.clip == 0; ++c)
                take(*nearest[c]);
            break;
        }
        }
        for (usize l = 0; l < node.layers.size() && stand.clip == 0; ++l)
            take(node.layers[l]);
        return shown_[At(&item, index)] = stand;
    }

    void Reach(const ow::BlendTreeItem& item, ow::Guid over) {
        if (const ow::BlendTree* tree = TreeOf(item))
            Reach(item, *tree, 0, over);
    }

    /// Meet every clip that @p index may play, with @p over what the body shows below it.
    void Reach(const ow::BlendTreeItem& item, const ow::BlendTree& tree, u32 index,
               ow::Guid over) {
        if (!reached_.insert(At(&item, index)).second)
            return;
        const ow::BlendNode& node = tree.nodes[index];
        if (const ow::Guid clip = worn_(node.clip.of(item.clips)); clip != 0 && !fullBody_(clip))
            if (OwClipRole& role = out_.clips[clip]; role.over == 0)
                role.over = over;
        const ow::Guid own = Shown(item, tree, index).clip;
        const ow::Guid below = own != 0 ? own : over;
        // The parts of a blend lie over each other; a switch shows one at a time.
        const ow::Guid beside = node.kind == Kind::Other || over == 0 ? below : over;
        for (const ow::BlendNode::Child& child : node.children) {
            std::optional<bool> plays;
            if (node.kind == Kind::StateMachine)
                plays = Enters(item, tree, child, false);
            else if (node.kind == Kind::ByCategory)
                plays = Picks(item, node, child, false);
            if (plays != false)
                Reach(item, tree, child.node, beside);
            if (plays == true)
                break;
        }
        for (const ow::BlendNode::Child& child : node.transitions)
            Reach(item, tree, child.node, beside);
        for (const ow::BlendNode::Child& child : node.layers)
            Reach(item, tree, child.node, below);
        if (node.kind == Kind::Alias)
            if (const ow::BlendTreeItem* other = Answers(item, node))
                Reach(*other, over);
    }

    const ow::BlendTreeSet& set_;
    const std::unordered_map<ow::Guid, ow::BlendTree>& trees_;
    const std::function<bool(ow::Guid)>& fullBody_;
    const OwWorn& worn_;
    OwClipRoles out_;
    const Movement* movement_ = &kMovements[0];
    std::map<At, Stand> shown_; ///< With this movement, as reached_.
    std::set<At> reached_;
};

} // namespace

OwClipRoles OwRolesIn(const ow::BlendTreeSet& set,
                      const std::unordered_map<ow::Guid, ow::BlendTree>& trees,
                      const std::function<bool(ow::Guid)>& fullBody, const OwWorn& worn) {
    return Walk(set, trees, fullBody, worn).Roles();
}

} // namespace whiteout::flakes::io

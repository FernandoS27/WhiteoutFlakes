#pragma once

// The selection arithmetic of a list that takes Ctrl and Shift clicks, kept
// apart from the panel so it can be tested without a frame. Items are named by
// a key (the explorer's file index), and `listed` is every key the view lists,
// in the order it lists them.

#include <algorithm>
#include <set>
#include <span>
#include <type_traits>
#include <vector>

namespace whiteout::flakes::tools {

struct ClickModifiers {
    bool ctrl = false;
    bool shift = false;
};

// What a click on @p clicked makes of @p selection (keys in the order they
// were selected) and of @p anchor (the last key clicked, where a Shift+click's
// run starts; @p none for no key):
//  - plain: the one clicked, alone;
//  - Ctrl: it is added, or removed when it was selected;
//  - Shift, the anchor still listed: the run from the anchor through it, in
//    listing order, in place of the selection — or added to it with Ctrl held.
//    The anchor stays, so the next Shift+click re-takes the run from that end.
// A Shift+click with no anchor in the list is a plain click. A key listed twice
// is selected once.
template <typename Key>
void ClickSelect(std::vector<Key>& selection, Key& anchor, const std::type_identity_t<Key>& clicked,
                 std::span<const std::type_identity_t<Key>> listed, ClickModifiers mods,
                 const std::type_identity_t<Key>& none = Key{}) {
    if (mods.shift && anchor != none) {
        auto from = std::find(listed.begin(), listed.end(), anchor);
        auto to = std::find(listed.begin(), listed.end(), clicked);
        if (from != listed.end() && to != listed.end()) {
            if (to < from)
                std::swap(from, to);
            if (!mods.ctrl)
                selection.clear();
            std::set<Key> held(selection.begin(), selection.end());
            for (auto key = from; key <= to; ++key)
                if (held.insert(*key).second)
                    selection.push_back(*key);
            return;
        }
    }
    if (mods.ctrl) {
        if (std::erase(selection, clicked) == 0)
            selection.push_back(clicked);
        anchor = clicked;
        return;
    }
    selection.assign(1, clicked);
    anchor = clicked;
}

// One place of the list shows @p after where it showed @p before: selected, it
// stays so, as the other. False when it was not selected.
template <typename Key>
bool SwapSelected(std::vector<Key>& selection, Key& anchor, const std::type_identity_t<Key>& before,
                  const std::type_identity_t<Key>& after) {
    if (before == after || std::find(selection.begin(), selection.end(), before) == selection.end())
        return false;
    std::erase(selection, after);
    std::replace(selection.begin(), selection.end(), before, after);
    if (anchor == before)
        anchor = after;
    return true;
}

} // namespace whiteout::flakes::tools

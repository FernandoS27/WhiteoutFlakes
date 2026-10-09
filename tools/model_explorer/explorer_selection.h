#pragma once

// The selection arithmetic of a list that takes Ctrl and Shift clicks, kept
// apart from the panel so it can be tested without a frame. Items are named by
// a key (the explorer's display path), and `listed` is every key the view
// lists, in the order it lists them.

#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::tools {

struct ClickModifiers {
    bool ctrl = false;
    bool shift = false;
};

// What a click on @p clicked makes of @p selection (keys in the order they
// were selected) and of @p anchor (the last key clicked, where a Shift+click's
// run starts):
//  - plain: the one clicked, alone;
//  - Ctrl: it is added, or removed when it was selected;
//  - Shift, the anchor still listed: the run from the anchor through it, in
//    listing order, in place of the selection — or added to it with Ctrl held.
//    The anchor stays, so the next Shift+click re-takes the run from that end.
// A Shift+click with no anchor in the list is a plain click.
inline void ClickSelect(std::vector<std::string>& selection, std::string& anchor, const std::string& clicked,
                        std::span<const std::string> listed, ClickModifiers mods) {
    const auto held = [&](const std::string& key) {
        return std::find(selection.begin(), selection.end(), key) != selection.end();
    };
    if (mods.shift && !anchor.empty()) {
        auto from = std::find(listed.begin(), listed.end(), anchor);
        auto to = std::find(listed.begin(), listed.end(), clicked);
        if (from != listed.end() && to != listed.end()) {
            if (to < from)
                std::swap(from, to);
            if (!mods.ctrl)
                selection.clear();
            for (auto key = from; key <= to; ++key)
                if (!held(*key))
                    selection.push_back(*key);
            return;
        }
    }
    if (mods.ctrl) {
        if (held(clicked))
            std::erase(selection, clicked);
        else
            selection.push_back(clicked);
        anchor = clicked;
        return;
    }
    selection.assign(1, clicked);
    anchor = clicked;
}

} // namespace whiteout::flakes::tools

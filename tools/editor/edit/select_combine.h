#pragma once

// ============================================================================
// One selection rule for the whole editor (EDIT_MODE_SKIN_UX_DESIGN.md §5.1):
// what Shift, Ctrl and both together do to a selection, for a click, a
// double-click, a drag and a command that selects (a saved set, a Problems
// count, By Bone).
//
//     Gesture        Alone     Shift   Ctrl     Ctrl+Shift
//     Click          replace   add     toggle   remove
//     Double-click   replace   add     add      remove
//     Drag           replace   add     add      remove
//     Command        replace   add     add      remove
//
// Add takes more than what was clicked where there is a way to it from the
// selection (EDIT_MODE_REFINEMENT_PLAN.md §7.1), and Ctrl adds one alone there:
//
//     View                       Shift-click takes, and adds
//     Mesh, UV, Normals          the shortest path (Mesh, §4.3 of its design)
//     Skin, at Point             the shortest path between the points
//     Nodes, Animations          the chain of bones, through the shared parent
//     Everywhere else            the one clicked
//
// A double-click takes back what its first click added that way (shift_path.h),
// and then takes its own: a loop, a part, or in Nodes and Animations the node
// with all under it.
//
// The timelines keep keys by the same table (`CombineKeys`): a click on the
// track bar or the dope sheet with Shift adds the run from the last one, as a
// list's does, and a box over keys adds with Shift and takes out with both.
//
// Ctrl toggles on a click and adds on a drag, which is what the Nodes and Mesh
// workspaces already did; Shift adds everywhere, where Nodes and Mesh used to
// replace on a drag; Ctrl+Shift removes, because Alt — 3ds Max's remove — is
// this editor's camera. Every overlay asks CombineOf, so no two workspaces can
// disagree about a modifier again.
//
// Device-free: the gate drives the table without ImGui.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/skin_state.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes::edit {

enum class SelectGesture : u8 { Click, DoubleClick, Drag, Command };
enum class SelectCombine : u8 { Replace, Add, Toggle, Remove };

/// The table above, and nothing else.
constexpr SelectCombine CombineOf(bool ctrl, bool shift, SelectGesture gesture) {
    if (ctrl && shift)
        return SelectCombine::Remove;
    if (shift)
        return SelectCombine::Add;
    if (ctrl)
        return gesture == SelectGesture::Click ? SelectCombine::Toggle : SelectCombine::Add;
    return SelectCombine::Replace;
}

/// @p items into @p picks as ONE thing — a point's members, a face's points, an
/// island, whatever the gesture caught. Toggle adds them all unless every one
/// is already in, and then takes them all out, so a point is never split by a
/// toggle. Returns whether the items are selected afterwards: what tells the
/// caller to make them the primary.
///
/// With nothing in @p items, Replace clears and the rest do nothing, which is
/// exactly what a click on empty space means.
inline bool CombineInto(IndexSelection& picks, SelectCombine combine, const std::vector<u32>& items) {
    switch (combine) {
    case SelectCombine::Replace:
        picks.Clear();
        picks.AddAll(items);
        return !items.empty();
    case SelectCombine::Add:
        picks.AddAll(items);
        return !items.empty();
    case SelectCombine::Toggle: {
        bool all = !items.empty();
        for (const u32 item : items)
            all = all && picks.Contains(item);
        if (all) {
            for (const u32 item : items)
                picks.Remove(item);
            return false;
        }
        picks.AddAll(items);
        return !items.empty();
    }
    case SelectCombine::Remove:
        for (const u32 item : items)
            picks.Remove(item);
        return false;
    }
    return false;
}

/// What a gesture whose items are ALL picked already does: a toggle takes them
/// out, and puts them all in when one of them was not.
constexpr SelectCombine SettledCombine(SelectCombine combine, bool allPicked) {
    if (combine != SelectCombine::Toggle)
        return combine;
    return allPicked ? SelectCombine::Remove : SelectCombine::Add;
}

/// The same table over keys, kept in order and once each: what a track bar, a
/// dope sheet and a weight graph pick. @p items need not be sorted.
template <class Key>
void CombineKeys(std::vector<Key>& picks, SelectCombine combine, const std::vector<Key>& items) {
    const auto picked = [&](const Key& key) { return std::find(picks.begin(), picks.end(), key) != picks.end(); };
    combine = SettledCombine(combine, !items.empty() && std::all_of(items.begin(), items.end(), picked));
    if (combine == SelectCombine::Remove) {
        std::erase_if(picks, [&](const Key& key) { return std::find(items.begin(), items.end(), key) != items.end(); });
        return;
    }
    if (combine == SelectCombine::Replace)
        picks.clear();
    picks.insert(picks.end(), items.begin(), items.end());
    std::sort(picks.begin(), picks.end());
    picks.erase(std::unique(picks.begin(), picks.end()), picks.end());
}

/// A Skin selection is a set per mesh, and one gesture can catch points in
/// several: Replace empties EVERY mesh once, before any mesh's share goes in,
/// and each share then goes through CombineInto as an Add.
inline void BeginCombine(SkinSelection& picks, SelectCombine combine) {
    if (combine == SelectCombine::Replace)
        picks.Clear();
}
inline SelectCombine PerMeshCombine(SelectCombine combine) {
    return combine == SelectCombine::Replace ? SelectCombine::Add : combine;
}

} // namespace whiteout::flakes::edit

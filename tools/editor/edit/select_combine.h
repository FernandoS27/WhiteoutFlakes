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
// The Mesh workspace's Vertex, Edge and Polygon levels take more on a
// Shift-click: the shortest path from the selection to what was clicked, with
// it (EDIT_MODE_MODELLING_DESIGN.md §4.3). Ctrl adds one element alone there.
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

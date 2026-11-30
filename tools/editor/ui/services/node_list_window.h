#pragma once

// ============================================================================
// Select from List (EDIT_MODE_DESIGN.md §11.8): every node of the model as a
// tree, each row its kind's icon and its name. Pick rows the way any list takes
// them — click, Ctrl+click, Shift+click — then Select, and the scene's
// selection becomes the rows picked.
//
// The picks are the window's own until then: browsing the list moves nothing in
// the viewport, and Cancel leaves the selection as it was. They start as the
// scene's selection, so the window opens on what is already selected.
//
// The tree narrows by the node trees' filter (edit/node_filter.h): part of a
// name and the families to list, a match shown with the nodes it hangs from.
// It lists what the drawn profile holds; a node outside its mask is listed only
// on request, greyed and out of reach, with a way to bring it back in.
//
// A camera aimed at a target lists that target under it as a row of its own,
// as 3ds Max lists Camera01.Target: picked without the camera it selects the
// camera by its target (`edit::CameraPart`), and with it, both.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_filter.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

class NodeOverlay;
struct UiContext;

class NodeListWindow {
public:
    NodeListWindow(UiContext& ctx, NodeOverlay& overlay);

    bool IsOpen() const {
        return open_;
    }
    /// Open on the active buffer's selection. Nothing without one.
    void Open();
    void Close() {
        open_ = false;
    }
    /// One frame. Closes itself outside the Nodes workspace, and when the
    /// buffer it was opened on is no longer the active one.
    void Build();

    /// The shot harness's: a filter already typed, and the nodes outside the
    /// drawn profile listed.
    void FilterForShot(edit::NodeFilter filter) {
        filter_ = std::move(filter);
        openMatches_ = true;
    }
    void ShowOutsideForShot() {
        showOutside_ = true;
    }

private:
    void BuildRow(const edit::wem::NodeTree& tree, u32 node);
    /// The row of @p camera's target, under the camera's.
    void BuildTargetRow(const edit::wem::NodeTree& tree, u32 camera);
    /// The eye and the padlock at the end of a row, for a node the view hides
    /// or freezes (EDIT_MODE_WHEEL_PLAN.md §3). Clicking one clears that state
    /// for that node, which is the only per-node way back — the wheel's Unhide
    /// All and Unfreeze All take the lot.
    void BuildStateMarks(u32 node);
    /// A node outside the drawn profile, listed on request: its mark, and the
    /// menu that brings it, or it and what hangs under it, back in.
    void BuildOutside(const edit::wem::NodeTree& tree, u32 node);

    UiContext& ctx_;
    /// What the picked part of a camera is told to, so the view keeps it.
    NodeOverlay& overlay_;
    bool open_ = false;
    const edit::EditSession* session_ = nullptr;
    /// The session's `Numbering()` the picks are in.
    u32 numbering_ = 0;
    /// Rows, not nodes: a node's index, or a camera's target's (`TargetRow`
    /// in the .cpp), so a click, a Shift run and Pick Shown take both alike.
    edit::NodeSelection picks_;
    /// Where the next Shift+click runs from.
    u32 anchor_ = edit::wem::kInvalidNode;
    /// This frame's pickable rows, top to bottom — what a Shift run spans and
    /// what Pick Shown takes. A click is held until the list is whole, since
    /// the run can end below the row.
    std::vector<u32> rows_;
    u32 clicked_ = edit::wem::kInvalidNode;
    /// Scroll the primary into view on the first frame, so a long list opens
    /// on the selection rather than on its root.
    bool revealPrimary_ = false;
    /// Kept across openings: a user who filtered to the emitters once is
    /// likely after them again.
    edit::NodeFilter filter_;
    /// The rows this frame's filter leaves (`FilterNodeTree`).
    std::vector<edit::FilterRow> filtered_;
    std::vector<u8> listed_;
    std::vector<edit::wem::NodeKind> kinds_;
    /// Per node, what an event plays (`edit::EventBrief`), and whether the
    /// filter's text is in it.
    std::vector<std::string> plays_;
    std::vector<u8> alsoNamed_;
    /// Per node, its target's row name where it is a camera that lists one,
    /// and whether the filter's text found that row and not the camera's.
    std::vector<std::string> targetNames_;
    std::vector<u8> targetOnly_;
    /// Open every branch a match hangs under, once, after the filter moved.
    bool openMatches_ = false;
    bool focusFilter_ = false;
    /// List the nodes the drawn profile does not hold.
    bool showOutside_ = false;
};

} // namespace whiteout::flakes

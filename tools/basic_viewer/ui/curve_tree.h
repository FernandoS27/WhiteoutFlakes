#pragma once

// ============================================================================
// The Curve Editor tool window's track tree (EDIT_MODE_CURVE_EDITOR_DESIGN.md
// §9): every track of the model under Nodes (nested as Select from List nests
// them), Materials (the drawn profile's set, layer by layer), Geosets and
// Other; Search, Animated only and Follow selection; and the rows selected,
// whose curves the graph shows (§9.3). A row stands for the tracks under it as
// far as the nearest owner — a node for its own tracks and not its children's —
// and a group heading for nothing at all.
// ============================================================================

#include "edit/anim_edits.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <map>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
class CurveEditor;
class CurveWindow;

class CurveTree {
public:
    /// The filters, the tree under them, and each row's menu, in @p size.
    void Build(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, ImVec2 size);

    /// The rows whose curves the graph shows, in the tree's order.
    const std::vector<edit::TrackRow>& Shown() const {
        return shown_;
    }

    /// @p rows selected alone, and the first scrolled to.
    void Select(std::span<const edit::TrackRow> rows);
    void SetFollowSelection(bool on) {
        follow_ = on;
        watched_.clear();
        watchedValid_ = false;
    }
    void SetSearch(std::string text) {
        search_ = std::move(text);
    }

private:
    /// One line of the tree: a group, an owner, a layer or feature heading, or
    /// a track.
    struct Item {
        std::string key;
        std::string label;
        i32 parent = -1;
        std::vector<u32> children;
        bool track = false;
        edit::TrackRow row;
        /// Hidden by the filters.
        bool hidden = false;
        bool defaultOpen = true;
        /// A layer heading's slot and layer, for its menu.
        u32 slot = ~0u;
        u32 layer = ~0u;
    };

    void Collect(const edit::EditSession& session);
    void GatherFacts(const edit::EditSession& session);
    u32 Add(i32 parent, std::string key, std::string label);
    void AddTrack(i32 parent, const edit::TrackRow& row);
    /// The filters (§9.2): a track that fails them is hidden, and so is a
    /// heading left with nothing under it.
    bool Filter(const edit::EditSession& session, u32 item, bool matchedAbove);
    void Draw(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, u32 item);
    void DrawTrack(edit::EditSession& session, const Item& item);
    void RowMenu(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, const Item& item);
    /// A layer heading's menu: a texture animation added where it has none.
    void LayerMenu(edit::EditSession& session, const Item& item);
    /// Follow selection: the node rows follow the view's selection.
    void FollowNodes(const edit::EditSession& session);
    bool Selected(u32 item) const;
    void Click(u32 item);

    std::vector<Item> items_;
    std::vector<u32> roots_;
    /// The visible lines in drawn order, for Shift+click's range.
    std::vector<u32> order_;
    /// The row clicked this frame, answered once @ref order_ is whole.
    i32 clicked_ = -1;
    std::vector<std::string> selected_;
    std::string anchor_;
    std::vector<edit::TrackRow> shown_;
    std::vector<std::string> pendingSelect_;
    /// Each keyed channel's controller, and its keys in the timeline's
    /// animation: gathered once a frame for every row.
    std::map<u32, edit::Controller> controllers_;
    std::map<u32, u32> keyCounts_;
    /// Each node's events in the timeline's animation, and whether any clip
    /// fires it: an events row has no channel to count by.
    std::map<u32, u32> eventCounts_;
    std::map<u32, bool> eventsAnywhere_;
    bool reveal_ = false;

    std::string search_;
    /// @ref search_ lowered once a frame, rather than once a row.
    std::string needle_;
    bool animatedOnly_ = true;
    bool follow_ = true;
    std::vector<u32> watched_;
    bool watchedValid_ = false;
    const edit::EditSession* session_ = nullptr;
    u32 numbering_ = ~0u;
    /// What the rows were collected on, so they are collected again only when
    /// one of these moves.
    u32 builtGeneration_ = ~0u;
    bool builtFollow_ = false;
    u32 builtClip_ = ~0u;
    std::vector<u32> builtPicked_;
    int builtLanguage_ = -1;
    /// Materials are the drawn profile's set: another profile is another set.
    ::whiteout::models::wem::ProfileId builtProfile_ = ::whiteout::models::wem::ProfileId::Count;
    u32 materialNumbering_ = ~0u;
    u32 meshNumbering_ = ~0u;
    track_ui::NoneConfirm noneConfirm_;
};

} // namespace whiteout::flakes

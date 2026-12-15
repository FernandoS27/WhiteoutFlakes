#pragma once

// ============================================================================
// The Curve Editor tool window's track tree (EDIT_MODE_CURVE_EDITOR_DESIGN.md
// §9): every track of the model under Nodes (nested as Select from List nests
// them, or flat), Materials (the drawn profile's set, layer by layer), Geosets
// and Other; Search, Animated only, Follow selection, the kinds of track and
// the families of node to list (§9.2, §9.5); and the rows selected, whose
// curves the graph shows (§9.3). A row stands for the tracks under it as far as
// the nearest owner — a node for its own tracks and not its children's — and a
// group heading for nothing at all.
// ============================================================================

#include "edit/anim_curves.h"
#include "edit/node_filter.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <array>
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
    /// The kinds of track the Tracks filter lists, a bit each (§9.5).
    enum TrackKind : u8 {
        kPosition = 1u << 0,
        kRotation = 1u << 1,
        kScale = 1u << 2,
        kVisibility = 1u << 3,
        kEvents = 1u << 4,
        kOtherTracks = 1u << 5,
        kAllTracks = (1u << 6) - 1u,
    };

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
    /// The shots' hooks: the Tracks and family filters, and the flat list.
    void SetFiltersForShot(u8 tracks, u32 families, bool flat) {
        tracks_ = tracks;
        families_ = families;
        flat_ = flat;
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
        /// A node's row: the node, the kind it is drawn as and its ink.
        u32 node = ~0u;
        ::whiteout::models::wem::NodeKind kind = ::whiteout::models::wem::NodeKind::Helper;
        u32 ink = 0;
        /// Listed only for a node under it: drawn dimmed, as Select from List
        /// draws one.
        bool context = false;
        /// The search found its own label, which is marked.
        bool found = false;
    };

    void Collect(const edit::EditSession& session);
    void GatherFacts(const edit::EditSession& session);
    u32 Add(i32 parent, std::string key, std::string label);
    void AddTrack(i32 parent, const edit::TrackRow& row);
    /// The filters (§9.2): a track that fails them is hidden, and so is a
    /// heading left with nothing under it. @p taken is false under a node of a
    /// family left out, whose own tracks go while the nodes under it stay.
    bool Filter(u32 item, bool matchedAbove, bool taken);
    /// The filter row's buttons: the Tracks filter and the tree's menu.
    void BuildTracksFilter();
    void BuildTreeMenu(const edit::EditSession& session);
    void Draw(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, u32 item);
    /// A track row's own ink: its name, its controller and its key count.
    void DrawTrack(const Item& item);
    void RowMenu(edit::EditSession& session, CurveEditor& editor, CurveWindow& window, const Item& item);
    /// A node's menu: its curves with its children's, the view's selection, and
    /// the rows under it opened or closed.
    void NodeMenu(edit::EditSession& session, const Item& item);
    /// A group's menu: the rows under it opened or closed.
    void GroupMenu(const Item& item);
    /// A layer heading's menu: a texture animation added where it has none.
    void LayerMenu(edit::EditSession& session, CurveEditor& editor, const Item& item);
    /// Follow selection: the node rows follow the view's selection.
    void FollowNodes(const edit::EditSession& session);
    bool Selected(u32 item) const;
    void Click(u32 item);
    /// Every heading under @p item (all, for -1) opened or closed as the rows
    /// are next drawn.
    void OpenAll(i32 item, bool open) {
        openUnder_ = item;
        openTo_ = open;
        openPending_ = true;
    }
    bool Under(u32 item, i32 root) const;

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
    /// The largest of those counts, and the column it sets aside at the rows'
    /// right edge, so every count is read down one line.
    u32 mostKeys_ = 0;
    f32 countColumn_ = 0.0f;
    /// How many listed nodes each family holds: which chips are worth drawing.
    std::array<u32, static_cast<usize>(edit::NodeFamily::Count)> familyCounts_{};
    bool reveal_ = false;
    /// Expand All or Collapse All, waiting for the rows to be drawn.
    bool openPending_ = false;
    bool openTo_ = true;
    i32 openUnder_ = -1;

    std::string search_;
    /// @ref search_ lowered once a frame, rather than once a row.
    std::string needle_;
    bool animatedOnly_ = true;
    bool follow_ = true;
    /// The Tracks filter: the kinds listed, and only what the timeline's
    /// animation keys.
    u8 tracks_ = kAllTracks;
    bool keyedHere_ = false;
    /// The node families listed (a bit per `edit::NodeFamily`).
    u32 families_ = edit::kAllNodeFamilies;
    /// Nodes listed one under another rather than nested.
    bool flat_ = false;
    std::vector<u32> watched_;
    bool watchedValid_ = false;
    const edit::EditSession* session_ = nullptr;
    u32 numbering_ = ~0u;
    /// What the rows were collected on, so they are collected again only when
    /// one of these moves.
    u32 builtGeneration_ = ~0u;
    bool builtFollow_ = false;
    bool builtFlat_ = false;
    u32 builtClip_ = ~0u;
    std::vector<u32> builtPicked_;
    u32 builtLanguage_ = ~0u; ///< The Localizer's generation the rows were built in.
    /// Materials are the drawn profile's set: another profile is another set.
    ::whiteout::models::wem::ProfileId builtProfile_ = ::whiteout::models::wem::ProfileId::Count;
    u32 materialNumbering_ = ~0u;
    u32 meshNumbering_ = ~0u;
    track_ui::NoneConfirm noneConfirm_;
    track_ui::DefaultValue defaultValue_;
    track_ui::ClearKeys clearKeys_;
};

} // namespace whiteout::flakes

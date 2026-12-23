#pragma once

// ============================================================================
// The lists' shared pieces (EDIT_MODE_REFINEMENT_PLAN.md §4.5): a drop-down
// that is searched by typing, a list of boxes that ticks a run with Shift, and
// the animations' checklist made of the two. What a click picks in a list is
// edit/list_click.h's.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes::edit {
struct TimelineClips; // anim_clip_read.h
}

namespace whiteout::flakes::ui {

/// Whether @p name holds @p typed, letter case aside. Everything holds nothing.
bool NameMatches(std::string_view name, std::string_view typed);

/// ImGui::BeginCombo with a field over its rows, which has the keyboard as it
/// opens: the rows that hold what is typed stay, the arrows walk them, and
/// Enter takes the one lit. A drop-down of few rows gets no field.
///
///     if (ui::SearchCombo combo("##mesh", shown, meshes.size()); combo)
///         for (...)
///             if (combo.Row(name, picked == m))
///                 picked = m;
class SearchCombo {
public:
    /// @p rows: how many it can show.
    SearchCombo(const char* label, const char* preview, usize rows, ImGuiComboFlags flags = 0);
    ~SearchCombo();
    SearchCombo(const SearchCombo&) = delete;
    SearchCombo& operator=(const SearchCombo&) = delete;

    explicit operator bool() const {
        return open_;
    }
    /// Whether a row of this name is up, for what is drawn before it.
    bool Shows(const char* name) const;
    /// A row, up or not; true when it is taken, which closes the drop-down.
    /// @p height for one drawn beside a picture, or 0; @p stay keeps it open.
    bool Row(const char* name, bool selected, bool enabled = true, f32 height = 0.0f, bool stay = false);

private:
    bool open_ = false;
    bool field_ = false;
};

/// @p clips by name in @p combo. True when another than @p clip is taken, into it.
bool AnimationRows(SearchCombo& combo, const ::whiteout::models::wem::Document& document, std::span<const u32> clips,
                   u32& clip);
/// A drop-down of the animations, then the global loops under their header.
/// @p none, when given, is a first row that takes `kInvalidIndex`. True when
/// another than @p clip is taken, into it.
bool AnimationCombo(const char* label, const char* preview, const ::whiteout::models::wem::Document& document,
                    const edit::TimelineClips& clips, u32& clip, const char* none = nullptr);

/// Boxes down a list. One tick sets its row; with Shift it sets every row from
/// the last one ticked to it, all to what it became. A right click on a box has
/// All and None. The holder keeps one across frames.
class TickList {
public:
    void Begin();
    /// @p id's box; @p mixed draws the bar of a box that stands for several.
    /// One not @p offered is drawn greyed, and no run or All takes it.
    void Tick(const char* label, u32 id, bool on, bool mixed = false, bool offered = true);
    struct Change {
        std::vector<u32> rows;
        bool on = false;
    };
    /// After the rows: what the click changes.
    std::optional<Change> End();
    /// All, or None, of the rows Begin and End held last.
    Change Every(bool on) const {
        return {rows_, on};
    }

private:
    std::vector<u32> rows_;
    std::vector<u8> on_;
    std::optional<u32> anchor_;
    std::optional<u32> ticked_;
    bool menu_ = false;
};

/// @p change made to @p list, the ticked ones in order.
void ApplyTicks(const TickList::Change& change, std::vector<u32>& list);

/// One row of an animation checklist.
struct AnimationRow {
    u32 clip = 0;
    std::string_view name;
    f32 seconds = 0.0f;
};

/// The animations a tool works over: a filter with All and None beside it, then
/// a box, the name and the length of each. The box chooses; a click on the name
/// plays it, and the one playing wears the accent.
class AnimationChecklist {
public:
    struct Result {
        bool changed = false;       ///< @p ticked, or @p all, moved.
        std::optional<u32> clicked; ///< The animation whose name was clicked.
    };
    /// @p all, when given, is the tool's *all animations*: every box shows
    /// ticked while it is on, and taking one out leaves the rest ticked and
    /// turns it off. @p nameTip is the names' tooltip, a catalog key or null.
    Result Build(const char* id, std::span<const AnimationRow> rows, std::vector<u32>& ticked, bool* all, u32 playing,
                 f32 height, const char* nameTip = nullptr);

private:
    char filter_[64] = {};
    TickList ticks_;
};

/// Under a list with several rows picked, how many, and that the fields below
/// it are @p name's. Nothing for fewer than two.
void SeveralPicked(usize picked, const char* name);

/// A list's filter and the two buttons that tick what it shows, on one line:
/// 1 for All, 0 for None, or -1.
int FilterWithEvery(char* filter, usize size, const char* hintKey);

} // namespace whiteout::flakes::ui

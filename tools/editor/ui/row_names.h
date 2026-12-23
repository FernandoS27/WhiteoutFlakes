#pragma once

// ============================================================================
// What the lists of named things share (EDIT_MODE_REFINEMENT_PLAN.md §8, step
// 4.8): a row renamed where it stands, its menu with the keys beside the
// words, and whether the list was the last thing clicked, which is when Delete
// is its.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace whiteout::flakes::ui {

class RowNames {
public:
    /// Before the rows, each frame.
    void Begin();
    /// A row was picked, by a click or its menu.
    void Pick() {
        held_ = true;
    }
    /// The list was the last thing clicked.
    bool Held() const;
    void Drop() {
        held_ = false;
    }

    /// The row whose name is typed from now on, by whatever numbers its list
    /// goes by.
    void Rename(u32 row, std::string_view name);
    bool Renaming(u32 row) const {
        return row_ == row;
    }
    bool Renaming() const {
        return row_ != kNone;
    }
    void Stop() {
        row_ = kNone;
    }
    /// The field in the name's place, @p width wide or to the line's end.
    /// Enter or a click elsewhere takes what is typed and Esc drops it: the new
    /// name, once. @p why gives the catalog key of why a name cannot be the
    /// row's, or null; one refused keeps the field up, framed red.
    std::optional<std::string> Field(f32 width = 0.0f, const std::function<const char*(const std::string&)>& why = {});

    struct Asked {
        bool open = false; ///< The menu is up: EndMenu after.
        bool rename = false;
        bool remove = false;
    };
    /// After a row: its menu, with Rename and @p removeKey's word, each with
    /// its key. The caller adds its own items, then calls EndMenu.
    Asked Menu(const char* removeKey = "edit.delete", bool renames = true, bool removes = true);
    static void EndMenu();

private:
    static constexpr u32 kNone = ~0u;
    u32 row_ = kNone;
    std::string typed_;
    std::string was_;
    bool focus_ = false;
    bool held_ = false;
    int frame_ = -2;
};

} // namespace whiteout::flakes::ui

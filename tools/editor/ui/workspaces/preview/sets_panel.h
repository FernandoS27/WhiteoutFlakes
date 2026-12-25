#pragma once

// ============================================================================
// The wardrobe's tab of whole sets, for a game that lists its own
// (Wardrobe::Traits::setsTab): each with the colours of the versions it comes
// in, and of the one picked its versions by name and its pieces. Picking a set
// wears nothing: a piece does, or the button that wears all of them.
// ============================================================================

#include "features/wardrobe.h"

#include <string>
#include <vector>

struct ImVec2;

namespace whiteout::flakes {

struct UiContext;
struct WardrobeView;
namespace ui {
class IconCache;
}

class SetsPanel {
public:
    explicit SetsPanel(UiContext& ctx) : ctx_(ctx) {}
    void Build(Wardrobe& wardrobe, WardrobeView& view, ui::IconCache& icons);

private:
    using Entry = Wardrobe::SetEntry;
    void BuildList(const std::vector<Entry>& sets, WardrobeView& view, bool reveal);
    /// One set's row from @p lo, @p width wide; as tall as RowHeight says.
    void BuildRow(const Entry& set, WardrobeView& view, ImVec2 lo, f32 width);
    static f32 RowHeight(const Entry& set, bool chosen);
    void BuildChosen(Wardrobe& wardrobe, WardrobeView& view, const Entry& set);

    UiContext& ctx_;
    ui::IconCache* icons_ = nullptr; ///< While it is built
    /// The list last shown: another one starts at the set picked.
    std::string shown_;
    /// What stands under the list, as tall as it last was.
    f32 chosen_ = 0.0f;
};

} // namespace whiteout::flakes

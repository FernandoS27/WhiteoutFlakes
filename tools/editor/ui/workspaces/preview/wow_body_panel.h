#pragma once

// ============================================================================
// The wardrobe's left panel for a World of Warcraft character: the race, the
// two bodies, the class and the form, and under them every choice the game's
// character screen has for that body, with a button per group to go to it.
// ============================================================================

#include "features/wow_wardrobe.h"

namespace whiteout::flakes {

struct UiContext;
namespace ui {
class IconCache;
}

class WowBodyPanel {
public:
    WowBodyPanel(UiContext& ctx, ui::IconCache& icons) : ctx_(ctx), icons_(icons) {}
    void Build(WowWardrobe& wardrobe);

private:
    void BuildWho(WowWardrobe& wardrobe);
    void BuildForms(WowWardrobe& wardrobe);
    void BuildGroups(const std::vector<WowWardrobe::Group>& groups, WowWardrobe& wardrobe);
    void BuildOption(WowWardrobe& wardrobe, const WowWardrobe::BodyOption& option, bool head);

    UiContext& ctx_;
    ui::IconCache& icons_;
    /// The group last gone to, and whether the list has yet to move there.
    u32 group_ = 0;
    bool go_ = false;
};

} // namespace whiteout::flakes

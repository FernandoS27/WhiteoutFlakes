#pragma once

// ============================================================================
// The wardrobe's left panel, for a Diablo IV player: the class and the gender,
// the game's ready-made characters, and each choice of the body with a grid of
// its own under its name.
// ============================================================================

#include "features/d4_wardrobe.h"

namespace whiteout::flakes {

struct UiContext;
namespace ui {
class IconCache;
}

class D4BodyPanel {
public:
    D4BodyPanel(UiContext& ctx, ui::IconCache& icons) : ctx_(ctx), icons_(icons) {}
    void Build(D4Wardrobe& wardrobe);

private:
    struct Row;
    static const Row kRows[];

    void BuildClass(D4Wardrobe& wardrobe);
    void BuildReadyMade(D4Wardrobe& wardrobe);
    void BuildRow(D4Wardrobe& wardrobe, const Row& row);
    void BuildForm(D4Wardrobe& wardrobe);

    UiContext& ctx_;
    ui::IconCache& icons_;
};

} // namespace whiteout::flakes

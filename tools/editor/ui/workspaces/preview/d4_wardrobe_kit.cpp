#include "ui/workspaces/preview/d4_wardrobe_kit.h"

#include "app/viewer_app.h"
#include "documents/d4_wardrobe_state.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "features/game_features.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/icon_cache.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace whiteout::flakes {

namespace {

D4WardrobeState& StateOf(const UiContext& ctx) {
    return *ctx.app.Documents().ActiveState().d4Wardrobe;
}

/// The frame of a look of quality @p quality, after the game's colours.
ImU32 QualityInk(i32 quality) {
    switch (quality) {
    case 1:
        return IM_COL32(198, 117, 48, 255); // legendary
    case 2:
        return IM_COL32(183, 154, 104, 255); // unique
    case 3:
        return IM_COL32(74, 156, 74, 255); // set
    case 4:
        return IM_COL32(149, 88, 170, 255); // mythic
    default:
        return 0;
    }
}

} // namespace

D4Wardrobe::Kind D4WardrobeUp(const ViewerApp& app) {
    using Kind = D4Wardrobe::Kind;
    if (app.Documents().Count() == 0 || !app.Documents().ActiveState().d4Wardrobe->open ||
        app.Edit().ActiveWorkspace() != Workspace::Preview)
        return Kind::None;
    const D4Wardrobe* d4 = app.Features().D4Outfit();
    const Kind who = d4 ? d4->Who() : Kind::None;
    return who == Kind::Npc ? Kind::None : who;
}

bool D4BodyPanelUp(const ViewerApp& app) {
    return D4WardrobeUp(app) == D4Wardrobe::Kind::Player;
}

bool D4InventoryPanelUp(const ViewerApp& app) {
    return D4WardrobeUp(app) != D4Wardrobe::Kind::None;
}

bool D4LooksRead(D4Wardrobe& wardrobe) {
    const D4Wardrobe::Catalogue read = wardrobe.Read();
    if (read.stage == D4Wardrobe::Stage::Ready)
        return true;
    if (read.stage == D4Wardrobe::Stage::Failed) {
        ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.unread"));
        return false;
    }
    ui::WrappedTextDisabled(i18n::tr("d4_wardrobe.reading"));
    if (read.fraction >= 0.0f)
        ImGui::ProgressBar(read.fraction, ImVec2(-1.0f, std::floor(ImGui::GetFrameHeight() * 0.35f)), "");
    return false;
}

ui::GridCell D4GridCell(ui::IconCache& icons, const D4Wardrobe::Cell& cell, u32 glyph) {
    ui::GridCell out;
    out.picture = icons.Find(cell.icon);
    if (out.picture.width == 0)
        out.glyph = icons.Find(glyph);
    out.swatches = cell.swatches;
    for (usize s = 0; s < cell.swatches; ++s)
        out.swatch[s] = IM_COL32(cell.swatch[s][0], cell.swatch[s][1], cell.swatch[s][2], 255);
    out.frame = QualityInk(cell.quality);
    return out;
}

ui::GridCell D4NoneCell(ui::IconCache& icons) {
    ui::GridCell out;
    out.glyph = icons.Find(D4Wardrobe::kNoneIcon);
    return out;
}

const std::string& D4CellName(const D4Wardrobe::Cell& cell) {
    return cell.name.empty() ? cell.file : cell.name;
}

const char* D4OriginKey(D4Wardrobe::Origin origin) {
    static constexpr std::array<const char*, D4Wardrobe::kOrigins> kKeys = {
        "d4_wardrobe.origin.found",     "d4_wardrobe.origin.shop",      "d4_wardrobe.origin.season",
        "d4_wardrobe.origin.reliquary", "d4_wardrobe.origin.expansion", "d4_wardrobe.origin.achievement"};
    return kKeys[std::min(static_cast<usize>(origin), kKeys.size() - 1)];
}

void D4CellTip(const D4Wardrobe::Cell& cell, const char* title) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(title);
    if (!cell.set.empty() && cell.set != title)
        ImGui::TextUnformatted(cell.set.c_str());
    if (cell.origin != D4Wardrobe::Origin::Found)
        ImGui::TextDisabled("%s", i18n::tr(D4OriginKey(cell.origin)));
    // What a mod or another tool calls it.
    if (!cell.file.empty() && cell.file != title)
        ImGui::TextDisabled("%s", cell.file.c_str());
    ImGui::EndTooltip();
}

ImVec2 D4LookCell(f32 width) {
    const f32 side = ui::IconGridSide(ImGui::GetFontSize() * 4.2f, 5, width);
    return ImVec2(side, std::floor(side * 1.5f));
}

void D4FollowChoice(UiContext& ctx, const D4Wardrobe& wardrobe, i32 slot) {
    if (!StateOf(ctx).follow)
        return;
    Vector3f lo, hi;
    // No helm leaves the head to look at.
    if (wardrobe.Bounds(slot, lo, hi) || (slot == D4Wardrobe::kHelm && wardrobe.Bounds(-1, lo, hi)))
        ui::FrameWorldBounds(ctx.app, lo, hi);
    else
        ctx.app.Playback().FrameFocusActor(true);
}

void D4FollowButton(UiContext& ctx, const D4Wardrobe& wardrobe, i32 slot) {
    D4WardrobeState& state = StateOf(ctx);
    if (ui::RibbonIconButton("##d4follow", ui::Icon::FrameSelected, i18n::tr("d4_wardrobe.follow.tip"), true,
                             state.follow) != ui::RibbonPress::Main)
        return;
    state.follow = !state.follow;
    if (state.follow)
        D4FollowChoice(ctx, wardrobe, slot);
    else
        ctx.app.Playback().FrameFocusActor(true);
}

} // namespace whiteout::flakes

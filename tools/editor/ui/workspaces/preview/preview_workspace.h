#pragma once

// The Preview workspace to the shell: the model as the viewer shows it outside
// Edit Mode, its Look group, and the wardrobe: the inventory of a Diablo or a
// World of Warcraft player, and beside it the body the game lets one choose. Its
// Playback and Scene groups, and Frame's key, are the shell's.

#include "ui/icon_cache.h"
#include "ui/wc3_tileset.h"
#include "ui/workspaces/preview/d2r_parts_popup.h"
#include "ui/workspaces/preview/d4_body_panel.h"
#include "ui/workspaces/preview/inventory_panel.h"
#include "ui/workspaces/preview/wow_body_panel.h"
#include "ui/workspaces/workspace_ui.h"

#include <cstring>

namespace whiteout::flakes {

class WowAppearance;
namespace shots {
struct PreviewShots;
}

class PreviewWorkspace final : public WorkspaceUi {
public:
    explicit PreviewWorkspace(UiContext& ctx);

    /// The Look group (preview_ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    /// The wardrobe's, while it is open.
    void Panels(UiFrame& frame) override;
    bool Keys(const ShortcutFrame& keys) override;
    void Shutdown() override;

    /// Whether a panel still waits for pictures: a shot does too.
    bool Loading() const {
        return loading_;
    }

private:
    /// Its shot scenarios (harness/shots/shots_preview.cpp).
    friend struct shots::PreviewShots;

    void BuildWc3Look();
    void BuildWowControls(WowAppearance& wow);
    void BuildWmoDoodadSets(WowAppearance& wow);
    void BuildD2rParts();
    void BuildOwParts();
    void BuildWardrobe();
    void BuildD4NpcLooks(D4Wardrobe& wardrobe);
    void ToggleWardrobe(Wardrobe& wardrobe);
    void BuildD4Clip();
    void BuildD4Effects();
    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    ui::Wc3TilesetMenus tileset_;
    D2rPartsPopup d2rParts_;
    /// A game's pictures go by its own numbers, so each has a cache.
    ui::IconCache d3Icons_, d4Icons_, wowIcons_;
    D4BodyPanel d4Body_;
    WowBodyPanel wowBody_;
    InventoryPanel inventory_;
    bool loading_ = false;
    /// Whether a list or a menu was up last frame: Escape was for it.
    bool popup_ = false;
    /// `--ui-shot`'s: one of the group's popups held open, re-requested every
    /// frame, because a window appearing takes focus and closes popups.
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes

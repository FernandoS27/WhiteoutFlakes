#pragma once

// The Preview workspace to the shell: the model as the viewer shows it outside
// Edit Mode, its Look group, and the two panels of a Diablo IV player's or
// mount's wardrobe. Its Playback and Scene groups, and Frame's key, are the
// shell's.

#include "ui/icon_cache.h"
#include "ui/workspaces/preview/d2r_parts_popup.h"
#include "ui/workspaces/preview/d3_equip_popup.h"
#include "ui/workspaces/preview/d4_body_panel.h"
#include "ui/workspaces/preview/d4_inventory_panel.h"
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
    void BuildD3Equip();
    void BuildD2rParts();
    void BuildOwParts();
    void BuildD4Wardrobe();
    void BuildD4NpcLooks(D4Wardrobe& wardrobe);
    void ToggleD4Wardrobe(D4Wardrobe& wardrobe);
    void BuildD4Clip();
    void BuildD4Effects();
    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    D3EquipPopup d3Equip_;
    D2rPartsPopup d2rParts_;
    ui::IconCache icons_;
    D4BodyPanel d4Body_;
    D4InventoryPanel d4Inventory_;
    bool loading_ = false;
    /// Whether a list or a menu was up last frame: Escape was for it.
    bool popup_ = false;
    /// `--ui-shot`'s: one of the group's popups held open, re-requested every
    /// frame, because a window appearing takes focus and closes popups.
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes

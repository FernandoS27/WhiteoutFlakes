#pragma once

// The Preview workspace to the shell: the model as the viewer shows it outside
// Edit Mode, and its Look group. Its Playback and Scene groups, and Frame's
// key, are the shell's.

#include "ui/workspaces/preview/d2r_parts_popup.h"
#include "ui/workspaces/preview/d3_equip_popup.h"
#include "ui/workspaces/preview/d4_wardrobe_popup.h"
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
    void BuildD4Clip();
    void BuildD4Effects();
    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    D3EquipPopup d3Equip_;
    D2rPartsPopup d2rParts_;
    D4WardrobePopup d4Wardrobe_;
    /// `--ui-shot`'s: one of the group's popups held open, re-requested every
    /// frame, because a window appearing takes focus and closes popups.
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes

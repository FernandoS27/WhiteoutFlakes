#include "ui/workspaces/preview/preview_workspace.h"

#include "app/viewer_app.h"
#include "documents/d4_wardrobe_state.h"
#include "documents/document_manager.h"
#include "features/game_features.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/workspaces/preview/d4_wardrobe_kit.h"

#include <imgui.h>

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

PreviewWorkspace::PreviewWorkspace(UiContext& ctx)
    : WorkspaceUi(Workspace::Preview), ctx_(ctx), icons_(ctx.app.Service()), d4Body_(ctx, icons_),
      d4Inventory_(ctx, icons_) {}

void PreviewWorkspace::Panels(UiFrame&) {
    loading_ = false;
    if (!D4InventoryPanelUp(ctx_.app))
        return;
    D4Wardrobe& d4 = *ctx_.app.Features().D4Outfit();
    for (D4Wardrobe::IconImage& image : d4.TakeIcons())
        icons_.Put(image.handle, image.width, image.height, std::move(image.pixels));
    if (D4BodyPanelUp(ctx_.app))
        d4Body_.Build(d4);
    d4Inventory_.Build(d4);
    d4.WantIcons(icons_.EndFrame());
    loading_ = icons_.Waiting();
    popup_ = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
}

bool PreviewWorkspace::Keys(const ShortcutFrame& keys) {
    D4Wardrobe* d4 = ctx_.app.Features().D4Outfit();
    if (!d4 || keys.asking || keys.editing)
        return false;
    const D4Wardrobe::Kind who = d4->Who();
    if (who != D4Wardrobe::Kind::Player && who != D4Wardrobe::Kind::Mount)
        return false;
    if (Pressed(Hotkey::Wardrobe) || (Pressed(Hotkey::Cancel) && keys.state.d4Wardrobe->open && !popup_))
        ToggleD4Wardrobe(*d4);
    else if (Pressed(Hotkey::Undo))
        d4->Undo();
    else if (Pressed(Hotkey::Redo))
        d4->Redo();
    else
        return false;
    return true;
}

void PreviewWorkspace::ToggleD4Wardrobe(D4Wardrobe& wardrobe) {
    bool& open = ctx_.app.Documents().ActiveState().d4Wardrobe->open;
    open = !open;
    if (open)
        wardrobe.Stand();
}

void PreviewWorkspace::Shutdown() {
    icons_.Release();
}

} // namespace whiteout::flakes

#include "ui/workspaces/preview/preview_workspace.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/wardrobe_state.h"
#include "features/game_features.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/workspaces/preview/body_panel.h"
#include "ui/workspaces/preview/wardrobe_kit.h"

#include <imgui.h>

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

PreviewWorkspace::PreviewWorkspace(UiContext& ctx)
    : WorkspaceUi(Workspace::Preview), ctx_(ctx), tileset_(ctx), d3Icons_(ctx.app.Service()),
      d4Icons_(ctx.app.Service()), wowIcons_(ctx.app.Service()), d4Body_(ctx, d4Icons_),
      wowBody_(ctx, wowIcons_), inventory_(ctx) {}

void PreviewWorkspace::Panels(UiFrame&) {
    loading_ = false;
    Wardrobe* wardrobe = WardrobeUp(ctx_.app);
    if (!wardrobe)
        return;
    D4Wardrobe* d4 = ctx_.app.Features().D4Outfit();
    WowWardrobe* wow = ctx_.app.Features().WowOutfit();
    ui::IconCache& icons = wardrobe == d4 ? d4Icons_ : wardrobe == wow ? wowIcons_ : d3Icons_;
    for (Wardrobe::IconImage& image : wardrobe->TakeIcons())
        icons.Put(image.handle, image.width, image.height, std::move(image.pixels));
    if (BodyPanelUp(ctx_.app)) {
        if (wardrobe == wow)
            wowBody_.Build(*wow);
        else
            d4Body_.Build(*d4);
    }
    inventory_.Build(*wardrobe, icons);
    wardrobe->WantIcons(icons.EndFrame());
    loading_ = icons.Waiting();
    popup_ = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
}

bool PreviewWorkspace::Keys(const ShortcutFrame& keys) {
    if (keys.asking || keys.editing)
        return false;
    Wardrobe* wardrobe = ctx_.app.Features().Dressing();
    if (!wardrobe)
        return false;
    if (Pressed(Hotkey::Wardrobe) || (Pressed(Hotkey::Cancel) && keys.state.wardrobe->open && !popup_))
        ToggleWardrobe(*wardrobe);
    else if (Pressed(Hotkey::Undo))
        wardrobe->Undo();
    else if (Pressed(Hotkey::Redo))
        wardrobe->Redo();
    else
        return false;
    return true;
}

void PreviewWorkspace::ToggleWardrobe(Wardrobe& wardrobe) {
    bool& open = WardrobeViewOf(ctx_.app).open;
    open = !open;
    if (open)
        wardrobe.Stand();
}

void PreviewWorkspace::Shutdown() {
    d3Icons_.Release();
    d4Icons_.Release();
    wowIcons_.Release();
}

} // namespace whiteout::flakes

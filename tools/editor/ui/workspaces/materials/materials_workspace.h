#pragma once

// The Materials workspace to the shell (EDIT_MODE_MATERIALS_DESIGN.md): its
// panel, the two lists and the forms of what they select, its ribbon groups
// and its key.

#include "ui/workspaces/materials/material_panel.h"
#include "ui/workspaces/workspace_ui.h"

#include <cstring>

namespace whiteout::flakes {

class CurveEditor;
class ElementOverlay;
namespace shots {
struct MaterialsShots;
}

class MaterialsWorkspace final : public WorkspaceUi {
public:
    /// Its panel keys a layer's texture animation in the Curve Editor and runs
    /// Re-bake over the element views (services both).
    MaterialsWorkspace(UiContext& ctx, CurveEditor& curveEditor, ElementOverlay& elements);

    bool Keys(const ShortcutFrame& keys) override;
    /// Library and Preview (material_ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    /// A go-to's material or texture: the panel's tab that lists it.
    void Show(const UiContext::GoToRequest& go) override;
    /// The texture images and preview cells the frame asked for.
    bool RenderOffscreen(f32 dt) override;
    void Shutdown() override;
    /// The row of the list that is up, asked first when something uses it.
    bool Delete(edit::EditSession& session) override;

private:
    /// Its shot scenarios (harness/shots/shots_materials.cpp).
    friend struct shots::MaterialsShots;

    /// New, Copy, Delete, Rename and Purge, for whichever list the panel shows.
    void BuildLibraryGroup();
    /// The sample's options: shape, backdrop, tiling, Animate and the view.
    void BuildPreviewGroup();
    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    MaterialPanel panel_;
    /// `--ui-shot`'s: a group's popup held open, re-requested every frame,
    /// because a window appearing takes focus and closes popups.
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes

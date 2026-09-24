#pragma once

// The UV wheel (EDIT_MODE_UV_DESIGN.md §10.5): `edit/uv_wheel_commands`' rings
// in a `WheelPopup`, opened by a quick right click in the 3D view or in the UV
// window's canvas, and what each entry runs.

#include "edit/uv_wheel_commands.h"
#include "ui/wheel_popup.h"

#include <imgui.h>

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;
class UvPanel;
class UvWindow;

namespace edit {
class EditSession;
}

class UvWheel {
public:
    UvWheel(UiContext& ctx, UvOverlay& overlay, UvWindow& window, UvPanel& panel);

    void Build();
    bool IsOpen() const {
        return popup_.IsOpen();
    }

private:
    edit::UvWheelState State(const edit::EditSession& session) const;
    void Run(edit::EditSession& session, u32 id);

    UiContext& ctx_;
    UvOverlay& overlay_;
    UvWindow& window_;
    UvPanel& panel_;
    WheelPopup popup_{"##uvwheel"};
    const edit::EditSession* session_ = nullptr;
    ImVec2 at_{0, 0};
};

} // namespace whiteout::flakes

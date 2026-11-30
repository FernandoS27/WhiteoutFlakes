#pragma once

// The UV wheel (EDIT_MODE_UV_REDESIGN.md §14.8): `edit/uv_wheel_commands`' rings
// in a `WheelPopup`, opened by a quick right click in the 3D view or in the UV
// window's canvas; the ring the selection had when it opened, the edge under
// the pointer then for Path to here, the last named command at the centre, and
// what each entry runs.

#include "edit/uv_wheel_commands.h"
#include "ui/wheel_popup.h"

#include <imgui.h>

#include <string>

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
    /// Down, with the tab it opened on forgotten: every frame it is not up.
    void StandDown();
    bool IsOpen() const {
        return popup_.IsOpen();
    }

private:
    edit::UvWheelState State(edit::EditSession& session) const;
    void Run(edit::EditSession& session, u32 id, const std::string& label);

    UiContext& ctx_;
    UvOverlay& overlay_;
    UvWindow& window_;
    UvPanel& panel_;
    WheelPopup popup_{"##uvwheel"};
    const edit::EditSession* session_ = nullptr;
    ImVec2 at_{0, 0};
    /// Read as it opens and held while it is up (R§14.8).
    edit::UvRingKind kind_ = edit::UvRingKind::Nothing;
    bool edgeAtPointer_ = false;
    bool fromWindow_ = false;
};

} // namespace whiteout::flakes

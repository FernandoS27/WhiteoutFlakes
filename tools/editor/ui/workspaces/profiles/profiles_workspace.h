#pragma once

// The Profiles workspace to the shell (EDIT_MODE_SC2_PROFILE_DESIGN.md): its
// panel, the profiles the model carries and which one it is edited as, and its
// ribbon group, which acts on the panel's row.

#include "ui/workspaces/profiles/profile_panel.h"
#include "ui/workspaces/workspace_ui.h"

#include <cstring>

namespace whiteout::flakes {

namespace shots {
struct ProfilesShots;
}

class ProfilesWorkspace final : public WorkspaceUi {
public:
    explicit ProfilesWorkspace(UiContext& ctx);

    /// Add, Make Active and Delete, on the panel's row (profile_ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    /// The panel's row, as the group's Delete removes it.
    bool Delete(edit::EditSession& session) override;

private:
    /// Its shot scenarios (harness/shots/shots_profiles.cpp).
    friend struct shots::ProfilesShots;

    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    ProfilePanel panel_;
    /// `--ui-shot`'s: the group's popup held open, re-requested every frame,
    /// because a window appearing takes focus and closes popups.
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes

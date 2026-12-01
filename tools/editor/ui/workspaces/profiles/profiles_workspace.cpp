#include "ui/workspaces/profiles/profiles_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"

namespace whiteout::flakes {

ProfilesWorkspace::ProfilesWorkspace(UiContext& ctx) : WorkspaceUi(Workspace::Profiles), ctx_(ctx), panel_(ctx) {}

void ProfilesWorkspace::Panels(UiFrame&) {
    panel_.Build();
}

bool ProfilesWorkspace::Delete(edit::EditSession& session) {
    ctx_.app.Edit().RemoveProfile(panel_.Selected(session));
    return true;
}

} // namespace whiteout::flakes

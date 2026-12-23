// The Profiles workspace's shot scenarios: a friend of its module.

#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "edit/profile_mask.h"
#include "ui/workspaces/profiles/profile_panel.h"
#include "ui/workspaces/profiles/profiles_workspace.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace shots {

/// What ProfilesWorkspace names a friend.
struct ProfilesShots {
    static bool Open(const ShotHost& host, std::string_view panel);
};

} // namespace shots

// The Profiles workspace. `edit-profiles` is the workspace as it opens and
// `-add` holds the Add menu open. `-generic` adds Generic, derived from the
// active profile, and selects it. `-generic-only` then makes it active and
// deletes both Warcraft III sets, so the actor is Generic's own Reforged
// derive. `-switch` makes the other Warcraft III profile the active one,
// deriving it first on a model without it, so the actor behind the panel is the
// other file in the other render mode. `-deleted` deletes the Warcraft III
// profile that is not active, on a model carrying both.
bool shots::ProfilesShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    ProfilesWorkspace& workspace = static_cast<ProfilesWorkspace&>(host.Module(Workspace::Profiles));
    ProfilePanel& profilePanel = workspace.panel_;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Profiles);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::ProfileId active = session->Profile();
    if (panel == "edit-profiles")
        return true;
    if (panel == "edit-profiles-add") {
        workspace.shotPopup_ = "##profileadd";
        return true;
    }
    if (panel == "edit-profiles-cross") {
        const wem::ProfileId profile = wem::IsWc3(active) ? wem::ProfileId::Sc2 : wem::ProfileId::Wc3Reforged;
        profilePanel.Select(profile);
        profilePanel.RequestAdd(profile, active);
        return true;
    }
    if (panel == "edit-profiles-generic") {
        profilePanel.Select(wem::ProfileId::Generic);
        return app.Edit().AddProfile(wem::ProfileId::Generic, active);
    }
    if (panel == "edit-profiles-generic-only") {
        profilePanel.Select(wem::ProfileId::Generic);
        if (!session->Document().carries(wem::ProfileId::Generic) &&
            !app.Edit().AddProfile(wem::ProfileId::Generic, active))
            return false;
        if (!app.Edit().ActivateProfile(wem::ProfileId::Generic))
            return false;
        for (const wem::ProfileId wc3 :
             {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged, wem::ProfileId::Wc3Definitive})
            if (session->Document().carries(wc3) && !app.Edit().RemoveProfile(wc3))
                return false;
        // Delete leaves the rebuild to the next tick, which a shot does not run.
        return app.Edit().Apply();
    }
    // Convert's: the HD set under the other name, selected. A classic model
    // has none to rename, and shows the row it would be on.
    if (panel == "edit-profiles-definitive") {
        const wem::ProfileId to = active == wem::ProfileId::Wc3Definitive ? wem::ProfileId::Wc3Reforged
                                                                          : wem::ProfileId::Wc3Definitive;
        profilePanel.Select(to);
        if (edit::CanConvertProfile(session->Document(), to) != edit::ProfileRefusal::None)
            return true;
        return app.Edit().ConvertProfile(to);
    }
    const wem::ProfileId other = wem::IsWc3Hd(active) ? wem::ProfileId::Wc3Classic : wem::ProfileId::Wc3Reforged;
    if (panel == "edit-profiles-switch") {
        if (!session->Document().carries(other) && !app.Edit().AddProfile(other, active))
            return false;
        profilePanel.Select(other);
        return app.Edit().ActivateProfile(other);
    }
    // What the profile beside the active one leaves out: a mesh, a node that
    // stays as a helper and one that does not; and the helper is out of the
    // active one too, so its arrow has nowhere to go.
    if (panel == "edit-profiles-left-out") {
        if (!AddSiblingProfileForShot(*session))
            return false;
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        const wem::NodeTree& tree = model.nodes;
        std::vector<u32> nodes;
        for (u32 i = 0; i < tree.size() && nodes.empty(); ++i)
            if (tree.nodes[i].parent < tree.size() && !tree.children(i).empty())
                nodes.push_back(i);
        for (u32 i = tree.size(); i-- > 0 && nodes.size() < 3;)
            if (tree.children(i).empty())
                nodes.push_back(i);
        const auto beside = std::find_if(edit::kWorkspaceProfiles.begin(), edit::kWorkspaceProfiles.end(),
                                         [&](wem::ProfileId p) { return p != active && session->Document().carries(p); });
        if (nodes.empty() || model.meshes.empty() || beside == edit::kWorkspaceProfiles.end())
            return false;
        profilePanel.Select(*beside);
        const wem::ProfileMask bits = edit::ProfileMaskBits(session->Document(), *beside);
        const std::vector<u32> mesh = {0};
        const std::vector<u32> helper = {nodes.front()};
        return session->Commit(edit::SetMeshProfiles(session->Document(), session->ModelIndex(), mesh, bits, false)) &&
               session->Commit(edit::SetNodeProfiles(session->Document(), session->ModelIndex(), nodes, bits, false)) &&
               session->Commit(edit::SetNodeProfiles(session->Document(), session->ModelIndex(), helper,
                                                     wem::ProfileBit(session->DrawnProfile()), false)) &&
               app.Edit().Apply();
    }
    if (panel == "edit-profiles-deleted") {
        profilePanel.Select(other);
        return app.Edit().RemoveProfile(other);
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    // The Profiles workspace (EDIT_MODE_SC2_PROFILE_DESIGN.md): Kael'thas carries
    // Reforged alone, so -switch derives Classic first and -definitive renames
    // the HD set; the house sample carries Reforged and Classic, the two sets
    // -deleted and -generic-only take away.
    {.name = "edit-profiles"},
    {.name = "edit-profiles-add"},
    {.name = "edit-profiles-generic"},
    {.name = "edit-profiles-generic-only", .model = "$SAMPLES/SimpleHousePainted.wem"},
    {.name = "edit-profiles-switch"},
    {.name = "edit-profiles-deleted", .model = "$SAMPLES/SimpleHousePainted.wem"},
    {.name = "edit-profiles-definitive"},
    {.name = "edit-profiles-left-out"},

    // The Add across games, both ways: StarCraft II's from Warcraft III, and
    // Reforged's from StarCraft.
    {.name = "edit-profiles-cross"},
    {.id = "edit-profiles-cross-sc2",
     .name = "edit-profiles-cross",
     .model = "$SC2/marinetychus.m3"},

    // Hovered, the active profile's Delete says why it is refused; measured on
    // edit-profiles at 1280 on Kael'thas.
    {.id = "edit-profiles-delete-hover",
     .name = "edit-profiles",
     .args = "--ui-shot-pointer 1063 494"},
};

} // namespace

const ShotScenario kProfilesShots{"profiles", kRows, &ProfilesShots::Open};

} // namespace shots

} // namespace whiteout::flakes

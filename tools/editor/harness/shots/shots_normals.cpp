// The Normals workspace's shot scenarios: a friend of its module.

#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/viewport_profile.h"
#include "ui/workspaces/normals/normals_overlay.h"
#include "ui/workspaces/normals/normals_panel.h"
#include "ui/workspaces/normals/normals_wheel.h"
#include "ui/workspaces/normals/normals_workspace.h"

#include <imgui.h>

#include <utility>

namespace whiteout::flakes::shots {

/// What NormalsWorkspace, its panel and its wheel name a friend.
struct NormalsShots {
    static bool Open(const ShotHost& host, std::string_view panel);
};

// The Normals workspace's shots (EDIT_MODE_NORMALS_PLAN.md N3 step 12):
// `edit-normals` the workspace as it opens, in Clay with hard edges bold;
// `-groups` the smooth groups tinted; `-lines` a line a fan; `-check` the
// panel's Check card open; `-aim` the Aim handle out over everything selected;
// `-wheel` the ring held open, and `-wheel-level`, `-wheel-select` and
// `-wheel-view` each second ring over it.
bool NormalsShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    NormalsWorkspace& normals = static_cast<NormalsWorkspace&>(host.Module(Workspace::Normals));
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Normals);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    // A saved setting, as the skin shots say.
    app.Views().Of(Workspace::Normals) = {};
    edit::NormalsViewOptions& options = normals.overlay_.Options(*session);
    options = edit::NormalsViewOptions{};
    if (panel == "edit-normals-groups")
        options.groups = true;
    else if (panel == "edit-normals-lines")
        options.lines = true;
    else if (panel == "edit-normals-check")
        normals.panel_.open_[3] = true; // the Check card, so its rows are in the picture
    else if (panel == "edit-normals-aim") {
        options.autoLevel = false;
        session->SetLevel(edit::MeshLevel::Mesh);
        options.tool = edit::NormalsTool::Aim;
    }
    constexpr std::pair<std::string_view, edit::NormalsSubmenu> kWheelShots[] = {
        {"edit-normals-wheel", edit::NormalsSubmenu::None},
        {"edit-normals-wheel-level", edit::NormalsSubmenu::Level},
        {"edit-normals-wheel-select", edit::NormalsSubmenu::Select},
        {"edit-normals-wheel-view", edit::NormalsSubmenu::View},
    };
    // Away from the middle, as the Mesh wheel's shots stand. The request stays
    // set, and the wheel opens on it every frame until it stands down.
    for (const auto& [name, submenu] : kWheelShots) {
        if (panel == name) {
            NormalsWheel& wheel = normals.wheel_;
            wheel.shotHold_ = true;
            wheel.shotSubmenu_ = submenu;
            wheel.shotAt_ = ImVec2(420.0f, 330.0f);
        }
    }
    return true;
}

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-normals"},
    {.name = "edit-normals-groups"},
    {.name = "edit-normals-lines"},
    {.name = "edit-normals-check"},
    {.name = "edit-normals-aim"},
    {.name = "edit-normals-wheel"},
    {.name = "edit-normals-wheel-level"},
    {.name = "edit-normals-wheel-select"},
    {.name = "edit-normals-wheel-view"},

    // The Normals workspace's one pointer row: a click on the robe's edge under
    // (640, 450), measured on edit-normals at 1280, which picks it.
    {.id = "edit-normals-pick",
     .name = "edit-normals",
     .args = "--ui-shot-drag 640 450 640 450 --ui-shot-drop"},
};

} // namespace

const ShotScenario kNormalsShots{"normals", kRows, &NormalsShots::Open};

} // namespace whiteout::flakes::shots

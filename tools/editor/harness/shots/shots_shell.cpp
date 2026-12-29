// ViewerUI's shot scenarios (harness/ui_shot.h) that are the shell's: the entry
// every shot passes through, the menus, dialogs and settings windows, the
// layout, and the second hook after the model has settled.

#include "ui/viewer_ui.h"
#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/timeline_state.h"
#include "features/game_features.h"
#include "features/sc2_animation_files.h"
#include "imgui_window_chrome.h"
#include "renderer/render_service.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/preview/preview_workspace.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstdlib>
#include <optional>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using shots::ShotPlate;
namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using shots::ShotPlate;
using shots::ShotShape;

// The workspace layout (ui/workspace_layout.h, imgui_window_chrome.h), in
// Nodes: `-wide` its panel dragged to 520 pixels, `-floating` torn off,
// `-minimized` it and Select from List waiting in the tray, `-maximized` Select
// from List filling the view, `-rail` the rail's tabs dragged into another
// order (Workshop first, Mesh last).
bool ViewerUI::OpenLayoutForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Nodes);
    if (panel == "edit-layout-wide") {
        ui::ArrangePanelForShot(Workspace::Nodes, 520.0f, false, false);
    } else if (panel == "edit-layout-floating") {
        ui::ArrangePanelForShot(Workspace::Nodes, 0.0f, true, false, ImVec2(520.0f, 210.0f), ImVec2(330.0f, 470.0f));
    } else if (panel == "edit-layout-minimized") {
        nodeList_.Open();
        ui::ArrangePanelForShot(Workspace::Nodes, 0.0f, false, true);
        ui::SetWindowMinimized(ImHashStr("###nodelist"), true);
    } else if (panel == "edit-layout-maximized") {
        nodeList_.Open();
        ui::SetWindowMaximized(ImHashStr("###nodelist"), true);
    } else if (panel == "edit-layout-rail") {
        ui::SetRailOrder({Workspace::Workshop, Workspace::Nodes, Workspace::Uv, Workspace::Normals, Workspace::Skin,
                          Workspace::Physics, Workspace::Materials, Workspace::Effects, Workspace::Animations,
                          Workspace::Profiles, Workspace::Mesh});
    } else {
        return false;
    }
    return true;
}

namespace {

// A game's settings page, and its storage half (`-io`).
struct SettingsShot {
    std::string_view name;
    ProductId game;
    bool io;
};
constexpr SettingsShot kSettings[] = {
    {"settings-wc3", ProductId::Wc3, false}, {"settings-wc3-io", ProductId::Wc3, true},
    {"settings-sc2", ProductId::Sc2, false}, {"settings-sc2-io", ProductId::Sc2, true},
    {"settings-wow", ProductId::Wow, false}, {"settings-wow-io", ProductId::Wow, true},
    {"settings-d3", ProductId::D3, false},   {"settings-d3-io", ProductId::D3, true},
    {"settings-d2r", ProductId::D2r, false}, {"settings-d2r-io", ProductId::D2r, true},
    {"settings-d4", ProductId::D4, false},   {"settings-d4-io", ProductId::D4, true},
    {"settings-ow", ProductId::Overwatch, false}, {"settings-ow-io", ProductId::Overwatch, true},
};

} // namespace

bool ViewerUI::OpenPanelForShot(std::string_view panel) {
    // Whatever the user arranged, a shot is of the default layout.
    ui::UseDefaultLayoutForShot();
    struct MenuShot {
        std::string_view name;
        const char* key;
    };
    constexpr MenuShot kMenus[] = {{"menu-tools", "menu.tools"},
                                   {"menu-preferences", "menu.preferences"},
                                   {"menu-language", "menu.language"},
                                   {"menu-help", "menu.help"}};

    ViewerApp& app = ctx_.app;
    // The Storage Explorer where the settings left it, over whatever is open.
    if (panel == "storage-explorer") {
        app.Explorer().SetOpen(true);
        return true;
    }
    // Effects' names first: the plates' block below would take edit-effects-view.
    if (panel.rfind("edit-effects", 0) == 0) {
        const bool took = shots::OpenListed(Shots(), panel).value_or(false);
        // The plate its name asks for, over the stage: the bar is the shell's.
        if (const ViewportMenu::Plate plate = ShotPlate(panel); took && plate != ViewportMenu::Plate::None)
            viewportMenu_.HoldOpenForShot(plate);
        return took;
    }
    if (panel == "icons" || panel == "icons-2") {
        iconSheet_ = true;
        iconSheetPage_ = panel == "icons" ? 0 : 1;
        return true;
    }
    if (panel == "main")
        return true;
    // File is the rail's tile rather than a menu on the strip, so it is a popup
    // to hold open, not a menu.
    if (panel == "menu-file") {
        ribbon_.HoldPopupOpen("##file");
        return true;
    }
    // Edit Model's question: how the conversion optimizes, asked as it runs.
    if (panel == "edit-entry") {
        ribbon_.HoldPopupOpen("##editmodel");
        return true;
    }
    // File ▸ New: the prompt, and what answering it leaves — a model that came
    // from nothing, already in Edit Mode, on its own tab (§1.3). The second one
    // is the whole claim: no file was opened and the editor is up.
    if (panel == "new-model") {
        newModelDialog_.Open();
        return true;
    }
    if (panel == "edit-new" || panel == "edit-new-generic" || panel == "edit-new-sc2" || panel == "edit-new-mesh" ||
        panel == "edit-new-sc2-mesh") {
        // Generic is the answer with a step the other two do not have: no
        // converter serves it, so the tab is SPAWNED through a derive into
        // Reforged (`StageWemDocument`) as well as drawn through one. StarCraft
        // II is the one drawn through the M3 arm, on an explicit-bind rig.
        const bool starcraft = panel == "edit-new-sc2" || panel == "edit-new-sc2-mesh";
        if (!newModelDialog_.CreateForShot(panel == "edit-new-generic" ? wem::ProfileId::Generic
                                           : starcraft                 ? wem::ProfileId::Sc2
                                                                       : wem::ProfileId::Wc3Classic))
            return false;
        if (panel != "edit-new-mesh" && panel != "edit-new-sc2-mesh")
            return true;
        // And the first thing anyone does with one: make geometry in it. The
        // mesh binds to the root bone New put there, and wears no material —
        // which is why an empty model needs a bone and needs no slot (§1.3);
        // each game's converter draws it with a blank of its own.
        app.Edit().SetWorkspace(Workspace::Mesh);
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        session->SetLevel(edit::MeshLevel::Mesh);
        elementOverlay_.CreateNowForShot(edit::PrimitiveKind::Box);
        return true;
    }
    // The same popup over an editor session, which is where the file commands
    // differ: Save appears, Save As writes the buffer as `.wem`, and Export ▸
    // MDX asks which generation.
    if (panel == "edit-menu-file") {
        if (!app.Edit().Enter())
            return false;
        ribbon_.HoldPopupOpen("##file");
        return true;
    }
    // The prompt a tab's close button raises over unsaved edits: one node
    // moved, then the close.
    if (panel == "edit-unsaved") {
        if (!app.Edit().Enter())
            return false;
        edit::EditSession* session = app.Edit().Session();
        wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        if (!tree || tree->nodes.empty())
            return false;
        wem::Transform moved = tree->nodes[0].local;
        moved.translation.z += 10.0f;
        if (!session->Commit(edit::SetNodeLocal(*tree, 0, moved)))
            return false;
        ctx_.closeTabRequested = app.Documents().ActiveIndex();
        return true;
    }
    for (const MenuShot& m : kMenus) {
        if (panel == m.name) {
            menuBar_.HoldMenuOpen(m.key);
            return true;
        }
    }
    // Preferences > Interface, `-reset` with its question up; Help > About;
    // the active tab's menu.
    if (panel == "interface") {
        interfaceWindow_.Open();
        return true;
    }
    if (panel == "interface-reset") {
        interfaceWindow_.AskResetForShot();
        return true;
    }
    // Preferences > Mouse, and `-custom` on a setup of the user's own: the
    // panels as a right hand has them, the viewport's select and orbit traded
    // and its zoom reversed, and the side buttons on Undo and Redo.
    if (panel == "mouse" || panel == "mouse-custom") {
        if (panel == "mouse-custom") {
            mouse::Map custom = mouse::Preset(mouse::Hand::Right);
            mouse::Assign(custom, mouse::Area::View, mouse::Part::Click, mouse::Button::Right);
            custom.areas[static_cast<usize>(mouse::Area::View)].reverseZoom = true;
            custom.side = {hotkeys::Hotkey::Undo, hotkeys::Hotkey::Redo};
            mouse::SetCustom(custom);
            mouse::SetHand(mouse::Hand::Custom);
        }
        mouseWindow_.Open();
        return true;
    }
    // Preferences > Themes, in whichever `--ui-shot-theme` names.
    if (panel == "themes") {
        themesWindow_.Open();
        return true;
    }
    if (panel == "about") {
        aboutWindow_.Open();
        return true;
    }
    // The welcome wizard on each page, `welcome` on its first; and the Mouse
    // page over a Custom setup, which keeps a card of its own.
    if (panel == "welcome" || panel.rfind("welcome-", 0) == 0) {
        std::string_view page = panel == "welcome" ? std::string_view("language") : panel.substr(8);
        if (page == "mouse-custom") {
            mouse::Map custom = mouse::Preset(mouse::Hand::Right);
            mouse::Assign(custom, mouse::Area::View, mouse::Part::Click, mouse::Button::Right);
            mouse::SetCustom(custom);
            mouse::SetHand(mouse::Hand::Custom);
            page = "mouse";
        }
        return welcomeWindow_.OpenForShot(page);
    }
    // Help ▸ What's New on the newest version, the one before it, and the oldest,
    // whose notes hold the tables.
    if (panel == "whats-new" || panel == "whats-new-1" || panel == "whats-new-last")
        return whatsNewWindow_.OpenForShot(panel == "whats-new" ? 0 : panel == "whats-new-1" ? 1 : ~usize{0});
    // Help ▸ Check for Updates before it has asked GitHub anything.
    if (panel == "updates") {
        updateWindow_.Open();
        return true;
    }
    if (panel == "tab-menu") {
        tabMenuShot_ = true;
        return true;
    }
    // The viewport bar over Preview (VIEWPORT_MENU_REDESIGN.md §4): each of
    // its three plates' menus, and their submenus.
    {
        using Plate = ViewportMenu::Plate;
        using Submenu = ViewportMenu::ShotSubmenu;
        if (panel == "viewport-view" || panel == "viewport-shading" || panel == "viewport-show") {
            viewportMenu_.HoldOpenForShot(ShotPlate(panel));
            return true;
        }
        if (panel == "viewport-debug" || panel == "viewport-lighting") {
            viewportMenu_.HoldOpenForShot(Plate::Shading,
                                          panel == "viewport-debug" ? Submenu::DebugViews : Submenu::Lighting);
            return true;
        }
        if (panel == "viewport-sensitivity") {
            viewportMenu_.HoldOpenForShot(Plate::View, Submenu::Sensitivity);
            return true;
        }
        if (panel == "viewport-geosets") {
            // Geoset 0 hidden, which the model behind the list must show and
            // the chip beside the plates must count. By id, and before the
            // geosets have uploaded, which the set is built to outlast.
            app.Documents().ActiveState().hiddenGeosets = {0};
            viewportMenu_.HoldOpenForShot(Plate::Show, Submenu::Geosets);
            return true;
        }
    }
    // Create Camera From View, whose picture outside the panel must be the one
    // before it: the view then looks through the camera it made.
    if (panel == "edit-view-camera") {
        if (!app.Edit().Enter())
            return false;
        nodeOverlay_.CreateCameraFromView();
        return true;
    }
    // edit-<workspace>-view, -shading and -show: the same three plates in an
    // edit workspace, by its settings name (`WorkspaceKey`). Effects takes its
    // own way in above, with an effect on the stage. And -eye: the workspace
    // with the bar's eye off, its Show menu open on the rows that greys.
    const bool eye = panel.size() > 4 && panel.substr(panel.size() - 4) == "-eye";
    if (const ViewportMenu::Plate plate = eye ? ViewportMenu::Plate::Show : ShotPlate(panel);
        plate != ViewportMenu::Plate::None && panel.rfind("edit-", 0) == 0) {
        const std::string_view key = panel.substr(5, panel.rfind('-') - 5);
        if (const std::optional<Workspace> workspace = WorkspaceFromKey(key)) {
            if (!app.Edit().Enter())
                return false;
            app.Edit().SetWorkspace(*workspace);
            app.Views().overlaysOff = eye;
            viewportMenu_.HoldOpenForShot(plate);
            return true;
        }
    }
    if (panel == "settings-general") {
        settings_.ShowGeneralForShot();
        return true;
    }
    if (panel == "hotkeys" || panel == "hotkeys-conflict") {
        if (panel == "hotkeys-conflict")
            hotkeys::SetBindings(Hotkey::Hide, {*hotkeys::Parse("X")});
        hotkeys_.Open(panel == "hotkeys-conflict" ? "X" : "");
        return true;
    }
    for (const SettingsShot& s : kSettings) {
        if (panel == s.name) {
            settings_.ShowProfileForShot(s.game, s.io);
            return true;
        }
    }
    if (panel == "animation") {
        animationWindow_.SetOpen(true);
        const Sc2AnimationFiles* sc2 = app.Features().Sc2();
        return sc2 && sc2->CanAttach();
    }
    // `-every`: every face's sets, searched for one unit's.
    if (panel == "face-lines" || panel == "face-lines-every") {
        faceLinesWindow_.SetOpen(true);
        if (panel == "face-lines-every")
            faceLinesWindow_.OpenForShot("footman");
        return app.Features().Face() != nullptr;
    }
    if (panel == "export") {
        exportWindow_.Open(app.Playback().ActiveSequence());
        return true;
    }
    // A workspace's listed names, where the first of their blocks stood.
    if (const std::optional<bool> took = shots::OpenListed(Shots(), panel)) {
        // The side buttons' bars a workspace's shot holds open are the shell's:
        // Back's in Nodes (the gizmo's spaces) and at Mesh's Polygon level, and
        // Forward's there; so is the view's bar, its Shading plate on the LOD row
        // over the ladder Mesh's shot made.
        if (*took && (panel == "edit-nodes-switch-space" || panel == "edit-mesh-switch-levels" ||
                      panel == "edit-mesh-switch-tools"))
            switchBar_.HoldOpenForShot(panel != "edit-mesh-switch-tools");
        if (*took && panel == "edit-mesh-lod-bar")
            viewportMenu_.HoldOpenForShot(ViewportMenu::Plate::Shading);
        return *took;
    }
    if (panel.rfind("edit-layout", 0) == 0)
        return OpenLayoutForShot(panel);
    if (panel == "dialog-wem")
        return openDialog_.OpenForShot();
    if (panel == "dialog-print-hidden") {
        // Geoset 0 hidden in the view: its part is listed as such, unticked.
        app.Documents().ActiveState().hiddenGeosets = {0};
        return exportDialogs_.OpenForShot("dialog-print-parts");
    }
    return exportDialogs_.OpenForShot(panel);
}

bool ViewerUI::DialogWorking() const {
    return exportDialogs_.PrintWorking() ||
           static_cast<const PreviewWorkspace&>(*workspaces_[static_cast<usize>(Workspace::Preview)]).Loading();
}

bool ViewerUI::EditAfterSettleForShot(std::string_view panel) {
    if (const std::optional<bool> took = shots::AfterSettleListed(Shots(), panel)) {
        // -curves: the Curve Editor, the shell's, on the effect once its
        // scenario has given the stage its animation.
        if (panel == "edit-effects-curves")
            curveEditor_.OpenTool({}, true);
        return *took;
    }
    // `edit-new-mesh`: the mesh Create made during the settle, over a model that
    // came from New rather than from a file, selected and the actor rebuilt, as
    // Mesh's `edit-mesh-created` does: the mesh has to be there and the rebuild
    // has to draw it, which the shot's dt = 0 never waits for.
    if (panel == "edit-new-mesh") {
        ViewerApp& app = ctx_.app;
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (model.meshes.empty())
            return false;
        shots::SelectMeshesForShot(app, {static_cast<u32>(model.meshes.size() - 1)});
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    // File > New: the prompt, and the tab answering it leaves -- a model made
    // from nothing, already in Edit Mode. The one pair that opens no file.
    {.name = "new-model"},
    {.name = "edit-new"},
    {.name = "edit-new-generic"},
    {.name = "edit-new-sc2"},
    {.name = "edit-new-mesh"},
    {.name = "edit-new-sc2-mesh"},

    // The layout: a panel dragged, floating, minimized; a window maximized; the rail reordered.
    {.name = "edit-layout-wide"},
    {.name = "edit-layout-floating"},
    {.name = "edit-layout-minimized"},
    {.name = "edit-layout-maximized"},
    {.name = "edit-layout-rail"},

    // Preferences ▸ Mouse, on a hand and on Custom.
    {.name = "mouse"},
    {.name = "mouse-custom"},

    // Preferences ▸ Interface and its reset question; Help ▸ About and Check for
    // Updates; a tab's menu.
    {.name = "interface"},
    {.name = "interface-reset"},
    {.name = "about"},
    {.name = "updates"},
    {.name = "tab-menu"},

    // The welcome wizard's six pages, and Mouse's over a Custom setup.
    {.name = "welcome"},
    {.name = "welcome-look"},
    {.name = "welcome-mouse"},
    {.name = "welcome-mouse-custom"},
    {.name = "welcome-guide"},
    {.name = "welcome-updates"},
    {.name = "welcome-start"},
    // Help ▸ What's New.
    {.name = "whats-new"},
    {.name = "whats-new-1"},
    {.name = "whats-new-last"},

    // The viewport bar (VIEWPORT_MENU_REDESIGN.md): its three plates over Preview
    // and their submenus; each edit workspace's Shading and Show, which are
    // that workspace's own rows; the eye off; and what left the bar -- a camera
    // made from the view (the Look group's Warcraft III rows are Preview's).
    {.name = "viewport-view"},
    {.name = "viewport-shading"},
    {.name = "viewport-show"},
    {.name = "viewport-debug"},
    {.name = "viewport-lighting"},
    {.name = "viewport-sensitivity"},
    {.name = "viewport-geosets", .args = "--ui-shot-scene"},
    {.name = "edit-preview-shading"},
    {.name = "edit-preview-show"},
    {.name = "edit-nodes-shading"},
    {.name = "edit-nodes-show"},
    {.name = "edit-mesh-shading"},
    {.name = "edit-mesh-show"},
    {.name = "edit-uv-shading"},
    {.name = "edit-uv-show"},
    {.name = "edit-normals-shading"},
    {.name = "edit-normals-show"},
    {.name = "edit-skin-shading"},
    {.name = "edit-skin-show"},
    {.name = "edit-physics-shading"},
    {.name = "edit-physics-show"},
    {.name = "edit-materials-shading"},
    {.name = "edit-materials-show"},
    {.name = "edit-animations-shading"},
    {.name = "edit-animations-show"},
    {.name = "edit-profiles-shading"},
    {.name = "edit-profiles-show"},
    {.name = "edit-workshop-shading"},
    {.name = "edit-workshop-show"},
    {.name = "edit-nodes-view"},
    {.name = "edit-nodes-eye"},
    {.name = "edit-skin-eye"},
    {.name = "edit-view-camera"},
    {.name = "dialog-commit-mdx"},
    {.name = "dialog-commit-m3"},

    // The viewer outside Edit Mode: the window, the File tile and the strip's
    // menus, Edit Model's question, and the File tile and the close prompt over
    // an editor session.
    {.name = "main"},
    {.name = "menu-file"},
    {.name = "menu-tools"},
    {.name = "menu-preferences"},
    {.name = "menu-language"},
    {.name = "menu-help"},
    {.name = "edit-entry"},
    {.name = "edit-menu-file"},
    {.name = "edit-unsaved"},

    // Preferences: Settings' General page and each game's two, Hotkeys (and a
    // conflict made in memory), Themes; Tools: the Storage Explorer, Export.
    {.name = "settings-general"},
    {.name = "settings-wc3"},
    {.name = "settings-wc3-io"},
    {.name = "settings-sc2"},
    {.name = "settings-sc2-io"},
    {.name = "settings-wow"},
    {.name = "settings-wow-io"},
    {.name = "settings-d3"},
    {.name = "settings-d3-io"},
    {.name = "settings-d2r"},
    {.name = "settings-d2r-io"},
    {.name = "settings-d4"},
    {.name = "settings-d4-io"},
    {.name = "settings-ow"},
    {.name = "settings-ow-io"},
    {.name = "hotkeys"},
    {.name = "hotkeys-conflict"},
    {.name = "themes"},
    {.name = "storage-explorer"},
    {.name = "export"},

    // Face Lines, from the install's storage: the sets of a Warcraft III
    // portrait's face; every face's, in the light interface; and a StarCraft
    // II portrait's, which group by the name before their number.
    {.name = "face-lines",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "war3.w3mod:_hd.w3mod:units\\human\\footman\\footman_portrait.mdx"},
    {.name = "face-lines-every",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-interface light",
     .model = "war3.w3mod:_hd.w3mod:units\\human\\footman\\footman_portrait.mdx"},
    {.id = "face-lines-sc2",
     .name = "face-lines",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "mods/liberty.sc2mod/base.sc2assets/assets/portraits/terran/adjutantportrait_l/adjutantportrait_l.m3"},
    {.name = "icons"},
    {.name = "icons-2"},

    // The Animation window attaches files to a StarCraft II model alone.
    {.name = "animation", .model = "$SC2/marinetychus.m3"},

    // A Diablo II Resurrected model is drawn and exported, not edited: Save As
    // and Edit Model are greyed, and the pointer on Edit Model says why.
    // Named the way its unit file names it, from the install's storage.
    {.id = "d2r-view-only",
     .name = "main",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-pointer 376 62",
     .model = "data/hd/character/enemy/fallen1/torso.model"},
    // A unit's export, through WEM like every other game's.
    {.id = "d2r-export", .name = "dialog-gltf", .model = "data/hd/character/enemy/fallen1.json"},
    // A Diablo IV actor is only drawn (D4 design P3): Save As, Export and
    // Edit Model are greyed, and the pointer on Edit Model says why.
    {.id = "d4-view-only",
     .name = "main",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-pointer 376 62",
     .model = "base:meta\\Actor\\fallen_shaman.acr"},

    // The export and save dialogs, each on the target it writes; a .wem offers
    // both Warcraft III generations, and its open asks which profile.
    {.name = "dialog-mdx"},
    {.name = "dialog-mdl"},
    {.id = "dialog-mdl-wem",
     .name = "dialog-mdl",
     .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "dialog-m3"},
    {.name = "dialog-gltf"},
    {.name = "dialog-obj"},
    {.name = "dialog-fbx"},
    // Export for 3D Printing, a tab each; Parts lists them on a worker first.
    {.name = "dialog-print", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "dialog-print-colour", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "dialog-print-parts", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "dialog-print-hidden", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "dialog-print-check", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},

    // `-clips` opens a dialog on its Animations tab, which only clips that carry
    // WoW's animation ids fill: the human from the storage.
    {.name = "dialog-gltf-clips", .model = "character/human/male/humanmale_hd.m2"},
    {.name = "dialog-saveas"},
    {.name = "dialog-saveas-mdl"},
    {.name = "dialog-m3save", .model = "$SC2/marinetychus.m3"},
    {.name = "dialog-wem", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},

    // The viewport bar's View plate in each edit workspace, and the eye off
    // (Show open on the rows it greys), where the rows above leave them out.
    {.name = "edit-preview-view"},
    {.name = "edit-materials-view"},
    {.name = "edit-animations-view"},
    {.name = "edit-mesh-view"},
    {.name = "edit-skin-view"},
    {.name = "edit-profiles-view"},
    {.name = "edit-uv-view"},
    {.name = "edit-workshop-view"},
    {.name = "edit-physics-view"},
    {.name = "edit-normals-view"},
    {.name = "edit-preview-eye"},
    {.name = "edit-materials-eye"},
    {.name = "edit-animations-eye"},
    {.name = "edit-mesh-eye"},
    {.name = "edit-profiles-eye"},
    {.name = "edit-uv-eye"},
    {.name = "edit-workshop-eye"},
    {.name = "edit-physics-eye"},
    {.name = "edit-normals-eye"},
};

} // namespace

const ShotScenario kShellShots{"shell", kRows};

} // namespace shots

} // namespace whiteout::flakes

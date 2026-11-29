// ViewerUI's shot scenarios (harness/ui_shot.h) that are the shell's: the entry
// every shot passes through, the menus, dialogs and settings windows, the
// layout, and the second hook after the model has settled.

#include "ui/viewer_ui.h"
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
#include "features/wow_appearance.h"
#include "imgui_window_chrome.h"
#include "renderer/render_service.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"
#include "ui/workspace_layout.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstdlib>
#include <optional>
#include <thread>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using shots::ShotPlate;
namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using shots::AddSiblingProfileForShot;
using shots::ConstrainForShot;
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

bool ViewerUI::OpenPanelForShot(std::string_view panel) {
    // Whatever the user arranged, a shot is of the default layout.
    ui::UseDefaultLayoutForShot();
    elementOverlay_.CountOnTheFrameForShot();
    struct MenuShot {
        std::string_view name;
        const char* key;
    };
    constexpr MenuShot kMenus[] = {{"menu-tools", "menu.tools"},
                                   {"menu-preferences", "menu.preferences"},
                                   {"menu-language", "menu.language"},
                                   {"menu-help", "menu.help"}};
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
    };

    ViewerApp& app = ctx_.app;
    // The Storage Explorer where the settings left it, over whatever is open.
    if (panel == "storage-explorer") {
        app.Explorer().SetOpen(true);
        return true;
    }
    if (const std::optional<bool> took = OpenEffectsForShot(panel))
        return *took;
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
    // New on a StarCraft model's Materials: the menu of the Art Tools' kinds.
    if (panel == "edit-materials-new") {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        materialPanel_.SelectTabForShot(0);
        ribbon_.HoldPopupOpen("##materialnew");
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
    if (panel == "tab-menu") {
        tabMenuShot_ = true;
        return true;
    }
    // The viewport bar over Preview (VIEWPORT_MENU_REDESIGN.md §4): each of
    // its three plates' menus, and the two submenus.
    {
        using Plate = ViewportMenu::Plate;
        using Submenu = ViewportMenu::ShotSubmenu;
        if (panel == "viewport-view" || panel == "viewport-shading" || panel == "viewport-show") {
            viewportMenu_.HoldOpenForShot(ShotPlate(panel));
            return true;
        }
        if (panel == "viewport-debug") {
            viewportMenu_.HoldOpenForShot(Plate::Shading, Submenu::DebugViews);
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
    if (panel == "export") {
        exportWindow_.Open(app.Playback().ActiveSequence());
        return true;
    }
    // The Look group's Warcraft III rows, which the viewport menu held before
    // (VIEWPORT_MENU_REDESIGN.md §9.1).
    if (panel == "wc3-look") {
        ribbon_.HoldPopupOpen("##wc3look");
        return true;
    }
    if (panel == "d3-equip") {
        ribbon_.HoldPopupOpen("##d3equip");
        const D3Wardrobe* d3 = app.Features().D3();
        return d3 && !d3->CharacterSlots().empty();
    }
    if (panel == "wow-customize") {
        ribbon_.HoldPopupOpen("##customize");
        const WowAppearance* wow = app.Features().Wow();
        return wow && !wow->CharacterOptions().empty();
    }
    if (panel == "wmo-doodads") {
        ribbon_.HoldPopupOpen("##doodads");
        const WowAppearance* wow = app.Features().Wow();
        return wow && !wow->DoodadSets().empty();
    }
    if (const std::optional<bool> took = OpenNodesForShot(panel))
        return *took;
    if (const std::optional<bool> took = OpenMaterialsForShot(panel))
        return *took;
    if (panel == "edit-mesh" || panel == "edit-mesh-hd" || panel == "edit-mesh-wire" ||
        panel == "edit-mesh-multi" || panel == "edit-mesh-hidden" || panel == "edit-mesh-merge" ||
        panel == "edit-mesh-mask" || panel == "edit-mesh-mask-off" || panel == "edit-mesh-material-profile" ||
        panel == "edit-mesh-lods" || panel == "edit-mesh-vertex" || panel == "edit-mesh-edge" ||
        panel == "edit-mesh-border" || panel == "edit-mesh-polygon" || panel == "edit-mesh-move" ||
        panel == "edit-mesh-moved" || panel == "edit-mesh-weld" || panel == "edit-mesh-toquads" ||
        panel == "edit-mesh-moved-twice" || panel == "edit-mesh-moved-twice-rebuilt" ||
        panel == "edit-mesh-quads" || panel == "edit-mesh-retopo" || panel == "edit-mesh-lods-preview" ||
        panel == "edit-mesh-lod-bar" ||
        panel == "edit-mesh-extrude" || panel == "edit-mesh-extrude-edge" ||
        panel == "edit-mesh-extruded" || panel == "edit-mesh-extruded-rebuilt" ||
        panel == "edit-mesh-edge-border" ||
        panel == "edit-mesh-extrude-fast" || panel == "edit-mesh-extrude-fast-drop" ||
        panel == "edit-mesh-hinge" ||
        panel == "edit-mesh-hinge-fast" || panel == "edit-mesh-hinge-fast-drop" ||
        panel == "edit-mesh-inset-fast" || panel == "edit-mesh-inset-fast-drop" ||
        panel == "edit-mesh-chamfer" || panel == "edit-mesh-chamfer-vertex" ||
        panel == "edit-mesh-connect" || panel == "edit-mesh-slice" ||
        panel == "edit-mesh-weld-ring" || panel == "edit-mesh-divide" ||
        panel == "edit-mesh-primitive" || panel == "edit-mesh-mirror" ||
        panel == "edit-mesh-planar" || panel == "edit-mesh-dissolve" ||
        panel == "edit-mesh-bridge" || panel == "edit-mesh-shell" ||
        panel == "edit-mesh-create-place" || panel == "edit-mesh-create-base" ||
        panel == "edit-mesh-create-mesh" || panel == "edit-mesh-created" ||
        panel == "edit-mesh-gizmo" || panel == "edit-mesh-delete" ||
        panel == "edit-mesh-lattice" || panel == "edit-mesh-lattice-mesh" ||
        panel == "edit-mesh-mirror-tool" || panel == "edit-mesh-mirrored" ||
        panel == "edit-mesh-space" ||
        panel == "edit-mesh-step-pick" ||
        panel == "edit-mesh-hold" ||
        panel == "edit-mesh-step-aim" ||
        panel == "edit-mesh-switch-tools" || panel == "edit-mesh-switch-levels" ||
        panel == "edit-mesh-wheel" || panel == "edit-mesh-wheel-edge" ||
        panel == "edit-mesh-wheel-level" ||
        panel == "edit-mesh-wheel-select" || panel == "edit-mesh-wheel-planar" || panel == "edit-mesh-wheel-view" ||
        panel == "edit-mesh-create" || panel == "edit-mesh-posed" || panel == "edit-mesh-see-through")
        return OpenMeshForShot(panel);
    // The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §17, S8).
    if (panel.rfind("edit-skin", 0) == 0)
        return OpenSkinForShot(panel);
    if (panel.rfind("edit-profiles", 0) == 0)
        return OpenProfilesForShot(panel);
    // The Physics workspace (WEM_PHYSICS_DESIGN.md §9, G-E). *In the game* comes
    // from a worker: a shot waits for it, so its panel never depends on timing.
    if (panel.rfind("edit-physics", 0) == 0) {
        const bool opened = OpenPhysicsForShot(panel);
        while (opened && ctx_.app.Edit().Session() != nullptr && !ctx_.app.Edit().PhysicsGameLine().current)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return opened;
    }
    if (panel.rfind("edit-uv", 0) == 0)
        return OpenUvForShot(panel);
    if (panel.rfind("edit-tvanim", 0) == 0)
        return OpenTvAnimForShot(panel);
    if (panel.rfind("edit-normals", 0) == 0)
        return OpenNormalsForShot(panel);
    if (panel.rfind("edit-workshop", 0) == 0)
        return OpenWorkshopForShot(panel);
    if (panel.rfind("edit-layout", 0) == 0)
        return OpenLayoutForShot(panel);
    if (const std::optional<bool> took = OpenAnimationsForShot(panel))
        return *took;
    if (panel == "dialog-wem")
        return openDialog_.OpenForShot();
    return exportDialogs_.OpenForShot(panel);
}

bool ViewerUI::EditAfterSettleForShot(std::string_view panel) {
    if (panel.rfind("edit-effects", 0) == 0 && panel != "edit-effects-empty") {
        f32 seconds = 1.0f;
        if (const char* advance = std::getenv("WDX_EFFECT_ADVANCE"))
            seconds = static_cast<f32>(std::atof(advance));
        effectStage_.AdvanceForShot(seconds);
        // -curves: the Curve Editor on the effect, once the stage has its animation.
        if (panel == "edit-effects-curves")
            curveEditor_.OpenTool({}, true);
        return true;
    }
    if (panel == "edit-nodes-repose-free-move" || panel == "edit-nodes-repose-apply" ||
        panel == "edit-nodes-repose-clip")
        return ReposeAfterSettleForShot(panel);
    // Soft Body's view of Simulate (`WDX_SOFT_SIMULATE`): the recording
    // finished, its soft pass with it, and the playhead at `WDX_SOFT_MS`.
    if (panel == "edit-workshop-soft-fx" && std::getenv("WDX_SOFT_SIMULATE") != nullptr) {
        EditService& editor = ctx_.app.Edit();
        editor.WaitSimulateForShot();
        if (const char* ms = std::getenv("WDX_SOFT_MS"))
            editor.SeekSimulate(static_cast<i32>(std::strtol(ms, nullptr, 10)));
        return true;
    }
    // The Soft Body tool's run over its clip is found on a worker: the frame
    // shot is one that has it.
    if (panel.rfind("edit-workshop-soft", 0) == 0) {
        // *Make the lumps real bones* bakes first, on the worker.
        if (const char* bones = std::getenv("WDX_SOFT_BONES"); bones != nullptr && *bones != 0)
            ctx_.app.Edit().WaitBakeForShot();
        ctx_.app.Edit().WaitSoftToolForShot();
        return true;
    }
    if (panel.rfind("edit-skin", 0) == 0)
        return EditSkinAfterSettleForShot(panel);
    if (panel.rfind("edit-uv", 0) == 0)
        return EditUvAfterSettleForShot(panel);
    // Simulate's recording, finished, and the playhead 40 % into the clip, or
    // at WDX_SIM_MS;
    // -keyed switches the first body there with K, -menu holds its row menu,
    // -chooser picks the ragdoll and opens *Choose animations…* on it.
    if (panel.rfind("edit-physics-simulate", 0) == 0 || panel.rfind("edit-physics-cloth-sim", 0) == 0 ||
        panel == "edit-physics-cloth-baked") {
        EditService& editor = ctx_.app.Edit();
        editor.WaitSimulateForShot();
        const edit::EditSession* session = editor.Session();
        if (!session || !editor.SimulateRecording())
            return false;
        const u32 ms = edit::ClipMs(session->Document().clips[session->Timeline().clip]);
        const char* at = std::getenv("WDX_SIM_MS");
        editor.SeekSimulate(at && *at ? std::atoi(at) : static_cast<i32>(ms * 2 / 5));
        if (panel == "edit-physics-simulate-keyed") {
            physicsTimeline_.SwitchSelection();
            editor.WaitSimulateForShot();
        }
        if (panel == "edit-physics-simulate-menu")
            physicsTimeline_.OpenMenuForShot();
        if (panel == "edit-physics-simulate-chooser") {
            // The ragdoll and its last body picked, as the view picks: every
            // member's row reads picked, and the strip scrolls to the last.
            edit::EditSession* picking = editor.Session();
            const wem::PhysicsSet& physics = picking->Document().models[picking->ModelIndex()].physics;
            if (!physics.rigs.empty() && !physics.rigs.front().bodies.empty())
                picking->PhysicsPicks().SetAll({{edit::PhysicsPick::Kind::Rig, physics.rigs.front().id},
                                                {edit::PhysicsPick::Kind::Body, physics.rigs.front().bodies.back()}});
            physicsTimeline_.OpenChooserForShot();
        }
        if (panel == "edit-physics-simulate-baked" || panel == "edit-physics-cloth-baked") {
            editor.StartBake({session->Timeline().clip});
            editor.WaitBakeForShot();
            editor.WaitSimulateForShot();
        }
        // As its keys play: the drivers drawn, the faces through them.
        if (panel == "edit-physics-cloth-baked")
            if (edit::EditSession* baked = editor.Session())
                baked->PhysicsView().sim.showBaked = true;
        return true;
    }
    // A second of the ragdoll falling: the shot's frames take no time.
    if (panel == "edit-physics-preview" || panel == "edit-physics-rest" || panel == "edit-physics-test-drop" ||
        panel == "edit-physics-wheel-test" || panel == "edit-physics-test-wind" ||
        panel == "edit-physics-constraint-test" || panel == "edit-physics-cloth-test") {
        ctx_.app.Edit().AdvancePhysicsPreview(panel == "edit-physics-rest" ? 5.0f
                                              : panel == "edit-physics-test-drop" || panel == "edit-physics-test-wind" ||
                                                        panel == "edit-physics-cloth-test"
                                                  ? 1.5f
                                                  : 1.0f);
        return true;
    }
    // The mesh Create made during the settle: selected, so the form under the
    // list shows its material -- none -- and the actor rebuilt, because the
    // shot ticks dt = 0 and the auto-rebuild's timer never reaches its delay.
    // `edit-new-mesh` is the same half, over a model that came from New rather
    // than from a file: the mesh has to be there and the rebuild has to draw it.
    if (panel == "edit-mesh-retopo") {
        // Unselected, so the shot shows the textures across the new quads.
        ViewerApp& app = ctx_.app;
        if (edit::EditSession* session = app.Edit().Session())
            session->MeshPicks().Clear();
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    if (panel == "edit-mesh-created" || panel == "edit-new-mesh") {
        ViewerApp& app = ctx_.app;
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (model.meshes.empty())
            return false;
        meshPanel_.SelectForShot({static_cast<u32>(model.meshes.size() - 1)});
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

    // The StarCraft II forms: New's kinds; a material and a MAT_ layer slot
    // (specular) named; a fresnel written into the diffuse layer; and a
    // displacement and a composite made through New.
    {.name = "edit-materials-new", .model = "$SC2/marinetychus.m3"},

    // The layout: a panel dragged, floating, minimized; a window maximized; the rail reordered.
    {.name = "edit-layout-wide"},
    {.name = "edit-layout-floating"},
    {.name = "edit-layout-minimized"},
    {.name = "edit-layout-maximized"},
    {.name = "edit-layout-rail"},

    // Preferences ▸ Mouse, on a hand and on Custom.
    {.name = "mouse"},
    {.name = "mouse-custom"},

    // Preferences ▸ Interface and its reset question; Help ▸ About; a tab's menu.
    {.name = "interface"},
    {.name = "interface-reset"},
    {.name = "about"},
    {.name = "tab-menu"},

    // The viewport bar (VIEWPORT_MENU_REDESIGN.md): its three plates over Preview
    // and their two submenus; each edit workspace's Shading and Show, which are
    // that workspace's own rows; the eye off; and what left the bar -- the Look
    // group's Warcraft III rows, a camera made from the view.
    {.name = "viewport-view"},
    {.name = "viewport-shading"},
    {.name = "viewport-show"},
    {.name = "viewport-debug"},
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
    {.name = "wc3-look"},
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
    {.name = "hotkeys"},
    {.name = "hotkeys-conflict"},
    {.name = "themes"},
    {.name = "storage-explorer"},
    {.name = "export"},
    {.name = "icons"},
    {.name = "icons-2"},

    // The Animation window attaches files to a StarCraft II model alone.
    {.name = "animation", .model = "$SC2/marinetychus.m3"},

    // Diablo III's Equip, from the install's storage: at 1280 the Look group
    // it sits in has folded, and a folded group's popup is not drawn.
    {.name = "d3-equip",
     .args = "--ui-shot-width 1600",
     .model = "Base/Appearance/Barbarian_Male.app"},

    // World of Warcraft's, from the install's storage through the settings' listfile:
    // a character's Customize, and an inn with two doodad sets or more.
    {.name = "wow-customize",
     .args = "--ui-shot-width 1920",
     .model = "character/human/male/humanmale_hd.m2"},
    {.name = "wmo-doodads",
     .args = "--ui-shot-width 1920",
     .model = "world/wmo/azeroth/buildings/goldshireinn/goldshireinn.wmo"},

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

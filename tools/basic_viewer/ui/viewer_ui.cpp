#include "ui/viewer_ui.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_ribbon.h"
#include "imgui_viewcube.h"
#include "localization.h"
#include "log_console.h"
#include "progress_dialog.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "ui/tab_bar.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <nfd.hpp>

#include <cstdio>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

ViewerUI::ViewerUI(ViewerApp& app)
    : ctx_{app},
      exportWindow_(app),
      openDialog_(ctx_),
      exportDialogs_(ctx_),
      settings_(ctx_),
      animationWindow_(ctx_),
      menuBar_(ctx_, openDialog_, exportDialogs_, exportWindow_, settings_),
      viewportMenu_(ctx_),
      nodeOverlay_(ctx_),
      nodeInspector_(ctx_, nodeOverlay_),
      nodeList_(ctx_),
      ribbon_(ctx_, menuBar_, animationWindow_, openDialog_, exportDialogs_, exportWindow_, settings_,
              nodeOverlay_, nodeList_) {
    // NFD's init / quit can be reference-counted; once, at first UI
    // construction, matches its single-process expectations.
    NFD::Init();
}

void ViewerUI::BuildFrame() {
    ViewerApp& app = ctx_.app;
    // Before the ribbon, so a key and the button beside it cannot disagree
    // about the journal within one frame.
    HandleShortcuts();
    ribbon_.Build();
    BuildTabBar(app);
    // Right after the ribbon, per §11: the inspector's claim on the mouse has to
    // be established before the node overlay hit-tests.
    nodeInspector_.Build();
    viewportMenu_.Build();
    if (viewportMenu_.ShowViewCube())
        BuildViewCube();
    settings_.Build();
    animationWindow_.Build();
    nodeList_.Build();
    exportDialogs_.Build();
    openDialog_.Build();
    exportWindow_.Build();
    app.Explorer().BuildWindow();
    tools::LogConsole::Instance().DrawUi(&menuBar_.ShowLogConsole());
    // The viewport overlay comes after every panel: it draws into the background
    // draw list (under all of them) and hit-tests against what they claimed.
    nodeOverlay_.Build();
    BuildCloseEditorModal();
    // Last, so it lands over everything else — the point of a modal for work the
    // rest of the UI cannot usefully be clicked during.
    tools::DrawProgressModal(app.Tasks());

    if (ctx_.settingsDirty) {
        SaveSettingsIni(app.Service(), app.Playback().LoopNonLooping(), app.Loader().ForceHd(),
                        i18n::languageCode(i18n::Localizer::instance().current()));
        ctx_.settingsDirty = false;
    }
}

// The keyboard half of the commands that have a button: undo and redo, the two
// nobody looks for in a ribbon, and Delete, the one every editor has on a key.
void ViewerUI::HandleShortcuts() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const ImGuiIO& io = ImGui::GetIO();
    // A text field owns every key while it has focus, and a drag in flight is
    // writing the very tree an undo would rewrite under it.
    if (io.WantTextInput || ImGui::IsMouseDown(ImGuiMouseButton_Left) || io.KeyAlt)
        return;
    // Bare Delete, and only where the selection it deletes is on screen.
    if (!io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
        const DocumentState& state = ctx_.app.Documents().ActiveState();
        if (state.mode == ViewerMode::Edit && state.workspace == Workspace::Nodes)
            session->RemoveSelected();
        return;
    }
    if (!io.KeyCtrl)
        return;
    // Ctrl+Y and Ctrl+Shift+Z both redo: Windows expects the first, everything
    // that grew up on a Mac expects the second, and neither costs anything.
    if (ImGui::IsKeyPressed(ImGuiKey_Z, false))
        io.KeyShift ? session->Redo() : session->Undo();
    else if (ImGui::IsKeyPressed(ImGuiKey_Y, false))
        session->Redo();
}

void ViewerUI::BuildViewCube() {
    // Against the 3D view, not the window: in the Nodes workspace the inspector
    // owns the right edge, and a cube anchored there would be drawn over it.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    tools::DrawViewCube(ctx_.app.Service().Scene().Camera(), view.min, view.max);
}

void ViewerUI::BuildCloseEditorModal() {
    ViewerApp& app = ctx_.app;
    if (ctx_.closeEditorRequested) {
        ctx_.closeEditorRequested = false;
        const edit::EditSession* session = app.Edit().Session();
        // A mode that silently throws away edits is a bug report; one that asks
        // about a buffer nobody has touched is noise.
        if (session && session->JournalSize() != 0)
            ImGui::OpenPopup("##closeeditor");
        else
            app.Edit().CloseEditor();
    }
    if (!ImGui::BeginPopupModal("##closeeditor", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const edit::EditSession* session = app.Edit().Session();
    char line[192];
    std::snprintf(line, sizeof(line), i18n::tr("edit.confirm_discard"),
                  session ? static_cast<int>(session->JournalSize()) : 0);
    ImGui::TextUnformatted(line);
    ImGui::Separator();
    if (ImGui::Button(i18n::tr("edit.discard"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        app.Edit().CloseEditor();
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

bool ViewerUI::OpenPanelForShot(std::string_view panel) {
    struct MenuShot {
        std::string_view name;
        const char* key;
    };
    constexpr MenuShot kMenus[] = {{"menu-tools", "menu.tools"},
                                   {"menu-language", "menu.language"}};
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
    if (panel == "main")
        return true;
    // File is the rail's tile rather than a menu on the strip, so it is a popup
    // to hold open, not a menu.
    if (panel == "menu-file") {
        ribbon_.HoldPopupOpen("##file");
        return true;
    }
    for (const MenuShot& m : kMenus) {
        if (panel == m.name) {
            menuBar_.HoldMenuOpen(m.key);
            return true;
        }
    }
    if (panel == "viewport-menu") {
        viewportMenu_.HoldOpenForShot();
        return true;
    }
    if (panel == "settings-general") {
        settings_.ShowGeneralForShot();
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
    // Edit Mode: enter it, then put the workspace in the state the shot wants.
    // Refused for a model §1.1 does not allow, which is what makes the harness
    // see the gate rather than only the chrome.
    if (panel == "edit-nodes" || panel == "edit-nodes-selected" || panel == "edit-nodes-xray" ||
        panel == "edit-nodes-inspect" || panel == "edit-nodes-emitter" ||
        panel == "edit-nodes-collision" || panel == "edit-nodes-list" ||
        panel == "edit-nodes-create") {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Nodes);
        edit::EditSession* session = app.Edit().Session();
        if (!session || !session->Nodes())
            return false;
        // The depth-tested shot shows the half of the rig that is outside the
        // mesh; this one shows the rig. Both are worth a baseline, because
        // "nothing is drawn" and "it is all behind the model" look the same in
        // the first one (§5.2).
        session->View().xray = panel == "edit-nodes-xray";
        const bool editTab = panel == "edit-nodes-inspect" || panel == "edit-nodes-emitter" ||
                             panel == "edit-nodes-collision";
        nodeInspector_.SelectTabForShot(editTab ? 1 : 0);
        if (panel == "edit-nodes-emitter" || panel == "edit-nodes-collision") {
            // The first Warcraft III emitter system — its form is the longest in
            // the panel, and its body is the one shape a bone never draws — or
            // the first collider, whose shape has to land where the renderer's
            // Collision Markers (`--show-collisions`) draw it.
            const bool collider = panel == "edit-nodes-collision";
            const wem::NodeTree& tree = *session->Nodes();
            for (u32 i = 0; i < tree.size(); ++i) {
                const wem::NodeKind kind = tree.nodes[i].kind;
                const bool wanted = collider ? kind == wem::NodeKind::CollisionShape
                                             : kind == wem::NodeKind::Wc3ParticleEmitter2 ||
                                                   kind == wem::NodeKind::Wc3ParticleEmitter1 ||
                                                   kind == wem::NodeKind::Wc3RibbonEmitter;
                if (wanted) {
                    session->Selection().Set(i);
                    return true;
                }
            }
            return false;
        }
        if (panel == "edit-nodes-selected" || panel == "edit-nodes-inspect" ||
            panel == "edit-nodes-list") {
            const wem::NodeTree& tree = *session->Nodes();
            if (tree.empty())
                return false;
            // A node with children, so the gizmo is up in either tool: a
            // `PivotRelative` leaf refuses the rotate handle (§9.3) — and, in
            // the list, a picked row with rows under it.
            u32 pick = 0;
            for (u32 i = 0; i < tree.size(); ++i) {
                if (!tree.children(i).empty()) {
                    pick = i;
                    break;
                }
            }
            session->Selection().Set(pick);
        }
        if (panel == "edit-nodes-list")
            nodeList_.Open();
        // A type picked, so the tab shows its category, the lit button and
        // what the view is waiting for. The harness has no pointer, so the
        // node in hand is not drawn.
        if (panel == "edit-nodes-create")
            nodeOverlay_.BeginCreate(edit::CreateTool::Box);
        return true;
    }
    if (panel == "dialog-wem")
        return openDialog_.OpenForShot();
    return exportDialogs_.OpenForShot(panel);
}

} // namespace whiteout::flakes

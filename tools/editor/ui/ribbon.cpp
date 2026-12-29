#include "ui/ribbon.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/node_edits.h"
#include "export/model_export_service.h"
#include "face/face_library.h"
#include "features/d3_wardrobe.h"
#include "features/d4_actor.h"
#include "features/game_features.h"
#include "features/sc2_animation_files.h"
#include "ui/pick_lists.h"
#if WDX_HAVE_MCP
#include "ui/mcp_approval.h"
#endif
#include "capture/export_window.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/tool_history.h"
#include "edit/tvanim.h"
#include "imgui_ribbon.h"
#include "io/load_task.h"
#include "localization.h"
#include "progress_dialog.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "string_util.h"
#include "ui/animation_window.h"
#include "ui/export_dialogs.h"
#include "ui/face_lines_window.h"
#include "ui/file_dialogs.h"
#include "ui/hotkeys.h"
#include "ui/menu_bar.h"
#include "ui/open_dialog.h"
#include "ui/ribbon_kit.h"
#include "ui/services/animation_manager.h"
#include "ui/services/curve_editor.h"
#include "ui/services/transform_rows.h"
#include "ui/setting_rows.h"
#include "ui/settings_window.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/animations/tvanim_window.h"
#include "ui/workspaces/mesh/mesh_panel.h"
#include "ui/workspaces/workspace_ui.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace skinning = ::whiteout::models::wem::skinning;

/// The rail's tabs, in order, with the mode each one needs.
///
/// Preview mode shows the tile alone — a document with one workspace has
/// nothing to choose between, which is what "the tabs appear in Edit Mode"
/// means in terms of the widget. A later workspace (Geometry, Animation, Looks)
/// is a row here and a case in Build.
struct WorkspaceTab {
    Workspace workspace;
    ViewerMode needs; ///< The lowest mode this tab is offered in.
    const char* id;
    ui::Icon icon;
    const char* key;
    /// Whether a session may have this tab; null for always.
    bool (*offered)(const edit::EditSession&) = nullptr;
};

/// Effects is offered when Create would make one of the effect kinds for the
/// drawn profile: one chokepoint answers both (EDIT_MODE_EFFECTS_DESIGN.md §1.4).
bool EffectsOffered(const edit::EditSession& session) {
    for (const wem::NodeKind kind : {wem::NodeKind::Wc3ParticleEmitter1, wem::NodeKind::Wc3ParticleEmitter2,
                                     wem::NodeKind::Wc3RibbonEmitter, wem::NodeKind::Wc3CornEmitter,
                                     wem::NodeKind::Sc2ParticleEmitter, wem::NodeKind::Sc2RibbonEmitter})
        if (edit::CreatableNodeKind(session.DrawnProfile(), kind))
            return true;
    return false;
}

constexpr std::array<WorkspaceTab, 12> kWorkspaces = {{
    {Workspace::Preview, ViewerMode::Preview, "##mode.preview", ui::Icon::Cube, "ribbon.mode.preview"},
    {Workspace::Nodes, ViewerMode::Edit, "##mode.nodes", ui::Icon::Nodes, "ribbon.mode.nodes"},
    // Between Nodes and Materials: the mesh wears the material, so picking a
    // mesh and then going to its material reads left to right.
    {Workspace::Mesh, ViewerMode::Edit, "##mode.mesh", ui::Icon::Mesh, "ribbon.mode.mesh"},
    // After Mesh: the surface, then how it is laid flat (EDIT_MODE_UV_DESIGN.md
    // §10.5, §14 Q3).
    {Workspace::Uv, ViewerMode::Edit, "##mode.uv", ui::Icon::Texture, "ribbon.mode.uv"},
    // After UV: how the surface shades (EDIT_MODE_NORMALS_DESIGN.md §6).
    {Workspace::Normals, ViewerMode::Edit, "##mode.normals", ui::Icon::Soft, "ribbon.mode.normals"},
    // After Mesh and before Materials: the rig, the meshes, the binding of one
    // to the other, then how they look (EDIT_MODE_SKIN_DESIGN.md §2.1).
    {Workspace::Skin, ViewerMode::Edit, "##mode.skin", ui::Icon::Skin, "ribbon.mode.skin"},
    // After Skin: what the skinned rig does on its own (WEM_PHYSICS_DESIGN.md §9).
    {Workspace::Physics, ViewerMode::Edit, "##mode.physics", ui::Icon::Physics, "ribbon.mode.physics"},
    {Workspace::Materials, ViewerMode::Edit, "##mode.materials", ui::Icon::Material,
     "ribbon.mode.materials"},
    // After Materials: look development, beside the materials.
    {Workspace::Effects, ViewerMode::Edit, "##mode.effects", ui::Icon::Effects, "ribbon.mode.effects",
     EffectsOffered},
    {Workspace::Animations, ViewerMode::Edit, "##mode.animations", ui::Icon::Animation,
     "ribbon.mode.animations"},
    // Last: which material set every other workspace edits, a choice about the
    // whole model.
    {Workspace::Profiles, ViewerMode::Edit, "##mode.profiles", ui::Icon::Profiles,
     "ribbon.mode.profiles"},
    // After everything that edits this model: the Workshop brings in what
    // another model has.
    {Workspace::Workshop, ViewerMode::Edit, "##mode.workshop", ui::Icon::Merge, "ribbon.mode.workshop"},
}};

using hotkeys::Hotkey;
using ribbon_kit::ColumnWidth;
using ribbon_kit::RowLabelWidth;
using ribbon_kit::Tip;
using ribbon_kit::TipText;
using transform_rows::BuildMeshSpaceRows;

// Undo and Redo name the group they would step, when it is one: an agent's
// call, "MCP: mesh_op extrude" (MCP_SERVER_PLAN.md M1.1). A token, not a
// printf format, since the label is not ours to trust.
void StepTip(const char* plainKey, const char* labelledKey, const std::string& label, Hotkey hotkey) {
    if (!ImGui::IsItemHovered())
        return;
    if (label.empty()) {
        ui::Tooltip(TipText(i18n::tr(plainKey), hotkey).c_str());
        return;
    }
    std::string text = i18n::tr(labelledKey);
    if (const usize at = text.find("{label}"); at != std::string::npos)
        text.replace(at, 7, label);
    ui::Tooltip(TipText(text.c_str(), hotkey).c_str());
}

/// What runs beside the clock: the cloth's simulated shape, and Diablo III's and
/// IV's ragdolls, which a gameplay event starts and no model file carries.
/// `cloth` and `ragdoll` are whether each has a button.
struct Simulations {
    bool cloth = false;
    bool ragdoll = false;
    D3Wardrobe* d3 = nullptr; ///< Whose the ragdoll is: one of the two at most.
    D4Actor* d4 = nullptr;

    i32 Count() const {
        return (cloth ? 1 : 0) + (ragdoll ? 1 : 0);
    }
};

Simulations SimulationsOf(ViewerApp& app) {
    Simulations sims;
    const renderer::model::Actor* focus = app.Playback().FocusActor();
    // A document's soft body is drawn by the same deform and is no cloth:
    // while it is on, the button is for a model that has one.
    const edit::EditSession* edited = app.Edit().Session();
    const bool softOnly = edited != nullptr && edited->ModelIndex() < edited->Document().models.size() &&
                          edited->Document().models[edited->ModelIndex()].physics.cloths.empty();
    // Off, it is there whatever the model, so it can always be put back.
    sims.cloth = !app.Service().Settings().ClothDeform() ||
                 (focus && !focus->render.deformStaging.empty() && !softOnly);
    if (D3Wardrobe* d3 = app.Features().D3(); d3 && d3->HasRagdoll())
        sims.d3 = d3;
    else if (D4Actor* d4 = app.Features().D4(); d4 && d4->HasRagdoll())
        sims.d4 = d4;
    sims.ragdoll = sims.d3 || sims.d4;
    return sims;
}

/// Their buttons, one under the other.
void BuildSimulationButtons(UiContext& ctx, const Simulations& sims) {
    static constexpr std::array<const char*, 2> kKeys = {"menu.debug.physics.deform", "menu.debug.physics.ragdoll"};
    const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
    if (sims.cloth) {
        auto& settings = ctx.app.Service().Settings();
        const bool on = settings.ClothDeform();
        if (ui::RibbonSmallButton("##clothdeform", ui::Icon::Cloth, i18n::tr(kKeys[0]), true, on, w)) {
            settings.SetClothDeform(!on);
            ctx.MarkSettingsDirty();
        }
    }
    if (sims.ragdoll) {
        const bool on = sims.d3 ? sims.d3->Ragdoll() : sims.d4->Ragdoll();
        if (ui::RibbonSmallButton("##ragdoll", ui::Icon::Ragdoll, i18n::tr(kKeys[1]), true, on, w)) {
            if (sims.d3)
                sims.d3->SetRagdoll(!on);
            else
                sims.d4->SetRagdoll(!on);
        }
    }
}

} // namespace

Ribbon::Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
               ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
               AnimationManager& animationManager, CurveEditor& curveEditor, FaceLinesWindow& faceLines)
    : ctx_(ctx), menus_(menus), animationWindow_(animationWindow), openDialog_(openDialog),
      exportDialogs_(exportDialogs), exportWindow_(exportWindow), settings_(settings),
      animationManager_(animationManager), curveEditor_(curveEditor), faceLines_(faceLines) {}

bool Ribbon::ShotHolds(const char* popupId) const {
    return shotPopupId_ && std::strcmp(shotPopupId_, popupId) == 0;
}

ViewerMode Ribbon::Mode() const {
    return ctx_.app.Documents().ActiveState().mode;
}

Workspace Ribbon::ActiveWorkspace() const {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    // A Preview document has one workspace whatever the field says, so a tab
    // switched away from mid-edit cannot leave the ribbon showing node tools
    // over a model that has no buffer.
    return state.mode == ViewerMode::Edit ? state.workspace : Workspace::Preview;
}

void Ribbon::Build(UiFrame& frame) {
    BuildRail();
    // The rail switches the workspace at once: the groups are the new one's.
    frame.Resolve();

    if (ui::BeginRibbon()) {
        if (ui::BeginRibbonMenus()) {
            menus_.BuildStrip();
            // Background work nobody asked for — the client-database prewarm —
            // reports here instead of taking the screen.
            tools::DrawProgressStatus(ctx_.app.Tasks());
            // An export asked for while it runs starts after it.
            if (const std::string waiting = ctx_.app.Tasks().Waiting(); !waiting.empty()) {
                char line[560];
                std::snprintf(line, sizeof(line), i18n::tr("progress.waiting"), waiting.c_str());
                ImGui::SameLine();
                ImGui::TextColored(ui::CautionInk(), "%s", line);
                if (ImGui::IsItemHovered())
                    ui::Tooltip(i18n::tr("progress.waiting.tip"));
            }
#if WDX_HAVE_MCP
            // An agent connected says so here, and the click opens its log.
            if (ui::DrawMcpIndicator(ctx_.app))
                ctx_.mcpLogRequested = true;
#endif
            // The one place the whole path of what is loaded is written out; the
            // document tabs carry the file name alone. In Edit Mode the entry's
            // own one-line summary takes precedence: what the conversion cost is
            // worth more than a path the tab already names.
            const std::string& editStatus = ctx_.app.Edit().Status();
            const std::filesystem::path& model = ctx_.app.Documents().ActiveState().modelPath;
            if ((Mode() == ViewerMode::Edit || ctx_.app.Edit().Entering()) && !editStatus.empty())
                ui::RibbonMenuStatus(editStatus.c_str());
            else if (!model.empty())
                ui::RibbonMenuStatus(io::PathToUtf8(model).c_str());
            ui::EndRibbonMenus();
        }
        BuildDocumentGroup();
        BuildEditGroup(frame);
        const Workspace workspace = ActiveWorkspace();
        if (workspace == Workspace::Nodes) {
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Animations) {
            // The transport is the timeline's, beside the time it acts on
            // (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Mesh) {
            // No Playback: the clock is stopped, as in Nodes
            // (EDIT_MODE_MESH_DESIGN.md §2.3).
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Uv) {
            // No Playback: the clock is stopped, as in Mesh.
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Normals) {
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Skin) {
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Physics) {
            // No Playback: the model rests, and the Test has its own.
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Effects) {
            // The stage's own: the model is not on screen (EDIT_MODE_EFFECTS_DESIGN.md §2.4).
            frame.Module(workspace).Ribbon(frame);
        } else if (workspace == Workspace::Materials) {
            // The model keeps playing in this workspace (§2.2), so the
            // transport stays; the animation it plays is paired with Tools.
            frame.Module(workspace).Ribbon(frame);
            BuildPlaybackGroup();
        } else if (workspace == Workspace::Profiles) {
            // A set is judged the way it draws, so the model plays here too.
            frame.Module(workspace).Ribbon(frame);
            BuildPlaybackGroup();
        } else if (workspace == Workspace::Workshop) {
            // The preview is a donor animation in motion.
            frame.Module(workspace).Ribbon(frame);
            BuildPlaybackGroup();
        } else {
            BuildSceneGroup();
            BuildFaceGroup();
            frame.Module(workspace).Ribbon(frame);
        }
        BuildToolsGroup();
    }
    ui::EndRibbon();
}

// The application tile heads the rail and the mode tabs run down from it. The
// tile is a menu rather than a mode: opening a model is something every mode
// does. Its mark turns while a load is running.
void Ribbon::BuildRail() {
    if (ui::BeginRibbonRail()) {
        const bool menuUp = ImGui::IsPopupOpen("##filemenu");
        const bool openFile = ui::RailTile("##file", menuUp, ctx_.app.Tasks().Busy());
        const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
        // The tile wears no word, so its name is a hover away.
        if (!menuUp && ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("menu.file"));
        if (openFile)
            ImGui::OpenPopup("##filemenu");
        if (ShotHolds("##file"))
            ImGui::OpenPopup("##filemenu", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(anchor);
        if (ImGui::BeginPopup("##filemenu")) {
            menus_.BuildFileItems();
            ImGui::EndPopup();
        }
        // One tab is no choice, so Preview mode draws the tile alone — which is
        // what "the tabs appear in Edit Mode" means in terms of the widget.
        const ViewerMode mode = Mode();
        if (mode == ViewerMode::Edit) {
            const Workspace active = ActiveWorkspace();
            const edit::EditSession* session = ctx_.app.Edit().Session();
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                railDragged_ = false;
            const auto tabOf = [](Workspace w) -> const WorkspaceTab& {
                return *std::find_if(kWorkspaces.begin(), kWorkspaces.end(),
                                     [w](const WorkspaceTab& tab) { return tab.workspace == w; });
            };
            const auto shown = [&](Workspace w) {
                const WorkspaceTab& tab = tabOf(w);
                if (session && !WorkspaceOffered(session->Profile(), w))
                    return false;
                return !tab.offered || (session && tab.offered(*session));
            };
            // Preview heads the rail; the editing tabs follow in the order the
            // user dragged them into (ui/workspace_layout.h).
            std::vector<Workspace> defaults;
            for (const WorkspaceTab& tab : kWorkspaces)
                if (tab.workspace != Workspace::Preview)
                    defaults.push_back(tab.workspace);
            std::vector<Workspace> order = ui::ArrangedRail(defaults);
            const WorkspaceTab& preview = tabOf(Workspace::Preview);
            if (ui::RailTab(preview.id, preview.icon, i18n::tr(preview.key), active == Workspace::Preview))
                ctx_.app.Edit().SetWorkspace(Workspace::Preview);
            // Held and pulled past a neighbour: the two trade places, once the
            // whole rail is drawn.
            std::optional<std::pair<usize, usize>> trade;
            for (usize i = 0; i < order.size(); ++i) {
                const Workspace w = order[i];
                if (!shown(w))
                    continue;
                const WorkspaceTab& tab = tabOf(w);
                const bool clicked = ui::RailTab(tab.id, tab.icon, i18n::tr(tab.key), active == w);
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                    ImGui::OpenPopup("##railorder");
                if (ImGui::IsItemActive() && !ImGui::IsItemHovered()) {
                    const f32 y = ImGui::GetIO().MousePos.y;
                    const i32 step = y < ImGui::GetItemRectMin().y ? -1 : y > ImGui::GetItemRectMax().y ? 1 : 0;
                    for (i32 j = static_cast<i32>(i) + step; step != 0 && j >= 0 && j < static_cast<i32>(order.size());
                         j += step) {
                        if (shown(order[static_cast<usize>(j)])) {
                            trade = std::make_pair(i, static_cast<usize>(j));
                            break;
                        }
                    }
                }
                if (clicked && !railDragged_)
                    ctx_.app.Edit().SetWorkspace(w);
            }
            if (trade) {
                std::swap(order[trade->first], order[trade->second]);
                railDragged_ = true;
                ui::SetRailOrder(order);
            }
            if (ImGui::BeginPopup("##railorder")) {
                if (ImGui::MenuItem(i18n::tr("rail.reset_order")))
                    ui::SetRailOrder({});
                ImGui::EndPopup();
            }
        }
    }
    ui::EndRibbonRail();
}

// Open is the command this group is FOR, and the other three are what you do
// once something is open. So one large button and a column of three small ones
// rather than five of equal weight: the group was the widest thing on the strip
// and most of that width was spent saying the same thing four times. Edit Mode
// adds Save as a second large one.
void Ribbon::BuildDocumentGroup() {
    ViewerApp& app = ctx_.app;
    static constexpr std::array<const char*, 3> kCommandKeys = {"ribbon.save", "ribbon.export",
                                                                "ribbon.frames"};
    ui::RibbonGroup(i18n::tr("ribbon.group.document"), ui::Icon::Open, [&] {
        // New is the other way a session starts, so it stands beside Open — and
        // only while nothing is being edited, where Save takes the second large
        // slot. Editing, it is still File ▸ New and Ctrl+N; there is no room for
        // three large buttons in a group that was already the widest one.
        if (!app.Edit().Session()) {
            if (ui::RibbonButton("##new", ui::Icon::File, i18n::tr("ribbon.new")))
                ctx_.newModelRequested = true;
            Tip("menu.file.new", Hotkey::New);
        }
        if (ui::RibbonButton("##open", ui::Icon::Open, i18n::tr("ribbon.open")))
            openDialog_.PickAndOpen();
        Tip("menu.file.open", Hotkey::Open);

        // Edit Mode's Save, as large as Open: while editing it is the other
        // command this group is for. Always live — the first Save of a buffer
        // with no `.wem` behind it is how it gets one.
        if (const edit::EditSession* session = app.Edit().Session()) {
            if (ui::RibbonButton("##save", ui::Icon::Save, i18n::tr("app.save")))
                exportDialogs_.Save();
            if (ImGui::IsItemHovered()) {
                char tip[512];
                if (session->SavePath().empty())
                    std::snprintf(tip, sizeof(tip), "%s", i18n::tr("edit.save.tip_new"));
                else
                    std::snprintf(tip, sizeof(tip), i18n::tr("edit.save.tip"),
                                  io::PathToUtf8(session->SavePath().filename()).c_str());
                ui::Tooltip(TipText(tip, Hotkey::Save).c_str());
            }
        }

        const ModelCapabilities caps = app.Exports().Capabilities();
        const f32 w = ColumnWidth(kCommandKeys.data(), static_cast<i32>(kCommandKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);

        // Save As writes a model back in its own format: MDX/MDL, a `.m3` through
        // the M3 writer, an effect copied verbatim, and a WEM model — the edit
        // buffer, a `.wem` tab — as `.wem`. A `.m2` has no writer, so the button
        // greys out rather than opening a dialog that can only fail at the end.
        if (ui::RibbonSmallButton("##saveas", ui::Icon::Save, i18n::tr("ribbon.save"), caps.saveAs(),
                                  false, w))
            exportDialogs_.SaveAs();
        Tip("menu.file.save_as", Hotkey::SaveAs);

        // Separate from Save As: everything behind this one CONVERTS. Every model
        // this build draws can be written to WEM, which is why the button is gated
        // on the model's source; the game targets keep their own gates inside.
        const bool openExport = ui::RibbonSmallButton("##export", ui::Icon::Export,
                                                      i18n::tr("ribbon.export"), caps.exportWem,
                                                      false, w);
        const ui::PopupAnchor exportAnchor = ui::ItemPopupAnchor();
        if (openExport)
            ImGui::OpenPopup("##exportmenu");
        if (ShotHolds("##export"))
            ImGui::OpenPopup("##exportmenu", ImGuiPopupFlags_NoReopen);
        Tip("menu.file.export");
        ui::SetNextPopupUnder(exportAnchor);
        if (ImGui::BeginPopup("##exportmenu")) {
            if (ImGui::MenuItem(i18n::tr("menu.file.export_wem"), nullptr, false, caps.exportWem))
                exportDialogs_.ExportWem();
            // A parsed Warcraft III model uses Save As, which does not have to
            // derive a material set it already carries; a WEM model is written as
            // either generation here. The M3 row is the same one game over.
            if (ImGui::MenuItem(i18n::tr("menu.file.export_mdx"), nullptr, false, caps.exportMdx))
                exportDialogs_.ExportMdx();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_m3"), nullptr, false, caps.exportM3))
                exportDialogs_.ExportM3();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_m3a"), nullptr, false, caps.exportM3a))
                exportDialogs_.ExportM3a();
            // And out of the family altogether, for Blender and everything else.
            if (ImGui::MenuItem(i18n::tr("menu.file.export_gltf"), nullptr, false, caps.exportGltf))
                exportDialogs_.ExportGltf();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_obj"), nullptr, false, caps.exportObj))
                exportDialogs_.ExportObj();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_fbx"), nullptr, false, caps.exportFbx))
                exportDialogs_.ExportFbx();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_print"), nullptr, false, caps.exportPrint))
                exportDialogs_.ExportPrint();
            ImGui::EndPopup();
        }

        const bool hasModel = !app.Documents().ActiveState().modelPath.empty();
        const bool hasAnims = hasModel && !app.Playback().SequenceNames().empty();
        if (ui::RibbonSmallButton("##frames", ui::Icon::Frames, i18n::tr("ribbon.frames"), hasAnims,
                                  exportWindow_.IsOpen(), w)) {
            if (exportWindow_.IsOpen())
                exportWindow_.Close();
            else
                exportWindow_.Open(app.Playback().ActiveSequence());
        }
        Tip("menu.file.export_frames");

        ui::EndRibbonRows();
    });
}

// Its own group rather than a tail on Document (EDIT_MODE_DESIGN.md §4): in
// Preview it is one command, and in Edit Mode it is the three that are about the
// buffer — which is a different thing from the four that are about the file.
void Ribbon::BuildEditGroup(UiFrame& frame) {
    ViewerApp& app = ctx_.app;
    static constexpr std::array<const char*, 3> kEditKeys = {"ribbon.apply", "edit.undo",
                                                             "edit.redo"};
    ui::RibbonGroup(i18n::tr("ribbon.group.edit"), ui::Icon::Edit, [&] {
        if (Mode() != ViewerMode::Edit) {
            // Greyed out with no reason is the support question this avoids: the
            // tooltip says WHICH of §1.1's three conditions failed.
            const ModelCapabilities caps = app.Exports().Capabilities();
            const bool pressed = ui::RibbonButton("##editmodel", ui::Icon::Edit, i18n::tr("ribbon.edit"),
                                                  caps.editable && !app.Edit().Entering());
            const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
            // A conversion optimizes the document it makes, and what it does
            // is the user's to choose as it happens: asked first, unless told
            // not to. A `.wem` is already a document, and enters.
            // A shipped `.m3` asks with its own set (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).
            const bool starcraft = app.Edit().EntersStarCraft();
            if (pressed) {
                if (app.Edit().EnterConverts() &&
                    (starcraft ? app.Edit().Sc2Entry().ask : app.Edit().Optimize().ask))
                    ImGui::OpenPopup("##editentry");
                else
                    app.Edit().EnterOffFrame();
            }
            if (ShotHolds("##editmodel"))
                ImGui::OpenPopup("##editentry", ImGuiPopupFlags_NoReopen);
            // On the greyed button too: the refusal is what its tooltip is for,
            // and a disabled item answers no plain hover.
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(TipText(i18n::tr(caps.editable ? "ribbon.edit.tip" : caps.editRefusalKey)).c_str());
            ui::SetNextPopupUnder(anchor);
            if (ImGui::BeginPopup("##editentry")) {
                ImGui::TextUnformatted(i18n::tr(starcraft ? "ribbon.edit.sc2" : "ribbon.edit.optimize"));
                ImGui::Separator();
                if (starcraft) {
                    Sc2EntryChoices choices = app.Edit().Sc2Entry();
                    if (ui::Sc2EntryRows(choices))
                        app.Edit().SetSc2Entry(choices, /*save=*/true);
                } else {
                    ConversionOptimize optimize = app.Edit().Optimize();
                    if (ui::ConversionOptimizeRows(optimize))
                        app.Edit().SetOptimize(optimize, /*save=*/true);
                }
                ImGui::Separator();
                if (ImGui::Button(i18n::tr("ribbon.edit.enter"))) {
                    ImGui::CloseCurrentPopup();
                    app.Edit().EnterOffFrame();
                }
                ImGui::SameLine();
                if (ImGui::Button(i18n::tr("app.cancel")))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            return;
        }

        edit::EditSession* session = app.Edit().Session();
        const f32 w = ColumnWidth(kEditKeys.data(), static_cast<i32>(kEditKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);

        // Apply is the one command with teeth: it rebuilds the actor from the
        // buffer NOW instead of waiting for §10's policy.
        const bool stale = session && session->Stale();
        if (ui::RibbonSmallButton("##apply", ui::Icon::Restart, i18n::tr("ribbon.apply"), stale,
                                  false, w))
            app.Edit().Apply();
        if (ImGui::IsItemHovered()) {
            char tip[160];
            std::snprintf(tip, sizeof(tip), i18n::tr("ribbon.apply.tip"),
                          session ? static_cast<int>(session->PendingEdits()) : 0);
            ImGui::SetTooltip("%s", tip);
        }

        // The keys do the same through ViewerUI::HandleShortcuts; these are here
        // because a command with no button is a command the user has to be told
        // about, and because the pair is where the journal's state shows.
        if (ui::RibbonSmallButton("##undo", ui::Icon::Undo, i18n::tr("edit.undo"),
                                  app.Edit().NextStep(true) != edit::StepOwner::None, false, w)) {
            frame.Module(Workspace::Skin).SettleLive();
            app.Edit().UndoStep();
        }
        StepTip("edit.undo.tip", "edit.undo.labelled", app.Edit().StepLabel(true), Hotkey::Undo);
        if (ui::RibbonSmallButton("##redo", ui::Icon::Redo, i18n::tr("edit.redo"),
                                  app.Edit().NextStep(false) != edit::StepOwner::None, false, w)) {
            frame.Module(Workspace::Skin).SettleLive();
            app.Edit().RedoStep();
        }
        StepTip("edit.redo.tip", "edit.redo.labelled", app.Edit().StepLabel(false), Hotkey::Redo);

        ui::EndRibbonRows();
    });
}

// The transport with no animation beside it: Materials, Profiles and the
// Workshop, where the animation is paired with Tools (BuildToolsGroup).
void Ribbon::BuildPlaybackGroup() {
    ui::RibbonGroup(i18n::tr("ribbon.group.playback"), ui::Icon::Play, [&] {
        BuildTransport(/*compact=*/false);
        if (const Simulations sims = SimulationsOf(ctx_.app); sims.Count() > 0) {
            ui::BeginRibbonRows(3, 0.0f);
            BuildSimulationButtons(ctx_, sims);
            ui::EndRibbonRows();
        }
    });
}

// The scene clock is what every profile advances on — animation, particles,
// ribbons and corn-fx alike — so one pair of buttons covers every format,
// including one with no sequence list at all.
void Ribbon::BuildTransport(bool compact) {
    const auto button = [compact](const char* id, ui::Icon icon, const char* key, bool active, f32 width) {
        return compact ? ui::RibbonSmallButton(id, icon, i18n::tr(key), true, active, width)
                       : ui::RibbonButton(id, icon, i18n::tr(key), true, active);
    };
    // A large button leaves the cursor beside it, a small one under it.
    const auto beside = [compact] {
        if (compact)
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
    };
    // One width for both its words, so the buttons after it stay put.
    static constexpr std::array<const char*, 2> kToggleKeys = {"toolbar.play", "toolbar.pause"};
    const f32 toggleW = ColumnWidth(kToggleKeys.data(), static_cast<i32>(kToggleKeys.size()));

    PlaybackController& playback = ctx_.app.Playback();
    const bool paused = playback.IsPaused();
    if (button("##transport.toggle", paused ? ui::Icon::Play : ui::Icon::Pause, kToggleKeys[paused ? 0 : 1], false,
               toggleW)) {
        // A posed model must come from the current buffer (§10).
        if (paused)
            ctx_.app.Edit().SyncIfStale();
        playback.SetPaused(!paused);
    }
    Tip(paused ? "toolbar.play.tip" : "toolbar.pause.tip");

    beside();
    if (button("##transport.restart", ui::Icon::Restart, "toolbar.restart", false, 0.0f)) {
        ctx_.app.Edit().SyncIfStale();
        playback.RestartPlayback();
    }
    Tip("toolbar.restart.tip");

    // Beside the transport because it is the rest of that control: an `.m3`
    // needs several plays at once plus the global loops it starts itself.
    if (const Sc2AnimationFiles* sc2 = ctx_.app.Features().Sc2(); sc2 && sc2->CanAttach()) {
        beside();
        if (button("##animfiles", ui::Icon::Tracks, "toolbar.animfiles", animationWindow_.IsOpen(), 0.0f))
            animationWindow_.SetOpen(!animationWindow_.IsOpen());
        Tip("toolbar.animfiles.tip");
    }
}

// Preview's: the animation, its caption over its list, and the transport under
// it, which costs the row no width. The camera is chosen in the viewport menu
// (View).
void Ribbon::BuildSceneGroup() {
    ui::RibbonGroup(i18n::tr("ribbon.group.scene"), ui::Icon::Cube, [this] {
        const bool animated = !ctx_.app.Playback().SequenceNames().empty();
        ui::BeginRibbonRows(animated ? 3 : 1, 0.0f);
        if (animated) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(i18n::tr("toolbar.animation"));
            // The text alone is shorter than the row BeginRibbonRows counted.
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
            BuildAnimationCombo();
        }
        BuildTransport(/*compact=*/true);
        ui::EndRibbonRows();
        if (const Simulations sims = SimulationsOf(ctx_.app); sims.Count() > 0) {
            ui::BeginRibbonRows(sims.Count(), 0.0f);
            BuildSimulationButtons(ctx_, sims);
            ui::EndRibbonRows();
        }
    });
}

void Ribbon::BuildSceneRows() {
    if (ctx_.app.Playback().SequenceNames().empty())
        return;
    static constexpr std::array<const char*, 1> kRowKeys = {"toolbar.animation"};
    ui::BeginRibbonRows(1, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));
    ui::RibbonRow(i18n::tr("toolbar.animation"));
    BuildAnimationCombo();
    ui::EndRibbonRows();
}

void Ribbon::BuildAnimationCombo() {
    PlaybackController& playback = ctx_.app.Playback();
    const auto& seqs = playback.SequenceNames();
    const i32 sel = playback.ActiveSequence();
    ImGui::SetNextItemWidth(ui::kSequenceComboWidth);
    if (ui::SearchCombo combo("##animation", seqs[std::clamp(sel, 0, static_cast<i32>(seqs.size()) - 1)].c_str(),
                              seqs.size());
        combo) {
        for (i32 i = 0; i < static_cast<i32>(seqs.size()); ++i) {
            if (!combo.Shows(seqs[i].c_str()))
                continue;
            ImGui::PushID(i);
            if (combo.Row(seqs[i].c_str(), i == sel))
                playback.SelectSequence(i);
            // A Diablo IV clip is listed by its power; the animation it plays shows here.
            if (const D4Actor* d4 = ctx_.app.Features().D4(); d4 && ImGui::IsItemHovered())
                if (const std::string clip = d4->ClipName(i); !clip.empty() && clip != seqs[i])
                    ImGui::SetTooltip("%s", clip.c_str());
            ImGui::PopID();
        }
    }
    if (ActiveWorkspace() == Workspace::Workshop && ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::Expand(i18n::tr("workshop.animation.tip")).c_str());
}

// The focus actor's face, where its model names one: a line made for it,
// played with its voice (FACE_PLAYER_DESIGN.md §8).
void Ribbon::BuildFaceGroup() {
    FacePreview* face = ctx_.app.Features().Face();
    if (!face)
        return;
    const FacePreview::Status status = face->Current();
    // A model with bones and no face of its own may still take a WFD's.
    if (status.stage == FacePreview::Stage::None && !face->CanOpenWfd())
        return;
    ui::RibbonGroup(i18n::tr("ribbon.group.face"), ui::Icon::Person, [&] {
        const auto openWfd = [&] {
            const std::filesystem::path folder = ctx_.app.Documents().ActiveState().modelPath.parent_path();
            if (const auto path = PickWfdFile(folder))
                face->OpenWfd(*path);
        };
        if (status.stage == FacePreview::Stage::None) {
            const bool failed = !face->LastError().empty();
            ui::BeginRibbonRows(failed ? 2 : 1, 0.0f);
            if (ui::RibbonSmallButton("##face.wfd", ui::Icon::Open, i18n::tr("face.open_wfd")))
                openWfd();
            Tip("face.open_wfd.tip");
            if (failed) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", i18n::tr("face.error"));
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", face->LastError().c_str());
            }
            ui::EndRibbonRows();
            return;
        }
        const std::vector<std::string>& labels = face->LineLabels();
        const bool playing = face->Playing();
        const bool canPlay = status.stage == FacePreview::Stage::Ready && !labels.empty();
        static constexpr std::array<const char*, 2> kRowKeys = {"face.set", "face.line"};
        const f32 labelW = RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size()));
        ui::BeginRibbonRows(3, labelW);
        // The set the lines below are of, which the browser changes.
        ui::RibbonRow(i18n::tr("face.set"));
        const i32 set = face->CurrentSet();
        const std::string setName = set >= 0 ? face->Sets()[static_cast<usize>(set)]->name : i18n::tr("face.set.none");
        ImGui::BeginDisabled(status.stage != FacePreview::Stage::Ready);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        const std::string setShown =
            ui::FitName(setName, ui::kFaceComboWidth - 2.0f * ImGui::GetStyle().FramePadding.x);
        if (ImGui::Button((setShown + "###face.set").c_str(), ImVec2(ui::kFaceComboWidth, 0.0f)))
            faceLines_.SetOpen(!faceLines_.IsOpen());
        ImGui::PopStyleVar();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) {
            // With the rig's file name; storage paths may use either slash.
            const usize slash = status.rig.find_last_of("/\\");
            const std::string rig = slash == std::string::npos ? status.rig : status.rig.substr(slash + 1);
            const std::string tip = i18n::tr("face.set.tip");
            ui::Tooltip((rig.empty() ? tip : tip + "\n" + rig).c_str());
        }
        ui::RibbonRow(i18n::tr("face.line"));
        ImGui::SetNextItemWidth(ui::kFaceComboWidth);
        const i32 sel = std::clamp(face->Selected(), 0, (std::max)(static_cast<i32>(labels.size()) - 1, 0));
        ImGui::BeginDisabled(labels.empty());
        // The list is wider than the field: a line's name is longer than its room there.
        ImGui::SetNextWindowSizeConstraints(ImVec2(ui::kSequenceComboWidth, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
        if (ImGui::BeginCombo("##face.line", labels.empty() ? "" : labels[static_cast<usize>(sel)].c_str())) {
            if (ImGui::IsWindowAppearing()) {
                faceFilter_.clear();
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##face.search", i18n::tr("face.search"), &faceFilter_);
            const std::string needle = tools::ToLowerAscii(faceFilter_);
            std::vector<i32> shown;
            for (i32 i = 0; i < static_cast<i32>(labels.size()); ++i)
                if (needle.empty() || tools::ToLowerAscii(labels[static_cast<usize>(i)]).find(needle) != std::string::npos)
                    shown.push_back(i);
            // Under the search, so it stays put while the list scrolls.
            const f32 rows = static_cast<f32>(std::clamp(static_cast<i32>(shown.size()), 1, 16));
            if (ImGui::BeginChild("##face.lines", ImVec2(0.0f, rows * ImGui::GetTextLineHeightWithSpacing()))) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<i32>(shown.size()));
                while (clipper.Step())
                    for (i32 row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                        const i32 line = shown[static_cast<usize>(row)];
                        ImGui::PushID(line);
                        if (ImGui::Selectable(labels[static_cast<usize>(line)].c_str(), line == sel)) {
                            face->Select(line);
                            // One playing gives way to the one picked.
                            if (playing)
                                face->Play();
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::PopID();
                    }
            }
            ImGui::EndChild();
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();

        // What the face is doing, or why it cannot; the long reason on hover.
        std::string note;
        std::string why;
        if (!face->LastError().empty()) {
            note = i18n::tr("face.error");
            why = face->LastError();
        } else if (status.stage == FacePreview::Stage::Failed) {
            note = i18n::tr("face.failed");
            why = status.detail;
        } else if (status.stage == FacePreview::Stage::Indexing || status.indexing) {
            note = status.fractionKnown
                       ? i18n::Formatted("face.indexing.percent", static_cast<i32>(status.fraction * 100.0f))
                       : std::string(i18n::tr("face.indexing"));
        } else if (labels.empty()) {
            note = i18n::tr("face.no_lines");
        } else if (!status.detail.empty()) {
            note = i18n::tr("face.bones_missing");
            why = status.detail;
        }
        // Play under the line it plays, and the voice, its timing and the file at
        // the row's right end, as glyphs. The note has what they leave, and Play's
        // room too while there is nothing to play.
        static constexpr ribbon_kit::LevelCommand kMute = {
            .id = "##face.mute", .icon = ui::Icon::Voice, .nameKey = "face.mute", .tipKey = "face.mute.tip"};
        static constexpr ribbon_kit::LevelCommand kSync = {.id = "##face.sync",
                                                           .icon = ui::Icon::Tracks,
                                                           .nameKey = "face.sync.authored",
                                                           .tipKey = "face.sync.authored.tip"};
        static constexpr ribbon_kit::LevelCommand kOpenWfd = {
            .id = "##face.wfd", .icon = ui::Icon::Open, .nameKey = "face.open_wfd", .tipKey = "face.open_wfd.tip"};
        const bool sync = face->HasAuthoredSync();
        const f32 glyphs = sync ? 3.0f : 2.0f;
        const f32 glyphsX = labelW + ui::kFaceComboWidth - glyphs * ImGui::GetFrameHeight() -
                            (glyphs - 1.0f) * ui::RibbonIconGap();
        f32 noteX = 0.0f;
        if (playing || canPlay || note.empty()) {
            static constexpr std::array<const char*, 2> kPlayKeys = {"toolbar.play", "face.stop"};
            const f32 playW = ColumnWidth(kPlayKeys.data(), static_cast<i32>(kPlayKeys.size()));
            if (ui::RibbonSmallButton("##face.play", playing ? ui::Icon::Stop : ui::Icon::Play,
                                      i18n::tr(kPlayKeys[playing ? 1 : 0]), playing || canPlay, false, playW)) {
                if (playing)
                    face->Stop();
                else
                    face->Play();
            }
            Tip(playing ? "face.stop.tip" : "face.play.tip");
            noteX = playW + ImGui::GetStyle().ItemSpacing.x;
            ImGui::SameLine(noteX);
        }
        if (!note.empty()) {
            const std::string shown = ui::FitName(note, glyphsX - noteX - ImGui::GetStyle().ItemSpacing.x);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", shown.c_str());
            if (ImGui::IsItemHovered() && (!why.empty() || shown != note))
                ImGui::SetTooltip("%s", (shown == note ? why : why.empty() ? note : note + "\n" + why).c_str());
        }
        ImGui::SameLine(glyphsX);
        const bool muted = face->Muted();
        if (ribbon_kit::Live(true, kMute, true, muted) == ui::RibbonPress::Main)
            face->SetMuted(!muted);
        if (sync) {
            const bool authored = face->AuthoredSync();
            if (ribbon_kit::Live(false, kSync, true, authored) == ui::RibbonPress::Main)
                face->SetAuthoredSync(!authored);
        }
        if (ribbon_kit::Live(false, kOpenWfd, true, false) == ui::RibbonPress::Main)
            openWfd();
        ui::EndRibbonRows();
    });
}

void Ribbon::BuildToolsGroup() {
    const auto tools = [this] {
        const bool explorerOpen = ctx_.app.Explorer().IsOpen();
        if (ui::RibbonButton("##explorer", ui::Icon::Storage, i18n::tr("ribbon.explorer"), true, explorerOpen))
            ctx_.app.Explorer().SetOpen(!explorerOpen);
        Tip("menu.tools.storage_explorer");

        if (ui::RibbonButton("##settingsbtn", ui::Icon::Settings, i18n::tr("menu.settings")))
            settings_.Open();
    };
    // What the Animations workspace alone opens has a group of its own before
    // Tools. A pair, so that group takes no room from Transform: at 1280 the
    // two share Tools' drop-down, which is all the row has room for.
    if (ActiveWorkspace() == Workspace::Animations)
        ui::RibbonGroupPair(
            i18n::tr("ribbon.group.animation"), ui::Icon::Animation, [this] { BuildAnimationTools(); },
            i18n::tr("ribbon.group.tools"), ui::Icon::Settings, tools);
    // Materials and the Workshop play the model (§2.2), and the animation it
    // plays is chosen as Preview chooses it; paired the same way, so it folds
    // nothing before it.
    else if (!ctx_.app.Playback().SequenceNames().empty() &&
             (ActiveWorkspace() == Workspace::Materials ||
              (ActiveWorkspace() == Workspace::Workshop && WorkshopState::PlaysTheModel(ctx_.app.Edit().Workshop().tool))))
        ui::RibbonGroupPair(
            i18n::tr("ribbon.group.scene"), ui::Icon::Cube, [this] { BuildSceneRows(); },
            i18n::tr("ribbon.group.tools"), ui::Icon::Settings, tools);
    else
        ui::RibbonGroup(i18n::tr("ribbon.group.tools"), ui::Icon::Settings, tools);
}

void Ribbon::BuildAnimationTools() {
    // Sequences, in the workspace whose clips it lists (§7.1).
    if (ui::RibbonButton("##sequencesbtn", ui::Icon::Sequences, i18n::tr("ribbon.sequences"), true,
                         animationManager_.IsOpen())) {
        if (animationManager_.IsOpen())
            animationManager_.Close();
        else
            animationManager_.Open();
    }
    Tip("ribbon.sequences.tip");
    // The Curve Editor, in the workspace whose curves it edits
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §3.1).
    if (ui::RibbonButton("##curveeditorbtn", ui::Icon::Curve, i18n::tr("ribbon.curve_editor")))
        curveEditor_.OpenTool();
    Tip("ribbon.curve_editor.tip");
    // The TVAnim Editor beside it (EDIT_MODE_TVANIM_DESIGN.md §2.1), where the
    // session's game has its part written.
    if (const edit::EditSession* session = ctx_.app.Edit().Session();
        session && edit::TvGameOf(session->Profile())) {
        if (ui::RibbonButton("##tvanimbtn", ui::Icon::Texture, i18n::tr("ribbon.tvanim"), true,
                             TvAnimWindowUp(ctx_.app)))
            ctx_.ToggleTvAnim();
        Tip("ribbon.tvanim.tip", Hotkey::TvAnimOpen);
    }
    // Reduce Keys is a Workshop tool: it previews on a copy and wants the
    // Workshop's panel (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1).
    if (ui::RibbonButton("##reducekeysbtn", ui::Icon::Purge, i18n::tr("ribbon.reduce_keys"))) {
        ctx_.app.Edit().Workshop().tool = WorkshopState::Tool::ReduceKeys;
        ctx_.app.Edit().SetWorkspace(Workspace::Workshop);
        ctx_.app.Edit().TouchWorkshop();
    }
    Tip("ribbon.reduce_keys.tip");
    // Fit Curves beside it, where a profile offers it (SC2_CURVE_LIFT_DESIGN.md §8.1).
    if (const edit::EditSession* session = ctx_.app.Edit().Session();
        session && WorkshopToolOffered(session->Profile(), WorkshopState::Tool::FitCurves)) {
        if (ui::RibbonButton("##fitcurvesbtn", ui::Icon::TangentSmooth, i18n::tr("ribbon.fit_curves"))) {
            ctx_.app.Edit().Workshop().tool = WorkshopState::Tool::FitCurves;
            ctx_.app.Edit().SetWorkspace(Workspace::Workshop);
            ctx_.app.Edit().TouchWorkshop();
        }
        Tip("ribbon.fit_curves.tip");
    }
}

} // namespace whiteout::flakes

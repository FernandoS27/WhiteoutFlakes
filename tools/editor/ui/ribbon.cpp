#include "ui/ribbon.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "documents/playback_controller.h"
#include "edit/material_preview.h"
#include "export/model_export_service.h"
#include "features/d3_wardrobe.h"
#include "features/game_features.h"
#include "features/sc2_animation_files.h"
#include "features/wow_appearance.h"
#include "imgui_palette.h"
#if WDX_HAVE_MCP
#include "ui/mcp_approval.h"
#endif
#include "capture/export_window.h"
#include "color_pack.h"
#include "edit/anim_edits.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_edits.h"
#include "edit/node_commands.h"
#include "edit/node_edits.h"
#include "edit/physics_mode.h"
#include "edit/profile_edits.h"
#include "edit/rig_repose.h"
#include "edit/select_combine.h"
#include "edit/soft_edits.h"
#include "edit/tvanim.h"
#include "export/lod_simplify.h"
#include "imgui_ribbon.h"
#include "io/load_task.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "progress_dialog.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/animation_window.h"
#include "ui/effect_ribbon.h"
#include "ui/export_dialogs.h"
#include "ui/fracture_overlay.h"
#include "ui/hotkeys.h"
#include "ui/material_panel.h"
#include "ui/menu_bar.h"
#include "ui/mesh_panel.h"
#include "ui/open_dialog.h"
#include "ui/physics_ribbon.h"
#include "ui/portrait_overlay.h"
#include "ui/profile_panel.h"
#include "ui/scene_merge_editor.h"
#include "ui/select_glyphs.h"
#include "ui/services/animation_manager.h"
#include "ui/services/curve_editor.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/services/node_list_window.h"
#include "ui/services/node_overlay.h"
#include "ui/setting_rows.h"
#include "ui/settings_window.h"
#include "ui/skin_overlay.h"
#include "ui/tvanim_window.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/uv_ribbon.h"
#include "ui/widgets.h"
#include "ui/workshop_panel.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/normals/normals_ribbon.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <imgui.h>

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

constexpr std::array<const char*, 3> kLightingKeys = {"lighting.ingame", "lighting.glue", "lighting.dynamic"};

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

/// The preview's channel views (§9.4), each with the viewport menu's label for
/// it in the PBR and the legacy family. A family lists what DebugViewInFamily
/// lets it: Opacity is legacy only, the ORM channels and the team mask PBR only.
struct PreviewView {
    DebugView view;
    const char* pbrKey;
    const char* legacyKey;
};
constexpr std::array<PreviewView, 9> kPreviewViews = {{
    {DebugView::Off, "preview.view.shaded", "preview.view.shaded"},
    {DebugView::Albedo, "debugvis.albedo", "debugvis.diffuse"},
    {DebugView::Normal, "debugvis.world_normal", "debugvis.normal_mapped"},
    {DebugView::Opacity, "debugvis.opacity", "debugvis.opacity"},
    {DebugView::Emissive, "debugvis.emissive", "debugvis.emissive"},
    {DebugView::Roughness, "debugvis.roughness", "debugvis.roughness"},
    {DebugView::Metalness, "debugvis.metalness", "debugvis.metalness"},
    {DebugView::MaterialAo, "debugvis.material_ao", "debugvis.material_ao"},
    {DebugView::TeamMask, "debugvis.team_mask", "debugvis.team_mask"},
}};
constexpr std::array<u32, 3> kPreviewTilings = {1, 2, 4};


using hotkeys::Hotkey;

/// @p text with its `{command}` tokens spelled out, and the keys that run
/// @p hotkey on a line under it.
std::string TipText(const char* text, Hotkey hotkey = Hotkey::Count) {
    const std::string expanded = hotkeys::Expand(text);
    return hotkey == Hotkey::Count ? expanded : hotkeys::WithKeys(expanded.c_str(), hotkey);
}

/// A ribbon button says what it does in two words; the tooltip is where the
/// sentence goes, and the keys that run it.
void Tip(const char* key, Hotkey hotkey = Hotkey::Count) {
    if (ImGui::IsItemHovered())
        ui::Tooltip(TipText(i18n::tr(key), hotkey).c_str());
}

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

} // namespace

Ribbon::Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
               ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
               NodeOverlay& nodeOverlay, NodeListWindow& nodeList, MaterialPanel& materialPanel,
               AnimationManager& animationManager, CurveEditor& curveEditor, MeshPanel& meshPanel,
               MeshOverlay& meshOverlay, ElementOverlay& elementOverlay, SkinOverlay& skinOverlay,
               ProfilePanel& profilePanel, UvRibbon& uvRibbon, PhysicsRibbon& physicsRibbon,
               EffectRibbon& effectRibbon, NormalsRibbon& normalsRibbon)
    : ctx_(ctx), menus_(menus), animationWindow_(animationWindow), openDialog_(openDialog),
      exportDialogs_(exportDialogs), exportWindow_(exportWindow), settings_(settings),
      nodeOverlay_(nodeOverlay), nodeList_(nodeList), materialPanel_(materialPanel),
      animationManager_(animationManager), curveEditor_(curveEditor), meshPanel_(meshPanel),
      meshOverlay_(meshOverlay), elementOverlay_(elementOverlay), skinOverlay_(skinOverlay),
      profilePanel_(profilePanel), uvRibbon_(uvRibbon), physicsRibbon_(physicsRibbon), effectRibbon_(effectRibbon),
      normalsRibbon_(normalsRibbon), bonePicker_(skinOverlay) {}

bool Ribbon::ShotHolds(const char* popupId) const {
    return shotPopupId_ && std::strcmp(shotPopupId_, popupId) == 0;
}

f32 Ribbon::ColumnWidth(const char* const* keys, i32 count) const {
    std::vector<const char*> labels;
    labels.reserve(static_cast<usize>(count));
    for (i32 i = 0; i < count; ++i)
        labels.push_back(i18n::tr(keys[i]));
    return ui::RibbonSmallButtonWidth(labels.data(), count);
}

f32 Ribbon::RowLabelWidth(const char* const* keys, i32 count) const {
    f32 w = 0.0f;
    for (i32 i = 0; i < count; ++i)
        w = std::max(w, ImGui::CalcTextSize(i18n::tr(keys[i])).x);
    return w + ImGui::GetStyle().ItemSpacing.x;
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

void Ribbon::Build() {
    BuildRail();

    if (ui::BeginRibbon()) {
        if (ui::BeginRibbonMenus()) {
            menus_.BuildStrip();
            // Background work nobody asked for — the client-database prewarm —
            // reports here instead of taking the screen.
            tools::DrawProgressStatus(ctx_.app.Tasks());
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
            if (Mode() == ViewerMode::Edit && !editStatus.empty())
                ui::RibbonMenuStatus(editStatus.c_str());
            else if (!model.empty())
                ui::RibbonMenuStatus(io::PathToUtf8(model).c_str());
            ui::EndRibbonMenus();
        }
        BuildDocumentGroup();
        BuildEditGroup();
        const Workspace workspace = ActiveWorkspace();
        if (workspace == Workspace::Nodes) {
            BuildSelectionGroup(true);
            BuildHierarchyGroup();
            BuildTransformGroup();
        } else if (workspace == Workspace::Animations) {
            // Nodes' selection without Delete: here Del erases keys, and nodes
            // are deleted in Nodes. The transport is the timeline's, beside the
            // time it acts on (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
            BuildSelectionGroup(false);
            BuildTransformGroup();
        } else if (workspace == Workspace::Mesh) {
            // No Playback: the clock is stopped, as in Nodes
            // (EDIT_MODE_MESH_DESIGN.md §2.3). The Level group follows Edit, and
            // then the level's own groups (EDIT_MODE_MODELLING_DESIGN.md §5.1).
            BuildMeshLevelGroup();
            const edit::EditSession* levelSession = ctx_.app.Edit().Session();
            const edit::MeshLevel level = levelSession ? levelSession->Level() : edit::MeshLevel::Mesh;
            if (level == edit::MeshLevel::Mesh) {
                BuildMeshSelectionGroup();
                // Between Selection and Mesh, where the element levels put it:
                // the gizmo moves whole meshes up here (UX §7.5).
                BuildMeshTransformGroup();
                BuildMeshGroup();
                BuildMeshLevelExtras();
            } else {
                BuildElementLevelGroups(level);
            }
        } else if (workspace == Workspace::Uv) {
            // No Playback: the clock is stopped, as in Mesh.
            uvRibbon_.Build();
        } else if (workspace == Workspace::Normals) {
            normalsRibbon_.Build();
        } else if (workspace == Workspace::Skin) {
            // Tool, Selection, Weights, Generate: most used first, so what a
            // narrow window collapses is what is used least
            // (EDIT_MODE_SKIN_UX_DESIGN.md §3.1). No Transform: the Pose
            // tool's gizmo writes a preview, not the document.
            BuildSkinToolGroup();
            BuildSkinSelectionGroup();
            BuildSkinWeightsGroup();
            BuildSkinGenerateGroup();
        } else if (workspace == Workspace::Physics) {
            // Selection and Create, the gizmo, then Tune, Test and Cloth
            // (EDIT_MODE_PHYSICS_REDESIGN.md §10). No Playback: the model
            // rests, and the Test has its own.
            physicsRibbon_.BuildLeading();
            // The gizmo is Rig's and Cloth's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
            if (const edit::PhysicsMode mode = ctx_.app.Edit().PhysicsModeNow();
                mode == edit::PhysicsMode::Rig || mode == edit::PhysicsMode::Cloth)
                BuildCompactTransformGroup();
            physicsRibbon_.BuildTrailing();
        } else if (workspace == Workspace::Effects) {
            // The stage's own: the model is not on screen (EDIT_MODE_EFFECTS_DESIGN.md §2.4).
            effectRibbon_.Build();
        } else if (workspace == Workspace::Materials) {
            // The model keeps playing in this workspace (§2.2), so the
            // transport stays; the animation it plays is paired with Tools.
            BuildLibraryGroup();
            BuildPreviewGroup();
            BuildPlaybackGroup();
        } else if (workspace == Workspace::Profiles) {
            // A set is judged the way it draws, so the model plays here too.
            BuildProfilesGroup();
            BuildPlaybackGroup();
        } else if (workspace == Workspace::Workshop) {
            // The preview is a donor animation in motion.
            BuildWorkshopGroup();
            BuildPlaybackGroup();
        } else {
            BuildPlaybackGroup();
            BuildSceneGroup();
            BuildLookGroup();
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
            // And out of the family altogether, for Blender and everything else.
            if (ImGui::MenuItem(i18n::tr("menu.file.export_gltf"), nullptr, false, caps.exportGltf))
                exportDialogs_.ExportGltf();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_obj"), nullptr, false, caps.exportObj))
                exportDialogs_.ExportObj();
            if (ImGui::MenuItem(i18n::tr("menu.file.export_fbx"), nullptr, false, caps.exportFbx))
                exportDialogs_.ExportFbx();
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
void Ribbon::BuildEditGroup() {
    ViewerApp& app = ctx_.app;
    static constexpr std::array<const char*, 3> kEditKeys = {"ribbon.apply", "edit.undo",
                                                             "edit.redo"};
    ui::RibbonGroup(i18n::tr("ribbon.group.edit"), ui::Icon::Edit, [&] {
        if (Mode() != ViewerMode::Edit) {
            // Greyed out with no reason is the support question this avoids: the
            // tooltip says WHICH of §1.1's three conditions failed.
            const ModelCapabilities caps = app.Exports().Capabilities();
            const bool pressed = ui::RibbonButton("##editmodel", ui::Icon::Edit, i18n::tr("ribbon.edit"),
                                                  caps.editable);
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
                    app.Edit().Enter();
            }
            if (ShotHolds("##editmodel"))
                ImGui::OpenPopup("##editentry", ImGuiPopupFlags_NoReopen);
            Tip(caps.editable ? "ribbon.edit.tip" : caps.editRefusalKey);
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
                    app.Edit().Enter();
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
                                  session && session->CanUndo(), false, w)) {
            skinOverlay_.SettleLive();
            session->Undo();
        }
        StepTip("edit.undo.tip", "edit.undo.labelled", session ? session->UndoLabel() : std::string{}, Hotkey::Undo);
        if (ui::RibbonSmallButton("##redo", ui::Icon::Redo, i18n::tr("edit.redo"),
                                  session && session->CanRedo(), false, w)) {
            skinOverlay_.SettleLive();
            session->Redo();
        }
        StepTip("edit.redo.tip", "edit.redo.labelled", session ? session->RedoLabel() : std::string{}, Hotkey::Redo);

        ui::EndRibbonRows();
    });
}

// ---- The Profiles workspace -------------------------------------------------

// Add is a menu of what the model does not carry, derived from the panel's
// source; Make Active and Delete act on the panel's row. A refusal is the
// tooltip, as Merge's is.
void Ribbon::BuildWorkshopGroup() {
    ViewerApp& app = ctx_.app;
    const WorkshopState::Tool tool = app.Edit().Workshop().tool;
    const bool merging = tool == WorkshopState::Tool::SceneMerge;
    const bool portrait = tool == WorkshopState::Tool::Portrait;
    ui::RibbonGroup(i18n::tr("ribbon.group.workshop"), ui::Icon::Merge, [&] {
        // Which tool, by category, as the panel's picker lists them.
        const WorkshopToolInfo& current = WorkshopToolOf(tool);
        const bool openTools = ui::RibbonButton("##workshop.tool", current.icon, i18n::tr(current.key), true, false);
        const ui::PopupAnchor toolsAnchor = ui::ItemPopupAnchor();
        if (openTools)
            ImGui::OpenPopup("##workshoptools");
        if (ShotHolds("##workshoptools"))
            ImGui::OpenPopup("##workshoptools", ImGuiPopupFlags_NoReopen);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("workshop.tool.tip"));
        ui::SetNextPopupUnder(toolsAnchor);
        if (ImGui::BeginPopup("##workshoptools")) {
            WorkshopPanel::BuildToolList(app, true);
            ImGui::EndPopup();
        }
        // The Portrait Maker takes nothing in: its camera is the model's own.
        if (portrait) {
            if (ui::RibbonButton("##workshop.portrait.new", ui::Icon::Nodes, i18n::tr("portrait.camera.new"), true,
                                 false))
                PortraitOverlay::NewCamera(app);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("portrait.camera.new.tip"));
            if (ui::RibbonButton("##workshop.portrait.frame", ui::Icon::FrameKeys, i18n::tr("portrait.frame"), true,
                                 false))
                PortraitOverlay::FrameSubject(app);
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("portrait.frame.tip"), hotkeys::Hotkey::Frame).c_str());
            return;
        }
        // The Fracture's view picks meshes, or the draft's pieces.
        if (tool == WorkshopState::Tool::Fracture) {
            WorkshopState::Fracture& fracture = app.Edit().Workshop().fracture;
            if (ui::RibbonButton("##workshop.fracture.meshes", ui::Icon::MeshLevel, i18n::tr("fracture.pick.meshes"),
                                 true, fracture.picking))
                fracture.picking = true;
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("fracture.pick.meshes.tip"), hotkeys::Hotkey::FracturePickMeshes)
                                .c_str());
            if (ui::RibbonButton("##workshop.fracture.pieces", ui::Icon::Fracture, i18n::tr("fracture.pick.pieces"),
                                 true, !fracture.picking))
                fracture.picking = false;
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("fracture.pick.pieces.tip"), hotkeys::Hotkey::FracturePickPieces)
                                .c_str());
            if (ui::RibbonButton("##workshop.fracture.frame", ui::Icon::FrameKeys, i18n::tr("fracture.frame"),
                                 !fracture.settings.targets.empty(), false))
                FractureOverlay::FrameTargets(app);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("fracture.frame.tip"), hotkeys::Hotkey::Frame).c_str());
            const bool drafted = fracture.draft != nullptr;
            if (ui::RibbonButton("##workshop.fracture.simulate", ui::Icon::Play, i18n::tr("fracture.simulate"), drafted,
                                 fracture.simulate)) {
                fracture.simulate = !fracture.simulate;
                fracture.playing = fracture.simulate;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("fracture.simulate.tip"));
            return;
        }
        // Soft Body: its points chosen and its softness painted in the view.
        // Effects, playing and the bake come with their phases.
        if (tool == WorkshopState::Tool::SoftBody) {
            WorkshopState::Soft& soft = app.Edit().Workshop().soft;
            if (ui::RibbonButton("##workshop.soft.choose", ui::Icon::PickFace, i18n::tr("soft.choose"),
                                 soft.body == 0, soft.choosing))
                soft.choosing = !soft.choosing;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("soft.choose.tip"), hotkeys::Hotkey::SoftChoose).c_str());
            if (ui::RibbonButton("##workshop.soft.paint", ui::Icon::Paint, i18n::tr("soft.paint"), soft.body != 0,
                                 soft.painting))
                soft.TogglePaint();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("soft.paint.tip"), hotkeys::Hotkey::SoftPaint).c_str());
            // The panel's *Add*, from here: its menu opens there.
            if (ui::RibbonButton("##workshop.soft.effect", ui::Icon::Effects, i18n::tr("soft.effect.add"),
                                 soft.body != 0, false))
                soft.adding = true;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("soft.effect.add.tip"));
            const edit::EditSession* softSession = app.Edit().Session();
            const bool clipped = softSession != nullptr && soft.body != 0 &&
                                 edit::IsModelClip(softSession->Document(), softSession->ModelIndex(), soft.clip);
            if (ui::RibbonButton("##workshop.soft.play", soft.playing ? ui::Icon::Pause : ui::Icon::Play,
                                 i18n::tr(soft.playing ? "layers.pause" : "soft.play"), clipped, soft.playing))
                soft.TogglePlay(edit::ClipMs(softSession->Document().clips[soft.clip]));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr(clipped ? "soft.play.tip" : "soft.play.rest"),
                                              hotkeys::Hotkey::PlayPause)
                                .c_str());
            // The strip's animation, baked: the clip's one bake, on the worker.
            const bool bakes = clipped && !app.Edit().Baking() &&
                               edit::SoftActsIn(softSession->Document(), softSession->ModelIndex(), soft.clip);
            if (ui::RibbonButton("##workshop.soft.bake", ui::Icon::Animation, i18n::tr("soft.bake"), bakes, false))
                app.Edit().StartBake({soft.clip});
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("soft.bake.tip"));
            return;
        }
        // The Scene Merger takes a model in; every other tool, a donor.
        if (merging) {
            if (ui::RibbonButton("##workshop.merge", ui::Icon::Open, i18n::tr("merge.pick"), true, false))
                SceneMergeEditor::PickModel(app, ImGui::GetIO().KeyShift);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("merge.pick.tip"));
            if (ui::RibbonButton("##workshop.merge.storage", ui::Icon::Storage, i18n::tr("merge.storage"), true,
                                 app.Explorer().PickingModel()))
                SceneMergeEditor::PickModelFromStorage(app, ImGui::GetIO().KeyShift);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("merge.storage.tip"));
            return;
        }
        // The rest take nothing in but Anim Transfer, whose donor this is.
        if (tool != WorkshopState::Tool::AnimTransfer)
            return;
        if (ui::RibbonButton("##workshop.pick", ui::Icon::Open, i18n::tr("workshop.donor.pick"), true, false))
            WorkshopPanel::PickDonor(app);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("workshop.donor.pick.tip"));
        if (ui::RibbonButton("##workshop.storage", ui::Icon::Storage, i18n::tr("workshop.donor.storage"), true,
                             app.Explorer().PickingModel()))
            WorkshopPanel::PickDonorFromStorage(app);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("workshop.donor.storage.tip"));
        const bool ready = app.Edit().Workshop().donor != nullptr;
        if (ui::RibbonButton("##workshop.transfer", ui::Icon::Animation, i18n::tr("workshop.transfer"), ready,
                             false))
            app.Edit().RunWorkshopTransfer();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(ready ? "workshop.transfer.tip" : "workshop.refused.no_donor"));
    });
}

void Ribbon::BuildProfilesGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 2> kKeys = {"profiles.activate", "profiles.delete"};
    ui::RibbonGroup(i18n::tr("ribbon.group.profiles"), ui::Icon::Profiles, [&] {
        const auto why = [](edit::ProfileRefusal refusal, const char* tip) {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr(refusal == edit::ProfileRefusal::None
                                                     ? tip
                                                     : edit::ProfileRefusalKey(refusal)));
        };
        const wem::Document* document = session ? &session->Document() : nullptr;
        bool missing = false;
        for (const wem::ProfileId profile : edit::kWorkspaceProfiles)
            missing = missing || (document && !document->carries(profile));
        const bool openAdd = ui::RibbonButton("##profile.add", ui::Icon::Profiles,
                                              i18n::tr("profiles.add"), missing, false);
        const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
        if (openAdd)
            ImGui::OpenPopup("##profileaddmenu");
        if (ShotHolds("##profileadd"))
            ImGui::OpenPopup("##profileaddmenu", ImGuiPopupFlags_NoReopen);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(missing ? "profiles.add.tip" : "profiles.refused.all_carried"));
        ui::SetNextPopupUnder(anchor);
        if (ImGui::BeginPopup("##profileaddmenu")) {
            const wem::ProfileId from =
                session ? profilePanel_.DeriveSource(*session) : wem::ProfileId::Count;
            for (const wem::ProfileId profile : edit::kWorkspaceProfiles) {
                if (!document || document->carries(profile))
                    continue;
                const edit::ProfileRefusal refusal = edit::CanAddProfile(*document, profile, from);
                if (ImGui::MenuItem(i18n::tr(edit::ProfileNameKey(profile)), nullptr, false,
                                    refusal == edit::ProfileRefusal::None)) {
                    profilePanel_.Select(profile);
                    profilePanel_.RequestAdd(profile, from);
                }
                why(refusal, "profiles.add.tip");
            }
            ImGui::EndPopup();
        }

        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(2, 0.0f);
        const wem::ProfileId selected =
            session ? profilePanel_.Selected(*session) : wem::ProfileId::Count;
        const edit::ProfileRefusal activate =
            document ? edit::CanActivateProfile(*document, selected, session->Profile())
                     : edit::ProfileRefusal::NotCarried;
        if (ui::RibbonSmallButton("##profile.activate", ui::Icon::Edit, i18n::tr("profiles.activate"),
                                  activate == edit::ProfileRefusal::None, false, w))
            ctx_.app.Edit().ActivateProfile(selected);
        why(activate, "profiles.activate.tip");
        const edit::ProfileRefusal remove =
            document ? edit::CanRemoveProfile(*document, selected, session->Profile())
                     : edit::ProfileRefusal::NotCarried;
        if (ui::RibbonSmallButton("##profile.delete", ui::Icon::Delete, i18n::tr("profiles.delete"),
                                  remove == edit::ProfileRefusal::None, false, w))
            ctx_.app.Edit().RemoveProfile(selected);
        why(remove, "profiles.delete.tip");
        ui::EndRibbonRows();
    });
}

// ---- The Nodes workspace ----------------------------------------------------

// The rows every workspace's Selection group has (select_glyphs.h): All, None
// and Invert, then Subtree, then the drag's Box and Lasso. List and Delete are
// the large ones beside them.
void Ribbon::BuildSelectionGroup(bool withDelete) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        const bool live = tree != nullptr;
        using Press = ui::RibbonPress;
        using V = ui::SelectVerb;
        ui::BeginRibbonRows(3, 0.0f);
        // Through edit::node_commands, which the wheel, the keys and the
        // viewport menu also run: "All" has to mean the same selectable set in
        // all four once a node can be hidden or frozen
        // (EDIT_MODE_WHEEL_PLAN.md §5).
        if (ui::SelectGlyph(true, V::All, live) == Press::Main && tree)
            edit::SelectAll(*tree, session->View(), session->Selection());
        if (ui::SelectGlyph(false, V::None, live) == Press::Main && tree)
            edit::SelectNone(session->Selection());
        if (ui::SelectGlyph(false, V::Invert, live) == Press::Main && tree)
            edit::SelectInverse(*tree, session->View(), session->Selection());
        if (ui::SelectGlyph(true, V::Subtree, live) == Press::Main && tree)
            edit::SelectSubtree(*tree, session->View(), session->Selection());
        edit::ElementTools fallback;
        ui::DragGlyphs(true, session ? session->ElementToolState().lasso : fallback.lasso, nullptr, live);
        ui::EndRibbonRows();

        // Every node by name, for the ones a click cannot reach: inside the
        // mesh, behind another, or one of a dozen on the same joint.
        if (ui::RibbonButton("##selectlist", ui::Icon::List, i18n::tr("edit.select_list"),
                             tree != nullptr, nodeList_.IsOpen())) {
            if (nodeList_.IsOpen())
                nodeList_.Close();
            else
                nodeList_.Open();
        }
        Tip("edit.select_list.tip", Hotkey::SelectList);

        // Beside the commands that make a selection, because it acts on all of
        // it; the Del key does the same through ViewerUI::HandleShortcuts.
        if (withDelete) {
            if (ui::RibbonButton("##delete", ui::Icon::Delete, i18n::tr("edit.delete"),
                                 session && !session->Selection().Empty(), false))
                session->RemoveSelected();
            Tip("edit.delete.tip", Hotkey::Delete);
        }
    });
}

// The Mesh workspace's selection (EDIT_MODE_MESH_DESIGN.md §2.3): the Nodes
// group's rows over meshes, with By Material in place of Subtree and no List —
// the list is the panel's — and no Delete, which was not asked for (§13).
void Ribbon::BuildMeshSelectionGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        const wem::Model* model =
            session ? &session->Document().models[session->ModelIndex()] : nullptr;
        const u32 count = model ? static_cast<u32>(model->meshes.size()) : 0u;
        const bool live = model != nullptr;
        using Press = ui::RibbonPress;
        using V = ui::SelectVerb;
        ui::BeginRibbonRows(3, 0.0f);
        // Over what a click could pick, as the keys' are.
        if (ui::SelectGlyph(true, V::All, live) == Press::Main && live)
            meshOverlay_.SelectAll();
        if (ui::SelectGlyph(false, V::None, live) == Press::Main && live)
            meshOverlay_.SelectNone();
        if (ui::SelectGlyph(false, V::Invert, live) == Press::Main && live)
            meshOverlay_.SelectInvert();
        // 3ds Max's Select By Material: every mesh wearing the primary's.
        const u32 primary = session ? session->MeshPicks().Primary() : wem::kInvalidIndex;
        const bool byMaterial = model && primary < count && !model->meshes[primary].sections.empty();
        if (ui::SelectGlyph(true, V::ByMaterial, byMaterial) == Press::Main && byMaterial) {
            const u32 slot = model->meshes[primary].sections.front().materialSlot;
            std::vector<u32> wearing;
            for (u32 i = 0; i < count; ++i)
                if (!model->meshes[i].sections.empty() &&
                    model->meshes[i].sections.front().materialSlot == slot)
                    wearing.push_back(i);
            session->MeshPicks().SetAll(wearing);
            session->MeshPicks().Add(primary);
        }
        edit::ElementTools fallback;
        ui::DragGlyphs(true, session ? session->ElementToolState().lasso : fallback.lasso, nullptr, live);
        ui::EndRibbonRows();
    });
}

// Merge takes no key: it can open a question, and a key that opens a question
// is one pressed by accident (§2.4). Refused, it says why as its tooltip; the
// check runs once per selection change or commit, not per frame.
void Ribbon::BuildMeshGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.mesh"), ui::Icon::Merge, [&] {
        const edit::MergeCheck& check = meshPanel_.CheckMerge();
        const bool can = session && check.refusal == edit::MergeRefusal::None;
        if (ui::RibbonButton("##merge", ui::Icon::Merge, i18n::tr("edit.mesh.merge"), can, false))
            meshPanel_.RequestMerge();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (can) {
                ImGui::SetTooltip("%s", i18n::tr("edit.mesh.merge.tip"));
            } else {
                char why[256];
                std::snprintf(why, sizeof(why), i18n::tr(edit::MergeRefusalKey(check.refusal)),
                              check.count);
                ImGui::SetTooltip("%s", why);
            }
        }
        // Duplicate and Delete, on the selection (§7.5). Delete asks first,
        // which is why it takes Del and Duplicate takes no key: a question
        // opened by accident is worse than a button nobody found.
        const bool picked = session != nullptr && !session->MeshPicks().Empty();
        if (ui::RibbonButton("##meshduplicate", ui::Icon::Copy, i18n::tr("edit.mesh.duplicate"),
                             picked, false))
            elementOverlay_.Duplicate();
        Tip("edit.mesh.duplicate.tip", Hotkey::Duplicate);
        if (ui::RibbonButton("##meshdelete", ui::Icon::Delete, i18n::tr("edit.mesh.delete"), picked,
                             false))
            meshPanel_.RequestDelete();
        Tip("edit.mesh.delete.tip", Hotkey::Delete);
    });
}

// ---------------------------------------------------------------------------
// The Mesh workspace's levels (EDIT_MODE_MODELLING_DESIGN.md §4.1, §5.1)
//
// Every group of every level is built from the start and each command is
// disabled until the phase that builds it, Skin's rule: the tooltip names the
// command, says what it will do, and that it is not here yet.
// ---------------------------------------------------------------------------

namespace {

/// One command of a level, as its row lists it.
struct LevelCommand {
    const char* id;
    ui::Icon icon;
    const char* nameKey;
    const char* tipKey; ///< Null for a command whose name says it all.
    bool menu = false;  ///< It opens its variants (a ▾).
    Hotkey hotkey = Hotkey::Count; ///< The command whose keys the tooltip names.
};

/// A row of @p commands, each disabled until its phase, the first starting the
/// row.
void LevelRow(std::span<const LevelCommand> commands) {
    for (usize i = 0; i < commands.size(); ++i) {
        const LevelCommand& c = commands[i];
        if (i != 0)
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
        ui::RibbonIconButton(c.id, c.icon, nullptr, false, false, c.menu);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (c.tipKey)
                ImGui::SetTooltip("%s\n%s\n%s", i18n::tr(c.nameKey), i18n::tr(c.tipKey),
                                  i18n::tr("edit.mesh.refused.not_built_yet"));
            else
                ImGui::SetTooltip("%s\n%s", i18n::tr(c.nameKey), i18n::tr("edit.mesh.refused.not_built_yet"));
        }
    }
}

/// Whether @p tool's preview is the one open, which lights its button.
bool Previewing(const edit::EditSession* session, edit::LiveTool tool) {
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    return open != nullptr && open->tool == tool;
}

/// One command not built yet, continuing the row it is in instead of starting one.
void LevelNext(const LevelCommand& command) {
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    LevelRow({&command, 1});
}

/// One glyph of a level's row, beside the one before it unless it starts it.
ui::RibbonPress Pressed(bool first, const char* id, ui::Icon icon, bool enabled, bool active = false,
                        bool menu = false) {
    if (!first)
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
    return ui::RibbonIconButton(id, icon, nullptr, enabled, active, menu);
}

/// A built command of a level's row: live, lit while @p active, its tooltip
/// its name and tip (§5.6: a refusal's sentence is the panel's).
ui::RibbonPress Live(bool first, const LevelCommand& c, bool enabled, bool active = false) {
    const ui::RibbonPress press = Pressed(first, c.id, c.icon, enabled, active, c.menu);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        std::string text = i18n::tr(c.nameKey);
        if (c.tipKey)
            text = text + "\n" + i18n::tr(c.tipKey);
        ui::Tooltip(TipText(text.c_str(), c.hotkey).c_str());
    }
    return press;
}

/// Create's menu, which both the Mesh level's group and the Polygon level's
/// Parts group open (§3.16). @p first starts its row, as everything else in a
/// row does: asking for a `SameLine` first put the Create group's glyphs on the
/// row above, out of line with every other group.
void BuildPrimitiveMenu(bool first, const LevelCommand& command, bool live, ElementOverlay* overlay,
                        const char* id) {
    const ui::RibbonPress press = Live(first, command, live);
    const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
    // The glyph makes a box, the first of its shapes, as Detach's glyph takes
    // the first of its ways; the caret opens the rest.
    if (press == ui::RibbonPress::Main && overlay)
        overlay->Primitive(edit::PrimitiveKind::Box);
    if (press == ui::RibbonPress::Menu)
        ImGui::OpenPopup(id);
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup(id))
        return;
    struct Shape {
        const char* key;
        edit::PrimitiveKind kind;
    };
    static constexpr std::array<Shape, 5> kShapes = {{
        {"edit.mesh.tool.primitive.box", edit::PrimitiveKind::Box},
        {"edit.mesh.tool.primitive.plane", edit::PrimitiveKind::Plane},
        {"edit.mesh.tool.primitive.cylinder", edit::PrimitiveKind::Cylinder},
        {"edit.mesh.tool.primitive.cone", edit::PrimitiveKind::Cone},
        {"edit.mesh.tool.primitive.sphere", edit::PrimitiveKind::Sphere},
    }};
    for (const Shape& shape : kShapes)
        if (ImGui::MenuItem(i18n::tr(shape.key)) && overlay)
            overlay->Primitive(shape.kind);
    ImGui::EndPopup();
}

/// A group of rows.
void LevelGroup(const char* titleKey, ui::Icon icon,
                std::initializer_list<std::span<const LevelCommand>> rows) {
    ui::RibbonGroup(i18n::tr(titleKey), icon, [&] {
        ui::BeginRibbonRows(static_cast<i32>(rows.size()), 0.0f);
        for (const std::span<const LevelCommand> row : rows)
            LevelRow(row);
        ui::EndRibbonRows();
    });
}

} // namespace

void Ribbon::BuildMeshLevelGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.level"), ui::Icon::MeshLevel, [&] {
        struct Level {
            edit::MeshLevel level;
            const char* id;
            ui::Icon icon;
            const char* nameKey;
            const char* tipKey;
            Hotkey hotkey;
        };
        static constexpr std::array<Level, 5> kLevels = {{
            {edit::MeshLevel::Mesh, "##level.mesh", ui::Icon::MeshLevel, "edit.mesh.level.mesh", "edit.mesh.level.mesh.tip",
             Hotkey::LevelNone},
            {edit::MeshLevel::Vertex, "##level.vertex", ui::Icon::Vertex, "edit.mesh.level.vertex",
             "edit.mesh.level.vertex.tip", Hotkey::Level1},
            {edit::MeshLevel::Edge, "##level.edge", ui::Icon::Edge, "edit.mesh.level.edge", "edit.mesh.level.edge.tip",
             Hotkey::Level2},
            {edit::MeshLevel::Border, "##level.border", ui::Icon::Border, "edit.mesh.level.border",
             "edit.mesh.level.border.tip", Hotkey::Level3},
            {edit::MeshLevel::Polygon, "##level.polygon", ui::Icon::Polygon, "edit.mesh.level.polygon",
             "edit.mesh.level.polygon.tip", Hotkey::Level4},
        }};
        ui::BeginRibbonRows(1, 0.0f);
        for (usize i = 0; i < kLevels.size(); ++i) {
            const Level& l = kLevels[i];
            if (i != 0)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const bool active = session && session->Level() == l.level;
            // Preview level draws meshes that are not the document's (§8.3).
            const bool enabled =
                session != nullptr && (l.level == edit::MeshLevel::Mesh || !ctx_.app.Edit().LodPreviewing());
            if (ui::RibbonIconButton(l.id, l.icon, nullptr, enabled, active) == ui::RibbonPress::Main && enabled)
                session->SetLevel(session->Level() == l.level && l.level != edit::MeshLevel::Mesh
                                      ? edit::MeshLevel::Mesh
                                      : l.level);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(TipText((std::string(i18n::tr(l.nameKey)) + "\n" + i18n::tr(l.tipKey)).c_str(),
                                                l.hotkey).c_str());
        }
        ui::EndRibbonRows();
    });
}

void Ribbon::BuildMeshLevelExtras() {
    static constexpr LevelCommand kCreate[] = {
        {"##mesh.primitive", ui::Icon::Primitive, "edit.mesh.tool.primitive", nullptr, true, Hotkey::Primitive},
        {"##mesh.symmetrize", ui::Icon::Symmetrize, "edit.mesh.tool.symmetrize", "edit.mesh.tool.symmetrize.tip", false,
         Hotkey::Symmetrize},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.create"), ui::Icon::Primitive, [&] {
        ui::BeginRibbonRows(1, 0.0f);
        const bool live = ctx_.app.Edit().Session() != nullptr;
        BuildPrimitiveMenu(true, kCreate[0], live, &elementOverlay_, "##mesh.primitivemenu");
        // Over every offered mesh, as the panel's Mesh level offers it.
        if (Live(false, kCreate[1], live) == ui::RibbonPress::Main)
            elementOverlay_.Symmetrize();
        ui::EndRibbonRows();
    });
    // Boolean (EDIT_MODE_BOOLEAN_DESIGN.md §5.1): one tool, its operation set
    // by the button; the lit one is up, and pressing it again applies.
    static constexpr LevelCommand kBoolean[] = {
        {"##mesh.boolean.union", ui::Icon::BooleanUnion, "edit.mesh.tool.boolean.union",
         "edit.mesh.tool.boolean.union.tip"},
        {"##mesh.boolean.intersect", ui::Icon::BooleanIntersect, "edit.mesh.tool.boolean.intersect",
         "edit.mesh.tool.boolean.intersect.tip"},
        {"##mesh.boolean.subtract", ui::Icon::BooleanSubtract, "edit.mesh.tool.boolean.subtract",
         "edit.mesh.tool.boolean.subtract.tip"},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.boolean"), ui::Icon::BooleanSubtract, [&] {
        const edit::EditSession* current = ctx_.app.Edit().Session();
        const bool live = current != nullptr && !ctx_.app.Edit().LodPreviewing();
        const bool open = elementOverlay_.BooleanOpen();
        const u32 op = current ? current->ElementToolState().booleanOp : 2;
        ui::BeginRibbonRows(1, 0.0f);
        for (u32 i = 0; i < 3; ++i)
            if (Live(i == 0, kBoolean[i], live, open && op == i) == ui::RibbonPress::Main)
                elementOverlay_.Boolean(i);
        ui::EndRibbonRows();
    });
    // The Topology group (§5.5, MV3): over the selected meshes, or every
    // offered one when none is; its parameters are the panel's Topology
    // section.
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr LevelCommand kTopology[] = {
        {"##mesh.to_quads", ui::Icon::ToQuads, "edit.mesh.tool.to_quads", "edit.mesh.tool.to_quads.tip", false,
         Hotkey::ToQuads},
        {"##mesh.to_polygons", ui::Icon::ToPolygons, "edit.mesh.tool.to_polygons", "edit.mesh.tool.to_polygons.tip",
         false, Hotkey::ToPolygons},
        {"##mesh.retriangulate", ui::Icon::Triangulate, "edit.mesh.tool.retriangulate",
         "edit.mesh.tool.retriangulate.tip", false, Hotkey::Retriangulate},
        {"##mesh.retopologize", ui::Icon::Retopology, "edit.mesh.tool.retopologize",
         "edit.mesh.tool.retopologize.tip", false, Hotkey::Retopologize},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.topology"), ui::Icon::ToQuads, [&] {
        const bool live = session != nullptr && !ctx_.app.Edit().LodPreviewing();
        const edit::LiveGesture* open = session ? session->Live() : nullptr;
        ui::BeginRibbonRows(1, 0.0f);
        if (Live(true, kTopology[0], live, open && open->tool == edit::LiveTool::ToQuads) == ui::RibbonPress::Main)
            elementOverlay_.ToQuads();
        if (Live(false, kTopology[1], live) == ui::RibbonPress::Main)
            elementOverlay_.ToPolygons();
        if (Live(false, kTopology[2], live) == ui::RibbonPress::Main)
            elementOverlay_.Retriangulate();
        // A run on a task: its target and toggles are the panel's.
        if (Live(false, kTopology[3], live && !elementOverlay_.Retopologizing(),
                 elementOverlay_.Retopologizing()) == ui::RibbonPress::Main)
            elementOverlay_.Retopologize();
        ui::EndRibbonRows();
    });

    // The export setting (§8.2): built in MX2, so it is live. An `.m3` export
    // writes no ladder, so the group is not there (EDIT_MODE_SC2_PROFILE_PLAN.md
    // S3.5).
    if (session && !edit::WritesLevelLadder(session->DrawnProfile()))
        return;
    ui::RibbonGroup(i18n::tr("ribbon.group.lods"), ui::Icon::Lods, [&] {
        const wem::Model* model = session ? &session->Document().models[session->ModelIndex()] : nullptr;
        const bool classic =
            !session || io::MdxVersionForWemProfile(session->DrawnProfile()) <= 800;
        const bool live = model && !classic && LodSimplifierAvailable();
        const bool on = model && model->lodExport.generate;
        ui::BeginRibbonRows(1, 0.0f);
        if (ui::RibbonIconButton("##mesh.lods", ui::Icon::Lods, nullptr, live, on) == ui::RibbonPress::Main && live) {
            wem::LodExport next = model->lodExport;
            next.generate = !next.generate;
            session->Commit(edit::SetLodExport(session->Document(), session->ModelIndex(), next));
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s\n%s", i18n::tr("edit.mesh.lods.generate"),
                              i18n::tr(!LodSimplifierAvailable() ? "edit.mesh.lods.nomeshopt"
                                       : classic                  ? "edit.mesh.lods.classic"
                                                                  : "edit.mesh.lods.generate.tip"));
        ui::EndRibbonRows();
    });
}

// The Space and Snap rows of the Nodes workspace's Transform group, for the
// Mesh workspace's gizmos: the same four spaces and one snap whose step follows
// the tool. Local is the selection's own frame (§5.3), Parent the bind frame of
// the bone the selection is bound to (`AlignToBone`).
void Ribbon::BuildMeshSpaceRows(edit::TransformOptions& gizmo, bool live, const char* spaceTip) {
    static constexpr std::array<const char*, 2> kRowKeys = {"edit.space", "edit.snap"};
    static constexpr std::array<const char*, 4> kSpaceKeys = {"edit.space.local", "edit.space.parent",
                                                              "edit.space.world", "edit.space.view"};
    ImGui::BeginDisabled(!live);
    ui::BeginRibbonRows(2, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));
    ui::RibbonRow(i18n::tr("edit.space"));
    i32 space = static_cast<i32>(gizmo.space);
    ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
    if (ui::KeyCombo("##meshspace", space, kSpaceKeys))
        gizmo.space = static_cast<edit::TransformSpace>(space);
    if (spaceTip)
        Tip(spaceTip);
    const bool scaling = gizmo.tool == edit::TransformTool::Scale;
    const bool rotating = gizmo.tool == edit::TransformTool::Rotate;
    bool& snapOn = scaling ? gizmo.snapScale : rotating ? gizmo.snapRotate : gizmo.snapTranslate;
    f32& stepValue = scaling ? gizmo.scaleStepPct : rotating ? gizmo.rotateStepDeg : gizmo.translateStep;
    ui::RibbonRow(i18n::tr("edit.snap"));
    ImGui::Checkbox("##meshsnap", &snapOn);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
    f32 step = stepValue;
    if (ImGui::DragFloat("##meshsnapstep", &step, rotating || scaling ? 1.0f : 0.25f, 0.0f, 0.0f,
                         scaling ? "%.0f %%" : rotating ? "%.0f deg" : "%.2f"))
        stepValue = std::max(step, rotating || scaling ? 1.0f : 0.01f);
    ui::EndRibbonRows();
    ImGui::EndDisabled();
}

// The gizmo at the Mesh level (UX §7.5): the same three tools, the same Space
// and the same grid snap as a level's, over whole meshes. What a level's group
// has and this one does not is everything that names an ELEMENT -- Snap to
// vertex, Weld on snap, Edge slide, Make Planar -- because there is no element
// here to snap to or slide along. The Control Gizmo and Mirror sit here: both
// move whole meshes, as the gizmo does.
void Ribbon::BuildMeshTransformGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr LevelCommand kMove[] = {
        {"##mxf.move", ui::Icon::Move, "edit.move", nullptr, false, Hotkey::Move},
        {"##mxf.rotate", ui::Icon::Rotate, "edit.rotate", nullptr, false, Hotkey::Rotate},
        {"##mxf.scale", ui::Icon::Scale, "edit.scale", nullptr, false, Hotkey::Scale},
    };
    static constexpr LevelCommand kNormals = {"##mxf.normals", ui::Icon::Soft,
                                              "edit.mesh.transform.recompute_normals",
                                              "edit.mesh.transform.recompute_normals.tip"};
    static constexpr LevelCommand kShape[] = {
        {"##mxf.lattice", ui::Icon::Lattice, "edit.mesh.tool.lattice", "edit.mesh.tool.lattice.tip", false,
         Hotkey::ControlGizmo},
        {"##mxf.mirror", ui::Icon::Mirror, "edit.mesh.tool.mirror", "edit.mesh.tool.mirror.tip", false,
         Hotkey::Mirror},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        const bool live = session != nullptr;
        edit::TransformOptions fallbackGizmo;
        edit::TransformOptions& gizmo = session ? session->Gizmo() : fallbackGizmo;
        edit::ElementTools fallbackTools;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallbackTools;
        using Press = ui::RibbonPress;
        ui::BeginRibbonRows(2, 0.0f);
        constexpr edit::TransformTool kTools[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                                  edit::TransformTool::Scale};
        for (usize i = 0; i < 3; ++i)
            if (Live(i == 0, kMove[i], live, gizmo.tool == kTools[i]) == Press::Main)
                gizmo.tool = kTools[i];
        if (Live(true, kNormals, live, tools.recomputeNormals) == Press::Main)
            tools.recomputeNormals = !tools.recomputeNormals;
        if (Live(false, kShape[0], live, Previewing(session, edit::LiveTool::Lattice)) == Press::Main)
            elementOverlay_.ControlGizmo();
        if (Live(false, kShape[1], live, elementOverlay_.MirrorArmed()) == Press::Main)
            elementOverlay_.Mirror();
        ui::EndRibbonRows();
        BuildMeshSpaceRows(gizmo, live);
    });
}

void Ribbon::BuildCompactTransformGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr LevelCommand kTools[] = {
        {"##pxf.move", ui::Icon::Move, "edit.move", nullptr, false, Hotkey::Move},
        {"##pxf.rotate", ui::Icon::Rotate, "edit.rotate", nullptr, false, Hotkey::Rotate},
        {"##pxf.scale", ui::Icon::Scale, "edit.scale", nullptr, false, Hotkey::Scale},
    };
    constexpr edit::TransformTool kTool[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                             edit::TransformTool::Scale};
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        const bool live = session != nullptr;
        edit::TransformOptions fallback;
        edit::TransformOptions& gizmo = session ? session->Gizmo() : fallback;
        ui::BeginRibbonRows(3, 0.0f);
        for (usize i = 0; i < 3; ++i)
            if (Live(true, kTools[i], live, gizmo.tool == kTool[i]) == ui::RibbonPress::Main)
                gizmo.tool = kTool[i];
        ui::EndRibbonRows();
        ImGui::SameLine();
        BuildMeshSpaceRows(gizmo, live, nullptr);
    });
}

void Ribbon::BuildElementLevelGroups(edit::MeshLevel level) {
    using L = edit::MeshLevel;
    // ---- Selection (§4.3): live from MV1 ----
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        edit::ElementTools fallback;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallback;
        const bool live = session != nullptr;
        using Press = ui::RibbonPress;
        const auto named = [](const char* nameKey, const char* tipKey, Hotkey hotkey = Hotkey::Count) {
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                return;
            std::string text = i18n::tr(nameKey);
            if (tipKey)
                text = text + "\n" + i18n::tr(tipKey);
            ui::Tooltip(TipText(text.c_str(), hotkey).c_str());
        };
        // The rows every Selection group has (select_glyphs.h): the set
        // commands, then what connects, then how a drag picks.
        ui::BeginRibbonRows(3, 0.0f);
        using V = ui::SelectVerb;
        struct Command {
            V verb;
            edit::ElementCommand command;
        };
        static constexpr std::array<Command, 5> kCommon = {{
            {V::All, edit::ElementCommand::All},
            {V::None, edit::ElementCommand::None},
            {V::Invert, edit::ElementCommand::Invert},
            {V::Grow, edit::ElementCommand::Grow},
            {V::Shrink, edit::ElementCommand::Shrink},
        }};
        for (usize i = 0; i < kCommon.size(); ++i)
            if (ui::SelectGlyph(i == 0, kCommon[i].verb, live) == Press::Main)
                elementOverlay_.Run(kCommon[i].command);
        // Linked ▾: the glyph runs it, the arrow says where it stops.
        const Press linked = ui::SelectGlyph(true, V::Linked, live, false, true);
        const ui::PopupAnchor linkedAnchor = ui::RibbonIconAnchor();
        if (linked == Press::Main)
            elementOverlay_.Run(edit::ElementCommand::Linked);
        if (linked == Press::Menu)
            ImGui::OpenPopup("##sel.linkedmenu");
        ui::SetNextPopupUnder(linkedAnchor);
        if (ImGui::BeginPopup("##sel.linkedmenu")) {
            struct Stop {
                const char* key;
                u8 bit;
            };
            static constexpr std::array<Stop, 4> kStops = {{{"edit.mesh.select.linked.seams", 1},
                                                            {"edit.mesh.select.linked.hard", 2},
                                                            {"edit.mesh.select.linked.sections", 4},
                                                            {"edit.mesh.select.linked.angle", 8}}};
            for (const Stop& stop : kStops) {
                bool on = (tools.linkStops & stop.bit) != 0;
                if (ImGui::MenuItem(i18n::tr(stop.key), nullptr, &on))
                    tools.linkStops = static_cast<u8>(on ? tools.linkStops | stop.bit : tools.linkStops & ~stop.bit);
            }
            ImGui::EndPopup();
        }
        if (level == L::Edge || level == L::Polygon)
            if (ui::SelectGlyph(false, V::Loop, live) == Press::Main)
                elementOverlay_.Run(edit::ElementCommand::Loop);
        if (level == L::Edge) {
            if (ui::SelectGlyph(false, V::Ring, live) == Press::Main)
                elementOverlay_.Run(edit::ElementCommand::Ring);
            static constexpr LevelCommand kSharp[] = {
                {"##sel.sharp", ui::Icon::Hard, "edit.mesh.select.sharp", "edit.mesh.select.sharp.tip"}};
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(true, kSharp[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Run(edit::ElementCommand::Sharp);
        }
        // Convert ▾: to another level's elements, touching, or with Ctrl+Shift
        // enclosed (3ds Max's rule).
        const Press convert = Pressed(false, "##sel.convert", ui::Icon::Transfer, live, false, true);
        const ui::PopupAnchor convertAnchor = ui::RibbonIconAnchor();
        named("edit.mesh.select.convert", "edit.mesh.select.convert.tip");
        if (convert != Press::None)
            ImGui::OpenPopup("##sel.convertmenu");
        ui::SetNextPopupUnder(convertAnchor);
        if (ImGui::BeginPopup("##sel.convertmenu")) {
            struct To {
                const char* key;
                edit::MeshLevel level;
            };
            static constexpr std::array<To, 4> kTo = {{{"edit.mesh.select.convert.vertex", L::Vertex},
                                                       {"edit.mesh.select.convert.edge", L::Edge},
                                                       {"edit.mesh.select.convert.border", L::Border},
                                                       {"edit.mesh.select.convert.polygon", L::Polygon}}};
            const ImGuiIO& io = ImGui::GetIO();
            for (const To& to : kTo)
                if (to.level != level && ImGui::MenuItem(i18n::tr(to.key)))
                    elementOverlay_.Convert(to.level, io.KeyCtrl && io.KeyShift);
            ImGui::EndPopup();
        }
        ui::DragGlyphs(true, tools.lasso, &tools.through, live);
        ui::EndRibbonRows();
    });

    // ---- Transform (§5.3): the gizmo's tools, space and snaps, live from MV2 ----
    static constexpr LevelCommand kMove[] = {
        {"##xf.move", ui::Icon::Move, "edit.move", nullptr, false, Hotkey::Move},
        {"##xf.rotate", ui::Icon::Rotate, "edit.rotate", nullptr, false, Hotkey::Rotate},
        {"##xf.scale", ui::Icon::Scale, "edit.scale", nullptr, false, Hotkey::Scale},
        {"##xf.snap_vertex", ui::Icon::SnapVertex, "edit.mesh.transform.snap_vertex",
         "edit.mesh.transform.snap_vertex.tip"},
    };
    static constexpr LevelCommand kLattice = {"##xf.lattice", ui::Icon::Lattice, "edit.mesh.tool.lattice",
                                              "edit.mesh.tool.lattice.polygon.tip", false, Hotkey::ControlGizmo};
    static constexpr LevelCommand kWeldOnSnap = {"##xf.weld_on_snap", ui::Icon::Weld,
                                                 "edit.mesh.transform.weld_on_snap",
                                                 "edit.mesh.transform.weld_on_snap.tip"};
    static constexpr LevelCommand kShape[] = {
        // No caret: it declared one that was never read, and the tool behind it
        // is not built either (§3.17).
        {"##xf.symmetry", ui::Icon::Symmetry, "edit.mesh.tool.symmetry", "edit.mesh.tool.symmetry.tip"},
        {"##xf.preserve_uvs", ui::Icon::PreserveUvs, "edit.mesh.tool.preserve_uvs", "edit.mesh.tool.preserve_uvs.tip"},
        {"##xf.edge_slide", ui::Icon::EdgeSlide, "edit.mesh.tool.edge_slide", "edit.mesh.tool.edge_slide.tip"},
        {"##xf.make_planar", ui::Icon::MakePlanar, "edit.mesh.tool.make_planar", "edit.mesh.tool.make_planar.tip", true},
    };
    static constexpr LevelCommand kNormals = {"##xf.normals", ui::Icon::Soft, "edit.mesh.transform.recompute_normals",
                                              "edit.mesh.transform.recompute_normals.tip"};
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        const bool live = session != nullptr;
        edit::TransformOptions fallbackGizmo;
        edit::TransformOptions& gizmo = session ? session->Gizmo() : fallbackGizmo;
        edit::ElementTools fallbackTools;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallbackTools;
        using Press = ui::RibbonPress;
        ui::BeginRibbonRows(2, 0.0f);
        constexpr edit::TransformTool kTools[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                                  edit::TransformTool::Scale};
        for (usize i = 0; i < 3; ++i)
            if (Live(i == 0, kMove[i], live, gizmo.tool == kTools[i]) == Press::Main)
                gizmo.tool = kTools[i];
        if (Live(false, kMove[3], live, tools.snapVertex) == Press::Main)
            tools.snapVertex = !tools.snapVertex;
        if (Live(false, kWeldOnSnap, live && tools.snapVertex, tools.weldOnSnap) == Press::Main)
            tools.weldOnSnap = !tools.weldOnSnap;
        LevelRow({&kShape[1], 2});
        if (Live(false, kNormals, live, tools.recomputeNormals) == Press::Main)
            tools.recomputeNormals = !tools.recomputeNormals;
        // Symmetry (§3.17) is not built: nothing reads `tools.symmetry`, so the
        // button is drawn disabled with the others that wait, rather than
        // lighting up over a flag with no reader.
        LevelNext(kShape[0]);
        // Make Planar puts its plane up, and its caret picks which way the plane
        // faces (`ElementTools::planarAxis`); the caddy holds the rest.
        LevelCommand planarCommand = kShape[3];
        if (level != L::Border)
            planarCommand.hotkey = Hotkey::MakePlanar;
        // A border is no surface to flatten: the one level it is greyed at.
        const Press planar = Live(false, planarCommand, live && level != L::Border);
        const ui::PopupAnchor planarAnchor = ui::RibbonIconAnchor();
        if (planar == Press::Main)
            elementOverlay_.MakePlanar();
        if (planar == Press::Menu)
            ImGui::OpenPopup("##xf.planarmenu");
        ui::SetNextPopupUnder(planarAnchor);
        if (ImGui::BeginPopup("##xf.planarmenu")) {
            static constexpr std::array<const char*, 6> kPlanes = {
                "edit.mesh.wheel.plane_x",   "edit.mesh.wheel.plane_y",      "edit.mesh.wheel.plane_z",
                "edit.mesh.wheel.plane_fit", "edit.mesh.wheel.plane_normal", "edit.mesh.wheel.plane_view"};
            for (u32 plane = 0; plane < kPlanes.size(); ++plane)
                if (ImGui::MenuItem(i18n::tr(kPlanes[plane]), nullptr, tools.planarAxis == plane)) {
                    tools.planarAxis = plane;
                    elementOverlay_.MakePlanar();
                }
            ImGui::EndPopup();
        }
        // The Control Gizmo bends the selected polygons, so it is the Polygon
        // level's alone; after the popup, so its anchor is Make Planar's.
        if (level == L::Polygon &&
            Live(false, kLattice, live, Previewing(session, edit::LiveTool::Lattice)) == Press::Main)
            elementOverlay_.ControlGizmo();
        ui::EndRibbonRows();
        BuildMeshSpaceRows(gizmo, live);
    });

    // ---- The level's own group ----
    const bool live = session != nullptr;
    if (level == L::Vertex) {
        static constexpr LevelCommand kWelds[] = {
            {"##v.target_weld", ui::Icon::TargetWeld, "edit.mesh.tool.target_weld", "edit.mesh.tool.target_weld.tip",
             false, Hotkey::TargetWeld},
            {"##v.weld", ui::Icon::Weld, "edit.mesh.tool.weld", "edit.mesh.tool.weld.tip", false, Hotkey::Weld},
        };
        static constexpr LevelCommand kA[] = {
            {"##v.collapse", ui::Icon::Collapse, "edit.mesh.tool.collapse", "edit.mesh.tool.collapse.tip", false,
             Hotkey::Collapse},
            {"##v.remove", ui::Icon::Remove, "edit.mesh.tool.remove", "edit.mesh.tool.remove.tip", false,
             Hotkey::Remove},
            {"##v.delete", ui::Icon::Delete, "edit.mesh.tool.delete", "edit.mesh.tool.delete_vertex.tip", false,
             Hotkey::Delete},
        };
        static constexpr LevelCommand kB[] = {
            {"##v.chamfer", ui::Icon::Chamfer, "edit.mesh.tool.chamfer", "edit.mesh.tool.chamfer_vertex.tip", false,
             Hotkey::Chamfer},
            {"##v.connect", ui::Icon::Connect, "edit.mesh.tool.connect", "edit.mesh.tool.connect.tip", false,
             Hotkey::Connect},
            {"##v.create_polygon", ui::Icon::CreatePolygon, "edit.mesh.tool.create_polygon",
             "edit.mesh.tool.create_polygon.tip", false, Hotkey::MakeFace},
            {"##v.cut", ui::Icon::Cut, "edit.mesh.tool.cut", "edit.mesh.tool.cut.tip", false, Hotkey::Cut},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.vertex"), ui::Icon::Vertex, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            // Target Weld is a click mode, lit while armed; Weld is a press.
            if (Live(true, kWelds[0], live, elementOverlay_.TargetWeldArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmTargetWeld();
            if (Live(false, kWelds[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Weld();
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(true, kA[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Collapse();
            if (Live(false, kA[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Remove();
            if (Live(false, kA[2], live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            // Chamfer first, as the Edge group has it: one verb at both levels.
            if (Live(true, kB[0], live, Previewing(session, edit::LiveTool::Chamfer)) == ui::RibbonPress::Main)
                elementOverlay_.Chamfer();
            if (Live(false, kB[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Connect();
            if (Live(false, kB[2], live) == ui::RibbonPress::Main)
                elementOverlay_.CreatePolygon();
            if (Live(false, kB[3], live, elementOverlay_.CutArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmCut();
            ui::EndRibbonRows();
        });
    } else if (level == L::Edge) {
        static constexpr LevelCommand kA[] = {
            {"##e.chamfer", ui::Icon::Chamfer, "edit.mesh.tool.chamfer", "edit.mesh.tool.chamfer.tip", false,
             Hotkey::Chamfer},
            {"##e.connect", ui::Icon::Connect, "edit.mesh.tool.connect", "edit.mesh.tool.connect.tip", false,
             Hotkey::Connect},
            {"##e.loop_cut", ui::Icon::LoopCut, "edit.mesh.tool.loop_cut", "edit.mesh.tool.loop_cut.tip", false,
             Hotkey::LoopCut},
            {"##e.insert_vertex", ui::Icon::InsertVertex, "edit.mesh.tool.insert_vertex",
             "edit.mesh.tool.insert_vertex.tip", false, Hotkey::InsertVertex},
            {"##e.divide", ui::Icon::InsertVertex, "edit.mesh.tool.divide", "edit.mesh.tool.divide.tip", false,
             Hotkey::Divide},
            {"##e.cut", ui::Icon::Cut, "edit.mesh.tool.cut", "edit.mesh.tool.cut.tip", false, Hotkey::Cut},
        };
        static constexpr LevelCommand kB[] = {
            {"##e.collapse", ui::Icon::Collapse, "edit.mesh.tool.collapse", "edit.mesh.tool.collapse.tip", false,
             Hotkey::Collapse},
            {"##e.remove", ui::Icon::Remove, "edit.mesh.tool.remove", "edit.mesh.tool.remove.tip", false,
             Hotkey::Remove},
            {"##e.delete", ui::Icon::Delete, "edit.mesh.tool.delete", "edit.mesh.tool.delete_edge.tip", false,
             Hotkey::Delete},
        };
        static constexpr LevelCommand kTurn = {"##e.turn", ui::Icon::Turn, "edit.mesh.tool.turn", "edit.mesh.tool.turn.tip",
                                               false, Hotkey::Turn};
        static constexpr LevelCommand kC[] = {
            {"##e.hard", ui::Icon::Hard, "edit.mesh.tool.hard", nullptr, false, Hotkey::Hard},
            {"##e.soft", ui::Icon::Soft, "edit.mesh.tool.soft", nullptr, false, Hotkey::Soft},
            {"##e.extrude", ui::Icon::Extrude, "edit.mesh.tool.extrude", "edit.mesh.tool.extrude_edge.tip", false,
             Hotkey::Extrude},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.edge"), ui::Icon::Edge, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            if (Live(true, kA[0], live, Previewing(session, edit::LiveTool::Chamfer)) ==
                ui::RibbonPress::Main)
                elementOverlay_.Chamfer();
            if (Live(false, kA[1], live, Previewing(session, edit::LiveTool::Connect)) ==
                ui::RibbonPress::Main)
                elementOverlay_.Connect();
            if (Live(false, kA[2], live,
                     elementOverlay_.LoopCutArmed() || Previewing(session, edit::LiveTool::LoopCut)) ==
                ui::RibbonPress::Main)
                elementOverlay_.ArmLoopCut();
            if (Live(false, kA[3], live, elementOverlay_.InsertVertexArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmInsertVertex();
            if (Live(false, kA[4], live) == ui::RibbonPress::Main)
                elementOverlay_.Divide();
            if (Live(false, kA[5], live, elementOverlay_.CutArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmCut();
            if (Live(true, kB[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Collapse();
            if (Live(false, kB[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Remove();
            if (Live(false, kB[2], live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            // Turn is a click mode on the drawn diagonals (§3.4), lit while armed.
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(false, kTurn, live, elementOverlay_.TurnArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmTurn();
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(true, kC[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Sharpen(true);
            if (Live(false, kC[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Sharpen(false);
            if (Live(false, kC[2], live, Previewing(session, edit::LiveTool::ExtrudeBorder)) ==
                ui::RibbonPress::Main)
                elementOverlay_.Extrude();
            ui::EndRibbonRows();
        });
    } else if (level == L::Border) {
        static constexpr LevelCommand kA[] = {
            {"##b.extrude", ui::Icon::Extrude, "edit.mesh.tool.extrude", "edit.mesh.tool.extrude_border.tip", false,
             Hotkey::Extrude},
            {"##b.cap", ui::Icon::Cap, "edit.mesh.tool.cap", "edit.mesh.tool.cap.tip", false, Hotkey::MakeFace},
            {"##b.bridge", ui::Icon::Bridge, "edit.mesh.tool.bridge", "edit.mesh.tool.bridge.tip", false,
             Hotkey::Bridge},
        };
        static constexpr LevelCommand kB[] = {
            {"##b.create_polygon", ui::Icon::CreatePolygon, "edit.mesh.tool.create_polygon",
             "edit.mesh.tool.create_polygon.tip"},
        };
        static constexpr LevelCommand kWelds[] = {
            {"##b.target_weld", ui::Icon::TargetWeld, "edit.mesh.tool.target_weld",
             "edit.mesh.tool.target_weld_edge.tip", false, Hotkey::TargetWeld},
            {"##b.weld", ui::Icon::Weld, "edit.mesh.tool.weld", "edit.mesh.tool.weld.tip", false, Hotkey::Weld},
        };
        static constexpr LevelCommand kDelete = {"##b.delete", ui::Icon::Delete, "edit.mesh.tool.delete",
                                                 "edit.mesh.tool.delete_edge.tip", false, Hotkey::Delete};
        ui::RibbonGroup(i18n::tr("ribbon.group.border"), ui::Icon::Border, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            if (Live(true, kA[0], live, Previewing(session, edit::LiveTool::ExtrudeBorder)) ==
                ui::RibbonPress::Main)
                elementOverlay_.Extrude();
            if (Live(false, kA[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Cap();
            if (Live(false, kA[2], live) == ui::RibbonPress::Main)
                elementOverlay_.Bridge();
            if (Live(false, kDelete, live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            if (Live(true, kB[0], live) == ui::RibbonPress::Main)
                elementOverlay_.CreatePolygon();
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(false, kWelds[0], live, elementOverlay_.TargetWeldArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmTargetWeld();
            if (Live(false, kWelds[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Weld();
            ui::EndRibbonRows();
        });
    } else if (level == L::Polygon) {
        static constexpr LevelCommand kA[] = {
            {"##p.extrude", ui::Icon::Extrude, "edit.mesh.tool.extrude", "edit.mesh.tool.extrude.tip", true,
             Hotkey::Extrude},
            {"##p.inset", ui::Icon::Inset, "edit.mesh.tool.inset", "edit.mesh.tool.inset.tip", true, Hotkey::Inset},
            {"##p.hinge", ui::Icon::Hinge, "edit.mesh.tool.hinge", "edit.mesh.tool.hinge.tip", false, Hotkey::Hinge},
            {"##p.bridge", ui::Icon::Bridge, "edit.mesh.tool.bridge", "edit.mesh.tool.bridge.tip", false,
             Hotkey::Bridge},
            {"##p.collapse", ui::Icon::Collapse, "edit.mesh.tool.collapse", "edit.mesh.tool.collapse.tip", false,
             Hotkey::Collapse},
        };
        static constexpr LevelCommand kB[] = {
            {"##p.delete", ui::Icon::Delete, "edit.mesh.tool.delete", "edit.mesh.tool.delete.tip", false,
             Hotkey::Remove},
            {"##p.flip", ui::Icon::Flip, "edit.mesh.tool.flip", "edit.mesh.tool.flip.tip", false, Hotkey::Flip},
            {"##p.cut", ui::Icon::Cut, "edit.mesh.tool.cut", "edit.mesh.tool.cut.tip", false, Hotkey::Cut},
            {"##p.slice", ui::Icon::Slice, "edit.mesh.tool.slice", "edit.mesh.tool.slice.tip", false, Hotkey::Slice},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.polygon"), ui::Icon::Polygon, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            edit::ElementTools fallbackTools;
            edit::ElementTools& tools = session ? session->ElementToolState() : fallbackTools;
            // The glyph runs the tool and the caret picks its type, which until
            // now only the panel had: the one parameter the commonest tool in
            // the workspace needed, and the only thing in its flow that made the
            // pointer cross the window. A change re-plans an open preview, as
            // the panel's combo does, and both write the same field so they
            // cannot disagree.
            // The caller sets the anchor: `RibbonIconAnchor` answers for the item
            // drawn last, which by the time both popups are built is not this
            // one's button.
            const auto typeMenu = [&](const char* id, std::span<const char* const> keys, u32 kind,
                                      const auto& set) {
                if (!ImGui::BeginPopup(id))
                    return;
                for (u32 i = 0; i < keys.size(); ++i)
                    if (ImGui::MenuItem(i18n::tr(keys[i]), nullptr, i == kind) && i != kind)
                        set(i);
                ImGui::EndPopup();
            };
            static constexpr const char* kExtrudeKeys[] = {"edit.mesh.tool.extrude.group",
                                                           "edit.mesh.tool.extrude.local",
                                                           "edit.mesh.tool.extrude.polygon"};
            static constexpr const char* kInsetKeys[] = {"edit.mesh.tool.inset.group",
                                                         "edit.mesh.tool.inset.polygon"};
            const ui::RibbonPress extrude =
                Live(true, kA[0], live, Previewing(session, edit::LiveTool::Extrude));
            const ui::PopupAnchor extrudeAnchor = ui::RibbonIconAnchor();
            if (extrude == ui::RibbonPress::Main)
                elementOverlay_.Extrude();
            if (extrude == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##p.extrudetype");
            const ui::RibbonPress inset =
                Live(false, kA[1], live, Previewing(session, edit::LiveTool::Inset));
            const ui::PopupAnchor insetAnchor = ui::RibbonIconAnchor();
            if (inset == ui::RibbonPress::Main)
                elementOverlay_.Inset();
            if (inset == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##p.insettype");
            // Both popups after both buttons, so neither anchor is the other's.
            ui::SetNextPopupUnder(extrudeAnchor);
            typeMenu("##p.extrudetype", kExtrudeKeys, static_cast<u32>(tools.extrudeType), [&](u32 i) {
                tools.extrudeType = static_cast<edit::ExtrudeKind>(i);
                if (Previewing(session, edit::LiveTool::Extrude))
                    elementOverlay_.Extrude();
            });
            ui::SetNextPopupUnder(insetAnchor);
            typeMenu("##p.insettype", kInsetKeys, static_cast<u32>(tools.insetType), [&](u32 i) {
                tools.insetType = static_cast<edit::InsetKind>(i);
                if (Previewing(session, edit::LiveTool::Inset))
                    elementOverlay_.Inset();
            });
            // The third amount tool of the group (§3.8), after its two popups
            // so neither anchor is this one's button.
            if (Live(false, kA[2], live, Previewing(session, edit::LiveTool::Hinge)) == ui::RibbonPress::Main)
                elementOverlay_.Hinge();
            if (Live(false, kA[3], live) == ui::RibbonPress::Main)
                elementOverlay_.Bridge();
            if (Live(false, kA[4], live) == ui::RibbonPress::Main)
                elementOverlay_.Collapse();
            if (Live(true, kB[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            if (Live(false, kB[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Flip();
            if (Live(false, kB[2], live, elementOverlay_.CutArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmCut();
            if (Live(false, kB[3], live) == ui::RibbonPress::Main)
                elementOverlay_.Slice();
            ui::EndRibbonRows();
        });
        static constexpr LevelCommand kParts[] = {
            {"##p.detach", ui::Icon::Detach, "edit.mesh.tool.detach", "edit.mesh.tool.detach.tip", true,
             Hotkey::Detach},
            {"##p.duplicate", ui::Icon::Copy, "edit.mesh.tool.duplicate", "edit.mesh.tool.duplicate.tip", false,
             Hotkey::Duplicate},
        };
        static constexpr LevelCommand kParts2[] = {
            {"##p.symmetrize", ui::Icon::Symmetrize, "edit.mesh.tool.symmetrize", "edit.mesh.tool.symmetrize.tip", false,
             Hotkey::Symmetrize},
            {"##p.primitive", ui::Icon::Primitive, "edit.mesh.tool.primitive", nullptr, true, Hotkey::Primitive},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.parts"), ui::Icon::Detach, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            // Detach's three ways are its menu; its button is the first of
            // them, as 3ds Max's is.
            const ui::RibbonPress detach = Live(true, kParts[0], live);
            const ui::PopupAnchor detachAnchor = ui::RibbonIconAnchor();
            if (detach == ui::RibbonPress::Main)
                elementOverlay_.Detach(edit::DetachTo::NewMesh);
            if (detach == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##p.detachmenu");
            ui::SetNextPopupUnder(detachAnchor);
            if (ImGui::BeginPopup("##p.detachmenu")) {
                if (ImGui::MenuItem(i18n::tr("edit.mesh.tool.detach.new")))
                    elementOverlay_.Detach(edit::DetachTo::NewMesh);
                if (ImGui::MenuItem(i18n::tr("edit.mesh.tool.detach.clone")))
                    elementOverlay_.Detach(edit::DetachTo::Clone);
                if (ImGui::MenuItem(i18n::tr("edit.mesh.tool.detach.element")))
                    elementOverlay_.Detach(edit::DetachTo::Element);
                ImGui::EndPopup();
            }
            if (Live(false, kParts[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Duplicate();
            if (Live(true, kParts2[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Symmetrize();
            BuildPrimitiveMenu(false, kParts2[1], live, &elementOverlay_, "##p.primitivemenu");
            ui::EndRibbonRows();
        });
        static constexpr LevelCommand kTopo[] = {
            {"##p.to_quads", ui::Icon::ToQuads, "edit.mesh.tool.to_quads", "edit.mesh.tool.to_quads.tip", false,
             Hotkey::ToQuads},
            {"##p.to_polygons", ui::Icon::ToPolygons, "edit.mesh.tool.to_polygons", "edit.mesh.tool.to_polygons.tip",
             false, Hotkey::ToPolygons},
            {"##p.edit_triangulation", ui::Icon::Turn, "edit.mesh.tool.edit_triangulation",
             "edit.mesh.tool.edit_triangulation.tip", false, Hotkey::EditTriangulation},
            {"##p.retriangulate", ui::Icon::Triangulate, "edit.mesh.tool.retriangulate",
             "edit.mesh.tool.retriangulate.tip", false, Hotkey::Retriangulate},
            {"##p.triangulate", ui::Icon::Triangulate, "edit.mesh.tool.triangulate", "edit.mesh.tool.triangulate.tip",
             false, Hotkey::Triangulate},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.topology"), ui::Icon::ToQuads, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            // To Quads, the first gesture client (§5.4), lit while its
            // preview is up; To Polygons, Retriangulate and Triangulate are
            // presses; Edit Triangulation is a click mode. Their parameters
            // and counts are the panel's Topology section.
            const edit::LiveGesture* open = session ? session->Live() : nullptr;
            const bool joining = open && open->tool == edit::LiveTool::ToQuads;
            if (Live(true, kTopo[0], live, joining) == ui::RibbonPress::Main)
                elementOverlay_.ToQuads();
            if (Live(false, kTopo[1], live) == ui::RibbonPress::Main)
                elementOverlay_.ToPolygons();
            if (Live(false, kTopo[2], live, elementOverlay_.EditTriangulationArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmEditTriangulation();
            if (Live(true, kTopo[3], live) == ui::RibbonPress::Main)
                elementOverlay_.Retriangulate();
            if (Live(false, kTopo[4], live) == ui::RibbonPress::Main)
                elementOverlay_.Triangulate();
            ui::EndRibbonRows();
        });
    }
}

// ---------------------------------------------------------------------------
// The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §2.3)
//
// Every group is built here from the start and every command is disabled until
// the phase that gives it something to do: a workspace whose ribbon grows a
// button at a time is one nobody can learn, and a disabled button with its
// reason in the tooltip says what the workspace will do.
// ---------------------------------------------------------------------------

namespace {

/// One glyph of a grid row, beside the one before it unless it starts the row
/// (EDIT_MODE_SKIN_UX_DESIGN.md §3.2). @p tipKey is the name, with @p hotkey's
/// keys under it; null leaves the tooltip to the caller.
ui::RibbonPress Glyph(bool first, const char* id, ui::Icon icon, const char* tipKey, bool enabled = true,
                      bool active = false, bool menu = false, Hotkey hotkey = Hotkey::Count) {
    if (!first)
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
    const std::string tip = tipKey ? TipText(i18n::tr(tipKey), hotkey) : std::string();
    return ui::RibbonIconButton(id, icon, tipKey ? tip.c_str() : nullptr, enabled, active, menu);
}

/// A glyph that runs one weight operation, asked of `CanRun` for its enabled
/// state and for the reason its tooltip gives. A command that would change
/// nothing is disabled WITH the reason, never greyed in silence
/// (EDIT_MODE_SKIN_DESIGN.md §2.3).
void SkinOpGlyph(bool first, const char* id, ui::Icon icon, const char* tipKey,
                 const edit::SkinOpRequest& request, SkinOverlay& overlay, Hotkey hotkey = Hotkey::Count) {
    const edit::SkinCommandCheck check = overlay.CanRun(request);
    if (Glyph(first, id, icon, nullptr, check.ok()) == ui::RibbonPress::Main)
        overlay.RunCommand(request);
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    char second[160];
    if (check.ok())
        std::snprintf(second, sizeof(second), i18n::tr("skin.assign.scope"), check.points);
    else
        std::snprintf(second, sizeof(second), "%s", i18n::tr(edit::SkinRefusalKey(check.refusal)));
    ui::Tooltip(TipText((std::string(i18n::tr(tipKey)) + "\n" + second).c_str(), hotkey).c_str());
}

} // namespace

void Ribbon::BuildSkinToolGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.tool"), ui::Icon::Skin, [&] {
        struct Tool {
            const char* id;
            ui::Icon icon;
            const char* key;
            const char* tip;
            edit::SkinTool tool;
            Hotkey hotkey;
        };
        static constexpr std::array<Tool, 4> kTools = {{
            {"##skin.tool.select", ui::Icon::Pointer, "skin.tool.select", "skin.tool.select.tip",
             edit::SkinTool::Select, Hotkey::SkinSelectTool},
            {"##skin.tool.paint", ui::Icon::Paint, "skin.tool.paint", "skin.tool.paint.tip",
             edit::SkinTool::Paint, Hotkey::SkinPaintTool},
            {"##skin.tool.envelope", ui::Icon::Envelope, "skin.tool.envelopes",
             "skin.tool.envelopes.tip", edit::SkinTool::Envelopes, Hotkey::SkinEnvelopesTool},
            {"##skin.tool.pose", ui::Icon::Pose, "skin.tool.pose", "skin.tool.pose.tip",
             edit::SkinTool::Pose, Hotkey::SkinPoseTool},
        }};
        // Two by two, a glyph and a word each: four full-height buttons took a
        // quarter of the strip, and in German that was the room Weights needed
        // to stay open at 1280 (UX §3.1). Read across: Select, Paint, then
        // Envelopes, Pose.
        std::array<const char*, kTools.size()> labels{};
        for (usize i = 0; i < kTools.size(); ++i)
            labels[i] = i18n::tr(kTools[i].key);
        const f32 width = ui::RibbonSmallButtonWidth(labels.data(), static_cast<i32>(labels.size()));
        for (usize column = 0; column < 2; ++column) {
            ui::BeginRibbonRows(2, 0.0f);
            for (usize row = 0; row < 2; ++row) {
                const usize i = row * 2 + column;
                const Tool& tool = kTools[i];
                const bool lit = session && session->SkinTools().tool == tool.tool;
                if (ui::RibbonSmallButton(tool.id, tool.icon, labels[i], session != nullptr, lit, width) && session) {
                    // Pose is Test Pose's way in, and pressed while up, its way out.
                    if (lit && tool.tool == edit::SkinTool::Pose)
                        skinOverlay_.SetTestPose(false);
                    else
                        session->SkinTools().tool = tool.tool;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ui::Tooltip(TipText(i18n::tr(tool.tip), tool.hotkey).c_str());
            }
            ui::EndRibbonRows();
        }
    });
}

// What a click picks and how a drag picks, as lit glyphs, then the commands
// over points (EDIT_MODE_SKIN_UX_DESIGN.md §3.3), all of them the glyphs every
// workspace's Selection group wears (select_glyphs.h). The drag's row sits
// under the pick modes rather than last: glyphs alone, the group is the same
// width in every language, and at 1280 it must not collapse — the pick mode
// is state the user has to be able to see.
void Ribbon::BuildSkinSelectionGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        edit::SkinViewOptions fallbackView;
        edit::SkinToolState fallbackTools;
        edit::SkinViewOptions& view = session ? session->SkinView() : fallbackView;
        edit::SkinToolState& tools = session ? session->SkinTools() : fallbackTools;
        const bool live = session != nullptr;
        const bool any = session && !session->SkinPicks().Empty();
        const bool bone = session && session->PrimaryBone() != wem::kInvalidNode;
        using Press = ui::RibbonPress;
        using V = ui::SelectVerb;

        ui::BeginRibbonRows(3, 0.0f);
        struct Pick {
            const char* id;
            ui::Icon icon;
            const char* tip;
        };
        // The Mesh workspace's level glyphs: a point is a vertex, a face a polygon.
        static constexpr std::array<Pick, 4> kPicks = {{
            {"##skin.pick.point", ui::Icon::Vertex, "skin.tip.pick.point"},
            {"##skin.pick.face", ui::Icon::Polygon, "skin.tip.pick.face"},
            {"##skin.pick.island", ui::Icon::PickIsland, "skin.tip.pick.island"},
            {"##skin.pick.mesh", ui::Icon::MeshLevel, "skin.tip.pick.mesh"},
        }};
        constexpr Hotkey kPickKeys[] = {Hotkey::Level1, Hotkey::Level2, Hotkey::Level3, Hotkey::Level4};
        for (u8 m = 0; m < kPicks.size(); ++m)
            if (Glyph(m == 0, kPicks[m].id, kPicks[m].icon, kPicks[m].tip, live, view.mode == m, false, kPickKeys[m]) ==
                Press::Main)
                view.mode = m;
        // Skin keeps its own shape, for the brush beside the two, and Visible
        // Only is Select Through the other way round.
        using R = edit::SkinRegion;
        if (ui::SelectGlyph(true, V::Box, live, tools.region == R::Box) == Press::Main)
            tools.region = R::Box;
        if (ui::SelectGlyphWith(false, V::Lasso, ui::SelectTip(V::Lasso, nullptr, nullptr, Hotkey::SkinLasso), live,
                                tools.region == R::Lasso) == Press::Main)
            tools.region = R::Lasso;
        if (Glyph(false, "##skin.region.brush", ui::Icon::RegionBrush, "skin.tip.region.brush", live,
                  tools.region == R::Brush) == Press::Main)
            tools.region = R::Brush;
        if (ui::SelectGlyph(false, V::Through, live, !view.visibleOnly) == Press::Main)
            view.visibleOnly = !view.visibleOnly;
        // Hide ▾: the glyph hides, the arrow offers the other two.
        const Press hide =
            Glyph(true, "##skin.hide", ui::Icon::Hidden, "skin.tip.hide", live, false, true, Hotkey::Hide);
        const ui::PopupAnchor hideAnchor = ui::RibbonIconAnchor();
        if (hide == Press::Main)
            skinOverlay_.HideSelected();
        if (hide == Press::Menu)
            ImGui::OpenPopup("##skin.hidemenu");
        ui::SetNextPopupUnder(hideAnchor);
        if (ImGui::BeginPopup("##skin.hidemenu")) {
            if (ImGui::MenuItem(i18n::tr("edit.wheel.hide"), hotkeys::Label(Hotkey::Hide).c_str(), false, any))
                skinOverlay_.HideSelected();
            if (ImGui::MenuItem(i18n::tr("edit.wheel.isolate"), hotkeys::Label(Hotkey::Isolate).c_str(), false, any))
                skinOverlay_.IsolateSelected();
            if (ImGui::MenuItem(i18n::tr("edit.wheel.unhide_all"), hotkeys::Label(Hotkey::ShowAll).c_str()))
                skinOverlay_.ShowAll();
            ImGui::EndPopup();
        }
        if (Glyph(false, "##skin.frame", ui::Icon::Extents, "skin.tip.frame", live, false, false, Hotkey::Frame) ==
            Press::Main)
            skinOverlay_.FrameSelection();
        ui::EndRibbonRows();

        // The commands, a column apart from the state they sit beside.
        ImGui::SameLine(0.0f, ui::RibbonIconGap() * 4.0f);
        ui::BeginRibbonRows(3, 0.0f);
        if (ui::SelectGlyph(true, V::All, live) == Press::Main)
            skinOverlay_.SelectAll();
        if (ui::SelectGlyph(false, V::None, any) == Press::Main)
            skinOverlay_.SelectNone();
        if (ui::SelectGlyph(false, V::Invert, live) == Press::Main)
            skinOverlay_.SelectInvert();
        if (ui::SelectGlyph(true, V::Grow, any) == Press::Main)
            skinOverlay_.Grow();
        if (ui::SelectGlyph(false, V::Shrink, any) == Press::Main)
            skinOverlay_.Shrink();
        // Linked is whole islands here; L is the lasso's, so it names no key.
        if (ui::SelectGlyphWith(false, V::Linked, ui::SelectTip(V::Linked, "skin.tip.islands", nullptr, Hotkey::Count),
                                any) == Press::Main)
            skinOverlay_.GrowToIslands();
        // By Bone ▾: the glyph selects, the arrow holds the least weight that
        // counts, which had no control at all before.
        const Press byBone = Glyph(true, "##skin.bybone", ui::Icon::ByBone, "skin.tip.bybone", bone, false, true);
        const ui::PopupAnchor byBoneAnchor = ui::RibbonIconAnchor();
        if (byBone == Press::Main)
            skinOverlay_.SelectByBone();
        if (byBone == Press::Menu)
            ImGui::OpenPopup("##skin.bybonemenu");
        ui::SetNextPopupUnder(byBoneAnchor);
        if (ImGui::BeginPopup("##skin.bybonemenu")) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
            ImGui::SliderFloat(i18n::tr("skin.select.bybone.threshold"), &view.byBoneThreshold, 0.0f, 0.99f, "%.2f");
            if (ImGui::Button(i18n::tr("skin.select.bybone"))) {
                skinOverlay_.SelectByBone();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (Glyph(false, "##skin.mirrorselect", ui::Icon::MirrorSelect, "skin.tip.mirrorselect", any, false, false,
                  Hotkey::SkinSelectMirror) == Press::Main)
            skinOverlay_.SelectMirror();
        const Press sets = Glyph(false, "##skin.sets", ui::Icon::Sets, "skin.tip.sets", live);
        const ui::PopupAnchor setsAnchor = ui::RibbonIconAnchor();
        if (sets != Press::None)
            ImGui::OpenPopup("##skin.sets");
        BuildSkinSets(setsAnchor);
        ui::EndRibbonRows();
    });
}

// Rigid, then the weight commands in the order they are reached for (UX §3.4):
// the refinements of a band first, then the ones that move weight between
// bones, then the cleanups.
void Ribbon::BuildSkinWeightsGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 primary = session ? session->PrimaryBone() : wem::kInvalidNode;
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.assign"), ui::Icon::Rigid, [&] {
        const auto of = [&](edit::SkinOp op, f32 value = 0.0f) {
            edit::SkinOpRequest request;
            request.op = op;
            request.bone = primary;
            request.value = value;
            request.width = skinning::kToolInfluenceLimit;
            return request;
        };
        using Press = ui::RibbonPress;

        const edit::SkinOpRequest rigid = of(edit::SkinOp::Rigid);
        const edit::SkinCommandCheck can = skinOverlay_.CanRun(rigid);
        if (ui::RibbonButton("##skin.rigid", ui::Icon::Rigid, i18n::tr("skin.assign.rigid"), can.ok(), false))
            skinOverlay_.RunCommand(rigid);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(TipText(can.ok() ? i18n::tr("skin.assign.rigid.tip")
                                         : i18n::tr(edit::SkinRefusalKey(can.refusal)),
                                Hotkey::SkinRigid)
                            .c_str());

        ui::BeginRibbonRows(3, 0.0f);
        // Row 1: Smooth, Remove, Mirror.
        SkinOpGlyph(true, "##skin.smooth", ui::Icon::Smooth, "skin.tip.smooth", of(edit::SkinOp::Smooth, 0.5f),
                    skinOverlay_, Hotkey::SkinSmooth);
        SkinOpGlyph(false, "##skin.remove", ui::Icon::RemoveBone, "skin.tip.remove", of(edit::SkinOp::Remove),
                    skinOverlay_);
        const Press mirror = Glyph(false, "##skin.mirror", ui::Icon::MirrorWeights, "skin.tip.mirror",
                                   session != nullptr, false, true, Hotkey::SkinMirror);
        const ui::PopupAnchor mirrorAnchor = ui::RibbonIconAnchor();
        if (mirror == Press::Main)
            skinOverlay_.MirrorWeights();
        if (mirror == Press::Menu)
            ImGui::OpenPopup("##skin.mirrormenu");
        if (ShotHolds("##skin.mirrormenu"))
            ImGui::OpenPopup("##skin.mirrormenu", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(mirrorAnchor);
        if (ImGui::BeginPopup("##skin.mirrormenu")) {
            BuildSkinMirrorMenu();
            ImGui::EndPopup();
        }

        // Row 2: Normalize, Replace, Soften.
        SkinOpGlyph(true, "##skin.normalize", ui::Icon::Normalize, "skin.tip.normalize",
                    of(edit::SkinOp::Normalize), skinOverlay_, Hotkey::SkinNormalize);
        BuildSkinReplace();
        // Soften finds the bone that holds the far side of the band itself
        // (§9.4), and is refused rather than guessing when it cannot.
        const u32 partner = skinOverlay_.SoftenPartner();
        if (Glyph(false, "##skin.soften", ui::Icon::Soften, nullptr, partner != wem::kInvalidNode) == Press::Main)
            skinOverlay_.SoftenJoint();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            char text[256];
            if (partner != wem::kInvalidNode && session && partner < session->Document().models[session->ModelIndex()].nodes.size())
                std::snprintf(text, sizeof(text), i18n::tr("skin.assign.soften.tip"),
                              session->Document().models[session->ModelIndex()].nodes.nodes[partner].name.c_str());
            else
                std::snprintf(text, sizeof(text), "%s", i18n::tr("skin.assign.soften.none"));
            ui::Tooltip(TipText(text, Hotkey::SkinSoften).c_str());
        }

        // Row 3: Prune, Limit, Unify.
        // §8.1's prune threshold, which the generators use as well.
        SkinOpGlyph(true, "##skin.prune", ui::Icon::Prune, "skin.tip.prune", of(edit::SkinOp::Prune, 0.01f),
                    skinOverlay_, Hotkey::SkinPrune);
        SkinOpGlyph(false, "##skin.limit", ui::Icon::Limit, "skin.tip.limit", of(edit::SkinOp::Limit),
                    skinOverlay_);
        SkinOpGlyph(false, "##skin.unify", ui::Icon::Unify, "skin.tip.unify", of(edit::SkinOp::Unify),
                    skinOverlay_);
        ui::EndRibbonRows();
    });
}

/// Mirror ▾ (UX §3.4): the axis, the direction a whole-model or two-sided
/// mirror writes, the topology walk, Select Mirror, and how many bones have no
/// twin — the Mirror section the panel used to keep open all the time.
void Ribbon::BuildSkinMirrorMenu() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SkinToolState& tools = session->SkinTools();
    const f32 field = ImGui::GetFontSize() * 6.0f;
    const char* axes[] = {i18n::tr("skin.mirror.axis.x"), i18n::tr("skin.mirror.axis.y"),
                          i18n::tr("skin.mirror.axis.z")};
    i32 axis = static_cast<i32>(tools.mirrorAxis);
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(i18n::tr("skin.mirror.axis"), &axis, axes, IM_ARRAYSIZE(axes)))
        tools.mirrorAxis = static_cast<u8>(axis);
    const char* directions[] = {i18n::tr("skin.mirror.negative"), i18n::tr("skin.mirror.positive")};
    i32 direction = tools.mirrorPositive ? 1 : 0;
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(i18n::tr("skin.mirror.direction"), &direction, directions, IM_ARRAYSIZE(directions)))
        tools.mirrorPositive = direction == 1;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("skin.mirror.direction.tip"));
    ImGui::Checkbox(i18n::tr("skin.mirror.topology"), &tools.mirrorTopology);
    if (ImGui::MenuItem(i18n::tr("skin.mirror.select"), hotkeys::Label(Hotkey::SkinSelectMirror).c_str(), false,
                        !session->SkinPicks().Empty()))
        skinOverlay_.SelectMirror();
    if (skinOverlay_.LastUnmapped() != 0)
        ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.75f, 0.35f, 1.0f)), i18n::tr("skin.mirror.unmapped"),
                           skinOverlay_.LastUnmapped());
    // The bones the map found no twin for, which a wrong mirror always starts
    // from. Walked only while this menu is open.
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const std::vector<skinning::BoneMirror> mirrors = skinOverlay_.BoneMirrors();
    u32 unpaired = 0;
    for (u32 node = 0; node < mirrors.size() && node < mdl.nodes.size(); ++node)
        if (mdl.nodes.nodes[node].kind == wem::NodeKind::Bone && mirrors[node].node == wem::kInvalidNode)
            ++unpaired;
    ImGui::Separator();
    if (unpaired == 0) {
        ImGui::TextDisabled("%s", i18n::tr("skin.mirror.allpaired"));
    } else {
        char line[128];
        std::snprintf(line, sizeof(line), i18n::tr("skin.mirror.unpaired"), unpaired);
        if (ImGui::MenuItem(line))
            skinOverlay_.ShowUnpairedBones(true);
    }
}

/// Replace ▾: the bone the primary bone's weight goes to, from the model's
/// Bones (§6.4), which is what new weight may land on.
void Ribbon::BuildSkinReplace() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const bool enabled = session && session->PrimaryBone() != wem::kInvalidNode && !session->SkinPicks().Empty();
    const ui::RibbonPress press =
        Glyph(false, "##skin.replace", ui::Icon::ReplaceBone, "skin.tip.replace", enabled, false, true);
    const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
    if (press != ui::RibbonPress::None)
        ImGui::OpenPopup("##skin.replace.to");
    if (!session)
        return;
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##skin.replace.to"))
        return;
    ImGui::TextDisabled("%s", i18n::tr("skin.assign.replace.to"));
    ImGui::Separator();
    const u32 target = bonePicker_.Build(*session, session->PrimaryBone());
    if (target != wem::kInvalidNode) {
        edit::SkinOpRequest request;
        request.op = edit::SkinOp::Replace;
        request.bone = session->PrimaryBone();
        request.target = target;
        skinOverlay_.RunCommand(request);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

/// Sets ▾: the saved selections (§3.7). A click selects one, and the one
/// selection rule says what Shift, Ctrl and both do (UX §5.1); Save As,
/// Rename and Delete sit at the foot.
void Ribbon::BuildSkinSets(const ui::PopupAnchor& anchor) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##skin.sets"))
        return;
    const f32 width = ImGui::GetFontSize() * 4.0f;
    const std::vector<std::string> sets = skinOverlay_.SelectionSets();
    if (sets.empty())
        ImGui::TextDisabled("%s", i18n::tr("skin.sets.none"));
    for (const std::string& name : sets) {
        if (ImGui::MenuItem(name.c_str())) {
            const ImGuiIO& io = ImGui::GetIO();
            const edit::SelectCombine combine =
                edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Command);
            skinOverlay_.RecallSet(name, combine == edit::SelectCombine::Remove ? SkinOverlay::SetAction::Subtract
                                         : combine == edit::SelectCombine::Add ? SkinOverlay::SetAction::Add
                                                                               : SkinOverlay::SetAction::Replace);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("skin.sets.recall.tip"));
    }
    ImGui::Separator();

    ImGui::BeginDisabled(session->SkinPicks().Empty());
    ImGui::SetNextItemWidth(width * 3.0f);
    ImGui::InputTextWithHint("##skin.sets.name", i18n::tr("skin.sets.name"), skinSetName_, sizeof(skinSetName_));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("skin.sets.save")) && skinSetName_[0] != '\0') {
        skinOverlay_.SaveSet(skinSetName_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();

    // A rename onto a name another set has would make the two one.
    const bool nameTaken = std::find(sets.begin(), sets.end(), std::string(skinSetName_)) != sets.end();
    for (const std::string& name : sets) {
        ImGui::PushID(name.c_str());
        ImGui::BeginDisabled(nameTaken);
        if (ImGui::SmallButton(i18n::tr("skin.sets.rename")) && skinSetName_[0] != '\0') {
            skinOverlay_.RenameSet(name, skinSetName_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        if (nameTaken && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("skin.sets.taken"));
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("skin.sets.delete"))) {
            skinOverlay_.DeleteSet(name);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopID();
    }
    ImGui::EndPopup();
}

// Auto as a split button — one click runs the default, Heat (Q11), and the
// arrow picks another method — then what copies weights from somewhere else
// (UX §3.5). The group used least, so it is the one that collapses first.
void Ribbon::BuildSkinGenerateGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.generate"), ui::Icon::Auto, [&] {
        using Press = ui::RibbonPress;
        const Press autoPress = ui::RibbonSplitButton("##skin.auto", ui::Icon::Auto, i18n::tr("skin.generate.auto"),
                                                      session != nullptr && !skinOverlay_.Generating());
        const ui::PopupAnchor autoAnchor = ui::ItemPopupAnchor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("skin.generate.auto.tip"));
        if (autoPress == Press::Main)
            skinOverlay_.Generate(edit::SkinGenerator::Heat);
        if (autoPress == Press::Menu)
            ImGui::OpenPopup("##skin.auto.method");
        if (ShotHolds("##skin.auto.method"))
            ImGui::OpenPopup("##skin.auto.method", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(autoAnchor);
        if (ImGui::BeginPopup("##skin.auto.method")) {
            // Heat leads, and says it is the default (Q11): S7 found it the
            // closest to the shipped weights on characters and on buildings
            // and vehicles alike, and Envelopes second on both (§8.5).
            ImGui::BeginDisabled(skinOverlay_.Generating());
            if (ImGui::MenuItem(i18n::tr("skin.generate.heat"), i18n::tr("skin.generate.default")))
                skinOverlay_.Generate(edit::SkinGenerator::Heat);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("skin.generate.heat.tip"));
            if (ImGui::MenuItem(i18n::tr("skin.generate.geodesic")))
                skinOverlay_.Generate(edit::SkinGenerator::Geodesic);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("skin.generate.geodesic.tip"));
            ImGui::EndDisabled();
            if (ImGui::MenuItem(i18n::tr("skin.generate.envelopes")))
                skinOverlay_.GenerateEnvelopes();
            if (ImGui::MenuItem(i18n::tr("skin.generate.rigidisland")))
                skinOverlay_.RigidPerIsland(skinSplitIslands_);
            ImGui::Checkbox(i18n::tr("skin.generate.splitislands"), &skinSplitIslands_);
            ImGui::EndPopup();
        }

        const bool picked = session && !session->SkinPicks().Empty();
        const bool copied = skinOverlay_.HasClipboard();
        ui::BeginRibbonRows(3, 0.0f);
        if (Glyph(true, "##skin.copy", ui::Icon::Copy, "skin.tip.copy", picked, false, false, Hotkey::SkinCopy) ==
            Press::Main)
            skinOverlay_.CopyWeights();
        const Press transfer =
            Glyph(false, "##skin.transfer", ui::Icon::Transfer, "skin.tip.transfer", session != nullptr, false, true);
        const ui::PopupAnchor transferAnchor = ui::RibbonIconAnchor();
        if (transfer == Press::Main && session)
            skinOverlay_.TransferWeights(TransferSources(*session));
        if (transfer == Press::Menu)
            ImGui::OpenPopup("##skin.transfermenu");
        if (ShotHolds("##skin.transfermenu"))
            ImGui::OpenPopup("##skin.transfermenu", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(transferAnchor);
        if (ImGui::BeginPopup("##skin.transfermenu")) {
            BuildSkinTransferMenu();
            ImGui::EndPopup();
        }
        if (Glyph(true, "##skin.paste", ui::Icon::Paste, "skin.tip.paste", picked && copied, false, false,
                  Hotkey::SkinPaste) == Press::Main)
            skinOverlay_.PasteWeights();
        if (Glyph(true, "##skin.pastenearest", ui::Icon::PasteNearest, "skin.tip.pastenearest", picked && copied) ==
            Press::Main)
            skinOverlay_.PasteNearestWeights();
        // New Part makes a bone and binds the selection to it. It arms the next
        // click rather than running now, and stays lit while it waits (§9.2).
        const bool armed = skinOverlay_.NewPartArmed();
        if (Glyph(false, "##skin.newpart", ui::Icon::NewPart, nullptr, picked, armed) == Press::Main) {
            if (armed)
                skinOverlay_.CancelNewPart();
            else
                skinOverlay_.ArmNewPart();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s",
                              TipText(i18n::tr(armed ? "skin.generate.newpart.armed" : "skin.generate.newpart.tip"))
                                  .c_str());
        ui::EndRibbonRows();
    });
}

/// The meshes Transfer reads, as Transfer ▾ has them set: every mesh outside
/// the selection until the user changes it (§7.6), and again whenever the
/// meshes or the document change.
std::vector<u32> Ribbon::TransferSources(const edit::EditSession& session) {
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    if (transferFor_ != session.MeshNumbering() || transferSession_ != session.Serial() ||
        transferSources_.size() != mdl.meshes.size()) {
        transferSources_.assign(mdl.meshes.size(), 0);
        for (const u32 mesh : edit::DefaultTransferSources(mdl, session.SkinPicks()))
            if (mesh < transferSources_.size())
                transferSources_[mesh] = 1;
        transferFor_ = session.MeshNumbering();
        transferSession_ = session.Serial();
    }
    std::vector<u32> sources;
    for (u32 mesh = 0; mesh < transferSources_.size(); ++mesh)
        if (transferSources_[mesh] != 0)
            sources.push_back(mesh);
    return sources;
}

/// Transfer ▾ (UX §3.5): the source meshes, the reach, and Transfer — the
/// section the panel used to keep open.
void Ribbon::BuildSkinTransferMenu() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const std::vector<u32> sources = TransferSources(*session);
    ImGui::TextUnformatted(i18n::tr("skin.transfer.sources"));
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##skin.transfer.sources", ImVec2(ImGui::GetFontSize() * 18.0f, rowHeight * 6.0f),
                          ImGuiChildFlags_Borders)) {
        for (u32 mesh = 0; mesh < mdl.meshes.size() && mesh < transferSources_.size(); ++mesh) {
            ImGui::PushID(static_cast<i32>(mesh));
            bool on = transferSources_[mesh] != 0;
            if (ImGui::Checkbox(mdl.meshes[mesh].name.c_str(), &on))
                transferSources_[mesh] = on ? 1 : 0;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (ImGui::Button(i18n::tr("skin.transfer.reset")))
        transferFor_ = ~0u;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ImGui::DragFloat(i18n::tr("skin.transfer.distance"), &session->SkinTools().transferDistance, 0.01f, 0.0f,
                     0.0f, "%.3f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("skin.transfer.distance.tip"));
    ImGui::BeginDisabled(sources.empty());
    if (ImGui::Button(i18n::tr("skin.transfer.run"))) {
        skinOverlay_.TransferWeights(sources);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (skinOverlay_.LastTransferred() != 0 || skinOverlay_.LastUnreached() != 0)
        ImGui::Text(i18n::tr("skin.transfer.result"), skinOverlay_.LastTransferred(), skinOverlay_.LastUnreached());
}

// Link is a mode — the parent is the next node clicked in the view — so its
// button stays lit while the view waits for that click. Unlink needs no answer
// and acts at once. Rigging (EDIT_MODE_RIGGING_DESIGN.md §1) is a switch on
// what a move does to the children, armed or not, so it is here as a small
// row: a large button beside Reposing folded Transform at 1280.
void Ribbon::BuildHierarchyGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 3> kKeys = {"edit.link", "edit.unlink", "edit.rigging"};
    ui::RibbonGroup(i18n::tr("ribbon.group.hierarchy"), ui::Icon::Link, [&] {
        const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        const bool any = tree && !session->Selection().Empty();
        // Only a node with a parent has one to lose.
        bool attached = false;
        if (any)
            for (const u32 node : session->Selection().Nodes())
                attached |= tree->nodes[node].parent != wem::kInvalidNode;

        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);
        const bool picking = nodeOverlay_.LinkPicking();
        if (ui::RibbonSmallButton("##link", ui::Icon::Link, i18n::tr("edit.link"), any, picking, w)) {
            if (picking)
                nodeOverlay_.CancelLinkPick();
            else
                nodeOverlay_.BeginLinkPick();
        }
        Tip("edit.link.tip");
        if (ui::RibbonSmallButton("##unlink", ui::Icon::Unlink, i18n::tr("edit.unlink"), attached,
                                  false, w)) {
            nodeOverlay_.CancelLinkPick();
            session->UnlinkSelected();
        }
        Tip("edit.unlink.tip");
        const bool rigging = session && session->Gizmo().rigging;
        if (ui::RibbonSmallButton("##rigging", ui::Icon::Rigging, i18n::tr("edit.rigging"), session != nullptr,
                                  rigging, w))
            session->Gizmo().rigging = !rigging;
        Tip("edit.rigging.tip", Hotkey::Rigging);
        ui::EndRibbonRows();
    });
}

void Ribbon::BuildTransformGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    // Scale belongs to Animations and Physics, where a shape has a size, and
    // to Nodes under StarCraft alone: a Warcraft III rest has no scale to write
    // (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3), a StarCraft bind does, and Reposing
    // poses with Move and Rotate. Out here, because a folded group runs its
    // body only while its drop-down is open.
    const bool animating = ActiveWorkspace() == Workspace::Animations;
    const bool scalesRests = ActiveWorkspace() == Workspace::Nodes && session && session->Nodes() &&
                             !ctx_.app.Edit().ReposeOpen() && edit::ScalesRests(session->Profile(), *session->Nodes());
    const bool scales = animating || ActiveWorkspace() == Workspace::Physics || scalesRests;
    if (session && !scales && session->Gizmo().tool == edit::TransformTool::Scale)
        session->Gizmo().tool = edit::TransformTool::Move;
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        ImGui::BeginDisabled(session == nullptr);
        edit::TransformOptions fallback;
        edit::TransformOptions& opts = session ? session->Gizmo() : fallback;

        if (ui::RibbonButton("##move", ui::Icon::Move, i18n::tr("edit.move"), true,
                             opts.tool == edit::TransformTool::Move))
            opts.tool = edit::TransformTool::Move;
        Tip("edit.move", Hotkey::Move);
        if (ui::RibbonButton("##rotate", ui::Icon::Rotate, i18n::tr("edit.rotate"), true,
                             opts.tool == edit::TransformTool::Rotate))
            opts.tool = edit::TransformTool::Rotate;
        Tip("edit.rotate", Hotkey::Rotate);
        if (scales) {
            if (ui::RibbonButton("##scale", ui::Icon::Scale, i18n::tr("edit.scale"), true,
                                 opts.tool == edit::TransformTool::Scale))
                opts.tool = edit::TransformTool::Scale;
            Tip("edit.scale", Hotkey::Scale);
        }
        // Reposing arms a mode (EDIT_MODE_REPOSING_DESIGN.md §2): the panel's
        // tab opens, the mesh wears the pending pose, and Move and Rotate write
        // it; Space held shows the rest. Nodes only: the pose becomes the REST,
        // which Nodes edits.
        const bool inNodes = ActiveWorkspace() == Workspace::Nodes;
        if (inNodes) {
            const edit::EditSession* edited = ctx_.app.Edit().Session();
            const char* refused =
                edited && edited->ModelIndex() < edited->Document().models.size()
                    ? edit::PivotRigRefusal(edited->Document().models[edited->ModelIndex()])
                    : nullptr;
            if (ui::RibbonButton("##repose", ui::Icon::TPose, i18n::tr("edit.repose"), refused == nullptr,
                                 ctx_.app.Edit().ReposeOpen()))
                ctx_.app.Edit().SetReposeOpen(!ctx_.app.Edit().ReposeOpen());
            if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(i18n::tr(refused));
            else
                Tip("edit.repose.tip");
        }
        // Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4): a switch on Move and Rotate,
        // in Animations and while Reposing is armed, each its own — on in
        // Reposing, off in Animations. In Nodes it is a small button under the
        // rows: any wider folds this group at 1280.
        const bool reposing = inNodes && ctx_.app.Edit().ReposeOpen();
        if (animating) {
            if (ui::RibbonButton("##autoik", ui::Icon::Link, i18n::tr("edit.auto_ik"), true,
                                 opts.autoIk))
                opts.autoIk = !opts.autoIk;
            Tip("edit.auto_ik.tip", Hotkey::AutoIk);
        }

        // A third row where one is needed: Blend in Animations, where every
        // drag writes keys; Auto IK while Reposing.
        static constexpr std::array<const char*, 3> kSpaceRowKeys = {"edit.space", "edit.snap",
                                                                     "edit.blend"};
        ui::BeginRibbonRows(animating || reposing ? 3 : 2,
                            RowLabelWidth(kSpaceRowKeys.data(), animating ? 3 : 2));
        static constexpr std::array<const char*, 4> kSpaceKeys = {
            "edit.space.local", "edit.space.parent", "edit.space.world", "edit.space.view"};
        // Scale is always along the node's own axes: a scale along any others
        // is a shear the format cannot hold (§5.2), so Space stands down.
        const bool scaling = opts.tool == edit::TransformTool::Scale;
        i32 space = scaling ? static_cast<i32>(edit::TransformSpace::Local) : static_cast<i32>(opts.space);
        ui::RibbonRow(i18n::tr("edit.space"));
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        ImGui::BeginDisabled(scaling);
        if (ui::KeyCombo("##editspace", space, kSpaceKeys) && !scaling)
            opts.space = static_cast<edit::TransformSpace>(space);
        ImGui::EndDisabled();
        if (scaling && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("edit.space.scale_local"));

        // One row for every snap: which one is live follows the tool, so more
        // rows would sit disabled most of the time for no information.
        const bool rotating = opts.tool == edit::TransformTool::Rotate;
        bool& snapOn = scaling ? opts.snapScale : rotating ? opts.snapRotate : opts.snapTranslate;
        f32& stepValue = scaling ? opts.scaleStepPct : rotating ? opts.rotateStepDeg : opts.translateStep;
        ui::RibbonRow(i18n::tr("edit.snap"));
        ImGui::Checkbox("##editsnap", &snapOn);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        f32 step = stepValue;
        if (ImGui::DragFloat("##editsnapstep", &step, rotating || scaling ? 1.0f : 0.25f, 0.0f, 0.0f,
                             scaling ? "%.0f %%" : rotating ? "%.0f deg" : "%.2f"))
            stepValue = std::max(step, rotating || scaling ? 1.0f : 0.01f);
        if (animating) {
            // Blend ± ms (§7): how far either side of the playhead a key drag
            // fades across the keys already there. One value for the viewer,
            // kept until it closes (the plan's P8).
            ui::RibbonRow(i18n::tr("edit.blend"));
            ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
            // Dragged past its top, the field reads All: every key of the
            // animation takes the drag whole (EDIT_MODE_ANIMATION_NEXT_PLAN.md P4).
            constexpr i32 kAll = static_cast<i32>(EditService::kBlendMsMax) + 10;
            const bool whole = ctx_.app.Edit().BlendMs() == edit::kBlendWhole;
            i32 blend = whole ? kAll : static_cast<i32>(ctx_.app.Edit().BlendMs());
            if (ImGui::DragInt("##editblend", &blend, 10.0f, 0, kAll, whole ? i18n::tr("edit.blend.whole") : "%d ms",
                               ImGuiSliderFlags_NoInput))
                ctx_.app.Edit().SetBlendMs(blend >= kAll ? edit::kBlendWhole
                                                         : static_cast<u32>(std::clamp(blend, 0, 1000) / 10 * 10));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr(whole ? "edit.blend.whole.tip" : "edit.blend.tip"));
            if (ImGui::BeginPopupContextItem("##editblendmenu")) {
                for (const u32 ms : {0u, 100u, 200u, 500u})
                    if (ImGui::MenuItem((std::to_string(ms) + " ms").c_str(), nullptr, !whole && ctx_.app.Edit().BlendMs() == ms))
                        ctx_.app.Edit().SetBlendMs(ms);
                if (ImGui::MenuItem(i18n::tr("edit.blend.whole_animation"), nullptr, whole))
                    ctx_.app.Edit().SetBlendMs(edit::kBlendWhole);
                ImGui::EndPopup();
            }
        }
        if (reposing) {
            if (ui::RibbonSmallButton("##autoik", ui::Icon::Link, i18n::tr("edit.auto_ik"), true,
                                      opts.reposeAutoIk))
                opts.reposeAutoIk = !opts.reposeAutoIk;
            Tip("edit.auto_ik.repose.tip", Hotkey::AutoIk);
        }
        ui::EndRibbonRows();
        ImGui::EndDisabled();
    });
}

// ---- The Materials workspace ------------------------------------------------

// New is the command the group is for, so it is the large one; Copy and Delete
// act on the selected row and sit beside it, Rename and Purge after them. The
// captions follow the panel's tab: the group acts on the list that is up, and
// a bare "New" over a texture list is a button that has to be tried to be
// understood.
void Ribbon::BuildLibraryGroup() {
    const bool textures = materialPanel_.ActiveTab() == MaterialPanel::Tab::Textures;
    const MaterialPanel::LibraryState library = materialPanel_.Library();
    const char* const copyKeys[] = {textures ? "tex.copy" : "mat.copy",
                                    textures ? "tex.delete" : "mat.delete"};
    const char* const renameKeys[] = {textures ? "tex.rename" : "mat.rename",
                                      textures ? "tex.purge" : "mat.purge"};
    ui::RibbonGroup(i18n::tr("ribbon.group.library"), ui::Icon::Material, [&] {
        const bool pressedNew =
            ui::RibbonButton("##libnew", textures ? ui::Icon::Texture : ui::Icon::Material,
                             i18n::tr(textures ? "tex.new" : "mat.new"), library.canNew);
        const ui::PopupAnchor newAnchor = ui::ItemPopupAnchor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(library.newRefusalKey ? library.newRefusalKey
                                             : textures            ? "tex.new.tip"
                                             : library.kinds       ? "mat.new.m3.tip"
                                                                   : "mat.new.tip"));
        if (pressedNew) {
            // A texture comes from somewhere, so its New is the three places
            // it can come from (§5.1); a material's is one click, but for a
            // StarCraft model, whose New picks one of the Art Tools' kinds.
            if (textures)
                ImGui::OpenPopup("##texturenew");
            else if (library.kinds)
                ImGui::OpenPopup("##materialnew");
            else
                materialPanel_.NewMaterial();
        }
        if (ShotHolds("##materialnew"))
            ImGui::OpenPopup("##materialnew", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(newAnchor);
        if (ImGui::BeginPopup("##materialnew")) {
            for (const edit::M3NewKind& kind : edit::M3NewKinds()) {
                const bool refused = kind.needsTexture && !library.texture;
                if (ImGui::MenuItem(i18n::tr(kind.key), nullptr, false, !refused))
                    materialPanel_.NewM3Material(kind.kind);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    if (refused)
                        ImGui::SetTooltip("%s", i18n::tr("mat.new.no_texture"));
                    else
                        ImGui::SetTooltip("%s\n\n%s", i18n::tr(kind.tip), i18n::tr(kind.made));
                }
            }
            ImGui::EndPopup();
        }
        if (ShotHolds("##texturenew"))
            ImGui::OpenPopup("##texturenew", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(newAnchor);
        if (ImGui::BeginPopup("##texturenew")) {
            if (ImGui::MenuItem(i18n::tr("tex.new.storage")))
                materialPanel_.NewTextureFromStorage();
            const char* diskRefusal = materialPanel_.DiskPickRefusalKey();
            if (ImGui::MenuItem(i18n::tr("tex.new.disk"), nullptr, false, diskRefusal == nullptr))
                materialPanel_.NewTextureFromDisk();
            if (diskRefusal && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr(diskRefusal));
            if (ImGui::BeginMenu(i18n::tr("tex.new.replaceable"))) {
                for (const ReplaceableTexture& choice : KnownReplaceables()) {
                    if (ImGui::MenuItem(i18n::tr(choice.key))) {
                        wem::TextureRef texture;
                        texture.replaceableId = choice.id;
                        // An empty word is clamp, not "no opinion" (§5.1).
                        texture.flags = 0x3u;
                        materialPanel_.AddTextureFrom(texture);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }

        const f32 w = ColumnWidth(copyKeys, 2);
        ui::BeginRibbonRows(2, 0.0f);
        if (ui::RibbonSmallButton("##libcopy", ui::Icon::Copy, i18n::tr(copyKeys[0]),
                                  library.canCopy, false, w))
            materialPanel_.Copy();
        Tip(textures ? "tex.copy.tip" : "mat.copy.tip");
        if (ui::RibbonSmallButton("##libdelete", ui::Icon::Delete, i18n::tr(copyKeys[1]),
                                  library.canDelete, false, w))
            materialPanel_.RequestDelete();
        Tip(textures ? "tex.delete.tip" : "mat.delete.tip", Hotkey::Delete);
        ui::EndRibbonRows();

        const f32 w2 = ColumnWidth(renameKeys, 2);
        ui::BeginRibbonRows(2, 0.0f);
        if (ui::RibbonSmallButton("##librename", ui::Icon::File, i18n::tr(renameKeys[0]),
                                  library.canRename, false, w2))
            materialPanel_.BeginRename();
        Tip(textures ? "tex.rename.tip" : "mat.rename.tip", Hotkey::Rename);
        if (ui::RibbonSmallButton("##libpurge", ui::Icon::Purge, i18n::tr(renameKeys[1]),
                                  library.unused != 0, false, w2))
            materialPanel_.RequestPurge();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            char tip[192];
            std::snprintf(tip, sizeof(tip), i18n::tr(textures ? "tex.purge.tip" : "mat.purge.tip"),
                          static_cast<int>(library.unused));
            ImGui::SetTooltip("%s", tip);
        }
        ui::EndRibbonRows();
    });
}

// The sample's options, per session: how the preview looks, not what it shows.
void Ribbon::BuildPreviewGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 2> kLeftKeys = {"preview.shape", "preview.backdrop"};
    static constexpr std::array<const char*, 2> kRightKeys = {"preview.tiling", "preview.view"};
    static constexpr std::array<const char*, 4> kShapeKeys = {
        "preview.shape.sphere", "preview.shape.box", "preview.shape.cylinder", "preview.shape.plane"};
    static constexpr std::array<const char*, 4> kBackdropKeys = {
        "preview.backdrop.checker", "preview.backdrop.scene", "preview.backdrop.black",
        "preview.backdrop.white"};
    ui::RibbonGroup(i18n::tr("ribbon.group.preview"), ui::Icon::Material, [&] {
        edit::MaterialPreviewOptions fallback;
        edit::MaterialPreviewOptions& options = session ? session->PreviewOptions() : fallback;
        ImGui::BeginDisabled(!session);

        ui::BeginRibbonRows(2, RowLabelWidth(kLeftKeys.data(), static_cast<i32>(kLeftKeys.size())));
        ui::RibbonRow(i18n::tr("preview.shape"));
        i32 shape = static_cast<i32>(options.shape);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##previewshape", shape, kShapeKeys))
            options.shape = static_cast<edit::PreviewShape>(shape);
        ui::RibbonRow(i18n::tr("preview.backdrop"));
        i32 backdrop = static_cast<i32>(options.backdrop);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##previewbackdrop", backdrop, kBackdropKeys))
            options.backdrop = static_cast<edit::PreviewBackdrop>(backdrop);
        ui::EndRibbonRows();

        ui::BeginRibbonRows(2,
                            RowLabelWidth(kRightKeys.data(), static_cast<i32>(kRightKeys.size())));
        ui::RibbonRow(i18n::tr("preview.tiling"));
        char tiling[16];
        std::snprintf(tiling, sizeof(tiling), "%ux", options.tiling);
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        if (ImGui::BeginCombo("##previewtiling", tiling)) {
            for (const u32 each : kPreviewTilings) {
                std::snprintf(tiling, sizeof(tiling), "%ux", each);
                if (ImGui::Selectable(tiling, each == options.tiling))
                    options.tiling = each;
            }
            ImGui::EndCombo();
        }
        Tip("preview.tiling.tip");
        ui::RibbonRow(i18n::tr("preview.view"));
        // The edited profile's family; the pane falls back to shaded when it
        // shows the other profile and the view is not that family's.
        const DebugViewFamily family =
            edit::PreviewFamilyOf(session ? session->DrawnProfile() : wem::ProfileId::Wc3Classic);
        const auto labelOf = [family](const PreviewView& item) {
            return i18n::tr(family == DebugViewFamily::Pbr ? item.pbrKey : item.legacyKey);
        };
        const char* current = labelOf(kPreviewViews[0]);
        for (const PreviewView& item : kPreviewViews)
            if (item.view == options.view && DebugViewInFamily(item.view, family))
                current = labelOf(item);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ImGui::BeginCombo("##previewview", current)) {
            for (const PreviewView& item : kPreviewViews) {
                if (!DebugViewInFamily(item.view, family))
                    continue;
                if (ImGui::Selectable(labelOf(item), item.view == options.view))
                    options.view = item.view;
            }
            ImGui::EndCombo();
        }
        // The legacy names outrun the combo, which stays the ribbon's width;
        // the full name is a hover away.
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", current);
        ui::EndRibbonRows();

        if (ui::RibbonButton("##previewanimate", ui::Icon::Play, i18n::tr("preview.animate"), true,
                             options.animate))
            options.animate = !options.animate;
        Tip("preview.animate.tip");
        ImGui::EndDisabled();
    });
}

// The scene clock is what every profile advances on — animation, particles,
// ribbons and corn-fx alike — so one pair of buttons covers every format,
// including one with no sequence list at all.
void Ribbon::BuildPlaybackGroup() {
    PlaybackController& playback = ctx_.app.Playback();
    ui::RibbonGroup(i18n::tr("ribbon.group.playback"), ui::Icon::Play, [&] {
        const bool paused = playback.IsPaused();
        if (ui::RibbonButton("##transport.toggle", paused ? ui::Icon::Play : ui::Icon::Pause,
                             i18n::tr(paused ? "toolbar.play" : "toolbar.pause"))) {
            // A posed model must come from the current buffer (§10).
            if (paused)
                ctx_.app.Edit().SyncIfStale();
            playback.SetPaused(!paused);
        }
        Tip(paused ? "toolbar.play.tip" : "toolbar.pause.tip");

        if (ui::RibbonButton("##transport.restart", ui::Icon::Restart, i18n::tr("toolbar.restart"))) {
            ctx_.app.Edit().SyncIfStale();
            playback.RestartPlayback();
        }
        Tip("toolbar.restart.tip");

        // Beside the transport because it is the rest of that control: an `.m3`
        // needs several plays at once plus the global loops it starts itself.
        if (const Sc2AnimationFiles* sc2 = ctx_.app.Features().Sc2(); sc2 && sc2->CanAttach()) {
            if (ui::RibbonButton("##animfiles", ui::Icon::Tracks, i18n::tr("toolbar.animfiles"), true,
                                 animationWindow_.IsOpen()))
                animationWindow_.SetOpen(!animationWindow_.IsOpen());
            Tip("toolbar.animfiles.tip");
        }

        // What runs beside the clock: the cloth's simulated shape, and Diablo
        // III's ragdoll, which a gameplay event starts and no model file
        // carries. Each where the model has one, and the cloth's while it is
        // off whatever the model, so it can always be put back.
        auto& settings = ctx_.app.Service().Settings();
        const renderer::model::Actor* focus = playback.FocusActor();
        const bool cloth = settings.ClothDeform();
        // A document's soft body is drawn by the same deform and is no cloth:
        // while it is on, the button is for a model that has one.
        const edit::EditSession* edited = ctx_.app.Edit().Session();
        const bool softOnly = edited != nullptr && edited->ModelIndex() < edited->Document().models.size() &&
                              edited->Document().models[edited->ModelIndex()].physics.cloths.empty();
        const bool showCloth = !cloth || (focus && !focus->render.deformStaging.empty() && !softOnly);
        D3Wardrobe* d3 = ctx_.app.Features().D3();
        const bool showRagdoll = d3 && d3->HasRagdoll();
        if (showCloth || showRagdoll) {
            static constexpr std::array<const char*, 2> kSimKeys = {"menu.debug.physics.deform",
                                                                    "menu.debug.physics.ragdoll"};
            const f32 w = ColumnWidth(kSimKeys.data(), static_cast<i32>(kSimKeys.size()));
            ui::BeginRibbonRows(3, 0.0f);
            if (showCloth && ui::RibbonSmallButton("##clothdeform", ui::Icon::Cloth,
                                                   i18n::tr("menu.debug.physics.deform"), true, cloth, w)) {
                settings.SetClothDeform(!cloth);
                ctx_.MarkSettingsDirty();
            }
            if (showRagdoll && ui::RibbonSmallButton("##ragdoll", ui::Icon::Ragdoll,
                                                     i18n::tr("menu.debug.physics.ragdoll"), true, d3->Ragdoll(), w))
                d3->SetRagdoll(!d3->Ragdoll());
            ui::EndRibbonRows();
        }
    });
}

// The camera is chosen in the viewport menu (View), so a model with no
// sequences has nothing to show here.
void Ribbon::BuildSceneGroup() {
    if (ctx_.app.Playback().SequenceNames().empty())
        return;
    ui::RibbonGroup(i18n::tr("ribbon.group.scene"), ui::Icon::Cube, [this] { BuildSceneRows(); });
}

void Ribbon::BuildSceneRows() {
    PlaybackController& playback = ctx_.app.Playback();
    const auto& seqs = playback.SequenceNames();
    if (seqs.empty())
        return;
    static constexpr std::array<const char*, 1> kRowKeys = {"toolbar.animation"};
    ui::BeginRibbonRows(1, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));
    const i32 sel = playback.ActiveSequence();
    ui::RibbonRow(i18n::tr("toolbar.animation"));
    ImGui::SetNextItemWidth(ui::kSequenceComboWidth);
    if (ImGui::BeginCombo("##animation", seqs[std::clamp(sel, 0, static_cast<i32>(seqs.size()) - 1)].c_str())) {
        for (i32 i = 0; i < static_cast<i32>(seqs.size()); ++i) {
            const bool isSel = (i == sel);
            ImGui::PushID(i);
            if (ImGui::Selectable(seqs[i].c_str(), isSel))
                playback.SelectSequence(i);
            ImGui::PopID();
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ui::EndRibbonRows();
}

void Ribbon::BuildLookGroup() {
    auto& settings = ctx_.app.Service().Settings();
    WowAppearance* wow = ctx_.app.Features().Wow();
    const bool hasSkins = wow && !wow->SkinNames().empty();
    static constexpr std::array<const char*, 3> kRowKeys = {"toolbar.team", "toolbar.lighting", "toolbar.skin"};

    ui::RibbonGroup(i18n::tr("ribbon.group.look"), ui::Icon::Person, [&] {
        ui::BeginRibbonRows(hasSkins ? 3 : 2, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));

        renderer::model::Actor* focus = ctx_.app.Playback().FocusActor();
        // Red when nothing is loaded, which is what a fresh actor wears.
        tools::Rgb8 team = tools::UnpackBgr(focus ? focus->teamColor : 0x000000FFu);
        ui::RibbonRow(i18n::tr("toolbar.team"));
        if (ui::ColorEditRgb8("##team", team, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel) && focus)
            focus->SetTeamColor(team.r, team.g, team.b);

        i32 lighting = static_cast<i32>(settings.GetLightingMode());
        ui::RibbonRow(i18n::tr("toolbar.lighting"));
        ImGui::SetNextItemWidth(ui::kLightingComboWidth);
        if (ui::KeyCombo("##lighting", lighting, kLightingKeys)) {
            settings.SetLightingMode(static_cast<LightingMode>(lighting));
            ctx_.MarkSettingsDirty();
        }

        if (hasSkins)
            BuildWowControls(*wow);

        ui::EndRibbonRows();

        // ---- Character customisation ----
        // A dozen options behind one button rather than a dozen combos: a character
        // offers skin, face, hair, beard, eyes and more, and no strip has room for
        // that.
        if (wow && !wow->CharacterOptions().empty()) {
            const auto options = wow->CharacterOptions();
            const bool openCustomize =
                ui::RibbonButton("##customizebtn", ui::Icon::Person, i18n::tr("toolbar.customize"));
            const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
            if (openCustomize)
                ImGui::OpenPopup("##customize");
            if (ShotHolds("##customize"))
                ImGui::OpenPopup("##customize", ImGuiPopupFlags_NoReopen);
            ui::SetNextPopupUnder(anchor);
            if (ImGui::BeginPopup("##customize")) {
                for (const auto& opt : options) {
                    if (opt.choiceCount == 0)
                        continue;
                    char label[128];
                    std::snprintf(label, sizeof(label), "%s##opt%u", opt.name.c_str(), opt.optionId);
                    i32 sel = static_cast<i32>(opt.selected);
                    ImGui::SetNextItemWidth(ui::kCustomizeSliderWidth);
                    // Mostly unnamed — a skin swatch has a colour, not a name — so
                    // the choices are numbered rather than labelled.
                    if (ImGui::SliderInt(label, &sel, 0, static_cast<i32>(opt.choiceCount) - 1))
                        wow->SetCharacterChoice(opt.optionId, static_cast<u32>(sel));
                }
                ImGui::EndPopup();
            }
        }
        if (wow)
            BuildWmoDoodadSets(*wow);
        BuildD3Equip();
        BuildWc3Look();
    });
}

// Warcraft III's own look: which pipeline draws it, which of the game's three
// art overlays its files resolve through, and the tileset its replaceable
// textures wear. For a Warcraft III model, as Skin is for a WoW one and Equip
// for a Diablo III one; with nothing open they are what the next file opens as.
void Ribbon::BuildWc3Look() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    const std::filesystem::path& path = state.modelPath;
    // Another game's model is drawn by its own profile and reads none of this.
    const bool foreign = !path.empty() && !state.edit &&
                         (IsModelKind(path, ModelKind::ForeignModel) || IsModelKind(path, ModelKind::D3Actor));
    if (foreign)
        return;
    const bool open = ui::RibbonButton("##wc3lookbtn", ui::Icon::Settings, i18n::tr("toolbar.wc3"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##wc3look");
    if (ShotHolds("##wc3look"))
        ImGui::OpenPopup("##wc3look", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.wc3.tip");
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##wc3look"))
        return;
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    // Both reload the file, which an edit session's buffer is not: there the
    // session's profile decides the pipeline.
    const bool editing = state.mode == ViewerMode::Edit;
    ImGui::BeginDisabled(editing);
    // "Reforged Graphics": the HD pipeline for every model.
    bool reforged = app.Loader().ForceHd();
    if (ImGui::MenuItem(i18n::tr("menu.view.reforged"), nullptr, &reforged)) {
        app.Loader().SetForceHd(reforged);
        ctx_.MarkSettingsDirty();
    }
    // Which of Warcraft III's three CASC overlays a read resolves through.
    // Separate from the render mode because 3.0.0 made them separate questions:
    // Reforged and Definitive are different files drawn the same way. "Follow
    // Render Mode" is the pre-3.0.0 behaviour (SD ⇒ Classic, HD ⇒ Reforged), and
    // a storage browse still overrides it per model.
    ImGui::SeparatorText(i18n::tr("menu.view.art_tier"));
    struct ArtTierChoice {
        const char* key;
        std::optional<Wc3ArtTier> tier;
    };
    static const ArtTierChoice kArtTiers[] = {
        {"menu.view.art_tier_auto", std::nullopt},
        {"menu.view.art_tier_classic", Wc3ArtTier::Classic},
        {"menu.view.art_tier_reforged", Wc3ArtTier::Reforged},
        {"menu.view.art_tier_definitive", Wc3ArtTier::Definitive},
    };
    const std::optional<Wc3ArtTier> tier = app.Service().Settings().GetArtTier();
    for (const ArtTierChoice& choice : kArtTiers)
        if (ImGui::MenuItem(i18n::tr(choice.key), nullptr, tier == choice.tier) && tier != choice.tier) {
            app.Loader().SetArtTier(choice.tier);
            ctx_.MarkSettingsDirty();
        }
    ImGui::EndDisabled();
    if (editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("toolbar.wc3.editing"));
    // The tileset reloads nothing, so it stays live while editing.
    if (ImGui::BeginMenu(i18n::tr("menu.view.tileset"))) {
        const i32 count = static_cast<i32>(io::Tileset::Count);
        const i32 current = static_cast<i32>(io::GetCurrentTileset());
        for (i32 i = 0; i < count; ++i)
            if (ImGui::MenuItem(io::TilesetName(static_cast<io::Tileset>(i)), nullptr, i == current)) {
                app.Service().Replaceables().SetTileset(static_cast<io::Tileset>(i));
                ctx_.MarkSettingsDirty();
            }
        ImGui::EndMenu();
    }
    ImGui::PopItemFlag();
    ImGui::EndPopup();
}

// A world map object's furniture comes in MODS sets that the placement turns
// on; set 0 is always there. Absent for every other model.
void Ribbon::BuildWmoDoodadSets(WowAppearance& wow) {
    const auto sets = wow.DoodadSets();
    if (sets.empty())
        return;
    const bool open = ui::RibbonButton("##doodadsbtn", ui::Icon::Cube, i18n::tr("toolbar.doodads"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##doodads");
    if (ShotHolds("##doodads"))
        ImGui::OpenPopup("##doodads", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.doodads.tip");
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##doodads")) {
        for (u32 i = 0; i < static_cast<u32>(sets.size()); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            bool on = sets[i].active;
            ImGui::BeginDisabled(i == 0);
            const std::string label = sets[i].name.empty() ? std::string("##set") : sets[i].name;
            if (ImGui::Checkbox(label.c_str(), &on))
                wow.SetDoodadSetActive(i, on);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
}

// A creature model leaves its skin blank for the game to fill; this is which
// fill. Absent for every other model, which is most of them.
void Ribbon::BuildWowControls(WowAppearance& wow) {
    const auto skins = wow.SkinNames();
    const u32 sel = wow.Skin() % static_cast<u32>(skins.size());
    ui::RibbonRow(i18n::tr("toolbar.skin"));
    ImGui::SetNextItemWidth(ui::kSkinComboWidth);
    if (ImGui::BeginCombo("##skin", skins[sel].c_str())) {
        for (u32 i = 0; i < static_cast<u32>(skins.size()); ++i) {
            const bool isSel = (i == sel);
            if (ImGui::Selectable(skins[i].c_str(), isSel))
                wow.SetSkin(i);
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
}

// The Diablo III half of the same idea, and the opposite problem: a `.m2`
// character leaves its geosets blank for the game to fill, while a `.app` ships
// every armour variant at once for the game to pick between. Absent for every
// model that is not a player character.
void Ribbon::BuildD3Equip() {
    D3Wardrobe* d3 = ctx_.app.Features().D3();
    if (!d3)
        return;
    const auto slots = d3->CharacterSlots();
    if (slots.empty())
        return;
    // The registry build starts as soon as a character is on screen, so it runs
    // while the user is still looking at the model and the popup usually opens
    // ready instead of onto its progress bar.
    d3->EnsureItemRegistry();
    const bool openEquip = ui::RibbonButton("##equipbtn", ui::Icon::Person, i18n::tr("toolbar.equip"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (openEquip)
        ImGui::OpenPopup("##d3equip");
    if (ShotHolds("##d3equip"))
        ImGui::OpenPopup("##d3equip", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.equip.tip");
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##d3equip")) {
        d3Equip_.Build(*d3, slots);
        ImGui::EndPopup();
    }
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
    // Materials plays the model (§2.2), and the animation it plays is chosen
    // as Preview chooses it; paired the same way, so it folds nothing before it.
    else if (ActiveWorkspace() == Workspace::Materials && !ctx_.app.Playback().SequenceNames().empty())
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
}

} // namespace whiteout::flakes

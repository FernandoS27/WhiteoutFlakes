#include "ui/ribbon.h"

#include "app/viewer_app.h"
#include "capture/export_window.h"
#include "color_pack.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_edits.h"
#include "edit/node_commands.h"
#include "edit/profile_edits.h"
#include "imgui_app_icon.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "progress_dialog.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/animation_manager.h"
#include "ui/animation_window.h"
#include "ui/curve_editor.h"
#include "ui/export_dialogs.h"
#include "ui/material_panel.h"
#include "ui/menu_bar.h"
#include "ui/mesh_overlay.h"
#include "ui/skin_overlay.h"
#include "ui/mesh_panel.h"
#include "ui/node_list_window.h"
#include "ui/node_overlay.h"
#include "ui/open_dialog.h"
#include "ui/profile_panel.h"
#include "ui/settings_window.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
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
};
constexpr std::array<WorkspaceTab, 7> kWorkspaces = {{
    {Workspace::Preview, ViewerMode::Preview, "##mode.preview", ui::Icon::Cube, "ribbon.mode.preview"},
    {Workspace::Nodes, ViewerMode::Edit, "##mode.nodes", ui::Icon::Nodes, "ribbon.mode.nodes"},
    // Between Nodes and Materials: the mesh wears the material, so picking a
    // mesh and then going to its material reads left to right.
    {Workspace::Mesh, ViewerMode::Edit, "##mode.mesh", ui::Icon::Mesh, "ribbon.mode.mesh"},
    // After Mesh and before Materials: the rig, the meshes, the binding of one
    // to the other, then how they look (EDIT_MODE_SKIN_DESIGN.md §2.1).
    {Workspace::Skin, ViewerMode::Edit, "##mode.skin", ui::Icon::Skin, "ribbon.mode.skin"},
    {Workspace::Materials, ViewerMode::Edit, "##mode.materials", ui::Icon::Material,
     "ribbon.mode.materials"},
    {Workspace::Animations, ViewerMode::Edit, "##mode.animations", ui::Icon::Animation,
     "ribbon.mode.animations"},
    // Last: which material set every other workspace edits, a choice about the
    // whole model.
    {Workspace::Profiles, ViewerMode::Edit, "##mode.profiles", ui::Icon::Profiles,
     "ribbon.mode.profiles"},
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


/// A ribbon button says what it does in two words; the tooltip is where the
/// sentence goes.
void Tip(const char* key) {
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr(key));
}

} // namespace

Ribbon::Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
               ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
               NodeOverlay& nodeOverlay, NodeListWindow& nodeList, MaterialPanel& materialPanel,
               AnimationManager& animationManager, CurveEditor& curveEditor, MeshPanel& meshPanel,
               MeshOverlay& meshOverlay, SkinOverlay& skinOverlay, ProfilePanel& profilePanel)
    : ctx_(ctx), menus_(menus), animationWindow_(animationWindow), openDialog_(openDialog),
      exportDialogs_(exportDialogs), exportWindow_(exportWindow), settings_(settings),
      nodeOverlay_(nodeOverlay), nodeList_(nodeList), materialPanel_(materialPanel),
      animationManager_(animationManager), curveEditor_(curveEditor), meshPanel_(meshPanel),
      meshOverlay_(meshOverlay), skinOverlay_(skinOverlay), profilePanel_(profilePanel) {}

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
            // No Transform (nothing here moves a vertex) and no Playback: the
            // clock is stopped, as in Nodes (EDIT_MODE_MESH_DESIGN.md §2.3).
            BuildMeshSelectionGroup();
            BuildMeshGroup();
        } else if (workspace == Workspace::Skin) {
            // Tool, Selection, Assign, Generate (EDIT_MODE_SKIN_DESIGN.md §2.3).
            // No Transform: the Pose tool's gizmo writes a preview and takes
            // its mode from the strip, not from a ribbon group.
            BuildSkinToolGroup();
            BuildSkinSelectionGroup();
            BuildSkinAssignGroup();
            BuildSkinGenerateGroup();
        } else if (workspace == Workspace::Materials) {
            // The model keeps playing in this workspace (§2.2), so the
            // transport stays.
            BuildLibraryGroup();
            BuildPreviewGroup();
            BuildPlaybackGroup();
        } else if (workspace == Workspace::Profiles) {
            // A set is judged the way it draws, so the model plays here too.
            BuildProfilesGroup();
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
// does. It wears the app's own icon out of the font atlas, and falls back to the
// drawn snowflake if that failed to bake.
void Ribbon::BuildRail() {
    if (ui::BeginRibbonRail()) {
        // Per frame, not cached: a rebuilt atlas moves the rectangle.
        ui::IconImage logo;
        logo.valid = ui::AppIconUV(&logo.uv0, &logo.uv1);
        if (logo.valid)
            logo.tex = ImGui::GetIO().Fonts->TexRef;

        const bool openFile = ui::RailTile("##file", ui::Icon::Logo, i18n::tr("menu.file"), logo);
        const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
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
            for (const WorkspaceTab& tab : kWorkspaces) {
                if (tab.needs == ViewerMode::Edit && mode != ViewerMode::Edit)
                    continue;
                if (ui::RailTab(tab.id, tab.icon, i18n::tr(tab.key), active == tab.workspace))
                    ctx_.app.Edit().SetWorkspace(tab.workspace);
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
        if (ui::RibbonButton("##open", ui::Icon::Open, i18n::tr("ribbon.open")))
            openDialog_.PickAndOpen();
        Tip("menu.file.open");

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
                ImGui::SetTooltip("%s", tip);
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
        Tip("menu.file.save_as");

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
            if (ui::RibbonButton("##editmodel", ui::Icon::Edit, i18n::tr("ribbon.edit"),
                                 caps.editable))
                app.Edit().Enter();
            Tip(caps.editable ? "ribbon.edit.tip" : caps.editRefusalKey);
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
        Tip("edit.undo.tip");
        if (ui::RibbonSmallButton("##redo", ui::Icon::Redo, i18n::tr("edit.redo"),
                                  session && session->CanRedo(), false, w)) {
            skinOverlay_.SettleLive();
            session->Redo();
        }
        Tip("edit.redo.tip");

        ui::EndRibbonRows();
    });
}

// ---- The Profiles workspace -------------------------------------------------

// Add is a menu of what the model does not carry, derived from the panel's
// source; Make Active and Delete act on the panel's row. A refusal is the
// tooltip, as Merge's is.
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
                    ctx_.app.Edit().AddProfile(profile, from);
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

// Four commands in a two-by-two block rather than four large buttons: they are
// a set, and a row of four would push the Transform group off the strip on a
// laptop. List and Delete are the large ones beside them.
void Ribbon::BuildSelectionGroup(bool withDelete) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Nodes, [&] {
        wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        ImGui::BeginDisabled(tree == nullptr);
        const f32 w = ui::kEditSelectButtonWidth;
        ui::BeginRibbonRows(2, 0.0f);
        ui::RibbonRow("");
        // Through edit::node_commands, which the wheel, the keys and the
        // viewport menu also run: "All" has to mean the same selectable set in
        // all four once a node can be hidden or frozen
        // (EDIT_MODE_WHEEL_PLAN.md §5).
        if (ImGui::Button(i18n::tr("edit.select_all"), ImVec2(w, 0.0f)) && tree)
            edit::SelectAll(*tree, session->View(), session->Selection());
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("edit.select_invert"), ImVec2(w, 0.0f)) && tree)
            edit::SelectInverse(*tree, session->View(), session->Selection());
        ui::RibbonRow("");
        if (ImGui::Button(i18n::tr("edit.select_none"), ImVec2(w, 0.0f)) && session)
            edit::SelectNone(session->Selection());
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("edit.select_subtree"), ImVec2(w, 0.0f)) && tree)
            edit::SelectSubtree(*tree, session->View(), session->Selection());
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
        Tip("edit.select_list.tip");

        // Beside the commands that make a selection, because it acts on all of
        // it; the Del key does the same through ViewerUI::HandleShortcuts.
        if (withDelete) {
            if (ui::RibbonButton("##delete", ui::Icon::Delete, i18n::tr("edit.delete"),
                                 session && !session->Selection().Empty(), false))
                session->RemoveSelected();
            Tip("edit.delete.tip");
        }
        ImGui::EndDisabled();
    });
}

// The Mesh workspace's selection (EDIT_MODE_MESH_DESIGN.md §2.3): the Nodes
// group's look over meshes, with By Material in place of Subtree and no List —
// the list is the panel's — and no Delete, which was not asked for (§13).
void Ribbon::BuildMeshSelectionGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Mesh, [&] {
        const wem::Model* model =
            session ? &session->Document().models[session->ModelIndex()] : nullptr;
        const u32 count = model ? static_cast<u32>(model->meshes.size()) : 0u;
        ImGui::BeginDisabled(model == nullptr);
        const f32 w = ui::kEditSelectButtonWidth;
        ui::BeginRibbonRows(2, 0.0f);
        ui::RibbonRow("");
        if (ImGui::Button(i18n::tr("edit.select_all"), ImVec2(w, 0.0f)) && model) {
            std::vector<u32> all(count);
            for (u32 i = 0; i < count; ++i)
                all[i] = i;
            session->MeshPicks().SetAll(all);
        }
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("edit.select_invert"), ImVec2(w, 0.0f)) && model)
            session->MeshPicks().Invert(count);
        ui::RibbonRow("");
        if (ImGui::Button(i18n::tr("edit.select_none"), ImVec2(w, 0.0f)) && session)
            session->MeshPicks().Clear();
        ImGui::SameLine();
        // 3ds Max's Select By Material: every mesh wearing the primary's.
        const u32 primary = session ? session->MeshPicks().Primary() : wem::kInvalidIndex;
        const bool byMaterial = model && primary < count && !model->meshes[primary].sections.empty();
        ImGui::BeginDisabled(!byMaterial);
        if (ImGui::Button(i18n::tr("edit.mesh.select_by_material"), ImVec2(w, 0.0f)) && byMaterial) {
            const u32 slot = model->meshes[primary].sections.front().materialSlot;
            std::vector<u32> wearing;
            for (u32 i = 0; i < count; ++i)
                if (!model->meshes[i].sections.empty() &&
                    model->meshes[i].sections.front().materialSlot == slot)
                    wearing.push_back(i);
            session->MeshPicks().SetAll(wearing);
            session->MeshPicks().Add(primary);
        }
        ImGui::EndDisabled();
        Tip("edit.mesh.select_by_material.tip");
        ui::EndRibbonRows();
        ImGui::EndDisabled();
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
    });
}

// ---------------------------------------------------------------------------
// The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §2.3)
//
// Every group is built here from the start and every command is disabled until
// the phase that gives it something to do: a workspace whose ribbon grows a
// button at a time is one nobody can learn, and a disabled button with its
// reason in the tooltip says what the workspace will do.
// ---------------------------------------------------------------------------

/// One row of the Skin workspace's small buttons, laid out side by side. The
/// separator goes BETWEEN them: a trailing `SameLine` would keep the next row
/// on this one.
void SkinButtonRow(std::initializer_list<const char*> keys, f32 width) {
    bool first = true;
    for (const char* key : keys) {
        if (!first)
            ImGui::SameLine();
        first = false;
        ImGui::Button(i18n::tr(key), ImVec2(width, 0.0f));
    }
}

/// One command of the Selection group: its own enabled state, since the group
/// holds both the commands a phase has built and the ones it has not.
struct SkinCommand {
    const char* key;
    bool enabled;
    void (SkinOverlay::*run)();
};

void SkinCommandRow(std::initializer_list<SkinCommand> row, f32 width, SkinOverlay& overlay) {
    bool first = true;
    for (const SkinCommand& command : row) {
        if (!first)
            ImGui::SameLine();
        first = false;
        ImGui::BeginDisabled(!command.enabled);
        if (ImGui::Button(i18n::tr(command.key), ImVec2(width, 0.0f)) && command.run)
            (overlay.*command.run)();
        ImGui::EndDisabled();
    }
}

/// One button of the Assign group: the operation it runs, asked of `CanRun`
/// for its enabled state and for the reason its tooltip prints. A command that
/// would change nothing is disabled WITH the reason, never greyed in silence
/// (EDIT_MODE_SKIN_DESIGN.md §2.3).
void SkinOpButton(const char* key, const edit::SkinOpRequest& request, f32 width,
                  SkinOverlay& overlay) {
    const edit::SkinCommandCheck check = overlay.CanRun(request);
    ImGui::BeginDisabled(!check.ok());
    if (ImGui::Button(i18n::tr(key), ImVec2(width, 0.0f)))
        overlay.RunCommand(request);
    ImGui::EndDisabled();
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    if (check.ok())
        ImGui::SetTooltip(i18n::tr("skin.assign.scope"), check.points);
    else
        ImGui::SetTooltip("%s", i18n::tr(edit::SkinRefusalKey(check.refusal)));
}

void Ribbon::BuildSkinToolGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.tool"), ui::Icon::Skin, [&] {
        struct Tool {
            const char* id;
            ui::Icon icon;
            const char* key;
            const char* tip;
            edit::SkinTool tool;
            bool built;
        };
        static constexpr std::array<Tool, 4> kTools = {{
            {"##skin.tool.select", ui::Icon::Pointer, "skin.tool.select", "skin.tool.select.tip",
             edit::SkinTool::Select, true},
            {"##skin.tool.paint", ui::Icon::Paint, "skin.tool.paint", "skin.tool.paint.tip",
             edit::SkinTool::Paint, true},
            {"##skin.tool.envelope", ui::Icon::Envelope, "skin.tool.envelopes",
             "skin.tool.envelopes.tip", edit::SkinTool::Envelopes, true},
            {"##skin.tool.pose", ui::Icon::Pose, "skin.tool.pose", "skin.tool.pose.tip",
             edit::SkinTool::Pose, true},
        }};
        for (const Tool& tool : kTools) {
            const bool lit = session && session->SkinTools().tool == tool.tool;
            if (ui::RibbonButton(tool.id, tool.icon, i18n::tr(tool.key),
                                 /*enabled=*/session != nullptr && tool.built, lit) &&
                session)
                session->SkinTools().tool = tool.tool;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr(tool.tip));
        }
    });
}

void Ribbon::BuildSkinSelectionGroup() {
    static constexpr std::array<const char*, 4> kKeys = {"edit.select_all", "edit.select_none",
                                                         "edit.select_invert", "skin.select.grow"};
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);
        ui::RibbonRow(i18n::tr("skin.select.mode"));
        i32 mode = session ? static_cast<i32>(session->SkinView().mode) : 0;
        ImGui::SetNextItemWidth(w * 2.0f);
        const char* modes[] = {i18n::tr("skin.select.point"), i18n::tr("skin.select.face"),
                               i18n::tr("skin.select.island"), i18n::tr("skin.select.mesh")};
        ImGui::BeginDisabled(!session);
        if (ImGui::Combo("##skin.select.mode", &mode, modes, IM_ARRAYSIZE(modes)) && session)
            session->SkinView().mode = static_cast<u8>(mode);
        ImGui::EndDisabled();
        // Grow and Shrink need something to grow from; By Bone needs a bone.
        const bool any = session && !session->SkinPicks().Empty();
        const bool bone = session && session->PrimaryBone() != wem::kInvalidNode;
        ui::RibbonRow("");
        SkinCommandRow({{"edit.select_all", session != nullptr, &SkinOverlay::SelectAll},
                        {"edit.select_none", any, &SkinOverlay::SelectNone},
                        {"edit.select_invert", session != nullptr, &SkinOverlay::SelectInvert},
                        {"skin.select.grow", any, &SkinOverlay::Grow}},
                       w, skinOverlay_);
        ui::RibbonRow("");
        SkinCommandRow({{"skin.select.shrink", any, &SkinOverlay::Shrink},
                        {"skin.select.bybone", bone, &SkinOverlay::SelectByBone},
                        {"skin.select.mirror", any, &SkinOverlay::SelectMirror}},
                       w, skinOverlay_);
        ImGui::SameLine();
        BuildSkinSets(w);
        ui::EndRibbonRows();
    });
}

void Ribbon::BuildSkinAssignGroup() {
    static constexpr std::array<const char*, 4> kKeys = {"skin.assign.add", "skin.assign.remove",
                                                         "skin.assign.normalize",
                                                         "skin.assign.limit"};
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

        const edit::SkinOpRequest rigid = of(edit::SkinOp::Rigid);
        const edit::SkinCommandCheck can = skinOverlay_.CanRun(rigid);
        if (ui::RibbonButton("##skin.rigid", ui::Icon::Rigid, i18n::tr("skin.assign.rigid"),
                             can.ok(), false))
            skinOverlay_.RunCommand(rigid);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", can.ok() ? i18n::tr("skin.assign.rigid.tip")
                                             : i18n::tr(edit::SkinRefusalKey(can.refusal)));
        }

        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);
        ui::RibbonRow(i18n::tr("skin.assign.amount"));
        ImGui::SetNextItemWidth(w);
        // What Add Bone gives the primary bone on each point it writes. It is
        // one number rather than a dialog because §5.3's weight table is where
        // a weight is typed exactly; this is the ribbon's quick share.
        ImGui::SliderFloat("##skin.assign.amount", &skinAmount_, 0.0f, 1.0f, "%.2f");
        ImGui::SameLine();
        SkinOpButton("skin.assign.add", of(edit::SkinOp::Set, skinAmount_), w, skinOverlay_);
        ImGui::SameLine();
        SkinOpButton("skin.assign.remove", of(edit::SkinOp::Remove), w, skinOverlay_);

        ui::RibbonRow("");
        SkinOpButton("skin.assign.normalize", of(edit::SkinOp::Normalize), w, skinOverlay_);
        ImGui::SameLine();
        // §8.1's prune threshold, which the generators use as well.
        SkinOpButton("skin.assign.prune", of(edit::SkinOp::Prune, 0.01f), w, skinOverlay_);
        ImGui::SameLine();
        SkinOpButton("skin.assign.limit", of(edit::SkinOp::Limit), w, skinOverlay_);
        ImGui::SameLine();
        SkinOpButton("skin.assign.unify", of(edit::SkinOp::Unify), w, skinOverlay_);

        ui::RibbonRow("");
        BuildSkinReplace(w);
        ImGui::SameLine();
        // Soften blends the selected band from the primary bone to the one that
        // holds the far side of it. It finds that bone itself (§9.4), and is
        // refused rather than guessing when it cannot.
        const u32 partner = skinOverlay_.SoftenPartner();
        ImGui::BeginDisabled(partner == edit::wem::kInvalidNode);
        if (ImGui::Button(i18n::tr("skin.assign.soften"), ImVec2(w, 0.0f)))
            skinOverlay_.SoftenJoint();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            const edit::EditSession* soften = ctx_.app.Edit().Session();
            if (partner != edit::wem::kInvalidNode && soften) {
                ImGui::SetTooltip(i18n::tr("skin.assign.soften.tip"),
                                  soften->Document()
                                      .models[soften->ModelIndex()]
                                      .nodes.nodes[partner]
                                      .name.c_str());
            } else {
                ImGui::SetTooltip("%s", i18n::tr("skin.assign.soften.none"));
            }
        }
        ImGui::SameLine();
        SkinOpButton("skin.assign.lock", of(edit::SkinOp::Lock), w, skinOverlay_);
        ImGui::SameLine();
        SkinOpButton("skin.assign.unlock", of(edit::SkinOp::Unlock), w, skinOverlay_);
        ui::EndRibbonRows();
    });
}

/// Replace Bone needs a SECOND bone, so the button opens the list rather than
/// guessing one. The list is the model's Bone nodes, which is what §6.4 says
/// new weight may land on.
void Ribbon::BuildSkinReplace(f32 width) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const bool enabled = session && session->PrimaryBone() != wem::kInvalidNode &&
                         !session->SkinPicks().Empty();
    ImGui::BeginDisabled(!enabled);
    if (ImGui::Button(i18n::tr("skin.assign.replace"), ImVec2(width, 0.0f)))
        ImGui::OpenPopup("##skin.replace.to");
    ImGui::EndDisabled();
    if (!session || !ImGui::BeginPopup("##skin.replace.to"))
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    ImGui::TextDisabled("%s", i18n::tr("skin.assign.replace.to"));
    ImGui::Separator();
    for (u32 n = 0; n < model.nodes.nodes.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        if (node.kind != wem::NodeKind::Bone || n == session->PrimaryBone())
            continue;
        edit::SkinOpRequest request;
        request.op = edit::SkinOp::Replace;
        request.bone = session->PrimaryBone();
        request.target = n;
        const edit::SkinCommandCheck check = skinOverlay_.CanRun(request);
        ImGui::BeginDisabled(!check.ok());
        if (ImGui::MenuItem(node.name.c_str())) {
            skinOverlay_.RunCommand(request);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
    }
    ImGui::EndPopup();
}

/// Sets ▾: the saved selections (§3.7). A click selects one, Shift adds it and
/// Ctrl takes it away; Save As, Rename and Delete sit at the foot.
void Ribbon::BuildSkinSets(f32 width) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ImGui::BeginDisabled(session == nullptr);
    if (ImGui::Button(i18n::tr("skin.select.sets"), ImVec2(width, 0.0f)))
        ImGui::OpenPopup("##skin.sets");
    ImGui::EndDisabled();
    if (!session || !ImGui::BeginPopup("##skin.sets"))
        return;

    const std::vector<std::string> sets = skinOverlay_.SelectionSets();
    if (sets.empty())
        ImGui::TextDisabled("%s", i18n::tr("skin.sets.none"));
    for (const std::string& name : sets) {
        if (ImGui::MenuItem(name.c_str())) {
            const ImGuiIO& io = ImGui::GetIO();
            skinOverlay_.RecallSet(name, io.KeyShift   ? SkinOverlay::SetAction::Add
                                         : io.KeyCtrl ? SkinOverlay::SetAction::Subtract
                                                      : SkinOverlay::SetAction::Replace);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("skin.sets.recall.tip"));
    }
    ImGui::Separator();

    ImGui::BeginDisabled(session->SkinPicks().Empty());
    ImGui::SetNextItemWidth(width * 3.0f);
    ImGui::InputTextWithHint("##skin.sets.name", i18n::tr("skin.sets.name"), skinSetName_,
                             sizeof(skinSetName_));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("skin.sets.save")) && skinSetName_[0] != '\0') {
        skinOverlay_.SaveSet(skinSetName_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();

    // A rename onto a name another set has would make the two one.
    const bool nameTaken =
        std::find(sets.begin(), sets.end(), std::string(skinSetName_)) != sets.end();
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

void Ribbon::BuildSkinGenerateGroup() {
    static constexpr std::array<const char*, 4> kKeys = {"skin.generate.mirror",
                                                         "skin.generate.copy",
                                                         "skin.generate.paste",
                                                         "skin.generate.transfer"};
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.generate"), ui::Icon::Auto, [&] {
        // Every method of §8 in one menu. Heat and the voxel geodesic take
        // seconds, so they go to a task with Cancel and write when it ends.
        if (ui::RibbonButton("##skin.auto", ui::Icon::Auto, i18n::tr("skin.generate.auto"),
                             session != nullptr, false))
            ImGui::OpenPopup("##skin.auto.method");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("skin.generate.auto.tip"));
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
                skinOverlay_.ApplyEnvelopeWeights();
            if (ImGui::MenuItem(i18n::tr("skin.generate.rigidisland")))
                skinOverlay_.RigidPerIsland(skinSplitIslands_);
            ImGui::Checkbox(i18n::tr("skin.generate.splitislands"), &skinSplitIslands_);
            ImGui::EndPopup();
        }
        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        const bool picked = session && !session->SkinPicks().Empty();
        const bool copied = skinOverlay_.HasClipboard();
        ui::BeginRibbonRows(2, 0.0f);
        ui::RibbonRow("");
        SkinCommandRow({{"skin.generate.mirror", session != nullptr, &SkinOverlay::MirrorWeights},
                        {"skin.generate.copy", picked, &SkinOverlay::CopyWeights},
                        {"skin.generate.paste", picked && copied, &SkinOverlay::PasteWeights}},
                       w, skinOverlay_);
        ui::RibbonRow("");
        SkinCommandRow({{"skin.generate.pastenearest", picked && copied,
                         &SkinOverlay::PasteNearestWeights},
                        {"skin.generate.tolods", session != nullptr,
                         &SkinOverlay::TransferToLods}},
                       w, skinOverlay_);
        // New Part is SK3's and is not part of that disabled run: it arms the
        // next click rather than running now, and stays lit while it waits
        // (§9.2).
        ImGui::SameLine();
        const bool armed = skinOverlay_.NewPartArmed();
        ImGui::BeginDisabled(!session || session->SkinPicks().Empty());
        if (armed)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(i18n::tr("skin.generate.newpart"), ImVec2(w, 0.0f))) {
            if (armed)
                skinOverlay_.CancelNewPart();
            else
                skinOverlay_.ArmNewPart();
        }
        if (armed)
            ImGui::PopStyleColor();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(armed ? "skin.generate.newpart.armed"
                                                   : "skin.generate.newpart.tip"));
        ui::EndRibbonRows();
    });
}

// Link is a mode — the parent is the next node clicked in the view — so its
// button stays lit while the view waits for that click. Unlink needs no answer
// and acts at once.
void Ribbon::BuildHierarchyGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 2> kKeys = {"edit.link", "edit.unlink"};
    ui::RibbonGroup(i18n::tr("ribbon.group.hierarchy"), ui::Icon::Link, [&] {
        const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        const bool any = tree && !session->Selection().Empty();
        // Only a node with a parent has one to lose.
        bool attached = false;
        if (any)
            for (const u32 node : session->Selection().Nodes())
                attached |= tree->nodes[node].parent != wem::kInvalidNode;

        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(2, 0.0f);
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
        ui::EndRibbonRows();
    });
}

void Ribbon::BuildTransformGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 2> kSpaceRowKeys = {"edit.space", "edit.snap"};
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        ImGui::BeginDisabled(session == nullptr);
        edit::TransformOptions fallback;
        edit::TransformOptions& opts = session ? session->Gizmo() : fallback;
        // Scale belongs to Animations alone: Nodes has no rest scale to write
        // (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
        const bool animating = ActiveWorkspace() == Workspace::Animations;
        if (!animating && (opts.tool == edit::TransformTool::Scale ||
                           opts.tool == edit::TransformTool::Chain))
            opts.tool = edit::TransformTool::Move;

        if (ui::RibbonButton("##move", ui::Icon::Move, i18n::tr("edit.move"), true,
                             opts.tool == edit::TransformTool::Move))
            opts.tool = edit::TransformTool::Move;
        if (ui::RibbonButton("##rotate", ui::Icon::Rotate, i18n::tr("edit.rotate"), true,
                             opts.tool == edit::TransformTool::Rotate))
            opts.tool = edit::TransformTool::Rotate;
        if (animating && ui::RibbonButton("##scale", ui::Icon::Scale, i18n::tr("edit.scale"), true,
                                          opts.tool == edit::TransformTool::Scale))
            opts.tool = edit::TransformTool::Scale;
        // §10.6: a fourth tool, not a modifier — no gizmo, and the marker is
        // what is dragged. Animations only, as Scale is: it writes keys.
        if (animating && ui::RibbonButton("##chain", ui::Icon::Link, i18n::tr("edit.chain"), true,
                                          opts.tool == edit::TransformTool::Chain))
            opts.tool = edit::TransformTool::Chain;

        ui::BeginRibbonRows(
            2, RowLabelWidth(kSpaceRowKeys.data(), static_cast<i32>(kSpaceRowKeys.size())));
        static constexpr std::array<const char*, 3> kSpaceKeys = {
            "edit.space.local", "edit.space.parent", "edit.space.world"};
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
            ImGui::SetTooltip("%s", i18n::tr(library.newRefusalKey
                                                 ? library.newRefusalKey
                                                 : (textures ? "tex.new.tip" : "mat.new.tip")));
        if (pressedNew) {
            // A texture comes from somewhere, so its New is the three places
            // it can come from (§5.1); a material's is one click.
            if (textures)
                ImGui::OpenPopup("##texturenew");
            else
                materialPanel_.NewMaterial();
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
        Tip(textures ? "tex.delete.tip" : "mat.delete.tip");
        ui::EndRibbonRows();

        const f32 w2 = ColumnWidth(renameKeys, 2);
        ui::BeginRibbonRows(2, 0.0f);
        if (ui::RibbonSmallButton("##librename", ui::Icon::File, i18n::tr(renameKeys[0]),
                                  library.canRename, false, w2))
            materialPanel_.BeginRename();
        Tip(textures ? "tex.rename.tip" : "mat.rename.tip");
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
    });
}

// The camera is chosen in the viewport menu (View), so a model with no
// sequences has nothing to show here.
void Ribbon::BuildSceneGroup() {
    PlaybackController& playback = ctx_.app.Playback();
    const auto& seqs = playback.SequenceNames();
    if (seqs.empty())
        return;
    static constexpr std::array<const char*, 1> kRowKeys = {"toolbar.animation"};

    ui::RibbonGroup(i18n::tr("ribbon.group.scene"), ui::Icon::Cube, [&] {
        ui::BeginRibbonRows(1, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));
        const i32 sel = playback.ActiveSequence();
        ui::RibbonRow(i18n::tr("toolbar.animation"));
        ImGui::SetNextItemWidth(ui::kSequenceComboWidth);
        if (ImGui::BeginCombo("##animation",
                              seqs[std::clamp(sel, 0, static_cast<i32>(seqs.size()) - 1)].c_str())) {
            for (i32 i = 0; i < static_cast<i32>(seqs.size()); ++i) {
                const bool isSel = (i == sel);
                if (ImGui::Selectable(seqs[i].c_str(), isSel))
                    playback.SelectSequence(i);
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ui::EndRibbonRows();
    });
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
        BuildD3Equip();
    });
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
    ui::RibbonGroup(i18n::tr("ribbon.group.tools"), ui::Icon::Settings, [&] {
        const bool explorerOpen = ctx_.app.Explorer().IsOpen();
        if (ui::RibbonButton("##explorer", ui::Icon::Storage, i18n::tr("ribbon.explorer"), true, explorerOpen))
            ctx_.app.Explorer().SetOpen(!explorerOpen);
        Tip("menu.tools.storage_explorer");

        if (ui::RibbonButton("##settingsbtn", ui::Icon::Settings, i18n::tr("menu.settings")))
            settings_.Open();

        // Manage Animations, in every Edit Mode workspace: an animation can be
        // made from anywhere, and it is edited in Animations (§7.1).
        if (Mode() == ViewerMode::Edit) {
            if (ui::RibbonButton("##animationsbtn", ui::Icon::Animation, i18n::tr("ribbon.animations"),
                                 true, animationManager_.IsOpen())) {
                if (animationManager_.IsOpen())
                    animationManager_.Close();
                else
                    animationManager_.Open();
            }
            Tip("ribbon.animations.tip");
            // Beside it for the same reason: the extents are the whole model's,
            // and an edit in any workspace can move them. Save As and Export
            // run it on their own before they write.
            if (ui::RibbonButton("##extentsbtn", ui::Icon::Extents, i18n::tr("ribbon.extents")))
                ctx_.app.Edit().RecomputeExtents();
            Tip("ribbon.extents.tip");
            // The Curve Editor, in the workspace whose curves it edits
            // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §3.1).
            if (ActiveWorkspace() == Workspace::Animations) {
                if (ui::RibbonButton("##curveeditorbtn", ui::Icon::Curve, i18n::tr("ribbon.curve_editor")))
                    curveEditor_.OpenTool();
                Tip("ribbon.curve_editor.tip");
            }
        }
    });
}

} // namespace whiteout::flakes

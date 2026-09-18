#include "ui/ribbon.h"

#include "app/viewer_app.h"
#include "capture/export_window.h"
#include "color_pack.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_app_icon.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "progress_dialog.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/animation_window.h"
#include "ui/export_dialogs.h"
#include "ui/menu_bar.h"
#include "ui/node_list_window.h"
#include "ui/node_overlay.h"
#include "ui/open_dialog.h"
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

constexpr std::array<const char*, 3> kLightingKeys = {"lighting.ingame", "lighting.glue", "lighting.dynamic"};

/// The rail's tabs, in order, with the mode each one needs.
///
/// Preview mode shows the tile alone — a document with one workspace has
/// nothing to choose between, which is what "the tabs appear in Edit Mode"
/// means in terms of the widget. A later workspace (Geometry, Materials,
/// Animation, Looks) is a row here and a case in BuildBody.
struct WorkspaceTab {
    Workspace workspace;
    ViewerMode needs; ///< The lowest mode this tab is offered in.
    const char* id;
    ui::Icon icon;
    const char* key;
};
constexpr std::array<WorkspaceTab, 2> kWorkspaces = {{
    {Workspace::Preview, ViewerMode::Preview, "##mode.preview", ui::Icon::Cube, "ribbon.mode.preview"},
    {Workspace::Nodes, ViewerMode::Edit, "##mode.nodes", ui::Icon::Nodes, "ribbon.mode.nodes"},
}};


/// A ribbon button says what it does in two words; the tooltip is where the
/// sentence goes.
void Tip(const char* key) {
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr(key));
}

} // namespace

Ribbon::Ribbon(UiContext& ctx, MenuBar& menus, AnimationWindow& animationWindow, OpenDialog& openDialog,
               ExportDialogs& exportDialogs, ExportWindow& exportWindow, SettingsWindow& settings,
               NodeOverlay& nodeOverlay, NodeListWindow& nodeList)
    : ctx_(ctx), menus_(menus), animationWindow_(animationWindow), openDialog_(openDialog),
      exportDialogs_(exportDialogs), exportWindow_(exportWindow), settings_(settings),
      nodeOverlay_(nodeOverlay), nodeList_(nodeList) {}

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
        if (ActiveWorkspace() == Workspace::Nodes) {
            BuildSelectionGroup();
            BuildHierarchyGroup();
            BuildTransformGroup();
            BuildDisplayGroup();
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
// and most of that width was spent saying the same thing four times.
void Ribbon::BuildDocumentGroup() {
    ViewerApp& app = ctx_.app;
    static constexpr std::array<const char*, 3> kCommandKeys = {"ribbon.save", "ribbon.export",
                                                                "ribbon.frames"};
    ui::RibbonGroup(i18n::tr("ribbon.group.document"), ui::Icon::Open, [&] {
        if (ui::RibbonButton("##open", ui::Icon::Open, i18n::tr("ribbon.open")))
            openDialog_.PickAndOpen();
        Tip("menu.file.open");

        const ModelCapabilities caps = app.Exports().Capabilities();
        const f32 w = ColumnWidth(kCommandKeys.data(), static_cast<i32>(kCommandKeys.size()));
        ui::BeginRibbonRows(3, 0.0f);

        // Save As writes a model back in its own format: MDX/MDL, a `.m3` through
        // the M3 writer, or an effect copied verbatim. A `.m2` has no writer, so the
        // button greys out rather than opening a dialog that can only fail at the
        // end — and it asks the SOURCE, because a `.wem` opened as any of these is
        // that model.
        if (ui::RibbonSmallButton("##saveas", ui::Icon::Save, i18n::tr("ribbon.save"),
                                  caps.saveAsMdx || caps.saveM3, false, w))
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
            // A model that IS Warcraft III uses Save As, which does not have to
            // derive a material set it already carries; the M3 row is the same one
            // game over.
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
    ui::RibbonGroup(i18n::tr("ribbon.group.edit"), ui::Icon::Nodes, [&] {
        if (Mode() != ViewerMode::Edit) {
            // Greyed out with no reason is the support question this avoids: the
            // tooltip says WHICH of §1.1's three conditions failed.
            const ModelCapabilities caps = app.Exports().Capabilities();
            if (ui::RibbonButton("##editmodel", ui::Icon::Nodes, i18n::tr("ribbon.edit"),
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
                                  session && session->CanUndo(), false, w))
            session->Undo();
        Tip("edit.undo.tip");
        if (ui::RibbonSmallButton("##redo", ui::Icon::Redo, i18n::tr("edit.redo"),
                                  session && session->CanRedo(), false, w))
            session->Redo();
        Tip("edit.redo.tip");

        ui::EndRibbonRows();
    });
}

// ---- The Nodes workspace ----------------------------------------------------

// Four commands in a two-by-two block rather than four large buttons: they are
// a set, and a row of four would push the Transform group off the strip on a
// laptop. List and Delete are the large ones beside them.
void Ribbon::BuildSelectionGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Nodes, [&] {
        wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        ImGui::BeginDisabled(tree == nullptr);
        const f32 w = ui::kEditSelectButtonWidth;
        ui::BeginRibbonRows(2, 0.0f);
        ui::RibbonRow("");
        if (ImGui::Button(i18n::tr("edit.select_all"), ImVec2(w, 0.0f)) && tree) {
            std::vector<u32> all(tree->size());
            for (u32 i = 0; i < tree->size(); ++i)
                all[i] = i;
            session->Selection().SetAll(all);
        }
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("edit.select_invert"), ImVec2(w, 0.0f)) && tree)
            session->Selection().Invert(tree->size());
        ui::RibbonRow("");
        if (ImGui::Button(i18n::tr("edit.select_none"), ImVec2(w, 0.0f)) && session)
            session->Selection().Clear();
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("edit.select_subtree"), ImVec2(w, 0.0f)) && tree) {
            std::vector<u32> under;
            for (const u32 root : session->Selection().Nodes())
                for (const u32 node : tree->subtree(root))
                    under.push_back(node);
            session->Selection().AddAll(under);
        }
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
        if (ui::RibbonButton("##delete", ui::Icon::Delete, i18n::tr("edit.delete"),
                             session && !session->Selection().Empty(), false))
            session->RemoveSelected();
        Tip("edit.delete.tip");
        ImGui::EndDisabled();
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

        if (ui::RibbonButton("##move", ui::Icon::Move, i18n::tr("edit.move"), true,
                             opts.tool == edit::TransformTool::Move))
            opts.tool = edit::TransformTool::Move;
        if (ui::RibbonButton("##rotate", ui::Icon::Rotate, i18n::tr("edit.rotate"), true,
                             opts.tool == edit::TransformTool::Rotate))
            opts.tool = edit::TransformTool::Rotate;

        ui::BeginRibbonRows(
            2, RowLabelWidth(kSpaceRowKeys.data(), static_cast<i32>(kSpaceRowKeys.size())));
        static constexpr std::array<const char*, 3> kSpaceKeys = {
            "edit.space.local", "edit.space.parent", "edit.space.world"};
        i32 space = static_cast<i32>(opts.space);
        ui::RibbonRow(i18n::tr("edit.space"));
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##editspace", space, kSpaceKeys))
            opts.space = static_cast<edit::TransformSpace>(space);

        // One row for both snaps: which one is live follows the tool, so a
        // second row would sit disabled half the time for no information.
        const bool rotating = opts.tool == edit::TransformTool::Rotate;
        ui::RibbonRow(i18n::tr("edit.snap"));
        bool on = rotating ? opts.snapRotate : opts.snapTranslate;
        if (ImGui::Checkbox("##editsnap", &on))
            (rotating ? opts.snapRotate : opts.snapTranslate) = on;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        f32 step = rotating ? opts.rotateStepDeg : opts.translateStep;
        if (ImGui::DragFloat("##editsnapstep", &step, rotating ? 1.0f : 0.25f, 0.0f, 0.0f,
                             rotating ? "%.0f deg" : "%.2f")) {
            step = std::max(step, rotating ? 1.0f : 0.01f);
            (rotating ? opts.rotateStepDeg : opts.translateStep) = step;
        }
        ui::EndRibbonRows();
        ImGui::EndDisabled();
    });
}

void Ribbon::BuildDisplayGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.display"), ui::Icon::Cube, [&] {
        ImGui::BeginDisabled(session == nullptr);
        edit::NodeViewOptions fallback;
        edit::NodeViewOptions& view = session ? session->View() : fallback;
        // The kind filters gate hover, marquee and drag alike, which is the
        // point of hiding a family.
        struct Toggle {
            const char* key;
            bool* value;
        };
        // Four columns, three rows: ten toggles do not fit three by three, and a
        // fourth ROW would run into the group captions.
        const Toggle toggles[] = {
            {"edit.show.bones", &view.showBones},
            {"edit.show.helpers", &view.showHelpers},
            {"edit.show.attachments", &view.showAttachments},
            {"edit.show.lights", &view.showLights},
            {"edit.show.cameras", &view.showCameras},
            {"edit.show.emitters", &view.showEmitters},
            {"edit.show.events", &view.showEvents},
            {"edit.show.collision", &view.showCollision},
            {"edit.show.labels", &view.showLabels},
            // Last because it is not a kind: it is what the depth buffer is
            // allowed to do to the ones above it.
            {"edit.show.xray", &view.xray},
        };
        ui::BeginRibbonRows(3, 0.0f);
        for (i32 i = 0; i < 10; ++i) {
            if (i % 4 == 0)
                ui::RibbonRow("");
            else
                ImGui::SameLine();
            ImGui::Checkbox(i18n::tr(toggles[i].key), toggles[i].value);
        }
        ui::EndRibbonRows();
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

void Ribbon::BuildSceneGroup() {
    PlaybackController& playback = ctx_.app.Playback();
    const auto& seqs = playback.SequenceNames();
    static constexpr std::array<const char*, 2> kRowKeys = {"toolbar.animation", "toolbar.camera"};

    ui::RibbonGroup(i18n::tr("ribbon.group.scene"), ui::Icon::Cube, [&] {
        ui::BeginRibbonRows(seqs.empty() ? 1 : 2,
                            RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));

        if (!seqs.empty()) {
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
        }

        const auto& presets = playback.CameraPresets();
        const i32 active = playback.ActiveCameraPreset().value_or(-1);
        const char* preview = (active < 0 || active >= static_cast<i32>(presets.size()))
                                  ? i18n::tr("toolbar.camera.free")
                                  : presets[static_cast<usize>(active)].name.c_str();
        ui::RibbonRow(i18n::tr("toolbar.camera"));
        ImGui::SetNextItemWidth(ui::kSequenceComboWidth);
        if (ImGui::BeginCombo("##camera", preview)) {
            if (ImGui::Selectable(i18n::tr("toolbar.camera.free"), active < 0))
                playback.ActivateCameraPreset(std::nullopt);
            for (i32 i = 0; i < static_cast<i32>(presets.size()); ++i) {
                const bool isSel = (i == active);
                if (ImGui::Selectable(presets[static_cast<usize>(i)].name.c_str(), isSel))
                    playback.ActivateCameraPreset(i);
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
    });
}

} // namespace whiteout::flakes

#include "documents/workshop_state.h"
#include "ui/viewer_ui.h"
#include "edit/effect_edits.h"

#include "app/platform_window.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_preview.h"
#include "edit/node_edits.h"
#include "edit/viewport_profile.h"
#include "export/model_export_service.h"
#include "imgui_ribbon.h"
#include "imgui_viewcube.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "ui/help_guide.h"
#include "ui/hotkeys.h"
#include "ui/services/curve_window.h"
#include "ui/services/node_keys.h"
#include "ui/shortcut_frame.h"
#include "ui/tab_bar.h"
#include "ui/theme_ink.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/animations/animations_workspace.h"
#include "ui/workspaces/effects/effects_workspace.h"
#include "ui/workspaces/materials/materials_workspace.h"
#include "ui/workspaces/mesh/mesh_workspace.h"
#include "ui/workspaces/nodes/nodes_workspace.h"
#include "ui/workspaces/normals/normals_workspace.h"
#include "ui/workspaces/physics/physics_workspace.h"
#include "ui/workspaces/preview/preview_workspace.h"
#include "ui/workspaces/profiles/profiles_workspace.h"
#include "ui/workspaces/skin/skin_workspace.h"
#include "ui/workspaces/uv/uv_workspace.h"
#include "ui/workspaces/workshop/workshop_workspace.h"

#include <imgui.h>
#include <imgui_internal.h> // GetTopMostPopupModal
#include <nfd.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using hotkeys::Pressed;

ViewerUI::ViewerUI(ViewerApp& app)
    : ctx_{app},
      exportWindow_(app),
      openDialog_(ctx_),
      newModelDialog_(ctx_),
      exportDialogs_(ctx_),
      settings_(ctx_),
      animationWindow_(ctx_),
      animationManager_(ctx_),
      keyProperties_(ctx_),
      curveEditor_(ctx_, keyProperties_),
      menuBar_(ctx_, openDialog_, exportDialogs_, exportWindow_, settings_, animationManager_, curveEditor_,
               hotkeys_, mouseWindow_, interfaceWindow_, themesWindow_, aboutWindow_, updateWindow_, welcomeWindow_,
               whatsNewWindow_, languagePacks_),
      meshOverlay_(ctx_),
      elementOverlay_(ctx_),
      viewportMenu_(ctx_),
      nodeOverlay_(ctx_),
      nodeInspector_(ctx_, nodeOverlay_, curveEditor_),
      nodeList_(ctx_, nodeOverlay_),
      nodeWheel_(ctx_, nodeOverlay_, nodeList_),
      switchBar_(ctx_),
      createKey_(ctx_, nodeOverlay_),
      nodePaste_(ctx_, elementOverlay_),
      transformBar_(ctx_, elementOverlay_),
      ribbon_(ctx_, menuBar_, animationWindow_, openDialog_, exportDialogs_, exportWindow_, settings_,
              animationManager_, curveEditor_, faceLinesWindow_) {
    // NFD's init / quit can be reference-counted; once, at first UI
    // construction, matches its single-process expectations.
    NFD::Init();
    // Every workspace, a module each; one with nothing of its own yet is the
    // base class.
    const auto place = [this](std::unique_ptr<WorkspaceUi> module) {
        workspaces_[static_cast<usize>(module->Id())] = std::move(module);
    };
    place(std::make_unique<UvWorkspace>(ctx_, elementOverlay_, meshOverlay_));
    place(std::make_unique<NormalsWorkspace>(ctx_, elementOverlay_, meshOverlay_));
    place(std::make_unique<PhysicsWorkspace>(ctx_, elementOverlay_));
    place(std::make_unique<EffectsWorkspace>(ctx_, nodeInspector_));
    place(std::make_unique<MaterialsWorkspace>(ctx_, curveEditor_, elementOverlay_));
    place(std::make_unique<ProfilesWorkspace>(ctx_));
    place(std::make_unique<PreviewWorkspace>(ctx_));
    place(std::make_unique<AnimationsWorkspace>(ctx_, exportWindow_, animationManager_, keyProperties_, curveEditor_,
                                                nodeOverlay_, nodeList_, createKey_, nodeWheel_));
    place(std::make_unique<NodesWorkspace>(ctx_, nodeOverlay_, nodeList_, nodeInspector_, nodeWheel_));
    place(std::make_unique<SkinWorkspace>(ctx_, nodeOverlay_));
    place(std::make_unique<MeshWorkspace>(ctx_, elementOverlay_, meshOverlay_, curveEditor_));
    place(std::make_unique<WorkshopWorkspace>(ctx_, elementOverlay_));
    for (u32 i = 0; i < kWorkspaceCount; ++i)
        if (!workspaces_[i])
            workspaces_[i] = std::make_unique<WorkspaceUi>(static_cast<Workspace>(i));
    // Asked as an orbit starts, between frames; navigation_ lets it go.
    ctx_.app.CameraInput().SetPivotSource(
        [this] { return navigation_.Pivot(Module(ctx_.app.Edit().ActiveWorkspace())); });
}

bool ViewerUI::WelcomeAtLaunch() {
    if (LoadWelcomed())
        return false;
    welcomeWindow_.Open(/*launch=*/true);
    return true;
}

bool OpenWelcomeAtLaunch(ViewerUI& ui) {
    return ui.WelcomeAtLaunch();
}

void OpenWhatsNewAtLaunch(ViewerUI& ui, bool welcoming) {
    ui.WhatsNewAtLaunch(welcoming);
}

void OpenBackendNoticeAtLaunch(ViewerUI& ui, gfx::GfxApi chosen) {
    ui.BackendNoticeAtLaunch(chosen);
}

EffectStage& ViewerUI::Effects() {
    return static_cast<EffectsWorkspace&>(Module(Workspace::Effects)).Stage();
}

renderer::Camera* ViewerUI::SteeredCamera() {
    if (renderer::Camera* stage = Effects().ViewCamera())
        return stage;
    return static_cast<AnimationsWorkspace&>(Module(Workspace::Animations)).SteeredCamera();
}

void ViewerUI::FollowGoTo() {
    using Kind = UiContext::GoToRequest::Kind;
    const UiContext::GoToRequest go = std::exchange(ctx_.goTo, UiContext::GoToRequest{});
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (go.kind == Kind::None || !session || !session->Nodes())
        return;
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    Workspace to = Workspace::Nodes;
    switch (go.kind) {
    case Kind::Node: {
        if (go.index >= session->Nodes()->size())
            return;
        session->Selection().Set(go.index);
        // An emitter's own workspace is Effects, where the profile has one.
        const wem::ProfileId profile = session->DrawnProfile();
        const bool effect = edit::ResolveEffect(document, model, profile, go.index) == go.index &&
                            edit::CreatableNodeKind(profile, session->Nodes()->nodes[go.index].kind);
        to = effect ? Workspace::Effects : Workspace::Nodes;
        if (to == Workspace::Nodes)
            nodeInspector_.ShowEditTab();
        break;
    }
    case Kind::Mesh:
        if (go.index >= document.models[model].meshes.size())
            return;
        session->SetLevel(edit::MeshLevel::Mesh);
        session->MeshPicks().Set(go.index);
        to = Workspace::Mesh;
        break;
    case Kind::Material:
        if (go.index >= document.models[model].materialSlots.size())
            return;
        session->MaterialPicks().slot = go.index;
        Module(Workspace::Materials).Show(go);
        to = Workspace::Materials;
        break;
    case Kind::Texture:
        if (go.index >= document.textures.size())
            return;
        session->MaterialPicks().texture = go.index;
        Module(Workspace::Materials).Show(go);
        to = Workspace::Materials;
        break;
    case Kind::None:
        return;
    }
    app.Edit().SetWorkspace(to);
    // A panel the user minimized comes back to show what it was sent to.
    ui::RevealSidePanel(to);
}

void ViewerUI::KeepEditState() {
    ViewerApp& app = ctx_.app;
    const ImGuiIO& io = ImGui::GetIO();
    const bool held = ImGui::IsAnyMouseDown() || ImGui::IsAnyItemActive();
    app.Edit().KeepDefaults(!held);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;
    bool acted = false;
    for (i32 b = 0; b < ImGuiMouseButton_COUNT; ++b)
        acted |= io.MouseReleased[b];
    for (i32 key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END && !acted; ++key)
        acted = ImGui::IsKeyPressed(static_cast<ImGuiKey>(key));
    const Workspace workspace = app.Edit().ActiveWorkspace();
    if (workspace != keptWorkspace_ || session->Serial() != keptSession_)
        acted = false;
    keptWorkspace_ = workspace;
    keptSession_ = session->Serial();
    DocumentState& state = app.Documents().ActiveState();
    session->KeepGeosetView(state.hiddenGeosets, state.frozenGeosets, state.seeThroughGeosets);
    session->RecordSelection(acted, held);
}

// The keyboard half of the commands that have a button: undo and redo, the two
// nobody looks for in a ribbon, and Delete, the one every editor has on a key.
// The order of the calls is what the keys do: a section that answers true took
// the frame's keys, and one that answers nothing lets those after it run too.
void ViewerUI::HandleShortcuts() {
    const ImGuiIO& io = ImGui::GetIO();
    if (navigation_.TakeFrameRequest())
        hotkeys::Trigger(Hotkey::Frame);
    const bool asking = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    // New, Open and Save As, before the guard below: they need no edit
    // session, and a viewer with nothing open is exactly where the first two
    // are reached for. Never while a modal is asking something, as Save is not.
    if (ShellFileKeys(io, asking))
        return;
    edit::EditSession* session = ctx_.app.Edit().Session();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (!session) {
        // Nothing to edit, but what Preview shows may have keys of its own.
        if (!io.WantTextInput && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !io.KeyAlt &&
            !ImGui::GetTopMostPopupModal())
            Module(Workspace::Preview).Keys({nullptr, state, io, asking, false});
        return;
    }
    // Held, not pressed, and before every guard below: a text field taking the
    // keyboard or a drag starting mid-hold would swallow the RELEASE, and a
    // held mode that misses its release is a mode stuck on with nothing
    // holding it (§6).
    node_keys::HoldIsolateFocus(*session, state, io, isolateByKey_);
    // Held shows the rest beside the pose it is being corrected into
    // (R§4.1's hold-to-compare): held, not toggled, for the reason above. Never
    // mid-gesture: the drag would stall with its button down and land wherever
    // the pointer was when the key came up.
    Module(Workspace::Nodes).HeldKeys(state, io);
    // Cancel is the one key a Mesh drag in flight answers: it puts the drag
    // back, the button still down (XFM-2).
    if (Module(Workspace::Mesh).HeldKeys(state, io))
        return;
    // A text field owns every key while it has focus, and a drag in flight is
    // writing the very tree an undo would rewrite under it. Alt is the orbit
    // camera's.
    if (io.WantTextInput || ImGui::IsMouseDown(ImGuiMouseButton_Left) || io.KeyAlt)
        return;
    // A dialog's keys are its own: nothing behind it is edited while it asks.
    if (ImGui::GetTopMostPopupModal())
        return;
    const bool editing = state.mode == ViewerMode::Edit;
    // A curve window that had the keyboard takes Delete, Select All, Frame and
    // Cancel, and the timeline's Delete is not also run
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §10).
    CurveWindow* curves = editing && (state.workspace == Workspace::Animations ||
                                      state.workspace == Workspace::Effects || state.workspace == Workspace::Materials ||
                                      state.workspace == Workspace::Nodes)
                              ? curveEditor_.KeyFocus()
                              : nullptr;
    const ShortcutFrame keys{session, state, io, asking, editing};
    if (DeleteKey(keys, curves))
        return;
    if (CurveKeys(keys, curves))
        return;
    if (Module(Workspace::Materials).Keys(keys))
        return;
    if (Module(Workspace::Effects).Keys(keys))
        return;
    if (Module(Workspace::Nodes).Keys(keys))
        return;
    if (Module(Workspace::Animations).Keys(keys))
        return;
    if (Module(Workspace::Physics).Keys(keys))
        return;
    if (Module(Workspace::Workshop).Keys(keys))
        return;
    if (Module(Workspace::Mesh).Keys(keys))
        return;
    if (Module(Workspace::Uv).Keys(keys))
        return;
    if (Module(Workspace::Normals).Keys(keys))
        return;
    if (Module(Workspace::Skin).Keys(keys))
        return;
    SaveUndoKeys(keys);
}

// The file and view keys, which need no edit session.
bool ViewerUI::ShellFileKeys(const ImGuiIO& io, bool asking) {
    if (!io.WantTextInput && !asking) {
        if (Pressed(Hotkey::New)) {
            ctx_.newModelRequested = true;
            return true;
        }
        if (Pressed(Hotkey::Open)) {
            openDialog_.PickAndOpen();
            return true;
        }
        if (Pressed(Hotkey::SaveAs)) {
            if (ctx_.app.Exports().Capabilities().saveAs())
                exportDialogs_.SaveAs();
            return true;
        }
        if (Pressed(Hotkey::Settings)) {
            settings_.Open();
            return true;
        }
        // Not from the hidden window of a scripted run (ViewerApp::Open).
        if (Pressed(Hotkey::Guide)) {
            OpenGuide(ctx_.app.Documents().ActiveState(), ctx_.app.Window().Visible());
            return true;
        }
        // The packs folder read again; the window bakes the fonts again before
        // the next frame if a pack uses letters they left out.
        if (Pressed(Hotkey::LanguageReload)) {
            languagePacks_.Reload();
            return true;
        }
        if (Pressed(Hotkey::LanguageInstall)) {
            languagePacks_.Install();
            return true;
        }
        if (Pressed(Hotkey::LanguageTemplate)) {
            languagePacks_.SaveTemplate();
            return true;
        }
        if (Pressed(Hotkey::LanguageFolder)) {
            languagePacks_.OpenFolder();
            return true;
        }
        // Through the prompt the tab's own close button raises.
        if (Pressed(Hotkey::CloseTab)) {
            ctx_.closeTabRequested = ctx_.app.Documents().ActiveIndex();
            return true;
        }
        // The viewport bar's: each does nothing where the workspace's Shading
        // has no such row, which the bar itself decides.
        if (Pressed(Hotkey::ViewEdges)) {
            viewportMenu_.ToggleEdges();
            return true;
        }
        if (Pressed(Hotkey::ViewWireframe)) {
            viewportMenu_.ToggleWireframe();
            return true;
        }
        if (Pressed(Hotkey::ViewOverlays)) {
            viewportMenu_.ToggleOverlays();
            return true;
        }
        // Preview has no selection: Frame takes in the whole model. Not under
        // a held button or Alt, which are the camera's.
        const DocumentState& viewed = ctx_.app.Documents().ActiveState();
        const bool preview = viewed.mode != ViewerMode::Edit || viewed.workspace == Workspace::Preview;
        // Nor have most of the Workshop's tools, but where the rig is drawn to
        // pick nodes on.
        const WorkshopState::Tool tool = viewed.workshop->tool;
        const bool workshop = viewed.mode == ViewerMode::Edit && viewed.workspace == Workspace::Workshop &&
                              !WorkshopState::FramesItsOwn(tool);
        if ((preview || workshop) && !io.KeyAlt && !ImGui::IsAnyMouseDown() && Pressed(Hotkey::Frame)) {
            const edit::EditSession* session = ctx_.app.Edit().Session();
            if (workshop && WorkshopState::ShowsRig(tool) && session && !session->Selection().Empty())
                nodeOverlay_.FrameSelection();
            else
                navigation_.FrameAll(Effects());
            return true;
        }
        const bool ownFrame = viewed.mode == ViewerMode::Edit && Module(viewed.workspace).OwnsFrameAll();
        if (!ownFrame && !io.KeyAlt && !ImGui::IsAnyMouseDown() && Pressed(Hotkey::FrameAll)) {
            navigation_.FrameAll(Effects());
            return true;
        }
    }
    return false;
}

// Delete, and only where the selection it deletes is on screen: the nodes
// in Nodes, the row of the list that is up in Materials — which asks first
// when something uses it, as the button does — the selected keys in
// Animations, and Anim Layers' selected weight keys in the Workshop.
bool ViewerUI::DeleteKey(const ShortcutFrame& keys, CurveWindow* curves) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && Pressed(Hotkey::Delete)) {
        bool ran = true;
        if (curves)
            curves->EraseSelected(*session);
        else
            ran = Module(state.workspace).Delete(*session);
        if (ran)
            return true;
    }
    return false;
}

// The focused curve window's own.
bool ViewerUI::CurveKeys(const ShortcutFrame& keys, CurveWindow* curves) {
    edit::EditSession* session = keys.session;
    if (curves) {
        if (Pressed(Hotkey::SelectAll)) {
            curves->SelectAll(*session);
            return true;
        }
        if (Pressed(Hotkey::FrameWindow)) {
            curves->Frame(*session);
            return true;
        }
        if (Pressed(Hotkey::Cancel)) {
            curves->ClearSelection();
            return true;
        }
        // Its tools, the tangent commands and Normalize, a key each.
        if (curves->TakeKeys(*session))
            return true;
    }
    return false;
}

// The shell again, after every workspace.
void ViewerUI::SaveUndoKeys(const ShortcutFrame& keys) {
    // In every workspace, but never under a menu or a list: a step would take
    // away what its rows were made for.
    if (keys.asking)
        return;
    if (Pressed(Hotkey::Save)) {
        exportDialogs_.Save();
        return;
    }
    // An open field gesture is journalled first, and is what the step takes back.
    if (Pressed(Hotkey::Undo)) {
        Module(Workspace::Skin).SettleLive();
        ctx_.app.Edit().UndoStep();
    } else if (Pressed(Hotkey::Redo)) {
        Module(Workspace::Skin).SettleLive();
        ctx_.app.Edit().RedoStep();
    }
}

// Every icon at its two sizes, with its mark and then in ink alone, its
// enumerator under it: the whole set as one picture, so an icon that reads as
// another, or that only its colour tells from another, is caught before it is
// wired. On the foreground list, over every window, since it is the only thing
// the shot is of.
void ViewerUI::BuildIconSheet() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
                      ImGui::GetColorU32(ImGuiCol_WindowBg));
    const f32 fh = ImGui::GetFrameHeight();
    const f32 cellW = std::floor(fh * 5.5f);
    const f32 cellH = std::floor(fh * 1.5f + ImGui::GetTextLineHeight() + 3.0f);
    const i32 columns = std::max(1, static_cast<i32>((vp->Size.x - 16.0f) / cellW));
    const i32 rows = std::max(1, static_cast<i32>((vp->Size.y - 16.0f) / cellH));
    // `icons-2` starts where the first page ran out of rows.
    const i32 first = iconSheetPage_ * rows * columns;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    for (i32 i = first; i < ui::IconCount() && i < first + rows * columns; ++i) {
        const ui::Icon icon = static_cast<ui::Icon>(i);
        const i32 cell = i - first;
        const ImVec2 at(vp->Pos.x + 8.0f + static_cast<f32>(cell % columns) * cellW,
                        vp->Pos.y + 8.0f + static_cast<f32>(cell / columns) * cellH);
        // The small ones on the button they are for.
        const ImU32 button = ImGui::GetColorU32(ImGuiCol_MenuBarBg);
        const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
        const f32 step = std::floor(fh * 1.2f);
        const f32 midY = at.y + fh * 0.75f;
        const auto draw = [&](f32 x, f32 size, ImU32 ground, bool marks) {
            if (ground == button)
                dl->AddRectFilled(ImVec2(x, midY - fh * 0.5f), ImVec2(x + fh, midY + fh * 0.5f), ground);
            ui::DrawIcon(dl, icon, ImVec2(x + fh * 0.5f, midY), size,
                         marks ? ui::IconPaint::On(ground, ink) : ui::IconPaint::InkOn(ground, ink));
        };
        draw(at.x, ui::IconSmall(), button, true);
        draw(at.x + step, ui::IconSmall(), button, false);
        draw(at.x + step * 2.1f, ui::IconLarge(), window, true);
        draw(at.x + step * 3.4f, ui::IconLarge(), window, false);
        dl->AddText(ImVec2(at.x, at.y + fh * 1.45f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                    ui::IconDebugName(icon));
    }
}

void ViewerUI::BuildViewCube() {
    // Against the 3D view, not the window: in the Nodes workspace the inspector
    // owns the right edge, and a cube anchored there would be drawn over it.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    renderer::Camera* stage = Effects().ViewCamera();
    // Each face in the colour of the axis it looks along, the positive side
    // the lighter and both held dark enough for the word on them. Traditional
    // keeps the cube's own six.
    ImU32 faces[6];
    const bool own = ui::ActiveColorTheme() == ui::ColorTheme::Traditional;
    if (!own) {
        const ui::ThemeColors& colors = ui::Colors();
        const auto face = [](const ui::Rgba& c, f32 keep) {
            return ui::Ink({c.r * keep, c.g * keep, c.b * keep, 1.0f}, 240);
        };
        // Front and back look along Y, left and right along X.
        const i32 axisOf[6] = {1, 1, 0, 0, 2, 2};
        const bool positive[6] = {true, false, false, true, true, false};
        for (i32 f = 0; f < 6; ++f)
            faces[f] = face(colors.axis[axisOf[f]], positive[f] ? 0.62f : 0.42f);
    }
    renderer::Camera& camera = stage ? *stage : ctx_.app.Service().Scene().Camera();
    const renderer::Camera before = camera;
    const tools::ViewCubeWords words{{i18n::tr("refplane.view.front"), i18n::tr("refplane.view.back"),
                                      i18n::tr("refplane.view.left"), i18n::tr("refplane.view.right"),
                                      i18n::tr("refplane.view.top"), i18n::tr("refplane.view.bottom")},
                                     i18n::tr("viewcube.home")};
    switch (tools::DrawViewCube(camera, view.min, view.max, own ? nullptr : faces, words)) {
    case tools::ViewCubeClick::Face:
        ctx_.app.CameraInput().GlideFrom(camera, before);
        break;
    case tools::ViewCubeClick::Home:
        navigation_.ResetView(Effects());
        break;
    case tools::ViewCubeClick::None:
        break;
    }
}

bool ViewerUI::RequestQuit() {
    if (!ctx_.app.Edit().AnyUnsaved())
        return true;
    ctx_.quitRequested = true;
    return false;
}

void ViewerUI::AskUnsaved(Closing kind, i32 tab) {
    closing_ = kind;
    closingTab_ = tab;
    // Save writes the ACTIVE document, and the user should see which one the
    // question is about.
    ctx_.app.ActivateDocument(tab);
    ImGui::OpenPopup("###unsaved");
}

void ViewerUI::QueueTabClose(i32 tab) {
    const Document* document = ctx_.app.Documents().At(tab);
    if (document && std::find(closeQueue_.begin(), closeQueue_.end(), document->scene) == closeQueue_.end())
        closeQueue_.push_back(document->scene);
}

void ViewerUI::BuildUnsavedModal() {
    ViewerApp& app = ctx_.app;
    if (ctx_.closeTabRequested >= 0)
        QueueTabClose(ctx_.closeTabRequested);
    // A mode that silently throws away edits is a bug report; one that asks
    // about a buffer that matches its file is noise. A request raised while
    // the prompt is up is dropped, a tab's close waits: the modal is answered
    // first.
    if (closing_ == Closing::None) {
        if (ctx_.closeEditorRequested) {
            if (app.Edit().Unsaved(app.Documents().ActiveIndex()))
                AskUnsaved(Closing::Editor, app.Documents().ActiveIndex());
            else
                app.Edit().CloseEditor();
        } else if (!closeQueue_.empty()) {
            // The tabs without edits go at once; the first with edits asks,
            // and the rest wait for its answer.
            bool closed = false;
            while (!closeQueue_.empty()) {
                const renderer::SceneId scene = closeQueue_.front();
                i32 tab = -1;
                for (i32 i = 0; i < app.Documents().Count() && tab < 0; ++i)
                    if (app.Documents().At(i)->scene == scene)
                        tab = i;
                if (tab >= 0 && app.Edit().Unsaved(tab)) {
                    // Asked next frame once the closes above have landed
                    // (ViewerApp applies them between frames), so the index
                    // the prompt keeps still names this tab.
                    if (!closed) {
                        closeQueue_.erase(closeQueue_.begin());
                        AskUnsaved(Closing::Tab, tab);
                    }
                    break;
                }
                closeQueue_.erase(closeQueue_.begin());
                if (tab >= 0) {
                    app.CloseDocument(tab);
                    closed = true;
                }
            }
        } else if (ctx_.quitRequested) {
            closing_ = Closing::Viewer;
            declined_.clear();
            quitNext_ = true;
        }
    }
    ctx_.closeEditorRequested = false;
    ctx_.closeTabRequested = -1;
    ctx_.quitRequested = false;

    // Quitting asks about each unsaved tab in turn, one per frame, and closes
    // the window once none is left that the user has not answered for.
    if (closing_ == Closing::Viewer && quitNext_) {
        quitNext_ = false;
        i32 next = -1;
        for (i32 i = 0; i < app.Documents().Count() && next < 0; ++i)
            if (app.Edit().Unsaved(i) && std::find(declined_.begin(), declined_.end(), i) == declined_.end())
                next = i;
        if (next < 0) {
            closing_ = Closing::None;
            app.Window().RequestClose();
            return;
        }
        AskUnsaved(Closing::Viewer, next);
    }
    // Nothing but an answer closes the prompt; if something else ever does,
    // the question is forgotten rather than every later close request with it.
    if (closing_ != Closing::None && !quitNext_ && !ImGui::IsPopupOpen("###unsaved"))
        closing_ = Closing::None;

    if (!ui::BeginModal(i18n::tr("edit.unsaved.title"), "###unsaved"))
        return;
    char line[512];
    std::snprintf(line, sizeof(line), i18n::tr("edit.unsaved.prompt"),
                  app.Documents().Title(closingTab_).c_str());
    ImGui::TextUnformatted(line);
    ImGui::Separator();
    enum class Answer : u8 { None, Save, Discard, Cancel };
    Answer answer = Answer::None;
    // "Ne pas enregistrer" is wider than the dialogs' usual button.
    const char* save = i18n::tr("app.save");
    const char* discard = i18n::tr("edit.unsaved.dont_save");
    const f32 pad = ImGui::GetStyle().FramePadding.x * 2.0f;
    const f32 w = std::max({f32{ui::kDialogButtonWidth}, ImGui::CalcTextSize(save).x + pad,
                            ImGui::CalcTextSize(discard).x + pad});
    if (ImGui::Button(save, ImVec2(w, 0.0f)))
        answer = Answer::Save;
    ImGui::SameLine();
    if (ImGui::Button(discard, ImVec2(w, 0.0f)))
        answer = Answer::Discard;
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) ||
        hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        answer = Answer::Cancel;
    if (answer != Answer::None)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();

    // Outside the popup: closing the editor reloads the document, and closing
    // a tab destroys its scene.
    if (answer == Answer::None)
        return;
    const Closing kind = closing_;
    closing_ = Closing::None;
    // A cancelled picker or a failed write closes nothing: the edits are still
    // only in the buffer, and the tabs queued after it stay too. Closing asks
    // nothing more: the face is saved as last answered.
    if (answer == Answer::Cancel || (answer == Answer::Save && !exportDialogs_.Save(/*ask=*/false))) {
        closeQueue_.clear();
        if (kind == Closing::Viewer)
            updateWindow_.QuitCancelled();
        return;
    }
    switch (kind) {
    case Closing::Editor:
        app.Edit().CloseEditor();
        break;
    case Closing::Tab:
        app.CloseDocument(closingTab_);
        break;
    case Closing::Viewer:
        if (answer == Answer::Discard)
            declined_.push_back(closingTab_);
        closing_ = Closing::Viewer;
        quitNext_ = true;
        break;
    case Closing::None:
        break;
    }
}

} // namespace whiteout::flakes

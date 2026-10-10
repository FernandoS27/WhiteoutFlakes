#include "ui/viewport_menu.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/effect_view.h"
#include "edit/mesh_view.h"
#include "edit/node_commands.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/node_emphasis.h"
#include "features/d3_wardrobe.h"
#include "features/game_features.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings/setting_descriptors.h"
#include "settings_ini.h"
#include "ui/mesh_overlay.h"
#include "ui/portrait_overlay.h"
#include "ui/skin_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

constexpr const char* kPopupId = "##viewportmenu";

/// How the geometry is drawn, in the order 3ds Max's shading menu lists its
/// own. Each is a debug view, so one setting still decides the frame
/// (core::ResolveDebugFrame).
struct GeometryMode {
    DebugView view;
    const char* key;
};
constexpr std::array<GeometryMode, 7> kGeometryModes = {{
    {DebugView::Off, "viewport.shading.shaded"},
    {DebugView::Albedo, "viewport.shading.unshaded"},
    {DebugView::Wireframe, "viewport.shading.wireframe"},
    {DebugView::WireframeWhite, "viewport.shading.wireframe_white"},
    {DebugView::SeeThrough, "viewport.shading.see_through"},
    // The map read through each UV stream (EDIT_MODE_UV_DESIGN.md §10.3).
    {DebugView::UvChecker, "viewport.shading.uv_checker"},
    {DebugView::UvChecker2, "viewport.shading.uv_checker2"},
}};

// The debug views, in menu order, with the label each wears in the PBR and the
// legacy menu. Which of the two a model gets is the renderer's call
// (DebugFamilyOf); which views a family lists is DebugViewInFamily. Off and the
// bare wireframe are not here: they are Shaded and Wireframe, above. Albedo is
// both — the unshaded mode, and the first channel a material is checked by.
struct DebugViewItem {
    DebugView view;
    const char* pbrKey;
    const char* legacyKey;
};
constexpr std::array<DebugViewItem, 21> kDebugViews = {{
    {DebugView::Albedo, "debugvis.albedo", "debugvis.diffuse"},
    {DebugView::Normal, "debugvis.world_normal", "debugvis.normal_mapped"},
    {DebugView::VertexNormal, "debugvis.vertex_normal", "debugvis.vertex_normal"},
    {DebugView::Roughness, "debugvis.roughness", "debugvis.roughness"},
    {DebugView::Metalness, "debugvis.metalness", "debugvis.metalness"},
    {DebugView::MaterialAo, "debugvis.material_ao", "debugvis.material_ao"},
    {DebugView::Specular, "debugvis.specular", "debugvis.specular"},
    {DebugView::Gloss, "debugvis.gloss", "debugvis.gloss"},
    {DebugView::Emissive, "debugvis.emissive", "debugvis.emissive"},
    {DebugView::TeamMask, "debugvis.team_mask", "debugvis.team_mask"},
    {DebugView::VertexColor, "debugvis.vertex_color", "debugvis.vertex_color"},
    {DebugView::Opacity, "debugvis.opacity", "debugvis.opacity"},
    {DebugView::TextureMip, "debugvis.lod_heatmap", "debugvis.lod_heatmap"},
    {DebugView::LightCount, "debugvis.light_count", "debugvis.light_count"},
    {DebugView::LightingWhite, "debugvis.shading_white", "debugvis.shading_white"},
    {DebugView::LightingGrey, "debugvis.shading_grey", "debugvis.shading_grey"},
    {DebugView::SpecularOnly, "debugvis.specular_only", "debugvis.specular_only"},
    {DebugView::NoOrm, "debugvis.no_orm", "debugvis.no_orm"},
    {DebugView::AoOnly, "debugvis.ao_only", "debugvis.ao_only"},
    // Geometry over a channel. The menu puts a separator before these.
    {DebugView::WireframeVertices, "debugvis.wireframe_vertices", "debugvis.wireframe_vertices"},
    {DebugView::WireframeTeamColor, "debugvis.wireframe_team_color", "debugvis.wireframe_team_color"},
}};

/// Auto, then an explicit level: index 0 is "no override".
constexpr std::array<const char*, 5> kLodKeys = {"lod.auto", "lod.0", "lod.1", "lod.2", "lod.3"};
constexpr i32 kHighestLod = 3;

struct ArtTierChoice {
    const char* key;
    std::optional<Wc3ArtTier> tier;
};
constexpr std::array<ArtTierChoice, 4> kArtTierChoices = {{
    {"menu.view.art_tier_auto", std::nullopt},
    {"menu.view.art_tier_classic", Wc3ArtTier::Classic},
    {"menu.view.art_tier_reforged", Wc3ArtTier::Reforged},
    {"menu.view.art_tier_definitive", Wc3ArtTier::Definitive},
}};

/// A model camera's name, or its number when the file gave it none.
std::string CameraName(const std::vector<CameraPreset>& presets, i32 index) {
    const std::string& name = presets[static_cast<usize>(index)].name;
    if (!name.empty())
        return name;
    char numbered[64];
    std::snprintf(numbered, sizeof(numbered), "%s %d", i18n::tr("edit.kind.camera"), index + 1);
    return numbered;
}

ImU32 ToU32(const ui::Rgba& c) {
    return ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, c.a));
}

/// The label itself: the view's icon, what it is drawn as, and a caret that
/// says it opens. On a plate, because it sits over the model.
bool LabelButton(const char* text, bool open) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 h = ImGui::GetFrameHeight();
    const f32 pad = style.FramePadding.x;
    const f32 icon = h * 0.62f;
    const f32 caret = h * 0.26f;
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const ImVec2 size(pad + icon + pad + textSize.x + pad + caret + pad, h);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##viewportlabel", size);
    const bool lit = open || ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y),
                      lit ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
                          : ToU32(ui::kViewportLabelPlate),
                      style.FrameRounding);
    // The plate is dark under either interface; lit, it is the interface's own.
    const ImU32 ink = lit ? ImGui::GetColorU32(ImGuiCol_Text) : ui::WellInk();
    const f32 midY = at.y + h * 0.5f;
    ui::DrawIcon(dl, ui::Icon::Cube, ImVec2(at.x + pad + icon * 0.5f, midY), icon, ink);
    const f32 textX = at.x + pad + icon + pad;
    dl->AddText(ImVec2(textX, midY - textSize.y * 0.5f), ink, text);
    const f32 cx = textX + textSize.x + pad + caret * 0.5f;
    dl->AddTriangleFilled(ImVec2(cx - caret * 0.5f, midY - caret * 0.3f),
                          ImVec2(cx + caret * 0.5f, midY - caret * 0.3f),
                          ImVec2(cx, midY + caret * 0.35f), ink);
    return clicked;
}

} // namespace

ViewportMenu::ViewportMenu(UiContext& ctx, MeshOverlay& meshOverlay, SkinOverlay& skinOverlay)
    : ctx_(ctx), meshOverlay_(meshOverlay), skinOverlay_(skinOverlay), showViewCube_(LoadShowViewCube()) {}

const char* ViewportMenu::LabelText() {
    ViewerApp& app = ctx_.app;
    // 3ds Max's point-of-view label and its shading label, in one.
    const std::vector<CameraPreset>& presets = app.Playback().CameraPresets();
    const std::optional<i32> camera = app.Playback().ActiveCameraPreset();
    label_ = camera && *camera < static_cast<i32>(presets.size())
                 ? CameraName(presets, *camera)
                 : std::string(i18n::tr("viewport.view.perspective"));
    // The Portrait Maker looks through its camera without a preset.
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    if (session && state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
        state.workshop->tool == WorkshopState::Tool::Portrait) {
        const auto& tree = session->Document().models[session->ModelIndex()].nodes;
        const u32 portrait = PortraitOverlay::CameraOf(tree, *state.workshop, session->DrawnProfile());
        if (portrait < tree.size())
            label_ = tree.nodes[portrait].name;
    }
    label_ += " \xC2\xB7 ";

    const DebugView cur = app.Service().Settings().GetDebugView();
    const char* shading = nullptr;
    for (const GeometryMode& mode : kGeometryModes)
        if (mode.view == cur)
            shading = i18n::tr(mode.key);
    const DebugViewFamily family = app.Service().DebugFamilyOf(app.Documents().ActiveState().focusActor);
    for (const DebugViewItem& item : kDebugViews)
        if (!shading && item.view == cur)
            shading = i18n::tr(family == DebugViewFamily::Pbr ? item.pbrKey : item.legacyKey);
    label_ += shading ? shading : i18n::tr("viewport.shading.shaded");
    return label_.c_str();
}

void ViewportMenu::Build() {
    // A borderless window of its own, as the view cube is, so hovering it takes
    // the mouse from the camera and the node editor the way a panel does.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    ImGui::SetNextWindowPos(
        ImVec2(view.min.x + ui::kViewportLabelInset, view.min.y + ui::kViewportLabelInset));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavInputs;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool visible = ImGui::Begin("##viewportlabelwindow", nullptr, kFlags);
    ImGui::PopStyleVar(2);
    if (visible) {
        const bool open = LabelButton(LabelText(), ImGui::IsPopupOpen(kPopupId));
        const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
        // §8.4: a rig with a hole in it says so. Hidden and frozen are view
        // state that outlives the moment it was set, and a user who hid a chain
        // and came back to the tab otherwise sees a skeleton with a limb gone
        // and nothing saying why. Only when there is something to say; a click
        // opens the menu on the place that undoes it.
        if (const edit::EditSession* session = NodesShown()) {
            const edit::NodeViewOptions& nodeView = session->View();
            const usize hidden = nodeView.hidden.Count();
            const usize frozen = nodeView.frozen.Count();
            if (hidden != 0 || frozen != 0) {
                char note[128];
                if (hidden != 0 && frozen != 0)
                    std::snprintf(note, sizeof(note), i18n::tr("viewport.nodes_note.both"),
                                  static_cast<int>(hidden), static_cast<int>(frozen));
                else if (hidden != 0)
                    std::snprintf(note, sizeof(note), i18n::tr("viewport.nodes_note.hidden"),
                                  static_cast<int>(hidden));
                else
                    std::snprintf(note, sizeof(note), i18n::tr("viewport.nodes_note.frozen"),
                                  static_cast<int>(frozen));
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, ui::WellInkQuiet());
                ImGui::PushStyleColor(ImGuiCol_Button, ToU32(ui::kViewportLabelPlate));
                if (ImGui::Button(note))
                    openNodes_ = true;
                ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", i18n::tr("viewport.nodes_note.tip"));
            }
        }
        if (open || openNodes_)
            ImGui::OpenPopup(kPopupId);
        if (shotHold_)
            ImGui::OpenPopup(kPopupId, ImGuiPopupFlags_NoReopen);
        if (ImGui::IsItemHovered() && !ImGui::IsPopupOpen(kPopupId))
            ImGui::SetTooltip("%s", i18n::tr("viewport.menu.tip"));
        ui::SetNextPopupUnder(anchor);
        if (ImGui::BeginPopup(kPopupId)) {
            BuildItems();
            ImGui::EndPopup();
        }
    }
    ImGui::End();
}

void ViewportMenu::BuildItems() {
    ImGui::SeparatorText(i18n::tr("viewport.section.view"));
    BuildView();

    // The stage is the view in Effects: its options, and none of the model's
    // geometry, which the stage does not draw.
    if (edit::EditSession* session = EffectsShown()) {
        if (shotSubmenu_ == ShotSubmenu::Stage)
            ImGui::OpenPopup(i18n::tr("effects.stage"), ImGuiPopupFlags_NoReopen);
        if (ImGui::BeginMenu(i18n::tr("effects.stage"))) {
            BuildStage(*session);
            ImGui::EndMenu();
        }
        ImGui::SeparatorText(i18n::tr("viewport.section.show"));
        BuildShow();
        ImGui::SeparatorText(i18n::tr("viewport.section.graphics"));
        BuildGraphics();
        return;
    }

    ImGui::SeparatorText(i18n::tr("viewport.section.geometry"));
    BuildGeometry();
    // X-Ray used to hang here as a lone boolean. It is one of three depth modes
    // now and lives in `Nodes > Depth`, beside the rest of what the rig's
    // weight is made of (EDIT_MODE_READABILITY_DESIGN.md §6).
    if (ImGui::BeginMenu(i18n::tr("menu.debug.debugview"))) {
        BuildDebugViews();
        ImGui::EndMenu();
    }
    // An edited model has no ladder to pick from: the document holds LOD 0
    // alone (EDIT_MODE_MODELLING_DESIGN.md §8), and its export makes the rest.
    // Preview of a parsed file keeps the menu.
    if (!ctx_.app.Documents().ActiveState().edit && ImGui::BeginMenu(i18n::tr("menu.debug.lod"))) {
        BuildLod();
        ImGui::EndMenu();
    }
    BuildGeosets();

    ImGui::SeparatorText(i18n::tr("viewport.section.show"));
    BuildShow();
    if (ImGui::BeginMenu(i18n::tr("menu.debug.physics"))) {
        BuildPhysics();
        ImGui::EndMenu();
    }
    if (NodesShown()) {
        if (shotSubmenu_ == ShotSubmenu::Nodes || openNodes_)
            ImGui::OpenPopup(i18n::tr("viewport.nodes"), ImGuiPopupFlags_NoReopen);
        openNodes_ = false;
        if (ImGui::BeginMenu(i18n::tr("viewport.nodes"))) {
            BuildNodes();
            ImGui::EndMenu();
        }
    }
    // Weights ▸, present only in the Skin workspace (§2.5).
    if (WeightsShown()) {
        if (shotSubmenu_ == ShotSubmenu::Weights)
            ImGui::OpenPopup(i18n::tr("viewport.weights"), ImGuiPopupFlags_NoReopen);
        if (ImGui::BeginMenu(i18n::tr("viewport.weights"))) {
            BuildWeights();
            ImGui::EndMenu();
        }
    }

    ImGui::SeparatorText(i18n::tr("viewport.section.graphics"));
    BuildGraphics();
}

edit::EditSession* ViewportMenu::EffectsShown() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Effects ? session : nullptr;
}

void ViewportMenu::BuildStage(edit::EditSession& session) {
    edit::EffectViewOptions& view = session.EffectView();
    ImGui::SeparatorText(i18n::tr("effects.backdrop"));
    constexpr const char* kBackdropKeys[] = {"effects.backdrop.auto", "effects.backdrop.dark",
                                             "effects.backdrop.grey", "effects.backdrop.checker",
                                             "effects.backdrop.scene"};
    for (u8 b = 0; b < static_cast<u8>(edit::EffectBackdrop::Count); ++b)
        if (ImGui::MenuItem(i18n::tr(kBackdropKeys[b]), nullptr, view.backdrop == static_cast<edit::EffectBackdrop>(b)))
            view.backdrop = static_cast<edit::EffectBackdrop>(b);
    ImGui::MenuItem(i18n::tr("effects.grid"), nullptr, &view.grid);

    // Lenses: any combination; Edges for a ribbon and Points for PopcornFX.
    ImGui::SeparatorText(i18n::tr("effects.lenses"));
    struct Lens {
        u32 bit;
        const char* key;
    };
    constexpr Lens kLenses[] = {
        {edit::kLensRoute, "effects.lens.route"}, {edit::kLensPaths, "effects.lens.paths"},
        {edit::kLensAge, "effects.lens.age"},     {edit::kLensQuads, "effects.lens.quads"},
        {edit::kLensCells, "effects.lens.cells"}, {edit::kLensBounds, "effects.lens.bounds"},
        {edit::kLensEdges, "effects.lens.edges"}, {edit::kLensPoints, "effects.lens.points"},
    };
    for (const Lens& lens : kLenses) {
        bool on = (view.lenses & lens.bit) != 0;
        if (ImGui::MenuItem(i18n::tr(lens.key), nullptr, &on))
            view.lenses = on ? view.lenses | lens.bit : view.lenses & ~lens.bit;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr((std::string(lens.key) + ".tip").c_str()));
    }

    ImGui::SeparatorText(i18n::tr("effects.shapes"));
    if (ImGui::MenuItem(i18n::tr("effects.shapes.active"), nullptr, !view.allShapes))
        view.allShapes = false;
    if (ImGui::MenuItem(i18n::tr("effects.shapes.all"), nullptr, view.allShapes))
        view.allShapes = true;

    ImGui::SeparatorText(i18n::tr("effects.camera"));
    if (ImGui::MenuItem(i18n::tr("effects.camera.fixed"), nullptr, !view.follow))
        view.follow = false;
    if (ImGui::MenuItem(i18n::tr("effects.camera.follow"), nullptr, view.follow))
        view.follow = true;
}

edit::EditSession* ViewportMenu::WeightsShown() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Skin ? session : nullptr;
}

void ViewportMenu::BuildWeights() {
    edit::EditSession* session = WeightsShown();
    if (!session)
        return;
    edit::SkinViewOptions& view = session->SkinView();
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    // The five views and Off, in §4.2's order. The renderer's enum is the
    // stored value, so the menu and the overlay cannot drift apart.
    static constexpr const char* kViews[] = {
        "viewport.weights.off",   "viewport.weights.bone",     "viewport.weights.influences",
        "viewport.weights.count", "viewport.weights.problems", "viewport.weights.stretch",
    };
    if (ImGui::BeginMenu(i18n::tr("viewport.weights.view"))) {
        for (u32 mode = 0; mode < IM_ARRAYSIZE(kViews); ++mode)
            if (ImGui::MenuItem(i18n::tr(kViews[mode]), nullptr, view.view == mode))
                view.view = mode;
        ImGui::EndMenu();
    }
    ImGui::MenuItem(i18n::tr("viewport.weights.contours"), nullptr, &view.contours);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    ImGui::SliderFloat(i18n::tr("viewport.weights.opacity"), &view.opacity, 0.0f, 1.0f, "%.2f");
    static constexpr const char* kPoints[] = {
        "viewport.weights.points.selected",
        "viewport.weights.points.all",
        "viewport.weights.points.none",
    };
    if (ImGui::BeginMenu(i18n::tr("viewport.weights.points"))) {
        for (u32 which = 0; which < IM_ARRAYSIZE(kPoints); ++which)
            if (ImGui::MenuItem(i18n::tr(kPoints[which]), nullptr, view.points == which))
                view.points = static_cast<u8>(which);
        ImGui::EndMenu();
    }
    // Written as (§12.6): which profile's FILE everything here is showing. The
    // view always shows a file, so there is no "as the document" choice (§1.5),
    // and a Classic session already shows the classic one — its menu is one
    // greyed line rather than a choice that does nothing.
    const bool classicSession = session->DrawnProfile() == edit::wem::ProfileId::Wc3Classic;
    // Offered where there IS a classic file to show: a document that carries
    // the profile (C28). On one that does not, switching would draw a file no
    // export could write.
    if (session->Document().carries(edit::wem::ProfileId::Wc3Classic) &&
        ImGui::BeginMenu(i18n::tr("viewport.weights.writtenas"))) {
        if (classicSession) {
            ImGui::BeginDisabled();
            ImGui::MenuItem(i18n::tr("viewport.weights.writtenas.classic"), nullptr, true);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("viewport.weights.writtenas.already"));
        } else {
            if (ImGui::MenuItem(i18n::tr("viewport.weights.writtenas.reforged"), nullptr,
                                !view.writtenAsClassic) &&
                view.writtenAsClassic) {
                view.writtenAsClassic = false;
                // One rebuild, not an edit: the actor is what carries the file
                // (§12.6). `MarkWritten` is what asks for it.
                session->MarkWritten();
            }
            if (ImGui::MenuItem(i18n::tr("viewport.weights.writtenas.classic"), nullptr,
                                view.writtenAsClassic) &&
                !view.writtenAsClassic) {
                view.writtenAsClassic = true;
                session->MarkWritten();
            }
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    // What a click and a marquee catch (§3.3), and whether they reach through
    // the surface.
    static constexpr const char* kModes[] = {
        "skin.select.point",
        "skin.select.face",
        "skin.select.island",
        "skin.select.mesh",
    };
    if (ImGui::BeginMenu(i18n::tr("skin.select.mode"))) {
        for (u32 mode = 0; mode < IM_ARRAYSIZE(kModes); ++mode)
            if (ImGui::MenuItem(i18n::tr(kModes[mode]), nullptr, view.mode == mode))
                view.mode = static_cast<u8>(mode);
        ImGui::EndMenu();
    }
    // What the Select tool's drag draws (EDIT_MODE_SKIN_UX_DESIGN.md §5.2).
    static constexpr const char* kRegions[] = {
        "skin.select.region.box",
        "skin.select.region.lasso",
        "skin.select.region.brush",
    };
    edit::SkinRegion& region = session->SkinTools().region;
    if (ImGui::BeginMenu(i18n::tr("skin.select.region"))) {
        for (u32 which = 0; which < IM_ARRAYSIZE(kRegions); ++which)
            if (ImGui::MenuItem(i18n::tr(kRegions[which]), nullptr, static_cast<u32>(region) == which))
                region = static_cast<edit::SkinRegion>(which);
        ImGui::EndMenu();
    }
    ImGui::MenuItem(i18n::tr("skin.select.visible_only"), nullptr, &view.visibleOnly);
    ImGui::MenuItem(i18n::tr("viewport.show.hidden_meshes"), nullptr, &view.hiddenMeshes);
    ImGui::PopItemFlag();
}

edit::EditSession* ViewportMenu::NodesShown() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    // Animations draws the same node bodies, posed at the playhead, and Skin
    // draws the bones the weights name, so both take the Nodes workspace's
    // options rather than Preview's (EDIT_MODE_SKIN_DESIGN.md §2.5).
    const bool shown = state.workspace == Workspace::Nodes ||
                       state.workspace == Workspace::Animations ||
                       state.workspace == Workspace::Skin;
    return state.mode == ViewerMode::Edit && shown ? session : nullptr;
}

void ViewportMenu::BuildView() {
    PlaybackController& playback = ctx_.app.Playback();
    const std::vector<CameraPreset>& presets = playback.CameraPresets();
    const std::optional<i32> active = playback.ActiveCameraPreset();
    if (ImGui::MenuItem(i18n::tr("viewport.view.perspective"), nullptr, !active) && active)
        playback.ActivateCameraPreset(std::nullopt);
    if (EffectsShown())
        return;
    // The model's own cameras, in one submenu as 3ds Max's Cameras. The view
    // holds on one until Perspective is picked again; orbiting it would move a
    // camera nobody is looking through.
    if (ImGui::BeginMenu(i18n::tr("viewport.view.camera"), !presets.empty())) {
        for (i32 i = 0; i < static_cast<i32>(presets.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::MenuItem(CameraName(presets, i).c_str(), nullptr, active == i))
                playback.ActivateCameraPreset(i);
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }

    // A camera is a node, so it is made in the editor, and only where the
    // format has cameras at all.
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const bool offered = session && edit::ToolOffered(session->DrawnProfile(), edit::CreateTool::Camera);
    if (ImGui::MenuItem(i18n::tr("viewport.view.create_camera"), nullptr, false, offered))
        CreateCameraFromView();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr(!session  ? "viewport.view.create_camera.needs_edit"
                                         : offered ? "viewport.view.create_camera.tip"
                                                   : "viewport.view.create_camera.no_cameras"));
}

void ViewportMenu::CreateCameraFromView() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    edit::wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const renderer::model::Actor* actor = app.Playback().FocusActor();
    if (!tree || !actor)
        return;
    const renderer::Camera& camera = app.Service().Scene().Camera();
    edit::ViewCamera view;
    view.eye = camera.GetSource();
    view.target = camera.GetTarget();
    // What the view shows now, which a `CAM_` camera fixes vertically.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    view.fov = camera.DiagonalFovAt(viewport->Size.y > 1.0f ? viewport->Size.x / viewport->Size.y : 1.0f);
    view.nearClip = camera.GetNearZ();
    view.farClip = camera.GetFarZ();
    const Matrix44f docToRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    edit::wem::Node node = edit::CameraFromView(*tree, view, Matrix44f::inverse(docToRender));
    std::string name = node.name;

    edit::NodeAddEdit add = edit::AddNode(*tree, std::move(node));
    if (add.empty())
        return;
    const u32 made = add.node;
    session->Commit(std::move(add));
    session->Selection().Set(made);
    // The drawn model lists the camera once it is rebuilt from the buffer, which
    // is asked for now, as Play asks: the picture is the same either way, and
    // the label names the camera from the next frame.
    app.Playback().StickToCamera(std::move(name));
    app.Edit().SyncIfStale();
}

void ViewportMenu::BuildGeometry() {
    auto& render = ctx_.app.Service().Settings();
    const DebugView cur = render.GetDebugView();
    for (const GeometryMode& mode : kGeometryModes) {
        if (ImGui::MenuItem(i18n::tr(mode.key), nullptr, mode.view == cur) && mode.view != cur) {
            render.SetDebugView(mode.view);
            ctx_.MarkSettingsDirty();
        }
    }
}

void ViewportMenu::BuildDebugViews() {
    ViewerApp& app = ctx_.app;
    auto& render = app.Service().Settings();
    // The views the focused model's materials can answer: a Reforged model
    // drawn in HD gets the PBR set, everything else the legacy one.
    const DebugViewFamily family = app.Service().DebugFamilyOf(app.Documents().ActiveState().focusActor);
    ImGui::TextDisabled("%s", i18n::tr(family == DebugViewFamily::Pbr ? "debugvis.family_pbr"
                                                                      : "debugvis.family_legacy"));
    ImGui::Separator();
    const DebugView cur = render.GetDebugView();
    for (const DebugViewItem& item : kDebugViews) {
        if (!DebugViewInFamily(item.view, family))
            continue;
        if (item.view == DebugView::WireframeVertices)
            ImGui::Separator();
        const char* key = family == DebugViewFamily::Pbr ? item.pbrKey : item.legacyKey;
        if (ImGui::MenuItem(i18n::tr(key), nullptr, item.view == cur)) {
            render.SetDebugView(item.view);
            ctx_.MarkSettingsDirty();
        }
    }
}

void ViewportMenu::BuildLod() {
    auto& render = ctx_.app.Service().Settings();
    const i32 cur = render.LodOverride();
    const i32 curIdx = (cur < 0) ? 0 : (1 + std::clamp(cur, 0, kHighestLod));
    for (i32 i = 0; i < static_cast<i32>(kLodKeys.size()); ++i) {
        if (ImGui::MenuItem(i18n::tr(kLodKeys[i]), nullptr, i == curIdx)) {
            render.SetLodOverride(i == 0 ? -1 : (i - 1));
            ctx_.MarkSettingsDirty();
        }
    }
}

void ViewportMenu::BuildGeosets() {
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    const bool any = actor && !actor->render.gpuGeosets.empty();
    const char* label = i18n::tr("viewport.geosets");
    if (shotSubmenu_ == ShotSubmenu::Geosets && any)
        ImGui::OpenPopup(label, ImGuiPopupFlags_NoReopen);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetFrameHeightWithSpacing() * ui::kGeosetMenuRows));
    if (!ImGui::BeginMenu(label, any))
        return;

    std::vector<i32>& hidden = ctx_.app.Documents().ActiveState().hiddenGeosets;
    const auto isHidden = [&](i32 id) { return std::binary_search(hidden.begin(), hidden.end(), id); };
    // Both keep the menu open, as the checkboxes do: hiding all and then
    // ticking one back is how a geoset is isolated.
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    // The Mesh workspace's H and Shift+H, for the selected meshes (§2.4).
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (session && state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh) {
        const bool picked = !session->MeshPicks().Empty();
        if (ImGui::MenuItem(i18n::tr("viewport.geosets.hide_selected"), hotkeys::Label(hotkeys::Hotkey::Hide).c_str(), false, picked))
            meshOverlay_.HideSelected();
        if (ImGui::MenuItem(i18n::tr("viewport.geosets.isolate"), hotkeys::Label(hotkeys::Hotkey::Isolate).c_str(), false, picked))
            meshOverlay_.IsolateSelected();
    }
    // The same two, over the Skin workspace's own selection (§2.4).
    if (session && state.mode == ViewerMode::Edit && state.workspace == Workspace::Skin) {
        const bool picked = !session->SkinPicks().Empty();
        if (ImGui::MenuItem(i18n::tr("viewport.geosets.hide_selected"), hotkeys::Label(hotkeys::Hotkey::Hide).c_str(), false, picked))
            skinOverlay_.HideSelected();
        if (ImGui::MenuItem(i18n::tr("viewport.geosets.isolate"), hotkeys::Label(hotkeys::Hotkey::Isolate).c_str(), false, picked))
            skinOverlay_.IsolateSelected();
    }
    if (ImGui::MenuItem(i18n::tr("viewport.geosets.show_all"), nullptr, false, !hidden.empty()))
        hidden.clear();
    if (ImGui::MenuItem(i18n::tr("viewport.geosets.hide_all"))) {
        hidden.clear();
        for (const renderer::model::GPUGeoset& geo : actor->render.gpuGeosets)
            hidden.push_back(geo.geosetId);
        std::sort(hidden.begin(), hidden.end());
        hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    }
    ImGui::PopItemFlag();
    ImGui::Separator();

    for (const renderer::model::GPUGeoset& geo : actor->render.gpuGeosets) {
        char text[96];
        if (actor->render.hasLods && geo.lod != renderer::kGeosetAllLods)
            std::snprintf(text, sizeof(text), i18n::tr("viewport.geosets.item_lod"), geo.geosetId,
                          static_cast<i32>(geo.lod));
        else
            std::snprintf(text, sizeof(text), i18n::tr("viewport.geosets.item"), geo.geosetId);
        bool shown = !isHidden(geo.geosetId);
        // One the model itself hides this frame (a wardrobe, a visibility
        // track) is greyed: ticking it cannot bring it back.
        if (geo.hidden)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::PushID(geo.geosetId);
        if (ImGui::Checkbox(text, &shown)) {
            const auto at = std::lower_bound(hidden.begin(), hidden.end(), geo.geosetId);
            if (!shown && (at == hidden.end() || *at != geo.geosetId))
                hidden.insert(at, geo.geosetId);
            else if (shown && at != hidden.end() && *at == geo.geosetId)
                hidden.erase(at);
        }
        ImGui::PopID();
        if (geo.hidden) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("viewport.geosets.source_hidden"));
        }
    }
    ImGui::EndMenu();
}

void ViewportMenu::BuildShow() {
    auto& render = ctx_.app.Service().Settings();
    DisplayFlags df = render.GetDisplayFlags();
    bool changed = false;
    const bool effects = EffectsShown() != nullptr;
    if (!effects)
        changed |= ImGui::MenuItem(i18n::tr("menu.view.grid"), nullptr, &df.showGrid);
    // The viewer's own widget rather than a render setting, so saved apart.
    if (ImGui::MenuItem(i18n::tr("menu.view.viewcube"), nullptr, &showViewCube_))
        SaveShowViewCube(showViewCube_);
    if (!effects) {
        changed |= ImGui::MenuItem(i18n::tr("menu.view.particles"), nullptr, &df.showParticles);
        changed |= ImGui::MenuItem(i18n::tr("menu.view.ribbons"), nullptr, &df.showRibbons);
    }
    changed |= ImGui::MenuItem(i18n::tr("menu.view.events"), nullptr, &df.showEvents);
    // Not where the node bodies draw (Nodes, Animations), whose filters draw the
    // colliders and lights per kind; everywhere else they are the only way to
    // see them.
    if (!NodesShown()) {
        changed |= ImGui::MenuItem(i18n::tr("menu.debug.collisions"), nullptr, &df.showCollisions);
        changed |= ImGui::MenuItem(i18n::tr("menu.debug.lights"), nullptr, &df.showLights);
    }
    // The Mesh workspace's ghosts for the meshes the model hides at rest
    // (EDIT_MODE_MESH_DESIGN.md §4.3): a view option of the session, not saved.
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    if (edit::EditSession* session = ctx_.app.Edit().Session();
        session && state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh)
        ImGui::MenuItem(i18n::tr("viewport.show.hidden_meshes"), nullptr, &session->MeshView().hiddenMeshes);
    if (changed) {
        render.SetDisplayFlags(df);
        ctx_.MarkSettingsDirty();
    }
}

void ViewportMenu::BuildPhysics() {
    auto& render = ctx_.app.Service().Settings();
    const auto toggle = [&](const settings::BoolSetting& setting) {
        const bool on = (render.*setting.get)();
        if (ImGui::MenuItem(i18n::tr(setting.labelKey), nullptr, on)) {
            (render.*setting.set)(!on);
            ctx_.MarkSettingsDirty();
        }
    };
    for (const settings::BoolSetting* overlay : settings::kPhysicsOverlays)
        toggle(*overlay);

    // Not an overlay: this one changes the picture. A cloth solver is only
    // judgeable as a difference, so the host needs a way to put the geoset back
    // on its skinning without a rebuild.
    ImGui::Separator();
    toggle(settings::kClothDeform);

    // Everything above draws; this one *runs*. D3 builds a ragdoll on a gameplay
    // event no model file carries, so the host is the only place it can come
    // from. Per-actor, so not saved, and greyed rather than hidden so a model
    // without a rig still shows the viewer has one.
    ImGui::Separator();
    D3Wardrobe* d3 = ctx_.app.Features().D3();
    const bool hasRig = d3 && d3->HasRagdoll();
    if (ImGui::MenuItem(i18n::tr("menu.debug.physics.ragdoll"), nullptr, hasRig && d3->Ragdoll(), hasRig))
        d3->SetRagdoll(!d3->Ragdoll());
}

void ViewportMenu::BuildNodes() {
    edit::NodeViewOptions& view = ctx_.app.Edit().Session()->View();
    // The kind filters gate hover, marquee and drag alike, which is the point
    // of hiding a family. Checkboxes, not menu items, so the menu stays open
    // while several are flipped.
    ImGui::Checkbox(i18n::tr("edit.show.bones"), &view.showBones);
    ImGui::Checkbox(i18n::tr("edit.show.helpers"), &view.showHelpers);
    ImGui::Checkbox(i18n::tr("edit.show.attachments"), &view.showAttachments);
    ImGui::Checkbox(i18n::tr("edit.show.lights"), &view.showLights);
    ImGui::Checkbox(i18n::tr("edit.show.cameras"), &view.showCameras);
    ImGui::Checkbox(i18n::tr("edit.show.emitters"), &view.showEmitters);
    ImGui::Checkbox(i18n::tr("edit.show.events"), &view.showEvents);
    ImGui::Checkbox(i18n::tr("edit.show.collision"), &view.showCollision);
    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("edit.show.labels"), &view.showLabels);

    // How loudly the rig is drawn (§6). The wheel's `Show >` offers the same
    // rows over the model; this surface is for discovery and for the harness,
    // which has no pointer to flick with. Both call the same setters, so
    // neither can grow a rule the other does not have.
    //
    // Menu items rather than checkboxes, because these are radio groups; the
    // flag keeps the popup open through a run of them, as the Weights menu
    // does.
    ImGui::Separator();
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    if (ImGui::BeginMenu(i18n::tr("edit.show.depth"))) {
        // In the order of how much rig you see, which is the order `X` cycles.
        static constexpr struct {
            const char* key;
            edit::SkeletonDepth depth;
        } kDepths[] = {
            {"edit.show.depth.occlude", edit::SkeletonDepth::Occlude},
            {"edit.show.depth.ghost", edit::SkeletonDepth::Ghost},
            {"edit.show.xray", edit::SkeletonDepth::Always},
        };
        for (const auto& row : kDepths)
            if (ImGui::MenuItem(i18n::tr(row.key), nullptr, view.depth == row.depth))
                edit::SetSkeletonDepth(view, row.depth);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(i18n::tr("edit.show.detail"))) {
        if (ImGui::MenuItem(i18n::tr("edit.show.detail.focused"), nullptr,
                            view.detail == edit::NodeDetail::Focused))
            edit::SetNodeDetail(view, edit::NodeDetail::Focused);
        if (ImGui::MenuItem(i18n::tr("edit.show.detail.all"), nullptr,
                            view.detail == edit::NodeDetail::All))
            edit::SetNodeDetail(view, edit::NodeDetail::All);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(i18n::tr("edit.show.hierarchy"))) {
        // Nought through the ceiling, by number: "two hops" is the thing being
        // chosen, and no word for it is shorter or clearer than the digit.
        for (u32 hops = 0; hops <= edit::kMaxHierarchyRadius; ++hops) {
            char label[16];
            std::snprintf(label, sizeof(label), "%u", hops);
            if (ImGui::MenuItem(label, nullptr, view.hierarchyRadius == hops))
                edit::SetHierarchyRadius(view, hops);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem(i18n::tr("edit.show.dim_unrelated"), nullptr, view.dimUnrelated))
        edit::SetDimUnrelated(view, !view.dimUnrelated);
    // Latchable here and held on `Q` in the view (§6). A menu cannot hold a key
    // down, and the mode is the one thing in this list a user might want to
    // leave on while they work.
    if (ImGui::MenuItem(i18n::tr("edit.show.focus"), hotkeys::Label(hotkeys::Hotkey::IsolateHold).c_str(), view.isolateFocus))
        edit::SetIsolateFocus(view, !view.isolateFocus);
    ImGui::PopItemFlag();
    // The view's per-node sets (EDIT_MODE_WHEEL_PLAN.md §3), which the wheel
    // fills and which would otherwise have no way out but the wheel: a rig with
    // every node hidden has nothing left to right-click on.
    ImGui::Separator();
    if (ImGui::MenuItem(i18n::tr("edit.wheel.unhide_all"), hotkeys::Label(hotkeys::Hotkey::ShowAll).c_str(), false,
                        !view.hidden.Empty()))
        edit::UnhideAll(view);
    if (ImGui::MenuItem(i18n::tr("edit.wheel.unfreeze_all"), nullptr, false, !view.frozen.Empty()))
        edit::UnfreezeAll(view);
}

void ViewportMenu::BuildGraphics() {
    ViewerApp& app = ctx_.app;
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
    if (ImGui::BeginMenu(i18n::tr("menu.view.art_tier"))) {
        const std::optional<Wc3ArtTier> cur = app.Service().Settings().GetArtTier();
        for (const ArtTierChoice& c : kArtTierChoices) {
            if (ImGui::MenuItem(i18n::tr(c.key), nullptr, cur == c.tier) && cur != c.tier) {
                app.Loader().SetArtTier(c.tier);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(i18n::tr("menu.view.tileset"))) {
        const i32 count = static_cast<i32>(io::Tileset::Count);
        const i32 cur = static_cast<i32>(io::GetCurrentTileset());
        for (i32 i = 0; i < count; ++i) {
            if (ImGui::MenuItem(io::TilesetName(static_cast<io::Tileset>(i)), nullptr, i == cur)) {
                app.Service().Replaceables().SetTileset(static_cast<io::Tileset>(i));
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndMenu();
    }
}

} // namespace whiteout::flakes

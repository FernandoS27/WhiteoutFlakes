#include "ui/viewport_menu.h"
#include "ui/hotkeys.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/extents/extents_overlay.h"

#include "app/orbit_camera_input.h"
#include "app/reference_images.h"
#include "app/viewer_app.h"
#include "app/viewer_tuning.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_view.h"
#include "edit/mesh_view.h"
#include "edit/node_commands.h"
#include "edit/node_view.h"
#include "edit/normals_state.h"
#include "edit/physics_edits.h"
#include "edit/skin_state.h"
#include "edit/uv_state.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/core/debug_view.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/shadow/shadow_service.h"
#if WDX_ENABLE_M3
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#endif
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/lighting_rows.h"
#include "ui/setting_rows.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/animations/auto_camera.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workspace_ui.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/nodes/node.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

using edit::ViewMenu;
using edit::ViewRow;

constexpr const char* kViewPopup = "##viewport.view";
constexpr const char* kShadingPopup = "##viewport.shading";
constexpr const char* kShowPopup = "##viewport.show";
constexpr const char* kHiddenPopup = "##viewport.hidden";
// The submenus, by an id of their own: a shot opens them whatever the language
// their labels are in.
constexpr const char* kDebugMenu = "###viewport.debug";
constexpr const char* kLightingMenu = "###viewport.lighting";
constexpr const char* kGeosetsMenu = "###viewport.geosets";
constexpr const char* kSensitivityMenu = "###viewport.sensitivity";
constexpr const char* kReferencesMenu = "###viewport.references";

/// A model's cameras past this many scroll, and so does the view's menu.
constexpr f32 kCameraMenuRows = 14.0f;

/// The four surfaces, and the row each is.
struct SurfaceRow {
    ViewRow row;
    DebugView view;
};
constexpr SurfaceRow kSurfaces[] = {
    {ViewRow::Shaded, DebugView::Off},
    {ViewRow::Unshaded, DebugView::Albedo},
    {ViewRow::Clay, DebugView::LightingGrey},
    {ViewRow::SeeThrough, DebugView::SeeThrough},
};

/// The weight views by `core::WeightViewMode`, which the session stores, and
/// the order the menu lists them in: Off last, as the shaded model.
constexpr const char* kWeightViews[] = {
    "viewport.weights.off",   "viewport.weights.bone",     "viewport.weights.influences",
    "viewport.weights.count", "viewport.weights.problems", "viewport.weights.stretch",
};
constexpr u32 kWeightViewOrder[] = {1, 2, 3, 4, 5, 0};

constexpr const char* kBackdrops[] = {"effects.backdrop.auto", "effects.backdrop.dark", "effects.backdrop.grey",
                                      "effects.backdrop.checker", "effects.backdrop.scene"};
static_assert(std::size(kBackdrops) == static_cast<usize>(edit::EffectBackdrop::Count));

/// The eight kinds of node body, in `NodeKindGroup`'s order.
constexpr const char* kNodeKinds[] = {
    "edit.show.bones",   "edit.show.helpers",  "edit.show.attachments", "edit.show.lights",
    "edit.show.cameras", "edit.show.emitters", "edit.show.events",      "edit.show.collision",
};
static_assert(std::size(kNodeKinds) == static_cast<usize>(edit::NodeKindGroup::Count));

struct Lens {
    u32 bit;
    const char* key;
    const char* tip;
    /// The one kind it draws for, so listed only where the profile carries
    /// it; `Count` for a lens every game's effects take.
    edit::wem::NodeKind only = edit::wem::NodeKind::Count;
};
constexpr edit::wem::NodeKind kCorn = edit::wem::NodeKind::Wc3CornEmitter;
constexpr edit::wem::NodeKind kSc2System = edit::wem::NodeKind::Sc2ParticleEmitter;
constexpr Lens kLenses[] = {
    {edit::kLensRoute, "effects.lens.route", "effects.lens.route.tip"},
    {edit::kLensPaths, "effects.lens.paths", "effects.lens.paths.tip"},
    {edit::kLensAge, "effects.lens.age", "effects.lens.age.tip"},
    {edit::kLensQuads, "effects.lens.quads", "effects.lens.quads.tip"},
    {edit::kLensCells, "effects.lens.cells", "effects.lens.cells.tip"},
    {edit::kLensBounds, "effects.lens.bounds", "effects.lens.bounds.tip"},
    {edit::kLensEdges, "effects.lens.edges", "effects.lens.edges.tip"},
    {edit::kLensPoints, "effects.lens.points", "effects.lens.points.tip", kCorn},
    {edit::kLensBirths, "effects.lens.births", "effects.lens.births.tip", kSc2System},
    {edit::kLensVelocity, "effects.lens.velocity", "effects.lens.velocity.tip", kSc2System},
    {edit::kLensCollisions, "effects.lens.collisions", "effects.lens.collisions.tip", kSc2System},
    {edit::kLensDrawOrder, "effects.lens.draw_order", "effects.lens.draw_order.tip", kSc2System},
    {edit::kLensChildren, "effects.lens.children", "effects.lens.children.tip", kSc2System},
    {edit::kLensForces, "effects.lens.forces", "effects.lens.forces.tip", kSc2System},
};

constexpr i32 kHighestLod = 3;

using form_kit::T;

/// A model camera's name, or its number when the file gave it none.
std::string CameraName(const std::vector<CameraPreset>& presets, i32 index) {
    const std::string& name = presets[static_cast<usize>(index)].name;
    if (!name.empty())
        return name;
    char numbered[64];
    std::snprintf(numbered, sizeof(numbered), "%s %d", T("edit.kind.camera"), index + 1);
    return numbered;
}

ImU32 ToU32(const ui::Rgba& c) {
    return ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, c.a));
}

/// One of a few: picking it closes the menu, as a choice made.
bool Radio(const char* label, bool selected, const char* shortcut = nullptr) {
    if (!ImGui::MenuItem(label, shortcut, selected))
        return false;
    ImGui::CloseCurrentPopup();
    return true;
}

/// A choice of a few on one line: what it is, then a small button for each
/// with the current one lit. The index picked this frame, or -1.
i32 PickLine(const char* label, std::span<const char* const> choices, i32 current) {
    ImGui::TextUnformatted(label);
    i32 picked = -1;
    for (i32 i = 0; i < static_cast<i32>(choices.size()); ++i) {
        ImGui::SameLine();
        const bool lit = i == current;
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        ImGui::PushID(i);
        if (ImGui::SmallButton(choices[i]))
            picked = i;
        ImGui::PopID();
        if (lit)
            ImGui::PopStyleColor();
    }
    return picked;
}

/// Whether @p game has a setting its models are lit by: the others are lit one
/// way, by a light of their own.
bool HasLighting(ProductId game) {
    switch (game) {
    case ProductId::D2r:
    case ProductId::Overwatch:
        return false;
    default:
        return true;
    }
}

void ItemTip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

/// The Workshop tool @p row belongs to: another tool's is absent.
std::optional<WorkshopState::Tool> ToolOf(ViewRow row) {
    switch (row) {
    case ViewRow::ExtentsBoxes:
        return WorkshopState::Tool::Extents;
    case ViewRow::SoftMarks:
        return WorkshopState::Tool::SoftBody;
    case ViewRow::ExplodedView:
    case ViewRow::PieceLook:
        return WorkshopState::Tool::Fracture;
    case ViewRow::PortraitMask:
    case ViewRow::Thirds:
    case ViewRow::PortraitLighting:
        return WorkshopState::Tool::Portrait;
    default:
        return std::nullopt;
    }
}

struct ExtentsBox {
    const char* key;
    const char* tip;
    u32 rgba; ///< The ink it is drawn in; 0 for the spheres, each in its box's.
    bool edit::ExtentsToolState::*shown;
};
constexpr ExtentsBox kExtentsBoxes[] = {
    {"extents.animation", "extents.animation.tip", kExtentsAnimationRgba, &edit::ExtentsToolState::showAnimation},
    {"extents.model", "extents.model.tip", kExtentsModelRgba, &edit::ExtentsToolState::showModel},
    {"extents.geosets", "extents.geosets.tip", kExtentsGeosetRgba, &edit::ExtentsToolState::showGeosets},
    {"extents.measured", "extents.measured.tip", kExtentsMeasuredRgba, &edit::ExtentsToolState::showMeasured},
    {"extents.spheres", "extents.spheres.tip", 0, &edit::ExtentsToolState::showSpheres},
};

struct SoftMark {
    const char* key;
    const char* tip;
    u8 bit;
};
constexpr SoftMark kSoftMarks[] = {
    {"soft.show.lumps", "soft.show.lumps.tip", WorkshopState::Soft::Lumps},
    {"soft.show.softness", "soft.show.softness.tip", WorkshopState::Soft::Softness},
    {"soft.show.lanes", "soft.show.lanes.tip", WorkshopState::Soft::Lanes},
    {"soft.show.inside", "soft.show.inside.tip", WorkshopState::Soft::Inside},
    {"soft.show.goal", "soft.show.goal.tip", WorkshopState::Soft::Goal},
};

} // namespace

ViewportMenu::ViewportMenu(UiContext& ctx) : ctx_(ctx), showViewCube_(LoadShowViewCube()) {}

ViewportMenu::Frame ViewportMenu::FrameNow() const {
    Frame frame;
    // What is on screen: a document that is not being edited is in Preview,
    // whatever its field says.
    frame.workspace = ctx_.app.Edit().ActiveWorkspace();
    frame.session = ctx_.app.Edit().Session();
    frame.resolved = edit::ResolveViewport(frame.workspace, ctx_.app.Views(), frame.session);
    return frame;
}

const char* ViewportMenu::ViewName(DebugView view) const {
    for (const SurfaceRow& surface : kSurfaces)
        if (surface.view == view)
            return T(edit::InfoOf(surface.row).key);
    const DebugViewFamily family =
        ctx_.app.Service().DebugFamilyOf(ctx_.app.Documents().ActiveState().focusActor);
    for (const edit::DebugViewRow& row : edit::DebugViewRows())
        if (row.view == view)
            return T(family == DebugViewFamily::Pbr ? row.pbrKey : row.legacyKey);
    return T("viewport.shading.shaded");
}

std::string ViewportMenu::ViewText() {
    ViewerApp& app = ctx_.app;
    const std::vector<CameraPreset>& presets = app.Playback().CameraPresets();
    const std::optional<i32> camera = app.Playback().ActiveCameraPreset();
    // The free camera by its lens, as the view is drawn through it now.
    const bool orthographic = app.Service().SceneAt(app.ViewScene()).Camera().IsOrthographic();
    std::string text = camera && *camera < static_cast<i32>(presets.size())
                           ? CameraName(presets, *camera)
                           : std::string(T(orthographic ? "viewport.view.orthographic" : "viewport.view.perspective"));
    // The Portrait Maker looks through its camera without a preset.
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    if (session && state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
        state.workshop->tool == WorkshopState::Tool::Portrait) {
        const auto& tree = session->Document().models[session->ModelIndex()].nodes;
        const u32 portrait = PortraitOverlay::CameraOf(tree, *state.workshop, session->DrawnProfile());
        if (portrait < tree.size())
            text = tree.nodes[portrait].name;
    }
    // A view that keys its camera when moved says so beside the camera.
    if (AutoCamera::On(app))
        text += std::string(" \xC2\xB7 ") + T("viewport.view.auto_camera.plate");
    return text;
}

std::string ViewportMenu::ShadingText(const Frame& frame) {
    std::string text;
    if (frame.workspace == Workspace::Skin && frame.session) {
        // The weight view lies over the surface: Off, the plate names the
        // surface, and a surface other than Shaded is said before the view.
        const u32 view = std::min<u32>(frame.session->SkinView().view, static_cast<u32>(std::size(kWeightViews)) - 1);
        if (view == 0 || frame.resolved.view != DebugView::Off)
            text = ViewName(frame.resolved.view);
        if (view != 0)
            text += std::string(text.empty() ? "" : " \xC2\xB7 ") + T("viewport.weights") + " \xC2\xB7 " +
                    T(kWeightViews[view]);
    } else if (frame.workspace == Workspace::Effects && frame.session) {
        // The stage draws no model: the plate says what it is drawn on.
        const usize backdrop = std::min<usize>(static_cast<usize>(frame.session->EffectView().backdrop),
                                               std::size(kBackdrops) - 1);
        text = std::string(T("effects.backdrop")) + " \xC2\xB7 " + T(kBackdrops[backdrop]);
    } else if (frame.resolved.view == DebugView::UvChecker || frame.resolved.view == DebugView::UvChecker2) {
        text = frame.workspace == Workspace::Uv ? T("uv.window.backdrop.checker") : ViewName(frame.resolved.view);
    } else {
        text = ViewName(frame.resolved.view);
    }
    if (frame.resolved.edges)
        text += std::string(" + ") + T("viewport.shading.edges");
    if (frame.resolved.vertices)
        text += std::string(" + ") + T("viewport.shading.vertices");
    // A level pinned is part of what is drawn; the renderer's own pick, and an
    // edited document as it is, are not said.
    const i32 preview = static_cast<i32>(ctx_.app.Edit().LodPreview());
    const i32 level = frame.session ? (preview > 0 ? preview : -1) : frame.resolved.lod;
    if (level >= 0)
        text += std::string(" \xC2\xB7 ") + T("menu.debug.lod") + " " + std::to_string(level);
    return text;
}

bool ViewportMenu::PlateButton(const char* id, int icon, const char* text, bool open, bool struck) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 h = ImGui::GetFrameHeight();
    const f32 pad = style.FramePadding.x;
    const f32 glyph = ui::IconSmall();
    const f32 caret = h * 0.26f;
    const bool hasIcon = static_cast<ui::Icon>(icon) != ui::Icon::None;
    const ImVec2 textSize = text ? ImGui::CalcTextSize(text) : ImVec2(0.0f, 0.0f);
    // A plate with a glyph and no caret is a switch; one with a caret opens.
    const bool opens = !struck && (text != nullptr || !hasIcon);
    f32 width = pad;
    if (hasIcon)
        width += glyph + pad;
    if (text)
        width += textSize.x + pad;
    if (opens)
        width += caret + pad;
    const ImVec2 size(width, h);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool lit = open || ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y),
                      lit ? ImGui::GetColorU32(ImGuiCol_ButtonHovered) : ToU32(ui::kViewportLabelPlate),
                      style.FrameRounding);
    // The plate is dark under either interface; lit, it is the interface's own.
    const ImU32 ink = lit ? ImGui::GetColorU32(ImGuiCol_Text) : ui::WellInk();
    const f32 midY = at.y + h * 0.5f;
    f32 x = at.x + pad;
    if (hasIcon) {
        ui::DrawIcon(dl, static_cast<ui::Icon>(icon), ImVec2(x + glyph * 0.5f, midY), glyph, ink);
        x += glyph + pad;
    }
    if (text) {
        dl->AddText(ImVec2(x, midY - textSize.y * 0.5f), ink, text);
        x += textSize.x + pad;
    }
    if (opens) {
        const f32 cx = x + caret * 0.5f;
        dl->AddTriangleFilled(ImVec2(cx - caret * 0.5f, midY - caret * 0.3f),
                              ImVec2(cx + caret * 0.5f, midY - caret * 0.3f), ImVec2(cx, midY + caret * 0.35f), ink);
    }
    return clicked;
}

void ViewportMenu::Build(UiFrame& ui) {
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
        Frame frame = FrameNow();
        frame.module = &ui.Module(frame.workspace);
        const f32 gap = ImGui::GetStyle().ItemInnerSpacing.x;
        // One plate's menu: opened by its click or held by a shot, and hung
        // under the plate. The anchor is read before anything else is
        // submitted, the tooltip included.
        const auto menu = [&](Plate plate, const char* popup, const ui::PopupAnchor& anchor, bool clicked,
                              bool hovered, const char* tip, ViewMenu which) {
            if (clicked)
                ImGui::OpenPopup(popup);
            if (shotPlate_ == plate)
                ImGui::OpenPopup(popup, ImGuiPopupFlags_NoReopen);
            if (hovered && !ImGui::IsPopupOpen(popup))
                ImGui::SetTooltip("%s", T(tip));
            ui::SetNextPopupUnder(anchor);
            if (which == ViewMenu::View)
                ImGui::SetNextWindowSizeConstraints(
                    ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetFrameHeightWithSpacing() * kCameraMenuRows));
            if (ImGui::BeginPopup(popup)) {
                BuildMenu(which, frame);
                ImGui::EndPopup();
            }
        };

        // Through what.
        viewText_ = ViewText();
        {
            const bool clicked = PlateButton("##plate.view", static_cast<int>(ui::Icon::Cube), viewText_.c_str(),
                                             ImGui::IsPopupOpen(kViewPopup));
            const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
            menu(Plate::View, kViewPopup, anchor, clicked, ImGui::IsItemHovered(), "viewport.view.tip", ViewMenu::View);
        }
        // Drawn how.
        ImGui::SameLine(0.0f, gap);
        shadingText_ = ShadingText(frame);
        {
            const bool clicked = PlateButton("##plate.shading", static_cast<int>(ui::Icon::Material),
                                             shadingText_.c_str(), ImGui::IsPopupOpen(kShadingPopup));
            const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
            menu(Plate::Shading, kShadingPopup, anchor, clicked, ImGui::IsItemHovered(), "viewport.shading.tip",
                 ViewMenu::Shading);
        }
        // What else: an eye that turns it all off and on, and its list.
        ImGui::SameLine(0.0f, gap);
        {
            const bool off = ctx_.app.Views().overlaysOff;
            const bool eye = PlateButton("##plate.eye", static_cast<int>(off ? ui::Icon::Hidden : ui::Icon::Visible),
                                         nullptr, false, /*struck=*/true);
            const bool eyeHovered = ImGui::IsItemHovered();
            const ui::PopupAnchor eyeAnchor = ui::ItemPopupAnchor();
            if (eye)
                ToggleOverlays();
            if (eyeHovered)
                ImGui::SetTooltip("%s", hotkeys::WithKeys(T("viewport.show.eye.tip"), hotkeys::Hotkey::ViewOverlays).c_str());
            ImGui::SameLine(0.0f, 0.0f);
            const bool clicked = PlateButton("##plate.show", static_cast<int>(ui::Icon::None), nullptr,
                                             ImGui::IsPopupOpen(kShowPopup));
            ui::PopupAnchor anchor = ui::ItemPopupAnchor();
            // Under the two halves, as one plate.
            anchor.min.x = eyeAnchor.min.x;
            menu(Plate::Show, kShowPopup, anchor, clicked, ImGui::IsItemHovered(), "viewport.show.tip", ViewMenu::Show);
        }
        BuildHiddenChip(frame);
    }
    ImGui::End();
}

void ViewportMenu::BuildMenu(ViewMenu menu, const Frame& frame) {
    const PlaybackController& playback = ctx_.app.Playback();
    // A toggle keeps its menu open, so several can be flipped; a choice of one
    // closes it itself.
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    i32 group = -1;
    for (const ViewRow row : edit::RowsOf(frame.workspace)) {
        const edit::ViewRowInfo& info = edit::InfoOf(row);
        if (info.menu != menu)
            continue;
        // A row the document cannot answer is absent, as one the workspace
        // has no use for is.
        if ((row == ViewRow::Cameras || row == ViewRow::AutoCamera) && playback.CameraPresets().empty())
            continue;
        // Offered where there IS a classic file to show: a document that
        // carries the profile.
        if (row == ViewRow::WrittenAs &&
            !(frame.session && frame.session->Document().carries(edit::wem::ProfileId::Wc3Classic)))
            continue;
        if (const std::optional<WorkshopState::Tool> tool = ToolOf(row);
            tool && !(frame.session && ctx_.app.Edit().Workshop().tool == *tool))
            continue;
        if (row == ViewRow::Lighting && !HasLighting(ctx_.app.Service().SceneAt(ctx_.app.ViewScene()).Product()))
            continue;
        // An `.m3` export writes no ladder, so there is no level to preview.
        if (row == ViewRow::Lod && frame.session && !edit::WritesLevelLadder(frame.session->DrawnProfile()))
            continue;
        // A pivot rig binds at its rest: there is no other pose to draw.
        if (row == ViewRow::BindPose &&
            !(frame.session && frame.session->ModelIndex() < frame.session->Document().models.size() &&
              frame.session->Document().models[frame.session->ModelIndex()].nodes.rig ==
                  edit::wem::RigConvention::ExplicitBind))
            continue;
        if (group >= 0 && info.group != group)
            ImGui::Separator();
        group = info.group;
        // The eye is off: what it hides is not there to tick.
        const bool hiddenByEye = ctx_.app.Views().overlaysOff && edit::EyeHides(row);
        ImGui::BeginDisabled(hiddenByEye);
        ImGui::PushID(static_cast<int>(row));
        BuildRow(row, frame);
        ImGui::PopID();
        ImGui::EndDisabled();
    }
    ImGui::PopItemFlag();
}

void ViewportMenu::BuildSurface(ViewRow row, DebugView view, const Frame& frame) {
    edit::ViewportState& state = ctx_.app.Views().Of(frame.workspace);
    if (!Radio(T(edit::InfoOf(row).key), frame.resolved.view == view))
        return;
    // The workspace's own surface stands down for one of the four, or is it.
    if (frame.workspace == Workspace::Normals && frame.session) {
        edit::NormalsViewOptions& options = frame.session->State<edit::NormalsViewOptions>();
        options.clay = view == DebugView::LightingGrey;
        // Clay is the option's here, never the state's: taken off again by
        // the wheel, the view goes back to what the state has.
        state.view = options.clay ? DebugView::Off : view;
    } else {
        if (frame.workspace == Workspace::Uv && frame.session &&
            frame.session->UvView().backdrop == edit::UvBackdrop::Checker)
            frame.session->UvView().backdrop = edit::UvBackdrop::Texture;
        state.view = view;
    }
    ctx_.MarkSettingsDirty();
}

void ViewportMenu::FlagRow(ViewRow row, const Frame& frame, const char* disabledTip) {
    const edit::ViewRowInfo& info = edit::InfoOf(row);
    const auto flag = static_cast<edit::ShowFlag>(info.flag);
    edit::ViewportStates& states = ctx_.app.Views();
    const bool on = states.Shown(frame.workspace, flag);
    if (ImGui::MenuItem(T(info.key), nullptr, on, disabledTip == nullptr)) {
        states.SetShown(frame.workspace, flag, !on);
        ctx_.MarkSettingsDirty();
    }
    if (disabledTip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", disabledTip);
}

#if defined(_MSC_VER)
#pragma warning(push)
// A row added to the table without a case below does not compile.
#pragma warning(error : 4062)
#endif
void ViewportMenu::BuildRow(ViewRow row, const Frame& frame) {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = frame.session;
    edit::ViewportState& state = app.Views().Of(frame.workspace);
    const char* label = T(edit::InfoOf(row).key);
    switch (row) {
    // ---- View -----------------------------------------------------------------
    case ViewRow::Perspective:
    case ViewRow::Orthographic: {
        // The free camera through either lens; a model's camera has its own.
        PlaybackController& playback = app.Playback();
        const bool free = !playback.ActiveCameraPreset();
        const bool wanted = row == ViewRow::Orthographic;
        const char* blocked = wanted ? app.OrthographicBlocked() : nullptr;
        const bool now = app.Views().orthographic && !app.OrthographicBlocked();
        if (ImGui::MenuItem(label, nullptr, free && now == wanted, blocked == nullptr)) {
            ImGui::CloseCurrentPopup();
            if (!free)
                playback.ActivateCameraPreset(std::nullopt);
            app.Views().orthographic = wanted;
            ctx_.MarkSettingsDirty();
        }
        if (blocked)
            ItemTip(blocked);
        break;
    }
    case ViewRow::Cameras:
        BuildCameras();
        break;
    case ViewRow::AutoCamera: {
        // Greyed while the view is the free camera's: it has no keys to set.
        // The tick stays, for the next camera looked through.
        const char* blocked = AutoCamera::Blocked(app);
        bool& on = app.Views().autoCamera;
        if (ImGui::MenuItem(label, nullptr, on, blocked == nullptr))
            on = !on;
        ItemTip(blocked ? blocked : "viewport.view.auto_camera.tip");
        break;
    }
    case ViewRow::ViewCube:
        // The viewer's own widget rather than a render setting, so saved apart.
        if (ImGui::MenuItem(label, nullptr, &showViewCube_))
            SaveShowViewCube(showViewCube_);
        break;
    case ViewRow::Sensitivity:
        BuildSensitivity();
        break;
    case ViewRow::Background: {
        // The stage is drawn on a backdrop of its own unless that is this one.
        const bool covered = frame.workspace == Workspace::Effects && session &&
                             session->EffectView().backdrop != edit::EffectBackdrop::Scene;
        ImGui::BeginGroup();
        ImGui::BeginDisabled(covered);
        if (ui::BackgroundRow(app.Service().Settings(), /*swatchAlone=*/true))
            ctx_.MarkSettingsDirty();
        ImGui::EndDisabled();
        ImGui::EndGroup();
        if (covered && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s",
                              i18n::Formatted("viewport.view.background.stage", T("effects.backdrop.scene")).c_str());
        break;
    }

    // ---- Shading --------------------------------------------------------------
    case ViewRow::Shaded:
        BuildSurface(row, DebugView::Off, frame);
        break;
    case ViewRow::Unshaded:
        BuildSurface(row, DebugView::Albedo, frame);
        break;
    case ViewRow::Clay:
        BuildSurface(row, DebugView::LightingGrey, frame);
        ItemTip(frame.workspace == Workspace::Normals ? "edit.normals.view.clay.tip" : "viewport.shading.clay.tip");
        break;
    case ViewRow::SeeThrough:
        BuildSurface(row, DebugView::SeeThrough, frame);
        break;
    case ViewRow::UvChecker:
        // The UV window's strip writes the same field: one state, two places
        // it shows, on the set the workspace is editing.
        if (session && Radio(label, session->UvView().backdrop == edit::UvBackdrop::Checker))
            session->UvView().backdrop = edit::UvBackdrop::Checker;
        break;
    case ViewRow::WeightViews: {
        if (!session)
            break;
        edit::SkinViewOptions& view = session->SkinView();
        for (const u32 mode : kWeightViewOrder)
            if (Radio(T(kWeightViews[mode]), view.view == mode))
                view.view = mode;
        break;
    }
    case ViewRow::Backdrop: {
        if (!session)
            break;
        edit::EffectViewOptions& view = session->EffectView();
        for (u8 b = 0; b < static_cast<u8>(edit::EffectBackdrop::Count); ++b)
            if (Radio(T(kBackdrops[b]), view.backdrop == static_cast<edit::EffectBackdrop>(b)))
                view.backdrop = static_cast<edit::EffectBackdrop>(b);
        break;
    }
    case ViewRow::Edges:
        if (ImGui::MenuItem(label, hotkeys::Label(hotkeys::Hotkey::ViewEdges).c_str(),
                            edit::EdgesTick(state, edit::CageOf(frame.workspace, app.Views(), session))))
            ToggleEdges();
        ItemTip(frame.workspace == Workspace::Uv ? "viewport.shading.edges.uv_tip" : "viewport.shading.edges.tip");
        break;
    case ViewRow::Vertices:
        if (ImGui::MenuItem(label, nullptr,
                            &edit::VerticesTick(state, edit::CageOf(frame.workspace, app.Views(), session))))
            ctx_.MarkSettingsDirty();
        ItemTip("viewport.shading.vertices.tip");
        break;
    case ViewRow::Backfaces:
        if (ImGui::MenuItem(label, nullptr, &state.backfaces))
            ctx_.MarkSettingsDirty();
        ItemTip("viewport.shading.backfaces.tip");
        break;
    case ViewRow::NormalMaps: {
        if (!session)
            break;
        // Clay's own row: the same grey, with the maps the rebuild left out
        // put back. Nothing to put back under any other surface.
        edit::NormalsViewOptions& options = session->State<edit::NormalsViewOptions>();
        ImGui::MenuItem(label, nullptr, &options.normalMaps, options.clay);
        ItemTip("viewport.shading.normal_maps.tip");
        break;
    }
    case ViewRow::WeightOpacity:
        if (session) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            ui::SliderFloat(label, &session->SkinView().opacity, 0.0f, 1.0f, "%.2f");
        }
        break;
    case ViewRow::WeightContours:
        if (session)
            ImGui::MenuItem(label, nullptr, &session->SkinView().contours);
        break;
    case ViewRow::Exposure:
        BuildExposure(frame);
        break;
    case ViewRow::Lighting:
        BuildLighting();
        break;
    case ViewRow::WrittenAs:
        if (session)
            BuildWrittenAs(*session);
        break;
    case ViewRow::DebugViews:
        BuildDebugViews(frame);
        break;
    case ViewRow::Lod:
        BuildLod(frame);
        break;

    // ---- Show -----------------------------------------------------------------
    case ViewRow::Grid:
        // The stage's ground grid is its own.
        if (frame.workspace == Workspace::Effects && session)
            ImGui::MenuItem(T("effects.grid"), nullptr, &session->EffectView().grid);
        else
            FlagRow(row, frame);
        break;
    case ViewRow::Particles:
    case ViewRow::Ribbons: {
        // A surface other than Shaded is a debug frame, which draws no
        // effects: the row says so rather than staying ticked and doing nothing.
        char tip[192];
        const bool hidden = !renderer::core::ResolveDebugFrameView(frame.resolved.view).effects;
        if (hidden)
            std::snprintf(tip, sizeof(tip), T("viewport.show.hidden_by_surface"), ViewName(frame.resolved.view));
        FlagRow(row, frame, hidden ? tip : nullptr);
        break;
    }
    case ViewRow::References:
        BuildReferences(frame);
        break;
    case ViewRow::Events:
    case ViewRow::Collisions:
    case ViewRow::Lights:
    case ViewRow::Physics:
        FlagRow(row, frame);
        break;
    case ViewRow::Geosets:
        BuildGeosets();
        break;
    case ViewRow::NodeKinds: {
        if (!session)
            break;
        // The kind filters gate hover, marquee and drag alike, which is the
        // point of hiding a family.
        edit::NodeViewOptions& view = session->View();
        if (ImGui::BeginTable("##kinds", 2, ImGuiTableFlags_SizingFixedFit)) {
            for (u32 g = 0; g < static_cast<u32>(edit::NodeKindGroup::Count); ++g) {
                ImGui::TableNextColumn();
                const auto group = static_cast<edit::NodeKindGroup>(g);
                bool shown = edit::GroupShown(view, group);
                if (ImGui::Checkbox(T(kNodeKinds[g]), &shown))
                    edit::SetGroupShown(view, group, shown);
            }
            ImGui::EndTable();
        }
        break;
    }
    case ViewRow::Names:
        if (session)
            ImGui::MenuItem(label, nullptr, &session->View().showLabels);
        break;
    case ViewRow::BindPose:
        if (session)
            ImGui::MenuItem(label, nullptr, &session->View().showBind);
        break;
    case ViewRow::Bones:
        if (session)
            ImGui::MenuItem(label, nullptr, frame.workspace == Workspace::Skin ? &session->SkinView().bones
                                                                               : &session->View().workshopBones);
        break;
    case ViewRow::SolidBones:
        if (session) {
            ImGui::MenuItem(label, nullptr, &session->View().solidBones);
            ItemTip("edit.show.solid_bones.tip");
        }
        break;
    case ViewRow::Depth: {
        if (!session)
            break;
        // In the order of how much rig you see, which is the order `X` cycles.
        const char* choices[] = {T("edit.show.depth.occlude"), T("edit.show.depth.ghost"), T("edit.show.xray")};
        // Skin's is its own, so Nodes and Animations keep theirs.
        const bool skin = frame.workspace == Workspace::Skin;
        const i32 current = skin ? session->SkinView().depth : static_cast<i32>(session->View().depth);
        if (const i32 picked = PickLine(label, choices, current); picked >= 0) {
            if (skin)
                session->SkinView().depth = static_cast<u8>(picked);
            else
                edit::SetSkeletonDepth(session->View(), static_cast<edit::SkeletonDepth>(picked));
        }
        if (!skin) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", hotkeys::Label(hotkeys::Hotkey::CycleDepth).c_str());
        }
        break;
    }
    case ViewRow::HiddenMeshes:
        // The ghosts of the meshes the model hides at rest: a view option of
        // the session, each workspace's own.
        if (session)
            ImGui::MenuItem(label, nullptr,
                            frame.workspace == Workspace::Skin ? &session->SkinView().hiddenMeshes
                                                               : &session->MeshView().hiddenMeshes);
        break;
    case ViewRow::Points: {
        if (!session)
            break;
        const char* choices[] = {T("viewport.weights.points.selected"), T("viewport.weights.points.all"),
                                 T("viewport.weights.points.none")};
        if (const i32 picked = PickLine(label, choices, session->SkinView().points); picked >= 0)
            session->SkinView().points = static_cast<u8>(picked);
        break;
    }
    case ViewRow::Stretch:
        if (session) {
            ImGui::MenuItem(label, nullptr, &session->UvView().stretch);
            ItemTip("uv.window.stretch.tip");
        }
        break;
    case ViewRow::StretchOver:
        // Never dim: Check's Stretched row goes by it with the heat off too.
        if (session) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            ui::SliderFloat(label, &session->UvView().stretchThreshold, 1.05f, 4.0f, "%.2f",
                            ImGuiSliderFlags_AlwaysClamp);
            ItemTip("uv.window.stretch_over.tip");
        }
        break;
    case ViewRow::HardEdges:
    case ViewRow::Groups:
    case ViewRow::Lines: {
        if (!session)
            break;
        edit::NormalsViewOptions& options = session->State<edit::NormalsViewOptions>();
        bool& field = row == ViewRow::HardEdges ? options.hardEdges
                      : row == ViewRow::Groups  ? options.groups
                                                : options.lines;
        // The cage's own edges in bold: nothing to draw them on without it.
        const bool bare = row == ViewRow::HardEdges && !frame.resolved.cage;
        ImGui::MenuItem(label, nullptr, &field, !bare);
        ItemTip(bare                      ? "edit.normals.view.hard.no_edges"
                : row == ViewRow::HardEdges ? "edit.normals.view.hard.tip"
                : row == ViewRow::Groups  ? "edit.normals.view.groups.tip"
                                          : "edit.normals.view.lines.tip");
        break;
    }
    case ViewRow::LineLength: {
        if (!session)
            break;
        // The tangents' lines are drawn by it too.
        edit::NormalsViewOptions& options = session->State<edit::NormalsViewOptions>();
        ImGui::BeginDisabled(!options.lines && options.tangents != edit::TangentShow::Lines);
        f32 length = options.lineLength * 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (ui::SliderFloat(label, &length, 0.5f, 20.0f, "%.1f%%", ImGuiSliderFlags_AlwaysClamp))
            options.lineLength = length / 100.0f;
        ImGui::EndDisabled();
        ItemTip("edit.normals.view.line_length.tip");
        break;
    }
    case ViewRow::Tangents: {
        if (!session)
            break;
        edit::NormalsViewOptions& options = session->State<edit::NormalsViewOptions>();
        const char* choices[] = {T("edit.normals.tangents.show.off"), T("edit.normals.tangents.show.lines"),
                                 T("edit.normals.tangents.show.mirrored")};
        if (const i32 picked = PickLine(label, choices, static_cast<i32>(options.tangents)); picked >= 0)
            options.tangents = static_cast<edit::TangentShow>(picked);
        break;
    }
    case ViewRow::Joints:
    case ViewRow::Cloth:
    case ViewRow::Drivers: {
        if (!session)
            break;
        edit::PhysicsViewOptions& view = session->PhysicsView();
        bool& field = row == ViewRow::Joints ? view.showJoints : row == ViewRow::Cloth ? view.showCloth : view.showDrivers;
        ImGui::MenuItem(label, nullptr, &field);
        ItemTip(row == ViewRow::Joints ? "physics.show_joints.tip"
                : row == ViewRow::Cloth ? "physics.show_cloth.tip"
                                        : "physics.show_drivers.tip");
        break;
    }
    case ViewRow::Lenses: {
        if (!session)
            break;
        // Any combination; Edges for a ribbon, Points for PopcornFX and the
        // last six for a StarCraft II system, each only where the game has it.
        edit::EffectViewOptions& view = session->EffectView();
        ImGui::TextDisabled("%s", label);
        if (ImGui::BeginTable("##lenses", 2, ImGuiTableFlags_SizingFixedFit)) {
            for (const Lens& lens : kLenses) {
                if (lens.only != edit::wem::NodeKind::Count &&
                    !edit::wem::CarriesNodeKind(session->DrawnProfile(), lens.only))
                    continue;
                ImGui::TableNextColumn();
                bool on = (view.lenses & lens.bit) != 0;
                if (ImGui::Checkbox(T(lens.key), &on))
                    view.lenses = on ? view.lenses | lens.bit : view.lenses & ~lens.bit;
                ItemTip(lens.tip);
            }
            ImGui::EndTable();
        }
        break;
    }
    case ViewRow::FlightLines:
    case ViewRow::Sweep: {
        if (!session)
            break;
        edit::EffectViewOptions& view = session->EffectView();
        ImGui::MenuItem(label, nullptr, row == ViewRow::FlightLines ? &view.flightLines : &view.sweep);
        ItemTip(row == ViewRow::FlightLines ? "effects.flight_lines.tip" : "effects.sweep.tip");
        break;
    }
    case ViewRow::GizmoShapes: {
        if (!session)
            break;
        edit::EffectViewOptions& view = session->EffectView();
        const char* choices[] = {T("effects.shapes.active"), T("effects.shapes.all")};
        if (const i32 picked = PickLine(label, choices, view.allShapes ? 1 : 0); picked >= 0)
            view.allShapes = picked == 1;
        break;
    }
    // The posing aids, through the setters Animate ▸ uses.
    case ViewRow::MotionTrail:
    case ViewRow::ChannelPips:
    case ViewRow::KeyedRing: {
        if (!session)
            break;
        edit::NodeViewOptions& view = session->View();
        if (row == ViewRow::MotionTrail && ImGui::MenuItem(label, nullptr, view.motionTrail))
            edit::SetMotionTrail(view, !view.motionTrail);
        if (row == ViewRow::ChannelPips && ImGui::MenuItem(label, nullptr, view.channelPips))
            edit::SetChannelPips(view, !view.channelPips);
        if (row == ViewRow::KeyedRing && ImGui::MenuItem(label, nullptr, view.keyedRing))
            edit::SetKeyedRing(view, !view.keyedRing);
        break;
    }
    case ViewRow::Ghosts: {
        if (!session)
            break;
        const char* choices[] = {T("viewport.show.ghosts.off"), "1", "2", "3", "4"};
        static_assert(std::size(choices) == edit::kMaxGhostPoses + 1u);
        if (const i32 picked = PickLine(label, choices, session->View().ghostPoses); picked >= 0)
            edit::SetGhostPoses(session->View(), static_cast<u32>(picked));
        break;
    }
    case ViewRow::GhostEvery: {
        if (!session)
            break;
        char two[48], five[48];
        std::snprintf(two, sizeof(two), T("viewport.show.ghost_every.frames"), 2);
        std::snprintf(five, sizeof(five), T("viewport.show.ghost_every.frames"), 5);
        const char* choices[] = {T("viewport.show.ghost_every.keys"), T("viewport.show.ghost_every.frame"), two, five};
        static_assert(std::size(choices) == std::size(edit::kGhostEveryChoices));
        i32 current = -1;
        for (i32 i = 0; i < static_cast<i32>(std::size(choices)); ++i)
            if (edit::kGhostEveryChoices[i] == session->View().ghostEvery)
                current = i;
        if (const i32 picked = PickLine(label, choices, current); picked >= 0)
            edit::SetGhostEvery(session->View(), edit::kGhostEveryChoices[picked]);
        ItemTip("viewport.show.ghost_every.tip");
        break;
    }
    case ViewRow::GhostStyle: {
        if (!session)
            break;
        const char* choices[] = {T("viewport.show.ghost_style.bones"), T("viewport.show.ghost_style.outline"),
                                 T("viewport.show.ghost_style.both")};
        if (const i32 picked = PickLine(label, choices, static_cast<i32>(session->View().ghostStyle)); picked >= 0)
            edit::SetGhostStyle(session->View(), static_cast<edit::GhostStyle>(picked));
        ItemTip("viewport.show.ghost_style.tip");
        break;
    }

    // ---- The Workshop's, for the tool that is up ------------------------------
    case ViewRow::ExtentsBoxes: {
        if (!session)
            break;
        edit::ExtentsToolState& tool = app.Edit().Workshop().extents;
        ImGui::TextDisabled("%s", label);
        for (const ExtentsBox& box : kExtentsBoxes) {
            ImGui::AlignTextToFramePadding();
            if (box.rgba != 0)
                ui::InkDash(box.rgba);
            else
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 0.8f +
                                     ImGui::GetStyle().ItemSpacing.x);
            ImGui::Checkbox(T(box.key), &(tool.*box.shown));
            ItemTip(box.tip);
        }
        break;
    }
    case ViewRow::SoftMarks: {
        if (!session)
            break;
        u8& show = app.Edit().Workshop().soft.show;
        ImGui::TextDisabled("%s", label);
        for (const SoftMark& mark : kSoftMarks) {
            bool on = (show & mark.bit) != 0;
            if (ImGui::Checkbox(T(mark.key), &on))
                show = static_cast<u8>(on ? show | mark.bit : show & ~mark.bit);
            ItemTip(mark.tip);
        }
        break;
    }
    case ViewRow::ExplodedView:
    case ViewRow::PortraitMask: {
        if (!session)
            break;
        WorkshopState& ws = app.Edit().Workshop();
        f32& share = row == ViewRow::ExplodedView ? ws.fracture.exploded : ws.portraitMask;
        f32 percent = share * 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (ui::SliderFloat(label, &percent, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            share = percent / 100.0f;
        ItemTip(row == ViewRow::ExplodedView ? "fracture.exploded.tip" : "portrait.mask.tip");
        break;
    }
    case ViewRow::PieceLook: {
        if (!session)
            break;
        u8& look = app.Edit().Workshop().fracture.show;
        const char* choices[] = {T("fracture.show.colours"), T("fracture.show.textures")};
        if (const i32 picked = PickLine(label, choices, look); picked >= 0 && picked != look) {
            look = static_cast<u8>(picked);
            app.Edit().TouchWorkshop();
        }
        ItemTip("fracture.show.tip");
        break;
    }
    case ViewRow::Thirds:
        if (session)
            ImGui::MenuItem(label, nullptr, &app.Edit().Workshop().portraitThirds);
        ItemTip("portrait.thirds.tip");
        break;
    case ViewRow::PortraitLighting:
        if (session) {
            ImGui::MenuItem(label, nullptr, &app.Edit().Workshop().portraitLighting);
            ItemTip(edit::wem::IsStarCraft(session->DrawnProfile()) ? "portrait.lighting.tip_sc2"
                                                                    : "portrait.lighting.tip");
        }
        break;

    // ---- The wheel's alone (§8.3) ---------------------------------------------
    case ViewRow::Detail:
    case ViewRow::Hierarchy:
    case ViewRow::DimUnrelated:
    case ViewRow::FocusSelection:
    case ViewRow::Count:
        break;
    }
}
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

void ViewportMenu::BuildCameras() {
    // The model's own cameras, listed in place. The view holds on one until
    // Perspective is picked again; orbiting it would move a camera nobody is
    // looking through.
    PlaybackController& playback = ctx_.app.Playback();
    const std::vector<CameraPreset>& presets = playback.CameraPresets();
    const std::optional<i32> active = playback.ActiveCameraPreset();
    for (i32 i = 0; i < static_cast<i32>(presets.size()); ++i) {
        ImGui::PushID(i);
        if (Radio(CameraName(presets, i).c_str(), active == i))
            playback.ActivateCameraPreset(i);
        ImGui::PopID();
    }
}

void ViewportMenu::BuildSensitivity() {
    const std::string label = std::string(T("viewport.view.sensitivity")) + kSensitivityMenu;
    if (shotSubmenu_ == ShotSubmenu::Sensitivity)
        ImGui::OpenPopup(kSensitivityMenu, ImGuiPopupFlags_NoReopen);
    if (!ImGui::BeginMenu(label.c_str()))
        return;
    struct Slider {
        const char* key;
        const char* tip;
        f32 CameraSpeeds::*speed;
    };
    constexpr Slider kSliders[] = {
        {"viewport.sensitivity.orbit", "viewport.sensitivity.orbit.tip", &CameraSpeeds::orbit},
        {"viewport.sensitivity.pan", "viewport.sensitivity.pan.tip", &CameraSpeeds::pan},
        {"viewport.sensitivity.zoom", "viewport.sensitivity.zoom.tip", &CameraSpeeds::zoom},
        {"viewport.sensitivity.fly", "viewport.sensitivity.fly.tip", &CameraSpeeds::fly},
    };
    OrbitCameraInput& input = ctx_.app.CameraInput();
    CameraSpeeds speeds = input.Speeds();
    // The ini is written once a slider is let go, not on every frame of a drag.
    bool settled = false;
    for (i32 i = 0; i < static_cast<i32>(std::size(kSliders)); ++i) {
        const Slider& slider = kSliders[i];
        f32 percent = speeds.*slider.speed * 100.0f;
        ImGui::PushID(i);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
        if (ui::SliderFloat(T(slider.key), &percent, tuning::kCameraSpeedMin * 100.0f,
                            tuning::kCameraSpeedMax * 100.0f, "%.0f%%",
                            ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
            speeds.*slider.speed = percent / 100.0f;
        settled |= ImGui::IsItemDeactivatedAfterEdit();
        ItemTip(slider.tip);
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::MenuItem(T("viewport.sensitivity.reset"), nullptr, false, speeds != CameraSpeeds{})) {
        speeds = CameraSpeeds{};
        settled = true;
    }
    input.SetSpeeds(speeds);
    if (settled)
        SaveCameraSpeeds(speeds);
    ImGui::EndMenu();
}

void ViewportMenu::BuildWrittenAs(edit::EditSession& session) {
    // Which profile's FILE everything here is showing (EDIT_MODE_SKIN_DESIGN.md
    // §12.6). The view always shows a file, so there is no "as the document"
    // choice, and a Classic session already shows the classic one: its line
    // is one greyed word rather than a choice that does nothing.
    edit::SkinViewOptions& view = session.SkinView();
    const char* label = T("viewport.weights.writtenas");
    if (session.DrawnProfile() == edit::wem::ProfileId::Wc3Classic) {
        const char* only[] = {T("viewport.weights.writtenas.classic")};
        ImGui::BeginDisabled();
        PickLine(label, only, 0);
        ImGui::EndDisabled();
        ItemTip("viewport.weights.writtenas.already");
        return;
    }
    const char* choices[] = {T("viewport.weights.writtenas.reforged"), T("viewport.weights.writtenas.classic")};
    const i32 picked = PickLine(label, choices, view.writtenAsClassic ? 1 : 0);
    if (picked >= 0 && (picked == 1) != view.writtenAsClassic) {
        view.writtenAsClassic = picked == 1;
        // One rebuild, not an edit: the actor is what carries the file.
        // `MarkWritten` is what asks for it.
        session.MarkWritten();
    }
}

void ViewportMenu::BuildLod(const Frame& frame) {
    const char* label = T(edit::InfoOf(ViewRow::Lod).key);
    static constexpr const char* kLevels[] = {"0", "1", "2", "3"};
    if (!frame.session) {
        // A parsed file's own ladder: what the renderer picks, or one level.
        edit::ViewportState& state = ctx_.app.Views().Of(frame.workspace);
        const char* choices[1 + std::size(kLevels)];
        choices[0] = T("viewport.lod.auto");
        std::copy(std::begin(kLevels), std::end(kLevels), choices + 1);
        const i32 current = state.lod < 0 ? 0 : 1 + std::clamp(state.lod, 0, kHighestLod);
        if (const i32 picked = PickLine(label, choices, current); picked >= 0) {
            state.lod = picked - 1;
            ctx_.MarkSettingsDirty();
        }
        return;
    }
    // An edited document holds level 0 alone, and its export makes the rest
    // (EDIT_MODE_MODELLING_DESIGN.md §8.3): a level here is that ladder, made
    // from a copy. The Mesh panel's Preview level is the same pick. Where the
    // export would write none, the row says why.
    EditService& service = ctx_.app.Edit();
    const char* blocked = service.LodPreviewBlocked();
    ImGui::BeginGroup();
    ImGui::BeginDisabled(blocked != nullptr);
    if (const i32 picked = PickLine(label, kLevels, static_cast<i32>(service.LodPreview())); picked >= 0)
        service.SetLodPreview(static_cast<u32>(picked));
    ImGui::EndDisabled();
    ImGui::EndGroup();
    ItemTip(blocked ? blocked : "edit.mesh.lods.preview.tip");
}

void ViewportMenu::BuildDebugViews(const Frame& frame) {
    ViewerApp& app = ctx_.app;
    const std::string label = std::string(T("menu.debug.debugview")) + kDebugMenu;
    if (shotSubmenu_ == ShotSubmenu::DebugViews)
        ImGui::OpenPopup(kDebugMenu, ImGuiPopupFlags_NoReopen);
    if (!ImGui::BeginMenu(label.c_str()))
        return;
    edit::ViewportState& state = app.Views().Of(frame.workspace);
    // The views the focused model's materials can answer: a Reforged model
    // drawn in HD gets the PBR set, everything else the legacy one.
    const DebugViewFamily family = app.Service().DebugFamilyOf(app.Documents().ActiveState().focusActor);
    ImGui::TextDisabled("%s", T(family == DebugViewFamily::Pbr ? "debugvis.family_pbr" : "debugvis.family_legacy"));
    i32 group = -1;
    for (const edit::DebugViewRow& view : edit::DebugViewRows()) {
        if (!DebugViewInFamily(view.view, family))
            continue;
        // Channels, lighting, checks.
        if (view.group != group)
            ImGui::Separator();
        group = view.group;
        if (Radio(T(family == DebugViewFamily::Pbr ? view.pbrKey : view.legacyKey), state.view == view.view)) {
            // It takes the surface's place: no surface row is ticked, and
            // picking one leaves it.
            state.view = view.view;
            ctx_.MarkSettingsDirty();
        }
    }
    ImGui::EndMenu();
}

void ViewportMenu::BuildExposure(const Frame& frame) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    renderer::RenderSettings& settings = service.Settings();
    const bool mapped = ui::TakesExposure(service, service.SceneAt(app.ViewScene()));
    const bool lit = renderer::core::ResolveDebugFrameView(frame.resolved.view).tonemap;
    ImGui::BeginGroup();
    ImGui::BeginDisabled(!mapped || !lit);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (ui::SettingSlider(settings, settings::kExposure))
        ctx_.MarkSettingsDirty();
    // A slider this short cannot be put back on the game's own by hand.
    ImGui::SameLine();
    ImGui::BeginDisabled(settings.GetTonemapExposure() == settings::kExposure.resetValue);
    if (ImGui::SmallButton(T("viewport.sensitivity.reset"))) {
        settings::Reset(settings, settings::kExposure);
        ctx_.MarkSettingsDirty();
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::EndGroup();
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    if (!mapped)
        ImGui::SetTooltip("%s", T("viewport.shading.exposure.not_mapped"));
    else if (!lit)
        ImGui::SetTooltip("%s", i18n::Formatted("viewport.shading.exposure.by_surface", ViewName(frame.resolved.view)).c_str());
}

void ViewportMenu::BuildLighting() {
    const std::string label = std::string(T("toolbar.lighting")) + kLightingMenu;
    if (shotSubmenu_ == ShotSubmenu::Lighting)
        ImGui::OpenPopup(kLightingMenu, ImGuiPopupFlags_NoReopen);
    if (!ImGui::BeginMenu(label.c_str()))
        return;
    renderer::RenderService& service = ctx_.app.Service();
    renderer::RenderSettings& settings = service.Settings();
    const renderer::SceneManager& scene = service.SceneAt(ctx_.app.ViewScene());
    const ProductId game = scene.Product();
    bool changed = false;

    // Both are lit by a place alone, whatever the mode.
    if (game != ProductId::Wow && game != ProductId::D4) {
        // The Look group's combo, as ticks: the submenu is already its list.
        // The menu stays, so one can be held against another.
        const auto mode = static_cast<usize>(settings.GetLightingMode());
        for (usize i = 0; i < ui::kLightingModeKeys.size(); ++i) {
            if (ImGui::MenuItem(T(ui::kLightingModeKeys[i]), nullptr, i == mode) && i != mode) {
                settings.SetLightingMode(static_cast<LightingMode>(i));
                changed = true;
            }
        }
    }
    // Only In Game is lit by the game's own light: the others bring theirs.
    const bool own = settings.GetLightingMode() == LightingMode::InGame;
    const auto rows = [&changed](bool enabled, const std::string& why, const auto& draw) {
        ImGui::BeginGroup();
        ImGui::BeginDisabled(!enabled);
        changed |= draw();
        ImGui::EndDisabled();
        ImGui::EndGroup();
        if (!enabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", why.c_str());
    };
    const std::string inGameOnly = i18n::Formatted("viewport.shading.lighting.mode_only", T("lighting.ingame"));

    // A pick from a combo closes its list, which BuildMenu's flag would hold
    // open; the menu under it stays.
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, true);
    ImGui::PushItemWidth(ui::kSettingsWideFieldWidth);
    switch (game) {
    case ProductId::Sc2:
        ImGui::Separator();
        rows(own, inGameOnly, [&] {
#if WDX_ENABLE_M3
            return ui::Sc2TilesetRows(service, service.Loader().Sc2LightRigs().Heroes());
#else
            return false;
#endif
        });
        ImGui::Separator();
        changed |= ui::SettingCheckbox(settings, settings::kSc2Shadows);
        changed |= ui::SettingCheckbox(settings, settings::kSc2Ground);
        changed |= ui::SettingCheckbox(settings, settings::kSc2Creep);
        changed |= ui::SettingCheckbox(settings, settings::kSc2Fog);
        changed |= ui::SettingCheckbox(settings, settings::kSc2Bloom);
        break;
    case ProductId::D3:
        ImGui::Separator();
        rows(settings.GetLightingMode() != LightingMode::Glue, inGameOnly, [&] { return ui::D3WeatherRow(service); });
        break;
    case ProductId::D4:
        changed |= ui::D4WeatherRows(service);
        break;
    case ProductId::Wow:
        changed |= ui::WowLightRows(service);
        ImGui::Separator();
        changed |= ui::WowShadowRow(settings);
        changed |= ui::WowSsaoRow(settings);
        changed |= ui::SettingCheckbox(settings, settings::kM2ModelLights);
        changed |= ui::SettingCheckbox(settings, settings::kWowZoneFog);
        break;
    case ProductId::Neutral:
    case ProductId::Wc3: {
        // An empty scene is drawn as Warcraft III's.
        const bool hd = service.EffectiveRenderMode(scene) == RenderMode::HD;
        const auto* shadows = service.GetShadowService();
        ImGui::Separator();
        // The sun's shadows fall by the hour, whatever lights the model.
        rows(own || (hd && shadows && shadows->IsEnabled()), inGameOnly,
             [&] { return ui::Wc3TimeOfDayRows(service); });
        rows(own, inGameOnly, [&] { return ui::Wc3LightRigRows(service); });
        ImGui::Separator();
        rows(hd, T("viewport.shading.lighting.hd_only"), [&] {
            bool picked = ui::Wc3IblRow(settings);
            picked |= ui::Wc3ShadowRow(service);
            picked |= ui::SettingCheckbox(settings, settings::kAoEnabled);
            picked |= ui::Wc3AoRows(settings);
            return picked;
        });
        break;
    }
    default:
        break;
    }
    ImGui::PopItemWidth();
    ImGui::PopItemFlag();
    if (changed)
        ctx_.MarkSettingsDirty();
    ImGui::EndMenu();
}

void ViewportMenu::BuildGeosets() {
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    const bool any = actor && !actor->render.gpuGeosets.empty();
    const std::string label = std::string(T("viewport.geosets")) + kGeosetsMenu;
    if (shotSubmenu_ == ShotSubmenu::Geosets && any)
        ImGui::OpenPopup(kGeosetsMenu, ImGuiPopupFlags_NoReopen);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetFrameHeightWithSpacing() * ui::kGeosetMenuRows));
    if (!ImGui::BeginMenu(label.c_str(), any))
        return;

    std::vector<i32>& hidden = ctx_.app.Documents().ActiveState().hiddenGeosets;
    const auto isHidden = [&](i32 id) { return std::binary_search(hidden.begin(), hidden.end(), id); };
    // Both keep the menu open, as the checkboxes do: hiding all and then
    // ticking one back is how a geoset is isolated.
    if (ImGui::MenuItem(T("viewport.geosets.show_all"), nullptr, false, !hidden.empty()))
        hidden.clear();
    if (ImGui::MenuItem(T("viewport.geosets.hide_all"))) {
        hidden.clear();
        for (const renderer::model::GPUGeoset& geo : actor->render.gpuGeosets)
            hidden.push_back(geo.geosetId);
        std::sort(hidden.begin(), hidden.end());
        hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    }
    ImGui::Separator();

    for (const renderer::model::GPUGeoset& geo : actor->render.gpuGeosets) {
        char text[96];
        // A level outside a ladder is never drawn: its number says why.
        if ((actor->render.hasLods || geo.lod != 0) && geo.lod != renderer::kGeosetAllLods)
            i18n::Format(text, sizeof(text), "viewport.geosets.item_lod", geo.geosetId, static_cast<i32>(geo.lod));
        else
            std::snprintf(text, sizeof(text), T("viewport.geosets.item"), geo.geosetId);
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
                ImGui::SetTooltip("%s", T("viewport.geosets.source_hidden"));
        }
    }
    ImGui::EndMenu();
}

void ViewportMenu::BuildReferences(const Frame& frame) {
    const std::string label = std::string(T("viewport.show.references")) + kReferencesMenu;
    if (!ImGui::BeginMenu(label.c_str()))
        return;
    edit::ViewportStates& states = ctx_.app.Views();
    const bool on = states.Shown(frame.workspace, edit::kShowReferences);
    if (ImGui::MenuItem(T("refplane.menu.show"), nullptr, on)) {
        states.SetShown(frame.workspace, edit::kShowReferences, !on);
        ctx_.MarkSettingsDirty();
    }
    std::vector<edit::ReferencePlane>& planes = ctx_.app.References().Planes();
    if (!planes.empty())
        ImGui::Separator();
    // Greyed while the tick is off, which hides them all; each keeps its own.
    for (usize i = 0; i < planes.size(); ++i) {
        edit::ReferencePlane& plane = planes[i];
        const std::string file = io::PathToUtf8(io::FsPathFromUtf8(plane.image).filename());
        const std::string text = i18n::Formatted("app.label_value", T(edit::ReferenceViewKey(plane.view)),
                                                 file.empty() ? T("refplane.no_image") : file.c_str());
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::MenuItem(text.c_str(), nullptr, plane.shown, on)) {
            ReferenceImages& references = ctx_.app.References();
            const edit::ReferenceSetup before = references.Setup();
            plane.shown = !plane.shown;
            references.Changed(before);
            references.EndChange();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::MenuItem(T("refplane.menu.setup")))
        ctx_.referencesRequested = true;
    ImGui::EndMenu();
}

void ViewportMenu::ShowAllHidden(const Frame& frame) {
    DocumentState& state = ctx_.app.Documents().ActiveState();
    if (frame.session) {
        // Every way of hiding the workspace has, each through its own door.
        if (frame.workspace == Workspace::Nodes || frame.workspace == Workspace::Animations ||
            frame.workspace == Workspace::Skin)
            edit::UnhideAll(frame.session->View());
        if (frame.workspace == Workspace::Physics) {
            edit::PhysicsViewOptions& view = frame.session->PhysicsView();
            view.hidden.clear();
            view.isolated = false;
        }
    }
    if (state.hiddenGeosets.empty())
        return;
    // Mesh and Skin keep their own hidden set and show it themselves.
    if (!frame.session || !frame.module || !frame.module->ShowAll())
        state.hiddenGeosets.clear();
}

void ViewportMenu::BuildHiddenChip(const Frame& frame) {
    // Hidden and frozen are view state that outlives the moment it was set,
    // and a user who hid a chain and came back to the tab otherwise sees a
    // model with a part gone and nothing saying why (EDIT_MODE_READABILITY
    // §8.4). Only when there is something to say.
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const std::span<const std::vector<u32>> meshes =
        frame.session ? std::span<const std::vector<u32>>(state.drawn->Parts()) : std::span<const std::vector<u32>>();
    const edit::HiddenNote note = edit::HiddenCount(frame.workspace, frame.session, state.hiddenGeosets, meshes);
    if (note.hidden == 0 && note.frozen == 0)
        return;
    char text[128];
    if (note.hidden != 0 && note.frozen != 0)
        i18n::Format(text, sizeof(text), "viewport.nodes_note.both", static_cast<int>(note.hidden),
                     static_cast<int>(note.frozen));
    else if (note.hidden != 0)
        std::snprintf(text, sizeof(text), T("viewport.nodes_note.hidden"), static_cast<int>(note.hidden));
    else
        std::snprintf(text, sizeof(text), T("viewport.nodes_note.frozen"), static_cast<int>(note.frozen));

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::WellInkQuiet());
    ImGui::PushStyleColor(ImGuiCol_Button, ToU32(ui::kViewportLabelPlate));
    ImGui::PushID("##viewport.chip");
    const bool clicked = ImGui::Button(text);
    const bool hovered = ImGui::IsItemHovered();
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    // Its `x`: everything hidden, shown again.
    bool showAll = false;
    if (note.hidden != 0) {
        ImGui::SameLine(0.0f, 0.0f);
        showAll = ImGui::Button("\xC3\x97");
    }
    ImGui::PopID();
    ImGui::PopStyleColor(2);
    if (hovered && !ImGui::IsPopupOpen(kHiddenPopup))
        ImGui::SetTooltip("%s", T("viewport.hidden_note.tip"));
    // Frozen has its own way back, so the words open the two.
    if (clicked && note.frozen != 0)
        ImGui::OpenPopup(kHiddenPopup);
    else if (clicked)
        showAll = true;
    if (showAll)
        ShowAllHidden(frame);
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup(kHiddenPopup)) {
        if (ImGui::MenuItem(T("edit.wheel.unhide_all"), hotkeys::Label(hotkeys::Hotkey::ShowAll).c_str(), false,
                            note.hidden != 0))
            ShowAllHidden(frame);
        if (ImGui::MenuItem(T("edit.wheel.unfreeze_all"), nullptr, false, note.frozen != 0) && frame.session)
            edit::UnfreezeAll(frame.session->View());
        ImGui::EndPopup();
    }
}

void ViewportMenu::ToggleEdges() {
    const Workspace workspace = ctx_.app.Edit().ActiveWorkspace();
    if (!edit::Offers(workspace, ViewRow::Edges))
        return;
    edit::ViewportStates& views = ctx_.app.Views();
    bool& edges = edit::EdgesTick(views.Of(workspace), edit::CageOf(workspace, views, ctx_.app.Edit().Session()));
    edges = !edges;
    wired_[static_cast<u32>(workspace)] = false;
    ctx_.MarkSettingsDirty();
}

void ViewportMenu::ToggleWireframe() {
    const Workspace workspace = ctx_.app.Edit().ActiveWorkspace();
    if (!edit::Offers(workspace, ViewRow::Edges) || !edit::Offers(workspace, ViewRow::SeeThrough))
        return;
    edit::ViewportStates& views = ctx_.app.Views();
    edit::ViewportState& state = views.Of(workspace);
    const edit::CageRows rows = edit::CageOf(workspace, views, ctx_.app.Edit().Session());
    bool& edges = edit::EdgesTick(state, rows);
    bool& wired = wired_[static_cast<u32>(workspace)];
    edit::ViewportState& before = beforeWire_[static_cast<u32>(workspace)];
    const bool up = state.view == DebugView::SeeThrough && edges;
    if (up && wired) {
        // Back to what was up. Both ticks: the level may have changed since.
        state.view = before.view;
        state.edges = before.edges;
        state.cageEdges = before.cageEdges;
        wired = false;
    } else if (up) {
        // Set by hand, with nothing to go back to: the shaded model, under its
        // cage where it has one.
        state.view = DebugView::Off;
        edges = rows.edges;
    } else {
        before = state;
        wired = true;
        state.view = DebugView::SeeThrough;
        edges = true;
    }
    ctx_.MarkSettingsDirty();
}

void ViewportMenu::ToggleOverlays() {
    ctx_.app.Views().overlaysOff = !ctx_.app.Views().overlaysOff;
}

} // namespace whiteout::flakes

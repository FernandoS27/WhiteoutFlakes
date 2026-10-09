#include "ui/uv_window.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/profile_edits.h"
#include "edit/select_combine.h"
#include "imgui_theme.h"
#include "localization.h"
#include "texture_thumbnail_cache.h"
#include "ui/color_theme.h"
#include "ui/drag_select.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/uv_overlay.h"
#include "ui/wheel_popup.h"
#include "ui/workspace_layout.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

// The element display's two colours (§10.1): a selection and a hover repaint
// the element itself, in the theme's colours for them (ui/color_theme.h), which
// are the 3D view's.
ImU32 Themed(const ui::Rgba& c, int alpha) {
    return IM_COL32(static_cast<int>(c.r * 255.0f + 0.5f), static_cast<int>(c.g * 255.0f + 0.5f),
                    static_cast<int>(c.b * 255.0f + 0.5f), alpha);
}
ImU32 Selected() {
    return Themed(ui::Colors().selected, 255);
}
ImU32 Hovered() {
    return Themed(ui::Colors().hovered, 255);
}
ImU32 SelectedFill() {
    return Themed(ui::Colors().selected, 70);
}
ImU32 HoveredFill() {
    return Themed(ui::Colors().hovered, 60);
}
/// Show overlaps' tint (R§6.3).
constexpr ImU32 kOverlap = IM_COL32(235, 50, 50, 120);
constexpr ImU32 kCage = IM_COL32(170, 190, 220, 210);
constexpr ImU32 kFaceFill = IM_COL32(120, 160, 220, 34);
/// A touched island (R§4.1): the same fill, warmer.
constexpr ImU32 kTouchedFill = IM_COL32(220, 170, 110, 40);
/// A locked island's hatch (R§4.2).
constexpr ImU32 kHatch = IM_COL32(200, 205, 215, 90);
constexpr ImU32 kSeam = IM_COL32(235, 80, 70, 255);
constexpr ImU32 kPin = IM_COL32(230, 40, 40, 255);
constexpr ImU32 kTile = IM_COL32(255, 255, 255, 130);
constexpr ImU32 kStrip = IM_COL32(255, 255, 255, 50);
constexpr ImU32 kCanvas = IM_COL32(28, 30, 34, 255);
constexpr ImU32 kCheckerDark = IM_COL32(70, 70, 76, 255);
constexpr ImU32 kCheckerLight = IM_COL32(110, 110, 118, 255);
constexpr ImU32 kGizmo = IM_COL32(255, 255, 255, 220);
/// A stack's count (EDIT_MODE_UV_AUDIT.md S2): read, not a selection.
constexpr ImU32 kStackCount = IM_COL32(235, 238, 245, 230);
constexpr f32 kDotPx = 8.0f;
constexpr f32 kEdgePx = 6.0f;
/// The gizmo (§7.1) in the 3D view's colours: U and V as its X and Y, and the
/// handle under the pointer as its handle in hand.
ImU32 AxisU(i32 alpha = 235) {
    return Themed(ui::Colors().axis[0], alpha);
}
ImU32 AxisV(i32 alpha = 235) {
    return Themed(ui::Colors().axis[1], alpha);
}
ImU32 GizmoHot(i32 alpha = 255) {
    return Themed(ui::Colors().active, alpha);
}
constexpr ImU32 kGizmoBox = IM_COL32(255, 255, 255, 110);
constexpr ImU32 kGizmoBand = IM_COL32(255, 255, 255, 38);
constexpr ImU32 kGizmoCentre = IM_COL32(235, 236, 242, 235);
constexpr ImU32 kGizmoRim = IM_COL32(20, 22, 26, 200);
constexpr ImU32 kPlate = IM_COL32(18, 20, 26, 220);
constexpr ImU32 kPlateText = IM_COL32(242, 242, 246, 255);
constexpr f32 kPi = 3.14159265358979f;

void Dashed(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 colour, f32 thickness = 1.5f, f32 dash = 6.0f) {
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = std::sqrt(dx * dx + dy * dy);
    if (length < 1e-3f)
        return;
    const u32 pieces = std::max(1u, static_cast<u32>(length / dash));
    for (u32 i = 0; i < pieces; i += 2) {
        const f32 t0 = static_cast<f32>(i) / static_cast<f32>(pieces);
        const f32 t1 = std::min(1.0f, static_cast<f32>(i + 1) / static_cast<f32>(pieces));
        dl->AddLine(ImVec2(a.x + dx * t0, a.y + dy * t0), ImVec2(a.x + dx * t1, a.y + dy * t1), colour, thickness);
    }
}

/// Stretch 1 is isometric; the heat reaches full red at the panel's threshold.
/// Diagonal lines across the triangle, @p step pixels apart: a locked
/// island is hatched, a repaint of it rather than a badge beside it.
void Hatch(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImU32 colour, f32 step = 6.0f) {
    const ImVec2 p[3] = {a, b, c};
    f32 low = 1e30f;
    f32 high = -1e30f;
    for (const ImVec2& q : p) {
        low = std::min(low, q.x + q.y);
        high = std::max(high, q.x + q.y);
    }
    for (f32 line = std::ceil(low / step) * step; line <= high; line += step) {
        // Where x + y = line crosses the three sides.
        ImVec2 hits[3];
        u32 count = 0;
        for (u32 i = 0; i < 3 && count < 2; ++i) {
            const ImVec2 from = p[i];
            const ImVec2 to = p[(i + 1) % 3];
            const f32 s0 = from.x + from.y - line;
            const f32 s1 = to.x + to.y - line;
            if ((s0 < 0.0f) == (s1 < 0.0f) || s0 == s1)
                continue;
            const f32 t = s0 / (s0 - s1);
            hits[count++] = ImVec2(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t);
        }
        if (count == 2)
            dl->AddLine(hits[0], hits[1], colour, 1.0f);
    }
}

ImU32 Heat(f32 stretch, f32 threshold) {
    const f32 t = std::clamp((stretch - 1.0f) / std::max(threshold - 1.0f, 1e-3f), 0.0f, 1.0f);
    return IM_COL32(static_cast<int>(60 + 195 * t), static_cast<int>(120 * (1.0f - t) + 40), 60, 90);
}

const wem::Mesh* ViewMesh(edit::EditSession& session, const edit::ElementScope& scope, u32 mesh) {
    const edit::PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return nullptr;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return mesh < model.meshes.size() ? &view->View(model, mesh) : nullptr;
}

ImVec2 Im(const Vector2f& v) {
    return ImVec2(v.x, v.y);
}

Vector2f Vec(ImVec2 v) {
    return Vector2f{v.x, v.y};
}

uv_gizmo::Mode ModeOf(UvWindow::Gizmo gizmo) {
    return gizmo == UvWindow::Gizmo::Move     ? uv_gizmo::Mode::Move
           : gizmo == UvWindow::Gizmo::Rotate ? uv_gizmo::Mode::Rotate
           : gizmo == UvWindow::Gizmo::Scale  ? uv_gizmo::Mode::Scale
                                              : uv_gizmo::Mode::All;
}

/// The mode a handle is Move's, Rotate's or Scale's: a drag keeps it whatever
/// `W` `E` `R` say meanwhile.
uv_gizmo::Mode ModeOf(uv_gizmo::Handle handle) {
    switch (handle) {
    case uv_gizmo::Handle::Ring:
    case uv_gizmo::Handle::Knob:
        return uv_gizmo::Mode::Rotate;
    case uv_gizmo::Handle::Corner:
    case uv_gizmo::Handle::Side:
        return uv_gizmo::Mode::Scale;
    default:
        return uv_gizmo::Mode::Move;
    }
}

/// What a press there does, said by the cursor as well as the colour.
ImGuiMouseCursor CursorOf(const uv_gizmo::Hit& hit) {
    switch (hit.handle) {
    case uv_gizmo::Handle::Centre:
    case uv_gizmo::Handle::Inside:
        return ImGuiMouseCursor_ResizeAll;
    case uv_gizmo::Handle::AxisU:
        return ImGuiMouseCursor_ResizeEW;
    case uv_gizmo::Handle::AxisV:
        return ImGuiMouseCursor_ResizeNS;
    case uv_gizmo::Handle::Ring:
    case uv_gizmo::Handle::Knob:
        return ImGuiMouseCursor_Hand;
    case uv_gizmo::Handle::Corner:
        return (hit.index & 1u) ? ImGuiMouseCursor_ResizeNESW : ImGuiMouseCursor_ResizeNWSE;
    case uv_gizmo::Handle::Side:
        return uv_gizmo::SideAxis(hit.index) == 0 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
    default:
        return ImGuiMouseCursor_Arrow;
    }
}

/// The status line's kind and hint while a handle is under the pointer or
/// held: what a drag does and what the modifiers change.
std::pair<const char*, const char*> HintOf(const uv_gizmo::Hit& hit) {
    switch (hit.handle) {
    case uv_gizmo::Handle::Centre:
        return {"uv.window.tool.move", "uv.gizmo.hint.move"};
    case uv_gizmo::Handle::Inside:
        return {"uv.window.tool.move", "uv.gizmo.hint.inside"};
    case uv_gizmo::Handle::AxisU:
        return {"uv.window.tool.move", "uv.gizmo.hint.move_u"};
    case uv_gizmo::Handle::AxisV:
        return {"uv.window.tool.move", "uv.gizmo.hint.move_v"};
    case uv_gizmo::Handle::Ring:
    case uv_gizmo::Handle::Knob:
        return {"uv.window.tool.rotate", "uv.gizmo.hint.rotate"};
    case uv_gizmo::Handle::Corner:
        return {"uv.window.tool.scale", "uv.gizmo.hint.scale"};
    case uv_gizmo::Handle::Side:
        return {"uv.window.tool.scale",
                uv_gizmo::SideAxis(hit.index) == 0 ? "uv.gizmo.hint.scale_u" : "uv.gizmo.hint.scale_v"};
    default:
        return {nullptr, nullptr};
    }
}

} // namespace

UvWindow::UvWindow(UiContext& ctx, UvOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}
UvWindow::~UvWindow() = default;

ImVec2 UvWindow::ToScreen(const Vector2f& at) const {
    return ImVec2(origin_.x + (at.x - pan_.x) * zoom_, origin_.y + (at.y - pan_.y) * zoom_);
}

Vector2f UvWindow::ToUv(ImVec2 screen) const {
    const f32 z = zoom_ > 0.0f ? zoom_ : 1.0f;
    return Vector2f{pan_.x + (screen.x - origin_.x) / z, pan_.y + (screen.y - origin_.y) / z};
}

void UvWindow::EndFrame() {
    if (cache_)
        cache_->EndFrame();
}

void UvWindow::Build() {
    wheelRequested_ = false;
    hovered_ = false;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!overlay_.Active() || !session) {
        if (session && Dragging(*session))
            EndDrag(*session, false);
        gesture_.reset();
        armed_ = {};
        drag_.Cancel();
        cutting_ = false;
        cutSides_.clear();
        return;
    }
    const edit::ElementScope scope = overlay_.Scope(*session);

    if (shotPlace_.y > 0.0f) {
        // Floated, and measured against the view it then leaves whole.
        ui::Rect view = ui::ViewportRect(ctx_.app);
        view.min.x -= ui::LeftPanelWidth(ctx_.app);
        ui::ArrangeLeftPanelForShot(0.0f, true, false, ImVec2(view.min.x + shotPlace_.x, view.min.y),
                                    ImVec2((view.max.x - view.min.x) * shotPlace_.y, view.max.y - view.min.y));
        shotPlace_ = Vector2f{0, 0};
    }
    // Docked against the view's left, unless the user floated it.
    const bool visible = ui::BeginLeftPanel(ctx_.app, T("uv.window.title"),
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (visible) {
        const ImVec2 at = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        overlay_.SetWindowFrame({at, ImVec2(at.x + size.x, at.y + size.y), ImGui::GetCurrentWindow()->ID});
        BuildToolbar(*session);
        BuildToolStrip(*session);
        ImGui::SameLine();
        BuildCanvas(*session, scope);
    }
    ImGui::End();
}

void UvWindow::BuildMeshPicker(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<u8> pickable = overlay_.Pickable(session);
    edit::MeshSelection& picks = session.MeshPicks();
    const auto nameOf = [&](u32 m) {
        if (!model.meshes[m].name.empty())
            return model.meshes[m].name;
        char line[64];
        std::snprintf(line, sizeof(line), T("uv.window.mesh.unnamed"), m);
        return std::string(line);
    };
    std::vector<u32> shown;
    for (u32 m = 0; m < pickable.size(); ++m)
        if (pickable[m] && picks.Contains(m))
            shown.push_back(m);
    std::string preview;
    if (shown.empty()) {
        preview = T("uv.window.mesh.all");
    } else if (shown.size() == 1) {
        preview = nameOf(shown.front());
    } else {
        char line[64];
        std::snprintf(line, sizeof(line), T("uv.window.mesh.some"), static_cast<int>(shown.size()));
        preview = line;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::BeginCombo("##uv.mesh", preview.c_str())) {
        if (ImGui::Selectable(T("uv.window.mesh.all"), shown.empty()))
            picks.Clear();
        ImGui::Separator();
        // Ctrl adds or takes one away and keeps the list open.
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        for (u32 m = 0; m < pickable.size(); ++m) {
            if (!pickable[m])
                continue;
            const std::string label = nameOf(m) + "##uvmesh" + std::to_string(m);
            if (ImGui::Selectable(label.c_str(), picks.Contains(m),
                                  ctrl ? ImGuiSelectableFlags_NoAutoClosePopups : ImGuiSelectableFlags_None)) {
                if (ctrl)
                    picks.Toggle(m);
                else
                    picks.Set(m);
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("uv.window.mesh.tip"));
}

void UvWindow::BuildToolbar(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    BuildMeshPicker(session);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    // One square per set, the active one lit, grey past what the profile
    // writes (§9.1).
    const u32 sets = std::max(1u, edit::UvSetCount(model));
    const u32 exported = edit::ExportedUvSets(session.Profile());
    for (u32 s = 0; s < sets; ++s) {
        if (s != 0)
            ImGui::SameLine(0.0f, track_ui::ToolGap());
        const bool active = options.set == s;
        const bool authoring = s >= exported;
        char label[16];
        std::snprintf(label, sizeof(label), "%u##uvset%u", s, s);
        if (authoring)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (active)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const f32 side = ImGui::GetFrameHeight();
        if (ImGui::Button(label, ImVec2(side, side)) && !active) {
            // A face is a face in every set; a wedge is one set's (§9.1).
            edit::SwitchUvSet(overlay_.Scope(session), s);
            session.RequestRebuild();
        }
        if (active)
            ImGui::PopStyleColor();
        if (authoring)
            ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) {
            if (authoring) {
                char tip[256];
                std::snprintf(tip, sizeof(tip), T("uv.window.set.authoring"),
                              T(edit::ProfileNameKey(session.Profile())));
                ImGui::SetTooltip("%s", tip);
            } else {
                ImGui::SetTooltip("%s", T("uv.window.set"));
            }
        }
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    struct Choice {
        edit::UvBackdrop backdrop;
        ui::Icon icon;
        const char* id;
        const char* key;
    };
    static constexpr Choice kBackdrops[] = {
        {edit::UvBackdrop::Texture, ui::Icon::Texture, "##uv.backdrop.texture", "uv.window.backdrop.texture"},
        {edit::UvBackdrop::Checker, ui::Icon::Frames, "##uv.backdrop.checker", "uv.window.backdrop.checker"},
        {edit::UvBackdrop::None, ui::Icon::Hidden, "##uv.backdrop.none", "uv.window.backdrop.none"},
    };
    for (usize i = 0; i < std::size(kBackdrops); ++i) {
        if (i != 0)
            ImGui::SameLine(0.0f, track_ui::ToolGap());
        if (track_ui::ToolButton(kBackdrops[i].id, kBackdrops[i].icon, options.backdrop == kBackdrops[i].backdrop,
                                 T(kBackdrops[i].key)))
            options.backdrop = kBackdrops[i].backdrop;
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    if (track_ui::ToolButton("##uv.stretch", ui::Icon::Heat, options.stretch, T("uv.window.stretch"),
                             T("uv.window.stretch.tip")))
        options.stretch = !options.stretch;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.overlaps", ui::Icon::Sets, options.overlaps, T("uv.window.overlaps"),
                             T("uv.window.overlaps.tip")))
        options.overlaps = !options.overlaps;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.snap", ui::Icon::PickPoint, options.snap, T("uv.window.snap"),
                             T("uv.window.snap.tip")))
        options.snap = !options.snap;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.live", ui::Icon::Auto, options.live, T("uv.window.live"), T("uv.window.live.tip")))
        options.live = !options.live;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.frame", ui::Icon::FrameKeys, false, T("uv.window.frame"),
                             hotkeys::WithKeys(T("uv.window.frame.tip"), hotkeys::Hotkey::FrameWindow).c_str()))
        Frame();
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.isolate", ui::Icon::Islands, isolate_, T("uv.window.isolate"),
                             T("uv.window.isolate.tip")))
        ToggleIsolate(session, overlay_.Scope(session));
}

void UvWindow::BuildToolStrip(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const bool select = options.tool == edit::UvTool::Select;
    struct Tool {
        Gizmo gizmo;
        ui::Icon icon;
        const char* id;
        const char* key;
        /// Its key, or for the one that has none a tip naming the others'.
        std::optional<hotkeys::Hotkey> hotkey;
        const char* tip = nullptr;
    };
    static constexpr Tool kTools[] = {
        {Gizmo::None, ui::Icon::Pointer, "##uv.tool.select", "uv.window.tool.select", hotkeys::Hotkey::UvSelectTool},
        {Gizmo::All, ui::Icon::Transform, "##uv.tool.all", "uv.window.tool.all", std::nullopt,
         "uv.window.tool.all.tip"},
        {Gizmo::Move, ui::Icon::Move, "##uv.tool.move", "uv.window.tool.move", hotkeys::Hotkey::Move},
        {Gizmo::Rotate, ui::Icon::Rotate, "##uv.tool.rotate", "uv.window.tool.rotate", hotkeys::Hotkey::Rotate},
        {Gizmo::Scale, ui::Icon::Scale, "##uv.tool.scale", "uv.window.tool.scale", hotkeys::Hotkey::Scale},
    };
    ImGui::BeginGroup();
    for (const Tool& tool : kTools) {
        const std::string keys = tool.hotkey ? hotkeys::KeysLine(*tool.hotkey) : hotkeys::Expand(T(tool.tip));
        if (track_ui::ToolButton(tool.id, tool.icon, select && gizmo_ == tool.gizmo, T(tool.key),
                                 keys.empty() ? nullptr : keys.c_str())) {
            options.tool = edit::UvTool::Select;
            gizmo_ = tool.gizmo;
        }
    }
    if (track_ui::ToolButton("##uv.tool.cut", ui::Icon::Unlink, !select, T("uv.tool.cut_brush"),
                             T("uv.window.tool.cut")))
        edit::ToggleCutBrush(options);
    // What Move, Rotate and Scale work about (W3), a gap under the tools.
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
    struct Pivot {
        edit::UvPivot pivot;
        ui::Icon icon;
        const char* id;
        const char* key;
        const char* tip;
    };
    static constexpr Pivot kPivots[] = {
        {edit::UvPivot::Selection, ui::Icon::Extents, "##uv.pivot.selection", "uv.window.pivot.selection",
         "uv.window.pivot.selection.tip"},
        {edit::UvPivot::Islands, ui::Icon::Islands, "##uv.pivot.islands", "uv.window.pivot.islands",
         "uv.window.pivot.islands.tip"},
        {edit::UvPivot::Cursor, ui::Icon::SnapVertex, "##uv.pivot.cursor", "uv.window.pivot.cursor",
         "uv.window.pivot.cursor.tip"},
    };
    for (const Pivot& pivot : kPivots)
        if (track_ui::ToolButton(pivot.id, pivot.icon, options.pivot == pivot.pivot, T(pivot.key), T(pivot.tip)))
            options.pivot = pivot.pivot;
    ImGui::EndGroup();
}

void UvWindow::BuildTyped() {
    // Enter applies it about the pivot as one step; text that does not read is
    // kept, to be put right.
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (ImGui::InputTextWithHint("##uvtyped", T("uv.window.typed.hint"), typed_, sizeof(typed_),
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        const uv_gizmo::Typed typed = uv_gizmo::ParseTyped(typed_);
        const bool read = typed.kind != uv_gizmo::Typed::Kind::None;
        overlay_.Run([&](const edit::ElementScope& s) -> edit::UvRefusal {
            if (!read)
                return {"edit.uv.typed.unreadable"};
            return edit::TransformCmd(s, typed.delta, typed.radians, typed.scale);
        });
        if (read)
            typed_[0] = '\0';
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("uv.window.typed.tip"));
}

void UvWindow::CursorAt(ImDrawList* dl, edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    if (options.pivot != edit::UvPivot::Cursor)
        return;
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered_ && io.KeyShift && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        Vector2f at = ToUv(io.MousePos);
        // On a texel's corner when snapping, as a move lands.
        if (options.snap != io.KeyCtrl && textureSize_ > 0) {
            const f32 texel = 1.0f / static_cast<f32>(textureSize_);
            at = Vector2f{std::round(at.x / texel) * texel, std::round(at.y / texel) * texel};
        }
        options.cursor = at;
    }
    // Blender's: a ring in two colours round a cross, readable on any texture.
    const f32 dpi = ImGuiDpiScale();
    const ImVec2 c = ToScreen(options.cursor);
    const f32 r = 7.0f * dpi;
    dl->AddCircle(c, r, kGizmoRim, 24, 4.0f * dpi);
    for (u32 i = 0; i < 8; ++i) {
        const f32 a0 = static_cast<f32>(i) * kPi / 4.0f;
        dl->PathArcTo(c, r, a0, a0 + kPi / 4.0f, 4);
        dl->PathStroke((i & 1u) ? kGizmo : kSeam, 0, 2.0f * dpi);
    }
    for (const ImVec2 d : {ImVec2(1, 0), ImVec2(-1, 0), ImVec2(0, 1), ImVec2(0, -1)})
        dl->AddLine(ImVec2(c.x + d.x * r * 0.4f, c.y + d.y * r * 0.4f), ImVec2(c.x + d.x * r * 1.6f, c.y + d.y * r * 1.6f),
                    kGizmo, 1.0f * dpi);
}

void UvWindow::EndDrag(edit::EditSession& session, bool keep) {
    if (!Dragging(session)) {
        gesture_.reset();
        return;
    }
    // Out of the slot before the commit, which settles and must find it empty.
    session.EndHostGesture(gesture_.get());
    if (keep)
        edit::EndTransform(session, *gesture_);
    else
        edit::CancelTransform(session, *gesture_);
    gesture_.reset();
}

UvWindow::Backdrop UvWindow::BackdropOf(edit::EditSession& session, const edit::ElementScope& scope) const {
    Backdrop out;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    // The primary selected mesh, else the first offered one.
    u32 mesh = session.UvPicks().primaryMesh;
    if (mesh >= model.meshes.size() || mesh >= scope.offered.size() || !scope.offered[mesh]) {
        mesh = wem::kInvalidIndex;
        for (u32 m = 0; m < scope.offered.size(); ++m)
            if (scope.offered[m]) {
                mesh = m;
                break;
            }
    }
    if (mesh == wem::kInvalidIndex)
        return out;
    const u32 texture = edit::UvImageOf(document, session.ModelIndex(), session.Profile(), mesh, session.UvView().set);
    if (texture >= document.textures.size())
        return out;
    const wem::TextureRef& ref = document.textures[texture];
    out.path = ref.path;
    // MDX keeps wrap on the texture, not the layer.
    out.wrapU = (ref.flags & 0x1u) != 0;
    out.wrapV = (ref.flags & 0x2u) != 0;
    out.replaceable = ref.replaceableId != 0;
    return out;
}

void UvWindow::DrawBackdrop(ImDrawList* dl, edit::EditSession& session, const Backdrop& backdrop) {
    const edit::UvBackdrop mode = session.UvView().backdrop;
    if (mode == edit::UvBackdrop::None)
        return;
    const auto checker = [&]() {
        constexpr u32 kCells = 8;
        for (u32 y = 0; y < kCells; ++y)
            for (u32 x = 0; x < kCells; ++x) {
                const Vector2f a{static_cast<f32>(x) / kCells, static_cast<f32>(y) / kCells};
                const Vector2f b{static_cast<f32>(x + 1) / kCells, static_cast<f32>(y + 1) / kCells};
                dl->AddRectFilled(ToScreen(a), ToScreen(b), ((x + y) & 1) ? kCheckerLight : kCheckerDark);
            }
    };
    // A replaceable texture (team colour) or none draws the checker (§10.1).
    if (mode == edit::UvBackdrop::Checker || backdrop.path.empty() || backdrop.replaceable) {
        checker();
        return;
    }
    const Document* doc = ctx_.app.Documents().Active();
    if (!doc || !doc->provider) {
        checker();
        return;
    }
    if (!cache_ || cacheProvider_ != doc->provider.get()) {
        cache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider, 8, 4096);
        cacheProvider_ = doc->provider.get();
    }
    const std::uint64_t frame = static_cast<std::uint64_t>(ImGui::GetFrameCount());
    const tools::TextureThumbnail& image = cache_->Acquire(backdrop.path, frame);
    if (!image.ok) {
        checker();
        return;
    }
    textureSize_ = static_cast<u32>(std::max(image.width, image.height));
    const ImTextureID texture = static_cast<ImTextureID>(static_cast<std::uint64_t>(image.texture));
    // Tiled where the wrap bits say so, over what the canvas shows, a few
    // tiles at most either way.
    const Vector2f low = ToUv(origin_);
    const Vector2f high = ToUv(ImVec2(origin_.x + size_.x, origin_.y + size_.y));
    const i32 u0 = backdrop.wrapU ? std::max(-3, static_cast<i32>(std::floor(low.x))) : 0;
    const i32 u1 = backdrop.wrapU ? std::min(3, static_cast<i32>(std::ceil(high.x)) - 1) : 0;
    const i32 v0 = backdrop.wrapV ? std::max(-3, static_cast<i32>(std::floor(low.y))) : 0;
    const i32 v1 = backdrop.wrapV ? std::min(3, static_cast<i32>(std::ceil(high.y)) - 1) : 0;
    for (i32 v = v0; v <= v1; ++v)
        for (i32 u = u0; u <= u1; ++u)
            dl->AddImage(texture, ToScreen(Vector2f{static_cast<f32>(u), static_cast<f32>(v)}),
                         ToScreen(Vector2f{static_cast<f32>(u + 1), static_cast<f32>(v + 1)}),
                         ImVec2(0, 0), ImVec2(1, 1),
                         (u == 0 && v == 0) ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 120));
}

void UvWindow::DrawIslands(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope) {
    const edit::UvViewOptions& options = session.UvView();
    const u32 set = options.set;
    const edit::UvLevel level = options.level;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool cut = options.tool == edit::UvTool::CutBrush;
    // The hover: what a click would pick, repainted; and the island the 3D
    // view's pointer is over, repainted here (R§6.3).
    std::vector<const edit::UvPickTarget*> hoverTargets;
    edit::UvPickResult hover;
    const UvOverlay::SharedHover viewHover = hovered_ ? UvOverlay::SharedHover{} : overlay_.ViewHover(session);
    const std::vector<const edit::UvPickTarget*> targets = edit::CachedUvTargets(scope);
    std::vector<std::vector<u8>> shown;
    for (const edit::UvPickTarget* target : targets) {
        const u32 m = target->mesh;
        const wem::Mesh* at = ViewMesh(session, scope, m);
        if (!at || !at->hasConnectivity())
            continue;
        hoverTargets.push_back(target);
        shown.push_back(ShownIslands(*target));
        const std::vector<u8>& visible = shown.back();
        // Isolate's islands only (§4.2).
        const auto hidden = [&](u32 island) {
            return !visible.empty() && (island >= visible.size() || !visible[island]);
        };
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        const std::span<const u8> pins = at->attributes.get<const u8>(geom::names::uvPin(set), geom::Domain::Halfedge);
        const std::span<const u8> free = at->attributes.get<const u8>(geom::names::uvFree(set), geom::Domain::Face);
        std::vector<f32> stretch;
        if (options.stretch)
            stretch = uv::FaceStretch(*at, target->islands, set);
        std::vector<u8> lockedIsland(target->islands.count, 0);
        if (!pins.empty())
            for (u32 island = 0; island < target->islands.count; ++island)
                lockedIsland[island] = uv::IslandIsPinned(*at, target->islands, island, set) ? 1 : 0;

        const u32 viewIsland = viewHover.mesh == m ? target->islands.islandOf(viewHover.face) : wem::kInvalidIndex;
        // Faces: filled faintly, selected ones in the selection's colour, or
        // the stretch heat.
        for (u32 f = 0; f + 1 < target->faceOffsets.size(); ++f) {
            const u32 begin = target->faceOffsets[f];
            const u32 end = target->faceOffsets[f + 1];
            const u32 island = target->islands.islandOf(f);
            if (end - begin < 3 || hidden(island))
                continue;
            const bool selected = (level == edit::UvLevel::Face || level == edit::UvLevel::Island) && picks &&
                                  picks->faces.Contains(f);
            const bool touched = f < free.size() && free[f] != 0;
            ImU32 fill = touched ? kTouchedFill : kFaceFill;
            if (options.stretch && f < stretch.size())
                fill = Heat(stretch[f], options.stretchThreshold);
            if (island != wem::kInvalidIndex && island == viewIsland)
                fill = HoveredFill();
            if (selected)
                fill = SelectedFill();
            const ImVec2 a = ToScreen(target->wedgeUv[target->faceWedges[begin]]);
            const bool locked = island < lockedIsland.size() && lockedIsland[island] != 0;
            for (u32 i = begin + 1; i + 1 < end; ++i) {
                const ImVec2 b = ToScreen(target->wedgeUv[target->faceWedges[i]]);
                const ImVec2 c = ToScreen(target->wedgeUv[target->faceWedges[i + 1]]);
                dl->AddTriangleFilled(a, b, c, fill);
                if (locked)
                    Hatch(dl, a, b, c, kHatch);
            }
        }
        const geom::Topology& topology = at->topology();
        // Edges: the cage, a cut in the seam colour, a mark no solve has
        // opened yet dashed in it (U4) -- one that cuts nothing, a slit
        // touching no border, too -- a selected edge in the selection's colour.
        for (u32 e = 0; e < target->edgeHalfedge.size(); ++e) {
            const u32 h = target->edgeHalfedge[e];
            if (hidden(target->islands.islandOf(topology.face(geom::HalfedgeId(h)).value())))
                continue;
            const ImVec2 a = ToScreen(target->wedgeUv[target->edgeWedges[e * 2]]);
            const ImVec2 b = ToScreen(target->wedgeUv[target->edgeWedges[e * 2 + 1]]);
            const u8 state = target->EdgeStateOf(geom::Topology::edge(geom::HalfedgeId(h)).value());
            const bool selected = level == edit::UvLevel::Edge && picks && picks->edges.Contains(h);
            const bool mark = (state & edit::UvPickTarget::kEdgeMarked) &&
                              !(state & (edit::UvPickTarget::kEdgeCut | edit::UvPickTarget::kEdgeBorder));
            if (selected) {
                dl->AddLine(a, b, Selected(), 2.5f);
            } else if ((state & edit::UvPickTarget::kEdgePending) || mark) {
                Dashed(dl, a, b, kSeam, 2.0f);
            } else if (state & edit::UvPickTarget::kEdgeCut) {
                dl->AddLine(a, b, kSeam, 2.0f);
            } else {
                dl->AddLine(a, b, kCage, (state & edit::UvPickTarget::kEdgeBorder) ? 1.5f : 1.0f);
            }
        }
        // Pins and selected UV vertices, one dot per wedge.
        for (u32 w = 0; w < target->wedgeUv.size(); ++w) {
            if (hidden(w < target->islands.wedgeIsland.size() ? target->islands.wedgeIsland[w] : wem::kInvalidIndex))
                continue;
            const std::span<const u32> corners = target->islands.cornersOf(w);
            bool pinned = false;
            bool selected = false;
            for (const u32 c : corners) {
                pinned = pinned || (c < pins.size() && pins[c] != 0);
                selected = selected || (level == edit::UvLevel::Vertex && picks && picks->corners.Contains(c));
            }
            const ImVec2 p = ToScreen(target->wedgeUv[w]);
            if (selected)
                dl->AddCircleFilled(p, 4.0f, Selected());
            else if (level == edit::UvLevel::Vertex)
                dl->AddCircleFilled(p, 2.0f, kCage);
            if (pinned)
                dl->AddCircleFilled(p, 3.5f, kPin);
        }
        DrawStackCounts(dl, *target, *at, picks, level, visible);
    }
    if (options.meshLevel) {
        // The Mesh level lights a whole mesh: the one under the pointer here,
        // which the view lights too, else the one under the view's.
        u32 lit = overlay_.ViewMeshHover();
        if (hovered_ && !drag_.Pressing()) {
            const edit::UvPickResult under =
                edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, zoom_, edit::UvLevel::Face, shown);
            lit = under.empty() ? ~0u : under.mesh;
            overlay_.HoverMesh(lit);
        }
        for (const edit::UvPickTarget* shownTarget : hoverTargets) {
            const edit::UvPickTarget& target = *shownTarget;
            if (target.mesh != lit)
                continue;
            for (u32 f = 0; f + 1 < target.faceOffsets.size(); ++f) {
                const u32 begin = target.faceOffsets[f];
                const u32 end = target.faceOffsets[f + 1];
                if (end - begin < 3)
                    continue;
                const ImVec2 a = ToScreen(target.wedgeUv[target.faceWedges[begin]]);
                for (u32 i = begin + 1; i + 1 < end; ++i)
                    dl->AddTriangleFilled(a, ToScreen(target.wedgeUv[target.faceWedges[i]]),
                                          ToScreen(target.wedgeUv[target.faceWedges[i + 1]]), HoveredFill());
            }
        }
    } else if (hovered_ && !drag_.Pressing() && !gesture_ && !OnHandle()) {
        // What a click would take: Auto's edge or face (R§14.4), else the
        // level's own -- in every twin of a stack, or with Alt the one (S2).
        const ImGuiIO& io = ImGui::GetIO();
        const bool modifier = io.KeyCtrl || io.KeyShift;
        // Auto's reach shrinks with the face under the pointer (S3).
        const bool edgeInReach =
            !cut && options.autoLevel && !modifier &&
            !edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx,
                            edit::UvAutoEdgeReach(hoverTargets, ToUv(mouse), zoom_, kEdgePx, shown), zoom_,
                            edit::UvLevel::Edge, shown)
                 .empty();
        // The Cut brush takes edges alone.
        const edit::UvLevel at =
            cut ? edit::UvLevel::Edge : edit::ClickLevel(level, options.autoLevel, modifier, edgeInReach);
        hover = edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, zoom_, at, shown);
        const bool one = cut || io.KeyAlt;
        for (const edit::UvPickTarget* target : hoverTargets)
            if (!hover.empty() && target->mesh == hover.mesh && !one)
                edit::AddUvTwins(hover, *target, at);
        // The 3D view repaints the island under it, and its twins.
        if (const wem::Mesh* view = hover.empty() ? nullptr : ViewMesh(session, scope, hover.mesh);
            view && view->hasConnectivity()) {
            const u32 e = hover.primary;
            const geom::Topology& topology = view->topology();
            if (at == edit::UvLevel::Face || at == edit::UvLevel::Island)
                overlay_.SetWindowHover({hover.mesh, e, !one});
            else if (e < topology.halfedgeCount() && topology.face(geom::HalfedgeId(e)).valid())
                overlay_.SetWindowHover({hover.mesh, topology.face(geom::HalfedgeId(e)).value(), !one});
        }
        if (!hover.empty()) {
            for (const edit::UvPickTarget* shownTarget : hoverTargets) {
                const edit::UvPickTarget& target = *shownTarget;
                if (target.mesh != hover.mesh)
                    continue;
                if (at == edit::UvLevel::Vertex) {
                    for (const u32 c : hover.elements) {
                        const u32 w = target.islands.wedgeOf(geom::HalfedgeId(c));
                        if (w < target.wedgeUv.size())
                            dl->AddCircle(ToScreen(target.wedgeUv[w]), 6.0f, Hovered(), 0, 2.0f);
                    }
                } else if (at == edit::UvLevel::Edge) {
                    for (u32 e = 0; e < target.edgeHalfedge.size(); ++e)
                        if (std::binary_search(hover.elements.begin(), hover.elements.end(), target.edgeHalfedge[e]))
                            dl->AddLine(ToScreen(target.wedgeUv[target.edgeWedges[e * 2]]),
                                        ToScreen(target.wedgeUv[target.edgeWedges[e * 2 + 1]]), Hovered(), 2.5f);
                } else {
                    for (const u32 f : hover.elements) {
                        const u32 begin = target.faceOffsets[f];
                        const u32 end = target.faceOffsets[f + 1];
                        for (u32 i = begin; i < end; ++i)
                            dl->AddLine(ToScreen(target.wedgeUv[target.faceWedges[i]]),
                                        ToScreen(target.wedgeUv[target.faceWedges[i + 1 < end ? i + 1 : begin]]),
                                        Hovered(), 2.0f);
                    }
                }
            }
        }
    }
    // The Cut brush's drag so far.
    for (const edit::UvPickTarget* shownTarget : hoverTargets) {
        const edit::UvPickTarget& target = *shownTarget;
        if (!cutting_ || target.mesh != cutMesh_)
            continue;
        for (u32 e = 0; e < target.edgeHalfedge.size(); ++e)
            if (std::find(cutSides_.begin(), cutSides_.end(), target.edgeHalfedge[e]) != cutSides_.end())
                dl->AddLine(ToScreen(target.wedgeUv[target.edgeWedges[e * 2]]),
                            ToScreen(target.wedgeUv[target.edgeWedges[e * 2 + 1]]), Hovered(), 2.5f);
    }
}

void UvWindow::DrawStackCounts(ImDrawList* dl, const edit::UvPickTarget& target, const wem::Mesh& view,
                               const edit::UvSelection* picks, edit::UvLevel level, const std::vector<u8>& visible) {
    // A stack's count at its lead island's centre (S2): how many twins it
    // has, or how many the selection holds while it holds only some. A count,
    // not a mark: the selection still repaints the faces.
    const u32 count = target.islands.count;
    std::vector<u32> members(count, 0);
    for (u32 i = 0; i < count; ++i)
        if (i < target.stackOf.size())
            ++members[target.stackOf[i]];
    std::vector<u8> held(count, 0);
    if (picks) {
        const geom::Topology& topology = view.topology();
        const auto hold = [&](geom::FaceId f) {
            if (const u32 island = f.valid() ? target.islands.islandOf(f.value()) : wem::kInvalidIndex;
                island < count)
                held[island] = 1;
        };
        if (level == edit::UvLevel::Face || level == edit::UvLevel::Island) {
            for (const u32 f : picks->faces.Items())
                hold(geom::FaceId(f));
        } else {
            for (const u32 h : picks->At(level).Items())
                if (h < topology.halfedgeCount())
                    hold(topology.face(geom::HalfedgeId(h)));
        }
    }
    std::vector<u32> taken(count, 0);
    for (u32 i = 0; i < count; ++i)
        if (i < target.stackOf.size() && held[i])
            ++taken[target.stackOf[i]];
    for (u32 lead = 0; lead < count; ++lead) {
        if (members[lead] < 2 || (!visible.empty() && (lead >= visible.size() || !visible[lead])))
            continue;
        Vector2f low{1e30f, 1e30f};
        Vector2f high{-1e30f, -1e30f};
        for (const u32 f : target.islands.facesOf(lead))
            for (u32 i = target.faceOffsets[f]; i < target.faceOffsets[f + 1]; ++i) {
                const Vector2f& p = target.wedgeUv[target.faceWedges[i]];
                low = {std::min(low.x, p.x), std::min(low.y, p.y)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y)};
            }
        const ImVec2 a = ToScreen(low);
        const ImVec2 b = ToScreen(high);
        // Only where the island is big enough on screen to carry it.
        if (std::abs(b.x - a.x) < 24.0f || std::abs(b.y - a.y) < 16.0f)
            continue;
        char text[32];
        if (taken[lead] == 0 || taken[lead] == members[lead])
            std::snprintf(text, sizeof(text), "\xC3\x97%u", members[lead]);
        else
            std::snprintf(text, sizeof(text), "%u/%u", taken[lead], members[lead]);
        const ImVec2 size = ImGui::CalcTextSize(text);
        const ImVec2 at((a.x + b.x - size.x) * 0.5f, (a.y + b.y - size.y) * 0.5f);
        dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 160), text);
        dl->AddText(at, kStackCount, text);
    }
}

std::vector<u8> UvWindow::ShownIslands(const edit::UvPickTarget& target) const {
    std::vector<u8> out;
    if (!isolate_)
        return out;
    out.assign(target.islands.count, 0);
    if (target.mesh < isolateFaces_.size())
        for (const u32 f : isolateFaces_[target.mesh])
            if (const u32 island = target.islands.islandOf(f); island < out.size())
                out[island] = 1;
    return out;
}

std::vector<std::vector<u8>> UvWindow::ShownIslands(std::span<const edit::UvPickTarget* const> targets) const {
    std::vector<std::vector<u8>> out;
    if (!isolate_)
        return out;
    for (const edit::UvPickTarget* target : targets)
        out.push_back(ShownIslands(*target));
    return out;
}

void UvWindow::ToggleIsolate(edit::EditSession& session, const edit::ElementScope& scope) {
    isolate_ = !isolate_;
    isolateFaces_.clear();
    if (!isolate_)
        return;
    // A snapshot of the faces the selection reaches, whatever the level: a
    // live filter by the selection would hide every other island the moment
    // one was clicked.
    const edit::UvLevel level = session.UvView().level;
    bool any = false;
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        const wem::Mesh* view = ViewMesh(session, scope, m);
        if (!picks || !view || !view->hasConnectivity())
            continue;
        std::vector<u32> faces;
        if (level == edit::UvLevel::Face || level == edit::UvLevel::Island) {
            faces = picks->faces.Items();
        } else {
            for (const u32 h : picks->At(level).Items())
                if (h < view->topology().halfedgeCount())
                    if (const geom::FaceId f = view->topology().face(geom::HalfedgeId(h)); f.valid())
                        faces.push_back(f.value());
        }
        if (isolateFaces_.size() <= m)
            isolateFaces_.resize(static_cast<usize>(m) + 1);
        any = any || !faces.empty();
        isolateFaces_[m] = std::move(faces);
    }
    // Nothing selected isolates nothing.
    if (!any) {
        isolate_ = false;
        isolateFaces_.clear();
    }
}

void UvWindow::DrawOverlaps(ImDrawList* dl, const edit::ElementScope& scope) {
    for (const edit::UvProblems::OverlapMap& map : edit::CachedProblems(scope).overlapMaps) {
        const u32 resolution = std::max(1u, map.resolution);
        const f32 cell = 1.0f / static_cast<f32>(resolution);
        // A run of texels along a row is one rectangle.
        for (usize i = 0; i < map.texels.size();) {
            const u32 first = map.texels[i];
            u32 last = first;
            while (i + 1 < map.texels.size() && map.texels[i + 1] == last + 1 && (last + 1) % resolution != 0) {
                ++last;
                ++i;
            }
            ++i;
            const f32 y = static_cast<f32>(first / resolution);
            dl->AddRectFilled(ToScreen(Vector2f{static_cast<f32>(first % resolution) * cell, y * cell}),
                              ToScreen(Vector2f{static_cast<f32>(last % resolution + 1) * cell, (y + 1.0f) * cell}),
                              kOverlap);
        }
    }
}

void UvWindow::Frame() {
    frameNext_ = true;
}

void UvWindow::BuildCanvas(edit::EditSession& session, const edit::ElementScope& scope) {
    // The canvas over the status line: one row, two with a notice.
    ImGui::BeginGroup();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const f32 status = ImGui::GetFrameHeightWithSpacing() * (overlay_.Notice().empty() ? 1.0f : 2.0f);
    origin_ = ImGui::GetCursorScreenPos();
    size_ = ImVec2(std::max(avail.x, 64.0f), std::max(avail.y - status, 64.0f));
    ImGui::InvisibleButton("##uvcanvas", size_,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    hovered_ = ImGui::IsItemHovered();
    // An Undo cancelled the drag, or a command settled it: it is over here too.
    if (gesture_ && !Dragging(session))
        gesture_.reset();

    if (frameNext_ || zoom_ <= 0.0f) {
        // The selection's bounds, else the tile and its strip.
        Vector2f low{0.0f, 0.0f};
        Vector2f high{1.0f, 1.0f};
        bool any = false;
        for (const u32 m : edit::UvMeshes(scope)) {
            const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
            const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
            if (!target || !picks)
                continue;
            const auto grow = [&](const Vector2f& p) {
                if (!any) {
                    low = high = p;
                    any = true;
                }
                low = {std::min(low.x, p.x), std::min(low.y, p.y)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y)};
            };
            for (const u32 c : picks->corners.Items()) {
                const u32 w = target->islands.wedgeOf(geom::HalfedgeId(c));
                if (w < target->wedgeUv.size())
                    grow(target->wedgeUv[w]);
            }
            for (const u32 f : picks->faces.Items())
                if (f + 1 < target->faceOffsets.size())
                    for (u32 i = target->faceOffsets[f]; i < target->faceOffsets[f + 1]; ++i)
                        grow(target->wedgeUv[target->faceWedges[i]]);
        }
        if (!any) {
            low = {0.0f, 0.0f};
            high = {1.0f, 1.0f};
        }
        const f32 w = std::max(high.x - low.x, 1e-3f);
        const f32 h = std::max(high.y - low.y, 1e-3f);
        zoom_ = std::min(size_.x / w, size_.y / h) * 0.85f;
        pan_ = Vector2f{(low.x + high.x) * 0.5f - size_.x * 0.5f / zoom_, (low.y + high.y) * 0.5f - size_.y * 0.5f / zoom_};
        frameNext_ = false;
    }

    // Navigation: the wheel about the pointer, a middle drag pans (§10.1).
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered_ && io.MouseWheel != 0.0f) {
        const Vector2f at = ToUv(io.MousePos);
        zoom_ = std::clamp(zoom_ * std::pow(1.2f, io.MouseWheel), 8.0f, 200000.0f);
        pan_ = Vector2f{at.x - (io.MousePos.x - origin_.x) / zoom_, at.y - (io.MousePos.y - origin_.y) / zoom_};
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
        pan_ = Vector2f{pan_.x - io.MouseDelta.x / zoom_, pan_.y - io.MouseDelta.y / zoom_};
    }
    // A quick right click opens the workspace's wheel under the pointer, as
    // the 3D view's does; with Shift it places the 2D cursor instead.
    if (hovered_ && WheelPopup::QuickRightClick() && !io.KeyShift)
        wheelRequested_ = true;
    // Esc over the canvas drops Isolate, when no drag has it.
    if (hovered_ && isolate_ && !gesture_ && armed_.handle == uv_gizmo::Handle::None &&
        hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        isolate_ = false;
        isolateFaces_.clear();
    }

    PlaceGizmo(session, scope, session.UvView().tool != edit::UvTool::CutBrush);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin_, ImVec2(origin_.x + size_.x, origin_.y + size_.y), true);
    dl->AddRectFilled(origin_, ImVec2(origin_.x + size_.x, origin_.y + size_.y), kCanvas);
    DrawBackdrop(dl, session, BackdropOf(session, scope));
    // The tile, and the staging strip beside it where new islands wait.
    dl->AddRect(ToScreen(Vector2f{0, 0}), ToScreen(Vector2f{1, 1}), kTile, 0.0f, 0, 1.5f);
    for (const auto& [a, b] : {std::pair{Vector2f{1, 0}, Vector2f{2, 0}}, std::pair{Vector2f{2, 0}, Vector2f{2, 1}},
                               std::pair{Vector2f{2, 1}, Vector2f{1, 1}}})
        Dashed(dl, ToScreen(a), ToScreen(b), kStrip, 1.0f);
    DrawIslands(dl, session, scope);
    if (session.UvView().overlaps)
        DrawOverlaps(dl, scope);
    CursorAt(dl, session);
    if (session.UvView().tool == edit::UvTool::CutBrush) {
        if (gesture_)
            EndDrag(session, false);
        CutAt(session, scope);
    } else if (!RunGizmo(dl, session, scope)) {
        Interact(session, scope);
    }
    dl->PopClipRect();
    BuildTyped();
    ImGui::SameLine();
    const auto [kind, hint] = HintOf(gizmoHot_);
    overlay_.StatusRow(session, 0.0f, kind ? T(kind) : nullptr, hint ? T(hint) : nullptr);
    ImGui::EndGroup();
}

void UvWindow::CutAt(edit::EditSession& session, const edit::ElementScope& scope) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::vector<const edit::UvPickTarget*> targets = edit::CachedUvTargets(scope);
    edit::UvPickResult edge;
    if (hovered_)
        edge = edit::PickUvAt(targets, ToUv(io.MousePos), kDotPx, kEdgePx, zoom_, edit::UvLevel::Edge,
                              ShownIslands(targets));
    // Ctrl sews instead of cuts, with every gesture (§5.1).
    const bool mark = !io.KeyCtrl;
    const auto edgesOf = [](std::span<const u32> sides) {
        std::vector<u32> edges;
        for (const u32 side : sides)
            edges.push_back(geom::Topology::edge(geom::HalfedgeId(side)).value());
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        return edges;
    };
    if (hovered_ && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        cutting_ = false;
        cutSides_.clear();
        const wem::Mesh* view = edge.empty() ? nullptr : ViewMesh(session, scope, edge.mesh);
        const edit::UvPickTarget* target = view ? edit::CachedUvTarget(scope, edge.mesh) : nullptr;
        if (!target)
            return;
        const u32 mesh = edge.mesh;
        const std::vector<u32> edges = edgesOf(edit::UvLoopInWindow(*view, target->islands, edge.primary));
        overlay_.Run([&](const edit::ElementScope& s) { return edit::MarkEdges(s, mesh, edges, mark); });
        return;
    }
    if (hovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        cutting_ = true;
        cutMesh_ = ~0u;
        cutSides_.clear();
    }
    // Every UV edge the pointer crosses, on one mesh.
    if (cutting_ && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !edge.empty()) {
        if (cutMesh_ == ~0u)
            cutMesh_ = edge.mesh;
        if (edge.mesh == cutMesh_ && std::find(cutSides_.begin(), cutSides_.end(), edge.primary) == cutSides_.end())
            cutSides_.push_back(edge.primary);
    }
    if (cutting_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        cutting_ = false;
        if (cutMesh_ != ~0u && !cutSides_.empty()) {
            const u32 mesh = cutMesh_;
            const std::vector<u32> edges = edgesOf(cutSides_);
            overlay_.Run([&](const edit::ElementScope& s) { return edit::MarkEdges(s, mesh, edges, mark); });
        }
        cutMesh_ = ~0u;
        cutSides_.clear();
    }
}

void UvWindow::Interact(edit::EditSession& session, const edit::ElementScope& scope) {
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag_.Press(io.MousePos);
        doubleClick_ = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    }
    const ui::DragSelect::Step step =
        drag_.Track(io.MousePos, ImGui::IsMouseDown(ImGuiMouseButton_Left), false, ImGui::GetWindowDrawList());
    edit::UvViewOptions& options = session.UvView();
    if (step == ui::DragSelect::Step::Click && !options.meshLevel) {
        ClickAt(session, scope, io.MousePos, doubleClick_);
        return;
    }
    if (step != ui::DragSelect::Step::Click && step != ui::DragSelect::Step::Drag)
        return;
    const std::vector<const edit::UvPickTarget*> targets = edit::CachedUvTargets(scope);
    const std::vector<std::vector<u8>> shown = ShownIslands(targets);
    if (options.meshLevel) {
        // The mesh of the face under the click, or of every face the marquee
        // holds.
        std::vector<u32> meshes;
        if (step == ui::DragSelect::Step::Click) {
            const edit::UvPickResult pick =
                edit::PickUvAt(targets, ToUv(io.MousePos), kDotPx, kEdgePx, zoom_, edit::UvLevel::Face, shown);
            if (!pick.empty())
                meshes.push_back(pick.mesh);
        } else {
            std::vector<Vector2f> polygon;
            for (const ImVec2& p : drag_.Polygon())
                polygon.push_back(ToUv(p));
            for (const edit::UvPickResult& region :
                 edit::PickUvInPolygon(targets, polygon, edit::UvLevel::Face, shown))
                meshes.push_back(region.mesh);
        }
        PickMeshes(session, meshes, step == ui::DragSelect::Step::Drag);
        return;
    }
    // Auto's drag is a marquee of faces; with a modifier, of the kind selected.
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const edit::UvLevel level = options.autoLevel && !modifier ? edit::UvLevel::Face : options.level;
    options.level = level;
    const edit::SelectCombine combine = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
    edit::UvSelections& picks = session.UvPicksToChange();
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    std::vector<Vector2f> polygon;
    for (const ImVec2& p : drag_.Polygon())
        polygon.push_back(ToUv(p));
    for (const edit::UvPickResult& region : edit::PickUvInPolygon(targets, polygon, level, shown))
        edit::CombineInto(picks.Of(region.mesh).At(level), edit::PerMeshCombine(combine), region.elements);
}

void UvWindow::ClickAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 at, bool doubleClick) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::vector<const edit::UvPickTarget*> targets = edit::CachedUvTargets(scope);
    const std::vector<std::vector<u8>> shown = ShownIslands(targets);
    // Auto (R§14.4), as the 3D view has it: an edge within reach, else the
    // face; a modifier keeps the kind already selected.
    edit::UvViewOptions& options = session.UvView();
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const bool edgeInReach =
        options.autoLevel && !modifier &&
        !edit::PickUvAt(targets, ToUv(at), kDotPx,
                        edit::UvAutoEdgeReach(targets, ToUv(at), zoom_, kEdgePx, shown), zoom_,
                        edit::UvLevel::Edge, shown)
             .empty();
    const edit::UvLevel level = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    const edit::SelectCombine combine = edit::CombineOf(
        io.KeyCtrl, io.KeyShift, doubleClick ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);
    edit::UvSelections& picks = session.UvPicksToChange();
    edit::UvPickResult pick = edit::PickUvAt(targets, ToUv(at), kDotPx, kEdgePx, zoom_, level, shown);
    // A click takes the element in every twin of a stack; Alt takes one, and
    // Alt again on the same place the next one round (S2).
    for (const edit::UvPickTarget* target : targets) {
        if (pick.empty() || target->mesh != pick.mesh)
            continue;
        if (!io.KeyAlt) {
            edit::AddUvTwins(pick, *target, level);
            altMesh_ = ~0u;
            break;
        }
        const std::vector<u32> ring = edit::UvTwinRing(*target, level, pick.primary);
        u32 chosen = ring.empty() ? pick.primary : ring.front();
        const auto last = std::find(ring.begin(), ring.end(), altElement_);
        if (altMesh_ == pick.mesh && altLevel_ == level && last != ring.end())
            chosen = ring[static_cast<usize>(last - ring.begin() + 1) % ring.size()];
        pick.elements = edit::UvElementsOf(*target, level, chosen);
        pick.primary = chosen;
        altMesh_ = pick.mesh;
        altElement_ = chosen;
        altLevel_ = level;
        break;
    }
    if (pick.empty()) {
        if (combine == edit::SelectCombine::Replace) {
            picks.ClearAt(options.level);
            overlay_.ClearNotice();
        }
        return;
    }
    options.level = level;
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    edit::CombineInto(picks.Of(pick.mesh).At(level), edit::PerMeshCombine(combine), pick.elements);
    picks.primaryMesh = pick.mesh;
    picks.primaryElement = pick.primary;
    // A double-click takes the UV loop at the Edge level (R§6.3), else the
    // island.
    if (doubleClick && level == edit::UvLevel::Edge) {
        const wem::Mesh* view = ViewMesh(session, scope, pick.mesh);
        if (const edit::UvPickTarget* target = view ? edit::CachedUvTarget(scope, pick.mesh) : nullptr)
            edit::CombineInto(picks.Of(pick.mesh).At(level), edit::PerMeshCombine(combine),
                              edit::UvLoopInWindow(*view, target->islands, pick.primary));
    } else if (doubleClick) {
        edit::UvSelect(scope, edit::ElementCommand::Linked);
    }
}

void UvWindow::PickMeshes(edit::EditSession& session, const std::vector<u32>& meshes, bool drag) {
    const ImGuiIO& io = ImGui::GetIO();
    const edit::SelectCombine combine =
        edit::CombineOf(io.KeyCtrl, io.KeyShift, drag ? edit::SelectGesture::Drag : edit::SelectGesture::Click);
    // The first caught is the primary, as the view's marquee makes it.
    edit::MeshSelection& picks = session.MeshPicks();
    if (edit::CombineInto(picks, combine, meshes))
        picks.Add(meshes.front());
}

bool UvWindow::SelectionBox(edit::EditSession& session, const edit::ElementScope& scope, Vector2f& low,
                            Vector2f& high) const {
    bool any = false;
    const edit::UvLevel level = session.UvView().level;
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        if (!target || !picks)
            continue;
        const auto grow = [&](u32 w) {
            if (w >= target->wedgeUv.size())
                return;
            const Vector2f p = target->wedgeUv[w];
            if (!any) {
                low = high = p;
                any = true;
            }
            low = {std::min(low.x, p.x), std::min(low.y, p.y)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y)};
        };
        const geom::Topology* topology = nullptr;
        if (const wem::Mesh* at = ViewMesh(session, scope, m); at && at->hasConnectivity())
            topology = &at->topology();
        if (level == edit::UvLevel::Vertex) {
            for (const u32 c : picks->corners.Items())
                grow(target->islands.wedgeOf(geom::HalfedgeId(c)));
        } else if (level == edit::UvLevel::Edge && topology) {
            for (const u32 h : picks->edges.Items()) {
                grow(target->islands.wedgeOf(geom::HalfedgeId(h)));
                grow(target->islands.wedgeOf(topology->next(geom::HalfedgeId(h))));
            }
        } else {
            // What moves: a face moves its island whole (W1), so the box is
            // the islands' and the pivot their centre, as the drag has it.
            std::vector<u32> islands;
            for (const u32 f : picks->faces.Items())
                if (const u32 island = target->islands.islandOf(f); island != wem::kInvalidIndex)
                    islands.push_back(island);
            std::sort(islands.begin(), islands.end());
            islands.erase(std::unique(islands.begin(), islands.end()), islands.end());
            for (const u32 island : islands)
                for (const u32 f : target->islands.facesOf(island))
                    if (f + 1 < target->faceOffsets.size())
                        for (u32 i = target->faceOffsets[f]; i < target->faceOffsets[f + 1]; ++i)
                            grow(target->faceWedges[i]);
        }
    }
    return any;
}

void UvWindow::PlaceGizmo(edit::EditSession& session, const edit::ElementScope& scope, bool offered) {
    gizmoShown_ = false;
    gizmoHot_ = {};
    if (offered && gesture_) {
        gizmoShown_ = true;
        gizmoHot_ = dragHit_;
        gizmoLayout_ = DragLayout();
        return;
    }
    if (!offered || gizmo_ == Gizmo::None || !SelectionBox(session, scope, boxLow_, boxHigh_)) {
        armed_ = {};
        return;
    }
    gizmoShown_ = true;
    gizmoLayout_ =
        uv_gizmo::LayoutOf(Vec(ToScreen(boxLow_)), Vec(ToScreen(boxHigh_)), Vec(size_), ImGuiDpiScale(), Vec(origin_));
    // Rotate and Scale turn and grow about the 2D cursor when it is the pivot;
    // each island's own centre is drawn at the selection's.
    if (session.UvView().pivot == edit::UvPivot::Cursor)
        gizmoLayout_.pivot = Vec(ToScreen(session.UvView().cursor));
    if (armed_.handle != uv_gizmo::Handle::None)
        gizmoHot_ = armed_;
    else if (hovered_ && !drag_.Pressing() && !ImGui::IsMouseDown(ImGuiMouseButton_Middle))
        gizmoHot_ = uv_gizmo::HandleAt(gizmoLayout_, ModeOf(gizmo_), Vec(ImGui::GetIO().MousePos));
}

uv_gizmo::Layout UvWindow::DragLayout() const {
    uv_gizmo::Layout layout = uv_gizmo::LayoutOf(Vec(ToScreen(pressLow_)), Vec(ToScreen(pressHigh_)), Vec(size_),
                                                 ImGuiDpiScale(), Vec(origin_));
    const Vector2f pivot = Vec(ToScreen(gesture_->pivot));
    switch (ModeOf(dragHit_.handle)) {
    case uv_gizmo::Mode::Move: {
        const Vector2f by{dragDelta_.x * zoom_, dragDelta_.y * zoom_};
        layout.low = layout.low + by;
        layout.high = layout.high + by;
        layout.centre = layout.centre + by;
        layout.pivot = layout.centre;
        break;
    }
    case uv_gizmo::Mode::Rotate:
        layout.pivot = pivot;
        break;
    case uv_gizmo::Mode::Scale:
        // So the handle held stays under the pointer.
        layout.low = pivot + (layout.low - pivot) * dragScale_;
        layout.high = pivot + (layout.high - pivot) * dragScale_;
        layout.centre = (layout.low + layout.high) * 0.5f;
        layout.pivot = pivot;
        break;
    }
    return layout;
}

void UvWindow::DrawGizmo(ImDrawList* dl) {
    using uv_gizmo::Handle;
    const uv_gizmo::Layout& g = gizmoLayout_;
    const uv_gizmo::Hit hot = gizmoHot_;
    const f32 dpi = g.dpi;
    const ImVec2 c = Im(g.centre);
    const ImVec2 about = Im(g.pivot);
    // A drag draws its own handles alone, at the lengths the tool gave them.
    const uv_gizmo::Mode tool = ModeOf(gizmo_);
    const uv_gizmo::Mode mode = gesture_ ? ModeOf(dragHit_.handle) : tool;
    // The handle under the pointer is heavier as well as yellow, as the 3D
    // view's is: a colour change alone is the cue hardest to see on a texture.
    const f32 stroke = 2.2f * dpi;
    const f32 hotStroke = 3.4f * dpi;
    // Everything over a dark rim, so it reads on a selection's orange and on
    // a light texture alike.
    const f32 rim = 2.0f * dpi;
    const auto line = [&](ImVec2 a, ImVec2 b, ImU32 ink, f32 width) {
        dl->AddLine(a, b, kGizmoRim, width + rim);
        dl->AddLine(a, b, ink, width);
    };
    const auto triangle = [&](ImVec2 a, ImVec2 b, ImVec2 e, ImU32 ink) {
        dl->AddTriangle(a, b, e, kGizmoRim, rim);
        dl->AddTriangleFilled(a, b, e, ink);
    };
    const auto grip = [&](ImVec2 at, f32 half, ImU32 ink) {
        dl->AddRectFilled(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), ink);
        dl->AddRect(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), kGizmoRim, 0.0f, 0,
                    1.0f * dpi);
    };
    const auto pivot = [&](ImVec2 at) {
        const f32 r = 5.0f * dpi;
        line(ImVec2(at.x - r, at.y), ImVec2(at.x + r, at.y), kGizmo, 1.5f * dpi);
        line(ImVec2(at.x, at.y - r), ImVec2(at.x, at.y + r), kGizmo, 1.5f * dpi);
    };
    // What moves; lit where a press inside the box moves it.
    if (mode != uv_gizmo::Mode::Rotate) {
        const bool inside = hot.handle == Handle::Inside;
        dl->AddRect(Im(g.low), Im(g.high), inside ? GizmoHot() : kGizmoBox, 0.0f, 0, (inside ? 2.0f : 1.0f) * dpi);
    }
    const auto moveHandles = [&] {
        const auto arrow = [&](ImVec2 dir, f32 length, ImU32 rest, bool on, const char* letter) {
            const ImU32 ink = on ? GizmoHot() : rest;
            const f32 grow = on ? 1.2f : 1.0f;
            const f32 head = 11.0f * dpi * grow;
            const f32 wing = 5.0f * dpi * grow;
            const f32 start = g.grip * 1.4f + 2.0f * dpi;
            const ImVec2 tip(c.x + dir.x * length, c.y + dir.y * length);
            const ImVec2 base(tip.x - dir.x * head, tip.y - dir.y * head);
            line(ImVec2(c.x + dir.x * start, c.y + dir.y * start), base, ink, on ? hotStroke : stroke);
            const ImVec2 n(-dir.y, dir.x);
            triangle(tip, ImVec2(base.x + n.x * wing, base.y + n.y * wing),
                     ImVec2(base.x - n.x * wing, base.y - n.y * wing), ink);
            // The axis's letter past the head: which way U runs reads without
            // knowing the colours.
            const ImVec2 size = ImGui::CalcTextSize(letter);
            const f32 gap = 4.0f * dpi;
            const ImVec2 at(tip.x + dir.x * (gap + size.x * 0.5f) - size.x * 0.5f,
                            tip.y + dir.y * (gap + size.y * 0.5f) - size.y * 0.5f);
            for (const ImVec2 by : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1)})
                dl->AddText(ImVec2(at.x + by.x * dpi, at.y + by.y * dpi), kGizmoRim, letter);
            dl->AddText(at, ink, letter);
        };
        arrow(ImVec2(1.0f, 0.0f), uv_gizmo::ArrowOf(g, tool, 0), AxisU(), hot.handle == Handle::AxisU, "U");
        arrow(ImVec2(0.0f, 1.0f), uv_gizmo::ArrowOf(g, tool, 1), AxisV(), hot.handle == Handle::AxisV, "V");
        const bool on = hot.handle == Handle::Centre;
        grip(c, g.grip * 1.4f * (on ? 1.2f : 1.0f), on ? GizmoHot() : kGizmoCentre);
    };
    const auto scaleHandles = [&] {
        for (u8 i = 0; i < 4; ++i) {
            const bool on = hot.handle == Handle::Corner && hot.index == i;
            grip(Im(uv_gizmo::CornerOf(g, i)), g.grip * (on ? 1.3f : 1.0f), on ? GizmoHot() : kGizmo);
        }
        // A side is its axis's colour: it stretches that one alone.
        for (u8 i = 0; i < 4; ++i) {
            if (!uv_gizmo::SidesStand(g, mode, uv_gizmo::SideAxis(i)))
                continue;
            const bool on = hot.handle == Handle::Side && hot.index == i;
            const ImU32 rest = uv_gizmo::SideAxis(i) == 0 ? AxisU() : AxisV();
            grip(Im(uv_gizmo::SideOf(g, i)), g.grip * 0.85f * (on ? 1.3f : 1.0f), on ? GizmoHot() : rest);
        }
    };
    switch (mode) {
    case uv_gizmo::Mode::All:
        // The pivot off the box is the 2D cursor, which draws itself.
        scaleHandles();
        moveHandles();
        break;
    case uv_gizmo::Mode::Move:
        moveHandles();
        break;
    case uv_gizmo::Mode::Rotate: {
        const bool on = hot.handle == Handle::Ring || hot.handle == Handle::Knob;
        const ImU32 ink = on ? GizmoHot() : kGizmo;
        const f32 width = on ? hotStroke : stroke;
        // A band as wide as the ring's reach: something to take hold of, not
        // a hairline over the texture.
        dl->AddCircle(about, g.ring, on ? GizmoHot(64) : kGizmoBand, 72, 14.0f * dpi);
        dl->AddCircle(about, g.ring, kGizmoRim, 72, width + rim);
        dl->AddCircle(about, g.ring, ink, 72, width);
        if (!gesture_) {
            // The way it goes: a heavier arc up to the right with a head at
            // each end, as a turn is drawn everywhere.
            const f32 from = -65.0f * kPi / 180.0f;
            const f32 to = -25.0f * kPi / 180.0f;
            for (const auto& [colour, thickness] : {std::pair{kGizmoRim, width + 1.5f * dpi + rim},
                                                    std::pair{ink, width + 1.5f * dpi}}) {
                dl->PathArcTo(about, g.ring, from, to, 12);
                dl->PathStroke(colour, 0, thickness);
            }
            for (const auto& [angle, way] : {std::pair{from, -1.0f}, std::pair{to, 1.0f}}) {
                const ImVec2 at(about.x + std::cos(angle) * g.ring, about.y + std::sin(angle) * g.ring);
                const ImVec2 along(-std::sin(angle) * way, std::cos(angle) * way);
                const ImVec2 out(std::cos(angle), std::sin(angle));
                const f32 length = 10.0f * dpi;
                const f32 wing = 6.0f * dpi;
                triangle(ImVec2(at.x + along.x * length, at.y + along.y * length),
                         ImVec2(at.x + out.x * wing, at.y + out.y * wing),
                         ImVec2(at.x - out.x * wing, at.y - out.y * wing), ink);
            }
        }
        pivot(about);
        break;
    }
    case uv_gizmo::Mode::Scale:
        scaleHandles();
        pivot(about);
        break;
    }
    // Rotate's knob over the box wherever there is no ring, so a turn is one
    // drag away: on a stem from the top side, a turning arrow on a dark disc.
    if (!gesture_ && mode != uv_gizmo::Mode::Rotate) {
        const bool on = hot.handle == Handle::Knob;
        const ImU32 ink = on ? GizmoHot() : kGizmo;
        const ImVec2 k = Im(g.knob);
        const f32 r = g.knobRadius * (on ? 1.2f : 1.0f);
        if (g.knob.y + r < g.low.y)
            line(ImVec2(k.x, g.low.y), ImVec2(k.x, k.y + r), kGizmoBox, 1.0f * dpi);
        dl->AddCircleFilled(k, r, kGizmoRim, 24);
        dl->AddCircle(k, r, ink, 24, (on ? 1.6f : 1.0f) * dpi);
        const f32 arc = r * 0.55f;
        const f32 from = -0.95f * kPi;
        const f32 to = 0.45f * kPi;
        dl->PathArcTo(k, arc, from, to, 16);
        dl->PathStroke(ink, 0, 1.8f * dpi);
        const ImVec2 at(k.x + std::cos(to) * arc, k.y + std::sin(to) * arc);
        const ImVec2 along(-std::sin(to), std::cos(to));
        const ImVec2 out(std::cos(to), std::sin(to));
        const f32 length = 3.5f * dpi;
        const f32 wing = 3.0f * dpi;
        dl->AddTriangleFilled(ImVec2(at.x + along.x * length, at.y + along.y * length),
                              ImVec2(at.x + out.x * wing, at.y + out.y * wing),
                              ImVec2(at.x - out.x * wing, at.y - out.y * wing), ink);
    }
    if (gesture_)
        DrawDragFeedback(dl);
}

void UvWindow::DrawDragFeedback(ImDrawList* dl) {
    using uv_gizmo::Handle;
    const uv_gizmo::Layout& g = gizmoLayout_;
    const f32 dpi = g.dpi;
    const uv_gizmo::Mode mode = ModeOf(dragHit_.handle);
    // Where it began, dashed, so the change reads against it.
    if (mode != uv_gizmo::Mode::Rotate) {
        const ImVec2 a = ToScreen(pressLow_);
        const ImVec2 b = ToScreen(pressHigh_);
        for (const auto& [from, to] : {std::pair{a, ImVec2(b.x, a.y)}, std::pair{ImVec2(b.x, a.y), b},
                                       std::pair{b, ImVec2(a.x, b.y)}, std::pair{ImVec2(a.x, b.y), a}})
            Dashed(dl, from, to, kGizmoBox, 1.0f * dpi);
    }
    // An axis move's axis across the canvas, through the middle of where the
    // drag began.
    if (dragHit_.handle == Handle::AxisU || dragHit_.handle == Handle::AxisV) {
        const ImVec2 at = ToScreen((pressLow_ + pressHigh_) * 0.5f);
        if (dragHit_.handle == Handle::AxisU)
            dl->AddLine(ImVec2(origin_.x, at.y), ImVec2(origin_.x + size_.x, at.y), AxisU(90), 1.0f * dpi);
        else
            dl->AddLine(ImVec2(at.x, origin_.y), ImVec2(at.x, origin_.y + size_.y), AxisV(90), 1.0f * dpi);
    }
    // The turn so far, from where the ring was grabbed.
    if (mode == uv_gizmo::Mode::Rotate && std::abs(dragTurn_) > 1e-4f) {
        const f32 grabbed = std::atan2(pressUv_.y - gesture_->pivot.y, pressUv_.x - gesture_->pivot.x);
        const ImVec2 c = Im(g.pivot);
        const i32 slices = std::max(2, static_cast<i32>(std::abs(dragTurn_) / (2.0f * kPi) * 72.0f) + 1);
        dl->PathLineTo(c);
        for (i32 i = 0; i <= slices; ++i) {
            const f32 angle = grabbed + dragTurn_ * (static_cast<f32>(i) / static_cast<f32>(slices));
            dl->PathLineTo(ImVec2(c.x + std::cos(angle) * g.ring, c.y + std::sin(angle) * g.ring));
        }
        dl->PathFillConcave(GizmoHot(64));
        for (const f32 angle : {grabbed, grabbed + dragTurn_})
            dl->AddLine(ImVec2(c.x + std::cos(angle) * g.ring * 0.8f, c.y + std::sin(angle) * g.ring * 0.8f),
                        ImVec2(c.x + std::cos(angle) * g.ring * 1.15f, c.y + std::sin(angle) * g.ring * 1.15f),
                        GizmoHot(), 2.0f * dpi);
    }
    // What it has done, beside the pointer: numbers and axis letters only.
    // "\xC3\x97" is the multiplication sign and "\xC2\xB0" the degree sign.
    char text[64];
    switch (mode) {
    case uv_gizmo::Mode::Move:
        if (dragHit_.handle == Handle::AxisU)
            std::snprintf(text, sizeof(text), "U %+.4f", dragDelta_.x);
        else if (dragHit_.handle == Handle::AxisV)
            std::snprintf(text, sizeof(text), "V %+.4f", dragDelta_.y);
        else
            std::snprintf(text, sizeof(text), "U %+.4f  V %+.4f", dragDelta_.x, dragDelta_.y);
        break;
    case uv_gizmo::Mode::Rotate:
        // Anticlockwise on screen is positive, as an angle is read; v runs
        // down, so that is the transform's negative.
        std::snprintf(text, sizeof(text), "%+.1f\xC2\xB0", -dragTurn_ * 180.0f / kPi);
        break;
    case uv_gizmo::Mode::Scale:
        if (dragHit_.handle == Handle::Side) {
            const bool u = uv_gizmo::SideAxis(dragHit_.index) == 0;
            std::snprintf(text, sizeof(text), "%s \xC3\x97%.3f", u ? "U" : "V", u ? dragScale_.x : dragScale_.y);
        } else if (dragScale_.x == dragScale_.y) {
            std::snprintf(text, sizeof(text), "\xC3\x97%.3f", dragScale_.x);
        } else {
            std::snprintf(text, sizeof(text), "U \xC3\x97%.3f  V \xC3\x97%.3f", dragScale_.x, dragScale_.y);
        }
        break;
    }
    const ImVec2 size = ImGui::CalcTextSize(text);
    const f32 pad = 4.0f * dpi;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 at(std::min(mouse.x + 18.0f * dpi, origin_.x + size_.x - size.x - pad),
                    std::min(mouse.y + 14.0f * dpi, origin_.y + size_.y - size.y - pad));
    dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + size.x + pad, at.y + size.y + pad), kPlate,
                      3.0f * dpi);
    dl->AddText(at, kPlateText, text);
}

bool UvWindow::RunGizmo(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope) {
    if (!gizmoShown_)
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    const auto open = [&](uv_gizmo::Hit hit) {
        auto gesture = std::make_shared<edit::UvTransformGesture>();
        if (edit::BeginTransform(scope, *gesture).Refused())
            return;
        // The session holds it (§4.1): Undo cancels it, a command settles it,
        // and the window only looks.
        edit::EditSession::HostGesture host;
        host.apply = [gesture](edit::EditSession& s) { edit::EndTransform(s, *gesture); };
        host.cancel = [gesture](edit::EditSession& s) { edit::CancelTransform(s, *gesture); };
        host.token = gesture.get();
        session.BeginHostGesture(std::move(host));
        gesture_ = std::move(gesture);
        dragHit_ = hit;
        pressUv_ = lastUv_ = ToUv(pressAt_);
        pressLow_ = boxLow_;
        pressHigh_ = boxHigh_;
        turn_ = 0.0f;
        dragDelta_ = Vector2f{0, 0};
        dragTurn_ = 0.0f;
        dragScale_ = Vector2f{1, 1};
    };
    if (armed_.handle != uv_gizmo::Handle::None) {
        // A click if it comes up where it went down, a drag once it leaves.
        const uv_gizmo::Hit hit = armed_;
        const f32 dx = io.MousePos.x - pressAt_.x;
        const f32 dy = io.MousePos.y - pressAt_.y;
        if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            armed_ = {};
        } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            armed_ = {};
            if (hit.handle == uv_gizmo::Handle::Inside)
                ClickAt(session, scope, pressAt_, false);
        } else if (dx * dx + dy * dy > io.MouseDragThreshold * io.MouseDragThreshold) {
            armed_ = {};
            open(hit);
        }
        if (!gesture_) {
            DrawGizmo(dl);
            ImGui::SetMouseCursor(CursorOf(hit));
            return true;
        }
    }
    if (!gesture_) {
        DrawGizmo(dl);
        if (gizmoHot_.handle == uv_gizmo::Handle::None)
            return false;
        ImGui::SetMouseCursor(CursorOf(gizmoHot_));
        // A double-click is a pick, never a move.
        if (!hovered_ || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            return false;
        pressAt_ = io.MousePos;
        armed_ = gizmoHot_;
        return true;
    }

    // In a drag: the handle's transform, every frame, journalled once on
    // release; Escape puts it all back.
    if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        EndDrag(session, false);
        return true;
    }
    const Vector2f now = ToUv(io.MousePos);
    Vector2f delta{0, 0};
    f32 radians = 0.0f;
    Vector2f scale{1, 1};
    switch (ModeOf(dragHit_.handle)) {
    case uv_gizmo::Mode::Move:
        // Shift holds a free move to its main axis.
        delta = uv_gizmo::MoveDelta(dragHit_.handle, pressUv_, now, io.KeyShift);
        // Snap to texels, which Ctrl inverts (§7.1).
        if (session.UvView().snap != io.KeyCtrl && textureSize_ > 0) {
            const f32 texel = 1.0f / static_cast<f32>(textureSize_);
            delta = Vector2f{std::round(delta.x / texel) * texel, std::round(delta.y / texel) * texel};
        }
        break;
    case uv_gizmo::Mode::Rotate:
        // Ctrl snaps to 15 degrees (W3).
        turn_ = uv_gizmo::Turn(turn_, gesture_->pivot, lastUv_, now);
        radians = uv_gizmo::SnapTurn(turn_, io.KeyCtrl ? 15.0f * kPi / 180.0f : 0.0f);
        break;
    case uv_gizmo::Mode::Scale:
        // Shift frees a corner's two axes; Ctrl snaps to tenths (W3).
        scale = uv_gizmo::ScaleFactors(dragHit_, gesture_->pivot, pressUv_, now, io.KeyShift,
                                       io.KeyCtrl ? 0.1f : 0.0f);
        break;
    }
    lastUv_ = now;
    dragDelta_ = delta;
    dragTurn_ = radians;
    dragScale_ = scale;
    edit::TrackTransform(scope, *gesture_, delta, radians, scale);
    edit::InvalidateUvTargets(session, gesture_->meshes);
    // On screen as it happens (§11.2); the release rebuilds.
    overlay_.LiveWrite(session, *gesture_);
    gizmoLayout_ = DragLayout();
    gizmoHot_ = dragHit_;
    DrawGizmo(dl);
    ImGui::SetMouseCursor(CursorOf(dragHit_));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        EndDrag(session, true);
    return true;
}

} // namespace whiteout::flakes

#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/uv/uv_window.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/profile_edits.h"
#include "edit/select_combine.h"
#include "imgui_theme.h"
#include "localization.h"
#include "ui/drag_select.h"
#include "ui/form_kit.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/ui_layout.h"
#include "ui/uv_gizmo_draw.h"
#include "ui/wheel_popup.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/uv/uv_overlay.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace wem = ::whiteout::models::wem;

using form_kit::T;

/// Show overlaps' tint (R§6.3).
constexpr ImU32 kOverlap = IM_COL32(235, 50, 50, 120);
constexpr ImU32 kStrip = IM_COL32(255, 255, 255, 50);
constexpr f32 kDotPx = 8.0f;
constexpr f32 kEdgePx = 6.0f;

/// A texture the backdrop can show: a file, not a replaceable the game fills.
bool HasImage(const wem::TextureRef& ref) {
    return !ref.path.empty() && ref.replaceableId == 0;
}

/// The texture the user picked for the backdrop, or none: kept by path, so a
/// texture deleted or renumbered under it gives the material's back.
u32 PickedBackdrop(const wem::Document& document, const std::string& path) {
    if (path.empty())
        return wem::kInvalidIndex;
    for (u32 t = 0; t < document.textures.size(); ++t)
        if (HasImage(document.textures[t]) && document.textures[t].path == path)
            return t;
    return wem::kInvalidIndex;
}

const wem::Mesh* ViewMesh(edit::EditSession& session, const edit::ElementScope& scope, u32 mesh) {
    const edit::PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return nullptr;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return mesh < model.meshes.size() ? &view->View(model, mesh) : nullptr;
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

UvWindow::UvWindow(UiContext& ctx, UvOverlay& overlay)
    : ctx_(ctx), overlay_(overlay), layout_(ctx.app.Service()) {}
UvWindow::~UvWindow() = default;

ImVec2 UvWindow::ToScreen(const Vector2f& at) const {
    return canvas_.ToScreen(at);
}

Vector2f UvWindow::ToUv(ImVec2 screen) const {
    return canvas_.ToUv(screen);
}

void UvWindow::EndFrame() {
    backdrop_.EndFrame();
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
        layout_.Clear();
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
    const auto nameOf = [&](u32 m) { return ui::MeshLabel(model, m); };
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
    if (ui::SearchCombo combo("##uv.mesh", preview.c_str(), pickable.size()); combo) {
        if (combo.Row(T("uv.window.mesh.all"), shown.empty()))
            picks.Clear();
        ImGui::Separator();
        // Ctrl adds or takes one away and keeps the list open.
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        for (u32 m = 0; m < pickable.size(); ++m) {
            if (!pickable[m])
                continue;
            const std::string label = nameOf(m) + "##uvmesh" + std::to_string(m);
            if (combo.Row(label.c_str(), picks.Contains(m), true, 0.0f, ctrl)) {
                if (ctrl)
                    picks.Toggle(m);
                else
                    picks.Set(m);
            }
        }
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
        const bool texture = kBackdrops[i].backdrop == edit::UvBackdrop::Texture;
        // Texture's tip names the image it shows.
        std::string image;
        if (texture) {
            const u32 picked = PickedBackdrop(session.Document(), options.backdropImage);
            image = picked != wem::kInvalidIndex ? ui::TextureLabel(session.Document(), picked)
                                                 : T("uv.window.backdrop.material");
        }
        if (track_ui::ToolButton(kBackdrops[i].id, kBackdrops[i].icon, options.backdrop == kBackdrops[i].backdrop,
                                 T(kBackdrops[i].key), texture ? image.c_str() : nullptr))
            options.backdrop = kBackdrops[i].backdrop;
        if (texture) {
            ImGui::SameLine(0.0f, 0.0f);
            BuildBackdropPicker(session);
        }
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    if (track_ui::ToolButton("##uv.stretch", ui::Icon::ViewStretch, options.stretch, T("uv.window.stretch"),
                             T("uv.window.stretch.tip")))
        options.stretch = !options.stretch;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.overlaps", ui::Icon::Overlaps, options.overlaps, T("uv.window.overlaps"),
                             T("uv.window.overlaps.tip")))
        options.overlaps = !options.overlaps;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.snap", ui::Icon::Magnet, options.snap, T("uv.window.snap"),
                             T("uv.window.snap.tip")))
        options.snap = !options.snap;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.live", ui::Icon::Loop, options.live, T("uv.window.live"), T("uv.window.live.tip")))
        options.live = !options.live;
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.frame", ui::Icon::FrameSelected, false, T("uv.window.frame"),
                             hotkeys::WithKeys(T("uv.window.frame.tip"), hotkeys::Hotkey::FrameWindow).c_str()))
        Frame();
    ImGui::SameLine(0.0f, track_ui::ToolGap());
    if (track_ui::ToolButton("##uv.isolate", ui::Icon::Isolate, isolate_, T("uv.window.isolate"),
                             hotkeys::Expand(T("uv.window.isolate.tip")).c_str()))
        ToggleIsolate(session, overlay_.Scope(session));
}

void UvWindow::BuildBackdropPicker(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const wem::Document& document = session.Document();
    const f32 side = ImGui::GetFrameHeight();
    if (ImGui::ArrowButtonEx("##uv.backdrop.image", ImGuiDir_Down, ImVec2(std::floor(side * 0.55f), side)) ||
        shotPicker_)
        ImGui::OpenPopup("##uv.backdrop.images");
    shotPicker_ = false;
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(T("uv.window.backdrop.image"));
        ui::WrappedTextDisabled(T("uv.window.backdrop.image.tip"), ImGui::GetFontSize() * 24.0f);
        ImGui::EndTooltip();
    }
    // Under the arrow, as a drop-down opens, not where the pointer was.
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y), ImGuiCond_Appearing);
    if (!ImGui::BeginPopup("##uv.backdrop.images"))
        return;
    // Either way the Texture backdrop is what then shows.
    const u32 picked = PickedBackdrop(document, options.backdropImage);
    if (ImGui::Selectable(T("uv.window.backdrop.material"), picked == wem::kInvalidIndex)) {
        options.backdropImage.clear();
        options.backdrop = edit::UvBackdrop::Texture;
    }
    ImGui::Separator();
    bool any = false;
    for (u32 t = 0; t < document.textures.size(); ++t) {
        const wem::TextureRef& ref = document.textures[t];
        if (!HasImage(ref))
            continue;
        any = true;
        const std::string label = ui::TextureLabel(document, t) + "##uvbackdrop" + std::to_string(t);
        if (ImGui::Selectable(label.c_str(), t == picked)) {
            options.backdropImage = ref.path;
            options.backdrop = edit::UvBackdrop::Texture;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", ref.path.c_str());
    }
    if (!any)
        ImGui::TextDisabled("%s", T("mat.panel.no_textures"));
    ImGui::EndPopup();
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
    if (track_ui::ToolButton("##uv.tool.cut", ui::Icon::SeamBrush, !select, T("uv.tool.cut_brush"),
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
    uv_gizmo::DrawCursor(dl, ToScreen(options.cursor), ImGuiDpiScale());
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

ui::UvBackdropImage UvWindow::BackdropOf(edit::EditSession& session, const edit::ElementScope& scope) const {
    ui::UvBackdropImage out;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    u32 texture = PickedBackdrop(document, session.UvView().backdropImage);
    if (texture == wem::kInvalidIndex) {
        // The primary selected mesh's material, else the first offered one's.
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
        texture = edit::UvImageOf(document, session.ModelIndex(), session.Profile(), mesh, session.UvView().set);
    }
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

void UvWindow::DrawBackdrop(ImDrawList* dl, edit::EditSession& session, const ui::UvBackdropImage& image) {
    const edit::UvBackdrop mode = session.UvView().backdrop;
    if (mode == edit::UvBackdrop::None)
        return;
    if (const u32 size = backdrop_.Draw(dl, canvas_, ctx_, image, mode == edit::UvBackdrop::Checker))
        textureSize_ = size;
}

void UvWindow::DrawIslands(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope) {
    const edit::UvViewOptions& options = session.UvView();
    const edit::UvLevel level = options.level;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool cut = options.tool == edit::UvTool::CutBrush;
    // The hover: what a click would pick, repainted; and the island the 3D
    // view's pointer is over, repainted here (R§6.3).
    std::vector<const edit::UvPickTarget*> hoverTargets;
    const UvOverlay::SharedHover viewHover = hovered_ ? UvOverlay::SharedHover{} : overlay_.ViewHover(session);
    const std::vector<const edit::UvPickTarget*> targets = edit::CachedUvTargets(scope);
    std::vector<std::vector<u8>> shown;
    layout_.Begin();
    for (const edit::UvPickTarget* target : targets) {
        const u32 m = target->mesh;
        const wem::Mesh* at = ViewMesh(session, scope, m);
        if (!at || !at->hasConnectivity())
            continue;
        hoverTargets.push_back(target);
        shown.push_back(ShownIslands(*target));
        layout_.Draw(dl, canvas_,
                     {.target = *target,
                      .view = *at,
                      .picks = edit::ActiveUvPicks(session).Find(m),
                      .selection = session.SelectionSerial(),
                      .options = options,
                      .viewIsland = viewHover.mesh == m ? target->islands.islandOf(viewHover.face)
                                                        : wem::kInvalidIndex,
                      .shown = shown.back()});
    }
    if (options.meshLevel) {
        // The Mesh level lights a whole mesh: the one under the pointer here,
        // which the view lights too, else the one under the view's.
        u32 lit = overlay_.ViewMeshHover();
        if (hovered_ && !drag_.Pressing()) {
            const edit::UvPickResult under =
                edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, canvas_.zoom, edit::UvLevel::Face, shown);
            lit = under.empty() ? ~0u : under.mesh;
            overlay_.HoverMesh(lit);
        }
        for (const edit::UvPickTarget* target : hoverTargets)
            if (target->mesh == lit)
                layout_.HoverMesh(dl, canvas_, *target);
    } else if (hovered_ && !drag_.Pressing() && !gesture_ && !OnHandle()) {
        // What a click would take: Auto's edge or face (R§14.4), else the
        // level's own -- in every twin of a stack, or with Alt the one (S2).
        const ImGuiIO& io = ImGui::GetIO();
        const bool modifier = io.KeyCtrl || io.KeyShift;
        // Auto's reach shrinks with the face under the pointer (S3).
        const bool edgeInReach =
            !cut && options.autoLevel && !modifier &&
            !edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx,
                            edit::UvAutoEdgeReach(hoverTargets, ToUv(mouse), canvas_.zoom, kEdgePx, shown), canvas_.zoom,
                            edit::UvLevel::Edge, shown)
                 .empty();
        // The Cut brush takes edges alone.
        const edit::UvLevel at =
            cut ? edit::UvLevel::Edge : edit::ClickLevel(level, options.autoLevel, modifier, edgeInReach);
        // An island is found by the face under the pointer, and named by its stack.
        const edit::UvLevel by = at == edit::UvLevel::Island ? edit::UvLevel::Face : at;
        edit::UvPickResult hover = edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, canvas_.zoom, by, shown);
        const bool one = cut || io.KeyAlt;
        const wem::Mesh* under = hover.empty() ? nullptr : ViewMesh(session, scope, hover.mesh);
        const edit::UvPickTarget* target = under ? edit::CachedUvTarget(scope, hover.mesh) : nullptr;
        if (target) {
            const u32 island = target->islands.islandOf(hover.primary);
            const HoverName now{hover.mesh, target->made, at,
                                at == edit::UvLevel::Island && island < target->stackOf.size() ? target->stackOf[island]
                                                                                               : hover.primary,
                                one};
            // With Shift, the way a click would take there lights with it, or the
            // path the brush would cut.
            if (!(now == lastHover_) || io.KeyShift) {
                if (by != at)
                    hover = edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, canvas_.zoom, at, shown);
                if (!cut) {
                    overlay_.AddWay(scope, at, hover, Vector3f{0, 0, 0});
                } else if (io.KeyShift) {
                    const u32 edge = geom::Topology::edge(geom::HalfedgeId(hover.primary)).value();
                    hover.elements = edit::UvSidesOfEdges(
                        *under, target->islands, overlay_.CutPathTo(scope, hover.mesh, edge, Vector3f{0, 0, 0}));
                }
                if (!one)
                    edit::AddUvTwins(hover, *target, at);
                hoverElements_ = std::move(hover.elements);
                ++hoverSerial_;
                lastHover_ = io.KeyShift ? HoverName{} : now;
            }
            // The 3D view repaints the island under it, and its twins.
            if (under->hasConnectivity()) {
                const u32 e = hover.primary;
                const geom::Topology& topology = under->topology();
                if (at == edit::UvLevel::Face || at == edit::UvLevel::Island)
                    overlay_.SetWindowHover({hover.mesh, e, !one});
                else if (e < topology.halfedgeCount() && topology.face(geom::HalfedgeId(e)).valid())
                    overlay_.SetWindowHover({hover.mesh, topology.face(geom::HalfedgeId(e)).value(), !one});
            }
            layout_.Hover(dl, canvas_, *target, *under, at, hoverElements_, hoverSerial_);
        }
    }
    // The Cut brush's drag so far.
    for (const edit::UvPickTarget* target : hoverTargets)
        if (cutting_ && target->mesh == cutMesh_)
            layout_.Hover(dl, canvas_, *target, *ViewMesh(session, scope, cutMesh_), edit::UvLevel::Edge, cutSides_);
    layout_.End();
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
    // Nothing selected isolates nothing, and says so.
    if (!any) {
        isolate_ = false;
        isolateFaces_.clear();
        overlay_.Run([](const edit::ElementScope&) {
            return edit::UvRefusal{.key = "edit.uv.refused.empty_selection"};
        });
    }
}

void UvWindow::DrawOverlaps(ImDrawList* dl, const edit::ElementScope& scope) {
    const auto shown = edit::LatestProblems(scope);
    // Another set's texels are not this one's.
    if (!shown || shown.key->set != scope.session.UvView().set)
        return;
    for (const edit::UvProblems::OverlapMap& map : shown->overlapMaps) {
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
    canvas_.origin = ImGui::GetCursorScreenPos();
    canvas_.size = ImVec2(std::max(avail.x, 64.0f), std::max(avail.y - status, 64.0f));
    ImGui::InvisibleButton("##uvcanvas", canvas_.size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    hovered_ = ImGui::IsItemHovered();
    // An Undo cancelled the drag, or a command settled it: it is over here too.
    if (gesture_ && !Dragging(session))
        gesture_.reset();

    if (frameNext_ || canvas_.zoom <= 0.0f) {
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
            if (const wem::Mesh* at = ViewMesh(session, scope, m); at && at->hasConnectivity())
                for (const u32 h : picks->edges.Items())
                    if (h < at->topology().halfedgeCount())
                        for (const geom::HalfedgeId end :
                             {geom::HalfedgeId(h), at->topology().next(geom::HalfedgeId(h))})
                            if (const u32 w = target->islands.wedgeOf(end); w < target->wedgeUv.size())
                                grow(target->wedgeUv[w]);
            for (const u32 f : picks->faces.Items())
                if (f + 1 < target->faceOffsets.size())
                    for (u32 i = target->faceOffsets[f]; i < target->faceOffsets[f + 1]; ++i)
                        grow(target->wedgeUv[target->faceWedges[i]]);
        }
        if (!any) {
            low = {0.0f, 0.0f};
            high = {1.0f, 1.0f};
        }
        canvas_.Fit(low, high);
        frameNext_ = false;
    }

    // Navigation: the wheel about the pointer, a middle drag pans (§10.1).
    const ImGuiIO& io = ImGui::GetIO();
    canvas_.Navigate(hovered_, ImGui::IsItemActive());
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
    canvas_.Begin(dl);
    DrawBackdrop(dl, session, BackdropOf(session, scope));
    // The tile, and the staging strip beside it where new islands wait.
    canvas_.DrawTile(dl);
    for (const auto& [a, b] : {std::pair{Vector2f{1, 0}, Vector2f{2, 0}}, std::pair{Vector2f{2, 0}, Vector2f{2, 1}},
                               std::pair{Vector2f{2, 1}, Vector2f{1, 1}}})
        ui::DashedLine(dl, ToScreen(a), ToScreen(b), kStrip, 1.0f);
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
    canvas_.End(dl);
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
        edge = edit::PickUvAt(targets, ToUv(io.MousePos), kDotPx, kEdgePx, canvas_.zoom, edit::UvLevel::Edge,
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
        overlay_.SetLastCut(mesh, geom::Topology::edge(geom::HalfedgeId(edge.primary)).value());
        return;
    }
    if (hovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        cutting_ = true;
        cutMesh_ = ~0u;
        cutSides_.clear();
        // Shift: the path from the last edge marked, in this view or the 3D one.
        const wem::Mesh* view = io.KeyShift && !edge.empty() ? ViewMesh(session, scope, edge.mesh) : nullptr;
        if (const edit::UvPickTarget* target = view ? edit::CachedUvTarget(scope, edge.mesh) : nullptr) {
            cutMesh_ = edge.mesh;
            const u32 to = geom::Topology::edge(geom::HalfedgeId(edge.primary)).value();
            cutSides_ = edit::UvSidesOfEdges(*view, target->islands,
                                             overlay_.CutPathTo(scope, edge.mesh, to, Vector3f{0, 0, 0}));
            // The one clicked last, which is where the next path starts.
            std::erase(cutSides_, edge.primary);
            cutSides_.push_back(edge.primary);
        }
    }
    // Every UV edge the pointer crosses, on one mesh.
    if (cutting_ && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !edge.empty() && !io.KeyShift) {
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
            overlay_.SetLastCut(mesh, geom::Topology::edge(geom::HalfedgeId(cutSides_.back())).value());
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
        drag_.Track(io.MousePos, ImGui::IsMouseDown(ImGuiMouseButton_Left), session.ElementToolState().lasso,
                    ImGui::GetWindowDrawList());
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
                edit::PickUvAt(targets, ToUv(io.MousePos), kDotPx, kEdgePx, canvas_.zoom, edit::UvLevel::Face, shown);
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
                        edit::UvAutoEdgeReach(targets, ToUv(at), canvas_.zoom, kEdgePx, shown), canvas_.zoom,
                        edit::UvLevel::Edge, shown)
             .empty();
    const edit::UvLevel level = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    edit::UvPickResult pick = edit::PickUvAt(targets, ToUv(at), kDotPx, kEdgePx, canvas_.zoom, level, shown);
    const bool way = !doubleClick && overlay_.AddWay(scope, level, pick, Vector3f{0, 0, 0});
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
        // On its own, unless Shift brought the way to it.
        if (!way)
            pick.elements = edit::UvElementsOf(*target, level, chosen);
        pick.primary = way ? pick.primary : chosen;
        altMesh_ = pick.mesh;
        altElement_ = chosen;
        altLevel_ = level;
        break;
    }
    overlay_.Take(session, level, pick, way, doubleClick);
    if (pick.empty())
        return;
    // A double-click takes the UV loop at the Edge level (R§6.3), else the
    // island.
    if (doubleClick && level == edit::UvLevel::Edge) {
        const wem::Mesh* view = ViewMesh(session, scope, pick.mesh);
        const edit::SelectCombine combine =
            edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::DoubleClick);
        if (const edit::UvPickTarget* target = view ? edit::CachedUvTarget(scope, pick.mesh) : nullptr)
            edit::CombineInto(session.UvPicksToChange().Of(pick.mesh).At(level), edit::PerMeshCombine(combine),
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
                            Vector2f& high) {
    const edit::UvViewOptions& options = session.UvView();
    std::vector<u64> from{session.SelectionSerial(), static_cast<u64>(options.level), options.meshLevel ? 1ull : 0ull};
    for (const edit::UvPickTarget* target : edit::CachedUvTargets(scope))
        from.push_back(target->serial);
    if (measured_.from != from) {
        measured_ = {.from = std::move(from)};
        measured_.any = MeasureSelection(session, scope, measured_.low, measured_.high);
    }
    if (measured_.any) {
        low = measured_.low;
        high = measured_.high;
    }
    return measured_.any;
}

bool UvWindow::MeasureSelection(edit::EditSession& session, const edit::ElementScope& scope, Vector2f& low,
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

} // namespace whiteout::flakes

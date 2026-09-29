#include "ui/uv_window.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/select_combine.h"
#include "localization.h"
#include "texture_thumbnail_cache.h"
#include "ui/drag_select.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/uv_overlay.h"
#include "ui/wheel_popup.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

// The element display's two colours (§10.1): a selection and a hover repaint
// the element itself.
constexpr ImU32 kSelected = IM_COL32(255, 140, 26, 255);
constexpr ImU32 kHovered = IM_COL32(255, 217, 89, 255);
constexpr ImU32 kSelectedFill = IM_COL32(255, 140, 26, 70);
constexpr ImU32 kHoveredFill = IM_COL32(255, 217, 89, 60);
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
constexpr f32 kDotPx = 8.0f;
constexpr f32 kEdgePx = 6.0f;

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
        if (gesture_.open && session) {
            const edit::ElementScope scope = overlay_.Scope(*session);
            edit::CancelTransform(scope, gesture_);
        }
        gesture_ = {};
        drag_.Cancel();
        cutting_ = false;
        cutSides_.clear();
        return;
    }
    const edit::ElementScope scope = overlay_.Scope(*session);

    // Over the right half of the view, full height, the first time; ImGui
    // keeps it where it is put after that (§10.1).
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    const f32 width = view.max.x - view.min.x;
    const f32 height = view.max.y - view.min.y;
    ImGui::SetNextWindowPos(ImVec2(view.min.x + width * 0.5f, view.min.y), ImGuiCond_Once);
    ImGui::SetNextWindowSize(ImVec2(width * 0.5f, height), ImGuiCond_Once);
    const std::string title = std::string(T("uv.window.title")) + "###uvwindow";
    const bool visible = ImGui::Begin(title.c_str(), nullptr,
                                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (visible) {
        overlay_.SetStatusLimit(ImGui::GetWindowPos().x);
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
            options.set = s;
            // A face is a face in every set; a wedge is one set's (§9.1).
            session.UvPicksToChange().KeepFacesOnly();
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
}

void UvWindow::BuildToolStrip(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const bool select = options.tool == edit::UvTool::Select;
    struct Tool {
        Gizmo gizmo;
        ui::Icon icon;
        const char* id;
        const char* key;
        hotkeys::Hotkey hotkey;
    };
    static constexpr Tool kTools[] = {
        {Gizmo::None, ui::Icon::Pointer, "##uv.tool.select", "uv.window.tool.select", hotkeys::Hotkey::UvSelectTool},
        {Gizmo::Move, ui::Icon::Move, "##uv.tool.move", "uv.window.tool.move", hotkeys::Hotkey::Move},
        {Gizmo::Rotate, ui::Icon::Rotate, "##uv.tool.rotate", "uv.window.tool.rotate", hotkeys::Hotkey::Rotate},
        {Gizmo::Scale, ui::Icon::Scale, "##uv.tool.scale", "uv.window.tool.scale", hotkeys::Hotkey::Scale},
    };
    ImGui::BeginGroup();
    for (const Tool& tool : kTools) {
        const std::string keys = hotkeys::KeysLine(tool.hotkey);
        if (track_ui::ToolButton(tool.id, tool.icon, select && gizmo_ == tool.gizmo, T(tool.key),
                                 keys.empty() ? nullptr : keys.c_str())) {
            options.tool = edit::UvTool::Select;
            gizmo_ = tool.gizmo;
        }
    }
    if (track_ui::ToolButton("##uv.tool.cut", ui::Icon::Unlink, !select, T("uv.tool.cut_brush"),
                             T("uv.window.tool.cut"))) {
        options.tool = edit::UvTool::CutBrush;
        options.meshLevel = false;
    }
    ImGui::EndGroup();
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
    std::vector<edit::UvPickTarget> hoverTargets;
    edit::UvPickResult hover;
    const UvOverlay::SharedHover viewHover = hovered_ ? UvOverlay::SharedHover{} : overlay_.ViewHover(session);
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
        const wem::Mesh* at = ViewMesh(session, scope, m);
        if (!target || !at || !at->hasConnectivity())
            continue;
        const geom::Topology& topology = at->topology();
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        const std::span<const u8> pins = at->attributes.get<const u8>(geom::names::uvPin(set), geom::Domain::Halfedge);
        const std::span<const u8> free = at->attributes.get<const u8>(geom::names::uvFree(set), geom::Domain::Face);
        const std::span<const u8> marks = at->attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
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
            if (end - begin < 3)
                continue;
            const bool selected = (level == edit::UvLevel::Face || level == edit::UvLevel::Island) && picks &&
                                  picks->faces.Contains(f);
            const bool touched = f < free.size() && free[f] != 0;
            const u32 island = target->islands.islandOf(f);
            ImU32 fill = touched ? kTouchedFill : kFaceFill;
            if (options.stretch && f < stretch.size())
                fill = Heat(stretch[f], options.stretchThreshold);
            if (island != wem::kInvalidIndex && island == viewIsland)
                fill = kHoveredFill;
            if (selected)
                fill = kSelectedFill;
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
        // Edges: the cage, a cut in the seam colour, a mark not yet a cut
        // dashed in it, a selected edge in the selection's colour.
        for (u32 e = 0; e < target->edgeHalfedge.size(); ++e) {
            const u32 h = target->edgeHalfedge[e];
            const ImVec2 a = ToScreen(target->wedgeUv[target->edgeWedges[e * 2]]);
            const ImVec2 b = ToScreen(target->wedgeUv[target->edgeWedges[e * 2 + 1]]);
            const geom::HalfedgeId side(h);
            const geom::HalfedgeId other = topology.opposite(side);
            const bool border = !topology.face(other).valid();
            const bool joined = !border && edit::UvEdgeSide(*at, target->islands, other.value()) ==
                                               edit::UvEdgeSide(*at, target->islands, h);
            const u32 edge = geom::Topology::edge(side).value();
            const bool marked = edge < marks.size() && marks[edge] != 0;
            const bool selected = level == edit::UvLevel::Edge && picks && picks->edges.Contains(h);
            if (selected) {
                dl->AddLine(a, b, kSelected, 2.5f);
            } else if (!joined && !border) {
                dl->AddLine(a, b, kSeam, 2.0f);
            } else if (marked) {
                Dashed(dl, a, b, kSeam, 2.0f);
            } else {
                dl->AddLine(a, b, kCage, border ? 1.5f : 1.0f);
            }
        }
        // Pins and selected UV vertices, one dot per wedge.
        for (u32 w = 0; w < target->wedgeUv.size(); ++w) {
            const std::span<const u32> corners = target->islands.cornersOf(w);
            bool pinned = false;
            bool selected = false;
            for (const u32 c : corners) {
                pinned = pinned || (c < pins.size() && pins[c] != 0);
                selected = selected || (level == edit::UvLevel::Vertex && picks && picks->corners.Contains(c));
            }
            const ImVec2 p = ToScreen(target->wedgeUv[w]);
            if (selected)
                dl->AddCircleFilled(p, 4.0f, kSelected);
            else if (level == edit::UvLevel::Vertex)
                dl->AddCircleFilled(p, 2.0f, kCage);
            if (pinned)
                dl->AddCircleFilled(p, 3.5f, kPin);
        }
        hoverTargets.push_back(*target);
    }
    if (options.meshLevel) {
        // The Mesh level lights a whole mesh: the one under the pointer here,
        // which the view lights too, else the one under the view's.
        u32 lit = overlay_.ViewMeshHover();
        if (hovered_ && !drag_.Pressing()) {
            const edit::UvPickResult under =
                edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, zoom_, edit::UvLevel::Face);
            lit = under.empty() ? ~0u : under.mesh;
            overlay_.HoverMesh(lit);
        }
        for (const edit::UvPickTarget& target : hoverTargets) {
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
                                          ToScreen(target.wedgeUv[target.faceWedges[i + 1]]), kHoveredFill);
            }
        }
    } else if (hovered_ && !drag_.Pressing() && !gesture_.open) {
        // What a click would take: Auto's edge or face (R§14.4), else the
        // level's own.
        const ImGuiIO& io = ImGui::GetIO();
        const bool modifier = io.KeyCtrl || io.KeyShift;
        const bool edgeInReach =
            !cut && options.autoLevel && !modifier &&
            !edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, zoom_, edit::UvLevel::Edge).empty();
        // The Cut brush takes edges alone.
        const edit::UvLevel at =
            cut ? edit::UvLevel::Edge : edit::ClickLevel(level, options.autoLevel, modifier, edgeInReach);
        hover = edit::PickUvAt(hoverTargets, ToUv(mouse), kDotPx, kEdgePx, zoom_, at);
        // The 3D view repaints the island under it.
        if (const wem::Mesh* view = hover.empty() ? nullptr : ViewMesh(session, scope, hover.mesh);
            view && view->hasConnectivity()) {
            const u32 e = hover.elements.front();
            const geom::Topology& topology = view->topology();
            if (at == edit::UvLevel::Face || at == edit::UvLevel::Island)
                overlay_.SetWindowHover({hover.mesh, e});
            else if (e < topology.halfedgeCount() && topology.face(geom::HalfedgeId(e)).valid())
                overlay_.SetWindowHover({hover.mesh, topology.face(geom::HalfedgeId(e)).value()});
        }
        if (!hover.empty()) {
            for (const edit::UvPickTarget& target : hoverTargets) {
                if (target.mesh != hover.mesh)
                    continue;
                if (at == edit::UvLevel::Vertex) {
                    const u32 w = target.islands.wedgeOf(geom::HalfedgeId(hover.elements.front()));
                    if (w < target.wedgeUv.size())
                        dl->AddCircle(ToScreen(target.wedgeUv[w]), 6.0f, kHovered, 0, 2.0f);
                } else if (at == edit::UvLevel::Edge) {
                    for (u32 e = 0; e < target.edgeHalfedge.size(); ++e)
                        if (target.edgeHalfedge[e] == hover.elements.front())
                            dl->AddLine(ToScreen(target.wedgeUv[target.edgeWedges[e * 2]]),
                                        ToScreen(target.wedgeUv[target.edgeWedges[e * 2 + 1]]), kHovered, 2.5f);
                } else {
                    for (const u32 f : hover.elements) {
                        const u32 begin = target.faceOffsets[f];
                        const u32 end = target.faceOffsets[f + 1];
                        for (u32 i = begin; i < end; ++i)
                            dl->AddLine(ToScreen(target.wedgeUv[target.faceWedges[i]]),
                                        ToScreen(target.wedgeUv[target.faceWedges[i + 1 < end ? i + 1 : begin]]),
                                        kHovered, 2.0f);
                    }
                }
            }
        }
    }
    // The Cut brush's drag so far.
    for (const edit::UvPickTarget& target : hoverTargets) {
        if (!cutting_ || target.mesh != cutMesh_)
            continue;
        for (u32 e = 0; e < target.edgeHalfedge.size(); ++e)
            if (std::find(cutSides_.begin(), cutSides_.end(), target.edgeHalfedge[e]) != cutSides_.end())
                dl->AddLine(ToScreen(target.wedgeUv[target.edgeWedges[e * 2]]),
                            ToScreen(target.wedgeUv[target.edgeWedges[e * 2 + 1]]), kHovered, 2.5f);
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
    // the 3D view's does.
    if (hovered_ && WheelPopup::QuickRightClick())
        wheelRequested_ = true;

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
    if (session.UvView().tool == edit::UvTool::CutBrush) {
        if (gesture_.open) {
            edit::CancelTransform(scope, gesture_);
            edit::InvalidateUvTargets(session);
            gesture_ = {};
        }
        CutAt(session, scope);
    } else if (!RunGizmo(dl, session, scope)) {
        Interact(session, scope);
    }
    dl->PopClipRect();
    overlay_.StatusRow(session);
    ImGui::EndGroup();
}

void UvWindow::CutAt(edit::EditSession& session, const edit::ElementScope& scope) {
    const ImGuiIO& io = ImGui::GetIO();
    std::vector<edit::UvPickTarget> targets;
    for (const u32 m : edit::UvMeshes(scope))
        if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m))
            targets.push_back(*target);
    edit::UvPickResult edge;
    if (hovered_)
        edge = edit::PickUvAt(targets, ToUv(io.MousePos), kDotPx, kEdgePx, zoom_, edit::UvLevel::Edge);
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
    std::vector<edit::UvPickTarget> targets;
    for (const u32 m : edit::UvMeshes(scope))
        if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m))
            targets.push_back(*target);
    if (options.meshLevel) {
        // The mesh of the face under the click, or of every face the marquee
        // holds.
        std::vector<u32> meshes;
        if (step == ui::DragSelect::Step::Click) {
            const edit::UvPickResult pick =
                edit::PickUvAt(targets, ToUv(io.MousePos), kDotPx, kEdgePx, zoom_, edit::UvLevel::Face);
            if (!pick.empty())
                meshes.push_back(pick.mesh);
        } else {
            std::vector<Vector2f> polygon;
            for (const ImVec2& p : drag_.Polygon())
                polygon.push_back(ToUv(p));
            for (const edit::UvPickResult& region : edit::PickUvInPolygon(targets, polygon, edit::UvLevel::Face))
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
    for (const edit::UvPickResult& region : edit::PickUvInPolygon(targets, polygon, level))
        edit::CombineInto(picks.Of(region.mesh).At(level), edit::PerMeshCombine(combine), region.elements);
}

void UvWindow::ClickAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 at, bool doubleClick) {
    const ImGuiIO& io = ImGui::GetIO();
    std::vector<edit::UvPickTarget> targets;
    for (const u32 m : edit::UvMeshes(scope))
        if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m))
            targets.push_back(*target);
    // Auto (R§14.4), as the 3D view has it: an edge within reach, else the
    // face; a modifier keeps the kind already selected.
    edit::UvViewOptions& options = session.UvView();
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const bool edgeInReach = options.autoLevel && !modifier &&
                             !edit::PickUvAt(targets, ToUv(at), kDotPx, kEdgePx, zoom_, edit::UvLevel::Edge).empty();
    const edit::UvLevel level = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    const edit::SelectCombine combine = edit::CombineOf(
        io.KeyCtrl, io.KeyShift, doubleClick ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);
    edit::UvSelections& picks = session.UvPicksToChange();
    const edit::UvPickResult pick = edit::PickUvAt(targets, ToUv(at), kDotPx, kEdgePx, zoom_, level);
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

bool UvWindow::RunGizmo(ImDrawList* dl, edit::EditSession& session, const edit::ElementScope& scope) {
    const ImGuiIO& io = ImGui::GetIO();
    // The selection's bounds on screen.
    Vector2f low{0, 0};
    Vector2f high{0, 0};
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
            for (const u32 f : picks->faces.Items())
                if (f + 1 < target->faceOffsets.size())
                    for (u32 i = target->faceOffsets[f]; i < target->faceOffsets[f + 1]; ++i)
                        grow(target->faceWedges[i]);
        }
    }
    if ((!any || gizmo_ == Gizmo::None) && !gesture_.open)
        return false;
    const ImVec2 a = ToScreen(low);
    const ImVec2 b = ToScreen(high);
    const ImVec2 centre((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const f32 radius = std::max(28.0f, 0.5f * std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)) + 10.0f);
    const f32 handle = 5.0f;

    if (!gesture_.open) {
        // Centre square, the ring, the corners.
        dl->AddRect(ImVec2(centre.x - handle, centre.y - handle), ImVec2(centre.x + handle, centre.y + handle),
                    gizmo_ == Gizmo::Move ? kSelected : kGizmo, 0.0f, 0, 2.0f);
        dl->AddCircle(centre, radius, gizmo_ == Gizmo::Rotate ? kSelected : kGizmo, 48, 1.5f);
        for (const ImVec2& corner : {a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y)})
            dl->AddRectFilled(ImVec2(corner.x - handle, corner.y - handle), ImVec2(corner.x + handle, corner.y + handle),
                              gizmo_ == Gizmo::Scale ? kSelected : kGizmo);
        // A double-click is a pick, never a move.
        if (!hovered_ || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            return false;
        // Which handle the press is on.
        const ImVec2 p = io.MousePos;
        const auto near = [&](ImVec2 q) { return std::abs(p.x - q.x) <= handle + 2 && std::abs(p.y - q.y) <= handle + 2; };
        u8 which = 0;
        for (const ImVec2& corner : {a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y)})
            if (near(corner))
                which = 3;
        if (!which && near(centre))
            which = 1;
        const f32 d = std::sqrt((p.x - centre.x) * (p.x - centre.x) + (p.y - centre.y) * (p.y - centre.y));
        if (!which && std::abs(d - radius) <= 6.0f)
            which = 2;
        // Inside the bounds, the gizmo's own mode leads.
        gestureInside_ = false;
        if (!which && gizmo_ == Gizmo::Move && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
            p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y)) {
            which = 1;
            gestureInside_ = true;
        }
        if (!which)
            return false;
        if (edit::BeginTransform(scope, gesture_).Refused())
            return true;
        gestureHandle_ = which;
        pressAt_ = p;
        return true;
    }

    // In a drag: the handle's transform, every frame, journalled once on
    // release; Escape puts it all back.
    if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        edit::CancelTransform(scope, gesture_);
        edit::InvalidateUvTargets(session);
        gesture_ = {};
        return true;
    }
    const ImVec2 p = io.MousePos;
    Vector2f delta{0, 0};
    f32 radians = 0.0f;
    Vector2f scale{1, 1};
    const ImVec2 pivot = ToScreen(gesture_.pivot);
    if (gestureHandle_ == 1) {
        delta = Vector2f{(p.x - pressAt_.x) / zoom_, (p.y - pressAt_.y) / zoom_};
        // Snap to texels, which Ctrl inverts (§7.1).
        if (session.UvView().snap != io.KeyCtrl && textureSize_ > 0) {
            const f32 texel = 1.0f / static_cast<f32>(textureSize_);
            delta = Vector2f{std::round(delta.x / texel) * texel, std::round(delta.y / texel) * texel};
        }
    } else if (gestureHandle_ == 2) {
        radians = std::atan2(p.y - pivot.y, p.x - pivot.x) - std::atan2(pressAt_.y - pivot.y, pressAt_.x - pivot.x);
    } else {
        const f32 dx = pressAt_.x - pivot.x;
        const f32 dy = pressAt_.y - pivot.y;
        scale = Vector2f{std::abs(dx) > 2.0f ? (p.x - pivot.x) / dx : 1.0f, std::abs(dy) > 2.0f ? (p.y - pivot.y) / dy : 1.0f};
        // Shift keeps the proportions.
        if (io.KeyShift) {
            const f32 s = std::max(std::abs(scale.x), std::abs(scale.y));
            scale = Vector2f{s, s};
        }
    }
    edit::TrackTransform(scope, gesture_, delta, radians, scale);
    edit::InvalidateUvTargets(session);
    // On screen as it happens (§11.2); the release rebuilds.
    overlay_.LiveWrite(session, gesture_);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const f32 dx = p.x - pressAt_.x;
        const f32 dy = p.y - pressAt_.y;
        if (gestureInside_ && dx * dx + dy * dy <= io.MouseDragThreshold * io.MouseDragThreshold) {
            // Pressed inside the bounds and let go where it started: a click,
            // which picks what is under it.
            edit::CancelTransform(scope, gesture_);
            edit::InvalidateUvTargets(session);
            gesture_ = {};
            ClickAt(session, scope, p, false);
        } else {
            edit::EndTransform(scope, gesture_);
            gesture_ = {};
        }
        gestureInside_ = false;
    }
    return true;
}

} // namespace whiteout::flakes

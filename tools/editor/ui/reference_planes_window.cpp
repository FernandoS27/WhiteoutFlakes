#include "ui/reference_planes_window.h"

#include "app/reference_images.h"
#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/reference_planes.h"
#include "imgui_palette.h"
#include "imgui_window_chrome.h"
#include "imgui_zoom_wheel.h"
#include "io/wem/reference_paths.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/model/model_instance.h"
#include "thumbnail_framing.h"
#include "ui/file_dialogs.h"
#include "ui/form_kit.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/coordinate_system.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

using edit::ReferencePlane;
using edit::ReferenceRegion;
using edit::ReferenceView;
using form_kit::T;
using form_kit::Tip;

constexpr u8 kViewCount = static_cast<u8>(ReferenceView::Count);

// What a press on the picture took hold of.
constexpr u8 kGripLeft = 1u << 0;
constexpr u8 kGripRight = 1u << 1;
constexpr u8 kGripTop = 1u << 2;
constexpr u8 kGripBottom = 1u << 3;
constexpr u8 kGripMove = 1u << 4;
constexpr u8 kGripDraw = 1u << 5;

// Inks on the picture, which is the sheet's and not the panel's: a dark line
// under a light one reads on a pale sheet and a dark one alike.
constexpr ImU32 kUnderInk = IM_COL32(0, 0, 0, 120);
constexpr ImU32 kGuideInk = IM_COL32(255, 255, 255, 170);
constexpr ImU32 kQuietInk = IM_COL32(255, 255, 255, 115);
constexpr const char* kAxisNames[] = {"+X", "+Y", "+Z"};

/// A plane as the list and the menu name it: its view, and its picture's file.
std::string PlaneName(const ReferencePlane& plane) {
    const std::string file = io::PathToUtf8(io::FsPathFromUtf8(plane.image).filename());
    return i18n::Formatted("app.label_value", T(edit::ReferenceViewKey(plane.view)),
                           file.empty() ? T("refplane.no_image") : file.c_str());
}

/// A form's row: its name in the first column, the control in the second.
void Row(const char* key, const char* tip = nullptr) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T(key));
    if (tip)
        Tip(tip);
    ImGui::TableNextColumn();
}

/// A row with nothing in its first column.
void NamelessRow() {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TableNextColumn();
}

/// Two columns, the controls as wide as theirs.
bool BeginForm(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp))
        return false;
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.5f);
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::PushItemWidth(-FLT_MIN);
    return true;
}

void EndForm() {
    ImGui::PopItemWidth();
    ImGui::EndTable();
}

/// A length in model units, typed or dragged.
bool Units(const char* id, f32& value, f32 lo, f32 hi) {
    const bool changed = ui::DragFloat(id, &value, 0.1f, lo, hi, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    return changed;
}

/// A rectangle's four numbers in pixels, X, Y, width and height, on one row.
bool PixelNumbers(const char* id, const ReferenceRegion& shown, f32 w, f32 h, f32* out[4]) {
    f32 values[4] = {shown.x, shown.y, shown.w, shown.h};
    const f32 bounds[4] = {w, h, w, h};
    const f32 gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const f32 each = std::max((ImGui::CalcItemWidth() - gap * 3.0f) / 4.0f, 1.0f);
    bool edited = false;
    ImGui::PushID(id);
    for (int i = 0; i < 4; ++i) {
        ImGui::PushID(i);
        if (i)
            ImGui::SameLine(0.0f, gap);
        ImGui::SetNextItemWidth(each);
        edited |= ui::DragFloat("##v", &values[i], 1.0f, i < 2 ? 0.0f : 1.0f, bounds[i], "%.0f",
                                ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopID();
    }
    ImGui::PopID();
    if (edited)
        for (int i = 0; i < 4; ++i)
            *out[i] = values[i];
    return edited;
}

ImU32 WithAlpha(ImU32 ink, int alpha) {
    return (ink & ~IM_COL32_A_MASK) | (static_cast<ImU32>(std::clamp(alpha, 0, 255)) << IM_COL32_A_SHIFT);
}

ImU32 AxisInk(u8 axis, int alpha = 255) {
    return ui::Ink(ui::Colors().axis[std::min<u8>(axis, 2)], alpha);
}

/// The object box's ink, on the picture and in the preview.
ImU32 BoxInk(int alpha = 255) {
    return ui::Ink(ui::Colors().active, alpha);
}

/// A line on the picture, and the same dashed.
void PictureLine(ImDrawList* draw, ImVec2 a, ImVec2 b, ImU32 ink, f32 thickness = 1.0f) {
    draw->AddLine(a, b, kUnderInk, thickness + 2.0f);
    draw->AddLine(a, b, ink, thickness);
}

void PictureDashes(ImDrawList* draw, ImVec2 a, ImVec2 b, ImU32 ink, f32 thickness = 1.0f) {
    draw->AddLine(a, b, WithAlpha(kUnderInk, 70), thickness + 2.0f);
    ui::DashedLine(draw, a, b, ink, thickness, 5.0f);
}

void PictureRect(ImDrawList* draw, ImVec2 a, ImVec2 b, ImU32 ink, f32 thickness, bool dashed) {
    const ImVec2 corners[4] = {a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y)};
    for (int i = 0; i < 4; ++i) {
        if (dashed)
            PictureDashes(draw, corners[i], corners[(i + 1) % 4], ink, thickness);
        else
            PictureLine(draw, corners[i], corners[(i + 1) % 4], ink, thickness);
    }
}

/// @p text on a dark plate, its top-left at @p at.
void Label(ImDrawList* draw, ImVec2 at, ImU32 ink, const char* text) {
    const ImVec2 size = ImGui::CalcTextSize(text);
    const f32 pad = ImGui::GetFontSize() * 0.15f;
    draw->AddRectFilled(ImVec2(at.x - pad, at.y), ImVec2(at.x + size.x + pad, at.y + size.y), IM_COL32(0, 0, 0, 160),
                        pad);
    draw->AddText(at, ink, text);
}

/// How far to move @p edges so the nearest lands on one of @p guides within
/// @p reach, the guide it lands on added to @p hits; 0 with none near.
f32 SnapShift(std::initializer_list<f32> edges, const std::vector<f32>& guides, f32 reach, std::vector<f32>& hits) {
    f32 best = reach, shift = 0.0f, guide = 0.0f;
    bool found = false;
    for (const f32 edge : edges)
        for (const f32 g : guides)
            if (std::abs(g - edge) <= best) {
                best = std::abs(g - edge);
                shift = g - edge;
                guide = g;
                found = true;
            }
    if (found)
        hits.push_back(guide);
    return shift;
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vector3f Normalized(const Vector3f& v) {
    const f32 length = std::sqrt(Dot(v, v));
    return length > 0.0f ? v * (1.0f / length) : v;
}

/// The focus model's box corners where the planes stand: the box the camera
/// frames it by in the animation playing, the geometry's at rest; false with
/// no model. Not `Actor::bounds`, the union of every animation's reach.
bool ModelCorners(renderer::model::Actor* actor, Vector3f out[8]) {
    const ModelBounds box = tools::WorldFramingBox(actor, actor ? actor->animation.ActiveSequenceIndex() : -1);
    if (!box.valid)
        return false;
    for (int c = 0; c < 8; ++c)
        out[c] = {c & 1 ? box.max.x : box.min.x, c & 2 ? box.max.y : box.min.y, c & 4 ? box.max.z : box.min.z};
    return true;
}

/// The object's box corners, centred over the origin on the ground.
void ObjectCorners(const edit::ReferenceObject& object, Vector3f out[8]) {
    for (int c = 0; c < 8; ++c) {
        const Vector3f corner{(c & 1 ? 0.5f : -0.5f) * object.size.x, (c & 2 ? 0.5f : -0.5f) * object.size.y,
                              c & 4 ? object.size.z : 0.0f};
        out[c] = CoordinateSystem::ConvertPoint(renderer::CoordSpace::Blizzard, CoordinateSystem::Default(), corner);
    }
}

} // namespace

void ReferencePlanesWindow::Build() {
    // A drag or a number being typed is one undo step, over once nothing is held.
    if (!ImGui::IsAnyItemActive())
        ctx_.app.References().EndChange();
    if (ctx_.referencesRequested) {
        ctx_.referencesRequested = false;
        open_ = true;
    }
    if (!open_)
        return;
    const f32 em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 48.0f, em * 46.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("refplane.title")) + "###refplanes";
    if (!ui::BeginToolWindow(title.c_str(), &open_)) {
        ImGui::End();
        return;
    }

    ReferenceImages& references = ctx_.app.References();
    const edit::ReferenceSetup before = references.Setup();
    // Another tab's list may be shorter.
    selected_ = std::clamp(selected_, 0, std::max(static_cast<i32>(before.planes.size()) - 1, 0));
    bool changed = BuildList();
    ImGui::SameLine();
    if (ImGui::BeginChild("##plane", ImVec2(0.0f, 0.0f))) {
        if (!references.Kept())
            form_kit::Note("refplane.note.unsaved");
        if (references.HasOld())
            form_kit::Note("refplane.note.settings");
        std::vector<ReferencePlane>& planes = references.Planes();
        if (selected_ >= 0 && selected_ < static_cast<i32>(planes.size())) {
            ReferencePlane& plane = planes[static_cast<usize>(selected_)];
            changed |= BuildPicture(plane);
            changed |= BuildPlace(plane);
            changed |= BuildLook(plane);
        } else {
            form_kit::Note("refplane.empty");
        }
    }
    ImGui::EndChild();
    if (changed) {
        // A box or a size changed: the sizes that follow them, then every
        // plane sized by its box, before the view or the file reads them.
        edit::ProportionObject(references.Object(), references.Planes());
        references.Refit();
        references.Changed(before);
    }
    ImGui::End();
}

bool ReferencePlanesWindow::BuildList() {
    std::vector<ReferencePlane>& planes = ctx_.app.References().Planes();
    const f32 em = ImGui::GetFontSize();
    bool changed = false;
    ImGui::BeginGroup();
    const f32 width = em * 13.0f;
    const f32 below = ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing() + width +
                      ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("##list", ImVec2(width, -below), ImGuiChildFlags_Borders)) {
        for (usize i = 0; i < planes.size(); ++i) {
            ReferencePlane& plane = planes[i];
            ImGui::PushID(static_cast<int>(i));
            changed |= ImGui::Checkbox("##shown", &plane.shown);
            Tip("refplane.shown.tip");
            ImGui::SameLine();
            if (ui::PickRow(PlaneName(plane).c_str(), selected_ == static_cast<i32>(i)))
                selected_ = static_cast<i32>(i);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (ImGui::Button(T("refplane.add")))
        ImGui::OpenPopup("##add");
    if (ImGui::BeginPopup("##add")) {
        for (u8 v = 0; v < kViewCount; ++v)
            if (ImGui::MenuItem(T(edit::ReferenceViewKey(static_cast<ReferenceView>(v))))) {
                Add(v);
                changed = true;
            }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool any = selected_ >= 0 && selected_ < static_cast<i32>(planes.size());
    ImGui::BeginDisabled(!any);
    if (ImGui::Button(T("refplane.remove")) && any) {
        planes.erase(planes.begin() + selected_);
        selected_ = std::min(selected_, static_cast<i32>(planes.size()) - 1);
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", T("refplane.preview"));
    BuildPreview(width);
    ImGui::EndGroup();
    return changed;
}

void ReferencePlanesWindow::BuildPreview(f32 side) {
    ReferenceImages& references = ctx_.app.References();
    const std::vector<ReferencePlane>& planes = references.Planes();
    const ImGuiIO& io = ImGui::GetIO();
    const f32 em = ImGui::GetFontSize();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 end(at.x + side, at.y + side);
    ImGui::InvisibleButton("##preview", ImVec2(side, side));
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        previewYaw_ -= io.MouseDelta.x * 0.01f;
        previewPitch_ = std::clamp(previewPitch_ + io.MouseDelta.y * 0.01f, -1.45f, 1.45f);
    }
    if (hovered && io.MouseWheel != 0.0f)
        previewZoom_ = std::clamp(previewZoom_ * std::pow(1.15f, ui::ZoomWheel()), 0.25f, 8.0f);
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        previewYaw_ = 0.6f;
        previewPitch_ = 0.45f;
        previewZoom_ = 1.0f;
    }
    if (!ImGui::IsItemActive() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("refplane.preview.tip"));

    // An eye turned round the model from the front toward the view cube's
    // Right, and over it; orthographic, so a picture lies flat on its quad.
    const Vector3f front = edit::BasisOf(ReferenceView::Front).back;
    const Vector3f aside = edit::BasisOf(ReferenceView::Right).back;
    const Vector3f above = edit::BasisOf(ReferenceView::Top).back;
    const Vector3f eye = (front * std::cos(previewYaw_) + aside * std::sin(previewYaw_)) * std::cos(previewPitch_) +
                         above * std::sin(previewPitch_);
    const Vector3f right = Normalized(Cross(eye * -1.0f, above));
    const Vector3f up = Cross(right, eye * -1.0f);

    // What it shows: the shown planes, the model's box, the object's, the origin.
    struct Shown {
        usize index;
        edit::ReferenceQuad quad;
        u64 texture;
    };
    std::vector<Shown> shown;
    bool fitted = false;
    for (usize i = 0; i < planes.size(); ++i) {
        const ReferencePlane& plane = planes[i];
        if (!plane.shown)
            continue;
        const ReferenceImages::Picture* picture = plane.image.empty() ? nullptr : &references.Load(plane.image);
        const bool read = picture && picture->width > 0 && picture->height > 0;
        shown.push_back({i, edit::QuadOf(plane, read ? picture->width : 0, read ? picture->height : 0),
                         read ? static_cast<u64>(picture->texture) : 0});
        fitted = fitted || plane.fitBox;
    }
    Vector3f model[8], object[8];
    const bool hasModel = ModelCorners(ctx_.app.Playback().FocusActor(), model);
    ObjectCorners(references.Object(), object);
    Vector3f lo{0, 0, 0}, hi{0, 0, 0};
    const auto grow = [&](const Vector3f& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    for (const Shown& s : shown)
        for (const Vector3f& corner : s.quad.corners)
            grow(corner);
    for (int c = 0; c < 8; ++c) {
        if (hasModel)
            grow(model[c]);
        if (fitted)
            grow(object[c]);
    }
    const Vector3f centre = (lo + hi) * 0.5f;
    f32 radius = 0.0f;
    const auto reach = [&](const Vector3f& p) { radius = std::max(radius, std::sqrt(Dot(p - centre, p - centre))); };
    for (const Shown& s : shown)
        for (const Vector3f& corner : s.quad.corners)
            reach(corner);
    for (int c = 0; c < 8; ++c) {
        if (hasModel)
            reach(model[c]);
        if (fitted)
            reach(object[c]);
    }
    if (radius < 1.0e-3f)
        radius = 100.0f;
    const ImVec2 mid(at.x + side * 0.5f, at.y + side * 0.5f);
    const f32 scale = side * 0.46f / radius * previewZoom_;
    const auto project = [&](const Vector3f& p) {
        const Vector3f d = p - centre;
        return ImVec2(mid.x + Dot(d, right) * scale, mid.y - Dot(d, up) * scale);
    };

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const f32 rounding = ImGui::GetStyle().FrameRounding;
    draw->AddRectFilled(at, end, ui::WellColor(), rounding);
    draw->PushClipRect(at, end, true);

    // Each plane in cells, all of them far to near, so two that cross (a
    // side standing on a top) cover each other where they should.
    struct Cell {
        f32 depth;
        ImVec2 p[4];
        ImVec2 uv[4];
        u64 texture;
        ImU32 tint;
    };
    std::vector<Cell> cells;
    constexpr int kCells = 8;
    const ImU32 backInk = WithAlpha(ui::WellInkQuiet(), 60);
    for (const Shown& s : shown) {
        const edit::ReferenceQuad& q = s.quad;
        const bool facing = Dot(q.normal, eye) > 0.0f;
        const f32 opacity = std::clamp(planes[s.index].opacity, 0.0f, 1.0f);
        const u64 texture = facing ? s.texture : 0;
        const ImU32 tint = texture ? IM_COL32(255, 255, 255, static_cast<int>(opacity * 255.0f + 0.5f)) : backInk;
        const auto place = [&](f32 u, f32 v) {
            return q.corners[0] + (q.corners[1] - q.corners[0]) * u + (q.corners[3] - q.corners[0]) * v;
        };
        const auto uvAt = [&](f32 u, f32 v) {
            const Vector2f t = q.uv[0] + (q.uv[1] - q.uv[0]) * u + (q.uv[3] - q.uv[0]) * v;
            return ImVec2(t.x, t.y);
        };
        for (int i = 0; i < kCells; ++i)
            for (int j = 0; j < kCells; ++j) {
                const f32 u0 = static_cast<f32>(i) / kCells, u1 = static_cast<f32>(i + 1) / kCells;
                const f32 v0 = static_cast<f32>(j) / kCells, v1 = static_cast<f32>(j + 1) / kCells;
                Cell cell;
                cell.depth = Dot(place((u0 + u1) * 0.5f, (v0 + v1) * 0.5f) - centre, eye);
                const f32 us[4] = {u0, u1, u1, u0}, vs[4] = {v0, v0, v1, v1};
                for (int k = 0; k < 4; ++k) {
                    cell.p[k] = project(place(us[k], vs[k]));
                    cell.uv[k] = uvAt(us[k], vs[k]);
                }
                cell.texture = texture;
                cell.tint = tint;
                cells.push_back(cell);
            }
    }
    std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) { return a.depth < b.depth; });
    for (const Cell& cell : cells) {
        if (cell.texture)
            draw->AddImageQuad(static_cast<ImTextureID>(cell.texture), cell.p[0], cell.p[1], cell.p[2], cell.p[3],
                               cell.uv[0], cell.uv[1], cell.uv[2], cell.uv[3], cell.tint);
        else
            draw->AddQuadFilled(cell.p[0], cell.p[1], cell.p[2], cell.p[3], cell.tint);
    }
    for (const Shown& s : shown) {
        ImVec2 corners[4];
        for (int k = 0; k < 4; ++k)
            corners[k] = project(s.quad.corners[k]);
        const bool picked = static_cast<i32>(s.index) == selected_;
        draw->AddPolyline(corners, 4, picked ? ui::Ink(ui::Colors().selected) : WithAlpha(ui::WellInkQuiet(), 200),
                          ImDrawFlags_Closed, picked ? 2.0f : 1.0f);
    }
    // The model's box, and the object's the boxes size the planes to.
    const auto edges = [&](const Vector3f* corners, ImU32 ink, bool dashed) {
        for (int a = 0; a < 8; ++a)
            for (const int bit : {1, 2, 4})
                if (!(a & bit)) {
                    if (dashed)
                        ui::DashedLine(draw, project(corners[a]), project(corners[a | bit]), ink, 1.0f, 4.0f);
                    else
                        draw->AddLine(project(corners[a]), project(corners[a | bit]), ink, 1.0f);
                }
    };
    if (hasModel)
        edges(model, WithAlpha(ui::WellInk(), 150), false);
    if (fitted)
        edges(object, BoxInk(220), true);
    // The origin's axes, named.
    const Vector3f origin{0, 0, 0};
    for (u8 a = 0; a < 3; ++a) {
        const Vector3f unit{a == 0 ? 1.0f : 0.0f, a == 1 ? 1.0f : 0.0f, a == 2 ? 1.0f : 0.0f};
        const Vector3f tip =
            CoordinateSystem::ConvertDirection(renderer::CoordSpace::Blizzard, CoordinateSystem::Default(), unit) *
            (radius * 0.3f);
        draw->AddLine(project(origin), project(tip), AxisInk(a), 1.5f);
        const char name[2] = {"XYZ"[a], '\0'};
        draw->AddText(ImVec2(project(tip).x + em * 0.1f, project(tip).y - em * 0.5f), AxisInk(a), name);
    }
    draw->PopClipRect();
    draw->AddRect(at, end, ImGui::GetColorU32(ImGuiCol_Border), rounding);
}

void ReferencePlanesWindow::Add(u8 view) {
    std::vector<ReferencePlane>& planes = ctx_.app.References().Planes();
    ReferencePlane plane = edit::DefaultPlane(static_cast<ReferenceView>(view));
    // The next view of a sheet is most often on the same sheet, at its scale.
    if (selected_ >= 0 && selected_ < static_cast<i32>(planes.size())) {
        const ReferencePlane& from = planes[static_cast<usize>(selected_)];
        plane.image = from.image;
        plane.relative = from.relative;
        plane.opacity = from.opacity;
        plane.draw = from.draw;
    }
    if (!plane.image.empty()) {
        const ReferenceImages::Picture& picture = ctx_.app.References().Load(plane.image);
        edit::SetWidth(plane, plane.width, edit::SeenAspect(plane, picture.width, picture.height));
    }
    planes.push_back(std::move(plane));
    selected_ = static_cast<i32>(planes.size()) - 1;
}

bool ReferencePlanesWindow::BuildPicture(ReferencePlane& plane) {
    ReferenceImages& references = ctx_.app.References();
    bool changed = false;
    ImGui::SeparatorText(T("refplane.picture"));
    {
        const std::string file = io::PathToUtf8(io::FsPathFromUtf8(plane.image).filename());
        const f32 buttons = ImGui::CalcTextSize(T("refplane.browse")).x + ImGui::CalcTextSize(T("refplane.reload")).x +
                            ImGui::GetStyle().FramePadding.x * 4.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - buttons, ImGui::GetFontSize() * 4.0f));
        std::string shown = file.empty() ? std::string(T("refplane.no_image")) : file;
        ImGui::InputText("##file", shown.data(), shown.size() + 1, ImGuiInputTextFlags_ReadOnly);
        if (!plane.image.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", plane.image.c_str());
        ImGui::SameLine();
        if (ImGui::Button(T("refplane.browse"))) {
            const std::filesystem::path folder = io::FsPathFromUtf8(plane.image).parent_path();
            if (const std::optional<std::filesystem::path> picked = PickReferenceImage(folder)) {
                plane.image = io::PathToUtf8(*picked);
                plane.cropX = plane.cropY = plane.cropW = plane.cropH = 0.0f;
                plane.boxX = plane.boxY = plane.boxW = plane.boxH = 0.0f;
                plane.fitBox = false;
                const ReferenceImages::Picture& picture = references.Load(plane.image);
                edit::SetWidth(plane, plane.width, edit::SeenAspect(plane, picture.width, picture.height));
                changed = true;
            }
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(plane.image.empty());
        if (ImGui::Button(T("refplane.reload")))
            references.Reload(plane.image);
        Tip("refplane.reload.tip");
        ImGui::EndDisabled();
    }
    changed |= ImGui::Checkbox(form_kit::Id("refplane.relative").c_str(), &plane.relative);
    Tip("refplane.relative.tip");
    // What the file will say, once there is a file to say it from.
    if (const std::filesystem::path folder = references.SaveFolder();
        plane.relative && !plane.image.empty() && !folder.empty()) {
        const std::string saved = i18n::Formatted("refplane.saved_as", io::SavedReferenceImage(plane, folder).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", saved.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", saved.c_str());
    }
    if (plane.image.empty())
        return changed;

    const ReferenceImages::Picture& picture = references.Load(plane.image);
    if (!picture.error.empty() || picture.width <= 0 || picture.height <= 0) {
        ImGui::TextColored(ui::ErrorInk(), "%s", T(picture.error.empty() ? "refplane.error.decode" : picture.error.c_str()));
        return changed;
    }
    char size[64];
    i18n::Format(size, sizeof(size), "refplane.pixels", picture.width, picture.height);
    ImGui::TextDisabled("%s", size);
    changed |= BuildRegion(plane, picture.width, picture.height, static_cast<u64>(picture.texture));
    return changed;
}

bool ReferencePlanesWindow::BuildRegion(ReferencePlane& plane, i32 width, i32 height, u64 texture) {
    const std::vector<ReferencePlane>& planes = ctx_.app.References().Planes();
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 em = ImGui::GetFontSize();
    const f32 w = static_cast<f32>(width), h = static_cast<f32>(height);
    bool changed = false;

    // What a drag draws, then the picture's zoom.
    if (form_kit::LitButton(form_kit::Id("refplane.region").c_str(), !editBox_, ImVec2(0.0f, 0.0f)))
        editBox_ = false;
    Tip("refplane.edit.tip");
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (form_kit::LitButton(form_kit::Id("refplane.box").c_str(), editBox_, ImVec2(0.0f, 0.0f)))
        editBox_ = true;
    Tip("refplane.edit.tip");
    char percent[32];
    i18n::Format(percent, sizeof(percent), "refplane.zoom", static_cast<i32>(std::lround(picture_.zoom * 100.0f)));
    const char* whole = T("refplane.zoom_whole");
    const char* frame = T("refplane.zoom_frame");
    const f32 gap = style.ItemInnerSpacing.x;
    const auto wide = [&](const char* label) { return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f; };
    const f32 tools = ImGui::CalcTextSize(percent).x + wide("-") + wide("+") + wide(whole) + wide(frame) + gap * 4.0f;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - tools));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", percent);
    f32 zoomBy = 1.0f;
    bool fitWhole = false, fitMark = false;
    ImGui::SameLine(0.0f, gap);
    if (ImGui::Button("-##zoom_out"))
        zoomBy = 1.0f / 1.5f;
    Tip("refplane.zoom_out.tip");
    ImGui::SameLine(0.0f, gap);
    if (ImGui::Button("+##zoom_in"))
        zoomBy = 1.5f;
    Tip("refplane.zoom_in.tip");
    ImGui::SameLine(0.0f, gap);
    fitWhole = ImGui::Button(form_kit::Id("refplane.zoom_whole").c_str());
    Tip("refplane.zoom_whole.tip");
    ImGui::SameLine(0.0f, gap);
    fitMark = ImGui::Button(form_kit::Id("refplane.zoom_frame").c_str());
    Tip("refplane.zoom_frame.tip");

    // The picture, a picture pixel a canvas unit.
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, em * 8.0f), em * 18.0f);
    ImGui::InvisibleButton("##picture", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool resized = picture_.size.x != size.x || picture_.size.y != size.y;
    picture_.origin = at;
    picture_.size = size;
    // Another plane or picture, or a resize while the whole picture shows,
    // shows the whole of it.
    const std::string showing = plane.image + "#" + std::to_string(selected_);
    if (showing != pictureFor_ || (pictureWhole_ && resized)) {
        pictureFor_ = showing;
        fitWhole = true;
    }
    const auto show = [&](f32 x0, f32 y0, f32 x1, f32 y1, f32 margin) {
        picture_.zoom = std::min(size.x / std::max(x1 - x0, 1.0f), size.y / std::max(y1 - y0, 1.0f)) * margin;
        picture_.pan = Vector2f{(x0 + x1) * 0.5f - size.x * 0.5f / picture_.zoom,
                                (y0 + y1) * 0.5f - size.y * 0.5f / picture_.zoom};
    };
    const ReferenceRegion regionWas = edit::RegionOf(plane, width, height);
    const ReferenceRegion boxWas = edit::BoxOf(plane, width, height);
    const ReferenceRegion& markWas = editBox_ ? boxWas : regionWas;
    const bool hasMark = markWas.w > 0.0f && markWas.h > 0.0f;
    if (fitWhole || (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
        show(0.0f, 0.0f, w, h, 0.98f);
        pictureWhole_ = true;
    } else if (fitMark && hasMark) {
        show(markWas.x, markWas.y, markWas.x + markWas.w, markWas.y + markWas.h, 0.8f);
        pictureWhole_ = false;
    }
    const f32 fitZoom = std::min(size.x / w, size.y / h);
    const f32 least = fitZoom * 0.25f, most = std::max(64.0f, fitZoom);
    if (zoomBy != 1.0f) {
        const Vector2f centre = picture_.ToUv(ImVec2(at.x + size.x * 0.5f, at.y + size.y * 0.5f));
        picture_.zoom = std::clamp(picture_.zoom * zoomBy, least, most);
        picture_.pan = Vector2f{centre.x - size.x * 0.5f / picture_.zoom, centre.y - size.y * 0.5f / picture_.zoom};
        pictureWhole_ = false;
    }
    {
        const Vector2f panWas = picture_.pan;
        const f32 zoomWas = picture_.zoom;
        picture_.Navigate(hovered, active, least, most);
        if (picture_.zoom != zoomWas || picture_.pan.x != panWas.x || picture_.pan.y != panWas.y)
            pictureWhole_ = false;
    }
    const auto toScreen = [&](f32 x, f32 y) { return picture_.ToScreen(Vector2f{x, y}); };

    // The lines a mark snaps to: the picture's edges and middle, the plane's
    // other mark, and the marks of the planes cut from the same sheet.
    std::vector<f32> guidesX = {0.0f, w * 0.5f, w}, guidesY = {0.0f, h * 0.5f, h};
    const auto addGuides = [&](const ReferenceRegion& r) {
        if (r.w <= 0.0f || r.h <= 0.0f)
            return;
        guidesX.insert(guidesX.end(), {r.x, r.x + r.w * 0.5f, r.x + r.w});
        guidesY.insert(guidesY.end(), {r.y, r.y + r.h * 0.5f, r.y + r.h});
    };
    addGuides(editBox_ ? regionWas : boxWas);
    for (usize i = 0; i < planes.size(); ++i)
        if (static_cast<i32>(i) != selected_ && planes[i].image == plane.image) {
            addGuides(edit::RegionOf(planes[i], width, height));
            addGuides(edit::BoxOf(planes[i], width, height));
        }

    // What a press here takes hold of, from where it lands alone.
    const ImVec2 mouse = io.MousePos;
    const ImVec2 a = toScreen(markWas.x, markWas.y);
    const ImVec2 b = toScreen(markWas.x + markWas.w, markWas.y + markWas.h);
    const f32 reach = em * 0.45f;
    const auto gripAt = [&](ImVec2 m) -> u8 {
        if (!hasMark)
            return kGripDraw;
        u8 grip = 0;
        const bool alongY = m.y >= a.y - reach && m.y <= b.y + reach;
        const bool alongX = m.x >= a.x - reach && m.x <= b.x + reach;
        if (alongY && std::abs(m.x - a.x) <= reach)
            grip |= kGripLeft;
        else if (alongY && std::abs(m.x - b.x) <= reach)
            grip |= kGripRight;
        if (alongX && std::abs(m.y - a.y) <= reach)
            grip |= kGripTop;
        else if (alongX && std::abs(m.y - b.y) <= reach)
            grip |= kGripBottom;
        if (!grip)
            grip = m.x > a.x && m.x < b.x && m.y > a.y && m.y < b.y ? kGripMove : kGripDraw;
        return grip;
    };
    const auto cursorOf = [](u8 grip) {
        if (grip == kGripMove)
            return ImGuiMouseCursor_ResizeAll;
        if (grip == (kGripLeft | kGripTop) || grip == (kGripRight | kGripBottom))
            return ImGuiMouseCursor_ResizeNWSE;
        if (grip == (kGripRight | kGripTop) || grip == (kGripLeft | kGripBottom))
            return ImGuiMouseCursor_ResizeNESW;
        if (grip & (kGripLeft | kGripRight))
            return ImGuiMouseCursor_ResizeEW;
        if (grip & (kGripTop | kGripBottom))
            return ImGuiMouseCursor_ResizeNS;
        return ImGuiMouseCursor_Arrow;
    };

    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        grip_ = gripAt(mouse);
        gripRegion_[0] = markWas.x;
        gripRegion_[1] = markWas.y;
        gripRegion_[2] = markWas.w;
        gripRegion_[3] = markWas.h;
        const Vector2f from = picture_.ToUv(mouse);
        gripAtX_ = from.x;
        gripAtY_ = from.y;
    }
    if (!active || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        grip_ = 0;
    if ((hovered || grip_) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle))
        ImGui::SetMouseCursor(cursorOf(grip_ ? grip_ : gripAt(mouse)));

    // A drawn mark starts past the drag threshold, so a click or a
    // double-click draws none; an edge or a move follows at once.
    std::vector<f32> hitX, hitY;
    const f32 snap = io.KeyCtrl ? -1.0f : em * 0.5f / std::max(picture_.zoom, 1.0e-6f);
    if (grip_ && ImGui::IsMouseDragging(ImGuiMouseButton_Left, grip_ == kGripDraw ? -1.0f : 0.0f)) {
        const Vector2f now = picture_.ToUv(mouse);
        const f32 dx = now.x - gripAtX_, dy = now.y - gripAtY_;
        f32 x0 = gripRegion_[0], y0 = gripRegion_[1];
        f32 x1 = x0 + gripRegion_[2], y1 = y0 + gripRegion_[3];
        if (grip_ == kGripMove) {
            f32 mx = std::clamp(dx, -x0, w - x1), my = std::clamp(dy, -y0, h - y1);
            mx += SnapShift({x0 + mx, (x0 + x1) * 0.5f + mx, x1 + mx}, guidesX, snap, hitX);
            my += SnapShift({y0 + my, (y0 + y1) * 0.5f + my, y1 + my}, guidesY, snap, hitY);
            x0 += mx;
            x1 += mx;
            y0 += my;
            y1 += my;
        } else if (grip_ == kGripDraw) {
            const f32 sx = gripAtX_ + SnapShift({gripAtX_}, guidesX, snap, hitX);
            const f32 sy = gripAtY_ + SnapShift({gripAtY_}, guidesY, snap, hitY);
            const f32 nx = now.x + SnapShift({now.x}, guidesX, snap, hitX);
            const f32 ny = now.y + SnapShift({now.y}, guidesY, snap, hitY);
            x0 = std::min(sx, nx);
            x1 = std::max(sx, nx);
            y0 = std::min(sy, ny);
            y1 = std::max(sy, ny);
        } else {
            if (grip_ & kGripLeft)
                x0 += dx + SnapShift({x0 + dx}, guidesX, snap, hitX);
            if (grip_ & kGripRight)
                x1 += dx + SnapShift({x1 + dx}, guidesX, snap, hitX);
            if (grip_ & kGripTop)
                y0 += dy + SnapShift({y0 + dy}, guidesY, snap, hitY);
            if (grip_ & kGripBottom)
                y1 += dy + SnapShift({y1 + dy}, guidesY, snap, hitY);
        }
        // Whole pixels, inside the picture, the right way round.
        x0 = std::clamp(std::round(x0), 0.0f, w);
        x1 = std::clamp(std::round(x1), 0.0f, w);
        y0 = std::clamp(std::round(y0), 0.0f, h);
        y1 = std::clamp(std::round(y1), 0.0f, h);
        if (x1 < x0)
            std::swap(x0, x1);
        if (y1 < y0)
            std::swap(y0, y1);
        if (x1 - x0 >= 1.0f && y1 - y0 >= 1.0f) {
            f32* const crop[4] = {&plane.cropX, &plane.cropY, &plane.cropW, &plane.cropH};
            f32* const boxed[4] = {&plane.boxX, &plane.boxY, &plane.boxW, &plane.boxH};
            f32* const* rect = editBox_ ? boxed : crop;
            const f32 next[4] = {x0, y0, x1 - x0, y1 - y0};
            for (int i = 0; i < 4; ++i) {
                changed = changed || *rect[i] != next[i];
                *rect[i] = next[i];
            }
        }
    }

    // What it all looks like now.
    const ReferenceRegion region = edit::RegionOf(plane, width, height);
    const ReferenceRegion box = edit::BoxOf(plane, width, height);
    const ReferenceRegion& mark = editBox_ ? box : region;
    const ImVec2 lo = toScreen(0.0f, 0.0f), hi = toScreen(w, h);
    const ImVec2 cmin = at, cmax = picture_.Max();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    picture_.Begin(draw);
    if (texture)
        draw->AddImage(static_cast<ImTextureID>(texture), lo, hi);
    // Its pixels, once each is big enough to aim at.
    if (picture_.zoom >= 12.0f) {
        const Vector2f from = picture_.ToUv(cmin), to = picture_.ToUv(cmax);
        const ImU32 ink = IM_COL32(128, 128, 128, 60);
        for (f32 x = std::max(0.0f, std::floor(from.x)); x <= std::min(w, std::ceil(to.x)); x += 1.0f)
            draw->AddLine(toScreen(x, std::max(0.0f, from.y)), toScreen(x, std::min(h, to.y)), ink);
        for (f32 y = std::max(0.0f, std::floor(from.y)); y <= std::min(h, std::ceil(to.y)); y += 1.0f)
            draw->AddLine(toScreen(std::max(0.0f, from.x), y), toScreen(std::min(w, to.x), y), ink);
    }
    // What the plane leaves out, dimmed.
    {
        const ImVec2 ra = toScreen(region.x, region.y), rb = toScreen(region.x + region.w, region.y + region.h);
        const ImU32 veil = IM_COL32(0, 0, 0, 140);
        draw->AddRectFilled(lo, ImVec2(hi.x, ra.y), veil);
        draw->AddRectFilled(ImVec2(lo.x, rb.y), hi, veil);
        draw->AddRectFilled(ImVec2(lo.x, ra.y), ImVec2(ra.x, rb.y), veil);
        draw->AddRectFilled(ImVec2(rb.x, ra.y), ImVec2(hi.x, rb.y), veil);
    }
    // The other views cut from this sheet, named.
    for (usize i = 0; i < planes.size(); ++i) {
        if (static_cast<i32>(i) == selected_ || planes[i].image != plane.image)
            continue;
        const ReferenceRegion theirs = edit::RegionOf(planes[i], width, height);
        const ImVec2 ta = toScreen(theirs.x, theirs.y);
        PictureRect(draw, ta, toScreen(theirs.x + theirs.w, theirs.y + theirs.h), kQuietInk, 1.0f, true);
        Label(draw, ImVec2(ta.x + em * 0.25f, ta.y + em * 0.15f), kGuideInk, T(edit::ReferenceViewKey(planes[i].view)));
        const ReferenceRegion theirBox = edit::BoxOf(planes[i], width, height);
        if (theirBox.w > 0.0f)
            PictureRect(draw, toScreen(theirBox.x, theirBox.y),
                        toScreen(theirBox.x + theirBox.w, theirBox.y + theirBox.h), BoxInk(130), 1.0f, true);
    }
    // The model's axes where the plane lays them: its ground and its middle.
    {
        const edit::ReferencePictureAxes axes = edit::PictureAxesOf(plane, width, height);
        const edit::ReferenceBasis basis = edit::BasisOf(plane.view);
        const ImVec2 origin = toScreen(axes.origin.x, axes.origin.y);
        const f32 reachOut = (w + h) * 8.0f;
        for (int k = 0; k < 2; ++k) {
            const Vector2f dir = k ? axes.up : axes.right;
            const edit::DocumentAxis axis = edit::DocumentAxisOf(k ? basis.up : basis.right);
            const ImU32 ink = AxisInk(axis.index, 230);
            PictureLine(draw, toScreen(axes.origin.x - dir.x * reachOut, axes.origin.y - dir.y * reachOut),
                        toScreen(axes.origin.x + dir.x * reachOut, axes.origin.y + dir.y * reachOut), ink, 1.5f);
            // Its name at its positive end, where the line meets the view's edge.
            const char* name = kAxisNames[axis.index];
            const ImVec2 text = ImGui::CalcTextSize(name);
            const f32 toward = axis.negative ? -1.0f : 1.0f;
            const f32 inset = em * 0.4f;
            if (std::abs(dir.x) > 0.5f && origin.y > cmin.y && origin.y < cmax.y) {
                const bool rightward = dir.x * toward > 0.0f;
                Label(draw, ImVec2(rightward ? cmax.x - text.x - inset : cmin.x + inset, origin.y - text.y - 2.0f), ink,
                      name);
            } else if (std::abs(dir.y) > 0.5f && origin.x > cmin.x && origin.x < cmax.x) {
                const bool downward = dir.y * toward > 0.0f;
                Label(draw, ImVec2(origin.x + inset * 0.5f, downward ? cmax.y - text.y - inset : cmin.y + inset), ink,
                      name);
            }
        }
        draw->AddCircle(origin, em * 0.35f, kUnderInk, 0, 3.5f);
        draw->AddCircle(origin, em * 0.35f, IM_COL32_WHITE, 0, 1.5f);
    }
    // The mark's middle, both ways.
    if (mark.w > 0.0f && mark.h > 0.0f) {
        const f32 cx = mark.x + mark.w * 0.5f, cy = mark.y + mark.h * 0.5f;
        PictureDashes(draw, toScreen(cx, mark.y), toScreen(cx, mark.y + mark.h), kGuideInk);
        PictureDashes(draw, toScreen(mark.x, cy), toScreen(mark.x + mark.w, cy), kGuideInk);
    }
    // The region and the box: the one drawn on lit, with its handles.
    const ImU32 regionInk = ImGui::GetColorU32(ImGuiCol_CheckMark);
    const ImU32 markInk = editBox_ ? BoxInk() : regionInk;
    PictureRect(draw, toScreen(region.x, region.y), toScreen(region.x + region.w, region.y + region.h), regionInk,
                editBox_ ? 1.0f : 2.0f, false);
    if (box.w > 0.0f)
        PictureRect(draw, toScreen(box.x, box.y), toScreen(box.x + box.w, box.y + box.h), BoxInk(), editBox_ ? 2.0f : 1.0f,
                    !editBox_);
    if (mark.w > 0.0f && mark.h > 0.0f) {
        const ImVec2 ma = toScreen(mark.x, mark.y), mb = toScreen(mark.x + mark.w, mark.y + mark.h);
        const ImVec2 mm((ma.x + mb.x) * 0.5f, (ma.y + mb.y) * 0.5f);
        const f32 dot = em * 0.22f;
        for (const ImVec2 handle : {ma, mb, ImVec2(ma.x, mb.y), ImVec2(mb.x, ma.y), ImVec2(mm.x, ma.y),
                                    ImVec2(mm.x, mb.y), ImVec2(ma.x, mm.y), ImVec2(mb.x, mm.y)}) {
            draw->AddRectFilled(ImVec2(handle.x - dot - 1.0f, handle.y - dot - 1.0f),
                                ImVec2(handle.x + dot + 1.0f, handle.y + dot + 1.0f), kUnderInk);
            draw->AddRectFilled(ImVec2(handle.x - dot, handle.y - dot), ImVec2(handle.x + dot, handle.y + dot), markInk);
        }
    }
    // While held: the mark's edges across the whole view, and the lines it
    // stands on lit.
    if (grip_) {
        for (const f32 x : {mark.x, mark.x + mark.w})
            PictureLine(draw, ImVec2(toScreen(x, 0.0f).x, cmin.y), ImVec2(toScreen(x, 0.0f).x, cmax.y), kQuietInk);
        for (const f32 y : {mark.y, mark.y + mark.h})
            PictureLine(draw, ImVec2(cmin.x, toScreen(0.0f, y).y), ImVec2(cmax.x, toScreen(0.0f, y).y), kQuietInk);
        for (const f32 x : hitX)
            PictureLine(draw, ImVec2(toScreen(x, 0.0f).x, cmin.y), ImVec2(toScreen(x, 0.0f).x, cmax.y), markInk, 1.5f);
        for (const f32 y : hitY)
            PictureLine(draw, ImVec2(cmin.x, toScreen(0.0f, y).y), ImVec2(cmax.x, toScreen(0.0f, y).y), markInk, 1.5f);
    }
    // The pointer's lines, to line it up with the drawing.
    if (hovered || grip_) {
        PictureLine(draw, ImVec2(mouse.x, cmin.y), ImVec2(mouse.x, cmax.y), kGuideInk);
        PictureLine(draw, ImVec2(cmin.x, mouse.y), ImVec2(cmax.x, mouse.y), kGuideInk);
    }
    picture_.End(draw);

    // The pixel under the pointer, to measure by.
    {
        char text[96];
        if (hovered) {
            const Vector2f px = picture_.ToUv(mouse);
            i18n::Format(text, sizeof(text), "refplane.pointer", static_cast<i32>(std::floor(px.x)),
                         static_cast<i32>(std::floor(px.y)));
        } else {
            text[0] = '\0';
        }
        ImGui::TextDisabled("%s", text);
    }
    form_kit::Note("refplane.canvas.hint");

    if (BeginForm("##region")) {
        Row("refplane.region", "refplane.region.tip");
        {
            f32* out[4] = {&plane.cropX, &plane.cropY, &plane.cropW, &plane.cropH};
            changed |= PixelNumbers("##region", region, w, h, out);
        }
        NamelessRow();
        if (ImGui::Button(T("refplane.region.whole"))) {
            plane.cropX = plane.cropY = plane.cropW = plane.cropH = 0.0f;
            changed = true;
        }
        Row("refplane.box", "refplane.box.tip");
        {
            f32* out[4] = {&plane.boxX, &plane.boxY, &plane.boxW, &plane.boxH};
            if (PixelNumbers("##box", box, w, h, out)) {
                editBox_ = true;
                changed = true;
            }
        }
        NamelessRow();
        if (ImGui::Button(T("refplane.box.from_region"))) {
            plane.boxX = region.x;
            plane.boxY = region.y;
            plane.boxW = region.w;
            plane.boxH = region.h;
            editBox_ = true;
            changed = true;
        }
        EndForm();
    }
    // The size follows the region's shape while it is held to it.
    if (changed && plane.keepAspect && !plane.fitBox)
        edit::SetWidth(plane, plane.width, edit::SeenAspect(plane, width, height));
    return changed;
}

bool ReferencePlanesWindow::BuildPlace(ReferencePlane& plane) {
    ReferenceImages& references = ctx_.app.References();
    const ReferenceImages::Picture* picture = plane.image.empty() ? nullptr : &references.Load(plane.image);
    const i32 pw = picture ? picture->width : 0, ph = picture ? picture->height : 0;
    const f32 aspect = pw > 0 && ph > 0 ? edit::SeenAspect(plane, pw, ph) : 0.0f;
    bool changed = false;
    ImGui::SeparatorText(T("refplane.section.place"));
    if (!BeginForm("##place"))
        return false;

    Row("refplane.view", "refplane.view.tip");
    if (ImGui::BeginCombo("##view", T(edit::ReferenceViewKey(plane.view)))) {
        for (u8 v = 0; v < kViewCount; ++v) {
            const auto view = static_cast<ReferenceView>(v);
            if (ImGui::Selectable(T(edit::ReferenceViewKey(view)), plane.view == view) && plane.view != view) {
                plane.view = view;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }

    Row("refplane.turn", "refplane.turn.tip");
    for (u8 t = 0; t < 4; ++t) {
        char label[32];
        std::snprintf(label, sizeof(label), "%d\xC2\xB0###turn%d", t * 90, t);
        if (t)
            ImGui::SameLine();
        if (ImGui::RadioButton(label, plane.turns == t) && plane.turns != t) {
            plane.turns = t;
            if (plane.keepAspect && aspect > 0.0f)
                edit::SetWidth(plane, plane.width, edit::SeenAspect(plane, pw, ph));
            changed = true;
        }
    }
    ImGui::SameLine();
    changed |= ImGui::Checkbox(T("refplane.mirror"), &plane.mirror);
    Tip("refplane.mirror.tip");

    // By hand, or by the object box: then the object's size, shared, says
    // the plane's, and the fields it sets are shown but not typed.
    Row("refplane.size_by", "refplane.size_by.tip");
    if (ImGui::RadioButton(form_kit::Id("refplane.size_by.hand").c_str(), !plane.fitBox) && plane.fitBox) {
        plane.fitBox = false;
        changed = true;
    }
    Tip("refplane.size_by.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(pw <= 0 || ph <= 0);
    if (ImGui::RadioButton((std::string(T("refplane.box")) + "###size_by_box").c_str(), plane.fitBox) &&
        !plane.fitBox) {
        edit::StartFitting(plane, references.Object(), references.Planes(), pw, ph);
        editBox_ = true;
        changed = true;
    }
    Tip("refplane.size_by.tip");
    ImGui::EndDisabled();
    if (plane.fitBox) {
        edit::ReferenceObject& object = references.Object();
        constexpr const char* kSizes[] = {"refplane.object.length", "refplane.object.width", "refplane.object.height"};
        for (u8 i = 0; i < 3; ++i) {
            Row(kSizes[i], "refplane.object.tip");
            ImGui::PushID(i);
            if (Units("##object", object.size.data[i], 0.01f, 1.0e6f)) {
                object.keep = i;
                changed = true;
            }
            ImGui::PopID();
        }
        NamelessRow();
        changed |= ImGui::Checkbox(form_kit::Id("refplane.object.proportional").c_str(), &object.proportional);
        Tip("refplane.object.proportional.tip");
    }

    ImGui::BeginDisabled(plane.fitBox);
    Row("refplane.width", "refplane.size.tip");
    if (f32 value = plane.width; Units("##width", value, 0.01f, 1.0e6f)) {
        edit::SetWidth(plane, value, aspect);
        changed = true;
    }
    Row("refplane.height", "refplane.size.tip");
    if (f32 value = plane.height; Units("##height", value, 0.01f, 1.0e6f)) {
        edit::SetHeight(plane, value, aspect);
        changed = true;
    }
    Row("refplane.keep_aspect");
    if (ImGui::Checkbox("##keep", &plane.keepAspect)) {
        if (plane.keepAspect && aspect > 0.0f)
            edit::SetWidth(plane, plane.width, aspect);
        changed = true;
    }
    // Several views cut from one sheet share its scale: one measured, the
    // others sized from it.
    Row("refplane.same_scale", "refplane.same_scale.tip");
    if (ImGui::BeginCombo("##scale", T("refplane.same_scale.pick"))) {
        const std::vector<ReferencePlane>& planes = references.Planes();
        for (usize i = 0; i < planes.size(); ++i) {
            const ReferencePlane& other = planes[i];
            if (&other == &plane || other.image.empty() || !picture || pw <= 0)
                continue;
            const ReferenceImages::Picture& theirs = references.Load(other.image);
            if (theirs.width <= 0 || theirs.height <= 0)
                continue;
            const edit::ReferenceRegion region = edit::RegionOf(other, theirs.width, theirs.height);
            // Their units per pixel, along the picture's own width.
            const f32 theirWide = (other.turns & 1u) ? other.height : other.width;
            const f32 perPixel = region.w > 0.0f ? theirWide / region.w : 0.0f;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(PlaneName(other).c_str()) && perPixel > 0.0f) {
                const edit::ReferenceRegion mine = edit::RegionOf(plane, pw, ph);
                const f32 wide = mine.w * perPixel, high = mine.h * perPixel;
                plane.width = (plane.turns & 1u) ? high : wide;
                plane.height = (plane.turns & 1u) ? wide : high;
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    Row("refplane.anchor", "refplane.anchor.tip");
    {
        const f32 cell = ImGui::GetFrameHeight();
        ImGui::BeginGroup();
        for (u8 i = 0; i < static_cast<u8>(edit::ReferenceAnchor::Count); ++i) {
            if (i % 3)
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::PushID(i);
            const bool on = plane.anchor == static_cast<edit::ReferenceAnchor>(i);
            if (form_kit::LitButton("##anchor", on, ImVec2(cell, cell)) && !on) {
                plane.anchor = static_cast<edit::ReferenceAnchor>(i);
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndGroup();
    }
    Row("refplane.offset_right", "refplane.offset.tip");
    changed |= Units("##right", plane.right, -1.0e6f, 1.0e6f);
    Row("refplane.offset_up", "refplane.offset.tip");
    changed |= Units("##up", plane.up, -1.0e6f, 1.0e6f);
    ImGui::EndDisabled();
    Row("refplane.distance", "refplane.distance.tip");
    {
        const f32 button = ImGui::CalcTextSize(T("refplane.behind_model")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x,
                                         ImGui::GetFontSize() * 4.0f));
        changed |= Units("##distance", plane.distance, -1.0e6f, 1.0e6f);
        ImGui::SameLine();
        const f32 behind = BehindModel(static_cast<u8>(plane.view));
        ImGui::BeginDisabled(behind <= 0.0f);
        if (ImGui::Button(T("refplane.behind_model"))) {
            plane.distance = std::ceil(behind);
            changed = true;
        }
        Tip("refplane.behind_model.tip");
        ImGui::EndDisabled();
    }
    EndForm();
    return changed;
}

bool ReferencePlanesWindow::BuildLook(ReferencePlane& plane) {
    bool changed = false;
    ImGui::SeparatorText(T("refplane.section.look"));
    if (!BeginForm("##look"))
        return false;
    Row("refplane.opacity");
    changed |= ui::SliderFloat("##opacity", &plane.opacity, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    Row("refplane.draw", "refplane.draw.tip");
    {
        constexpr const char* kDraws[] = {"refplane.draw.behind", "refplane.draw.scene", "refplane.draw.over"};
        for (u8 d = 0; d < static_cast<u8>(edit::ReferenceDraw::Count); ++d) {
            if (d)
                ImGui::SameLine();
            const auto draw = static_cast<edit::ReferenceDraw>(d);
            if (ImGui::RadioButton(form_kit::Id(kDraws[d]).c_str(), plane.draw == draw) && plane.draw != draw) {
                plane.draw = draw;
                changed = true;
            }
        }
    }
    Row("refplane.grid", "refplane.grid.tip");
    changed |= ImGui::Checkbox("##grid", &plane.grid);
    ImGui::BeginDisabled(!plane.grid);
    Row("refplane.grid_step");
    changed |= Units("##step", plane.gridStep, 0.01f, 1.0e5f);
    Row("refplane.grid_major", "refplane.grid_major.tip");
    if (int major = static_cast<int>(plane.gridMajor);
        ui::DragInt("##major", &major, 0.1f, 0, 100, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        plane.gridMajor = static_cast<u32>(major);
        changed = true;
    }
    Row("refplane.grid_color");
    changed |= ui::ColorEdit4("##colour", plane.gridColor.data.data(), ImGuiColorEditFlags_AlphaBar);
    ImGui::EndDisabled();
    EndForm();
    return changed;
}

f32 ReferencePlanesWindow::BehindModel(u8 view) const {
    Vector3f corners[8];
    if (!ModelCorners(ctx_.app.Playback().FocusActor(), corners))
        return 0.0f;
    const edit::ReferenceBasis basis = edit::BasisOf(static_cast<ReferenceView>(view));
    f32 farthest = 0.0f;
    for (const Vector3f& p : corners)
        farthest = std::max(farthest, -Dot(p, basis.back));
    // A little past it, so its back faces do not touch the picture.
    const Vector3f span = corners[7] - corners[0];
    return farthest + 0.02f * std::sqrt(Dot(span, span));
}

} // namespace whiteout::flakes

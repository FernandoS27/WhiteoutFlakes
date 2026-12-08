#include "ui/services/shape_handles_tool.h"

#include "camera_project.h"
#include "edit/edit_session.h"
#include "edit/effect_gizmo_math.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/theme_ink.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// The Effects overlay's handle: the same dot, reach and inks, so a handle
/// reads as one in every workspace. The reach never changes with the hover.
constexpr f32 kPickPixels = 9.0f;
constexpr f32 kDotPixels = 5.0f;
constexpr ImU32 kIdle = IM_COL32(226, 232, 244, 255);
constexpr ImU32 kOutline = IM_COL32(20, 22, 28, 255);
/// How far from the gizmo's arms, centre and rings a handle must stand.
constexpr f32 kGizmoClear = 12.0f;

f32 FontScale() {
    const f32 scale = ImGui::GetIO().FontGlobalScale;
    return scale > 0.0f ? scale : 1.0f;
}

f32 Distance(const ImVec2& a, const ImVec2& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
}

/// Whether @p p is on the gizmo's drawn print: an arm, its centre, a ring.
bool OnGizmo(const GizmoPrint& gizmo, const ImVec2& p) {
    if (gizmo.rings) {
        const f32 r = Distance(p, gizmo.centre);
        return std::abs(r - gizmo.radius) < kGizmoClear || r < kGizmoClear;
    }
    for (const ImVec2& tip : gizmo.tips) {
        const f32 dx = tip.x - gizmo.centre.x, dy = tip.y - gizmo.centre.y;
        const f32 len2 = dx * dx + dy * dy;
        const f32 t = len2 > 1e-6f
                          ? std::clamp(((p.x - gizmo.centre.x) * dx + (p.y - gizmo.centre.y) * dy) / len2, 0.0f, 1.0f)
                          : 0.0f;
        if (Distance(p, ImVec2(gizmo.centre.x + dx * t, gizmo.centre.y + dy * t)) < kGizmoClear)
            return true;
    }
    return false;
}

/// The handle in hand among this frame's: the same value on the same side.
bool SameHandle(const edit::ShapeHandle& a, const edit::ShapeHandle& b) {
    // A bone has one tip, and the drag turns it.
    if (a.value == edit::ShapeValue::BoneTip)
        return b.value == a.value;
    return a.value == b.value && a.index == b.index && a.along.dot(b.along) > 0.9f &&
           (!a.Planar() || a.across.dot(b.across) > 0.9f);
}

bool Snaps(edit::ShapeValue value) {
    // A star's inner radius is a share, not a length.
    return value != edit::ShapeValue::HelperInner;
}

} // namespace

void ShapeHandlesTool::Project(const tools::CameraProjection& camera) {
    screen_.assign(handles_.size(), ImVec2(0, 0));
    onScreen_.assign(handles_.size(), 0);
    for (usize i = 0; i < handles_.size(); ++i)
        onScreen_[i] = tools::WorldToScreen(camera, handles_[i].at, &screen_[i]) ? 1 : 0;
}

void ShapeHandlesTool::Draw(ImDrawList* dl, i32 lit) const {
    const f32 r = kDotPixels * FontScale();
    const ImU32 hot = ui::Ink(ui::Colors().active);
    for (usize i = 0; i < handles_.size(); ++i) {
        if (!onScreen_[i])
            continue;
        const ImVec2 p = screen_[i];
        const ImU32 fill = static_cast<i32>(i) == lit ? hot : kIdle;
        if (handles_[i].Corner()) {
            // A corner is a square: it sizes two ways at once.
            dl->AddRectFilled(ImVec2(p.x - r - 1.0f, p.y - r - 1.0f), ImVec2(p.x + r + 1.0f, p.y + r + 1.0f), kOutline);
            dl->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), fill);
        } else {
            dl->AddCircleFilled(p, r + 1.0f, kOutline);
            dl->AddCircleFilled(p, r, fill);
        }
    }
}

void ShapeHandlesTool::Readout(ImDrawList* dl, const edit::ShapeHandle& handle, f32 value, f32 second) const {
    const edit::ShapeNames names = edit::ShapeNamesOf(handle);
    if (!names.first)
        return;
    char text[192];
    const bool tip = handle.value == edit::ShapeValue::BoneTip;
    if (tip && gesture_)
        // How far it turned, once it is in hand.
        std::snprintf(text, sizeof(text), "%s %.3f  \xC2\xB7  %s %.1f\xC2\xB0", i18n::tr(names.first), value,
                      i18n::tr(names.second), second);
    else if (handle.value == edit::ShapeValue::HelperInner)
        std::snprintf(text, sizeof(text), "%s %.0f %%", i18n::tr(names.first), value * 100.0f);
    else if (names.axis)
        std::snprintf(text, sizeof(text), "%s %s %.3f", i18n::tr(names.first), names.axis, value);
    else if (names.second && !tip)
        std::snprintf(text, sizeof(text), "%s %.3f  \xC2\xB7  %s %.3f", i18n::tr(names.first), value,
                      i18n::tr(names.second), second);
    else
        std::snprintf(text, sizeof(text), "%s %.3f", i18n::tr(names.first), value);
    ui::DrawPointerReadout(dl, text);
    // What a press does beyond the size, where it does more.
    if (!gesture_ && handle.value == edit::ShapeValue::BoneChild)
        ui::DrawPointerHint(dl, i18n::tr("edit.handle.child"), ui::PointerWaiting());
    else if (!gesture_ && handle.Corner())
        ui::DrawPointerHint(dl, i18n::tr("edit.handle.corner"), ui::PointerWaiting());
    else if (!gesture_ && tip)
        ui::DrawPointerHint(dl, i18n::tr("edit.handle.tip"), ui::PointerWaiting());
}

void ShapeHandlesTool::Cancel(edit::EditSession* session) {
    if (gesture_ && session && session->Serial() == serial_ && session->Nodes()) {
        gesture_->Cancel(*session->Nodes());
        session->MarkWritten();
    }
    gesture_.reset();
    moved_ = false;
}

void ShapeHandlesTool::Release(edit::EditSession& session) {
    edit::ShapeEntry entry = gesture_->Finish(*session.Nodes());
    gesture_.reset();
    moved_ = false;
    // One drag, one step: whichever of the three it wrote.
    if (entry.display)
        session.Commit(std::move(*entry.display));
    if (entry.props)
        session.Commit(std::move(*entry.props));
    if (entry.rest)
        session.Commit(std::move(*entry.rest));
}

bool ShapeHandlesTool::Run(ImDrawList* dl, const Frame& frame) {
    edit::EditSession& session = *frame.session;
    wem::NodeTree* tree = session.Nodes();
    const tools::CameraProjection& camera = *frame.camera;
    if (!tree) {
        Cancel(&session);
        return false;
    }
    const ImGuiIO& io = ImGui::GetIO();
    // The node in hand, or the primary: its handles where its body stands now.
    const u32 node = gesture_ ? gesture_->Node() : session.Selection().Primary();
    handles_ = node < tree->size() ? edit::ShapeHandlesOf(*tree, node, frame.frames, camera.forward)
                                   : std::vector<edit::ShapeHandle>{};
    Project(camera);
    if (!gesture_ && frame.gizmo) {
        // The gizmo wins where it stands (D§16.2): a handle there is not offered.
        usize kept = 0;
        for (usize i = 0; i < handles_.size(); ++i) {
            if (onScreen_[i] && OnGizmo(*frame.gizmo, screen_[i]))
                continue;
            handles_[kept] = handles_[i];
            screen_[kept] = screen_[i];
            onScreen_[kept] = onScreen_[i];
            ++kept;
        }
        handles_.resize(kept);
        screen_.resize(kept);
        onScreen_.resize(kept);
    }
    const ImVec2 pointer = io.MousePos;
    Vector3f rayOrigin, rayDir;
    tools::ScreenToRay(camera, pointer, &rayOrigin, &rayDir);

    if (gesture_) {
        if (!io.WantTextInput && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            Cancel(&session);
            Draw(dl, -1);
            return true;
        }
        if (!io.MouseDown[ImGuiMouseButton_Left]) {
            Release(session);
            Draw(dl, -1);
            return true;
        }
        // Solved on the handle as it stood at the press, so the value moves
        // by what the pointer moves and the grab never jumps it.
        const edit::ShapeHandle& held = gesture_->Handle();
        moved_ = moved_ || Distance(pointer, pressAt_) >= io.MouseDragThreshold;
        if (moved_)
            if (const std::optional<std::pair<f32, f32>> travel = edit::ShapeTravel(held, rayOrigin, rayDir)) {
                f32 value = held.current + (travel->first - grabTravel_.first) * held.perUnit;
                f32 second = held.second + (travel->second - grabTravel_.second) * held.perUnitAcross;
                if (Snaps(held.value)) {
                    value = edit::Snapped(value, frame.step, frame.snap);
                    second = edit::Snapped(second, frame.step, frame.snap);
                }
                // Shift keeps a tip's direction, and a corner's ratio.
                if (held.value == edit::ShapeValue::BoneTip && io.KeyShift) {
                    value = std::max(value, 0.0f);
                    second = held.second;
                } else if (held.Corner() && io.KeyShift && held.current + held.second > 1e-6f) {
                    const f32 k = std::max(value + second, 0.0f) / (held.current + held.second);
                    value = held.current * k;
                    second = held.second * k;
                }
                gesture_->Set(*tree, value, second);
                session.MarkWritten();
            }
        i32 lit = -1;
        for (usize i = 0; i < handles_.size(); ++i)
            if (SameHandle(handles_[i], held))
                lit = static_cast<i32>(i);
        Draw(dl, lit);
        const auto [value, second] = gesture_->Values();
        Readout(dl, held, value, second);
        return true;
    }

    // The nearest within a reach that is the same lit or not.
    i32 hot = -1;
    if (frame.offered) {
        f32 nearest = kPickPixels * FontScale();
        for (usize i = 0; i < handles_.size(); ++i) {
            if (!onScreen_[i])
                continue;
            const f32 d = Distance(screen_[i], pointer);
            if (d < nearest) {
                nearest = d;
                hot = static_cast<i32>(i);
            }
        }
    }
    Draw(dl, hot);
    if (hot < 0)
        return false;
    const edit::ShapeHandle& handle = handles_[static_cast<usize>(hot)];
    Readout(dl, handle, handle.current, handle.second);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (const std::optional<std::pair<f32, f32>> travel = edit::ShapeTravel(handle, rayOrigin, rayDir)) {
            gesture_.emplace(*tree, node, handle);
            serial_ = session.Serial();
            pressAt_ = pointer;
            moved_ = false;
            grabTravel_ = *travel;
        }
    }
    return true;
}

} // namespace whiteout::flakes

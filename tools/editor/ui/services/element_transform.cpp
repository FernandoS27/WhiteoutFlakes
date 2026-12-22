// What a transform of the element levels' selection takes with it, snaps to and
// works about: `ElementOverlay`'s settings of soft selection, snapping and the
// pivot (EDIT_MODE_MODELLING_DESIGN.md §5.8, §5.10). The gizmo that reads them
// is `ElementOverlay::RunTransform`.

#include "ui/services/element_overlay.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/transform_pivot.h"
#include "imgui_theme.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/wheel_popup.h"
#include "ui/widgets.h"

#include <cstdio>

namespace whiteout::flakes {

void ElementOverlay::SaySetting(const char* captionKey, const std::string& value) {
    settingSaid_ = i18n::Formatted("app.label_value", i18n::tr(captionKey), value.c_str());
    settingSaidUntil_ = ImGui::GetTime() + 1.2;
    moveStale_ = true;
}

// ---- Soft selection --------------------------------------------------------------

bool ElementOverlay::SoftOn() const {
    edit::EditSession* session = ctx_.app.Edit().Session();
    return session && session->State<edit::SoftSelection>().on;
}

void ElementOverlay::SwitchSoft() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    // A drag was weighed, or not, as it began.
    if (!session || moving_)
        return;
    const bool on = !session->State<edit::SoftSelection>().on;
    edit::SwitchSoftSelection(*session, on);
    SaySetting("edit.mesh.section.soft", i18n::tr(on ? "edit.mesh.soft.said.on" : "edit.mesh.soft.said.off"));
}

void ElementOverlay::NextSoftFalloff() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SoftSelection& soft = session->State<edit::SoftSelection>();
    soft.falloff = static_cast<edit::SoftFalloff>((static_cast<u32>(soft.falloff) + 1) %
                                                  static_cast<u32>(edit::SoftFalloff::Count));
    SaySetting("edit.mesh.soft.falloff", i18n::tr(edit::SoftFalloffKey(soft.falloff)));
}

void ElementOverlay::StepSoft(i32 steps) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SoftSelection& soft = session->State<edit::SoftSelection>();
    edit::StepSoftReach(soft, steps);
    char value[32];
    const bool edges = soft.distance == edit::SoftDistance::Edges;
    if (edges)
        std::snprintf(value, sizeof(value), "%d", soft.edges);
    else
        std::snprintf(value, sizeof(value), "%.4g", soft.radius);
    SaySetting(edges ? "edit.mesh.soft.edges" : "edit.mesh.soft.radius", value);
}

// ---- Snapping --------------------------------------------------------------------

void ElementOverlay::SwitchSnap() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::ElementSnap& snap = session->State<edit::ElementSnap>();
    snap.on = !snap.on;
    SaySetting("edit.mesh.section.snap",
               i18n::tr(snap.on ? edit::SnapKey(snap.to) : "edit.mesh.soft.said.off"));
}

void ElementOverlay::NextSnapTarget() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::ElementSnap& snap = session->State<edit::ElementSnap>();
    if (snap.on)
        snap.to = edit::NextSnap(snap.to);
    snap.on = true;
    SaySetting("edit.mesh.section.snap", i18n::tr(edit::SnapKey(snap.to)));
}

// ---- The pivot -------------------------------------------------------------------

void ElementOverlay::SetPivot(edit::PivotMode mode) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || moving_)
        return;
    edit::TransformPivot& pivot = session->State<edit::TransformPivot>();
    if (mode == edit::PivotMode::Placed && !pivot.set) {
        if (!pivot.picking)
            PlacePivot();
        return;
    }
    pivot.mode = mode;
    pivot.picking = false;
    SaySetting("edit.mesh.section.pivot", i18n::tr(edit::PivotKey(mode)));
}

void ElementOverlay::NextPivot() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::TransformPivot& pivot = session->State<edit::TransformPivot>();
    edit::PivotMode next = edit::NextPivot(pivot.mode);
    // A point nobody has placed is no pivot to go round to.
    if (next == edit::PivotMode::Placed && !pivot.set)
        next = edit::NextPivot(next);
    SetPivot(next);
}

void ElementOverlay::PlacePivot() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || moving_)
        return;
    const bool picking = !session->State<edit::TransformPivot>().picking;
    session->Settle();
    PutDownTool();
    session->State<edit::TransformPivot>().picking = picking;
}

bool ElementOverlay::PlacingPivot() const {
    edit::EditSession* session = ctx_.app.Edit().Session();
    return session && session->Level() != edit::MeshLevel::Mesh && session->State<edit::TransformPivot>().picking;
}

void ElementOverlay::RunPivotPick(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    edit::TransformPivot& pivot = session.State<edit::TransformPivot>();
    if (blocked)
        return;
    if (WheelPopup::QuickRightClick()) {
        WheelPopup::TakeRightClick();
        pivot.picking = false;
        return;
    }
    const std::vector<edit::PickTarget> targets = Targets(session);
    const edit::PickView pick = PickViewAt(ImGui::GetIO().MousePos);
    Vector3f at{0, 0, 0};
    if (!edit::PickFeature(targets, pick, {}, session.State<edit::ElementSnap>().to, at) &&
        !edit::PickFeature(targets, pick, {}, edit::SnapFeature::Surface, at))
        return;
    ImVec2 px;
    if (tools::WorldToScreen(camera_, ::whiteout::transform_point(at, pick.documentToRender), &px)) {
        dl->AddCircleFilled(px, 3.0f * ImGuiDpiScale(), ui::MarqueeLine());
        dl->AddCircle(px, 8.0f * ImGuiDpiScale(), ui::MarqueeLine(), 0, 2.0f);
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pivot.placed = at;
        pivot.set = true;
        SetPivot(edit::PivotMode::Placed);
    }
}

} // namespace whiteout::flakes

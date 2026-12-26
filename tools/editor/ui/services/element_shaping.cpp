// The overlay's half of the shaping tools (edit/shape_tools.h,
// EDIT_MODE_MODELLING_DESIGN.md §5.9): what they ask of the view beyond a
// tool's usual steps. Their previews, handles and caddies are every amount
// tool's, in element_overlay.cpp.

#include "ui/services/element_overlay.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_edits.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_steps.h"
#include "edit/shape_tools.h"
#include "edit/tool_fields.h"
#include "edit/transform_options.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "ui/theme_ink.h"
#include "ui/services/mesh_wire.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include "imgui_gizmo.h"
#include "imgui_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

std::string ConformOnto(const edit::EditSession& session, u32 mesh) {
    const auto& meshes = session.Document().models[session.ModelIndex()].meshes;
    if (mesh >= meshes.size())
        return {};
    const std::string name = meshes[mesh].name.empty() ? "#" + std::to_string(mesh) : meshes[mesh].name;
    return i18n::Formatted("app.label_value", i18n::tr("edit.mesh.conform.onto"), name.c_str());
}

void ElementOverlay::DissolveLoop() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    session->Settle();
    PutDownTool();
    refusal_ = nullptr;
    Show(edit::RunDissolveLoop(Scope(*session)));
}

u32* ElementOverlay::PassesOf(edit::EditSession& session, const edit::LiveGesture* open) const {
    edit::ShapeTools& shape = session.ElementToolState().shape;
    if (!open)
        return nullptr;
    return open->tool == edit::LiveTool::Relax     ? &shape.relaxPasses
           : open->tool == edit::LiveTool::SetFlow ? &shape.flowPasses
                                                   : nullptr;
}

void ElementOverlay::StepBack(edit::EditSession& session) {
    (void)session;
    // The tool goes by the draft, which a cancelled preview leaves standing.
    const edit::ToolId tool = draft_.tool;
    CancelGesture();
    if (StepsAskAgain(tool) && edit::Back(draft_) == edit::MeshBack::Step)
        stepping_ = true;
}

bool ElementOverlay::PlanShape(edit::EditSession& session, edit::MeshLevel level, edit::LiveTool tool) {
    edit::ShapeTools& shape = session.ElementToolState().shape;
    const bool refused = Show(edit::BeginShape(Scope(session), level, tool, shape));
    if (tool == edit::LiveTool::Circularize) {
        const edit::ShapedCircle& circle = session.State<edit::ShapedCircle>();
        if (refused && session.HasLive())
            shape = circle.settings;
        shape.circleCount = circle.count;
    }
    return refused;
}

// ---- Circularize's cylinder --------------------------------------------------------

namespace {

constexpr f32 kDegrees = 3.14159265358979f / 180.0f;

/// The model's axis @p way is nearest.
u32 NearestAxis(const Vector3f& way) {
    u32 nearest = 0;
    for (u32 a = 1; a < 3; ++a)
        if (std::abs(way.data[a]) > std::abs(way.data[nearest]) + 1e-4f)
            nearest = a;
    return nearest;
}

/// The gizmo's axes on a cylinder along @p way: that is the one it is nearest,
/// so each keeps the colour and the letter it has on every other gizmo.
void AxesAlong(const Vector3f& way, Vector3f (&axis)[3]) {
    const u32 along = NearestAxis(way);
    const u32 next = (along + 1) % 3;
    axis[along] = way.data[along] < 0.0f ? way * -1.0f : way;
    Vector3f across{0, 0, 0};
    across.data[next] = 1.0f;
    axis[next] = (across - axis[along] * across.dot(axis[along])).normalized();
    axis[(along + 2) % 3] = cross(axis[along], axis[next]);
}

} // namespace

void ElementOverlay::HoldCircleWay(edit::EditSession& session) {
    edit::ShapeTools& shape = session.ElementToolState().shape;
    Vector3f ahead, up;
    if (shape.circleAxis == edit::CircleAxis::View && CameraInDocument(session, ahead, up))
        shape.circleWay = ahead.normalized() * -1.0f;
    else if (shape.circleAxis == edit::CircleAxis::Placed && session.HasLive())
        shape.circleWay = session.State<edit::ShapedCircle>().normal;
}

bool ElementOverlay::NextCircleAxis() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    if (!open || open->tool != edit::LiveTool::Circularize || circleDrag_.on)
        return false;
    const edit::MeshLevel level = open->level;
    edit::ShapeTools& shape = session->ElementToolState().shape;
    // One placed by hand has no turn of its own: the round starts over.
    constexpr u32 kRound = static_cast<u32>(edit::CircleAxis::Placed);
    const u32 from = std::min(static_cast<u32>(shape.circleAxis), kRound - 1);
    for (u32 by = 1; by < kRound; ++by) {
        edit::ChooseCircleAxis(shape, static_cast<edit::CircleAxis>((from + by) % kRound));
        HoldCircleWay(*session);
        if (PlanShape(*session, level, edit::LiveTool::Circularize))
            continue; // seen edge-on
        const auto fields = edit::FieldsOf(edit::ToolId::Circularize, level, session->ElementToolState());
        for (const edit::ToolField& field : fields)
            if (field.param == edit::ToolParam::CircleAxis)
                SaySetting(field.label, i18n::tr(field.choices[static_cast<u32>(shape.circleAxis)]));
        break;
    }
    return true;
}

bool ElementOverlay::RunCylinder(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender,
                                 bool blocked) {
    const edit::ShapedCircle circle = session.State<edit::ShapedCircle>();
    const Matrix44f toDoc = Matrix44f::inverse(toRender);
    const Vector3f mapped = ::whiteout::transform_normal(circle.normal, toRender);
    const f32 scale = mapped.length();
    if (!(scale > 1e-9f))
        return false;
    const auto across = [](const Vector3f& way, const Matrix44f& by) {
        const Vector3f to = ::whiteout::transform_normal(way, by);
        return to.length() > 1e-12f ? to.normalized() : Vector3f{0, 0, 1};
    };
    edit::ShapeTools& shape = session.ElementToolState().shape;
    const edit::TransformOptions& opts = session.Gizmo();
    const bool ctrl = ImGui::GetIO().KeyCtrl;
    const f32 turnStep = opts.snapRotate != ctrl ? std::max(opts.rotateStepDeg, 0.1f) : 0.0f;
    const f32 dpi = ImGuiDpiScale();
    CircleDrag& drag = circleDrag_;

    // From the first circle to the last, and tall enough round one alone.
    const Vector3f axis = mapped * (1.0f / scale);
    const Vector3f centre = ::whiteout::transform_point(circle.stand, toRender);
    const Vector3f ring = ::whiteout::transform_point(circle.center, toRender);
    const f32 middle = (circle.low + circle.high) * 0.5f * scale;
    const f32 half = std::max((circle.high - circle.low) * 0.5f, circle.fitted * 0.5f) * scale;
    tools::DrawCylinder(dl, camera_, ring, axis, session.Live()->amount * scale, middle - half, middle + half, dpi);
    const auto hold = [&] {
        if (!std::exchange(drag.held, true))
            edit::HoldCircle(shape, circle);
    };

    // The gizmo stands clear of the ring rather than under it.
    const bool turns = drag.on && !drag.ends ? drag.turns : opts.tool == edit::TransformTool::Rotate;
    const f32 pixel = tools::WorldSizeForPixels(camera_, centre, dpi);
    const f32 out = circle.fitted * scale / std::max(pixel, 1e-9f);
    f32 size = ui::kGizmoRadius * 0.75f;
    if (out > size * 0.6f && out < size * 1.33f)
        size = std::max(out * 0.72f, size * 0.5f);

    // Its axis, by either end.
    tools::HandleOptions ends;
    ends.owner = tools::GizmoOwner::Elements;
    ends.shape = tools::HandleShape::Aim;
    ends.dpiScale = dpi;
    ends.inputEnabled = !blocked;
    ends.origin = centre;
    // The end in hand stays in hand where the axis settled the other way round.
    ends.direction = drag.ends && axis.dot(drag.way) < 0.0f ? axis * -1.0f : axis;
    ends.value = drag.ends ? drag.reach : std::max(half + pixel * 16.0f, pixel * (size * 1.16f + 26.0f));
    const u32 nearest = NearestAxis(circle.normal);
    const f32 off = std::acos(std::min(std::abs(circle.normal.data[nearest]), 1.0f)) / kDegrees;
    if (off < 0.05f)
        ends.color = ui::Ink(ui::Colors().axis[nearest]);
    char reading[24];
    std::snprintf(reading, sizeof(reading), "%c %.1f\xC2\xB0", "XYZ"[nearest], off);
    ends.readout = reading;
    const tools::HandleResult tilt = tools::DrawHandle(dl, camera_, ends);
    if (tilt.began) {
        drag = {.on = true, .ends = true, .reach = ends.value};
    } else if (drag.ends && tilt.changed) {
        hold();
        edit::AimCircle(shape, edit::SettledAxis(across(tilt.direction, toDoc), turnStep));
        ReplanLive();
    }
    if (tilt.dragging)
        drag.way = tilt.direction;

    // Moved, or turned as a whole; round its own axis the points go round.
    tools::GizmoResult result;
    if (!drag.ends) {
        Vector3f axes[3];
        AxesAlong(circle.normal, axes);
        tools::GizmoFrame frame;
        frame.origin = centre;
        for (u32 a = 0; a < 3; ++a)
            frame.axis[a] = drag.on ? across(drag.axis[a], drag.turned) : across(axes[a], toRender);
        tools::GizmoOptions options;
        options.owner = tools::GizmoOwner::Elements;
        options.mode = turns ? tools::GizmoMode::Rotate : tools::GizmoMode::Move;
        options.pixelRadius = size;
        options.dpiScale = dpi;
        if (opts.snapTranslate != ctrl)
            options.translateSnap = std::max(opts.translateStep, 0.001f);
        options.rotateSnapRad = turnStep * kDegrees;
        options.inputEnabled = (!blocked && !tilt.hovered) || drag.on;
        result = tools::DrawGizmo(dl, camera_, frame, options);
        if (result.began) {
            drag = {.on = true,
                    .turns = turns,
                    .way = circle.normal,
                    .move = shape.circleMove,
                    .rotation = shape.circleRotation};
            std::copy(std::begin(frame.axis), std::end(frame.axis), std::begin(drag.axis));
        }
        if (drag.on && result.changed) {
            drag.turned = result.delta;
            const f32 own = result.rotationAxis.dot(across(drag.way, toRender));
            if (!turns) {
                shape.circleMove = drag.move + ::whiteout::transform_normal(result.translation, toDoc);
            } else if (std::abs(own) > 0.9999f) {
                const f32 to = drag.rotation + result.rotationAngle / kDegrees * (own < 0.0f ? -1.0f : 1.0f);
                shape.circleRotation = to - 360.0f * std::round(to / 360.0f);
            } else {
                hold();
                const Vector3f way = across(drag.way, toRender * result.delta * toDoc);
                edit::AimCircle(shape, turnStep > 0.0f ? way : edit::SettledAxis(way, 0.0f));
            }
            ReplanLive();
        }
    }
    const bool has = tilt.hovered || tilt.dragging || result.hovered || result.dragging || drag.on;
    if (drag.on && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        drag = {};
    return has;
}

// ---- An Extrude's direction ------------------------------------------------------

bool ElementOverlay::RunExtrudeAim(ImDrawList* dl, edit::EditSession& session, const Matrix44f& toRender,
                                   const Vector3f& way, bool blocked) {
    const edit::LiveGesture* open = session.Live();
    if (!open)
        return false;
    // Where what moves began, which the amount does not move, nor the turn.
    AimDrag& drag = aimDrag_;
    Vector3f foot = drag.foot;
    if (!drag.on) {
        Vector3f sum{0, 0, 0};
        f32 count = 0.0f;
        for (const wem::geom::ModelPlan& plan : open->plans)
            for (const wem::geom::VertexMotion& motion : plan.motions) {
                sum = sum + motion.base;
                count += 1.0f;
            }
        if (count == 0.0f)
            return false;
        foot = sum * (1.0f / count);
    }
    tools::GizmoFrame frame;
    frame.origin = ::whiteout::transform_point(foot, toRender);
    for (u32 a = 0; a < 3; ++a) {
        Vector3f axis{0, 0, 0};
        axis.data[a] = 1.0f;
        axis = ::whiteout::transform_normal(axis, toRender);
        if (!(axis.length() > 1e-9f))
            return false;
        frame.axis[a] = axis.normalized();
    }
    const edit::TransformOptions& opts = session.Gizmo();
    const bool snaps = opts.snapRotate != ImGui::GetIO().KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Elements;
    options.mode = tools::GizmoMode::Rotate;
    options.pixelRadius = ui::kGizmoRadius * 0.75f;
    options.dpiScale = ImGuiDpiScale();
    options.rotateSnapRad = snaps ? std::max(opts.rotateStepDeg, 0.1f) * kDegrees : 0.0f;
    options.inputEnabled = !blocked || drag.on;
    const tools::GizmoResult result = tools::DrawGizmo(dl, camera_, frame, options);
    if (result.began)
        drag = {.on = true, .way = way, .foot = foot};
    if (drag.on && result.changed) {
        const Vector3f turned =
            ::whiteout::transform_normal(drag.way, toRender * result.delta * Matrix44f::inverse(toRender));
        const bool strips = open->tool == edit::LiveTool::ExtrudeBorder;
        edit::ElementTools& tools = session.ElementToolState();
        // Near an axis it is that axis, as Circularize's is; in steps it lands
        // on one by itself.
        edit::AimExtrude(strips ? tools.edgeAim : tools.extrudeAim, strips ? tools.edgePicked : tools.extrudePicked,
                         snaps ? turned : edit::SettledAxis(turned, 0.0f));
        ReplanLive();
    }
    const bool has = result.hovered || result.dragging || drag.on;
    if (drag.on && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        drag = {};
    return has;
}

// ---- Conform's mesh --------------------------------------------------------------

std::vector<u8> ElementOverlay::ConformMeshes(edit::EditSession& session) {
    // Every mesh in sight, the Mesh level's picks or not: they narrow what is
    // worked on, and this one is not.
    std::vector<u8> can = PickableAt(session);
    for (const u32 m : edit::SelectedMeshes(Scope(session), session.Level()))
        if (m < can.size())
            can[m] = 0;
    const auto& meshes = session.Document().models[session.ModelIndex()].meshes;
    for (u32 m = 0; m < can.size() && m < meshes.size(); ++m)
        if (meshes[m].faceSet().faceCount() == 0)
            can[m] = 0;
    return can;
}

bool ElementOverlay::AnswerConformMesh(edit::EditSession& session) {
    if (draft_.tool != edit::ToolId::Conform || edit::Done(draft_) ||
        edit::StepAt(draft_) != edit::MeshStep::Second)
        return true;
    const std::vector<u8> can = ConformMeshes(session);
    const auto first = std::find_if(can.begin(), can.end(), [](u8 c) { return c != 0; });
    if (first == can.end()) {
        StopSteps();
        Show({.viewer = edit::ViewerRefusal::NeedsSurface});
        return false;
    }
    if (std::find_if(first + 1, can.end(), [](u8 c) { return c != 0; }) == can.end()) {
        session.ElementToolState().shape.conformTarget = static_cast<u32>(first - can.begin());
        edit::Advance(draft_);
    }
    return true;
}

bool ElementOverlay::RunMeshPick(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    hovered_ = {};
    measureReadout_.clear();
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (blocked || !actor || !ImGui::IsMousePosValid())
        return true;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    Vector3f origin{0, 0, 0};
    Vector3f direction{0, 0, 1};
    tools::ScreenToRay(camera_, ImGui::GetIO().MousePos, &origin, &direction);
    const edit::MeshHit hit = edit::PickMesh(session, toRender, origin, direction, ConformMeshes(session));
    if (!hit.Hit())
        return true;
    usize drawn = 0;
    DrawMeshWire(dl, camera_, model.meshes[hit.mesh], toRender, kWireHover, drawn);
    measureReadout_ = ConformOnto(session, hit.mesh);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        session.ElementToolState().shape.conformTarget = hit.mesh;
        CloseStep(session);
    }
    return true;
}

} // namespace whiteout::flakes

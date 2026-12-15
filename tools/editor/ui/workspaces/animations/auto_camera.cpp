#include "ui/text_layout.h"
#include "ui/workspaces/animations/auto_camera.h"

#include "app/viewer_app.h"
#include "capture/capture_controller.h"
#include "capture/export_window.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/camera_animate.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/portrait.h"
#include "edit/timeline_state.h"
#include "edit/viewport_profile.h"
#include "imgui_theme.h"
#include "io/mdx_model_adapter.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// How long the wheel rests before its turns are journalled as one.
constexpr f32 kWheelSettle = 0.35f;
/// The gizmo's refusal, in its colours (node_overlay.cpp).
constexpr ImU32 kRefused = IM_COL32(255, 115, 90, 255);
constexpr ImU32 kHintPlate = IM_COL32(18, 22, 28, 215);

bool Same(const Vector3f& a, const Vector3f& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

/// The document's camera the view looks through: the drawn model's camera
/// `active`, found again by its name among the ones its file holds.
u32 CameraNodeOf(const ViewerApp& app, const edit::EditSession& session) {
    const PlaybackController& playback = app.Playback();
    const std::optional<i32> active = playback.ActiveCameraPreset();
    const std::vector<CameraPreset>& presets = playback.CameraPresets();
    const wem::NodeTree* tree = session.Nodes();
    if (!tree || !active || *active < 0 || *active >= static_cast<i32>(presets.size()))
        return wem::kInvalidNode;
    const std::string& name = presets[static_cast<usize>(*active)].name;
    // In the export's order, which is the drawn model's, unless an edit since
    // moved them.
    const std::vector<u32> cameras = edit::CameraNodes(*tree, session.DrawnProfile());
    const usize index = static_cast<usize>(*active);
    if (index < cameras.size() && tree->nodes[cameras[index]].name == name)
        return cameras[index];
    for (const u32 node : cameras)
        if (tree->nodes[node].name == name)
            return node;
    return wem::kInvalidNode;
}

/// What the gizmo says for the same refusal, of the track @p channel.
std::string RefusalText(const wem::Document& document, const edit::KeyGate& gate, wem::Channel channel) {
    const char* word = i18n::tr(channel == wem::Channel::Target     ? "track.target"
                                : channel == wem::Channel::Rotation ? "timeline.channel.rotation"
                                                                    : "timeline.channel.translation");
    char line[320];
    switch (gate.refusal) {
    case edit::KeyRefusal::None:
        return {};
    case edit::KeyRefusal::NoAnimation:
        return i18n::tr("timeline.refused.no_animation");
    case edit::KeyRefusal::Camera:
        return i18n::tr("timeline.refused.camera");
    case edit::KeyRefusal::OnGlobalLoop:
        i18n::Format(line, sizeof(line), "timeline.refused.global", word,
                     gate.loop < document.clips.size() ? document.clips[gate.loop].name.c_str()
                                                       : "");
        return line;
    case edit::KeyRefusal::OnAnimations:
        std::snprintf(line, sizeof(line), i18n::tr("timeline.refused.sequence"), word);
        return line;
    }
    return {};
}

} // namespace

struct AutoCamera::Move {
    edit::CameraGesture gesture;
    /// Where the camera is now: what the mouse moved, else the press's.
    edit::CameraPose to;
};

AutoCamera::AutoCamera(UiContext& ctx, const ExportWindow& exportWindow) : ctx_(ctx), exportWindow_(exportWindow) {}

AutoCamera::~AutoCamera() = default;

const char* AutoCamera::Blocked(const ViewerApp& app) {
    const PlaybackController& playback = app.Playback();
    const std::optional<i32> active = playback.ActiveCameraPreset();
    if (!active || *active < 0 || *active >= static_cast<i32>(playback.CameraPresets().size()))
        return "viewport.view.auto_camera.free";
    // The games' cameras: Warcraft III's aimed at a target, StarCraft's down
    // their own node, which a move keys as a gizmo keys a bone.
    const edit::EditSession* session = app.Edit().Session();
    if (!session || !(wem::IsWc3(session->DrawnProfile()) || wem::IsStarCraft(session->DrawnProfile())))
        return "viewport.view.auto_camera.blocked";
    return nullptr;
}

bool AutoCamera::On(const ViewerApp& app) {
    return app.Views().autoCamera && app.Edit().ActiveWorkspace() == Workspace::Animations && !Blocked(app);
}

void AutoCamera::Build() {
    ViewerApp& app = ctx_.app;
    PlaybackController& playback = app.Playback();
    edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = playback.FocusActor();
    steering_ = false;
    refusal_.clear();
    playback.SetCameraPoseHeld(false);
    // Undone, journalled by a command, or left in another tab: not this
    // frame's to carry on.
    if (move_ && (!session || session->HostToken() != move_.get()))
        Settle();
    // While the timeline plays, the model's own animation poses the camera,
    // and so it does for the export's preview and its recording, which builds
    // this frame for every frame it captures.
    const bool played = app.Edit().TimelinePlaying() || exportWindow_.IsOpen() || app.Capture().IsRunning();
    const u32 node =
        On(app) && session && actor && !played ? CameraNodeOf(app, *session) : wem::kInvalidNode;
    if (node == wem::kInvalidNode) {
        Settle();
        placed_ = false;
        Follow();
        return;
    }
    const edit::TimelineState& timeline = session->Timeline();
    // A move keyed at another moment, or on another camera, is that one's.
    if (move_ && (move_->gesture.drag.clip != timeline.clip || move_->gesture.ms != timeline.ms ||
                  move_->gesture.node != node))
        Settle();

    const u32 model = session->ModelIndex();
    const edit::PoseTime when = app.Edit().PlayheadTime();
    wem::Channel refused = wem::Channel::Translation;
    const edit::KeyGate gate = edit::CanKeyCameraPose(session->Document(), model, timeline.clip, node, &refused);
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    const edit::CameraConvention convention = edit::CameraConventionOf(session->DrawnProfile());
    const bool aims = convention.aimsAtTarget;

    // What the mouse moved the stand-in by since it was put down.
    bool moved = false;
    if (gate.ok() && placed_ && placedNode_ == node) {
        const Vector3f eye = rig_.GetOrbitSource();
        const Vector3f target = rig_.GetTarget();
        const bool eyeMoved = !Same(eye, placedEye_);
        const bool targetMoved = !Same(target, placedTarget_);
        if ((eyeMoved || targetMoved) && !move_)
            Open(*session, node, when);
        if ((eyeMoved || targetMoved) && move_) {
            // What it did not move stays exactly where the document has it, so
            // an orbit keys the Position alone. One aimed by its node has no
            // target to keep: it takes the stand-in's whole pose, whose pivot
            // is read off the camera anew each frame.
            const Matrix44f toDocument = Matrix44f::inverse(toRender);
            if (eyeMoved || !aims)
                move_->to.eye = ::whiteout::transform_point(eye, toDocument);
            if (targetMoved || !aims)
                move_->to.target = ::whiteout::transform_point(target, toDocument);
            if (!aims)
                move_->to = edit::Relooked(move_->to, move_->to.eye, move_->to.target);
            edit::TrackCameraGesture(session->Document(), model, move_->gesture, move_->to);
            session->MarkWritten();
            moved = true;
        }
    }
    if (move_) {
        const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right) ||
                          ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        buttoned_ = buttoned_ || held;
        idle_ = moved ? 0.0f : idle_ + ImGui::GetIO().DeltaTime;
        if (!held && (buttoned_ || idle_ >= kWheelSettle))
            Settle();
    }

    // The view as the document has the camera now, keys just written and all.
    PoseView(*session, node, when, toRender);
    renderer::Camera& view = app.Service().Scene().Camera();
    const Vector3f eye = view.GetSource();
    const Vector3f target = view.GetTarget();

    if (!gate.ok()) {
        refusal_ = RefusalText(session->Document(), gate, refused);
        placed_ = false;
        DrawRefusal();
        return;
    }
    // The stand-in where the camera is, through the view's lens, for the next
    // frame's mouse. Its limits are widened to the camera, which may stand
    // nearer its target or further from it than the free orbit may.
    const f32 distance = (eye - target).length();
    rig_ = view;
    rig_.SetOrbitalMode();
    rig_.SetOrthographic(false);
    rig_.SetMaxDistance(std::max(view.GetMaxDistance(), 4.0f * distance));
    rig_.SetMinDistance(std::min(view.GetMinDistance(), distance));
    rig_.SetOrbitFromPose(eye, target);
    placedEye_ = rig_.GetOrbitSource();
    placedTarget_ = rig_.GetTarget();
    placedNode_ = node;
    placed_ = true;
    steering_ = true;
}

void AutoCamera::PoseView(const edit::EditSession& session, u32 node, const edit::PoseTime& when,
                          const Matrix44f& toRender) {
    ViewerApp& app = ctx_.app;
    const u32 model = session.ModelIndex();
    const edit::CameraConvention convention = edit::CameraConventionOf(session.DrawnProfile());
    const edit::CameraPose pose = edit::CameraPoseAt(session.Document(), model, node, when);
    const Vector3f eye = ::whiteout::transform_point(pose.eye, toRender);
    const Vector3f target = ::whiteout::transform_point(pose.target, toRender);
    const wem::Node& camera = session.Document().models[model].nodes.nodes[node];
    renderer::Camera& view = app.Service().Scene().Camera();
    if (convention.aimsAtTarget) {
        view.SetDirectPose(eye, target, io::CameraViewRoll(camera.name, eye, target, pose.roll));
    } else {
        view.SetDirectPose(eye, target, pose.roll);
        // Through its own lens, keyed and measured as the game measures it,
        // across the view's frame.
        const auto* lens = std::get_if<wem::CameraPayload>(&camera.payload);
        const ui::Rect frame = ui::ViewportRect(app);
        const f32 high = frame.max.y - frame.min.y;
        if (lens && pose.fov > 0.0f && high > 0.0f)
            view.SetFovVertical(edit::VerticalFovOf(convention, *lens, pose.fov, (frame.max.x - frame.min.x) / high));
    }
    app.Playback().SetCameraPoseHeld(true);
}

void AutoCamera::Follow() {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    // Where the timeline poses the model; elsewhere it stands at rest, as the
    // drawn camera does.
    if (!session || !actor || app.Edit().ActiveWorkspace() != Workspace::Animations ||
        edit::CameraConventionOf(session->DrawnProfile()).aimsAtTarget)
        return;
    const u32 node = CameraNodeOf(app, *session);
    if (node == wem::kInvalidNode)
        return;
    PoseView(*session, node, app.Edit().PlayheadTime(),
             edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space));
}

void AutoCamera::Open(edit::EditSession& session, u32 node, const edit::PoseTime& when) {
    // Whatever else was open is journalled first, so this opens on what it left.
    session.Settle();
    const edit::TimelineState& timeline = session.Timeline();
    auto move = std::make_shared<Move>();
    move->gesture = edit::BeginCameraGesture(session.Document(), session.ModelIndex(), timeline.clip, node,
                                             timeline.ms, when, timeline.container);
    if (!move->gesture.open())
        return;
    move->to = move->gesture.from;
    session.MarkWritten();
    edit::EditSession::HostGesture host;
    host.apply = [move](edit::EditSession& s) {
        if (edit::AnimEdit edit = edit::EndCameraGesture(s.Document(), s.ModelIndex(), move->gesture); !edit.empty())
            s.Commit(std::move(edit));
        s.MarkWritten();
    };
    host.cancel = [move](edit::EditSession& s) {
        edit::CancelCameraGesture(s.Document(), s.ModelIndex(), move->gesture);
        s.MarkWritten();
    };
    host.token = move.get();
    session.BeginHostGesture(std::move(host));
    move_ = std::move(move);
    buttoned_ = false;
    idle_ = 0.0f;
}

void AutoCamera::Settle() {
    if (!move_)
        return;
    DocumentManager& documents = ctx_.app.Documents();
    for (i32 i = 0; i < documents.Count(); ++i)
        if (Document* document = documents.At(i);
            document && document->state.edit && document->state.edit->HostToken() == move_.get()) {
            document->state.edit->ApplyHost();
            break;
        }
    move_.reset();
    buttoned_ = false;
    idle_ = 0.0f;
}

void AutoCamera::DrawRefusal() const {
    if (refusal_.empty())
        return;
    // Under the viewport bar, whose View plate names the camera.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    const f32 dpi = ImGuiDpiScale();
    const ImVec2 at(view.min.x + ui::kViewportLabelInset + 4.0f * dpi,
                    view.min.y + ui::kViewportLabelInset + ImGui::GetFrameHeight() + 8.0f * dpi);
    const f32 wrap = std::clamp(view.max.x - at.x - 16.0f * dpi, 80.0f * dpi, 460.0f * dpi);
    const ImVec2 size = ui::MeasureWrapped(refusal_.c_str(), wrap);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(at.x - 4.0f * dpi, at.y - 2.0f * dpi),
                      ImVec2(at.x + size.x + 4.0f * dpi, at.y + size.y + 2.0f * dpi), kHintPlate, 3.0f * dpi);
    ui::AddWrappedText(dl, at, kRefused, refusal_.c_str(), wrap);
}

} // namespace whiteout::flakes

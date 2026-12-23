#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/portrait.h"
#include "edit/scene_edits.h"
#include "edit/sc2_units.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/dnc/dnc_catalog.h"
#include "renderer/dnc/dnc_service.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "ui/mouse_setup.h"
#include "ui/ui_layout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

constexpr f32 kPi = 3.14159265f;
/// Radians a pixel of a right drag turns the camera: half the free orbit's,
/// since a portrait is framed to the pixel.
constexpr f32 kOrbitPerPixel = 0.01f;
/// A wheel notch walks the camera a tenth of the way in, or zooms the lens 5%.
constexpr f32 kDollyPerNotch = 0.9f;
constexpr f32 kZoomPerNotch = 0.95f;
/// How long the wheel rests before its moves are journalled as one.
constexpr f32 kWheelSettle = 0.35f;
constexpr f32 kMinFov = 1.0f * kPi / 180.0f;
constexpr f32 kMaxFov = 170.0f * kPi / 180.0f;

bool InPortrait(const DocumentState& state) {
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
           state.workshop->tool == WorkshopState::Tool::Portrait;
}

bool Warcraft(wem::ProfileId profile) {
    return wem::IsWc3(profile);
}

DocumentState* StateOfScene(ViewerApp& app, u32 scene) {
    for (i32 i = 0; i < app.Documents().Count(); ++i)
        if (Document* document = app.Documents().At(i); document && document->scene == scene)
            return &document->state;
    return nullptr;
}

/// The length a document unit is on screen: the actor's scale.
f32 RenderScale(const Matrix44f& toRender) {
    return ::whiteout::transform_normal(Vector3f{1, 0, 0}, toRender).length();
}

/// Where @p ray meets the plane through @p point facing @p normal.
std::optional<Vector3f> OnPlane(const Vector3f& origin, const Vector3f& direction, const Vector3f& point,
                                const Vector3f& normal) {
    const f32 along = direction.dot(normal);
    if (std::abs(along) < 1e-6f)
        return std::nullopt;
    return origin + direction * ((point - origin).dot(normal) / along);
}

} // namespace

PortraitOverlay::PortraitOverlay(UiContext& ctx) : ctx_(ctx) {}

u32 PortraitOverlay::CameraOf(const wem::NodeTree& tree, const WorkshopState& ws, wem::ProfileId profile) {
    const std::vector<u32> cameras = edit::CameraNodes(tree, profile);
    if (!ws.portraitCameraName.empty())
        for (const u32 node : cameras)
            if (tree.nodes[node].name == ws.portraitCameraName)
                return node;
    return cameras.empty() ? wem::kInvalidNode : cameras.front();
}

bool PortraitOverlay::HasCamera(ViewerApp& app) {
    edit::EditSession* session = app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    return tree && CameraOf(*tree, app.Edit().Workshop(), session->DrawnProfile()) != wem::kInvalidNode;
}

const wem::Node& PortraitOverlay::ShownCamera(const wem::NodeTree& tree, const WorkshopState& ws, u32 camera) {
    if (ws.portraitLive)
        return *ws.portraitLive;
    if (ws.portraitPending && ws.portraitPendingNode == camera)
        return *ws.portraitPending;
    return tree.nodes[camera];
}

bool PortraitOverlay::CommitCamera(ViewerApp& app, u32 node, wem::Node value) {
    edit::EditSession* session = app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree || node >= tree->size())
        return false;
    WorkshopState& ws = app.Edit().Workshop();
    // The open move is in @p value already, which was made on it.
    if (ws.portraitPendingNode == node)
        ws.portraitPending.reset();
    const std::string was = tree->nodes[node].name;
    const bool done = session->Commit(edit::SetCamera(*tree, node, std::move(value)));
    // The camera picked by name stays picked under its new one.
    if (done && ws.portraitCameraName == was)
        ws.portraitCameraName = tree->nodes[node].name;
    return done;
}

void PortraitOverlay::CommitPending(ViewerApp& app) {
    edit::EditSession* session = app.Edit().Session();
    WorkshopState& ws = app.Edit().Workshop();
    if (!ws.portraitPending)
        return;
    wem::Node value = std::move(*ws.portraitPending);
    ws.portraitPending.reset();
    // Made on a document an undo has since changed: not a move of this one.
    if (session && session->Revision() == ws.portraitPendingRevision)
        CommitCamera(app, ws.portraitPendingNode, std::move(value));
}

void PortraitOverlay::NewCamera(ViewerApp& app) {
    edit::EditSession* session = app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree)
        return;
    CommitPending(app);
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    wem::Node node = edit::NewPortraitCamera(document.models[model], document.space, session->DrawnProfile());
    if (!std::holds_alternative<wem::CameraPayload>(node.payload))
        return;
    const std::string name = node.name;
    if (edit::CameraNodes(*tree, session->DrawnProfile()).empty()) {
        edit::NodeAddEdit add = edit::AddNode(*tree, std::move(node));
        if (add.empty())
            return;
        session->Commit(std::move(add));
    } else {
        // The game looks through the first camera, so a new portrait camera
        // goes first: added and swapped into that place as one step.
        edit::SceneImageEdit step;
        step.before = std::make_shared<const wem::Document>(document);
        wem::Document after = document;
        const edit::NodeAddEdit add = edit::AddNode(after.models[model].nodes, std::move(node));
        if (add.empty())
            return;
        edit::MakePortraitCamera(after, model, add.node, session->DrawnProfile());
        step.after = std::make_shared<const wem::Document>(std::move(after));
        step.model = model;
        step.renumbersNodes = true;
        document = *step.after;
        session->Commit(std::move(step));
    }
    WorkshopState& ws = app.Edit().Workshop();
    ws.portraitCameraName = name;
    ws.portraitStatus.Clear();
    // The drawn model lists the camera, and so animates it, once rebuilt.
    app.Edit().SyncIfStale();
}

void PortraitOverlay::FrameSubject(ViewerApp& app) {
    edit::EditSession* session = app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree)
        return;
    const u32 camera = CameraOf(*tree, app.Edit().Workshop(), session->DrawnProfile());
    if (camera == wem::kInvalidNode) {
        app.Edit().Workshop().portraitStatus.Refuse(i18n::tr("portrait.frame.none"));
        return;
    }
    if (!edit::PlaceableCamera(*tree, camera))
        return;
    const wem::Document& document = session->Document();
    const wem::Model& model = document.models[session->ModelIndex()];
    const wem::Node& node = ShownCamera(*tree, app.Edit().Workshop(), camera);
    const auto* payload = std::get_if<wem::CameraPayload>(&node.payload);
    if (!payload)
        return;
    // The default shot's distance, along the line the camera looks now.
    const wem::ProfileId profile = session->DrawnProfile();
    const bool starcraft = wem::IsStarCraft(profile);
    const edit::PortraitShot shot =
        edit::DefaultPortraitShot(model, document.space, payload->fov,
                                  starcraft ? edit::FrameVerticalFov(profile, *payload, payload->fov) : 0.0f,
                                  starcraft ? edit::kArtToolsUnit : 1.0f);
    const edit::CameraAim aim = edit::AimOf(node, profile, edit::PortraitLookPoint(model));
    Vector3f back = aim.eye - aim.target;
    const f32 length = back.length();
    back = length > 1e-6f ? back * (1.0f / length) : edit::FrontOf(document.space);
    edit::CameraAim framed = aim;
    framed.target = shot.aim.target;
    framed.eye = shot.aim.target + back * (shot.aim.eye - shot.aim.target).length();
    CommitCamera(app, camera, edit::Aimed(node, framed, profile));
}

PortraitOverlay::Frame PortraitOverlay::FrameRect(f32 aspect) const {
    // Centred on the view, where the projection's axis is, and as large as
    // fits the part of it no panel covers.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 centre(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f);
    const ui::Rect open = ui::ViewportRect(ctx_.app);
    const f32 margin = 28.0f * ImGuiDpiScale();
    f32 halfW = std::min(centre.x - open.min.x, open.max.x - centre.x) - margin;
    f32 halfH = std::min(centre.y - open.min.y, open.max.y - centre.y) - margin;
    if (halfW < 40.0f || halfH < 40.0f) {
        halfH = vp->Size.y * 0.3f;
        halfW = halfH * aspect;
    }
    if (halfW > halfH * aspect)
        halfW = halfH * aspect;
    else
        halfH = halfW / aspect;
    Frame frame;
    frame.min = ImVec2(centre.x - halfW, centre.y - halfH);
    frame.max = ImVec2(centre.x + halfW, centre.y + halfH);
    frame.share = vp->Size.y > 1.0f ? 2.0f * halfH / vp->Size.y : 1.0f;
    return frame;
}

void PortraitOverlay::Build() {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    const u32 scene = app.Documents().ActiveScene();
    const bool shown = InPortrait(state) && session && actor;
    if (held_ && (!shown || held_->scene != scene))
        End();
    wantsMouse_ = false;
    driving_ = false;
    if (!shown)
        return;
    const wem::ProfileId profile = session->DrawnProfile();
    if (!held_)
        Begin(scene, profile);

    WorkshopState& ws = *state.workshop;
    HoldLighting(ws.portraitLighting, Warcraft(profile));
    const edit::PortraitFrame game = edit::PortraitFrameOf(profile);

    const wem::Document& document = session->Document();
    const wem::NodeTree& tree = document.models[session->ModelIndex()].nodes;
    const std::vector<u32> cameras = edit::CameraNodes(tree, session->DrawnProfile());
    const u32 camera = CameraOf(tree, ws, session->DrawnProfile());
    // A move made on another camera, or on a document changed under it since
    // (an undo, a redo): not this camera's to journal.
    if (ws.portraitPending && (ws.portraitPendingNode != camera || session->Revision() != ws.portraitPendingRevision)) {
        ws.portraitPending.reset();
        drag_ = Drag::None;
    }
    const Frame frame = FrameRect(game.Aspect());
    renderer::Camera& view = app.Service().Scene().Camera();
    if (camera == wem::kInvalidNode) {
        // Nothing to look through (the last camera undone): the free camera,
        // framed as a portrait would be.
        if (state.camera.locked && held_->drove) {
            state.camera.locked = false;
            view.SetOrbitFromPose(view.GetSource(), view.GetTarget());
            view.SetOrbitalMode();
            view.SetFovDiagonal(renderer::Camera::kDefaultFovDiagonal);
        }
        Draw(frame, game, false, false, nullptr);
        return;
    }

    // The view is the camera's, and nothing else may move it: no preset, no
    // orbit, the animator stood down.
    state.camera.active.reset();
    state.camera.locked = true;
    held_->drove = true;
    driving_ = true;

    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space);
    const wem::Node& node = ShownCamera(tree, ws, camera);
    const auto* lens = std::get_if<wem::CameraPayload>(&node.payload);
    const edit::CameraAim rest = edit::AimOf(edit::InModel(tree, camera, node), profile,
                                             edit::PortraitLookPoint(document.models[session->ModelIndex()]));
    Vector3f eye = ::whiteout::transform_point(rest.eye, toRender);
    Vector3f target = ::whiteout::transform_point(rest.target, toRender);
    f32 roll = rest.roll;
    // The animation as the drawn model plays it, moved with the rest pose, so
    // an edit shows before the rebuild lands. A StarCraft camera is framed at
    // rest: the drawn `.m3` plays none of its camera.
    if (const auto sample = Warcraft(profile) ? app.Playback().SampleCamera(tree.nodes[camera].name) : std::nullopt) {
        eye = eye + (sample->eye - sample->restEye);
        target = target + (sample->target - sample->restTarget);
        roll = sample->roll;
    }
    const f32 scale = RenderScale(toRender);
    view.SetDirectPose(eye, target, roll);
    const wem::CameraPayload shownLens = lens ? *lens : wem::CameraPayload{};
    view.SetFovVertical(edit::ViewVerticalFov(
        edit::FrameVerticalFov(profile, shownLens, lens ? lens->fov : 0.7854f), frame.share));
    if (lens && lens->nearClip > 0.0f && lens->farClip > lens->nearClip)
        view.SetClip(lens->nearClip * scale, lens->farClip * scale);
    // The console portrait has no depth of field.
    view.ClearDepthOfField();

    if (edit::PlaceableCamera(tree, camera))
        Navigate(*session, ws, camera);
    // Said in the view, where the eye is while framing: the game will not
    // show what this camera sees.
    char warning[192] = {};
    if (!cameras.empty() && camera != cameras.front())
        std::snprintf(warning, sizeof(warning), i18n::tr("portrait.frame.not_first"),
                      tree.nodes[cameras.front()].name.c_str());
    Draw(frame, game, true, edit::PlaceableCamera(tree, camera), warning[0] != '\0' ? warning : nullptr);
}

void PortraitOverlay::Navigate(edit::EditSession& session, WorkshopState& ws, u32 camera) {
    ViewerApp& app = ctx_.app;
    ImGuiIO& io = ImGui::GetIO();
    const bool blocked = io.WantCaptureMouse;
    const model::Actor* actor = app.Playback().FocusActor();
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[session.ModelIndex()].nodes;
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space);
    const Matrix44f toDocument = Matrix44f::inverse(toRender);

    if (drag_ == Drag::None && !blocked) {
        for (const ImGuiMouseButton button :
             {ImGuiMouseButton_Right, ImGuiMouseButton_Left, ImGuiMouseButton_Middle}) {
            if (!ImGui::IsMouseClicked(button))
                continue;
            // The wheel's move is a step of its own: a drag taken back leaves it.
            CommitPending(app);
            drag_ = button == ImGuiMouseButton_Right ? Drag::Orbit : Drag::Pan;
            dragButton_ = button;
            break;
        }
    }
    // Esc puts a camera in hand back where the drag took it up.
    if (drag_ != Drag::None && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        drag_ = Drag::None;
        ws.portraitPending.reset();
        return;
    }
    const bool dragging = drag_ != Drag::None && ImGui::IsMouseDown(dragButton_);
    const bool wheel = !blocked && drag_ == Drag::None && io.MouseWheel != 0.0f;
    wantsMouse_ = !blocked || drag_ != Drag::None;

    if (dragging || wheel) {
        if (!ws.portraitPending) {
            ws.portraitPending = tree.nodes[camera];
            ws.portraitPendingNode = camera;
            ws.portraitPendingRevision = session.Revision();
        }
        wem::Node& pending = *ws.portraitPending;
        // The view's pose, which is what the pointer moves; the rest pose
        // follows by the same amount, animation and all.
        const renderer::Camera& view = app.Service().Scene().Camera();
        edit::CameraAim seen{view.GetSource(), view.GetTarget()};
        edit::CameraAim moved = seen;
        auto* lens = std::get_if<wem::CameraPayload>(&pending.payload);
        if (dragging && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
            if (drag_ == Drag::Orbit) {
                moved = edit::OrbitAim(seen, -io.MouseDelta.x * kOrbitPerPixel, io.MouseDelta.y * kOrbitPerPixel);
            } else {
                // What was under the pointer at the target's depth stays under it.
                const ImGuiViewport* vp = ImGui::GetMainViewport();
                const tools::CameraProjection projection = tools::MakeCameraProjection(view, vp->Pos, vp->Size);
                const ImVec2 was(io.MousePos.x - io.MouseDelta.x, io.MousePos.y - io.MouseDelta.y);
                Vector3f o0, d0, o1, d1;
                tools::ScreenToRay(projection, was, &o0, &d0);
                tools::ScreenToRay(projection, io.MousePos, &o1, &d1);
                const auto a = OnPlane(o0, d0, seen.target, projection.forward);
                const auto b = OnPlane(o1, d1, seen.target, projection.forward);
                if (a && b) {
                    moved.eye = seen.eye + (*a - *b);
                    moved.target = seen.target + (*a - *b);
                }
            }
        } else if (wheel && lens) {
            const f32 notches = mouse::ViewZoomReversed() ? -io.MouseWheel : io.MouseWheel;
            if (io.KeyShift)
                lens->fov = std::clamp(lens->fov * std::pow(kZoomPerNotch, notches), kMinFov, kMaxFov);
            else
                moved = edit::DollyAim(seen, std::pow(kDollyPerNotch, notches),
                                       std::max(lens->nearClip * RenderScale(toRender) * 2.0f, 1e-3f));
            wheelIdle_ = 0.0f;
        }
        const wem::ProfileId profile = session.DrawnProfile();
        edit::CameraAim aim =
            edit::AimOf(pending, profile, edit::PortraitLookPoint(document.models[session.ModelIndex()]));
        aim.eye = aim.eye + ::whiteout::transform_normal(moved.eye - seen.eye, toDocument);
        aim.target = aim.target + ::whiteout::transform_normal(moved.target - seen.target, toDocument);
        pending = edit::Aimed(std::move(pending), aim, profile);
    }

    if (drag_ != Drag::None && !ImGui::IsMouseDown(dragButton_)) {
        drag_ = Drag::None;
        wheelIdle_ = 0.0f;
        CommitPending(app);
    } else if (drag_ == Drag::None && ws.portraitPending) {
        wheelIdle_ += io.DeltaTime;
        if (wheelIdle_ >= kWheelSettle) {
            wheelIdle_ = 0.0f;
            CommitPending(app);
        }
    }
}

void PortraitOverlay::Draw(const Frame& frame, const edit::PortraitFrame& game, bool hasCamera, bool movable,
                           const char* warning) const {
    const WorkshopState& ws = ctx_.app.Edit().Workshop();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 lo = vp->Pos;
    const ImVec2 hi(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    // The target is sRGB, so the blend is linear: the slider is how dark the
    // mask LOOKS, which takes more coverage than that.
    const f32 masked = ctx_.app.OverlaysShown() ? std::clamp(ws.portraitMask, 0.0f, 1.0f) : 0.0f;
    const f32 dark = 1.0f - std::pow(1.0f - masked, 2.2f);
    const ImU32 mask = IM_COL32(0, 0, 0, static_cast<int>(dark * 255.0f));
    dl->AddRectFilled(lo, ImVec2(hi.x, frame.min.y), mask);
    dl->AddRectFilled(ImVec2(lo.x, frame.max.y), hi, mask);
    dl->AddRectFilled(ImVec2(lo.x, frame.min.y), ImVec2(frame.min.x, frame.max.y), mask);
    dl->AddRectFilled(ImVec2(frame.max.x, frame.min.y), ImVec2(hi.x, frame.max.y), mask);
    const f32 dpi = ImGuiDpiScale();
    dl->AddRect(frame.min, frame.max, IM_COL32(255, 255, 255, 200), 0.0f, 0, 1.5f * dpi);
    if (ws.portraitThirds && ctx_.app.OverlaysShown()) {
        const ImU32 line = IM_COL32(255, 255, 255, 70);
        for (const f32 t : {1.0f / 3.0f, 2.0f / 3.0f}) {
            const f32 x = frame.min.x + (frame.max.x - frame.min.x) * t;
            const f32 y = frame.min.y + (frame.max.y - frame.min.y) * t;
            dl->AddLine(ImVec2(x, frame.min.y), ImVec2(x, frame.max.y), line, dpi);
            dl->AddLine(ImVec2(frame.min.x, y), ImVec2(frame.max.x, y), line, dpi);
        }
    }

    // What the frame is, in the game's measures: Warcraft III's UI units, and
    // their pixels on a 1080-line screen (the UI is 0.6 units tall), or
    // StarCraft's layout pixels.
    char caption[160];
    if (game.scalesAngle)
        i18n::Format(caption, sizeof(caption), "portrait.frame.caption", game.width, game.height,
                     static_cast<int>(std::lround(game.width / 0.6f * 1080.0f)),
                     static_cast<int>(std::lround(game.height / 0.6f * 1080.0f)));
    else
        i18n::Format(caption, sizeof(caption), "portrait.frame.caption_layout",
                     static_cast<int>(game.width), static_cast<int>(game.height));
    const ImVec2 size = ImGui::CalcTextSize(caption);
    const ImVec2 at((frame.min.x + frame.max.x - size.x) * 0.5f, frame.max.y + 6.0f * dpi);
    dl->AddText(at, IM_COL32(255, 255, 255, 190), caption);
    // What the mouse does here, under it: nothing else says the view is the
    // camera's.
    if (movable) {
        const char* help = i18n::tr("portrait.navigate");
        const f32 wrap = std::max(frame.max.x - frame.min.x - 16.0f * dpi, 40.0f);
        const ImVec2 hs = ui::MeasureWrapped(help, wrap);
        const ImVec2 helpAt((frame.min.x + frame.max.x - hs.x) * 0.5f, at.y + size.y + 4.0f * dpi);
        dl->AddRectFilled(ImVec2(helpAt.x - 4.0f * dpi, helpAt.y - 2.0f * dpi),
                          ImVec2(helpAt.x + hs.x + 4.0f * dpi, helpAt.y + hs.y + 2.0f * dpi), IM_COL32(0, 0, 0, 150));
        ui::AddWrappedText(dl, helpAt, IM_COL32(255, 255, 255, 200), help, wrap);
    }
    if (!hasCamera || warning) {
        // Wrapped to the frame: a sentence is wider than a small portrait.
        const char* hint = warning ? warning : i18n::tr("portrait.frame.no_camera");
        const f32 wrap = std::max(frame.max.x - frame.min.x - 16.0f * dpi, 40.0f);
        const ImVec2 hs = ui::MeasureWrapped(hint, wrap);
        const ImVec2 hintAt((frame.min.x + frame.max.x - hs.x) * 0.5f, frame.min.y + 8.0f * dpi);
        dl->AddRectFilled(ImVec2(hintAt.x - 4.0f * dpi, hintAt.y - 2.0f * dpi),
                          ImVec2(hintAt.x + hs.x + 4.0f * dpi, hintAt.y + hs.y + 2.0f * dpi), IM_COL32(0, 0, 0, 150));
        ui::AddWrappedText(dl, hintAt,
                           warning ? IM_COL32(255, 190, 90, 255) : IM_COL32(255, 255, 255, 220),
                           hint, wrap);
    }
}

void PortraitOverlay::Begin(u32 scene, wem::ProfileId profile) {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    Hold held;
    held.scene = scene;
    held.camera = app.Service().Scene().Camera();
    held.preset = state.camera.active;
    held.locked = state.camera.locked;
    // The game plays its portrait on "Portrait", or "Stand" without one;
    // StarCraft's on "Stand".
    PlaybackController& playback = app.Playback();
    const i32 pick = edit::PortraitSequenceOf(playback.SequenceNames(), profile);
    held.sequence = playback.ActiveSequence();
    if (pick >= 0 && pick != held.sequence) {
        playback.SelectSequence(pick);
        held.picked = pick;
    }
    held_ = std::move(held);
}

void PortraitOverlay::End() {
    if (!held_)
        return;
    ViewerApp& app = ctx_.app;
    drag_ = Drag::None;
    wheelIdle_ = 0.0f;
    HoldLighting(false, true);
    // A closed tab took its scene, and everything held in it, with it.
    DocumentState* state = StateOfScene(app, held_->scene);
    // A move still open is journalled in the tab it was made in, which may no
    // longer be the active one.
    if (state && state->workshop->portraitPending) {
        WorkshopState& ws = *state->workshop;
        wem::NodeTree* tree = state->edit ? state->edit->Nodes() : nullptr;
        if (tree && state->edit->Revision() == ws.portraitPendingRevision)
            state->edit->Commit(edit::SetCamera(*tree, ws.portraitPendingNode, std::move(*ws.portraitPending)));
        ws.portraitPending.reset();
    }
    if (state) {
        // The view as it was before the viewfinder took it, preset and all.
        if (held_->drove) {
            app.Service().SceneAt(held_->scene).Camera() = held_->camera;
            const bool listed = held_->preset && *held_->preset < static_cast<i32>(state->camera.presets.size());
            state->camera.active = listed ? held_->preset : std::nullopt;
            state->camera.locked = listed && held_->locked;
        }
        if (held_->scene == app.Documents().ActiveScene() && held_->picked >= 0 &&
            app.Playback().ActiveSequence() == held_->picked)
            app.Playback().SelectSequence(held_->sequence);
    }
    held_.reset();
    driving_ = false;
    wantsMouse_ = false;
}

void PortraitOverlay::Release() {
    End();
}

void PortraitOverlay::HoldLighting(bool wanted, bool warcraft) {
    if (!held_ || held_->lit == wanted)
        return;
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    renderer::RenderSettings& settings = service.Settings();
    const u32 active = app.Documents().ActiveScene();
    const bool here = StateOfScene(app, held_->scene) != nullptr;
    if (here)
        service.SetActiveScene(held_->scene);
    namespace dnc = renderer::dnc;
    dnc::DncService* rig = here ? service.GetDncService() : nullptr;
    if (wanted) {
        held_->lighting = settings.GetLightingMode();
        held_->ibl = settings.GetIblMode();
        held_->litMode = warcraft ? LightingMode::InGame : LightingMode::Glue;
        if (rig && warcraft) {
            // The portrait's rig from the layer the user's rig is pinned to.
            held_->dnc = rig->UnitMdlPath();
            held_->dncHeld = dnc::DncPathForVariant(dnc::DncService::kDefaultPortraitMdl,
                                                    dnc::DncVariantOf(held_->dnc));
            rig->SetUnitMdl(held_->dncHeld);
        }
        settings.SetLightingMode(held_->litMode);
        if (warcraft && held_->ibl != IblMode::Portrait)
            settings.SetIblMode(IblMode::Portrait);
    } else {
        // Only what is still the tool's: a setting the user changed meanwhile
        // is theirs.
        if (rig && !held_->dncHeld.empty() && rig->UnitMdlPath() == held_->dncHeld)
            rig->SetUnitMdl(held_->dnc);
        if (settings.GetLightingMode() == held_->litMode)
            settings.SetLightingMode(held_->lighting);
        if (held_->litMode == LightingMode::InGame && held_->ibl != IblMode::Portrait &&
            settings.GetIblMode() == IblMode::Portrait)
            settings.SetIblMode(held_->ibl);
        held_->dncHeld.clear();
    }
    held_->lit = wanted;
    if (here)
        service.SetActiveScene(active);
}

HeldSettings PortraitOverlay::Held() const {
    // What closing the tool would give back: only what is still the tool's.
    HeldSettings out;
    if (!held_ || !held_->lit)
        return out;
    renderer::RenderService& service = ctx_.app.Service();
    if (service.Settings().GetLightingMode() == held_->litMode)
        out.lighting = held_->lighting;
    if (held_->litMode == LightingMode::InGame && held_->ibl != IblMode::Portrait &&
        service.Settings().GetIblMode() == IblMode::Portrait)
        out.ibl = held_->ibl;
    const renderer::dnc::DncService* rig = service.GetDncService();
    if (rig && !held_->dncHeld.empty() && rig->UnitMdlPath() == held_->dncHeld)
        out.dncModel = held_->dnc;
    return out;
}

} // namespace whiteout::flakes

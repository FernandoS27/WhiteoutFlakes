#include "ui/workspaces/physics/physics_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_selection.h"
#include "edit/node_edits.h"
#include "edit/node_shapes.h"
#include "edit/physics_cloth.h"
#include "edit/physics_forces.h"
#include "edit/physics_modes.h"
#include "edit/physics_tune.h"
#include "edit/physics_wire.h"
#include "edit/select_combine.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "export/pose_stage_physics.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/ui_context.h"
#include "ui/hotkeys.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/wheel_popup.h"
#include "ui/widgets.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/physics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;

/// The handles and the gizmo are Rig's and Cloth's
/// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
bool HandlesInMode(const edit::EditSession& session) {
    const edit::PhysicsMode mode = session.PhysicsView().mode;
    return mode == edit::PhysicsMode::Rig || mode == edit::PhysicsMode::Cloth;
}
namespace model = renderer::model;
using Kind = edit::PhysicsPick::Kind;

constexpr u32 Rgba(u32 r, u32 g, u32 b) {
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

// What each record is drawn in until a state repaints it: the wireframe's
// own colours (edit/physics_wire), which the agent's renders draw in too.
using edit::wire::kAxisX;
using edit::wire::kAxisY;
using edit::wire::kAxisZ;
using edit::wire::kCage;
using edit::wire::kCollider;
using edit::wire::kDynamic;
using edit::wire::kField;
using edit::wire::kFieldIdle;
using edit::wire::kJoint;
using edit::wire::kKinematic;
using edit::wire::kLive;
using edit::wire::kPast;
using edit::wire::kRemoved;
using edit::wire::kStatic;
using edit::wire::kWorld;
constexpr ImU32 kPinned = IM_COL32(235, 70, 60, 255);
constexpr ImU32 kFree = IM_COL32(240, 240, 240, 220);

constexpr f32 kPi = 3.14159265f;
constexpr f32 kDegrees = 180.0f / kPi;
/// Snowball's cone clamp, 10 and 170 degrees, and the slack a limit is read with.
constexpr f32 kLimitSlack = 0.035f;
constexpr u32 kCircleSteps = 20;
/// A joint's diamond, corner to corner (R§12.2), and how near it a pick lands.
constexpr f32 kDiamondPixels = 9.0f;
constexpr f32 kDiamondPick = 6.0f;
/// How near a bone's dot, and a limit handle, a pick lands.
constexpr f32 kDotPick = 7.0f;
/// Dots this near each other under the pointer stand on one spot.
constexpr f32 kSameSpot = 2.0f;
/// A second click this near the first cycles (R§5.2).
constexpr f32 kCyclePixels = 4.0f;

Vector4f Ink(u32 rgba) {
    const auto ch = [rgba](u32 shift) { return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f; };
    return Vector4f{ch(0), ch(8), ch(16), ch(24)};
}

/// The line pipeline does not blend: a line behind the mesh is a darker one.
u32 Dim(u32 rgba) {
    const auto ch = [rgba](u32 shift) { return (((rgba >> shift) & 0xFFu) * 2 / 5) << shift; };
    return ch(0) | ch(8) | ch(16) | (rgba & 0xFF000000u);
}

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// Two unit vectors square to @p axis and to each other.
std::pair<Vector3f, Vector3f> Square(const Vector3f& axis) {
    const Vector3f z = axis.length() > 1e-8f ? axis.normalized() : Vector3f{0, 0, 1};
    const Vector3f helper = std::abs(z.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f u = cross(helper, z).normalized();
    return {u, cross(z, u)};
}

/// A frame at @p origin whose +Z runs along @p along.
Matrix44f FrameAlong(const Vector3f& origin, const Vector3f& along) {
    const auto [u, v] = Square(along);
    const Vector3f z = along.length() > 1e-8f ? along.normalized() : Vector3f{0, 0, 1};
    Matrix44f m = Matrix44f::identity();
    const std::array<Vector3f, 4> rows{u, v, z, origin};
    for (int r = 0; r < 4; ++r) {
        m.data[r][0] = rows[r].x;
        m.data[r][1] = rows[r].y;
        m.data[r][2] = rows[r].z;
    }
    return m;
}

f32 ScaleOf(const Matrix44f& m) {
    return (Row(m, 0).length() + Row(m, 1).length() + Row(m, 2).length()) / 3.0f;
}

template <class Record>
Record* FindRecord(std::vector<Record>& records, u32 id) {
    const auto found = std::find_if(records.begin(), records.end(), [id](const Record& r) { return r.id == id; });
    return found == records.end() ? nullptr : &*found;
}

/// The model-space ends of a capsule shape on a node at @p frame.
std::pair<Vector3f, Vector3f> Ends(const wem::PhysicsShape& shape, const Matrix44f& frame) {
    const auto [a, b] = wem::CapsuleEnds(shape);
    return {transform_point(a, frame), transform_point(b, frame)};
}

/// A shape's middle, model space, on a node at @p node.
Vector3f MiddleOf(const wem::PhysicsShape& shape, const Matrix44f& node) {
    if (shape.kind == wem::PhysicsShapeKind::Capsule) {
        const auto [a, b] = Ends(shape, node);
        return (a + b) * 0.5f;
    }
    return Origin(shape.transform * node);
}

bool Hidden(const edit::PhysicsViewOptions& view, u32 id) {
    return std::find(view.hidden.begin(), view.hidden.end(), id) != view.hidden.end();
}

/// The cage of @p cloth where the Test has it, by vertex of @p mesh, or empty
/// when the Test has none.
std::vector<Vector3f> PosedCage(const wem::Mesh& mesh, const wem::Cloth& cloth, std::span<const ClothState> states) {
    for (const ClothState& state : states) {
        if (state.cloth != cloth.id || state.frames.size() != state.vertex.size())
            continue;
        const auto rest = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<Vector3f> out(rest.begin(), rest.end());
        for (usize k = 0; k < state.vertex.size(); ++k)
            if (state.vertex[k] < out.size())
                out[state.vertex[k]] = Origin(state.frames[k]);
        return out;
    }
    return {};
}

/// Whether @p p lies inside the polygon @p poly, by crossings.
bool InsidePolygon(std::span<const ImVec2> poly, ImVec2 p) {
    bool inside = false;
    for (usize i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const ImVec2 a = poly[i], b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            inside = !inside;
    }
    return inside;
}

} // namespace

PhysicsOverlay::PhysicsOverlay(UiContext& ctx, ElementOverlay& elements) : ctx_(ctx), faces_(ctx, elements) {}

bool PhysicsOverlay::Dragging() const {
    return moving_ || limiting_ || stroking_ || grabbing_ || drag_.Pressing();
}

void PhysicsOverlay::StartFrame(const edit::EditSession* session) {
    blocked_ = false;
    tookRightClick_ = false;
    points_ = pointsAsked_;
    pointsAsked_ = false;
    if ((session ? session->Serial() : 0) != sessionSerial_) {
        moving_ = stroking_ = limiting_ = false;
        drag_.Cancel();
        cycle_.clear();
        sessionSerial_ = session ? session->Serial() : 0;
    }
}

void PhysicsOverlay::StandDown() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    StartFrame(session);
    StandDown(session);
}

void PhysicsOverlay::StandDown(edit::EditSession* session) {
    // Nothing in flight outlives the workspace: a drag or a stroke not yet in
    // the journal is put back.
    if (session && moving_)
        edit::WritePhysics(session->Document(), movingBefore_, session->ModelIndex());
    if (session && stroking_)
        edit::WritePhysics(session->Document(), strokeBefore_, session->ModelIndex());
    if (grabbing_)
        ctx_.app.Edit().ReleasePhysics();
    if (session && limiting_)
        edit::WritePhysics(session->Document(), limitBefore_, session->ModelIndex());
    if (moving_)
        tools::ResetGizmo(tools::GizmoOwner::Physics);
    moving_ = stroking_ = grabbing_ = limiting_ = false;
    create_.Disarm();
    faces_.Cancel();
    if (session)
        session->PhysicsView().chooseFaces = false;
    ghosts_.clear();
    drag_.Cancel();
    handles_.clear();
    diamonds_.clear();
    nodeDots_.clear();
    cycle_.clear();
    wantsMouse_ = false;
    hovered_.reset();
    listHover_.reset();
}

void PhysicsOverlay::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    const bool blockedByHost = blocked_;
    StartFrame(session);
    const bool shown = state.mode == ViewerMode::Edit && state.workspace == Workspace::Physics && session && actor &&
                       session->ModelIndex() < session->Document().models.size();
    if (!shown) {
        StandDown(session);
        return;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    camera_ = tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    toRender_ = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);

    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::span<const Matrix44f> preview = app.Edit().PhysicsPreviewFrames();
    live_ = app.Edit().PhysicsPreviewLive() || app.Edit().PhysicsSimulating();
    frames_.resize(model.nodes.size());
    for (u32 n = 0; n < frames_.size(); ++n)
        frames_[n] = n < preview.size() ? preview[n] : edit::RestFrame(model.nodes, n);

    const ImGuiIO& io = ImGui::GetIO();
    const bool blocked = io.WantCaptureMouse || io.KeyAlt || blockedByHost;
    RefreshClouds(*session);
    Draw(*session);
    listHover_.reset();
    // The first to take the button has it: a brush, a pull, a step of the
    // Create tool under way; then the handles and the gizmo, as with no tool,
    // unless a dot the lit tool makes on is under the pointer (`DotTakes`);
    // then the Create tool where a click there makes, else the pick
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.2).
    bool taken = RunBrush(*session, blocked);
    taken = taken || RunGrab(*session, blocked);
    // While the Test plays a click on a body is the Test's, and the tools
    // wait until Home gives the click back (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    // §7.3).
    const bool testing = app.Edit().PhysicsPreviewPlaying();
    if (!taken && !testing && session->PhysicsView().chooseFaces) {
        // A bone named by Alt, or with *By bone* armed, before the faces' own
        // picks; the pins and hang line draw either way.
        hovered_.reset();
        const bool byBone = RunFacesByBone(*session, io.WantCaptureMouse || blockedByHost);
        const std::optional<edit::PhysicsPick> named = hovered_;
        RunChooseFaces(*session, blocked || byBone);
        hovered_ = named;
        return;
    }
    if (!taken && !testing && create_.Armed() && create_.Busy() && !create_.Holding()) {
        RunCreate(*session, blocked);
        return;
    }
    const bool dot = !testing && DotTakes(*session);
    taken = RunShapes(*session, blocked || taken || dot) || taken;
    taken = RunLimits(*session, blocked || taken || dot) || taken;
    taken = RunGizmo(*session, blocked || taken || dot) || taken;
    if (taken) {
        hovered_.reset();
        create_.ClearGhosts();
    } else if (!testing && RunClothCollide(*session, blocked)) {
        create_.ClearGhosts();
    } else if (testing || !create_.Armed() || !RunCreate(*session, blocked)) {
        if (testing)
            create_.ClearGhosts();
        RunPick(*session, blocked);
    }
    wantsMouse_ = !blocked && ImGui::IsMousePosValid();
}

void PhysicsOverlay::Line(const Vector3f& a, const Vector3f& b, u32 rgba) {
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const Vector3f ra = transform_point(a, toRender_), rb = transform_point(b, toRender_);
    overlay.AddLine(ra, rb, Ink(rgba));
    overlay.AddLine(ra, rb, Ink(Dim(rgba)), renderer::OverlayDepth::Behind);
}

edit::wire::Sink PhysicsOverlay::Sink() {
    return [this](const Vector3f& a, const Vector3f& b, u32 rgba) { Line(a, b, rgba); };
}

void PhysicsOverlay::DrawCapsule(const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba) {
    edit::wire::Capsule(Sink(), a, b, radius, rgba);
}

void PhysicsOverlay::DrawShape(const wem::PhysicsShape& shape, const Matrix44f& node, u32 rgba) {
    edit::wire::Shape(Sink(), shape, node, rgba);
}

void PhysicsOverlay::Arrow(const Vector3f& a, const Vector3f& b, u32 rgba) {
    edit::wire::Arrow(Sink(), a, b, rgba);
}

void PhysicsOverlay::DrawField(const wem::ForceFieldPayload& field, const Matrix44f& frame, u32 rgba) {
    edit::wire::Field(Sink(), field, frame, rgba);
}

void PhysicsOverlay::Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba,
                            f32 from, f32 to) {
    edit::wire::Circle(Sink(), centre, u, v, radius, rgba, from, to);
}

void PhysicsOverlay::Draw(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const edit::PhysicsSelection& picks = session.PhysicsPicks();
    // State repaints the thing, whole (EDIT_MODE_READABILITY_DESIGN.md §1).
    const auto ink = [&](const edit::PhysicsPick& pick, u32 base, bool alsoPicked = false) {
        // *Choose faces* dims the wire: the faces are what is picked then.
        if (view.chooseFaces)
            return Dim(base);
        const bool picked = alsoPicked || picks.Contains(pick),
                   hovered = (hovered_ && *hovered_ == pick) || (listHover_ && *listHover_ == pick);
        return picked && hovered ? edit::SelectedHoveredRgba()
               : picked          ? edit::SelectedRgba()
               : hovered         ? edit::HoveredRgba()
                                 : base;
    };
    const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };

    // Each body in its State's colour (R§12.1); an Inherit one in the
    // colour of what it inherits, as the driver resolves it; in Simulate,
    // its state at the playhead.
    const std::vector<u8> moving = BodyMoves(model.physics, model.nodes);
    const std::span<const wem::BodySwitch> switched =
        ctx_.app.Edit().PhysicsSimulating() ? ctx_.app.Edit().SimulateSwitches() : std::span<const wem::BodySwitch>{};
    // A picked ragdoll repaints its members, which the verbs take for it (R§5.5).
    std::vector<u32> rigged;
    for (const edit::PhysicsPick& pick : picks.items)
        if (const wem::PhysicsRig* rig = pick.kind == Kind::Rig ? model.physics.rig(pick.id) : nullptr)
            rigged.insert(rigged.end(), rig->bodies.begin(), rig->bodies.end());
    // A StarCraft II body no rig holds moves by its own switch: at rest, in
    // the colour of what it gives it (EDIT_MODE_SC2_PHYSICS_PLAN.md U1).
    const wem::Game game = wem::GameOf(session.Document().defaultProfile);
    std::vector<wem::BodySwitch> own;
    if (game == wem::Game::StarCraft)
        wem::PhysicsSwitches(session.Document(), session.ModelIndex(), wem::kInvalidIndex, 0.0f,
                             wem::SwitchScope::Clip, {}, own);
    for (const wem::PhysicsBody& body : model.physics.bodies) {
        if (Hidden(view, body.id))
            continue;
        const std::size_t index = static_cast<std::size_t>(&body - model.physics.bodies.data());
        u32 base = body.motion == wem::BodyMotion::Dynamic     ? kDynamic
                   : body.motion == wem::BodyMotion::Kinematic ? kKinematic
                                                               : kStatic;
        if (edit::BodyStateOf(body) == edit::BodyState::Inherit)
            base = moving[index] != 0 ? kDynamic : kKinematic;
        if (index < own.size() && base != kStatic && edit::SwitchesItself(model.physics, body, game))
            base = own[index].active ? kDynamic : kKinematic;
        if (index < switched.size() && base != kStatic)
            base = switched[index].active ? kDynamic : kKinematic;
        u32 rgba = ink({Kind::Body, body.id}, base, std::find(rigged.begin(), rigged.end(), body.id) != rigged.end());
        // In Cloth bodies are dim: its clicks are the cloths' and colliders',
        // and a body's only for *From bodies*, under the pointer (§6.4).
        if (view.mode == edit::PhysicsMode::Cloth && !(hovered_ && *hovered_ == edit::PhysicsPick{Kind::Body, body.id}))
            rgba = Dim(base);
        for (const wem::PhysicsShape& shape : body.shapes)
            DrawShape(shape, frameOf(body.node), rgba);
    }
    // What a click or a plan would make, dim, and what it would remove, in
    // the remove colour (R§12.5).
    const auto ghost = [&](const GhostShape& shape) {
        DrawShape(shape.shape, frameOf(shape.node), shape.removal ? kRemoved : Dim(kDynamic));
    };
    for (const GhostShape& shape : ghosts_)
        ghost(shape);
    for (const GhostShape& shape : create_.Ghosts())
        ghost(shape);

    handles_.clear();
    diamonds_.clear();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const edit::PhysicsPick* primary = picks.Primary();
    const bool overlays = ctx_.app.OverlaysShown();
    // In Rig a picked body's holder draws its range and handles with the
    // body's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.4): a knee set by
    // clicking the shin.
    u32 holderJoint = 0;
    if (primary != nullptr && primary->kind == Kind::Body && view.mode == edit::PhysicsMode::Rig)
        if (const std::vector<u32> above = edit::JointsAbove(model.physics, primary->id); !above.empty())
            holderJoint = above.front();
    if (view.showJoints && overlays) {
        const Matrix44f toDoc = Matrix44f::inverse(toRender_);
        const f32 docPerRender = transform_normal(Vector3f{1, 0, 0}, toDoc).length();
        for (const wem::PhysicsJoint& joint : model.physics.joints) {
            const wem::PhysicsBody* a = model.physics.body(joint.bodyA);
            const wem::PhysicsBody* b = model.physics.body(joint.bodyB);
            if (a == nullptr || b == nullptr || Hidden(view, joint.id))
                continue;
            const edit::PhysicsPick self{Kind::Joint, joint.id};
            const Matrix44f frame = joint.frameA * frameOf(a->node);
            const Vector3f at = Origin(frame);
            ImVec2 screen;
            if (tools::WorldToScreen(camera_, transform_point(at, toRender_), &screen))
                diamonds_.push_back({joint.id, screen});
            // A joint's range is drawn while it is picked, and for every joint
            // while the preview runs, where it shows the bone against it; the
            // rest are their diamonds (R§12.2).
            const bool focused = primary != nullptr && (*primary == self || joint.id == holderJoint);
            if (!focused && !picks.Contains(self) && !live_)
                continue;
            // Screen-sized: a joint has no size of its own. The primary is
            // drawn larger, for its handles.
            const f32 reach = docPerRender * tools::WorldSizeForPixels(camera_, transform_point(at, toRender_),
                                                                       (focused ? 60.0f : 36.0f) * ImGuiDpiScale());
            const Vector3f x = Row(frame, 0).normalized(), y = Row(frame, 1).normalized(),
                           z = Row(frame, 2).normalized();
            const u32 rgba = ink(self, kJoint);
            // Where B stands against the limits, while the preview moves it.
            const edit::JointPose now = edit::JointPoseOf(frame, joint.frameB * frameOf(b->node));
            const u32 live = edit::PastLimits(joint, now, kLimitSlack) ? kPast : kLive;
            if (focused && !live_)
                for (const edit::LimitHandleSpot& spot : edit::LimitHandleSpots(joint, frame, reach)) {
                    ImVec2 point;
                    if (tools::WorldToScreen(camera_, transform_point(spot.at, toRender_), &point))
                        handles_.push_back(Handle{static_cast<Handle::Limit>(spot.limit), joint.id, point});
                }
            const auto around = [&](f32 angle, f32 radius) {
                return at + (x * std::cos(angle) + y * std::sin(angle)) * radius;
            };
            // The range itself, as the agent's renders draw it (edit/physics_wire);
            // its handles and where the preview has the bone, here.
            edit::wire::JointRange(Sink(), joint, frame, reach, rgba);
            switch (joint.kind) {
            case wem::JointKind::ConeTwist: {
                const f32 twist = reach * 0.45f;
                if (live_) {
                    Line(at, at + now.axis * reach, live);
                    Line(at, around(now.twist, twist), live);
                }
                if (live_ && hovered_ && *hovered_ == self) {
                    char readout[96];
                    i18n::Format(readout, sizeof readout, "physics.readout.live",
                                 static_cast<double>(now.swing * kDegrees), static_cast<double>(now.twist * kDegrees));
                    ui::DrawPointerHint(ImGui::GetForegroundDrawList(), readout, ui::PointerWaiting());
                }
                break;
            }
            case wem::JointKind::Revolute: {
                const f32 arc = reach * 0.7f;
                if (live_)
                    Line(at, around(now.twist, arc), live);
                break;
            }
            default:
                break;
            }
            if (focused) {
                Line(at, at + z * (reach * 1.3f), kAxisZ);
                Line(at, at + x * (reach * 0.6f), kAxisX);
                Line(at, at + y * (reach * 0.6f), kAxisY);
            }
        }
    }

    for (const wem::ClothCollider& collider : model.physics.colliders) {
        if (Hidden(view, collider.id))
            continue;
        const Matrix44f frame =
            collider.transform * (collider.node < frames_.size() ? frameOf(collider.node) : Matrix44f::identity());
        edit::wire::Collider(Sink(), collider, frame, ink({Kind::Collider, collider.id}, kCollider));
    }

    // Each force field, its ring what picks it (R§25.3); the one the Create
    // tool would make, dim.
    fieldMarks_.clear();
    for (const u32 node : edit::ForceFieldsOf(model)) {
        const wem::ForceFieldPayload& field = *edit::ForceFieldOf(model, node);
        const Matrix44f frame = edit::ForceFrame(model, node, frames_);
        const bool pushes = field.affectsBodies && edit::PushesBodies(field.kind, field.volume);
        DrawField(field, frame, ink({Kind::Force, node}, pushes ? kField : kFieldIdle));
        ImVec2 at;
        if (tools::WorldToScreen(camera_, transform_point(Origin(frame), toRender_), &at))
            fieldMarks_.push_back({node, at});
    }
    if (const std::optional<PhysicsCreateTool::FieldGhost> made = create_.ForceGhost())
        DrawField(made->field, made->field.transform * frameOf(made->bone), Dim(kField));
    // The world's, while the test plays (R§25.4): the wind an arrow over the
    // model, screen-sized, and a blast its sphere.
    for (const WorldForce& force : ctx_.app.Edit().PhysicsWorldForces()) {
        if (!force.field.unbounded) {
            DrawField(force.field, force.frame, kWorld);
            continue;
        }
        const Vector3f o = Origin(force.frame), z = Row(force.frame, 2).normalized();
        const f32 reach = transform_normal(Vector3f{1, 0, 0}, Matrix44f::inverse(toRender_)).length() *
                          tools::WorldSizeForPixels(camera_, transform_point(o, toRender_), 60.0f * ImGuiDpiScale());
        const auto [u, v] = Square(z);
        for (const f32 k : {-1.0f, 0.0f, 1.0f})
            Arrow(o - z * reach + u * (reach * 0.4f * k), o + z * reach + u * (reach * 0.4f * k), kWorld);
    }

    const f32 dot = 2.5f * ImGuiDpiScale();
    // A dot on each bone with no body, which is how a bone with none is
    // picked; on every bone when only bones are picked (R§5.2), and on every
    // bone and helper while the points are bones (R§8.1).
    nodeDots_.clear();
    // In Cloth every bone has one while a click names a bone -- Faces' by
    // bone, Collide's *Fit on click* and *Draw* -- and none otherwise
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.4).
    const bool clothMode = view.mode == edit::PhysicsMode::Cloth;
    const bool clothBones =
        clothMode && ((view.chooseFaces && (view.byBone || ImGui::GetIO().KeyAlt)) ||
                      (view.clothStep == edit::ClothStep::Collide && (view.fitOnClick || create_.Armed())));
    const bool bones = clothMode ? clothBones : points_ || (view.filter & edit::kPickBones) != 0;
    const bool allDots = clothBones || points_ || view.filter == edit::kPickBones;
    // Under *Bone's vertices* a dot is where a click has vertices to fit: a
    // bone, or a classic model's helper, that moves some. A passenger's or a
    // bare helper's would only name its limb or start a drawing.
    const bool fits = FitsBoneVertices(session);
    for (u32 n = 0; bones && n < model.nodes.size() && n < frames_.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        const bool kind = fits ? (node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper) &&
                                     n < clouds_.size() && clouds_[n] != 0
                               : node.kind == wem::NodeKind::Bone || (points_ && node.kind == wem::NodeKind::Helper);
        ImVec2 at;
        if (node.removed || !kind || (!allDots && model.physics.firstBodyOn(n) != nullptr) ||
            !tools::WorldToScreen(camera_, transform_point(Origin(frames_[n]), toRender_), &at))
            continue;
        nodeDots_.push_back({n, at});
        const edit::PhysicsPick self{Kind::Bone, n};
        const bool picked = picks.Contains(self),
                   hovered = (hovered_ && *hovered_ == self) || (listHover_ && *listHover_ == self);
        // The inks are ImGui's packing too.
        const ImU32 colour = picked || hovered ? ink(self, 0) : IM_COL32(200, 200, 210, 160);
        dl->AddCircleFilled(at, picked || hovered ? dot * 1.6f : dot, colour, 10);
    }
    if (view.showCloth && overlays) {
        const std::span<const ClothState> states = ctx_.app.Edit().PhysicsClothStates();
        for (const wem::Cloth& cloth : model.physics.cloths) {
            if (cloth.cage.mesh >= model.meshes.size() || Hidden(view, cloth.id))
                continue;
            const wem::Mesh& mesh = model.meshes[cloth.cage.mesh];
            // Posed while the Test runs (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9.2):
            // each particle at its frame's origin.
            std::vector<Vector3f> posed = PosedCage(mesh, cloth, states);
            const std::span<const Vector3f> positions =
                posed.empty() ? mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)
                              : std::span<const Vector3f>(posed);
            const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
            edit::wire::Cage(Sink(), mesh, cloth, positions, ink({Kind::Cloth, cloth.id}, kCage));
            const std::vector<u8> cage = edit::CageVertices(model, cloth);
            for (u32 v = 0; v < cage.size() && v < positions.size(); ++v) {
                ImVec2 at;
                if (cage[v] == 0 || !tools::WorldToScreen(camera_, transform_point(positions[v], toRender_), &at))
                    continue;
                const bool free = v < movable.size() && movable[v] != 0;
                if (free)
                    dl->AddCircle(at, dot, kFree, 8, 1.0f);
                else
                    dl->AddCircleFilled(at, dot * 1.3f, kPinned, 8);
            }
        }
    }
    // A clip baked in full detail, as its keys play: each driver where it
    // stands, a square in the cloth's ink (§12).
    const edit::TimelineState& timeline = session.Timeline();
    if (view.showDrivers && overlays && view.mode == edit::PhysicsMode::Simulate && view.sim.showBaked &&
        edit::IsModelClip(session.Document(), session.ModelIndex(), timeline.clip)) {
        wem::Pose posed;
        posed.frame.assign(frames_.begin(), frames_.end());
        for (const wem::Cloth& cloth : model.physics.cloths) {
            if (!wem::BakesFullDetail(cloth) || Hidden(view, cloth.id))
                continue;
            const wem::ClothDrivers drivers = wem::ClothDriversOf(model, cloth);
            std::vector<Matrix44f> placed;
            if (!wem::DriverFramesAt(session.Document(), session.ModelIndex(), cloth, drivers, timeline.clip,
                                     static_cast<f32>(view.sim.ms) / 1000.0f, posed, placed))
                continue;
            const u32 rgba = ink({Kind::Cloth, cloth.id}, kCage);
            for (const Matrix44f& frame : placed) {
                ImVec2 at;
                if (tools::WorldToScreen(camera_, transform_point(Origin(frame), toRender_), &at))
                    dl->AddRectFilled(ImVec2(at.x - dot, at.y - dot), ImVec2(at.x + dot, at.y + dot), rgba);
            }
        }
    }
    for (const FieldMark& mark : fieldMarks_) {
        const u32 rgba = ink({Kind::Force, mark.node}, kField);
        dl->AddCircle(mark.at, dot * 2.4f, rgba, 16, 2.0f);
        dl->AddCircleFilled(mark.at, dot * 0.9f, rgba, 10);
    }
    // The diamonds last, over everything the list draws: what a joint is
    // picked by, so nothing may cover it.
    const f32 half = kDiamondPixels * 0.5f * ImGuiDpiScale();
    for (const Diamond& diamond : diamonds_) {
        const u32 rgba = ink({Kind::Joint, diamond.joint}, kJoint);
        const ImVec2 c = diamond.at;
        const ImVec2 corners[4] = {ImVec2(c.x, c.y - half), ImVec2(c.x + half, c.y), ImVec2(c.x, c.y + half),
                                   ImVec2(c.x - half, c.y)};
        dl->AddConvexPolyFilled(corners, 4, rgba);
        dl->AddPolyline(corners, 4, IM_COL32(20, 20, 24, 220), ImDrawFlags_Closed, 1.0f);
    }
}

std::optional<Matrix44f> PhysicsOverlay::GizmoFrameOf(const edit::EditSession& session) const {
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    if (primary == nullptr)
        return std::nullopt;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };
    switch (primary->kind) {
    case Kind::Body: {
        const wem::PhysicsBody* body = model.physics.body(primary->id);
        const u32 shape = session.PhysicsPicks().shape;
        if (body == nullptr || shape >= body->shapes.size())
            return std::nullopt;
        // A capsule stated by its ends has no frame of its own to stand on.
        if (body->shapes[shape].kind == wem::PhysicsShapeKind::Capsule && body->shapes[shape].points.size() == 2) {
            const auto [a, b] = Ends(body->shapes[shape], frameOf(body->node));
            return FrameAlong((a + b) * 0.5f, b - a);
        }
        return body->shapes[shape].transform * frameOf(body->node);
    }
    case Kind::Joint: {
        const wem::PhysicsJoint* joint = model.physics.joint(primary->id);
        const wem::PhysicsBody* a = joint ? model.physics.body(joint->bodyA) : nullptr;
        return a != nullptr ? std::optional<Matrix44f>(joint->frameA * frameOf(a->node)) : std::nullopt;
    }
    case Kind::Collider:
        if (const wem::ClothCollider* collider = model.physics.collider(primary->id))
            return collider->transform * frameOf(collider->node);
        return std::nullopt;
    case Kind::Force:
        if (edit::ForceFieldOf(model, primary->id) != nullptr)
            return edit::ForceFrame(model, primary->id, frames_);
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

bool PhysicsOverlay::RunGizmo(edit::EditSession& session, bool blocked) {
    // The gizmo moves the document, which the preview does not stand at; it is
    // Rig's and Cloth's.
    if (live_ || !HandlesInMode(session) || session.PhysicsView().brush != edit::PhysicsViewOptions::Brush::None) {
        if (moving_) {
            edit::WritePhysics(session.Document(), movingBefore_, session.ModelIndex());
            moving_ = false;
        }
        return false;
    }
    const std::optional<Matrix44f> found = moving_ ? std::optional<Matrix44f>(movingFrame_) : GizmoFrameOf(session);
    if (!found)
        return false;
    const edit::TransformOptions& opts = session.Gizmo();
    const bool scaling = opts.tool == edit::TransformTool::Scale;
    // Escape puts the drag back.
    if (moving_ && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        edit::WritePhysics(session.Document(), movingBefore_, session.ModelIndex());
        session.MarkWritten();
        tools::ResetGizmo(tools::GizmoOwner::Physics);
        moving_ = false;
        return true;
    }
    tools::GizmoFrame g;
    g.origin = transform_point(Origin(*found), toRender_);
    // A scale reads along the record's own axes, whatever the space says.
    if (opts.space == edit::TransformSpace::Local || scaling)
        for (int a = 0; a < 3; ++a) {
            const Vector3f axis = transform_normal(Row(*found, a), toRender_);
            g.axis[a] = axis.length() > 1e-12f ? axis.normalized() : g.axis[a];
        }
    const ImGuiIO& io = ImGui::GetIO();
    const bool invert = io.KeyCtrl;
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Physics;
    options.mode = opts.tool == edit::TransformTool::Rotate ? tools::GizmoMode::Rotate
                   : scaling                                 ? tools::GizmoMode::Scale
                                                             : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius;
    options.dpiScale = ImGuiDpiScale();
    if (opts.snapTranslate != invert)
        options.translateSnap = std::max(opts.translateStep, 0.001f);
    if (opts.snapRotate != invert)
        options.rotateSnapRad = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
    if (opts.snapScale != invert)
        options.scaleSnap = std::max(opts.scaleStepPct, 0.1f) / 100.0f;
    options.inputEnabled = !blocked || moving_;
    const tools::GizmoResult result = tools::DrawGizmo(ImGui::GetBackgroundDrawList(), camera_, g, options);

    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    if (result.began && !moving_) {
        moving_ = true;
        movingBefore_ = edit::CapturePhysics(document, m);
        movingFrame_ = *found;
    }
    if (moving_ && (result.changed || result.began) && session.PhysicsPicks().Primary() != nullptr) {
        // Every frame from the grab: the record as it was, through the whole drag.
        edit::WritePhysics(document, movingBefore_, m);
        wem::PhysicsSet& physics = document.models[m].physics;
        const edit::PhysicsPick primary = *session.PhysicsPicks().Primary();
        const u32 active = session.PhysicsPicks().shape;
        const Matrix44f delta = toRender_ * result.delta * Matrix44f::inverse(toRender_);
        const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };
        const f32 across = (result.scale.x + result.scale.y) * 0.5f;
        wem::PhysicsBody* body = primary.kind == Kind::Body ? physics.body(primary.id) : nullptr;
        wem::PhysicsJoint* joint = primary.kind == Kind::Joint ? FindRecord(physics.joints, primary.id) : nullptr;
        wem::ClothCollider* collider =
            primary.kind == Kind::Collider ? FindRecord(physics.colliders, primary.id) : nullptr;
        // One following a shape moves with its shape, not by itself.
        if (collider != nullptr && collider->body != 0)
            collider = nullptr;
        wem::NodeTree& tree = document.models[m].nodes;
        wem::ForceFieldPayload* field =
            primary.kind == Kind::Force && edit::ForceFieldOf(document.models[m], primary.id) != nullptr
                ? std::get_if<wem::ForceFieldPayload>(&tree.nodes[primary.id].payload)
                : nullptr;
        // A hand edit locks what it moved from the ragdoll's tools (R§8.7).
        if (body && active < body->shapes.size()) {
            body->locked = true;
            wem::PhysicsShape& shape = body->shapes[active];
            const Matrix44f node = frameOf(body->node);
            const Matrix44f back = Matrix44f::inverse(node);
            if (shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2) {
                auto [a, b] = Ends(shape, node);
                if (scaling) {
                    const Vector3f mid = (a + b) * 0.5f;
                    a = mid + (a - mid) * result.scale.z;
                    b = mid + (b - mid) * result.scale.z;
                    shape.radius *= across;
                } else {
                    a = transform_point(a, delta);
                    b = transform_point(b, delta);
                }
                shape.points = {transform_point(a, back), transform_point(b, back)};
                shape.transform = Matrix44f::identity();
            } else if (scaling && wem::GameOf(session.Profile()) == wem::Game::StarCraft) {
                // StarCraft II reads its shapes' rows as their scale.
                edit::ScaleShapeRows(shape, result.scale);
            } else if (scaling) {
                // A size, never a scaled frame: the other games read a
                // shape's transform as a placement.
                edit::ScaleShape(shape, result.scale);
            } else {
                shape.transform = shape.transform * node * delta * back;
            }
        } else if (joint && !scaling) {
            const wem::PhysicsBody* a = physics.body(joint->bodyA);
            const wem::PhysicsBody* b = physics.body(joint->bodyB);
            if (a && b) {
                joint->locked = true;
                const Matrix44f moved = movingFrame_ * delta;
                joint->frameA = moved * Matrix44f::inverse(frameOf(a->node));
                joint->frameB = moved * Matrix44f::inverse(frameOf(b->node));
            }
        } else if (collider) {
            if (scaling) {
                collider->radius *= across;
                collider->length *= result.scale.z;
            } else {
                const Matrix44f node = frameOf(collider->node);
                collider->transform = collider->transform * node * delta * Matrix44f::inverse(node);
            }
        } else if (field) {
            // Its frame is its own, as a shape's is; a scale sizes it.
            if (scaling) {
                edit::ScaleForce(*field, result.scale);
            } else {
                const Matrix44f node = frameOf(primary.id);
                field->transform = field->transform * node * delta * Matrix44f::inverse(node);
            }
        }
        wem::FollowShapes(physics);
        session.MarkWritten();
    }
    const bool lost = moving_ && !result.ended && !result.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (moving_ && (result.ended || lost)) {
        moving_ = false;
        session.Commit(edit::FinishPhysics(document, m, std::move(movingBefore_)));
    }
    return result.hovered || result.dragging || moving_;
}

bool PhysicsOverlay::RunLimits(edit::EditSession& session, bool blocked) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    // The document at rest only, as the gizmo.
    if (live_ || !HandlesInMode(session) || session.PhysicsView().brush != edit::PhysicsViewOptions::Brush::None) {
        if (limiting_) {
            edit::WritePhysics(document, limitBefore_, m);
            limiting_ = false;
        }
        return false;
    }
    hoveredHandle_ = -1;
    if (!limiting_)
        if (const edit::HandleHit hit = HandleUnder(blocked); hit.of == edit::HandleHit::Of::Limit)
            hoveredHandle_ = hit.index;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const f32 dot = 4.0f * ImGuiDpiScale();
    for (usize h = 0; h < handles_.size(); ++h) {
        const bool lit = static_cast<i32>(h) == hoveredHandle_ ||
                         (limiting_ && handles_[h].joint == limitHandle_.joint && handles_[h].limit == limitHandle_.limit);
        dl->AddCircleFilled(handles_[h].at, lit ? dot * 1.4f : dot, lit ? edit::HoveredRgba() : IM_COL32(240, 240, 240, 255),
                            12);
        dl->AddCircle(handles_[h].at, lit ? dot * 1.4f : dot, IM_COL32(20, 20, 24, 255), 12, 1.0f);
    }
    if (!limiting_) {
        if (hoveredHandle_ < 0)
            return false;
        if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            return true;
        const Handle picked = handles_[static_cast<usize>(hoveredHandle_)];
        const wem::Model& model = document.models[m];
        const wem::PhysicsJoint* joint = model.physics.joint(picked.joint);
        const wem::PhysicsBody* a = joint ? model.physics.body(joint->bodyA) : nullptr;
        if (a == nullptr)
            return true;
        limiting_ = true;
        limitHandle_ = picked;
        limitBefore_ = edit::CapturePhysics(document, m);
        // Where it is drawn: the rest, with its constraints on.
        limitFrame_ = joint->frameA * (a->node < frames_.size() ? frames_[a->node] : edit::RestFrame(model.nodes, a->node));
    }
    // Escape puts the drag back; letting go is one entry.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        edit::WritePhysics(document, limitBefore_, m);
        session.MarkWritten();
        limiting_ = false;
        return true;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        limiting_ = false;
        session.Commit(edit::FinishPhysics(document, m, std::move(limitBefore_)));
        return true;
    }
    // The pointer onto the limit's plane: the one the angle turns in, or for
    // the cone, and for a plane seen edge on, the one facing the eye.
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, ImGui::GetIO().MousePos, &origin, &direction);
    const Matrix44f toDoc = Matrix44f::inverse(toRender_);
    origin = transform_point(origin, toDoc);
    direction = transform_normal(direction, toDoc).normalized();
    const Vector3f at = Origin(limitFrame_);
    const Vector3f x = Row(limitFrame_, 0).normalized(), y = Row(limitFrame_, 1).normalized(),
                   z = Row(limitFrame_, 2).normalized();
    const bool cone = limitHandle_.limit == Handle::Limit::Cone;
    Vector3f normal = cone || std::abs(direction.dot(z)) < 0.15f
                          ? transform_normal(camera_.forward, toDoc).normalized()
                          : z;
    const f32 facing = direction.dot(normal);
    if (std::abs(facing) < 1e-6f)
        return true;
    const Vector3f out = origin + direction * ((at - origin).dot(normal) / facing) - at;
    f32 angle = cone ? std::atan2((out - z * out.dot(z)).length(), out.dot(z)) : std::atan2(out.dot(y), out.dot(x));
    const edit::TransformOptions& opts = session.Gizmo();
    if (opts.snapRotate != ImGui::GetIO().KeyCtrl) {
        const f32 step = std::max(opts.rotateStepDeg, 0.1f) * kPi / 180.0f;
        angle = std::round(angle / step) * step;
    }
    edit::WritePhysics(document, limitBefore_, m);
    wem::PhysicsJoint* joint = FindRecord(document.models[m].physics.joints, limitHandle_.joint);
    if (joint == nullptr)
        return true;
    constexpr f32 kGap = 0.0175f; // The two ends a degree apart at the least.
    joint->locked = true;
    switch (limitHandle_.limit) {
    case Handle::Limit::Cone:
        joint->cone = std::clamp(angle, edit::kMinCone, edit::kMaxCone);
        break;
    case Handle::Limit::Lower:
        joint->lower = std::min(angle, joint->upper - kGap);
        joint->limitEnabled = true;
        break;
    case Handle::Limit::Upper:
        joint->upper = std::max(angle, joint->lower + kGap);
        joint->limitEnabled = true;
        break;
    }
    // The values beside the handle, as Blizzard's manipulator shows them
    // (R§12.3).
    char readout[96];
    if (limitHandle_.limit == Handle::Limit::Cone)
        std::snprintf(readout, sizeof readout, i18n::tr("physics.readout.swing"), static_cast<double>(joint->cone * kDegrees));
    else if (joint->kind == wem::JointKind::Revolute)
        std::snprintf(readout, sizeof readout,
                      i18n::tr(limitHandle_.limit == Handle::Limit::Lower ? "physics.readout.opens" : "physics.readout.closes"),
                      static_cast<double>((limitHandle_.limit == Handle::Limit::Lower ? joint->lower : joint->upper) * kDegrees));
    else
        i18n::Format(readout, sizeof readout, "physics.readout.twist", static_cast<double>(joint->lower * kDegrees),
                     static_cast<double>(joint->upper * kDegrees));
    ui::DrawPointerHint(ImGui::GetForegroundDrawList(), readout, ui::PointerWaiting());
    session.MarkWritten();
    return true;
}

namespace {

/// Where along the line through @p point in @p way (unit) the ray passes
/// nearest: how far a handle moved.
f32 AlongLine(const edit::PhysicsRay& ray, const Vector3f& point, const Vector3f& way) {
    const Vector3f w = ray.origin - point;
    const f32 b = ray.direction.dot(way), d = ray.direction.dot(w), e = way.dot(w);
    const f32 denom = 1.0f - b * b;
    return denom > 1e-6f ? (e - b * d) / denom : 0.0f;
}

} // namespace

edit::HandleHit PhysicsOverlay::HandleUnder(bool blocked) const {
    if (blocked || !ImGui::IsMousePosValid())
        return {};
    std::vector<Vector2f> shapes, limits;
    for (const ShapeHandle& handle : shapeHandles_)
        shapes.push_back({handle.screen.x, handle.screen.y});
    for (const Handle& handle : handles_)
        limits.push_back({handle.at.x, handle.at.y});
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    return edit::HandleAt(shapes, limits, {mouse.x, mouse.y}, kDotPick * ImGuiDpiScale());
}

bool PhysicsOverlay::RunShapes(edit::EditSession& session, bool blocked) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    // The document at rest only, as the gizmo.
    if (live_ || !HandlesInMode(session) || session.PhysicsView().brush != edit::PhysicsViewOptions::Brush::None) {
        if (shaping_) {
            edit::WritePhysics(document, shapeBefore_, m);
            shaping_ = false;
        }
        shapeHandles_.clear();
        return false;
    }
    const wem::Model& model = document.models[m];
    if (!shaping_) {
        shapeHandles_.clear();
        hoveredShape_ = -1;
        const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
        const wem::PhysicsBody* body =
            primary != nullptr && primary->kind == Kind::Body ? model.physics.body(primary->id) : nullptr;
        const u32 active = session.PhysicsPicks().shape;
        if (body == nullptr || active >= body->shapes.size() || body->node >= frames_.size())
            return false;
        const wem::PhysicsShape& shape = body->shapes[active];
        const Matrix44f node = frames_[body->node];
        // On the shape as it is drawn (`wire::Shape`).
        const f32 round = RoundShapeScale(shape, Vector3f{Row(node, 0).length(), Row(node, 1).length(),
                                                          Row(node, 2).length()});
        const Vector3f forward = transform_normal(camera_.forward, Matrix44f::inverse(toRender_)).normalized();
        for (const edit::ShapeHandleSpot& spot : edit::ShapeHandleSpots(shape, node, round, forward)) {
            ShapeHandle handle;
            static_cast<edit::ShapeHandleSpot&>(handle) = spot;
            if (tools::WorldToScreen(camera_, transform_point(spot.at, toRender_), &handle.screen))
                shapeHandles_.push_back(handle);
        }
    }
    // Squares, so they read apart from the limit handles' dots.
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 side = 3.5f * ImGuiDpiScale();
    if (!shaping_) {
        hoveredShape_ = -1;
        if (const edit::HandleHit hit = HandleUnder(blocked); hit.of == edit::HandleHit::Of::Shape)
            hoveredShape_ = hit.index;
    }
    for (usize h = 0; h < shapeHandles_.size(); ++h) {
        const bool lit = static_cast<i32>(h) == hoveredShape_ || shaping_;
        const f32 r = lit && (!shaping_ || static_cast<i32>(h) == hoveredShape_) ? side * 1.4f : side;
        const ImVec2 at = shapeHandles_[h].screen;
        dl->AddRectFilled(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r),
                          lit ? edit::HoveredRgba() : IM_COL32(240, 240, 240, 255));
        dl->AddRect(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r), IM_COL32(20, 20, 24, 255));
    }
    if (!shaping_) {
        if (hoveredShape_ < 0)
            return false;
        if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            return true;
        const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
        const ShapeHandle handle = shapeHandles_[static_cast<usize>(hoveredShape_)];
        const ImGuiIO& io = ImGui::GetIO();
        // A hull's point: Ctrl-click takes it out; Shift drags a copy of it.
        if (handle.part == ShapeHandle::Part::Point && io.KeyCtrl) {
            session.Commit(
                edit::RemoveHullPoint(document, m, primary->id, session.PhysicsPicks().shape, handle.face));
            return true;
        }
        shaping_ = true;
        shapeHandle_ = handle;
        shapeBody_ = primary->id;
        shapeIndex_ = session.PhysicsPicks().shape;
        shapeBefore_ = edit::CapturePhysics(document, m);
        shapeStart_ = model.physics.body(shapeBody_)->shapes[shapeIndex_];
        if (handle.part == ShapeHandle::Part::Point && io.KeyShift && handle.face < shapeStart_.points.size()) {
            shapeStart_.points.push_back(shapeStart_.points[handle.face]);
            shapeHandle_.face = static_cast<u32>(shapeStart_.points.size() - 1);
        }
    }
    // Escape puts the drag back; letting go is one entry.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        edit::WritePhysics(document, shapeBefore_, m);
        session.MarkWritten();
        shaping_ = false;
        return true;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        shaping_ = false;
        session.Commit(edit::FinishPhysics(document, m, std::move(shapeBefore_)));
        return true;
    }
    edit::WritePhysics(document, shapeBefore_, m);
    wem::PhysicsBody* body = document.models[m].physics.body(shapeBody_);
    if (body == nullptr || shapeIndex_ >= body->shapes.size() || body->node >= frames_.size())
        return true;
    // How far the pointer has taken the handle its own way, model space, and
    // so in the units of the size it drags.
    const Matrix44f node = frames_[body->node];
    const f32 distance = AlongLine(RayAt(mouse), shapeHandle_.at, shapeHandle_.along);
    const f32 moved = distance / std::max(shapeHandle_.reach, 1e-6f);
    const bool both = ImGui::GetIO().KeyCtrl;
    wem::PhysicsShape shape = shapeStart_;
    const auto shift = [&](int row, f32 amount) {
        // Along the shape's own axis, @p amount of its own units: the row
        // carries what a unit of them is in the node's frame.
        const Vector3f axis = Row(shape.transform, row);
        shape.transform.data[3][0] += axis.x * amount;
        shape.transform.data[3][1] += axis.y * amount;
        shape.transform.data[3][2] += axis.z * amount;
    };
    using Part = ShapeHandle::Part;
    switch (shapeHandle_.part) {
    case Part::Radius:
        shape.radius = std::max(shapeStart_.radius + moved, 0.01f);
        break;
    case Part::EndA:
    case Part::EndB: {
        const bool b = shapeHandle_.part == Part::EndB;
        if (shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2) {
            const Matrix44f back = Matrix44f::inverse(shape.transform * node);
            shape.points[b ? 1 : 0] = transform_point(shapeHandle_.at + shapeHandle_.along * distance, back);
        } else {
            shape.length = std::max(shapeStart_.length + moved, 0.01f);
            shift(2, (b ? 0.5f : -0.5f) * (shape.length - shapeStart_.length));
        }
        break;
    }
    case Part::Point: {
        // Where the pointer meets the view's plane through the point.
        const edit::PhysicsRay ray = RayAt(mouse);
        const Vector3f n = shapeHandle_.along;
        const f32 facing = ray.direction.dot(n);
        if (std::abs(facing) > 1e-6f && shapeHandle_.face < shape.points.size()) {
            const Vector3f hit = ray.origin + ray.direction * ((shapeHandle_.at - ray.origin).dot(n) / facing);
            shape.points[shapeHandle_.face] = transform_point(hit, Matrix44f::inverse(shape.transform * node));
        }
        break;
    }
    case Part::Face: {
        const u32 axis = shapeHandle_.face / 2;
        const bool plus = (shapeHandle_.face & 1) != 0;
        f32& half = axis == 0 ? shape.halfExtents.x : axis == 1 ? shape.halfExtents.y : shape.halfExtents.z;
        const f32 was = half;
        // Ctrl moves both faces of the axis; else the other face stays put.
        half = std::max(was + (both ? moved : moved * 0.5f), 0.01f);
        if (!both)
            shift(static_cast<int>(axis), (plus ? 1.0f : -1.0f) * (half - was));
        break;
    }
    }
    body->shapes[shapeIndex_] = shape;
    body->locked = true;
    wem::FollowShapes(document.models[m].physics);
    session.MarkWritten();
    return true;
}

bool PhysicsOverlay::RunBrush(edit::EditSession& session, bool blocked) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (stroking_ && (!down || view.brush == edit::PhysicsViewOptions::Brush::None)) {
        stroking_ = false;
        session.Commit(edit::FinishPhysics(document, m, std::move(strokeBefore_)));
    }
    if (view.brush == edit::PhysicsViewOptions::Brush::None || !ImGui::IsMousePosValid())
        return false;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 radius = view.brushPixels * ImGuiDpiScale();
    ImGui::GetForegroundDrawList()->AddCircle(
        mouse, radius, view.brush == edit::PhysicsViewOptions::Brush::Pin ? kPinned : kFree, 32, 1.5f);
    if (blocked)
        return false;
    if (!stroking_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        stroking_ = true;
        strokeBefore_ = edit::CapturePhysics(document, m, true);
    }
    if (!stroking_)
        return true;
    wem::Model& model = document.models[m];
    u32 changed = 0;
    for (const wem::Cloth& cloth : model.physics.cloths) {
        if (cloth.cage.mesh >= model.meshes.size())
            continue;
        // On the posed cage while the Test runs (§6.2).
        const std::vector<Vector3f> posed =
            PosedCage(model.meshes[cloth.cage.mesh], cloth, ctx_.app.Edit().PhysicsClothStates());
        const std::span<const Vector3f> positions =
            posed.empty()
                ? model.meshes[cloth.cage.mesh].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)
                : std::span<const Vector3f>(posed);
        const std::vector<u8> cage = edit::CageVertices(model, cloth);
        std::vector<u32> under;
        for (u32 v = 0; v < cage.size() && v < positions.size(); ++v) {
            ImVec2 at;
            if (cage[v] != 0 && tools::WorldToScreen(camera_, transform_point(positions[v], toRender_), &at) &&
                std::hypot(at.x - mouse.x, at.y - mouse.y) <= radius)
                under.push_back(v);
        }
        const u32 painted =
            edit::WritePins(model, cloth.cage.mesh, under, view.brush == edit::PhysicsViewOptions::Brush::Free);
        changed += painted;
        // Painted pins win over the rule when the cloth is remade (§4.3).
        if (painted != 0)
            if (wem::Cloth* own = model.physics.cloth(cloth.id); own && own->recipe)
                own->recipe->pinsByHand = true;
    }
    if (changed != 0)
        session.MarkWritten();
    return true;
}

bool PhysicsOverlay::RunGrab(edit::EditSession& session, bool blocked) {
    EditService& edits = ctx_.app.Edit();
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (grabbing_ && !down) {
        grabbing_ = false;
        edits.ReleasePhysics();
    }
    if (!edits.PhysicsPreviewPlaying() || !ImGui::IsMousePosValid())
        return grabbing_;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!grabbing_ && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        // The body under the pointer, whatever the pick filter says: while the
        // test runs, a click on a body belongs to the test.
        const edit::PhysicsRay ray = RayAt(ImGui::GetIO().MousePos);
        const std::vector<edit::PhysicsHit> hits =
            edit::HitsAlong(model, frames_, ray, edit::kPickBodies, session.PhysicsView().hidden);
        const wem::PhysicsBody* body = hits.empty() ? nullptr : model.physics.body(hits.front().pick.id);
        if (body == nullptr || body->node >= frames_.size())
            return false;
        // Shift strikes it where the ray meets it, along the ray (R§14), as
        // hard in a StarCraft II document's metres as in Warcraft III's units.
        if (ImGui::GetIO().KeyShift) {
            edits.KickPhysics(body->node, ray.origin + ray.direction * hits.front().t,
                              edit::StrikeVelocity(session.Document(), session.PhysicsView().test, ray.direction));
            return true;
        }
        grabbing_ = true;
        grabNode_ = body->node;
        grabPoint_ = transform_point(Origin(frames_[body->node]), toRender_);
        session.PhysicsPicks().Set({Kind::Body, body->id});
    }
    if (!grabbing_)
        return false;
    // Along the pointer's ray, on the plane facing the eye through where the
    // body was taken.
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, ImGui::GetIO().MousePos, &origin, &direction);
    const f32 facing = direction.dot(camera_.forward);
    if (std::abs(facing) > 1e-6f) {
        const f32 t = (grabPoint_ - origin).dot(camera_.forward) / facing;
        const Vector3f target = transform_point(origin + direction * t, Matrix44f::inverse(toRender_));
        edits.GrabPhysics(grabNode_, target);
    }
    return true;
}

edit::PhysicsRay PhysicsOverlay::RayAt(ImVec2 mouse) const {
    Vector3f origin, direction;
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
    const Matrix44f toDoc = Matrix44f::inverse(toRender_);
    edit::PhysicsRay ray;
    ray.origin = transform_point(origin, toDoc);
    ray.direction = transform_normal(direction, toDoc).normalized();
    return ray;
}

std::vector<PhysicsOverlay::Candidate> PhysicsOverlay::CandidatesAt(const edit::EditSession& session,
                                                                    ImVec2 mouse) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    std::vector<Candidate> out;
    const auto nearest = [&](auto& items, f32 reach, auto pickOf) {
        std::vector<std::pair<f32, edit::PhysicsPick>> near;
        for (const auto& item : items) {
            const f32 d = std::hypot(item.at.x - mouse.x, item.at.y - mouse.y);
            if (d <= reach * ImGuiDpiScale())
                near.push_back({d, pickOf(item)});
        }
        std::stable_sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [d, pick] : near)
            out.push_back({pick, 0});
    };
    // In Cloth a click reaches the cloths and colliders whatever the filter
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.2), and a bone only by its dot.
    const bool cloth = view.mode == edit::PhysicsMode::Cloth;
    if (!points_ && !cloth && edit::Passes(view.filter, Kind::Joint))
        nearest(diamonds_, kDiamondPick, [](const Diamond& d) { return edit::PhysicsPick{Kind::Joint, d.joint}; });
    if (!points_ && !cloth && edit::Passes(view.filter, Kind::Force))
        nearest(fieldMarks_, kDotPick * 1.5f, [](const FieldMark& f) { return edit::PhysicsPick{Kind::Force, f.node}; });
    const u8 solids = points_ ? edit::kPickBodies : cloth ? edit::kPickEverything : view.filter;
    for (const edit::PhysicsHit& hit : edit::HitsAlong(model, frames_, RayAt(mouse), solids, view.hidden))
        if (!cloth || edit::PassesIn(view.mode, 0, hit.pick.kind))
            out.push_back({hit.pick, hit.shape});
    // Dots on one spot -- a pelvis over its thighs, two roots at the hips --
    // put the bone nearer the root first, then the one moving more vertices.
    std::vector<std::pair<f32, u32>> dots;
    for (const NodeDot& dot : nodeDots_)
        if (const f32 d = std::hypot(dot.at.x - mouse.x, dot.at.y - mouse.y); d <= kDotPick * ImGuiDpiScale())
            dots.push_back({d, dot.node});
    std::stable_sort(dots.begin(), dots.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    usize spot = 0;
    while (spot < dots.size() && dots[spot].first - dots.front().first <= kSameSpot * ImGuiDpiScale())
        ++spot;
    const auto cloudOf = [&](u32 node) { return node < clouds_.size() ? clouds_[node] : 0u; };
    std::stable_sort(dots.begin(), dots.begin() + static_cast<std::ptrdiff_t>(spot),
                     [&](const auto& a, const auto& b) {
                         const u32 da = edit::fit::DepthOf(model.nodes, a.second);
                         const u32 db = edit::fit::DepthOf(model.nodes, b.second);
                         return da != db ? da < db : cloudOf(a.second) > cloudOf(b.second);
                     });
    for (const auto& [d, node] : dots)
        out.push_back({edit::PhysicsPick{Kind::Bone, node}, 0});
    // While the points are bones, a body stands for its bone.
    if (points_)
        for (Candidate& candidate : out)
            if (const wem::PhysicsBody* body =
                    candidate.pick.kind == Kind::Body ? model.physics.body(candidate.pick.id) : nullptr)
                candidate.pick = {Kind::Bone, body->node};
    return out;
}

std::vector<edit::PhysicsPick> PhysicsOverlay::InMarquee(const edit::EditSession& session,
                                                         std::span<const ImVec2> polygon) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    std::vector<edit::PhysicsPick> out;
    // Cloth's cloths and colliders are picked by a click, or from its lists.
    if (polygon.size() < 3 || view.mode == edit::PhysicsMode::Cloth)
        return out;
    // While the points are bones, the dots are all a marquee takes.
    if (!points_ && edit::Passes(view.filter, Kind::Joint))
        for (const Diamond& diamond : diamonds_)
            if (InsidePolygon(polygon, diamond.at))
                out.push_back({Kind::Joint, diamond.joint});
    if (!points_ && edit::Passes(view.filter, Kind::Force))
        for (const FieldMark& mark : fieldMarks_)
            if (InsidePolygon(polygon, mark.at))
                out.push_back({Kind::Force, mark.node});
    if (!points_ && edit::Passes(view.filter, Kind::Body)) {
        for (const wem::PhysicsBody& body : model.physics.bodies) {
            if (Hidden(view, body.id) || body.node >= frames_.size())
                continue;
            for (const wem::PhysicsShape& shape : body.shapes) {
                ImVec2 at;
                if (tools::WorldToScreen(camera_, transform_point(MiddleOf(shape, frames_[body.node]), toRender_), &at) &&
                    InsidePolygon(polygon, at)) {
                    out.push_back({Kind::Body, body.id});
                    break;
                }
            }
        }
    }
    for (const NodeDot& dot : nodeDots_)
        if (InsidePolygon(polygon, dot.at))
            out.push_back({Kind::Bone, dot.node});
    return out;
}

void PhysicsOverlay::RunPick(edit::EditSession& session, bool blocked) {
    hovered_.reset();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    // A marquee in flight runs to its release, whatever the pointer crosses.
    if (drag_.Pressing()) {
        const ui::DragSelect::Step step =
            drag_.Track(mouse, down, session.ElementToolState().lasso, ImGui::GetForegroundDrawList());
        if (step == ui::DragSelect::Step::Drag) {
            const std::vector<edit::PhysicsPick> caught = InMarquee(session, drag_.Polygon());
            edit::Apply(picks, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag), caught);
        } else if (step == ui::DragSelect::Step::Click) {
            // A click on empty space clears; a modifier keeps what is there.
            edit::Apply(picks, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click), {});
            cycle_.clear();
        }
        return;
    }
    if (blocked || !ImGui::IsMousePosValid())
        return;
    const std::vector<Candidate> under = CandidatesAt(session, mouse);
    const bool cycling = !cycle_.empty() && std::hypot(mouse.x - lastClick_.x, mouse.y - lastClick_.y) <=
                                                kCyclePixels * ImGuiDpiScale();
    // Over the last click's place, the pointer shows what that click took.
    if (cycling && cycleAt_ < cycle_.size())
        hovered_ = cycle_[cycleAt_].pick;
    else if (!under.empty())
        hovered_ = under.front().pick;
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    if (under.empty()) {
        drag_.Press(mouse);
        return;
    }
    const bool twice = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (twice && cycling && cycleAt_ < cycle_.size()) {
        // A double-click takes the chain of what its first click took.
        const std::vector<edit::PhysicsPick> chain = edit::ChainOf(session.Document().models[session.ModelIndex()],
                                                                   cycle_[cycleAt_].pick);
        edit::Apply(picks, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::DoubleClick), chain);
        return;
    }
    // Again in place: the next of the same things, in depth order (R§5.2).
    const bool same = cycling && cycle_.size() == under.size() &&
                      std::equal(under.begin(), under.end(), cycle_.begin(),
                                 [](const Candidate& a, const Candidate& b) { return a.pick == b.pick; });
    cycleAt_ = same ? (cycleAt_ + 1) % under.size() : 0;
    cycle_ = under;
    lastClick_ = mouse;
    const Candidate chosen = cycle_[cycleAt_];
    const edit::PhysicsPick one[1] = {chosen.pick};
    const bool picked = edit::Apply(picks, edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click), one);
    if (picked && chosen.pick.kind == Kind::Body)
        picks.shape = chosen.shape;
    hovered_ = chosen.pick;
}

void PhysicsOverlay::BuildStatus() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || session == nullptr ||
        session->ModelIndex() >= session->Document().models.size())
        return;
    const edit::PhysicsViewOptions& view = session->PhysicsView();
    if (view.mode == edit::PhysicsMode::Simulate)
        return;
    std::string line;
    if (const char* hint = ui::PointerHintThisFrame()) {
        line = hint;
    } else if (app.Edit().PhysicsPreviewPlaying()) {
        line = hotkeys::Expand(i18n::tr("physics.status.playing"));
    } else if (view.mode == edit::PhysicsMode::Rig && create_.Armed()) {
        const bool joint = create_.ArmedMode() == PhysicsCreateTool::Mode::Join;
        const char* tool = create_.ArmedMode() == PhysicsCreateTool::Mode::Body ? "physics.tool.body"
                           : joint                                              ? "physics.tool.joint"
                                                                                : "physics.tool.field";
        char text[384];
        std::snprintf(text, sizeof text, i18n::tr(joint ? "physics.status.tool_joint" : "physics.status.tool"),
                      i18n::tr(tool));
        line = hotkeys::Expand(text);
    } else {
        line = hotkeys::Expand(i18n::tr(view.mode == edit::PhysicsMode::Rig     ? "physics.status.rig"
                                        : view.mode == edit::PhysicsMode::Cloth ? "physics.status.cloth"
                                                                                : "physics.status.test"));
    }
    // A body just made that nothing holds, where its ragdoll runs always (§5.5).
    if (const edit::PhysicsPick* primary = session->PhysicsPicks().Primary();
        view.mode == edit::PhysicsMode::Rig && primary != nullptr && primary->kind == Kind::Body) {
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (const u32 parent = edit::NeedsAnchor(session->Document(), session->ModelIndex(), primary->id);
            parent < model.nodes.size()) {
            char text[256];
            std::snprintf(text, sizeof text, i18n::tr("physics.status.anchor"), model.nodes.nodes[parent].name.c_str());
            line += std::string(" \xC2\xB7 ") + hotkeys::Expand(text);
        }
    }
    // A view-bar row that hides what this mode edits is named.
    if (view.mode == edit::PhysicsMode::Rig && !view.showJoints)
        line += std::string(" \xC2\xB7 ") + i18n::tr("physics.status.joints_hidden");
    if (view.mode == edit::PhysicsMode::Cloth && !view.showCloth)
        line += std::string(" \xC2\xB7 ") + i18n::tr("physics.status.cloth_hidden");
    const ui::Rect rect = ui::ViewportRectAboveTray(app);
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    ImGui::SetNextWindowPos(ImVec2(rect.min.x + pad * 2.0f, rect.max.y - pad * 1.5f), ImGuiCond_Always,
                            ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##physicsstatus", nullptr, kFlags))
        ImGui::TextUnformatted(line.c_str());
    ImGui::End();
}

edit::ToolClickHits PhysicsOverlay::ToolHits(const edit::EditSession& session, ImVec2 mouse, u32 skinBone) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::ToolClickHits hits;
    // Under *Bone's vertices* a twist bone, a pad or a mesh piece has no dot
    // (`Draw`): each dot there is a limb with vertices to fit.
    for (const Candidate& candidate : CandidatesAt(session, mouse)) {
        if (candidate.pick.kind == Kind::Bone) {
            if (hits.bareBone == wem::kInvalidNode && model.physics.firstBodyOn(candidate.pick.id) == nullptr)
                hits.bareBone = candidate.pick.id;
        } else if (!hits.record) {
            hits.record = candidate.pick;
            if (const wem::PhysicsBody* body =
                    candidate.pick.kind == Kind::Body ? model.physics.body(candidate.pick.id) : nullptr)
                hits.recordBone = body->node;
        }
    }
    hits.skinBone = skinBone;
    if (const wem::PhysicsBody* body = skinBone < model.nodes.size() ? model.physics.firstBodyOn(skinBone) : nullptr)
        hits.skinBody = body->id;
    return hits;
}

bool PhysicsOverlay::RunCreate(edit::EditSession& session, bool blocked) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    create_.SyncForm(session);
    // A quick right click takes one step back while a step is under way;
    // with none it is the wheel's, as with no tool (§5.2).
    if (!blocked && create_.Busy() && WheelPopup::QuickRightClick()) {
        tookRightClick_ = true;
        create_.StepBack();
        return true;
    }
    RefreshSkin(session);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const edit::PhysicsRay ray = RayAt(mouse);
    const bool off = blocked || !ImGui::IsMousePosValid();
    const u32 skinBone = off ? wem::kInvalidNode : skin_.BoneAt(ray);
    const edit::ToolClickHits hits = off ? edit::ToolClickHits{} : ToolHits(session, mouse, skinBone);
    const edit::PhysicsTool tool = create_.ArmedMode() == PhysicsCreateTool::Mode::Body   ? edit::PhysicsTool::Body
                                   : create_.ArmedMode() == PhysicsCreateTool::Mode::Join ? edit::PhysicsTool::Joint
                                                                                          : edit::PhysicsTool::Field;
    const ImGuiIO& io = ImGui::GetIO();
    const edit::ToolClick click = edit::ClickWithTool(hits, tool, io.KeyShift, io.KeyCtrl, false);
    // Not a place the tool makes: the pick has the pointer, and the tool
    // draws no ghost. With Joint's chain in hand a joint's marker, or a Shift
    // or Ctrl click, still picks, and the chain ends there.
    const bool picks = click.kind == edit::ToolClickKind::Pick && create_.Holding();
    if (picks || (!create_.Busy() && click.kind != edit::ToolClickKind::Make)) {
        if (picks && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            create_.StepBack();
        create_.ClearGhosts();
        return false;
    }
    wantsMouse_ = !off;
    std::optional<edit::PhysicsPick> under;
    if (hits.bareBone != wem::kInvalidNode)
        under = edit::PhysicsPick{Kind::Bone, hits.bareBone};
    else if (hits.record && (hits.record->kind == Kind::Body || hits.record->kind == Kind::Bone))
        under = hits.record;
    hovered_ = under;
    const Vector3f forward = transform_normal(camera_.forward, Matrix44f::inverse(toRender_)).normalized();
    const PhysicsCreateTool::Context context{session, frames_, camera_, toRender_, ray, forward, under,
                                             skinBone,  off,     click};
    create_.Run(context);
    return true;
}

void PhysicsOverlay::RunChooseFaces(edit::EditSession& session, bool blocked) {
    hovered_.reset();
    wantsMouse_ = !blocked && ImGui::IsMousePosValid();
    // A quick right click puts the tool down, as every Create tool's (R§9.1).
    if (!blocked && WheelPopup::QuickRightClick()) {
        tookRightClick_ = true;
        session.PhysicsView().chooseFaces = false;
        faces_.Cancel();
        return;
    }
    faces_.Run(session, blocked);
    // The pins the rule would make, and the line the cloth hangs from (§4.2).
    const wem::ClothPreview& preview = faces_.Preview(session);
    for (const auto& [a, b] : preview.hangLine) {
        Line(a, b, Rgba(235, 70, 60));
        Line(a, b, Rgba(255, 150, 140));
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const f32 dot = 3.0f * ImGuiDpiScale();
    // The cage it would build, drawn as a made cloth's is, so its density
    // shows before it is made; without one, the rule's pins.
    const wem::ClothCage& cage = preview.cage;
    if (cage.points.empty()) {
        for (const Vector3f& pin : preview.pins) {
            ImVec2 at;
            if (tools::WorldToScreen(camera_, transform_point(pin, toRender_), &at))
                dl->AddCircleFilled(at, dot * 1.3f, kPinned, 8);
        }
        return;
    }
    std::vector<std::pair<u32, u32>> edges;
    for (const std::array<u32, 3>& t : cage.triangles)
        for (u32 k = 0; k < 3; ++k)
            edges.emplace_back(std::min(t[k], t[(k + 1) % 3]), std::max(t[k], t[(k + 1) % 3]));
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    for (const auto& [a, b] : edges)
        if (a < cage.points.size() && b < cage.points.size())
            Line(cage.points[a], cage.points[b], kCage);
    for (u32 p = 0; p < cage.points.size(); ++p) {
        ImVec2 at;
        if (!tools::WorldToScreen(camera_, transform_point(cage.points[p], toRender_), &at))
            continue;
        if (p < cage.movable.size() && cage.movable[p] != 0)
            dl->AddCircle(at, dot, kFree, 8, 1.0f);
        else
            dl->AddCircleFilled(at, dot * 1.3f, kPinned, 8);
    }
}

void PhysicsOverlay::RefreshSkin(const edit::EditSession& session) {
    if (skinGeneration_ == session.Generation() && skinSession_ == session.Serial())
        return;
    skin_.Build(session.Document().models[session.ModelIndex()]);
    skinGeneration_ = session.Generation();
    skinSession_ = session.Serial();
}

void PhysicsOverlay::RefreshClouds(const edit::EditSession& session) {
    const f32 influence = session.PhysicsView().influence;
    if (cloudGeneration_ == session.Generation() && cloudSession_ == session.Serial() && cloudInfluence_ == influence)
        return;
    clouds_ = edit::fit::CloudSizes(session.Document().models[session.ModelIndex()], influence);
    cloudGeneration_ = session.Generation();
    cloudSession_ = session.Serial();
    cloudInfluence_ = influence;
}

bool PhysicsOverlay::FitsBoneVertices(const edit::EditSession& session) const {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    return view.mode == edit::PhysicsMode::Rig && create_.ArmedMode() == PhysicsCreateTool::Mode::Body &&
           view.placing == edit::PhysicsPlacing::BoneVertices && !points_;
}

bool PhysicsOverlay::DotTakes(const edit::EditSession& session) const {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const ImGuiIO& io = ImGui::GetIO();
    // A drag in flight keeps the button; Shift and Ctrl pick, and never make.
    if (moving_ || limiting_ || shaping_ || io.KeyShift || io.KeyCtrl || !ImGui::IsMousePosValid())
        return false;
    const bool rig = view.mode == edit::PhysicsMode::Rig && create_.Armed();
    const bool fit = view.mode == edit::PhysicsMode::Cloth && view.clothStep == edit::ClothStep::Collide &&
                     view.fitOnClick && !create_.Armed();
    if (!rig && !fit)
        return false;
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    for (const NodeDot& dot : nodeDots_)
        if (std::hypot(dot.at.x - io.MousePos.x, dot.at.y - io.MousePos.y) <= kDotPick * ImGuiDpiScale() &&
            (fit || physics.firstBodyOn(dot.node) == nullptr))
            return true;
    return false;
}

u32 PhysicsOverlay::BoneAt(edit::EditSession& session, ImVec2 mouse) {
    f32 best = kDotPick * ImGuiDpiScale();
    u32 bone = wem::kInvalidNode;
    for (const NodeDot& dot : nodeDots_)
        if (const f32 d = std::hypot(dot.at.x - mouse.x, dot.at.y - mouse.y); d <= best) {
            best = d;
            bone = dot.node;
        }
    if (bone != wem::kInvalidNode)
        return bone;
    RefreshSkin(session);
    return skin_.BoneAt(RayAt(mouse));
}

bool PhysicsOverlay::RunFacesByBone(edit::EditSession& session, bool blocked) {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const ImGuiIO& io = ImGui::GetIO();
    if (!(io.KeyAlt || view.byBone) || blocked || !ImGui::IsMousePosValid()) {
        bonePress_ = false;
        return false;
    }
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 bone = BoneAt(session, io.MousePos);
    if (bone < model.nodes.size()) {
        hovered_ = edit::PhysicsPick{Kind::Bone, bone};
        const wem::Node& node = model.nodes.nodes[bone];
        ui::DrawPointerHint(ImGui::GetBackgroundDrawList(),
                            node.name.empty() ? wem::ToString(node.kind) : node.name.c_str(), ui::PointerWaiting(),
                            i18n::tr("physics.cloth.hint.by_bone"));
    }
    if (!bonePress_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && bone < model.nodes.size()) {
        bonePress_ = true;
        bonePressAt_ = io.MousePos;
        bonePressed_ = bone;
        boneTwice_ = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    }
    if (!bonePress_)
        return false;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return true;
    bonePress_ = false;
    // A press that travelled was the camera's, which Alt still is.
    if (std::hypot(io.MousePos.x - bonePressAt_.x, io.MousePos.y - bonePressAt_.y) <= ui::kMarqueeThreshold)
        faces_.ByBone(session, edit::BonesOfClick(model, bonePressed_, boneTwice_), io.KeyShift);
    return true;
}

bool PhysicsOverlay::RunClothCollide(edit::EditSession& session, bool blocked) {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    if (view.mode != edit::PhysicsMode::Cloth || view.clothStep != edit::ClothStep::Collide ||
        !(view.fitOnClick || view.fromBodies) || create_.Armed() || blocked || !ImGui::IsMousePosValid())
        return false;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const std::vector<edit::PhysicsHit> hits =
        edit::HitsAlong(model, frames_, RayAt(mouse), edit::kPickEverything, view.hidden);
    const auto nearest = [&](Kind kind) -> const edit::PhysicsHit* {
        for (const edit::PhysicsHit& hit : hits)
            if (hit.pick.kind == kind)
                return &hit;
        return nullptr;
    };
    const edit::PhysicsHit* collider = nearest(Kind::Collider);
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (view.fromBodies) {
        // The body's shape under the pointer, when it is a capsule or a sphere
        // and no collider stands in front of it.
        const edit::PhysicsHit* hit = nearest(Kind::Body);
        const wem::PhysicsBody* body = hit ? model.physics.body(hit->pick.id) : nullptr;
        if (body == nullptr || hit->shape >= body->shapes.size() || !wem::CollidesCloth(body->shapes[hit->shape]) ||
            (collider != nullptr && collider->t <= hit->t))
            return false;
        hovered_ = hit->pick;
        if (clicked) {
            const u32 id = body->id, shape = hit->shape;
            if (session.Commit(edit::SetShapeCollider(document, m, id, shape, true)))
                if (const wem::ClothCollider* made = wem::ShapeCollider(document.models[m].physics, id, shape))
                    session.PhysicsPicks().Set({Kind::Collider, made->id});
        }
        return true;
    }
    // *Fit on click*: the bone under the pointer gets a capsule fitted to the
    // vertices it moves (`AddColliders`), offered to every cloth.
    if (collider != nullptr)
        return false;
    const u32 bone = BoneAt(session, mouse);
    if (bone >= model.nodes.size())
        return false;
    // A bone with its fitted collider already: the click picks that one, as a
    // second fitted to the same vertices would only lie on it.
    for (const wem::ClothCollider& own : model.physics.colliders)
        if (own.node == bone && own.body == 0 && !Hidden(view, own.id)) {
            hovered_ = edit::PhysicsPick{Kind::Collider, own.id};
            if (clicked)
                session.PhysicsPicks().Set(*hovered_);
            return true;
        }
    hovered_ = edit::PhysicsPick{Kind::Bone, bone};
    const wem::Node& node = model.nodes.nodes[bone];
    ui::DrawPointerHint(ImGui::GetBackgroundDrawList(), node.name.empty() ? wem::ToString(node.kind) : node.name.c_str(),
                        ui::PointerWaiting(), i18n::tr("physics.cloth.hint.fit_on_click"));
    if (clicked) {
        std::vector<u32> made;
        const u32 nodes[1] = {bone};
        if (session.Commit(edit::AddColliders(document, m, nodes, &made)) && !made.empty())
            session.PhysicsPicks().Set({Kind::Collider, made.front()});
    }
    return true;
}

void PhysicsOverlay::DeletePicked() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PhysicsPicks().Empty() || session->ModelIndex() >= session->Document().models.size())
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::vector<u32> ids = edit::Resolve(model, session->PhysicsPicks(), edit::PhysicsNeed::Records).ids;
    // A force field is a node, and goes as one.
    std::vector<u32> fields;
    for (const edit::PhysicsPick& pick : session->PhysicsPicks().items)
        if (pick.kind == Kind::Force && edit::ForceFieldOf(model, pick.id) != nullptr)
            fields.push_back(pick.id);
    session->BeginGroup(i18n::tr("physics.delete"));
    bool removed = session->Commit(edit::RemoveRecords(session->Document(), session->ModelIndex(), ids));
    if (!fields.empty())
        removed = session->Commit(edit::RemoveNodes(session->Document(), session->ModelIndex(), fields)) || removed;
    session->EndGroup();
    if (removed)
        session->PhysicsPicks().Clear();
}

void PhysicsOverlay::FrameSelection() {
    if (const edit::EditSession* session = ctx_.app.Edit().Session())
        FramePicks(session->PhysicsPicks());
}

void PhysicsOverlay::FramePicks(const edit::PhysicsSelection& picks) {
    ViewerApp& app = ctx_.app;
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    if (!session || !actor || session->ModelIndex() >= session->Document().models.size())
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    // The selection's bones and records, or with none every body.
    std::vector<u32> bones;
    std::vector<u32> records;
    if (picks.Empty()) {
        for (const wem::PhysicsBody& body : model.physics.bodies)
            records.push_back(body.id);
    } else {
        for (const edit::PhysicsPick& pick : picks.items)
            if (pick.kind == Kind::Bone)
                bones.push_back(pick.id);
        records = edit::Resolve(model, picks, edit::PhysicsNeed::Records).ids;
    }
    constexpr f32 kBig = std::numeric_limits<f32>::max();
    Vector3f lo{kBig, kBig, kBig};
    Vector3f hi = -lo;
    bool any = false;
    const auto grow = [&](const Vector3f& p, f32 reach) {
        const Vector3f at = transform_point(p, toRender);
        lo = Vector3f{std::min(lo.x, at.x - reach), std::min(lo.y, at.y - reach), std::min(lo.z, at.z - reach)};
        hi = Vector3f{std::max(hi.x, at.x + reach), std::max(hi.y, at.y + reach), std::max(hi.z, at.z + reach)};
        any = true;
    };
    const f32 scale = transform_normal(Vector3f{1, 0, 0}, toRender).length();
    for (const u32 node : bones)
        if (node < model.nodes.size())
            grow(Origin(edit::RestFrame(model.nodes, node)), 0.0f);
    for (const edit::PhysicsPick& pick : picks.items)
        if (const wem::ForceFieldPayload* field = pick.kind == Kind::Force ? edit::ForceFieldOf(model, pick.id) : nullptr)
            grow(Origin(edit::ForceFrame(model, pick.id, {})), field->width * scale);
    for (const u32 id : records) {
        if (const wem::PhysicsBody* body = model.physics.body(id)) {
            const Matrix44f node = edit::RestFrame(model.nodes, body->node);
            for (const wem::PhysicsShape& shape : body->shapes) {
                const f32 size = std::max({shape.radius, shape.length * 0.5f, shape.halfExtents.x, shape.halfExtents.y,
                                           shape.halfExtents.z});
                grow(MiddleOf(shape, node), size * ScaleOf(node) * scale);
            }
        } else if (const wem::PhysicsJoint* joint = model.physics.joint(id)) {
            if (const wem::PhysicsBody* a = model.physics.body(joint->bodyA))
                grow(Origin(joint->frameA * edit::RestFrame(model.nodes, a->node)), 0.0f);
        } else if (const wem::ClothCollider* collider = model.physics.collider(id)) {
            grow(Origin(collider->transform * edit::RestFrame(model.nodes, collider->node)),
                 std::max(collider->radius, collider->length * 0.5f) * scale);
        }
    }
    if (!any)
        return;
    // A point frames at the camera's nearest: pad by a share of what is framed.
    const f32 pad = std::max(0.1f * (hi - lo).length(), 1.0f * scale);
    ui::FrameWorldBounds(app, Vector3f{lo.x - pad, lo.y - pad, lo.z - pad}, Vector3f{hi.x + pad, hi.y + pad, hi.z + pad});
}

} // namespace whiteout::flakes

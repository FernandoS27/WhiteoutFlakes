#include "ui/physics_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/node_shapes.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <whiteout/models/wem/physics/physics.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
namespace model = renderer::model;

constexpr u32 Rgba(u32 r, u32 g, u32 b) {
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

// What each record is drawn in until a state repaints it.
constexpr u32 kDynamic = Rgba(90, 170, 255);
constexpr u32 kKinematic = Rgba(210, 200, 120);
constexpr u32 kStatic = Rgba(140, 140, 146);
constexpr u32 kJoint = Rgba(120, 220, 120);
constexpr u32 kCollider = Rgba(230, 110, 230);
constexpr u32 kCage = Rgba(80, 200, 200);
/// Where a joint's bone stands in the preview, and past a limit.
constexpr u32 kLive = Rgba(245, 245, 245);
constexpr u32 kPast = Rgba(235, 70, 60);
constexpr ImU32 kPinned = IM_COL32(235, 70, 60, 255);
constexpr ImU32 kFree = IM_COL32(240, 240, 240, 220);

constexpr f32 kPi = 3.14159265f;
/// Snowball's cone clamp, 10 and 170 degrees, and the slack a limit is read with.
constexpr f32 kMinCone = 0.17453294f;
constexpr f32 kMaxCone = 2.9670599f;
constexpr f32 kLimitSlack = 0.035f;
constexpr f32 kPickPixels = 7.0f;
constexpr u32 kCircleSteps = 20;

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

f32 DistanceToSegment(ImVec2 p, ImVec2 a, ImVec2 b) {
    const f32 dx = b.x - a.x, dy = b.y - a.y;
    const f32 length = dx * dx + dy * dy;
    const f32 t = length > 1e-6f ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / length, 0.0f, 1.0f) : 0.0f;
    return std::hypot(p.x - (a.x + dx * t), p.y - (a.y + dy * t));
}

/// @p m's rotation, its rows made unit length.
Quaternion TurnOf(const Matrix44f& m) {
    Matrix44f unit = Matrix44f::identity();
    for (int r = 0; r < 3; ++r) {
        const Vector3f row = Row(m, r);
        const f32 length = row.length();
        for (int c = 0; c < 3; ++c)
            unit.data[r][c] = length > 1e-8f ? m.data[r][c] / length : (r == c ? 1.0f : 0.0f);
    }
    return wem::FromMatrix(unit).rotation.normalized();
}

/// Where joint frame @p b stands against @p a: its +Z, how far that swung off
/// A's, and its turn about A's +Z, read as the solver reads a cone-twist's
/// twist and a hinge's angle.
struct JointPose {
    Vector3f axis{0, 0, 1};
    f32 swing = 0.0f;
    f32 twist = 0.0f;
};

JointPose JointPoseOf(const Matrix44f& a, const Matrix44f& b) {
    const Quaternion p = TurnOf(a), q = TurnOf(b);
    // conj(p) * q, Hamilton's.
    const Quaternion r{p.w * q.x - p.x * q.w - p.y * q.z + p.z * q.y, p.w * q.y + p.x * q.z - p.y * q.w - p.z * q.x,
                       p.w * q.z - p.x * q.y + p.y * q.x - p.z * q.w, p.w * q.w + p.x * q.x + p.y * q.y + p.z * q.z};
    JointPose pose;
    pose.twist = 2.0f * std::atan2(r.z, r.w);
    pose.twist = pose.twist > kPi ? pose.twist - 2.0f * kPi : pose.twist < -kPi ? pose.twist + 2.0f * kPi : pose.twist;
    pose.axis = Row(b, 2).normalized();
    pose.swing = std::acos(std::clamp(Row(a, 2).normalized().dot(pose.axis), -1.0f, 1.0f));
    return pose;
}

bool PastLimits(const wem::PhysicsJoint& joint, const JointPose& pose) {
    const bool twisted =
        joint.limitEnabled && (pose.twist < joint.lower - kLimitSlack || pose.twist > joint.upper + kLimitSlack);
    switch (joint.kind) {
    case wem::JointKind::ConeTwist:
        return twisted || pose.swing > std::clamp(joint.cone, kMinCone, kMaxCone) + kLimitSlack;
    case wem::JointKind::Revolute:
        return twisted;
    default:
        return false;
    }
}

template <class Record>
Record* FindRecord(std::vector<Record>& records, u32 id) {
    const auto found = std::find_if(records.begin(), records.end(), [id](const Record& r) { return r.id == id; });
    return found == records.end() ? nullptr : &*found;
}

bool Picked(const edit::PhysicsViewOptions& view, u32 id) {
    return std::find(view.picked.begin(), view.picked.end(), id) != view.picked.end();
}

/// The model-space ends of a capsule shape on a node at @p frame.
std::pair<Vector3f, Vector3f> Ends(const wem::PhysicsShape& shape, const Matrix44f& frame) {
    const auto [a, b] = wem::CapsuleEnds(shape);
    return {transform_point(a, frame), transform_point(b, frame)};
}

} // namespace

PhysicsOverlay::PhysicsOverlay(UiContext& ctx) : ctx_(ctx) {}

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
    handles_.clear();
    wantsMouse_ = false;
    hovered_ = 0;
    segments_.clear();
}

void PhysicsOverlay::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    model::Actor* actor = app.Playback().FocusActor();
    if ((session ? session->Serial() : 0) != sessionSerial_) {
        moving_ = stroking_ = limiting_ = false;
        sessionSerial_ = session ? session->Serial() : 0;
    }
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
    live_ = !preview.empty();
    frames_.resize(model.nodes.size());
    for (u32 n = 0; n < frames_.size(); ++n)
        frames_[n] = n < preview.size() ? preview[n] : edit::RestFrame(model.nodes, n);

    const ImGuiIO& io = ImGui::GetIO();
    const bool blocked = io.WantCaptureMouse || io.KeyAlt;
    Draw(*session);
    // The first to take the button has it: a brush, a pull, the gizmo, a pick.
    bool taken = RunBrush(*session, blocked);
    taken = taken || RunGrab(*session, blocked);
    taken = RunLimits(*session, blocked || taken) || taken;
    taken = RunGizmo(*session, blocked || taken) || taken;
    if (!taken) {
        RunPick(*session, blocked);
    } else {
        hovered_ = 0;
        hoveredNode_ = wem::kInvalidNode;
    }
    wantsMouse_ = !blocked && ImGui::IsMousePosValid();
}

void PhysicsOverlay::Line(const Vector3f& a, const Vector3f& b, u32 rgba, u32 id, u32 shape) {
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const Vector3f ra = transform_point(a, toRender_), rb = transform_point(b, toRender_);
    overlay.AddLine(ra, rb, Ink(rgba));
    overlay.AddLine(ra, rb, Ink(Dim(rgba)), renderer::OverlayDepth::Behind);
    Segment segment{id, shape, {}, {}};
    if (id != 0 && tools::WorldToScreen(camera_, ra, &segment.a) && tools::WorldToScreen(camera_, rb, &segment.b))
        segments_.push_back(segment);
}

void PhysicsOverlay::Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba,
                            u32 id, u32 shape, f32 from, f32 to) {
    Vector3f last = centre + (u * std::cos(from) + v * std::sin(from)) * radius;
    for (u32 step = 1; step <= kCircleSteps; ++step) {
        const f32 t = from + (to - from) * static_cast<f32>(step) / static_cast<f32>(kCircleSteps);
        const Vector3f at = centre + (u * std::cos(t) + v * std::sin(t)) * radius;
        Line(last, at, rgba, id, shape);
        last = at;
    }
}

void PhysicsOverlay::Draw(edit::EditSession& session) {
    segments_.clear();
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const auto ink = [&](u32 id, u32 base) {
        const bool picked = Picked(view, id), hovered = hovered_ == id;
        return picked && hovered ? edit::kSelectedHoveredRgba
               : picked          ? edit::kSelectedRgba
               : hovered         ? edit::kHoveredRgba
                                 : base;
    };
    const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };
    const auto capsule = [&](const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba, u32 id, u32 shape) {
        const Vector3f along = b - a;
        const auto [u, v] = Square(along);
        const Vector3f z = along.length() > 1e-6f ? along.normalized() : Vector3f{0, 0, 1};
        if (along.length() <= 1e-6f) {
            Circle(a, u, v, radius, rgba, id, shape);
            Circle(a, u, z, radius, rgba, id, shape);
            Circle(a, v, z, radius, rgba, id, shape);
            return;
        }
        Circle(a, u, v, radius, rgba, id, shape);
        Circle(b, u, v, radius, rgba, id, shape);
        for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
            Line(a + side * radius, b + side * radius, rgba, id, shape);
        // The caps: half circles over each end, in two planes.
        Circle(b, u, z, radius, rgba, id, shape, 0.0f, kPi);
        Circle(b, v, z, radius, rgba, id, shape, 0.0f, kPi);
        Circle(a, u, z * -1.0f, radius, rgba, id, shape, 0.0f, kPi);
        Circle(a, v, z * -1.0f, radius, rgba, id, shape, 0.0f, kPi);
    };

    for (const wem::PhysicsBody& body : model.physics.bodies) {
        const u32 base = body.motion == wem::BodyMotion::Dynamic   ? kDynamic
                         : body.motion == wem::BodyMotion::Kinematic ? kKinematic
                                                                     : kStatic;
        const u32 rgba = ink(body.id, base);
        const Matrix44f node = frameOf(body.node);
        for (u32 s = 0; s < body.shapes.size(); ++s) {
            const wem::PhysicsShape& shape = body.shapes[s];
            const Matrix44f frame = shape.transform * node;
            const f32 scale = ScaleOf(node);
            switch (shape.kind) {
            case wem::PhysicsShapeKind::Capsule: {
                const auto [a, b] = Ends(shape, node);
                capsule(a, b, shape.radius * scale, rgba, body.id, s);
                break;
            }
            case wem::PhysicsShapeKind::Sphere:
                capsule(Origin(frame), Origin(frame), shape.radius * ScaleOf(frame), rgba, body.id, s);
                break;
            case wem::PhysicsShapeKind::Cylinder: {
                const Vector3f z = Row(frame, 2) * (shape.length * 0.5f);
                const Vector3f u = Row(frame, 0).normalized(), v = Row(frame, 1).normalized();
                const f32 radius = shape.radius * ScaleOf(frame);
                Circle(Origin(frame) + z, u, v, radius, rgba, body.id, s);
                Circle(Origin(frame) - z, u, v, radius, rgba, body.id, s);
                for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
                    Line(Origin(frame) - z + side * radius, Origin(frame) + z + side * radius, rgba, body.id, s);
                break;
            }
            case wem::PhysicsShapeKind::Box: {
                std::array<Vector3f, 8> corner;
                for (u32 k = 0; k < 8; ++k)
                    corner[k] = transform_point(Vector3f{(k & 1) ? shape.halfExtents.x : -shape.halfExtents.x,
                                                         (k & 2) ? shape.halfExtents.y : -shape.halfExtents.y,
                                                         (k & 4) ? shape.halfExtents.z : -shape.halfExtents.z},
                                                frame);
                for (u32 k = 0; k < 8; ++k)
                    for (const u32 bit : {1u, 2u, 4u})
                        if ((k & bit) == 0)
                            Line(corner[k], corner[k | bit], rgba, body.id, s);
                break;
            }
            case wem::PhysicsShapeKind::ConvexHull: {
                // Each point to its two nearest: enough to read the hull by.
                std::vector<Vector3f> points;
                for (const Vector3f& p : shape.points)
                    points.push_back(transform_point(p, frame));
                for (usize i = 0; i < points.size(); ++i) {
                    std::array<usize, 2> near{i, i};
                    std::array<f32, 2> best{1e30f, 1e30f};
                    for (usize j = 0; j < points.size(); ++j) {
                        const f32 d = (points[j] - points[i]).length();
                        if (j == i)
                            continue;
                        if (d < best[0]) {
                            best[1] = best[0], near[1] = near[0];
                            best[0] = d, near[0] = j;
                        } else if (d < best[1]) {
                            best[1] = d, near[1] = j;
                        }
                    }
                    for (const usize j : near)
                        if (j > i)
                            Line(points[i], points[j], rgba, body.id, s);
                }
                break;
            }
            case wem::PhysicsShapeKind::TriangleMesh:
                for (usize t = 0; t + 2 < shape.triangles.size(); t += 3)
                    for (usize k = 0; k < 3; ++k) {
                        const u32 i = shape.triangles[t + k], j = shape.triangles[t + (k + 1) % 3];
                        if (i < shape.vertices.size() && j < shape.vertices.size())
                            Line(transform_point(shape.vertices[i], frame), transform_point(shape.vertices[j], frame),
                                 rgba, body.id, s);
                    }
                break;
            default:
                break;
            }
        }
    }

    handles_.clear();
    if (view.showJoints) {
        const u32 focus = view.picked.empty() ? 0 : view.picked.back();
        const Matrix44f toDoc = Matrix44f::inverse(toRender_);
        const f32 docPerRender = transform_normal(Vector3f{1, 0, 0}, toDoc).length();
        for (const wem::PhysicsJoint& joint : model.physics.joints) {
            const wem::PhysicsBody* a = model.physics.body(joint.bodyA);
            const wem::PhysicsBody* b = model.physics.body(joint.bodyB);
            if (a == nullptr || b == nullptr)
                continue;
            const Matrix44f frame = joint.frameA * frameOf(a->node);
            const Vector3f at = Origin(frame);
            const Vector3f x = Row(frame, 0).normalized(), y = Row(frame, 1).normalized(),
                           z = Row(frame, 2).normalized();
            const bool focused = joint.id == focus;
            // Screen-sized: a joint has no size of its own. The picked one is
            // drawn larger, for its handles.
            const f32 reach = docPerRender * tools::WorldSizeForPixels(camera_, transform_point(at, toRender_),
                                                                       (focused ? 60.0f : 36.0f) * ImGuiDpiScale());
            const u32 rgba = ink(joint.id, kJoint);
            // Where B stands against the limits, while the preview moves it.
            const JointPose now = JointPoseOf(frame, joint.frameB * frameOf(b->node));
            const u32 live = PastLimits(joint, now) ? kPast : kLive;
            const bool handles = focused && !live_;
            const auto handle = [&](Handle::Limit limit, const Vector3f& where) {
                ImVec2 screen;
                if (handles && tools::WorldToScreen(camera_, transform_point(where, toRender_), &screen))
                    handles_.push_back(Handle{limit, joint.id, screen});
            };
            const auto around = [&](f32 angle, f32 radius) {
                return at + (x * std::cos(angle) + y * std::sin(angle)) * radius;
            };
            switch (joint.kind) {
            case wem::JointKind::ConeTwist: {
                const f32 cone = std::clamp(joint.cone, kMinCone, kMaxCone);
                const Vector3f rim = at + z * (reach * std::cos(cone));
                const f32 wide = reach * std::sin(cone);
                Circle(rim, x, y, wide, rgba, joint.id);
                for (const Vector3f& side : {x, y, x * -1.0f, y * -1.0f})
                    Line(at, rim + side * wide, rgba, joint.id);
                handle(Handle::Limit::Cone, rim + x * wide);
                // The twist B's frame may turn about the axis, from A's +X.
                const f32 twist = reach * 0.45f;
                if (joint.limitEnabled) {
                    Circle(at, x, y, twist, rgba, joint.id, 0, joint.lower, joint.upper);
                    Line(at, around(joint.lower, twist), rgba, joint.id);
                    Line(at, around(joint.upper, twist), rgba, joint.id);
                    handle(Handle::Limit::Lower, around(joint.lower, twist));
                    handle(Handle::Limit::Upper, around(joint.upper, twist));
                }
                if (live_) {
                    Line(at, at + now.axis * reach, live, 0);
                    Line(at, around(now.twist, twist), live, 0);
                }
                break;
            }
            case wem::JointKind::Revolute: {
                // The hinge's axis, and the arc its bone may sweep from rest (+X).
                Line(at - z * (reach * 0.3f), at + z * (reach * 0.3f), rgba, joint.id);
                const f32 arc = reach * 0.7f;
                const f32 low = joint.limitEnabled ? joint.lower : -kPi, high = joint.limitEnabled ? joint.upper : kPi;
                Circle(at, x, y, arc, rgba, joint.id, 0, low, high);
                Line(at, around(low, arc), rgba, joint.id);
                Line(at, around(high, arc), rgba, joint.id);
                Line(around(0.0f, arc * 0.8f), around(0.0f, arc * 1.15f), rgba, joint.id);
                if (joint.limitEnabled) {
                    handle(Handle::Limit::Lower, around(joint.lower, arc));
                    handle(Handle::Limit::Upper, around(joint.upper, arc));
                }
                if (live_)
                    Line(at, around(now.twist, arc), live, 0);
                break;
            }
            case wem::JointKind::Prismatic:
                Line(at + z * joint.lower, at + z * joint.upper, rgba, joint.id);
                break;
            case wem::JointKind::Weld:
                for (const Vector3f& side : {x, y, z})
                    Line(at - side * (reach * 0.2f), at + side * (reach * 0.2f), rgba, joint.id);
                break;
            default:
                Circle(at, x, y, reach * 0.25f, rgba, joint.id);
                Circle(at, x, z, reach * 0.25f, rgba, joint.id);
                break;
            }
        }
    }

    for (const wem::ClothCollider& collider : model.physics.colliders) {
        const Matrix44f frame =
            collider.transform * (collider.node < frames_.size() ? frameOf(collider.node) : Matrix44f::identity());
        const u32 rgba = ink(collider.id, kCollider);
        const Vector3f z = Row(frame, 2).normalized();
        if (collider.kind == wem::ClothColliderKind::Capsule) {
            const f32 half = collider.length * 0.5f * Row(frame, 2).length();
            capsule(Origin(frame) - z * half, Origin(frame) + z * half, collider.radius * ScaleOf(frame), rgba,
                    collider.id, 0);
        } else {
            const Vector3f u = Row(frame, 0).normalized() * collider.radius, v = Row(frame, 1).normalized() * collider.radius;
            const Vector3f o = Origin(frame);
            Line(o - u - v, o + u - v, rgba, collider.id);
            Line(o + u - v, o + u + v, rgba, collider.id);
            Line(o + u + v, o - u + v, rgba, collider.id);
            Line(o - u + v, o - u - v, rgba, collider.id);
            Line(o, o + z * collider.radius, rgba, collider.id);
        }
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const f32 dot = 2.5f * ImGuiDpiScale();
    // A dot on every bone: what *Add body* and *Add collider* are aimed by.
    nodeDots_.clear();
    for (u32 n = 0; n < model.nodes.size() && n < frames_.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        ImVec2 at;
        if (node.removed || node.kind != wem::NodeKind::Bone ||
            !tools::WorldToScreen(camera_, transform_point(Origin(frames_[n]), toRender_), &at))
            continue;
        nodeDots_.push_back({n, at});
        const bool picked = std::find(view.nodes.begin(), view.nodes.end(), n) != view.nodes.end();
        // The inks are ImGui's packing too.
        const ImU32 colour = picked              ? edit::kSelectedRgba
                             : hoveredNode_ == n ? edit::kHoveredRgba
                                                 : IM_COL32(200, 200, 210, 160);
        dl->AddCircleFilled(at, picked || hoveredNode_ == n ? dot * 1.6f : dot, colour, 10);
    }
    if (!view.showCloth)
        return;
    for (const wem::Cloth& cloth : model.physics.cloths) {
        if (cloth.cage.mesh >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[cloth.cage.mesh];
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
        const geom::FaceSet& faces = mesh.faceSet();
        const std::span<const u32> sections = mesh.faceSections();
        const u32 rgba = ink(cloth.id, kCage);
        std::size_t corner = 0;
        for (std::size_t f = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f) {
            if (f >= sections.size() || sections[f] != cloth.cage.section)
                continue;
            for (u32 k = 0; k < faces.faceValence[f]; ++k) {
                const u32 i = faces.cornerVertex[corner + k];
                const u32 j = faces.cornerVertex[corner + (k + 1) % faces.faceValence[f]];
                // Each edge once: the half with the lower index first.
                if (i < j && j < positions.size())
                    Line(positions[i], positions[j], rgba, cloth.id);
            }
        }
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

std::optional<Matrix44f> PhysicsOverlay::GizmoFrameOf(const edit::EditSession& session) const {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    if (view.picked.empty())
        return std::nullopt;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 id = view.picked.back();
    const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };
    if (const wem::PhysicsBody* body = model.physics.body(id)) {
        if (view.shape >= body->shapes.size())
            return std::nullopt;
        const wem::PhysicsShape& shape = body->shapes[view.shape];
        if (shape.kind == wem::PhysicsShapeKind::Capsule) {
            const auto [a, b] = Ends(shape, frameOf(body->node));
            return FrameAlong((a + b) * 0.5f, b - a);
        }
        return shape.transform * frameOf(body->node);
    }
    if (const wem::PhysicsJoint* joint = model.physics.joint(id)) {
        const wem::PhysicsBody* a = model.physics.body(joint->bodyA);
        return a != nullptr ? std::optional<Matrix44f>(joint->frameA * frameOf(a->node)) : std::nullopt;
    }
    if (const wem::ClothCollider* collider = model.physics.collider(id))
        return collider->transform * frameOf(collider->node);
    return std::nullopt;
}

bool PhysicsOverlay::RunGizmo(edit::EditSession& session, bool blocked) {
    // The gizmo moves the document, which the preview does not stand at.
    if (!ctx_.app.Edit().PhysicsPreviewFrames().empty() || session.PhysicsView().brush !=
                                                               edit::PhysicsViewOptions::Brush::None) {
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
    if (moving_ && (result.changed || result.began)) {
        // Every frame from the grab: the record as it was, through the whole drag.
        edit::WritePhysics(document, movingBefore_, m);
        wem::PhysicsSet& physics = document.models[m].physics;
        const u32 id = session.PhysicsView().picked.back();
        const Matrix44f delta = toRender_ * result.delta * Matrix44f::inverse(toRender_);
        const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };
        const f32 across = (result.scale.x + result.scale.y) * 0.5f;
        if (wem::PhysicsBody* body = physics.body(id); body && session.PhysicsView().shape < body->shapes.size()) {
            wem::PhysicsShape& shape = body->shapes[session.PhysicsView().shape];
            const Matrix44f node = frameOf(body->node);
            const Matrix44f back = Matrix44f::inverse(node);
            if (shape.kind == wem::PhysicsShapeKind::Capsule) {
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
            } else {
                shape.transform = shape.transform * node * delta * back;
            }
        } else if (wem::PhysicsJoint* joint = FindRecord(physics.joints, id); joint && !scaling) {
            const wem::PhysicsBody* a = physics.body(joint->bodyA);
            const wem::PhysicsBody* b = physics.body(joint->bodyB);
            if (a && b) {
                const Matrix44f moved = movingFrame_ * delta;
                joint->frameA = moved * Matrix44f::inverse(frameOf(a->node));
                joint->frameB = moved * Matrix44f::inverse(frameOf(b->node));
            }
        } else if (wem::ClothCollider* collider = FindRecord(physics.colliders, id)) {
            if (scaling) {
                collider->radius *= across;
                collider->length *= result.scale.z;
            } else {
                const Matrix44f node = frameOf(collider->node);
                collider->transform = collider->transform * node * delta * Matrix44f::inverse(node);
            }
        }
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
    if (live_ || session.PhysicsView().brush != edit::PhysicsViewOptions::Brush::None) {
        if (limiting_) {
            edit::WritePhysics(document, limitBefore_, m);
            limiting_ = false;
        }
        return false;
    }
    hoveredHandle_ = -1;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (!limiting_ && !blocked && ImGui::IsMousePosValid()) {
        f32 nearest = kPickPixels * ImGuiDpiScale();
        for (usize h = 0; h < handles_.size(); ++h) {
            const f32 d = std::hypot(handles_[h].at.x - mouse.x, handles_[h].at.y - mouse.y);
            if (d < nearest) {
                nearest = d;
                hoveredHandle_ = static_cast<i32>(h);
            }
        }
    }
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const f32 dot = 4.0f * ImGuiDpiScale();
    for (usize h = 0; h < handles_.size(); ++h) {
        const bool lit = static_cast<i32>(h) == hoveredHandle_ ||
                         (limiting_ && handles_[h].joint == limitHandle_.joint && handles_[h].limit == limitHandle_.limit);
        dl->AddCircleFilled(handles_[h].at, lit ? dot * 1.4f : dot, lit ? edit::kHoveredRgba : IM_COL32(240, 240, 240, 255),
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
        limitFrame_ = joint->frameA * edit::RestFrame(model.nodes, a->node);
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
    tools::ScreenToRay(camera_, mouse, &origin, &direction);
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
    switch (limitHandle_.limit) {
    case Handle::Limit::Cone:
        joint->cone = std::clamp(angle, kMinCone, kMaxCone);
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
        const auto positions =
            model.meshes[cloth.cage.mesh].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const std::vector<u8> cage = edit::CageVertices(model, cloth);
        std::vector<u32> under;
        for (u32 v = 0; v < cage.size() && v < positions.size(); ++v) {
            ImVec2 at;
            if (cage[v] != 0 && tools::WorldToScreen(camera_, transform_point(positions[v], toRender_), &at) &&
                std::hypot(at.x - mouse.x, at.y - mouse.y) <= radius)
                under.push_back(v);
        }
        changed += edit::WritePins(model, cloth.cage.mesh, under, view.brush == edit::PhysicsViewOptions::Brush::Free);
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
        const wem::PhysicsBody* body = model.physics.body(hovered_);
        if (body == nullptr || body->node >= frames_.size())
            return false;
        grabbing_ = true;
        grabNode_ = body->node;
        grabPoint_ = transform_point(Origin(frames_[body->node]), toRender_);
        session.PhysicsView().picked = {body->id};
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

void PhysicsOverlay::RunPick(edit::EditSession& session, bool blocked) {
    hovered_ = 0;
    hoveredNode_ = wem::kInvalidNode;
    if (blocked || !ImGui::IsMousePosValid())
        return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // A bone's dot first: it is small, and a line through it would hide it.
    f32 nearest = kPickPixels * ImGuiDpiScale();
    for (const NodeDot& dot : nodeDots_) {
        const f32 d = std::hypot(dot.at.x - mouse.x, dot.at.y - mouse.y);
        if (d < nearest) {
            nearest = d;
            hoveredNode_ = dot.node;
        }
    }
    if (hoveredNode_ == wem::kInvalidNode) {
        for (const Segment& segment : segments_) {
            const f32 d = DistanceToSegment(mouse, segment.a, segment.b);
            if (d < nearest) {
                nearest = d;
                hovered_ = segment.id;
                hoveredShape_ = segment.shape;
            }
        }
    }
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    edit::PhysicsViewOptions& view = session.PhysicsView();
    if (hoveredNode_ != wem::kInvalidNode) {
        const auto found = std::find(view.nodes.begin(), view.nodes.end(), hoveredNode_);
        if (!ImGui::GetIO().KeyCtrl)
            view.nodes = {hoveredNode_};
        else if (found != view.nodes.end())
            view.nodes.erase(found);
        else
            view.nodes.push_back(hoveredNode_);
        return;
    }
    // Ctrl adds or takes away, as a node pick does.
    if (ImGui::GetIO().KeyCtrl) {
        const auto found = std::find(view.picked.begin(), view.picked.end(), hovered_);
        if (found != view.picked.end())
            view.picked.erase(found);
        else if (hovered_ != 0)
            view.picked.push_back(hovered_);
    } else {
        view.picked.clear();
        if (hovered_ != 0)
            view.picked.push_back(hovered_);
    }
    view.shape = hoveredShape_;
}

void PhysicsOverlay::DeletePicked() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PhysicsView().picked.empty())
        return;
    const std::vector<u32> picked = session->PhysicsView().picked;
    if (session->Commit(edit::RemoveRecords(session->Document(), session->ModelIndex(), picked)))
        session->PhysicsView().picked.clear();
}

} // namespace whiteout::flakes

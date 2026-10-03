#include "ui/physics_overlay.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/node_edits.h"
#include "edit/node_shapes.h"
#include "edit/physics_forces.h"
#include "edit/select_combine.h"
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
namespace model = renderer::model;
using Kind = edit::PhysicsPick::Kind;

constexpr u32 Rgba(u32 r, u32 g, u32 b) {
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

// What each record is drawn in until a state repaints it.
constexpr u32 kDynamic = Rgba(90, 170, 255);
constexpr u32 kKinematic = Rgba(210, 200, 120);
constexpr u32 kStatic = Rgba(140, 140, 146);
// The picked joint's axes, Blizzard's (R§12.2): +Z the axis, +X the zero
// spoke, +Y up.
constexpr u32 kAxisX = Rgba(230, 80, 80);
constexpr u32 kAxisY = Rgba(110, 220, 110);
constexpr u32 kAxisZ = Rgba(80, 140, 255);
constexpr u32 kJoint = Rgba(120, 220, 120);
constexpr u32 kCollider = Rgba(230, 110, 230);
constexpr u32 kCage = Rgba(80, 200, 200);
/// A force field, and one that pushes no body (drag, vortex, particles only).
constexpr u32 kField = Rgba(90, 200, 220);
constexpr u32 kFieldIdle = Rgba(96, 128, 136);
/// The world's forces while the test plays.
constexpr u32 kWorld = Rgba(240, 190, 80);
/// What a plan would remove (R§8.1).
constexpr u32 kRemoved = Rgba(150, 50, 44);
/// Where a joint's bone stands in the preview, and past a limit.
constexpr u32 kLive = Rgba(245, 245, 245);
constexpr u32 kPast = Rgba(235, 70, 60);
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
    Draw(*session);
    listHover_.reset();
    // The first to take the button has it: a brush, a pull, the Create tool,
    // a limit handle, the gizmo, a pick.
    bool taken = RunBrush(*session, blocked);
    taken = taken || RunGrab(*session, blocked);
    if (!taken && session->PhysicsView().chooseFaces) {
        RunChooseFaces(*session, blocked);
        return;
    }
    if (!taken && create_.Armed()) {
        RunCreate(*session, blocked);
        return;
    }
    taken = RunShapes(*session, blocked || taken) || taken;
    taken = RunLimits(*session, blocked || taken) || taken;
    taken = RunGizmo(*session, blocked || taken) || taken;
    if (!taken)
        RunPick(*session, blocked);
    else
        hovered_.reset();
    wantsMouse_ = !blocked && ImGui::IsMousePosValid();
}

void PhysicsOverlay::Line(const Vector3f& a, const Vector3f& b, u32 rgba) {
    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const Vector3f ra = transform_point(a, toRender_), rb = transform_point(b, toRender_);
    overlay.AddLine(ra, rb, Ink(rgba));
    overlay.AddLine(ra, rb, Ink(Dim(rgba)), renderer::OverlayDepth::Behind);
}

void PhysicsOverlay::DrawCapsule(const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba) {
    const Vector3f along = b - a;
    const auto [u, v] = Square(along);
    const Vector3f z = along.length() > 1e-6f ? along.normalized() : Vector3f{0, 0, 1};
    if (along.length() <= 1e-6f) {
        Circle(a, u, v, radius, rgba);
        Circle(a, u, z, radius, rgba);
        Circle(a, v, z, radius, rgba);
        return;
    }
    Circle(a, u, v, radius, rgba);
    Circle(b, u, v, radius, rgba);
    for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
        Line(a + side * radius, b + side * radius, rgba);
    // The caps: half circles over each end, in two planes.
    Circle(b, u, z, radius, rgba, 0.0f, kPi);
    Circle(b, v, z, radius, rgba, 0.0f, kPi);
    Circle(a, u, z * -1.0f, radius, rgba, 0.0f, kPi);
    Circle(a, v, z * -1.0f, radius, rgba, 0.0f, kPi);
}

void PhysicsOverlay::DrawShape(const wem::PhysicsShape& shape, const Matrix44f& node, u32 rgba) {
    const Matrix44f frame = shape.transform * node;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule: {
        const auto [a, b] = Ends(shape, node);
        DrawCapsule(a, b, shape.radius * ScaleOf(node), rgba);
        break;
    }
    case wem::PhysicsShapeKind::Sphere:
        DrawCapsule(Origin(frame), Origin(frame), shape.radius * ScaleOf(frame), rgba);
        break;
    case wem::PhysicsShapeKind::Cylinder: {
        const Vector3f z = Row(frame, 2) * (shape.length * 0.5f);
        const Vector3f u = Row(frame, 0).normalized(), v = Row(frame, 1).normalized();
        const f32 radius = shape.radius * ScaleOf(frame);
        Circle(Origin(frame) + z, u, v, radius, rgba);
        Circle(Origin(frame) - z, u, v, radius, rgba);
        for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
            Line(Origin(frame) - z + side * radius, Origin(frame) + z + side * radius, rgba);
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
                    Line(corner[k], corner[k | bit], rgba);
        break;
    }
    case wem::PhysicsShapeKind::ConvexHull: {
        std::vector<Vector3f> points;
        for (const Vector3f& p : shape.points)
            points.push_back(transform_point(p, frame));
        std::vector<std::array<u32, 3>> triangles;
        if (!m3::HullTriangles(shape.points, triangles)) {
            // No faces to draw, a flat hull's or one with a point off the
            // map: every point to every other, few as such hulls have.
            for (usize i = 0; i < points.size(); ++i)
                for (usize j = i + 1; j < points.size(); ++j)
                    Line(points[i], points[j], rgba);
            break;
        }
        // Its faces' edges, less those between two triangles of one flat face.
        struct Edge {
            u32 a, b;
            Vector3f normal;
        };
        std::vector<Edge> edges;
        for (const std::array<u32, 3>& t : triangles) {
            const Vector3f& o = shape.points[t[0]];
            const Vector3f normal = cross(shape.points[t[1]] - o, shape.points[t[2]] - o).normalized();
            for (u32 k = 0; k < 3; ++k)
                edges.push_back({std::min(t[k], t[(k + 1) % 3]), std::max(t[k], t[(k + 1) % 3]), normal});
        }
        std::sort(edges.begin(), edges.end(),
                  [](const Edge& x, const Edge& y) { return x.a != y.a ? x.a < y.a : x.b < y.b; });
        for (usize e = 0; e < edges.size();) {
            const bool paired = e + 1 < edges.size() && edges[e + 1].a == edges[e].a && edges[e + 1].b == edges[e].b;
            if (!paired || !(edges[e].normal.dot(edges[e + 1].normal) > 0.9999f))
                Line(points[edges[e].a], points[edges[e].b], rgba);
            e += paired ? 2 : 1;
        }
        break;
    }
    case wem::PhysicsShapeKind::TriangleMesh:
        for (usize t = 0; t + 2 < shape.triangles.size(); t += 3)
            for (usize k = 0; k < 3; ++k) {
                const u32 i = shape.triangles[t + k], j = shape.triangles[t + (k + 1) % 3];
                if (i < shape.vertices.size() && j < shape.vertices.size())
                    Line(transform_point(shape.vertices[i], frame), transform_point(shape.vertices[j], frame), rgba);
            }
        break;
    default:
        break;
    }
}

void PhysicsOverlay::Arrow(const Vector3f& a, const Vector3f& b, u32 rgba) {
    Line(a, b, rgba);
    const Vector3f along = b - a;
    const f32 length = along.length();
    if (length <= 1e-6f)
        return;
    const auto [u, v] = Square(along);
    const Vector3f back = along * (-0.25f);
    Line(b, b + back + u * (length * 0.12f), rgba);
    Line(b, b + back - u * (length * 0.12f), rgba);
    Line(b, b + back + v * (length * 0.12f), rgba);
}

void PhysicsOverlay::DrawField(const wem::ForceFieldPayload& field, const Matrix44f& frame, u32 rgba) {
    const Vector3f o = Origin(frame);
    const Vector3f u = Row(frame, 0).normalized(), v = Row(frame, 1).normalized(), z = Row(frame, 2).normalized();
    const f32 s = ScaleOf(frame);
    const f32 w = std::max(field.width * s, 1e-3f);
    f32 reach = w;
    switch (field.volume) {
    case wem::ForceVolume::Sphere:
        Circle(o, u, v, w, rgba);
        Circle(o, u, z, w, rgba);
        Circle(o, v, z, w, rgba);
        break;
    case wem::ForceVolume::Hemisphere:
        Circle(o, u, v, w, rgba);
        Circle(o, u, z, w, rgba, 0.0f, kPi);
        Circle(o, v, z, w, rgba, 0.0f, kPi);
        break;
    case wem::ForceVolume::Cone: {
        const f32 angle = edit::ConeAngle(field);
        const Vector3f rim = o + z * (w * std::cos(angle));
        const f32 wide = w * std::sin(angle);
        Circle(rim, u, v, wide, rgba);
        for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
            Line(o, rim + side * wide, rgba);
        break;
    }
    case wem::ForceVolume::Cylinder: {
        const Vector3f h = z * (field.height * s);
        Circle(o + h, u, v, w, rgba);
        Circle(o - h, u, v, w, rgba);
        for (const Vector3f& side : {u, v, u * -1.0f, v * -1.0f})
            Line(o - h + side * w, o + h + side * w, rgba);
        reach = std::max(w, field.height * s);
        break;
    }
    case wem::ForceVolume::Box: {
        // Across X its whole width, along Y and up Z twice its length and height.
        const Vector3f half{field.width * 0.5f * s, field.length * s, field.height * s};
        std::array<Vector3f, 8> corner;
        for (u32 k = 0; k < 8; ++k)
            corner[k] = o + u * ((k & 1) ? half.x : -half.x) + v * ((k & 2) ? half.y : -half.y) +
                        z * ((k & 4) ? half.z : -half.z);
        for (u32 k = 0; k < 8; ++k)
            for (const u32 bit : {1u, 2u, 4u})
                if ((k & bit) == 0)
                    Line(corner[k], corner[k | bit], rgba);
        reach = std::max({half.x, half.y, half.z});
        break;
    }
    default:
        break;
    }
    // What it does: along its axis, out of its middle (in when it pulls),
    // round its axis, or against what moves through it.
    const f32 a = reach * 0.6f;
    const bool box = field.volume == wem::ForceVolume::Box;
    if (field.kind == wem::ForceKind::Directional) {
        Arrow(o - z * a, o + z * a, rgba);
        Arrow(o - z * a + u * (a * 0.5f), o + z * a + u * (a * 0.5f), rgba);
        Arrow(o - z * a - u * (a * 0.5f), o + z * a - u * (a * 0.5f), rgba);
    } else if (field.kind == wem::ForceKind::Radial || (box && field.kind == wem::ForceKind::Vortex)) {
        const bool pulls = field.strength < 0.0f;
        for (const Vector3f& d : {u, v, z, u * -1.0f, v * -1.0f, z * -1.0f})
            pulls ? Arrow(o + d * a, o + d * (a * 0.35f), rgba) : Arrow(o + d * (a * 0.35f), o + d * a, rgba);
    } else if (field.kind == wem::ForceKind::Vortex) {
        Circle(o, u, v, a * 0.6f, rgba, 0.0f, kPi * 1.6f);
        Arrow(o + (u * std::cos(kPi * 1.5f) + v * std::sin(kPi * 1.5f)) * (a * 0.6f),
              o + (u * std::cos(kPi * 1.6f) + v * std::sin(kPi * 1.6f)) * (a * 0.6f), rgba);
    } else {
        for (const f32 k : {-0.3f, 0.3f})
            Line(o + u * (a * k) - v * (a * 0.4f), o + u * (a * k) + v * (a * 0.4f), rgba);
    }
}

void PhysicsOverlay::Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba,
                            f32 from, f32 to) {
    Vector3f last = centre + (u * std::cos(from) + v * std::sin(from)) * radius;
    for (u32 step = 1; step <= kCircleSteps; ++step) {
        const f32 t = from + (to - from) * static_cast<f32>(step) / static_cast<f32>(kCircleSteps);
        const Vector3f at = centre + (u * std::cos(t) + v * std::sin(t)) * radius;
        Line(last, at, rgba);
        last = at;
    }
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
        return picked && hovered ? edit::kSelectedHoveredRgba
               : picked          ? edit::kSelectedRgba
               : hovered         ? edit::kHoveredRgba
                                 : base;
    };
    const auto frameOf = [&](u32 node) { return node < frames_.size() ? frames_[node] : Matrix44f::identity(); };
    const auto capsule = [&](const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba) {
        DrawCapsule(a, b, radius, rgba);
    };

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
    for (const wem::PhysicsBody& body : model.physics.bodies) {
        if (Hidden(view, body.id))
            continue;
        const std::size_t index = static_cast<std::size_t>(&body - model.physics.bodies.data());
        u32 base = body.motion == wem::BodyMotion::Dynamic     ? kDynamic
                   : body.motion == wem::BodyMotion::Kinematic ? kKinematic
                                                               : kStatic;
        if (edit::BodyStateOf(body) == edit::BodyState::Inherit)
            base = moving[index] != 0 ? kDynamic : kKinematic;
        if (index < switched.size() && base != kStatic)
            base = switched[index].active ? kDynamic : kKinematic;
        const u32 rgba =
            ink({Kind::Body, body.id}, base, std::find(rigged.begin(), rigged.end(), body.id) != rigged.end());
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
    if (view.showJoints) {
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
            const bool focused = primary != nullptr && *primary == self;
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
            const bool handles = focused && !live_;
            const auto handle = [&](Handle::Limit limit, const Vector3f& where) {
                ImVec2 point;
                if (handles && tools::WorldToScreen(camera_, transform_point(where, toRender_), &point))
                    handles_.push_back(Handle{limit, joint.id, point});
            };
            const auto around = [&](f32 angle, f32 radius) {
                return at + (x * std::cos(angle) + y * std::sin(angle)) * radius;
            };
            switch (joint.kind) {
            case wem::JointKind::ConeTwist: {
                const f32 cone = std::clamp(joint.cone, edit::kMinCone, edit::kMaxCone);
                const Vector3f rim = at + z * (reach * std::cos(cone));
                const f32 wide = reach * std::sin(cone);
                Circle(rim, x, y, wide, rgba);
                for (const Vector3f& side : {x, y, x * -1.0f, y * -1.0f})
                    Line(at, rim + side * wide, rgba);
                handle(Handle::Limit::Cone, rim + x * wide);
                // The twist B's frame may turn about the axis, from A's +X.
                const f32 twist = reach * 0.45f;
                if (joint.limitEnabled) {
                    Circle(at, x, y, twist, rgba, joint.lower, joint.upper);
                    Line(at, around(joint.lower, twist), rgba);
                    Line(at, around(joint.upper, twist), rgba);
                    handle(Handle::Limit::Lower, around(joint.lower, twist));
                    handle(Handle::Limit::Upper, around(joint.upper, twist));
                }
                if (live_) {
                    Line(at, at + now.axis * reach, live);
                    Line(at, around(now.twist, twist), live);
                }
                if (live_ && hovered_ && *hovered_ == self) {
                    char readout[96];
                    std::snprintf(readout, sizeof readout, i18n::tr("physics.readout.live"),
                                  static_cast<double>(now.swing * kDegrees), static_cast<double>(now.twist * kDegrees));
                    ui::DrawPointerHint(ImGui::GetForegroundDrawList(), readout, ui::kPointerWaiting);
                }
                break;
            }
            case wem::JointKind::Revolute: {
                // The hinge's axis, and the arc its bone may sweep from rest (+X).
                Line(at - z * (reach * 0.3f), at + z * (reach * 0.3f), rgba);
                const f32 arc = reach * 0.7f;
                const f32 low = joint.limitEnabled ? joint.lower : -kPi, high = joint.limitEnabled ? joint.upper : kPi;
                Circle(at, x, y, arc, rgba, low, high);
                Line(at, around(low, arc), rgba);
                Line(at, around(high, arc), rgba);
                Line(around(0.0f, arc * 0.8f), around(0.0f, arc * 1.15f), rgba);
                if (joint.limitEnabled) {
                    handle(Handle::Limit::Lower, around(joint.lower, arc));
                    handle(Handle::Limit::Upper, around(joint.upper, arc));
                }
                if (live_)
                    Line(at, around(now.twist, arc), live);
                break;
            }
            case wem::JointKind::Prismatic:
                Line(at + z * joint.lower, at + z * joint.upper, rgba);
                break;
            case wem::JointKind::Weld:
                for (const Vector3f& side : {x, y, z})
                    Line(at - side * (reach * 0.2f), at + side * (reach * 0.2f), rgba);
                break;
            default:
                Circle(at, x, y, reach * 0.25f, rgba);
                Circle(at, x, z, reach * 0.25f, rgba);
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
        const u32 rgba = ink({Kind::Collider, collider.id}, kCollider);
        const Vector3f z = Row(frame, 2).normalized();
        if (collider.kind == wem::ClothColliderKind::Capsule) {
            const f32 half = collider.length * 0.5f * Row(frame, 2).length();
            capsule(Origin(frame) - z * half, Origin(frame) + z * half, collider.radius * ScaleOf(frame), rgba);
        } else {
            const Vector3f u = Row(frame, 0).normalized() * collider.radius,
                           v = Row(frame, 1).normalized() * collider.radius;
            const Vector3f o = Origin(frame);
            Line(o - u - v, o + u - v, rgba);
            Line(o + u - v, o + u + v, rgba);
            Line(o + u + v, o - u + v, rgba);
            Line(o - u + v, o - u - v, rgba);
            Line(o, o + z * collider.radius, rgba);
        }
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
    const bool bones = points_ || (view.filter & edit::kPickBones) != 0;
    const bool allDots = points_ || view.filter == edit::kPickBones;
    for (u32 n = 0; bones && n < model.nodes.size() && n < frames_.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        const bool kind = node.kind == wem::NodeKind::Bone || (points_ && node.kind == wem::NodeKind::Helper);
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
    if (view.showCloth) {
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
            const geom::FaceSet& faces = mesh.faceSet();
            const std::span<const u32> sections = mesh.faceSections();
            const u32 rgba = ink({Kind::Cloth, cloth.id}, kCage);
            std::size_t corner = 0;
            for (std::size_t f = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f) {
                if (f >= sections.size() || sections[f] != cloth.cage.section)
                    continue;
                for (u32 k = 0; k < faces.faceValence[f]; ++k) {
                    const u32 i = faces.cornerVertex[corner + k];
                    const u32 j = faces.cornerVertex[corner + (k + 1) % faces.faceValence[f]];
                    // Each edge once: the half with the lower index first.
                    if (i < j && j < positions.size())
                        Line(positions[i], positions[j], rgba);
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
    // A clip baked in full detail, as its keys play: each driver where it
    // stands, a square in the cloth's ink (§12).
    const edit::TimelineState& timeline = session.Timeline();
    if (view.showDrivers && view.simulate && view.sim.showBaked &&
        edit::IsModelClip(session.Document(), session.ModelIndex(), timeline.clip)) {
        wem::Pose posed;
        posed.frame.assign(frames_.begin(), frames_.end());
        for (const wem::Cloth& cloth : model.physics.cloths) {
            if (!cloth.recipe || cloth.recipe->bakeInto != wem::ClothBakeInto::FullDetail || Hidden(view, cloth.id))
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
        if (body->shapes[shape].kind == wem::PhysicsShapeKind::Capsule) {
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
    // The gizmo moves the document, which the preview does not stand at.
    if (live_ || session.PhysicsView().brush != edit::PhysicsViewOptions::Brush::None) {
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
            } else if (scaling) {
                // A size, never a scaled frame: the games read a shape's
                // transform as a placement.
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
        f32 nearest = kDotPick * ImGuiDpiScale();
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
        std::snprintf(readout, sizeof readout, i18n::tr("physics.readout.twist"), static_cast<double>(joint->lower * kDegrees),
                      static_cast<double>(joint->upper * kDegrees));
    ui::DrawPointerHint(ImGui::GetForegroundDrawList(), readout, ui::kPointerWaiting);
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

bool PhysicsOverlay::RunShapes(edit::EditSession& session, bool blocked) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    // The document at rest only, as the gizmo.
    if (live_ || session.PhysicsView().brush != edit::PhysicsViewOptions::Brush::None) {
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
        const Matrix44f frame = shape.transform * node;
        const f32 scale = ScaleOf(node);
        const Vector3f forward = transform_normal(camera_.forward, Matrix44f::inverse(toRender_)).normalized();
        const auto across = [&](const Vector3f& axis) {
            Vector3f side = cross(axis, forward);
            if (side.length() < 1e-4f)
                side = cross(axis, Vector3f{0, 0, 1});
            return side.length() > 1e-6f ? side.normalized() : Vector3f{1, 0, 0};
        };
        using Part = ShapeHandle::Part;
        const auto add = [&](Part part, const Vector3f& at, const Vector3f& along, u32 face = 0) {
            ShapeHandle handle;
            handle.part = part;
            handle.face = face;
            handle.at = at;
            handle.along = along;
            if (tools::WorldToScreen(camera_, transform_point(at, toRender_), &handle.screen))
                shapeHandles_.push_back(handle);
        };
        switch (shape.kind) {
        case wem::PhysicsShapeKind::Capsule: {
            const auto [a, b] = Ends(shape, node);
            Vector3f u = b - a;
            u = u.length() > 1e-5f ? u.normalized() : Row(frame, 2).normalized();
            add(Part::EndA, a, u * -1.0f);
            add(Part::EndB, b, u);
            const Vector3f side = across(u);
            add(Part::Radius, (a + b) * 0.5f + side * (shape.radius * scale), side);
            break;
        }
        case wem::PhysicsShapeKind::Sphere: {
            const Vector3f side = across(Row(frame, 2).normalized());
            add(Part::Radius, Origin(frame) + side * (shape.radius * scale), side);
            break;
        }
        case wem::PhysicsShapeKind::Cylinder: {
            const Vector3f z = Row(frame, 2).normalized();
            const f32 half = shape.length * 0.5f * Row(frame, 2).length();
            add(Part::EndA, Origin(frame) - z * half, z * -1.0f);
            add(Part::EndB, Origin(frame) + z * half, z);
            const Vector3f side = across(z);
            add(Part::Radius, Origin(frame) + side * (shape.radius * scale), side);
            break;
        }
        case wem::PhysicsShapeKind::Box:
            for (u32 axis = 0; axis < 3; ++axis) {
                const Vector3f row = Row(frame, static_cast<int>(axis));
                const f32 reach = (axis == 0 ? shape.halfExtents.x : axis == 1 ? shape.halfExtents.y : shape.halfExtents.z) *
                                  row.length();
                const Vector3f unit = row.normalized();
                add(Part::Face, Origin(frame) - unit * reach, unit * -1.0f, axis * 2);
                add(Part::Face, Origin(frame) + unit * reach, unit, axis * 2 + 1);
            }
            break;
        case wem::PhysicsShapeKind::ConvexHull:
            // Every point, dragged across the view (§24.2).
            for (u32 p = 0; p < shape.points.size(); ++p)
                add(Part::Point, transform_point(shape.points[p], frame), forward, p);
            break;
        default:
            break;
        }
    }
    // Squares, so they read apart from the limit handles' dots.
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 side = 3.5f * ImGuiDpiScale();
    if (!shaping_) {
        hoveredShape_ = -1;
        f32 nearest = kDotPick * ImGuiDpiScale();
        for (usize h = 0; !blocked && ImGui::IsMousePosValid() && h < shapeHandles_.size(); ++h) {
            const f32 d = std::hypot(shapeHandles_[h].screen.x - mouse.x, shapeHandles_[h].screen.y - mouse.y);
            if (d < nearest) {
                nearest = d;
                hoveredShape_ = static_cast<i32>(h);
            }
        }
    }
    for (usize h = 0; h < shapeHandles_.size(); ++h) {
        const bool lit = static_cast<i32>(h) == hoveredShape_ || shaping_;
        const f32 r = lit && (!shaping_ || static_cast<i32>(h) == hoveredShape_) ? side * 1.4f : side;
        const ImVec2 at = shapeHandles_[h].screen;
        dl->AddRectFilled(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r),
                          lit ? edit::kHoveredRgba : IM_COL32(240, 240, 240, 255));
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
    // How far the pointer has taken the handle its own way, in the node's units.
    const Matrix44f node = frames_[body->node];
    const f32 moved = AlongLine(RayAt(mouse), shapeHandle_.at, shapeHandle_.along) / std::max(ScaleOf(node), 1e-6f);
    const bool both = ImGui::GetIO().KeyCtrl;
    wem::PhysicsShape shape = shapeStart_;
    const auto shift = [&](int row, f32 amount) {
        // The shape's own axis, in the node's frame.
        const Vector3f axis = Row(shape.transform, row).normalized();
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
            shape.points[b ? 1 : 0] = transform_point(shapeHandle_.at + shapeHandle_.along * (moved * ScaleOf(node)), back);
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
        // Shift strikes it where the ray meets it, along the ray (R§14).
        if (ImGui::GetIO().KeyShift) {
            edits.KickPhysics(body->node, ray.origin + ray.direction * hits.front().t,
                              ray.direction * session.PhysicsView().test.kick);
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
    if (!points_ && edit::Passes(view.filter, Kind::Joint))
        nearest(diamonds_, kDiamondPick, [](const Diamond& d) { return edit::PhysicsPick{Kind::Joint, d.joint}; });
    if (!points_ && edit::Passes(view.filter, Kind::Force))
        nearest(fieldMarks_, kDotPick * 1.5f, [](const FieldMark& f) { return edit::PhysicsPick{Kind::Force, f.node}; });
    const u8 solids = points_ ? edit::kPickBodies : view.filter;
    for (const edit::PhysicsHit& hit : edit::HitsAlong(model, frames_, RayAt(mouse), solids, view.hidden))
        out.push_back({hit.pick, hit.shape});
    nearest(nodeDots_, kDotPick, [](const NodeDot& d) { return edit::PhysicsPick{Kind::Bone, d.node}; });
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
    if (polygon.size() < 3)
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
        const ui::DragSelect::Step step = drag_.Track(mouse, down, false, ImGui::GetForegroundDrawList());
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

void PhysicsOverlay::RunCreate(edit::EditSession& session, bool blocked) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    create_.SyncForm(session);
    wantsMouse_ = !blocked && ImGui::IsMousePosValid();
    // A quick right click is the tool's own step back (R§9.1's third rule).
    if (!blocked && WheelPopup::QuickRightClick()) {
        tookRightClick_ = true;
        create_.StepBack();
        if (!create_.Armed())
            return;
    }
    if (skinGeneration_ != session.Generation() || skinSession_ != session.Serial()) {
        skin_.Build(model);
        skinGeneration_ = session.Generation();
        skinSession_ = session.Serial();
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const edit::PhysicsRay ray = RayAt(mouse);
    std::optional<edit::PhysicsPick> under;
    if (!blocked && ImGui::IsMousePosValid())
        for (const Candidate& candidate : CandidatesAt(session, mouse))
            if (candidate.pick.kind == Kind::Bone || candidate.pick.kind == Kind::Body) {
                under = candidate.pick;
                break;
            }
    hovered_ = under;
    const Vector3f forward = transform_normal(camera_.forward, Matrix44f::inverse(toRender_)).normalized();
    const PhysicsCreateTool::Context context{session,  frames_, camera_, toRender_, ray, forward, under,
                                             skin_.BoneAt(ray), blocked || !ImGui::IsMousePosValid()};
    create_.Run(context);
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
    for (const Vector3f& pin : preview.pins) {
        ImVec2 at;
        if (tools::WorldToScreen(camera_, transform_point(pin, toRender_), &at))
            dl->AddCircleFilled(at, dot * 1.3f, kPinned, 8);
    }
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
    bool removed = session->Commit(edit::RemoveRecords(session->Document(), session->ModelIndex(), ids));
    if (!fields.empty())
        removed = session->Commit(edit::RemoveNodes(session->Document(), session->ModelIndex(), fields)) || removed;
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

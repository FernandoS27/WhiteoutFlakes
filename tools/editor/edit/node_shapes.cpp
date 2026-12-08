#include "edit/node_shapes.h"

#include "edit/effect_gizmo_math.h"
#include "edit/node_edits.h"
#include "edit/node_limbs.h"
#include "edit/physics_wire.h"

#include <whiteout/models/wem/anim/m3_math.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

/// IM_COL32's layout, so a colour can go straight to a label.
constexpr u32 Rgba(i32 r, i32 g, i32 b, i32 a) {
    return (static_cast<u32>(a) << 24) | (static_cast<u32>(b) << 16) | (static_cast<u32>(g) << 8) |
           static_cast<u32>(r);
}

/// State is drawn ON the node: a selected node's whole body, joint and link
/// take the state's ink (`NodeInks`) instead of its kind's hue.
///
/// Tried the other way in R1 — kind hue kept, a magenta ring added around the
/// marker — and it read worse on a real rig: a dozen selected nodes became a
/// dozen floating circles attached to nothing, and the thing selected was
/// still drawn in the colour of not being selected. A state that repaints the
/// node is the one the eye finds.
///
/// A frozen node (EDIT_MODE_WHEEL_PLAN.md §3.2) is 3ds Max's flat grey. Darker
/// than it was, because Rest now dims toward grey too and the two converged —
/// frozen has to read as scenery, not as "some way from the selection".
static_assert(NodeInks{}.selected == Rgba(255, 150, 40, 255) && NodeInks{}.hovered == Rgba(255, 242, 170, 255) &&
              NodeInks{}.selectedHovered == Rgba(255, 194, 96, 255) && NodeInks{}.bone == Rgba(205, 207, 216, 235) &&
              NodeInks{}.helper == Rgba(158, 148, 138, 205) && NodeInks{}.link == Rgba(150, 152, 162, 210) &&
              NodeInks{}.frozen == Rgba(96, 98, 104, 235));

NodeInks s_inks;

Vector4f ToColor(u32 rgba) {
    const auto ch = [rgba](i32 shift) {
        return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f;
    };
    return Vector4f{ch(0), ch(8), ch(16), ch(24)};
}

/// The line PSO does not blend, so "hidden" cannot be said with alpha. Dimming
/// the colour is what is left, and it reads the same way: a node the model has
/// switched off is still there, and still selectable.
u32 Dim(u32 rgba, f32 scale) {
    const auto ch = [&](i32 shift) {
        const f32 v = static_cast<f32>((rgba >> shift) & 0xFFu) * scale;
        return static_cast<u32>(std::clamp(v, 0.0f, 255.0f)) << shift;
    };
    return ch(0) | ch(8) | ch(16) | (rgba & 0xFF000000u);
}

/// Toward white by @p t, alpha untouched. `Dim`'s opposite, and the only way
/// left to say "brighter" on a pen that cannot blend.
u32 Lighten(u32 rgba, f32 t) {
    const f32 k = std::clamp(t, 0.0f, 1.0f);
    const auto ch = [&](i32 shift) {
        const f32 v = static_cast<f32>((rgba >> shift) & 0xFFu);
        return static_cast<u32>(std::clamp(v + (255.0f - v) * k, 0.0f, 255.0f)) << shift;
    };
    return ch(0) | ch(8) | ch(16) | (rgba & 0xFF000000u);
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f AxisOf(const Matrix44f& m, i32 row) {
    const Vector3f a{m.data[row][0], m.data[row][1], m.data[row][2]};
    return (a.length_squared() > 1e-10f) ? a.normalized() : Vector3f{0, 0, 1};
}

/// Any two unit vectors perpendicular to @p axis and to each other.
void PerpendicularBasis(const Vector3f& axis, Vector3f* u, Vector3f* v) {
    const Vector3f seed = (std::abs(axis.z) < 0.9f) ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    *u = ::whiteout::cross(axis, seed);
    *u = (u->length_squared() > 1e-10f) ? u->normalized() : Vector3f{1, 0, 0};
    *v = ::whiteout::cross(axis, *u).normalized();
}

/// One body drawn solid (RIGGING §9): its shaded faces and, under X-Ray, the
/// edges over them, kept whole so that where nothing writes depth the bodies
/// can be laid down far to near.
struct SolidBatch {
    f32 distance = 0.0f;
    std::vector<renderer::OverlayVertex> faces;
    /// X-Ray's edges, laid after the faces as strokes: every hardware line goes
    /// down before every triangle (scene_overlay.h), and the faces would cover it.
    std::vector<std::pair<Vector3f, Vector3f>> edges;
    Vector4f edgeColor{0, 0, 0, 1};
    f32 edgeHalfWidth = 0.0f;
    Vector3f eye{0, 0, 0};
};

struct Pen {
    renderer::SceneOverlay* out;
    Vector4f color;
    renderer::OverlayDepth depth = renderer::OverlayDepth::Front;
    /// The same line again, through whatever stands in front of it, at this
    /// colour. Unset for a line that is not ghosted — the rest of the rig under
    /// `Ghost`, and everything under the other two modes (§2).
    std::optional<Vector4f> ghost;
    /// Where the picker's copy of each line goes; null for a line that is not
    /// a body (a link, a bone's fin).
    std::vector<NodeBodyEdge>* edges = nullptr;
    u32 node = 0;
    /// A stroke instead of a hardware line: half its width in world units and
    /// in pixels, and the eye it is turned to. Zero is a hardware line.
    f32 halfWidth = 0.0f;
    f32 halfWidthPx = 0.0f;
    Vector3f eye{0, 0, 0};
    /// Where a bone's body and joint go when they are drawn solid; null draws
    /// them in lines. The eye the faces are lit from and turned to, and the
    /// world size of a pixel at the node, which the edges are lifted by.
    std::vector<SolidBatch>* solids = nullptr;
    std::optional<Vector3f> viewer;
    f32 pixel = 0.0f;

    void Line(const Vector3f& a, const Vector3f& b) const {
        // The hardware line under a stroke too: the stroke's width is the
        // node's pixel, so where a body runs far past the node (a projector's
        // box, from inside it) the stroke thins below a pixel and vanishes.
        out->AddLine(a, b, color, depth);
        if (halfWidth > 0.0f)
            out->AddStroke(a, b, halfWidth, eye - a, color, depth);
        // The ghost is a SECOND draw, not an alpha: the line PSO does not
        // blend, so a faint line has to be a dimmer one drawn under an
        // inverted depth test (scene_overlay.h).
        if (ghost)
            out->AddLine(a, b, *ghost, renderer::OverlayDepth::Behind);
        if (edges)
            edges->push_back({node, a, b, halfWidthPx});
    }
};

/// How dark a solid face turned edge-on to the eye is, as a share of its ink,
/// and how dark its edges are: enough apart that a body reads as a shape in
/// any colour, a selection's included.
constexpr f32 kSolidAmbient = 0.42f;
constexpr f32 kSolidEdge = 0.45f;
/// How far a solid body's edges stand toward the eye, in pixels at the node:
/// the faces go down after every line and would cover an edge at their depth.
constexpr f32 kSolidEdgeLift = 1.5f;

Vector3f UnitOr(const Vector3f& v, const Vector3f& fallback) {
    const f32 length = v.length();
    return length > 1e-12f ? v / length : fallback;
}

/// A convex body drawn solid (RIGGING §9): the faces toward the eye shaded by
/// how squarely they face it, lit from the eye, and their edges over them in
/// a darker ink. A face turned away is left out: the body hides it, and X-Ray,
/// which writes no depth, would paint it over the front. With no eye every
/// face is drawn, lit from above.
class SolidBody {
public:
    SolidBody(const Pen& pen, std::span<const Vector3f> corners) : pen_(pen), corners_(corners) {
        for (const Vector3f& corner : corners)
            centre_ = centre_ + corner;
        centre_ = centre_ / static_cast<f32>(std::max<usize>(corners.size(), 1));
        batch_.distance = pen.viewer ? (centre_ - *pen.viewer).length() : 0.0f;
        batch_.edgeColor = Vector4f{pen.color.x * kSolidEdge, pen.color.y * kSolidEdge, pen.color.z * kSolidEdge,
                                    pen.color.w};
        batch_.edgeHalfWidth = pen.viewer ? pen.pixel * 0.6f : 0.0f;
        batch_.eye = pen.viewer.value_or(Vector3f{0, 0, 0});
    }

    /// A face, its corners by index around it, three or four: its edges are
    /// drawn where it is seen.
    void Face(std::initializer_list<u8> at) {
        Fill(at, false);
    }
    /// A flat plate seen from either side (a fin): its outline is the
    /// caller's, by `Edge`.
    void Plate(std::initializer_list<u8> at) {
        Fill(at, true);
    }
    void Edge(const Vector3f& a, const Vector3f& b) {
        if (pen_.depth == renderer::OverlayDepth::Always) {
            batch_.edges.emplace_back(a, b);
            return;
        }
        const auto lift = [&](const Vector3f& p) {
            if (!pen_.viewer || pen_.pixel <= 0.0f)
                return p;
            return p + UnitOr(*pen_.viewer - p, Vector3f{0, 0, 0}) * (pen_.pixel * kSolidEdgeLift);
        };
        const Vector3f from = lift(a);
        const Vector3f to = lift(b);
        pen_.out->AddLine(from, to, batch_.edgeColor, pen_.depth);
        // The faint half where the mesh hides it, lifted as the edge is: at
        // the very pixels the edge drew, `Behind` then fails (scene_overlay.h).
        if (pen_.ghost)
            pen_.out->AddLine(from, to, *pen_.ghost, renderer::OverlayDepth::Behind);
    }
    void Done() {
        for (const auto& [a, b] : seen_)
            Edge(corners_[a], corners_[b]);
        if (!batch_.faces.empty() || !batch_.edges.empty())
            pen_.solids->push_back(std::move(batch_));
    }

private:
    void Fill(std::initializer_list<u8> at, bool plate) {
        const u8* index = at.begin();
        const usize count = std::min<usize>(at.size(), 4);
        if (count < 3)
            return;
        Vector3f p[4];
        Vector3f middle{0, 0, 0};
        for (usize i = 0; i < count; ++i) {
            p[i] = corners_[index[i]];
            middle = middle + p[i];
        }
        middle = middle / static_cast<f32>(count);
        Vector3f normal = count == 4 ? ::whiteout::cross(p[2] - p[0], p[3] - p[1])
                                     : ::whiteout::cross(p[1] - p[0], p[2] - p[0]);
        if (normal.length_squared() < 1e-24f)
            return;
        normal = normal.normalized();
        // Outward, whichever way the corners were named.
        if (!plate && normal.dot(middle - centre_) < 0.0f)
            normal = normal * -1.0f;
        const Vector3f light = pen_.viewer ? UnitOr(*pen_.viewer - middle, normal)
                                           : Vector3f{0.267f, 0.535f, 0.802f};
        f32 facing = normal.dot(light);
        if (plate)
            facing = std::abs(facing);
        else if (pen_.viewer && facing <= 0.0f)
            return;
        const f32 shade = kSolidAmbient + (1.0f - kSolidAmbient) * std::clamp(facing, 0.0f, 1.0f);
        const Vector4f color{pen_.color.x * shade, pen_.color.y * shade, pen_.color.z * shade, pen_.color.w};
        for (usize i = 1; i + 1 < count; ++i) {
            batch_.faces.push_back({p[0], color});
            batch_.faces.push_back({p[i], color});
            batch_.faces.push_back({p[i + 1], color});
        }
        if (plate)
            return;
        for (usize i = 0; i < count; ++i) {
            const u8 a = std::min(index[i], index[(i + 1) % count]);
            const u8 b = std::max(index[i], index[(i + 1) % count]);
            if (std::find(seen_.begin(), seen_.end(), std::pair<u8, u8>{a, b}) == seen_.end())
                seen_.emplace_back(a, b);
        }
    }

    const Pen& pen_;
    std::span<const Vector3f> corners_;
    Vector3f centre_{0, 0, 0};
    SolidBatch batch_;
    /// Each edge of a face drawn, once.
    std::vector<std::pair<u8, u8>> seen_;
};

/// The two directions a bone's body is squared against, across @p axis: its
/// height along the node's own Z, or its Y where the bone runs within a
/// dozen degrees of Z, so the body turns with the bone (RIGGING §5).
void BodyBasis(const Matrix44f& frame, const Vector3f& axis, Vector3f* across, Vector3f* up) {
    Vector3f height = AxisOf(frame, 2);
    height = height - axis * height.dot(axis);
    if (height.length_squared() < 0.04f) {
        height = AxisOf(frame, 1);
        height = height - axis * height.dot(axis);
    }
    if (height.length_squared() < 1e-8f) {
        PerpendicularBasis(axis, across, up);
        return;
    }
    *up = height.normalized();
    *across = ::whiteout::cross(*up, axis).normalized();
}

/// One bone body's frame and size: from the joint along @p axis for @p length,
/// @p width across, @p height up.
struct BoneBody {
    Vector3f from{0, 0, 0};
    Vector3f to{0, 0, 0};
    Vector3f axis{1, 0, 0};
    Vector3f across{0, 1, 0};
    Vector3f up{0, 0, 1};
    f32 length = 0.0f;
    f32 width = 0.0f;
    f32 height = 0.0f;
};

/// A bone, as 3ds Max draws one: four faces from the joint out to a ring a fifth
/// of the way along, and back in to the child.
void Octahedron(const Pen& pen, const BoneBody& body) {
    const Vector3f mid = body.from + body.axis * (body.length * 0.2f);
    const Vector3f u = body.across * body.width;
    const Vector3f v = body.up * body.height;
    const Vector3f ring[4] = {mid + u, mid + v, mid - u, mid - v};
    if (pen.solids) {
        const Vector3f corners[6] = {body.from, body.to, ring[0], ring[1], ring[2], ring[3]};
        SolidBody solid(pen, corners);
        for (u8 i = 0; i < 4; ++i) {
            const u8 a = static_cast<u8>(2 + i);
            const u8 b = static_cast<u8>(2 + (i + 1) % 4);
            solid.Face({0, a, b});
            solid.Face({1, b, a});
        }
        solid.Done();
        return;
    }
    for (i32 i = 0; i < 4; ++i) {
        pen.Line(body.from, ring[i]);
        pen.Line(ring[i], body.to);
        pen.Line(ring[i], ring[(i + 1) % 4]);
    }
}

/// Max's bone object: a box full size at the joint, narrowed by @p taper at
/// its end — a pyramid at a taper of one.
void BoneBox(const Pen& pen, const BoneBody& body, f32 taper) {
    const f32 end = 1.0f - std::clamp(taper, 0.0f, 1.0f);
    const Vector3f u = body.across * body.width;
    const Vector3f v = body.up * body.height;
    const Vector3f root[4] = {body.from + u + v, body.from - u + v, body.from - u - v, body.from + u - v};
    if (pen.solids) {
        // A pyramid at a taper of one: its four tip corners are the one point.
        Vector3f corners[8];
        for (i32 i = 0; i < 4; ++i) {
            corners[i] = root[i];
            corners[4 + i] = body.to + (root[i] - body.from) * end;
        }
        const bool point = end < 1e-3f;
        if (point)
            corners[4] = body.to;
        SolidBody solid(pen, std::span<const Vector3f>(corners, point ? 5 : 8));
        solid.Face({0, 1, 2, 3});
        if (!point)
            solid.Face({4, 5, 6, 7});
        for (u8 i = 0; i < 4; ++i) {
            const u8 next = static_cast<u8>((i + 1) % 4);
            if (point)
                solid.Face({i, next, 4});
            else
                solid.Face({i, next, static_cast<u8>(4 + next), static_cast<u8>(4 + i)});
        }
        solid.Done();
        return;
    }
    for (i32 i = 0; i < 4; ++i)
        pen.Line(root[i], root[(i + 1) % 4]);
    if (end < 1e-3f) {
        for (const Vector3f& corner : root)
            pen.Line(corner, body.to);
        return;
    }
    Vector3f tip[4];
    for (i32 i = 0; i < 4; ++i)
        tip[i] = body.to + (root[i] - body.from) * end;
    for (i32 i = 0; i < 4; ++i) {
        pen.Line(tip[i], tip[(i + 1) % 4]);
        pen.Line(root[i], tip[i]);
    }
}

/// Max's fins: thin plates standing @p size off the body's sides, front and
/// back, from near the joint to near the end. @p profile is how far out the
/// body's own surface is at a share of its length, toward the fin.
template <class Profile>
void BoneFins(const Pen& pen, const BoneBody& body, u8 fins, f32 size, Profile profile) {
    if (fins == 0 || size <= 0.0f)
        return;
    const auto fin = [&](const Vector3f& out, bool side) {
        constexpr f32 kAt[4] = {0.1f, 0.3f, 0.75f, 0.95f};
        constexpr f32 kOut[4] = {0.0f, 1.0f, 0.5f, 0.0f};
        Vector3f points[4];
        for (i32 i = 0; i < 4; ++i)
            points[i] = body.from + body.axis * (body.length * kAt[i]) + out * (profile(kAt[i], side) + size * kOut[i]);
        if (pen.solids) {
            // A plate from the body's surface out to the fin's edge.
            Vector3f corners[6] = {points[0], points[1], points[2], points[3]};
            for (i32 i = 1; i < 3; ++i)
                corners[3 + i] = body.from + body.axis * (body.length * kAt[i]) + out * profile(kAt[i], side);
            SolidBody solid(pen, corners);
            solid.Plate({0, 1, 4});
            solid.Plate({4, 1, 2, 5});
            solid.Plate({5, 2, 3});
            for (i32 i = 0; i < 3; ++i)
                solid.Edge(points[i], points[i + 1]);
            solid.Done();
            return;
        }
        for (i32 i = 0; i < 3; ++i)
            pen.Line(points[i], points[i + 1]);
    };
    if (fins & wem::kBoneFinSide) {
        fin(body.across, true);
        fin(body.across * -1.0f, true);
    }
    if (fins & wem::kBoneFinFront)
        fin(body.up, false);
    if (fins & wem::kBoneFinBack)
        fin(body.up * -1.0f, false);
}

/// A short cross across the axis at each end of a bone. The fin's four faces
/// taper to a point at both ends and the eye reads the taper rather than the
/// vertex, so where a bone actually begins and stops is guesswork without this.
void EndCross(const Pen& pen, const BoneBody& body) {
    // Narrower than the fin and capped against the bone's own length, so a
    // short bone's two crosses cannot meet in the middle and read as one mark.
    const f32 arm = std::min(body.width * 0.8f, body.length * 0.18f);
    const f32 rise = std::min(body.height * 0.8f, body.length * 0.18f);
    for (const Vector3f& at : {body.from, body.to}) {
        pen.Line(at - body.across * arm, at + body.across * arm);
        pen.Line(at - body.up * rise, at + body.up * rise);
    }
}

void WireBox(const Pen& pen, const Matrix44f& frame, const Vector3f& lo, const Vector3f& hi) {
    Vector3f c[8];
    for (i32 i = 0; i < 8; ++i)
        c[i] = whiteout::transform_point(Vector3f{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y,
                                                 (i & 4) ? hi.z : lo.z},
                                         frame);
    constexpr i32 kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                   {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : kEdges)
        pen.Line(c[e[0]], c[e[1]]);
}

/// A helper's gizmo (RIGGING §8), in @p frame's own space: @p automatic is the
/// half size a zero width stands for, @p floor the least half size an own one
/// is drawn at, so a helper sized in the model never shrinks to nothing.
void HelperGizmo(const Pen& pen, const Matrix44f& frame, const wem::HelperDisplay& helper, f32 automatic,
                 f32 floor) {
    const f32 w = helper.width > 0.0f ? std::max(helper.width * 0.5f, floor) : automatic;
    const f32 l = helper.length > 0.0f ? std::max(helper.length * 0.5f, floor) : w;
    const f32 h = helper.height > 0.0f ? std::max(helper.height * 0.5f, floor) : w;
    const Vector3f x{w, 0, 0};
    const Vector3f y{0, l, 0};
    const Vector3f z{0, 0, h};
    const auto at = [&](const Vector3f& p) { return whiteout::transform_point(p, frame); };
    // A flat shape lies across its facing axis: its width along the first of
    // the other two and its length along the second.
    const Vector3f kUnit[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const i32 facing = std::min<i32>(helper.facing, 2);
    const Vector3f u = kUnit[facing == 0 ? 1 : 0] * w;
    const Vector3f v = kUnit[facing == 2 ? 1 : 2] * l;
    const auto loop = [&](const Vector3f& a, const Vector3f& b, i32 segments) {
        Vector3f previous = at(a);
        for (i32 i = 1; i <= segments; ++i) {
            const f32 t = (static_cast<f32>(i) / static_cast<f32>(segments)) * 2.0f * kPi;
            const Vector3f p = at(a * std::cos(t) + b * std::sin(t));
            pen.Line(previous, p);
            previous = p;
        }
    };
    switch (helper.shape) {
    case wem::HelperShape::Square: {
        const Vector3f corner[4] = {u + v, v - u, (u + v) * -1.0f, u - v};
        for (i32 i = 0; i < 4; ++i)
            pen.Line(at(corner[i]), at(corner[(i + 1) % 4]));
        break;
    }
    case wem::HelperShape::Circle:
        loop(u, v, 32);
        break;
    case wem::HelperShape::Sphere:
        loop(x, y, 24);
        loop(y, z, 24);
        loop(z, x, 24);
        break;
    case wem::HelperShape::Star: {
        // Its first point up the length, as Max's star stands.
        const i32 points = std::clamp<i32>(helper.points, 3, 32);
        const f32 inner = std::clamp(helper.inner, 0.05f, 1.0f);
        const i32 corners = points * 2;
        const auto corner = [&](i32 i) {
            const f32 t = kPi * 0.5f + static_cast<f32>(i) * kPi / static_cast<f32>(points);
            return at((u * std::cos(t) + v * std::sin(t)) * ((i & 1) ? inner : 1.0f));
        };
        for (i32 i = 0; i < corners; ++i)
            pen.Line(corner(i), corner((i + 1) % corners));
        break;
    }
    case wem::HelperShape::Cross:
        pen.Line(at(x * -1.0f), at(x));
        pen.Line(at(y * -1.0f), at(y));
        pen.Line(at(z * -1.0f), at(z));
        break;
    case wem::HelperShape::Diamond: {
        const Vector3f tips[6] = {at(x), at(y), at(x * -1.0f), at(y * -1.0f), at(z), at(z * -1.0f)};
        constexpr i32 kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {0, 4}, {1, 4},
                                       {2, 4}, {3, 4}, {0, 5}, {1, 5}, {2, 5}, {3, 5}};
        for (const auto& e : kEdges)
            pen.Line(tips[e[0]], tips[e[1]]);
        break;
    }
    default:
        WireBox(pen, frame, Vector3f{-w, -l, -h}, Vector3f{w, l, h});
        break;
    }
}

void Ring(const Pen& pen, const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius,
          i32 segments) {
    Vector3f previous = centre + u * radius;
    for (i32 i = 1; i <= segments; ++i) {
        const f32 t = (static_cast<f32>(i) / static_cast<f32>(segments)) * 2.0f * kPi;
        const Vector3f p = centre + u * (std::cos(t) * radius) + v * (std::sin(t) * radius);
        pen.Line(previous, p);
        previous = p;
    }
}

/// Three rings in the three planes of @p space, around @p centre given in that
/// space: a sphere reads as a sphere from any angle, and follows the node when
/// it is rotated.
void WireSphere(const Pen& pen, const Matrix44f& space, const Vector3f& centre, f32 radius,
                i32 segments = 24) {
    const Vector3f kAxes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (i32 a = 0; a < 3; ++a) {
        const Vector3f& u = kAxes[a];
        const Vector3f& v = kAxes[(a + 1) % 3];
        const auto at = [&](i32 i) {
            const f32 t = (static_cast<f32>(i) / static_cast<f32>(segments)) * 2.0f * kPi;
            return whiteout::transform_point(
                centre + u * (std::cos(t) * radius) + v * (std::sin(t) * radius), space);
        };
        Vector3f previous = at(0);
        for (i32 i = 1; i <= segments; ++i) {
            const Vector3f p = at(i);
            pen.Line(previous, p);
            previous = p;
        }
    }
}

/// Two rings and the rails between them, around the segment @p a -> @p b in
/// @p space: the two end centres MDX gives a cylinder. A segment with no length
/// has no axis, and @p space's Z stands in for one.
void WireTube(const Pen& pen, const Matrix44f& space, const Vector3f& a, const Vector3f& b,
              f32 radius) {
    const Vector3f d = b - a;
    const Vector3f axis = d.length_squared() > 1e-12f ? d.normalized() : Vector3f{0, 0, 1};
    Vector3f u, v;
    PerpendicularBasis(axis, &u, &v);
    constexpr i32 kSegments = 20;
    const auto at = [&](const Vector3f& centre, f32 t) {
        return whiteout::transform_point(
            centre + u * (std::cos(t) * radius) + v * (std::sin(t) * radius), space);
    };
    for (const Vector3f& centre : {a, b}) {
        Vector3f previous = at(centre, 0.0f);
        for (i32 i = 1; i <= kSegments; ++i) {
            const Vector3f p = at(centre, static_cast<f32>(i) * 2.0f * kPi / kSegments);
            pen.Line(previous, p);
            previous = p;
        }
    }
    for (i32 i = 0; i < 4; ++i) {
        const f32 t = static_cast<f32>(i) * (kPi * 0.5f);
        pen.Line(at(a, t), at(b, t));
    }
}

/// The attachment cone: a square at the node and a point down its own +X, which
/// is the direction every consumer of an attachment reads as its facing.
void Pyramid(const Pen& pen, const Matrix44f& frame, f32 length, f32 half) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    const Vector3f tip = o + x * length;
    const Vector3f base[4] = {o + y * half + z * half, o - y * half + z * half,
                              o - y * half - z * half, o + y * half - z * half};
    for (i32 i = 0; i < 4; ++i) {
        pen.Line(base[i], base[(i + 1) % 4]);
        pen.Line(base[i], tip);
    }
}

/// The joint itself, on every node that has one: six points on the node's axes,
/// which is a diamond from anywhere and the thing the pointer is aimed at.
void Diamond(const Pen& pen, const Matrix44f& frame, f32 size) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0) * size;
    const Vector3f y = AxisOf(frame, 1) * size;
    const Vector3f z = AxisOf(frame, 2) * size;
    const Vector3f tips[6] = {o + x, o + y, o - x, o - y, o + z, o - z};
    if (pen.solids) {
        SolidBody solid(pen, tips);
        for (u8 i = 0; i < 4; ++i) {
            const u8 next = static_cast<u8>((i + 1) % 4);
            solid.Face({i, next, 4});
            solid.Face({next, i, 5});
        }
        solid.Done();
        return;
    }
    // The twelve edges named once each. Walking the eight faces instead would
    // draw every edge twice, which is half a rig's vertices spent on nothing.
    constexpr i32 kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {0, 4}, {1, 4},
                                   {2, 4}, {3, 4}, {0, 5}, {1, 5}, {2, 5}, {3, 5}};
    for (const auto& e : kEdges)
        pen.Line(tips[e[0]], tips[e[1]]);
}

/// A short arrowhead at @p tip pointing along @p dir, barbed in both of the
/// planes that contain it so it reads as an arrow from any side.
void ArrowHead(const Pen& pen, const Vector3f& tip, const Vector3f& dir, const Vector3f& u,
               const Vector3f& v, f32 size) {
    const Vector3f back = tip - dir * size;
    pen.Line(tip, back + u * (size * 0.5f));
    pen.Line(tip, back - u * (size * 0.5f));
    pen.Line(tip, back + v * (size * 0.5f));
    pen.Line(tip, back - v * (size * 0.5f));
}

/// Where a bone the game aims looks: along its bind +X, which the game points
/// at the target (EDIT_MODE_BIND_ORIENTATION_DESIGN.md §4.1).
void AimArrow(const Pen& pen, const Matrix44f& frame, f32 unit) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f tip = o + x * (unit * 2.2f);
    pen.Line(o, tip);
    ArrowHead(pen, tip, x, AxisOf(frame, 1), AxisOf(frame, 2), unit * 0.4f);
}

/// What says a `PRE2` is a particle system, and how wide it throws: the cone
/// its `latitude` opens around the normal — degrees, where a `PREM`'s are
/// radians — and three of the quads it fires, rising through it. In marker
/// units, as the normal's arrow is.
void EmissionCone(const Pen& pen, const Matrix44f& frame, f32 latitudeDegrees, f32 unit) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    const f32 reach = unit * 2.0f;
    const f32 spread = std::min(std::abs(latitudeDegrees), 179.0f) * kPi / 180.0f;
    // A cone with no opening is the arrow, which is drawn already.
    if (spread > 0.02f) {
        constexpr i32 kSegments = 16;
        const f32 along = std::cos(spread) * reach;
        const f32 out = std::sin(spread) * reach;
        Vector3f previous = o + z * along + x * out;
        for (i32 i = 1; i <= kSegments; ++i) {
            const f32 t = static_cast<f32>(i) * 2.0f * kPi / kSegments;
            const Vector3f rim = o + z * along + x * (std::cos(t) * out) + y * (std::sin(t) * out);
            pen.Line(previous, rim);
            if (i % 4 == 0)
                pen.Line(o, rim);
            previous = rim;
        }
    }
    // The quads, where a PREM's spray has droplets. Each a little off the
    // normal and tipped out of the emitter's plane, so none is skewered on the
    // arrow or edge-on to a level view, and larger the further it has risen,
    // as a particle's three sizes usually run. {height, off the axis, half side}.
    constexpr f32 kQuads[3][3] = {{0.7f, 0.16f, 0.1f}, {1.2f, -0.24f, 0.14f}, {1.7f, 0.2f, 0.18f}};
    const f32 open = 1.0f + 2.0f * std::min(spread, 1.0f);
    for (const auto& quad : kQuads) {
        const Vector3f c = o + z * (unit * quad[0]) + x * (unit * quad[1] * open) -
                           y * (unit * quad[1] * open * 0.5f);
        const Vector3f across = x * (unit * quad[2]);
        const Vector3f tipped = (y * 0.8f + z * (quad[1] > 0.0f ? 0.6f : -0.6f)) * (unit * quad[2]);
        const Vector3f corner[4] = {c - across - tipped, c + across - tipped, c + across + tipped,
                                    c - across + tipped};
        for (i32 i = 0; i < 4; ++i)
            pen.Line(corner[i], corner[(i + 1) % 4]);
    }
}

/// A Warcraft III `PRE2`'s emission area, and the way it fires.
///
/// Placed the way the renderer spawns into it: `PlaneShape` samples ±width/2 by
/// ±length/2 in a frame turned 90° about Z from the node's
/// (`kPE2SpawnFrameRotation`), which lands LENGTH on the node's X and WIDTH on
/// its Y, and every particle leaves in a cone around +Z. The plane is a model
/// fact and is drawn at model size; the normal says only which way, so it is
/// drawn in marker units — how far a particle travels is speed times lifespan,
/// not something the plane knows.
/// @p area false draws the direction arrow alone: an emitter far from the
/// selection is still WHERE it is and still points somewhere, and its rectangle
/// is the part that crosses half the viewport (§3). With the area comes the
/// cone (`EmissionCone`), drawn by @p symbol.
void EmissionPlane(const Pen& pen, const Pen& symbol, const Matrix44f& frame, f32 width, f32 length,
                   f32 latitudeDegrees, f32 unit, bool area = true) {
    if (area)
        EmissionCone(symbol, frame, latitudeDegrees, unit);
    const f32 hx = area ? std::abs(length) * 0.5f : 0.0f;
    const f32 hy = area ? std::abs(width) * 0.5f : 0.0f;
    const auto at = [&](f32 x, f32 y) {
        return whiteout::transform_point(Vector3f{x, y, 0.0f}, frame);
    };
    if (hx > 0.0f && hy > 0.0f) {
        const Vector3f c[4] = {at(-hx, -hy), at(hx, -hy), at(hx, hy), at(-hx, hy)};
        for (i32 i = 0; i < 4; ++i)
            pen.Line(c[i], c[(i + 1) % 4]);
    } else if (hx > 0.0f || hy > 0.0f) {
        pen.Line(at(-hx, -hy), at(hx, hy)); // one side is zero: the area is a line
    }

    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    const Vector3f tip = o + z * (unit * 2.0f);
    pen.Line(o, tip);
    ArrowHead(pen, tip, z, x, y, unit * 0.4f);
}

/// Points spread evenly over the unit sphere, a Fibonacci lattice: the same on
/// every emitter, so a blast is a symbol and not noise.
Vector3f SphereDirection(i32 i, i32 count) {
    const f32 golden = kPi * (3.0f - std::sqrt(5.0f));
    const f32 z = 1.0f - (static_cast<f32>(i) + 0.5f) * 2.0f / static_cast<f32>(count);
    const f32 r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    const f32 a = golden * static_cast<f32>(i);
    return Vector3f{std::cos(a) * r, std::sin(a) * r, z};
}

/// A PopcornFX emitter (`CORN`), as a burst. Its effect is a graph the node
/// only places, so nothing in the record says what shape it fires in; the
/// marker says what it is instead: a core, spikes flying out of it at two
/// lengths, and a jagged shock ring in the node's own plane, so the burst
/// turns with the node. @p full false keeps the core and a smaller ring (§3).
void Blast(const Pen& pen, const Matrix44f& frame, f32 unit, bool full) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    const f32 core = unit * 0.3f;
    Ring(pen, o, x, y, core, 12);
    Ring(pen, o, y, z, core, 12);
    Ring(pen, o, z, x, core, 12);

    constexpr i32 kPoints = 9;
    const f32 outer = unit * (full ? 1.75f : 0.85f);
    const f32 inner = outer * 0.58f;
    Vector3f previous = o + x * outer;
    for (i32 i = 1; i <= kPoints * 2; ++i) {
        const f32 t = static_cast<f32>(i) * kPi / static_cast<f32>(kPoints);
        const f32 r = (i % 2 == 0) ? outer : inner;
        const Vector3f p = o + x * (std::cos(t) * r) + y * (std::sin(t) * r);
        pen.Line(previous, p);
        previous = p;
    }
    if (!full)
        return;
    // Narrow spikes rather than lines, so they read as debris thrown out and
    // not as a light's beams.
    constexpr i32 kSpikes = 14;
    for (i32 i = 0; i < kSpikes; ++i) {
        const Vector3f d0 = SphereDirection(i, kSpikes);
        const Vector3f d = x * d0.x + y * d0.y + z * d0.z;
        Vector3f u, v;
        PerpendicularBasis(d, &u, &v);
        const f32 length = unit * ((i % 2 == 0) ? 2.5f : 1.55f);
        const Vector3f root = o + d * (core * 1.4f);
        const Vector3f tip = o + d * length;
        const f32 w = unit * 0.09f;
        pen.Line(root + u * w, tip);
        pen.Line(root - u * w, tip);
    }
}

/// A Warcraft III `PREM` (particle emitter 1), as a spray. Each particle is a
/// model fired from the node into a cone around its +Z: `latitude` off the
/// axis either way, turned by up to `longitude` about it (`ConeShape`), so a
/// longitude of zero fans in the node's XZ plane and one of a quarter turn
/// fills the cone. A nozzle behind the node, the cone's edge rays and the rim
/// they open onto, and droplets inside it: the spread drawn is the one the
/// game fires. In marker units, as a PRE2's arrow is — how far a particle
/// flies is speed times lifespan, which the cone does not know.
/// @p full false keeps the nozzle and the edge rays, shorter (§3).
void Spray(const Pen& pen, const Matrix44f& frame, f32 latitude, f32 longitude, f32 unit, bool full) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    const f32 nozzle = unit * 0.2f;
    const f32 back = unit * 0.7f;
    for (const f32 s : {-1.0f, 1.0f}) {
        pen.Line(o + x * (nozzle * s) - z * back, o + x * (nozzle * s));
        pen.Line(o + y * (nozzle * s) - z * back, o + y * (nozzle * s));
    }
    Ring(pen, o, x, y, nozzle, 10);
    Ring(pen, o - z * back, x, y, nozzle, 10);

    const f32 spread = std::min(std::abs(latitude), kPi * 0.95f);
    const f32 turn = std::min(std::abs(longitude), kPi * 0.5f);
    const f32 length = unit * (full ? 3.3f : 1.8f);
    const auto direction = [&](f32 off, f32 about) {
        const f32 s = std::sin(off);
        return x * (s * std::cos(about)) + y * (s * std::sin(about)) + z * std::cos(off);
    };
    // The rim: the cone's edge, `spread` off the axis, over the two arcs the
    // turn sweeps (a signed latitude reaches the opposite side), which close
    // into one ring once the turn is a quarter.
    constexpr i32 kPerArc = 6;
    const bool ring = turn >= kPi * 0.5f - 1e-3f;
    for (i32 arc = 0; arc < (ring ? 1 : 2); ++arc) {
        const f32 centre = arc == 0 ? 0.0f : kPi;
        const f32 from = ring ? 0.0f : centre - turn;
        const f32 span = ring ? 2.0f * kPi : 2.0f * turn;
        const i32 steps = ring ? kPerArc * 2 : kPerArc;
        Vector3f previous = o + direction(spread, from) * length;
        for (i32 i = 0; i <= steps; ++i) {
            const f32 about = from + span * static_cast<f32>(i) / static_cast<f32>(steps);
            const Vector3f tip = o + direction(spread, about) * length;
            // Every other step a ray, so the cone has ribs and not a curtain;
            // reduced, its edges alone.
            const i32 every = full ? 2 : ring ? steps / 4 : steps;
            if (i % every == 0)
                pen.Line(o + direction(spread, about) * (nozzle * 1.2f), tip);
            if (full && i > 0)
                pen.Line(previous, tip);
            previous = tip;
        }
    }
    if (!full)
        return;
    // The droplets: small diamonds at fixed places through the cone, nearer
    // the rim the further out, as a spray thins.
    constexpr i32 kDrops = 14;
    const f32 drop = unit * 0.12f;
    for (i32 i = 0; i < kDrops; ++i) {
        // Inside the cone and short of the rim, so they never read as part of it.
        const f32 along = 0.3f + 0.6f * std::fmod(static_cast<f32>(i) * 0.618034f, 1.0f);
        const f32 off = spread * (0.2f + 0.65f * std::fmod(static_cast<f32>(i) * 0.414214f, 1.0f));
        const f32 about = ring ? static_cast<f32>(i) * 2.399963f
                               : ((i % 2 == 0) ? 0.0f : kPi) +
                                     turn * (2.0f * std::fmod(static_cast<f32>(i) * 0.7548777f, 1.0f) - 1.0f);
        const Vector3f c = o + direction(off, about) * (length * along);
        pen.Line(c - x * drop, c + x * drop);
        pen.Line(c - y * drop, c + y * drop);
        pen.Line(c - z * drop, c + z * drop);
    }
}

/// The pen a burst or a spray is drawn with: a stroke kEmitterStrokePixels
/// wide where the node is not already at its state's weight. Their lines are
/// many and short, and at one hardware pixel the two shapes read as a smudge
/// rather than as what they are.
constexpr f32 kEmitterStrokePixels = 2.0f;

/// A StarCraft II effect's body (X2, D§16.1), its dashed lines in dashes
/// @p dash long.
void Sc2BodyLines(const Pen& pen, const Sc2Body& body, f32 dash) {
    for (const std::vector<Vector3f>& line : body.lines)
        for (usize i = 1; i < line.size(); ++i)
            pen.Line(line[i - 1], line[i]);
    for (const std::vector<Vector3f>& line : body.dashed)
        for (usize i = 1; i < line.size(); ++i) {
            const Vector3f d = line[i] - line[i - 1];
            const f32 length = d.length();
            const i32 dashes = std::clamp(static_cast<i32>(length / std::max(dash, 1e-6f)), 1, 64);
            for (i32 k = 0; k < dashes; k += 2)
                pen.Line(line[i - 1] + d * (static_cast<f32>(k) / dashes),
                         line[i - 1] + d * (static_cast<f32>(k + 1) / dashes));
        }
}

/// Render units per the record's at a node: its frame's first row.
f32 FrameUnit(const Matrix44f& m) {
    return Vector3f{m.data[0][0], m.data[0][1], m.data[0][2]}.length();
}

Pen Weighted(const Pen& pen, const NodeShapeFrame& here, const CameraShapeContext& cameras) {
    Pen out = pen;
    if (out.halfWidth > 0.0f || !cameras.eye || here.pixel <= 0.0f)
        return out;
    out.halfWidthPx = kEmitterStrokePixels * 0.5f;
    out.halfWidth = out.halfWidthPx * here.pixel;
    out.eye = *cameras.eye;
    return out;
}

/// The node axis a Warcraft III ribbon's span is drawn along: `heightAbove`
/// toward +Y, `heightBelow` toward -Y, the edge the renderer sweeps
/// (`RibbonEmitter::SetState`).
const Vector3f kRibbonSpanAxis{0.0f, 1.0f, 0.0f};

/// A Warcraft III ribbon, as the edge it lays down: one line through the node,
/// `heightAbove` to one side and `heightBelow` to the other, in model units,
/// with a short tick at each end so where the strip stops reads from any angle.
///
/// @p ticks also draws, with @p symbol, what says it is a ribbon: a length of
/// the strip that edge leaves behind it, narrowing and waving as it trails
/// off. Down the node's -X and in marker units — a symbol, since where a
/// ribbon really trails is wherever the node has just been.
void RibbonSpan(const Pen& pen, const Pen& symbol, const Matrix44f& frame, f32 above, f32 below, f32 unit,
                bool ticks = true) {
    const Vector3f top = whiteout::transform_point(kRibbonSpanAxis * above, frame);
    const Vector3f bottom = whiteout::transform_point(kRibbonSpanAxis * -below, frame);
    const Vector3f tick = AxisOf(frame, 2) * (unit * 0.25f);
    if ((top - bottom).length_squared() > 1e-10f) {
        pen.Line(bottom, top);
        if (ticks) {
            pen.Line(top - tick, top + tick);
            pen.Line(bottom - tick, bottom + tick);
            constexpr i32 kSteps = 6;
            const Vector3f back = AxisOf(frame, 0) * (-unit * 3.0f);
            const Vector3f wave = AxisOf(frame, 2) * (unit * 0.35f);
            const Vector3f middle = (top + bottom) * 0.5f;
            const auto along = [&](const Vector3f& edge, i32 step) {
                const f32 t = static_cast<f32>(step) / kSteps;
                // Toward the middle as it goes: a ribbon's end is its thin end.
                return middle + (edge - middle) * (1.0f - 0.55f * t) + back * t +
                       wave * (std::sin(t * kPi * 1.5f) * t);
            };
            for (i32 step = 1; step <= kSteps; ++step) {
                symbol.Line(along(top, step - 1), along(top, step));
                symbol.Line(along(bottom, step - 1), along(bottom, step));
                if (step % 2 == 0)
                    symbol.Line(along(top, step), along(bottom, step));
            }
        }
    }
    // The node itself, which is all a ribbon with both heights at zero is —
    // and which is otherwise easy to lose somewhere along the line.
    Diamond(pen, frame, unit * 0.22f);
}

/// A StarCraft II volume — a hit test, an attachment's — as the game reads its
/// record (EDIT_MODE_SC2_PROFILE_PLAN.md S7.2): framed by its own transform
/// under the bone it rides, half sizes for a box, and a capsule or cylinder
/// upright, @p y long between its ends' centres, round its origin, which is
/// how every shipped one stands on the ground. The bone's scale stretches it,
/// unevenly where the bone's bind is, as it does in the game.
void Sc2Volume(const Pen& pen, wem::native::M3HitTestShapeType type, f32 x, f32 y, f32 z, const Matrix44f& transform,
               const Matrix44f& frame, f32 unit) {
    const Matrix44f space = wem::WemFrameOf(transform) * frame;
    // @p unit is a render length and the sizes are the record's: the floor is
    // taken back through the frame, or it outgrows every shape on a scaled bone.
    const f32 radius = std::max(x, unit * 0.1f / std::max(FrameScale(space), 1e-6f));
    switch (type) {
    case wem::native::M3HitTestShapeType::Sphere:
        WireSphere(pen, space, Vector3f{0, 0, 0}, radius);
        break;
    case wem::native::M3HitTestShapeType::Capsule:
    case wem::native::M3HitTestShapeType::Cylinder:
        WireTube(pen, space, Vector3f{0, 0, -y * 0.5f}, Vector3f{0, 0, y * 0.5f}, radius);
        break;
    case wem::native::M3HitTestShapeType::Mesh:
        Diamond(pen, space, unit * 0.4f);
        break;
    default:
        // WEM's ground axes are the record's two swapped.
        WireBox(pen, space, Vector3f{-y, -x, -z}, Vector3f{y, x, z});
        break;
    }
}

/// A collider, where the file puts it — which is where the renderer's
/// Collision Markers draw it (`MdxModelAdapter::GetCollisionShapes`).
///
/// MDX mixes two conventions, and so does this. A sphere's centre is a MODEL
/// space point with no tie to the pivot: arthas2's chest sphere hangs 65 units
/// off its node, and 96 of the corpus's 424 spheres sit off theirs. Every other
/// shape is corners AROUND the pivot, in model axes. @p bind is the node's rest
/// world; `inverse(bind) * frame` takes a model-space point to where the node
/// now stands, so a shape rides its node exactly as the game moves it.
void BuildCollision(const Pen& pen, const wem::Node& node, const Matrix44f& bind,
                    const Matrix44f& frame, f32 unit) {
    const auto* payload = std::get_if<wem::CollisionPayload>(&node.payload);
    if (!payload) {
        Diamond(pen, frame, unit * 0.4f);
        return;
    }
    const Matrix44f toFrame = Matrix44f::inverse(bind) * frame;
    const Matrix44f aroundPivot = Matrix44f::translation(OriginOf(bind)) * toFrame;
    const wem::CollisionShapeDesc& shape = payload->shape;
    if (shape.hitTest != wem::Sc2HitTest::None && shape.sc2) {
        const wem::native::M3HitTest& record = *shape.sc2;
        Sc2Volume(pen, record.shapeType, record.sizeX, record.sizeY, record.sizeZ, record.transform, frame, unit);
        return;
    }
    switch (shape.kind) {
    case wem::CollisionShapeKind::Sphere:
        WireSphere(pen, toFrame, shape.sphere.center, std::max(shape.sphere.radius, unit * 0.1f));
        break;
    case wem::CollisionShapeKind::Cylinder:
        // Its two end centres are corners like a box's, around the pivot —
        // which is where the Collision Markers draw them.
        WireTube(pen, aroundPivot, shape.box.minimum, shape.box.maximum,
                 std::max(shape.sphere.radius, unit * 0.1f));
        break;
    case wem::CollisionShapeKind::Capsule:
        WireTube(pen, aroundPivot, Vector3f{0, 0, 0},
                 Vector3f{0, 0, shape.height > 0.0f ? shape.height : unit * 2.0f},
                 std::max(shape.sphere.radius, unit * 0.1f));
        break;
    case wem::CollisionShapeKind::Plane: {
        const f32 half = unit * 1.5f;
        WireBox(pen, aroundPivot, Vector3f{-half, -half, 0.0f}, Vector3f{half, half, 0.0f});
        break;
    }
    case wem::CollisionShapeKind::Box:
    case wem::CollisionShapeKind::Hull:
    default:
        // A box with no size yet (a fresh one) would be twelve lines on one
        // point: the node itself is drawn instead, so it can still be found.
        if ((shape.box.maximum - shape.box.minimum).length_squared() < 1e-10f)
            Diamond(pen, frame, unit * 0.4f);
        else
            WireBox(pen, aroundPivot, shape.box.minimum, shape.box.maximum);
        break;
    }
}

/// Where a projector's record space stands in @p frame's: under its offset,
/// with WEM's ground axes the record's two swapped, so a record point
/// (x, y, z) sits at (-y, x, z) (`WemFrameOf`). The three angles are kept, not
/// drawn: every shipped one is zero.
Matrix44f ProjectorSpace(const wem::native::M3Projector& record, const Matrix44f& frame) {
    Matrix44f swap = Matrix44f::identity();
    swap.data[0][0] = 0.0f;
    swap.data[0][1] = 1.0f;
    swap.data[1][0] = -1.0f;
    swap.data[1][1] = 0.0f;
    return Matrix44f::translation(record.offset.initValue) * swap * frame;
}

/// A projector's volume in its record space: the box the game builds
/// (`sub_1025DDE60`), each edge pair widened about its middle to @p least so a
/// flat one still shows, its order kept (left past right mirrors the image);
/// or, for a perspective one, its frustum down -Z: `top` the near plane,
/// `bottom` the far one, and `left`..`back` the far rectangle.
struct ProjectorVolume {
    bool perspective = false;
    f32 left = 0, right = 0, front = 0, back = 0, bottom = 0, top = 0;
    f32 nearHalf = 0; ///< A frustum's near rectangle, as a share of its far one.
};

ProjectorVolume VolumeOf(const wem::native::M3Projector& record, f32 least) {
    ProjectorVolume v;
    const auto widened = [&](f32 a, f32 b) {
        if (std::fabs(b - a) >= 2.0f * least)
            return std::pair{a, b};
        const f32 mid = 0.5f * (a + b), half = b >= a ? least : -least;
        return std::pair{mid - half, mid + half};
    };
    if (record.projectionType == wem::native::M3ProjectionType::Orthographic) {
        std::tie(v.left, v.right) = widened(record.boxOffsetXLeft.initValue, record.boxOffsetXRight.initValue);
        std::tie(v.front, v.back) = widened(record.boxOffsetYFront.initValue, record.boxOffsetYBack.initValue);
        std::tie(v.bottom, v.top) = widened(record.boxOffsetZBottom.initValue, record.boxOffsetZTop.initValue);
        return v;
    }
    v.perspective = true;
    const f32 nearZ = std::max(record.near.initValue, 0.0f);
    const f32 farZ = std::max(record.far.initValue, nearZ + least);
    const f32 h = farZ * std::tan(std::clamp(record.fieldOfView.initValue, 0.01f, 3.0f) * 0.5f);
    const f32 w = h * (record.aspectRatio.initValue > 0.0f ? record.aspectRatio.initValue : 1.0f);
    v.left = -w, v.right = w, v.front = -h, v.back = h;
    v.bottom = -farZ, v.top = -nearZ;
    v.nearHalf = nearZ / farZ;
    return v;
}

/// The least size a projector's edge pair is drawn at, in record units, as
/// `Sc2Volume`'s floor.
f32 ProjectorLeast(const Matrix44f& space, f32 unit) {
    return unit * 0.1f / std::max(FrameScale(space), 1e-6f);
}

/// A projector (`PROJ`), as what it does: its volume, the box or the frustum,
/// and down it the way it casts, an arrow from the top face (the lens) to the
/// bottom (the far plane). @p full adds, with @p detail, the image: where it
/// lands at full strength (the box's middle plane, a frustum's far one), a
/// triangle on the edge its texture's top is drawn along, a tick across the
/// corner the texture starts at (UV 0, 0: left, back), and the two planes a
/// box's depth fade starts at (`SplatAttenuationProjector`). The volume is as
/// authored, so an off-centre or inverted one shows as one.
void ProjectorShape(const Pen& pen, const Pen& detail, const wem::native::M3Projector& record,
                    const Matrix44f& frame, f32 unit, bool full) {
    const Matrix44f space = ProjectorSpace(record, frame);
    const ProjectorVolume v = VolumeOf(record, ProjectorLeast(space, unit));
    const auto at = [&](f32 x, f32 y, f32 z) { return transform_point(Vector3f{x, y, z}, space); };
    // The rectangle at depth @p z, a frustum's narrowed toward its apex.
    const auto rect = [&](f32 z, f32 share) {
        const f32 cx = 0.5f * (v.left + v.right), cy = 0.5f * (v.front + v.back);
        const f32 hx = 0.5f * (v.right - v.left) * share, hy = 0.5f * (v.back - v.front) * share;
        return std::array<Vector3f, 4>{at(cx - hx, cy - hy, z), at(cx + hx, cy - hy, z), at(cx + hx, cy + hy, z),
                                       at(cx - hx, cy + hy, z)};
    };
    const auto loop = [](const Pen& p, const std::array<Vector3f, 4>& c) {
        for (i32 k = 0; k < 4; ++k)
            p.Line(c[k], c[(k + 1) % 4]);
    };
    const std::array<Vector3f, 4> lens = rect(v.top, v.perspective ? v.nearHalf : 1.0f);
    const std::array<Vector3f, 4> far = rect(v.bottom, 1.0f);
    loop(pen, lens);
    loop(pen, far);
    for (i32 k = 0; k < 4; ++k)
        pen.Line(lens[k], far[k]);

    // The cast, through the middle: the lens's centre to the far plane's,
    // headed a fifth of the narrower side across.
    const f32 cx = 0.5f * (v.left + v.right), cy = 0.5f * (v.front + v.back);
    const f32 depth = v.top - v.bottom;
    const f32 head = std::min(0.2f * std::min(std::fabs(v.right - v.left), std::fabs(v.back - v.front)),
                              0.35f * std::fabs(depth));
    const f32 rise = depth >= 0.0f ? head : -head;
    pen.Line(at(cx, cy, v.top), at(cx, cy, v.bottom));
    for (const auto& [dx, dy] : {std::pair{head * 0.5f, 0.0f}, std::pair{0.0f, head * 0.5f}}) {
        pen.Line(at(cx, cy, v.bottom), at(cx + dx, cy + dy, v.bottom + rise));
        pen.Line(at(cx, cy, v.bottom), at(cx - dx, cy - dy, v.bottom + rise));
    }
    if (!full)
        return;

    // The image, where it lands at full strength.
    const f32 imageZ = v.perspective ? v.bottom : 0.5f * (v.top + v.bottom);
    const std::array<Vector3f, 4> image = rect(imageZ, 1.0f);
    if (!v.perspective)
        loop(detail, image);
    // Its top: a triangle standing out from the back edge, as a 3ds Max
    // camera's up. `image` runs (left, front), (right, front), (right, back),
    // (left, back).
    const f32 out = v.back >= v.front ? 1.0f : -1.0f;
    const f32 halfBase = 0.15f * std::fabs(v.right - v.left);
    const f32 tall = 0.18f * std::fabs(v.back - v.front);
    const Vector3f apex = at(cx, v.back + out * tall, imageZ);
    pen.Line(at(cx - halfBase, v.back, imageZ), apex);
    pen.Line(apex, at(cx + halfBase, v.back, imageZ));
    detail.Line(image[3] + (image[2] - image[3]) * 0.25f, image[3] + (image[0] - image[3]) * 0.25f);

    // Where the fade starts: full strength within (1 - 1/a) of the half depth
    // from the middle, nothing at the faces (`Sc2SplatFadeScale`).
    const f32 keep = record.attenuationDistance >= 0.001f ? 1.0f - 1.0f / record.attenuationDistance : 1.0f;
    if (v.perspective || keep >= 0.999f || keep <= 0.01f)
        return;
    for (const f32 side : {-1.0f, 1.0f}) {
        const std::array<Vector3f, 4> plane = rect(imageZ + side * keep * 0.5f * depth, 1.0f);
        for (i32 k = 0; k < 4; ++k) {
            constexpr i32 kDashes = 9;
            const Vector3f d = plane[(k + 1) % 4] - plane[k];
            for (i32 s = 0; s < kDashes; s += 2)
                detail.Line(plane[k] + d * (static_cast<f32>(s) / kDashes),
                            plane[k] + d * (static_cast<f32>(s + 1) / kDashes));
        }
    }
}

/// A bone's shadow box (`SHBX`), round the bone in its length and width and
/// up from it in its height.
void ShadowBox(const Pen& pen, const wem::native::M3ShadowBox& box, const Matrix44f& frame) {
    const f32 x = box.length.initValue * 0.5f, y = box.width.initValue * 0.5f;
    WireBox(pen, frame, Vector3f{-y, -x, 0.0f}, Vector3f{y, x, box.height.initValue});
}

/// A camera's own axes in render space. Up is squared against the view the way
/// the viewer's direct camera squares it (`Camera::ComputeUpFromLookDirection`),
/// so the frustum drawn here is the one looking through the camera shows.
struct CameraBasis {
    Vector3f eye{0, 0, 0};
    Vector3f forward{1, 0, 0};
    Vector3f up{0, 0, 1};
    Vector3f right{0, -1, 0};
    Vector3f target{0, 0, 0};
    bool hasTarget = false;
};

/// A camera's target where its node stands at @p frame: a model-space point,
/// placed the way a collision sphere's centre is, so it stays put while the
/// camera is dragged.
Vector3f PlacedTarget(const wem::CameraPayload& camera, const Matrix44f& bind, const Matrix44f& frame) {
    return whiteout::transform_point(camera.target, Matrix44f::inverse(bind) * frame);
}

CameraBasis CameraBasisOf(const wem::CameraPayload& camera, const Matrix44f& bind,
                          const NodeShapeFrame& here, const CameraConvention& convention) {
    const Matrix44f& frame = here.frame;
    CameraBasis b;
    b.eye = OriginOf(frame);
    Vector3f upHint{0, 0, 1};
    if (convention.aimsAtTarget) {
        b.target = here.target ? *here.target : PlacedTarget(camera, bind, frame);
        const Vector3f toTarget = b.target - b.eye;
        b.hasTarget = toTarget.length_squared() > 1e-10f;
        b.forward = b.hasTarget ? toTarget.normalized() : AxisOf(frame, 0);
    } else {
        const Vector3f forward = whiteout::transform_normal(convention.forward, frame);
        b.forward = forward.length_squared() > 1e-10f ? forward.normalized() : Vector3f{1, 0, 0};
        upHint = whiteout::transform_normal(convention.up, frame);
    }
    b.right = ::whiteout::cross(b.forward, upHint);
    if (b.right.length_squared() < 1e-6f)
        b.right = ::whiteout::cross(b.forward, Vector3f{1, 0, 0});
    b.right = b.right.normalized();
    b.up = ::whiteout::cross(b.right, b.forward).normalized();
    // The up turned away from the right, as `renderer::Camera` rolls its view.
    if (here.roll != 0.0f) {
        const f32 c = std::cos(here.roll), s = std::sin(here.roll);
        const Vector3f right = b.right;
        b.right = right * c + b.up * s;
        b.up = b.up * c - right * s;
    }
    return b;
}

/// A film camera, behind the eye and facing down the view: a lens flaring out
/// to the eye, the body, and two reels on top, which is what says which way is
/// up. @p s is the size of one camera unit.
void CameraBody(const Pen& pen, const CameraBasis& b, f32 s) {
    const auto at = [&](f32 along, f32 side, f32 high) {
        return b.eye + b.forward * (along * s) + b.right * (side * s) + b.up * (high * s);
    };
    const auto square = [&](Vector3f* out, f32 along, f32 halfSide, f32 halfHigh) {
        out[0] = at(along, -halfSide, -halfHigh);
        out[1] = at(along, halfSide, -halfHigh);
        out[2] = at(along, halfSide, halfHigh);
        out[3] = at(along, -halfSide, halfHigh);
    };
    constexpr f32 kLensBack = -0.6f;
    constexpr f32 kBodyBack = -2.0f;
    constexpr f32 kBodyHigh = 0.5f;
    Vector3f lensFront[4], lensBack[4], bodyFront[4], bodyBack[4];
    square(lensFront, 0.0f, 0.42f, 0.42f);
    square(lensBack, kLensBack, 0.24f, 0.24f);
    square(bodyFront, kLensBack, 0.4f, kBodyHigh);
    square(bodyBack, kBodyBack, 0.4f, kBodyHigh);
    for (i32 i = 0; i < 4; ++i) {
        const i32 next = (i + 1) % 4;
        pen.Line(lensFront[i], lensFront[next]);
        pen.Line(lensFront[i], lensBack[i]);
        pen.Line(bodyFront[i], bodyFront[next]);
        pen.Line(bodyBack[i], bodyBack[next]);
        pen.Line(bodyFront[i], bodyBack[i]);
    }
    constexpr f32 kReel = 0.33f;
    for (const f32 along : {-0.95f, -1.65f})
        Ring(pen, at(along, 0.0f, kBodyHigh + kReel), b.forward, b.up, kReel * s, 16);
}

/// What the camera sees, out to its target — the rectangle there is what it
/// frames at that depth — or, with no target, out to a length in camera units.
/// Drawn with a pen that keeps no copy: the frustum is never a hit area.
void CameraFrustum(const Pen& pen, const CameraBasis& b, const wem::CameraPayload& camera, f32 posedFov,
                   const CameraShapeContext& context, f32 s) {
    const f32 aspect = std::max(context.aspect, 0.01f);
    const f32 fov = std::clamp(posedFov > 0.0f ? posedFov : camera.fov, 0.01f, kPi - 0.01f);
    const f32 vertical = VerticalFovOf(context.convention, camera, fov, aspect);
    const f32 halfHigh = std::tan(0.5f * vertical);
    const f32 halfSide = halfHigh * aspect;

    const f32 toTarget = b.hasTarget ? (b.target - b.eye).length() : 0.0f;
    const f32 depth = std::max(toTarget, s * 4.0f);
    const Vector3f centre = b.eye + b.forward * depth;
    const Vector3f side = b.right * (halfSide * depth);
    const Vector3f high = b.up * (halfHigh * depth);
    const Vector3f corner[4] = {centre - side - high, centre + side - high, centre + side + high,
                                centre - side + high};
    for (i32 i = 0; i < 4; ++i) {
        pen.Line(b.eye, corner[i]);
        pen.Line(corner[i], corner[(i + 1) % 4]);
    }
    if (b.hasTarget)
        pen.Line(b.eye, b.target);
}

/// How big a camera's target is drawn, in camera units: half its box's side.
constexpr f32 kCameraTargetHalf = 0.3f;

/// The point a camera looks at, as the box 3ds Max gives a camera's target,
/// square to the view through it. A part of the camera with a state of its
/// own, so it takes its own pen.
void CameraTarget(const Pen& pen, const CameraBasis& b, f32 s) {
    const f32 half = s * kCameraTargetHalf;
    Vector3f c[8];
    for (i32 i = 0; i < 8; ++i)
        c[i] = b.target + b.right * ((i & 1) ? half : -half) + b.up * ((i & 2) ? half : -half) +
               b.forward * ((i & 4) ? half : -half);
    constexpr i32 kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                   {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : kEdges)
        pen.Line(c[e[0]], c[e[1]]);
}

/// A FaceFX actor, as the face it moves: a head's outline, two eyes and an
/// open mouth, drawn in the node's YZ plane so it looks out along +X, the way a
/// Warcraft III model faces. @p full false keeps the outline and the mouth,
/// smaller (§3).
void Face(const Pen& pen, const Matrix44f& frame, f32 unit, bool full) {
    const Vector3f o = OriginOf(frame);
    const Vector3f side = AxisOf(frame, 1);
    const Vector3f up = AxisOf(frame, 2);
    const f32 s = unit * (full ? 1.25f : 0.7f);
    const auto oval = [&](f32 atSide, f32 atUp, f32 halfSide, f32 halfUp, i32 segments) {
        const Vector3f c = o + side * (atSide * s) + up * (atUp * s);
        Vector3f previous = c + side * (halfSide * s);
        for (i32 i = 1; i <= segments; ++i) {
            const f32 t = static_cast<f32>(i) * 2.0f * kPi / static_cast<f32>(segments);
            const Vector3f p = c + side * (std::cos(t) * halfSide * s) + up * (std::sin(t) * halfUp * s);
            pen.Line(previous, p);
            previous = p;
        }
    };
    oval(0.0f, 0.0f, 0.82f, 1.05f, 20);
    oval(0.0f, -0.46f, 0.3f, 0.2f, 10);
    if (!full)
        return;
    for (const f32 eye : {-0.32f, 0.32f})
        oval(eye, 0.3f, 0.13f, 0.09f, 8);
    // The brow line, which is most of what tells a face from a socket.
    pen.Line(o + side * (-0.5f * s) + up * (0.56f * s), o + side * (-0.14f * s) + up * (0.5f * s));
    pen.Line(o + side * (0.5f * s) + up * (0.56f * s), o + side * (0.14f * s) + up * (0.5f * s));
}

/// @p frame without @p node's bind turn (`NodeFrame`): the frame a bone's
/// stored tip was measured in.
Matrix44f Unturned(const wem::NodeTree& tree, u32 node, const Matrix44f& frame) {
    if (tree.rig != wem::RigConvention::PivotRelative || node >= tree.size() ||
        tree.nodes[node].kind == wem::NodeKind::Camera)
        return frame;
    wem::Transform back;
    back.rotation = wem::FromMatrix(tree.bindFrame(node)).rotation.inverse();
    return wem::ToMatrix(back) * frame;
}

} // namespace

std::optional<Vector3f> CameraTargetOf(const wem::NodeTree& tree, u32 node, const Matrix44f& frame,
                                       const CameraConvention& convention) {
    if (node >= tree.size() || !convention.aimsAtTarget || tree.nodes[node].kind != wem::NodeKind::Camera)
        return std::nullopt;
    const auto* camera = std::get_if<wem::CameraPayload>(&tree.nodes[node].payload);
    if (!camera)
        return std::nullopt;
    return PlacedTarget(*camera, wem::ToMatrix(tree.worldBind(node)), frame);
}

std::vector<Vector3f> ProjectorCorners(const wem::Node& node, const Matrix44f& frame) {
    const auto* projector = std::get_if<wem::ProjectorPayload>(&node.payload);
    if (!projector || node.kind != wem::NodeKind::Projector)
        return {};
    const Matrix44f space = ProjectorSpace(projector->record, frame);
    const ProjectorVolume v = VolumeOf(projector->record, 0.0f);
    std::vector<Vector3f> corners;
    for (const auto& [z, share] : {std::pair{v.top, v.perspective ? v.nearHalf : 1.0f}, std::pair{v.bottom, 1.0f}})
        for (const f32 x : {v.left, v.right})
            for (const f32 y : {v.front, v.back}) {
                const f32 cx = 0.5f * (v.left + v.right), cy = 0.5f * (v.front + v.back);
                corners.push_back(transform_point(Vector3f{cx + (x - cx) * share, cy + (y - cy) * share, z}, space));
            }
    return corners;
}

f32 BoneFinWidth(f32 length, f32 unit) {
    // The width follows the length so a finger does not wear a thigh's fin, with
    // a floor in marker units so a bone shorter than its own joint is still a
    // shape rather than a dot — and a ceiling at 40% of the bone, so the floor
    // cannot turn a short one into a blob.
    return std::min(std::max(length * 0.12f, unit * 0.22f), length * 0.4f);
}

f32 FrameScale(const Matrix44f& frame) {
    f32 sum = 0.0f;
    for (i32 row = 0; row < 3; ++row)
        sum += Vector3f{frame.data[row][0], frame.data[row][1], frame.data[row][2]}.length();
    return sum / 3.0f;
}

f32 BoneBodyWidth(const wem::Node& node, f32 length, f32 unit, f32 scale, f32 pixel) {
    // An own width is a size in the model, so a tongue's bone is the tongue's
    // size at any zoom: no floor in marker units, only the one pixel that
    // keeps it a shape.
    if (node.display.width > 0.0f)
        return std::max(node.display.width * scale, pixel);
    return BoneFinWidth(length, unit);
}

const NodeInks& Inks() {
    return s_inks;
}

void SetNodeInks(const NodeInks& inks) {
    s_inks = inks;
}

/// The first palette's helper is a warm slate, not cool. A helper used to
/// share the bone's 229° hue and differ only in value, so the two families
/// read as one at any distance; 30° puts it on the other side of neutral (§1).
u32 NodeKindColorRgba(const wem::Node& node) {
    // The node's own (RIGGING §2), which stands where the kind's ink stood.
    if (node.display.color != 0)
        return node.display.color;
    const NodeInks& inks = s_inks;
    switch (node.kind) {
    case wem::NodeKind::Bone:
        return inks.bone;
    case wem::NodeKind::Helper:
        return inks.helper;
    case wem::NodeKind::Attachment:
        return inks.attachment;
    case wem::NodeKind::Light: {
        const auto* light = std::get_if<wem::LightPayload>(&node.payload);
        if (!light)
            // The first palette's is a warm off-white at exactly the held
            // value. Not the old pale yellow held down, which landed 15 points
            // from a camera at Rest and made "a light with no payload" and "an
            // unfocused camera" the same mark (measured in G-R2).
            return inks.light;
        // A light wears its own colour, which is the one entry in this table
        // the FILE chooses — so it is the one that can collide with a state.
        // A pale light is very nearly the hover cream, so the VALUE is held at
        // 0.80 and the hue and saturation are kept: the light still looks like
        // the colour it casts, and is not mistaken for a node under the
        // pointer.
        const f32 value = std::max({light->color.x, light->color.y, light->color.z});
        const f32 hold = value > 0.80f ? 0.80f / value : 1.0f;
        const auto ch = [hold](f32 v) {
            return static_cast<i32>(std::clamp(v * hold, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        return Rgba(ch(light->color.x), ch(light->color.y), ch(light->color.z), 235);
    }
    case wem::NodeKind::Camera:
        return inks.camera;
    case wem::NodeKind::ParticleEmitter:
    case wem::NodeKind::Wc3ParticleEmitter1:
    case wem::NodeKind::Wc3ParticleEmitter2:
    case wem::NodeKind::Sc2ParticleEmitter:
    case wem::NodeKind::M2ParticleEmitter:
        return inks.emitter;
    case wem::NodeKind::Wc3CornEmitter:
        // Another system than the classic emitters: the first palette's is a
        // redder fire than their orange, and further from the selection's.
        return inks.corn;
    case wem::NodeKind::RibbonEmitter:
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
        return inks.ribbon;
    case wem::NodeKind::Event:
        return inks.event;
    case wem::NodeKind::CollisionShape:
        return inks.collision;
    case wem::NodeKind::ForceField:
        return inks.forceField;
    case wem::NodeKind::VertexWarp:
        return inks.vertexWarp;
    case wem::NodeKind::Wc3FaceFx:
        // The first palette's is a skin tone, well off the camera's gold and
        // the emitters' orange.
        return inks.faceFx;
    case wem::NodeKind::Count:
        break;
    }
    return Rgba(200, 200, 200, 235);
}

u32 NodeStateColorRgba(const wem::Node& node, NodeEmphasis emphasis, bool selected, bool hovered,
                       bool frozen, bool placement) {
    if (frozen)
        return s_inks.frozen;
    u32 color = placement ? s_inks.helper : NodeKindColorRgba(node);
    if (selected && hovered)
        color = s_inks.selectedHovered;
    else if (selected)
        color = s_inks.selected;
    else if (hovered)
        color = s_inks.hovered;
    else if (emphasis == NodeEmphasis::Rest)
        // Only where no state has taken the colour already: Rest keeps its HUE
        // and loses its weight, so what family a node belongs to is still
        // readable while the rig recedes behind what is being worked on. A
        // selected node is never Rest, so these two cannot both want the ink.
        color = Dim(color, 0.55f);
    if (wem::hasFlag(node.flags, wem::NodeFlags::Hidden))
        color = Dim(color, 0.5f);
    return color;
}

void BuildTrailLines(const wem::Node& node, std::span<const Vector3f> points,
                     const NodeViewOptions& view, renderer::SceneOverlay& out) {
    const bool always = view.depth == SkeletonDepth::Always;
    const u32 ink = Dim(NodeKindColorRgba(node), 0.6f);
    // A trail is only ever drawn for the nodes being worked on, so it is
    // ghosted wherever a Focus node's own lines would be.
    Pen pen{&out, ToColor(ink),
            always ? renderer::OverlayDepth::Always : renderer::OverlayDepth::Front,
            always ? std::nullopt : std::optional<Vector4f>(ToColor(Dim(ink, 0.35f)))};
    for (usize i = 1; i < points.size(); ++i)
        pen.Line(points[i - 1], points[i]);
}

void BuildGhostLinks(const wem::NodeTree& tree, std::span<const Matrix44f> frames,
                     std::span<const u32> nodes, u32 rgba, const NodeViewOptions& view,
                     renderer::SceneOverlay& out) {
    const bool always = view.depth == SkeletonDepth::Always;
    const u32 ink = Dim(rgba, 0.35f);
    Pen pen{&out, ToColor(ink),
            always ? renderer::OverlayDepth::Always : renderer::OverlayDepth::Front,
            always ? std::nullopt : std::optional<Vector4f>(ToColor(Dim(ink, 0.5f)))};
    for (const u32 node : nodes) {
        if (node >= tree.size() || node >= frames.size())
            continue;
        const u32 parent = tree.nodes[node].parent;
        if (tree.nodes[node].kind != wem::NodeKind::Bone || parent >= frames.size() ||
            !tree.nodes[node].display.linked)
            continue;
        pen.Line(OriginOf(frames[parent]), OriginOf(frames[node]));
    }
}

void BuildGhostOutline(std::span<const Vector3f> ends, u32 rgba, const NodeViewOptions& view,
                       renderer::SceneOverlay& out) {
    // Fainter than the links: a mesh's outline is many more lines.
    const bool always = view.depth == SkeletonDepth::Always;
    const u32 ink = Dim(rgba, 0.28f);
    Pen pen{&out, ToColor(ink),
            always ? renderer::OverlayDepth::Always : renderer::OverlayDepth::Front,
            always ? std::nullopt : std::optional<Vector4f>(ToColor(Dim(ink, 0.5f)))};
    for (usize i = 0; i + 1 < ends.size(); i += 2)
        pen.Line(ends[i], ends[i + 1]);
}

void BuildNodeShapes(const wem::NodeTree& tree, std::span<const NodeShapeFrame> frames,
                     const NodeSelection& selection, u32 hovered, const NodeViewOptions& view,
                     renderer::SceneOverlay& out, std::vector<NodeBodyEdge>* edges,
                     const CameraShapeContext& cameras) {
    const u32 count = std::min<u32>(tree.size(), static_cast<u32>(frames.size()));
    // §2's two questions, decided once per frame: which depth test the solid
    // line takes, and whether a second, faint copy goes behind the mesh.
    const bool always = view.depth == SkeletonDepth::Always;
    const renderer::OverlayDepth solid =
        always ? renderer::OverlayDepth::Always : renderer::OverlayDepth::Front;
    // The bodies drawn solid, laid into the overlay once every node is built.
    std::vector<SolidBatch> solids;

    // §5: a node the pointer lifted is handed to the picker as it stands
    // without the pointer, built again at its own tier and drawn nowhere.
    if (edges && std::any_of(frames.begin(), frames.begin() + count,
                             [](const NodeShapeFrame& frame) { return frame.pickEmphasis.has_value(); })) {
        std::vector<NodeShapeFrame> unlit(frames.begin(), frames.begin() + count);
        for (NodeShapeFrame& frame : unlit) {
            frame.visible = frame.visible && frame.pickEmphasis.has_value();
            frame.emphasis = frame.pickEmphasis.value_or(frame.emphasis);
            frame.pickEmphasis.reset();
        }
        renderer::SceneOverlay nowhere;
        BuildNodeShapes(tree, unlit, selection, wem::kInvalidNode, view, nowhere, edges, cameras);
    }

    for (u32 i = 0; i < count; ++i) {
        const NodeShapeFrame& here = frames[i];
        if (!here.visible)
            continue;
        const wem::Node& node = tree.nodes[i];
        const bool selected = selection.Contains(i);
        // One ink for the whole node: its kind's, or its state's where it is in
        // one. A frozen node is in neither — it is not pickable.
        const bool marked = !here.frozen && (selected || hovered == i);
        u32 ink = NodeStateColorRgba(node, here.emphasis, selected, hovered == i, here.frozen,
                                     here.placement);
        if (here.tint != 0 && !marked && !here.frozen)
            ink = here.emphasis == NodeEmphasis::Rest ? Dim(here.tint, 0.55f) : here.tint;
        // Which nodes earn a ghost (§2): under `Ghost` the ones the user is
        // working on and their neighbourhood, under `Occlude` only the Focus
        // ones — so a selected bone is never invisible — and under `Always`
        // none, because nothing is hidden there to ghost.
        const bool ghosted =
            !always && (view.depth == SkeletonDepth::Ghost
                            ? here.emphasis != NodeEmphasis::Rest
                            : here.emphasis == NodeEmphasis::Focus);
        const auto ghostOf = [&](u32 rgba) -> std::optional<Vector4f> {
            if (!ghosted)
                return std::nullopt;
            // A node in a state keeps most of its colour through the mesh. At
            // the rig's 0.35 a selected bone inside the model was the faintest
            // line of its neighbourhood: a state's colour is darker than a
            // bone's near-white to begin with.
            return ToColor(Dim(rgba, marked ? 0.7f : 0.35f));
        };
        Pen pen{&out, ToColor(ink), solid, ghostOf(ink), nullptr, i};
        // §7: the node wearing a state colour wears it at weight. The ghost
        // through the mesh stays a hardware line — it is the faint half.
        if (marked && cameras.eye && here.pixel > 0.0f) {
            pen.halfWidthPx = kMarkedStrokePixels * 0.5f;
            pen.halfWidth = pen.halfWidthPx * here.pixel;
            pen.eye = *cameras.eye;
        }
        // The same pen, keeping a copy for the picker. A bone draws with the
        // plain one: its fin is the link test's (see the header). A node the
        // POINTER lifted has its hit area from the pass above (§5).
        Pen body = pen;
        body.edges = here.pickEmphasis ? nullptr : edges;
        // A bone's body and joint drawn solid (RIGGING §9); a link and every
        // other mark stay lines. Its hit area is the link test's, as ever.
        if (view.solidBones && node.kind == wem::NodeKind::Bone && !here.placement) {
            pen.solids = &solids;
            pen.viewer = cameras.eye;
            pen.pixel = here.pixel;
        }
        const f32 unit = std::max(here.unit, 1e-4f);
        // @p base for one part of a node that is picked in parts (a camera and
        // its target): the state's ink at weight where that part is picked or
        // pointed at, the kind's where the other one is.
        const auto partPen = [&](const Pen& base, bool picked, bool pointed) {
            Pen part = base;
            const u32 rgba = NodeStateColorRgba(node, here.emphasis, picked, pointed, here.frozen,
                                                here.placement);
            part.color = ToColor(rgba);
            part.ghost = ghostOf(rgba);
            part.halfWidth = part.halfWidthPx = 0.0f;
            if (!here.frozen && (picked || pointed) && cameras.eye && here.pixel > 0.0f) {
                part.halfWidthPx = kMarkedStrokePixels * 0.5f;
                part.halfWidth = part.halfWidthPx * here.pixel;
                part.eye = *cameras.eye;
            }
            return part;
        };

        // §3's one question: is this node reduced? Only a REST node ever is,
        // and a FROZEN one always is whatever `detail` says — frozen means "out
        // of the way", and a frozen collider drawn in full is not.
        const bool reduced =
            here.frozen || (view.detail == NodeDetail::Focused &&
                            here.emphasis == NodeEmphasis::Rest);

        // Every segment has ONE owner, whose ink it wears and whose click it
        // is (node_limbs.h): a bone with one limb child owns the body out to
        // it, as 3ds Max draws a bone, so a selected forearm lights the
        // forearm and not the end of the upper arm. Any other segment belongs
        // to its CHILD, which is what makes clicking a link select the node it
        // leads to rather than the one it hangs off (§7). This node draws its
        // own body here, and the segment in from its parent below when that
        // one is its own.
        // The body in this node's shape, size and fins (RIGGING §2, §5); the
        // half width it was drawn at, or 0 for none.
        const wem::NodeDisplay& display = node.display;
        const f32 scale = FrameScale(here.frame);
        const auto bone = [&](const Vector3f& from, const Vector3f& to) {
            BoneBody body;
            body.from = from;
            body.to = to;
            body.length = (to - from).length();
            if (body.length < 1e-5f)
                return 0.0f;
            body.axis = (to - from) / body.length;
            BodyBasis(here.frame, body.axis, &body.across, &body.up);
            body.width = BoneBodyWidth(node, body.length, unit, scale, here.pixel);
            body.height = display.height > 0.0f ? std::max(display.height * scale, here.pixel) : body.width;
            switch (display.shape) {
            case wem::BoneShape::Box:
                BoneBox(pen, body, display.taper);
                break;
            case wem::BoneShape::Stick:
                pen.Line(from, to);
                break;
            default:
                Octahedron(pen, body);
                break;
            }
            BoneFins(pen, body, display.fins, display.finSize * scale, [&](f32 t, bool side) {
                const f32 half = side ? body.width : body.height;
                switch (display.shape) {
                case wem::BoneShape::Box:
                    return half * (1.0f - std::clamp(display.taper, 0.0f, 1.0f) * t);
                case wem::BoneShape::Stick:
                    return 0.0f;
                default:
                    return t < 0.2f ? half * t / 0.2f : half * (1.0f - t) / 0.8f;
                }
            });
            // Where the bone starts and where it ends, which the fin alone does
            // not say: four faces taper to a point at each end and the eye
            // reads the taper, not the vertex (§1). A cross at each end is the
            // cheapest mark that says "here, exactly". A box's ends are its own,
            // and so are a solid body's: its shading reads the taper.
            if (display.shape == wem::BoneShape::Stick || (display.shape != wem::BoneShape::Box && !pen.solids))
                EndCross(pen, body);
            return body.width;
        };
        // A node standing in as a helper is no bone: no body runs to or from
        // it, and the segment is a link, its child's (`SegmentOwner`).
        if (const u32 child = BodyChildOf(tree, i);
            child < count && frames[child].visible && !here.placement && !frames[child].placement) {
            bone(OriginOf(here.frame), OriginOf(frames[child].frame));
        } else if (child >= tree.size() && HasOwnTip(node) && !here.placement) {
            // A bone no linked child gives an end runs out along its own tip
            // (RIGGING §5). There is no link to pick it by, so its body is
            // its hit area, at the width it is drawn.
            // The tip is kept in the node's frame without its bind turn
            // (bone_display.cpp), as every stored one was measured.
            const Vector3f from = OriginOf(here.frame);
            const Vector3f to = whiteout::transform_point(display.tip, Unturned(tree, i, here.frame));
            const f32 width = bone(from, to);
            if (edges && !here.pickEmphasis && width > 0.0f)
                edges->push_back({i, from, to, here.pixel > 0.0f ? std::max(width / here.pixel, 1.0f) : 0.0f});
        }
        const NodeSegment segment = SegmentOf(tree, i);
        const u32 parent = node.parent;
        const bool helperEnd = here.placement || (parent < count && frames[parent].placement);
        const bool linked = parent < count && frames[parent].visible &&
                            SegmentOwner(segment, i, helperEnd) == i;
        if (linked) {
            const Vector3f from = OriginOf(frames[parent].frame);
            const Vector3f to = OriginOf(here.frame);
            if (segment.body && !helperEnd) {
                bone(from, to);
            } else {
                // The link takes the CHILD's tier (§8.2): a hanging line drawn
                // at full weight from a dimmed helper is a line the eye follows
                // to something it was told not to look at.
                const u32 tint =
                    here.emphasis == NodeEmphasis::Rest ? Dim(s_inks.link, 0.55f) : s_inks.link;
                const u32 linkInk = here.frozen ? s_inks.frozen : marked ? ink : tint;
                Pen link = pen;
                link.color = ToColor(linkInk);
                link.ghost = ghostOf(linkInk);
                link.edges = nullptr;
                link.Line(from, to);
            }
        }

        switch (ShownKind(node, here.placement)) {
        case wem::NodeKind::Bone:
            // A bone sized in the model keeps its joint to its own size, so a
            // face's bones are not a cloud of joints larger than the face.
            Diamond(pen, here.frame,
                    display.width > 0.0f
                        ? std::min(unit * 0.32f, std::max(display.width * scale * 1.25f, here.pixel * 3.0f))
                        : unit * 0.32f);
            break;
        case wem::NodeKind::Helper:
            // The gizmo its record names (RIGGING §8), a dummy's box unless
            // set. One kept on screen is smaller when it is not what the user
            // is working on: still its shape, still where it is, less of the
            // viewport (§3). One sized in the model keeps its size; one that
            // is not is a marker, drawn in the scaled frame but sized on screen.
            HelperGizmo(body, here.frame, display.helper, unit * (reduced ? 0.3f : 0.5f) / std::max(scale, 1e-6f),
                        here.pixel * 2.0f / std::max(scale, 1e-6f));
            break;
        default:
            break;
        }
        // A bone the game aims says where it will look (BO6), whatever it is
        // drawn as.
        if (!reduced && tree.rig == wem::RigConvention::PivotRelative && !here.placement && AimsAlongX(node))
            AimArrow(pen, here.frame, unit);
        if (node.sc2ShadowBox && !reduced)
            ShadowBox(body, *node.sc2ShadowBox, here.frame);
        switch (ShownKind(node, here.placement)) {
        case wem::NodeKind::Attachment:
            Pyramid(body, here.frame, unit * (reduced ? 1.08f : 1.8f),
                    unit * (reduced ? 0.27f : 0.45f));
            // Its volumes, the shapes the game hits it with.
            if (const auto* attach = std::get_if<wem::AttachmentPayload>(&node.payload); attach && !reduced)
                for (const wem::native::M3AttachmentVolume& volume : attach->sc2Volumes)
                    Sc2Volume(body, volume.shapeType, volume.sizeX, volume.sizeY, volume.sizeZ, volume.transform,
                              here.frame, unit);
            break;
        case wem::NodeKind::Projector:
            if (const auto* projector = std::get_if<wem::ProjectorPayload>(&node.payload)) {
                // The image and the fade dimmer than the volume, as a camera's
                // frustum is beside its body, and no hit area.
                Pen detail = pen;
                detail.color = ToColor(Dim(ink, 0.6f));
                detail.ghost = ghostOf(Dim(ink, 0.6f));
                detail.halfWidth = detail.halfWidthPx = 0.0f;
                detail.edges = nullptr;
                ProjectorShape(body, detail, projector->record, here.frame, unit, !reduced);
            } else
                Diamond(body, here.frame, unit * 0.4f);
            break;
        case wem::NodeKind::CollisionShape:
            // A Rest collider is its PIVOT and nothing else. A collider's
            // wireframe is the single biggest thing on a Warcraft III unit and
            // eight of them are a cage around the model. The diamond goes into
            // the edge list, so it is still a hit area and clicking it makes it
            // Focus — which draws the wireframe. Nothing becomes unreachable.
            if (reduced)
                Diamond(body, here.frame, unit * 0.3f);
            else
                BuildCollision(body, node, wem::ToMatrix(tree.worldBind(i)), here.frame, unit);
            break;
        case wem::NodeKind::Wc3ParticleEmitter2:
            // The direction arrow survives the reduction and the AREA does not:
            // where an emitter points is what a rigger reads at a glance, and
            // its rectangle is what crosses the viewport.
            if (const auto* pe2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload))
                EmissionPlane(body, Weighted(body, here, cameras), here.frame, pe2->width, pe2->length,
                              pe2->latitude, unit, !reduced);
            else
                Diamond(body, here.frame, unit * 0.4f);
            break;
        case wem::NodeKind::Wc3RibbonEmitter:
            if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload))
                RibbonSpan(body, Weighted(body, here, cameras), here.frame, ribbon->heightAbove,
                           ribbon->heightBelow, unit, !reduced);
            else
                Diamond(body, here.frame, unit * 0.4f);
            break;
        case wem::NodeKind::Camera:
            if (const auto* camera = std::get_if<wem::CameraPayload>(&node.payload)) {
                const CameraBasis basis =
                    CameraBasisOf(*camera, wem::ToMatrix(tree.worldBind(i)), here, cameras.convention);
                // About three marker units long, so a camera reads as one at a
                // glance and its lens still shows around the gizmo's centre.
                const f32 s = unit * 1.8f;
                // Where it aims at a target it is two things to pick
                // (`CameraPart`), and the state's ink is on the picked one.
                const bool aims = cameras.convention.aimsAtTarget;
                const bool bodyPicked = selected && !(aims && view.cameraPart == CameraPart::Target);
                CameraBody(partPen(body, bodyPicked, hovered == i), basis, s);
                // The frustum is the part that spans half the view, so a Rest
                // camera is its body alone (§3). Dimmer than the body either
                // way, so the camera reads as the thing and the frustum as what
                // it sees.
                if (!reduced) {
                    Pen sight = pen;
                    sight.color = ToColor(Dim(ink, 0.6f));
                    sight.ghost = ghostOf(Dim(ink, 0.6f));
                    sight.halfWidth = sight.halfWidthPx = 0.0f;
                    CameraFrustum(sight, basis, *camera, here.fov, cameras, s);
                    if (aims)
                        CameraTarget(partPen(pen, selected && view.cameraPart != CameraPart::Body,
                                             cameras.hoveredTarget == i),
                                     basis, s);
                }
            } else {
                Diamond(body, here.frame, unit * 0.4f);
            }
            break;
        // EDIT_MODE_READABILITY_DESIGN.md §8.1: the kinds whose marker is a
        // SYMBOL get a small occludable beacon under it. The symbol is drawn
        // over the model unconditionally, so a light in the chest and a light
        // in front of it were the same picture; the beacon is in the scene,
        // and the depth test tells them apart. The symbol is still the better
        // symbol, so it stays — for the nodes the user is working near.
        case wem::NodeKind::Light: {
            const Vector3f o = OriginOf(here.frame);
            const Vector3f ax[3] = {AxisOf(here.frame, 0), AxisOf(here.frame, 1),
                                    AxisOf(here.frame, 2)};
            for (i32 a = 0; a < 3; ++a)
                Ring(body, o, ax[a], ax[(a + 1) % 3], unit * 0.25f, 12);
            break;
        }
        case wem::NodeKind::Event:
            Diamond(body, here.frame, unit * 0.25f);
            break;
        case wem::NodeKind::Wc3CornEmitter:
            Blast(Weighted(body, here, cameras), here.frame, unit, !reduced);
            break;
        case wem::NodeKind::Wc3FaceFx:
            Face(Weighted(body, here, cameras), here.frame, unit, !reduced);
            break;
        case wem::NodeKind::Wc3ParticleEmitter1:
            if (const auto* pe1 = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload))
                Spray(Weighted(body, here, cameras), here.frame, pe1->latitude, pe1->longitude, unit,
                      !reduced);
            else
                Diamond(body, here.frame, unit * 0.4f);
            break;
        case wem::NodeKind::Sc2ParticleEmitter:
            // Its shape and its aim, with Effects' own geometry; a copy, its
            // source's shape dashed at its own bone. The aim survives the
            // reduction and the shape does not, as PRE2's area.
            if (const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload)) {
                const wem::Sc2ParticleEmitterPayload* source =
                    par->isCopy() ? (par->copyOf < tree.size()
                                         ? std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[par->copyOf].payload)
                                         : nullptr)
                                  : par;
                const Vector3f eye = cameras.eye ? *cameras.eye : OriginOf(here.frame) + AxisOf(here.frame, 2) * 1e4f;
                if (source)
                    Sc2BodyLines(Weighted(body, here, cameras),
                                 Sc2ParticleBody(*source, BasisOf(here.frame), FrameUnit(here.frame), eye, unit * 0.8f,
                                                 !reduced, par->isCopy()),
                                 unit * 0.12f);
            }
            break;
        case wem::NodeKind::Sc2RibbonEmitter:
            // A trail's section at its width and its launch; a spline's curve
            // to its end bone at rest, and its four points.
            if (const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload)) {
                if (ribbon->splinePoints.empty()) {
                    Sc2BodyLines(Weighted(body, here, cameras),
                                 Sc2RibbonBody(*ribbon, BasisOf(here.frame), FrameUnit(here.frame), unit * 0.8f),
                                 unit * 0.12f);
                } else {
                    // A draft's end point is made with it: Create draws that curve.
                    const u32 end = ribbon->splinePoints.front().node;
                    const std::optional<Basis> endBasis =
                        end < count ? std::optional<Basis>(BasisOf(frames[end].frame)) : std::nullopt;
                    Sc2BodyLines(Weighted(body, here, cameras),
                                 Sc2SplineRibbonBody(*ribbon, BasisOf(here.frame), endBasis ? &*endBasis : nullptr,
                                                     FrameUnit(here.frame), unit * 0.2f),
                                 unit * 0.12f);
                }
            }
            break;
        case wem::NodeKind::ForceField:
            // Physics' field body (EDIT_MODE_SC2_EFFECTS_DESIGN.md §16.1): its
            // volume and its push, in the kind's ink. A Rest one is its symbol.
            if (const auto* field = std::get_if<wem::ForceFieldPayload>(&node.payload); field && !reduced)
                wire::Field([&](const Vector3f& a, const Vector3f& b, u32) { body.Line(a, b); }, *field,
                            field->transform * here.frame, 0);
            break;
        case wem::NodeKind::ParticleEmitter:
        case wem::NodeKind::RibbonEmitter:
        case wem::NodeKind::M2ParticleEmitter: {
            // A three-line fan up the node's +Z, the way the systems that have
            // an area fire: an emitter with none still says which way it faces.
            const Vector3f o = OriginOf(here.frame);
            const Vector3f z = AxisOf(here.frame, 2) * (unit * 0.5f);
            const Vector3f x = AxisOf(here.frame, 0) * (unit * 0.2f);
            body.Line(o, o + z);
            body.Line(o, o + z + x);
            body.Line(o, o + z - x);
            break;
        }
        default:
            // Anything added to WEM without a shape here is placed by its link
            // and its screen symbol, which is where every kind started.
            break;
        }
    }

    // Under X-Ray nothing writes depth, so the solid bodies go down far to
    // near, each with its edges over it; elsewhere the depth test lays them.
    if (always)
        std::stable_sort(solids.begin(), solids.end(),
                         [](const SolidBatch& a, const SolidBatch& b) { return a.distance > b.distance; });
    for (const SolidBatch& batch : solids) {
        for (usize i = 0; i + 2 < batch.faces.size(); i += 3)
            out.AddTriangle(batch.faces[i].position, batch.faces[i + 1].position, batch.faces[i + 2].position,
                            batch.faces[i].color, solid);
        for (const auto& [a, b] : batch.edges) {
            if (batch.edgeHalfWidth > 0.0f)
                out.AddStroke(a, b, batch.edgeHalfWidth, batch.eye - a, batch.edgeColor, solid);
            else
                out.AddLine(a, b, batch.edgeColor, solid);
        }
    }
}

} // namespace whiteout::flakes::edit

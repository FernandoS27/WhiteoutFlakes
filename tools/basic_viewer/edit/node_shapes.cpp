#include "edit/node_shapes.h"

#include <algorithm>
#include <cmath>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

/// IM_COL32's layout, so a colour can go straight to a label.
constexpr u32 Rgba(i32 r, i32 g, i32 b, i32 a) {
    return (static_cast<u32>(a) << 24) | (static_cast<u32>(b) << 16) | (static_cast<u32>(g) << 8) |
           static_cast<u32>(r);
}

constexpr u32 kSelected = Rgba(255, 150, 40, 255);
constexpr u32 kHovered = Rgba(255, 242, 170, 255);
constexpr u32 kSelectedHovered = Rgba(255, 194, 96, 255);
constexpr u32 kLink = Rgba(150, 152, 162, 210);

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

struct Pen {
    renderer::SceneOverlay* out;
    Vector4f color;
    bool occludable;

    void Line(const Vector3f& a, const Vector3f& b) const {
        out->AddLine(a, b, color, occludable);
    }
};

/// A bone, as 3ds Max draws one: four faces from the joint out to a ring a fifth
/// of the way along, and back in to the child.
void Octahedron(const Pen& pen, const Vector3f& from, const Vector3f& to, f32 unit) {
    const Vector3f delta = to - from;
    const f32 length = delta.length();
    if (length < 1e-5f)
        return;
    const Vector3f axis = delta / length;
    Vector3f u, v;
    PerpendicularBasis(axis, &u, &v);
    const f32 width = BoneFinWidth(length, unit);
    const Vector3f mid = from + axis * (length * 0.2f);
    const Vector3f ring[4] = {mid + u * width, mid + v * width, mid - u * width, mid - v * width};
    for (i32 i = 0; i < 4; ++i) {
        pen.Line(from, ring[i]);
        pen.Line(ring[i], to);
        pen.Line(ring[i], ring[(i + 1) % 4]);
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

/// Three rings in the node's own planes: a sphere reads as a sphere from any
/// angle, and follows the node when it is rotated.
void WireSphere(const Pen& pen, const Matrix44f& frame, const Vector3f& centre, f32 radius,
                i32 segments = 24) {
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    Ring(pen, centre, x, y, radius, segments);
    Ring(pen, centre, y, z, radius, segments);
    Ring(pen, centre, z, x, radius, segments);
}

/// Two rings and the rails between them, along the shape's local +Z — the axis
/// MDX gives a cylinder and the one a capsule's height runs down.
void WireTube(const Pen& pen, const Matrix44f& frame, f32 radius, f32 height) {
    const Vector3f o = OriginOf(frame);
    const Vector3f x = AxisOf(frame, 0);
    const Vector3f y = AxisOf(frame, 1);
    const Vector3f z = AxisOf(frame, 2);
    const Vector3f a = o;
    const Vector3f b = o + z * height;
    Ring(pen, a, x, y, radius, 20);
    Ring(pen, b, x, y, radius, 20);
    for (i32 i = 0; i < 4; ++i) {
        const f32 t = static_cast<f32>(i) * (kPi * 0.5f);
        const Vector3f r = x * (std::cos(t) * radius) + y * (std::sin(t) * radius);
        pen.Line(a + r, b + r);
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
    // The twelve edges named once each. Walking the eight faces instead would
    // draw every edge twice, which is half a rig's vertices spent on nothing.
    constexpr i32 kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {0, 4}, {1, 4},
                                   {2, 4}, {3, 4}, {0, 5}, {1, 5}, {2, 5}, {3, 5}};
    for (const auto& e : kEdges)
        pen.Line(tips[e[0]], tips[e[1]]);
}

void BuildCollision(const Pen& pen, const wem::Node& node, const Matrix44f& frame, f32 unit) {
    const auto* payload = std::get_if<wem::CollisionPayload>(&node.payload);
    if (!payload) {
        Diamond(pen, frame, unit * 0.4f);
        return;
    }
    const wem::CollisionShapeDesc& shape = payload->shape;
    switch (shape.kind) {
    case wem::CollisionShapeKind::Sphere:
        // The centre is the node. Warcraft III writes a sphere's lone vertex in
        // MODEL space and it is always the node's own pivot, so the node frame
        // already stands there; adding `sphere.center` on top would double it.
        WireSphere(pen, frame, OriginOf(frame), std::max(shape.sphere.radius, unit * 0.1f));
        break;
    case wem::CollisionShapeKind::Capsule:
    case wem::CollisionShapeKind::Cylinder:
        WireTube(pen, frame, std::max(shape.sphere.radius, unit * 0.1f),
                 shape.height > 0.0f ? shape.height : unit * 2.0f);
        break;
    case wem::CollisionShapeKind::Plane: {
        const f32 half = unit * 1.5f;
        WireBox(pen, frame, Vector3f{-half, -half, 0.0f}, Vector3f{half, half, 0.0f});
        break;
    }
    case wem::CollisionShapeKind::Box:
    case wem::CollisionShapeKind::Hull:
    default:
        // Corner offsets AROUND the pivot, which is what the node frame is.
        WireBox(pen, frame, shape.box.minimum, shape.box.maximum);
        break;
    }
}

} // namespace

f32 BoneFinWidth(f32 length, f32 unit) {
    // The width follows the length so a finger does not wear a thigh's fin, with
    // a floor in marker units so a bone shorter than its own joint is still a
    // shape rather than a dot — and a ceiling at 40% of the bone, so the floor
    // cannot turn a short one into a blob.
    return std::min(std::max(length * 0.12f, unit * 0.22f), length * 0.4f);
}

u32 NodeKindColorRgba(const wem::Node& node) {
    switch (node.kind) {
    case wem::NodeKind::Bone:
        return Rgba(205, 207, 216, 235);
    case wem::NodeKind::Helper:
        return Rgba(148, 150, 158, 205);
    case wem::NodeKind::Attachment:
        return Rgba(92, 210, 226, 235);
    case wem::NodeKind::Light: {
        const auto* light = std::get_if<wem::LightPayload>(&node.payload);
        if (!light)
            return Rgba(245, 235, 140, 235);
        const auto ch = [](f32 v) {
            return static_cast<i32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        return Rgba(ch(light->color.x), ch(light->color.y), ch(light->color.z), 235);
    }
    case wem::NodeKind::Camera:
        return Rgba(232, 190, 92, 235);
    case wem::NodeKind::ParticleEmitter:
    case wem::NodeKind::Wc3ParticleEmitter1:
    case wem::NodeKind::Wc3ParticleEmitter2:
    case wem::NodeKind::Sc2ParticleEmitter:
        return Rgba(240, 150, 70, 235);
    case wem::NodeKind::RibbonEmitter:
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
        return Rgba(190, 130, 235, 235);
    case wem::NodeKind::Event:
        return Rgba(240, 226, 92, 235);
    case wem::NodeKind::CollisionShape:
        return Rgba(110, 212, 120, 235);
    case wem::NodeKind::Count:
        break;
    }
    return Rgba(200, 200, 200, 235);
}

u32 NodeStateColorRgba(const wem::Node& node, bool selected, bool hovered) {
    u32 color = NodeKindColorRgba(node);
    if (selected && hovered)
        color = kSelectedHovered;
    else if (selected)
        color = kSelected;
    else if (hovered)
        color = kHovered;
    if (wem::hasFlag(node.flags, wem::NodeFlags::Hidden))
        color = Dim(color, 0.5f);
    return color;
}

void BuildNodeShapes(const wem::NodeTree& tree, std::span<const NodeShapeFrame> frames,
                     const NodeSelection& selection, u32 hovered, const NodeViewOptions& view,
                     renderer::SceneOverlay& out) {
    const u32 count = std::min<u32>(tree.size(), static_cast<u32>(frames.size()));
    const bool occludable = !view.xray;

    for (u32 i = 0; i < count; ++i) {
        const NodeShapeFrame& here = frames[i];
        if (!here.visible)
            continue;
        const wem::Node& node = tree.nodes[i];
        const bool selected = selection.Contains(i);
        const Pen pen{&out, ToColor(NodeStateColorRgba(node, selected, hovered == i)), occludable};
        const f32 unit = std::max(here.unit, 1e-4f);

        // The link belongs to the CHILD, which is what makes clicking a bone's
        // body select the bone rather than the one it hangs off (§7).
        const u32 parent = node.parent;
        const bool linked = parent < count && frames[parent].visible;
        if (linked) {
            const Vector3f from = OriginOf(frames[parent].frame);
            const Vector3f to = OriginOf(here.frame);
            if (node.kind == wem::NodeKind::Bone)
                Octahedron(pen, from, to, unit);
            else
                out.AddLine(from, to, ToColor(selected ? kSelected : kLink), occludable);
        }

        switch (node.kind) {
        case wem::NodeKind::Bone:
            Diamond(pen, here.frame, unit * 0.32f);
            break;
        case wem::NodeKind::Helper:
            // A dummy's box, the one shape 3ds Max gives a helper.
            WireBox(pen, here.frame, Vector3f{-unit * 0.5f, -unit * 0.5f, -unit * 0.5f},
                    Vector3f{unit * 0.5f, unit * 0.5f, unit * 0.5f});
            break;
        case wem::NodeKind::Attachment:
            Pyramid(pen, here.frame, unit * 1.8f, unit * 0.45f);
            break;
        case wem::NodeKind::CollisionShape:
            BuildCollision(pen, node, here.frame, unit);
            break;
        default:
            // Lights, cameras, emitters and events keep their screen glyph: what
            // they are is a symbol rather than a shape, and a symbol drawn in
            // perspective is a worse symbol. The link above still places them.
            break;
        }
    }
}

} // namespace whiteout::flakes::edit

#include "edit/shape_handles.h"

#include "edit/effect_gizmo_math.h"
#include "edit/node_body.h"
#include "edit/node_create.h"
#include "edit/node_limbs.h"

#include <whiteout/models/wem/anim/m3_math.h>

#include <algorithm>
#include <cmath>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
/// The least a size that reads zero as "automatic" or "as the width" is
/// dragged to: at zero the body would jump to the other size.
constexpr f32 kLeast = 1e-4f;

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}
/// A row of @p m, the image of one of its space's axes, as it stands.
Vector3f Row(const Matrix44f& m, u32 row) {
    return Vector3f{m.data[row][0], m.data[row][1], m.data[row][2]};
}
Vector3f Unit(const Vector3f& v) {
    const f32 length = v.length();
    return length > 1e-12f ? v / length : Vector3f{0, 0, 1};
}
f32 Axis(const Vector3f& v, u32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}
void SetAxis(Vector3f& v, u32 axis, f32 value) {
    (axis == 0 ? v.x : axis == 1 ? v.y : v.z) = value;
}
Vector3f AxisVector(u32 axis) {
    return axis == 0 ? Vector3f{1, 0, 0} : axis == 1 ? Vector3f{0, 1, 0} : Vector3f{0, 0, 1};
}

/// Collects one node's handles, in the frames' space.
struct Spots {
    std::vector<ShapeHandle>& out;
    Vector3f forward;

    /// A value drawn along @p way from @p at: @p perUnit of it per unit of
    /// travel. Left out where the way is seen end on.
    void Line(ShapeValue value, u32 index, const Vector3f& at, const Vector3f& way, f32 perUnit, f32 current,
              bool centred) const {
        if (way.length_squared() < 1e-20f || !std::isfinite(perUnit) || AxisEndOn(Unit(way), forward))
            return;
        ShapeHandle h;
        h.value = value;
        h.index = index;
        h.at = at;
        h.along = Unit(way);
        h.perUnit = perUnit;
        h.current = current;
        h.centred = centred;
        out.push_back(h);
    }
    /// A corner: two values, each along its own way, solved in their plane.
    void Corner(ShapeValue value, const Vector3f& at, const Vector3f& way, f32 perUnit, f32 current,
                const Vector3f& second, f32 perSecond, f32 secondValue) const {
        const Vector3f a = Unit(way), b = Unit(second);
        if (PlaneEdgeOn(Unit(::whiteout::cross(a, b)), forward))
            return;
        ShapeHandle h;
        h.value = value;
        h.at = at;
        h.along = a;
        h.perUnit = perUnit;
        h.across = b;
        h.perUnitAcross = perSecond;
        h.current = current;
        h.second = secondValue;
        h.centred = true;
        out.push_back(h);
    }
    /// A tip that turns as it lengthens: @p perUnit of its length per unit
    /// out along @p way, and aside, in the plane through the way that faces
    /// the view most. @p back takes a way into the frame the tip is kept in.
    void Aim(const Vector3f& at, const Vector3f& way, f32 perUnit, f32 current, const Matrix44f& back) const {
        const Vector3f a = Unit(way);
        if (!std::isfinite(perUnit) || AxisEndOn(a, forward))
            return;
        const Vector3f b = Unit(::whiteout::cross(forward, a));
        const Vector3f local =
            ::whiteout::transform_point(b, back) - ::whiteout::transform_point(Vector3f{0, 0, 0}, back);
        const f32 rate = local.length();
        if (!std::isfinite(rate) || rate < 1e-12f)
            return;
        ShapeHandle h;
        h.value = ShapeValue::BoneTip;
        h.at = at;
        h.along = a;
        h.perUnit = perUnit;
        h.across = b;
        h.perUnitAcross = rate;
        h.tipAside = local / rate;
        h.current = current;
        out.push_back(h);
    }
    /// A size centred on @p centre along the row @p axis of @p space: a dot
    /// each side, @p half out, @p perUnit of the value per unit of travel.
    void Both(ShapeValue value, u32 index, const Matrix44f& space, const Vector3f& centre, u32 axis, f32 half,
              f32 perUnitOfLocal, f32 current) const {
        const Vector3f row = Row(space, axis);
        const f32 reach = row.length();
        if (reach < 1e-12f)
            return;
        for (const f32 side : {1.0f, -1.0f}) {
            const Vector3f at = ::whiteout::transform_point(centre + AxisVector(axis) * (half * side), space);
            Line(value, index, at, row * side, perUnitOfLocal / reach, current, true);
        }
    }
};

// ---- Bones (RIGGING §2, §5) -------------------------------------------------

void BoneSpots(const wem::NodeTree& tree, u32 node, std::span<const BodyFrame> frames, const Spots& spots) {
    const wem::Node& bone = tree.nodes[node];
    const BodyFrame& here = frames[node];
    const u32 count = static_cast<u32>(std::min<usize>(tree.size(), frames.size()));
    const f32 unit = std::max(here.unit, 1e-4f);
    // The one body the bone is drawn with (node_shapes.cpp's three cases):
    // out to its linked child, out to its own tip, or in from its parent.
    enum class End : u8 { None, Child, Tip } end = End::None;
    Vector3f from = Origin(here.frame), to = from;
    const u32 child = BodyChildOf(tree, node);
    if (child < count && frames[child].drawn && !frames[child].placement) {
        to = Origin(frames[child].frame);
        end = End::Child;
    } else if (child >= tree.size() && HasOwnTip(bone)) {
        to = ::whiteout::transform_point(bone.display.tip, TipFrame(tree, node, here.frame));
        end = End::Tip;
    } else {
        const NodeSegment segment = SegmentOf(tree, node);
        const u32 parent = bone.parent;
        const bool helperEnd = parent < count && frames[parent].placement;
        if (parent >= count || !frames[parent].drawn || !segment.body || helperEnd ||
            SegmentOwner(segment, node, helperEnd) != node)
            return;
        from = Origin(frames[parent].frame);
    }
    const std::optional<BoneBody> body = BoneBodyOf(bone, here.frame, from, to, unit, here.pixel);
    if (!body)
        return;
    const f32 scale = std::max(FrameScale(here.frame), 1e-12f);

    // Across and up halfway along, on the drawn edges: a fin's run straight
    // from its ring a fifth of the way out to the tip, a box's along its
    // taper. The ring itself is too near the joint, where the gizmo stands.
    if (bone.display.shape != wem::BoneShape::Stick) {
        const bool box = bone.display.shape == wem::BoneShape::Box;
        const f32 station = 0.5f;
        const f32 narrow = box ? 1.0f - std::clamp(bone.display.taper, 0.0f, 1.0f) * station : 0.5f / 0.8f;
        if (narrow > 1e-3f) {
            const Vector3f at = body->from + body->axis * (body->length * station);
            const f32 width = bone.display.width > 0.0f ? bone.display.width : body->width / scale;
            const f32 height = bone.display.height > 0.0f ? bone.display.height : width;
            for (const f32 side : {1.0f, -1.0f}) {
                spots.Line(ShapeValue::BoneWidth, 0, at + body->across * (body->width * narrow * side),
                           body->across * side, 1.0f / (scale * narrow), width, true);
                spots.Line(ShapeValue::BoneHeight, 0, at + body->up * (body->height * narrow * side),
                           body->up * side, 1.0f / (scale * narrow), height, true);
            }
        }
    }
    // Its end: a tip, which no single linked child holds and so turns as
    // freely as it lengthens, or the child's place along the bone.
    if (end == End::Tip) {
        const f32 tip = bone.display.tip.length();
        spots.Aim(body->to, body->axis, tip / body->length, tip,
                  Matrix44f::inverse(TipFrame(tree, node, here.frame)));
    } else if (end == End::Child) {
        const Vector3f a = Origin(wem::ToMatrix(tree.worldBind(node)));
        const Vector3f b = Origin(wem::ToMatrix(tree.worldBind(child)));
        const f32 length = (b - a).length();
        if (length > 1e-6f)
            spots.Line(ShapeValue::BoneChild, child, body->to, body->axis, length / body->length, length, false);
    }
}

// ---- Helpers (RIGGING §8) ---------------------------------------------------

bool Flat(wem::HelperShape shape) {
    return shape == wem::HelperShape::Square || shape == wem::HelperShape::Circle || shape == wem::HelperShape::Star;
}

void HelperSpots(const wem::Node& node, const BodyFrame& here, const Spots& spots) {
    const wem::HelperDisplay& helper = node.display.helper;
    const Matrix44f& frame = here.frame;
    const f32 scale = std::max(FrameScale(frame), 1e-12f);
    // `HelperGizmo`'s half sizes: a selected helper is never drawn reduced.
    const f32 floor = here.pixel * 2.0f / scale;
    const f32 automatic = std::max(here.unit, 1e-4f) * 0.5f / scale;
    const f32 w = helper.width > 0.0f ? std::max(helper.width * 0.5f, floor) : automatic;
    const f32 l = helper.length > 0.0f ? std::max(helper.length * 0.5f, floor) : w;
    const f32 h = helper.height > 0.0f ? std::max(helper.height * 0.5f, floor) : w;
    const Vector3f zero{0, 0, 0};
    // End to end: two of the value per unit of a half.
    if (!Flat(helper.shape)) {
        spots.Both(ShapeValue::HelperWidth, 0, frame, zero, 0, w, 2.0f, w * 2.0f);
        spots.Both(ShapeValue::HelperLength, 0, frame, zero, 1, l, 2.0f, l * 2.0f);
        spots.Both(ShapeValue::HelperHeight, 0, frame, zero, 2, h, 2.0f, h * 2.0f);
        return;
    }
    const u32 facing = std::min<u32>(helper.facing, 2);
    const u32 u = facing == 0 ? 1 : 0;
    const u32 v = facing == 2 ? 1 : 2;
    spots.Both(ShapeValue::HelperWidth, 0, frame, zero, u, w, 2.0f, w * 2.0f);
    spots.Both(ShapeValue::HelperLength, 0, frame, zero, v, l, 2.0f, l * 2.0f);
    const Vector3f ru = Row(frame, u), rv = Row(frame, v);
    if (helper.shape == wem::HelperShape::Square && ru.length() > 1e-12f && rv.length() > 1e-12f) {
        for (const f32 su : {1.0f, -1.0f})
            for (const f32 sv : {1.0f, -1.0f})
                spots.Corner(ShapeValue::HelperArea,
                             ::whiteout::transform_point(AxisVector(u) * (w * su) + AxisVector(v) * (l * sv), frame),
                             ru * su, 2.0f / ru.length(), w * 2.0f, rv * sv, 2.0f / rv.length(), l * 2.0f);
    }
    if (helper.shape == wem::HelperShape::Star) {
        // The inner corner after the first point, out along its own spoke.
        const i32 points = std::clamp<i32>(helper.points, 3, 32);
        const f32 inner = std::clamp(helper.inner, 0.05f, 1.0f);
        const f32 t = kPi * 0.5f + kPi / static_cast<f32>(points);
        const Vector3f outer = AxisVector(u) * (w * std::cos(t)) + AxisVector(v) * (l * std::sin(t));
        const Vector3f spoke = ::whiteout::transform_point(outer, frame) - Origin(frame);
        if (spoke.length() > 1e-12f)
            spots.Line(ShapeValue::HelperInner, 0, Origin(frame) + spoke * inner, spoke, 1.0f / spoke.length(), inner,
                       false);
    }
}

// ---- Colliders and StarCraft II's volumes ------------------------------------

/// A StarCraft II volume as `Sc2Volume` draws it: framed by its own
/// transform, half sizes for a box, a tube upright round its origin.
void VolumeSpots(wem::native::M3HitTestShapeType type, f32 x, f32 y, f32 z, const Matrix44f& transform,
                 const Matrix44f& frame, f32 unit, bool hit, u32 volume, const Spots& spots) {
    const Matrix44f space = wem::WemFrameOf(transform) * frame;
    const f32 radius = std::max(x, unit * 0.1f / std::max(FrameScale(space), 1e-6f));
    const ShapeValue round = hit ? ShapeValue::HitRadius : ShapeValue::VolumeRadius;
    const Vector3f zero{0, 0, 0};
    switch (type) {
    case wem::native::M3HitTestShapeType::Sphere:
        for (u32 a = 0; a < 3; ++a)
            spots.Both(round, volume * 3, space, zero, a, radius, 1.0f, x);
        break;
    case wem::native::M3HitTestShapeType::Capsule:
    case wem::native::M3HitTestShapeType::Cylinder:
        spots.Both(round, volume * 3, space, zero, 0, radius, 1.0f, x);
        spots.Both(round, volume * 3, space, zero, 1, radius, 1.0f, x);
        spots.Both(hit ? ShapeValue::HitLength : ShapeValue::VolumeLength, volume * 3, space, zero, 2, y * 0.5f, 2.0f,
                   y);
        break;
    case wem::native::M3HitTestShapeType::Mesh:
        break;
    default: {
        // WEM's ground axes are the record's two swapped.
        const f32 half[3] = {y, x, z};
        for (u32 a = 0; a < 3; ++a)
            spots.Both(hit ? ShapeValue::HitHalf : ShapeValue::VolumeHalf, volume * 3 + a, space, zero, a, half[a],
                       1.0f, half[a]);
        break;
    }
    }
}

/// A Warcraft III collider as `BuildCollision` draws it: a sphere's centre in
/// model space, every other shape's corners around the pivot.
void ColliderSpots(const wem::NodeTree& tree, u32 node, const BodyFrame& here, const Spots& spots) {
    const auto* payload = std::get_if<wem::CollisionPayload>(&tree.nodes[node].payload);
    if (!payload)
        return;
    const wem::CollisionShapeDesc& shape = payload->shape;
    const f32 unit = std::max(here.unit, 1e-4f);
    if (shape.hitTest != wem::Sc2HitTest::None && shape.sc2) {
        const wem::native::M3HitTest& r = *shape.sc2;
        VolumeSpots(r.shapeType, r.sizeX, r.sizeY, r.sizeZ, r.transform, here.frame, unit, true, 0, spots);
        return;
    }
    const Matrix44f bind = wem::ToMatrix(tree.worldBind(node));
    const Matrix44f toFrame = Matrix44f::inverse(bind) * here.frame;
    const Matrix44f aroundPivot = Matrix44f::translation(Origin(bind)) * toFrame;
    const f32 radius = std::max(shape.sphere.radius, unit * 0.1f);
    // A tube's radius dots on its four rails, halfway along.
    const auto tube = [&](const Vector3f& a, const Vector3f& b) {
        const Vector3f d = b - a;
        const Vector3f axis = d.length_squared() > 1e-12f ? d.normalized() : Vector3f{0, 0, 1};
        Vector3f u, v;
        PerpendicularBasis(axis, &u, &v);
        const Vector3f middle = (a + b) * 0.5f;
        const Vector3f centre = ::whiteout::transform_point(middle, aroundPivot);
        for (const Vector3f& way : {u, v, u * -1.0f, v * -1.0f}) {
            const Vector3f at = ::whiteout::transform_point(middle + way * radius, aroundPivot);
            const f32 reach = (::whiteout::transform_point(middle + way, aroundPivot) - centre).length();
            if (reach > 1e-12f)
                spots.Line(ShapeValue::ColliderRadius, 0, at, at - centre, 1.0f / reach, shape.sphere.radius, true);
        }
    };
    switch (shape.kind) {
    case wem::CollisionShapeKind::Sphere:
        for (u32 a = 0; a < 3; ++a)
            spots.Both(ShapeValue::ColliderRadius, 0, toFrame, shape.sphere.center, a, radius, 1.0f,
                       shape.sphere.radius);
        break;
    case wem::CollisionShapeKind::Cylinder: {
        tube(shape.box.minimum, shape.box.maximum);
        // Each end out along the axis: the length between them.
        const Vector3f a = ::whiteout::transform_point(shape.box.minimum, aroundPivot);
        const Vector3f b = ::whiteout::transform_point(shape.box.maximum, aroundPivot);
        const f32 local = (shape.box.maximum - shape.box.minimum).length();
        const f32 drawn = (b - a).length();
        if (local > 1e-6f && drawn > 1e-12f) {
            spots.Line(ShapeValue::CylinderTop, 0, b, b - a, local / drawn, local, false);
            spots.Line(ShapeValue::CylinderBase, 0, a, a - b, local / drawn, local, false);
        }
        break;
    }
    case wem::CollisionShapeKind::Capsule: {
        const f32 height = shape.height > 0.0f ? shape.height : unit * 2.0f;
        tube(Vector3f{0, 0, 0}, Vector3f{0, 0, height});
        const Vector3f row = Row(aroundPivot, 2);
        if (row.length() > 1e-12f)
            spots.Line(ShapeValue::CapsuleHeight, 0, ::whiteout::transform_point(Vector3f{0, 0, height}, aroundPivot),
                       row, 1.0f / row.length(), height, false);
        break;
    }
    case wem::CollisionShapeKind::Box: {
        const Vector3f lo = shape.box.minimum, hi = shape.box.maximum;
        if ((hi - lo).length_squared() < 1e-10f)
            break;
        const Vector3f middle = (lo + hi) * 0.5f;
        for (u32 a = 0; a < 3; ++a) {
            const Vector3f row = Row(aroundPivot, a);
            if (row.length() < 1e-12f)
                continue;
            Vector3f top = middle, bottom = middle;
            SetAxis(top, a, Axis(hi, a));
            SetAxis(bottom, a, Axis(lo, a));
            spots.Line(ShapeValue::ColliderMax, a, ::whiteout::transform_point(top, aroundPivot), row,
                       1.0f / row.length(), Axis(hi, a), false);
            spots.Line(ShapeValue::ColliderMin, a, ::whiteout::transform_point(bottom, aroundPivot), row * -1.0f,
                       -1.0f / row.length(), Axis(lo, a), false);
        }
        break;
    }
    default:
        // A plane is drawn at a size of the view's, and a hull is its points.
        break;
    }
}

// ---- Emitters ---------------------------------------------------------------

/// A particle emitter 2's area as `EmissionPlane` draws it: its length along
/// the node's X, its width along its Y.
void EmitterSpots(const wem::Wc3ParticleEmitter2Payload& p, const Matrix44f& frame, const Spots& spots) {
    const f32 length = std::abs(p.length), width = std::abs(p.width);
    const Vector3f zero{0, 0, 0};
    spots.Both(ShapeValue::EmitterLength, 0, frame, zero, 0, length * 0.5f, 2.0f, length);
    spots.Both(ShapeValue::EmitterWidth, 0, frame, zero, 1, width * 0.5f, 2.0f, width);
    const Vector3f rx = Row(frame, 0), ry = Row(frame, 1);
    if (length <= 0.0f || width <= 0.0f || rx.length() < 1e-12f || ry.length() < 1e-12f)
        return;
    for (const f32 sx : {1.0f, -1.0f})
        for (const f32 sy : {1.0f, -1.0f})
            spots.Corner(ShapeValue::EmitterArea,
                         ::whiteout::transform_point(Vector3f{length * 0.5f * sx, width * 0.5f * sy, 0.0f}, frame),
                         rx * sx, 2.0f / rx.length(), length, ry * sy, 2.0f / ry.length(), width);
}

/// A Warcraft III ribbon's span as `RibbonSpan` draws it.
void RibbonSpots(const wem::Wc3RibbonEmitterPayload& r, const Matrix44f& frame, const Spots& spots) {
    const Vector3f row = ::whiteout::transform_point(kRibbonSpanAxis, frame) - Origin(frame);
    const f32 reach = row.length();
    if (reach < 1e-12f)
        return;
    spots.Line(ShapeValue::RibbonAbove, 0, ::whiteout::transform_point(kRibbonSpanAxis * r.heightAbove, frame), row,
               1.0f / reach, r.heightAbove, false);
    spots.Line(ShapeValue::RibbonBelow, 0, ::whiteout::transform_point(kRibbonSpanAxis * -r.heightBelow, frame),
               row * -1.0f, 1.0f / reach, r.heightBelow, false);
}

/// A StarCraft II trail's section as `Sc2RibbonBody` draws it: Size ÷ 4 each
/// side of the node, across its launch.
void Sc2RibbonSpots(const wem::Sc2RibbonEmitterPayload& r, const Matrix44f& frame, const Spots& spots) {
    if (!r.splinePoints.empty())
        return;
    const Basis b = BasisOf(frame);
    const f32 unit = FrameUnit(frame);
    if (unit < 1e-12f)
        return;
    const bool swap = (r.flags & 0x8000u) != 0;
    const Vector3f local = RibbonLaunchDir(r.initialYaw.initValue, r.initialPitch.initValue, swap);
    const Vector3f launch = Unit(b.x * local.x + b.y * local.y + b.z * local.z);
    const Vector3f across = Unit(::whiteout::cross(launch, std::abs(launch.dot(b.z)) < 0.95f ? b.z : b.x));
    const f32 size = r.sizeAnimation.initValue.x;
    const f32 half = Sc2RibbonHalfWidth(size) * unit;
    for (const f32 side : {1.0f, -1.0f})
        spots.Line(ShapeValue::Sc2RibbonSize, 0, b.origin + across * (half * side), across * side,
                   Sc2RibbonSizeOf(1.0f) / unit, size, true);
}

} // namespace

std::vector<ShapeHandle> ShapeHandlesOf(const wem::NodeTree& tree, u32 node, std::span<const BodyFrame> frames,
                                        const Vector3f& forward) {
    std::vector<ShapeHandle> out;
    if (node >= tree.size() || node >= frames.size() || !frames[node].drawn || frames[node].placement)
        return out;
    const wem::Node& n = tree.nodes[node];
    const BodyFrame& here = frames[node];
    const Spots spots{out, Unit(forward)};
    switch (n.kind) {
    case wem::NodeKind::Bone:
        BoneSpots(tree, node, frames, spots);
        break;
    case wem::NodeKind::Helper:
        HelperSpots(n, here, spots);
        break;
    case wem::NodeKind::CollisionShape:
        ColliderSpots(tree, node, here, spots);
        break;
    case wem::NodeKind::Attachment:
        if (const auto* attach = std::get_if<wem::AttachmentPayload>(&n.payload))
            for (u32 v = 0; v < attach->sc2Volumes.size(); ++v) {
                const wem::native::M3AttachmentVolume& volume = attach->sc2Volumes[v];
                VolumeSpots(volume.shapeType, volume.sizeX, volume.sizeY, volume.sizeZ, volume.transform, here.frame,
                            std::max(here.unit, 1e-4f), false, v, spots);
            }
        break;
    case wem::NodeKind::Wc3ParticleEmitter2:
        if (const auto* p = std::get_if<wem::Wc3ParticleEmitter2Payload>(&n.payload))
            EmitterSpots(*p, here.frame, spots);
        break;
    case wem::NodeKind::Wc3RibbonEmitter:
        if (const auto* r = std::get_if<wem::Wc3RibbonEmitterPayload>(&n.payload))
            RibbonSpots(*r, here.frame, spots);
        break;
    case wem::NodeKind::Sc2RibbonEmitter:
        if (const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&n.payload))
            Sc2RibbonSpots(*r, here.frame, spots);
        break;
    default:
        break;
    }
    return out;
}

std::optional<std::pair<f32, f32>> ShapeTravel(const ShapeHandle& handle, const Vector3f& rayOrigin,
                                               const Vector3f& rayDir) {
    if (!handle.Planar()) {
        const std::optional<f32> along = AlongAxis(handle.at, handle.along, rayOrigin, rayDir);
        if (!along)
            return std::nullopt;
        return std::pair<f32, f32>{*along, 0.0f};
    }
    const Vector3f normal = Unit(::whiteout::cross(handle.along, handle.across));
    const std::optional<Vector3f> hit = PlaneHit(handle.at, normal, rayOrigin, rayDir);
    if (!hit)
        return std::nullopt;
    const Vector3f d = *hit - handle.at;
    return std::pair<f32, f32>{d.dot(handle.along), d.dot(handle.across)};
}

ShapeNames ShapeNamesOf(const ShapeHandle& handle) {
    static constexpr const char* kAxes[3] = {"X", "Y", "Z"};
    // A hit test's box keeps WEM's X in its record's Y (`VolumeSpots`).
    static constexpr const char* kHalves[3] = {"edit.panel.size_y", "edit.panel.size_x", "edit.panel.size_z"};
    switch (handle.value) {
    case ShapeValue::BoneWidth:
    case ShapeValue::HelperWidth:
        return {"edit.display.width"};
    case ShapeValue::BoneHeight:
    case ShapeValue::HelperHeight:
        return {"edit.display.height"};
    case ShapeValue::BoneTip:
        return {"edit.display.length", "edit.handle.angle"};
    case ShapeValue::BoneChild:
    case ShapeValue::HelperLength:
        return {"edit.display.length"};
    case ShapeValue::HelperArea:
        return {"edit.display.width", "edit.display.length"};
    case ShapeValue::HelperInner:
        return {"edit.display.inner"};
    case ShapeValue::ColliderMin:
        return {"edit.panel.bounds_min", nullptr, kAxes[std::min<u32>(handle.index, 2)]};
    case ShapeValue::ColliderMax:
        return {"edit.panel.bounds_max", nullptr, kAxes[std::min<u32>(handle.index, 2)]};
    case ShapeValue::ColliderRadius:
    case ShapeValue::HitRadius:
    case ShapeValue::VolumeRadius:
        return {"edit.panel.radius"};
    case ShapeValue::CylinderBase:
    case ShapeValue::CylinderTop:
    case ShapeValue::CapsuleHeight:
    case ShapeValue::HitLength:
    case ShapeValue::VolumeLength:
        return {"edit.panel.height"};
    case ShapeValue::HitHalf:
    case ShapeValue::VolumeHalf:
        return {kHalves[handle.index % 3]};
    case ShapeValue::EmitterWidth:
        return {"edit.field.width"};
    case ShapeValue::EmitterLength:
        return {"edit.field.length"};
    case ShapeValue::EmitterArea:
        return {"edit.field.length", "edit.field.width"};
    case ShapeValue::RibbonAbove:
        return {"edit.field.height_above"};
    case ShapeValue::RibbonBelow:
        return {"edit.field.height_below"};
    case ShapeValue::Sc2RibbonSize:
        return {"edit.field.size"};
    }
    return {};
}

// ---- The gesture ------------------------------------------------------------

namespace {

bool WritesDisplay(ShapeValue value) {
    switch (value) {
    case ShapeValue::BoneWidth:
    case ShapeValue::BoneHeight:
    case ShapeValue::BoneTip:
    case ShapeValue::HelperWidth:
    case ShapeValue::HelperLength:
    case ShapeValue::HelperHeight:
    case ShapeValue::HelperArea:
    case ShapeValue::HelperInner:
        return true;
    default:
        return false;
    }
}

/// A hit test's or a volume's size along WEM's axis @p axis, as its record
/// keeps it.
f32& HalfOf(f32& x, f32& y, f32& z, u32 axis) {
    return axis == 0 ? y : axis == 1 ? x : z;
}

} // namespace

ShapeGesture::ShapeGesture(const wem::NodeTree& tree, u32 node, const ShapeHandle& handle)
    : node_(node), handle_(handle), value_(handle.current), second_(handle.second) {
    if (handle.value == ShapeValue::BoneChild) {
        writes_ = Writes::Rest;
        const u32 child = handle.index;
        const std::vector<u32> moved{child};
        move_ = BeginRigMove(tree, moved);
        rests_ = CaptureNodeRests(tree, NodesTouchedBy(tree, move_.moved));
        childAxis_ = Unit(Origin(wem::ToMatrix(tree.worldBind(child))) - Origin(wem::ToMatrix(tree.worldBind(node))));
    } else if (WritesDisplay(handle.value)) {
        writes_ = Writes::Display;
        const u32 nodes[1] = {node};
        display_ = CaptureDisplays(tree, nodes);
    } else {
        writes_ = Writes::Props;
        props_ = CaptureNodeProps(tree, node);
    }
}

void ShapeGesture::Set(wem::NodeTree& tree, f32 value, f32 second) {
    if (node_ >= tree.size())
        return;
    wem::Node& node = tree.nodes[node_];
    const ShapeValue what = handle_.value;
    const u32 index = handle_.index;
    // Every size here but a collider's corners and a tip's travel is never
    // below zero.
    const bool signedValue =
        what == ShapeValue::ColliderMin || what == ShapeValue::ColliderMax || what == ShapeValue::BoneTip;
    if (!signedValue) {
        value = std::max(value, 0.0f);
        second = std::max(second, 0.0f);
    }
    switch (writes_) {
    case Writes::Rest: {
        // Never through the joint it runs from.
        value = std::max(value, handle_.current * 0.02f);
        const Vector3f delta = childAxis_ * (value - handle_.current);
        ApplyRigMove(tree, move_, Matrix44f::translation(delta));
        break;
    }
    case Writes::Display: {
        wem::NodeDisplay& d = node.display;
        switch (what) {
        case ShapeValue::BoneWidth:
            d.width = value = std::max(value, kLeast);
            break;
        case ShapeValue::BoneHeight:
            d.height = value = std::max(value, kLeast);
            break;
        case ShapeValue::BoneTip: {
            // Out along the tip as it was pressed and aside in the plane it
            // turns in, through the joint if the drag goes there, never onto
            // it. What it reached: its length, and how far it turned.
            const Vector3f was = Unit(display_.empty() ? d.tip : display_.front().second.tip);
            Vector3f tip = was * value + handle_.tipAside * second;
            if (tip.length() < kLeast)
                tip = was * kLeast;
            d.tip = tip;
            value = tip.length();
            second = std::acos(std::clamp(was.dot(tip / value), -1.0f, 1.0f)) * (180.0f / kPi);
            break;
        }
        case ShapeValue::HelperWidth:
            d.helper.width = value = std::max(value, kLeast);
            break;
        case ShapeValue::HelperLength:
            d.helper.length = value = std::max(value, kLeast);
            break;
        case ShapeValue::HelperHeight:
            d.helper.height = value = std::max(value, kLeast);
            break;
        case ShapeValue::HelperArea:
            d.helper.width = value = std::max(value, kLeast);
            d.helper.length = second = std::max(second, kLeast);
            break;
        case ShapeValue::HelperInner:
            d.helper.inner = value = std::clamp(value, 0.05f, 1.0f);
            break;
        default:
            break;
        }
        d.source = wem::DisplaySource::You;
        break;
    }
    case Writes::Props: {
        const auto* before = &props_.payload;
        if (auto* c = std::get_if<wem::CollisionPayload>(&node.payload)) {
            wem::CollisionShapeDesc& shape = c->shape;
            const auto* was = std::get_if<wem::CollisionPayload>(before);
            switch (what) {
            case ShapeValue::ColliderMin:
                value = std::min(value, Axis(shape.box.maximum, index));
                SetAxis(shape.box.minimum, index, value);
                break;
            case ShapeValue::ColliderMax:
                value = std::max(value, Axis(shape.box.minimum, index));
                SetAxis(shape.box.maximum, index, value);
                break;
            case ShapeValue::ColliderRadius:
                shape.sphere.radius = value;
                break;
            case ShapeValue::CapsuleHeight:
                shape.height = value;
                break;
            case ShapeValue::CylinderTop:
            case ShapeValue::CylinderBase:
                // From the ends as they stood: the other one stays.
                if (was) {
                    const Vector3f a = was->shape.box.minimum, b = was->shape.box.maximum;
                    const Vector3f axis = Unit(b - a);
                    if (what == ShapeValue::CylinderTop)
                        shape.box.maximum = a + axis * value;
                    else
                        shape.box.minimum = b - axis * value;
                }
                break;
            case ShapeValue::HitRadius:
            case ShapeValue::HitLength:
            case ShapeValue::HitHalf:
                if (shape.sc2) {
                    wem::native::M3HitTest& r = *shape.sc2;
                    if (what == ShapeValue::HitRadius)
                        r.sizeX = value;
                    else if (what == ShapeValue::HitLength)
                        r.sizeY = value;
                    else
                        HalfOf(r.sizeX, r.sizeY, r.sizeZ, index % 3) = value;
                    MirrorHitTest(shape);
                }
                break;
            default:
                break;
            }
        } else if (auto* a = std::get_if<wem::AttachmentPayload>(&node.payload)) {
            const u32 v = index / 3;
            if (v < a->sc2Volumes.size()) {
                wem::native::M3AttachmentVolume& volume = a->sc2Volumes[v];
                if (what == ShapeValue::VolumeRadius)
                    volume.sizeX = value;
                else if (what == ShapeValue::VolumeLength)
                    volume.sizeY = value;
                else if (what == ShapeValue::VolumeHalf)
                    HalfOf(volume.sizeX, volume.sizeY, volume.sizeZ, index % 3) = value;
            }
        } else if (auto* p = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
            if (what == ShapeValue::EmitterWidth)
                p->width = value;
            else if (what == ShapeValue::EmitterLength)
                p->length = value;
            else if (what == ShapeValue::EmitterArea) {
                p->length = value;
                p->width = second;
            }
        } else if (auto* r = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
            if (what == ShapeValue::RibbonAbove)
                r->heightAbove = value;
            else if (what == ShapeValue::RibbonBelow)
                r->heightBelow = value;
        } else if (auto* s = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload)) {
            if (what == ShapeValue::Sc2RibbonSize)
                s->sizeAnimation.initValue.x = value;
        }
        break;
    }
    }
    value_ = value;
    second_ = second;
}

void ShapeGesture::Cancel(wem::NodeTree& tree) {
    switch (writes_) {
    case Writes::Rest:
        RestoreNodeRest(tree, rests_);
        break;
    case Writes::Display:
        for (const auto& [node, record] : display_)
            if (node < tree.size())
                tree.nodes[node].display = record;
        break;
    case Writes::Props:
        RestoreNodeProps(tree, node_, props_);
        break;
    }
    value_ = handle_.current;
    second_ = handle_.second;
}

ShapeEntry ShapeGesture::Finish(const wem::NodeTree& tree) {
    ShapeEntry entry;
    switch (writes_) {
    case Writes::Rest:
        if (NodeRestEdit rest = MakeRestEdit(rests_, tree); !rest.empty())
            entry.rest = std::move(rest);
        break;
    case Writes::Display:
        if (DisplayEdit display = MakeDisplayEdit(tree, display_); !display.empty())
            entry.display = std::move(display);
        break;
    case Writes::Props:
        if (NodePropsEdit props = MakePropsEdit(tree, node_, props_); !props.empty())
            entry.props = std::move(props);
        break;
    }
    return entry;
}

} // namespace whiteout::flakes::edit

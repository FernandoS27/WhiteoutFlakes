#include "edit/reference_planes.h"

#include "ini_file.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <string_view>

namespace whiteout::flakes::edit {

namespace {

constexpr const char* kViewKeys[] = {"refplane.view.front", "refplane.view.back", "refplane.view.left",
                                     "refplane.view.right", "refplane.view.top",  "refplane.view.bottom"};
static_assert(std::size(kViewKeys) == static_cast<usize>(ReferenceView::Count));
/// How a view is written in the settings file.
constexpr const char* kViewNames[] = {"Front", "Back", "Left", "Right", "Top", "Bottom"};
constexpr const char* kDrawNames[] = {"Behind", "Scene", "Over"};
static_assert(std::size(kDrawNames) == static_cast<usize>(ReferenceDraw::Count));

constexpr std::string_view kSection = "ReferencePlanes.";
/// Past this many a file asks for, the rest are not read.
constexpr i32 kMostPlanes = 64;

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

std::string Key(usize plane, const char* field) {
    return std::string(kSection) + ini::ToString(plane) + "." + field;
}

std::string Floats(const f32* values, usize count) {
    std::string out;
    for (usize i = 0; i < count; ++i) {
        if (i)
            out += ',';
        out += ini::FloatToString(values[i], 4);
    }
    return out;
}

/// @p count comma-separated numbers into @p out, all or none.
bool ReadFloats(const ini::IniMap& file, const std::string& key, f32* out, usize count) {
    const std::string* text = file.Get(key);
    if (!text)
        return false;
    f32 read[4] = {};
    usize at = 0;
    for (usize i = 0; i < count; ++i) {
        const usize comma = text->find(',', at);
        const std::string part =
            ini::IniMap::Trim(std::string_view(*text).substr(at, comma == std::string::npos ? std::string::npos : comma - at));
        if (!ini::ParseFloat(part, read[i]))
            return false;
        if (comma == std::string::npos && i + 1 < count)
            return false;
        at = comma + 1;
    }
    std::copy(read, read + count, out);
    return true;
}

/// The picture's pixels as a plane lays them: its seen bottom-left, and a
/// step across its seen width and up its seen height, the whole region each.
struct SeenFrame {
    Vector2f origin;
    Vector2f across;
    Vector2f upward;
};

SeenFrame SeenFrameOf(const ReferenceQuad& quad, i32 imageWidth, i32 imageHeight) {
    const Vector2f pixels{static_cast<f32>(std::max(imageWidth, 1)), static_cast<f32>(std::max(imageHeight, 1))};
    return {quad.uv[0] * pixels, (quad.uv[1] - quad.uv[0]) * pixels, (quad.uv[3] - quad.uv[0]) * pixels};
}

/// @p pixel's place across and up the plane, 0 to 1 over its region.
Vector2f SeenAt(const SeenFrame& frame, const Vector2f& pixel) {
    const Vector2f d = pixel - frame.origin;
    const f32 det = frame.across.x * frame.upward.y - frame.across.y * frame.upward.x;
    if (std::abs(det) < 1.0e-12f)
        return {0.0f, 0.0f};
    return {(d.x * frame.upward.y - d.y * frame.upward.x) / det, (frame.across.x * d.y - frame.across.y * d.x) / det};
}

Vector2f Unit(const Vector2f& v) {
    const f32 length = std::sqrt(v.x * v.x + v.y * v.y);
    return length > 0.0f ? Vector2f{v.x / length, v.y / length} : Vector2f{0.0f, 0.0f};
}

/// The object's extent along @p axis (the renderer's space): its lowest and
/// highest there.
Vector2f ObjectSpan(const ReferenceObject& object, const Vector3f& axis) {
    f32 lo = 0.0f, hi = 0.0f;
    for (int c = 0; c < 8; ++c) {
        const Vector3f corner{(c & 1 ? 0.5f : -0.5f) * object.size[0], (c & 2 ? 0.5f : -0.5f) * object.size[1],
                              c & 4 ? object.size[2] : 0.0f};
        const f32 at = Dot(CoordinateSystem::ConvertPoint(CoordSpace::Blizzard, CoordinateSystem::Default(), corner), axis);
        lo = c ? std::min(lo, at) : at;
        hi = c ? std::max(hi, at) : at;
    }
    return {lo, hi};
}

} // namespace

const char* ReferenceViewKey(ReferenceView view) {
    const usize index = static_cast<usize>(view);
    return kViewKeys[index < std::size(kViewKeys) ? index : 0];
}

ReferencePlane DefaultPlane(ReferenceView view) {
    ReferencePlane plane;
    plane.view = view;
    const bool plan = view == ReferenceView::Top || view == ReferenceView::Bottom;
    plane.anchor = plan ? ReferenceAnchor::Centre : ReferenceAnchor::Bottom;
    return plane;
}

ReferenceBasis BasisOf(ReferenceView view) {
    // The view cube's face normals (imgui_viewcube.h, Max space), and the
    // camera it snaps to a face (renderer::Camera::SnapToAxisView): the eye
    // put along the normal with x mirrored, at pitch 0 for a side and straight
    // above or below at the default yaw for a plan.
    static constexpr Vector3f kNormalsMax[] = {{0, 1, 0}, {0, -1, 0}, {-1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
    const usize index = std::min(static_cast<usize>(view), std::size(kNormalsMax) - 1);
    const Vector3f n =
        CoordinateSystem::ConvertDirection(CoordSpace::Max, CoordinateSystem::Default(), kNormalsMax[index]);
    const Vector3f eye{-n.x, n.y, n.z};
    f32 yaw = std::atan2(eye.y, eye.x);
    f32 pitch = 0.0f;
    if (std::abs(eye.z) > 0.99f) {
        const Vector3f frontMax{0.0f, -1.0f, 0.0f};
        const Vector3f front = CoordinateSystem::ConvertDirection(CoordSpace::Max, CoordinateSystem::Default(), frontMax);
        yaw = std::atan2(front.y, front.x);
        pitch = eye.z > 0.0f ? 1.5707963f : -1.5707963f;
    }
    // Camera::Axes.
    const f32 cosP = std::cos(pitch), sinP = std::sin(pitch);
    const f32 cosY = std::cos(yaw), sinY = std::sin(yaw);
    ReferenceBasis basis;
    basis.right = {-sinY, cosY, 0.0f};
    basis.up = {-sinP * cosY, -sinP * sinY, cosP};
    basis.back = {cosP * cosY, cosP * sinY, sinP};
    // Exactly on the axes: the trigonometry leaves crumbs of 1e-8.
    const auto snap = [](Vector3f& v) {
        for (f32* c : {&v.x, &v.y, &v.z})
            *c = std::round(*c * 1.0e5f) / 1.0e5f;
    };
    snap(basis.right);
    snap(basis.up);
    snap(basis.back);
    return basis;
}

ReferenceRegion RegionOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight) {
    const f32 w = static_cast<f32>(std::max(imageWidth, 0));
    const f32 h = static_cast<f32>(std::max(imageHeight, 0));
    ReferenceRegion region{0.0f, 0.0f, w, h};
    if (plane.cropW <= 0.0f || plane.cropH <= 0.0f || w <= 0.0f || h <= 0.0f)
        return region;
    region.x = std::clamp(plane.cropX, 0.0f, w - 1.0f);
    region.y = std::clamp(plane.cropY, 0.0f, h - 1.0f);
    region.w = std::clamp(plane.cropW, 1.0f, w - region.x);
    region.h = std::clamp(plane.cropH, 1.0f, h - region.y);
    return region;
}

f32 SeenAspect(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight) {
    const ReferenceRegion region = RegionOf(plane, imageWidth, imageHeight);
    if (region.w <= 0.0f || region.h <= 0.0f)
        return 1.0f;
    return (plane.turns & 1u) ? region.h / region.w : region.w / region.h;
}

void SetWidth(ReferencePlane& plane, f32 width, f32 aspect) {
    plane.width = std::max(width, 1.0e-3f);
    if (plane.keepAspect && aspect > 0.0f)
        plane.height = plane.width / aspect;
}

void SetHeight(ReferencePlane& plane, f32 height, f32 aspect) {
    plane.height = std::max(height, 1.0e-3f);
    if (plane.keepAspect && aspect > 0.0f)
        plane.width = plane.height * aspect;
}

Vector2f AnchorPoint(ReferenceAnchor anchor) {
    const u32 a = std::min(static_cast<u32>(anchor), static_cast<u32>(ReferenceAnchor::Count) - 1);
    return {static_cast<f32>(a % 3) * 0.5f, 1.0f - static_cast<f32>(a / 3) * 0.5f};
}

ReferenceQuad QuadOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight) {
    const ReferenceBasis basis = BasisOf(plane.view);
    const f32 w = std::max(plane.width, 1.0e-3f);
    const f32 h = std::max(plane.height, 1.0e-3f);
    const Vector2f anchor = AnchorPoint(plane.anchor);
    const Vector3f spot = basis.right * plane.right + basis.up * plane.up - basis.back * plane.distance;
    const Vector3f bottomLeft = spot - basis.right * (anchor.x * w) - basis.up * (anchor.y * h);

    ReferenceQuad quad;
    quad.normal = basis.back;
    quad.corners[0] = bottomLeft;
    quad.corners[1] = bottomLeft + basis.right * w;
    quad.corners[2] = bottomLeft + basis.right * w + basis.up * h;
    quad.corners[3] = bottomLeft + basis.up * h;

    // The region's corners in the picture, top-left round clockwise; the one
    // seen at each corner is a quarter turn back per turn, then mirrored.
    const ReferenceRegion region = RegionOf(plane, imageWidth, imageHeight);
    const f32 iw = imageWidth > 0 ? static_cast<f32>(imageWidth) : 1.0f;
    const f32 ih = imageHeight > 0 ? static_cast<f32>(imageHeight) : 1.0f;
    const f32 u0 = region.x / iw, u1 = (region.x + region.w) / iw;
    const f32 v0 = region.y / ih, v1 = (region.y + region.h) / ih;
    const Vector2f picture[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
    Vector2f seen[4]; // top-left, top-right, bottom-right, bottom-left
    for (u32 i = 0; i < 4; ++i)
        seen[i] = picture[(i + 4u - (plane.turns & 3u)) & 3u];
    if (plane.mirror) {
        std::swap(seen[0], seen[1]);
        std::swap(seen[2], seen[3]);
    }
    quad.uv[0] = seen[3];
    quad.uv[1] = seen[2];
    quad.uv[2] = seen[1];
    quad.uv[3] = seen[0];

    // On the origin's lines: a corner's place along the view's axes, in steps.
    const f32 step = std::max(plane.gridStep, 1.0e-3f);
    for (u32 i = 0; i < 4; ++i)
        quad.grid[i] = {Dot(quad.corners[i], basis.right) / step, Dot(quad.corners[i], basis.up) / step};
    return quad;
}

bool FacesEye(const ReferenceQuad& quad, const Vector3f& eye, const Vector3f& forward, bool orthographic) {
    if (orthographic)
        return Dot(forward, quad.normal) < 0.0f;
    return Dot(eye - quad.corners[0], quad.normal) > 0.0f;
}

DocumentAxis DocumentAxisOf(const Vector3f& direction) {
    const Vector3f d = CoordinateSystem::ConvertDirection(CoordinateSystem::Default(), CoordSpace::Blizzard, direction);
    const f32 along[3] = {d.x, d.y, d.z};
    DocumentAxis axis;
    for (u8 i = 1; i < 3; ++i)
        if (std::abs(along[i]) > std::abs(along[axis.index]))
            axis.index = i;
    axis.negative = along[axis.index] < 0.0f;
    return axis;
}

ReferenceRegion BoxOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight) {
    const f32 w = static_cast<f32>(std::max(imageWidth, 0));
    const f32 h = static_cast<f32>(std::max(imageHeight, 0));
    if (plane.boxW <= 0.0f || plane.boxH <= 0.0f || w <= 0.0f || h <= 0.0f)
        return {};
    ReferenceRegion box;
    box.x = std::clamp(plane.boxX, 0.0f, w - 1.0f);
    box.y = std::clamp(plane.boxY, 0.0f, h - 1.0f);
    box.w = std::clamp(plane.boxW, 1.0f, w - box.x);
    box.h = std::clamp(plane.boxH, 1.0f, h - box.y);
    return box;
}

void FitToObject(ReferencePlane& plane, const ReferenceObject& object, i32 imageWidth, i32 imageHeight) {
    const ReferenceRegion box = BoxOf(plane, imageWidth, imageHeight);
    if (!plane.fitBox || box.w <= 0.0f || box.h <= 0.0f)
        return;
    // The box's corners across and up the plane: the picture's UV does not
    // hang on the plane's size.
    const SeenFrame frame = SeenFrameOf(QuadOf(plane, imageWidth, imageHeight), imageWidth, imageHeight);
    const Vector2f a = SeenAt(frame, {box.x, box.y});
    const Vector2f b = SeenAt(frame, {box.x + box.w, box.y + box.h});
    const f32 u0 = std::min(a.x, b.x), u1 = std::max(a.x, b.x);
    const f32 v0 = std::min(a.y, b.y), v1 = std::max(a.y, b.y);
    if (u1 - u0 < 1.0e-6f || v1 - v0 < 1.0e-6f)
        return;
    const ReferenceBasis basis = BasisOf(plane.view);
    const Vector2f across = ObjectSpan(object, basis.right);
    const Vector2f upward = ObjectSpan(object, basis.up);
    plane.width = std::max((across.y - across.x) / (u1 - u0), 1.0e-3f);
    plane.height = std::max((upward.y - upward.x) / (v1 - v0), 1.0e-3f);
    // The plane's bottom-left, then its anchor, where the box's lands on the
    // object's lowest.
    const Vector2f anchor = AnchorPoint(plane.anchor);
    plane.right = across.x + (anchor.x - u0) * plane.width;
    plane.up = upward.x + (anchor.y - v0) * plane.height;
}

void ProportionObject(ReferenceObject& object, const std::vector<ReferencePlane>& planes) {
    if (!object.proportional)
        return;
    bool known[3] = {};
    known[std::min<u8>(object.keep, 2)] = true;
    // A view ties the two sizes it sees: two rounds reach the third.
    for (int round = 0; round < 2; ++round)
        for (const ReferencePlane& plane : planes) {
            if (!plane.fitBox || plane.boxW <= 0.0f || plane.boxH <= 0.0f)
                continue;
            const ReferenceBasis basis = BasisOf(plane.view);
            const u8 across = DocumentAxisOf(basis.right).index;
            const u8 upward = DocumentAxisOf(basis.up).index;
            const f32 wide = (plane.turns & 1u) ? plane.boxH : plane.boxW;
            const f32 high = (plane.turns & 1u) ? plane.boxW : plane.boxH;
            if (known[across] && !known[upward]) {
                object.size[upward] = object.size[across] * high / wide;
                known[upward] = true;
            } else if (known[upward] && !known[across]) {
                object.size[across] = object.size[upward] * wide / high;
                known[across] = true;
            }
        }
}

void StartFitting(ReferencePlane& plane, ReferenceObject& object, const std::vector<ReferencePlane>& planes,
                  i32 imageWidth, i32 imageHeight) {
    const ReferenceRegion region = RegionOf(plane, imageWidth, imageHeight);
    if (plane.boxW <= 0.0f || plane.boxH <= 0.0f) {
        plane.boxX = region.x;
        plane.boxY = region.y;
        plane.boxW = region.w;
        plane.boxH = region.h;
    }
    const ReferenceBasis basis = BasisOf(plane.view);
    const u8 axes[2] = {DocumentAxisOf(basis.right).index, DocumentAxisOf(basis.up).index};
    bool known[3] = {};
    for (const ReferencePlane& other : planes) {
        if (&other == &plane || !other.fitBox || other.boxW <= 0.0f || other.boxH <= 0.0f)
            continue;
        const ReferenceBasis theirs = BasisOf(other.view);
        known[DocumentAxisOf(theirs.right).index] = true;
        known[DocumentAxisOf(theirs.up).index] = true;
    }
    // The box's size as the plane stands: its share of the region, seen.
    const ReferenceRegion box = BoxOf(plane, imageWidth, imageHeight);
    const bool sideways = (plane.turns & 1u) != 0;
    const f32 regionWide = sideways ? region.h : region.w, regionHigh = sideways ? region.w : region.h;
    const f32 boxWide = sideways ? box.h : box.w, boxHigh = sideways ? box.w : box.h;
    if (regionWide > 0.0f && regionHigh > 0.0f) {
        const f32 extent[2] = {plane.width * boxWide / regionWide, plane.height * boxHigh / regionHigh};
        for (int k = 0; k < 2; ++k)
            if (!known[axes[k]])
                object.size[axes[k]] = std::max(extent[k], 1.0e-3f);
    }
    // The size typed last leads while another plane still sees it; else one
    // the others give, else one of this view's.
    if (!known[std::min<u8>(object.keep, 2)]) {
        if (known[axes[1]])
            object.keep = axes[1];
        else if (known[axes[0]])
            object.keep = axes[0];
        else if (object.keep != axes[0] && object.keep != axes[1])
            object.keep = axes[1];
    }
    plane.fitBox = true;
}

ReferencePictureAxes PictureAxesOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight) {
    const ReferenceBasis basis = BasisOf(plane.view);
    const ReferenceQuad quad = QuadOf(plane, imageWidth, imageHeight);
    const SeenFrame frame = SeenFrameOf(quad, imageWidth, imageHeight);
    // The origin's place across and up the plane, from its bottom-left.
    const f32 fx = -Dot(quad.corners[0], basis.right) / std::max(plane.width, 1.0e-3f);
    const f32 fy = -Dot(quad.corners[0], basis.up) / std::max(plane.height, 1.0e-3f);
    ReferencePictureAxes axes;
    axes.origin = frame.origin + frame.across * fx + frame.upward * fy;
    axes.right = Unit(frame.across);
    axes.up = Unit(frame.upward);
    return axes;
}

void LoadReferencePlanes(const ini::IniMap& file, std::vector<ReferencePlane>& planes, ReferenceObject& object) {
    if (f32 size[3]; ReadFloats(file, std::string(kSection) + "Object", size, 3))
        for (int i = 0; i < 3; ++i)
            object.size[i] = std::max(size[i], 1.0e-3f);
    if (const std::string* value = file.Get(std::string(kSection) + "ObjectProportional"))
        ini::ParseBool(*value, object.proportional);
    if (const std::string* value = file.Get(std::string(kSection) + "ObjectKeep"))
        if (i32 keep = 0; ini::ParseInt(*value, keep))
            object.keep = static_cast<u8>(std::clamp(keep, 0, 2));
    i32 count = 0;
    const std::string* text = file.Get(std::string(kSection) + "Count");
    if (!text || !ini::ParseInt(*text, count))
        return;
    planes.clear();
    for (i32 i = 0; i < std::clamp(count, 0, kMostPlanes); ++i) {
        const usize at = static_cast<usize>(i);
        ReferencePlane plane;
        if (const std::string* image = file.Get(Key(at, "Image")))
            plane.image = *image;
        if (const std::string* view = file.Get(Key(at, "View")))
            for (usize v = 0; v < std::size(kViewNames); ++v)
                if (*view == kViewNames[v])
                    plane.view = static_cast<ReferenceView>(v);
        const auto readBool = [&](const char* field, bool& out) {
            if (const std::string* value = file.Get(Key(at, field)))
                ini::ParseBool(*value, out);
        };
        const auto readInt = [&](const char* field, i32 lo, i32 hi) -> std::optional<i32> {
            i32 value = 0;
            const std::string* found = file.Get(Key(at, field));
            if (!found || !ini::ParseInt(*found, value))
                return std::nullopt;
            return std::clamp(value, lo, hi);
        };
        const auto readFloat = [&](const char* field, f32& out) { ReadFloats(file, Key(at, field), &out, 1); };
        readBool("Shown", plane.shown);
        f32 crop[4];
        if (ReadFloats(file, Key(at, "Region"), crop, 4)) {
            plane.cropX = crop[0];
            plane.cropY = crop[1];
            plane.cropW = crop[2];
            plane.cropH = crop[3];
        }
        if (f32 size[2]; ReadFloats(file, Key(at, "Size"), size, 2)) {
            plane.width = std::max(size[0], 1.0e-3f);
            plane.height = std::max(size[1], 1.0e-3f);
        }
        readBool("KeepAspect", plane.keepAspect);
        if (const auto turns = readInt("Turns", 0, 3))
            plane.turns = static_cast<u8>(*turns);
        readBool("Mirror", plane.mirror);
        if (const auto anchor = readInt("Anchor", 0, static_cast<i32>(ReferenceAnchor::Count) - 1))
            plane.anchor = static_cast<ReferenceAnchor>(*anchor);
        if (f32 offset[2]; ReadFloats(file, Key(at, "Offset"), offset, 2)) {
            plane.right = offset[0];
            plane.up = offset[1];
        }
        readFloat("Distance", plane.distance);
        readFloat("Opacity", plane.opacity);
        plane.opacity = std::clamp(plane.opacity, 0.0f, 1.0f);
        if (const std::string* draw = file.Get(Key(at, "Draw")))
            for (usize d = 0; d < std::size(kDrawNames); ++d)
                if (*draw == kDrawNames[d])
                    plane.draw = static_cast<ReferenceDraw>(d);
        readBool("Grid", plane.grid);
        readFloat("GridStep", plane.gridStep);
        plane.gridStep = std::max(plane.gridStep, 1.0e-3f);
        if (const auto major = readInt("GridMajor", 0, 1000))
            plane.gridMajor = static_cast<u32>(*major);
        ReadFloats(file, Key(at, "GridColor"), plane.gridColor, 4);
        if (f32 box[4]; ReadFloats(file, Key(at, "Box"), box, 4)) {
            plane.boxX = box[0];
            plane.boxY = box[1];
            plane.boxW = box[2];
            plane.boxH = box[3];
        }
        readBool("FitBox", plane.fitBox);
        planes.push_back(std::move(plane));
    }
}

void SaveReferencePlanes(ini::IniMap& file, const std::vector<ReferencePlane>& planes, const ReferenceObject& object) {
    file.RemovePrefix(kSection);
    file.Set(std::string(kSection) + "Count", ini::ToString(static_cast<i32>(planes.size())));
    file.Set(std::string(kSection) + "Object", Floats(object.size, 3));
    file.Set(std::string(kSection) + "ObjectProportional", object.proportional ? "1" : "0");
    file.Set(std::string(kSection) + "ObjectKeep", ini::ToString(static_cast<i32>(object.keep)));
    for (usize i = 0; i < planes.size(); ++i) {
        const ReferencePlane& plane = planes[i];
        file.Set(Key(i, "Image"), plane.image);
        file.Set(Key(i, "View"), kViewNames[std::min(static_cast<usize>(plane.view), std::size(kViewNames) - 1)]);
        file.Set(Key(i, "Shown"), plane.shown ? "1" : "0");
        const f32 crop[4] = {plane.cropX, plane.cropY, plane.cropW, plane.cropH};
        file.Set(Key(i, "Region"), Floats(crop, 4));
        const f32 size[2] = {plane.width, plane.height};
        file.Set(Key(i, "Size"), Floats(size, 2));
        file.Set(Key(i, "KeepAspect"), plane.keepAspect ? "1" : "0");
        file.Set(Key(i, "Turns"), ini::ToString(static_cast<i32>(plane.turns & 3u)));
        file.Set(Key(i, "Mirror"), plane.mirror ? "1" : "0");
        file.Set(Key(i, "Anchor"), ini::ToString(static_cast<i32>(plane.anchor)));
        const f32 offset[2] = {plane.right, plane.up};
        file.Set(Key(i, "Offset"), Floats(offset, 2));
        file.Set(Key(i, "Distance"), Floats(&plane.distance, 1));
        file.Set(Key(i, "Opacity"), Floats(&plane.opacity, 1));
        file.Set(Key(i, "Draw"), kDrawNames[std::min(static_cast<usize>(plane.draw), std::size(kDrawNames) - 1)]);
        file.Set(Key(i, "Grid"), plane.grid ? "1" : "0");
        file.Set(Key(i, "GridStep"), Floats(&plane.gridStep, 1));
        file.Set(Key(i, "GridMajor"), ini::ToString(static_cast<i32>(plane.gridMajor)));
        file.Set(Key(i, "GridColor"), Floats(plane.gridColor, 4));
        const f32 box[4] = {plane.boxX, plane.boxY, plane.boxW, plane.boxH};
        file.Set(Key(i, "Box"), Floats(box, 4));
        file.Set(Key(i, "FitBox"), plane.fitBox ? "1" : "0");
    }
}

} // namespace whiteout::flakes::edit

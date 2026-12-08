#include "edit/node_body.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

Vector3f AxisRow(const Matrix44f& m, i32 row) {
    const Vector3f a{m.data[row][0], m.data[row][1], m.data[row][2]};
    return (a.length_squared() > 1e-10f) ? a.normalized() : Vector3f{0, 0, 1};
}

/// The two directions a bone's body is squared against, across @p axis: its
/// height along the node's own Z, or its Y where the bone runs within a
/// dozen degrees of Z.
void BodyBasis(const Matrix44f& frame, const Vector3f& axis, Vector3f* across, Vector3f* up) {
    Vector3f height = AxisRow(frame, 2);
    height = height - axis * height.dot(axis);
    if (height.length_squared() < 0.04f) {
        height = AxisRow(frame, 1);
        height = height - axis * height.dot(axis);
    }
    if (height.length_squared() < 1e-8f) {
        PerpendicularBasis(axis, across, up);
        return;
    }
    *up = height.normalized();
    *across = ::whiteout::cross(*up, axis).normalized();
}

} // namespace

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

f32 FrameUnit(const Matrix44f& m) {
    return Vector3f{m.data[0][0], m.data[0][1], m.data[0][2]}.length();
}

void PerpendicularBasis(const Vector3f& axis, Vector3f* u, Vector3f* v) {
    const Vector3f seed = (std::abs(axis.z) < 0.9f) ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    *u = ::whiteout::cross(axis, seed);
    *u = (u->length_squared() > 1e-10f) ? u->normalized() : Vector3f{1, 0, 0};
    *v = ::whiteout::cross(axis, *u).normalized();
}

std::optional<BoneBody> BoneBodyOf(const wem::Node& node, const Matrix44f& frame, const Vector3f& from,
                                   const Vector3f& to, f32 unit, f32 pixel) {
    BoneBody body;
    body.from = from;
    body.to = to;
    body.length = (to - from).length();
    if (body.length < 1e-5f)
        return std::nullopt;
    body.axis = (to - from) / body.length;
    BodyBasis(frame, body.axis, &body.across, &body.up);
    const f32 scale = FrameScale(frame);
    body.width = BoneBodyWidth(node, body.length, unit, scale, pixel);
    body.height = node.display.height > 0.0f ? std::max(node.display.height * scale, pixel) : body.width;
    return body;
}

Matrix44f TipFrame(const wem::NodeTree& tree, u32 node, const Matrix44f& frame) {
    if (tree.rig != wem::RigConvention::PivotRelative || node >= tree.size() ||
        tree.nodes[node].kind == wem::NodeKind::Camera)
        return frame;
    wem::Transform back;
    back.rotation = wem::FromMatrix(tree.bindFrame(node)).rotation.inverse();
    return wem::ToMatrix(back) * frame;
}

} // namespace whiteout::flakes::edit

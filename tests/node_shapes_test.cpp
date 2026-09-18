// ============================================================================
// G7 — the node bodies: what the scene is asked to draw for a rig
// (EDIT_MODE_DESIGN.md §5.2).
//
// The markers stopped being screen glyphs and became world-space geometry so
// the depth buffer could hide the half of a rig that is inside its own mesh.
// That moved a picture nobody could assert about into arithmetic somebody can,
// and this is the somebody: the shapes go into a `renderer::SceneOverlay`,
// which is two vectors of vertices, so the gate reads exactly what the GPU is
// handed.
//
// What it pins down:
//
//   * a bone's fin spans its parent joint to its own, and nothing wider than
//     the bone it belongs to — the one thing that makes a rig legible;
//   * a collider is drawn where the collider IS, in the node's own frame, with
//     Warcraft III's two conventions (a box around the pivot, a sphere at it)
//     coming out as one picture;
//   * the kind filter and the hidden flag reach the geometry, not just the
//     glyphs that used to stand in for it;
//   * x-ray is the only thing that decides which half of the overlay a line
//     lands in, because that is the difference between "behind the mesh" and
//     "over it";
//   * a marker unit is a size, so a helper's box scales with it — which is what
//     keeps a screen-constant marker screen-constant.
//
// Device-free: a tree built in memory, no renderer, no GPU, no ImGui.
// ============================================================================

#include "edit/node_shapes.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kEps = 1e-3f;

wem::Node MakeNode(const char* name, u32 parent, wem::NodeKind kind) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = kind;
    node.resetPayloadForKind();
    return node;
}

/// root -> bone -> {helper, collider}: one of every shape the builder has a
/// case for, in one tree.
wem::NodeTree BuildTree() {
    wem::NodeTree tree;
    tree.rig = wem::RigConvention::PivotRelative;
    tree.nodes.push_back(MakeNode("root", wem::kInvalidNode, wem::NodeKind::Bone));
    tree.nodes.push_back(MakeNode("bone", 0, wem::NodeKind::Bone));
    tree.nodes.push_back(MakeNode("helper", 1, wem::NodeKind::Helper));
    tree.nodes.push_back(MakeNode("collider", 1, wem::NodeKind::CollisionShape));
    tree.nodes.push_back(MakeNode("light", 1, wem::NodeKind::Light));
    return tree;
}

std::vector<edit::NodeShapeFrame> Frames(const wem::NodeTree& tree, f32 unit = 1.0f) {
    std::vector<edit::NodeShapeFrame> out(tree.size());
    for (u32 i = 0; i < tree.size(); ++i) {
        out[i].frame = Matrix44f::identity();
        out[i].unit = unit;
        out[i].visible = true;
    }
    // The bone stands ten units up from the root; everything else rides it.
    out[1].frame = Matrix44f::translation(Vector3f{0, 0, 10});
    out[2].frame = Matrix44f::translation(Vector3f{0, 0, 10});
    out[3].frame = Matrix44f::translation(Vector3f{0, 0, 10});
    out[4].frame = Matrix44f::translation(Vector3f{0, 0, 10});
    return out;
}

/// Every vertex the overlay holds, whichever half it went into.
std::vector<Vector3f> Points(const renderer::SceneOverlay& overlay) {
    std::vector<Vector3f> out;
    for (const auto* list : {&overlay.Occluded(), &overlay.Always()})
        for (const renderer::OverlayVertex& v : *list)
            out.push_back(v.position);
    return out;
}

/// How far from the bone's axis the points in one plane reach. The fin's ring is
/// the only thing at 20% of the way along, so this reads the FIN and not the
/// joint diamonds that cap it — those sit exactly at the two joints.
f32 RadiusAtZ(const std::vector<Vector3f>& points, f32 z, f32 eps = kEps) {
    f32 far = 0.0f;
    for (const Vector3f& p : points)
        if (std::abs(p.z - z) < eps)
            far = std::max(far, std::sqrt(p.x * p.x + p.y * p.y));
    return far;
}

bool HasPoint(const std::vector<Vector3f>& points, const Vector3f& p, f32 eps = kEps) {
    return std::any_of(points.begin(), points.end(), [&](const Vector3f& q) {
        return std::abs(q.x - p.x) < eps && std::abs(q.y - p.y) < eps && std::abs(q.z - p.z) < eps;
    });
}

/// The colour every vertex of one overlay carries, or false when they differ.
bool AllColored(const renderer::SceneOverlay& overlay, u32 rgba) {
    const auto ch = [rgba](i32 shift) {
        return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f;
    };
    const Vector4f want{ch(0), ch(8), ch(16), ch(24)};
    for (const auto* list : {&overlay.Occluded(), &overlay.Always()})
        for (const renderer::OverlayVertex& v : *list)
            if (std::abs(v.color.x - want.x) > 0.01f || std::abs(v.color.y - want.y) > 0.01f ||
                std::abs(v.color.z - want.z) > 0.01f)
                return false;
    return true;
}

/// Only the nodes named here are visible, so one shape can be looked at alone.
std::vector<edit::NodeShapeFrame> Only(const wem::NodeTree& tree, std::vector<u32> nodes,
                                       f32 unit = 1.0f) {
    std::vector<edit::NodeShapeFrame> frames = Frames(tree, unit);
    for (u32 i = 0; i < frames.size(); ++i)
        frames[i].visible =
            std::find(nodes.begin(), nodes.end(), i) != nodes.end();
    return frames;
}

} // namespace

TEST_CASE("a bone's body runs from its parent's joint to its own") {
    const wem::NodeTree tree = BuildTree();
    const std::vector<edit::NodeShapeFrame> frames = Only(tree, {0, 1});
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);

    const std::vector<Vector3f> points = Points(overlay);
    REQUIRE_FALSE(points.empty());
    // Both ends of the fin are vertices in their own right: the joint it hangs
    // off and the joint it reaches.
    CHECK(HasPoint(points, Vector3f{0, 0, 0}));
    CHECK(HasPoint(points, Vector3f{0, 0, 10}));

    // And nothing escapes the bone, give or take the joint diamonds that cap it:
    // a fin wider than the bone is long is the failure mode that makes a hand
    // look like a barrel. The diamond is a marker unit across and reaches past
    // each joint by that much, which is what makes it something to aim at.
    for (const Vector3f& p : points) {
        CHECK(p.z >= -0.4f);
        CHECK(p.z <= 10.4f);
    }
    const f32 ring = RadiusAtZ(points, 10.0f * 0.2f);
    CHECK(ring > 0.0f); // it is a body, not a line
    // And exactly what the PICKER is told it is: the two read one formula, so a
    // bone cannot be drawn one width and clicked at another.
    CHECK(ring == Catch::Approx(edit::BoneFinWidth(10.0f, 1.0f)));
    CHECK(edit::BoneFinWidth(10.0f, 1.0f) == Catch::Approx(10.0f * 0.12f));
}

TEST_CASE("a short bone is still a shape") {
    // The floor in marker units is what stops a finger bone from collapsing to
    // a line: a fin 12% of a 0.05-unit bone is nothing at any zoom.
    wem::NodeTree tree = BuildTree();
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {0, 1}, /*unit=*/2.0f);
    frames[1].frame = Matrix44f::translation(Vector3f{0, 0, 0.05f});
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);

    // The floor is in marker units — 22% of one here, which is 0.44 — but the
    // clamp still holds the fin inside the bone's own length, so a short bone
    // cannot become a blob either. The clamp is what wins, and must.
    const f32 ring = RadiusAtZ(Points(overlay), 0.05f * 0.2f);
    CHECK(ring == Catch::Approx(edit::BoneFinWidth(0.05f, 2.0f)).margin(1e-4f));
    CHECK(edit::BoneFinWidth(0.05f, 2.0f) == Catch::Approx(0.05f * 0.4f).margin(1e-4f));
}

TEST_CASE("a collision box is drawn around the pivot, a sphere at it") {
    wem::NodeTree tree = BuildTree();
    auto& box = std::get<wem::CollisionPayload>(tree.nodes[3].payload);
    box.shape.kind = wem::CollisionShapeKind::Box;
    box.shape.box.minimum = Vector3f{-2, -3, -4};
    box.shape.box.maximum = Vector3f{2, 3, 4};

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    {
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay);
        const std::vector<Vector3f> points = Points(overlay);
        // Corner offsets AROUND the pivot, which the node frame stands at: all
        // eight corners land, offset by the node's own translation.
        for (i32 i = 0; i < 8; ++i)
            CHECK(HasPoint(points, Vector3f{(i & 1) ? 2.0f : -2.0f, (i & 2) ? 3.0f : -3.0f,
                                            10.0f + ((i & 4) ? 4.0f : -4.0f)}));
    }

    auto& sphere = std::get<wem::CollisionPayload>(tree.nodes[3].payload);
    sphere.shape.kind = wem::CollisionShapeKind::Sphere;
    sphere.shape.sphere.radius = 5.0f;
    // Warcraft III writes a sphere's centre in MODEL space and it is always the
    // node's own pivot, so a centre that disagrees must NOT move the picture —
    // reading it as a node-relative offset is the trap this rules out.
    sphere.shape.sphere.center = Vector3f{100, 100, 100};
    {
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay);
        const std::vector<Vector3f> points = Points(overlay);
        REQUIRE_FALSE(points.empty());
        for (const Vector3f& p : points) {
            const Vector3f d = p - Vector3f{0, 0, 10};
            CHECK(d.length() == Catch::Approx(5.0f).margin(1e-2f));
        }
    }
}

TEST_CASE("the kind filter reaches the geometry") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeSelection selection;
    edit::NodeViewOptions view;

    renderer::SceneOverlay all;
    edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, all);
    REQUIRE_FALSE(all.Empty());

    // Nothing visible is nothing drawn — not a tree of links to nodes that are
    // not there.
    renderer::SceneOverlay none;
    edit::BuildNodeShapes(tree, Only(tree, {}), selection, wem::kInvalidNode, view, none);
    CHECK(none.Empty());

    // A node whose parent is filtered out keeps its own body and loses the link
    // to a joint that is no longer on screen.
    renderer::SceneOverlay orphan;
    edit::BuildNodeShapes(tree, Only(tree, {2}), selection, wem::kInvalidNode, view, orphan);
    REQUIRE_FALSE(orphan.Empty());
    for (const Vector3f& p : Points(orphan))
        CHECK(p.z > 5.0f); // the helper's box, never a line back down to the root
}

TEST_CASE("x-ray is what decides which half of the overlay a line lands in") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeSelection selection;
    edit::NodeViewOptions view;

    renderer::SceneOverlay tested;
    edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, tested);
    CHECK_FALSE(tested.Occluded().empty());
    CHECK(tested.Always().empty());

    view.xray = true;
    renderer::SceneOverlay over;
    edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, over);
    CHECK(over.Occluded().empty());
    CHECK_FALSE(over.Always().empty());
    // The same geometry either way: x-ray is a depth-state question, not a
    // different picture.
    CHECK(over.Always().size() == tested.Occluded().size());
}

TEST_CASE("selection and hover are on the shape, not beside it") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    const std::vector<edit::NodeShapeFrame> frames = Only(tree, {2});

    edit::NodeSelection selection;
    renderer::SceneOverlay plain;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, plain);
    CHECK(AllColored(plain, edit::NodeKindColorRgba(tree.nodes[2])));

    selection.Set(2);
    renderer::SceneOverlay lit;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, lit);
    CHECK(AllColored(lit, edit::NodeStateColorRgba(tree.nodes[2], true, false)));
    CHECK_FALSE(AllColored(lit, edit::NodeKindColorRgba(tree.nodes[2])));

    // Hovered, selected and both are three different answers, or the pointer
    // stops telling the user anything.
    const u32 kind = edit::NodeKindColorRgba(tree.nodes[2]);
    const u32 hovered = edit::NodeStateColorRgba(tree.nodes[2], false, true);
    const u32 chosen = edit::NodeStateColorRgba(tree.nodes[2], true, false);
    const u32 both = edit::NodeStateColorRgba(tree.nodes[2], true, true);
    CHECK(hovered != kind);
    CHECK(chosen != hovered);
    CHECK(both != chosen);
}

TEST_CASE("a hidden node is dimmed rather than dropped") {
    wem::NodeTree tree = BuildTree();
    const u32 lit = edit::NodeStateColorRgba(tree.nodes[2], false, false);
    tree.nodes[2].flags |= wem::NodeFlags::Hidden;
    const u32 dim = edit::NodeStateColorRgba(tree.nodes[2], false, false);
    CHECK(dim != lit);
    // Dimmed, because the line pipeline does not blend: an alpha said here
    // would be written as opaque and nothing would change on screen.
    CHECK((dim & 0xFF000000u) == (lit & 0xFF000000u));
    CHECK((dim & 0xFFu) < (lit & 0xFFu));

    // Still drawn, and still exactly as much of it: hidden is a state, not a
    // filter — the Display group's checkboxes are the filter.
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, Only(tree, {2}), selection, wem::kInvalidNode, view, overlay);
    CHECK_FALSE(overlay.Empty());
}

TEST_CASE("a marker unit is a size") {
    const wem::NodeTree tree = BuildTree();
    edit::NodeSelection selection;
    edit::NodeViewOptions view;

    const auto reach = [&](f32 unit) {
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, Only(tree, {2}, unit), selection, wem::kInvalidNode, view,
                              overlay);
        f32 far = 0.0f;
        for (const Vector3f& p : Points(overlay))
            far = std::max(far, (p - Vector3f{0, 0, 10}).length());
        return far;
    };
    // Twice the unit is twice the box: this is what makes a helper the same
    // size on screen on a footman and on a siege engine.
    CHECK(reach(2.0f) == Catch::Approx(reach(1.0f) * 2.0f).margin(1e-3f));
    CHECK(reach(1.0f) > 0.0f);
}

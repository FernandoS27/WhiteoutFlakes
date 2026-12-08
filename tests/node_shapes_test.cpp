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
//   * a collider is drawn where the collider IS, and where the renderer's
//     Collision Markers draw it: Warcraft III's two conventions (a box around
//     the pivot, a sphere at its own model-space centre) come out as one
//     picture, and both ride the node when it moves;
//   * the kind filter and the hidden flag reach the geometry, not just the
//     glyphs that used to stand in for it;
//   * x-ray is the only thing that decides which half of the overlay a line
//     lands in, because that is the difference between "behind the mesh" and
//     "over it";
//   * a marker unit is a size, so a helper's box scales with it — which is what
//     keeps a screen-constant marker screen-constant;
//   * a Warcraft III PRE2 is its emission area, placed where the renderer
//     spawns into it (length on X, width on Y, firing along +Z), and a ribbon
//     is its span, `heightAbove` to one side and `heightBelow` to the other;
//   * a camera is a camera-shaped body behind its eye and a frustum in front
//     of it, aimed and measured each format's way, framing at the target what
//     the viewer shows through it;
//   * every body but a bone's is handed back as the picker's hit area, line for
//     line, so what is clickable is exactly what is drawn — and a camera's
//     frustum is not, because it is not the camera.
//
// Device-free: a tree built in memory, no renderer, no GPU, no ImGui.
// ============================================================================

#include "edit/node_emphasis.h"
#include "edit/node_limbs.h"
#include "edit/node_pick.h"
#include "edit/node_shapes.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <utility>
#include <variant>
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

/// The SOLID picture: the depth-tested and depth-off lists, not the ghost. A
/// ghost is the same geometry at a dimmer colour (§2), so folding it in here
/// would make every colour assertion in this file read two answers and accept
/// neither. The three G-R3 cases check the ghost directly instead.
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

/// Whether ANY vertex of the overlay carries @p rgba. The counterpart of
/// `AllColored`, for the shapes that now wear two inks at once: a body in its
/// kind's hue and a state mark over it (§1).
bool HasColor(const renderer::SceneOverlay& overlay, u32 rgba) {
    const auto ch = [rgba](i32 shift) {
        return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f;
    };
    const Vector4f want{ch(0), ch(8), ch(16), ch(24)};
    for (const auto* list : {&overlay.Occluded(), &overlay.Always()})
        for (const renderer::OverlayVertex& v : *list)
            if (std::abs(v.color.x - want.x) <= 0.01f && std::abs(v.color.y - want.y) <= 0.01f &&
                std::abs(v.color.z - want.z) <= 0.01f)
                return true;
    return false;
}

/// Every node Rest but @p focus, which is Focus. The tier is an INPUT to the
/// shape builder — the emphasis chokepoint computes it once a frame — so a gate
/// that wants a focused rig says so here rather than through the selection.
std::vector<edit::NodeShapeFrame> Tiered(const wem::NodeTree& tree, u32 focus) {
    std::vector<edit::NodeShapeFrame> frames = Frames(tree);
    for (edit::NodeShapeFrame& frame : frames)
        frame.emphasis = edit::NodeEmphasis::Rest;
    frames[focus].emphasis = edit::NodeEmphasis::Focus;
    return frames;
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

TEST_CASE("a segment is its parent's body when it is the parent's one limb") {
    // A -> B -> {C -> {E, ref}, D}: B branches, C carries one bone and an
    // attachment point, D and E end.
    wem::NodeTree tree;
    tree.nodes.push_back(MakeNode("A", wem::kInvalidNode, wem::NodeKind::Bone)); // 0
    tree.nodes.push_back(MakeNode("B", 0, wem::NodeKind::Bone));                  // 1
    tree.nodes.push_back(MakeNode("C", 1, wem::NodeKind::Bone));                  // 2
    tree.nodes.push_back(MakeNode("D", 1, wem::NodeKind::Bone));                  // 3
    tree.nodes.push_back(MakeNode("E", 2, wem::NodeKind::Bone));                  // 4
    tree.nodes.push_back(MakeNode("ref", 2, wem::NodeKind::Attachment));          // 5

    const auto is = [](edit::NodeSegment s, u32 owner, bool body) {
        return s.owner == owner && s.body == body;
    };
    CHECK(is(edit::SegmentOf(tree, 0), wem::kInvalidNode, false)); // a root has none
    // A's one limb is B, so A -> B is A's body: 3ds Max's bone, pointing at
    // its child — selecting A lights it, selecting B does not.
    CHECK(is(edit::SegmentOf(tree, 1), 0, true));
    // B branches, so its children own their segments in. C has a body of its
    // own out to E — the attachment rides C and is no second way to point —
    // so the one in is a plain link: no bone is ever two bodies.
    CHECK(edit::BodyChildOf(tree, 2) == 4u);
    CHECK(is(edit::SegmentOf(tree, 2), 2, false));
    CHECK(is(edit::SegmentOf(tree, 4), 2, true));
    // D ends: the segment in is the only length it has, and it is D's.
    CHECK(is(edit::SegmentOf(tree, 3), 3, true));
    // An attachment's link is its own, never a body.
    CHECK(is(edit::SegmentOf(tree, 5), 5, false));
    CHECK(edit::BodyChildOf(tree, 1) == wem::kInvalidNode);
    CHECK(edit::BodyChildOf(tree, 5) == wem::kInvalidNode);
}

TEST_CASE("a selected bone lights the body out to its child, not the one in") {
    // root -> bone -> helper, stacked up Z: the root's body is 0..10 and the
    // bone's is 10..20. The fin's ring sits a fifth of the way along each, so
    // the ink at z = 2 is the root's and the ink at z = 12 is the bone's.
    const wem::NodeTree tree = BuildTree();
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {0, 1, 2});
    frames[2].frame = Matrix44f::translation(Vector3f{0, 0, 20});
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Occlude; // no ghost: one ink per line
    view.solidBones = false;
    const auto inkAt = [](const renderer::SceneOverlay& overlay, f32 z, u32 rgba) {
        const auto ch = [rgba](i32 shift) {
            return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f;
        };
        usize seen = 0;
        for (const renderer::OverlayVertex& v : overlay.Occluded()) {
            if (std::abs(v.position.z - z) > kEps)
                continue;
            ++seen;
            if (std::abs(v.color.x - ch(0)) > 0.01f || std::abs(v.color.y - ch(8)) > 0.01f ||
                std::abs(v.color.z - ch(16)) > 0.01f)
                return false;
        }
        return seen > 0;
    };
    const u32 chosen =
        edit::NodeStateColorRgba(tree.nodes[1], edit::NodeEmphasis::Near, true, false);
    const u32 boneInk = edit::NodeStateColorRgba(tree.nodes[1], edit::NodeEmphasis::Near);

    edit::NodeSelection selection;
    selection.Set(1);
    renderer::SceneOverlay bone;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, bone);
    CHECK(inkAt(bone, 12.0f, chosen));
    CHECK(inkAt(bone, 2.0f, boneInk));

    selection.Set(0);
    renderer::SceneOverlay root;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, root);
    CHECK(inkAt(root, 2.0f, chosen));
    CHECK(inkAt(root, 12.0f, boneInk));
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

TEST_CASE("a collision box is drawn around the pivot, a sphere where its centre is") {
    // The bone really stands ten up, so the collider's rest and its frame
    // agree — the two readings of a sphere's centre then land apart.
    wem::NodeTree tree = BuildTree();
    tree.nodes[1].local.translation = Vector3f{0, 0, 10};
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
    // A sphere's centre is a MODEL-space point with no tie to the pivot —
    // arthas2's chest sphere is 65 units off its node, and it is the centre,
    // not the pivot, that the game and the renderer's Collision Markers use.
    sphere.shape.sphere.center = Vector3f{0, 5, 10};
    const auto around = [](const std::vector<Vector3f>& points, const Vector3f& centre) {
        for (const Vector3f& p : points)
            if (std::abs((p - centre).length() - 5.0f) > 1e-2f)
                return false;
        return !points.empty();
    };
    {
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay);
        const std::vector<Vector3f> points = Points(overlay);
        CHECK(around(points, Vector3f{0, 5, 10}));
        CHECK_FALSE(around(points, Vector3f{0, 0, 10})); // not at the pivot
    }
    {
        // Where the node goes, the sphere goes: a frame five higher than the
        // rest carries the centre five higher.
        std::vector<edit::NodeShapeFrame> frames = Only(tree, {3});
        frames[3].frame = Matrix44f::translation(Vector3f{0, 0, 15});
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);
        CHECK(around(Points(overlay), Vector3f{0, 5, 15}));
    }
}

TEST_CASE("a collision cylinder runs between its two end centres, around the pivot") {
    // MDX gives a cylinder two vertices — the centres of its ends, corners
    // around the pivot like a box's — and a radius. That is where the Collision
    // Markers draw it; `height` is a capsule's, and no importer fills it here.
    wem::NodeTree tree = BuildTree();
    tree.nodes[1].local.translation = Vector3f{0, 0, 10};
    auto& shape = std::get<wem::CollisionPayload>(tree.nodes[3].payload).shape;
    shape.kind = wem::CollisionShapeKind::Cylinder;
    shape.box.minimum = Vector3f{0, 0, -2};
    shape.box.maximum = Vector3f{0, 0, 6};
    shape.sphere.radius = 3.0f;
    shape.height = 50.0f;

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    {
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay);
        const std::vector<Vector3f> points = Points(overlay);
        CHECK(RadiusAtZ(points, 8.0f) == Catch::Approx(3.0f));
        CHECK(RadiusAtZ(points, 16.0f) == Catch::Approx(3.0f));
        for (const Vector3f& p : points) {
            CHECK(p.z > 8.0f - kEps);
            CHECK(p.z < 16.0f + kEps);
        }
    }
    {
        // Its axis is whatever the two centres say, not the node's Z.
        shape.box.minimum = Vector3f{0, 0, 0};
        shape.box.maximum = Vector3f{4, 0, 0};
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay);
        const std::vector<Vector3f> points = Points(overlay);
        REQUIRE_FALSE(points.empty());
        for (const Vector3f& p : points) {
            CHECK(std::sqrt(p.y * p.y + (p.z - 10.0f) * (p.z - 10.0f)) == Catch::Approx(3.0f));
            CHECK(p.x > -kEps);
            CHECK(p.x < 4.0f + kEps);
        }
    }
}

TEST_CASE("a StarCraft II hit test is its record's size, stretched by its bone's scale") {
    // Half the shipped hit tests ride a bone whose bind scales them unevenly,
    // and the frame also carries the render's own scale: a floor taken in
    // render units but spent in the record's drew every small one ten times
    // its size (storm_hero_azmodan_base, a 0.2 sphere on a 1.3 x 2.3 x 4.7 bone).
    wem::NodeTree tree = BuildTree();
    auto& shape = std::get<wem::CollisionPayload>(tree.nodes[3].payload).shape;
    shape.hitTest = wem::Sc2HitTest::Fuzzy;
    shape.sc2.emplace();
    shape.sc2->shapeType = wem::native::M3HitTestShapeType::Sphere;
    shape.sc2->transform = Matrix44f::identity();
    shape.sc2->sizeX = 0.2f;

    std::vector<edit::NodeShapeFrame> frames = Only(tree, {3}, 20.0f);
    frames[3].frame = Matrix44f::scaling(Vector3f{200, 100, 400}) * Matrix44f::translation(Vector3f{0, 0, 10});
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);
    const std::vector<Vector3f> points = Points(overlay);
    REQUIRE_FALSE(points.empty());
    Vector3f reach{0, 0, 0};
    for (const Vector3f& p : points)
        reach = Vector3f{std::max(reach.x, std::abs(p.x)), std::max(reach.y, std::abs(p.y)),
                         std::max(reach.z, std::abs(p.z - 10.0f))};
    CHECK(reach.x == Catch::Approx(40.0f).margin(0.5f));
    CHECK(reach.y == Catch::Approx(20.0f).margin(0.5f));
    CHECK(reach.z == Catch::Approx(80.0f).margin(0.5f));
}

TEST_CASE("a collision box with no size yet is still something to click") {
    // A freshly created collider is a zero box; twelve lines on one point would
    // be nothing at all on screen.
    const wem::NodeTree tree = BuildTree();
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay,
                          &edges);
    const std::vector<Vector3f> points = Points(overlay);
    REQUIRE_FALSE(points.empty());
    f32 reach = 0.0f;
    for (const Vector3f& p : points)
        reach = std::max(reach, (p - Vector3f{0, 0, 10}).length());
    CHECK(reach > 0.1f);
    CHECK(reach < 1.0f);
    CHECK_FALSE(edges.empty());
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

// ---- G-R3: the depth mode is what decides which list a line lands in -------

TEST_CASE("the depth mode is what decides which list a line lands in") {
    // EDIT_MODE_READABILITY_DESIGN.md §2. Three modes over three lists, and the
    // geometry is identical in all of them: depth is a state question, not a
    // different picture.
    const wem::NodeTree tree = BuildTree();
    edit::NodeSelection selection;
    edit::NodeViewOptions view;

    // Occlude, with nothing selected: every node is Near, none is Focus, so
    // nothing earns a ghost and this is the plain depth-tested picture.
    view.depth = edit::SkeletonDepth::Occlude;
    renderer::SceneOverlay tested;
    edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, tested);
    CHECK_FALSE(tested.Occluded().empty());
    CHECK(tested.Behind().empty());
    CHECK(tested.Always().empty());

    view.depth = edit::SkeletonDepth::Always;
    renderer::SceneOverlay over;
    edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, over);
    CHECK(over.Occluded().empty());
    CHECK(over.Behind().empty()); // nothing is hidden, so nothing is ghosted
    CHECK_FALSE(over.Always().empty());
    CHECK(over.Always().size() == tested.Occluded().size());
}

TEST_CASE("ghost draws the hidden half of a line, dimmer, and only for the near rig") {
    wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Ghost;

    // Every node Near (nothing selected): the whole rig is ghosted, and every
    // solid line has exactly one faint twin.
    edit::NodeSelection none;
    renderer::SceneOverlay all;
    edit::BuildNodeShapes(tree, Frames(tree), none, wem::kInvalidNode, view, all);
    CHECK_FALSE(all.Occluded().empty());
    CHECK(all.Behind().size() == all.Occluded().size());
    CHECK(all.Always().empty());

    // The ghost is DIMMER than the line it doubles, or it would read as the
    // rig being in front of the mesh rather than behind it.
    REQUIRE_FALSE(all.Behind().empty());
    const Vector4f solid = all.Occluded()[0].color;
    const Vector4f faint = all.Behind()[0].color;
    CHECK(faint.x < solid.x);
    CHECK(faint.y < solid.y);
    CHECK(faint.z < solid.z);

    // With a focus, Rest is NOT ghosted: doubling a whole rig is twice the
    // lines for a picture that was already too busy, which is the failure the
    // design's own review caught (§2).
    //
    // The TIER is an input here, not something this function works out: the
    // emphasis chokepoint fills it once per frame (`node_emphasis.h`) and
    // everything downstream reads it, so a gate that passed a selection and
    // expected a tier would be testing the wrong layer.
    renderer::SceneOverlay some;
    edit::BuildNodeShapes(tree, Tiered(tree, 2), none, wem::kInvalidNode, view, some);
    CHECK_FALSE(some.Behind().empty());
    CHECK(some.Behind().size() < some.Occluded().size());
}

TEST_CASE("occlude still ghosts the selection, so it is never invisible") {
    // §2: the one thing the plain depth test gets wrong is losing the node the
    // user is actually working on inside the mesh it drives.
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Occlude;
    edit::NodeSelection none;

    // Nothing focused: the plain depth test, nothing drawn through the mesh.
    renderer::SceneOverlay quiet;
    edit::BuildNodeShapes(tree, Frames(tree), none, wem::kInvalidNode, view, quiet);
    CHECK(quiet.Behind().empty());

    renderer::SceneOverlay lit;
    edit::BuildNodeShapes(tree, Tiered(tree, 2), none, wem::kInvalidNode, view, lit);
    CHECK_FALSE(lit.Behind().empty());
    // The focused node ALONE, though — not its neighbourhood, which Ghost adds.
    CHECK(lit.Behind().size() < lit.Occluded().size());

    // And under Ghost the same tree ghosts strictly more, which is the whole
    // difference between the two modes.
    view.depth = edit::SkeletonDepth::Ghost;
    renderer::SceneOverlay ghosted;
    edit::BuildNodeShapes(tree, Tiered(tree, 2), none, wem::kInvalidNode, view, ghosted);
    CHECK(ghosted.Behind().size() >= lit.Behind().size());
}

TEST_CASE("selection and hover take the node's whole colour") {
    // State REPLACES the kind's hue. R1 tried it the other way round — keep the
    // hue, add a magenta ring around the marker — and it lost on a real rig: a
    // dozen selected nodes read as a dozen circles attached to nothing, and
    // every selected node was still drawn in the colour of not being selected.
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    const wem::Node& helper = tree.nodes[2];
    const u32 chosen = edit::NodeStateColorRgba(helper, edit::NodeEmphasis::Focus, true, false);
    const u32 pointed = edit::NodeStateColorRgba(helper, edit::NodeEmphasis::Focus, false, true);

    edit::NodeSelection selection;
    renderer::SceneOverlay plain;
    edit::BuildNodeShapes(tree, Only(tree, {2}), selection, wem::kInvalidNode, view, plain);
    CHECK(AllColored(plain, edit::NodeKindColorRgba(helper)));

    // The WHOLE body, not part of it: nothing of the node is left in the hue
    // that means "not chosen".
    selection.Set(2);
    renderer::SceneOverlay lit;
    edit::BuildNodeShapes(tree, Only(tree, {2}), selection, wem::kInvalidNode, view, lit);
    CHECK(AllColored(lit, chosen));
    CHECK_FALSE(HasColor(lit, edit::NodeKindColorRgba(helper)));

    // The same for the node under the pointer, and it is its own colour: what
    // is about to be clicked and what already was are different answers.
    renderer::SceneOverlay under;
    edit::BuildNodeShapes(tree, Only(tree, {2}), edit::NodeSelection{}, 2, view, under);
    CHECK(AllColored(under, pointed));
    CHECK(chosen != pointed);

    // And both at once is a third colour rather than whichever was asked last.
    const u32 both = edit::NodeStateColorRgba(helper, edit::NodeEmphasis::Focus, true, true);
    CHECK(both != chosen);
    CHECK(both != pointed);
}

TEST_CASE("a light's beacon is in the scene, under the depth test like a body") {
    // G-R3 extended, EDIT_MODE_READABILITY_DESIGN.md §8.1. A light's marker is
    // a screen symbol drawn over the model whatever stands in front of it; the
    // beacon is scene geometry, so it lands in the depth lists as a collider
    // does — and in the picker's edges, so it is something to click as well.
    const wem::NodeTree tree = BuildTree();
    edit::NodeSelection none;
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Occlude;
    renderer::SceneOverlay tested;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, Only(tree, {4}), none, wem::kInvalidNode, view, tested, &edges);
    CHECK_FALSE(tested.Occluded().empty());
    CHECK(tested.Always().empty());
    CHECK_FALSE(edges.empty());
    for (const edit::NodeBodyEdge& edge : edges)
        CHECK(edge.node == 4u);
    // Small: a beacon is an anchor under the symbol, not a second body.
    for (const Vector3f& p : Points(tested))
        CHECK((p - Vector3f{0, 0, 10}).length() <= 0.26f);

    // And under X-Ray it goes where everything else goes.
    view.depth = edit::SkeletonDepth::Always;
    renderer::SceneOverlay over;
    edit::BuildNodeShapes(tree, Only(tree, {4}), none, wem::kInvalidNode, view, over);
    CHECK(over.Occluded().empty());
    CHECK_FALSE(over.Always().empty());
}

TEST_CASE("a marked node is drawn at weight, in its state colour and no other") {
    // R9, EDIT_MODE_READABILITY_DESIGN.md §7 as the picture settled §1: the
    // node the user chose wears the state's colour at a weight the eye finds
    // first. Not a core in the kind's hue inside an outline in another — that
    // is the ring that was tried and taken back.
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {3});
    for (edit::NodeShapeFrame& frame : frames)
        frame.pixel = 0.01f;
    edit::CameraShapeContext cameras;
    cameras.eye = Vector3f{0, -100, 10};

    // Not chosen: one hardware pixel, as before.
    edit::NodeSelection selection;
    renderer::SceneOverlay plain;
    std::vector<edit::NodeBodyEdge> plainEdges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, plain, &plainEdges,
                          cameras);
    CHECK_FALSE(plain.Occluded().empty());
    CHECK(plain.Strokes(renderer::OverlayDepth::Front).empty());
    for (const edit::NodeBodyEdge& edge : plainEdges)
        CHECK(edge.halfWidthPx == 0.0f);

    // Chosen: every solid line is a stroke — two triangles a segment — and
    // every one of them is the selected colour.
    selection.Set(3);
    renderer::SceneOverlay lit;
    std::vector<edit::NodeBodyEdge> litEdges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, lit, &litEdges, cameras);
    const std::vector<renderer::OverlayVertex>& strokes = lit.Strokes(renderer::OverlayDepth::Front);
    REQUIRE_FALSE(strokes.empty());
    CHECK(strokes.size() % 6 == 0);
    // A hardware line under each stroke, so a body that runs far past its node
    // still shows where the stroke thins below a pixel; in the same colour.
    CHECK(lit.Occluded().size() >= strokes.size() / 3);
    const u32 chosen =
        edit::NodeStateColorRgba(tree.nodes[3], edit::NodeEmphasis::Near, true, false);
    const auto ch = [chosen](i32 shift) {
        return static_cast<f32>((chosen >> shift) & 0xFFu) / 255.0f;
    };
    for (const auto* list : {&strokes, &lit.Occluded()})
        for (const renderer::OverlayVertex& v : *list) {
            CHECK(std::abs(v.color.x - ch(0)) < 0.01f);
            CHECK(std::abs(v.color.y - ch(8)) < 0.01f);
            CHECK(std::abs(v.color.z - ch(16)) < 0.01f);
        }
    // As wide as it says, in the frame's own pixels: the first triangle's two
    // corners at one end are the width apart.
    CHECK((strokes[1].position - strokes[0].position).length() ==
          Catch::Approx(edit::kMarkedStrokePixels * 0.01f).epsilon(1e-3));
    // And the picker is told, so the drawn width is the clickable one.
    REQUIRE_FALSE(litEdges.empty());
    for (const edit::NodeBodyEdge& edge : litEdges)
        CHECK(edge.halfWidthPx == edit::kMarkedStrokePixels * 0.5f);

    // A caller with no eye to turn a stroke to gets the lines it always did.
    renderer::SceneOverlay blind;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, blind);
    CHECK(blind.Strokes(renderer::OverlayDepth::Front).empty());
    CHECK_FALSE(blind.Occluded().empty());
}

TEST_CASE("a hidden node is dimmed rather than dropped") {
    wem::NodeTree tree = BuildTree();
    const u32 lit = edit::NodeStateColorRgba(tree.nodes[2], edit::NodeEmphasis::Near);
    tree.nodes[2].flags |= wem::NodeFlags::Hidden;
    const u32 dim = edit::NodeStateColorRgba(tree.nodes[2], edit::NodeEmphasis::Near);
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

TEST_CASE("a frozen node is grey whatever else it is") {
    // EDIT_MODE_WHEEL_PLAN.md §3.2: a frozen node is still drawn — that is the
    // whole difference from a hidden one — and it must stop reading as
    // something to aim at, or freezing a rig to get it out of the way leaves it
    // looking exactly as clickable as before.
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {2});
    frames[2].frozen = true;

    edit::NodeSelection selection;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);
    const u32 grey =
        edit::NodeStateColorRgba(tree.nodes[2], edit::NodeEmphasis::Near, false, false,
                                 /*frozen=*/true);
    CHECK_FALSE(overlay.Empty());
    CHECK(AllColored(overlay, grey));
    CHECK(grey != edit::NodeKindColorRgba(tree.nodes[2]));

    // Grey whatever TIER it lands in, too: a frozen node reached from the
    // selection would otherwise brighten, and "out of the way" would depend on
    // what else was clicked.
    for (const edit::NodeEmphasis tier :
         {edit::NodeEmphasis::Rest, edit::NodeEmphasis::Near, edit::NodeEmphasis::Focus})
        CHECK(edit::NodeStateColorRgba(tree.nodes[2], tier, false, false, true) == grey);

    // And frozen beats REST, which now also dims toward grey: the two used to
    // be twelve points apart and the user could not tell "frozen" from "some
    // way from the selection" (§1's revision).
    CHECK(grey != edit::NodeStateColorRgba(tree.nodes[2], edit::NodeEmphasis::Rest));

    selection.Set(2);
    renderer::SceneOverlay lit;
    edit::BuildNodeShapes(tree, frames, selection, 2, view, lit);
    CHECK(AllColored(lit, grey));

    // And the link INTO a frozen node is grey with it: a bone drawn grey on a
    // lit stick is a bone that still looks half live.
    std::vector<edit::NodeShapeFrame> chain = Only(tree, {1, 2});
    chain[2].frozen = true;
    renderer::SceneOverlay linked;
    edit::NodeSelection none;
    edit::BuildNodeShapes(tree, chain, none, wem::kInvalidNode, view, linked);
    CHECK_FALSE(linked.Empty());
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

namespace {

/// The shared tree plus one node of @p kind riding the bone, at slot 5, and
/// frames with only that node visible at the bone's height.
std::vector<edit::NodeShapeFrame> WithOne(wem::NodeTree& tree, wem::NodeKind kind) {
    tree.nodes.push_back(MakeNode("extra", 1, kind));
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {5});
    frames[5].frame = Matrix44f::translation(Vector3f{0, 0, 10});
    return frames;
}

} // namespace

TEST_CASE("a PRE2 is the area it emits from, and the way it fires") {
    wem::NodeTree tree = BuildTree();
    const std::vector<edit::NodeShapeFrame> frames =
        WithOne(tree, wem::NodeKind::Wc3ParticleEmitter2);
    auto& pe = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[5].payload);
    pe.width = 4.0f;
    pe.length = 6.0f;

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);
    const std::vector<Vector3f> points = Points(overlay);

    // The renderer samples ±width/2 by ±length/2 in a frame turned 90° about Z,
    // which puts LENGTH on the node's X and WIDTH on its Y. Swapping them is
    // the mistake this is here for: the picture would be the right size and
    // the wrong way round.
    for (i32 i = 0; i < 4; ++i)
        CHECK(HasPoint(points, Vector3f{(i & 1) ? 3.0f : -3.0f, (i & 2) ? 2.0f : -2.0f, 10.0f}));
    CHECK_FALSE(HasPoint(points, Vector3f{2.0f, 3.0f, 10.0f}));
    // The normal leaves the node along +Z, two marker units long.
    CHECK(HasPoint(points, Vector3f{0.0f, 0.0f, 12.0f}));

    // A line emitter's area with one side at zero is a line, not a rectangle
    // folded flat on itself.
    pe.width = 0.0f;
    renderer::SceneOverlay line;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, line);
    const std::vector<Vector3f> linePoints = Points(line);
    CHECK(HasPoint(linePoints, Vector3f{-3.0f, 0.0f, 10.0f}));
    CHECK(HasPoint(linePoints, Vector3f{3.0f, 0.0f, 10.0f}));
    CHECK(linePoints.size() < points.size());
}

TEST_CASE("a ribbon is its span through the node") {
    wem::NodeTree tree = BuildTree();
    const std::vector<edit::NodeShapeFrame> frames = WithOne(tree, wem::NodeKind::Wc3RibbonEmitter);
    auto& ribbon = std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[5].payload);
    ribbon.heightAbove = 5.0f;
    ribbon.heightBelow = 2.0f;

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);
    const std::vector<Vector3f> points = Points(overlay);
    // `heightAbove` toward +Y, `heightBelow` toward -Y, along the edge the
    // renderer sweeps — the two are not the same number, so a span drawn the
    // wrong way round fails here, and so does one across the ribbon on X.
    CHECK(HasPoint(points, Vector3f{0.0f, 5.0f, 10.0f}));
    CHECK(HasPoint(points, Vector3f{0.0f, -2.0f, 10.0f}));
    CHECK_FALSE(HasPoint(points, Vector3f{0.0f, -5.0f, 10.0f}));
    CHECK_FALSE(HasPoint(points, Vector3f{5.0f, 0.0f, 10.0f}));

    // Both heights at zero leave the node itself, not nothing.
    ribbon.heightAbove = 0.0f;
    ribbon.heightBelow = 0.0f;
    renderer::SceneOverlay empty;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, empty);
    CHECK_FALSE(Points(empty).empty());
}

TEST_CASE("every body but a bone's is its own hit area, line for line") {
    wem::NodeTree tree = BuildTree();
    auto& box = std::get<wem::CollisionPayload>(tree.nodes[3].payload);
    box.shape.kind = wem::CollisionShapeKind::Box;
    box.shape.box.minimum = Vector3f{-2, -3, -4};
    box.shape.box.maximum = Vector3f{2, 3, 4};

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    {
        // The collider alone: every line it draws comes back, tagged with it,
        // at the same two ends.
        renderer::SceneOverlay overlay;
        std::vector<edit::NodeBodyEdge> edges;
        edit::BuildNodeShapes(tree, Only(tree, {3}), selection, wem::kInvalidNode, view, overlay,
                              &edges);
        REQUIRE(edges.size() == 12);
        const std::vector<Vector3f> points = Points(overlay);
        for (const edit::NodeBodyEdge& edge : edges) {
            CHECK(edge.node == 3);
            CHECK(HasPoint(points, edge.a));
            CHECK(HasPoint(points, edge.b));
        }
    }
    {
        // A bone's fin is left to the link test, which already covers it at the
        // width it is drawn — so a rig of bones hands the picker nothing extra.
        renderer::SceneOverlay overlay;
        std::vector<edit::NodeBodyEdge> edges;
        edit::BuildNodeShapes(tree, Only(tree, {0, 1}), selection, wem::kInvalidNode, view,
                              overlay, &edges);
        CHECK_FALSE(Points(overlay).empty());
        CHECK(edges.empty());
    }
    {
        // And asking for nothing costs nothing: the default draws the same
        // picture with no copy made.
        renderer::SceneOverlay with;
        renderer::SceneOverlay without;
        std::vector<edit::NodeBodyEdge> edges;
        edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, with, &edges);
        edit::BuildNodeShapes(tree, Frames(tree), selection, wem::kInvalidNode, view, without);
        CHECK(Points(with).size() == Points(without).size());
        CHECK_FALSE(edges.empty());
    }
}

namespace {

/// The shared tree plus a camera at slot 5, a root standing at @p eye, and
/// frames with only the camera visible, placed through @p docToRender.
std::vector<edit::NodeShapeFrame> WithCamera(wem::NodeTree& tree, const Vector3f& eye,
                                             const Matrix44f& docToRender, f32 unit = 1.0f) {
    tree.nodes.push_back(MakeNode("camera", wem::kInvalidNode, wem::NodeKind::Camera));
    tree.nodes[5].local.translation = eye;
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {5}, unit);
    frames[5].frame = Matrix44f::translation(eye) * docToRender;
    return frames;
}

/// Every corner of the frustum's far rectangle is in @p points: centred on
/// @p centre, @p side and @p high out from it along the camera's right and up.
bool HasRectangle(const std::vector<Vector3f>& points, const Vector3f& centre, const Vector3f& side,
                  const Vector3f& high) {
    for (const f32 a : {-1.0f, 1.0f})
        for (const f32 b : {-1.0f, 1.0f})
            if (!HasPoint(points, centre + side * a + high * b, 1e-2f))
                return false;
    return true;
}

} // namespace

TEST_CASE("each format aims its cameras its own way") {
    // Warcraft III and WoW aim at a target and measure the angle across the
    // diagonal; an M3 camera bone looks down its -Z with the file's +Y up
    // (WEM's -X, through the import's quarter turn), a glTF camera down WEM's
    // -X, and both of those measure it vertically, M3's where its record says.
    for (const wem::ProfileId id : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged,
                                    wem::ProfileId::Wow}) {
        const edit::CameraConvention c = edit::CameraConventionOf(id);
        CHECK(c.aimsAtTarget);
        CHECK(c.diagonalFov);
    }
    for (const wem::ProfileId id : {wem::ProfileId::Sc2, wem::ProfileId::Heroes}) {
        const edit::CameraConvention c = edit::CameraConventionOf(id);
        CHECK_FALSE(c.aimsAtTarget);
        CHECK_FALSE(c.diagonalFov);
        CHECK(c.fovByRecord);
        CHECK(c.forward.z == -1.0f);
        CHECK(c.up.x == -1.0f);
    }
    const edit::CameraConvention gltf = edit::CameraConventionOf(wem::ProfileId::Generic);
    CHECK_FALSE(gltf.aimsAtTarget);
    CHECK(gltf.forward.x == -1.0f);
    CHECK(gltf.up.z == 1.0f);
}

TEST_CASE("a Warcraft III camera's frustum frames what it looks at") {
    // Fifty units back from the target, looking along +Y. The rectangle at the
    // target is what the viewer shows through this camera at that depth: the
    // diagonal angle scaled to a vertical one (the angle, not its tangent, as
    // `perspective_diag_sgcompat` reads it), and the viewport's aspect across.
    wem::NodeTree tree = BuildTree();
    const Vector3f eye{0, -50, 10};
    const std::vector<edit::NodeShapeFrame> frames = WithCamera(tree, eye, Matrix44f::identity());
    auto& camera = std::get<wem::CameraPayload>(tree.nodes[5].payload);
    camera.fov = 1.0f;
    camera.target = Vector3f{0, 0, 10};

    edit::CameraShapeContext context;
    context.aspect = 2.0f;
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, nullptr,
                          context);
    const std::vector<Vector3f> points = Points(overlay);

    const f32 halfHigh = std::tan(0.5f * 1.0f / std::sqrt(5.0f));
    CHECK(HasRectangle(points, Vector3f{0, 0, 10}, Vector3f{halfHigh * 2.0f * 50.0f, 0, 0},
                       Vector3f{0, 0, halfHigh * 50.0f}));
    // Up is the world's, as the viewer's own camera has it, so the rectangle
    // stands level and wide rather than tall.
    CHECK_FALSE(HasRectangle(points, Vector3f{0, 0, 10}, Vector3f{halfHigh * 50.0f, 0, 0},
                             Vector3f{0, 0, halfHigh * 2.0f * 50.0f}));
    // The line of sight reaches the target itself.
    CHECK(HasPoint(points, eye));
    CHECK(HasPoint(points, Vector3f{0, 0, 10}));
}

TEST_CASE("a camera's target is a model-space point") {
    // The document is scaled and moved on its way to the screen, as a model is
    // by its actor: the target goes through the same map the camera does.
    wem::NodeTree tree = BuildTree();
    const Matrix44f docToRender =
        Matrix44f::scaling(Vector3f{2, 2, 2}) * Matrix44f::translation(Vector3f{40, 0, 0});
    const std::vector<edit::NodeShapeFrame> frames =
        WithCamera(tree, Vector3f{0, -50, 10}, docToRender);
    auto& camera = std::get<wem::CameraPayload>(tree.nodes[5].payload);
    camera.fov = 1.0f;
    camera.target = Vector3f{0, 0, 10};

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay);
    const std::vector<Vector3f> points = Points(overlay);
    CHECK(HasPoint(points, Vector3f{40, -100, 20})); // the eye
    CHECK(HasPoint(points, Vector3f{40, 0, 20}));    // the target, mapped
    CHECK_FALSE(HasPoint(points, Vector3f{0, 0, 10}));
}

TEST_CASE("an M3 or glTF camera looks down its node's own axis") {
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    edit::CameraShapeContext context;
    context.aspect = 1.5f;
    // No target to reach, so the frustum runs four camera units out, and the
    // angle is vertical, as CAM_ and glTF give it.
    const f32 unit = 1.0f;
    const f32 depth = unit * 1.8f * 4.0f;
    const f32 halfHigh = std::tan(0.5f);

    SECTION("M3: -Z, with the file's +Y up, WEM's -X") {
        // A camera bone turned so its -Z is the world's +Y and its -X (the
        // file's +Y, through the import's quarter turn) the world's +Z: the
        // frustum follows the bone, not the world.
        wem::NodeTree tree = BuildTree();
        std::vector<edit::NodeShapeFrame> frames =
            WithCamera(tree, Vector3f{0, 0, 10}, Matrix44f::identity(), unit);
        Matrix44f turned = Matrix44f::identity();
        const Vector3f rows[3] = {{0, 0, -1}, {1, 0, 0}, {0, -1, 0}};
        for (i32 r = 0; r < 3; ++r)
            for (i32 c = 0; c < 3; ++c)
                turned.data[r][c] = rows[r].data[c];
        frames[5].frame = turned * Matrix44f::translation(Vector3f{0, 0, 10});
        auto& camera = std::get<wem::CameraPayload>(tree.nodes[5].payload);
        camera.fov = 1.0f;
        context.convention = edit::CameraConventionOf(wem::ProfileId::Sc2);

        // Vertical where the record says so.
        camera.sc2 = wem::native::M3Camera{};
        camera.sc2->useVerticalFOV = 1;
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, nullptr,
                              context);
        CHECK(HasRectangle(Points(overlay), Vector3f{0, depth, 10},
                           Vector3f{halfHigh * 1.5f * depth, 0, 0},
                           Vector3f{0, 0, halfHigh * depth}));
        // Across the frame where it does not, as the game reads it.
        camera.sc2->useVerticalFOV = 0;
        renderer::SceneOverlay across;
        edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, across, nullptr,
                              context);
        CHECK(HasRectangle(Points(across), Vector3f{0, depth, 10}, Vector3f{halfHigh * depth, 0, 0},
                           Vector3f{0, 0, halfHigh / 1.5f * depth}));
    }
    SECTION("glTF: WEM's -X, with +Z up") {
        wem::NodeTree tree = BuildTree();
        const std::vector<edit::NodeShapeFrame> frames =
            WithCamera(tree, Vector3f{0, 0, 10}, Matrix44f::identity(), unit);
        std::get<wem::CameraPayload>(tree.nodes[5].payload).fov = 1.0f;
        context.convention = edit::CameraConventionOf(wem::ProfileId::Generic);

        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, nullptr,
                              context);
        CHECK(HasRectangle(Points(overlay), Vector3f{-depth, 0, 10},
                           Vector3f{0, halfHigh * 1.5f * depth, 0},
                           Vector3f{0, 0, halfHigh * depth}));
    }
}

TEST_CASE("a camera is clicked by its body, never by its frustum") {
    wem::NodeTree tree = BuildTree();
    const Vector3f eye{0, -50, 10};
    const std::vector<edit::NodeShapeFrame> frames = WithCamera(tree, eye, Matrix44f::identity());
    auto& camera = std::get<wem::CameraPayload>(tree.nodes[5].payload);
    camera.fov = 1.0f;
    camera.target = Vector3f{0, 0, 10};
    const Vector3f forward{0, 1, 0};
    const Vector3f up{0, 0, 1};

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, &edges);
    REQUIRE_FALSE(edges.empty());

    f32 reach = 0.0f;
    f32 top = -1e9f;
    f32 bottom = 1e9f;
    for (const edit::NodeBodyEdge& edge : edges) {
        CHECK(edge.node == 5);
        for (const Vector3f& p : {edge.a, edge.b}) {
            // Behind the eye: the lens ends where the view begins.
            CHECK((p - eye).dot(forward) < kEps);
            reach = std::max(reach, (p - eye).length());
            top = std::max(top, (p - eye).dot(up));
            bottom = std::min(bottom, (p - eye).dot(up));
        }
    }
    // A camera a few marker units long, and nowhere near the target fifty
    // units out, where the frustum ends.
    CHECK(reach > 3.0f);
    CHECK(reach < 5.0f);
    // The reels are on top, which is what says which way is up.
    CHECK(top > -bottom * 1.5f);
    // The frustum is drawn all the same: the overlay reaches the target.
    CHECK(HasPoint(Points(overlay), Vector3f{0, 0, 10}));

    // And the body is a marker size, where the frustum is the camera's.
    std::vector<edit::NodeShapeFrame> twice = frames;
    twice[5].unit = 2.0f;
    renderer::SceneOverlay scaled;
    std::vector<edit::NodeBodyEdge> scaledEdges;
    edit::BuildNodeShapes(tree, twice, selection, wem::kInvalidNode, view, scaled, &scaledEdges);
    f32 scaledReach = 0.0f;
    for (const edit::NodeBodyEdge& edge : scaledEdges)
        for (const Vector3f& p : {edge.a, edge.b})
            scaledReach = std::max(scaledReach, (p - eye).length());
    CHECK(scaledReach == Catch::Approx(reach * 2.0f).margin(1e-3f));
    CHECK(HasPoint(Points(scaled), Vector3f{0, 0, 10}));
}

namespace {

/// How far the overlay's vertices of exactly @p rgba stand from @p from: the
/// nearest and the farthest, or {-1, -1} where it holds none.
std::pair<f32, f32> ReachOf(const renderer::SceneOverlay& overlay, u32 rgba, const Vector3f& from) {
    const auto ch = [rgba](i32 shift) {
        return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f;
    };
    const Vector4f want{ch(0), ch(8), ch(16), ch(24)};
    f32 nearest = -1.0f;
    f32 farthest = -1.0f;
    for (const auto* list : {&overlay.Occluded(), &overlay.Always()})
        for (const renderer::OverlayVertex& v : *list) {
            if (std::abs(v.color.x - want.x) > 0.01f || std::abs(v.color.y - want.y) > 0.01f ||
                std::abs(v.color.z - want.z) > 0.01f)
                continue;
            const f32 d = (v.position - from).length();
            nearest = nearest < 0.0f ? d : std::min(nearest, d);
            farthest = std::max(farthest, d);
        }
    return {nearest, farthest};
}

} // namespace

TEST_CASE("a camera and its target are picked apart, and each wears the selection alone") {
    // `NodeViewOptions::cameraPart`: the state's ink is on the part that is
    // picked, and the kind's on the other, so the view says which one Move
    // will move.
    wem::NodeTree tree = BuildTree();
    const Vector3f eye{0, -50, 10};
    const Vector3f target{0, 0, 10};
    const std::vector<edit::NodeShapeFrame> frames = WithCamera(tree, eye, Matrix44f::identity());
    auto& camera = std::get<wem::CameraPayload>(tree.nodes[5].payload);
    camera.fov = 1.0f;
    camera.target = target;
    edit::NodeSelection selection;
    selection.Set(5);
    const u32 kind = edit::NodeKindColorRgba(tree.nodes[5]);
    // The target's box, in camera units: no corner further than this.
    const f32 box = 1.8f * 0.3f * std::sqrt(3.0f) + kEps;

    const auto build = [&](edit::CameraPart part, u32 hoveredTarget = wem::kInvalidNode) {
        edit::NodeViewOptions view;
        view.cameraPart = part;
        edit::CameraShapeContext context;
        context.hoveredTarget = hoveredTarget;
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, nullptr, context);
        return overlay;
    };
    {
        // The camera: its body in the selection's ink, its target in its own.
        const renderer::SceneOverlay overlay = build(edit::CameraPart::Body);
        const auto [nearest, farthest] = ReachOf(overlay, edit::SelectedRgba(), eye);
        CHECK(nearest >= 0.0f);
        CHECK(farthest < 5.0f);
        CHECK(ReachOf(overlay, kind, target).first >= 0.0f);
        CHECK(ReachOf(overlay, kind, target).first <= box);
    }
    {
        // The target: the other way round.
        const renderer::SceneOverlay overlay = build(edit::CameraPart::Target);
        const auto [nearest, farthest] = ReachOf(overlay, edit::SelectedRgba(), target);
        CHECK(nearest >= 0.0f);
        CHECK(farthest <= box);
        const auto body = ReachOf(overlay, kind, eye);
        CHECK(body.first >= 0.0f);
        CHECK(body.second < 5.0f);
    }
    {
        // Both: one ink, at the camera and at the point it looks at.
        const renderer::SceneOverlay overlay = build(edit::CameraPart::Both);
        CHECK(ReachOf(overlay, edit::SelectedRgba(), eye).first < 5.0f);
        CHECK(ReachOf(overlay, edit::SelectedRgba(), target).first <= box);
        CHECK(ReachOf(overlay, kind, eye).first < 0.0f);
    }
    {
        // The pointer on the target lights the target, and not the camera.
        const renderer::SceneOverlay overlay = build(edit::CameraPart::Body, 5);
        const auto lit = ReachOf(overlay, edit::HoveredRgba(), target);
        CHECK(lit.first >= 0.0f);
        CHECK(lit.second <= box);
        CHECK_FALSE(HasColor(overlay, edit::SelectedHoveredRgba()));
    }

    // Where the target is picked, which is where it is drawn.
    const std::optional<Vector3f> at =
        edit::CameraTargetOf(tree, 5, frames[5].frame, edit::CameraConventionOf(wem::ProfileId::Wc3Reforged));
    REQUIRE(at.has_value());
    CHECK((*at - target).length() < kEps);
    // Not where the camera aims by its own axes, and not on a node that is none.
    CHECK_FALSE(edit::CameraTargetOf(tree, 5, frames[5].frame, edit::CameraConventionOf(wem::ProfileId::Sc2)));
    CHECK_FALSE(edit::CameraTargetOf(tree, 1, frames[1].frame, edit::CameraConventionOf(wem::ProfileId::Wc3Reforged)));

    // An unselected camera with the part left on Target is all its own ink.
    edit::NodeSelection none;
    edit::NodeViewOptions view;
    view.cameraPart = edit::CameraPart::Target;
    renderer::SceneOverlay plain;
    edit::BuildNodeShapes(tree, frames, none, wem::kInvalidNode, view, plain);
    CHECK_FALSE(HasColor(plain, edit::SelectedRgba()));
}

TEST_CASE("a FaceFX actor is a face, and its own hit area") {
    wem::NodeTree tree = BuildTree();
    const std::vector<edit::NodeShapeFrame> frames = WithOne(tree, wem::NodeKind::Wc3FaceFx);
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, &edges);
    REQUIRE_FALSE(edges.empty());
    for (const edit::NodeBodyEdge& edge : edges)
        CHECK(edge.node == 5u);
    // A face a marker unit or so across, flat in the node's YZ plane so it
    // looks out along +X, the way the model does.
    f32 widest = 0.0f;
    f32 tallest = 0.0f;
    for (const Vector3f& p : Points(overlay)) {
        CHECK(std::abs(p.x) < kEps);
        widest = std::max(widest, std::abs(p.y));
        tallest = std::max(tallest, std::abs(p.z - 10.0f));
    }
    CHECK(widest > 0.8f);
    CHECK(tallest > widest);
    CHECK(tallest < 1.6f);

    // Far from the selection it is its outline and its mouth, smaller.
    std::vector<edit::NodeShapeFrame> rest = frames;
    rest[5].emphasis = edit::NodeEmphasis::Rest;
    renderer::SceneOverlay reduced;
    edit::BuildNodeShapes(tree, rest, selection, wem::kInvalidNode, view, reduced);
    CHECK(Points(reduced).size() < Points(overlay).size());
    CHECK_FALSE(Points(reduced).empty());
}

TEST_CASE("a PRE2's cone opens by its latitude, and goes with its area") {
    wem::NodeTree tree = BuildTree();
    const std::vector<edit::NodeShapeFrame> frames = WithOne(tree, wem::NodeKind::Wc3ParticleEmitter2);
    auto& pe = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[5].payload);
    pe.width = 4.0f;
    pe.length = 6.0f;
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    const auto points = [&](const std::vector<edit::NodeShapeFrame>& with) {
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, with, selection, wem::kInvalidNode, view, overlay);
        return Points(overlay);
    };

    // Thirty degrees off the normal, two marker units out: degrees, where a
    // PREM's latitude is radians.
    pe.latitude = 30.0f;
    const std::vector<Vector3f> open = points(frames);
    CHECK(HasPoint(open, Vector3f{1.0f, 0.0f, 10.0f + std::sqrt(3.0f)}));
    CHECK(HasPoint(open, Vector3f{0.0f, -1.0f, 10.0f + std::sqrt(3.0f)}));
    // No opening is no cone: the arrow is the whole of it.
    pe.latitude = 0.0f;
    const std::vector<Vector3f> shut = points(frames);
    CHECK(shut.size() < open.size());
    CHECK_FALSE(HasPoint(shut, Vector3f{1.0f, 0.0f, 10.0f + std::sqrt(3.0f)}));

    // Reduced, the cone and the quads go with the rectangle; the arrow stays.
    pe.latitude = 30.0f;
    std::vector<edit::NodeShapeFrame> rest = frames;
    rest[5].emphasis = edit::NodeEmphasis::Rest;
    const std::vector<Vector3f> reduced = points(rest);
    CHECK_FALSE(HasPoint(reduced, Vector3f{1.0f, 0.0f, 10.0f + std::sqrt(3.0f)}));
    CHECK(HasPoint(reduced, Vector3f{0.0f, 0.0f, 12.0f}));
}

TEST_CASE("a camera looking at itself is still a camera") {
    // A target on the eye has no direction; the camera still draws, down the
    // node's +X, and is still something to click.
    wem::NodeTree tree = BuildTree();
    const std::vector<edit::NodeShapeFrame> frames =
        WithCamera(tree, Vector3f{0, 0, 10}, Matrix44f::identity());
    auto& camera = std::get<wem::CameraPayload>(tree.nodes[5].payload);
    camera.target = Vector3f{0, 0, 10};
    camera.fov = 1.0f;

    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    renderer::SceneOverlay overlay;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, &edges);
    CHECK_FALSE(edges.empty());
    for (const Vector3f& p : Points(overlay)) {
        CHECK(std::isfinite(p.x));
        CHECK(std::isfinite(p.y));
        CHECK(std::isfinite(p.z));
    }
}

// ---- G-R2: the palette is measured, not eyeballed --------------------------

namespace {

/// One kind's ink, as the picture actually mixes it: the kind colour at a tier.
struct Swatch {
    const char* name;
    u32 rgba;
};

/// Max-channel distance, which is the crude measure a viewport needs: two
/// colours that differ by less than this anywhere are two colours a user
/// reading a rig at speed will call the same.
i32 Apart(u32 a, u32 b) {
    i32 worst = 0;
    for (i32 shift : {0, 8, 16}) {
        const i32 d = static_cast<i32>((a >> shift) & 0xFFu) - static_cast<i32>((b >> shift) & 0xFFu);
        worst = std::max(worst, d < 0 ? -d : d);
    }
    return worst;
}

/// One node of every kind that has a FIXED colour, plus a light with no
/// payload — the one entry whose value the file would otherwise choose.
std::vector<Swatch> Palette(edit::NodeEmphasis tier) {
    const wem::NodeKind kinds[] = {
        wem::NodeKind::Bone,   wem::NodeKind::Helper,        wem::NodeKind::Attachment,
        wem::NodeKind::Camera, wem::NodeKind::Wc3ParticleEmitter2, wem::NodeKind::Wc3RibbonEmitter,
        wem::NodeKind::Event,  wem::NodeKind::CollisionShape, wem::NodeKind::Light,
    };
    static const char* names[] = {"bone",  "helper", "attachment", "camera", "particle",
                                  "ribbon", "event", "collision",  "light"};
    std::vector<Swatch> out;
    for (usize i = 0; i < std::size(kinds); ++i) {
        wem::Node node = MakeNode(names[i], wem::kInvalidNode, kinds[i]);
        // A Light whose payload is NOT a light — the mismatch the fallback
        // guards — takes the table's own colour, which is the only entry in
        // this row the file does not choose.
        if (kinds[i] == wem::NodeKind::Light)
            node.payload = wem::HelperPayload{};
        out.push_back({names[i], edit::NodeStateColorRgba(node, tier)});
    }
    return out;
}

} // namespace

TEST_CASE("no two kinds share an ink, and no two states do") {
    // EDIT_MODE_READABILITY_DESIGN.md §1: two KINDS at the same tier have to be
    // told apart by colour alone, which is the arithmetic that stops a later
    // edit quietly putting two families back on the same ink.
    const wem::NodeTree tree = BuildTree();
    for (const auto& [tier, minApart] :
         {std::pair{edit::NodeEmphasis::Near, 24}, std::pair{edit::NodeEmphasis::Rest, 16}}) {
        const std::vector<Swatch> palette = Palette(tier);
        for (usize a = 0; a < palette.size(); ++a)
            for (usize b = a + 1; b < palette.size(); ++b) {
                INFO(palette[a].name << " vs " << palette[b].name
                                     << (tier == edit::NodeEmphasis::Rest ? " at rest" : " at near"));
                CHECK(Apart(palette[a].rgba, palette[b].rgba) >= minApart);
            }
    }

    // Rest is the looser floor ON PURPOSE: it converges toward grey by design,
    // and shape carries identity there (§1, §3).

    // The three states, which a node wears INSTEAD of its kind's colour, have
    // to be told apart from each other: selected, under the pointer, and both.
    // They are deliberately not measured against the kind palette — amber and
    // cream sit inside its warm half, which is the price of repainting the
    // node rather than ringing it, and the picture is what settled that.
    const wem::Node& any = tree.nodes[0];
    const std::array<std::pair<const char*, u32>, 4> states = {{
        {"selected", edit::NodeStateColorRgba(any, edit::NodeEmphasis::Focus, true, false)},
        {"hovered", edit::NodeStateColorRgba(any, edit::NodeEmphasis::Focus, false, true)},
        {"both", edit::NodeStateColorRgba(any, edit::NodeEmphasis::Focus, true, true)},
        {"frozen", edit::NodeStateColorRgba(any, edit::NodeEmphasis::Focus, false, false, true)},
    }};
    for (usize a = 0; a < states.size(); ++a)
        for (usize b = a + 1; b < states.size(); ++b) {
            INFO(states[a].first << " vs " << states[b].first);
            CHECK(Apart(states[a].second, states[b].second) >= 24);
        }
}

TEST_CASE("a light's own colour is held below the hover cream") {
    // A light wears the colour it casts, which is the one entry in the table
    // the FILE picks — so it is the one that can be driven onto a STATE. A
    // white light and a node under the pointer were very nearly the same.
    wem::Node node = MakeNode("sun", wem::kInvalidNode, wem::NodeKind::Light);
    auto& light = std::get<wem::LightPayload>(node.payload);
    light.color = Vector3f{1.0f, 1.0f, 1.0f};
    const u32 white = edit::NodeStateColorRgba(node, edit::NodeEmphasis::Near);
    const u32 hovered = edit::NodeStateColorRgba(node, edit::NodeEmphasis::Near, false, true);
    const u32 selected = edit::NodeStateColorRgba(node, edit::NodeEmphasis::Near, true, false);
    CHECK(Apart(white, hovered) >= 40);
    CHECK(Apart(white, selected) >= 40);

    // The HUE survives the hold — a red light still reads red, it is only its
    // value that is capped. A hold that desaturated would make every light the
    // same grey and lose what the colour was for.
    light.color = Vector3f{1.0f, 0.2f, 0.2f};
    const u32 red = edit::NodeStateColorRgba(node, edit::NodeEmphasis::Near);
    CHECK((red & 0xFFu) > ((red >> 8) & 0xFFu));
    CHECK(((red >> 8) & 0xFFu) == ((red >> 16) & 0xFFu));
    // And a light already below the cap is untouched, rather than lifted to it.
    light.color = Vector3f{0.4f, 0.0f, 0.0f};
    CHECK((edit::NodeStateColorRgba(node, edit::NodeEmphasis::Near) & 0xFFu) == 102u);
}

TEST_CASE("frozen does not read as far from the selection") {
    // Rest dims toward grey and frozen IS grey, so the two had to be pulled
    // apart or "out of the way" and "not near what I clicked" would look the
    // same (§1's revision).
    for (const Swatch& swatch : Palette(edit::NodeEmphasis::Rest)) {
        wem::Node node = MakeNode(swatch.name, wem::kInvalidNode, wem::NodeKind::Bone);
        const u32 frozen =
            edit::NodeStateColorRgba(node, edit::NodeEmphasis::Rest, false, false, true);
        INFO("frozen vs rest " << swatch.name);
        CHECK(Apart(frozen, swatch.rgba) >= 15);
    }
}

// ---- G-R4: progressive detail ----------------------------------------------

namespace {

Vector3f OriginOfFrame(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// The tree with node 3's collider given real extent. A FRESH collider is a
/// zero-size box, and `BuildCollision` already draws a diamond for one of
/// those so it can still be found — which is the same picture the reduction
/// produces, so a degenerate collider cannot show that the reduction happened.
wem::NodeTree WithSizedCollider() {
    wem::NodeTree tree = BuildTree();
    auto& collision = std::get<wem::CollisionPayload>(tree.nodes[3].payload);
    collision.shape.kind = wem::CollisionShapeKind::Box;
    collision.shape.box.minimum = Vector3f{-2, -2, -2};
    collision.shape.box.maximum = Vector3f{2, 2, 2};
    return tree;
}

/// Every body line the builder hands the picker for @p node.
usize EdgesFor(const std::vector<edit::NodeBodyEdge>& edges, u32 node) {
    usize n = 0;
    for (const edit::NodeBodyEdge& edge : edges)
        n += edge.node == node ? 1 : 0;
    return n;
}

/// How far @p node's geometry reaches from its own origin. The honest measure
/// of the reduction: a wire box and a pivot diamond are both TWELVE edges, so
/// counting lines cannot tell them apart — but one is the size of the collider
/// and the other is the size of a marker, which is the whole point (§3).
f32 ReachOf(const renderer::SceneOverlay& overlay, const Vector3f& origin) {
    f32 far = 0.0f;
    for (const renderer::OverlayVertex& v : overlay.Occluded())
        far = std::max(far, (v.position - origin).length());
    return far;
}

/// One node's geometry alone, at a tier, with the picker's copy.
usize LinesOf(const wem::NodeTree& tree, u32 node, edit::NodeEmphasis tier,
              edit::NodeDetail detail, std::vector<edit::NodeBodyEdge>* edges,
              f32* reach = nullptr) {
    std::vector<edit::NodeShapeFrame> frames = Frames(tree);
    for (u32 i = 0; i < frames.size(); ++i) {
        frames[i].visible = i == node;
        frames[i].emphasis = tier;
    }
    edit::NodeViewOptions view;
    view.detail = detail;
    view.depth = edit::SkeletonDepth::Occlude; // no ghost, so the count is the picture
    edit::NodeSelection none;
    renderer::SceneOverlay overlay;
    edges->clear();
    edit::BuildNodeShapes(tree, frames, none, wem::kInvalidNode, view, overlay, edges);
    if (reach)
        *reach = ReachOf(overlay, OriginOfFrame(frames[node].frame));
    return overlay.Occluded().size();
}

} // namespace

TEST_CASE("a rest node is reduced, and only under Focused") {
    // EDIT_MODE_READABILITY_DESIGN.md §3. The bolded rows of its table are the
    // declutter: a collider to its pivot, a camera to its body, an emitter to
    // its arrow.
    const wem::NodeTree tree = WithSizedCollider();
    std::vector<edit::NodeBodyEdge> edges;
    f32 near = 0.0f, rest = 0.0f, all = 0.0f;

    LinesOf(tree, 3, edit::NodeEmphasis::Near, edit::NodeDetail::Focused, &edges, &near);
    LinesOf(tree, 3, edit::NodeEmphasis::Rest, edit::NodeDetail::Focused, &edges, &rest);
    // The collider's own ±2 box against a pivot diamond a marker unit across.
    CHECK(rest < near);
    CHECK(near > 2.0f);
    CHECK(rest < 1.0f);

    // `All` is the debugging view: a Rest node is drawn whole there, exactly as
    // a focused one is.
    LinesOf(tree, 3, edit::NodeEmphasis::Rest, edit::NodeDetail::All, &edges, &all);
    CHECK(all == Catch::Approx(near));

    // A camera loses its frustum, which is the part that spans the view.
    wem::NodeTree cameras = BuildTree();
    cameras.nodes.push_back(MakeNode("camera", 1, wem::NodeKind::Camera));
    auto& payload = std::get<wem::CameraPayload>(cameras.nodes.back().payload);
    payload.target = Vector3f{0, 0, 200};
    payload.fov = 1.0f;
    f32 cameraNear = 0.0f, cameraRest = 0.0f;
    LinesOf(cameras, 5, edit::NodeEmphasis::Near, edit::NodeDetail::Focused, &edges, &cameraNear);
    LinesOf(cameras, 5, edit::NodeEmphasis::Rest, edit::NodeDetail::Focused, &edges, &cameraRest);
    CHECK(cameraRest < cameraNear);

    // A bone is NOT reduced at any tier: the skeleton is the picture.
    std::vector<edit::NodeBodyEdge> unused;
    f32 boneRest = 0.0f, boneNear = 0.0f;
    LinesOf(tree, 1, edit::NodeEmphasis::Rest, edit::NodeDetail::Focused, &unused, &boneRest);
    LinesOf(tree, 1, edit::NodeEmphasis::Near, edit::NodeDetail::Focused, &unused, &boneNear);
    CHECK(boneRest == Catch::Approx(boneNear));
}

TEST_CASE("a reduced collider is still something to click") {
    // §3's reachability rule, and the reason the pivot is drawn into the EDGE
    // list rather than merely drawn: "show detail only for the selected node"
    // is only safe if selecting it is still possible.
    const wem::NodeTree tree = WithSizedCollider();
    std::vector<edit::NodeBodyEdge> edges;

    LinesOf(tree, 3, edit::NodeEmphasis::Rest, edit::NodeDetail::Focused, &edges);
    CHECK(EdgesFor(edges, 3) > 0);

    LinesOf(tree, 3, edit::NodeEmphasis::Near, edit::NodeDetail::Focused, &edges);
    const usize whole = EdgesFor(edges, 3);
    CHECK(whole > 0);
}

TEST_CASE("frozen takes the reduced column whatever the detail says") {
    // Frozen means "out of the way" (EDIT_MODE_WHEEL_PLAN.md §3.2), and a
    // frozen collider drawn in full is not out of anybody's way.
    const wem::NodeTree tree = WithSizedCollider();
    edit::NodeViewOptions view;
    view.detail = edit::NodeDetail::All;
    view.depth = edit::SkeletonDepth::Occlude;
    edit::NodeSelection none;

    const auto reach = [&](bool frozen) {
        std::vector<edit::NodeShapeFrame> frames = Frames(tree);
        for (u32 i = 0; i < frames.size(); ++i) {
            frames[i].visible = i == 3;
            frames[i].emphasis = edit::NodeEmphasis::Focus;
            frames[i].frozen = frozen;
        }
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, frames, none, wem::kInvalidNode, view, overlay);
        return ReachOf(overlay, OriginOfFrame(frames[3].frame));
    };
    CHECK(reach(true) < reach(false));
}

TEST_CASE("a rest link is dimmer than a near one") {
    // §8.2: the link takes the CHILD's tier. A full-weight line hanging off a
    // dimmed helper leads the eye to what it was told to ignore.
    const wem::NodeTree tree = BuildTree();
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Occlude;
    edit::NodeSelection none;

    const auto linkColor = [&](edit::NodeEmphasis tier) {
        std::vector<edit::NodeShapeFrame> frames = Frames(tree);
        for (edit::NodeShapeFrame& frame : frames)
            frame.emphasis = tier;
        // The light and the bone it rides, so a plain link is drawn: a light is
        // not a limb, so the segment to it is the light's link and not the
        // bone's body (node_limbs.h).
        for (u32 i = 0; i < frames.size(); ++i)
            frames[i].visible = i == 1 || i == 4;
        renderer::SceneOverlay overlay;
        edit::BuildNodeShapes(tree, frames, none, wem::kInvalidNode, view, overlay);
        // The light's beacon is its own pale ink; the link is the only grey line.
        Vector4f dimmest{2, 2, 2, 1};
        for (const renderer::OverlayVertex& v : overlay.Occluded())
            if (v.color.x + v.color.y + v.color.z < dimmest.x + dimmest.y + dimmest.z)
                dimmest = v.color;
        return dimmest;
    };
    const Vector4f near = linkColor(edit::NodeEmphasis::Near);
    const Vector4f rest = linkColor(edit::NodeEmphasis::Rest);
    CHECK(rest.x < near.x);
    CHECK(rest.y < near.y);
    CHECK(rest.z < near.z);
}


// ---- G-R5: focus mode (EDIT_MODE_READABILITY_DESIGN.md §4) ----------------

TEST_CASE("focus mode takes a rest node out of the picture and out of the picking") {
    // Isolate is ONE flag in the overlay -- `point.visible` -- and that flag
    // feeds the geometry and the hit areas both. Hiding a node from the eye
    // while leaving its wireframe clickable would be the worse half of R§9's
    // complaint rather than the answer to it.
    const wem::NodeTree tree = WithSizedCollider();
    edit::NodeSelection none;
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Occlude; // no ghost, so the count is the picture

    std::vector<edit::NodeBodyEdge> edges;
    // The bone is the Focus node and the collider is Rest, which is the pair
    // the mode exists to separate.
    const auto build = [&](bool isolate) {
        view.isolateFocus = isolate;
        std::vector<edit::NodeShapeFrame> frames = Tiered(tree, 1);
        for (u32 i = 0; i < frames.size(); ++i)
            frames[i].visible = (i == 1 || i == 3) && !edit::IsolatedAway(view, frames[i].emphasis);
        renderer::SceneOverlay overlay;
        edges.clear();
        edit::BuildNodeShapes(tree, frames, none, wem::kInvalidNode, view, overlay, &edges);
        return overlay.Occluded().size();
    };

    const usize both = build(false);
    REQUIRE(EdgesFor(edges, 3) > 0);

    const usize alone = build(true);
    CHECK(EdgesFor(edges, 3) == 0);
    CHECK(alone < both);
    // What the mode is FOR: the focused node is still drawn, in full. Isolate
    // removes the unrelated, not the picture.
    CHECK(alone > 0);
}

TEST_CASE("a hip with a kneecap owns its body toward the knee", "[auto-ik]") {
    // EDIT_MODE_AUTO_IK_PLAN.md A2: a Pad never counts as a limb, and a Twist
    // bone counts only when it is the one way on. So the thigh's body runs to
    // the knee past its kneecap, the forearm's to its twist bone past its
    // armpad, and the upper arm's to the forearm past its own twist bone.
    wem::NodeTree tree;
    tree.nodes.push_back(MakeNode("thigh", wem::kInvalidNode, wem::NodeKind::Bone)); // 0
    tree.nodes.push_back(MakeNode("knee", 0, wem::NodeKind::Bone));                  // 1
    tree.nodes.push_back(MakeNode("kneecap", 0, wem::NodeKind::Bone));               // 2
    tree.nodes.push_back(MakeNode("upr_arm", wem::kInvalidNode, wem::NodeKind::Bone)); // 3
    tree.nodes.push_back(MakeNode("lwr_arm", 3, wem::NodeKind::Bone));               // 4
    tree.nodes.push_back(MakeNode("upr_twist", 3, wem::NodeKind::Bone));             // 5
    tree.nodes.push_back(MakeNode("lwr_twist", 4, wem::NodeKind::Bone));             // 6
    tree.nodes.push_back(MakeNode("armpad", 4, wem::NodeKind::Bone));                // 7
    tree.nodes.push_back(MakeNode("hand", 6, wem::NodeKind::Bone));                  // 8
    // Without the record every one of them branches.
    CHECK(edit::BodyChildOf(tree, 0) == wem::kInvalidNode);
    CHECK(edit::BodyChildOf(tree, 3) == wem::kInvalidNode);
    CHECK(edit::BodyChildOf(tree, 4) == wem::kInvalidNode);

    tree.nodes[2].rig.role = wem::RigRole::Pad;
    tree.nodes[5].rig.role = wem::RigRole::Twist;
    tree.nodes[6].rig.role = wem::RigRole::Twist;
    tree.nodes[7].rig.role = wem::RigRole::Pad;
    tree.invalidateHierarchy();
    CHECK(edit::BodyChildOf(tree, 0) == 1u);
    CHECK(edit::SegmentOf(tree, 1).owner == 0u);
    CHECK(edit::SegmentOf(tree, 1).body);
    CHECK(edit::BodyChildOf(tree, 3) == 4u);
    CHECK(edit::BodyChildOf(tree, 4) == 6u);
    CHECK_FALSE(edit::BranchesAway(tree, 0, 1));
    CHECK_FALSE(edit::BranchesAway(tree, 4, 6));
}

TEST_CASE("a node hovered by its body stays hovered, frame after frame") {
    // EDIT_MODE_READABILITY_DESIGN.md §5, and the user's report of 2026-10-15
    // that hovering bones and other nodes flickered. A node the pointer lights
    // used to give up its whole hit area, so the next frame missed it, lit
    // nothing, and the one after found it again: every other frame. Each
    // frame here is the overlay's own loop, with the screen as the X-Y plane.
    wem::NodeTree tree = BuildTree();
    // A helper with a gizmo of its own size, and a bone no child gives an
    // end, so each is reached along its body, far from its marker.
    tree.nodes[2].display.helper.width = 20.0f;
    tree.nodes.push_back(MakeNode("tip", 0, wem::NodeKind::Bone));
    tree.nodes[5].display.tip = Vector3f{12.0f, 0.0f, 0.0f};
    const std::vector<edit::NodeShapeFrame> placed = Frames(tree);
    const auto screen = [](const Vector3f& p) { return ImVec2(p.x, p.y); };
    std::vector<edit::PickPoint> markers(tree.size());
    for (u32 i = 0; i < tree.size(); ++i) {
        markers[i].node = i;
        markers[i].screen = screen(OriginOfFrame(placed[i].frame));
        markers[i].pickable = true;
    }
    const auto hover = [&](const edit::NodeSelection& selection, const edit::NodeViewOptions& view, ImVec2 pointer) {
        std::vector<u32> seen;
        u32 hovered = wem::kInvalidNode;
        for (i32 frame = 0; frame < 4; ++frame) {
            std::vector<edit::NodeEmphasis> drawn;
            std::vector<edit::NodeEmphasis> picked;
            edit::ComputeEmphasis(tree, selection, hovered, view, &drawn);
            edit::ComputeEmphasis(tree, selection, wem::kInvalidNode, view, &picked);
            std::vector<edit::NodeShapeFrame> frames = placed;
            for (u32 i = 0; i < frames.size(); ++i) {
                frames[i].emphasis = drawn[i];
                if (drawn[i] != picked[i])
                    frames[i].pickEmphasis = picked[i];
            }
            renderer::SceneOverlay overlay;
            std::vector<edit::NodeBodyEdge> edges;
            edit::BuildNodeShapes(tree, frames, selection, hovered, view, overlay, &edges);
            std::vector<edit::PickSegment> bodies;
            for (const edit::NodeBodyEdge& edge : edges)
                bodies.push_back({edge.node, screen(edge.a), screen(edge.b), edge.halfWidthPx});
            hovered = edit::PickAt(markers, bodies, pointer, 3.0f, 2.0f, 2.0f);
            seen.push_back(hovered);
        }
        return seen;
    };
    const ImVec2 onGizmo(10.0f, 3.0f);
    const ImVec2 onTip(6.0f, 0.5f);
    edit::NodeViewOptions view;
    // Nothing selected: the pointer lifts the node from Near to Focus.
    CHECK(hover({}, view, onGizmo) == std::vector<u32>(4, 2u));
    CHECK(hover({}, view, onTip) == std::vector<u32>(4, 5u));
    // Something else selected: from Rest, where a node is drawn reduced.
    edit::NodeSelection root;
    root.Set(0);
    view.hierarchyRadius = 0;
    CHECK(hover(root, view, onGizmo) == std::vector<u32>(4, 2u));
    CHECK(hover(root, view, onTip) == std::vector<u32>(4, 5u));
}

// ---- Solid bones (EDIT_MODE_RIGGING_DESIGN.md §9) -----------------------------

namespace {

Vector3f Centroid(const std::vector<renderer::OverlayVertex>& faces, usize at) {
    return (faces[at].position + faces[at + 1].position + faces[at + 2].position) / 3.0f;
}

} // namespace

TEST_CASE("solid bones fill their bodies and joints, lit from the eye, and keep the rest in lines", "[solid]") {
    // The root's body runs up to the bone, and each joint is a diamond.
    const wem::NodeTree tree = BuildTree();
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {0, 1});
    for (edit::NodeShapeFrame& frame : frames)
        frame.pixel = 0.01f;
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    view.depth = edit::SkeletonDepth::Occlude;
    edit::CameraShapeContext cameras;
    cameras.eye = Vector3f{0, -40, 5};

    view.solidBones = false;
    renderer::SceneOverlay wire;
    std::vector<edit::NodeBodyEdge> wireEdges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, wire, &wireEdges, cameras);
    CHECK(wire.Strokes(renderer::OverlayDepth::Front).empty());

    view.solidBones = true;
    renderer::SceneOverlay solid;
    std::vector<edit::NodeBodyEdge> solidEdges;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, solid, &solidEdges, cameras);
    const std::vector<renderer::OverlayVertex>& faces = solid.Strokes(renderer::OverlayDepth::Front);
    REQUIRE_FALSE(faces.empty());
    CHECK(faces.size() % 3 == 0);
    CHECK(solid.Strokes(renderer::OverlayDepth::Always).empty());
    // Clicked as it was: the hit area is the link test's, not the faces.
    CHECK(solidEdges.size() == wireEdges.size());

    // No face turned away from the eye: the body hides it. Every body here
    // stands on the z axis, so a face's way out is from the axis to its middle.
    for (usize i = 0; i + 2 < faces.size(); i += 3) {
        const Vector3f middle = Centroid(faces, i);
        const Vector3f out = middle - Vector3f{0, 0, middle.z};
        if (out.length_squared() > 1e-6f)
            CHECK(out.dot(*cameras.eye - middle) > 0.0f);
    }
    // Shaded, never brighter than its ink and never darker than its floor:
    // faces that meet the eye differently are drawn differently.
    const u32 ink = edit::NodeKindColorRgba(tree.nodes[0]);
    const f32 red = static_cast<f32>(ink & 0xFFu) / 255.0f;
    f32 darkest = 1.0f, brightest = 0.0f;
    for (const renderer::OverlayVertex& v : faces) {
        CHECK(v.color.x <= red + 1e-4f);
        CHECK(v.color.x >= red * 0.42f - 1e-4f);
        darkest = std::min(darkest, v.color.x);
        brightest = std::max(brightest, v.color.x);
    }
    CHECK(brightest > darkest + 0.05f);

    // The edges stand over the faces, lifted toward the eye, darker.
    REQUIRE_FALSE(solid.Occluded().empty());
    for (const renderer::OverlayVertex& v : solid.Occluded()) {
        CHECK(v.color.x < red * 0.5f);
        bool lifted = false;
        for (const renderer::OverlayVertex& corner : faces) {
            const Vector3f up = corner.position + (*cameras.eye - corner.position).normalized() * 0.015f;
            lifted = lifted || (v.position - up).length() < 1e-4f;
        }
        CHECK(lifted);
    }

    // With no eye every face is drawn: the body's eight and each joint's eight.
    renderer::SceneOverlay blind;
    for (edit::NodeShapeFrame& frame : frames)
        frame.pixel = 0.0f;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, blind);
    CHECK(blind.Strokes(renderer::OverlayDepth::Front).size() == 3u * 24u);
    CHECK(faces.size() < 3u * 24u);

    // A selection repaints the faces in its own hue.
    edit::NodeSelection both;
    both.SetAll({0, 1});
    renderer::SceneOverlay picked;
    edit::BuildNodeShapes(tree, frames, both, wem::kInvalidNode, view, picked);
    const u32 sel = edit::SelectedRgba();
    const Vector3f want{static_cast<f32>(sel & 0xFFu), static_cast<f32>((sel >> 8) & 0xFFu),
                        static_cast<f32>((sel >> 16) & 0xFFu)};
    for (const renderer::OverlayVertex& v : picked.Strokes(renderer::OverlayDepth::Front)) {
        const f32 share = v.color.x * 255.0f / want.x;
        CHECK(v.color.y * 255.0f == Catch::Approx(want.y * share).margin(0.5f));
        CHECK(v.color.z * 255.0f == Catch::Approx(want.z * share).margin(0.5f));
    }
}

TEST_CASE("under X-Ray the solid bodies go down far to near, their edges over them", "[solid]") {
    const wem::NodeTree tree = BuildTree();
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {0, 1});
    for (edit::NodeShapeFrame& frame : frames)
        frame.pixel = 0.01f;
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    view.solidBones = true;
    view.depth = edit::SkeletonDepth::Always;
    edit::CameraShapeContext cameras;
    cameras.eye = Vector3f{0, 0, 40}; // above: the joint at 0 is the farthest

    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, nullptr, cameras);
    const std::vector<renderer::OverlayVertex>& list = overlay.Strokes(renderer::OverlayDepth::Always);
    REQUIRE(list.size() >= 6);
    CHECK(overlay.Strokes(renderer::OverlayDepth::Front).empty());
    CHECK(Centroid(list, 0).z < 1.0f);
    CHECK(Centroid(list, list.size() - 3).z > 9.0f);
    // Nothing is hidden to ghost.
    CHECK(overlay.Behind().empty());
}

TEST_CASE("under Ghost a solid bone's hidden half is its edges, faint", "[solid]") {
    const wem::NodeTree tree = BuildTree();
    std::vector<edit::NodeShapeFrame> frames = Only(tree, {0, 1});
    for (edit::NodeShapeFrame& frame : frames)
        frame.pixel = 0.01f;
    edit::NodeSelection selection;
    edit::NodeViewOptions view;
    view.solidBones = true;
    view.depth = edit::SkeletonDepth::Ghost;
    edit::CameraShapeContext cameras;
    cameras.eye = Vector3f{0, -40, 5};

    renderer::SceneOverlay overlay;
    edit::BuildNodeShapes(tree, frames, selection, wem::kInvalidNode, view, overlay, nullptr, cameras);
    REQUIRE_FALSE(overlay.Occluded().empty());
    // One faint twin per edge, at the very place the edge was drawn.
    REQUIRE(overlay.Behind().size() == overlay.Occluded().size());
    for (usize i = 0; i < overlay.Behind().size(); ++i) {
        CHECK((overlay.Behind()[i].position - overlay.Occluded()[i].position).length() < 1e-6f);
        CHECK(overlay.Behind()[i].color.x < overlay.Occluded()[i].color.x + 1e-6f);
    }
    CHECK(overlay.Strokes(renderer::OverlayDepth::Behind).empty());
}

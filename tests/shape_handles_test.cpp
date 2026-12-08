// ============================================================================
// Size handles (EDIT_MODE_RIGGING_DESIGN.md §10): where each one stands on the
// body the view draws, what a drag along it writes, and that a drag leaves one
// entry, or none once it is put back.
// ============================================================================

#include "edit/node_edits.h"
#include "edit/shape_handles.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <optional>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;
using edit::ShapeValue;

namespace {

constexpr f32 kEps = 1e-3f;

/// A view from above and to one side: no axis end on, no plane edge on.
Vector3f Forward() {
    return Vector3f{1, 2, -3}.normalized();
}

wem::Node MakeNode(const char* name, u32 parent, wem::NodeKind kind, const Vector3f& pivot = Vector3f{0, 0, 0}) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = kind;
    node.resetPayloadForKind();
    node.pivot = pivot;
    return node;
}

/// Each node's local from the pivots, so its bind stands on its pivot.
void ConformLocals(wem::NodeTree& tree) {
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 parent = tree.nodes[n].parent;
        tree.nodes[n].local.translation =
            tree.nodes[n].pivot - (parent < tree.size() ? tree.nodes[parent].pivot : Vector3f{0, 0, 0});
    }
    tree.invalidateHierarchy();
}

/// The frames the view draws the tree with at rest: each node at its bind.
std::vector<edit::BodyFrame> Frames(const wem::NodeTree& tree) {
    std::vector<edit::BodyFrame> out(tree.size());
    for (u32 i = 0; i < tree.size(); ++i) {
        out[i].frame = wem::ToMatrix(tree.worldBind(i));
        out[i].unit = 1.0f;
        out[i].pixel = 1e-3f;
        out[i].drawn = true;
    }
    return out;
}

std::vector<edit::ShapeHandle> HandlesOf(const wem::NodeTree& tree, u32 node,
                                         const Vector3f& forward = Forward()) {
    const std::vector<edit::BodyFrame> frames = Frames(tree);
    return edit::ShapeHandlesOf(tree, node, frames, forward);
}

/// The handle of @p value whose way runs along @p way.
std::optional<edit::ShapeHandle> Find(const std::vector<edit::ShapeHandle>& handles, ShapeValue value,
                                      const Vector3f& way) {
    for (const edit::ShapeHandle& h : handles)
        if (h.value == value && h.along.dot(way.normalized()) > 0.99f)
            return h;
    return std::nullopt;
}

bool Near(const Vector3f& a, const Vector3f& b) {
    return (a - b).length() < kEps;
}

wem::NodeTree OneNode(wem::NodeKind kind, const Vector3f& pivot = Vector3f{0, 0, 0}) {
    wem::NodeTree tree;
    tree.nodes.push_back(MakeNode("one", wem::kInvalidNode, kind, pivot));
    ConformLocals(tree);
    return tree;
}

} // namespace

TEST_CASE("a helper box's dots stand on its faces, and a drag writes its size", "[shape-handles]") {
    wem::NodeTree tree = OneNode(wem::NodeKind::Helper, Vector3f{10, 0, 0});
    wem::HelperDisplay& helper = tree.nodes[0].display.helper;
    helper.shape = wem::HelperShape::Box;
    helper.width = 4.0f;

    const std::vector<edit::ShapeHandle> handles = HandlesOf(tree, 0);
    REQUIRE(handles.size() == 6);
    const std::optional<edit::ShapeHandle> width = Find(handles, ShapeValue::HelperWidth, Vector3f{1, 0, 0});
    REQUIRE(width);
    CHECK(Near(width->at, Vector3f{12, 0, 0}));
    CHECK(width->current == Approx(4.0f));
    CHECK(width->perUnit == Approx(2.0f));
    CHECK(width->centred);
    // A height that reads zero is drawn as the width, and dragged from there.
    const std::optional<edit::ShapeHandle> height = Find(handles, ShapeValue::HelperHeight, Vector3f{0, 0, -1});
    REQUIRE(height);
    CHECK(Near(height->at, Vector3f{10, 0, -2}));
    CHECK(height->current == Approx(4.0f));

    // A unit out along the face is two of the width, end to end.
    const std::optional<std::pair<f32, f32>> travel =
        edit::ShapeTravel(*width, Vector3f{13, -50, 0}, Vector3f{0, 1, 0});
    REQUIRE(travel);
    CHECK(travel->first == Approx(1.0f).margin(kEps));

    edit::ShapeGesture drag(tree, 0, *width);
    drag.Set(tree, width->current + travel->first * width->perUnit, 0.0f);
    CHECK(tree.nodes[0].display.helper.width == Approx(6.0f));
    CHECK(tree.nodes[0].display.source == wem::DisplaySource::You);
    const edit::ShapeEntry entry = drag.Finish(tree);
    CHECK(entry.display);
    CHECK_FALSE(entry.props);
    CHECK_FALSE(entry.rest);

    // Below zero is the least size, never "as the width"; and a cancel puts
    // the record back, leaving no entry.
    edit::ShapeGesture shrink(tree, 0, *height);
    shrink.Set(tree, -3.0f, 0.0f);
    CHECK(tree.nodes[0].display.helper.height > 0.0f);
    shrink.Cancel(tree);
    CHECK(tree.nodes[0].display.helper.height == 0.0f);
    CHECK_FALSE(shrink.Finish(tree).display);
}

TEST_CASE("a way seen end on offers no dot", "[shape-handles]") {
    wem::NodeTree tree = OneNode(wem::NodeKind::Helper);
    tree.nodes[0].display.helper.shape = wem::HelperShape::Box;
    tree.nodes[0].display.helper.width = 4.0f;
    const std::vector<edit::ShapeHandle> handles = HandlesOf(tree, 0, Vector3f{1, 0, 0});
    CHECK(handles.size() == 4);
    for (const edit::ShapeHandle& h : handles)
        CHECK(h.value != ShapeValue::HelperWidth);
}

TEST_CASE("a square's corner sizes both ways at once", "[shape-handles]") {
    wem::NodeTree tree = OneNode(wem::NodeKind::Helper, Vector3f{10, 0, 0});
    wem::HelperDisplay& helper = tree.nodes[0].display.helper;
    helper.shape = wem::HelperShape::Square;
    helper.facing = 2;
    helper.width = 4.0f;
    helper.length = 2.0f;

    const std::vector<edit::ShapeHandle> handles = HandlesOf(tree, 0);
    // Two edges each way, and four corners.
    REQUIRE(handles.size() == 8);
    std::optional<edit::ShapeHandle> corner;
    for (const edit::ShapeHandle& h : handles)
        if (h.value == ShapeValue::HelperArea && Near(h.at, Vector3f{12, 1, 0}))
            corner = h;
    REQUIRE(corner);
    CHECK(corner->Corner());
    CHECK(corner->current == Approx(4.0f));
    CHECK(corner->second == Approx(2.0f));

    // Out one unit each way in its plane.
    const std::optional<std::pair<f32, f32>> travel =
        edit::ShapeTravel(*corner, Vector3f{13, 2, 10}, Vector3f{0, 0, -1});
    REQUIRE(travel);
    CHECK(travel->first == Approx(1.0f).margin(kEps));
    CHECK(travel->second == Approx(1.0f).margin(kEps));

    edit::ShapeGesture drag(tree, 0, *corner);
    drag.Set(tree, corner->current + travel->first * corner->perUnit,
             corner->second + travel->second * corner->perUnitAcross);
    CHECK(tree.nodes[0].display.helper.width == Approx(6.0f));
    CHECK(tree.nodes[0].display.helper.length == Approx(4.0f));
    const edit::ShapeNames names = edit::ShapeNamesOf(*corner);
    CHECK(std::strcmp(names.first, "edit.display.width") == 0);
    CHECK(std::strcmp(names.second, "edit.display.length") == 0);
}

TEST_CASE("a bone's dots stand on its drawn edges, and its own tip is its length", "[shape-handles]") {
    wem::NodeTree tree = OneNode(wem::NodeKind::Bone);
    tree.nodes[0].display.tip = Vector3f{0, 0, 5};

    const std::vector<edit::ShapeHandle> handles = HandlesOf(tree, 0);
    const std::optional<edit::ShapeHandle> tip = Find(handles, ShapeValue::BoneTip, Vector3f{0, 0, 1});
    REQUIRE(tip);
    CHECK(Near(tip->at, Vector3f{0, 0, 5}));
    CHECK(tip->current == Approx(5.0f));
    // An automatic width is dragged from the drawn one: halfway along, on the
    // fin's edge from its ring to the tip, five eighths of it out.
    u32 sides = 0;
    for (const edit::ShapeHandle& h : handles)
        if (h.value == ShapeValue::BoneWidth || h.value == ShapeValue::BoneHeight) {
            ++sides;
            CHECK(h.at.z == Approx(2.5f));
            CHECK(Vector3f{h.at.x, h.at.y, 0}.length() == Approx(h.current * 0.625f));
        }
    CHECK(sides == 4);

    edit::ShapeGesture drag(tree, 0, *tip);
    drag.Set(tree, 8.0f, 0.0f);
    CHECK(Near(tree.nodes[0].display.tip, Vector3f{0, 0, 8}));
    CHECK(drag.Finish(tree).display);
}

TEST_CASE("a tip no single linked child holds turns as it lengthens", "[shape-handles]") {
    // RIGGING §10: a bone that branches into two linked children runs out
    // along its own tip, which its end dot aims.
    wem::NodeTree tree;
    tree.nodes.push_back(MakeNode("spine", wem::kInvalidNode, wem::NodeKind::Bone));
    tree.nodes.push_back(MakeNode("left", 0, wem::NodeKind::Bone, Vector3f{3, 0, 4}));
    tree.nodes.push_back(MakeNode("right", 0, wem::NodeKind::Bone, Vector3f{-3, 0, 4}));
    for (wem::Node& node : tree.nodes)
        node.display.linked = true;
    tree.nodes[0].display.tip = Vector3f{0, 0, 5};
    ConformLocals(tree);

    const std::optional<edit::ShapeHandle> tip = Find(HandlesOf(tree, 0), ShapeValue::BoneTip, Vector3f{0, 0, 1});
    REQUIRE(tip);
    CHECK(tip->Planar());
    CHECK_FALSE(tip->Corner());
    CHECK(Near(tip->at, Vector3f{0, 0, 5}));
    CHECK(std::strcmp(edit::ShapeNamesOf(*tip).second, "edit.handle.angle") == 0);
    // Aside is across both the bone and the view, so the plane holds the bone
    // and faces the view as far as it can.
    const Vector3f aside = Vector3f{2, -1, 0}.normalized();
    CHECK(Near(tip->across, aside));

    // A unit out along the bone and two aside, in that plane.
    const Vector3f to = tip->at + Vector3f{0, 0, 1} + aside * 2.0f;
    const std::optional<std::pair<f32, f32>> travel = edit::ShapeTravel(*tip, to - Forward() * 50.0f, Forward());
    REQUIRE(travel);
    CHECK(travel->first == Approx(1.0f).margin(kEps));
    CHECK(travel->second == Approx(2.0f).margin(kEps));

    edit::ShapeGesture drag(tree, 0, *tip);
    drag.Set(tree, tip->current + travel->first * tip->perUnit, tip->second + travel->second * tip->perUnitAcross);
    CHECK(Near(tree.nodes[0].display.tip, Vector3f{0, 0, 6} + aside * 2.0f));
    CHECK(drag.Values().first == Approx(std::sqrt(40.0f)));
    CHECK(drag.Values().second == Approx(18.4349f).margin(1e-2f));
    // Through the joint it points back; onto it, it keeps the least length.
    drag.Set(tree, -3.0f, 0.0f);
    CHECK(Near(tree.nodes[0].display.tip, Vector3f{0, 0, -3}));
    CHECK(drag.Values().second == Approx(180.0f));
    drag.Set(tree, 0.0f, 0.0f);
    CHECK(tree.nodes[0].display.tip.z > 0.0f);
    drag.Cancel(tree);
    CHECK(Near(tree.nodes[0].display.tip, Vector3f{0, 0, 5}));
    CHECK_FALSE(drag.Finish(tree).display);

    // Seen down the bone, the plane is edge on: no dot.
    for (const edit::ShapeHandle& h : HandlesOf(tree, 0, Vector3f{0, 0, -1}))
        CHECK(h.value != ShapeValue::BoneTip);
}

TEST_CASE("a linked bone's end moves its child alone", "[shape-handles]") {
    // RIGGING §10: what Rigging's move does, along the bone.
    wem::NodeTree tree;
    tree.nodes.push_back(MakeNode("upper", wem::kInvalidNode, wem::NodeKind::Bone, Vector3f{0, 0, 0}));
    tree.nodes.push_back(MakeNode("fore", 0, wem::NodeKind::Bone, Vector3f{0, 0, 10}));
    tree.nodes.push_back(MakeNode("hand", 1, wem::NodeKind::Bone, Vector3f{0, 0, 20}));
    for (wem::Node& node : tree.nodes)
        node.display.linked = true;
    ConformLocals(tree);

    const std::optional<edit::ShapeHandle> end = Find(HandlesOf(tree, 0), ShapeValue::BoneChild, Vector3f{0, 0, 1});
    REQUIRE(end);
    CHECK(end->index == 1);
    CHECK(Near(end->at, Vector3f{0, 0, 10}));
    CHECK(end->current == Approx(10.0f));

    edit::ShapeGesture drag(tree, 0, *end);
    drag.Set(tree, 15.0f, 0.0f);
    CHECK(Near(tree.worldBind(1).translation, Vector3f{0, 0, 15}));
    CHECK(Near(tree.worldBind(2).translation, Vector3f{0, 0, 20}));
    CHECK(Near(tree.worldBind(0).translation, Vector3f{0, 0, 0}));
    // Never through the joint it runs from.
    drag.Set(tree, -4.0f, 0.0f);
    CHECK(tree.worldBind(1).translation.z > 0.0f);
    drag.Set(tree, 12.0f, 0.0f);
    const edit::ShapeEntry entry = drag.Finish(tree);
    CHECK(entry.rest);
    CHECK_FALSE(entry.display);

    // A second drag, put back: where the first one left it, and no entry.
    const std::optional<edit::ShapeHandle> again = Find(HandlesOf(tree, 0), ShapeValue::BoneChild, Vector3f{0, 0, 1});
    REQUIRE(again);
    CHECK(again->current == Approx(12.0f));
    edit::ShapeGesture undone(tree, 0, *again);
    undone.Set(tree, 20.0f, 0.0f);
    undone.Cancel(tree);
    CHECK(Near(tree.worldBind(1).translation, Vector3f{0, 0, 12}));
    CHECK(Near(tree.worldBind(2).translation, Vector3f{0, 0, 20}));
    CHECK_FALSE(undone.Finish(tree).rest);
}

TEST_CASE("a collider box's faces write its corners, never past each other", "[shape-handles]") {
    wem::NodeTree tree = OneNode(wem::NodeKind::CollisionShape);
    wem::CollisionShapeDesc& shape = std::get<wem::CollisionPayload>(tree.nodes[0].payload).shape;
    shape.kind = wem::CollisionShapeKind::Box;
    shape.box.minimum = Vector3f{-1, -2, -3};
    shape.box.maximum = Vector3f{1, 2, 3};

    const std::vector<edit::ShapeHandle> handles = HandlesOf(tree, 0);
    REQUIRE(handles.size() == 6);
    const std::optional<edit::ShapeHandle> low = Find(handles, ShapeValue::ColliderMin, Vector3f{-1, 0, 0});
    REQUIRE(low);
    CHECK(Near(low->at, Vector3f{-1, 0, 0}));
    CHECK(low->current == Approx(-1.0f));
    CHECK(low->perUnit == Approx(-1.0f));
    const edit::ShapeNames names = edit::ShapeNamesOf(*low);
    CHECK(std::strcmp(names.first, "edit.panel.bounds_min") == 0);
    CHECK(std::strcmp(names.axis, "X") == 0);

    // Out along its face, the minimum falls.
    const std::optional<std::pair<f32, f32>> travel =
        edit::ShapeTravel(*low, Vector3f{-2, -50, 0}, Vector3f{0, 1, 0});
    REQUIRE(travel);
    edit::ShapeGesture drag(tree, 0, *low);
    drag.Set(tree, low->current + travel->first * low->perUnit, 0.0f);
    const wem::CollisionShapeDesc& now = std::get<wem::CollisionPayload>(tree.nodes[0].payload).shape;
    CHECK(now.box.minimum.x == Approx(-2.0f));
    drag.Set(tree, 5.0f, 0.0f);
    CHECK(now.box.minimum.x == Approx(1.0f));
    const edit::ShapeEntry entry = drag.Finish(tree);
    CHECK(entry.props);
    CHECK_FALSE(entry.display);
}

TEST_CASE("an emitter's area and a ribbon's heights", "[shape-handles]") {
    wem::NodeTree tree = OneNode(wem::NodeKind::Wc3ParticleEmitter2);
    auto& emitter = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[0].payload);
    emitter.length = 4.0f;
    emitter.width = 2.0f;
    const std::vector<edit::ShapeHandle> handles = HandlesOf(tree, 0);
    REQUIRE(handles.size() == 8);
    std::optional<edit::ShapeHandle> corner;
    for (const edit::ShapeHandle& h : handles)
        if (h.value == ShapeValue::EmitterArea && Near(h.at, Vector3f{2, 1, 0}))
            corner = h;
    REQUIRE(corner);
    edit::ShapeGesture drag(tree, 0, *corner);
    drag.Set(tree, 6.0f, 3.0f);
    const auto& now = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[0].payload);
    CHECK(now.length == Approx(6.0f));
    CHECK(now.width == Approx(3.0f));
    CHECK(drag.Finish(tree).props);

    wem::NodeTree ribbonTree = OneNode(wem::NodeKind::Wc3RibbonEmitter);
    auto& ribbon = std::get<wem::Wc3RibbonEmitterPayload>(ribbonTree.nodes[0].payload);
    ribbon.heightAbove = 3.0f;
    ribbon.heightBelow = 1.0f;
    const std::vector<edit::ShapeHandle> spans = HandlesOf(ribbonTree, 0);
    const std::optional<edit::ShapeHandle> above = Find(spans, ShapeValue::RibbonAbove, Vector3f{0, 1, 0});
    const std::optional<edit::ShapeHandle> below = Find(spans, ShapeValue::RibbonBelow, Vector3f{0, -1, 0});
    REQUIRE(above);
    REQUIRE(below);
    CHECK(Near(above->at, Vector3f{0, 3, 0}));
    CHECK(Near(below->at, Vector3f{0, -1, 0}));
    edit::ShapeGesture raise(ribbonTree, 0, *above);
    raise.Set(ribbonTree, 5.0f, 0.0f);
    CHECK(std::get<wem::Wc3RibbonEmitterPayload>(ribbonTree.nodes[0].payload).heightAbove == Approx(5.0f));
}

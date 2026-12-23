// ============================================================================
// Several nodes of one kind edited through one's form (EDIT_MODE_REFINEMENT_
// PLAN.md §11.2, 8.3): which values are marked as not shared, that a change
// goes to every other node and nothing else of theirs moves, and that what has
// a verb of its own goes through it on each.
//
// Device-free. What a form does is done here by hand: the shown node's payload
// written between `Open` and `Write`.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/node_spread.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;

namespace {

wem::Node MakeNode(const char* name, wem::NodeKind kind, Vector3f at) {
    wem::Node node;
    node.name = name;
    node.kind = kind;
    node.local.translation = at;
    node.resetPayloadForKind();
    return node;
}

template <class Payload>
Payload& Of(wem::NodeTree& tree, u32 node) {
    return std::get<Payload>(tree.nodes[node].payload);
}

/// Three lights, no two alike: 0 the shown one, 1 and 2 beside it.
wem::NodeTree Lights() {
    wem::NodeTree tree;
    edit::AddNode(tree, MakeNode("a", wem::NodeKind::Light, {0, 0, 0}));
    edit::AddNode(tree, MakeNode("b", wem::NodeKind::Light, {10, 0, 0}));
    edit::AddNode(tree, MakeNode("c", wem::NodeKind::Light, {0, 20, 0}));
    for (u32 n = 0; n < 3; ++n) {
        wem::LightPayload& light = Of<wem::LightPayload>(tree, n);
        light.intensity = 1.0f + static_cast<f32>(n);
        light.color = {1.0f, 0.5f * static_cast<f32>(n), 0.25f};
        light.attenuationEnd = 80.0f;
    }
    return tree;
}

} // namespace

TEST_CASE("A value the picked nodes do not share is marked, number by number", "[node_spread]") {
    wem::NodeTree tree = Lights();
    edit::NodeSpread spread;
    const wem::LightPayload& shown = Of<wem::LightPayload>(tree, 0);

    spread.Open(tree, 0, {});
    CHECK_FALSE(spread.Several());
    CHECK_FALSE(spread.Mixed(&shown.intensity, sizeof(f32)));

    spread.Open(tree, 0, {1, 2});
    CHECK(spread.Several());
    CHECK(spread.Mixed(&shown.intensity, sizeof(f32)));
    CHECK_FALSE(spread.Mixed(&shown.attenuationEnd, sizeof(f32)));
    CHECK(spread.Mixed(&shown.color, sizeof(shown.color)));
    CHECK_FALSE(spread.Mixed(&shown.color.data[0], sizeof(f32)));
    CHECK(spread.Mixed(&shown.color.data[1], sizeof(f32)));
    CHECK_FALSE(spread.Mixed(&shown.color.data[2], sizeof(f32)));

    // Two that agree on it, and a third that does not.
    Of<wem::LightPayload>(tree, 1).intensity = 1.0f;
    spread.Open(tree, 0, {1});
    CHECK_FALSE(spread.Mixed(&shown.intensity, sizeof(f32)));
    spread.Open(tree, 0, {1, 2});
    CHECK(spread.Mixed(&shown.intensity, sizeof(f32)));
}

TEST_CASE("A flag word is marked and set bit by bit", "[node_spread]") {
    wem::NodeTree tree = Lights();
    tree.nodes[0].flags = wem::NodeFlags::ModelSpace;
    tree.nodes[1].flags = wem::NodeFlags::Billboarded;
    edit::NodeSpread spread;
    spread.Open(tree, 0, {1, 2});
    const u32 billboarded = static_cast<u32>(wem::NodeFlags::Billboarded);
    const u32 modelSpace = static_cast<u32>(wem::NodeFlags::ModelSpace);
    CHECK(spread.MixedBits(&tree.nodes[0].flags, sizeof(wem::NodeFlags)) == (billboarded | modelSpace));

    // Turned off on the shown one: off on all, and the others keep their own.
    tree.nodes[0].flags = wem::NodeFlags::None;
    CHECK(spread.Write(tree).empty()); // no other had it
    CHECK(tree.nodes[1].flags == wem::NodeFlags::Billboarded);

    // Set on the shown one, which had it: to those that had not.
    spread.Open(tree, 1, {0, 2});
    spread.Touch(&tree.nodes[1].flags, sizeof(wem::NodeFlags), billboarded);
    CHECK(spread.Write(tree).size() == 2);
    CHECK(tree.nodes[0].flags == wem::NodeFlags::Billboarded);
    CHECK(tree.nodes[2].flags == wem::NodeFlags::Billboarded);
}

TEST_CASE("What the form changes goes to the others, and nothing else of theirs", "[node_spread]") {
    wem::NodeTree tree = Lights();
    wem::NodeTree expected = tree;
    edit::NodeSpread spread;
    spread.Open(tree, 0, {1, 2});
    Of<wem::LightPayload>(tree, 0).color.data[1] = 0.8f;
    std::vector<edit::NodePropsEdit> edits = spread.Write(tree);
    CHECK(edits.size() == 2);
    for (u32 n = 0; n < 3; ++n)
        Of<wem::LightPayload>(expected, n).color.data[1] = 0.8f;
    for (u32 n = 0; n < 3; ++n)
        CHECK(wem::SameReflected(tree.nodes[n], expected.nodes[n]));

    // Said once: the next of these is about what changes next.
    CHECK(spread.Write(tree).empty());
    CHECK_FALSE(spread.Mixed(&Of<wem::LightPayload>(tree, 0).color, sizeof(Vector3f)));

    // Set to what the shown one held: the form says so.
    CHECK(spread.Write(tree).empty());
    spread.Touch(&Of<wem::LightPayload>(tree, 0).intensity, sizeof(f32));
    CHECK(spread.Write(tree).size() == 2);
    CHECK(Of<wem::LightPayload>(tree, 2).intensity == 1.0f);

    // Only the one that did not have it is written.
    Of<wem::LightPayload>(tree, 1).falloff = 4.0f;
    spread.Open(tree, 0, {1, 2});
    Of<wem::LightPayload>(tree, 0).falloff = 4.0f;
    edits = spread.Write(tree);
    REQUIRE(edits.size() == 1);
    CHECK(edits.front().node == 2);
}

TEST_CASE("An entry put in a list or taken out of it is one on each", "[node_spread]") {
    wem::NodeTree tree = Lights();
    const auto types = [&](u32 node) {
        std::string out;
        for (const wem::Sc2Billboard& one : tree.nodes[node].sc2Billboards)
            out += static_cast<char>('0' + one.type);
        return out;
    };
    const auto set = [&](u32 node, const char* list) {
        tree.nodes[node].sc2Billboards.clear();
        for (; *list; ++list) {
            wem::Sc2Billboard one;
            one.type = static_cast<u8>(*list - '0');
            tree.nodes[node].sc2Billboards.push_back(one);
        }
    };
    set(0, "12");
    set(1, "12");
    set(2, "3");
    edit::NodeSpread spread;
    spread.Open(tree, 0, {1, 2});
    set(0, "125");
    spread.Write(tree);
    CHECK(types(1) == "125");
    CHECK(types(2) == "35");

    // One entry's own value, on the others that have that entry.
    spread.Open(tree, 0, {1});
    tree.nodes[0].sc2Billboards[1].type = 4;
    spread.Write(tree);
    CHECK(types(1) == "145");

    spread.Open(tree, 0, {1});
    tree.nodes[0].sc2Billboards.erase(tree.nodes[0].sc2Billboards.begin());
    spread.Write(tree);
    CHECK(types(0) == "45");
    CHECK(types(1) == "45");
}

TEST_CASE("Colliders take a kind and an offset, each round its own node", "[node_spread]") {
    wem::NodeTree tree;
    edit::AddNode(tree, MakeNode("a", wem::NodeKind::CollisionShape, {0, 0, 10}));
    edit::AddNode(tree, MakeNode("b", wem::NodeKind::CollisionShape, {50, 0, 0}));
    edit::NodeSpread spread;
    spread.Open(tree, 0, {1});
    wem::CollisionShapeDesc& shape = Of<wem::CollisionPayload>(tree, 0).shape;
    const wem::CollisionShapeDesc& other = Of<wem::CollisionPayload>(tree, 1).shape;
    edit::SetCollisionKind(tree, 0, shape, wem::CollisionShapeKind::Sphere);
    CHECK(spread.Write(tree).size() == 1);
    CHECK(other.kind == wem::CollisionShapeKind::Sphere);
    CHECK(shape.sphere.center.z == Approx(10.0f));
    CHECK(other.sphere.center.x == Approx(50.0f));
    CHECK(other.sphere.center.z == Approx(0.0f));

    // Each is on its node: not two centres, one offset.
    CHECK(spread.MixedOffset(tree, &shape.sphere.center) == 0);
    shape.sphere.center.data[1] += 3.0f;
    spread.Write(tree);
    CHECK(other.sphere.center.x == Approx(50.0f));
    CHECK(other.sphere.center.y == Approx(3.0f));
    CHECK(other.sphere.center.z == Approx(0.0f));
}

TEST_CASE("Events take what one plays, whole", "[node_spread]") {
    wem::NodeTree tree;
    edit::AddNode(tree, MakeNode("SNDxAAAA", wem::NodeKind::Event, {0, 0, 0}));
    edit::AddNode(tree, MakeNode("FTPxBBBB", wem::NodeKind::Event, {5, 0, 0}));
    Of<wem::EventPayload>(tree, 0).category = wem::EventCategory::Sound;
    Of<wem::EventPayload>(tree, 0).code = "AAAA";
    Of<wem::EventPayload>(tree, 1).category = wem::EventCategory::Footprint;
    Of<wem::EventPayload>(tree, 1).code = "BBBB";
    edit::NodeSpread spread;
    spread.Open(tree, 0, {1});
    CHECK(spread.Mixed(&Of<wem::EventPayload>(tree, 0).code, sizeof(std::string)));
    Of<wem::EventPayload>(tree, 0).code = "CCCC";
    CHECK(spread.Write(tree).size() == 1);
    CHECK(Of<wem::EventPayload>(tree, 1).category == wem::EventCategory::Sound);
    CHECK(Of<wem::EventPayload>(tree, 1).code == "CCCC");
}

TEST_CASE("The form edits the picked nodes of its kind, as one entry to undo", "[node_spread]") {
    wem::Document document;
    document.profiles = {wem::ProfileId::Wc3Reforged};
    document.models.emplace_back();
    document.models[0].nodes = Lights();
    document.models[0].nodes.add(MakeNode("bone", wem::NodeKind::Bone, {0, 0, 0}));
    edit::EditSession session{std::move(document), wem::ProfileId::Wc3Reforged};
    wem::NodeTree& tree = *session.Nodes();
    const wem::Document rest = session.Document();

    session.Selection().Set(0);
    CHECK(edit::NodesLike(session, 0).empty());
    session.Selection().Add(3);
    CHECK(edit::NodesLike(session, 0).empty());
    session.Selection().Add(2);
    CHECK(edit::NodesLike(session, 0) == std::vector<u32>{2});
    // The form can be of a node that is not picked: it is that one's alone.
    CHECK(edit::NodesLike(session, 1).empty());

    edit::NodeSpread spread;
    spread.Open(tree, 0, edit::NodesLike(session, 0));
    edit::NodeProps before = edit::CaptureNodeProps(tree, 0);
    Of<wem::LightPayload>(tree, 0).intensity = 7.0f;
    edit::NodePropsEdit own = edit::MakePropsEdit(tree, 0, std::move(before));
    std::vector<edit::NodePropsEdit> others = spread.Write(tree);
    session.BeginGroup("Light");
    session.Commit(std::move(own));
    for (edit::NodePropsEdit& one : others)
        session.Commit(std::move(one));
    session.EndGroup();
    CHECK(Of<wem::LightPayload>(tree, 1).intensity == 2.0f);
    CHECK(Of<wem::LightPayload>(tree, 2).intensity == 7.0f);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), rest));
    REQUIRE(session.Redo());
    CHECK(Of<wem::LightPayload>(*session.Nodes(), 2).intensity == 7.0f);
}

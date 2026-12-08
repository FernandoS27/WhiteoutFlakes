// ============================================================================
// Rigging (EDIT_MODE_RIGGING_DESIGN.md): how each bone is drawn, what the skin
// says it should be, and a joint moved without its children.
//
// What it pins down:
//
//   * the display record round-trips through a `.wem`, and no exporter writes
//     a byte of it;
//   * on import a bone is unlinked from a parent it shares no vertex with,
//     and a model with no weights keeps every link (§3);
//   * a bone's size is the size of what it moves: a tongue's is a tongue's,
//     and it runs along the tongue; a whole island it moves alone does not
//     size it (§4);
//   * an unlinked bone draws its own body and is picked by it; a link that is
//     not drawn is no segment (§5);
//   * Rigging at rest moves the joint and leaves every child where it stands;
//     under the pending repose it moves the posed joint and leaves the posed
//     mesh and children exactly where they were (§1).
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/writer.h>

#include "edit/anim_sample.h"
#include "edit/bone_display.h"
#include "edit/node_edits.h"
#include "edit/node_limbs.h"
#include "edit/node_shapes.h"
#include "edit/repose_edits.h"
#include "edit/rig_repose.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

/// A head on a spine on a root, a jaw and an eyelid on the head, a tongue on
/// the jaw. The spine and the head share vertices, and so do the head and the
/// jaw; the tongue's are its own, on a surface grown out of the jaw's. The
/// root carries a hero's glow alone and the eyelid a lid: islands no other
/// bone moves. The tongue is three units long and a few tenths thick. With
/// @p weighted false the mesh binds nothing at all.
wem::Document Face(bool weighted = true) {
    mdx::Model source;
    source.version = 800;
    source.modelName = "face";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    source.sequences.push_back(stand);
    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"root", mdx::Node::NO_PARENT, Vector3f{0, 0, 0}}, // 0
        {"spine", 0, Vector3f{0, 0, 50}},                  // 1
        {"head", 1, Vector3f{0, 0, 100}},                  // 2
        {"jaw", 2, Vector3f{5, 0, 95}},                    // 3
        {"tongue", 3, Vector3f{6, 0, 94}},                 // 4
        {"eyelid", 2, Vector3f{4, 2, 104}},                // 5
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node.name = std::get<0>(bones[b]);
        bone.node.objectId = b;
        bone.node.parentId = std::get<1>(bones[b]);
        source.bones.push_back(bone);
        source.pivotPoints.push_back(std::get<2>(bones[b]));
    }
    mdx::Texture texture;
    texture.fileName = "textures/face.blp";
    source.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    source.materials.push_back(material);

    mdx::Geoset geoset;
    // A piece of mesh, @p at bound to @p held, fanned from its first vertex so
    // it is one island. Returns that vertex.
    const auto piece = [&](std::vector<u32> held, std::vector<Vector3f> at) {
        const u8 index = static_cast<u8>(geoset.matrixGroups.size());
        geoset.matrixGroups.push_back(static_cast<u32>(held.size()));
        for (const u32 bone : held)
            geoset.matrixIndices.push_back(bone);
        const u16 first = static_cast<u16>(geoset.vertexPositions.size());
        for (const Vector3f& p : at) {
            geoset.vertexPositions.push_back(p);
            geoset.vertexNormals.push_back(Vector3f{0, 0, 1});
            geoset.vertexGroups.push_back(index);
        }
        for (u16 k = 1; k + 1 < at.size(); ++k)
            geoset.faces.insert(geoset.faces.end(),
                                {first, static_cast<u16>(first + k), static_cast<u16>(first + k + 1)});
        return first;
    };
    // One face across two pieces, which joins them into one island.
    const auto bridge = [&](u16 a, u16 b) {
        geoset.faces.insert(geoset.faces.end(), {a, static_cast<u16>(a + 1), b});
    };
    const auto ring = [](Vector3f centre, f32 radius, Vector3f u, Vector3f v) {
        std::vector<Vector3f> out;
        for (i32 k = 0; k < 6; ++k) {
            const f32 a = static_cast<f32>(k) * 3.14159265f / 3.0f;
            out.push_back(centre + u * (std::cos(a) * radius) + v * (std::sin(a) * radius));
        }
        return out;
    };
    std::vector<Vector3f> spine;
    for (const f32 z : {55.0f, 70.0f, 85.0f})
        for (const Vector3f& p : ring(Vector3f{0, 0, z}, 10.0f, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}))
            spine.push_back(p);
    const u16 body = piece({1}, spine);
    const u16 neck = piece({1, 2}, ring(Vector3f{0, 0, 96}, 9.0f, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}));
    const u16 head = piece({2}, ring(Vector3f{0, 0, 106}, 8.0f, Vector3f{1, 0, 0}, Vector3f{0, 1, 0}));
    const u16 chin = piece({2, 3}, ring(Vector3f{6, 0, 92}, 2.0f, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}));
    const u16 jaw = piece({3}, ring(Vector3f{8, 0, 90}, 2.0f, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}));
    std::vector<Vector3f> tongue;
    for (const f32 x : {6.5f, 7.5f, 8.5f, 9.0f})
        for (const Vector3f& p : ring(Vector3f{x, 0, 94}, 0.3f, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}))
            tongue.push_back(p);
    const u16 tip = piece({4}, tongue);
    // The face is one surface, the tongue grown out of the jaw's.
    bridge(body, neck);
    bridge(neck, head);
    bridge(neck, chin);
    bridge(chin, jaw);
    bridge(jaw, tip);
    // The eyelid is a lid of its own, and a hero's glow far bigger than the
    // face lies under it: each an island one bone carries alone.
    piece({5}, ring(Vector3f{4.5f, 2.5f, 104}, 0.5f, Vector3f{1, 0, 0}, Vector3f{0, 0, 1}));
    piece({0}, {Vector3f{-100, -100, 0}, Vector3f{100, -100, 0}, Vector3f{100, 100, 0}, Vector3f{-100, 100, 0}});
    geoset.textureCoordinateSets.push_back(std::vector<Vector2f>(geoset.vertexPositions.size(), Vector2f{0, 0}));
    geoset.materialId = 0;
    source.geosets.push_back(geoset);

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    if (!weighted)
        for (wem::Mesh& mesh : document.models[0].meshes)
            mesh.skin = {};
    return document;
}

/// A machine's leg as 3ds Max builds one (Donald.m3, the Thor): a chain of
/// joints that move nothing, hip, knee, ankle and a toe nub, carrying plates
/// that are mesh objects with their pivots left at the neck. The plates are
/// one surface cut into pieces, each moved by its own node alone. The foot's
/// plate pivots at the ankle beside the nub, and an arm's one child is a
/// gauntlet pivoted at the neck.
wem::Document Leg() {
    mdx::Model source;
    source.version = 800;
    source.modelName = "leg";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    source.sequences.push_back(stand);
    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"root", mdx::Node::NO_PARENT, Vector3f{0, 0, 0}}, // 0
        {"hip", 0, Vector3f{0, 0, 100}},                   // 1
        {"knee", 1, Vector3f{0, 0, 55}},                   // 2
        {"ankle", 2, Vector3f{0, 0, 10}},                  // 3
        {"toe", 3, Vector3f{10, 0, 0}},                    // 4
        {"thighPlate", 1, Vector3f{0, 0, 160}},            // 5
        {"shinPlate", 2, Vector3f{0, 0, 160}},             // 6
        {"footPlate", 3, Vector3f{4, 0, 5}},               // 7
        {"arm", 0, Vector3f{40, 0, 122}},                  // 8
        {"gauntlet", 8, Vector3f{0, 0, 160}},              // 9
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node.name = std::get<0>(bones[b]);
        bone.node.objectId = b;
        bone.node.parentId = std::get<1>(bones[b]);
        source.bones.push_back(bone);
        source.pivotPoints.push_back(std::get<2>(bones[b]));
    }
    mdx::Texture texture;
    texture.fileName = "textures/leg.blp";
    source.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    source.materials.push_back(material);

    mdx::Geoset geoset;
    // A plate of rings round @p axis through @p centres, moved by @p bone
    // alone. Returns its first vertex.
    const auto plate = [&](u32 bone, std::vector<Vector3f> centres, f32 radius) {
        const u8 index = static_cast<u8>(geoset.matrixGroups.size());
        geoset.matrixGroups.push_back(1);
        geoset.matrixIndices.push_back(bone);
        const u16 first = static_cast<u16>(geoset.vertexPositions.size());
        for (const Vector3f& c : centres)
            for (i32 k = 0; k < 6; ++k) {
                const f32 a = static_cast<f32>(k) * 3.14159265f / 3.0f;
                geoset.vertexPositions.push_back(c + Vector3f{std::cos(a) * radius, std::sin(a) * radius, 0});
                geoset.vertexNormals.push_back(Vector3f{0, 0, 1});
                geoset.vertexGroups.push_back(index);
            }
        const u16 count = static_cast<u16>(geoset.vertexPositions.size() - first);
        for (u16 k = 1; k + 1 < count; ++k)
            geoset.faces.insert(geoset.faces.end(),
                                {first, static_cast<u16>(first + k), static_cast<u16>(first + k + 1)});
        return first;
    };
    const u16 thigh = plate(5, {Vector3f{0, 0, 60}, Vector3f{0, 0, 75}, Vector3f{0, 0, 90}}, 8.0f);
    const u16 shin = plate(6, {Vector3f{0, 0, 15}, Vector3f{0, 0, 30}, Vector3f{0, 0, 45}}, 6.0f);
    const u16 foot = plate(7, {Vector3f{6, 0, 2}, Vector3f{6, 0, 8}}, 4.0f);
    const u16 hand = plate(9, {Vector3f{40, 0, 105}, Vector3f{40, 0, 120}}, 4.0f);
    // One surface: a face across each pair of plates.
    for (const auto& [a, b] : {std::pair{thigh, shin}, std::pair{shin, foot}, std::pair{thigh, hand}})
        geoset.faces.insert(geoset.faces.end(), {a, static_cast<u16>(a + 1), b});
    geoset.textureCoordinateSets.push_back(std::vector<Vector2f>(geoset.vertexPositions.size(), Vector2f{0, 0}));
    geoset.materialId = 0;
    source.geosets.push_back(geoset);

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    return std::move(*imported.value);
}

u32 Named(const wem::Model& model, const char* name) {
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 Gap(const Matrix44f& a, const Matrix44f& b) {
    f32 worst = 0.0f;
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c)
            worst = std::max(worst, std::abs(a.data[r][c] - b.data[r][c]));
    return worst;
}

} // namespace

TEST_CASE("a display record round-trips through a .wem, and no exporter writes it", "[rigging][display]") {
    wem::Document plain = Face();
    wem::Document shown = plain;
    wem::NodeTree& tree = shown.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n) {
        wem::NodeDisplay& d = tree.nodes[n].display;
        d.shape = static_cast<wem::BoneShape>(n % 3);
        d.color = 0xFF102030u + n;
        d.width = 0.5f + static_cast<f32>(n);
        d.height = 0.25f * static_cast<f32>(n);
        d.taper = 0.125f * static_cast<f32>(n);
        d.fins = static_cast<u8>(n % 8);
        d.finSize = 0.75f;
        d.tip = Vector3f{1.0f, 2.0f, static_cast<f32>(n)};
        d.linked = n % 2 == 0;
        d.source = static_cast<wem::DisplaySource>(n % 3);
        d.helper.shape = static_cast<wem::HelperShape>(n % 7);
        d.helper.width = 1.5f * static_cast<f32>(n);
        d.helper.length = 0.5f;
        d.helper.height = 2.0f + static_cast<f32>(n);
        d.helper.facing = static_cast<u8>(n % 3);
        d.helper.points = static_cast<u8>(3 + n);
        d.helper.inner = 0.25f;
    }
    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(shown);
    REQUIRE_FALSE(bytes.empty());
    wem::Parser parser;
    const std::optional<wem::Document> read = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
    REQUIRE(read.has_value());
    const wem::NodeTree& back = read->models[0].nodes;
    REQUIRE(back.size() == tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        CAPTURE(n);
        CHECK(back.nodes[n].display == tree.nodes[n].display);
    }

    const wem::MdxConverter converter;
    const wem::Result<std::vector<u8>> a = converter.exportToBytes(plain, wem::ProfileId::Wc3Classic);
    const wem::Result<std::vector<u8>> b = converter.exportToBytes(shown, wem::ProfileId::Wc3Classic);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(*a.value == *b.value);
}

TEST_CASE("a bone is unlinked from a parent it shares no vertex with", "[rigging][display]") {
    wem::Document document = Face();
    wem::Model& model = document.models[0];
    edit::EnsureDisplay(model);
    const auto linked = [&](const char* name) { return model.nodes.nodes[Named(model, name)].display.linked; };
    CHECK(linked("root"));       // a root has no parent to be linked to
    CHECK_FALSE(linked("spine")); // the root shares no vertex with it
    CHECK(linked("head"));
    CHECK(linked("jaw"));
    CHECK_FALSE(linked("tongue"));
    CHECK_FALSE(linked("eyelid"));
    for (const wem::Node& node : model.nodes.nodes)
        CHECK(node.display.source == wem::DisplaySource::Skin);

    // Read once: a record already set is the user's to keep.
    model.nodes.nodes[Named(model, "tongue")].display.linked = true;
    edit::EnsureDisplay(model);
    CHECK(linked("tongue"));

    // Nothing weighted says nothing about links.
    wem::Document bare = Face(false);
    edit::EnsureDisplay(bare.models[0]);
    for (const wem::Node& node : bare.models[0].nodes.nodes)
        CHECK(node.display.linked);
}

TEST_CASE("a bone is the size of what it moves, and runs along it", "[rigging][display]") {
    wem::Document document = Face();
    wem::Model& model = document.models[0];
    edit::EnsureDisplay(model);
    const wem::NodeDisplay& tongue = model.nodes.nodes[Named(model, "tongue")].display;
    const wem::NodeDisplay& spine = model.nodes.nodes[Named(model, "spine")].display;
    // The tongue is a few tenths thick and three units long, along +X.
    CHECK(tongue.width > 0.0f);
    CHECK(tongue.width < 0.5f);
    CHECK(tongue.tip.x == Catch::Approx(3.0f).margin(0.5f));
    CHECK(std::abs(tongue.tip.y) < 0.2f);
    CHECK(std::abs(tongue.tip.z) < 0.2f);
    // The spine runs up to its linked child, and is as thick as the body.
    CHECK(spine.width > 3.0f);
    CHECK(spine.width > tongue.width * 10.0f);
    CHECK(spine.tip.z == Catch::Approx(50.0f).margin(1e-3f));
    // A bone carrying a whole island alone is not sized by it: the root's glow
    // is two hundred units across and the eyelid's lid its own. The eyelid ends
    // there, its joint alone; the root, which the skin says nothing more of,
    // runs on to the next joint of its limb, the spine.
    const wem::NodeDisplay& root = model.nodes.nodes[Named(model, "root")].display;
    CHECK(root.width == 0.0f);
    CHECK((root.tip - Vector3f{0, 0, 50}).length() < 1e-3f);
    const wem::NodeDisplay& eyelid = model.nodes.nodes[Named(model, "eyelid")].display;
    CHECK(eyelid.width == 0.0f);
    CHECK(eyelid.tip.length() == 0.0f);
}

TEST_CASE("an unlinked bone is no segment of its parent's, and draws a body of its own", "[rigging][display]") {
    wem::Document document = Face();
    wem::Model& model = document.models[0];
    edit::EnsureDisplay(model);
    const wem::NodeTree& tree = model.nodes;
    const u32 jaw = Named(model, "jaw");
    const u32 tongue = Named(model, "tongue");
    // The jaw's one limb child is unlinked, so the jaw's body is its own.
    CHECK(edit::BodyChildOf(tree, jaw) == wem::kInvalidNode);
    CHECK(edit::SegmentOf(tree, tongue).owner == wem::kInvalidNode);
    // Linked again, the jaw's body runs to it as before.
    wem::NodeTree relinked = tree;
    relinked.nodes[tongue].display.linked = true;
    CHECK(edit::BodyChildOf(relinked, jaw) == tongue);
    CHECK(edit::SegmentOf(relinked, tongue).owner == jaw);

    // Drawn: the tongue's own body out along its tip, picked by itself.
    std::vector<edit::NodeShapeFrame> frames(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        frames[n].frame = wem::ToMatrix(tree.worldBind(n));
        frames[n].unit = 1.0f;
        frames[n].visible = true;
        frames[n].pixel = 0.01f;
    }
    renderer::SceneOverlay overlay;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, frames, {}, wem::kInvalidNode, {}, overlay, &edges);
    const auto picked = std::find_if(edges.begin(), edges.end(), [&](const edit::NodeBodyEdge& e) {
        return e.node == tongue;
    });
    REQUIRE(picked != edges.end());
    const Vector3f end = OriginOf(frames[tongue].frame) + tree.nodes[tongue].display.tip;
    CHECK((picked->b - end).length() < 1e-3f);
    CHECK(picked->halfWidthPx == Catch::Approx(tree.nodes[tongue].display.width / 0.01f).epsilon(1e-3));
}

TEST_CASE("a rigid machine's bones run joint to joint, never from a far pivot to a plate", "[rigging][display]") {
    wem::Document document = Leg();
    wem::Model& model = document.models[0];
    edit::EnsureDisplay(model);
    const wem::NodeTree& tree = model.nodes;
    const auto display = [&](const char* name) { return tree.nodes[Named(model, name)].display; };
    const auto ends = [&](const char* name, Vector3f tip) {
        CAPTURE(name);
        CHECK((display(name).tip - tip).length() < 1e-3f);
    };
    // A plate one piece of a rigid surface does not size its node: no body
    // runs from the neck down to it, nor to the gauntlet.
    for (const char* plate : {"thighPlate", "shinPlate", "footPlate", "gauntlet"}) {
        CAPTURE(plate);
        CHECK(display(plate).width == 0.0f);
        CHECK(display(plate).tip.length() == 0.0f);
    }
    // The joints run on to the next joint of the leg, past the plates pivoted
    // off their meshes; the ankle, whose children both end, to the nub rather
    // than to the plate hung beside it.
    ends("hip", Vector3f{0, 0, -45});
    ends("knee", Vector3f{0, 0, -45});
    ends("ankle", Vector3f{10, 0, -10});
    ends("toe", Vector3f{0, 0, 0});
    // The arm's one child pivots off its mesh: the arm ends where it stands,
    // and the root's limb goes on through the hip alone.
    ends("arm", Vector3f{0, 0, 0});
    ends("root", Vector3f{0, 0, 100});
    // Independent all the same: nothing links them, so each body is its own.
    CHECK_FALSE(display("knee").linked);
    CHECK(edit::BodyChildOf(tree, Named(model, "hip")) == wem::kInvalidNode);

    // Drawn: the hip's body ends at the knee, and is picked as the hip.
    std::vector<edit::NodeShapeFrame> frames(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        frames[n].frame = wem::ToMatrix(tree.worldBind(n));
        frames[n].unit = 1.0f;
        frames[n].visible = true;
        frames[n].pixel = 0.01f;
    }
    renderer::SceneOverlay overlay;
    std::vector<edit::NodeBodyEdge> edges;
    edit::BuildNodeShapes(tree, frames, {}, wem::kInvalidNode, {}, overlay, &edges);
    const u32 hip = Named(model, "hip");
    const auto picked = std::find_if(edges.begin(), edges.end(), [&](const edit::NodeBodyEdge& e) {
        return e.node == hip;
    });
    REQUIRE(picked != edges.end());
    CHECK((picked->b - OriginOf(frames[Named(model, "knee")].frame)).length() < 1e-3f);
}

TEST_CASE("an own colour stands where the kind's ink stood, and a state still repaints it", "[rigging][display]") {
    wem::Node bone;
    bone.kind = wem::NodeKind::Bone;
    bone.resetPayloadForKind();
    const u32 kind = edit::NodeKindColorRgba(bone);
    bone.display.color = 0xFF3366CCu;
    CHECK(edit::NodeKindColorRgba(bone) == 0xFF3366CCu);
    CHECK(edit::NodeKindColorRgba(bone) != kind);
    CHECK(edit::NodeStateColorRgba(bone, edit::NodeEmphasis::Focus, true) == edit::SelectedRgba());
}

TEST_CASE("a gradient runs from the top of the selection's hierarchy to its deepest bones", "[rigging][display]") {
    // root -> spine -> {head -> jaw, eyelid}: Max's Bone Tools colour a chain
    // from its first bone to its last.
    const wem::Document document = Face();
    const wem::Model& model = document.models[0];
    const wem::NodeTree& tree = model.nodes;
    const u32 from = 0xFF0000FFu; // red
    const u32 to = 0xFFFF0000u;   // blue
    // Any order: the tongue, the spine, the head and the jaw.
    const std::vector<u32> chain = {Named(model, "tongue"), Named(model, "spine"), Named(model, "head"),
                                    Named(model, "jaw")};
    const std::vector<u32> colors = edit::GradientColors(tree, chain, from, to);
    REQUIRE(colors.size() == chain.size());
    CHECK(colors[1] == from); // the spine, at the top
    CHECK(colors[0] == to);   // the tongue, deepest
    // The head and the jaw between, a third and two thirds of the way.
    const auto red = [](u32 c) { return static_cast<i32>(c & 0xFFu); };
    CHECK(std::abs(red(colors[2]) - 170) <= 1);
    CHECK(std::abs(red(colors[3]) - 85) <= 1);
    CHECK((colors[2] >> 24) == 0xFFu);
    // Bones that all stand at one depth go in their order.
    const std::vector<u32> siblings = {Named(model, "jaw"), Named(model, "eyelid")}; // both on the head
    const std::vector<u32> even = edit::GradientColors(tree, siblings, from, to);
    CHECK(even[0] == from);
    CHECK(even[1] == to);
    CHECK(edit::GradientColors(tree, std::vector<u32>{Named(model, "head")}, from, to).front() == from);
}

TEST_CASE("a helper is drawn as the gizmo its record names, at its own size", "[rigging][display][helper]") {
    wem::NodeTree tree;
    wem::Node node;
    node.kind = wem::NodeKind::Helper;
    node.resetPayloadForKind();
    const u32 helper = tree.add(node);
    std::vector<edit::NodeShapeFrame> frames(1);
    frames[0].visible = true;
    frames[0].unit = 1.0f;
    frames[0].pixel = 0.001f;
    const auto draw = [&](const wem::HelperDisplay& shown) {
        tree.nodes[helper].display.helper = shown;
        renderer::SceneOverlay overlay;
        std::vector<edit::NodeBodyEdge> edges;
        edit::BuildNodeShapes(tree, frames, {}, wem::kInvalidNode, {}, overlay, &edges);
        Vector3f reach{0, 0, 0};
        for (const edit::NodeBodyEdge& edge : edges) {
            CHECK(edge.node == helper);
            for (const Vector3f& p : {edge.a, edge.b})
                reach = Vector3f{std::max(reach.x, std::abs(p.x)), std::max(reach.y, std::abs(p.y)),
                                 std::max(reach.z, std::abs(p.z))};
        }
        return std::pair{edges.size(), reach};
    };

    // Untouched, it is the dummy's box, one size on screen.
    {
        const auto [lines, reach] = draw({});
        CHECK(lines == 12);
        CHECK(reach.x == Catch::Approx(0.5f));
        CHECK(reach.z == Catch::Approx(0.5f));
    }
    // A box sized in the model: width along X, length along Y, height along Z.
    {
        wem::HelperDisplay box;
        box.width = 4.0f;
        box.length = 2.0f;
        box.height = 6.0f;
        const auto [lines, reach] = draw(box);
        CHECK(lines == 12);
        CHECK(reach.x == Catch::Approx(2.0f));
        CHECK(reach.y == Catch::Approx(1.0f));
        CHECK(reach.z == Catch::Approx(3.0f));
    }
    // Flat shapes lie across the axis they face.
    {
        wem::HelperDisplay circle;
        circle.shape = wem::HelperShape::Circle;
        circle.width = 4.0f;
        circle.facing = 0;
        const auto [lines, reach] = draw(circle);
        CHECK(lines == 32);
        CHECK(reach.x < 1e-4f);
        CHECK(reach.y == Catch::Approx(2.0f));
        CHECK(reach.z == Catch::Approx(2.0f).margin(1e-3f));
    }
    {
        wem::HelperDisplay star;
        star.shape = wem::HelperShape::Star;
        star.width = 2.0f;
        star.points = 6;
        const auto [lines, reach] = draw(star);
        CHECK(lines == 12);
        CHECK(reach.z < 1e-4f);
        CHECK(reach.y == Catch::Approx(1.0f));
    }
    // The rest, by their line counts.
    const std::pair<wem::HelperShape, usize> kLines[] = {{wem::HelperShape::Square, 4},
                                                         {wem::HelperShape::Sphere, 72},
                                                         {wem::HelperShape::Cross, 3},
                                                         {wem::HelperShape::Diamond, 12}};
    for (const auto& [shape, count] : kLines) {
        CAPTURE(static_cast<i32>(shape));
        wem::HelperDisplay shown;
        shown.shape = shape;
        shown.width = 1.0f;
        CHECK(draw(shown).first == count);
    }
}

TEST_CASE("Rigging moves a joint and leaves its children where they stand", "[rigging][move]") {
    wem::Document document = Face();
    wem::NodeTree& tree = document.models[0].nodes;
    const u32 head = Named(document.models[0], "head");
    std::vector<Matrix44f> before(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        before[n] = wem::ToMatrix(tree.worldBind(n));
    const edit::RigMove move = edit::BeginRigMove(tree, std::span<const u32>(&head, 1));
    CHECK(move.kept.size() == 2u); // the jaw and the eyelid
    const edit::NodeRestEdit moved = edit::ApplyRigMove(tree, move, Matrix44f::translation(Vector3f{3, -2, 5}));
    CHECK_FALSE(edit::MakeRestEdit(moved.before, tree).empty());
    for (u32 n = 0; n < tree.size(); ++n) {
        CAPTURE(n);
        const Vector3f want = n == head ? OriginOf(before[n]) + Vector3f{3, -2, 5} : OriginOf(before[n]);
        CHECK((tree.worldBind(n).translation - want).length() < 1e-4f);
        // The exporter's pivot agrees with what is drawn.
        CHECK((tree.nodes[n].pivot - want).length() < 1e-4f);
    }
    // Undone, everything is where it was.
    edit::Undo(tree, moved);
    for (u32 n = 0; n < tree.size(); ++n)
        CHECK(Gap(wem::ToMatrix(tree.worldBind(n)), before[n]) < 1e-5f);
}

TEST_CASE("Rigging under the pose moves the posed joint and nothing it carries", "[rigging][repose]") {
    wem::Document document = Face();
    wem::Model& model = document.models[0];
    const u32 head = Named(model, "head");
    const u32 jaw = Named(model, "jaw");
    edit::AddReposeSlot(model);
    REQUIRE(edit::WriteReposeDelta(model, Named(model, "spine"),
                                   wem::PoseDelta{Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.4f), Vector3f{1, 0, 2}}));
    REQUIRE(edit::WriteReposeDelta(model, head,
                                   wem::PoseDelta{Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.6f), Vector3f{0, 2, -1}}));
    REQUIRE(edit::WriteReposeDelta(model, jaw,
                                   wem::PoseDelta{Quaternion::from_axis_angle(Vector3f{0, 0, 1}, -0.3f), Vector3f{}}));
    REQUIRE(edit::RigReposeRefusal(model) == nullptr);
    const edit::NodePose press = edit::PoseRepose(document, 0);

    const Vector3f step{2.0f, -1.5f, 3.0f};
    const edit::RigReposeMove move = edit::BeginRigReposeMove(model, press, std::span<const u32>(&head, 1));
    REQUIRE_FALSE(move.rest.empty());
    edit::ApplyRigReposeMove(model, move, step);
    const edit::NodePose after = edit::PoseRepose(document, 0);
    REQUIRE(after.skin.size() == press.skin.size());
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        CAPTURE(n);
        // Every skin matrix as it was: the mesh does not move.
        CHECK(Gap(after.skin[n], press.skin[n]) < 1e-3f);
        // Every joint where it stood, but the one moved, which moved by the step.
        const Vector3f want = OriginOf(press.frame[n]) + (n == head ? step : Vector3f{0, 0, 0});
        CHECK((OriginOf(after.frame[n]) - want).length() < 1e-3f);
    }
}

// What the fit makes of one model: WDX_DISPLAY_DUMP=<.wem, .mdx or .m3> names it.
TEST_CASE("the display records a model is opened with", "[.display-dump]") {
    const char* path = std::getenv("WDX_DISPLAY_DUMP");
    REQUIRE(path != nullptr);
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::string name(path);
    const auto endsWith = [&](const char* tail) {
        const std::string t(tail);
        return name.size() >= t.size() && name.compare(name.size() - t.size(), t.size(), t) == 0;
    };
    std::optional<wem::Document> document;
    if (endsWith(".mdx") || endsWith(".m3")) {
        const std::span<const u8> data(bytes.data(), bytes.size());
        wem::Result<wem::Document> imported = endsWith(".m3") ? wem::M3Converter().importFromBytes(data)
                                                               : wem::MdxConverter().importFromBytes(data);
        REQUIRE(imported.ok());
        document = std::move(*imported.value);
    } else {
        document = wem::Parser().parse(std::span<const u8>(bytes.data(), bytes.size()));
    }
    REQUIRE(document.has_value());
    wem::Model& model = document->models[0];
    for (wem::Node& node : model.nodes.nodes)
        node.display = {};
    edit::EnsureDisplay(model);
    const wem::NodeTree& tree = model.nodes;
    // Per bone, the vertices it moves at all, and those it shares with its parent.
    std::vector<u32> moves(tree.size(), 0), shared(tree.size(), 0);
    for (const wem::Mesh& mesh : model.meshes)
        for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
            const auto influences = mesh.skin.forVertex(v);
            for (const wem::geom::Influence& one : influences) {
                if (one.weight <= 0.0f || one.bone >= tree.size())
                    continue;
                ++moves[one.bone];
                for (const wem::geom::Influence& other : influences)
                    if (other.weight > 0.0f && other.bone == tree.nodes[one.bone].parent)
                        ++shared[one.bone];
            }
        }
    for (u32 n = 0; n < tree.size(); ++n) {
        const wem::Node& node = tree.nodes[n];
        if (node.kind != wem::NodeKind::Bone)
            continue;
        const u32 parent = node.parent;
        std::printf("%3u %-28s parent %-26s moves %5u shares %5u linked %d width %7.3f tip %7.3f body %s\n", n,
                    node.name.c_str(), parent < tree.size() ? tree.nodes[parent].name.c_str() : "-", moves[n],
                    shared[n], node.display.linked ? 1 : 0,
                    node.display.width, node.display.tip.length(),
                    edit::BodyChildOf(tree, n) < tree.size() ? tree.nodes[edit::BodyChildOf(tree, n)].name.c_str() : "-");
    }
}

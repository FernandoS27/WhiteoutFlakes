// S6 — the Skin workspace's journal (EDIT_MODE_SKIN_DESIGN.md §13.1).
//
// Four claims, in the plan's order:
//
//   1. one gesture is one entry — a command over a selection, however many
//      meshes and vertices it reaches, and a gesture that changed nothing is no
//      entry at all;
//   2. every setup kind undoes and redoes to a byte-identical reflection, which
//      is what `SameReflected` over the whole document means;
//   3. a mixed history — weights, locks, and the other workspaces' kinds —
//      undoes to the start;
//   4. the primary bone follows a removal.
//
// Everything is driven through `EditSession`, the way the ribbon drives it.

#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/skin_edits.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/writer.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

/// A quad at @p x, bound wholly to @p bone.
mdx::Geoset Quad(f32 x, u32 bone) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0},
                              Vector3f{x, 1, 0}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(
        {Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    geoset.matrixIndices = {bone};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(4, 0);
    return geoset;
}

/// Two quads, four bones in a chain, one helper. Two meshes so that a command
/// across both is still one entry.
mdx::Model MakeMdx() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "skinedits";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);

    for (u32 b = 0; b < 4; ++b) {
        mdx::Bone bone;
        bone.node.name = "bone" + std::to_string(b);
        bone.node.objectId = static_cast<i32>(b);
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : static_cast<i32>(b - 1);
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, static_cast<f32>(b)});
    }
    mdx::Helper helper;
    helper.node.name = "helper";
    helper.node.objectId = 4;
    helper.node.parentId = 0;
    model.helpers.push_back(helper);
    model.pivotPoints.push_back(Vector3f{5, 0, 0});

    model.geosets.push_back(Quad(0.0f, 0));
    model.geosets.push_back(Quad(10.0f, 1));
    return model;
}

wem::Document Import() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeMdx());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct Fixture {
    edit::EditSession session{Import(), wem::ProfileId::Wc3Classic};
    std::vector<skinning::PointTable> tables;

    Fixture() {
        Rebuild();
        session.SkinPicks().Resize(static_cast<u32>(Model().meshes.size()));
    }

    void Rebuild() {
        tables.clear();
        for (const wem::Mesh& mesh : Model().meshes)
            tables.push_back(skinning::BuildPointTable(mesh));
    }

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[session.ModelIndex()];
    }
    std::span<const skinning::PointTable> Points() const {
        return tables;
    }

    /// Select every vertex of @p mesh, which is what Select All does for it.
    void SelectAll(u32 mesh) {
        std::vector<u32> all(Model().meshes[mesh].vertexCount());
        for (u32 v = 0; v < all.size(); ++v)
            all[v] = v;
        session.SkinPicks().Of(mesh).SetAll(all);
    }

    /// Run @p request and commit it, as a ribbon button does.
    edit::SkinRun Run(const edit::SkinOpRequest& request) {
        edit::SkinRun run = edit::RunSkin(Model(), session.SkinPicks(), Points(), request);
        if (!run.edit.empty())
            session.Commit(run.edit);
        if (!run.setup.empty())
            session.Commit(run.setup);
        return run;
    }
};

f32 WeightOn(const wem::Mesh& mesh, u32 vertex, u32 bone) {
    for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
        if (influence.bone == bone)
            return influence.weight;
    }
    return 0.0f;
}

constexpr u32 kBone0 = 0;
constexpr u32 kBone1 = 1;
constexpr u32 kBone2 = 2;
constexpr u32 kHelper = 4;

} // namespace

// ---- 1. One gesture is one entry ---------------------------------------------

TEST_CASE("S6 one command over two meshes is one entry", "[skin_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    f.SelectAll(0);
    f.SelectAll(1);

    const usize before = f.session.JournalSize();
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    const edit::SkinRun run = f.Run(request);

    CHECK(f.session.JournalSize() == before + 1);
    // Both meshes moved, in the one entry.
    REQUIRE(run.edit.meshes.size() == 2u);
    CHECK(run.result.changed == 8u);
    for (u32 mesh = 0; mesh < 2; ++mesh) {
        for (u32 v = 0; v < 4; ++v)
            CHECK(WeightOn(f.Model().meshes[mesh], v, kBone2) == Catch::Approx(1.0f));
    }

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
    f.session.Redo();
    CHECK(WeightOn(f.Model().meshes[0], 0, kBone2) == Catch::Approx(1.0f));
    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("S6 a command that changes nothing is no entry", "[skin_edits]") {
    Fixture f;
    f.SelectAll(0);

    // Mesh 0 already goes wholly to bone 0, so Rigid to bone 0 writes the same
    // numbers back and the gesture is not journalled.
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone0;
    const usize before = f.session.JournalSize();
    const edit::SkinRun run = f.Run(request);
    CHECK(run.edit.empty());
    CHECK(f.session.JournalSize() == before);
    // The operation still REPORTS the points it visited: "nothing moved" and
    // "nothing was in scope" are different answers.
    CHECK(run.result.changed == 4u);
}

TEST_CASE("S6 a command is refused with the reason, and writes nothing",
          "[skin_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();

    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;

    // Nothing selected.
    CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).refusal ==
          edit::SkinRefusal::NoSelection);

    f.SelectAll(0);
    SECTION("no bone") {
        request.bone = wem::kInvalidNode;
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).refusal ==
              edit::SkinRefusal::NoBone);
    }
    SECTION("a helper takes no new weight") {
        request.bone = kHelper;
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).refusal ==
              edit::SkinRefusal::NotABone);
    }
    SECTION("a locked bone") {
        f.Model().nodes.nodes[kBone2].skin.locked = true;
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).refusal ==
              edit::SkinRefusal::BoneLocked);
    }
    SECTION("every point locked") {
        edit::SkinOpRequest lock;
        lock.op = edit::SkinOp::Lock;
        f.Run(lock);
        const edit::SkinCommandCheck check =
            edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request);
        CHECK(check.refusal == edit::SkinRefusal::AllLocked);
        CHECK(check.points == 0u);
        // And Lock again has nothing to do, which is its own refusal.
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), lock).refusal ==
              edit::SkinRefusal::NoChange);
    }
    SECTION("Replace needs a second bone, and not the same one") {
        request.op = edit::SkinOp::Replace;
        request.bone = kBone0;
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).refusal ==
              edit::SkinRefusal::NoTarget);
        request.target = kBone0;
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).refusal ==
              edit::SkinRefusal::SameBone);
        request.target = kBone1;
        CHECK(edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).ok());
    }

    // Whatever the refusal, the document is where it started and the journal is
    // empty: `RunSkin` asks before it captures.
    const usize before = f.session.JournalSize();
    f.Run(request);
    if (!edit::CanRunSkin(f.Model(), f.session.SkinPicks(), f.Points(), request).ok()) {
        CHECK(f.session.JournalSize() == before);
    }
}

TEST_CASE("S6 a command writes every member of a point, not only what was picked",
          "[skin_edits]") {
    Fixture f;
    // Weld two of mesh 0's corners into one point by placing them together, the
    // way a UV seam does, and pick only one of the two.
    wem::Mesh& mesh = f.Model().meshes[0];
    const std::span<Vector3f> positions =
        mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    REQUIRE(positions.size() == 4u);
    positions[3] = positions[0];
    f.Rebuild();

    const skinning::PointTable& table = f.tables[0];
    REQUIRE(table.membersOf(table.pointOfVertex(0)).size() == 2u);

    f.session.SkinPicks().Of(0).SetAll(std::vector<u32>{0});
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    const edit::SkinRun run = f.Run(request);

    // Vertex 3 moved too, and the entry holds it — an undo that missed it would
    // leave the seam half-written.
    CHECK(WeightOn(mesh, 3, kBone2) == Catch::Approx(1.0f));
    REQUIRE(run.edit.meshes.size() == 1u);
    CHECK(run.edit.meshes.front().vertices.size() == 2u);
}

// ---- 2. Every setup kind undoes and redoes --------------------------------------

TEST_CASE("S6 every setup kind undoes and redoes to the same reflection",
          "[skin_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    wem::Model& model = f.Model();

    const auto roundTrip = [&](auto write) {
        edit::SkinSetupCapture capture;
        write(capture);
        edit::SkinSetupEdit entry = edit::MakeSkinSetupEdit(model, std::move(capture));
        REQUIRE_FALSE(entry.empty());
        const wem::Document after = f.Doc();
        CHECK(f.session.Commit(entry));
        f.session.Undo();
        CHECK(wem::SameReflected(f.Doc(), original));
        f.session.Redo();
        CHECK(wem::SameReflected(f.Doc(), after));
        f.session.Undo();
        CHECK(wem::SameReflected(f.Doc(), original));
    };

    SECTION("a bone lock") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            const std::vector<u32> nodes{kBone1};
            edit::CaptureSkinNodes(capture, model, nodes);
            model.nodes.nodes[kBone1].skin.locked = true;
        });
    }
    SECTION("an envelope") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            const std::vector<u32> nodes{kBone1};
            edit::CaptureSkinNodes(capture, model, nodes);
            wem::Envelope envelope;
            envelope.innerStart = 1.0f;
            envelope.outerEnd = 4.0f;
            envelope.falloff = wem::EnvelopeFalloff::Gaussian;
            model.nodes.nodes[kBone1].skin.envelope = envelope;
        });
    }
    SECTION("a joint") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            const std::vector<u32> nodes{kBone2};
            edit::CaptureSkinNodes(capture, model, nodes);
            wem::Joint joint;
            joint.motion = wem::JointMotion::Twist;
            joint.axis = wem::JointAxis::Along;
            joint.low = -90.0f;
            model.nodes.nodes[kBone2].skin.joint = joint;
        });
    }
    SECTION("a mirror override") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            const std::vector<u32> nodes{kBone1};
            edit::CaptureSkinNodes(capture, model, nodes);
            model.nodes.nodes[kBone1].skin.mirror = kBone2;
        });
    }
    SECTION("a test pose, which resizes every node") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            edit::CaptureSkinPoses(capture, model);
            edit::CaptureSkinAllNodes(capture, model);
            wem::TestPose pose;
            pose.name = "aim high";
            model.testPoses.push_back(pose);
            for (wem::Node& node : model.nodes.nodes) {
                wem::PoseDelta delta;
                delta.translation = Vector3f{0, 0, 3};
                node.skin.poseDeltas.push_back(delta);
            }
        });
    }
    SECTION("a vertex lock, which is a layer") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            edit::CaptureSkinLayer(capture, model, 0, wem::geom::names::kSkinLocked);
            const std::vector<u32> scope{0, 1};
            skinning::SetPointsLocked(model.meshes[0], f.tables[0], scope, true);
        });
    }
    SECTION("a saved selection, which is another layer") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            const std::string layer = wem::geom::selectionLayer("left arm");
            edit::CaptureSkinLayer(capture, model, 1, layer);
            const std::span<u8> flags = model.meshes[1].attributes.getOrCreate<u8>(
                layer, wem::geom::Domain::Vertex, wem::geom::AttrType::Bool);
            REQUIRE(flags.size() == 4u);
            flags[2] = 1;
        });
    }
    SECTION("a classic pin, which is the layer a file DOES read") {
        roundTrip([&](edit::SkinSetupCapture& capture) {
            edit::CaptureSkinLayer(capture, model, 0, wem::geom::names::kClassicBones);
            const std::span<u16> pins = model.meshes[0].attributes.getOrCreate<u16>(
                wem::geom::names::kClassicBones, wem::geom::Domain::Vertex,
                wem::geom::AttrType::U16);
            REQUIRE(pins.size() == 4u);
            pins[1] = static_cast<u16>(kBone2);
        });
    }
}

TEST_CASE("S6 a lock is one entry that puts the layer back where it was",
          "[skin_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    f.SelectAll(0);

    edit::SkinOpRequest lock;
    lock.op = edit::SkinOp::Lock;
    const edit::SkinRun locked = f.Run(lock);
    CHECK(locked.result.changed == 4u);
    REQUIRE_FALSE(locked.setup.empty());
    // The mesh had no `skinLocked` layer at all, so the entry's `before` is
    // absent and its undo has to REMOVE the layer rather than zero it.
    CHECK_FALSE(locked.setup.layers.front().before.has_value());
    CHECK(locked.setup.layers.front().after.has_value());

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.Model().meshes[0].attributes.layer(wem::geom::names::kSkinLocked,
                                               wem::geom::Domain::Vertex) == nullptr);

    f.session.Redo();
    for (u32 point = 0; point < f.tables[0].pointCount; ++point)
        CHECK(skinning::PointLocked(f.Model().meshes[0], f.tables[0], point));

    // And Unlock is its own entry, back to the layer being all zero — not to
    // the layer being gone, which is a different document.
    edit::SkinOpRequest unlock;
    unlock.op = edit::SkinOp::Unlock;
    const edit::SkinRun freed = f.Run(unlock);
    CHECK(freed.result.changed == 4u);
    CHECK(freed.setup.layers.front().before.has_value());
    for (u32 point = 0; point < f.tables[0].pointCount; ++point)
        CHECK_FALSE(skinning::PointLocked(f.Model().meshes[0], f.tables[0], point));
}

// ---- 3. A mixed history undoes to the start -------------------------------------

TEST_CASE("S6 a mixed history undoes to the start", "[skin_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    wem::Model& model = f.Model();
    f.SelectAll(0);

    // A weight command, a bone lock, a vertex lock, another weight command, and
    // one of another workspace's kinds in the middle of them.
    edit::SkinOpRequest rigid;
    rigid.op = edit::SkinOp::Rigid;
    rigid.bone = kBone2;
    f.Run(rigid);

    {
        // Bone 0, which neither mesh binds by now: mesh 0 was just sent to bone
        // 2 and mesh 1 came in on bone 1. Locking a bone that DOES hold a point
        // whole would refuse the later Set, which is §6.1 working rather than a
        // mixed history.
        edit::SkinSetupCapture capture;
        const std::vector<u32> nodes{kBone0};
        edit::CaptureSkinNodes(capture, model, nodes);
        model.nodes.nodes[kBone0].skin.locked = true;
        f.session.Commit(edit::MakeSkinSetupEdit(model, std::move(capture)));
    }

    {
        edit::NodeRestEdit moved;
        moved.before.push_back(edit::CaptureNodeRest(model.nodes, kBone2));
        model.nodes.nodes[kBone2].local.translation = Vector3f{1, 2, 3};
        moved.after.push_back(edit::CaptureNodeRest(model.nodes, kBone2));
        f.session.Commit(moved);
    }

    edit::SkinOpRequest lock;
    lock.op = edit::SkinOp::Lock;
    f.Run(lock);

    f.session.SkinPicks().Of(0).Clear();
    f.SelectAll(1);
    edit::SkinOpRequest set;
    set.op = edit::SkinOp::Set;
    set.bone = kBone2;
    set.value = 0.25f;
    f.Run(set);

    CHECK(f.session.JournalSize() == 5u);
    while (f.session.CanUndo())
        f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));

    // And forward again, to exactly where it was left.
    const wem::Document end = [&] {
        while (f.session.CanRedo())
            f.session.Redo();
        return f.Doc();
    }();
    CHECK(WeightOn(f.Model().meshes[0], 0, kBone2) == Catch::Approx(1.0f));
    CHECK(WeightOn(f.Model().meshes[1], 0, kBone2) == Catch::Approx(0.25f));
    while (f.session.CanUndo())
        f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), original));
    while (f.session.CanRedo())
        f.session.Redo();
    CHECK(wem::SameReflected(f.Doc(), end));
}

// ---- 4. The primary bone follows a removal ---------------------------------------

TEST_CASE("S6 the primary bone follows a node removal", "[skin_edits]") {
    Fixture f;
    f.session.SetPrimaryBone(kBone2);
    REQUIRE(f.session.PrimaryBone() == kBone2);

    // Removing an earlier node renumbers everything after it, and the primary
    // bone is a node index like any other.
    f.session.Selection().Set(kBone1);
    REQUIRE(f.session.RemoveSelected());
    CHECK(f.session.PrimaryBone() == kBone1);

    f.session.Undo();
    CHECK(f.session.PrimaryBone() == kBone2);

    // Removing the primary bone itself leaves no primary rather than a stale
    // index that now names another bone.
    f.session.SetPrimaryBone(kBone2);
    f.session.Selection().Set(kBone2);
    REQUIRE(f.session.RemoveSelected());
    CHECK(f.session.PrimaryBone() == wem::kInvalidNode);
}

// ---- The saved setup survives the file ------------------------------------------

TEST_CASE("S6 a lock and a saved set survive a .wem round trip", "[skin_edits]") {
    // SK2's by-hand check, as a gate instead: a lock made through the workspace
    // is a vertex layer in the document, and Save As `.wem` writes the
    // document. The library's own round trip (`wem_skin_setup_test`) holds the
    // layer; what this holds is that the COMMAND puts it where that round trip
    // will find it, on every member of every selected point.
    Fixture f;
    f.SelectAll(0);

    edit::SkinOpRequest lock;
    lock.op = edit::SkinOp::Lock;
    REQUIRE(f.Run(lock).result.changed == 4u);

    // And a saved selection, the other half of §3.7's storage.
    const std::string layer = wem::geom::selectionLayer("Turret");
    {
        edit::SkinSetupCapture capture;
        edit::CaptureSkinLayer(capture, f.Model(), 1, layer);
        const std::span<u8> flags = f.Model().meshes[1].attributes.getOrCreate<u8>(
            layer, wem::geom::Domain::Vertex, wem::geom::AttrType::Bool);
        flags[0] = 1;
        flags[2] = 1;
        REQUIRE(f.session.Commit(edit::MakeSkinSetupEdit(f.Model(), std::move(capture))));
    }

    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(f.Doc());
    REQUIRE_FALSE(bytes.empty());
    wem::Parser parser;
    const std::optional<wem::Document> reread = parser.parse(bytes);
    REQUIRE(reread.has_value());
    REQUIRE(reread->models.size() == 1u);
    const wem::Model& back = reread->models.front();

    const std::span<const u8> locks =
        back.meshes[0].attributes.get<u8>(wem::geom::names::kSkinLocked, wem::geom::Domain::Vertex);
    REQUIRE(locks.size() == 4u);
    for (u32 v = 0; v < 4; ++v)
        CHECK(locks[v] == 1);

    const std::span<const u8> set =
        back.meshes[1].attributes.get<u8>(layer, wem::geom::Domain::Vertex);
    REQUIRE(set.size() == 4u);
    CHECK(set[0] == 1);
    CHECK(set[1] == 0);
    CHECK(set[2] == 1);

    // And the lock is honoured after the reopen: a command over those points
    // is refused, which is the whole reason the flag is saved.
    edit::EditSession reopened(*reread, wem::ProfileId::Wc3Classic);
    reopened.SkinPicks().Resize(static_cast<u32>(back.meshes.size()));
    std::vector<u32> all(back.meshes[0].vertexCount());
    for (u32 v = 0; v < all.size(); ++v)
        all[v] = v;
    reopened.SkinPicks().Of(0).SetAll(all);
    edit::SkinOpRequest rigid;
    rigid.op = edit::SkinOp::Rigid;
    rigid.bone = kBone2;
    CHECK(edit::CanRunSkin(reopened.Document().models[0], reopened.SkinPicks(),
                           reopened.AllPoints(), rigid)
              .refusal == edit::SkinRefusal::AllLocked);
}

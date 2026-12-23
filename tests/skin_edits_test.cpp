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
//   4. the primary bone follows a removal;
//   5. a step says which meshes' WEIGHTS it moved, which is the only way the
//      live skin (§11.6) can follow an undo: the journal rewrites the buffer,
//      and nothing rebuilds the picture from it inside the budget;
//   6. a heavy run (Heat, Geodesic: §8.1) is one entry when it lands, and none
//      when it was cancelled or the document moved on while it ran.
//   7. what the review of 2026-09-22 found: a paste, a quantize, an undo and
//      the pose strip each following what the document now is.
//   8. what the UX pass added (EDIT_MODE_SKIN_UX_PLAN.md U3): Smooth writes
//      only the selection and no lock, and Mirror takes its source from a
//      selection on one side of the plane.
//
// Everything is driven through `EditSession`, the way the ribbon drives it.

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/mesh_edits.h"
#include "edit/node_edits.h"
#include "edit/skin_edits.h"
#include "edit/skin_pose.h"
#include "edit/skin_state.h"
#include "edit/skin_view.h"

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
#include <bit>
#include <string>
#include <utility>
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
    // And the status line says so: "4 points written" for four points that
    // moved nowhere was the review's finding of 2026-09-22. An empty scope never
    // gets here -- `CanRunSkin` refuses it first, with its own reason -- so 0
    // means "nothing moved" and nothing else.
    CHECK(run.result.changed == 0u);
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


// ---- The classic file (EDIT_MODE_SKIN_DESIGN.md §12.6) -----------------------
//
// Four claims: Quantize writes what the classic file already held and so leaves
// its output alone; a pin changes the classic groups and nothing else; the
// tolerance set finds the blended elbow of a posed fixture and none of its
// rigid points; and at rest it finds nothing, because at rest the two skins put
// every vertex in the same place.

namespace {

/// Every mesh's classic reading, as the panel keeps it.
std::vector<wem::WrittenSkin> ClassicOf(const wem::Document& document) {
    const wem::MdxConverter converter;
    std::vector<wem::WrittenSkin> out;
    for (u32 m = 0; m < document.models.front().meshes.size(); ++m)
        out.push_back(converter.writtenSkin(document, 0, wem::ProfileId::Wc3Classic, m,
                                            wem::ProfileId::Wc3Classic));
    return out;
}

edit::WrittenSkins AsWritten(std::vector<wem::WrittenSkin> meshes) {
    edit::WrittenSkins out;
    out.classic = true;
    out.meshes = std::move(meshes);
    out.prints.assign(out.meshes.size(), 0);
    return out;
}

/// What the classic file binds, as a flat comparable list per vertex.
std::vector<std::vector<std::pair<u32, u32>>> ClassicBytes(const wem::WrittenSkin& written) {
    std::vector<std::vector<std::pair<u32, u32>>> out;
    for (const wem::WrittenGeosetSkin& geoset : written.geosets) {
        for (usize v = 0; v < geoset.influences.size(); ++v) {
            std::vector<std::pair<u32, u32>> row;
            for (const wem::WrittenInfluence& one : geoset.influences[v])
                row.push_back({one.node, static_cast<u32>(one.weight * 1000.0f + 0.5f)});
            out.push_back(std::move(row));
        }
    }
    return out;
}

} // namespace

TEST_CASE("S6 Quantize leaves the classic output byte-identical", "[skin_edits]") {
    Fixture f;
    // A blend the classic file cannot hold exactly: 0.8/0.2 snaps to one bone
    // or to an even pair, and either way the document and the file disagree
    // until Quantize is run.
    const std::vector<wem::geom::Influence> weights1{{kBone0, 0.8f}, {kBone1, 0.2f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 1, weights1);
    const std::vector<wem::geom::Influence> weights2{{kBone0, 0.6f}, {kBone1, 0.4f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 2, weights2);
    f.Rebuild();
    const std::vector<std::vector<std::pair<u32, u32>>> before =
        ClassicBytes(ClassicOf(f.Doc())[0]);

    f.SelectAll(0);
    const usize entries = f.session.JournalSize();
    edit::SkinEdit made = edit::QuantizeToClassic(f.Model(), f.session.SkinPicks(), f.Points(),
                                                  ClassicOf(f.Doc()));
    REQUIRE_FALSE(made.empty());
    f.session.Commit(std::move(made));
    CHECK(f.session.JournalSize() == entries + 1);

    // The file holds exactly what it held: the document now SAYS it, which is
    // the whole point (§12.6).
    CHECK(ClassicBytes(ClassicOf(f.Doc())[0]) == before);
    // And running it again changes nothing, because the quantizer snaps an
    // equal split over m bones to those same m.
    const edit::SkinEdit again = edit::QuantizeToClassic(f.Model(), f.session.SkinPicks(),
                                                         f.Points(), ClassicOf(f.Doc()));
    CHECK(again.empty());
}

TEST_CASE("S6 a pin changes the classic groups and only those", "[skin_edits]") {
    Fixture f;
    const std::vector<wem::geom::Influence> weights3{{kBone0, 0.8f}, {kBone1, 0.2f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 1, weights3);
    f.Rebuild();
    const wem::MdxConverter converter;
    const wem::WrittenSkin reforgedBefore =
        converter.writtenSkin(f.Doc(), 0, wem::ProfileId::Wc3Reforged, 0);
    const std::vector<std::vector<std::pair<u32, u32>>> classicBefore =
        ClassicBytes(ClassicOf(f.Doc())[0]);

    // Pin that vertex to its two heaviest bones. A pin counts bones instead of
    // naming them, so it cannot go stale (§12.6).
    const std::span<u16> pins = f.Model().meshes[0].attributes.getOrCreate<u16>(
        wem::geom::names::kClassicBones, wem::geom::Domain::Vertex, wem::geom::AttrType::U16);
    REQUIRE(pins.size() == 4u);
    pins[1] = 2;

    // The classic file moved: the vertex now carries an even pair rather than
    // whatever the automatic snap chose.
    const std::vector<std::vector<std::pair<u32, u32>>> classicAfter =
        ClassicBytes(ClassicOf(f.Doc())[0]);
    CHECK(classicAfter != classicBefore);
    bool paired = false;
    for (const std::vector<std::pair<u32, u32>>& row : classicAfter)
        paired = paired || row.size() == 2u;
    CHECK(paired);

    // The Reforged file did not: pins are read by `writtenSkin` for Wc3Classic
    // and by nothing else (§12.6).
    const wem::WrittenSkin reforgedAfter =
        converter.writtenSkin(f.Doc(), 0, wem::ProfileId::Wc3Reforged, 0);
    CHECK(ClassicBytes(reforgedAfter) == ClassicBytes(reforgedBefore));
    // And neither did the document's own weights.
    const std::span<const wem::geom::Influence> held = f.Model().meshes[0].skin.forVertex(1);
    REQUIRE(held.size() == 2u);
    CHECK(held.front().weight == Catch::Approx(0.8f));
}

TEST_CASE("S6 the tolerance set is empty at rest and finds the blend when posed",
          "[skin_edits]") {
    Fixture f;
    // Vertex 1 is the elbow: 0.8 on bone 0, 0.2 on bone 1. The others are
    // rigid on bone 0, so nothing the classic snap does can move them.
    const std::vector<wem::geom::Influence> weights4{{kBone0, 0.8f}, {kBone1, 0.2f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 1, weights4);
    f.Rebuild();
    const edit::WrittenSkins classic = AsWritten(ClassicOf(f.Doc()));
    const f32 tolerance = edit::DefaultClassicTolerance(f.Model());
    CHECK(tolerance > 0.0f);

    // At rest every skin matrix is the identity, so the two answers are the
    // same point and the set is empty however the weights differ (§12.6).
    const edit::ClassicPoints atRest =
        edit::TolerancePoints(f.Model(), classic, {}, f.Points(), tolerance);
    CHECK_FALSE(atRest.Any());

    // Bend bone 1 by 90 degrees about Z. About X the quad's vertices sit ON the
    // axis and do not move at all, which would prove nothing: the axis has to
    // be one the surface actually swings about.
    std::vector<Matrix44f> skin(f.Model().nodes.size(), Matrix44f::identity());
    skin[kBone1] = Matrix44f::rotation(Quaternion::from_axis_angle(Vector3f{0, 0, 1},
                                                                   3.14159265f * 0.5f))
                       .transpose();
    const edit::ClassicPoints posed =
        edit::TolerancePoints(f.Model(), classic, skin, f.Points(), tolerance);
    REQUIRE(posed.meshes.size() >= 1u);
    const std::vector<u32>& found = posed.meshes[0];
    REQUIRE_FALSE(found.empty());
    CHECK(std::find(found.begin(), found.end(), 1u) != found.end());
    // And none of the rigid ones: they go to bone 0 in both readings.
    CHECK(std::find(found.begin(), found.end(), 0u) == found.end());
    CHECK(std::find(found.begin(), found.end(), 3u) == found.end());
}


// ---- 5. A step says what the live skin has to re-send -------------------------

TEST_CASE("S6 an undone command names the meshes whose weights moved", "[skin_edits]") {
    Fixture f;
    f.SelectAll(0);
    f.SelectAll(1);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    f.Run(request);

    const u32 serial = f.session.StepSerial();
    REQUIRE(f.session.Undo());
    // The serial moves for every step, so a per-frame reader notices one it
    // never saw the return value of -- the ribbon button and Ctrl+Z alike.
    CHECK(f.session.StepSerial() != serial);
    // Both meshes, ascending: the scope §11.6 re-sends.
    const std::vector<u32> undone = f.session.SteppedSkinMeshes();
    CHECK(undone == std::vector<u32>{0u, 1u});

    const u32 afterUndo = f.session.StepSerial();
    REQUIRE(f.session.Redo());
    CHECK(f.session.StepSerial() != afterUndo);
    CHECK(f.session.SteppedSkinMeshes() == std::vector<u32>{0u, 1u});
}

TEST_CASE("S6 a step that wrote one mesh names one", "[skin_edits]") {
    Fixture f;
    f.SelectAll(1);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    f.Run(request);

    REQUIRE(f.session.Undo());
    CHECK(f.session.SteppedSkinMeshes() == std::vector<u32>{1u});
}

TEST_CASE("S6 a step that wrote no weight names no mesh", "[skin_edits]") {
    Fixture f;
    // A lock is a setup edit: the saved setup, not a weight. Nothing to send.
    wem::NodeSkinSetup& setup = f.Model().nodes.nodes[kBone1].skin;
    edit::SkinSetupCapture capture;
    const std::vector<u32> nodes{kBone1};
    edit::CaptureSkinNodes(capture, f.Model(), nodes);
    setup.locked = true;
    REQUIRE(f.session.Commit(edit::MakeSkinSetupEdit(f.Model(), std::move(capture))));

    const u32 serial = f.session.StepSerial();
    REQUIRE(f.session.Undo());
    // The serial still moves -- the reader has to look at every step, or it
    // would keep a stale list from the step before.
    CHECK(f.session.StepSerial() != serial);
    CHECK(f.session.SteppedSkinMeshes().empty());
    CHECK_FALSE(f.Model().nodes.nodes[kBone1].skin.locked);
}

TEST_CASE("S6 a weight step after a setup step clears the list rather than keeping it",
          "[skin_edits]") {
    Fixture f;
    f.SelectAll(0);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    f.Run(request);

    edit::SkinSetupCapture capture;
    const std::vector<u32> nodes{kBone1};
    edit::CaptureSkinNodes(capture, f.Model(), nodes);
    f.Model().nodes.nodes[kBone1].skin.locked = true;
    REQUIRE(f.session.Commit(edit::MakeSkinSetupEdit(f.Model(), std::move(capture))));

    REQUIRE(f.session.Undo()); // the lock
    CHECK(f.session.SteppedSkinMeshes().empty());
    REQUIRE(f.session.Undo()); // the weights
    CHECK(f.session.SteppedSkinMeshes() == std::vector<u32>{0u});
}


// ---- 6. A heavy run is one entry, or none (§8.1) ------------------------------

namespace {

/// Every point of both quads on bone 2, so that any generator's answer is a
/// change to both meshes.
void AllOnBone2(Fixture& f) {
    f.SelectAll(0);
    f.SelectAll(1);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    f.Run(request);
    f.session.SkinPicks().Clear();
}

} // namespace

TEST_CASE("S6 a Heat or Geodesic run is one entry and undoes to the start", "[skin_edits]") {
    for (const edit::SkinGenerator method :
         {edit::SkinGenerator::Heat, edit::SkinGenerator::Geodesic}) {
        Fixture f;
        AllOnBone2(f);
        const wem::Document before = f.Doc();
        const usize entries = f.session.JournalSize();

        edit::SkinGenerateJob job = edit::PrepareSkinGenerate(
            f.Model(), f.session.SkinPicks(), f.Points(), method, f.session.Revision());
        // Nothing selected is the whole model (§8.1).
        REQUIRE(job.meshes == std::vector<u32>{0u, 1u});
        edit::SolveSkinGenerate(job, {});
        REQUIRE_FALSE(job.run.cancelled);
        // The solve read its own copy: the document has not moved yet.
        CHECK(wem::SameReflected(f.Doc(), before));

        edit::SkinGenerateRun done =
            edit::FinishSkinGenerate(f.Model(), f.Points(), job, f.session.Revision());
        CHECK_FALSE(done.stale);
        REQUIRE(done.run.edit.meshes.size() == 2u);
        // Whole bindings, as a generator captures (§8.1).
        CHECK(done.run.edit.meshes[0].beforeWhole.has_value());
        REQUIRE(f.session.Commit(std::move(done.run.edit)));
        CHECK(f.session.JournalSize() == entries + 1);
        const wem::Document after = f.Doc();
        CHECK_FALSE(wem::SameReflected(after, before));

        f.session.Undo();
        CHECK(wem::SameReflected(f.Doc(), before));
        f.session.Redo();
        CHECK(wem::SameReflected(f.Doc(), after));
    }
}

TEST_CASE("S6 a cancelled run writes nothing and is no entry", "[skin_edits]") {
    Fixture f;
    AllOnBone2(f);
    const wem::Document before = f.Doc();
    const usize entries = f.session.JournalSize();

    edit::SkinGenerateJob job = edit::PrepareSkinGenerate(
        f.Model(), f.session.SkinPicks(), f.Points(), edit::SkinGenerator::Heat,
        f.session.Revision());
    wem::skinning::GenerateControl control;
    control.cancelled = [] { return true; };
    edit::SolveSkinGenerate(job, control);
    CHECK(job.run.cancelled);

    const edit::SkinGenerateRun done =
        edit::FinishSkinGenerate(f.Model(), f.Points(), job, f.session.Revision());
    CHECK(done.run.edit.empty());
    CHECK_FALSE(done.stale);
    CHECK(wem::SameReflected(f.Doc(), before));
    CHECK(f.session.JournalSize() == entries);
}

TEST_CASE("S6 a run that finishes after the document moved writes nothing", "[skin_edits]") {
    Fixture f;
    AllOnBone2(f);
    edit::SkinGenerateJob job = edit::PrepareSkinGenerate(
        f.Model(), f.session.SkinPicks(), f.Points(), edit::SkinGenerator::Geodesic,
        f.session.Revision());
    edit::SolveSkinGenerate(job, {});
    REQUIRE_FALSE(job.run.cancelled);

    // An undo lands while the task runs -- Ctrl+Z is not blocked by the modal.
    REQUIRE(f.session.Undo());
    const wem::Document undone = f.Doc();

    const edit::SkinGenerateRun done =
        edit::FinishSkinGenerate(f.Model(), f.Points(), job, f.session.Revision());
    CHECK(done.stale);
    CHECK(done.run.edit.empty());
    CHECK(wem::SameReflected(f.Doc(), undone));
}

TEST_CASE("S6 a heavy run over a selection takes only the meshes it reaches", "[skin_edits]") {
    Fixture f;
    f.SelectAll(1);
    const edit::SkinGenerateJob job = edit::PrepareSkinGenerate(
        f.Model(), f.session.SkinPicks(), f.Points(), edit::SkinGenerator::Heat,
        f.session.Revision());
    REQUIRE(job.meshes == std::vector<u32>{1u});
    REQUIRE(job.scopes.size() == 1u);
    // The selection's points, not an empty "every point".
    CHECK(job.scopes[0].size() == f.Points()[1].pointCount);
    CHECK_FALSE(job.scopes[0].empty());
}

// ---- Found by the review of 2026-09-22 ------------------------------------------

TEST_CASE("S6 a paste finds each bone by its name after a renumbering", "[skin_edits]") {
    // The clipboard held node INDICES: after a removal, the index it copied
    // named the next node along -- here the helper, which takes no weight.
    Fixture f;
    constexpr u32 kBone3 = 3;
    const std::vector<wem::geom::Influence> onBone3{{kBone3, 1.0f}};
    edit::WriteVertexInfluences(f.Model().meshes[1], 0, onBone3);
    f.Rebuild();
    f.session.SkinPicks().primaryMesh = 1;
    f.session.SkinPicks().primaryVertex = 0;
    const edit::SkinClipboard clip =
        edit::CopySkin(f.Model(), f.session.SkinPicks(), f.Points(), false);
    REQUIRE_FALSE(clip.empty());

    f.session.Selection().Set(kBone2);
    REQUIRE(f.session.RemoveSelected());
    REQUIRE(f.Model().nodes.nodes[2].name == "bone3");
    f.Rebuild();

    f.session.SkinPicks().Clear();
    f.SelectAll(0);
    const edit::SkinRun run = edit::PasteSkin(f.Model(), f.session.SkinPicks(), f.Points(), clip);
    REQUIRE_FALSE(run.edit.empty());
    for (u32 v = 0; v < f.Model().meshes[0].vertexCount(); ++v) {
        CHECK(WeightOn(f.Model().meshes[0], v, 2) == Catch::Approx(1.0f));
        CHECK(WeightOn(f.Model().meshes[0], v, 3) == 0.0f);
    }
}

TEST_CASE("S6 undoing an unskinned mesh's first weights leaves it unskinned", "[skin_edits]") {
    // The first write makes a binding for every vertex; the undo put back a
    // binding of EMPTY vertices, which is not the document it started as.
    Fixture f;
    f.Model().meshes[0].skin = wem::geom::SkinBinding{};
    f.Rebuild();
    const wem::Document original = f.Doc();
    f.SelectAll(0);
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = kBone2;
    const edit::SkinRun run = f.Run(request);
    REQUIRE_FALSE(run.edit.empty());
    REQUIRE_FALSE(f.Model().meshes[0].skin.offsets.empty());

    f.session.Undo();
    CHECK(f.Model().meshes[0].skin.offsets.empty());
    CHECK(wem::SameReflected(f.Doc(), original));
    f.session.Redo();
    CHECK(WeightOn(f.Model().meshes[0], 0, kBone2) == Catch::Approx(1.0f));
}

TEST_CASE("S6 Quantize leaves a locked point and a locked bone alone", "[skin_edits]") {
    // §6.2 holds for Quantize as for every other write.
    const std::vector<wem::geom::Influence> blend{{kBone0, 0.8f}, {kBone1, 0.2f}};
    const auto setUp = [&](Fixture& f) {
        edit::WriteVertexInfluences(f.Model().meshes[0], 1, blend);
        edit::WriteVertexInfluences(f.Model().meshes[0], 2, blend);
        f.Rebuild();
        f.SelectAll(0);
    };
    SECTION("a locked point") {
        Fixture f;
        setUp(f);
        const u32 point = f.tables[0].pointOfVertex(1);
        const std::vector<u32> locked{point};
        skinning::SetPointsLocked(f.Model().meshes[0], f.tables[0], locked, true);
        const edit::SkinEdit made = edit::QuantizeToClassic(f.Model(), f.session.SkinPicks(),
                                                            f.Points(), ClassicOf(f.Doc()));
        REQUIRE_FALSE(made.empty());
        CHECK(WeightOn(f.Model().meshes[0], 1, kBone1) == Catch::Approx(0.2f));
        CHECK(WeightOn(f.Model().meshes[0], 2, kBone1) == 0.0f);
    }
    SECTION("a locked bone") {
        Fixture f;
        setUp(f);
        f.Model().nodes.nodes[kBone1].skin.locked = true;
        const edit::SkinEdit made = edit::QuantizeToClassic(f.Model(), f.session.SkinPicks(),
                                                            f.Points(), ClassicOf(f.Doc()));
        CHECK(made.empty());
        CHECK(WeightOn(f.Model().meshes[0], 2, kBone1) == Catch::Approx(0.2f));
    }
}

TEST_CASE("S6 a clip removal renumbers every model's test poses", "[skin_edits]") {
    // The clips are the document's: removing one of model 0's moved model 1's
    // pose onto another animation.
    Fixture f;
    wem::Document& document = f.Doc();
    document.models.push_back(document.models.front());
    document.clips.clear();
    for (const u32 model : {0u, 1u, 1u}) {
        wem::Clip clip;
        clip.name = "clip" + std::to_string(document.clips.size());
        clip.model = model;
        document.clips.push_back(clip);
    }
    document.models[1].testPoses.push_back(wem::TestPose{"walk", 2, 0.0f});

    const edit::ClipRemoveEdit removed = edit::RemoveClip(document, 0, 0);
    REQUIRE_FALSE(removed.empty());
    CHECK(document.models[1].testPoses.front().clip == 1u);
    edit::Undo(document, removed, 0);
    CHECK(document.models[1].testPoses.front().clip == 2u);
    edit::Redo(document, removed, 0);
    CHECK(document.models[1].testPoses.front().clip == 1u);
}

TEST_CASE("S6 the pose strip follows a node removal and its undo", "[skin_edits]") {
    // A hand move and the stress test name nodes as the selection does.
    Fixture f;
    constexpr u32 kBone3 = 3;
    edit::PoseStripState& strip = f.session.PoseStrip();
    edit::NodeDelta turned;
    turned.node = kBone3;
    turned.rotation = Quaternion{0.0f, 0.0f, 0.3826834f, 0.9238795f};
    edit::SetDelta(strip.deltas, turned);
    strip.stress.bones = {kBone2, kBone3};
    strip.stress.at = 1;
    strip.stress.running = true;

    f.session.Selection().Set(kBone2);
    REQUIRE(f.session.RemoveSelected());
    REQUIRE(strip.deltas.size() == 1u);
    CHECK(strip.deltas.front().node == 2u);
    CHECK(strip.stress.bones == std::vector<u32>{2u});
    CHECK(strip.stress.at == 0u);

    f.session.Undo();
    REQUIRE(strip.deltas.size() == 1u);
    CHECK(strip.deltas.front().node == kBone3);
}

TEST_CASE("S6 undoing a merge keeps no selection past the survivor's vertices", "[skin_edits]") {
    Fixture f;
    edit::IndexSelection both;
    both.Set(0);
    both.Add(1);
    edit::MeshMergeEdit merged = edit::MergeMeshes(f.Doc(), 0, both);
    REQUIRE_FALSE(merged.empty());
    f.session.Commit(std::move(merged));
    f.Rebuild();
    f.session.SkinPicks().Resize(static_cast<u32>(f.Model().meshes.size()));
    f.SelectAll(0); // the survivor, with the absorbed quad's vertices after its own
    REQUIRE(f.session.SkinPicks().Of(0).Items().size() == 8u);

    f.session.Undo();
    const u32 count = f.Model().meshes[0].vertexCount();
    REQUIRE(count == 4u);
    for (const u32 vertex : f.session.SkinPicks().Of(0).Items())
        CHECK(vertex < count);
}

// ---- 8. The commands the UX pass added (EDIT_MODE_SKIN_UX_PLAN.md U3) -----------

namespace {

/// One vertex's influences as bytes: bone and the weight's bits, so "kept its
/// bytes" is exact.
std::vector<std::pair<u32, u32>> BytesOf(const wem::Mesh& mesh, u32 vertex) {
    std::vector<std::pair<u32, u32>> out;
    for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex))
        out.emplace_back(influence.bone, std::bit_cast<u32>(influence.weight));
    return out;
}

} // namespace

TEST_CASE("U3 Smooth writes the selection only, and never a locked point", "[skin_edits]") {
    // Mesh 0's quad is wholly bone 0; corner 0 goes to bone 2, so a smooth of
    // its neighbours has a blend to find. Corners 1 and 3 each touch 0.
    Fixture f;
    const wem::geom::Influence toBone2[] = {{kBone2, 1.0f}};
    edit::WriteVertexInfluences(f.Model().meshes[0], 0, toBone2);
    // Lock corner 3 first, as its own entry.
    f.session.SkinPicks().Of(0).SetAll(std::vector<u32>{3});
    edit::SkinOpRequest lock;
    lock.op = edit::SkinOp::Lock;
    REQUIRE_FALSE(f.Run(lock).setup.empty());
    const wem::Document locked = f.Doc();
    const auto corner0 = BytesOf(f.Model().meshes[0], 0);
    const auto corner2 = BytesOf(f.Model().meshes[0], 2);
    const auto corner3 = BytesOf(f.Model().meshes[0], 3);

    f.session.SkinPicks().Of(0).SetAll(std::vector<u32>{1, 3});
    const usize before = f.session.JournalSize();
    edit::SkinOpRequest smooth;
    smooth.op = edit::SkinOp::Smooth;
    const edit::SkinRun run = f.Run(smooth);
    CHECK(f.session.JournalSize() == before + 1);

    // Corner 1 took some of bone 2 from the ring around it.
    const f32 blended = WeightOn(f.Model().meshes[0], 1, kBone2);
    CHECK(blended > 0.0f);
    CHECK(blended < 1.0f);
    // Corner 3 is locked, and corners 0 and 2 were not selected: each keeps
    // its bytes, though the smooth READ them.
    CHECK(BytesOf(f.Model().meshes[0], 3) == corner3);
    CHECK(BytesOf(f.Model().meshes[0], 0) == corner0);
    CHECK(BytesOf(f.Model().meshes[0], 2) == corner2);
    // And the other mesh was never in it.
    REQUIRE(run.edit.meshes.size() == 1u);
    CHECK(run.edit.meshes[0].mesh == 0u);

    f.session.Undo();
    CHECK(wem::SameReflected(f.Doc(), locked));

    // More passes go further, in the one entry.
    const usize entries = f.session.JournalSize();
    smooth.passes = 4;
    f.Run(smooth);
    CHECK(f.session.JournalSize() == entries);
    CHECK(WeightOn(f.Model().meshes[0], 1, kBone2) != blended);
}

TEST_CASE("The amounts beside Skin's buttons reach the request each runs", "[skin_edits]") {
    edit::SkinAmounts amounts;
    amounts.smooth = 0.25f;
    amounts.smoothPasses = 3;
    amounts.prune = 0.05f;
    amounts.limit = 2;
    amounts.scale = 1.5f;
    const edit::SkinOpRequest smooth = edit::SkinRequest(edit::SkinOp::Smooth, kBone1, amounts);
    CHECK(smooth.op == edit::SkinOp::Smooth);
    CHECK(smooth.bone == kBone1);
    CHECK(smooth.value == 0.25f);
    CHECK(smooth.passes == 3u);
    CHECK(edit::SkinRequest(edit::SkinOp::Prune, kBone1, amounts).value == 0.05f);
    CHECK(edit::SkinRequest(edit::SkinOp::Limit, kBone1, amounts).width == 2u);
    CHECK(edit::SkinRequest(edit::SkinOp::Scale, kBone1, amounts).value == 1.5f);
    // Past its end, an amount is the nearest one the command takes.
    amounts.smoothPasses = 500;
    CHECK(edit::SkinRequest(edit::SkinOp::Smooth, kBone1, amounts).passes == edit::kMaxSmoothPasses);
}

namespace {

/// One mesh across the Warcraft III mirror plane (y = 0): a quad at y -3..-2
/// bound to bone 0 and its image at y 2..3 bound to bone 1. A mirror map is
/// per mesh, so the two sides have to be one mesh for it to pair them.
wem::Document MirroredDocument() {
    mdx::Model model = MakeMdx();
    model.geosets.clear();
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{0, -3, 0}, Vector3f{1, -3, 0}, Vector3f{1, -2, 0}, Vector3f{0, -2, 0},
                              Vector3f{0, 2, 0},  Vector3f{1, 2, 0},  Vector3f{1, 3, 0},  Vector3f{0, 3, 0}};
    geoset.vertexNormals.assign(8, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back(std::vector<Vector2f>(8, Vector2f{0, 0}));
    geoset.faces = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    geoset.materialId = 0;
    geoset.matrixIndices = {kBone0, kBone1};
    geoset.matrixGroups = {1, 1};
    geoset.vertexGroups = {0, 0, 0, 0, 1, 1, 1, 1};
    model.geosets.push_back(std::move(geoset));
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct MirrorFixture {
    wem::Document document = MirroredDocument();
    std::vector<skinning::PointTable> tables;
    edit::SkinSelection picks;

    MirrorFixture() {
        for (const wem::Mesh& mesh : Model().meshes)
            tables.push_back(skinning::BuildPointTable(mesh));
        picks.Resize(static_cast<u32>(Model().meshes.size()));
    }
    wem::Model& Model() {
        return document.models[0];
    }
    void Select(std::vector<u32> vertices) {
        picks.Of(0).SetAll(vertices);
    }
};

} // namespace

TEST_CASE("U3 Mirror takes its source from a selection on one side", "[skin_edits]") {
    // The fixed arm is selected; Mirror writes the other one from it, whichever
    // way the direction points (EDIT_MODE_SKIN_UX_DESIGN.md §5.5).
    for (const bool positive : {true, false}) {
        MirrorFixture f;
        REQUIRE(f.Model().meshes.size() == 1u);
        f.Select({0, 1, 2, 3}); // the negative side, all bone 0
        edit::MirrorRequest request;
        request.positive = positive;
        const edit::MirrorRun run = edit::MirrorFromSelection(f.Model(), f.picks, f.tables, request);
        CHECK(run.unmapped == 0u);
        const wem::Mesh& mesh = f.Model().meshes[0];
        for (u32 v = 0; v < 4; ++v) {
            // The source kept its weights...
            CHECK(WeightOn(mesh, v, kBone0) == Catch::Approx(1.0f));
            // ...and its image took them.
            CHECK(WeightOn(mesh, v + 4, kBone0) == Catch::Approx(1.0f));
            CHECK(WeightOn(mesh, v + 4, kBone1) == Catch::Approx(0.0f));
        }
    }

    // What the same selection did before: with "write the negative side", it
    // was the DESTINATION, and the fixed arm was overwritten from the other.
    MirrorFixture old;
    old.Select({0, 1, 2, 3});
    edit::MirrorSkin(old.Model(), old.picks, old.tables, edit::MirrorRequest{});
    CHECK(WeightOn(old.Model().meshes[0], 0, kBone1) == Catch::Approx(1.0f));
}

TEST_CASE("U3 a selection across the plane mirrors as the direction says", "[skin_edits]") {
    // Both sides selected: no side is the source, so the command is MirrorSkin
    // exactly as asked, in either direction.
    for (const bool positive : {true, false}) {
        CAPTURE(positive);
        MirrorFixture fromSelection;
        MirrorFixture asAsked;
        for (MirrorFixture* f : {&fromSelection, &asAsked})
            f->Select({0, 1, 2, 3, 4, 5, 6, 7});
        edit::MirrorRequest request;
        request.positive = positive;
        edit::MirrorFromSelection(fromSelection.Model(), fromSelection.picks, fromSelection.tables, request);
        edit::MirrorSkin(asAsked.Model(), asAsked.picks, asAsked.tables, request);
        CHECK(wem::SameReflected(fromSelection.document, asAsked.document));
        // Positive writes the negative side, 0-3, from bone 1's side; the
        // reverse writes 4-7 from bone 0's.
        const wem::Mesh& mesh = fromSelection.Model().meshes[0];
        CHECK(WeightOn(mesh, positive ? 0 : 4, positive ? kBone1 : kBone0) == Catch::Approx(1.0f));
    }
}

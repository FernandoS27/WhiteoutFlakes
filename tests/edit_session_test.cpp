// ============================================================================
// G0 — the scope gate and the edit buffer (EDIT_MODE_DESIGN.md §15, G0).
//
// §1.1's predicate first, because it is the one thing every other part of Edit
// Mode is downstream of:
//
//   Editable(document, profile) :=
//         profile is Wc3Classic, Wc3Reforged or Generic
//      && document.carries(profile)
//      && document.models[0].nodes.rig == PivotRelative
//
// Four refusals, each with its own reason — "Edit is greyed out" with no reason
// is the support question the design is trying not to generate.
//
// Then the buffer: journal undo/redo returns the document to a byte-identical
// reflection of itself, revision and staleness transition the way the Apply
// button and §10's rebuild policy read them, the save point moves the way the
// prompt on closing reads it, and the selection ops behave against a known
// tree — Select from List's click, Ctrl and Shift included.
//
// Device-free: every fixture is built in memory.
// ============================================================================

#include "edit/conform.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/node_edits.h"
#include "edit/node_view.h"
#include "physics_warrior.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/writer.h>
#include <whiteout/models/mdx/structures.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

mdx::Node MdxNode(const std::string& name, u32 objectId, mdx::Node::NodeType type,
                  u32 parent = mdx::Node::NO_PARENT) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    node.type = type;
    return node;
}

/// The smallest Warcraft III model that has a tree worth editing: a root bone,
/// a child bone and an attachment hanging off the root.
mdx::Model TinyModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "edit_fixture";
    model.modelExtent.minimum = Vector3f{-1, -1, 0};
    model.modelExtent.maximum = Vector3f{1, 1, 2};
    model.modelExtent.boundsRadius = 2.0f;

    mdx::Texture texture;
    texture.fileName = "textures\\white.blp";
    model.textures.push_back(texture);

    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.alpha = 1.0f;
    mdx::Material material;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Geoset geoset;
    geoset.vertexPositions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    geoset.vertexNormals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    geoset.textureCoordinateSets.push_back({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.faceTypeGroups = {4};
    geoset.faceGroups = {6};
    geoset.vertexGroups = {0, 0, 1, 1};
    geoset.matrixGroups = {1, 1};
    geoset.matrixIndices = {0, 1};
    geoset.materialId = 0;
    geoset.extent = model.modelExtent;
    model.geosets.push_back(std::move(geoset));

    mdx::Bone root;
    root.node = MdxNode("root", 0, mdx::Node::NodeType::Bone);
    mdx::Bone child;
    child.node = MdxNode("child", 1, mdx::Node::NodeType::Bone, 0);
    model.bones.push_back(std::move(root));
    model.bones.push_back(std::move(child));

    mdx::Attachment attachment;
    attachment.node = MdxNode("hand ref", 2, mdx::Node::NodeType::Attachment, 0);
    attachment.attachmentId = 0;
    model.attachments.push_back(std::move(attachment));

    model.pivotPoints = {{0, 0, 0}, {0, 0, 40}, {6, 0, 20}};

    mdx::Sequence sequence;
    sequence.name = "Stand";
    sequence.intervalStart = 0;
    sequence.intervalEnd = 1000;
    model.sequences.push_back(std::move(sequence));
    return model;
}

wem::Document Wc3Document() {
    wem::MdxConverter converter;
    wem::Result<wem::Document> exported = converter.fromMdx(TinyModel());
    REQUIRE(exported.ok());
    return std::move(*exported);
}

} // namespace

// ---------------------------------------------------------------------------
// §1.1 — the scope
// ---------------------------------------------------------------------------

TEST_CASE("the Warcraft III, StarCraft II and Heroes profiles and Generic are in scope", "[edit]") {
    for (u32 i = 0; i < static_cast<u32>(wem::ProfileId::Count); ++i) {
        const auto profile = static_cast<wem::ProfileId>(i);
        const bool starCraft = profile == wem::ProfileId::Sc2 || profile == wem::ProfileId::Heroes;
        const bool wanted = profile == wem::ProfileId::Wc3Classic ||
                            profile == wem::ProfileId::Wc3Reforged ||
                            profile == wem::ProfileId::Wc3Definitive ||
                            profile == wem::ProfileId::Generic || starCraft;
        INFO(wem::Profile(profile).name);
        CHECK(edit::EditableProfile(profile) == wanted);
        // What the actor is built as: a Warcraft III file, or the StarCraft
        // file the profile is.
        const wem::ProfileId drawn = edit::DrawnProfile(profile);
        if (wanted)
            CHECK((starCraft ? drawn == profile : wem::IsWc3(drawn)));
        // And the rig each edits, which any other is a retarget of.
        CHECK(edit::EditedRig(profile) ==
              (starCraft ? wem::RigConvention::ExplicitBind : wem::RigConvention::PivotRelative));
    }
    // Definitive is drawn as itself: its file is Reforged's, its art is not.
    CHECK(edit::DrawnProfile(wem::ProfileId::Wc3Definitive) == wem::ProfileId::Wc3Definitive);
    CHECK(edit::DrawnProfile(wem::ProfileId::Generic) == wem::ProfileId::Wc3Reforged);
    CHECK(edit::DrawnProfile(wem::ProfileId::Wc3Classic) == wem::ProfileId::Wc3Classic);
}

TEST_CASE("a document is entered as the profile it is shown as, else a Warcraft III one, "
          "else Generic",
          "[edit]") {
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, true) == wem::ProfileId::Count);

    document.declare(wem::ProfileId::Generic);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, true) == wem::ProfileId::Generic);

    document.declare(wem::ProfileId::Wc3Classic);
    // The render mode names Reforged, which is not carried: the other one.
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, true) == wem::ProfileId::Wc3Classic);

    document.declare(wem::ProfileId::Wc3Reforged);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, true) == wem::ProfileId::Wc3Reforged);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, false) == wem::ProfileId::Wc3Classic);
    // What the tab shows wins whenever it is editable and carried.
    CHECK(edit::EntryProfile(document, wem::ProfileId::Wc3Classic, true) ==
          wem::ProfileId::Wc3Classic);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Generic, true) == wem::ProfileId::Generic);
}

TEST_CASE("a document made for another game is entered as that game, never as Warcraft III", "[edit]") {
    // Entering never converts (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7): with a
    // StarCraft II main profile, the Warcraft III sets it carries are export
    // targets, not something to open it as.
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    document.declare(wem::ProfileId::Wc3Reforged);
    document.declare(wem::ProfileId::Generic);
    document.defaultProfile = wem::ProfileId::Sc2;
    CHECK(edit::EntryProfile(document, wem::ProfileId::Wc3Reforged, true) == wem::ProfileId::Sc2);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, true) == wem::ProfileId::Sc2);
    // Heroes is StarCraft's game too: shown as it, it enters as it.
    document.declare(wem::ProfileId::Heroes);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Heroes, false) == wem::ProfileId::Heroes);
    CHECK(edit::EntryProfile(document, wem::ProfileId::Wc3Reforged, true) == wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Generic;
    CHECK(edit::EntryProfile(document, wem::ProfileId::Sc2, true) == wem::ProfileId::Wc3Reforged);
}

TEST_CASE("a Warcraft III document is editable, and says why when it is not", "[edit]") {
    const wem::Document document = Wc3Document();
    // `fromMdx` declares what it drew, so the document carries at least one of
    // the two, and produces a PivotRelative tree.
    REQUIRE(document.carries(document.defaultProfile));
    REQUIRE(edit::EditableProfile(document.defaultProfile));
    CHECK(edit::EditRefusalFor(document, document.defaultProfile) == edit::EditRefusal::None);

    SECTION("a profile out of scope") {
        CHECK(edit::EditRefusalFor(document, wem::ProfileId::Wow) == edit::EditRefusal::Profile);
        CHECK(edit::EditRefusalFor(document, wem::ProfileId::Diablo3) == edit::EditRefusal::Profile);
    }

    SECTION("shown as StarCraft II, its pivots are kept") {
        // In scope, but not carried; once carried, a Warcraft III rig is edited
        // under StarCraft II as it is (design D2): the view restates it exactly.
        CHECK(edit::EditRefusalFor(document, wem::ProfileId::Sc2) == edit::EditRefusal::Derived);
        wem::Document both = document;
        REQUIRE(wem::DeriveProfile(both, both.defaultProfile, wem::ProfileId::Sc2).ok);
        CHECK(edit::EditRefusalFor(both, wem::ProfileId::Sc2) == edit::EditRefusal::None);
    }

    SECTION("a StarCraft II document on its own explicit binds") {
        wem::Document sc2 = document;
        REQUIRE(wem::DeriveProfile(sc2, sc2.defaultProfile, wem::ProfileId::Sc2).ok);
        sc2.defaultProfile = wem::ProfileId::Sc2;
        sc2.models.front().nodes.rig = wem::RigConvention::ExplicitBind;
        CHECK(edit::EditRefusalFor(sc2, wem::ProfileId::Sc2) == edit::EditRefusal::None);
        CHECK(edit::EntryProfile(sc2, wem::ProfileId::Sc2, true) == wem::ProfileId::Sc2);
    }

    SECTION("Generic, in scope once it is carried") {
        REQUIRE_FALSE(document.carries(wem::ProfileId::Generic));
        CHECK(edit::EditRefusalFor(document, wem::ProfileId::Generic) ==
              edit::EditRefusal::Derived);
        wem::Document generic = document;
        REQUIRE(wem::DeriveProfile(generic, generic.defaultProfile, wem::ProfileId::Generic).ok);
        CHECK(edit::EditRefusalFor(generic, wem::ProfileId::Generic) == edit::EditRefusal::None);
    }

    SECTION("shown as a profile it does not carry — a derive") {
        // The picture would come from a scratch copy `DeriveProfile` made, and
        // the overlay would draw markers from a document nobody is holding.
        wem::Document derived = document;
        const wem::ProfileId missing = derived.carries(wem::ProfileId::Wc3Reforged)
                                           ? wem::ProfileId::Wc3Classic
                                           : wem::ProfileId::Wc3Reforged;
        REQUIRE_FALSE(derived.carries(missing));
        CHECK(edit::EditRefusalFor(derived, missing) == edit::EditRefusal::Derived);
    }

    SECTION("drawn through a skeleton retarget") {
        wem::Document retargeted = document;
        retargeted.models.front().nodes.rig = wem::RigConvention::ExplicitBind;
        CHECK(edit::EditRefusalFor(retargeted, retargeted.defaultProfile) ==
              edit::EditRefusal::Retargeted);
    }

    SECTION("nothing to edit") {
        wem::Document empty = document;
        empty.models.clear();
        CHECK(edit::EditRefusalFor(empty, empty.defaultProfile) == edit::EditRefusal::NoModel);
    }
}

TEST_CASE("every refusal names a reason and an acceptance does not", "[edit]") {
    for (const edit::EditRefusal refusal :
         {edit::EditRefusal::Profile, edit::EditRefusal::Derived, edit::EditRefusal::Retargeted,
          edit::EditRefusal::NoModel}) {
        const std::string key = edit::EditRefusalKey(refusal);
        INFO(key);
        CHECK_FALSE(key.empty());
        CHECK(key.rfind("edit.refused.", 0) == 0);
    }
    CHECK(std::string(edit::EditRefusalKey(edit::EditRefusal::None)).empty());
}

// ---------------------------------------------------------------------------
// §3 — the buffer
// ---------------------------------------------------------------------------

namespace {

edit::EditSession MakeSession() {
    wem::Document document = Wc3Document();
    const wem::ProfileId profile = document.defaultProfile;
    return edit::EditSession(std::move(document), profile);
}

/// Every value an edit can touch, so "byte-identical reflection" is a claim a
/// test can make rather than a hope.
std::vector<f32> Fingerprint(const wem::NodeTree& tree) {
    std::vector<f32> out;
    for (const wem::Node& node : tree.nodes) {
        out.insert(out.end(), {node.pivot.x, node.pivot.y, node.pivot.z});
        out.insert(out.end(), {node.local.translation.x, node.local.translation.y,
                               node.local.translation.z});
        out.insert(out.end(), {node.local.rotation.x, node.local.rotation.y, node.local.rotation.z,
                               node.local.rotation.w});
        out.insert(out.end(), {node.local.scale.x, node.local.scale.y, node.local.scale.z});
        for (const wem::Transform& pose : node.poses)
            out.insert(out.end(), {pose.translation.x, pose.translation.y, pose.translation.z,
                                   pose.rotation.x, pose.rotation.y, pose.rotation.z,
                                   pose.rotation.w, pose.scale.x, pose.scale.y, pose.scale.z});
        for (const Matrix44f& m : node.poseMatrices)
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    out.push_back(m.data[r][c]);
    }
    return out;
}

wem::Transform Moved(f32 z) {
    wem::Transform t;
    t.translation = Vector3f{0, 0, z};
    return t;
}

} // namespace

TEST_CASE("a document conformed where it is made enters the editor as it is", "[edit]") {
    const wem::Document warrior = physics_fixture::MakeWarrior().document;
    const auto bytes = [](const wem::Document& document) { return wem::Writer().write(document); };

    // As the session finds it for a document nobody conformed.
    wem::Document late = warrior;
    edit::ConformBinds(late);
    const edit::EditSession found(std::move(late), wem::ProfileId::Wc3Reforged);
    REQUIRE(wem::HasRig(found.Document().models.front()));

    wem::Document made = warrior;
    edit::ConformForEditing(made);
    const std::vector<u8> once = bytes(made);
    CHECK(once == bytes(found.Document()));
    edit::ConformForEditing(made);
    CHECK(bytes(made) == once);
    const edit::EditSession session(std::move(made), wem::ProfileId::Wc3Reforged);
    CHECK(bytes(session.Document()) == once);
}

TEST_CASE("undo and redo return the document to what it was", "[edit]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(tree != nullptr);
    REQUIRE(tree->size() >= 3);

    const std::vector<f32> original = Fingerprint(*tree);

    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    const std::vector<f32> edited = Fingerprint(*tree);
    CHECK(edited != original);

    REQUIRE(session.Undo());
    CHECK(Fingerprint(*tree) == original);
    REQUIRE(session.Redo());
    CHECK(Fingerprint(*tree) == edited);
    REQUIRE(session.Undo());
    CHECK(Fingerprint(*tree) == original);

    CHECK_FALSE(session.CanUndo());
    CHECK_FALSE(session.Undo());
}

TEST_CASE("the mesh level is per document and outlives edits and their undo", "[edit][levels]") {
    // EDIT_MODE_MODELLING_DESIGN.md §4.1: the level is the document's session's,
    // so a second document starts at Mesh, and nothing but the level keys moves
    // it. Leaving the workspace is `EditService::SetWorkspace`, which never
    // touches it (plan C55: no test reaches that service).
    edit::EditSession first = MakeSession();
    edit::EditSession second = MakeSession();
    CHECK(first.Level() == edit::MeshLevel::Mesh);
    first.SetLevel(edit::MeshLevel::Polygon);
    CHECK(second.Level() == edit::MeshLevel::Mesh);

    wem::NodeTree* tree = first.Nodes();
    REQUIRE(tree != nullptr);
    REQUIRE(first.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    REQUIRE(first.Undo());
    REQUIRE(first.Redo());
    first.MeshPicks().Set(0);
    CHECK(first.Level() == edit::MeshLevel::Polygon);
    second.SetLevel(edit::MeshLevel::Edge);
    CHECK(first.Level() == edit::MeshLevel::Polygon);
}

namespace {
struct RingOptions {
    int spokes = 8;
};
struct GridOptions {
    int spokes = 3;
};
} // namespace

TEST_CASE("a state slot is one object per type and per document, made on first use", "[edit]") {
    // COMPILE_TIME_PLAN.md P5: where a workspace's new view state goes without
    // a member in the session's header. Two types with the same shape are two
    // slots, and nothing an edit or its undo does reaches them.
    edit::EditSession first = MakeSession();
    edit::EditSession second = MakeSession();
    CHECK(first.State<RingOptions>().spokes == 8);
    CHECK(first.State<GridOptions>().spokes == 3);
    first.State<RingOptions>().spokes = 12;
    CHECK(&first.State<RingOptions>() == &first.State<RingOptions>());
    CHECK(first.State<RingOptions>().spokes == 12);
    CHECK(first.State<GridOptions>().spokes == 3);
    CHECK(second.State<RingOptions>().spokes == 8);

    wem::NodeTree* tree = first.Nodes();
    REQUIRE(tree != nullptr);
    REQUIRE(first.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    REQUIRE(first.Undo());
    CHECK(first.State<RingOptions>().spokes == 12);
}

TEST_CASE("an undone branch is dropped by the next edit", "[edit]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    REQUIRE(session.Undo());
    REQUIRE(session.CanRedo());
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(90.0f))));
    CHECK_FALSE(session.CanRedo());
    CHECK(session.JournalSize() == 1);
}

TEST_CASE("the revision is the whole staleness story", "[edit]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    CHECK_FALSE(session.Stale());
    CHECK(session.PendingEdits() == 0);

    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    CHECK(session.Stale());
    CHECK(session.PendingEdits() == 1);

    // An undo is a change too: the picture on screen is no longer what the
    // buffer holds, so it has to be rebuilt to catch up.
    REQUIRE(session.Undo());
    CHECK(session.Stale());
    CHECK(session.PendingEdits() == 2);

    session.MarkBuilt();
    CHECK_FALSE(session.Stale());
    CHECK(session.PendingEdits() == 0);

    // A drag that ended where it started is not an edit at all.
    CHECK_FALSE(session.Commit(edit::SetNodeLocal(*tree, 1, tree->nodes[1].local)));
    CHECK_FALSE(session.Stale());
}

TEST_CASE("unsaved is measured from the last save, and undo can reach it", "[edit]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    // What it was entered with is what its file holds: nothing to ask about.
    CHECK_FALSE(session.Unsaved());
    CHECK(session.SavePath().empty());

    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    CHECK(session.Unsaved());
    REQUIRE(session.Undo());
    CHECK_FALSE(session.Unsaved());
    REQUIRE(session.Redo());
    CHECK(session.Unsaved());

    session.MarkSaved("footman.wem");
    CHECK_FALSE(session.Unsaved());
    CHECK(session.SavePath() == std::filesystem::path("footman.wem"));

    // Either side of the save point is unsaved; the point itself is not.
    REQUIRE(session.Undo());
    CHECK(session.Unsaved());
    REQUIRE(session.Redo());
    CHECK_FALSE(session.Unsaved());
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(90.0f))));
    CHECK(session.Unsaved());
    REQUIRE(session.Undo());
    CHECK_FALSE(session.Unsaved());

    // An edit over an undone save drops the branch the save was on: no undo or
    // redo reaches what the file holds any more.
    REQUIRE(session.Undo());
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(110.0f))));
    CHECK(session.Unsaved());
    REQUIRE(session.Undo());
    CHECK(session.Unsaved());
    CHECK_FALSE(session.CanUndo());
}

TEST_CASE("the selection is a set with a primary", "[edit]") {
    edit::NodeSelection selection;
    CHECK(selection.Empty());
    CHECK(selection.Primary() == wem::kInvalidNode);

    selection.Set(4);
    CHECK(selection.Count() == 1);
    CHECK(selection.Primary() == 4);

    selection.Add(2);
    CHECK(selection.Count() == 2);
    CHECK(selection.Primary() == 2);
    // Ascending and deduplicated, so a caller can rely on the order.
    CHECK(selection.Nodes() == std::vector<u32>{2, 4});
    selection.Add(2);
    CHECK(selection.Count() == 2);

    selection.Toggle(4);
    CHECK(selection.Count() == 1);
    CHECK(selection.Contains(2));
    CHECK_FALSE(selection.Contains(4));
    selection.Toggle(4);
    CHECK(selection.Primary() == 4);

    selection.Invert(6);
    CHECK(selection.Nodes() == std::vector<u32>{0, 1, 3, 5});
    CHECK(selection.Primary() == 0);

    // The primary follows the set out rather than dangling at a node nobody
    // selected any more.
    selection.Remove(0);
    CHECK(selection.Primary() == 1);
    selection.Clear();
    CHECK(selection.Primary() == wem::kInvalidNode);
}

TEST_CASE("a list takes a click the way every list does", "[edit]") {
    // Select from List's rows, top to bottom, as a tree shows them: not in
    // index order, which is the point of passing them.
    const std::vector<u32> rows = {0, 3, 4, 1, 5, 2};
    edit::NodeSelection picks;
    u32 anchor = wem::kInvalidNode;

    anchor = edit::ListClick(picks, anchor, 3, false, false, rows);
    CHECK(picks.Nodes() == std::vector<u32>{3});
    CHECK(anchor == 3);

    // Shift runs from the anchor to the row clicked, in ROW order, and leaves
    // the anchor where it was so a second Shift+click runs from it again.
    anchor = edit::ListClick(picks, anchor, 5, false, true, rows);
    CHECK(picks.Nodes() == std::vector<u32>{1, 3, 4, 5});
    CHECK(picks.Primary() == 5);
    CHECK(anchor == 3);
    anchor = edit::ListClick(picks, anchor, 0, false, true, rows);
    CHECK(picks.Nodes() == std::vector<u32>{0, 3});
    CHECK(picks.Primary() == 0);

    // Ctrl toggles one row and moves the anchor to it; Ctrl+Shift adds a run.
    anchor = edit::ListClick(picks, anchor, 2, true, false, rows);
    CHECK(picks.Nodes() == std::vector<u32>{0, 2, 3});
    CHECK(anchor == 2);
    anchor = edit::ListClick(picks, anchor, 5, true, true, rows);
    CHECK(picks.Nodes() == std::vector<u32>{0, 2, 3, 5});
    anchor = edit::ListClick(picks, anchor, 0, true, false, rows);
    CHECK(picks.Nodes() == std::vector<u32>{2, 3, 5});

    // A plain click starts over, and Shift with an anchor the list no longer
    // shows (a collapsed row) is a plain click.
    anchor = edit::ListClick(picks, anchor, 4, false, false, rows);
    CHECK(picks.Nodes() == std::vector<u32>{4});
    anchor = edit::ListClick(picks, 7, 1, false, true, rows);
    CHECK(picks.Nodes() == std::vector<u32>{1});
    CHECK(anchor == 1);
}

// ---------------------------------------------------------------------------
// G-W2 — the view's hidden and frozen sets follow a renumbering
// (EDIT_MODE_WHEEL_PLAN.md §3.6)
// ---------------------------------------------------------------------------

TEST_CASE("hidden and frozen follow a removal, and do not come back on undo", "[edit]") {
    // The fixture is root(0) -> {child(1), hand ref(2)}. Hiding 2 and freezing
    // 1, then deleting 1, must leave the sets naming the same NODES: the
    // attachment moves to index 1 when the bone in front of it goes.
    edit::EditSession session = MakeSession();
    REQUIRE(session.Nodes()->size() == 3);
    session.View().hidden.Add(2);
    session.View().frozen.Add(1);

    session.Selection().Set(1);
    REQUIRE(session.RemoveSelected());
    CHECK(session.Nodes()->size() == 2);
    // The attachment is index 1 now, and still hidden.
    CHECK(session.Nodes()->nodes[1].kind == wem::NodeKind::Attachment);
    CHECK(session.View().hidden.Nodes() == std::vector<u32>{1});
    // The node that was frozen is gone, so it is out of the set rather than
    // freezing whatever took its index.
    CHECK(session.View().frozen.Empty());

    REQUIRE(session.Undo());
    CHECK(session.Nodes()->size() == 3);
    // The attachment is back at 2 and still hidden — the removal's remap read
    // backwards. The deleted node does NOT come back frozen: the set was
    // pruned when it went, not remembered.
    CHECK(session.View().hidden.Nodes() == std::vector<u32>{2});
    CHECK(session.View().frozen.Empty());

    REQUIRE(session.Redo());
    CHECK(session.View().hidden.Nodes() == std::vector<u32>{1});
}

TEST_CASE("hidden and frozen follow a link that reorders the tree", "[edit]") {
    // Linking the root under a node that comes after it moves its whole
    // subtree to the end, and everything that names a node by index goes with
    // it — the selection already does, and so must these two.
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(tree->size() == 3);
    session.View().hidden.Add(1);
    session.View().frozen.Add(2);

    // Unlink the attachment so it can take the root's subtree without a loop,
    // then hang the root's other child off it.
    session.Selection().Set(1);
    REQUIRE(session.LinkSelected(2));
    // Whatever the new numbering is, the sets name the same two nodes.
    const auto nameAt = [&](u32 index) { return session.Nodes()->nodes[index].name; };
    REQUIRE(session.View().hidden.Count() == 1);
    REQUIRE(session.View().frozen.Count() == 1);
    CHECK(nameAt(session.View().hidden.Nodes().front()) == "child");
    CHECK(nameAt(session.View().frozen.Nodes().front()) == "hand ref");

    REQUIRE(session.Undo());
    CHECK(session.View().hidden.Nodes() == std::vector<u32>{1});
    CHECK(session.View().frozen.Nodes() == std::vector<u32>{2});
    REQUIRE(session.Redo());
    CHECK(nameAt(session.View().hidden.Nodes().front()) == "child");
    CHECK(nameAt(session.View().frozen.Nodes().front()) == "hand ref");
}

TEST_CASE("the sets are pruned when the tree shrinks under them", "[edit]") {
    // Undoing a creation takes the last node away; anything naming it is
    // dropped rather than left pointing past the end.
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    const u32 before = tree->size();
    wem::Node made;
    made.name = "made";
    made.kind = wem::NodeKind::Helper;
    made.parent = 0;
    made.resetPayloadForKind();
    REQUIRE(session.Commit(edit::AddNode(*tree, std::move(made))));
    REQUIRE(tree->size() == before + 1);
    session.View().hidden.Add(before);
    session.View().frozen.Add(before);

    REQUIRE(session.Undo());
    CHECK(session.Nodes()->size() == before);
    CHECK(session.View().hidden.Empty());
    CHECK(session.View().frozen.Empty());
}

// ---------------------------------------------------------------------------
// The recent bones (EDIT_MODE_SKIN_UX_DESIGN.md §6.2): what X swaps back to
// ---------------------------------------------------------------------------

TEST_CASE("U4 the recent bones are the primaries before this one, newest first", "[edit]") {
    edit::EditSession session = MakeSession();
    CHECK(session.RecentBones().empty());
    session.SetPrimaryBone(1);
    // The first primary has nothing before it.
    CHECK(session.RecentBones().empty());
    session.SetPrimaryBone(2);
    session.SetPrimaryBone(0);
    CHECK(session.RecentBones() == std::vector<u32>{2, 1});
    // Picking a recent one again moves it out of the list, not into it twice.
    session.SetPrimaryBone(1);
    CHECK(session.RecentBones() == std::vector<u32>{0, 2});
    // The same bone again is no change.
    session.SetPrimaryBone(1);
    CHECK(session.RecentBones() == std::vector<u32>{0, 2});

    // At most kRecentBones; the oldest falls off. The list holds indices, and
    // these need not be nodes for the cap to be counted.
    for (u32 n = 10; n < 30; ++n)
        session.SetPrimaryBone(n);
    CHECK(session.RecentBones().size() == edit::EditSession::kRecentBones);
    CHECK(session.RecentBones().front() == 28);
}

TEST_CASE("U4 the recent bones follow a removal and a reorder, and forget what went", "[edit]") {
    // root(0) -> {child(1), hand ref(2)}, as above.
    edit::EditSession session = MakeSession();
    const auto nameAt = [&](u32 index) { return session.Nodes()->nodes[index].name; };
    session.SetPrimaryBone(1);
    session.SetPrimaryBone(2);
    session.SetPrimaryBone(0);
    REQUIRE(session.RecentBones() == std::vector<u32>{2, 1});

    SECTION("a removal") {
        session.Selection().Set(1);
        REQUIRE(session.RemoveSelected());
        // The attachment moved to 1; the child is gone, and so is its entry.
        CHECK(session.RecentBones() == std::vector<u32>{1});
        CHECK(nameAt(1) == "hand ref");
        REQUIRE(session.Undo());
        // Back at 2. The removed bone does not come back into the list: it
        // was forgotten when it went, as the frozen set forgets it.
        CHECK(session.RecentBones() == std::vector<u32>{2});
        REQUIRE(session.Redo());
        CHECK(session.RecentBones() == std::vector<u32>{1});
    }
    SECTION("a reorder") {
        session.Selection().Set(1);
        REQUIRE(session.LinkSelected(2));
        REQUIRE(session.RecentBones().size() == 2u);
        CHECK(nameAt(session.RecentBones()[0]) == "hand ref");
        CHECK(nameAt(session.RecentBones()[1]) == "child");
        REQUIRE(session.Undo());
        CHECK(session.RecentBones() == std::vector<u32>{2, 1});
    }
    SECTION("a creation undone") {
        wem::NodeTree* tree = session.Nodes();
        const u32 made = tree->size();
        wem::Node node;
        node.name = "made";
        node.kind = wem::NodeKind::Bone;
        node.parent = 0;
        node.resetPayloadForKind();
        REQUIRE(session.Commit(edit::AddNode(*tree, std::move(node))));
        session.SetPrimaryBone(made);
        session.SetPrimaryBone(0);
        REQUIRE(session.RecentBones().front() == made);
        REQUIRE(session.Undo());
        // Pruned, rather than naming whatever index comes next.
        CHECK(session.RecentBones() == std::vector<u32>{2, 1});
    }
}

TEST_CASE("the buffer is one model and says which", "[edit]") {
    // `fromMdx` produces exactly one Model; only Diablo III fills `models[]`
    // with more, and its re-open path builds `models.front()` and stops (§14.1).
    edit::EditSession session = MakeSession();
    CHECK(session.ModelIndex() == 0);
    CHECK(session.Document().models.size() == 1);
    CHECK(session.Nodes() == &session.Document().models.front().nodes);
    CHECK(edit::EditableProfile(session.Profile()));
}

// ---- The selection's journal ---------------------------------------------------

TEST_CASE("a selection is one journal entry that undo and redo step through", "[edit][selection]") {
    edit::EditSession session = MakeSession();
    session.RecordSelection(false, false);
    session.Selection().Set(1);
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 1);
    // The document did not change: nothing to apply and nothing to save.
    CHECK_FALSE(session.Stale());
    CHECK_FALSE(session.Unsaved());

    REQUIRE(session.Undo());
    CHECK(session.Selection().Empty());
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 1); // the undo's own result is not an entry
    REQUIRE(session.Redo());
    CHECK(session.Selection().Primary() == 1);
}

TEST_CASE("a Hide is undone like a selection", "[edit][selection]") {
    // The user's ask of 2026-10-15: hiding a node or a geoset is undoable. A
    // view's set is no more the document than a selection, so it is one of
    // the selection's entries: nothing to save, and Undo takes it back.
    edit::EditSession session = MakeSession();
    std::vector<i32> hidden;
    std::vector<i32> frozen;
    std::vector<i32> seeThrough;
    session.KeepGeosetView(hidden, frozen, seeThrough);
    session.RecordSelection(false, false);

    session.View().hidden.Add(1);
    session.RecordSelection(true, false);
    hidden = {3};
    session.KeepGeosetView(hidden, frozen, seeThrough);
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 2);
    CHECK_FALSE(session.Unsaved());

    REQUIRE(session.Undo());
    session.KeepGeosetView(hidden, frozen, seeThrough);
    CHECK(hidden.empty());
    CHECK(session.View().hidden.Contains(1));
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 2); // the undo's own result is not an entry
    REQUIRE(session.Undo());
    CHECK(session.View().hidden.Empty());
    REQUIRE(session.Redo());
    REQUIRE(session.Redo());
    session.KeepGeosetView(hidden, frozen, seeThrough);
    CHECK(hidden == std::vector<i32>{3});
    CHECK(session.View().hidden.Contains(1));

    // A rebuild that numbers the geosets anew is no Hide of the user's.
    hidden = {5};
    session.FollowGeosetView(hidden, frozen, seeThrough);
    session.KeepGeosetView(hidden, frozen, seeThrough);
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 2);
    CHECK(hidden == std::vector<i32>{5});
}

TEST_CASE("a selection no click or key made is taken as it stands", "[edit][selection]") {
    edit::EditSession session = MakeSession();
    session.RecordSelection(false, false);
    session.Selection().Set(2);
    session.RecordSelection(false, false);
    CHECK(session.JournalSize() == 0);
    CHECK_FALSE(session.CanUndo());
}

TEST_CASE("a held selection waits for the release, and a drag it began comes after it", "[edit][selection]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    session.RecordSelection(false, false);
    session.Selection().Set(1);
    session.RecordSelection(false, true);
    session.Selection().Add(2);
    session.RecordSelection(false, true);
    CHECK(session.JournalSize() == 0);

    // The release commits the drag the press began.
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 2);

    REQUIRE(session.Undo());
    CHECK(session.Selection().Count() == 2);
    REQUIRE(session.Undo());
    CHECK(session.Selection().Empty());
}

TEST_CASE("what a step selects is the step's, not an entry of its own", "[edit][selection]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    session.RecordSelection(false, false);
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    session.Selection().Set(1); // as Create selects what it made
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 1);
}

TEST_CASE("an entry puts back only what it changed", "[edit][selection]") {
    edit::EditSession session = MakeSession();
    session.RecordSelection(false, false);
    session.Selection().Set(1);
    session.RecordSelection(true, false);
    session.MeshPicks().Set(0); // chosen by nobody, taken as it stands
    session.RecordSelection(false, false);
    REQUIRE(session.Undo());
    CHECK(session.Selection().Empty());
    CHECK(session.MeshPicks().Primary() == 0);
}

TEST_CASE("selecting after a save leaves the document saved", "[edit][selection]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    session.MarkSaved("footman.wem");
    session.RecordSelection(false, false);
    session.Selection().Set(1);
    session.RecordSelection(true, false);
    CHECK_FALSE(session.Unsaved());
    REQUIRE(session.Undo());
    CHECK_FALSE(session.Unsaved());
    session.RecordSelection(false, false); // the frame after the undo
    // A new selection drops the undone one; the save point is still reached.
    session.Selection().Set(2);
    session.RecordSelection(true, false);
    CHECK_FALSE(session.Unsaved());
    // Undoing past the save point is unsaved, as ever.
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(session.Unsaved());
}

// ---------------------------------------------------------------------------
// Journal groups (MCP_SERVER_PLAN.md M1.1): one agent call is one Undo.
// ---------------------------------------------------------------------------

TEST_CASE("three commits in one group undo and redo as one", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    const std::vector<f32> original = Fingerprint(*tree);
    session.BeginGroup("MCP: node_edit");
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(80.0f))));
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 2, Moved(10.0f))));
    CHECK(session.GroupSize() == 3);
    session.EndGroup();
    const std::vector<f32> edited = Fingerprint(*tree);
    CHECK(session.UndoLabel() == "MCP: node_edit");

    REQUIRE(session.Undo());
    CHECK(Fingerprint(*tree) == original);
    CHECK_FALSE(session.CanUndo());
    CHECK(session.RedoLabel() == "MCP: node_edit");
    REQUIRE(session.Redo());
    CHECK(Fingerprint(*tree) == edited);
    CHECK_FALSE(session.CanRedo());
    // A plain entry after it steps on its own, and names no group.
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(5.0f))));
    CHECK(session.UndoLabel().empty());
    REQUIRE(session.Undo());
    CHECK(Fingerprint(*tree) == edited);
}

TEST_CASE("a removal inside a group undoes with its indices followed", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    session.View().hidden.Add(2);
    session.BeginGroup("MCP: node_edit remove");
    session.Selection().Set(1);
    REQUIRE(session.RemoveSelected());
    REQUIRE(session.Commit(edit::SetNodeLocal(*session.Nodes(), 1, Moved(30.0f))));
    session.EndGroup();
    CHECK(session.Nodes()->size() == 2);
    CHECK(session.View().hidden.Nodes() == std::vector<u32>{1});
    REQUIRE(session.Undo());
    CHECK(session.Nodes()->size() == 3);
    CHECK(session.View().hidden.Nodes() == std::vector<u32>{2});
    CHECK_FALSE(session.CanUndo());
}

TEST_CASE("a selection a group sets undoes with the group", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    session.RecordSelection(false, false);
    session.BeginGroup("MCP: select");
    session.SetSelectionAsStep([&] { session.Selection().Set(2); });
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 2, Moved(20.0f))));
    session.EndGroup();
    // The frame's own record afterwards adds nothing.
    session.RecordSelection(true, false);
    CHECK(session.JournalSize() == 2);
    REQUIRE(session.Undo());
    CHECK(session.Selection().Empty());
    CHECK_FALSE(session.CanUndo());
    REQUIRE(session.Redo());
    CHECK(session.Selection().Primary() == 2);
}

TEST_CASE("an empty group leaves nothing behind", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    session.BeginGroup("MCP: nothing");
    session.EndGroup();
    CHECK(session.JournalSize() == 0);
    CHECK_FALSE(session.CanUndo());
    CHECK_FALSE(session.GroupOpen());
}

TEST_CASE("an aborted group restores the document and leaves no redo", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    const std::vector<f32> before = Fingerprint(*tree);
    session.BeginGroup("MCP: edit_batch");
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(90.0f))));
    session.Selection().Set(1);
    REQUIRE(session.RemoveSelected());
    session.AbortGroup();
    CHECK(Fingerprint(*session.Nodes()) == before);
    CHECK(session.JournalSize() == 1);
    CHECK_FALSE(session.CanRedo());
    CHECK_FALSE(session.GroupOpen());
    // The user's own entry before it still undoes.
    REQUIRE(session.Undo());
    CHECK_FALSE(session.CanUndo());
}

TEST_CASE("an aborted group that pushed nothing keeps the user's redo", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    REQUIRE(session.Undo());
    REQUIRE(session.CanRedo());
    // A call refused before it wrote anything.
    session.BeginGroup("MCP: refused");
    session.AbortGroup();
    CHECK(session.CanRedo());
    REQUIRE(session.Redo());
    CHECK(session.JournalSize() == 1);
}

TEST_CASE("the user's held selection stays outside the group", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    session.RecordSelection(false, false);
    session.Selection().Set(1);
    session.RecordSelection(false, true); // a marquee still held
    CHECK(session.HoldsSelection());
    session.BeginGroup("MCP: node_edit");
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 2, Moved(20.0f))));
    session.EndGroup();
    CHECK(session.JournalSize() == 2);
    // One Undo takes back the call; the user's selection is the next one.
    REQUIRE(session.Undo());
    CHECK(session.Selection().Primary() == 1);
    REQUIRE(session.Undo());
    CHECK(session.Selection().Empty());
}

TEST_CASE("a group keeps the save point", "[edit][groups]") {
    edit::EditSession session = MakeSession();
    wem::NodeTree* tree = session.Nodes();
    session.MarkSaved("footman.wem");
    session.BeginGroup("MCP: node_edit");
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 1, Moved(70.0f))));
    REQUIRE(session.Commit(edit::SetNodeLocal(*tree, 2, Moved(30.0f))));
    session.EndGroup();
    CHECK(session.Unsaved());
    REQUIRE(session.Undo());
    CHECK_FALSE(session.Unsaved());
    REQUIRE(session.Redo());
    CHECK(session.Unsaved());
}

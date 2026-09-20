// ============================================================================
// G-W5 — Copy and Mirror (EDIT_MODE_WHEEL_PLAN.md §4).
//
// The important one, and the trap it exists for is C1: **a TRS cannot hold a
// reflection.** A mirror matrix has negative determinant, so `FromMatrix` of
// one is not the mirrored node but the nearest proper rotation to it. The
// mirror is therefore done on the TRS components, and what this asserts is that
// the result agrees — exactly — with the reflection done as a matrix, `S M S`,
// computed here independently of how `MirroredTransform` gets there.
//
// It also walks §4.2's payload table row by row, because a kind that later
// grows a model-space field gets it wrong silently otherwise, and it checks C2:
// a copy's name is unique and fits the 79 bytes the `.mdx` writer leaves room
// for.
//
// Device-free: a document built in memory, driven through `EditSession` the way
// the wheel drives it, and every undo checked with `SameReflected` over the
// whole document.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

constexpr f32 kEps = 1e-4f;

wem::Transform Trs(Vector3f t, Quaternion r = Quaternion{0, 0, 0, 1},
                   Vector3f s = Vector3f{1, 1, 1}) {
    wem::Transform out;
    out.translation = t;
    out.rotation = r;
    out.scale = s;
    return out;
}

Quaternion AxisAngle(Vector3f axis, f32 degrees) {
    return Quaternion::from_axis_angle(axis.normalized(), degrees * 3.14159265f / 180.0f);
}

/// The reflection across the plane whose normal is axis @p k, as a matrix. The
/// oracle: the test derives what a mirrored node must look like from THIS, not
/// from the componentwise rule the implementation uses.
Matrix44f Reflect(u32 k) {
    Matrix44f m = Matrix44f::identity();
    m.data[k][k] = -1.0f;
    return m;
}

void CheckClose(const Matrix44f& a, const Matrix44f& b, f32 eps = kEps) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c)
            CHECK(a.data[r][c] == Catch::Approx(b.data[r][c]).margin(eps));
}

void CheckClose(const Vector3f& a, const Vector3f& b, f32 eps = kEps) {
    CHECK(a.x == Catch::Approx(b.x).margin(eps));
    CHECK(a.y == Catch::Approx(b.y).margin(eps));
    CHECK(a.z == Catch::Approx(b.z).margin(eps));
}

wem::Node MakeNode(const char* name, u32 parent, wem::NodeKind kind = wem::NodeKind::Bone) {
    wem::Node node;
    node.name = name;
    node.parent = parent;
    node.kind = kind;
    node.resetPayloadForKind();
    return node;
}

// A two-branch rig, a collision sphere with an off-pivot centre, a collision
// box, a camera with a target and an attachment:
//
//   0 root
//   1   Bone_Arm_L          the chain Copy is aimed at
//   2     Bone_Hand_L
//   3   Bone_Leg_L          a second branch, so the root is not a chain
//   4   collider (sphere, centre away from the pivot)
//   5   crate    (box, corners in model space)
//   6   camera   (with a target)
//   7   Hand Left Ref (attachment)
wem::Document BuildDocument() {
    wem::Document document;
    document.models.emplace_back();
    wem::NodeTree& tree = document.models[0].nodes;
    tree.rig = wem::RigConvention::PivotRelative;
    tree.add(MakeNode("root", wem::kInvalidNode));                            // 0
    tree.add(MakeNode("Bone_Arm_L", 0));                                      // 1
    tree.add(MakeNode("Bone_Hand_L", 1));                                     // 2
    tree.add(MakeNode("Bone_Leg_L", 0));                                      // 3
    tree.add(MakeNode("collider", 1, wem::NodeKind::CollisionShape));         // 4
    tree.add(MakeNode("crate", 0, wem::NodeKind::CollisionShape));            // 5
    tree.add(MakeNode("camera", wem::kInvalidNode, wem::NodeKind::Camera));   // 6
    tree.add(MakeNode("Hand Left Ref", 2, wem::NodeKind::Attachment));        // 7

    tree.nodes[0].local = Trs({0, 0, 0});
    tree.nodes[1].local = Trs({0, 12, 40}, AxisAngle({0, 0, 1}, 25.0f));
    tree.nodes[2].local = Trs({3, 6, -2}, AxisAngle({1, 0, 0}, -35.0f), {1.3f, 0.8f, 1.1f});
    tree.nodes[3].local = Trs({0, 7, -30}, AxisAngle({0, 1, 0}, 18.0f));
    tree.nodes[4].local = Trs({1, 2, 3});
    tree.nodes[5].local = Trs({0, 0, 10});
    tree.nodes[6].local = Trs({120, 45, 60});
    tree.nodes[7].local = Trs({0, 1, 2});

    auto& sphere = std::get<wem::CollisionPayload>(tree.nodes[4].payload);
    sphere.shape.kind = wem::CollisionShapeKind::Sphere;
    sphere.shape.sphere.center = Vector3f{4, 9, 21};
    sphere.shape.sphere.radius = 6.0f;

    auto& box = std::get<wem::CollisionPayload>(tree.nodes[5].payload);
    box.shape.kind = wem::CollisionShapeKind::Box;
    box.shape.box.minimum = Vector3f{-5, 2, 0};
    box.shape.box.maximum = Vector3f{5, 14, 30};

    auto& camera = std::get<wem::CameraPayload>(tree.nodes[6].payload);
    camera.target = Vector3f{0, 18, 55};
    camera.fov = 0.9f;

    edit::ConformPivots(tree);
    return document;
}

struct Fixture {
    edit::EditSession session{BuildDocument(), wem::ProfileId::Wc3Reforged};

    wem::Document& Doc() {
        return session.Document();
    }
    wem::NodeTree& Tree() {
        return *session.Nodes();
    }
    u32 Find(const std::string& name) {
        for (u32 i = 0; i < Tree().size(); ++i)
            if (Tree().nodes[i].name == name)
                return i;
        return wem::kInvalidNode;
    }
};

} // namespace

TEST_CASE("the componentwise mirror IS the matrix reflection", "[copy]") {
    // C1 in one assertion: `S T S` for a TRS, done on the components, equals
    // `S M S` done on the matrix — and `FromMatrix(M * S)`, the obvious wrong
    // answer, does not.
    const wem::Transform source = Trs({7, -3, 11}, AxisAngle({0.3f, -0.8f, 0.5f}, 63.0f),
                                      {1.4f, 0.7f, 1.1f});
    for (u32 k = 0; k < 3; ++k) {
        const Matrix44f reflect = Reflect(k);
        const wem::Transform mirrored =
            edit::MirroredTransform(source, static_cast<edit::MirrorAxis>(k));
        CheckClose(wem::ToMatrix(mirrored), reflect * wem::ToMatrix(source) * reflect);
        // A mirror is not a negative scale: a TRS that carried one would be a
        // left-handed basis, which is what a quaternion cannot express.
        CheckClose(mirrored.scale, source.scale);
    }
}

TEST_CASE("a plain copy leaves the model where it was and lands on top of itself", "[copy]") {
    Fixture f;
    const u32 count = f.Tree().size();
    std::vector<Matrix44f> before;
    for (u32 i = 0; i < count; ++i)
        before.push_back(wem::ToMatrix(f.Tree().worldBind(i)));

    f.session.Selection().SetAll({1, 2});
    REQUIRE(f.session.CopySelected(std::nullopt));
    REQUIRE(f.Tree().size() == count + 2);

    // Every source node is exactly where it was.
    for (u32 i = 0; i < count; ++i)
        CheckClose(wem::ToMatrix(f.Tree().worldBind(i)), before[i]);
    // And each copy stands on its source.
    CheckClose(wem::ToMatrix(f.Tree().worldBind(count)), before[1]);
    CheckClose(wem::ToMatrix(f.Tree().worldBind(count + 1)), before[2]);
    // The copy of a copied parent hangs off THAT copy, not off the original.
    CHECK(f.Tree().nodes[count].parent == 0);
    CHECK(f.Tree().nodes[count + 1].parent == count);
}

TEST_CASE("a mirrored copy's world bind is the source's, reflected", "[copy]") {
    for (u32 k = 0; k < 3; ++k) {
        Fixture f;
        const u32 count = f.Tree().size();
        const Matrix44f reflect = Reflect(k);
        // 2 hangs off 1, which is also copied; 3 hangs off the root, which is
        // not. Both have to come out reflected.
        const Matrix44f armBefore = wem::ToMatrix(f.Tree().worldBind(1));
        const Matrix44f handBefore = wem::ToMatrix(f.Tree().worldBind(2));
        const Matrix44f legBefore = wem::ToMatrix(f.Tree().worldBind(3));

        f.session.Selection().SetAll({1, 2, 3});
        REQUIRE(f.session.CopySelected(static_cast<edit::MirrorAxis>(k)));
        REQUIRE(f.Tree().size() == count + 3);

        CheckClose(wem::ToMatrix(f.Tree().worldBind(count)), reflect * armBefore * reflect);
        CheckClose(wem::ToMatrix(f.Tree().worldBind(count + 1)), reflect * handBefore * reflect);
        CheckClose(wem::ToMatrix(f.Tree().worldBind(count + 2)), reflect * legBefore * reflect);
        // The one whose parent was copied hangs off the copy; the one whose was
        // not keeps the original parent.
        CHECK(f.Tree().nodes[count + 1].parent == count);
        CHECK(f.Tree().nodes[count + 2].parent == 0);
        // And no copy carries a negative scale.
        for (u32 i = 0; i < 3; ++i)
            CheckClose(f.Tree().nodes[count + i].local.scale, f.Tree().nodes[1 + i].local.scale);
    }
}

TEST_CASE("every copy's pivot is its composed rest translation", "[copy]") {
    // D§9.3: on a `PivotRelative` tree the exporter reads `Node::pivot`, so a
    // copy whose pivot was left where the source's was would draw in one place
    // and export to another.
    Fixture f;
    REQUIRE(f.Tree().rig == wem::RigConvention::PivotRelative);
    f.session.Selection().SetAll({1, 2, 3, 4});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    for (u32 i = 0; i < f.Tree().size(); ++i)
        CheckClose(f.Tree().nodes[i].pivot, f.Tree().worldBind(i).translation);
}

TEST_CASE("the model-space payload table, row by row", "[copy]") {
    Fixture f;
    const u32 count = f.Tree().size();
    f.session.Selection().SetAll({4, 5, 6});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));

    // A collision sphere's centre is a MODEL-space point (MDX `CLID`), so it
    // rides the mirror.
    const auto& sphere = std::get<wem::CollisionPayload>(f.Tree().nodes[count].payload);
    CheckClose(sphere.shape.sphere.center, Vector3f{4, -9, 21});
    CHECK(sphere.shape.sphere.radius == Catch::Approx(6.0f)); // a size, not a place

    // So are a box's two corners — and they swap on the mirrored axis, or the
    // box comes out inside out.
    const auto& box = std::get<wem::CollisionPayload>(f.Tree().nodes[count + 1].payload);
    CheckClose(box.shape.box.minimum, Vector3f{-5, -14, 0});
    CheckClose(box.shape.box.maximum, Vector3f{5, -2, 30});

    // A camera aims at a model-space target.
    const auto& camera = std::get<wem::CameraPayload>(f.Tree().nodes[count + 2].payload);
    CheckClose(camera.target, Vector3f{0, -18, 55});
    CHECK(camera.fov == Catch::Approx(0.9f));

    // A plain copy touches none of them.
    Fixture plain;
    const u32 plainCount = plain.Tree().size();
    plain.session.Selection().SetAll({4, 5, 6});
    REQUIRE(plain.session.CopySelected(std::nullopt));
    const auto& same = std::get<wem::CollisionPayload>(plain.Tree().nodes[plainCount].payload);
    CheckClose(same.shape.sphere.center, Vector3f{4, 9, 21});
}

TEST_CASE("a copy gets a name no node answers to", "[copy]") {
    Fixture f;
    // A mirrored copy takes the L/R swap when the name carries one.
    f.session.Selection().SetAll({1, 2});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    CHECK(f.Find("Bone_Arm_R") != wem::kInvalidNode);
    CHECK(f.Find("Bone_Hand_R") != wem::kInvalidNode);

    // A second mirror of the same chain cannot collide with the first: the
    // swapped name is taken, so it falls to the counter.
    f.session.Selection().SetAll({1, 2});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    std::vector<std::string> names;
    for (const wem::Node& node : f.Tree().nodes)
        names.push_back(node.name);
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());

    // An attachment takes the next unclaimed Warcraft III point, because the
    // game finds one by name and "Hand Left Ref01" is a name nothing reads.
    f.session.Selection().SetAll({7});
    REQUIRE(f.session.CopySelected(std::nullopt));
    const wem::Node& copy = f.Tree().nodes.back();
    CHECK(copy.kind == wem::NodeKind::Attachment);
    CHECK(copy.name != "Hand Left Ref");
    bool known = false;
    for (const char* point : edit::AttachmentPointNames())
        known |= copy.name == point;
    CHECK(known);
}

TEST_CASE("a long name copies to a distinct name that still fits the file", "[copy]") {
    // C2: `writeString(name, 80)` copies min(80, size) bytes into a zero-filled
    // 80-byte field, so an 80-byte name leaves no terminator — and two names
    // that differ only past byte 79 are one name in the exported model.
    Fixture f;
    const std::string long78(78, 'x');
    f.Tree().nodes[3].name = long78;
    f.session.Selection().SetAll({3});
    REQUIRE(f.session.CopySelected(std::nullopt));
    const std::string& made = f.Tree().nodes.back().name;
    CHECK(made != long78);
    CHECK(made.size() <= edit::kMaxNodeNameBytes);

    // And again from an 79-byte name, where the stem has to give way.
    f.Tree().nodes[3].name = std::string(79, 'y');
    f.session.Selection().SetAll({3});
    REQUIRE(f.session.CopySelected(std::nullopt));
    CHECK(f.Tree().nodes.back().name.size() <= edit::kMaxNodeNameBytes);
    CHECK(f.Tree().nodes.back().name != f.Tree().nodes[3].name);
}

TEST_CASE("the new nodes are selected, and the primary is the copy of the primary", "[copy]") {
    Fixture f;
    const u32 count = f.Tree().size();
    f.session.Selection().SetAll({1, 2, 3});
    f.session.Selection().Add(2); // the primary
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    CHECK(f.session.Selection().Nodes() == std::vector<u32>{count, count + 1, count + 2});
    // Sources ascend as {1, 2, 3}, so 2's copy is the middle one — the gizmo
    // lands on the thing that was just made.
    CHECK(f.session.Selection().Primary() == count + 1);
}

TEST_CASE("a copy undoes to a byte-identical document, and redoes", "[copy]") {
    Fixture f;
    const wem::Document original = f.Doc();
    f.session.Selection().SetAll({1, 2, 4, 6});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    const wem::Document copied = f.Doc();
    CHECK_FALSE(wem::SameReflected(f.Doc(), original));

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    // Undoing drops the nodes the copy had selected: nothing names an index
    // the tree no longer has.
    for (const u32 node : f.session.Selection().Nodes())
        CHECK(node < f.Tree().size());

    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), copied));
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("copying nothing does nothing", "[copy]") {
    Fixture f;
    const wem::Document original = f.Doc();
    CHECK_FALSE(f.session.CopySelected(std::nullopt));
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.session.JournalSize() == 0);
}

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
//
// G-W6 — the copies' animation (W6) is at the end. Its oracle is the host
// sampler, which is the renderer's own arithmetic (anim_sample.h): a mirrored
// copy's skinning matrix at every time has to be the source's, reflected — so
// what is checked is the motion the user sees, not the rule that makes it.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <numeric>
#include <span>
#include <string>
#include <utility>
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
    edit::EditSession session;

    explicit Fixture(wem::Document document = BuildDocument())
        : session(std::move(document), wem::ProfileId::Wc3Reforged) {}

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[0];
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

TEST_CASE("a copy numbered before its parent's is solved against that parent's copy", "[copy]") {
    // An `.mdx` import numbers the bones ahead of the helpers they hang from,
    // so a child can come before its parent — and the copies keep that order.
    // Solved in index order, the arm's copy would read a helper copy still
    // holding its source's unreflected local. The fixture above numbers every
    // parent first, which is how this went unseen until G-W6's corpus arm.
    wem::NodeTree tree;
    tree.rig = wem::RigConvention::PivotRelative;
    tree.add(MakeNode("Bone_Arm_L", 2));                                         // 0
    tree.add(MakeNode("Bone_Hand_L", 0));                                        // 1
    tree.add(MakeNode("Helper_L", wem::kInvalidNode, wem::NodeKind::Helper));    // 2
    tree.nodes[0].local = Trs({2, 9, 4}, AxisAngle({0, 0, 1}, 30.0f));
    tree.nodes[1].local = Trs({0, 6, -3}, AxisAngle({1, 0, 0}, -20.0f));
    tree.nodes[2].local = Trs({5, 15, 150}, AxisAngle({0.3f, 0.2f, 1}, 40.0f));
    tree.invalidateHierarchy();
    edit::ConformPivots(tree);
    for (u32 k = 0; k < 3; ++k) {
        wem::NodeTree copied = tree;
        const edit::NodeCopyEdit copy = edit::CopyNodes(copied, {0, 1, 2}, static_cast<edit::MirrorAxis>(k));
        REQUIRE(copy.nodes.size() == 3);
        CHECK(copied.nodes[3].parent == 5);
        const Matrix44f reflect = Reflect(k);
        for (u32 i = 0; i < 3; ++i) {
            CheckClose(wem::ToMatrix(copied.worldBind(3 + i)), reflect * wem::ToMatrix(copied.worldBind(i)) * reflect);
            CheckClose(copied.nodes[3 + i].pivot, copied.worldBind(3 + i).translation);
        }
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
    for (const char* point : edit::AttachmentPointNames(wem::ProfileId::Generic))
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

// ============================================================================
// G-W6 — the copies' animation (EDIT_MODE_WHEEL_PLAN.md W6).
// ============================================================================

namespace {

template <class T>
std::vector<u8> Bytes(std::initializer_list<T> values) {
    std::vector<u8> out(values.size() * sizeof(T));
    std::memcpy(out.data(), values.begin(), out.size());
    return out;
}

template <class T>
T Element(const std::vector<u8>& bytes, usize index) {
    T out;
    std::memcpy(&out, bytes.data() + index * sizeof(T), sizeof(T));
    return out;
}

f32 Dot(const Quaternion& a, const Quaternion& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

void AddChannel(wem::Model& model, u32 id, u32 node, wem::Channel channel, wem::geom::AttrType type,
                std::vector<u8> init = {}) {
    wem::AnimChannel out;
    out.id = id;
    out.target.kind = wem::TrackTarget::Kind::Node;
    out.target.node = node;
    out.target.channel = channel;
    out.valueType = type;
    out.initValue = std::move(init);
    model.animChannels.add(out);
}

wem::SubTrack Keys(u32 channel, wem::Interpolation interp, std::vector<f32> times, std::vector<u8> values,
                   std::vector<f32> tcb = {}) {
    wem::SubTrack track;
    track.channel = channel;
    track.interp = interp;
    track.times = std::move(times);
    track.values = std::move(values);
    track.tcb = std::move(tcb);
    return track;
}

// Ids that start high and skip, so a clone that reused one, or took the
// table's size for the next id, collides with a channel that is there.
enum : u32 {
    kArmT = 40,
    kArmR = 41,
    kArmS = 42,
    kHandT = 43,
    kHandR = 44,
    kLegT = 46,
    kLegS = 47,
    kArmVis = 48,
    kRootR = 50,
};

/// `BuildDocument`, an event node under the hand (8), and two clips:
///
/// - "Walk", an animation: the arm keyed T (Bezier), R (Hermite, with squad
///   points of its own) and S; the hand T (Hermite, with TCB) and R; the leg T;
///   and the event node fired twice. With @p rootTurns the root turns too.
/// - "Idle", a global loop of TWO containers: the leg's scale in the first,
///   the arm's visibility in the second.
wem::Document BuildAnimatedDocument(bool rootTurns = false) {
    using wem::Channel;
    using wem::Interpolation;
    using wem::geom::AttrType;
    wem::Document document = BuildDocument();
    wem::NodeTree& tree = document.models[0].nodes;
    tree.add(MakeNode("SNDxTEST", 2, wem::NodeKind::Event)); // 8
    tree.nodes[8].local = Trs({0, 0, 1});
    edit::ConformPivots(tree);

    wem::Model& model = document.models[0];
    AddChannel(model, kArmT, 1, Channel::Translation, AttrType::F32x3, Bytes<Vector3f>({{1, 2, 3}}));
    AddChannel(model, kArmR, 1, Channel::Rotation, AttrType::Quat,
               Bytes<Quaternion>({AxisAngle({0, 1, 1}, 10.0f)}));
    AddChannel(model, kArmS, 1, Channel::Scale, AttrType::F32x3);
    AddChannel(model, kHandT, 2, Channel::Translation, AttrType::F32x3);
    AddChannel(model, kHandR, 2, Channel::Rotation, AttrType::Quat);
    AddChannel(model, kLegT, 3, Channel::Translation, AttrType::F32x3);
    AddChannel(model, kLegS, 3, Channel::Scale, AttrType::F32x3);
    AddChannel(model, kArmVis, 1, Channel::Visibility, AttrType::F32);
    if (rootTurns)
        AddChannel(model, kRootR, 0, Channel::Rotation, AttrType::Quat);

    wem::Clip walk;
    walk.name = "Walk";
    walk.model = 0;
    walk.duration = 1.0f;
    walk.looping = true;
    walk.containers.emplace_back();
    std::vector<wem::SubTrack>& keys = walk.containers[0].subTracks;
    keys.push_back(Keys(kArmT, Interpolation::Bezier, {0.0f, 0.4f, 1.0f},
                        Bytes<Vector3f>({{0, 0, 0}, {1, -2, 0.5f}, {2, 3, -1},  //
                                         {4, 6, -3}, {2, 1, 2}, {6, 7, 1},      //
                                         {0, 0, 0}, {-1, 0, 0}, {1, 0, 0}})));
    keys.push_back(Keys(kArmR, Interpolation::Hermite, {0.0f, 0.5f, 1.0f},
                        Bytes<Quaternion>({AxisAngle({0, 0, 1}, 0.0f), AxisAngle({0, 0, 1}, -5.0f),
                                           AxisAngle({0, 0, 1}, 5.0f),  //
                                           AxisAngle({0.2f, 1, 0.4f}, 50.0f), AxisAngle({0.2f, 1, 0.4f}, 40.0f),
                                           AxisAngle({0.2f, 1, 0.4f}, 60.0f),  //
                                           AxisAngle({0, 0, 1}, 0.0f), AxisAngle({1, 0, 0}, -5.0f),
                                           AxisAngle({1, 0, 0}, 5.0f)})));
    keys.push_back(Keys(kArmS, Interpolation::Linear, {0.0f, 1.0f},
                        Bytes<Vector3f>({{1, 1, 1}, {1.2f, 0.9f, 1.1f}})));
    keys.push_back(Keys(kHandT, Interpolation::Hermite, {0.0f, 0.3f, 0.7f},
                        Bytes<Vector3f>({{0, 0, 0}, {1, 1, 0}, {1, 1, 0},   //
                                         {2, -1, 3}, {0, 2, 1}, {0, 2, 1},  //
                                         {-1, 0, 2}, {1, 0, 0}, {1, 0, 0}}),
                        {0.2f, -0.3f, 0.1f, 0.0f, 0.0f, 0.0f, -0.5f, 0.4f, 0.25f}));
    keys.push_back(Keys(kHandR, Interpolation::Linear, {0.0f, 0.6f},
                        Bytes<Quaternion>({AxisAngle({1, 0, 0}, 0.0f), AxisAngle({1, 0.5f, -0.3f}, -70.0f)})));
    keys.push_back(Keys(kLegT, Interpolation::Linear, {0.0f, 1.0f}, Bytes<Vector3f>({{0, 0, 0}, {0, 5, 0}})));
    if (rootTurns)
        keys.push_back(Keys(kRootR, Interpolation::Linear, {0.0f, 1.0f},
                            Bytes<Quaternion>({AxisAngle({0, 0, 1}, 0.0f), AxisAngle({0.3f, 0.2f, 1}, 80.0f)})));
    walk.events.push_back(wem::ClipEvent{0.25f, 8, "SNDxTEST", 0});
    walk.events.push_back(wem::ClipEvent{0.75f, 8, "SNDxTEST", 0});
    document.clips.push_back(std::move(walk));

    wem::Clip idle;
    idle.name = "Idle";
    idle.model = 0;
    idle.duration = 2.0f;
    idle.looping = true;
    idle.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
    idle.containers.resize(2);
    idle.containers[0].subTracks.push_back(
        Keys(kLegS, Interpolation::Linear, {0.0f, 2.0f}, Bytes<Vector3f>({{1, 1, 1}, {1.5f, 1.5f, 1.5f}})));
    idle.containers[1].subTracks.push_back(
        Keys(kArmVis, Interpolation::Step, {0.0f, 1.0f}, Bytes<f32>({1.0f, 0.0f})));
    document.clips.push_back(std::move(idle));
    return document;
}

/// The sub-track driving @p channel in one container of one clip, or null.
const wem::SubTrack* TrackIn(const wem::Document& document, u32 clip, u32 container, u32 channel) {
    for (const wem::SubTrack& track : document.clips[clip].containers[container].subTracks)
        if (track.channel == channel)
            return &track;
    return nullptr;
}

/// The channel of @p copy that animates what @p source animates, or null.
const wem::AnimChannel* CloneOf(const wem::Model& model, const wem::AnimChannel& source, u32 copy) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == copy &&
            channel.target.channel == source.target.channel && channel.target.sub == source.target.sub)
            return &channel;
    return nullptr;
}

const u32 kPoseTimesMs[] = {0, 150, 400, 500, 820, 1000};

} // namespace

TEST_CASE("a copy carries its source's animation on channels of its own", "[copy][anim]") {
    Fixture f(BuildAnimatedDocument());
    const wem::Document before = f.Doc();
    const u32 count = f.Tree().size();
    f.session.Selection().SetAll({1, 2, 8});
    REQUIRE(f.session.CopySelected(std::nullopt));
    const auto copyOf = [&](u32 node) {
        return node == 1 ? count : node == 2 ? count + 1 : node == 8 ? count + 2 : wem::kInvalidNode;
    };

    const std::vector<wem::AnimChannel>& was = before.models[0].animChannels.channels;
    const std::vector<wem::AnimChannel>& now = f.Model().animChannels.channels;
    // What was there is exactly as it was, where it was.
    REQUIRE(now.size() >= was.size());
    for (usize c = 0; c < was.size(); ++c)
        CHECK(wem::SameReflected(now[c], was[c]));
    // One clone per channel of a copied node — the arm's four, the hand's two
    // — and none for the leg, which was not copied.
    CHECK(now.size() == was.size() + 6);
    u32 highest = 0;
    for (const wem::AnimChannel& channel : was)
        highest = std::max(highest, channel.id);
    std::vector<u32> ids;
    for (usize c = was.size(); c < now.size(); ++c) {
        CHECK(now[c].id > highest); // never an id something had
        ids.push_back(now[c].id);
    }
    std::sort(ids.begin(), ids.end());
    CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());

    for (const wem::AnimChannel& source : was) {
        const u32 copy = copyOf(source.target.node);
        if (copy == wem::kInvalidNode)
            continue;
        const wem::AnimChannel* clone = CloneOf(f.Model(), source, copy);
        REQUIRE(clone != nullptr);
        CHECK(clone->valueType == source.valueType);
        CHECK(clone->initValue == source.initValue);
        // Its keys, in every clip, in the container its source's are in —
        // which for the arm's visibility is the global loop's SECOND.
        for (u32 clip = 0; clip < before.clips.size(); ++clip) {
            for (u32 k = 0; k < before.clips[clip].containers.size(); ++k) {
                const wem::SubTrack* keys = TrackIn(before, clip, k, source.id);
                const wem::SubTrack* twin = TrackIn(f.Doc(), clip, k, clone->id);
                CHECK((keys == nullptr) == (twin == nullptr));
                if (!keys || !twin)
                    continue;
                CHECK(twin->interp == keys->interp);
                CHECK(twin->times == keys->times);
                CHECK(twin->values == keys->values);
                CHECK(twin->tcb == keys->tcb);
            }
        }
    }
    const wem::AnimChannel* armVis = CloneOf(f.Model(), *before.models[0].animChannels.find(kArmVis), count);
    REQUIRE(armVis != nullptr);
    CHECK(TrackIn(f.Doc(), 1, 1, armVis->id) != nullptr);

    // The event node fires when its source does, at the copy, under its name.
    const std::vector<wem::ClipEvent>& events = f.Doc().clips[0].events;
    REQUIRE(events.size() == 4);
    for (usize e = 0; e < 2; ++e) {
        CHECK(events[2 + e].node == count + 2);
        CHECK(events[2 + e].time == events[e].time);
        CHECK(events[2 + e].name == f.Tree().nodes[count + 2].name);
    }

    // And a plain copy stands on its source at every moment, not only at rest.
    for (const u32 ms : kPoseTimesMs) {
        const edit::NodePose pose = edit::PoseNodes(f.Doc(), 0, edit::PoseTime{0, ms, 0});
        CheckClose(pose.frame[count], pose.frame[1], 1e-3f);
        CheckClose(pose.frame[count + 1], pose.frame[2], 1e-3f);
    }
}

TEST_CASE("a mirrored copy moves as the reflection of its source", "[copy][anim]") {
    // The oracle is the renderer's arithmetic, not the key rule: whatever the
    // sampler makes of a Bezier translation, a Hermite rotation's squad points
    // and a TCB key, the copy's skinning matrix has to be the source's,
    // reflected — `S K S` — at every time, on every axis.
    for (u32 k = 0; k < 3; ++k) {
        Fixture f(BuildAnimatedDocument());
        const u32 count = f.Tree().size();
        const Matrix44f reflect = Reflect(k);
        f.session.Selection().SetAll({1, 2});
        REQUIRE(f.session.CopySelected(static_cast<edit::MirrorAxis>(k)));
        for (const u32 ms : kPoseTimesMs) {
            const edit::NodePose pose = edit::PoseNodes(f.Doc(), 0, edit::PoseTime{0, ms, 0});
            CheckClose(pose.skin[count], reflect * pose.skin[1] * reflect, 1e-3f);
            CheckClose(pose.skin[count + 1], reflect * pose.skin[2] * reflect, 1e-3f);
            CheckClose(pose.frame[count], reflect * pose.frame[1] * reflect, 1e-3f);
            CheckClose(pose.frame[count + 1], reflect * pose.frame[2] * reflect, 1e-3f);
        }
    }
}

TEST_CASE("under a parent that was not copied a mirrored copy reflects its own motion", "[copy][anim]") {
    // The root turns and is not copied, so the copy cannot be the reflection of
    // the source's WORLD motion — its parent is not reflected. What it is, is
    // the reflection of the motion it makes relative to that parent: row
    // vectors, child first, `skin = own * parent`.
    Fixture f(BuildAnimatedDocument(true));
    const u32 count = f.Tree().size();
    const Matrix44f reflect = Reflect(1);
    f.session.Selection().SetAll({1});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    bool turned = false;
    for (const u32 ms : kPoseTimesMs) {
        const edit::NodePose pose = edit::PoseNodes(f.Doc(), 0, edit::PoseTime{0, ms, 0});
        const Matrix44f parent = pose.skin[0];
        const Matrix44f own = pose.skin[1] * Matrix44f::inverse(parent);
        CheckClose(pose.skin[count], reflect * own * reflect * parent, 1e-3f);
        turned = turned || std::abs(parent.data[0][0] - 1.0f) > 0.1f;
    }
    CHECK(turned); // or this is the case above again
}

TEST_CASE("a mirrored key is its source key reflected with its tangents and its rest", "[copy][anim]") {
    // Across Y: a vector keeps x and z, a quaternion keeps y and w. Every
    // element of a key goes — the value, a Hermite key's tangents and a Bezier
    // key's controls — and so does the channel's rest. A scale, a visibility
    // and a TCB key's parameters are not reflected.
    Fixture f(BuildAnimatedDocument());
    const wem::Document before = f.Doc();
    const u32 count = f.Tree().size();
    f.session.Selection().SetAll({1, 2});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));

    const auto checkVector = [](const Vector3f& copy, const Vector3f& source) {
        CHECK(copy.x == source.x);
        CHECK(copy.y == -source.y);
        CHECK(copy.z == source.z);
    };
    const auto checkRotation = [](const Quaternion& copy, const Quaternion& source) {
        CHECK(copy.x == -source.x);
        CHECK(copy.y == source.y);
        CHECK(copy.z == -source.z);
        CHECK(copy.w == source.w);
    };
    u32 checked = 0;
    for (const wem::AnimChannel& source : before.models[0].animChannels.channels) {
        if (source.target.node != 1 && source.target.node != 2)
            continue;
        const wem::AnimChannel* clone = CloneOf(f.Model(), source, source.target.node == 1 ? count : count + 1);
        REQUIRE(clone != nullptr);
        const wem::Channel what = source.target.channel;
        if (source.hasInitValue()) {
            if (what == wem::Channel::Translation)
                checkVector(Element<Vector3f>(clone->initValue, 0), Element<Vector3f>(source.initValue, 0));
            if (what == wem::Channel::Rotation)
                checkRotation(Element<Quaternion>(clone->initValue, 0), Element<Quaternion>(source.initValue, 0));
        }
        for (u32 clip = 0; clip < before.clips.size(); ++clip) {
            for (u32 k = 0; k < before.clips[clip].containers.size(); ++k) {
                const wem::SubTrack* keys = TrackIn(before, clip, k, source.id);
                const wem::SubTrack* twin = TrackIn(f.Doc(), clip, k, clone->id);
                if (!keys || !twin)
                    continue;
                REQUIRE(twin->values.size() == keys->values.size());
                CHECK(twin->times == keys->times);
                CHECK(twin->tcb == keys->tcb);
                const usize elements = keys->values.size() / wem::geom::AttrTypeSize(source.valueType);
                for (usize e = 0; e < elements; ++e) {
                    if (what == wem::Channel::Translation)
                        checkVector(Element<Vector3f>(twin->values, e), Element<Vector3f>(keys->values, e));
                    else if (what == wem::Channel::Rotation)
                        checkRotation(Element<Quaternion>(twin->values, e), Element<Quaternion>(keys->values, e));
                }
                if (what != wem::Channel::Translation && what != wem::Channel::Rotation)
                    CHECK(twin->values == keys->values);
                ++checked;
            }
        }
    }
    CHECK(checked == 6); // arm T, R, S, visibility; hand T, R
}

namespace {

enum : u32 { kThighT = 5, kThighR = 6, kShinR = 7 };

/// An `.m3`-style rig, whose channels hold the whole local rather than an
/// offset from it. The pelvis stands off the mirror plane and turned, so the
/// reflection of the pelvis is not the pelvis, and it is NOT copied: the copy
/// of the thigh lives in an unreflected frame. The thigh's rotation keys hold a
/// `q, -q` flip on purpose.
wem::Document BuildExplicitDocument() {
    using wem::Channel;
    using wem::Interpolation;
    using wem::geom::AttrType;
    wem::Document document;
    document.models.emplace_back();
    wem::NodeTree& tree = document.models[0].nodes;
    tree.rig = wem::RigConvention::ExplicitBind;
    tree.add(MakeNode("pelvis", wem::kInvalidNode)); // 0
    tree.add(MakeNode("Thigh_L", 0));                // 1
    tree.add(MakeNode("Shin_L", 1));                 // 2
    tree.nodes[0].local = Trs({3, 6, 30}, AxisAngle({0.2f, 0.1f, 1}, 30.0f));
    tree.nodes[1].local = Trs({2, 5, -8}, AxisAngle({1, 0, 0}, 20.0f));
    tree.nodes[2].local = Trs({0, 1, -14}, AxisAngle({0, 1, 0}, -15.0f));

    wem::Model& model = document.models[0];
    AddChannel(model, kThighT, 1, Channel::Translation, AttrType::F32x3);
    AddChannel(model, kThighR, 1, Channel::Rotation, AttrType::Quat);
    AddChannel(model, kShinR, 2, Channel::Rotation, AttrType::Quat);

    wem::Clip walk;
    walk.name = "Walk";
    walk.model = 0;
    walk.duration = 1.0f;
    walk.containers.emplace_back();
    std::vector<wem::SubTrack>& keys = walk.containers[0].subTracks;
    keys.push_back(Keys(kThighT, Interpolation::Hermite, {0.0f, 0.5f, 1.0f},
                        Bytes<Vector3f>({{2, 5, -8}, {0.5f, 1, 0}, {0.5f, 1, 0},  //
                                         {3, 4, -7}, {1, -1, 0}, {1, -1, 0},      //
                                         {2, 6, -9}, {0, 0, 1}, {0, 0, 1}})));
    const Quaternion flipped = AxisAngle({1, 0.2f, 0}, 45.0f);
    keys.push_back(Keys(kThighR, Interpolation::Linear, {0.0f, 0.5f, 1.0f},
                        Bytes<Quaternion>({AxisAngle({1, 0, 0}, 20.0f),
                                           Quaternion{-flipped.x, -flipped.y, -flipped.z, -flipped.w},
                                           AxisAngle({1, 0, 0.3f}, 10.0f)})));
    keys.push_back(Keys(kShinR, Interpolation::Linear, {0.0f, 0.5f, 1.0f},
                        Bytes<Quaternion>({AxisAngle({0, 1, 0}, -15.0f), AxisAngle({0, 1, 0}, -60.0f),
                                           AxisAngle({0, 1, 0}, -15.0f)})));
    document.clips.push_back(std::move(walk));
    return document;
}

/// A Hermite segment a quarter of the way in: the cubic's weights at s = 1/4.
/// Any Hermite of this shape — values weighted to sum to one, derivatives not
/// — is carried by an affine map exactly when the derivatives take its linear
/// part alone. Not the middle: there the two tangents weigh +1/8 and -1/8, so
/// the same offset wrongly added to both cancels and hides.
Vector3f HermiteQuarter(const Vector3f& from, const Vector3f& out, const Vector3f& in, const Vector3f& to) {
    return from * 0.84375f + out * 0.140625f + to * 0.15625f - in * 0.046875f;
}

Quaternion NlerpQuarter(const Quaternion& a, const Quaternion& b) {
    return Quaternion{0.75f * a.x + 0.25f * b.x, 0.75f * a.y + 0.25f * b.y, 0.75f * a.z + 0.25f * b.z,
                      0.75f * a.w + 0.25f * b.w}
        .normalized();
}

} // namespace

TEST_CASE("an explicit-bind copy under a parent that was not copied moves as the reflection", "[copy][anim]") {
    // `.m3` and D3 key the whole local, so the thigh's copy — under a pelvis
    // that stayed where it was — carries the frame its rest local was solved
    // in, and the shin's copy — under the thigh's — does not. Checked by
    // composing the keys by hand: at every key, and a quarter into the first
    // span, where a Hermite tangent that took the frame's translation would
    // show.
    for (u32 k = 0; k < 3; ++k) {
        wem::Document document = BuildExplicitDocument();
        const edit::NodeCopyEdit copy = edit::CopyNodes(document, 0, {1, 2}, static_cast<edit::MirrorAxis>(k));
        REQUIRE(copy.nodes.size() == 2);
        const wem::NodeTree& tree = document.models[0].nodes;
        const wem::Model& model = document.models[0];
        const Matrix44f reflect = Reflect(k);
        const wem::Transform pelvis = tree.worldBind(0);

        const wem::AnimChannel* cloneT = CloneOf(model, *model.animChannels.find(kThighT), 3);
        const wem::AnimChannel* cloneR = CloneOf(model, *model.animChannels.find(kThighR), 3);
        const wem::AnimChannel* cloneShin = CloneOf(model, *model.animChannels.find(kShinR), 4);
        REQUIRE(cloneT != nullptr);
        REQUIRE(cloneR != nullptr);
        REQUIRE(cloneShin != nullptr);
        const wem::SubTrack& thighT = *TrackIn(document, 0, 0, kThighT);
        const wem::SubTrack& thighR = *TrackIn(document, 0, 0, kThighR);
        const wem::SubTrack& shinR = *TrackIn(document, 0, 0, kShinR);
        const wem::SubTrack& copyT = *TrackIn(document, 0, 0, cloneT->id);
        const wem::SubTrack& copyR = *TrackIn(document, 0, 0, cloneR->id);
        const wem::SubTrack& copyShin = *TrackIn(document, 0, 0, cloneShin->id);

        // The thigh and the shin in the world, from a thigh translation and
        // rotation and a shin rotation, composed as the rig composes them.
        const auto worlds = [&](const Vector3f& t, const Quaternion& r, const Quaternion& shin, u32 upper,
                                u32 lower) {
            const wem::Transform thigh = wem::Compose(pelvis, Trs(t, r, tree.nodes[upper].local.scale));
            const wem::Transform below =
                wem::Compose(thigh, Trs(tree.nodes[lower].local.translation, shin, tree.nodes[lower].local.scale));
            return std::pair{wem::ToMatrix(thigh), wem::ToMatrix(below)};
        };
        const auto check = [&](const Vector3f& t, const Quaternion& r, const Quaternion& shin, const Vector3f& ct,
                               const Quaternion& cr, const Quaternion& cshin) {
            const auto [upper, lower] = worlds(t, r, shin, 1, 2);
            const auto [copyUpper, copyLower] = worlds(ct, cr, cshin, 3, 4);
            CheckClose(copyUpper, reflect * upper * reflect, 1e-3f);
            CheckClose(copyLower, reflect * lower * reflect, 1e-3f);
        };
        for (usize key = 0; key < 3; ++key)
            check(Element<Vector3f>(thighT.values, key * 3), Element<Quaternion>(thighR.values, key),
                  Element<Quaternion>(shinR.values, key), Element<Vector3f>(copyT.values, key * 3),
                  Element<Quaternion>(copyR.values, key), Element<Quaternion>(copyShin.values, key));
        // Key 0's out tangent is element 2, key 1's in tangent element 4.
        const auto move = [](const wem::SubTrack& t) {
            return HermiteQuarter(Element<Vector3f>(t.values, 0), Element<Vector3f>(t.values, 2),
                                  Element<Vector3f>(t.values, 4), Element<Vector3f>(t.values, 3));
        };
        const auto spin = [](const wem::SubTrack& r) {
            return NlerpQuarter(Element<Quaternion>(r.values, 0), Element<Quaternion>(r.values, 1));
        };
        check(move(thighT), spin(thighR), spin(shinR), move(copyT), spin(copyR), spin(copyShin));

        // One hemisphere: every adjacent pair keeps its dot product — the
        // continuous ones stay continuous and the source's own flip is kept
        // as the flip it was, neither made nor mended by the mirror.
        for (usize key = 0; key + 1 < 3; ++key)
            CHECK(Dot(Element<Quaternion>(copyR.values, key), Element<Quaternion>(copyR.values, key + 1)) ==
                  Catch::Approx(
                      Dot(Element<Quaternion>(thighR.values, key), Element<Quaternion>(thighR.values, key + 1)))
                      .margin(1e-5));
    }
}

TEST_CASE("an animated copy undoes to a byte-identical document and redoes", "[copy][anim]") {
    // The leg's scale lives in the global loop's FIRST container and the arm's
    // visibility in its second, so the undo has two containers to trim.
    Fixture f(BuildAnimatedDocument());
    const wem::Document original = f.Doc();
    f.session.Selection().SetAll({1, 2, 3, 8});
    REQUIRE(f.session.CopySelected(edit::MirrorAxis::Y));
    const wem::Document copied = f.Doc();
    CHECK(f.Model().animChannels.channels.size() > original.models[0].animChannels.channels.size());

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), copied));
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));

    // Stepped on the tree alone, a copy that wrote channels is left as it is:
    // half of it undone would leave channels naming nodes that are gone.
    const edit::NodeCopyEdit copy = edit::CopyNodes(f.Doc(), 0, {1}, std::nullopt);
    REQUIRE(copy.Animated());
    const u32 size = f.Tree().size();
    edit::Undo(f.Tree(), copy);
    CHECK(f.Tree().size() == size);
}

namespace {

std::filesystem::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return std::filesystem::path(v);
    return std::filesystem::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::vector<u8> ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

/// Whether @p a and @p b agree to a thousandth of their size: a Warcraft III
/// rig spans hundreds of units, and an absolute margin would be either
/// meaningless at the pivots or unreachable at the far end of a wing.
bool CloseRelative(const Matrix44f& a, const Matrix44f& b) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c)
            if (std::abs(a.data[r][c] - b.data[r][c]) > 1e-3f * (1.0f + std::abs(b.data[r][c])))
                return false;
    return true;
}

} // namespace

TEST_CASE("a mirrored copy of the whole rig moves as its reflection across the corpus", "[copy][anim][corpus]") {
    // The synthetic clips above are detached and keyed by hand. A Warcraft III
    // clip is neither: it still sits on the window it was imported with, keeps
    // its neighbours' bracket keys, runs global sequences on a clock of their
    // own and hangs nodes off don't-inherit flags. So every animated model of
    // the corpus is copied WHOLE and mirrored — every copy then hangs off a
    // copy — and every copy's frame has to be its source's reflected, at five
    // times of every animation. The sampler is held to the renderer across
    // this same corpus by A1 (anim_sample_test), so what is checked here is
    // what the file `toMdx` writes of the copy will play.
    const std::filesystem::path root = CorpusRoot();
    // A gate that passes on nothing is the one most likely to be trusted by
    // mistake, so a missing corpus fails, as A1's does.
    REQUIRE(std::filesystem::exists(root));
    u32 limit = ~0u;
    if (const char* v = std::getenv("WDX_W6_CORPUS_LIMIT"); v && *v)
        limit = static_cast<u32>(std::strtoul(v, nullptr, 10));
    u32 models = 0;
    u32 poses = 0;
    u32 misses = 0;
    std::vector<std::string> failing;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
         it != end && models < limit; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".mdx")
            continue;
        const std::vector<u8> bytes = ReadFile(it->path());
        if (bytes.empty())
            continue;
        wem::MdxConverter converter;
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        if (!imported.ok() || imported->models.empty())
            continue;
        wem::Document document = std::move(*imported.value);
        const edit::TimelineClips clips = edit::ListTimelineClips(document, 0);
        if (clips.animations.empty())
            continue;
        const u32 count = document.models[0].nodes.size();
        if (count == 0)
            continue;
        // One axis per model, in turn: all three are covered without tripling
        // the run.
        const u32 k = models % 3;
        ++models;
        std::vector<u32> all(count);
        std::iota(all.begin(), all.end(), 0u);
        const edit::NodeCopyEdit copy = edit::CopyNodes(document, 0, all, static_cast<edit::MirrorAxis>(k));
        if (copy.nodes.size() != count) {
            ++misses;
            failing.push_back(it->path().filename().string() + ": copied " + std::to_string(copy.nodes.size()) +
                              " of " + std::to_string(count));
            continue;
        }
        const Matrix44f reflect = Reflect(k);
        for (const u32 clip : clips.animations) {
            const u32 duration = edit::ClipMs(document.clips[clip]);
            for (u32 step = 0; step < 5; ++step) {
                const edit::PoseTime when{clip, duration * step / 4, static_cast<i32>(duration / 3)};
                const edit::NodePose pose = edit::PoseNodes(document, 0, when);
                for (u32 n = 0; n < count; ++n) {
                    ++poses;
                    if (CloseRelative(pose.frame[count + n], reflect * pose.frame[n] * reflect))
                        continue;
                    if (misses++ < 8)
                        failing.push_back(it->path().filename().string() + " '" + document.clips[clip].name +
                                          "' @" + std::to_string(when.ms) + " node '" +
                                          document.models[0].nodes.nodes[n].name + "'");
                }
            }
        }
    }
    std::cout << "W6 corpus: " << models << " models, " << poses << " node poses compared, " << misses
              << " misses\n";
    for (const std::string& line : failing)
        std::cout << "  " << line << "\n";
    CHECK(models > 0);
    CHECK(misses == 0);
}

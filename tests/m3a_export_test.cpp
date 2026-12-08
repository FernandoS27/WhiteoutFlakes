// ============================================================================
// "Export to M3A" (`m3a_export.h`): the clips of one skeleton keyed for
// another's, checked by attaching the written file to the target through the
// real adapter and playing both. A bone moves the mesh by its skin matrix
// (inverse bind × world), so that is what has to agree, bone for bone.
// ============================================================================

#include "export/m3a_export.h"
#include "io/m3/m3_billboard.h"
#include "io/m3/m3_model_adapter.h"
#include "m3_anim_builders.h"

#include <whiteout/models/m3/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace m3fix;

namespace {

Quaternion About(Vector3f axis, f32 degrees) {
    const f32 half = degrees * std::numbers::pi_v<f32> / 360.0f;
    const f32 s = std::sin(half);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(half)};
}

Matrix44f BindAt(Vector3f at, Quaternion q = {0, 0, 0, 1}) {
    Matrix44f m = io::M3RotationRows(q);
    m.data[3][0] = at.x;
    m.data[3][1] = at.y;
    m.data[3][2] = at.z;
    return m;
}

// Ids apart, so a test can tell which side named a track.
constexpr u32 kOurs = 1000, kTheirs = 2000;
enum : u32 { kPos = 0, kRot = 1, kScl = 2 };
u32 Id(u32 base, u32 bone, u32 channel) {
    return base + bone * 4 + channel;
}

// The target: Root > Hip > Knee > Ankle, and a Tail off the root, every
// channel named an id; no clip of its own.
m3::Model Target() {
    ModelBuilder mb;
    const auto bone = [&](const char* name, i32 parent, u32 index, Vector3f local) {
        mb.Bone(name, parent, Ref(Id(kTheirs, index, kPos), local), Ref(Id(kTheirs, index, kRot), Quaternion{0, 0, 0, 1}),
                Ref(Id(kTheirs, index, kScl), Vector3f{1, 1, 1}));
    };
    bone("Root", -1, 0, {0, 0, 0});
    bone("Hip", 0, 1, {0, 0, 1});
    bone("Knee", 1, 2, {0, 0, -0.5f});
    bone("Ankle", 2, 3, {0.1f, 0, -0.5f});
    bone("Tail", 0, 4, {0, -0.3f, 1});
    std::vector<Matrix44f> iref;
    for (const Vector3f at : {Vector3f{0, 0, 0}, Vector3f{0, 0, 1}, Vector3f{0, 0, 0.5f}, Vector3f{0.1f, 0, 0},
                              Vector3f{0, -0.3f, 1}})
        iref.push_back(Matrix44f::inverse(BindAt(at)));
    mb.Iref(iref);
    return mb.Build();
}

const Quaternion kAnkleBind = About({0, 0, 1}, 90.0f);

// Ours, as a rig rebuilt elsewhere: the ankle hangs off the hip and is bound
// turned a quarter, and a helper the target has none of moves too.
m3::Model Ours() {
    ModelBuilder mb;
    mb.Bone("Root", -1, Ref(Id(kOurs, 0, kPos), Vector3f{0, 0, 0}), ConstRef(Quaternion{0, 0, 0, 1}),
            ConstRef(Vector3f{1, 1, 1}));
    mb.Bone("Hip", 0, ConstRef(Vector3f{0, 0, 1}), Ref(Id(kOurs, 1, kRot), Quaternion{0, 0, 0, 1}),
            ConstRef(Vector3f{1, 1, 1}));
    mb.Bone("Knee", 1, ConstRef(Vector3f{0, 0, -0.5f}), Ref(Id(kOurs, 2, kRot), Quaternion{0, 0, 0, 1}),
            ConstRef(Vector3f{1, 1, 1}));
    mb.Bone("ANKLE", 1, ConstRef(Vector3f{0.1f, 0, -1}), Ref(Id(kOurs, 3, kRot), kAnkleBind),
            ConstRef(Vector3f{1, 1, 1}));
    mb.Bone("Helper", 0, Ref(Id(kOurs, 4, kPos), Vector3f{0.5f, 0, 0}), ConstRef(Quaternion{0, 0, 0, 1}),
            ConstRef(Vector3f{1, 1, 1}));
    mb.Iref({Matrix44f::inverse(BindAt({0, 0, 0})), Matrix44f::inverse(BindAt({0, 0, 1})),
             Matrix44f::inverse(BindAt({0, 0, 0.5f})), Matrix44f::inverse(BindAt({0.1f, 0, 0}, kAnkleBind)),
             Matrix44f::inverse(BindAt({0.5f, 0, 0}))});

    StcBuilder walk("Walk_full", 0, false);
    walk.Vec3(Id(kOurs, 0, kPos), Block<Vector3f>({0, 1000}, {{0, 0, 0}, {1, 0, 0}}));
    walk.Quat(Id(kOurs, 1, kRot),
              Block<Quaternion>({0, 500, 1000}, {{0, 0, 0, 1}, About({1, 0, 0}, 25.0f), {0, 0, 0, 1}}));
    walk.Quat(Id(kOurs, 2, kRot), Block<Quaternion>({0, 400, 1000}, {{0, 0, 0, 1}, About({1, 0, 0}, -25.0f),
                                                                      About({1, 0, 0}, -10.0f)}));
    walk.Quat(Id(kOurs, 3, kRot), Block<Quaternion>({0, 1000}, {kAnkleBind, About({0, 0, 1}, 110.0f)}));
    walk.Vec3(Id(kOurs, 4, kPos), Block<Vector3f>({0, 1000}, {{0.5f, 0, 0}, {0.5f, 0, 0.3f}}));
    const u32 walkStc = mb.AddStc(walk.Build());
    mb.Sequence("Walk", 0, 1000, {walkStc});

    StcBuilder spin("Spin_full", 0, false);
    spin.Vec3(Id(kOurs, 4, kPos), Block<Vector3f>({0, 2000}, {{0.5f, 0, 0}, {0.5f, 0, 1}}));
    mb.Sequence("Spin", 0, 2000, {mb.AddStc(spin.Build())}, m3::SequenceFlag::AlwaysGlobal);
    return mb.Build();
}

std::vector<Matrix44f> Pose(const io::M3ModelAdapter& adapter, i32 sequence, i32 time) {
    ClipRef clip;
    clip.sequence = sequence;
    clip.timeMs = clip.elapsedMs = time;
    clip.loop = false;
    PoseRequest request;
    request.clips = std::span<const ClipRef>(&clip, 1);
    return adapter.Evaluate(request).boneWorldMatrices;
}

f32 Gap(const Matrix44f& a, const Matrix44f& b) {
    f32 gap = 0.0f;
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 3; ++c)
            gap = std::max(gap, std::fabs(a.data[r][c] - b.data[r][c]));
    return gap;
}

} // namespace

TEST_CASE("m3a: bones are copied, solved again or left at rest", "[m3a]") {
    const m3::Model target = Target();
    const m3::Model ours = Ours();
    const M3aRetarget made = RetargetToM3a(ours, target, false);
    REQUIRE(made.error.empty());
    REQUIRE(made.file.has_value());
    CHECK(made.bones.targetBones == 5);
    CHECK(made.bones.copied == 3);  // Root, Hip, Knee
    CHECK(made.bones.rebuilt == 1); // the ankle: another parent and bind
    CHECK(made.bones.rest == 1);    // the tail
    CHECK(made.bones.dropped == std::vector<std::string>{"Helper"});
    // The global loop stays the target's.
    CHECK(made.sequences == 1);
    REQUIRE(made.file->sequences.size() == 1);
    CHECK(made.file->sequences[0].name == "Walk");

    // A copied bone's keys go as they are, under the target's id.
    const m3::SubTrackContainer& stc = made.file->subTrackCollections.at(0);
    CHECK(std::is_sorted(stc.animIds.begin(), stc.animIds.end()));
    const auto it = std::find(stc.animIds.begin(), stc.animIds.end(), Id(kTheirs, 0, kPos));
    REQUIRE(it != stc.animIds.end());
    const u32 ref = stc.animRefs[static_cast<std::size_t>(it - stc.animIds.begin())];
    REQUIRE((ref >> 16) == 2);
    const m3::AnimBlock<Vector3f>& root = stc.sd3v.at(ref & 0xFFFFu);
    CHECK(root.timestamps == std::vector<i32>{0, 1000});
    CHECK(root.keys.back().x == 1.0f);
    // Nothing goes under an id of ours that the target does not name.
    for (const u32 id : stc.animIds)
        CHECK(id >= kTheirs);
    // The channels it drives say so, and their bones move.
    CHECK((made.file->bones[3].rotation.flags & 0x6) == 0x6);
    CHECK(made.file->bones[3].rotation.interpType == 1);
    CHECK((static_cast<u32>(made.file->bones[3].flags) & 0x2200u) == 0x2200u);
    CHECK(made.file->bones.size() == target.bones.size());
    CHECK(made.file->animationStates.size() == 1);
    CHECK(stc.animationStateIndex == 0);
}

TEST_CASE("m3a: the target plays the file as ours plays its clip", "[m3a]") {
    const m3::Model target = Target();
    const m3::Model ours = Ours();
    const M3aRetarget made = RetargetToM3a(ours, target, false);
    REQUIRE(made.file.has_value());

    // Through the writer and the attach the game's join is: by id alone.
    m3::Writer writer;
    const std::vector<u8> bytes = writer.write(*made.file);
    io::M3ModelAdapter played(target);
    REQUIRE(played.AttachAnimationFile("walk", bytes));
    REQUIRE(played.AttachedAnimations().size() == 1);
    const i32 walk = static_cast<i32>(played.AttachedAnimations()[0].firstSequence);
    io::M3ModelAdapter source(ours);

    f32 worst = 0.0f;
    for (i32 time = 0; time <= 1000; time += 25) {
        const std::vector<Matrix44f> theirs = Pose(played, walk, time);
        const std::vector<Matrix44f> mine = Pose(source, 0, time);
        REQUIRE(theirs.size() == target.bones.size());
        for (std::size_t bone = 0; bone < 4; ++bone) {
            const Matrix44f theirSkin = target.initialReference[bone].matrix * theirs[bone];
            const Matrix44f ourSkin = ours.initialReference[bone].matrix * mine[bone];
            worst = std::max(worst, Gap(theirSkin, ourSkin));
        }
    }
    CHECK(worst < 2e-3f);
}

TEST_CASE("m3a: the global loops go only when asked", "[m3a]") {
    const M3aRetarget made = RetargetToM3a(Ours(), Target(), true);
    REQUIRE(made.file.has_value());
    CHECK(made.sequences == 2);
}

TEST_CASE("m3a: a bone name matches whatever its case and trailing NUL", "[m3a]") {
    CHECK(M3aBoneKey(std::string("Bone_Head\0", 10)) == "bone_head");
    CHECK(M3aBoneKey("ANKLE") == M3aBoneKey("Ankle"));
}

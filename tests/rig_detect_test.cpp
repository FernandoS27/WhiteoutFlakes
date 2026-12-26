// ============================================================================
// A2 — `DetectRig` (EDIT_MODE_AUTO_IK_DESIGN.md §3.2, §3.4;
// EDIT_MODE_AUTO_IK_PLAN.md §4.2), on hand-built trees.
//
// One or more cases per source: each sets what it should and nothing else; a
// higher source beats a lower one; Detect again keeps every field the user set
// and redoes the rest; the ribbon exclusion holds; a kneecap is a Pad; a
// zero-length hand's twist bones are Twist; a three-joint leg is Upper, Lower,
// Hock, End; the rider and the face ride what the names say; a root that holds
// its offset in a clip rides by the clips, and one that drifts rides nothing.
// The corpus is rig_corpus_test's.
// ============================================================================

#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/record.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
namespace wem = ::whiteout::models::wem;

namespace {

using Role = wem::RigRole;
using Side = wem::RigSide;
using Limb = wem::RigLimb;
using Source = wem::RigSource;

struct Rig {
    wem::Model model;

    u32 Add(const std::string& name, u32 parent, const Vector3f& at,
            wem::NodeKind kind = wem::NodeKind::Bone) {
        wem::Node node;
        node.name = name;
        node.parent = parent;
        node.kind = kind;
        node.resetPayloadForKind();
        node.pivot = at;
        return model.nodes.add(std::move(node));
    }
    u32 Root(const std::string& name, const Vector3f& at) {
        return Add(name, wem::kInvalidNode, at);
    }
    wem::Node& Node(u32 n) {
        return model.nodes.nodes[n];
    }
    const wem::NodeRig& operator[](u32 n) const {
        return model.nodes.nodes[n].rig;
    }
    void Detect(const wem::RigDetectOptions& options = {}) {
        wem::DetectRig(model, options);
    }
};

void Is(const wem::NodeRig& rig, Role role, Side side, Limb limb, Source source) {
    CHECK(wem::ToString(rig.role) == std::string(wem::ToString(role)));
    CHECK(wem::ToString(rig.side) == std::string(wem::ToString(side)));
    CHECK(wem::ToString(rig.limb) == std::string(wem::ToString(limb)));
    CHECK(wem::ToString(rig.source) == std::string(wem::ToString(source)));
}

/// The HD footman's left side, pared down: a pelvis and a turret on one point,
/// a leg with a kneecap on the knee, an arm whose hand sits on its second twist
/// bone's own point, and a weapon root beside the hand.
struct Footman {
    Rig rig;
    u32 pelvis, thigh, knee, foot, kneecap, turret, chest, clavicle, upper, lower, twist1, twist2,
        hand, weapon;
    Footman() {
        pelvis = rig.Root("pelvis_bind_jnt", {0, 0, 60});
        thigh = rig.Add("L_leg_01_bind_jnt", pelvis, {0, 10, 55});
        knee = rig.Add("L_leg_02_bind_jnt", thigh, {4, 10, 32});
        foot = rig.Add("bone_leg_left", knee, {0, 10, 8});
        kneecap = rig.Add("L_kneecap_bind_jnt", thigh, {5, 10, 32});
        turret = rig.Root("bone_turret", {0, 0, 60});
        chest = rig.Add("bone_chest", turret, {0, 0, 80});
        clavicle = rig.Add("L_shoulder_bind_jnt", chest, {0, 12, 95});
        upper = rig.Add("L_upr_arm_bind_jnt", clavicle, {0, 20, 95});
        lower = rig.Add("L_lwr_arm_bind_jnt", upper, {-3, 22, 78});
        twist1 = rig.Add("L_lwr_arm_twist_01_bind_jnt", lower, {-1, 22, 71});
        twist2 = rig.Add("L_lwr_arm_twist_02_bind_jnt", twist1, {1, 22, 64});
        hand = rig.Add("bone_hand_left", twist2, {1, 22, 64});
        weapon = rig.Root("weapon_bind_jnt", {2, 24, 62});
    }
};

} // namespace

TEST_CASE("names set roles, sides and limbs, and nothing else", "[rig][detect]") {
    Footman f;
    f.rig.Detect();
    Is(f.rig[f.thigh], Role::Upper, Side::Left, Limb::Leg, Source::Name);
    Is(f.rig[f.knee], Role::Lower, Side::Left, Limb::Leg, Source::Name);
    Is(f.rig[f.foot], Role::End, Side::Left, Limb::Leg, Source::Name);
    Is(f.rig[f.kneecap], Role::Pad, Side::Left, Limb::Leg, Source::Name);
    Is(f.rig[f.clavicle], Role::Clavicle, Side::Left, Limb::Arm, Source::Name);
    Is(f.rig[f.upper], Role::Upper, Side::Left, Limb::Arm, Source::Name);
    Is(f.rig[f.lower], Role::Lower, Side::Left, Limb::Arm, Source::Name);
    Is(f.rig[f.twist1], Role::Twist, Side::Left, Limb::Arm, Source::Name);
    Is(f.rig[f.hand], Role::End, Side::Left, Limb::Arm, Source::Name);
    Is(f.rig[f.chest], Role::Spine, Side::Centre, Limb::Other, Source::Name);
    // Pelvis and turret sit on one point: both the Body, one figure.
    Is(f.rig[f.pelvis], Role::Body, Side::Centre, Limb::Other, Source::Name);
    Is(f.rig[f.turret], Role::Body, Side::Centre, Limb::Other, Source::Name);
    CHECK(f.rig[f.pelvis].ridesWith == wem::kInvalidNode);
    // The weapon is a Prop, riding the hand beside it.
    CHECK(f.rig[f.weapon].role == Role::Prop);
    CHECK(f.rig[f.weapon].ridesWith == f.hand);
    CHECK(f.rig[f.weapon].ridesSource == Source::Name);
    // Nothing detects a plant or a twist share.
    CHECK(f.rig[f.foot].plant == wem::RigPlant::ByRole);
    CHECK(f.rig[f.twist1].twistShare == 0.0f);
}

TEST_CASE("an SD rig's pelvis under a Root is spine, and the Root is the Body", "[rig][detect]") {
    // SD Arthas: `Root` holds the pelvis and the chest side by side, and the
    // chest carries the arms. Moving the pelvis alone would tear the waist, so
    // the Root is the Body and the pelvis is part of the spine.
    Rig rig;
    const u32 root = rig.Add("Root", wem::kInvalidNode, {0, 0, 0}, wem::NodeKind::Helper);
    const u32 pelvis = rig.Add("Pelvis", root, {0, 0, 50});
    const u32 upper = rig.Add("UpperLegL", pelvis, {0, 10, 48});
    const u32 lower = rig.Add("LowerLegL", upper, {2, 10, 26});
    const u32 foot = rig.Add("FootL", lower, {0, 10, 4});
    const u32 chest = rig.Add("Bone_Chest", root, {0, 0, 60});
    const u32 arm = rig.Add("UpArmR", chest, {0, -20, 90});
    const u32 fore = rig.Add("LowArmR", arm, {-2, -22, 72});
    const u32 hand = rig.Add("HandR", fore, {0, -22, 55});
    const u32 hammer = rig.Add("Hammer", hand, {0, -22, 50});
    rig.Detect();
    Is(rig[root], Role::Body, Side::Centre, Limb::Other, Source::Name);
    Is(rig[pelvis], Role::Spine, Side::Centre, Limb::Other, Source::Name);
    Is(rig[upper], Role::Upper, Side::Left, Limb::Leg, Source::Name);
    Is(rig[lower], Role::Lower, Side::Left, Limb::Leg, Source::Name);
    Is(rig[foot], Role::End, Side::Left, Limb::Leg, Source::Name);
    Is(rig[arm], Role::Upper, Side::Right, Limb::Arm, Source::Name);
    Is(rig[fore], Role::Lower, Side::Right, Limb::Arm, Source::Name);
    Is(rig[hand], Role::End, Side::Right, Limb::Arm, Source::Name);
    CHECK(rig[chest].role == Role::Spine);
    CHECK(rig[hammer].role == Role::Prop);
    // Parented, so it rides nothing: it goes where the hand goes already.
    CHECK(rig[hammer].ridesWith == wem::kInvalidNode);
}

TEST_CASE("an HD rig's root_bind_jnt is a stage and the bodies on it are the Body",
          "[rig][detect]") {
    // Many HD rigs hang the pelvis, the turret, the face and the weapons off a
    // `root_bind_jnt` at the model's origin. It is only where the figure
    // stands: every child of it that carries a hand or a foot is a body, so
    // those children are the Body, the root is nothing to the rig, and what
    // rides still rides from them.
    Rig rig;
    const u32 stage = rig.Root("root_bind_jnt", {0, 0, 0});
    const u32 turret = rig.Add("bone_turret", stage, {0, 0, 54});
    const u32 chest = rig.Add("bone_chest", turret, {0, 0, 70});
    const u32 upper = rig.Add("L_upr_arm_bind_jnt", chest, {0, 18, 85});
    const u32 lower = rig.Add("L_lwr_arm_bind_jnt", upper, {-3, 20, 68});
    const u32 hand = rig.Add("bone_hand_left", lower, {0, 20, 52});
    const u32 pelvis = rig.Add("pelvis_bind_jnt", stage, {0, 0, 54});
    const u32 thigh = rig.Add("L_leg_01_bind_jnt", pelvis, {0, 8, 50});
    const u32 knee = rig.Add("L_leg_02_bind_jnt", thigh, {3, 8, 28});
    rig.Add("bone_leg_left", knee, {0, 8, 6});
    const u32 weapon = rig.Add("weapon_bind_jnt", stage, {1, 22, 50});
    rig.Detect();
    CHECK(rig[stage].role == Role::None);
    CHECK(rig[turret].role == Role::Body);
    CHECK(rig[pelvis].role == Role::Body);
    CHECK(rig[turret].ridesWith == rig[pelvis].ridesWith);
    CHECK(rig[weapon].role == Role::Prop);
    CHECK(rig[weapon].ridesWith == hand);
}

TEST_CASE("a ribbon on a hand is not a hand", "[rig][detect]") {
    Rig rig;
    const u32 body = rig.Root("pelvis", {0, 0, 50});
    const u32 hand = rig.Add("L_hand_ribbon_01", body, {0, 10, 50});
    const u32 fx = rig.Add("bone_hand_fx", body, {0, 12, 50});
    rig.Detect();
    CHECK(rig[hand].role == Role::None);
    CHECK(rig[hand].source == Source::None);
    CHECK(rig[fx].role == Role::None);
}

TEST_CASE("a three-joint leg is Upper, Lower, Hock and End, and a toe past the foot is a Toe",
          "[rig][detect]") {
    // A tauren's hind leg (D§1.6), and the footman's `leg_04` hanging below its
    // foot.
    Rig rig;
    const u32 pelvis = rig.Root("pelvis_bind_jnt", {0, 0, 60});
    const u32 hip = rig.Add("L_leg_01_bind_jnt", pelvis, {0, 10, 58});
    const u32 knee = rig.Add("L_leg_02_bind_jnt", hip, {6, 10, 40});
    const u32 hock = rig.Add("L_leg_03_bind_jnt", knee, {-4, 10, 20});
    const u32 foot = rig.Add("bone_leg_left", hock, {0, 10, 4});
    const u32 toe = rig.Add("L_leg_04_bind_jnt", foot, {6, 10, 0});
    rig.Detect();
    Is(rig[hip], Role::Upper, Side::Left, Limb::Leg, Source::Name);
    Is(rig[knee], Role::Lower, Side::Left, Limb::Leg, Source::Name);
    Is(rig[hock], Role::Hock, Side::Left, Limb::Leg, Source::Name);
    Is(rig[foot], Role::End, Side::Left, Limb::Leg, Source::Name);
    Is(rig[toe], Role::Toe, Side::Left, Limb::Leg, Source::Name);
}

TEST_CASE("a numbered leg with nothing past it ends at its last joint, in any order",
          "[rig][detect]") {
    // Bergrisst and the resurrect spell's figure: `leg_01..04` and no foot
    // bone or attachment, so `leg_04` is where the leg ends and `leg_03` the
    // Hock above it. `leg_03` is only a Hock once `leg_04` below it is known
    // to be the End, and the HD centaur archer's file lists `leg_04` first.
    for (const bool childFirst : {false, true}) {
        CAPTURE(childFirst);
        Rig rig;
        u32 pelvis, hip, knee, hock, end;
        if (!childFirst) {
            pelvis = rig.Root("pelvis_bind_jnt", {0, 0, 68});
            hip = rig.Add("L_leg_01_bind_jnt", pelvis, {-1, 7, 60});
            knee = rig.Add("L_leg_02_bind_jnt", hip, {0, 8, 32});
            hock = rig.Add("L_leg_03_bind_jnt", knee, {-3, 8, 10});
            end = rig.Add("L_leg_04_bind_jnt", hock, {8, 10, 4});
        } else {
            end = rig.Add("L_leg_04_bind_jnt", wem::kInvalidNode, {8, 10, 4});
            hock = rig.Add("L_leg_03_bind_jnt", wem::kInvalidNode, {-3, 8, 10});
            knee = rig.Add("L_leg_02_bind_jnt", wem::kInvalidNode, {0, 8, 32});
            hip = rig.Add("L_leg_01_bind_jnt", wem::kInvalidNode, {-1, 7, 60});
            pelvis = rig.Root("pelvis_bind_jnt", {0, 0, 68});
            rig.Node(end).parent = hock;
            rig.Node(hock).parent = knee;
            rig.Node(knee).parent = hip;
            rig.Node(hip).parent = pelvis;
            rig.model.nodes.invalidateHierarchy();
        }
        rig.Detect();
        Is(rig[hip], Role::Upper, Side::Left, Limb::Leg, Source::Name);
        Is(rig[knee], Role::Lower, Side::Left, Limb::Leg, Source::Name);
        Is(rig[hock], Role::Hock, Side::Left, Limb::Leg, Source::Name);
        Is(rig[end], Role::End, Side::Left, Limb::Leg, Source::Name);
    }
}

TEST_CASE("a centaur's front leg has one Lower and one End", "[rig][detect]") {
    // The HD centaurs' horse half: its front legs are named as arms, with a
    // knee between the elbow and the hand and a `hand_01` past the hand. Every
    // word is a role, but a line has one knee and one end: the knee bends as
    // the Hock, and `hand_01` is past the End.
    Rig rig;
    const u32 pelvis = rig.Root("pelvis_bind_jnt", {-26, 0, 74});
    const u32 spine = rig.Add("spine_00_bind_jnt", pelvis, {-24, 0, 74});
    const u32 clavicle = rig.Add("lower_L_shoulder_bind_jnt", spine, {10, 6, 70});
    const u32 upper = rig.Add("lower_L_upr_arm_bind_jnt", clavicle, {12, 10, 62});
    const u32 elbow = rig.Add("lower_L_lwr_arm_bind_jnt", upper, {6, 10, 46});
    const u32 knee = rig.Add("lower_L_lwr_knee_bind_jnt", elbow, {10, 10, 30});
    const u32 hand = rig.Add("lower_L_hand_bind_jnt", knee, {9, 10, 12});
    const u32 hoof = rig.Add("lower_L_hand_01_bind_jnt", hand, {12, 10, 3});
    const u32 hip = rig.Add("L_leg_01_bind_jnt", pelvis, {-36, 11, 62});
    const u32 hind = rig.Add("L_leg_02_bind_jnt", hip, {-37, 11, 46});
    const u32 hock = rig.Add("L_leg_03_bind_jnt", hind, {-49, 10, 32});
    rig.Add("L_leg_04_bind_jnt", hock, {-48, 9, 15});
    rig.Detect();
    CHECK(rig[upper].role == Role::Upper);
    CHECK(rig[elbow].role == Role::Lower);
    CHECK(rig[knee].role == Role::Hock);
    CHECK(rig[hand].role == Role::End);
    CHECK(rig[hoof].role == Role::Toe);
    for (const u32 n : {upper, elbow, knee, hand, hoof}) {
        CAPTURE(n);
        CHECK(rig[n].side == Side::Left);
        CHECK(rig[n].source == Source::Name);
    }
}

TEST_CASE("a joint shape finds under a named knee is the Hock", "[rig][detect]") {
    // The HD Makrura's back legs: `back_L_leg_01`, `_02`, then a
    // `bone_leg_back_left` no rule reads, then the numbered `_04` the leg
    // ends on. What bends between the knee and the End is the Hock.
    Rig rig;
    const u32 pelvis = rig.Root("pelvis_bind_jnt", {0, 0, 30});
    const u32 hip = rig.Add("back_L_leg_01_bind_jnt", pelvis, {0, 14, 28});
    const u32 knee = rig.Add("back_L_leg_02_bind_jnt", hip, {-4, 28, 42});
    const u32 middle = rig.Add("bone_leg_back_left", knee, {-12, 45, 33});
    const u32 end = rig.Add("back_L_leg_04_bind_jnt", middle, {-21, 61, 0});
    rig.Detect();
    Is(rig[hip], Role::Upper, Side::Left, Limb::Leg, Source::Name);
    Is(rig[knee], Role::Lower, Side::Left, Limb::Leg, Source::Name);
    Is(rig[middle], Role::Hock, Side::Left, Limb::Leg, Source::Shape);
    Is(rig[end], Role::End, Side::Left, Limb::Leg, Source::Name);
}

TEST_CASE("a foot attachment above the named foot does not end the leg twice", "[rig][detect]") {
    // The HD gnolls park `Foot Left Ref` on `leg_03`, above their own
    // `bone_leg_left`; the leg ends at the named foot, `leg_03` is its Hock
    // and `leg_05` past the foot a Toe.
    Rig rig;
    const u32 pelvis = rig.Root("pelvis_bind_jnt", {-17, 0, 57});
    const u32 hip = rig.Add("L_leg_01_bind_jnt", pelvis, {-20, 8, 52});
    const u32 knee = rig.Add("L_leg_02_bind_jnt", hip, {-4, 19, 33});
    const u32 hock = rig.Add("L_leg_03_bind_jnt", knee, {-24, 12, 23});
    const u32 foot = rig.Add("bone_leg_left", hock, {-21, 15, 11});
    const u32 toe = rig.Add("L_leg_05_bind_jnt", foot, {-10, 15, 6});
    rig.Add("Foot Left Ref", hock, {-22, 14, 12}, wem::NodeKind::Attachment);
    rig.Detect();
    Is(rig[hip], Role::Upper, Side::Left, Limb::Leg, Source::Name);
    Is(rig[knee], Role::Lower, Side::Left, Limb::Leg, Source::Name);
    Is(rig[hock], Role::Hock, Side::Left, Limb::Leg, Source::Name);
    Is(rig[foot], Role::End, Side::Left, Limb::Leg, Source::Name);
    Is(rig[toe], Role::Toe, Side::Left, Limb::Leg, Source::Name);
}

TEST_CASE("an attachment marks where a limb ends and shape finds the joints above",
          "[rig][detect]") {
    // Names that say nothing (`Bone001`): the attachment marks the hand, and
    // shape finds the forearm and the upper arm above it. The two twist bones
    // run straight on with the forearm, and the hand sits on the second one's
    // own point, so both are passengers and neither is a joint.
    Rig rig;
    const u32 body = rig.Root("Bone001", {0, 0, 60});
    const u32 chest = rig.Add("Bone002", body, {0, 0, 90});
    const u32 head = rig.Add("Bone003", chest, {0, 0, 110});
    rig.Add("Bone004", head, {0, 0, 120});
    const u32 upper = rig.Add("Bone005", chest, {0, 20, 95});
    const u32 lower = rig.Add("Bone006", upper, {-3, 22, 78});
    const u32 twist1 = rig.Add("Bone007", lower, {-2, 22, 71});
    const u32 twist2 = rig.Add("Bone008", twist1, {-1, 22, 64});
    const u32 hand = rig.Add("Bone009", twist2, {-1, 22, 64});
    rig.Add("Hand Left Ref", hand, {-1, 22, 62}, wem::NodeKind::Attachment);
    const u32 pad = rig.Add("Bone010", upper, {-3, 23, 78}); // A pad on the elbow.
    rig.Detect();
    Is(rig[hand], Role::End, Side::Left, Limb::Arm, Source::Attachment);
    Is(rig[lower], Role::Lower, Side::Left, Limb::Arm, Source::Shape);
    Is(rig[upper], Role::Upper, Side::Left, Limb::Arm, Source::Shape);
    Is(rig[twist1], Role::Twist, Side::Left, Limb::Arm, Source::Shape);
    Is(rig[twist2], Role::Twist, Side::Left, Limb::Arm, Source::Shape);
    Is(rig[pad], Role::Pad, Side::Left, Limb::Arm, Source::Shape);
    // The chest carries the head and another limb two joints deep: a hub, so
    // shape stops there and names nothing above the arm.
    CHECK(rig[chest].source == Source::None);
    // With no Body named, the root holding the limb is the Body.
    Is(rig[body], Role::Body, Side::Centre, Limb::Other, Source::Shape);
}

TEST_CASE("an unnamed kneecap on the knee is a Pad", "[rig][detect]") {
    Rig rig;
    const u32 body = rig.Root("pelvis", {0, 0, 60});
    const u32 thigh = rig.Add("L_leg_01", body, {0, 10, 58});
    const u32 knee = rig.Add("L_leg_02", thigh, {4, 10, 32});
    rig.Add("bone_leg_left", knee, {0, 10, 6});
    const u32 cap = rig.Add("Bone_Extra", thigh, {5, 10, 31});
    rig.Detect();
    Is(rig[cap], Role::Pad, Side::Left, Limb::Leg, Source::Shape);
}

TEST_CASE("the file's labels beat the names", "[rig][detect]") {
    // WoW (§3.1): key bones and the limb attachments, each on a leaf bone of
    // its own. A bone the file calls `ArmL` is the left upper arm whatever its
    // name says.
    Rig rig;
    const auto key = [&](u32 n, i64 id) { rig.Node(n).native.set("keyBoneId", id); };
    const auto attach = [&](u32 id, u32 bone, const Vector3f& at) {
        const u32 n = rig.Add("attachment_" + std::to_string(id), bone, at, wem::NodeKind::Attachment);
        rig.Node(n).native.set("m2AttachmentId", id);
    };
    const u32 root = rig.Root("bone_0", {0, 0, 0});
    key(root, 26);
    const u32 pelvis = rig.Add("bone_1", root, {0, 0, 50});
    const u32 spine = rig.Add("bone_2", pelvis, {0, 0, 70});
    key(spine, 4);
    const u32 shoulder = rig.Add("bone_3", spine, {0, 8, 90});
    key(shoulder, 2);
    const u32 arm = rig.Add("foot", shoulder, {0, 15, 90}); // A misleading name.
    key(arm, 0);
    const u32 fore = rig.Add("bone_5", arm, {-2, 17, 72});
    const u32 wrist = rig.Add("bone_6", fore, {-1, 17, 62});
    const u32 hand = rig.Add("bone_7", wrist, {-1, 17, 56});
    rig.Add("bone_8", hand, {-1, 17, 50}); // a finger, so the hand is no leaf
    const u32 handLeaf = rig.Add("bone_9", hand, {-1, 17, 52});
    const u32 elbowLeaf = rig.Add("bone_10", arm, {-2, 17, 72});
    const u32 shoulderLeaf = rig.Add("bone_11", shoulder, {0, 15, 90});
    const u32 thigh = rig.Add("bone_12", pelvis, {0, 8, 48});
    const u32 shin = rig.Add("bone_13", thigh, {3, 8, 26});
    const u32 foot = rig.Add("bone_14", shin, {0, 8, 4});
    const u32 footLeaf = rig.Add("bone_15", foot, {0, 8, 1});
    const u32 kneeLeaf = rig.Add("bone_16", thigh, {3, 8, 26});
    const u32 hipLeaf = rig.Add("bone_17", pelvis, {0, 8, 48});
    attach(2, handLeaf, {-1, 17, 52});
    attach(4, elbowLeaf, {-2, 17, 72});
    attach(6, shoulderLeaf, {0, 15, 90});
    attach(47, footLeaf, {0, 8, 1});
    attach(8, kneeLeaf, {3, 8, 26});
    attach(10, hipLeaf, {0, 8, 48});
    rig.Detect();
    Is(rig[root], Role::Body, Side::Centre, Limb::Other, Source::File);
    Is(rig[spine], Role::Spine, Side::Centre, Limb::Other, Source::File);
    Is(rig[shoulder], Role::Clavicle, Side::Left, Limb::Arm, Source::File);
    Is(rig[arm], Role::Upper, Side::Left, Limb::Arm, Source::File);
    Is(rig[fore], Role::Lower, Side::Left, Limb::Arm, Source::File);
    Is(rig[wrist], Role::Twist, Side::Left, Limb::Arm, Source::File);
    Is(rig[hand], Role::End, Side::Left, Limb::Arm, Source::File);
    Is(rig[thigh], Role::Upper, Side::Left, Limb::Leg, Source::File);
    Is(rig[shin], Role::Lower, Side::Left, Limb::Leg, Source::File);
    Is(rig[foot], Role::End, Side::Left, Limb::Leg, Source::File);
    // The leaves the attachments sit on are nothing to the rig.
    CHECK(rig[handLeaf].role == Role::None);
    CHECK(rig[kneeLeaf].role != Role::Lower);
}

TEST_CASE("a WoW hip attachment on the waist still finds each leg's own thigh", "[rig][detect]") {
    // Azshara parks both hip attachments on the waist bone, and the Bloodtotem
    // taurens on the root. The Upper is the nearest of the leg's own joints:
    // one the other leg hangs from too is where the legs meet.
    Rig rig;
    const auto attach = [&](u32 id, u32 bone, const Vector3f& at) {
        const u32 n = rig.Add("attachment_" + std::to_string(id), bone, at, wem::NodeKind::Attachment);
        rig.Node(n).native.set("m2AttachmentId", id);
    };
    const u32 root = rig.Root("bone_0", {0, 0, 0});
    const u32 waist = rig.Add("bone_1", root, {0, 0, 50});
    u32 thighs[2], shins[2], feet[2];
    for (const u32 side : {0u, 1u}) {
        const f32 y = side == 0 ? 8.0f : -8.0f;
        thighs[side] = rig.Add("bone_" + std::to_string(2 + side), waist, {0, y, 46});
        shins[side] = rig.Add("bone_" + std::to_string(4 + side), thighs[side], {3, y, 26});
        feet[side] = rig.Add("bone_" + std::to_string(6 + side), shins[side], {0, y, 4});
        const u32 footLeaf = rig.Add("bone_" + std::to_string(8 + side), feet[side], {0, y, 1});
        const u32 kneeLeaf = rig.Add("bone_" + std::to_string(10 + side), thighs[side], {3, y, 26});
        attach(side == 0 ? 47u : 48u, footLeaf, {0, y, 1});
        attach(side == 0 ? 8u : 7u, kneeLeaf, {3, y, 26});
        attach(side == 0 ? 10u : 9u, waist, {0, 0, 50}); // On the waist's own point.
    }
    rig.Detect();
    for (const u32 side : {0u, 1u}) {
        CAPTURE(side);
        const Side which = side == 0 ? Side::Left : Side::Right;
        Is(rig[thighs[side]], Role::Upper, which, Limb::Leg, Source::File);
        Is(rig[shins[side]], Role::Lower, which, Limb::Leg, Source::File);
        Is(rig[feet[side]], Role::End, which, Limb::Leg, Source::File);
    }
    CHECK(rig[waist].role != Role::Upper);
}

TEST_CASE("Detect again keeps every field the user set and redoes the rest", "[rig][detect]") {
    Footman f;
    f.rig.Detect();
    // The user calls the knee a Hock, lets the weapon ride nothing and plants
    // the hand; detection had its own answers for the rest.
    wem::NodeRig& knee = f.rig.Node(f.knee).rig;
    knee.role = Role::Hock;
    knee.source = Source::You;
    wem::NodeRig& weapon = f.rig.Node(f.weapon).rig;
    weapon.ridesWith = wem::kInvalidNode;
    weapon.ridesSource = Source::You;
    f.rig.Node(f.hand).rig.plant = wem::RigPlant::Always;
    // And something detected is scribbled over, as a stale record would be.
    f.rig.Node(f.thigh).rig.role = Role::Spine;

    f.rig.Detect();
    CHECK(f.rig[f.knee].role == Role::Hock);
    CHECK(f.rig[f.knee].source == Source::You);
    CHECK(f.rig[f.weapon].ridesWith == wem::kInvalidNode);
    CHECK(f.rig[f.weapon].ridesSource == Source::You);
    CHECK(f.rig[f.weapon].role == Role::Prop); // Its role was never the user's.
    CHECK(f.rig[f.hand].plant == wem::RigPlant::Always);
    CHECK(f.rig[f.thigh].role == Role::Upper);

    // Without keeping, the user's fields are detected afresh too; the plant,
    // which nothing detects, still stays.
    wem::RigDetectOptions afresh;
    afresh.keepYours = false;
    f.rig.Detect(afresh);
    CHECK(f.rig[f.knee].role == Role::Lower);
    CHECK(f.rig[f.weapon].ridesWith == f.hand);
    CHECK(f.rig[f.hand].plant == wem::RigPlant::Always);
}

TEST_CASE("EnsureRig detects only a model with no record", "[rig][detect]") {
    Footman f;
    CHECK_FALSE(wem::HasRig(f.rig.model));
    CHECK(wem::EnsureRig(f.rig.model));
    CHECK(wem::HasRig(f.rig.model));
    f.rig.Node(f.thigh).rig.role = Role::Spine;
    CHECK_FALSE(wem::EnsureRig(f.rig.model));
    CHECK(f.rig[f.thigh].role == Role::Spine);
}

TEST_CASE("a rider rides its mount and a face rides its head, by name", "[rig][detect]") {
    // The HD Knight: the rider's pelvis and turret sit above the horse's
    // pelvis and spine, neither parented to the other; each figure's face rig
    // is a root of its own. The rider has no head bone, only a neck, and its
    // face rides that.
    Rig rig;
    const u32 turret = rig.Root("bone_turret", {25, 0, 106});
    const u32 chest = rig.Add("bone_chest", turret, {25, 0, 120});
    const u32 neck = rig.Add("neck_bind_jnt", chest, {25, 0, 135});
    const u32 pelvis = rig.Root("pelvis_bind_jnt", {25, 0, 106});
    const u32 face = rig.Root("hd_anim_bind_jnt", {25, 0, 150});
    const u32 horseSpine = rig.Root("mount_spine_01_bind_jnt", {10, 0, 87});
    const u32 horseSpine2 = rig.Add("mount_spine_02_bind_jnt", horseSpine, {25, 0, 95});
    const u32 horseHead = rig.Add("mount_bone_head", horseSpine2, {60, 0, 120});
    const u32 horsePelvis = rig.Root("mount_pelvis_bind_jnt", {10, 0, 87});
    const u32 horseFace = rig.Root("mount_hd_anim_bind_jnt", {62, 0, 122});
    rig.Add("mount_L_leg_01_bind_jnt", horsePelvis, {-20, 10, 80});
    rig.Detect();
    CHECK(rig[turret].role == Role::Body);
    CHECK(rig[pelvis].role == Role::Body);
    CHECK(rig[horsePelvis].role == Role::Body);
    // The rider's Body rides the mount's spine or Body nearest it; the
    // mount's rides nothing.
    for (const u32 rider : {turret, pelvis}) {
        CAPTURE(rider);
        CHECK(rig[rider].ridesWith == horseSpine2);
        CHECK(rig[rider].ridesSource == Source::Name);
    }
    CHECK(rig[horsePelvis].ridesWith == wem::kInvalidNode);
    CHECK(rig[face].ridesWith == neck);
    CHECK(rig[horseFace].ridesWith == horseHead);
}

TEST_CASE("a quadruped's front legs are legs", "[rig][detect]") {
    // P1: a mount's front legs are named as arms (`mount_L_arm_01..04` into
    // `mount_bone_hand_left`), and their hooves stand level with the hind
    // ones, so they plant like legs.
    Rig rig;
    const u32 pelvis = rig.Root("mount_pelvis_bind_jnt", {-30, 0, 90});
    const u32 spine = rig.Root("mount_spine_01_bind_jnt", {-30, 0, 90});
    const u32 chest = rig.Add("mount_bone_chest", spine, {20, 0, 95});
    const u32 shoulder = rig.Add("mount_L_shoulder_bind_jnt", chest, {25, 10, 90});
    const u32 a1 = rig.Add("mount_L_arm_01_bind_jnt", shoulder, {25, 12, 75});
    const u32 a2 = rig.Add("mount_L_arm_02_bind_jnt", a1, {28, 12, 55});
    const u32 a3 = rig.Add("mount_L_arm_03_bind_jnt", a2, {24, 12, 35});
    const u32 a4 = rig.Add("mount_L_arm_04_bind_jnt", a3, {26, 12, 18});
    const u32 hoof = rig.Add("mount_bone_hand_left", a4, {26, 12, 5});
    const u32 l1 = rig.Add("mount_L_leg_01_bind_jnt", pelvis, {-35, 12, 85});
    const u32 l2 = rig.Add("mount_L_leg_02_bind_jnt", l1, {-30, 12, 60});
    const u32 l3 = rig.Add("mount_L_leg_03_bind_jnt", l2, {-38, 12, 35});
    const u32 l4 = rig.Add("mount_L_leg_04_bind_jnt", l3, {-36, 12, 18});
    const u32 back = rig.Add("mount_bone_leg_left", l4, {-36, 12, 5});
    rig.Detect();
    CHECK(rig[spine].role == Role::Body); // On the pelvis's point, with limbs.
    for (const u32 n : {a1, a2, a3, a4, hoof, l1, l2, l3, l4, back}) {
        CAPTURE(n);
        CHECK(rig[n].limb == Limb::Leg);
        CHECK(rig[n].side == Side::Left);
    }
    CHECK(rig[a1].role == Role::Upper);
    CHECK(rig[a2].role == Role::Lower);
    CHECK(rig[a3].role == Role::Hock);
    CHECK(rig[a4].role == Role::Hock);
    CHECK(rig[hoof].role == Role::End);
    CHECK(rig[l3].role == Role::Hock);
    CHECK(rig[back].role == Role::End);
}

TEST_CASE("a backdrop bone overhead does not make a biped's arms legs", "[rig][detect]") {
    // P1 measures the hands against the feet by the figure's height. A portrait
    // model stands a `Portrait_Background` bone six heights up: counted, the
    // hands are "level" with the feet and the arms read as legs.
    Rig rig;
    const u32 pelvis = rig.Root("pelvis", {0, 0, 50});
    const u32 chest = rig.Add("bone_chest", pelvis, {0, 0, 80});
    const u32 upper = rig.Add("L_upr_arm", chest, {0, 20, 85});
    const u32 lower = rig.Add("L_lwr_arm", upper, {0, 22, 70});
    const u32 hand = rig.Add("bone_hand_left", lower, {0, 22, 55});
    const u32 thigh = rig.Add("L_leg_01_bind_jnt", pelvis, {0, 10, 45});
    const u32 shin = rig.Add("L_leg_02_bind_jnt", thigh, {0, 10, 25});
    const u32 foot = rig.Add("bone_leg_left", shin, {0, 10, 5});
    rig.Add("Portrait_Background", pelvis, {-300, 0, 800});
    rig.Detect();
    for (const u32 n : {upper, lower, hand}) {
        CAPTURE(n);
        CHECK(rig[n].limb == Limb::Arm);
    }
    for (const u32 n : {thigh, shin, foot}) {
        CAPTURE(n);
        CHECK(rig[n].limb == Limb::Leg);
    }
}

TEST_CASE("a root that holds its offset in the clips rides, and one that drifts does not",
          "[rig][detect]") {
    // Where the names are silent (§3.4): a root rides the node whose offset to
    // it varies least over every clip's key times, if that is under 1% of the
    // rig's height and 2°. The "shield" here is named nothing a table knows.
    Rig rig;
    const u32 body = rig.Root("pelvis", {0, 0, 50});
    const u32 upper = rig.Add("L_upr_arm", body, {0, 20, 95});
    const u32 lower = rig.Add("L_lwr_arm", upper, {-3, 22, 75});
    const u32 hand = rig.Add("bone_hand_left", lower, {0, 22, 55});
    const u32 held = rig.Root("thing", {0, 25, 55});
    const u32 drifter = rig.Root("other", {30, 0, 0});
    const u32 count = rig.model.nodes.size();

    wem::RigDetectOptions options;
    options.poses.clipCount = [] { return 2u; };
    options.poses.keyTimes = [](u32) { return std::vector<f32>{0, 100, 200, 300, 400}; };
    options.poses.sampler = [&](u32 clip) -> wem::RigPoses::Sampler {
        return [&, clip](f32 ms) {
            std::vector<Matrix44f> frames(count, Matrix44f::identity());
            for (u32 n = 0; n < count; ++n) {
                const Vector3f p = rig.model.nodes.nodes[n].pivot;
                frames[n].data[3][0] = p.x;
                frames[n].data[3][1] = p.y;
                frames[n].data[3][2] = p.z;
            }
            const f32 t = ms / 100.0f + static_cast<f32>(clip) * 5.0f;
            // The hand swings out and back; the held root goes with it exactly;
            // the drifter wanders off on its own.
            const auto move = [&](u32 n, const Vector3f& by) {
                frames[n].data[3][0] += by.x;
                frames[n].data[3][1] += by.y;
                frames[n].data[3][2] += by.z;
            };
            move(hand, {t, 0, 0.5f * t});
            move(held, {t, 0, 0.5f * t});
            move(drifter, {0, 3.0f * t, 0});
            return frames;
        };
    };
    rig.Detect(options);
    CHECK(rig[held].ridesWith == hand);
    CHECK(rig[held].ridesSource == Source::Shape);
    CHECK(rig[drifter].ridesWith == wem::kInvalidNode);
    // With no clips there is nothing to find it by.
    rig.Detect({});
    CHECK(rig[held].ridesWith == wem::kInvalidNode);
}

TEST_CASE("the clips are read while a root can still ride, and no further", "[rig][detect]") {
    // An Overwatch hero has hundreds of loose roots and hundreds of clips:
    // measured to the end, entering Edit Mode took minutes.
    Rig rig;
    const u32 body = rig.Root("pelvis", {0, 0, 50});
    const u32 loose = rig.Root("thing", {0, 25, 55});
    const u32 count = rig.model.nodes.size();

    constexpr u32 kClips = 300;
    u32 breaks = 0; // The clip in which the loose root leaves the body.
    u32 read = 0;
    wem::RigDetectOptions options;
    options.poses.clipCount = [] { return kClips; };
    options.poses.keyTimes = [](u32) { return std::vector<f32>{0, 100}; };
    options.poses.sampler = [&](u32 clip) -> wem::RigPoses::Sampler {
        ++read;
        return [&, clip](f32 ms) {
            std::vector<Matrix44f> frames(count, Matrix44f::identity());
            for (u32 n = 0; n < count; ++n) {
                const Vector3f p = rig.model.nodes.nodes[n].pivot;
                frames[n].data[3][0] = p.x;
                frames[n].data[3][1] = p.y;
                frames[n].data[3][2] = p.z + (n == loose && clip == breaks ? ms : 0.0f);
            }
            return frames;
        };
    };

    rig.Detect(options);
    CHECK(rig[loose].ridesWith == wem::kInvalidNode);
    CHECK(read == 1);

    // It holds until the last clip: every one has to be read to know.
    breaks = kClips - 1;
    read = 0;
    rig.Detect(options);
    CHECK(rig[loose].ridesWith == wem::kInvalidNode);
    CHECK(read == kClips);

    breaks = kClips;
    rig.Detect(options);
    CHECK(rig[loose].ridesWith == body);
}

namespace {

/// The two-handed footman's rig (`TwoHandFooty`, a Maya `human_footman_rig`):
/// no node named a pelvis on top. The hips are the root, `spine_C0_0_jnt`,
/// and the legs hang from a helper under it; each arm and leg runs through
/// two twist bones to a joint the hand or the foot terminator sits a stub
/// below, not on.
struct TwoHanded {
    Rig rig;
    u32 hips, spine, chest, helper, shoulderL, armL[5], handL, armR[5], handR, legL[5], footL, legR[5], footR;

    TwoHanded() {
        hips = rig.Root("spine_C0_0_jnt", {1.2f, 9.2f, 52.2f});
        spine = rig.Add("spine_C0_1_jnt", hips, {1.3f, 9.4f, 59.4f});
        chest = rig.Add("bone_chest", spine, {1.8f, 9.2f, 66.6f});
        const u32 neck = rig.Add("neck_C0_0_jnt", chest, {3.1f, 9.1f, 83.5f});
        const u32 neck1 = rig.Add("neck_C0_1_jnt", neck, {5.0f, 9.0f, 86.1f});
        rig.Add("bone_head", neck1, {6.5f, 8.9f, 91.1f});
        shoulderL = rig.Add("shoulder_L0_shoulder_jnt", chest, {9.0f, 11.4f, 75.9f});
        const u32 shoulderR = rig.Add("shoulder_R0_shoulder_jnt", chest, {8.5f, 5.9f, 75.9f});
        const Vector3f armsL[] = {{2.9f, 23.8f, 79.7f}, {1.0f, 29.5f, 73.9f}, {-0.8f, 35.3f, 68.1f},
                                  {0.3f, 39.5f, 64.0f}, {1.4f, 43.5f, 60.0f}};
        const Vector3f armsR[] = {{2.9f, -6.8f, 79.7f}, {1.0f, -12.5f, 73.9f}, {-0.8f, -18.3f, 68.1f},
                                  {0.3f, -22.4f, 64.0f}, {1.4f, -26.4f, 60.0f}};
        const Vector3f legsL[] = {{0.3f, 17.9f, 47.8f}, {1.2f, 19.5f, 37.9f}, {2.1f, 21.1f, 27.8f},
                                  {0.8f, 22.6f, 16.7f}, {-0.4f, 24.0f, 6.1f}};
        const Vector3f legsR[] = {{0.3f, 0.5f, 47.8f}, {1.2f, -1.1f, 37.9f}, {2.1f, -2.7f, 27.8f},
                                  {0.8f, -4.2f, 16.7f}, {-0.4f, -5.6f, 6.1f}};
        helper = rig.Add("Helper_Pelvis", hips, {0.3f, 8.8f, 48.7f}, wem::NodeKind::Helper);
        const auto chain = [&](const char* stem, u32 from, const Vector3f* at, u32* out) {
            for (u32 k = 0; k < 5; ++k) {
                from = rig.Add(std::string(stem) + std::to_string(k) + "_jnt", from, at[k]);
                out[k] = from;
            }
            return from;
        };
        handL = rig.Add("arm_L0_end_jnt", chain("arm_L0_", shoulderL, armsL, armL), {1.3f, 43.6f, 59.9f});
        handR = rig.Add("arm_R0_end_jnt", chain("arm_R0_", shoulderR, armsR, armR), {1.3f, -26.6f, 59.9f});
        footL = rig.Add("leg_L0_end_jnt", chain("leg_L0_", helper, legsL, legL), {-0.5f, 24.1f, 5.6f});
        footR = rig.Add("leg_R0_end_jnt", chain("leg_R0_", helper, legsR, legR), {-0.5f, -5.7f, 5.6f});
        rig.Add("foot_L0_1_jnt", footL, {8.7f, 24.2f, 1.5f});
        rig.Add("foot_R0_1_jnt", footR, {8.6f, -5.8f, 1.2f});
        rig.Add("finger_L0_0_jnt", handL, {1.0f, 47.0f, 57.0f});
        rig.Add("finger_R0_0_jnt", handR, {1.0f, -30.0f, 57.0f});
    }
};

} // namespace

TEST_CASE("a figure hung from a root named a spine moves with it", "[rig][detect]") {
    TwoHanded f;
    f.rig.Detect();
    // No top is named a pelvis: the hips root holding every limb is the Body,
    // and the pelvis helper under it is spine.
    Is(f.rig[f.hips], Role::Body, Side::Centre, Limb::Other, Source::Shape);
    CHECK(f.rig[f.helper].role == Role::Spine);
    CHECK(f.rig[f.spine].role == Role::Spine);
}

TEST_CASE("a hand terminator a stub off its twist bone ends the arm there", "[rig][detect]") {
    // The hand sits 0.24 below the last twist bone at 51 degrees, the foot
    // 0.45 below its own in line: both limbs bend at their second and fourth
    // joints from the end, never at the wrist.
    TwoHanded f;
    f.rig.Detect();
    for (const auto& [joints, end, limb] : {std::tuple{f.armL, f.handL, Limb::Arm}, std::tuple{f.armR, f.handR, Limb::Arm},
                                            std::tuple{f.legL, f.footL, Limb::Leg}, std::tuple{f.legR, f.footR, Limb::Leg}}) {
        CAPTURE(f.rig.model.nodes.nodes[end].name);
        CHECK(f.rig[end].role == Role::End);
        CHECK(f.rig[joints[0]].role == Role::Upper);
        CHECK(f.rig[joints[2]].role == Role::Lower);
        for (const u32 k : {1u, 3u, 4u})
            CHECK(f.rig[joints[k]].role == Role::Twist);
        CHECK(f.rig[joints[0]].limb == limb);
    }
}

TEST_CASE("EnsureRig gives a stored record with no Body the one it lacks, and nothing else", "[rig][detect]") {
    // As a record detected before the last resort took a trunk-named top
    // reads: the hips a Spine, by name, and no Body anywhere.
    TwoHanded f;
    f.rig.Detect();
    wem::NodeRig& hips = f.rig.Node(f.hips).rig;
    hips.role = Role::Spine;
    hips.source = Source::Name;
    const wem::NodeTree stored = f.rig.model.nodes;
    CHECK(wem::EnsureRig(f.rig.model));
    Is(f.rig[f.hips], Role::Body, Side::Centre, Limb::Other, Source::Shape);
    for (u32 n = 0; n < stored.size(); ++n)
        if (n != f.hips)
            CHECK(f.rig[n] == stored.nodes[n].rig);
    CHECK_FALSE(wem::EnsureRig(f.rig.model));
    // A top the user named a Spine stays one.
    hips.role = Role::Spine;
    hips.source = Source::You;
    CHECK_FALSE(wem::EnsureRig(f.rig.model));
    CHECK(f.rig[f.hips].role == Role::Spine);
}

// ---- EDIT_MODE_TPOSE_NEXT_PLAN.md N1: names and the record ------------------

namespace {

/// A biped as Maya's HumanIK names one, with @p prefix before every name (a
/// Mixamo export's namespace): `Hips`, `Spine..Spine2`, `Neck`, `Head`, and
/// each side's `Shoulder`, `Arm`, `ForeArm`, `Hand` with five three-joint
/// digits, `UpLeg`, `Leg`, `Foot`, `ToeBase`.
struct HumanIk {
    Rig rig;
    u32 head = wem::kInvalidNode, neck = wem::kInvalidNode;
    std::vector<u32> hands;
    explicit HumanIk(const std::string& prefix) {
        const auto add = [&](const std::string& name, u32 parent, const Vector3f& at) {
            return rig.Add(prefix + name, parent, at);
        };
        const u32 hips = rig.Root(prefix + "Hips", {0, 0, 100});
        const u32 s1 = add("Spine", hips, {0, 0, 110});
        const u32 s2 = add("Spine1", s1, {0, 0, 122});
        const u32 s3 = add("Spine2", s2, {0, 0, 134});
        neck = add("Neck", s3, {0, 0, 150});
        head = add("Head", neck, {0, 0, 160});
        for (const bool left : {true, false}) {
            const std::string side = left ? "Left" : "Right";
            const f32 y = left ? 1.0f : -1.0f;
            const u32 shoulder = add(side + "Shoulder", s3, {0, 4 * y, 146});
            const u32 arm = add(side + "Arm", shoulder, {0, 18 * y, 146});
            const u32 fore = add(side + "ForeArm", arm, {2, 44 * y, 146});
            const u32 hand = add(side + "Hand", fore, {0, 70 * y, 146});
            hands.push_back(hand);
            const char* fingers[] = {"Thumb", "Index", "Middle", "Ring", "Pinky"};
            const f32 across[] = {4, 3, 1, -1, -3};
            for (u32 f = 0; f < 5; ++f) {
                u32 above = hand;
                for (u32 k = 0; k < 3; ++k)
                    above = add(side + "Hand" + fingers[f] + std::to_string(k + 1), above,
                                {across[f], (78.0f + 4.0f * static_cast<f32>(k)) * y, 146 - 1.5f * k});
            }
            const u32 upLeg = add(side + "UpLeg", hips, {0, 10 * y, 95});
            const u32 leg = add(side + "Leg", upLeg, {3, 10 * y, 52});
            const u32 foot = add(side + "Foot", leg, {0, 10 * y, 8});
            add(side + "ToeBase", foot, {12, 10 * y, 1});
        }
    }
};

/// The DE cityguard's left side and trunk as mGear Shifter builds it, at its
/// bind's points: the head is the neck component's `head`, the palm a `meta`
/// line the fingers hang from, the weapon a root; and a ribbon under the hand
/// and a frill on the head.
struct Shifter {
    Rig rig;
    u32 head, end, frill, weapon;
    std::vector<u32> meta, digits, ribbon;
    Shifter() {
        const u32 s0 = rig.Root("spine_C0_0_jnt", {1.6f, -0.47f, 49.5f});
        const u32 s1 = rig.Add("spine_C0_1_jnt", s0, {3.5f, 0.2f, 57.3f});
        const u32 s2 = rig.Add("spine_C0_2_jnt", s1, {5.2f, 0.9f, 65.2f});
        const u32 shoulder = rig.Add("shoulder_L0_shoulder_jnt", s2, {9.8f, 7.8f, 75.9f});
        u32 at = rig.Add("arm_L0_0_jnt", shoulder, {-3.7f, 9.1f, 80.9f});
        at = rig.Add("arm_L0_1_jnt", at, {-9.7f, 14.3f, 78.3f});
        at = rig.Add("arm_L0_2_jnt", at, {-15.8f, 19.5f, 75.7f});
        at = rig.Add("arm_L0_3_jnt", at, {-16.1f, 24.7f, 72.8f});
        at = rig.Add("arm_L0_4_jnt", at, {-16.3f, 29.7f, 70.0f});
        end = rig.Add("arm_L0_end_jnt", at, {-16.3f, 29.9f, 69.9f});
        const Vector3f metaAt[] = {{-14.0f, 30.8f, 68.8f}, {-14.9f, 31.3f, 68.9f}, {-15.8f, 31.7f, 68.9f},
                                   {-16.7f, 32.1f, 68.9f}};
        for (u32 k = 0; k < 4; ++k)
            meta.push_back(rig.Add("meta_L0_" + std::to_string(k) + "_jnt", k == 0 ? end : meta.back(), metaAt[k]));
        const auto digit = [&](const std::string& name, u32 base, std::initializer_list<Vector3f> points) {
            u32 above = base;
            u32 k = 0;
            for (const Vector3f& p : points) {
                above = rig.Add(name + "_" + std::to_string(k++) + "_jnt", above, p);
                digits.push_back(above);
            }
        };
        digit("finger_L3", meta[3], {{-19.2f, 36.4f, 63.0f}, {-18.6f, 34.8f, 57.8f}, {-18.6f, 32.7f, 56.5f}});
        digit("finger_L2", meta[2], {{-16.0f, 36.9f, 64.0f}, {-15.9f, 35.4f, 58.0f}, {-16.2f, 32.8f, 56.7f}});
        digit("finger_L1", meta[1], {{-12.9f, 36.6f, 64.2f}, {-13.0f, 35.0f, 58.3f}, {-13.5f, 32.6f, 56.6f}});
        digit("finger_L0", meta[0], {{-10.0f, 35.0f, 64.0f}, {-9.7f, 34.0f, 58.2f}, {-10.6f, 31.4f, 56.8f}});
        digit("thumb_L0", meta[0], {{-11.9f, 30.8f, 67.1f}, {-11.5f, 26.9f, 62.8f}, {-11.3f, 28.1f, 59.1f}});
        u32 strip = end;
        for (u32 k = 1; k <= 3; ++k) {
            strip = rig.Add("L_hand_ribbon_0" + std::to_string(k), strip, {-17.0f, 30.0f, 69.0f - 4.0f * k});
            ribbon.push_back(strip);
        }
        u32 neck = rig.Add("neck_C0_0_jnt", s2, {8.1f, 2.9f, 83.3f});
        neck = rig.Add("neck_C0_1_jnt", neck, {9.7f, 4.0f, 86.3f});
        neck = rig.Add("neck_C0_2_jnt", neck, {11.2f, 5.2f, 89.2f});
        head = rig.Add("neck_C0_head_jnt", neck, {11.24f, 5.2f, 89.5f});
        frill = rig.Add("HeadFrills_C0_0_jnt", head, {10.0f, -2.0f, 95.0f});
        u32 leg = rig.Add("leg_L0_0_jnt", s0, {-2.8f, 7.2f, 45.5f});
        leg = rig.Add("leg_L0_1_jnt", leg, {-5.5f, 12.4f, 37.2f});
        leg = rig.Add("leg_L0_2_jnt", leg, {-8.3f, 17.6f, 28.9f});
        rig.Add("leg_L0_end_jnt", leg, {-21.6f, 14.6f, 10.4f});
        weapon = rig.Root("Wep01_R0_0_jnt", {2.9f, 26.5f, 59.2f});
    }
};

} // namespace

TEST_CASE("a HumanIK and a Mixamo biped read whole", "[rig][detect][digits]") {
    // The shin is the bare `Leg` under `UpLeg`, the fingers are digits and not
    // a second hand, and a Mixamo namespace hides nothing.
    for (const char* prefix : {"", "mixamorig:"}) {
        INFO(prefix);
        HumanIk b{prefix};
        b.rig.Detect();
        const wem::NodeTree& tree = b.rig.model.nodes;
        u32 whole = 0, heads = 0, necks = 0;
        for (u32 n = 0; n < tree.size(); ++n) {
            whole += tree.nodes[n].rig.role == Role::End && wem::LimbOf(tree, n).has_value() ? 1u : 0u;
            heads += tree.nodes[n].rig.role == Role::Head ? 1u : 0u;
            necks += tree.nodes[n].rig.role == Role::Neck ? 1u : 0u;
        }
        CHECK(whole == 4u);
        CHECK(heads == 1u);
        CHECK(necks == 1u);
        CHECK(b.rig[b.head].role == Role::Head);
        CHECK(wem::HeadOf(tree) == b.head);
        for (const u32 hand : b.hands) {
            CHECK(b.rig[hand].role == Role::End);
            const wem::HandDigits digits = wem::DigitsOf(tree, hand);
            CHECK(digits.digits.size() == 5u);
            REQUIRE(digits.thumb >= 0);
            CHECK(tree.nodes[digits.digits[static_cast<std::size_t>(digits.thumb)].joints[0]].name.find("Thumb") !=
                  std::string::npos);
            for (const wem::Digit& d : digits.digits) {
                CHECK(d.joints.size() == 3u);
                CHECK(d.base == hand);
                for (const u32 j : d.joints)
                    Is(b.rig[j], Role::Digit, b.rig[hand].side, Limb::Arm, Source::Name);
            }
        }
    }
}

TEST_CASE("an mGear figure reads its head, its digits and its weapon", "[rig][detect][digits]") {
    Shifter f;
    f.rig.Detect();
    const wem::NodeTree& tree = f.rig.model.nodes;
    // The neck component's head is the Head, and a frill on it is none.
    CHECK(f.rig[f.head].role == Role::Head);
    CHECK(f.rig[f.frill].role != Role::Head);
    CHECK(wem::HeadOf(tree) == f.head);
    // The fingers and the thumb are digits of the left hand, the palm's line
    // is none, and neither is the ribbon.
    REQUIRE(f.rig[f.end].role == Role::End);
    for (const u32 j : f.digits)
        Is(f.rig[j], Role::Digit, Side::Left, Limb::Arm, Source::Name);
    for (const u32 j : f.meta)
        CHECK(f.rig[j].role != Role::Digit);
    for (const u32 j : f.ribbon)
        CHECK(f.rig[j].role != Role::Digit);
    const wem::HandDigits hand = wem::DigitsOf(tree, f.end);
    REQUIRE(hand.digits.size() == 5u);
    REQUIRE(hand.thumb >= 0);
    CHECK(tree.nodes[hand.digits[static_cast<std::size_t>(hand.thumb)].joints[0]].name == "thumb_L0_0_jnt");
    for (const wem::Digit& d : hand.digits)
        CHECK(std::find(f.meta.begin(), f.meta.end(), d.base) != f.meta.end());
    // `Wep01` is a weapon, riding the hand.
    CHECK(f.rig[f.weapon].role == Role::Prop);
    CHECK(f.rig[f.weapon].ridesWith == f.end);
}

TEST_CASE("unnamed digits are found by shape, the palm's stub left out", "[rig][detect][digits]") {
    // The same hand with every name below the wrist taken away: the shape
    // finds the five chains, starting each below the stub the palm's line
    // ends in, and the record names them digits.
    Shifter f;
    for (const u32 j : f.digits)
        f.rig.Node(j).name = "bone_" + std::to_string(j);
    for (const u32 j : f.meta)
        f.rig.Node(j).name = "joint_" + std::to_string(j);
    f.rig.Detect();
    const wem::NodeTree& tree = f.rig.model.nodes;
    for (const u32 j : f.digits)
        Is(f.rig[j], Role::Digit, Side::Left, Limb::Arm, Source::Shape);
    // Only the last palm joint is a stub of its own finger; the ribbon is
    // excluded by its name.
    CHECK(f.rig[f.meta[3]].role != Role::Digit);
    for (const u32 j : f.ribbon)
        CHECK(f.rig[j].role != Role::Digit);
    CHECK(wem::DigitsOf(tree, f.end).digits.size() == 5u);
}

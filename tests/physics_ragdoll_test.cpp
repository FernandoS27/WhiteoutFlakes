// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// G-R (WEM_PHYSICS_DESIGN.md §9.1): a ragdoll made from the rig is the figure's
// links, jointed as a figure bends, and the host that bakes it for a game
// without physics holds it together and brings it to rest on the grid.
// `[.ragdoll-census]` runs the same over corpus figures named in a list.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "edit/physics_edits.h"
#include "export/pose_stage_physics.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;
namespace geom = whiteout::models::wem::geom;
using Catch::Approx;

namespace {

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

enum : u32 {
    kPelvis,
    kSpine,
    kChest,
    kNeck,
    kHead,
    kClavicleL,
    kUpperArmL,
    kForearmL,
    kHandL,
    kClavicleR,
    kUpperArmR,
    kForearmR,
    kHandR,
    kThighL,
    kTwistL,
    kShinL,
    kFootL,
    kThighR,
    kTwistR,
    kShinR,
    kFootR,
    kMarker,
    kSword,
    kGibs,
};

/// A Warcraft III-sized figure facing +X (+Y its left), 90 units tall, in a
/// T-pose with its knees a little bent: a pelvis, a spine short of an eighth
/// of it, a chest, a short neck, a head; clavicles, arms and hands; thighs,
/// twist bones, shins and feet. A knee marker with a limb's role and no skin,
/// a sword on a root of its own in the right hand, and a gib pile on a root at
/// the origin. Every bone is a tube of skin.
Document Humanoid() {
    Document document;
    document.declare(ProfileId::Wc3Reforged);
    document.defaultProfile = ProfileId::Wc3Reforged;
    Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot, RigRole role, RigSide side, RigLimb limb) {
        Node made;
        made.name = name;
        made.parent = parent;
        made.kind = NodeKind::Bone;
        made.pivot = pivot;
        made.rig.role = role;
        made.rig.side = side;
        made.rig.limb = limb;
        return model.nodes.add(made);
    };
    const RigSide c = RigSide::Centre, l = RigSide::Left, r = RigSide::Right;
    const RigLimb arm = RigLimb::Arm, leg = RigLimb::Leg, other = RigLimb::Other;
    node("pelvis", kInvalidNode, {0, 0, 48}, RigRole::Body, c, other);
    node("spine", kPelvis, {0, 0, 55}, RigRole::Spine, c, other);
    node("chest", kSpine, {0, 0, 64}, RigRole::Spine, c, other);
    node("neck", kChest, {0, 0, 80}, RigRole::Neck, c, other);
    node("head", kNeck, {0, 0, 86}, RigRole::Head, c, other);
    for (const f32 side : {1.0f, -1.0f}) {
        const RigSide s = side > 0.0f ? l : r;
        const u32 chest = kChest;
        const std::string at = side > 0.0f ? "_L" : "_R";
        const u32 clavicle = node(("clavicle" + at).c_str(), chest, {0, 4 * side, 76}, RigRole::Clavicle, s, arm);
        const u32 upper = node(("upperarm" + at).c_str(), clavicle, {0, 12 * side, 76}, RigRole::Upper, s, arm);
        const u32 fore = node(("forearm" + at).c_str(), upper, {0, 28 * side, 76}, RigRole::Lower, s, arm);
        node(("hand" + at).c_str(), fore, {0, 42 * side, 76}, RigRole::End, s, arm);
    }
    for (const f32 side : {1.0f, -1.0f}) {
        const RigSide s = side > 0.0f ? l : r;
        const std::string at = side > 0.0f ? "_L" : "_R";
        const u32 thigh = node(("thigh" + at).c_str(), kPelvis, {0, 8 * side, 46}, RigRole::Upper, s, leg);
        const u32 twist = node(("thigh_twist" + at).c_str(), thigh, {1, 8 * side, 35}, RigRole::Twist, s, leg);
        const u32 shin = node(("shin" + at).c_str(), twist, {2, 8 * side, 25}, RigRole::Lower, s, leg);
        node(("foot" + at).c_str(), shin, {0, 8 * side, 6}, RigRole::End, s, leg);
    }
    node("Ref_Knee", kChest, {3, 8, 25}, RigRole::Lower, l, leg);
    node("sword", kInvalidNode, {0, -44, 76}, RigRole::None, c, other);
    node("gibs", kInvalidNode, {0, 0, 0}, RigRole::None, c, other);

    geom::MeshBuilder builder;
    builder.addSection(MeshSection{});
    const auto tube = [&](u32 bone, Vector3f from, Vector3f to, f32 radius) {
        const Vector3f axis = (to - from).normalized();
        const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
        const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
        for (u32 ring = 0; ring < 4; ++ring)
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                const Vector3f at = from + (to - from) * (static_cast<f32>(ring) / 3.0f) +
                                    (u * std::cos(a) + v * std::sin(a)) * radius;
                builder.addInfluence(builder.addVertex(at), bone, 1.0f);
            }
    };
    tube(kPelvis, {0, 0, 42}, {0, 0, 55}, 11);
    tube(kSpine, {0, 0, 55}, {0, 0, 64}, 10);
    tube(kChest, {0, 0, 64}, {0, 0, 80}, 12);
    tube(kNeck, {0, 0, 80}, {0, 0, 86}, 4);
    tube(kHead, {0, 0, 86}, {0, 0, 98}, 7);
    for (const f32 side : {1.0f, -1.0f}) {
        const u32 base = side > 0.0f ? kClavicleL : kClavicleR;
        tube(base, {0, 4 * side, 76}, {0, 12 * side, 76}, 4);
        tube(base + 1, {0, 12 * side, 76}, {0, 28 * side, 76}, 4);
        tube(base + 2, {0, 28 * side, 76}, {0, 42 * side, 76}, 3.5f);
        tube(base + 3, {0, 42 * side, 76}, {0, 48 * side, 76}, 3);
    }
    for (const f32 side : {1.0f, -1.0f}) {
        const u32 base = side > 0.0f ? kThighL : kThighR;
        tube(base, {0, 8 * side, 46}, {1, 8 * side, 35}, 6);
        tube(base + 1, {1, 8 * side, 35}, {2, 8 * side, 25}, 5.5f);
        tube(base + 2, {2, 8 * side, 25}, {0, 8 * side, 6}, 4.5f);
        tube(base + 3, {-2, 8 * side, 3}, {10, 8 * side, 3}, 3);
    }
    tube(kSword, {0, -44, 76}, {40, -44, 76}, 1.5f);
    tube(kGibs, {-30, -20, 2}, {30, 20, 2}, 3);
    model.meshes.push_back(builder.build().mesh);
    return document;
}

/// The body on @p node, which must have one.
const PhysicsBody& BodyOn(const Model& model, u32 node) {
    const PhysicsBody* body = model.physics.firstBodyOn(node);
    REQUIRE(body != nullptr);
    return *body;
}

/// The joint holding @p node's body.
const PhysicsJoint& JointAbove(const Model& model, u32 node) {
    const u32 id = BodyOn(model, node).id;
    const auto found = std::find_if(model.physics.joints.begin(), model.physics.joints.end(),
                                    [id](const PhysicsJoint& joint) { return joint.bodyB == id; });
    REQUIRE(found != model.physics.joints.end());
    return *found;
}

/// A joint's frame at rest, model space.
Matrix44f RestJoint(const Model& model, const PhysicsJoint& joint) {
    return joint.frameA * flakes::edit::RestFrame(model.nodes, model.physics.body(joint.bodyA)->node);
}

/// How a ragdoll run went.
struct Run {
    f32 worstGap = 0.0f;   ///< The widest any joint opened, model units.
    f32 restGap = 0.0f;    ///< The widest at the end.
    u32 worstJoint = 0;    ///< Which opened widest, and when.
    int worstFrame = 0;
    u32 lowestBody = 0;
    u32 movingBody = 0;    ///< Which moved most over the last second.
    f32 lastMotion = 0.0f; ///< How far any body's node moved over the last second.
    f32 lowest = 0.0f;     ///< The lowest any body's node went.
    bool finite = true;
};

/// @p document's rigs stepped as the Physics workspace's preview steps them,
/// for @p seconds at 60 Hz from rest.
Run Drop(const Document& document, f32 seconds) {
    const Model& model = document.models[0];
    const PhysicsSet& physics = model.physics;
    flakes::StagePhysics solver;
    const Animator animator(document, 0);
    const f32 gravity = DefaultGravity(GameOf(document.defaultProfile));
    const int frames = static_cast<int>(seconds * 60.0f);
    Run run;
    run.lowest = 1e30f;
    std::vector<Vector3f> second;
    // Each joint's anchor on B where A's stood in the first pose, B's frame:
    // what the host holds, whatever the pose did to the bind's offsets.
    std::vector<Vector3f> anchorB;
    for (int frame = 0; frame <= frames; ++frame) {
        Pose pose;
        animator.evaluate(Mix{}, pose);
        for (const PhysicsRig& rig : physics.rigs)
            solver.StepPreview(document, 0, rig.id, rig, gravity, pose, frame == 0 ? 0.0f : 1.0f / 60.0f);
        animator.compose(pose);
        run.restGap = 0.0f;
        for (std::size_t j = 0; j < physics.joints.size(); ++j) {
            const PhysicsJoint& joint = physics.joints[j];
            const Matrix44f& frameB = pose.frame[physics.body(joint.bodyB)->node];
            const Vector3f a = Origin(joint.frameA * pose.frame[physics.body(joint.bodyA)->node]);
            if (frame == 0)
                anchorB.push_back(Origin(Matrix44f::translation(a) * Matrix44f::inverse(frameB)));
            const Vector3f b = Origin(Matrix44f::translation(anchorB[j]) * frameB);
            if ((a - b).length() > run.worstGap) {
                run.worstGap = (a - b).length();
                run.worstJoint = joint.id;
                run.worstFrame = frame;
            }
            run.restGap = std::max(run.restGap, (a - b).length());
        }
        std::vector<Vector3f> at;
        for (const PhysicsBody& body : physics.bodies) {
            const Vector3f p = Origin(pose.frame[body.node]);
            run.finite = run.finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
            if (p.z < run.lowest) {
                run.lowest = p.z;
                run.lowestBody = body.id;
            }
            at.push_back(p);
        }
        if (frame == frames - 60)
            second = at;
        if (frame == frames)
            for (std::size_t k = 0; k < at.size() && k < second.size(); ++k)
                if ((at[k] - second[k]).length() > run.lastMotion) {
                    run.lastMotion = (at[k] - second[k]).length();
                    run.movingBody = physics.bodies[k].id;
                }
    }
    return run;
}

} // namespace

TEST_CASE("a ragdoll from the rig is the figure's links", "[physics][ragdoll]") {
    Document document = Humanoid();
    std::vector<u32> made;
    REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", &made).empty());
    const Model& model = document.models[0];
    const PhysicsSet& physics = model.physics;
    // The spine and the neck are short of an eighth of the figure, and a
    // clavicle is the chest's: none has a body, nor has the marker.
    for (const u32 folded : {kSpine, kNeck, kClavicleL, kClavicleR, kTwistL, kTwistR, kMarker, kGibs})
        CHECK(physics.firstBodyOn(folded) == nullptr);
    for (const u32 link : {kPelvis, kChest, kHead, kUpperArmL, kForearmL, kHandL, kUpperArmR, kForearmR, kHandR,
                           kThighL, kShinL, kFootL, kThighR, kShinR, kFootR, kSword})
        CHECK(physics.firstBodyOn(link) != nullptr);
    CHECK(physics.bodies.size() == 16u);
    CHECK(physics.joints.size() == 15u);
    REQUIRE(physics.rigs.size() == 1u);
    CHECK(physics.rigs[0].bodies.size() == 16u);

    // The pelvis's body covers the folded spine's skin.
    const PhysicsBody& pelvis = BodyOn(model, kPelvis);
    const auto [pa, pb] = CapsuleEnds(pelvis.shapes.front());
    CHECK(std::max(pa.z, pb.z) + 48.0f + pelvis.shapes.front().radius > 60.0f);

    // Hung where the figure hangs: the arms from the chest, the head from it.
    CHECK(JointAbove(model, kUpperArmL).bodyA == BodyOn(model, kChest).id);
    CHECK(JointAbove(model, kHead).bodyA == BodyOn(model, kChest).id);
    CHECK(JointAbove(model, kChest).bodyA == pelvis.id);
    CHECK(JointAbove(model, kThighL).bodyA == pelvis.id);
    CHECK(JointAbove(model, kShinL).bodyA == BodyOn(model, kThighL).id);
    CHECK(JointAbove(model, kUpperArmL).kind == JointKind::ConeTwist);
    CHECK(JointAbove(model, kHandL).kind == JointKind::ConeTwist);
    CHECK(JointAbove(model, kSword).kind == JointKind::Weld);
    CHECK(JointAbove(model, kSword).bodyA == BodyOn(model, kHandR).id);

    // A knee is a hinge through its rest bend: turning it on carries the foot
    // back, and it opens as far as straight.
    for (const u32 shin : {kShinL, kShinR}) {
        const PhysicsJoint& knee = JointAbove(model, shin);
        REQUIRE(knee.kind == JointKind::Revolute);
        CHECK(knee.limitEnabled);
        const Matrix44f frame = RestJoint(model, knee);
        const Vector3f hinge = Row(frame, 2).normalized();
        const Vector3f down = Vector3f{0, 0, 6} - Vector3f{2, 0, 25};
        CHECK(cross(hinge, down).x < 0.0f);
        CHECK(knee.lower < -0.05f);
        CHECK(knee.lower > -0.35f);
        CHECK(knee.upper > 2.0f);
        // The angle's zero runs along the shin.
        CHECK(Row(frame, 0).dot(down.normalized()) > 0.99f);
    }
    // A straight elbow bends the hand forward.
    for (const u32 fore : {kForearmL, kForearmR}) {
        const PhysicsJoint& elbow = JointAbove(model, fore);
        REQUIRE(elbow.kind == JointKind::Revolute);
        const Vector3f hinge = Row(RestJoint(model, elbow), 2).normalized();
        const Vector3f out{0, fore == kForearmL ? 1.0f : -1.0f, 0};
        CHECK(cross(hinge, out).x > 0.9f);
        CHECK(elbow.upper == Approx(150.0f * 0.017453293f).margin(1e-4));
    }
}

TEST_CASE("a knee mirrored is the other knee", "[physics][ragdoll]") {
    Document document = Humanoid();
    REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
    const Model& model = document.models[0];
    const PhysicsJoint right = JointAbove(model, kShinR);
    const Vector3f axis = Row(RestJoint(model, right), 2).normalized();
    const std::vector<u32> left{JointAbove(model, kShinL).id};
    REQUIRE_FALSE(flakes::edit::MirrorRecords(document, 0, left, skinning::MirrorAxis::Y, nullptr).empty());
    const PhysicsJoint& mirrored = JointAbove(model, kShinR);
    CHECK(mirrored.kind == JointKind::Revolute);
    // The same hinge: its axis the other way round with its range turned
    // round, or as it was.
    const Vector3f turned = Row(RestJoint(model, mirrored), 2).normalized();
    const f32 way = turned.dot(axis);
    REQUIRE(std::abs(way) > 0.99f);
    CHECK((way > 0.0f ? mirrored.lower : -mirrored.upper) == Approx(right.lower).margin(1e-3));
    CHECK((way > 0.0f ? mirrored.upper : -mirrored.lower) == Approx(right.upper).margin(1e-3));
    // Bending it, the long way of its range, carries the foot back.
    const Vector3f down = Vector3f{0, 0, 6} - Vector3f{2, 0, 25};
    const f32 bend = mirrored.upper > -mirrored.lower ? 1.0f : -1.0f;
    CHECK(cross(turned, down).x * bend < 0.0f);
}

TEST_CASE("the ragdoll holds together and comes to rest on the grid", "[physics][ragdoll]") {
    Document document = Humanoid();
    REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
    const Run run = Drop(document, 8.0f);
    CHECK(run.finite);
    // A hundredth of the figure on landing, closed at rest, and still for the
    // last second.
    CHECK(run.worstGap < 0.9f);
    CHECK(run.restGap < 0.05f);
    CHECK(run.lastMotion < 0.02f);
    // It lands: the pelvis started at 48.
    CHECK(run.lowest > -1.0f);
    CHECK(run.lowest < 15.0f);
}

TEST_CASE("the old ragdoll's light links are held by the host", "[physics][ragdoll]") {
    // What the first ragdoll made: a body on every figure bone, the neck's a
    // bead between a chest and a head. The host lifts it within reach.
    Document document = Humanoid();
    Model& model = document.models[0];
    std::vector<u32> nodes;
    for (u32 node = kPelvis; node <= kFootR; ++node)
        if (node != kTwistL && node != kTwistR)
            nodes.push_back(node);
    REQUIRE_FALSE(flakes::edit::AddBodies(document, 0, nodes, nullptr).empty());
    PhysicsRig rig;
    rig.id = model.physics.allocateId();
    rig.name = "Ragdoll";
    rig.start = RigStart::OnDeath;
    for (const PhysicsBody& body : model.physics.bodies)
        rig.bodies.push_back(body.id);
    model.physics.rigs.push_back(rig);
    for (PhysicsBody& body : model.physics.bodies)
        if (body.node == kNeck)
            body.shapes.front().radius = 0.3f;
    const Run run = Drop(document, 8.0f);
    CHECK(run.finite);
    CHECK(run.worstGap < 1.0f);
    CHECK(run.lastMotion < 0.05f);
}

TEST_CASE("ragdoll census over corpus figures", "[.ragdoll-census]") {
    // RAGDOLL_LIST: one .mdx or .wem path a line.
    const char* list = std::getenv("RAGDOLL_LIST");
    REQUIRE(list != nullptr);
    std::ifstream in(list);
    std::string path;
    u32 tried = 0, made = 0, held = 0, rested = 0;
    while (std::getline(in, path)) {
        if (path.empty())
            continue;
        ++tried;
        std::optional<Document> read;
        if (path.size() > 4 && path.substr(path.size() - 4) == ".wem") {
            read = Parser().parse(path);
        } else {
            mdx::Parser parser;
            const mdx::Model source = parser.parse(path);
            Result<Document> converted = MdxConverter().fromMdx(source);
            if (converted.ok())
                read = std::move(*converted);
        }
        if (!read || read->models.empty()) {
            std::printf("%-60s unreadable\n", path.c_str());
            continue;
        }
        Document document = std::move(*read);
        Model& model = document.models[0];
        if (std::all_of(model.nodes.nodes.begin(), model.nodes.nodes.end(),
                        [](const Node& node) { return node.rig.role == RigRole::None; }))
            DetectRig(model);
        if (flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty()) {
            std::printf("%-60s no figure\n", path.c_str());
            continue;
        }
        ++made;
        f32 low = 1e30f, high = -1e30f;
        for (const Node& node : model.nodes.nodes) {
            low = std::min(low, node.pivot.z);
            high = std::max(high, node.pivot.z);
        }
        const f32 height = std::max(high - low, 1.0f);
        // Where the figure's shapes start: under the grid is where the host
        // must lower its floor.
        f32 bottom = 1e30f;
        {
            Pose rest;
            Animator(document, 0).evaluate(Mix{}, rest);
            for (const PhysicsBody& body : model.physics.bodies)
                for (const PhysicsShape& shape : body.shapes)
                    if (shape.kind == PhysicsShapeKind::Capsule) {
                        const auto [a, b] = CapsuleEnds(shape);
                        for (const Vector3f& p : {a, b})
                            bottom = std::min(bottom, Origin(Matrix44f::translation(p) * rest.frame[body.node]).z -
                                                          shape.radius);
                    }
        }
        const Run run = Drop(document, 10.0f);
        const bool holds = run.finite && run.worstGap < 0.02f * height && run.restGap < 0.002f * height;
        const bool rests = run.finite && run.lastMotion < 0.002f * height;
        held += holds ? 1 : 0;
        rested += rests ? 1 : 0;
        std::printf("%-60s bodies=%2zu joints=%2zu gap=%6.3f%% rest=%6.3f%% still=%6.3f%% low=%7.2f start=%7.2f "
                    "h=%.0f%s%s\n",
                    path.c_str(), model.physics.bodies.size(), model.physics.joints.size(),
                    100.0f * run.worstGap / height, 100.0f * run.restGap / height, 100.0f * run.lastMotion / height,
                    run.lowest, bottom, height, holds ? "" : " TORN", rests ? "" : " MOVING");
        const auto name = [&](u32 id) {
            const PhysicsBody* body = model.physics.body(id);
            return body != nullptr ? model.nodes.nodes[body->node].name : std::string("?");
        };
        if (!holds && model.physics.joint(run.worstJoint) != nullptr) {
            const PhysicsJoint* joint = model.physics.joint(run.worstJoint);
            std::printf("    torn at %s > %s (%s) frame %d\n", name(joint->bodyA).c_str(), name(joint->bodyB).c_str(),
                        ToString(joint->kind), run.worstFrame);
        }
        if (!rests)
            std::printf("    moving: %s\n", name(run.movingBody).c_str());
        if (run.lowest < -0.02f * height)
            std::printf("    under the grid: %s\n", name(run.lowestBody).c_str());
    }
    std::printf("tried %u, ragdolled %u, held %u, rested %u\n", tried, made, held, rested);
    // Runs are chaotic: one landing can stretch a wing's elbow 3% for a frame.
    CHECK(held * 20 >= made * 19);
    CHECK(rested * 20 >= made * 19);
}

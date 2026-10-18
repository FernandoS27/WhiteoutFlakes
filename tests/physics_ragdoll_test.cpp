// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// G-R (WEM_PHYSICS_DESIGN.md §9.1): a ragdoll made from the rig is the figure's
// links, jointed as a figure bends, and the host that bakes it for a game
// without physics holds it together and brings it to rest on the grid.
// `[.ragdoll-census]` runs the same over corpus figures named in a list.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "edit/edit_units.h"
#include "edit/physics_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_tune.h"
#include "export/pose_stage_physics.h"
#include "io/file_content_provider.h"
#include "physics_humanoid.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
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

using namespace physics_fixture;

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

/// @p physics as text, every field of every record but the shapes' material
/// and the game extensions, which the ragdoll's material (D2) changes: what
/// G-R2 holds today's *Ragdoll from rig* to, to the byte
/// (EDIT_MODE_PHYSICS_REDESIGN_PLAN.md R5). The fields are listed by hand, so
/// a field added to a record later does not move the text.
std::string RagdollText(const PhysicsSet& physics) {
    std::string out;
    char text[64];
    const auto number = [&](f32 value) {
        std::snprintf(text, sizeof text, " %.9g", static_cast<double>(value));
        out += text;
    };
    const auto whole = [&](u64 value) {
        std::snprintf(text, sizeof text, " %llu", static_cast<unsigned long long>(value));
        out += text;
    };
    const auto matrix = [&](const Matrix44f& m) {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                number(m.data[r][c]);
    };
    const auto vector = [&](const Vector3f& v) {
        number(v.x);
        number(v.y);
        number(v.z);
    };
    out += "next";
    whole(physics.nextId);
    out += "\n";
    for (const PhysicsBody& body : physics.bodies) {
        out += "body";
        for (const u64 v : {u64{body.id}, u64{body.node}, u64(body.motion), u64{body.simulates},
                            u64{body.inheritDynamic}, u64{body.exemptFromRagdoll}, u64{body.forceChannels}})
            whole(v);
        for (const f32 v : {body.linearDamping, body.angularDamping, body.inertiaScale, body.gravityScale})
            number(v);
        out += "\n";
        for (const PhysicsShape& shape : body.shapes) {
            out += " shape";
            whole(static_cast<u64>(shape.kind));
            matrix(shape.transform);
            vector(shape.halfExtents);
            number(shape.radius);
            number(shape.length);
            out += " points";
            for (const Vector3f& p : shape.points)
                vector(p);
            out += " vertices";
            for (const Vector3f& p : shape.vertices)
                vector(p);
            out += " triangles";
            for (const u32 t : shape.triangles)
                whole(t);
            whole(shape.gameFlags);
            out += "\n";
        }
    }
    for (const PhysicsJoint& joint : physics.joints) {
        out += "joint";
        for (const u64 v : {u64{joint.id}, u64{joint.bodyA}, u64{joint.bodyB}, u64(joint.kind),
                            u64{joint.collideConnected}, u64{joint.limitEnabled}, u64(joint.friction),
                            u64(joint.motor)})
            whole(v);
        matrix(joint.frameA);
        matrix(joint.frameB);
        for (const f32 v : {joint.lower, joint.upper, joint.cone, joint.frictionAmount, joint.angularSpring.hz,
                            joint.angularSpring.damping, joint.linearSpring.hz, joint.linearSpring.damping,
                            joint.restLength, joint.breakForce, joint.breakTorque, joint.maxMotorForce,
                            joint.motorSpeed, joint.referenceTranslation})
            number(v);
        out += "\n";
    }
    for (const PhysicsRig& rig : physics.rigs) {
        out += "rig";
        whole(rig.id);
        out += " " + rig.name;
        whole(static_cast<u64>(rig.start));
        for (const u32 id : rig.bodies)
            whole(id);
        out += "\n";
    }
    return out;
}

/// Compares @p text with the golden at @p path, or writes it there when
/// `WDX_RAGDOLL_GOLDEN=write`. False names the first line that differs.
bool MatchesGolden(const std::string& text, const std::filesystem::path& path) {
    const char* mode = std::getenv("WDX_RAGDOLL_GOLDEN");
    if (mode != nullptr && std::string(mode) == "write") {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
        return true;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        UNSCOPED_INFO("no golden at " << path.string());
        return false;
    }
    std::stringstream golden;
    golden << in.rdbuf();
    if (golden.str() == text)
        return true;
    const auto lines = [](const std::string& all) {
        std::vector<std::string> out;
        std::istringstream in(all);
        for (std::string line; std::getline(in, line);)
            out.push_back(line);
        return out;
    };
    const std::vector<std::string> was = lines(golden.str()), now = lines(text);
    for (std::size_t k = 0; k < std::max(was.size(), now.size()); ++k) {
        const std::string a = k < was.size() ? was[k] : "", b = k < now.size() ? now[k] : "";
        if (a != b) {
            UNSCOPED_INFO(path.string() << " line " << k + 1 << "\n  golden: " << a << "\n  now:    " << b);
            break;
        }
    }
    return false;
}

} // namespace

TEST_CASE("the ragdoll from the rig is the recorded one", "[physics][ragdoll][parity]") {
    Document document = Humanoid();
    REQUIRE_FALSE(flakes::edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
    CHECK(MatchesGolden(RagdollText(document.models[0].physics),
                        std::filesystem::path(WDX_PHYSICS_GOLDENS) / "ragdoll_humanoid.txt"));
}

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
    // RAGDOLL_LIST: one .mdx or .wem path a line, or `sc2:` or `heroes:` and an
    // .m3 in that install, entered as Edit Mode enters it
    // (EDIT_MODE_SC2_PHYSICS_PLAN.md S8e).
    const char* list = std::getenv("RAGDOLL_LIST");
    REQUIRE(list != nullptr);
    std::ifstream in(list);
    std::string path;
    u32 tried = 0, made = 0, held = 0, rested = 0, parity = 0, outside = 0;
    std::optional<flakes::io::FileContentProvider> provider;
    std::map<std::string, flakes::io::FileContentProvider> starcraft;
    while (std::getline(in, path)) {
        if (path.empty())
            continue;
        ++tried;
        std::optional<Document> read;
        // The extracted war3.w3mod is gone: a Warcraft III path the disk no
        // longer has is read from the install, at the tier its folder names.
        const std::size_t mod = path.find("war3.w3mod/");
        const std::size_t colon = path.find(':');
        const std::string game = colon != std::string::npos ? path.substr(0, colon) : std::string();
        if (game == "sc2" || game == "heroes") {
            const bool opened = starcraft.count(game) != 0;
            flakes::io::FileContentProvider& from = starcraft[game];
            if (!opened) {
                from.SetGame(flakes::ProductId::Sc2);
                const std::string root = game == "heroes" ? from.HotsPath() : from.GamePath(flakes::ProductId::Sc2);
                from.SetInstallPath(root);
                from.SetHotsInstallPath(root);
            }
            const std::optional<std::vector<u8>> bytes = from.ReadFile(path.substr(colon + 1));
            if (bytes && !bytes->empty()) {
                m3::Parser parser;
                const m3::Model source = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
                M3ImportOptions layout;
                layout.foldRecordBones = layout.splitByMaterial = true;
                Result<Document> converted =
                    M3Converter().fromM3(source, game == "heroes" ? ProfileId::Heroes : ProfileId::Sc2, layout);
                if (converted.ok())
                    read = std::move(*converted);
            }
        } else if (!std::filesystem::exists(path) && mod != std::string::npos) {
            std::string inside = path.substr(mod + 11);
            const bool hd = inside.rfind("_hd.w3mod/", 0) == 0;
            if (hd)
                inside = inside.substr(10);
            if (!provider) {
                provider.emplace();
                provider->SetGame(flakes::ProductId::Wc3);
                REQUIRE(provider->HasCasc());
            }
            provider->SetArtTier(hd ? flakes::Wc3ArtTier::Reforged : flakes::Wc3ArtTier::Classic);
            const std::optional<std::vector<u8>> bytes = provider->ReadFile(inside);
            if (bytes && !bytes->empty()) {
                Result<Document> converted = MdxConverter().importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
                if (converted.ok())
                    read = std::move(*converted);
            }
        } else if (path.size() > 4 && path.substr(path.size() - 4) == ".wem") {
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
        // G-R2: each figure's ragdoll against the one recorded before the
        // Ragdoll tab's builder replaced this one.
        if (const char* goldens = std::getenv("WDX_RAGDOLL_GOLDEN_DIR")) {
            std::string file = path;
            for (char& c : file)
                if (c == '/' || c == '\\' || c == ':')
                    c = '_';
            const bool same = MatchesGolden(RagdollText(model.physics), std::filesystem::path(goldens) / (file + ".txt"));
            CHECK(same);
            parity += same ? 1 : 0;
        }
        // An explicit bind states its rest in its bind frames, not its pivots.
        f32 low = 1e30f, high = -1e30f;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            const f32 z = model.nodes.rig == RigConvention::ExplicitBind ? model.nodes.worldBind(n).translation.z
                                                                         : model.nodes.nodes[n].pivot.z;
            low = std::min(low, z);
            high = std::max(high, z);
        }
        const f32 height = std::max(high - low, flakes::edit::EditSize(document, 1.0f));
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
        // A prop's weld, or any joint, whose pivot neither body holds.
        for (const flakes::edit::PhysicsProblem& problem : flakes::edit::FindProblems(document, 0))
            if (problem.kind == flakes::edit::ProblemKind::PivotOutside) {
                ++outside;
                std::printf("    pivot outside: %s\n", problem.subject.c_str());
            }
        if (run.lowest < -0.02f * height)
            std::printf("    under the grid: %s\n", name(run.lowestBody).c_str());
    }
    std::printf("tried %u, ragdolled %u, held %u, rested %u, as recorded %u, pivots outside %u\n", tried, made, held,
                rested, parity, outside);
    // Runs are chaotic: one landing can stretch a wing's elbow 3% for a frame.
    CHECK(held * 20 >= made * 19);
    CHECK(rested * 20 >= made * 19);
}


// ---- G-U: Update (EDIT_MODE_PHYSICS_REDESIGN.md §8.4, plan R5) -------------

namespace {

namespace edit = flakes::edit;

/// @p verb's edit, which must change something and undo and redo to the byte.
template <class Verb>
void UndoesToTheByte(Document& document, Verb verb) {
    const Document before = document;
    const edit::PhysicsEdit made = verb(document);
    REQUIRE_FALSE(made.empty());
    const Document after = document;
    edit::Undo(document, made, 0);
    CHECK(SameReflected(document, before));
    edit::Redo(document, made, 0);
    CHECK(SameReflected(document, after));
}

/// The humanoid's ragdoll from *Select figure*, less @p without; its rig.
u32 BuiltWithout(Document& document, std::vector<u32> without) {
    std::vector<u32> bones = edit::SelectFigure(document.models[0], RagdollRecipe{});
    std::erase_if(bones, [&](u32 node) { return std::find(without.begin(), without.end(), node) != without.end(); });
    std::vector<u32> made;
    REQUIRE_FALSE(
        edit::BuildRagdoll(document, 0, bones, RagdollRecipe{}, RigStart::OnDeath, "Ragdoll", &made).empty());
    return made.back();
}

const PhysicsShape& ShapeOn(const Document& document, u32 node) {
    return document.models[0].physics.firstBodyOn(node)->shapes.front();
}

bool Same(const PhysicsShape& a, const PhysicsShape& b) {
    return ReflectBytes(a) == ReflectBytes(b);
}

/// The joint holding the body on @p node, and the node of the body holding it.
u32 HolderNode(const Model& model, u32 node) {
    const PhysicsBody* body = model.physics.firstBodyOn(node);
    if (body == nullptr)
        return kInvalidNode;
    for (const PhysicsJoint& joint : model.physics.joints)
        if (joint.bodyB == body->id)
            return model.physics.body(joint.bodyA)->node;
    return kInvalidNode;
}

} // namespace

TEST_CASE("Select figure is the figure's links and its props", "[physics][ragdoll][update]") {
    const Document document = Humanoid();
    const std::vector<u32> bones = edit::SelectFigure(document.models[0], RagdollRecipe{});
    const auto has = [&](u32 node) { return std::find(bones.begin(), bones.end(), node) != bones.end(); };
    CHECK(has(kPelvis));
    CHECK(has(kHandL));
    CHECK(has(kSword));
    CHECK_FALSE(has(kClavicleL));
    CHECK_FALSE(has(kSpine)); // short: folded into the link above
    CHECK_FALSE(has(kGibs));
    RagdollRecipe loose;
    loose.foldShortLinks = false;
    loose.weldProps = false;
    const std::vector<u32> unfolded = edit::SelectFigure(document.models[0], loose);
    CHECK(std::find(unfolded.begin(), unfolded.end(), kSpine) != unfolded.end());
    CHECK(std::find(unfolded.begin(), unfolded.end(), kSword) == unfolded.end());
}

TEST_CASE("Update with nothing changed is an empty edit", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    std::vector<u32> made;
    REQUIRE_FALSE(edit::RagdollFromRig(document, 0, "Ragdoll", &made).empty());
    const u32 rig = made.back();
    const std::vector<u32> bones = edit::RagdollBones(document.models[0], rig);
    CHECK(edit::UpdateRagdoll(document, 0, rig, bones, RagdollRecipe{}).empty());
    CHECK(edit::PlanRagdoll(document, 0, rig, bones, RagdollRecipe{}).Empty());
    // The material D2 gives it: Flesh, with the recipe's drag.
    const PhysicsBody& body = document.models[0].physics.bodies.front();
    REQUIRE(body.sc2);
    CHECK(body.sc2->physicsMaterial == 4);
    CHECK(body.linearDamping == Approx(0.05f));
    CHECK(body.shapes.front().material.density == Approx(Sc2PhysicsMaterials()[4].material.density));
}

TEST_CASE("adding the hands refits the forearms and joins the hands", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    const u32 rig = BuiltWithout(document, {kHandL, kHandR});
    const PhysicsShape forearm = ShapeOn(document, kForearmL);
    const std::vector<u32> hands{kHandL, kHandR};
    std::vector<u32> planned = edit::RagdollBones(document.models[0], rig);
    planned.insert(planned.end(), hands.begin(), hands.end());
    const edit::RagdollPlan plan = edit::PlanRagdoll(document, 0, rig, planned, RagdollRecipe{});
    CHECK(plan.added == 2);
    CHECK(plan.removed == 0);
    CHECK(plan.refitted >= 2);
    UndoesToTheByte(document, [&](Document& d) { return edit::AddToRagdoll(d, 0, rig, hands); });
    const Model& model = document.models[0];
    CHECK_FALSE(Same(ShapeOn(document, kForearmL), forearm));
    CHECK(HolderNode(model, kHandL) == kForearmL);
    CHECK(HolderNode(model, kHandR) == kForearmR);
    CHECK(model.physics.rig(rig)->bodies.size() == edit::RagdollBones(model, rig).size());
}

TEST_CASE("removing a member joins its children to the member above", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    const u32 rig = BuiltWithout(document, {});
    const std::vector<u32> shin{kShinL};
    UndoesToTheByte(document, [&](Document& d) { return edit::RemoveFromRagdoll(d, 0, rig, shin); });
    const Model& model = document.models[0];
    CHECK(model.physics.firstBodyOn(kShinL) == nullptr);
    CHECK(HolderNode(model, kFootL) == kThighL);
    // The welded sword stays through it: a prop is a point like any other.
    CHECK(model.physics.firstBodyOn(kSword) != nullptr);
    CHECK(HolderNode(model, kSword) == kHandR);
}

TEST_CASE("a refit keeps a member's own kind, a box made by hand a box", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    const u32 rig = BuiltWithout(document, {kHandL, kHandR});
    PhysicsBody& forearm = *document.models[0].physics.body(document.models[0].physics.firstBodyOn(kForearmL)->id);
    forearm.shapes.front() = edit::fit::ChangeShapeKind(forearm.shapes.front(), PhysicsShapeKind::Box);
    const PhysicsShape box = forearm.shapes.front();
    const std::vector<u32> hands{kHandL, kHandR};
    REQUIRE_FALSE(edit::AddToRagdoll(document, 0, rig, hands).empty());
    CHECK(ShapeOn(document, kForearmL).kind == PhysicsShapeKind::Box);
    CHECK_FALSE(Same(ShapeOn(document, kForearmL), box));
    // A recipe column that changes re-kinds its own members, and no others.
    RagdollRecipe boxes;
    boxes.limbs = PhysicsShapeKind::Box;
    UndoesToTheByte(document, [&](Document& d) {
        return edit::UpdateRagdoll(d, 0, rig, edit::RagdollBones(d.models[0], rig), boxes);
    });
    CHECK(ShapeOn(document, kForearmR).kind == PhysicsShapeKind::Box);
    CHECK(ShapeOn(document, kChest).kind == PhysicsShapeKind::Capsule);
}

TEST_CASE("a material set by hand survives the recipe's", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    const u32 rig = BuiltWithout(document, {});
    PhysicsSet& physics = document.models[0].physics;
    edit::ApplyPreset(*physics.body(physics.firstBodyOn(kChest)->id), 10);
    RagdollRecipe stone;
    stone.material = 7;
    UndoesToTheByte(document, [&](Document& d) {
        return edit::UpdateRagdoll(d, 0, rig, edit::RagdollBones(d.models[0], rig), stone);
    });
    CHECK(physics.firstBodyOn(kChest)->sc2->physicsMaterial == 10);
    CHECK(physics.firstBodyOn(kHead)->sc2->physicsMaterial == 7);
}

TEST_CASE("locked records are the ragdoll tools' to leave alone", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    const u32 rig = BuiltWithout(document, {kHandL, kHandR});
    PhysicsSet& physics = document.models[0].physics;
    physics.body(physics.firstBodyOn(kForearmL)->id)->locked = true;
    const PhysicsShape kept = ShapeOn(document, kForearmL);
    const PhysicsShape free = ShapeOn(document, kForearmR);
    std::vector<u32> bones = edit::RagdollBones(document.models[0], rig);
    bones.push_back(kHandL);
    bones.push_back(kHandR);
    edit::RagdollPlan summary;
    REQUIRE_FALSE(edit::UpdateRagdoll(document, 0, rig, bones, RagdollRecipe{}, &summary).empty());
    CHECK(Same(ShapeOn(document, kForearmL), kept));
    CHECK_FALSE(Same(ShapeOn(document, kForearmR), free));
    CHECK(summary.lockedKept >= 1);
    // Refit all leaves it too; a Fit on it, asked for, hands it back.
    RagdollRecipe thin;
    thin.thickness = 0.5f;
    REQUIRE_FALSE(edit::UpdateRagdoll(document, 0, rig, bones, thin).empty());
    CHECK(Same(ShapeOn(document, kForearmL), kept));
    const std::vector<u32> forearm{physics.firstBodyOn(kForearmL)->id};
    REQUIRE_FALSE(edit::FitShapes(document, 0, forearm).empty());
    CHECK_FALSE(physics.firstBodyOn(kForearmL)->locked);
    // A locked joint whose holder leaves is made again, and said so.
    const u32 foot = physics.firstBodyOn(kFootL)->id;
    for (PhysicsJoint& joint : physics.joints)
        if (joint.bodyB == foot)
            joint.locked = true;
    std::erase(bones, kShinL);
    REQUIRE_FALSE(edit::UpdateRagdoll(document, 0, rig, bones, thin, &summary).empty());
    CHECK(summary.lockedRebuilt == 1);
    CHECK(HolderNode(document.models[0], kFootL) == kThighL);
}

TEST_CASE("Shift+B only ever adds", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    std::vector<u32> made;
    // With no ragdoll and nothing picked: Select figure, then Build.
    UndoesToTheByte(document, [&](Document& d) { return edit::GrowRagdoll(d, 0, 0, {}, "Ragdoll", &made); });
    const u32 rig = made.back();
    const std::size_t members = document.models[0].physics.rig(rig)->bodies.size();
    // With one: the hand alone added to it, never the ragdoll cut to a hand.
    const std::vector<u32> hand{kHandL};
    CHECK(edit::GrowRagdoll(document, 0, rig, hand, "Ragdoll", nullptr).empty());
    CHECK(document.models[0].physics.rig(rig)->bodies.size() == members);
    const std::vector<u32> clavicle{kClavicleL};
    UndoesToTheByte(document, [&](Document& d) { return edit::GrowRagdoll(d, 0, rig, clavicle, "Ragdoll", nullptr); });
    CHECK(document.models[0].physics.rig(rig)->bodies.size() == members + 1);
}

TEST_CASE("Shift+B fills a ragdoll that has no members from the figure", "[physics][ragdoll][update]") {
    // A rig a file carries with nothing in it: Shift+B with nothing picked is
    // Build into it, not an Add of nothing.
    Document built = Humanoid();
    std::vector<u32> made;
    REQUIRE_FALSE(edit::GrowRagdoll(built, 0, 0, {}, "Ragdoll", &made).empty());
    const std::size_t figure = built.models[0].physics.rig(made.back())->bodies.size();

    Document document = Humanoid();
    PhysicsRig empty;
    empty.id = document.models[0].physics.allocateId();
    empty.name = "Ragdoll";
    empty.start = RigStart::OnDeath;
    document.models[0].physics.rigs.push_back(empty);
    UndoesToTheByte(document, [&](Document& d) { return edit::GrowRagdoll(d, 0, empty.id, {}, "Ragdoll", nullptr); });
    REQUIRE(document.models[0].physics.rigs.size() == 1);
    CHECK(document.models[0].physics.rig(empty.id)->bodies.size() == figure);
}

TEST_CASE("Build over no figure is a body a point, chained by the tree", "[physics][ragdoll][update]") {
    Document document = Humanoid();
    for (Node& node : document.models[0].nodes.nodes)
        node.rig.role = RigRole::None;
    const std::vector<u32> chain{kThighL, kShinL, kFootL};
    std::vector<u32> made;
    UndoesToTheByte(document, [&](Document& d) {
        return edit::BuildRagdoll(d, 0, chain, RagdollRecipe{}, RigStart::Always, "Tail", &made);
    });
    const Model& model = document.models[0];
    CHECK(model.physics.bodies.size() == 3);
    CHECK(HolderNode(model, kShinL) == kThighL);
    CHECK(HolderNode(model, kFootL) == kShinL);
    CHECK(HolderNode(model, kThighL) == kInvalidNode);
    CHECK(model.physics.rigs.back().start == RigStart::Always);
}

#include "edit/physics_problems.h"

#include "edit/edit_units.h"
#include "edit/physics_create.h"
#include "edit/physics_fit.h"
#include "edit/physics_simulate.h"
#include "edit/physics_tune.h"
#include "edit/soft_edits.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/geometry/fracture/cells.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/physics/switches.h>

#include <cstdio>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <array>
#include <cstring>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

using namespace fit;
using Kind = PhysicsPick::Kind;

constexpr f32 kRadians = 3.14159265f / 180.0f;

std::string NameOf(const wem::Model& model, u32 body) {
    const wem::PhysicsBody* found = model.physics.body(body);
    if (found == nullptr || found->node >= model.nodes.size())
        return "?";
    const std::string& name = model.nodes.nodes[found->node].name;
    return name.empty() ? "?" : name;
}

/// Whether @p point (model space) lies inside @p body's first shape at rest.
bool Inside(const wem::Model& model, const wem::PhysicsBody& body, const Vector3f& point) {
    if (body.shapes.empty())
        return false;
    const wem::PhysicsShape& shape = body.shapes.front();
    const f32 scale = ScaleOf(NodeFrame(model.nodes, body.node));
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule:
    case wem::PhysicsShapeKind::Sphere:
    case wem::PhysicsShapeKind::Cylinder: {
        const auto [a, b] = AxisOf(model, body);
        const auto [on, at] = Closest(a, b, point, point);
        (void)at;
        return (point - on).length() <= shape.radius * scale * 1.001f;
    }
    default: {
        // A box, a hull, a mesh: within the half-size of its own frame.
        const auto [frame, half] = ShapeFrame(shape);
        const Matrix44f back = Matrix44f::inverse(frame * NodeFrame(model.nodes, body.node));
        const Vector3f local = Through(back, point);
        return std::abs(local.x) <= half.x * 1.001f && std::abs(local.y) <= half.y * 1.001f &&
               std::abs(local.z) <= half.z * 1.001f;
    }
    }
}

/// A body's first shape as a segment and a radius bounding it, model space.
std::tuple<Vector3f, Vector3f, f32> Reach(const wem::Model& model, const wem::PhysicsBody& body) {
    const auto [a, b] = AxisOf(model, body);
    const wem::PhysicsShape& shape = body.shapes.front();
    const bool round = shape.kind == wem::PhysicsShapeKind::Capsule || shape.kind == wem::PhysicsShapeKind::Sphere ||
                       shape.kind == wem::PhysicsShapeKind::Cylinder;
    const f32 radius = round ? shape.radius : ShapeFrame(shape).second.length();
    return {a, b, radius * ScaleOf(NodeFrame(model.nodes, body.node))};
}

u32 DeathClip(const wem::Document& document, u32 model) {
    for (u32 c = 0; c < document.clips.size(); ++c) {
        std::string name = document.clips[c].name;
        for (char& ch : name)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (document.clips[c].model == model && name.rfind("death", 0) == 0)
            return c;
    }
    return wem::kInvalidIndex;
}

/// A cloth's name: its recipe's, else its id.
std::string ClothNameOf(const wem::Cloth& cloth) {
    return cloth.recipe && !cloth.recipe->name.empty() ? cloth.recipe->name : "#" + std::to_string(cloth.id);
}

/// Each island of @p cloth's cage: its vertices, joined through the cage's
/// faces.
std::vector<std::vector<u32>> CageIslands(const wem::Mesh& mesh, const wem::Cloth& cloth) {
    const wem::geom::FaceSet& set = mesh.faceSet();
    const std::span<const u32> sections = mesh.faceSections();
    std::map<u32, u32> up;
    const auto find = [&](u32 v) {
        while (up[v] != v)
            v = up[v] = up[up[v]];
        return v;
    };
    for (usize f = 0, corner = 0; f < set.faceValence.size(); corner += set.faceValence[f], ++f) {
        if (f >= sections.size() || sections[f] != cloth.cage.section)
            continue;
        for (u32 k = 0; k < set.faceValence[f]; ++k)
            up.emplace(set.cornerVertex[corner + k], set.cornerVertex[corner + k]);
        for (u32 k = 1; k < set.faceValence[f]; ++k)
            up[find(set.cornerVertex[corner + k])] = find(set.cornerVertex[corner]);
    }
    std::map<u32, std::vector<u32>> islands;
    for (const auto& [v, ignored] : up)
        islands[find(v)].push_back(v);
    std::vector<std::vector<u32>> out;
    for (auto& [root, vertices] : islands)
        out.push_back(std::move(vertices));
    return out;
}

/// @p cloth made again from its own faces with @p recipe: one entry, its mesh
/// and the clips its sections key journalled.
PhysicsEdit RemadeCloth(wem::Document& document, u32 model, const wem::Cloth& cloth, const wem::ClothRecipe& recipe) {
    const std::vector<u32> faces = wem::ClothFaces(document.models[model], cloth);
    PhysicsState before = CapturePhysics(document, model, false, true, true);
    wem::Diagnostics ignored;
    if (!wem::RemakeCloth(document, model, cloth.id, faces, recipe, ignored))
        return {};
    return FinishPhysics(document, model, std::move(before));
}

bool TargetsStarCraft(const wem::Document& document) {
    return wem::IsStarCraft(document.defaultProfile) ||
           std::any_of(document.profiles.begin(), document.profiles.end(), wem::IsStarCraft);
}

bool Targets(const wem::Document& document, wem::ProfileId profile) {
    return document.defaultProfile == profile ||
           std::find(document.profiles.begin(), document.profiles.end(), profile) != document.profiles.end();
}

/// Each convex hull of @p body as the half-spaces holding it, model space: at
/// rest, or where @p pose has its node.
std::vector<std::vector<wem::geom::fracture::HalfSpace>> HullPlanes(const wem::Model& model,
                                                                    const wem::PhysicsBody& body,
                                                                    const wem::Pose* pose) {
    std::vector<std::vector<wem::geom::fracture::HalfSpace>> out;
    if (body.node >= model.nodes.size())
        return out;
    const Matrix44f node = pose != nullptr && body.node < pose->frame.size() ? pose->frame[body.node]
                                                                             : NodeFrame(model.nodes, body.node);
    for (const wem::PhysicsShape& shape : body.shapes) {
        if (shape.kind != wem::PhysicsShapeKind::ConvexHull || shape.points.size() < 4)
            continue;
        std::vector<Vector3f> points;
        const Matrix44f frame = shape.transform * node;
        for (const Vector3f& p : shape.points)
            points.push_back(Through(frame, p));
        std::vector<std::array<u32, 3>> triangles;
        if (!m3::HullTriangles(points, triangles))
            continue;
        Vector3f middle{0, 0, 0};
        for (const Vector3f& p : points)
            middle = middle + p;
        middle = middle * (1.0f / static_cast<f32>(points.size()));
        std::vector<wem::geom::fracture::HalfSpace> planes;
        for (const std::array<u32, 3>& t : triangles) {
            const Vector3f n = cross(points[t[1]] - points[t[0]], points[t[2]] - points[t[0]]);
            if (!(n.length() > 0.0f))
                continue;
            const Vector3f u = n.normalized();
            wem::geom::fracture::HalfSpace plane{Vector3d(u.x, u.y, u.z), static_cast<f64>(u.dot(points[t[0]]))};
            if (plane.distance(Vector3d(middle.x, middle.y, middle.z)) > 0.0) {
                plane.normal = plane.normal * -1.0;
                plane.offset = -plane.offset;
            }
            planes.push_back(plane);
        }
        out.push_back(std::move(planes));
    }
    return out;
}

/// Whether two of a fracture's pieces truly interpenetrate: their hulls'
/// cores share a volume (EDIT_MODE_FRACTURE_DESIGN.md §9.4). Inset hulls that
/// touch, as neighbours do, do not. With @p pose, as it has them.
bool CoresOverlap(const wem::Model& model, const wem::PhysicsBody& a, const wem::PhysicsBody& b,
                  const wem::Pose* pose) {
    const auto ha = HullPlanes(model, a, pose);
    const auto hb = HullPlanes(model, b, pose);
    for (const auto& pa : ha)
        for (const auto& pb : hb) {
            std::vector<wem::geom::fracture::HalfSpace> both = pa;
            both.insert(both.end(), pb.begin(), pb.end());
            const Vector3d reach(1e6, 1e6, 1e6);
            if (!wem::geom::fracture::InsetConvex(both, 0.0, reach * -1.0, reach).empty())
                return true;
        }
    return false;
}

/// Whether a dynamic member of fracture @p rig still moves over @p run's last
/// step, by the engine's sleep threshold of 0.05 m/s.
bool MovingAtEnd(const wem::Document& document, std::span<const wem::PhysicsBody> bodies, const wem::PhysicsRig& rig,
                 const wem::BakeRun& run) {
    // The clip's last step, not a post-roll past it.
    const u32 end = std::min(run.first + run.steps, run.recorded() - 1);
    if (run.recorded() < 2 || end == 0)
        return false;
    const f32 still = 0.05f * wem::UnitsPerMetre(wem::GameOf(document.defaultProfile));
    const f32 dt = run.dt > 0.0f ? run.dt : 1.0f / 60.0f;
    const wem::Transform* before = run.localsAt(end - 1);
    const wem::Transform* last = run.localsAt(end);
    for (const wem::PhysicsBody& body : bodies) {
        if (body.exemptFromRagdoll || std::find(rig.bodies.begin(), rig.bodies.end(), body.id) == rig.bodies.end())
            continue;
        const auto at = std::lower_bound(run.nodes.begin(), run.nodes.end(), body.node);
        if (at == run.nodes.end() || *at != body.node)
            continue;
        const std::size_t i = static_cast<std::size_t>(at - run.nodes.begin());
        if ((last[i].translation - before[i].translation).length() / dt > still)
            return true;
    }
    return false;
}

} // namespace

bool BakeRowsFor(wem::ProfileId profile) {
    return !wem::Profile(profile).physics.any();
}

std::vector<PhysicsProblem> FindProblems(const wem::Document& document, u32 model, const wem::BakeRun* recording) {
    std::vector<PhysicsProblem> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsSet& physics = owner.physics;
    const wem::Game game = wem::GameOf(document.defaultProfile);
    const f32 unit = EditSize(document, 1.0f);
    const auto add = [&](wem::Severity severity, ProblemKind kind, const char* key, std::string subject,
                         std::vector<PhysicsPick> picks, ProblemFix fix) {
        PhysicsProblem problem;
        problem.severity = severity;
        problem.kind = kind;
        problem.key = key;
        problem.subject = std::move(subject);
        problem.picks = std::move(picks);
        problem.fix = fix;
        out.push_back(std::move(problem));
    };

    // A fracture's joints are the model's own ragdoll's, stated again on its
    // pieces (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §12.5): the ragdoll's rows say
    // what there is to say, and the pieces are made from it again.
    const auto ofPiece = [&](u32 id) {
        return std::any_of(physics.rigs.begin(), physics.rigs.end(), [&](const wem::PhysicsRig& rig) {
            return rig.fracture.has_value() && std::find(rig.bodies.begin(), rig.bodies.end(), id) != rig.bodies.end();
        });
    };

    // The joints.
    for (const wem::PhysicsJoint& joint : physics.joints) {
        const wem::PhysicsBody* a = physics.body(joint.bodyA);
        const wem::PhysicsBody* b = physics.body(joint.bodyB);
        if (a == nullptr || b == nullptr || ofPiece(b->id))
            continue;
        const std::string name = NameOf(owner, b->id);
        const std::vector<PhysicsPick> self{{Kind::Joint, joint.id}};
        const auto [degrees, units] = FramesDisagree(owner, joint);
        if (degrees > 0.5f || units > 1e-2f * unit)
            add(wem::Severity::Warning, ProblemKind::FramesDisagree, "physics.problem.frames_disagree", name, self,
                ProblemFix::Snap);
        const Vector3f pivot = Origin(JointFrame(owner, joint));
        if (!Inside(owner, *a, pivot) && !Inside(owner, *b, pivot))
            add(wem::Severity::Warning, ProblemKind::PivotOutside, "physics.problem.pivot_outside", name, self,
                ProblemFix::PivotOnChild);
        const f32 holding = MassOf(owner.nodes, *a), carried = MassOf(owner.nodes, *b);
        if (holding > 0.0f && carried > 0.0f && (carried > holding * 1.001f || holding > carried * 10.0f * 1.001f))
            add(wem::Severity::Warning, ProblemKind::MassRatio, "physics.problem.mass_ratio", name,
                {{Kind::Body, a->id}, {Kind::Body, b->id}}, ProblemFix::Balance);
        if (joint.kind == wem::JointKind::Revolute && !joint.limitEnabled)
            add(wem::Severity::Warning, ProblemKind::HingeFree, "physics.problem.hinge_free", name, self,
                ProblemFix::RangeNormal);
        if (physics.firstBodyOn(a->node) != a || physics.firstBodyOn(b->node) != b)
            add(wem::Severity::Warning, ProblemKind::NotFirstBody, "physics.problem.not_first_body", name, self,
                ProblemFix::None);
    }

    // The Death clip's first pose against every joint's limits.
    if (const u32 death = DeathClip(document, model); death != wem::kInvalidIndex) {
        const wem::Animator animator(document, model);
        wem::Mix mix;
        mix.plays.push_back(wem::Play{death, 0.0f, 1.0f, false});
        wem::Pose pose;
        animator.evaluate(mix, pose);
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            if (a == nullptr || b == nullptr || a->node >= pose.frame.size() || b->node >= pose.frame.size() ||
                ofPiece(b->id))
                continue;
            const JointPose at = JointPoseOf(joint.frameA * pose.frame[a->node], joint.frameB * pose.frame[b->node]);
            if (PastLimits(joint, at, 1.0f * kRadians))
                add(wem::Severity::Warning, ProblemKind::DeathPastLimit, "physics.problem.death_past_limit",
                    NameOf(owner, b->id), {{Kind::Joint, joint.id}}, ProblemFix::LimitsFromAnimation);
        }
    }

    // The bodies.
    const bool sc2 = TargetsStarCraft(document);
    for (const wem::PhysicsBody& body : physics.bodies) {
        const std::string name = NameOf(owner, body.id);
        const std::vector<PhysicsPick> self{{Kind::Body, body.id}};
        if (body.motion == wem::BodyMotion::Dynamic && (body.shapes.empty() || MassOf(owner.nodes, body) <= 0.0f))
            add(wem::Severity::Error, ProblemKind::NoMass, "physics.problem.no_mass", name, self, ProblemFix::Fit);
        for (const wem::PhysicsShape& shape : body.shapes)
            if (shape.kind == wem::PhysicsShapeKind::Capsule) {
                const auto [a, b] = wem::CapsuleEnds(shape);
                if (shape.radius < 0.1f * (b - a).length()) {
                    add(wem::Severity::Warning, ProblemKind::Needle, "physics.problem.needle", name, self,
                        ProblemFix::Fit);
                    break;
                }
            }
        if (JointsAbove(physics, body.id).size() > 1)
            add(wem::Severity::Info, ProblemKind::TwoHolders, "physics.problem.two_holders", name, self,
                ProblemFix::None);
        if (sc2 && !body.sc2)
            add(wem::Severity::Warning, ProblemKind::NoSc2Material, "physics.problem.no_sc2_material", name, self,
                ProblemFix::Material);
    }

    // Each ragdoll: a member no joint holds but its root, and two members no
    // joint joins that overlap at rest. Under StarCraft II the bodies no
    // ragdoll holds are one group more (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    // §5.6): each switches itself, and still meets the others.
    const auto group = [&](std::span<const u32> ids, const wem::PhysicsRig* rig) {
        std::vector<const wem::PhysicsBody*> members;
        for (const u32 id : ids)
            if (const wem::PhysicsBody* body = physics.body(id); body != nullptr && !body->shapes.empty())
                members.push_back(body);
        if (members.size() < 2)
            return;
        const auto root = std::min_element(members.begin(), members.end(), [&](auto* x, auto* y) {
            return DepthOf(owner.nodes, x->node) < DepthOf(owner.nodes, y->node);
        });
        // A fracture's pieces are joined by nothing, and touch by design.
        const bool fracture = rig != nullptr && rig->fracture.has_value();
        // Pieces that kept their skin were hulled as they stand at the start
        // (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §12.3): that is where they are
        // compared, not at rest, where each hull is its own bone's.
        wem::Pose started;
        bool posed = false;
        if (fracture && rig->fracture->cutSkeleton) {
            const u32 clip = FractureStartClip(document, model, static_cast<u32>(rig - physics.rigs.data()));
            if (clip < document.clips.size()) {
                wem::Mix mix;
                mix.plays = {wem::Play{clip,
                                       std::clamp(rig->fracture->at, 0.017f, std::max(document.clips[clip].duration, 0.017f)),
                                       1.0f, false}};
                wem::Animator(document, model).evaluate(mix, started);
                posed = true;
            }
        }
        for (const wem::PhysicsBody* body : members) {
            const bool joined = std::any_of(physics.joints.begin(), physics.joints.end(), [&](const wem::PhysicsJoint& j) {
                return j.bodyA == body->id || j.bodyB == body->id;
            });
            if (!joined && body != *root && !fracture)
                add(wem::Severity::Warning, ProblemKind::Unjoined, "physics.problem.unjoined", NameOf(owner, body->id),
                    {{Kind::Body, body->id}}, ProblemFix::Join);
        }
        const f32 gap = 0.0f;
        for (usize i = 0; i < members.size(); ++i)
            for (usize j = i + 1; j < members.size(); ++j) {
                if (Joined(physics, members[i]->id, members[j]->id))
                    continue;
                if (fracture) {
                    if (CoresOverlap(owner, *members[i], *members[j], posed ? &started : nullptr))
                        add(wem::Severity::Warning, ProblemKind::Overlap, "physics.problem.overlap",
                            NameOf(owner, members[i]->id) + ", " + NameOf(owner, members[j]->id),
                            {{Kind::Body, members[i]->id}, {Kind::Body, members[j]->id}}, ProblemFix::None);
                    continue;
                }
                const auto [xa, xb, xr] = Reach(owner, *members[i]);
                const auto [ya, yb, yr] = Reach(owner, *members[j]);
                const auto [p, q] = Closest(xa, xb, ya, yb);
                if ((p - q).length() - xr - yr < gap)
                    add(wem::Severity::Warning, ProblemKind::Overlap, "physics.problem.overlap",
                        NameOf(owner, members[i]->id) + ", " + NameOf(owner, members[j]->id),
                        {{Kind::Body, members[i]->id}, {Kind::Body, members[j]->id}}, ProblemFix::ClearOverlaps);
            }
    };
    for (const wem::PhysicsRig& rig : physics.rigs)
        group(rig.bodies, &rig);
    if (game == wem::Game::StarCraft) {
        std::vector<u32> loose;
        for (const wem::PhysicsBody& body : physics.bodies)
            if (SwitchesItself(physics, body, game))
                loose.push_back(body.id);
        group(loose, nullptr);
    }

    // The bake's (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §12).
    const auto clipRow = [&](wem::Severity severity, ProblemKind kind, const char* key, u32 clip, ProblemFix fix,
                             std::string subject = {}) {
        add(severity, kind, key, subject.empty() ? document.clips[clip].name : std::move(subject), {}, fix);
        out.back().clip = clip;
    };
    const auto holds = [&](const wem::PhysicsRig& rig, u32 id) {
        return std::find(rig.bodies.begin(), rig.bodies.end(), id) != rig.bodies.end();
    };
    const auto rigged = [&](u32 id) {
        return std::any_of(physics.rigs.begin(), physics.rigs.end(), [&](const wem::PhysicsRig& rig) { return holds(rig, id); });
    };
    // A kinematic body not inheriting follows its animation, whatever its rest;
    // one that switches itself, while its switch is off.
    const auto following = [&](const wem::PhysicsBody& body) {
        if (SwitchesItself(physics, body, game))
            return body.motion != wem::BodyMotion::Static && !body.inheritDynamic && !body.simulates;
        return body.motion == wem::BodyMotion::Kinematic && !body.inheritDynamic;
    };
    for (const wem::PhysicsRig& rig : physics.rigs) {
        bool dynamic = false, follows = false;
        for (const u32 id : rig.bodies)
            if (const wem::PhysicsBody* body = physics.body(id)) {
                dynamic |= BodyStateOf(*body) == BodyState::Dynamic;
                follows |= following(*body);
            }
        if (rig.start == wem::RigStart::OnDeath && dynamic && follows)
            add(wem::Severity::Info, ProblemKind::MixedDeathRig, "physics.problem.mixed_death_rig", rig.name,
                {{Kind::Rig, rig.id}}, ProblemFix::None);
    }
    const wem::SwitchReader rest(document, model, wem::kInvalidIndex, wem::SwitchScope::Simulate);
    for (u32 b = 0; b < physics.bodies.size(); ++b) {
        const wem::PhysicsBody& body = physics.bodies[b];
        if (BodyStateOf(body) == BodyState::Dynamic && !rigged(body.id) && !SwitchesItself(physics, body, game))
            add(wem::Severity::Warning, ProblemKind::LooseDynamic, "physics.problem.loose_dynamic",
                NameOf(owner, body.id), {{Kind::Body, body.id}}, ProblemFix::None);
    }
    // A moving body inside a following one at rest, which the preheat pushes
    // out: two of one rig, or two no rig holds. Each rig is simulated in a
    // world of its own, so a body never meets another rig's.
    const auto together = [&](u32 one, u32 other) {
        bool heldOne = false, heldOther = false;
        for (const wem::PhysicsRig& rig : physics.rigs) {
            const bool hasOne = holds(rig, one), hasOther = holds(rig, other);
            if (hasOne && hasOther)
                return true;
            heldOne |= hasOne;
            heldOther |= hasOther;
        }
        return !heldOne && !heldOther;
    };
    for (u32 i = 0; i < physics.bodies.size(); ++i) {
        const wem::PhysicsBody& moving = physics.bodies[i];
        if (!rest.movable(i) || moving.shapes.empty() || following(moving))
            continue;
        for (const wem::PhysicsBody& follows : physics.bodies) {
            if (&follows == &moving || follows.shapes.empty() || !following(follows) ||
                Joined(physics, moving.id, follows.id) || !together(moving.id, follows.id))
                continue;
            const auto [xa, xb, xr] = Reach(owner, moving);
            const auto [ya, yb, yr] = Reach(owner, follows);
            const auto [p, q] = Closest(xa, xb, ya, yb);
            if ((p - q).length() < xr + yr)
                add(wem::Severity::Info, ProblemKind::StartsInside, "physics.problem.starts_inside",
                    NameOf(owner, moving.id) + ", " + NameOf(owner, follows.id),
                    {{Kind::Body, moving.id}, {Kind::Body, follows.id}}, ProblemFix::None);
        }
    }
    // What a body can move: its node keyed by a global loop would fight it; one
    // a constraint drives the bake lets go of where the body moves.
    std::vector<u32> movedNodes;
    for (u32 b = 0; b < physics.bodies.size(); ++b)
        if (rest.movable(b))
            movedNodes.push_back(physics.bodies[b].node);
    // One row a body, however many of its tracks the loops key.
    std::set<u32> looped;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model || !wem::IsGlobalLoop(clip))
            continue;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = owner.animChannels.find(track.channel);
                if (channel != nullptr && channel->target.kind == wem::TrackTarget::Kind::Node && !track.times.empty() &&
                    (channel->target.channel == wem::Channel::Rotation || channel->target.channel == wem::Channel::Translation) &&
                    std::find(movedNodes.begin(), movedNodes.end(), channel->target.node) != movedNodes.end())
                    if (const wem::PhysicsBody* body = physics.firstBodyOn(channel->target.node))
                        looped.insert(body->id);
            }
    }
    for (const u32 body : looped)
        add(wem::Severity::Warning, ProblemKind::GlobalLoopNode, "physics.problem.global_loop_node", NameOf(owner, body),
            {{Kind::Body, body}}, ProblemFix::None);
    for (const wem::PoseStage& stage : owner.poseStages) {
        if (stage.kind == wem::StageKind::Ragdoll && stage.rig != 0) {
            add(wem::Severity::Info, ProblemKind::StageNamesRig, "physics.problem.stage_names_rig", stage.name, {},
                ProblemFix::None);
            continue;
        }
        if (!stage.enabled || stage.kind == wem::StageKind::Ragdoll || stage.kind == wem::StageKind::Cloth)
            continue;
        for (const u32 node : stage.driven)
            if (std::find(movedNodes.begin(), movedNodes.end(), node) != movedNodes.end())
                if (const wem::PhysicsBody* body = physics.firstBodyOn(node))
                    add(wem::Severity::Info, ProblemKind::ConstraintNode, "physics.problem.constraint_node",
                        NameOf(owner, body->id), {{Kind::Body, body->id}}, ProblemFix::None);
    }
    // Each set-up or baked clip. What a bake carries is the bodies, the
    // cloths and the soft bodies: with none of them there is nothing to bake,
    // and no clip is asked to be. A record of a bake that carried none is not
    // out of date either: it holds what an Unbake hands back, of soft bodies
    // since made bones, and a bake again could only take their keys away.
    const bool bakes = (!physics.bodies.empty() || !physics.cloths.empty() || !physics.soft.empty()) &&
                       (BakeRowsFor(document.defaultProfile) ||
                        std::any_of(document.profiles.begin(), document.profiles.end(),
                                    [](wem::ProfileId p) { return BakeRowsFor(p); }));
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip))
            continue;
        // A drop carried in that the clip's own keys turn off at 0.
        if (const wem::BakeLeadIn from = wem::BakeComesFrom(document, c); from.kind == wem::BakeFrom::Clip &&
                                                                           from.clip < document.clips.size()) {
            const wem::SwitchReader lead(document, model, from.clip, wem::SwitchScope::Simulate, true);
            for (u32 r = 0; r < physics.rigs.size(); ++r) {
                const u32 channel = wem::FindPhysicsChannel(owner, physics.rigs[r].id, wem::Channel::PhysicsRagdoll);
                const wem::SubTrack* track = channel != wem::kInvalidIndex ? wem::FindSubTrack(clip, channel) : nullptr;
                f32 first = 1.0f;
                if (track != nullptr && !track->times.empty() && track->times.front() <= 0.0f &&
                    track->values.size() >= sizeof(f32))
                    std::memcpy(&first, track->values.data(), sizeof(f32));
                if (first < 0.5f && lead.dropped(r, document.clips[from.clip].duration)) {
                    clipRow(wem::Severity::Warning, ProblemKind::CarriedUndone, "physics.problem.carried_undone", c,
                            ProblemFix::ClearClipKeys);
                    out.back().rig = physics.rigs[r].id;
                }
            }
        }
        if (!clip.physics)
            continue;
        const wem::ClipPhysics& settings = *clip.physics;
        bool cycle = false;
        wem::BakeChain(document, c, &cycle);
        const bool missing =
            (settings.comesFrom == wem::BakeFrom::Clip && wem::FindClipNamed(document, model, settings.comesFromClip) == wem::kInvalidIndex) ||
            (settings.goesTo == wem::BakeTo::Clip && wem::FindClipNamed(document, model, settings.goesToClip) == wem::kInvalidIndex);
        if (cycle || missing)
            clipRow(wem::Severity::Warning, ProblemKind::ChainBroken, "physics.problem.chain_broken", c, ProblemFix::None);
        if (!settings.baked) {
            if (bakes)
                clipRow(wem::Severity::Info, ProblemKind::NotBaked, "physics.problem.not_baked", c, ProblemFix::Bake);
        } else {
            const bool carried = settings.baked->nodes != 0 || !settings.baked->clothIds.empty();
            const bool reads = BakeRowsFor(document.defaultProfile) ||
                               std::any_of(document.profiles.begin(), document.profiles.end(),
                                           [](wem::ProfileId p) { return BakeRowsFor(p); });
            if ((bakes || (carried && reads)) && !wem::BakeInDate(document, c))
                clipRow(wem::Severity::Warning, ProblemKind::OutOfDate, "physics.problem.out_of_date", c, ProblemFix::Rebake);
            if (wem::BakedKeysEdited(document, c))
                clipRow(wem::Severity::Info, ProblemKind::BakedEdited, "physics.problem.baked_edited", c, ProblemFix::None);
            if (!settings.baked->settling.empty() && settings.baked->settling.back() > 5.0f) {
                char subject[160];
                std::snprintf(subject, sizeof subject, "%s (%.1f\xC2\xB0)", clip.name.c_str(),
                              static_cast<double>(settings.baked->settling.back()));
                clipRow(wem::Severity::Info, ProblemKind::NotSettled, "physics.problem.not_settled", c,
                        settings.preheat < 20 ? ProblemFix::PreheatUp : ProblemFix::None, subject);
            }
        }
        // A once-played clip matched into a clip not baked.
        if (!wem::BakeLoops(clip)) {
            const u32 to = wem::BakeGoesTo(document, c);
            if (bakes && to != wem::kInvalidIndex &&
                !(document.clips[to].physics && document.clips[to].physics->baked)) {
                clipRow(wem::Severity::Info, ProblemKind::GoesToUnbaked, "physics.problem.goes_to_unbaked", to,
                        ProblemFix::Bake, clip.name + " \xE2\x86\x92 " + document.clips[to].name);
            }
        }
        // What the game cannot play of it.
        const bool blends = std::any_of(clip.containers.begin(), clip.containers.end(), [&](const wem::SubTrackContainer& container) {
            return std::any_of(container.subTracks.begin(), container.subTracks.end(), [&](const wem::SubTrack& track) {
                const wem::AnimChannel* channel = owner.animChannels.find(track.channel);
                return channel != nullptr && channel->target.kind == wem::TrackTarget::Kind::Physics && !track.times.empty() &&
                       (game == wem::Game::Wow || channel->target.channel == wem::Channel::PhysicsBlend);
            });
        });
        if ((game == wem::Game::Wow && blends) ||
            (game == wem::Game::StarCraft && (blends || !settings.world.empty())))
            clipRow(wem::Severity::Warning, ProblemKind::TargetSwitches,
                    game == wem::Game::Wow ? "physics.problem.target_switches_wow" : "physics.problem.target_switches_sc2",
                    c, ProblemFix::None);
    }

    // The cloths' (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §13).
    const bool wow = std::find(document.profiles.begin(), document.profiles.end(), wem::ProfileId::Wow) !=
                         document.profiles.end() ||
                     document.defaultProfile == wem::ProfileId::Wow;
    for (const wem::Cloth& cloth : physics.cloths) {
        if (cloth.cage.mesh >= owner.meshes.size())
            continue;
        const wem::Mesh& mesh = owner.meshes[cloth.cage.mesh];
        const std::string name = ClothNameOf(cloth);
        const std::vector<PhysicsPick> self{{Kind::Cloth, cloth.id}};
        const auto clothRow = [&](wem::Severity severity, ProblemKind kind, const char* key, ProblemFix fix,
                                  std::string subject = {}) {
            add(severity, kind, key, subject.empty() ? name : std::move(subject), self, fix);
            out.back().cloth = cloth.id;
        };
        const auto movable = mesh.attributes.get<u8>(wem::geom::names::kClothMovable, wem::geom::Domain::Vertex);
        const auto lanes =
            mesh.attributes.get<std::array<u32, 4>>(wem::geom::names::kClothBindVertex, wem::geom::Domain::Vertex);
        const auto positions = mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        // An island no pin holds falls off.
        const std::vector<std::vector<u32>> islands = CageIslands(mesh, cloth);
        if (std::any_of(islands.begin(), islands.end(), [&](const std::vector<u32>& island) {
                return std::all_of(island.begin(), island.end(),
                                   [&](u32 v) { return v < movable.size() && movable[v] != 0; });
            }))
            clothRow(wem::Severity::Error, ProblemKind::ClothUnpinned, "physics.problem.cloth_unpinned",
                     ProblemFix::PinTopRow);
        // A drawn point no lane reaches draws rigid.
        const std::vector<u32> drawn = wem::ClothDrawnVertices(owner, cloth);
        if (std::any_of(drawn.begin(), drawn.end(),
                        [&](u32 v) { return v < lanes.size() && lanes[v][0] == wem::geom::kInvalidId; }))
            clothRow(wem::Severity::Warning, ProblemKind::ClothOutOfReach, "physics.problem.cloth_out_of_reach",
                     cloth.recipe ? ProblemFix::RaiseReach : ProblemFix::None);
        // A collider the cage starts inside.
        std::set<u32> cage;
        for (const std::vector<u32>& island : islands)
            cage.insert(island.begin(), island.end());
        for (const u32 id : cloth.colliders) {
            const wem::ClothCollider* collider = physics.collider(id);
            if (collider == nullptr || collider->kind != wem::ClothColliderKind::Capsule)
                continue;
            const Matrix44f frame = collider->transform * RestFrame(owner.nodes, collider->node);
            const Vector3f axis{frame.data[2][0], frame.data[2][1], frame.data[2][2]};
            const Vector3f middle = Origin(frame);
            const f32 half = collider->length * 0.5f * axis.length();
            const Vector3f along = axis.length() > 1e-6f ? axis.normalized() : Vector3f{0, 0, 1};
            const auto across = [&](int r) {
                return Vector3f{frame.data[r][0], frame.data[r][1], frame.data[r][2]}.length();
            };
            const f32 radius = collider->radius * std::max(across(0), across(1));
            const bool inside = std::any_of(cage.begin(), cage.end(), [&](u32 v) {
                if (v >= positions.size())
                    return false;
                const f32 t = std::clamp((positions[v] - middle).dot(along), -half, half);
                return (positions[v] - (middle + along * t)).length() < radius * 0.99f;
            });
            if (inside) {
                add(wem::Severity::Warning, ProblemKind::ColliderInCage, "physics.problem.collider_in_cage", name,
                    {{Kind::Collider, id}}, ProblemFix::None);
                out.back().cloth = cloth.id;
            }
        }
        // StarCraft II's 256 particles.
        if (sc2 && cage.size() > 256)
            clothRow(wem::Severity::Warning, ProblemKind::ClothOverParticles, "physics.problem.cloth_over_particles",
                     cloth.recipe ? ProblemFix::RemakeAt256 : ProblemFix::None);
        // The palette its faces draw with: their bones, and its drivers.
        const bool full = cloth.recipe && cloth.recipe->bakeInto == wem::ClothBakeInto::FullDetail;
        const usize drivers = full ? wem::ClothDriversOf(owner, cloth).vertices.size() : 0;
        std::set<u32> bones;
        for (const u32 v : drawn)
            if (v < mesh.skin.vertexCount())
                for (const wem::geom::Influence& influence : mesh.skin.forVertex(v))
                    if (influence.weight > 0.0f)
                        bones.insert(influence.bone);
        if (bones.size() + drivers > 256 || (wow && owner.nodes.size() + drivers > 256))
            clothRow(wem::Severity::Warning, ProblemKind::ClothPalette, "physics.problem.cloth_palette",
                     cloth.recipe ? ProblemFix::RemakeFewer : ProblemFix::None);
        // A baked clip its bones fit worse than 2% of it.
        for (u32 c = 0; full == false && cloth.recipe && c < document.clips.size(); ++c) {
            const wem::Clip& clip = document.clips[c];
            if (clip.model != model || !clip.physics || !clip.physics->baked)
                continue;
            const wem::PhysicsBake& record = *clip.physics->baked;
            for (usize i = 0; i < record.clothIds.size() && i < record.clothFits.size() && i < record.clothSizes.size();
                 ++i) {
                if (record.clothIds[i] == cloth.id && record.clothSizes[i] > 0.0f &&
                    record.clothFits[i] > 0.02f * record.clothSizes[i]) {
                    char subject[192];
                    std::snprintf(subject, sizeof subject, "%s, %s (%.0f%%)", name.c_str(), clip.name.c_str(),
                                  static_cast<double>(record.clothFits[i] / record.clothSizes[i] * 100.0f));
                    clothRow(wem::Severity::Warning, ProblemKind::ClothFitsWorse, "physics.problem.cloth_fits_worse",
                             ProblemFix::FullDetail, subject);
                }
            }
        }
        // A cloth bone that also drives faces outside the cloth.
        std::set<u32> own(drawn.begin(), drawn.end());
        own.insert(cage.begin(), cage.end());
        for (const u32 bone : cloth.recipe ? cloth.recipe->bones : std::vector<u32>{}) {
            bool outside = false;
            for (u32 m = 0; m < owner.meshes.size() && !outside; ++m)
                for (u32 v = 0; v < owner.meshes[m].skin.vertexCount() && !outside; ++v) {
                    if (m == cloth.cage.mesh && own.count(v) != 0)
                        continue;
                    for (const wem::geom::Influence& influence : owner.meshes[m].skin.forVertex(v))
                        outside = outside || (influence.bone == bone && influence.weight > 0.0f);
                }
            if (outside) {
                clothRow(wem::Severity::Info, ProblemKind::ClothBoneOutside, "physics.problem.cloth_bone_outside",
                         ProblemFix::RemoveClothBone,
                         name + ", " + (bone < owner.nodes.size() ? owner.nodes.nodes[bone].name : std::string("?")));
                out.back().node = bone;
            }
        }
        // StarCraft II's cloth is unaware of the ground (§9.3); on its own
        // documents the editor's is too.
        if (sc2 && cloth.recipe && game != wem::Game::StarCraft)
            clothRow(wem::Severity::Info, ProblemKind::ClothFloorSc2, "physics.problem.cloth_floor_sc2",
                     ProblemFix::None);
    }
    // A collider whose bone shrinks under a tenth in some clip.
    for (const wem::ClothCollider& collider : physics.colliders) {
        bool shrinks = false;
        for (const wem::AnimChannel& channel : owner.animChannels.channels) {
            if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node != collider.node ||
                channel.target.channel != wem::Channel::Scale)
                continue;
            for (const wem::Clip& clip : document.clips) {
                const wem::SubTrack* track = clip.model == model ? wem::FindSubTrack(clip, channel.id) : nullptr;
                for (usize k = 0; track != nullptr && (k + 1) * sizeof(Vector3f) <= track->values.size(); ++k) {
                    Vector3f s;
                    std::memcpy(&s, track->values.data() + k * sizeof(Vector3f), sizeof s);
                    shrinks = shrinks || std::min({std::abs(s.x), std::abs(s.y), std::abs(s.z)}) < 0.1f;
                }
            }
        }
        if (shrinks)
            add(wem::Severity::Warning, ProblemKind::ColliderShrinks, "physics.problem.collider_shrinks",
                collider.node < owner.nodes.size() ? owner.nodes.nodes[collider.node].name : std::string("?"),
                {{Kind::Collider, collider.id}}, ProblemFix::None);
    }

    // The Fracture's (EDIT_MODE_FRACTURE_DESIGN.md §15). Its clip is the one
    // its start is keyed in: the rig's drop, or each piece's own release.
    const bool toWc3 = Targets(document, wem::ProfileId::Wc3Classic) || Targets(document, wem::ProfileId::Wc3Reforged) ||
                       Targets(document, wem::ProfileId::Wc3Definitive);
    const bool toWow = Targets(document, wem::ProfileId::Wow);
    const bool toClassic = Targets(document, wem::ProfileId::Wc3Classic);
    for (const wem::PhysicsRig& rig : physics.rigs) {
        if (!rig.fracture)
            continue;
        const u32 blast = FractureStartClip(document, model, static_cast<u32>(&rig - physics.rigs.data()));
        if (blast != wem::kInvalidIndex) {
            const bool baked = document.clips[blast].physics && document.clips[blast].physics->baked;
            if (toWc3 && !baked)
                clipRow(wem::Severity::Warning, ProblemKind::FractureUnbaked, "physics.problem.fracture_unbaked", blast,
                        ProblemFix::Bake);
            if (toWow && !baked)
                clipRow(wem::Severity::Info, ProblemKind::FractureWowLive, "physics.problem.fracture_wow_live", blast,
                        ProblemFix::Bake);
            if (recording && recording->clip == blast && MovingAtEnd(document, owner.physics.bodies, rig, *recording))
                clipRow(wem::Severity::Warning, ProblemKind::FractureMovingAtEnd,
                        "physics.problem.fracture_moving_at_end", blast, ProblemFix::None);
        }
        // A byte names a bone: past 255 pieces in a mesh, or 256 bones in all.
        if (toWow || toClassic) {
            u32 bones = 0;
            for (const wem::Node& node : owner.nodes.nodes)
                bones += node.kind == wem::NodeKind::Bone ? 1 : 0;
            bool crowded = bones > 256;
            for (const u32 mesh : rig.fracture->made) {
                if (mesh >= owner.meshes.size())
                    continue;
                std::set<u32> used;
                const wem::geom::SkinBinding& skin = owner.meshes[mesh].skin;
                for (u32 v = 0; v < skin.vertexCount(); ++v)
                    for (const wem::geom::Influence& influence : skin.forVertex(v))
                        used.insert(influence.bone);
                crowded = crowded || used.size() > 255;
            }
            if (crowded)
                add(wem::Severity::Error, ProblemKind::FractureTooManyBones, "physics.problem.fracture_too_many_bones",
                    rig.name, {{Kind::Rig, rig.id}}, ProblemFix::None);
        }
    }

    // The soft bodies' (EDIT_MODE_SOFTBODY_DESIGN.md §16).
    for (PhysicsProblem& row : FindSoftProblems(document, model, document.defaultProfile))
        out.push_back(std::move(row));

    // The library's rows, and each target's.
    const auto library = [&](const wem::Diagnostics& found, ProblemKind kind, wem::ProfileId profile) {
        for (const wem::Diagnostic& d : found.all()) {
            // What the checks above already say, with their Fix.
            if (d.code == wem::DiagCode::PhysicsJointSnaps ||
                (d.code == wem::DiagCode::PhysicsShapeDegenerate && d.message == "a dynamic body with no mass"))
                continue;
            PhysicsProblem problem;
            problem.severity = d.severity;
            problem.kind = kind;
            problem.subject = d.message;
            problem.profile = d.hasProfile() ? d.profile : profile;
            if (d.where.kind == wem::ElementKind::PhysicsRecord)
                if (const std::optional<PhysicsPick> pick = PickOfRecord(physics, d.where.index))
                    problem.picks.push_back(*pick);
            out.push_back(std::move(problem));
        }
    };
    wem::Diagnostics checked;
    wem::CheckPhysics(owner, checked);
    library(checked, ProblemKind::Validate, wem::ProfileId::Count);
    std::set<wem::ProfileId> targets(document.profiles.begin(), document.profiles.end());
    targets.insert(document.defaultProfile);
    for (const wem::ProfileId profile : targets) {
        wem::Diagnostics target;
        wem::CheckPhysicsForProfile(owner, profile, target);
        library(target, ProblemKind::Target, profile);
    }

    std::stable_sort(out.begin(), out.end(), [](const PhysicsProblem& x, const PhysicsProblem& y) {
        return static_cast<u8>(x.severity) > static_cast<u8>(y.severity);
    });
    return out;
}

std::vector<PhysicsPick> ProblemPicks(std::span<const PhysicsProblem> problems) {
    std::vector<PhysicsPick> picks;
    for (const PhysicsProblem& problem : problems)
        for (const PhysicsPick& pick : problem.picks)
            if (std::find(picks.begin(), picks.end(), pick) == picks.end())
                picks.push_back(pick);
    return picks;
}

ProblemArea AreaOf(ProblemKind kind) {
    using K = ProblemKind;
    switch (kind) {
    case K::FramesDisagree:
    case K::PivotOutside:
    case K::MassRatio:
    case K::Overlap:
    case K::Unjoined:
    case K::DeathPastLimit:
    case K::NoMass:
    case K::Needle:
    case K::HingeFree:
    case K::NotFirstBody:
    case K::TwoHolders:
    case K::NoSc2Material:
    case K::Target:
    case K::Validate:
        return ProblemArea::Rigid;
    case K::ClothUnpinned:
    case K::ClothOutOfReach:
    case K::ColliderInCage:
    case K::ColliderShrinks:
    case K::ClothOverParticles:
    case K::ClothPalette:
    case K::ClothFitsWorse:
    case K::ClothBoneOutside:
    case K::ClothFloorSc2:
        return ProblemArea::Cloth;
    case K::MixedDeathRig:
    case K::LooseDynamic:
    case K::StartsInside:
    case K::CarriedUndone:
    case K::ChainBroken:
    case K::NotBaked:
    case K::OutOfDate:
    case K::BakedEdited:
    case K::GlobalLoopNode:
    case K::ConstraintNode:
    case K::StageNamesRig:
    case K::TargetSwitches:
    case K::GoesToUnbaked:
    case K::NotSettled:
    case K::FractureUnbaked:
    case K::FractureMovingAtEnd:
    case K::FractureTooManyBones:
    case K::FractureWowLive:
    case K::SoftAllOrNone:
    case K::SoftReach:
    case K::SoftLanesProfile:
    case K::SoftClassicShares:
    case K::SoftPalette:
    case K::SoftClassicGroups:
    case K::SoftTooManyBones:
    case K::SoftFlat:
    case K::SoftThinPlace:
    case K::SoftWaveDetail:
    case K::SoftUnbaked:
    case K::SoftKeysChanged:
    case K::SoftFollows:
    case K::SoftPushLimited:
    case K::SoftMovingAtEnd:
    case K::SoftAndSpring:
    case K::SoftParentless:
    case K::SoftContactNone:
    case K::SoftContactDetail:
    case K::SoftPlaceShared:
    case K::SoftLumpOnBone:
    case K::SoftBoneStaged:
        return ProblemArea::Bake;
    case K::Count:
        break;
    }
    return ProblemArea::Count;
}

u32 CountIn(std::span<const PhysicsProblem> problems, ProblemArea area) {
    return static_cast<u32>(std::count_if(problems.begin(), problems.end(),
                                          [&](const PhysicsProblem& row) { return AreaOf(row.kind) == area; }));
}

const char* ProblemKindKey(ProblemKind kind) {
    switch (kind) {
    case ProblemKind::FramesDisagree:
        return "physics.problems.kind.frames_disagree";
    case ProblemKind::PivotOutside:
        return "physics.problems.kind.pivot_outside";
    case ProblemKind::MassRatio:
        return "physics.problems.kind.mass_ratio";
    case ProblemKind::Overlap:
        return "physics.problems.kind.overlap";
    case ProblemKind::Unjoined:
        return "physics.problems.kind.unjoined";
    case ProblemKind::DeathPastLimit:
        return "physics.problems.kind.death_past_limit";
    case ProblemKind::NoMass:
        return "physics.problems.kind.no_mass";
    case ProblemKind::Needle:
        return "physics.problems.kind.needle";
    case ProblemKind::HingeFree:
        return "physics.problems.kind.hinge_free";
    case ProblemKind::NotFirstBody:
        return "physics.problems.kind.not_first_body";
    case ProblemKind::TwoHolders:
        return "physics.problems.kind.two_holders";
    case ProblemKind::NoSc2Material:
        return "physics.problems.kind.no_sc2_material";
    case ProblemKind::MixedDeathRig:
        return "physics.problems.kind.mixed_death_rig";
    case ProblemKind::LooseDynamic:
        return "physics.problems.kind.loose_dynamic";
    case ProblemKind::StartsInside:
        return "physics.problems.kind.starts_inside";
    case ProblemKind::CarriedUndone:
        return "physics.problems.kind.carried_undone";
    case ProblemKind::ChainBroken:
        return "physics.problems.kind.chain_broken";
    case ProblemKind::NotBaked:
        return "physics.problems.kind.not_baked";
    case ProblemKind::OutOfDate:
        return "physics.problems.kind.out_of_date";
    case ProblemKind::BakedEdited:
        return "physics.problems.kind.baked_edited";
    case ProblemKind::GlobalLoopNode:
        return "physics.problems.kind.global_loop_node";
    case ProblemKind::ConstraintNode:
        return "physics.problems.kind.constraint_node";
    case ProblemKind::StageNamesRig:
        return "physics.problems.kind.stage_names_rig";
    case ProblemKind::TargetSwitches:
        return "physics.problems.kind.target_switches";
    case ProblemKind::GoesToUnbaked:
        return "physics.problems.kind.goes_to_unbaked";
    case ProblemKind::NotSettled:
        return "physics.problems.kind.not_settled";
    case ProblemKind::ClothUnpinned:
        return "physics.problems.kind.cloth_unpinned";
    case ProblemKind::ClothOutOfReach:
        return "physics.problems.kind.cloth_out_of_reach";
    case ProblemKind::ColliderInCage:
        return "physics.problems.kind.collider_in_cage";
    case ProblemKind::ColliderShrinks:
        return "physics.problems.kind.collider_shrinks";
    case ProblemKind::ClothOverParticles:
        return "physics.problems.kind.cloth_over_particles";
    case ProblemKind::ClothPalette:
        return "physics.problems.kind.cloth_palette";
    case ProblemKind::ClothFitsWorse:
        return "physics.problems.kind.cloth_fits_worse";
    case ProblemKind::ClothBoneOutside:
        return "physics.problems.kind.cloth_bone_outside";
    case ProblemKind::ClothFloorSc2:
        return "physics.problems.kind.cloth_floor_sc2";
    case ProblemKind::FractureUnbaked:
        return "physics.problems.kind.fracture_unbaked";
    case ProblemKind::FractureMovingAtEnd:
        return "physics.problems.kind.fracture_moving_at_end";
    case ProblemKind::FractureTooManyBones:
        return "physics.problems.kind.fracture_too_many_bones";
    case ProblemKind::FractureWowLive:
        return "physics.problems.kind.fracture_wow_live";
    case ProblemKind::SoftAllOrNone:
        return "physics.problems.kind.soft_all_or_none";
    case ProblemKind::SoftReach:
        return "physics.problems.kind.soft_reach";
    case ProblemKind::SoftLanesProfile:
        return "physics.problems.kind.soft_lanes_profile";
    case ProblemKind::SoftClassicShares:
        return "physics.problems.kind.soft_classic_shares";
    case ProblemKind::SoftPalette:
        return "physics.problems.kind.soft_palette";
    case ProblemKind::SoftClassicGroups:
        return "physics.problems.kind.soft_classic_groups";
    case ProblemKind::SoftTooManyBones:
        return "physics.problems.kind.soft_too_many_bones";
    case ProblemKind::SoftFlat:
        return "physics.problems.kind.soft_flat";
    case ProblemKind::SoftThinPlace:
        return "physics.problems.kind.soft_thin_place";
    case ProblemKind::SoftWaveDetail:
        return "physics.problems.kind.soft_wave_detail";
    case ProblemKind::SoftUnbaked:
        return "physics.problems.kind.soft_unbaked";
    case ProblemKind::SoftKeysChanged:
        return "physics.problems.kind.soft_keys_changed";
    case ProblemKind::SoftFollows:
        return "physics.problems.kind.soft_follows";
    case ProblemKind::SoftPushLimited:
        return "physics.problems.kind.soft_push_limited";
    case ProblemKind::SoftMovingAtEnd:
        return "physics.problems.kind.soft_moving_at_end";
    case ProblemKind::SoftAndSpring:
        return "physics.problems.kind.soft_and_spring";
    case ProblemKind::SoftParentless:
        return "physics.problems.kind.soft_parentless";
    case ProblemKind::SoftContactNone:
        return "physics.problems.kind.soft_contact_none";
    case ProblemKind::SoftContactDetail:
        return "physics.problems.kind.soft_contact_detail";
    case ProblemKind::SoftPlaceShared:
        return "physics.problems.kind.soft_place_shared";
    case ProblemKind::SoftLumpOnBone:
        return "physics.problems.kind.soft_lump_on_bone";
    case ProblemKind::SoftBoneStaged:
        return "physics.problems.kind.soft_bone_staged";
    default:
        return nullptr;
    }
}

bool FixesTogether(ProblemFix fix) {
    // A cloth's fix acts on its own cloth, one row at a time.
    const bool cloth = fix == ProblemFix::PinTopRow || fix == ProblemFix::RaiseReach || fix == ProblemFix::RemakeAt256 ||
                       fix == ProblemFix::RemakeFewer || fix == ProblemFix::FullDetail ||
                       fix == ProblemFix::RemoveClothBone;
    // So does a soft body's.
    const bool soft = fix == ProblemFix::SoftRemake || fix == ProblemFix::SoftDetail ||
                      fix == ProblemFix::SoftRadius || fix == ProblemFix::SoftCopyAll || fix == ProblemFix::SoftLink ||
                      fix == ProblemFix::SoftSplit;
    return fix != ProblemFix::None && fix != ProblemFix::Join && !ClipFix(fix) && !cloth && !soft;
}

PhysicsProblem MergedProblem(std::span<const PhysicsProblem> rows) {
    PhysicsProblem merged;
    if (rows.empty())
        return merged;
    merged = rows.front();
    merged.picks = ProblemPicks(rows);
    return merged;
}

PhysicsEdit FixProblem(wem::Document& document, u32 model, const PhysicsProblem& problem) {
    if (model >= document.models.size())
        return {};
    std::vector<u32> ids;
    for (const PhysicsPick& pick : problem.picks)
        if (pick.kind == Kind::Body || pick.kind == Kind::Joint)
            ids.push_back(pick.id);
    switch (problem.fix) {
    case ProblemFix::Snap: {
        const wem::Model& owner = document.models[model];
        std::vector<wem::PhysicsJoint> joints;
        for (const u32 id : ids)
            if (const wem::PhysicsJoint* joint = owner.physics.joint(id)) {
                joints.push_back(*joint);
                SnapFrames(owner, joints.back(), true);
            }
        return SetRecords(document, model, {}, joints);
    }
    case ProblemFix::PivotOnChild:
        return ReframeJoints(document, model, ids, JointFrameOp::PivotOnChild);
    case ProblemFix::Balance:
        return BalanceMasses(document, model, ids);
    case ProblemFix::ClearOverlaps:
        return ClearOverlaps(document, model, ids);
    case ProblemFix::Join:
        return JoinSelected(document, model, problem.picks, PhysicsCreateForm{}, nullptr);
    case ProblemFix::LimitsFromAnimation: {
        const u32 death = DeathClip(document, model);
        if (death == wem::kInvalidIndex)
            return {};
        const u32 clips[] = {death};
        return LimitsFromAnimation(document, model, ids, clips, 10.0f * kRadians);
    }
    case ProblemFix::Fit:
        return FitShapes(document, model, ids);
    case ProblemFix::RangeNormal:
        return ApplyRangeTo(document, model, ids, RangePreset::Normal);
    case ProblemFix::Material:
        return SetBodiesMaterial(document, model, ids, 4);
    case ProblemFix::PinTopRow:
    case ProblemFix::RaiseReach:
    case ProblemFix::RemakeAt256:
    case ProblemFix::RemakeFewer:
    case ProblemFix::FullDetail:
    case ProblemFix::RemoveClothBone: {
        const wem::Cloth* found = document.models[model].physics.cloth(problem.cloth);
        if (found == nullptr)
            return {};
        const wem::Cloth cloth = *found;
        wem::ClothRecipe recipe = cloth.recipe.value_or(wem::ClothRecipe{});
        switch (problem.fix) {
        case ProblemFix::PinTopRow: {
            // Each island no pin holds, pinned along its top.
            wem::Model& owner = document.models[model];
            const wem::Mesh& mesh = owner.meshes[cloth.cage.mesh];
            const auto movable = mesh.attributes.get<u8>(wem::geom::names::kClothMovable, wem::geom::Domain::Vertex);
            const auto positions = mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
            std::vector<u32> top;
            for (const std::vector<u32>& island : CageIslands(mesh, cloth)) {
                if (!std::all_of(island.begin(), island.end(),
                                 [&](u32 v) { return v < movable.size() && movable[v] != 0; }))
                    continue;
                f32 high = -1e30f, low = 1e30f;
                for (const u32 v : island) {
                    high = std::max(high, positions[v].z);
                    low = std::min(low, positions[v].z);
                }
                for (const u32 v : island)
                    if (positions[v].z >= high - std::max((high - low) * 0.05f, 1e-4f))
                        top.push_back(v);
            }
            PhysicsState before = CapturePhysics(document, model, true);
            WritePins(owner, cloth.cage.mesh, top, false);
            return FinishPhysics(document, model, std::move(before));
        }
        case ProblemFix::RaiseReach:
            recipe.reach = std::min(recipe.reach * 2.0f, 0.5f);
            return RemadeCloth(document, model, cloth, recipe);
        case ProblemFix::RemakeAt256:
            recipe.particles = 256;
            if (recipe.cage == wem::ClothCageKind::AsModelled || recipe.cage == wem::ClothCageKind::Auto)
                recipe.cage = wem::ClothCageKind::Reduced;
            return RemadeCloth(document, model, cloth, recipe);
        case ProblemFix::RemakeFewer:
            recipe.particles = std::max<u32>(12, recipe.particles / 2);
            if (recipe.cage == wem::ClothCageKind::AsModelled)
                recipe.cage = wem::ClothCageKind::Reduced;
            return RemadeCloth(document, model, cloth, recipe);
        case ProblemFix::FullDetail:
        case ProblemFix::RemoveClothBone: {
            wem::Cloth changed = cloth;
            if (!changed.recipe)
                return {};
            if (problem.fix == ProblemFix::FullDetail)
                changed.recipe->bakeInto = wem::ClothBakeInto::FullDetail;
            else
                std::erase(changed.recipe->bones, problem.node);
            return SetCloth(document, model, changed);
        }
        default:
            return {};
        }
    }
    case ProblemFix::SoftRemake:
    case ProblemFix::SoftCopyAll:
    case ProblemFix::SoftDetail: {
        const wem::SoftBody* found = document.models[model].physics.softBody(problem.soft);
        if (found == nullptr)
            return {};
        wem::SoftBody settings = *found;
        if (problem.fix == ProblemFix::SoftDetail)
            settings.detail = problem.detail;
        if (problem.fix == ProblemFix::SoftCopyAll)
            settings.copyAll = true;
        return RemakeSoft(document, model, problem.profile, settings);
    }
    case ProblemFix::SoftRadius: {
        const wem::SoftBody* found = document.models[model].physics.softBody(problem.soft);
        const wem::SoftEffect* effect = found ? found->effect(problem.effect) : nullptr;
        if (effect == nullptr || !(problem.radius > 0.0f))
            return {};
        wem::SoftEffect value = *effect;
        value.place.radius = problem.radius;
        return SetSoftEffect(document, model, problem.soft, value);
    }
    case ProblemFix::SoftSplit:
        return SplitSoftRegion(document, model, problem.soft);
    case ProblemFix::None:
    case ProblemFix::Bake:
    case ProblemFix::Rebake:
    case ProblemFix::ClearClipKeys:
    case ProblemFix::PreheatUp:
    case ProblemFix::SoftLink:
        break;
    }
    return {};
}

AnimEdit FixClipProblem(wem::Document& document, u32 model, const PhysicsProblem& problem) {
    if (problem.clip >= document.clips.size())
        return {};
    const u32 clip = problem.clip;
    switch (problem.fix) {
    case ProblemFix::ClearClipKeys:
        return SpanEdit(document, model, {clip},
                        [&] { ClearSpans(document, model, clip, {SwitchRow::Kind::Rig, problem.rig}); });
    case ProblemFix::PreheatUp: {
        wem::ClipPhysics settings = document.clips[clip].physics.value_or(wem::ClipPhysics{});
        settings.preheat = static_cast<u8>(std::min<u32>(settings.preheat + 2u, 20u));
        return SetClipPhysics(document, model, clip, settings);
    }
    default:
        return {};
    }
}

} // namespace whiteout::flakes::edit

#include "edit/physics_problems.h"

#include "edit/physics_create.h"
#include "edit/physics_fit.h"
#include "edit/physics_tune.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <cctype>
#include <cmath>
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

bool TargetsSc2(const wem::Document& document) {
    return document.defaultProfile == wem::ProfileId::Sc2 ||
           std::find(document.profiles.begin(), document.profiles.end(), wem::ProfileId::Sc2) != document.profiles.end();
}

} // namespace

std::vector<PhysicsProblem> FindProblems(const wem::Document& document, u32 model) {
    std::vector<PhysicsProblem> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsSet& physics = owner.physics;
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

    // The joints.
    for (const wem::PhysicsJoint& joint : physics.joints) {
        const wem::PhysicsBody* a = physics.body(joint.bodyA);
        const wem::PhysicsBody* b = physics.body(joint.bodyB);
        if (a == nullptr || b == nullptr)
            continue;
        const std::string name = NameOf(owner, b->id);
        const std::vector<PhysicsPick> self{{Kind::Joint, joint.id}};
        const auto [degrees, units] = FramesDisagree(owner, joint);
        if (degrees > 0.5f || units > 1e-2f)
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
            if (a == nullptr || b == nullptr || a->node >= pose.frame.size() || b->node >= pose.frame.size())
                continue;
            const JointPose at = JointPoseOf(joint.frameA * pose.frame[a->node], joint.frameB * pose.frame[b->node]);
            if (PastLimits(joint, at, 1.0f * kRadians))
                add(wem::Severity::Warning, ProblemKind::DeathPastLimit, "physics.problem.death_past_limit",
                    NameOf(owner, b->id), {{Kind::Joint, joint.id}}, ProblemFix::LimitsFromAnimation);
        }
    }

    // The bodies.
    const bool sc2 = TargetsSc2(document);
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
    // joint joins that overlap at rest.
    for (const wem::PhysicsRig& rig : physics.rigs) {
        std::vector<const wem::PhysicsBody*> members;
        for (const u32 id : rig.bodies)
            if (const wem::PhysicsBody* body = physics.body(id); body != nullptr && !body->shapes.empty())
                members.push_back(body);
        if (members.size() < 2)
            continue;
        const auto root = std::min_element(members.begin(), members.end(), [&](auto* x, auto* y) {
            return DepthOf(owner.nodes, x->node) < DepthOf(owner.nodes, y->node);
        });
        for (const wem::PhysicsBody* body : members) {
            const bool joined = std::any_of(physics.joints.begin(), physics.joints.end(), [&](const wem::PhysicsJoint& j) {
                return j.bodyA == body->id || j.bodyB == body->id;
            });
            if (!joined && body != *root)
                add(wem::Severity::Warning, ProblemKind::Unjoined, "physics.problem.unjoined", NameOf(owner, body->id),
                    {{Kind::Body, body->id}}, ProblemFix::Join);
        }
        const f32 gap = 0.0f;
        for (usize i = 0; i < members.size(); ++i)
            for (usize j = i + 1; j < members.size(); ++j) {
                if (Joined(physics, members[i]->id, members[j]->id))
                    continue;
                const auto [xa, xb, xr] = Reach(owner, *members[i]);
                const auto [ya, yb, yr] = Reach(owner, *members[j]);
                const auto [p, q] = Closest(xa, xb, ya, yb);
                if ((p - q).length() - xr - yr < gap)
                    add(wem::Severity::Warning, ProblemKind::Overlap, "physics.problem.overlap",
                        NameOf(owner, members[i]->id) + ", " + NameOf(owner, members[j]->id),
                        {{Kind::Body, members[i]->id}, {Kind::Body, members[j]->id}}, ProblemFix::ClearOverlaps);
            }
    }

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
    default:
        return nullptr;
    }
}

bool FixesTogether(ProblemFix fix) {
    return fix != ProblemFix::None && fix != ProblemFix::Join;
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
    case ProblemFix::None:
        break;
    }
    return {};
}

} // namespace whiteout::flakes::edit

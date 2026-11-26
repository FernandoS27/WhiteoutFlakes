#include "edit/physics_test.h"

#include "edit/edit_units.h"
#include "edit/physics_fit.h"
#include "edit/physics_tune.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/physics/switches.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

std::vector<u8> ClothActiveAt(const wem::Document& document, u32 model, u32 clip, f32 seconds, wem::SwitchScope scope,
                              std::span<const ClothState> states, bool chained) {
    const wem::SwitchReader reader(document, model, clip, scope, chained);
    const std::vector<wem::Cloth>& cloths = document.models[model].physics.cloths;
    std::vector<u8> active;
    for (const ClothState& state : states) {
        u32 index = 0;
        while (index < cloths.size() && cloths[index].id != state.cloth)
            ++index;
        active.push_back(reader.clothActive(index, seconds) ? 1 : 0);
    }
    return active;
}

void PhysicsTestRun::Reset() {
    if (solver)
        solver->Clear();
    pose = {};
    time = 0.0f;
    seeded = false;
    blastAt.reset();
    world.clear();
    switches.clear();
    staged.clear();
    cloth.reset();
    clothBuilt = false;
    clothWorld = {};
    clothBlasts.clear();
    ++runs;
}

bool PhysicsTestRun::Step(const wem::Document& document, u32 model, const PhysicsTestOptions& test, f32 dt) {
    // The floor is the rigs' as they are built: another one starts again.
    if (solver && floor != test.floor)
        Reset();
    if (!solver)
        solver = std::make_unique<StagePhysics>();
    // The grid is the ground (§9), unless the test takes it away.
    floor = test.floor;
    solver->SetFloor(test.floor ? std::optional<f32>(0.0f) : std::nullopt);
    const wem::Model& owner = document.models[model];
    const wem::Animator animator(document, model);
    wem::Pose posed;
    // From a clip, it plays on: what follows the animation keeps animating.
    const wem::Mix mix = TestMix(document, model, test, time);
    animator.evaluate(mix, posed);
    // Which bodies move, by the rule every clip is baked by: a clip's own
    // switches and Ragdoll now keys, on top of what the Test lets go
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.2): every rig, each as the
    // animation has it, or StarCraft II's whole model. A loop's time wraps.
    const u32 playing = mix.plays.empty() ? wem::kInvalidIndex : mix.plays.front().clip;
    const f32 length = playing != wem::kInvalidIndex ? document.clips[playing].duration : 0.0f;
    const f32 at = mix.plays.empty()                              ? 0.0f
                   : mix.plays.front().loop && length > 0.0f ? std::fmod(mix.plays.front().seconds, length)
                                                                  : std::min(mix.plays.front().seconds, length);
    using Ragdolls = PhysicsTestOptions::Ragdolls;
    const wem::SwitchScope scope =
        test.ragdolls == Ragdolls::AsAnimated ? wem::SwitchScope::Clip : wem::SwitchScope::Test;
    std::vector<wem::BodySwitch> next;
    wem::SwitchReader(document, model, playing, scope, false, test.ragdolls == Ragdolls::WholeModel)
        .read(at, switches, next);
    switches = next;
    // Constrained before the bodies step and again after it, as a bake's run
    // is: a constraint reads the bodies where the simulation has them.
    wem::SimulatedStages around(document, model, staged);
    std::vector<u8> simulated(owner.nodes.size(), 0);
    std::vector<u8> wrote(owner.nodes.size(), 0);
    for (usize b = 0; b < owner.physics.bodies.size() && b < switches.size(); ++b) {
        const u32 node = owner.physics.bodies[b].node;
        if (node < wrote.size() && switches[b].active) {
            wrote[node] = 1;
            simulated[node] = simulated[node] | static_cast<u8>(switches[b].dynamic() ? 1 : 0);
        }
    }
    const f32 began = time;
    around.before(animator, mix, began, posed, simulated);
    const f32 gravity = wem::DefaultGravity(wem::GameOf(document.defaultProfile));
    const f32 step = TestStep(dt, test);
    time += step;
    // The run's first step builds the rigs where the pose stands: dropped and
    // tilted, once.
    if (!seeded) {
        const auto [tiltX, tiltY] = TestTilt(test, runs);
        DropAndTilt(posed.frame, EditSize(document, test.drop), tiltX, tiltY);
        bounds = BoundsOf(owner, posed.frame);
        seeded = true;
    }
    // The world pushes on its channels: the wind, and a blast while it lasts.
    world = WorldForcesAt(test, OneG(document), time, bounds, blastAt);
    solver->SetWorldForces(world);
    const std::vector<Matrix44f> animated = posed.frame;
    // Every rig that starts at all, and the bodies no rig holds as one more.
    wem::PhysicsRig loose;
    for (const wem::PhysicsBody& body : owner.physics.bodies) {
        const bool held = std::any_of(owner.physics.rigs.begin(), owner.physics.rigs.end(), [&](const wem::PhysicsRig& rig) {
            return std::find(rig.bodies.begin(), rig.bodies.end(), body.id) != rig.bodies.end();
        });
        if (!held)
            loose.bodies.push_back(body.id);
    }
    bool stepped = false;
    for (const wem::PhysicsRig& rig : owner.physics.rigs)
        if (rig.start != wem::RigStart::Never)
            stepped |= solver->StepPreview(document, model, rig.id, rig, gravity, posed, step, switches);
    if (!loose.bodies.empty())
        stepped |= solver->StepPreview(document, model, 0, loose, gravity, posed, step, switches);
    const bool cloths = !owner.physics.cloths.empty();
    if (!stepped && !cloths)
        return false;
    // What the bodies do not drive follows what they do; a force field, its
    // bone's animation.
    if (stepped) {
        animator.compose(posed);
        KeepFieldsAnimated(owner, animated, posed.frame);
        around.after(animator, mix, began, posed, wrote);
    }
    // The cloths after the bodies, on the pose they wrote back, so a cape
    // follows its ragdoll down (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9.1).
    if (cloths) {
        if (!clothBuilt) {
            cloth = std::make_unique<ClothHost>();
            cloth->Build(document, model);
            clothBuilt = true;
        }
        clothWorld = ClothWorldAt(test, OneG(document), time, step, bounds, blastAt);
        clothBlasts.insert(clothBlasts.end(), clothWorld.blasts.begin(), clothWorld.blasts.end());
        cloth->Step(posed.frame, step, clothWorld);
        clothActive = ClothActiveAt(document, model, playing, at, scope, cloth->States());
    }
    pose.skin = std::move(posed.skinning);
    pose.frame = std::move(posed.frame);
    return true;
}

namespace {

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// A body's first shape posed as a segment and a radius bounding it.
std::tuple<Vector3f, Vector3f, f32> PosedReach(const wem::PhysicsBody& body, const Matrix44f& frame) {
    const wem::PhysicsShape& shape = body.shapes.front();
    const f32 scale = fit::ScaleOf(frame);
    if (shape.kind == wem::PhysicsShapeKind::Capsule) {
        const auto [a, b] = wem::CapsuleEnds(shape);
        return {fit::Through(frame, a), fit::Through(frame, b), shape.radius * scale};
    }
    const Vector3f middle = OriginOf(shape.transform * frame);
    const bool round = shape.kind == wem::PhysicsShapeKind::Sphere || shape.kind == wem::PhysicsShapeKind::Cylinder;
    return {middle, middle, (round ? shape.radius : fit::ShapeFrame(shape).second.length()) * scale};
}

} // namespace

TestMeasure MeasureTest(const wem::Document& document, u32 model, const PhysicsTestOptions& test, f32 seconds,
                        std::span<const f32> at, std::vector<NodePose>* poses) {
    TestMeasure out;
    out.solver = StagePhysics::Available();
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsSet& physics = owner.physics;
    seconds = std::clamp(seconds, 0.0f, 30.0f);
    {
        // The figure's height: the nodes that carry bodies, at rest.
        PoseTime rest;
        rest.globals = false;
        const NodePose at = PoseNodes(document, model, rest);
        const TestBounds box = BoundsOf(owner, at.frame);
        out.height = (std::max)(box.upper.z - box.lower.z, 1e-3f);
    }
    PhysicsTestOptions options = test;
    options.speed = 1.0f;
    constexpr f32 kStep = 1.0f / 60.0f;
    const u32 steps = static_cast<u32>(std::lround(seconds * 60.0f));
    PhysicsTestRun run;
    // The rest, for a time before anything moved.
    PoseTime restTime;
    restTime.globals = false;
    const auto keep = [&](f32 now) {
        while (poses && poses->size() < at.size() && now + 1e-4f >= at[poses->size()])
            poses->push_back(run.pose.frame.empty() ? PoseNodes(document, model, restTime) : run.pose);
    };
    // Each joint's anchor on B where A's stood in the first pose, B's frame,
    // as physics_ragdoll_test's Drop holds it: the first step takes no time,
    // so the anchors are where the rigs were built, before anything moved.
    std::vector<Vector3f> anchorB(physics.joints.size(), Vector3f{0, 0, 0});
    std::vector<u8> anchored(physics.joints.size(), 0);
    f32 quietSince = 0.0f;
    std::vector<Vector3f> previous;
    for (u32 i = 0; i <= steps; ++i) {
        const bool stepped = run.Step(document, model, options, i == 0 ? 0.0f : kStep);
        keep(run.time);
        if (!stepped)
            continue;
        out.moved = true;
        out.seconds = run.time;
        const std::vector<Matrix44f>& frames = run.pose.frame;
        // Motion: the most any body's node moved this step.
        f32 motion = 0.0f;
        std::vector<Vector3f> now;
        for (const wem::PhysicsBody& body : physics.bodies) {
            const Vector3f p = body.node < frames.size() ? OriginOf(frames[body.node]) : Vector3f{0, 0, 0};
            out.finite = out.finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
            now.push_back(p);
        }
        for (usize k = 0; k < now.size() && k < previous.size(); ++k)
            motion = (std::max)(motion, (now[k] - previous[k]).length());
        previous = now;
        // Settled: under 0.2% of the height a second, held for a second.
        if (motion * 60.0f > 0.002f * out.height)
            quietSince = run.time;
        if (!out.settledAt && run.time - quietSince >= 1.0f)
            out.settledAt = quietSince;
        // The joints: their gap, and how far past their limits.
        out.restGap = 0.0f;
        for (usize j = 0; j < physics.joints.size(); ++j) {
            const wem::PhysicsJoint& joint = physics.joints[j];
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            if (!a || !b || a->node >= frames.size() || b->node >= frames.size())
                continue;
            const Matrix44f inA = joint.frameA * frames[a->node];
            const Matrix44f inB = joint.frameB * frames[b->node];
            const Vector3f anchor = OriginOf(inA);
            if (!anchored[j]) {
                anchorB[j] = OriginOf(Matrix44f::translation(anchor) * Matrix44f::inverse(frames[b->node]));
                anchored[j] = 1;
            }
            const f32 gap = (anchor - OriginOf(Matrix44f::translation(anchorB[j]) * frames[b->node])).length() /
                            out.height;
            if (gap > out.worstGap) {
                out.worstGap = gap;
                out.worstGapJoint = joint.id;
            }
            out.restGap = (std::max)(out.restGap, gap);
            const f32 excess = LimitExcess(joint, JointPoseOf(inA, inB));
            if (excess > out.worstExcess) {
                out.worstExcess = excess;
                out.worstExcessJoint = joint.id;
            }
        }
    }
    // Times past the run's end hold where it ended.
    keep(1e30f);
    if (!out.moved)
        return out;
    const std::vector<Matrix44f>& frames = run.pose.frame;
    // Where the run left them: below the floor, and unjoined pairs that meet.
    for (const wem::PhysicsBody& body : physics.bodies)
        if (test.floor && body.node < frames.size() && OriginOf(frames[body.node]).z < -0.01f * out.height)
            out.belowFloor.push_back(body.id);
    for (usize i = 0; i < physics.bodies.size(); ++i)
        for (usize k = i + 1; k < physics.bodies.size(); ++k) {
            const wem::PhysicsBody& x = physics.bodies[i];
            const wem::PhysicsBody& y = physics.bodies[k];
            if (x.shapes.empty() || y.shapes.empty() || x.node >= frames.size() || y.node >= frames.size() ||
                fit::Joined(physics, x.id, y.id))
                continue;
            const auto [xa, xb, xr] = PosedReach(x, frames[x.node]);
            const auto [ya, yb, yr] = PosedReach(y, frames[y.node]);
            const auto [p, q] = fit::Closest(xa, xb, ya, yb);
            if ((p - q).length() < xr + yr - 0.005f * out.height)
                out.overlaps.emplace_back(x.id, y.id);
        }
    // A cloth's stretch: each particle against its nearest one at rest.
    if (run.cloth)
        for (const ClothState& state : run.cloth->States())
            for (usize i = 0; i < state.rest.size() && i < state.frames.size(); ++i) {
                usize nearest = i;
                f32 best = 1e30f;
                for (usize k = 0; k < state.rest.size(); ++k)
                    if (k != i && (state.rest[k] - state.rest[i]).length() < best) {
                        best = (state.rest[k] - state.rest[i]).length();
                        nearest = k;
                    }
                if (nearest == i || best <= 1e-6f || nearest >= state.frames.size())
                    continue;
                const f32 live = (OriginOf(state.frames[nearest]) - OriginOf(state.frames[i])).length();
                out.clothStretch = (std::max)(out.clothStretch, live / best);
            }
    return out;
}

} // namespace whiteout::flakes::edit

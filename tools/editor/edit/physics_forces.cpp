#include "edit/physics_forces.h"

#include "edit/node_edits.h"
#include "edit/physics_fit.h"
#include "export/cloth_host.h"
#include "export/pose_stage_physics.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/physics/soft_run.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265f;
/// What a new cone opens to, from its axis.
constexpr f32 kConeOpening = kPi / 6.0f;

} // namespace

f32 OneG(const wem::Document& document) {
    return wem::DefaultGravity(wem::GameOf(document.defaultProfile));
}

f32 ConeAngle(const wem::ForceFieldPayload& field) {
    return std::acos(std::clamp(field.height, -1.0f, 1.0f));
}

void SetConeAngle(wem::ForceFieldPayload& field, f32 radians) {
    field.height = std::cos(std::clamp(radians, 0.0f, kPi));
}

void SetForceVolume(wem::ForceFieldPayload& field, wem::ForceVolume volume) {
    constexpr f32 kMaxUnit = 0.01f; // a game unit is 100 of Max's
    const bool was = field.volume == wem::ForceVolume::Cone, now = volume == wem::ForceVolume::Cone;
    if (was != now) {
        const f32 spinner = was ? ConeAngle(field) * 180.0f / kPi : field.height * 2.0f / kMaxUnit;
        if (now)
            SetConeAngle(field, std::min(spinner, 180.0f) * kPi / 180.0f);
        else
            field.height = spinner * kMaxUnit * 0.5f;
    }
    field.volume = volume;
}

wem::ForceFieldPayload NewForceField(wem::ForceKind kind, wem::ForceVolume volume, f32 strength, f32 size) {
    wem::ForceFieldPayload field;
    field.kind = kind;
    field.volume = volume;
    // A push that fades to its edge is what most shipped radial fields do.
    field.falloff = kind == wem::ForceKind::Radial;
    field.channels = 0x1u;
    field.strength = strength;
    field.width = size;
    field.height = size;
    field.length = size;
    if (volume == wem::ForceVolume::Cone)
        SetConeAngle(field, kConeOpening);
    return field;
}

std::span<const PhysicsStep> StepsOf(wem::ForceVolume volume) {
    switch (volume) {
    case wem::ForceVolume::Cylinder:
        return StepsOf(wem::PhysicsShapeKind::Cylinder);
    case wem::ForceVolume::Box:
        return StepsOf(wem::PhysicsShapeKind::Box);
    default:
        return StepsOf(wem::PhysicsShapeKind::Sphere);
    }
}

std::optional<wem::ForceFieldPayload> ForceFromSteps(const wem::NodeTree& tree, u32 bone,
                                                     wem::ForceFieldPayload field, const PhysicsSteps& steps) {
    switch (field.volume) {
    case wem::ForceVolume::Cylinder: {
        // A cylinder field reaches its height either way of its middle.
        const std::optional<wem::PhysicsShape> shape =
            ShapeFromSteps(tree, bone, wem::PhysicsShapeKind::Cylinder, steps);
        if (!shape)
            return std::nullopt;
        field.transform = shape->transform;
        field.width = shape->radius;
        field.height = shape->length * 0.5f;
        return field;
    }
    case wem::ForceVolume::Box: {
        // Across X its whole width, along Y and up Z half of each.
        const std::optional<wem::PhysicsShape> shape = ShapeFromSteps(tree, bone, wem::PhysicsShapeKind::Box, steps);
        if (!shape)
            return std::nullopt;
        field.transform = shape->transform;
        field.width = shape->halfExtents.x * 2.0f;
        field.length = shape->halfExtents.y;
        field.height = shape->halfExtents.z;
        return field;
    }
    default: {
        const std::optional<wem::PhysicsShape> shape = ShapeFromSteps(tree, bone, wem::PhysicsShapeKind::Sphere, steps);
        if (!shape)
            return std::nullopt;
        const Vector3f n = steps.normal.length() > 1e-6f ? steps.normal.normalized() : Vector3f{0, 0, 1};
        field.transform = fit::FrameAlong(steps.points[0], n) * wem::AffineInverse(fit::NodeFrame(tree, bone));
        field.width = shape->radius;
        if (field.volume != wem::ForceVolume::Cone)
            field.height = shape->radius;
        return field;
    }
    }
}

NodeAddEdit AddForceField(wem::Document& document, u32 model, u32 bone, const wem::ForceFieldPayload& field,
                          u32* made) {
    if (model >= document.models.size())
        return {};
    wem::NodeTree& tree = document.models[model].nodes;
    // Drawn in the bone's frame, made a node of its own at the root standing
    // where it was drawn: it stays there whatever the bone does, and moves
    // only as its own node is keyed. Its frame is stated in the node's, which
    // a pivot rig does not stand where it is placed.
    const Matrix44f world = field.transform * fit::NodeFrame(tree, fit::Live(tree, bone) ? bone : wem::kInvalidNode);
    wem::Node node;
    // A stem's trailing digits are its counter: "Force" starts at Force01.
    node.name = UniqueNodeName(tree, "Force");
    node.kind = wem::NodeKind::ForceField;
    node.parent = wem::kInvalidNode;
    node.local = wem::FromMatrix(world);
    node.payload = field;
    NodeAddEdit edit = AddNode(tree, std::move(node));
    if (!edit.empty()) {
        auto& placed = std::get<wem::ForceFieldPayload>(tree.nodes[edit.node].payload);
        placed.transform = world * wem::AffineInverse(RestFrame(tree, edit.node));
        edit.value.payload = placed;
    }
    if (made != nullptr)
        *made = edit.node;
    return edit;
}

PhysicsEdit SetForceFields(wem::Document& document, u32 model, std::span<const ForceState> fields) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::NodeTree& tree = document.models[model].nodes;
    for (const ForceState& state : fields)
        if (state.node < tree.size() && tree.nodes[state.node].kind == wem::NodeKind::ForceField)
            tree.nodes[state.node].payload = state.field;
    return FinishPhysics(document, model, std::move(before));
}

Matrix44f ForceFrame(const wem::Model& model, u32 node, std::span<const Matrix44f> frames) {
    const wem::ForceFieldPayload* field = ForceFieldOf(model, node);
    const Matrix44f at = node < frames.size() ? frames[node] : RestFrame(model.nodes, node);
    return field != nullptr ? field->transform * at : at;
}

void RecordedStepPose(const wem::Document& document, u32 model, const wem::Animator& animator, const wem::BakeRun& run,
                      u32 step, wem::Pose& pose) {
    wem::Mix mix;
    const f32 local = step < run.localTimes.size() ? run.localTimes[step] : 0.0f;
    // In a switch's blend, the clip switched from under it, as the run felt it:
    // else the body leaps to the new clip while what hangs from it still swings
    // where the old one left it.
    const wem::BakeRun::Blend* blend = run.blendAt(step);
    mix.plays.push_back(wem::Play{run.clipAt(step), local, blend != nullptr ? blend->weight : 1.0f, false});
    if (blend != nullptr)
        mix.plays.push_back(wem::Play{blend->clip, blend->time, 1.0f, false});
    mix.globals = false;
    animator.evaluate(mix, pose);
    wem::StageRunner(document, model).constrain(animator, mix, pose);
    const std::vector<Matrix44f> animated = pose.frame;
    // A bone a soft body's bake keyed in place plays its source here, as the
    // nodes below play the run and not their baked keys: the soft pass over
    // the recording departs from that (soft design §10).
    if (wem::SoftSourceLocals(document, animator, run.clipAt(step), local, pose))
        animator.compose(pose);
    wem::RecordedPose(document, run, step, pose);
    KeepFieldsAnimated(document.models[model], animated, pose.frame);
}

void KeepFieldsAnimated(const wem::Model& model, std::span<const Matrix44f> animated, std::span<Matrix44f> frames) {
    for (const u32 node : ForceFieldsOf(model))
        if (node < animated.size() && node < frames.size())
            frames[node] = animated[node];
}

std::vector<u32> BodiesPushedBy(const wem::Model& model, const wem::ForceFieldPayload& field) {
    std::vector<u32> out;
    if (!field.affectsBodies || field.scope != 0 || !PushesBodies(field.kind, field.volume))
        return out;
    for (const wem::PhysicsBody& body : model.physics.bodies)
        if ((body.forceChannels & field.channels) != 0)
            out.push_back(body.id);
    return out;
}

std::vector<u32> FieldsPushing(const wem::Model& model, const wem::PhysicsBody& body) {
    std::vector<u32> out;
    for (const u32 node : ForceFieldsOf(model)) {
        const wem::ForceFieldPayload& field = *ForceFieldOf(model, node);
        if (field.affectsBodies && field.scope == 0 && PushesBodies(field.kind, field.volume) &&
            (body.forceChannels & field.channels) != 0)
            out.push_back(node);
    }
    return out;
}

TestBounds BoundsOf(const wem::Model& model, std::span<const Matrix44f> frames) {
    std::vector<u8> carries(frames.size(), model.physics.bodies.empty() ? 1 : 0);
    for (const wem::PhysicsBody& body : model.physics.bodies)
        if (body.node < carries.size())
            carries[body.node] = 1;
    TestBounds out;
    bool any = false;
    for (std::size_t n = 0; n < frames.size(); ++n) {
        if (carries[n] == 0)
            continue;
        const Vector3f at = fit::Origin(frames[n]);
        out.lower = any ? Vector3f{std::min(out.lower.x, at.x), std::min(out.lower.y, at.y), std::min(out.lower.z, at.z)}
                        : at;
        out.upper = any ? Vector3f{std::max(out.upper.x, at.x), std::max(out.upper.y, at.y), std::max(out.upper.z, at.z)}
                        : at;
        any = true;
    }
    return out;
}

std::vector<WorldForce> WorldForcesAt(const PhysicsTestOptions& test, f32 oneG, f32 time, const TestBounds& model,
                                      std::optional<f32> blastAt) {
    // The law is the bake's too (`WindForce`, `BlastForce`), so the Test
    // pushes as a baked clip was pushed.
    std::vector<WorldForce> out;
    const Vector3f size = model.upper - model.lower;
    const f32 height = std::max({size.z, size.x * 0.5f, size.y * 0.5f, 1e-3f});
    const Vector3f middle = (model.lower + model.upper) * 0.5f;
    const auto channel = [](u32 world) { return 1u << (kFirstWorldChannel + std::min(world, kWorldChannels - 1)); };
    if (test.wind)
        out.push_back(WindForce(oneG * test.windStrength, test.windHeading, test.windRise, test.gusts, test.gustSpeed,
                                time, channel(test.windChannel), model.lower, model.upper));
    const bool atStart = test.blastAtStart && time < kBlastSeconds;
    const bool asked = blastAt && time >= *blastAt && time < *blastAt + kBlastSeconds;
    if (atStart || asked)
        out.push_back(BlastForce(oneG * test.blastStrength, std::max(test.blastRadius, 0.01f) * height,
                                 Vector3f{middle.x, middle.y, model.lower.z + test.blastHeight * height},
                                 channel(test.blastChannel)));
    return out;
}

ClothWorld ClothWorldAt(const PhysicsTestOptions& test, f32 oneG, f32 time, f32 dt, const TestBounds& model,
                        std::optional<f32> blastAt) {
    ClothWorld world;
    if (test.floor)
        world.floor = 0.0f;
    if (test.wind)
        world.wind = ClothWindAt(test.windStrength, test.windHeading, test.windRise, test.gusts, test.gustSpeed, time,
                                 oneG);
    const Vector3f size = model.upper - model.lower;
    const f32 height = std::max({size.z, size.x * 0.5f, size.y * 0.5f, 1e-3f});
    const Vector3f middle = (model.lower + model.upper) * 0.5f;
    const auto startsNow = [&](f32 start) { return time - dt <= start && start < time; };
    if ((test.blastAtStart && startsNow(0.0f)) || (blastAt && startsNow(*blastAt)))
        world.blasts.push_back({Vector3f{middle.x, middle.y, model.lower.z + test.blastHeight * height},
                                std::max(test.blastRadius, 0.01f) * height,
                                oneG * test.blastStrength * kBlastSeconds});
    return world;
}

void ScaleForce(wem::ForceFieldPayload& field, const Vector3f& scale) {
    const auto positive = [](f32 s) { return std::max(std::abs(s), 1e-3f); };
    switch (field.volume) {
    case wem::ForceVolume::Box:
        field.width *= positive(scale.x);
        field.length *= positive(scale.y);
        field.height *= positive(scale.z);
        break;
    case wem::ForceVolume::Cylinder:
        field.width *= positive((scale.x + scale.y) * 0.5f);
        field.height *= positive(scale.z);
        break;
    default: {
        // The axis moved the most: a round volume has one reach.
        f32 most = scale.x;
        for (const f32 s : {scale.y, scale.z})
            if (std::abs(s - 1.0f) > std::abs(most - 1.0f))
                most = s;
        field.width *= positive(most);
        if (field.volume != wem::ForceVolume::Cone)
            field.height *= positive(most);
        break;
    }
    }
}

} // namespace whiteout::flakes::edit

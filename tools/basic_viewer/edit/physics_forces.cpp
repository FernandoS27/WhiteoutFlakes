#include "edit/physics_forces.h"

#include "edit/node_edits.h"
#include "edit/physics_fit.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/physics/references.h>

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

wem::ForceFieldPayload NewForceField(wem::ForceKind kind, wem::ForceVolume volume, f32 strength) {
    wem::ForceFieldPayload field;
    field.kind = kind;
    field.volume = volume;
    // A push that fades to its edge is what most shipped radial fields do.
    field.falloff = kind == wem::ForceKind::Radial;
    field.channels = 0x1u;
    field.strength = strength;
    field.width = 1.0f;
    field.height = 1.0f;
    field.length = 1.0f;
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
    const u32 parent = fit::Live(tree, bone) ? bone : wem::kInvalidNode;
    // Drawn in the bone's frame; stated in the new node's own, which a pivot
    // rig does not stand where its parent does.
    const Matrix44f world = field.transform * fit::NodeFrame(tree, parent);
    wem::Node node;
    // A stem's trailing digits are its counter: "Force" starts at Force01.
    node.name = UniqueNodeName(tree, "Force");
    node.kind = wem::NodeKind::ForceField;
    node.parent = parent;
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
    std::vector<WorldForce> out;
    const Vector3f size = model.upper - model.lower;
    const f32 height = std::max({size.z, size.x * 0.5f, size.y * 0.5f, 1e-3f});
    const Vector3f middle = (model.lower + model.upper) * 0.5f;
    const auto channel = [](u32 world) { return 1u << (kFirstWorldChannel + std::min(world, kWorldChannels - 1)); };
    if (test.wind) {
        // Gusts: a few slow waves, never the same twice in a run, and the
        // heading swaying with them.
        const f32 f = 2.0f * kPi * std::max(test.gustSpeed, 0.0f) * time;
        const f32 gust = test.gusts * (0.55f * std::sin(f) + 0.3f * std::sin(f * 2.17f + 1.3f) +
                                       0.15f * std::sin(f * 4.03f + 2.1f));
        const f32 heading = (test.windHeading + test.gusts * 15.0f * std::sin(f * 0.71f + 0.4f)) * kPi / 180.0f;
        const f32 rise = test.windRise * kPi / 180.0f;
        const Vector3f along{std::cos(rise) * std::cos(heading), std::cos(rise) * std::sin(heading), std::sin(rise)};
        WorldForce wind;
        wind.field = NewForceField(wem::ForceKind::Directional, wem::ForceVolume::Sphere,
                                   oneG * test.windStrength * std::max(1.0f + gust, 0.0f));
        wind.field.unbounded = true;
        // Everywhere: past any body's reach.
        wind.field.width = 1.0e6f;
        wind.field.channels = channel(test.windChannel);
        // Drawn upwind of the model, blowing at it: through it, the mesh
        // would hide it.
        wind.frame = fit::FrameAlong(middle - along * (size.length() * 0.6f), along);
        out.push_back(wind);
    }
    const bool atStart = test.blastAtStart && time < kBlastSeconds;
    const bool asked = blastAt && time >= *blastAt && time < *blastAt + kBlastSeconds;
    if (atStart || asked) {
        WorldForce blast;
        blast.field = NewForceField(wem::ForceKind::Radial, wem::ForceVolume::Sphere, oneG * test.blastStrength);
        blast.field.falloff = true;
        blast.field.width = std::max(test.blastRadius, 0.01f) * height;
        blast.field.channels = channel(test.blastChannel);
        blast.frame = Matrix44f::identity();
        blast.frame.data[3][0] = middle.x;
        blast.frame.data[3][1] = middle.y;
        blast.frame.data[3][2] = model.lower.z + test.blastHeight * height;
        out.push_back(blast);
    }
    return out;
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

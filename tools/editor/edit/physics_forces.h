#pragma once

// ============================================================================
// Forces (EDIT_MODE_PHYSICS_REDESIGN.md §25): a model's force fields, which
// are `ForceField` nodes under its bones, and the channels its bodies take
// them on.
//
// A field is made as a node (one `NodeAddEdit`) and drawn by steps as a body
// is; its payload -- kind, volume, sizes, strength, channels and its own frame
// -- is changed through a `PhysicsEdit`, which keeps every field's payload
// beside the records, so a field's edit and a body's undo alike.
//
// Device-free, as physics_create.h is.
// ============================================================================

#include "edit/force_values.h"
#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/fields.h>

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::models::wem {
class Animator;
struct BakeRun;
} // namespace whiteout::models::wem

namespace whiteout::flakes {
struct ClothWorld;  // export/cloth_host.h
struct WorldForce;  // export/pose_stage_physics.h
} // namespace whiteout::flakes

namespace whiteout::flakes::edit {

struct NodeAddEdit;

/// The Create tab's kinds and volumes, in its order.
inline constexpr std::array<wem::ForceKind, 4> kCreateForceKinds = {
    wem::ForceKind::Directional, wem::ForceKind::Radial, wem::ForceKind::Drag, wem::ForceKind::Vortex};
inline constexpr std::array<wem::ForceVolume, 5> kCreateForceVolumes = {
    wem::ForceVolume::Sphere, wem::ForceVolume::Hemisphere, wem::ForceVolume::Cone, wem::ForceVolume::Cylinder,
    wem::ForceVolume::Box};

/// Whether @p kind pushes bodies at all: StarCraft II's drag and vortex move
/// particles alone, but in a box a vortex pushes as a radial field (§25.1).
inline bool PushesBodies(wem::ForceKind kind, wem::ForceVolume volume) {
    return kind == wem::ForceKind::Directional || kind == wem::ForceKind::Radial ||
           (kind == wem::ForceKind::Vortex && volume == wem::ForceVolume::Box);
}

/// The field on node @p node, or null when it is none.
inline const wem::ForceFieldPayload* ForceFieldOf(const wem::Model& model, u32 node) {
    if (node >= model.nodes.size() || model.nodes.nodes[node].removed ||
        model.nodes.nodes[node].kind != wem::NodeKind::ForceField)
        return nullptr;
    return std::get_if<wem::ForceFieldPayload>(&model.nodes.nodes[node].payload);
}

/// Every force field of @p model, by node, in the tree's order.
inline std::vector<u32> ForceFieldsOf(const wem::Model& model) {
    std::vector<u32> out;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (ForceFieldOf(model, n) != nullptr)
            out.push_back(n);
    return out;
}

/// One g on @p document's game: what a new field pushes with, and what the
/// inspector reads a strength against.
f32 OneG(const wem::Document& document);

/// The field @p kind and @p volume start as, pushing with @p strength on Local 1.
/// @p size is its width, height and length: a Warcraft III unit in the
/// document's (`EditSize`).
wem::ForceFieldPayload NewForceField(wem::ForceKind kind, wem::ForceVolume volume, f32 strength, f32 size = 1.0f);

/// What a field of @p volume is drawn by (§25.3): a sphere, a hemisphere or a
/// cone by its middle and reach, a cylinder and a box as the bodies' are.
std::span<const PhysicsStep> StepsOf(wem::ForceVolume volume);

/// @p field drawn by @p steps on @p bone: its frame in the bone's, +Z along the
/// drag plane's normal, and its sizes. Empty when @p steps is short.
std::optional<wem::ForceFieldPayload> ForceFromSteps(const wem::NodeTree& tree, u32 bone,
                                                     wem::ForceFieldPayload field, const PhysicsSteps& steps);

/// @p field, its frame in @p bone's (`kInvalidNode`: the model's), added as a
/// node of its own at the model's root, standing where it was drawn and tied
/// to no bone, named `Force01` and on. @p made receives its node.
NodeAddEdit AddForceField(wem::Document& document, u32 model, u32 bone, const wem::ForceFieldPayload& field,
                          u32* made);

/// @p fields' payloads put in place by node, as one entry.
PhysicsEdit SetForceFields(wem::Document& document, u32 model, std::span<const ForceState> fields);

/// Field @p node's frame, model space, its node standing at @p frames (at
/// rest where @p frames stops short).
Matrix44f ForceFrame(const wem::Model& model, u32 node, std::span<const Matrix44f> frames);

/// Each field's node in @p frames put back where @p animated has it: a field
/// rides its bone's animation, never the bodies it pushes, however the
/// physics composed the pose after.
void KeepFieldsAnimated(const wem::Model& model, std::span<const Matrix44f> animated, std::span<Matrix44f> frames);

/// @p run's @p step as Simulate plays it: the clip that step played, blended
/// from the one before through a switch as the run was, constrained, the
/// recorded nodes laid over it, the fields left animated. A
/// bone a soft body's bake keyed in place plays what that bake replaced.
void RecordedStepPose(const wem::Document& document, u32 model, const wem::Animator& animator, const wem::BakeRun& run,
                      u32 step, wem::Pose& pose);

/// The bodies @p field reaches: those sharing one of its channels, when it
/// pushes bodies at all.
std::vector<u32> BodiesPushedBy(const wem::Model& model, const wem::ForceFieldPayload& field);
/// The fields that reach @p body, by node.
std::vector<u32> FieldsPushing(const wem::Model& model, const wem::PhysicsBody& body);

// ---- The world's forces, the Test's (§25.4) --------------------------------------

/// Where a Test's model stands when its run starts: what the blast is placed
/// and sized by, and where the wind is drawn.
struct TestBounds {
    Vector3f lower{0, 0, 0};
    Vector3f upper{0, 0, 0};
};
/// Round the nodes of @p model that carry bodies, standing at @p frames; round
/// every node when none does. A camera or an attachment far off is no part
/// of what the world pushes.
TestBounds BoundsOf(const wem::Model& model, std::span<const Matrix44f> frames);

/// The Test's world as the cloths feel it over the step of @p dt ending at
/// @p time (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9.1): the floor, the wind as
/// the air's velocity -- a push of a g is about five seconds of it -- and a
/// blast once, at the step it starts, as the kick its tenth of a second gives.
ClothWorld ClothWorldAt(const PhysicsTestOptions& test, f32 oneG, f32 time, f32 dt, const TestBounds& model,
                        std::optional<f32> blastAt);

/// The Test's world forces @p time seconds into its run: the wind, gusting,
/// and the blast while it lasts -- from the run's start with *At every start*,
/// or from @p blastAt. Strengths in g of @p oneG.
std::vector<WorldForce> WorldForcesAt(const PhysicsTestOptions& test, f32 oneG, f32 time, const TestBounds& model,
                                      std::optional<f32> blastAt);

/// The gizmo's scale on a field's sizes, never on its frame, as `ScaleShape`
/// sizes a shape: a round volume's reach by the axis farthest from 1, a
/// cylinder's reach across and its height along, a box's three. A cone keeps
/// its angle.
void ScaleForce(wem::ForceFieldPayload& field, const Vector3f& scale);

} // namespace whiteout::flakes::edit

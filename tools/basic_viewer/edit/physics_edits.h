#pragma once

// ============================================================================
// The Physics workspace's edits (WEM_PHYSICS_DESIGN.md §9): bodies, joints,
// cloth colliders, cloths and rigs added, fitted, mirrored, changed and
// removed, each one journal entry and its exact inverse.
//
// An entry holds the whole `PhysicsSet`, the channel table and the stages,
// which name its records; a pin stroke adds the `cloth.movable` layer of each
// mesh a cage lives in, and *Make cloth* the meshes whole.
//
// Device-free and UI-free, as pose_stage_edits.h is.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One mesh's `cloth.movable` layer, absent when the mesh has none.
struct MovableLayer {
    u32 mesh = wem::kInvalidIndex;
    std::optional<wem::geom::AttrLayer> layer;
};

/// What a physics edit writes, per model.
struct PhysicsState {
    wem::PhysicsSet physics;
    wem::AnimChannelTable channels;
    std::vector<wem::PoseStage> stages;
    /// Every cage mesh's pins, when the edit paints them.
    bool keepsPins = false;
    std::vector<MovableLayer> pins;
    /// The meshes whole, when the edit adds a cage to one.
    bool keepsMeshes = false;
    std::vector<wem::Mesh> meshes;
};

/// The journal's entry.
struct PhysicsEdit {
    PhysicsState before;
    PhysicsState after;
    /// Set by `FinishPhysics`, which compares; nothing else can.
    bool changed = false;

    bool empty() const {
        return !changed;
    }
};

/// @p model's physics as it stands; with @p pins every cage mesh's pins, with
/// @p meshes the meshes.
PhysicsState CapturePhysics(const wem::Document& document, u32 model, bool pins = false, bool meshes = false);

/// The edit from @p before to what the document holds now.
PhysicsEdit FinishPhysics(const wem::Document& document, u32 model, PhysicsState before);

// Inline, so every target that links the journal need not link the edits.
inline void WritePhysics(wem::Document& document, const PhysicsState& state, u32 model) {
    if (model >= document.models.size())
        return;
    wem::Model& owner = document.models[model];
    owner.physics = state.physics;
    owner.animChannels = state.channels;
    owner.poseStages = state.stages;
    if (state.keepsMeshes)
        owner.meshes = state.meshes;
    for (const MovableLayer& pins : state.pins) {
        if (pins.mesh >= owner.meshes.size())
            continue;
        wem::geom::AttributeSet& attributes = owner.meshes[pins.mesh].attributes;
        if (!pins.layer) {
            attributes.remove(wem::geom::names::kClothMovable, wem::geom::Domain::Vertex);
            continue;
        }
        attributes.create(pins.layer->name, pins.layer->domain, pins.layer->type, pins.layer->storage).data =
            pins.layer->data;
    }
}
inline void Undo(wem::Document& document, const PhysicsEdit& edit, u32 model) {
    WritePhysics(document, edit.before, model);
}
inline void Redo(wem::Document& document, const PhysicsEdit& edit, u32 model) {
    WritePhysics(document, edit.after, model);
}

/// What the workspace has picked and how it paints, per document. Not
/// journalled: ids are never reused, so a pick of a record an undo took away
/// simply finds nothing.
struct PhysicsViewOptions {
    std::vector<u32> picked; ///< Record ids, the last one the inspector's.
    u32 shape = 0;           ///< The picked body's shape the gizmo moves.
    /// The nodes *Add body* and *Add collider* act on, picked by their dots.
    std::vector<u32> nodes;
    /// What *Make cloth* and *Make rig from stage* act on.
    u32 clothMesh = wem::kInvalidIndex;
    u32 clothSection = wem::kInvalidIndex;
    u32 stage = wem::kInvalidIndex;
    /// The left button paints pins, or frees them, instead of picking.
    enum class Brush : u8 { None, Pin, Free } brush = Brush::None;
    f32 brushPixels = 40.0f;
    bool showCloth = true;
    bool showJoints = true;
};

/// @p node's frame at rest, what a physics record's matrices are in: the
/// animation's `Pose::frame` with no clip playing. A pivot rig's node stands
/// at its pivot, unturned; an explicit-bind one at its bind.
Matrix44f RestFrame(const wem::NodeTree& tree, u32 node);

/// Why a verb did nothing, as a catalog key; null when it can run.
const char* CanAddBodies(const wem::Document& document, u32 model, std::span<const u32> nodes);
const char* CanRagdollFromRig(const wem::Document& document, u32 model);
const char* CanRigFromStage(const wem::Document& document, u32 model, u32 stage);
const char* CanMakeCloth(const wem::Document& document, u32 model, u32 mesh, u32 section);
/// The last two bodies of @p picked, when they are not joined yet.
const char* CanConnect(const wem::Document& document, u32 model, std::span<const u32> picked);

/// A capsule body on each of @p nodes that has none, fitted to the skin its
/// node moves (its own, and that of the bones below it no body takes), and a
/// joint to the nearest ancestor with a body, shaped as the rig says (§9.1).
/// @p made receives the new records' ids.
PhysicsEdit AddBodies(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made);

/// Each body of @p ids refitted as *Add body* fits one, the first shape's
/// material kept; each joint of @p ids put back where its child's bone starts,
/// with the kind, frame and range the rig gives it.
PhysicsEdit FitShapes(wem::Document& document, u32 model, std::span<const u32> ids);

/// *Ragdoll from rig* (§9.1): a body on each link of the figure the rig
/// describes -- a clavicle, and a spine or neck bone shorter than an eighth of
/// the figure, folded into the link above -- each covering the skin below it
/// that no other link takes. A knee or an elbow is a hinge, the rest
/// cone-twists; a prop is welded to what holds it. One rig, starting on death.
PhysicsEdit RagdollFromRig(wem::Document& document, u32 model, const char* rigName, std::vector<u32>* made);

/// *Connect*: a joint between the last two bodies of @p picked, the one higher
/// in the tree holding the other at its node, shaped as the rig says.
PhysicsEdit ConnectBodies(wem::Document& document, u32 model, std::span<const u32> picked, std::vector<u32>* made);

/// Joint @p id made a @p kind where it stands: its frame turned to what the
/// kind moves about -- a hinge's axis across the bend, anything else's along
/// the bone -- and the kind's range. Friction and motor stay.
PhysicsEdit RetypeJoint(wem::Document& document, u32 model, u32 id, wem::JointKind kind);

/// @p ids' bodies, joints and colliders stated again on the other side: onto
/// each node's mirror (`skinning::BuildBoneMirror`), replacing what that node
/// carries, and joined to the rigs and cloths the originals are in.
PhysicsEdit MirrorRecords(wem::Document& document, u32 model, std::span<const u32> ids,
                          wem::skinning::MirrorAxis axis, std::vector<u32>* made);

/// *Make rig from stage*: Ragdoll stage @p stage's capsule chain as bodies and
/// spherical joints, hung from a kinematic body on the chain's parent, in a rig
/// the stage then names.
PhysicsEdit RigFromStage(wem::Document& document, u32 model, u32 stage, std::vector<u32>* made);

/// A capsule cloth collider on each of @p nodes, fitted as a body is, offered
/// to every cloth of the model.
PhysicsEdit AddColliders(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made);

/// *Make cloth*: section @p section's faces copied into a hidden cage, which
/// drives the section vertex for vertex. The top tenth of the cage is pinned;
/// the parameters are the medians of StarCraft II's shipped cloths.
PhysicsEdit MakeCloth(wem::Document& document, u32 model, u32 mesh, u32 section, std::vector<u32>* made);

/// @p ids gone: a body with its joints, a collider out of every cloth's list,
/// a rig with the stages naming it cleared. Channels naming them go dead.
PhysicsEdit RemoveRecords(wem::Document& document, u32 model, std::span<const u32> ids);

/// The record with @p value's id replaced by @p value.
PhysicsEdit SetBody(wem::Document& document, u32 model, const wem::PhysicsBody& value);
PhysicsEdit SetJoint(wem::Document& document, u32 model, const wem::PhysicsJoint& value);
PhysicsEdit SetCollider(wem::Document& document, u32 model, const wem::ClothCollider& value);
PhysicsEdit SetCloth(wem::Document& document, u32 model, const wem::Cloth& value);
PhysicsEdit SetRig(wem::Document& document, u32 model, const wem::PhysicsRig& value);

/// A pin brush's live write: @p vertices of @p mesh pinned (@p movable false)
/// or freed. Returns how many changed. Journalled by the stroke's
/// `FinishPhysics` against a capture taken with pins.
u32 WritePins(wem::Model& model, u32 mesh, std::span<const u32> vertices, bool movable);

/// The vertices a face of cage @p cloth uses, one byte each: what the pin
/// brush may reach.
std::vector<u8> CageVertices(const wem::Model& model, const wem::Cloth& cloth);

} // namespace whiteout::flakes::edit

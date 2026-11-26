#pragma once

// ============================================================================
// The Physics workspace's edits (WEM_PHYSICS_DESIGN.md §9): bodies, joints,
// cloth colliders, cloths and rigs added, fitted, mirrored, changed and
// removed, each one journal entry and its exact inverse.
//
// An entry holds the whole `PhysicsSet`, the channel table and the stages,
// which name its records, and every force field's payload (R§25.3); a pin
// stroke adds the `cloth.movable` layer of each mesh a cage lives in, a
// softness stroke the soft body's own layers, and *Make cloth* the meshes
// whole.
//
// Device-free and UI-free, as pose_stage_edits.h is.
// ============================================================================

#include "edit/physics_list.h"
#include "edit/physics_mode.h"
#include "edit/physics_select.h"
#include "edit/physics_simulate.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/nodes/fields.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One mesh's `cloth.movable` layer, absent when the mesh has none.
struct MovableLayer {
    u32 mesh = wem::kInvalidIndex;
    std::optional<wem::geom::AttrLayer> layer;
};

/// One Vertex layer of one mesh by name, absent when the mesh has none.
struct KeptLayer {
    u32 mesh = wem::kInvalidIndex;
    std::string name;
    std::optional<wem::geom::AttrLayer> layer;
};

/// A force field's payload, by its node.
struct ForceState {
    u32 node = wem::kInvalidNode;
    wem::ForceFieldPayload field;
};

/// What a physics edit writes, per model.
struct PhysicsState {
    wem::PhysicsSet physics;
    wem::AnimChannelTable channels;
    std::vector<wem::PoseStage> stages;
    std::vector<ForceState> forces;
    /// Every cage mesh's pins, when the edit paints them.
    bool keepsPins = false;
    std::vector<MovableLayer> pins;
    /// The layers the edit names (`KeepLayer`): what a softness stroke writes,
    /// so it journals those and not the meshes.
    std::vector<KeptLayer> layers;
    /// The meshes whole, when the edit adds a cage to one.
    bool keepsMeshes = false;
    std::vector<wem::Mesh> meshes;
    /// The model's clips, by index, when the edit clones or erases a
    /// section's channels with their sub-tracks (*Make cloth*'s split).
    bool keepsClips = false;
    std::vector<std::pair<u32, wem::Clip>> clips;
};

/// The journal's entry.
struct PhysicsEdit {
    PhysicsState before;
    PhysicsState after;
    /// Set by `FinishPhysics`, which compares; nothing else can.
    bool changed = false;
    /// It changed bodies, joints, rigs and their switches alone: what an actor
    /// shows only through its own rigid stage (`PhysicsDrawsNothing`).
    bool bodiesOnly = false;

    bool empty() const {
        return !changed;
    }
};

/// The session's revision as the last step left it that was neither
/// `DrawsNothing` nor `PhysicsDrawsNothing` (edit_step.h), in a session slot:
/// an actor built at or past it is behind by such steps alone.
struct BodiesRevision {
    u32 at = 0;
};

/// @p model's physics as it stands; with @p pins every cage mesh's pins, with
/// @p meshes the meshes, with @p clips its clips.
PhysicsState CapturePhysics(const wem::Document& document, u32 model, bool pins = false, bool meshes = false,
                            bool clips = false);

/// Adds Vertex layer @p name of mesh @p mesh, as it stands, to what @p state
/// keeps: `FinishPhysics` then keeps the same one of the document after.
void KeepLayer(PhysicsState& state, const wem::Document& document, u32 model, u32 mesh, const char* name);

/// The edit from @p before to what the document holds now, once the
/// colliders following shapes have followed them.
PhysicsEdit FinishPhysics(wem::Document& document, u32 model, PhysicsState before);

// Inline, so every target that links the journal need not link the edits.
inline void WritePhysics(wem::Document& document, const PhysicsState& state, u32 model) {
    if (model >= document.models.size())
        return;
    wem::Model& owner = document.models[model];
    owner.physics = state.physics;
    owner.animChannels = state.channels;
    owner.poseStages = state.stages;
    for (const ForceState& force : state.forces)
        if (force.node < owner.nodes.size() && owner.nodes.nodes[force.node].kind == wem::NodeKind::ForceField)
            owner.nodes.nodes[force.node].payload = force.field;
    if (state.keepsMeshes)
        owner.meshes = state.meshes;
    for (const auto& [index, clip] : state.clips)
        if (index < document.clips.size())
            document.clips[index] = clip;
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
    for (const KeptLayer& kept : state.layers) {
        if (kept.mesh >= owner.meshes.size())
            continue;
        wem::geom::AttributeSet& attributes = owner.meshes[kept.mesh].attributes;
        if (!kept.layer) {
            attributes.remove(kept.name, wem::geom::Domain::Vertex);
            continue;
        }
        attributes.create(kept.layer->name, kept.layer->domain, kept.layer->type, kept.layer->storage).data =
            kept.layer->data;
    }
}
inline void Undo(wem::Document& document, const PhysicsEdit& edit, u32 model) {
    WritePhysics(document, edit.before, model);
}
inline void Redo(wem::Document& document, const PhysicsEdit& edit, u32 model) {
    WritePhysics(document, edit.after, model);
}

/// What the workspace shows and how it paints, per document. The picks are
/// the session's `PhysicsSelection` (physics_select.h), journalled beside the
/// other selections; this is view state, neither saved nor journalled.
/// The Test's options (R§14): where a run starts, how it is dropped, how fast
/// it plays, whether the grid is a floor, how hard a kick strikes, and the
/// world's forces (R§25.4). None changes the document; all but the clip are
/// saved.
struct PhysicsTestOptions {
    enum class Start : u8 { Rest, DeathClip, Clip, Count };
    Start start = Start::Rest;
    u32 clip = wem::kInvalidIndex; ///< `Start::Clip`'s.
    f32 startTime = 0.0f;
    /// A looping animation loops while the Test runs; off, it plays once and
    /// holds (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.2).
    bool loop = true;
    /// What is let go (§7.2): every ragdoll but a *Never* one, as the Test
    /// always ran; each as the animation has it, the Clip scope's rule; or,
    /// under StarCraft II, the game's model-wide simulate from the start.
    enum class Ragdolls : u8 { LetGo, AsAnimated, WholeModel, Count };
    Ragdolls ragdolls = Ragdolls::LetGo;
    f32 drop = 0.0f;
    f32 tiltX = 0.0f; ///< Degrees.
    f32 tiltY = 0.0f;
    bool randomTilt = false;
    u32 seed = 1;
    f32 speed = 1.0f;
    bool floor = true;
    f32 kick = 200.0f; ///< Units a second, at the point struck.
    /// The wind: a directional field everywhere, on a World channel.
    bool wind = false;
    f32 windHeading = 0.0f; ///< Degrees about up, from +X.
    f32 windRise = 0.0f;    ///< Degrees above level.
    f32 windStrength = 0.15f; ///< In g: a steady push of a fifth of a g is a gale.
    f32 gusts = 0.3f;       ///< How strong, a share of the strength.
    f32 gustSpeed = 1.0f;   ///< How fast, about times a second.
    u32 windChannel = 0;    ///< A World channel, 0-7.
    /// The blast: a radial field with falloff at the model's middle, for a
    /// tenth of a second, at every start or when asked.
    bool blastAtStart = false;
    f32 blastStrength = 10.0f; ///< In g: a tenth of a second of it gives a g-second.
    f32 blastRadius = 1.0f;    ///< In the model's heights.
    f32 blastHeight = 0.2f;    ///< Above its feet, in its heights.
    u32 blastChannel = 1;
};

/// The Body tool's placings (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.3).
enum class PhysicsPlacing : u8 { BoneVertices, Skin, Free };

/// Where new bodies go: Rig's *New bodies join* row
/// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.5). Under a ragdoll it names, a
/// body joins the body above it only when that one is in the ragdoll too, and
/// one joined to nothing still goes in.
struct PhysicsJoinTarget {
    /// `Auto` is the rule before the row: the ragdoll either end of a joint is
    /// in, else the model's On-death one, else a new one starting on death; a
    /// body joined to nothing goes in none. `None` puts nothing in a ragdoll.
    enum class Kind : u8 { Auto, NewRagdoll, Rig, None };
    Kind kind = Kind::Auto;
    u32 rig = 0;                                  ///< `Rig`'s.
    wem::RigStart start = wem::RigStart::OnDeath; ///< `NewRagdoll`'s.
    bool operator==(const PhysicsJoinTarget&) const = default;
};

struct PhysicsViewOptions {
    /// What the pointer may pick: a `PhysicsPickFilter`, keys 1-4 (§5.4).
    u8 filter = kPickEverything;
    /// Records whose drawing H and Isolate took away (§12.6); Isolate's are
    /// every record it did not keep.
    std::vector<u32> hidden;
    bool isolated = false;
    /// Select from List's view, its kind toggles, *Live* and its size (§6.7):
    /// a way of working, so they are saved. A size of 0 is the default.
    PhysicsListView listView = PhysicsListView::Ragdoll;
    bool listBodies = true;
    bool listJoints = true;
    bool listBones = false;
    bool listLive = false;
    f32 listWidth = 0.0f;
    f32 listHeight = 0.0f;
    /// The Create tab's last kinds (§7.2, §7.4): what B adds and J joins
    /// with, saved. A joint kind of `Count` is *By role*.
    wem::PhysicsShapeKind bodyKind = wem::PhysicsShapeKind::Capsule;
    wem::JointKind jointKind = wem::JointKind::Count;
    /// The Create tab's last force field (§25.3), saved.
    wem::ForceKind forceKind = wem::ForceKind::Radial;
    wem::ForceVolume forceVolume = wem::ForceVolume::Sphere;
    /// The ragdoll the Ragdoll tab chose (R§8.5): a rig's id, 0 for *New*,
    /// `kInvalidIndex` when it never chose one.
    u32 ragdoll = wem::kInvalidIndex;
    /// What *Make rig from stage* acts on.
    u32 stage = wem::kInvalidIndex;
    /// *Choose faces* is armed (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2): the
    /// left button picks the Mesh workspace's faces, a brush paints them with
    /// @ref faceBrush, and Enter makes them a cloth -- or, with
    /// @ref clothFaces, gives that cloth these faces (*Faces…*).
    bool chooseFaces = false;
    bool faceBrush = false;
    u32 clothFaces = 0;
    /// *Make cloth*'s options (§5.2, §5.7): no bones takes the proposal's.
    wem::ClothRecipe clothForm;
    /// *From other faces*: the faces kept as the cage, of @ref clothCageMesh,
    /// before the faces that draw are chosen.
    std::vector<u32> clothCageFaces;
    u32 clothCageMesh = wem::kInvalidIndex;
    /// The left button paints pins, or frees them, instead of picking.
    enum class Brush : u8 { None, Pin, Free } brush = Brush::None;
    f32 brushPixels = 40.0f;
    bool showCloth = true;
    bool showJoints = true;
    /// A clip baked in full detail: its drivers at their frames
    /// (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §12).
    bool showDrivers = true;
    /// Symmetric (R§13.9): every edit written on the mirror side too. Saved.
    bool symmetric = false;
    /// How the Body tool places a body (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    /// §5.3): fitted to the vertices its bone moves, fitted to the skin as
    /// shared out, or drawn step by step (§24.1). Saved.
    PhysicsPlacing placing = PhysicsPlacing::BoneVertices;
    /// *Bone's vertices*: the least share of a vertex's weight that counts.
    /// Saved.
    f32 influence = 0.25f;
    /// Rig's *New bodies join*: unset until chosen, when the row stands on
    /// `DefaultJoinTarget`. The tab's own, not saved.
    std::optional<PhysicsJoinTarget> join;
    /// Cloth's open step, unset until the mode first opens (§6.3); the tab's
    /// own. Collide's two armed ways to make a collider: a click on a bone fits
    /// one, a click on a body makes its shape one.
    std::optional<ClothStep> clothStep;
    bool fitOnClick = false;
    bool fromBodies = false;
    /// Faces' *By bone* armed: a click on a bone, or its skin, takes the faces
    /// it drives, as an Alt+click does with it down (§6.4).
    bool byBone = false;
    PhysicsTestOptions test;
    /// Rig, Cloth, Test or Simulate (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
    /// Simulate is a clip played with its physics, and its timeline
    /// (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3.1). The tab's own.
    PhysicsMode mode = PhysicsMode::Rig;
    SimulateView sim;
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
/// with the kind, frame and range the rig gives it. Each is unlocked: handed
/// back to the fitter.
PhysicsEdit FitShapes(wem::Document& document, u32 model, std::span<const u32> ids);


/// *Connect*: a joint between the last two bodies of @p picked, the one higher
/// in the tree holding the other at its node, shaped as the rig says.
PhysicsEdit ConnectBodies(wem::Document& document, u32 model, std::span<const u32> picked, std::vector<u32>* made);

/// Joint @p id made a @p kind where it stands: its frame turned to what the
/// kind moves about -- a hinge's axis across the bend, anything else's along
/// the bone -- and the kind's range. Friction and motor stay.
PhysicsEdit RetypeJoint(wem::Document& document, u32 model, u32 id, wem::JointKind kind);
/// The same for each of @p ids, as one entry.
PhysicsEdit RetypeJoints(wem::Document& document, u32 model, std::span<const u32> ids, wem::JointKind kind);

/// @p ids' bodies, joints and colliders stated again on the other side: onto
/// each node's mirror (`skinning::BuildBoneMirror`), replacing what that node
/// carries, and joined to the rigs and cloths the originals are in.
PhysicsEdit MirrorRecords(wem::Document& document, u32 model, std::span<const u32> ids,
                          wem::skinning::MirrorAxis axis, std::vector<u32>* made);

/// *Make rig from stage*: Ragdoll stage @p stage's capsule chain as bodies and
/// spherical joints, hung from a kinematic body on the chain's parent, in a rig
/// the stage then names.
PhysicsEdit RigFromStage(wem::Document& document, u32 model, u32 stage, std::vector<u32>* made);

/// A capsule cloth collider on each of @p nodes, fitted to the vertices that
/// bone moves as *Bone's vertices* fits a body (one with none to the skin
/// handed up to it), offered to every cloth of the model.
PhysicsEdit AddColliders(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made);

/// *Make cloth* over every face of section @p section (`edit/physics_cloth.h`
/// makes one from any faces): the section flagged, a cage built and bound,
/// the *Medium* preset's parameters (`wem::Sc2ClothPresets`).
PhysicsEdit MakeCloth(wem::Document& document, u32 model, u32 mesh, u32 section, std::vector<u32>* made);

/// @p ids gone: a body with its joints, a collider out of every cloth's list,
/// a rig with the stages naming it cleared. Channels naming them go dead.
PhysicsEdit RemoveRecords(wem::Document& document, u32 model, std::span<const u32> ids);

/// The record with @p value's id replaced by @p value.
PhysicsEdit SetBody(wem::Document& document, u32 model, const wem::PhysicsBody& value);
/// Every record of @p bodies and @p joints put in place by id, as one entry:
/// what an edit of many selected at once writes (§11.6).
PhysicsEdit SetRecords(wem::Document& document, u32 model, std::span<const wem::PhysicsBody> bodies,
                       std::span<const wem::PhysicsJoint> joints);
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

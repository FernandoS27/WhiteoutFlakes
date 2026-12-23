#pragma once

// ============================================================================
// The Effects stage's document (EDIT_MODE_EFFECTS_DESIGN.md §3.3): the selected
// emitter, and what Show adds beside it, in a small `wem::Document` of their
// own — no meshes, no events, nothing of the model around them — spawned
// through `toMdx` and the MDX adapter as the model is, so the stage draws
// exactly what the model would.
//
// Emitter ids are the order emitters of a kind are written, so the stage keeps
// the model's TREE order and never the selection's: selecting a sibling changes
// no id, and a respawn that keeps state (E1) finds every emitter again.
//
// Device-free, like the material preview it follows.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <optional>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Where the emitter stands (§3.4).
enum class EffectMotion : u8 { Still, Model, Orbit, Swing, Line, Figure8, Hand, Count };

/// Whether @p motion is one of the paths: keys on the carrier, on a
/// stage-only global loop.
bool IsPath(EffectMotion motion);
/// What the stage holds beside the selected effect (§3.6).
enum class EffectShow : u8 { Selected, Siblings, All, Count };
/// Whether the stage plays the effect's own rate and visibility (§3.5).
enum class EffectEmit : u8 { Animated, Always, Count };

/// The kinds the workspace edits (§1.4): Warcraft III's four effects, StarCraft
/// II's particle systems and ribbons, and its force fields and vertex warps.
bool IsEffectKind(wem::NodeKind kind);

/// @p model's effects the drawn profile @p profile holds, in tree order.
std::vector<u32> EffectNodes(const wem::Document& document, u32 model, wem::ProfileId profile);

/// Whether effects @p picked hang from different nodes of @p tree: one carrier
/// cannot place them, so they stand as in the model (§3.6).
bool HangApart(const wem::NodeTree& tree, std::span<const u32> picked);

struct StageOptions {
    EffectMotion motion = EffectMotion::Still;
    EffectShow show = EffectShow::Selected;
    /// *Selected* with several picked: all of them, ascending, the one the
    /// stage is on among them. Empty for the one alone.
    std::vector<u32> picked;
    EffectEmit emit = EffectEmit::Animated;
    /// The checker backdrop (§3.7), an inward box of this half-side about the
    /// stage's origin; none at 0.
    f32 checker = 0.0f;

    // ---- The paths (§3.4) ----
    /// Radius and period, 0 for the effect's default (`PathRadius`, `PathPeriod`).
    f32 radius = 0.0f;
    f32 period = 0.0f;
    /// Swing ▸ Arc ▸ Full turn: all the way round, not 120° back and forth.
    bool fullTurn = false;
    /// Turn to travel; unset takes the kind's default, on for a ribbon only.
    std::optional<bool> turn;
    /// The horizontal axis of Swing's and Line's plane: the default camera's
    /// right, so the plane faces it.
    Vector3f across{0, 1, 0};
    /// Hand: the released stroke, one sample a step, as offsets from the
    /// emitter's rest; it loops back and forth from its last sample.
    std::vector<Vector3f> stroke;

    // ---- StarCraft II's world (EDIT_MODE_SC2_EFFECTS_PLAN.md X9, D§11.3) ----
    /// With forces: the model's force fields that share a channel with the
    /// shown systems, each on its own bones as in the model.
    bool withForces = true;
    /// A wind, stage-only: an unbounded Directional field on World Wind, along
    /// its heading about Z (radians), at its strength; none at 0.
    f32 windHeading = 0.0f;
    f32 windStrength = 0.0f;
    /// A blast, stage-only: a Radial sphere on World Explosion about the
    /// effect, at its strength at every clip's start and gone 0.15 s later;
    /// none at 0.
    f32 blastStrength = 0.0f;
};

/// One instant of a path: the carrier's offset from its rest, and its turn.
struct PathPose {
    Vector3f offset{0, 0, 0};
    Quaternion turn{0, 0, 0, 1};
};

/// The rotation taking the node's X, Y and Z to @p x, @p y and @p z, an
/// orthonormal right-handed basis.
Quaternion QuatFromBasis(const Vector3f& x, const Vector3f& y, const Vector3f& z);

/// The reach a payload says its effect has, before anything was measured
/// (§3.8): the area and the flight to the end of a particle's life, a
/// ribbon's span.
f32 EffectReach(const wem::Node& effect, f32 unit = 1.0f);
/// What one particle or edge lives, a ribbon's with the dialect's 0.25 s
/// floor; @p fallback for an effect whose payload does not say.
f32 EffectLifespan(const wem::Node& effect, f32 fallback);

/// The default radius of @p effect's path: twice its reach, a ribbon's twice
/// its larger height; at least 64 (§3.4).
f32 PathRadius(const wem::Node& effect, f32 unit = 1.0f);
/// The default period: a ribbon's three trail lives, at least 0.75 s; 1.5 s
/// for the others.
f32 PathPeriod(const wem::Node& effect);

/// Where path @p motion has the carrier @p t seconds in, its span turned to
/// travel when @p turn: upright and across the travel for Orbit, Line and
/// Figure-8, along the arm for Swing (§3.4).
PathPose PathAt(EffectMotion motion, const StageOptions& options, f32 radius, f32 period, bool turn, f32 t);

struct StageDocument {
    wem::Document document;
    /// Each effect copied: its node in the model, and in the stage document.
    struct Emitter {
        u32 source = wem::kInvalidNode;
        u32 stage = wem::kInvalidNode;
    };
    std::vector<Emitter> emitters;
    /// The carrier helper Still and the paths hang the effects from; invalid
    /// under As in the model.
    u32 carrier = wem::kInvalidNode;
    /// A path's global loop, its radius and period; none under Still and As in
    /// the model.
    u32 stageLoop = wem::kInvalidIndex;
    f32 radius = 0.0f;
    f32 period = 0.0f;
    /// The model's meshes a mesh emitter emits from (D§3.5): the stage's
    /// first meshes, mesh i the model's `sourceMeshes[i]`.
    std::vector<u32> sourceMeshes;
    /// The model's force fields brought (X9): each source node and its stage
    /// node; and the stage's own wind and blast, invalid when off.
    std::vector<Emitter> fields;
    u32 wind = wem::kInvalidNode;
    u32 blast = wem::kInvalidNode;
};

/// Source @p mesh of @p stage (`sourceMeshes`) where its rest draws it, as
/// Weight's and Density's views pose it: an explicit rig's rest skin is no
/// identity (D§3.5).
std::vector<Vector3f> SourceRest(const StageDocument& stage, u32 mesh);

/// The frame the runtime places an emitter in (§5.1), in @p document's space,
/// from @p node's posed frame @p posed. Warcraft III's: its pivot pushed through
/// the skinning, @p posed relative to the bind, as the MDX adapter composes
/// `worldOf`; a pivot rig's is @p posed. StarCraft II's (@p profile): its bone's
/// posed world, or the model's for a Mesh shape, as the M3 adapter places it,
/// with the local axes in SC2's basis, which `toM3` rebases the document's into.
Matrix44f RuntimeFrame(const wem::Document& document, u32 model, u32 node, const Matrix44f& posed,
                       wem::ProfileId profile);

/// The largest rate @p node emits at: its rest value, or a keyed rate's
/// largest key. 0 for a node with no rate.
f32 LargestRate(const wem::Document& document, u32 model, u32 node);

/**
 * @brief The stage document for @p effect of `source.models[model]`, drawn as
 *        @p profile (§3.3).
 *
 * Node 0 is a static root, so a backdrop and a carrier have somewhere still to
 * ride. Under Still the effects hang from the carrier, whose pivot is the
 * selected effect's: a pivot rig at rest stands every node at its pivot, so the
 * effects keep their model positions and their own tracks. Under As in the
 * model they keep their ancestor chains, whose tracks play. Channels keep their
 * ids; every clip of the model is copied, keeping only the sub-tracks of copied
 * channels and no events, so stage animation n is the model's animation n.
 *
 * Emit ▾ Always drops the effects' visibility and replaces a keyed rate with
 * the largest value it reaches. Nullopt when @p effect is not an effect.
 */
std::optional<StageDocument> BuildEffectStageDocument(const wem::Document& source, u32 model,
                                                      wem::ProfileId profile, u32 effect,
                                                      const StageOptions& options);

/// For each clip of the document, whether @p effect emits in it: sampled at
/// 30 Hz with the host sampler, its rate × visibility above 0 at some frame. A
/// ribbon's rate is static; a PopcornFX effect's rate lane is read with its
/// visibility guide left to the runtime. Global loops answer false: they are
/// not an animation the stage can pick.
std::vector<u8> EmitsIn(const wem::Document& document, u32 model, u32 effect);

/// For each clip of the document, whether @p node moves in it: sampled at
/// 30 Hz with the host sampler, its world position travelling at least one
/// unit in some 1/30 s. What a ribbon needs to lay a trail of its own (§3.5).
std::vector<u8> MovesIn(const wem::Document& document, u32 model, u32 node);

/// The index among the model's sequences — what an actor's `Play` takes — of
/// clip @p clip; -1 for a global loop or another model's clip.
i32 SequenceOfClip(const wem::Document& document, u32 model, u32 clip);

/// The clip @p sequence names, the inverse of `SequenceOfClip`.
u32 ClipOfSequence(const wem::Document& document, u32 model, i32 sequence);

} // namespace whiteout::flakes::edit

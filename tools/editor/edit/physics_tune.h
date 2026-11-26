#pragma once

// ============================================================================
// The Physics workspace's tuning (EDIT_MODE_PHYSICS_REDESIGN.md §13): what a
// joint's range presets write, and the joint's pivot and axes, a body's state
// and material, and the whole-ragdoll tools, each a verb over the document.
//
// Device-free, as physics_edits.h is.
// ============================================================================

#include "edit/physics_fit.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/animator.h>

#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes::edit {

// ---- A joint's pose (§12.3) --------------------------------------------------

/// The runtime's cone clamp, 10° to 170°, as Snowball clamps it.
inline constexpr f32 kMinCone = 0.17453294f;
inline constexpr f32 kMaxCone = 2.9670599f;

/// Where joint frame @p b stands against @p a (model space): its +Z, how far
/// that swung off A's, and its turn about A's +Z, read as the solver reads a
/// cone-twist's twist and a hinge's angle.
struct JointPose {
    Vector3f axis{0, 0, 1};
    f32 swing = 0.0f;
    f32 twist = 0.0f;
};
JointPose JointPoseOf(const Matrix44f& a, const Matrix44f& b);
/// Whether @p pose is past @p joint's limits by more than @p slack radians.
bool PastLimits(const wem::PhysicsJoint& joint, const JointPose& pose, f32 slack);
/// How far @p pose is past @p joint's limits, radians: 0 within them, and for
/// a kind `PastLimits` never limits.
f32 LimitExcess(const wem::PhysicsJoint& joint, const JointPose& pose);

// ---- Pivot & axes (§13.6) ---------------------------------------------------

/// The joint's frame at rest, model space: F, as its holder places it, or as
/// the held body does.
Matrix44f JointFrame(const wem::Model& model, const wem::PhysicsJoint& joint, bool holder = true);

/// Joint @p joint's frame in its holding body's node frame set to @p inHolder
/// (§11.3's *Numbers*), the held frame restated so the two meet at rest.
/// Locks it.
PhysicsEdit SetJointFrame(wem::Document& document, u32 model, u32 joint, const Matrix44f& inHolder);

/// §13.6's operations. Each makes a new F′ and writes both stored frames
/// from it, so they still meet at rest and 0° is still the rest pose.
enum class JointFrameOp : u8 {
    PivotOnChild,
    PivotOnParent,
    PivotAtContact,
    AxisAlongBone,
    AxisAcrossBend,
    AxisOfHolder,
    AxisOfHeld,
    TurnAboutBone, ///< z turned 90° about the bone: a hinge bends another way.
    TurnAboutUp,   ///< F turned 90° about its y.
    Flip,          ///< F turned 180° about x, the limits swapped and negated.
    ResetToRig,    ///< `ShapeJoint` with its kind, at the held bone's pivot.
    Count,
};
/// Why @p op cannot run on @p joint, as a catalog key; null when it can. A
/// cone-twist's axis is its bone, so turning it about the bone is refused.
const char* CanReframe(const wem::Model& model, const wem::PhysicsJoint& joint, JointFrameOp op);
/// @p op on @p joint. False when refused.
bool Reframe(const wem::Model& model, wem::PhysicsJoint& joint, JointFrameOp op);
/// Every joint of @p ids through @p op, one entry. A hand edit locks each
/// (§8.7); *Reset to rig* hands it back to the rig instead.
PhysicsEdit ReframeJoints(wem::Document& document, u32 model, std::span<const u32> ids, JointFrameOp op);

// ---- Tuning over a ragdoll (§13.7, §13.8, §13.10) ---------------------------

/// What a tool over many records did not change, and why: a ball or a weld
/// for *Limits from animation*, a pair a radius cannot part for *Clear
/// overlaps*.
struct TuneReport {
    u32 changed = 0;
    std::vector<u32> left;
};

/// §13.10: each joint of @p ids ranged to what its bones do in @p clips (every
/// clip of the model when empty), sampled at 30 Hz with the rest pose, and
/// widened by @p margin radians: a cone to its widest swing, a twist and a
/// hinge to their least and most turn. A ball, a weld, a slider and a distance
/// are left, and reported. A Range command: each joint it sets is locked.
PhysicsEdit LimitsFromAnimation(wem::Document& document, u32 model, std::span<const u32> ids,
                                std::span<const u32> clips, f32 margin, TuneReport* report = nullptr);
/// §13.8: from the root down, each body of @p ids held lighter than a tenth of
/// its holder raised to it, and one heavier than its holder lowered to it, by
/// density alone.
PhysicsEdit BalanceMasses(wem::Document& document, u32 model, std::span<const u32> ids);
/// §13.7: each overlapping pair of @p ids' bodies that no joint joins, parted
/// to a gap of 1% of the figure by shrinking the smaller one's radius. A pair
/// a radius cannot part -- a box, a hull -- is reported.
PhysicsEdit ClearOverlaps(wem::Document& document, u32 model, std::span<const u32> ids,
                          TuneReport* report = nullptr);
/// *Grow* and *Shrink* (§13.1): every shape of @p ids' bodies scaled across by
/// @p factor, a capsule's and a cylinder's length kept. A hand edit.
/// @p shape made @p scale times its size along its own axes, its frame kept:
/// the gizmo's Scale. A sphere takes the axis that moved most; a cylinder its
/// radius from x and y and its length from z; a hull or a mesh its points.
/// A capsule stated by its ends is the caller's, as its ends are in the node.
void ScaleShape(wem::PhysicsShape& shape, const Vector3f& scale);
/// StarCraft II's Scale: @p scale into @p shape's own matrix rows, the Art
/// Tools' squashed collider, each kind as the game reads it
/// (`RoundShapeScale`): a box and a cylinder by every row; a sphere by the
/// axis that moved most on all three, being round; a capsule's first two rows
/// together, the first its radius, and its third its length. A hull, a mesh
/// and a capsule stated by its ends size as `ScaleShape` does: the game reads
/// only a hull's longest row.
void ScaleShapeRows(wem::PhysicsShape& shape, const Vector3f& scale);
PhysicsEdit ScaleShapes(wem::Document& document, u32 model, std::span<const u32> ids, f32 factor);
/// *Fit ▸ To bone length*: a capsule from each body's bone to its child's
/// pivot, a sixth as thick as it is long, for a bone that moves no skin. A
/// choice the fitter would not make: it locks.
PhysicsEdit FitToBoneLength(wem::Document& document, u32 model, std::span<const u32> ids);
/// *Fit ▸ To mesh selection*: each body's first shape fitted to @p points
/// (model space) in its own kind. It locks.
PhysicsEdit FitToPoints(wem::Document& document, u32 model, std::span<const u32> ids,
                        std::span<const Vector3f> points, u32 hullPoints = 8);

// ---- Test (§14) --------------------------------------------------------------

/// What a test plays @p seconds into its run: nothing from Rest; from the
/// first clip named *Death…*, its start on; from the chosen clip, its start
/// time on. So a *Follows animation* body keeps animating while the rest fall.
wem::Mix TestMix(const wem::Document& document, u32 model, const PhysicsTestOptions& test, f32 seconds);
/// One tick's step: @p dt held to a thirtieth of a second, at the test's speed.
f32 TestStep(f32 dt, const PhysicsTestOptions& test);
/// The tilt run @p run starts with, radians: the typed one, or with Random
/// one drawn from the seed and the run, up to 45° each way.
std::pair<f32, f32> TestTilt(const PhysicsTestOptions& test, u32 run);
/// Shift+click's strike along @p direction (a unit vector): the test's kick,
/// a Warcraft III speed, restated in @p document's units (`EditSize`).
Vector3f StrikeVelocity(const wem::Document& document, const PhysicsTestOptions& test, const Vector3f& direction);

// ---- Symmetric (§13.9) ---------------------------------------------------------

/// What every physics entry passes through before it is journalled
/// (`EditSession::SetPhysicsCommit`): while @p view's Symmetric is on, the
/// records @p edit added or changed are restated on their mirror partners, as
/// *Mirror* states them, locked or not, in the same entry.
void SymmetricCommit(wem::Document& document, u32 model, const PhysicsViewOptions& view, PhysicsEdit& edit);

/// How far a joint's two frames disagree at rest: degrees, and units.
std::pair<f32, f32> FramesDisagree(const wem::Model& model, const wem::PhysicsJoint& joint);
/// Both frames written from the holding bone's, or from the held bone's.
void SnapFrames(const wem::Model& model, wem::PhysicsJoint& joint, bool toHolder);

// ---- Range presets (§13.5) -------------------------------------------------

/// A joint's range, as the Range row offers it. *Normal* is the rig's own table
/// (`ConeTwistFor`, `HingeOf`); the others scale it.
enum class RangePreset : u8 { Stiff, Normal, Loose, Free, ByRole, Count };

/// @p joint's range as @p preset gives it, @p held hanging from @p holder:
///
/// - a cone-twist's swing and twist are the table's, ×0.6 for Stiff and ×1.5
///   for Loose, the swing capped at 170°; Free swings 170° and twists freely;
/// - a hinge counts from straight: it opens to straight and closes to 90°,
///   150° or 165°, stored from its rest bend b as lower = −b and
///   upper = max(close − b, 10°); Free has no limits;
/// - @p chain is a hanging chain's own row, 40° ±20°, for a joint whose held
///   bone has no role.
///
/// *By role* is Normal with the kind the role gives, the frame turned to it
/// where the joint stands. Any other kind's range is left as it is.
void ApplyRange(wem::PhysicsJoint& joint, const fit::Figure& figure, const wem::PhysicsBody& holder,
                const wem::PhysicsBody& held, RangePreset preset, bool chain = false);
/// @p preset on every joint of @p ids, one entry: the Range row and *Range >*,
/// a hand edit that locks each (§8.7).
PhysicsEdit ApplyRangeTo(wem::Document& document, u32 model, std::span<const u32> ids, RangePreset preset);

// ---- A body's state and material (§11.2) ------------------------------------

/// A body's state, as the one control shows it. *Custom* is any other
/// combination of those fields, which an imported body may carry.
enum class BodyState : u8 { Dynamic, Follows, Static, Inherit, Custom, Count };

/// Which row of §11.2's table @p body's fields are.
BodyState BodyStateOf(const wem::PhysicsBody& body);
/// The row's fields, written together as the Warcraft III driver reads
/// them. *Custom* writes nothing; *Ignore ragdoll start* is its own field.
void SetBodyState(wem::PhysicsBody& body, BodyState state);

/// Whether @p body of @p physics switches by its own track alone, as
/// StarCraft II switches every body: one no rig holds, in a document of
/// @p game StarCraft (`wem::SwitchReader`).
bool SwitchesItself(const wem::PhysicsSet& physics, const wem::PhysicsBody& body, wem::Game game);
/// @p body of @p physics as @p game reads it. A body that switches itself is
/// read by its switch and never by its creation type
/// (EDIT_MODE_SC2_PHYSICS_PLAN.md K2): Static, else Inherit, else Dynamic
/// while it `simulates`, else Follows, and never *Custom*. Any other body
/// reads §11.2's table.
BodyState BodyStateOf(const wem::PhysicsSet& physics, const wem::PhysicsBody& body, wem::Game game);
/// @p state written as @p game reads it. A body that switches itself has its
/// switch and *Inherit* written, and its creation type only to and from
/// Static, so a shipped body's `simulationType` survives a State round trip.
void SetBodyState(const wem::PhysicsSet& physics, wem::PhysicsBody& body, BodyState state, wem::Game game);
/// Each body of @p after that an edit moved between a ragdoll and none,
/// restated so it starts as it did in @p before (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
/// §5.6): under StarCraft II the two read State through different tables, and
/// a shipped body otherwise reads *Custom* the moment a ragdoll holds it. A
/// body whose own fields the edit changed is the edit's. Nothing under
/// Warcraft III. `FinishPhysics` runs it for every edit.
void RestateMoved(wem::PhysicsSet& after, const wem::PhysicsSet& before, wem::Game game);

/// What the Physics workspace offers under @p profile (EDIT_MODE_SC2_PHYSICS_PLAN.md
/// K7): what its format carries (`wem::PhysicsCaps`), or, for a profile with
/// no physics of its own, whose exports bake it into keys, all the editor's
/// host runs. What it lacks is absent, not greyed.
struct PhysicsOffers {
    u32 jointKinds = ~0u;
    bool motors = true;
    bool jointBreaking = true;
    bool planeColliders = true;

    bool Joint(wem::JointKind kind) const {
        return (jointKinds & (1u << static_cast<u32>(kind))) != 0;
    }
};
PhysicsOffers OffersFor(wem::ProfileId profile);
/// Why @p edit cannot stand under @p profile: a joint kind, a motor, breaking
/// or a plane collider it brings that the profile does not carry, said with
/// the profile's name; empty when it can. What was there before stays.
std::string OfferRefusal(wem::ProfileId profile, const PhysicsEdit& edit);

/// StarCraft II preset @p id (`wem::Sc2PhysicsMaterials`) on @p body: its
/// density, friction and restitution into every shape, its damping into the
/// body, and the id into the `sc2` block, made with its retail defaults when
/// the body has none. One chokepoint: every command that sets a material
/// comes here.
void ApplyPreset(wem::PhysicsBody& body, u32 id);

/// Create's material, Flesh.
inline constexpr u32 kFleshPreset = 4;
/// A body just made on @p document, given its game's material: on a StarCraft
/// document Create's, with the `sc2` block it exports by, so a body made by
/// any verb is no Metal Heavy by default (EDIT_MODE_SC2_PHYSICS_PLAN.md K10).
void MaterialForGame(const wem::Document& document, wem::PhysicsBody& body);

// ---- The same, over a selection: one entry each ----------------------------

/// Every body of @p ids given @p state.
PhysicsEdit SetBodiesState(wem::Document& document, u32 model, std::span<const u32> ids, BodyState state);
/// Every body of @p ids given preset @p preset.
PhysicsEdit SetBodiesMaterial(wem::Document& document, u32 model, std::span<const u32> ids, u32 preset);
/// Every body and joint of @p ids locked, or unlocked (§8.7).
PhysicsEdit SetLocked(wem::Document& document, u32 model, std::span<const u32> ids, bool locked);
/// Whether every body and joint of @p ids is locked; false when there are none.
bool AllLocked(const wem::PhysicsSet& physics, std::span<const u32> ids);
/// Every joint of @p ids letting its two bodies collide, or not.
PhysicsEdit SetCollide(wem::Document& document, u32 model, std::span<const u32> ids, bool collide);

} // namespace whiteout::flakes::edit

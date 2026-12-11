// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

// ============================================================================
// The host half of the pose stages' physics (WEM_ANIMATION_RUNTIME_DESIGN.md
// §5.2): a Ragdoll stage stepped in Snowball, the renderer's rigid-body
// engine, which the library does not have. A stage naming a `PhysicsRig` builds
// that rig's bodies, shapes and joints (WEM_PHYSICS_DESIGN.md §7). One naming
// none is a capsule chain: each driven bone a capsule from its pivot to the
// next one's, hung from the bone before by a spherical joint, and the first
// from a body that follows its parent in the pose.
//
// A game without physics has no host to tune it, so this one steps as the
// StarCraft II stage does: in metres (the document's units scaled by its
// game's gravity), at a fixed 60 Hz, on the grid, with each jointed body
// within ten times its partner's mass, bodies the rest pose overlaps kept
// apart, and a fallen rig damped until it sleeps (renderer/physics/
// rig_settle.h). A body that follows the animation is driven there by
// velocity, so what hangs from it swings.
//
// It sits in the conversion library because every export bakes through it;
// the editor's preview borrows it. Cloth is not built here: a Cloth stage
// previews as the animation, and an export reports it as not baked.
//
// The model's force fields push its bodies each step, as StarCraft II pushes
// them (EDIT_MODE_PHYSICS_REDESIGN.md §25.1), on the channels each body
// shares; the host may add the world's.
//
// The physics bake (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §6) and the Test run the
// same rigs with their bodies switched each step by the switch rule
// (`wem::SwitchReader`): a body going dynamic is placed at its bone, one handed
// back is carried to its animation, and two bodies are kept apart only once
// both move and overlap there.
// ============================================================================

#include "cloth_host.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/nodes/fields.h>
#include <whiteout/models/wem/physics/bake.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

/// Per body of @p physics, in its order, whether its ragdoll moves it by
/// physics (EDIT_MODE_PHYSICS_REDESIGN.md §11.2): dynamic, simulated and not
/// exempt; or Inherit (`inheritDynamic`), which does what the nearest body
/// above it does and stays with the animation when there is none, as
/// StarCraft II resolves it. The driver and the editor's colours both read it.
std::vector<u8> BodyMoves(const wem::PhysicsSet& physics, const wem::NodeTree& tree);

/// How far a sphere's or a capsule's radius reaches per unit of it, on a node
/// whose frame's rows are @p nodeScale long: neither can be squashed, so the
/// node gives its least row, as StarCraft II collapses a bone, and the shape's
/// own matrix its first row for a capsule and its longest for a sphere, which
/// is what the game reads. The build and every picture of a shape share it.
/// Inline, so the editor's picking reads it without this library.
inline f32 RoundShapeScale(const wem::PhysicsShape& shape, const Vector3f& nodeScale) {
    const auto row = [&](int r) {
        return Vector3f{shape.transform.data[r][0], shape.transform.data[r][1], shape.transform.data[r][2]}.length();
    };
    const f32 own = shape.kind == wem::PhysicsShapeKind::Capsule ? row(0) : (std::max)({row(0), row(1), row(2)});
    return (std::min)({nodeScale.x, nodeScale.y, nodeScale.z}) * own;
}

/// A test's seed pose (EDIT_MODE_PHYSICS_REDESIGN.md §14): every frame of
/// @p frames turned about X by @p tiltX and then about Y by @p tiltY (radians),
/// about the model's origin on the floor, and raised by @p height.
void DropAndTilt(std::vector<Matrix44f>& frames, f32 height, f32 tiltX, f32 tiltY);

/// A force the world pushes with (§25.4): what another model's field is to
/// StarCraft II, placed in model space. It reaches a body through a World
/// channel alone.
struct WorldForce {
    wem::ForceFieldPayload field;
    Matrix44f frame = Matrix44f::identity();
};

/// How long a blast pushes.
inline constexpr f32 kBlastSeconds = 0.1f;

/// A wind blowing everywhere, @p time seconds into it (§25.4): @p strength in
/// the document's units a second squared, gusting by @p gusts of it at
/// @p gustSpeed waves a second, its heading swaying with them; drawn upwind of
/// the model standing in @p lower .. @p upper.
WorldForce WindForce(f32 strength, f32 headingDegrees, f32 riseDegrees, f32 gusts, f32 gustSpeed, f32 time,
                     u32 channels, const Vector3f& lower, const Vector3f& upper);

/// A blast at @p centre, pushing outward with @p strength that fades to its
/// @p radius.
WorldForce BlastForce(f32 strength, f32 radius, const Vector3f& centre, u32 channels);

/// A clip bake's world for its cloths at @p step (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md
/// §9.1): the floor the bodies stand on (@p grid the Grid's top), the winds as
/// one air and the blasts going off this step as kicks, carried with the
/// step's travel.
ClothWorld BakeClothWorld(const wem::BakeStep& step, f32 oneG, std::span<const Matrix44f> frames,
                          std::optional<f32> grid);

/// A clip bake's winds and blasts at @p step's time (EDIT_MODE_PHYSICS_BAKE_DESIGN.md
/// §4.7): strengths in g of @p oneG, a blast sized by the model standing in
/// the step's bounds and placed at its node in @p frames or over its feet,
/// all carried with the step's travel.
std::vector<WorldForce> BakeWorldForces(const wem::BakeStep& step, f32 oneG, std::span<const Matrix44f> frames);

class StagePhysics {
public:
    StagePhysics();
    ~StagePhysics();
    StagePhysics(const StagePhysics&) = delete;
    StagePhysics& operator=(const StagePhysics&) = delete;

    /// Whether this build steps rigid bodies at all (Snowball is in it).
    static bool Available();

    /// The hooks a `StageRunner` steps the host's stages through. They hold
    /// this object, which must outlive them.
    wem::StageHooks Hooks();

    /// The hooks a physics bake runs a clip through
    /// (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §6): every rig of the model but a
    /// *Never* one, and the bodies no rig holds that can move, each built once
    /// where the run's first pose stands and switched every step. They hold
    /// this object, which must outlive them.
    wem::BakeHooks BakeHooks();
    /// `BakeHooks` on a host of their own, which they keep: one for each
    /// thread of an export's bake, which runs its clips side by side.
    static wem::BakeHooks OwnBakeHooks();

    // The Physics workspace's preview (WEM_PHYSICS_DESIGN.md §9). An export
    // uses none of it.

    /// @p rig stepped over @p pose by @p dt as a Ragdoll stage of its own,
    /// kept under @p key. The rig need not be the document's: one of id 0
    /// gathers the bodies no rig holds. With @p switches (every body's, in
    /// body order), its bodies switch by them each call, as the bake's do;
    /// without, each moves by its State alone.
    bool StepPreview(const wem::Document& document, u32 model, u32 key, const wem::PhysicsRig& rig, f32 gravity,
                     wem::Pose& pose, f32 dt, std::span<const wem::BodySwitch> switches = {});
    /// A floor with its top at @p height under every rig built after: the
    /// grid until told otherwise, none for `std::nullopt`.
    void SetFloor(std::optional<f32> height) {
        floor_ = height;
    }
    /// The body on @p node pulled toward @p target (model space) by a stiff,
    /// damped spring, until `Release`.
    void Grab(u32 node, const Vector3f& target) {
        grab_ = std::make_pair(node, target);
    }
    void Release() {
        grab_.reset();
    }
    /// The body on @p node struck at @p point (model space) at the next step,
    /// so it gains @p velocity (units a second) there: the test's kick.
    void Kick(u32 node, const Vector3f& point, const Vector3f& velocity) {
        kick_ = Struck{node, point, velocity};
    }
    /// Every rig forgotten: the next step builds them where the pose stands.
    void Clear();
    /// The world's forces from the next step on: the Test's wind and blast.
    /// An export sets none.
    void SetWorldForces(std::vector<WorldForce> forces) {
        world_ = std::move(forces);
    }

private:
    struct Rig;
    /// How a rig runs: a stage's, each body by its State; or switched each
    /// call by @ref switches, as the Test and the bake run it.
    struct Run {
        std::span<const wem::BodySwitch> switches;
        /// Per body of the model, whether it can move in any clip: the pairs
        /// the mass lift weighs. Empty: every member.
        std::span<const u8> movable;
        /// One step of exactly the call's dt, rather than fixed 60 Hz steps
        /// behind an accumulator.
        bool exact = false;
        Vector3f travel{0, 0, 0};
        wem::BakeFloor floor = wem::BakeFloor::Grid;
        f32 floorHeight = 0.0f;
    };
    bool Step(const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose, f32 dt);
    bool StepRig(const wem::Document& document, u32 model, const wem::PhysicsRig& rig, std::unique_ptr<Rig>& slot,
                 f32 gravity, wem::Pose& pose, f32 dt, f32 weight, const Run& run);
    void Reset(u32 model, const wem::PoseStage& stage);
    void BakeReset(u32 model, std::span<const u8> movable);
    void BakeStep(const wem::Document& document, u32 model, const wem::BakeStep& step, wem::Pose& pose);
    /// The model's cloths one step on @p pose, after the bodies, into @p out.
    void BakeCloth(const wem::Document& document, u32 model, const wem::BakeStep& step, const wem::Pose& pose,
                   wem::BakeClothStep& out);
    /// @p rig's bodies switched to @p run's: a body going dynamic placed at
    /// its bone, one handed back carried from where it left; the pairs that
    /// first move together kept apart where they overlap, and the joints they
    /// wake held where they stand.
    void Switch(Rig& rig, const Run& run, const wem::Pose& pose) const;
    void LayFloor(Rig& rig) const;
    void Pull(Rig& rig, const std::vector<u32>& nodes) const;
    /// The kick, once, on the rig that holds its body.
    void Strike(Rig& rig, const std::vector<u32>& nodes) const;
    /// The model's own fields where @p pose places them, then the world's,
    /// into @p rig for its next steps.
    void GatherFields(const wem::Document& document, u32 model, const wem::Pose& pose, Rig& rig) const;
    /// @p dt into the accumulator, and the whole steps it holds taken (one
    /// of @p dt when @p exact): the bodies that follow driven to @p pose's
    /// frames of @p nodes, one each, and those handed back toward them. The
    /// simulation runs @p scale seconds a second of @p dt; an exact one in
    /// steps no longer than @p dt.
    void Advance(Rig& rig, const std::vector<u32>& nodes, const wem::Pose& pose, f32 dt, bool exact,
                 f32 scale = 1.0f) const;
    /// The bodies the simulation owns onto @p pose, weighed against the
    /// animation by @p weight, and every node they carry composed again.
    void WriteBack(const wem::Document& document, u32 model, const Rig& rig, wem::Pose& pose, f32 weight) const;

    /// By model and stage id: ids are a model's own.
    std::map<std::pair<u32, u32>, std::unique_ptr<Rig>> rigs_;
    /// The bake's, by model and rig id; and per model, what can move.
    std::map<std::pair<u32, u32>, std::unique_ptr<Rig>> bake_;
    std::map<u32, std::vector<u8>> movable_;
    /// The bake's cloths, by model.
    std::map<u32, std::unique_ptr<ClothHost>> bakeCloths_;
    std::optional<f32> floor_;
    std::optional<std::pair<u32, Vector3f>> grab_;
    struct Struck {
        u32 node = 0;
        Vector3f point{0, 0, 0};
        Vector3f velocity{0, 0, 0};
    };
    /// Spent by the step that strikes, which is const.
    mutable std::optional<Struck> kick_;
    std::vector<WorldForce> world_;
};

} // namespace whiteout::flakes

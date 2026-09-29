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
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/stages.h>

#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

class StagePhysics {
public:
    StagePhysics();
    ~StagePhysics();
    StagePhysics(const StagePhysics&) = delete;
    StagePhysics& operator=(const StagePhysics&) = delete;

    /// The hooks a `StageRunner` steps the host's stages through. They hold
    /// this object, which must outlive them.
    wem::StageHooks Hooks();

    // The Physics workspace's preview (WEM_PHYSICS_DESIGN.md §9). An export
    // uses none of it.

    /// @p rig stepped over @p pose by @p dt as a Ragdoll stage of its own,
    /// kept under @p key. The rig need not be the document's: one of id 0
    /// gathers the bodies no rig holds.
    bool StepPreview(const wem::Document& document, u32 model, u32 key, const wem::PhysicsRig& rig, f32 gravity,
                     wem::Pose& pose, f32 dt);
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
    /// Every rig forgotten: the next step builds them where the pose stands.
    void Clear();

private:
    struct Rig;
    bool Step(const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose, f32 dt);
    bool StepRig(const wem::Document& document, u32 model, const wem::PoseStage& stage, const wem::PhysicsRig& rig,
                 wem::Pose& pose, f32 dt);
    void Reset(u32 model, const wem::PoseStage& stage);
    void LayFloor(Rig& rig) const;
    void Pull(Rig& rig, const std::vector<u32>& nodes) const;
    /// @p dt into the accumulator, and the whole steps it holds taken: the
    /// bodies that follow driven to @p pose's frames of @p nodes, one each.
    void Advance(Rig& rig, const std::vector<u32>& nodes, const wem::Pose& pose, f32 dt) const;
    /// The dynamic bodies onto @p pose, weighed against the animation by
    /// @p weight, and every node they carry composed again.
    void WriteBack(const wem::Document& document, u32 model, const Rig& rig, wem::Pose& pose, f32 weight) const;

    /// By model and stage id: ids are a model's own.
    std::map<std::pair<u32, u32>, std::unique_ptr<Rig>> rigs_;
    std::optional<f32> floor_;
    std::optional<std::pair<u32, Vector3f>> grab_;
};

} // namespace whiteout::flakes

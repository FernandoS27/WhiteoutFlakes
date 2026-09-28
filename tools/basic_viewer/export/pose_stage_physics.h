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
// It sits in the conversion library because every export bakes through it;
// the editor's preview borrows it. Cloth is not built here: a Cloth stage
// previews as the animation, and an export reports it as not baked.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/stages.h>

#include <map>
#include <memory>
#include <utility>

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

private:
    struct Rig;
    bool Step(const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose, f32 dt);
    bool StepRig(const wem::Document& document, u32 model, const wem::PoseStage& stage, const wem::PhysicsRig& rig,
                 wem::Pose& pose, f32 dt);
    void Reset(u32 model, const wem::PoseStage& stage);

    /// By model and stage id: ids are a model's own.
    std::map<std::pair<u32, u32>, std::unique_ptr<Rig>> rigs_;
};

} // namespace whiteout::flakes

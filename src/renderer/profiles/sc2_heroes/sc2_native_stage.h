#pragma once
// ============================================================================
// What a host may do to StarCraft II's own stages beside reading them: pause
// one (`Actor::pausedNativeStages`), have it start again from the bones, and
// blow the cloth with its own air (`Actor::hostClothWorld`). The rigid-body
// and cloth stages implement it; the ticker asks for it by `dynamic_cast`, as
// it does WoW's ragdoll. Internal, like `Actor`: no binding sees it.
// ============================================================================

#include "renderer/model/native_stages.h"

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

class INativeStage {
public:
    virtual ~INativeStage() = default;

    /// Which bit of `Actor::pausedNativeStages` pauses this stage.
    virtual model::NativeStage Kind() const = 0;

    /// At its next run, every body back on its bone and at rest, kinematic or
    /// dynamic as its channel says: as at creation, so a stage resumed after a
    /// pause does not throw what it held from where it was left.
    virtual void Reseed() = 0;

    /// The host's air and kicks, or null for none; read at each run. Cloth only.
    virtual void SetHostWorld(const model::HostClothWorld* world) {
        (void)world;
    }
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

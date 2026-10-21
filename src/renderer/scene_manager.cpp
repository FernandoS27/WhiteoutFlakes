#include "renderer/scene_manager.h"

#include "renderer/model/model_instance.h"
#include "whiteout/flakes/model_source.h"
#if WDX_ENABLE_M2 && WDX_HAS_PHYSICS
#include "renderer/profiles/wow/wow_physics.h"
#endif

#include <cmath>

namespace whiteout::flakes::renderer {

using namespace ::whiteout::flakes::renderer::model;

void SceneManager::Update(f32 dtSec) {
    dtSec = EffectiveDt(dtSec);
    // As Actor::Advance does: whole milliseconds, the rest carried.
    if (dtSec > 0.0f) {
        const f32 exact = dtSec * 1000.0f + carryMs_;
        const i32 dtMs = static_cast<i32>(std::floor(exact + 0.5f));
        carryMs_ = exact - static_cast<f32>(dtMs);
        if (dtMs > 0)
            animationTimeMs_.fetch_add(dtMs);
    }

    // Advance each Unit actor's own playback clock. External actors are driven
    // by the host (Max plugin scrubs the timeline), and PE1/SPN/Attachment
    // children derive their cursor from wall-clock minus birth — neither path
    // touches Advance.
    for (auto& [h, mi] : actors_.All()) {
        if (mi->role != model::ActorRole::Unit)
            continue;
        mi->Advance(dtSec);
    }
}

#if WDX_ENABLE_M2
profiles::wow::WowPhysicsWorld* SceneManager::WowPhysics() {
#if WDX_HAS_PHYSICS
    if (!wowPhysics_)
        wowPhysics_ = std::make_shared<profiles::wow::WowPhysicsWorld>();
    return static_cast<profiles::wow::WowPhysicsWorld*>(wowPhysics_.get());
#else
    return nullptr;
#endif
}
#endif

} // namespace whiteout::flakes::renderer

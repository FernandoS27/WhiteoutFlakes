#pragma once

#include <string>
#include <vector>
#include "renderer/assets/asset_claim.h"
#include "types.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::effects {

class SpnSpawner {
public:
    explicit SpnSpawner(RenderService& rs) : rs_(rs) {}

    void Spawn(u32 parentActor, const std::string& mdxPath, const Matrix44f& parentNodeWorld,
               i32 nowMs);

    void Tick(i32 nowMs);

    void RemoveSpawnsOf(u32 parentActor);

    void Clear();

private:
    // Each spawn holds its child model from Spawn until the child expires. A
    // slot nothing holds is erased, so acquiring it afresh each tick queued a
    // new read every frame and never loaded.
    struct Pending {
        u32 parentActor;
        assets::AssetClaim model;
        Matrix44f parentWorld;
        i32 birthMs;
    };
    struct Active {
        u32 parentActor;
        u32 handle;
        i32 expiryMs;
        assets::AssetClaim model;
    };

    RenderService& rs_;
    std::vector<Pending> pending_;
    std::vector<Active> active_;
    // Discriminates same-parent SPN siblings in the draw trace. An SPN child
    // has no emitter or slot to name it by, and `handle` is not a recordable
    // identity; `pending_` drains in queue order so this counter is a function
    // of the scene, not of container iteration.
    i32 nextOrdinal_ = 0;
};

} // namespace whiteout::flakes::renderer::effects

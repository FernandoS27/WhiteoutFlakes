#pragma once

#include <cornflakes/interface/core/types.hpp>
#include <cornflakes/interface/sim/proximity_hash.hpp>
#include <cornflakes/interface/sim/spawn_event.hpp>
#include <cornflakes/interface/vm/bytecode_exec_context.hpp>
#include <cornflakes/interface/vm/register_value.hpp>

#include <span>

namespace whiteout::cornflakes {

class ISceneQuery;

/// An attribute the host set, in the field a layer binds it to.
struct LayerAttribute {
    u16 slot = 0xFFFFU; ///< 0xFFFF: the layer has no such field.
    RegisterValue value;
};

/// What every particle of a layer sees alike in one step.
struct LayerFrame {
    f32 dt = 0.0F;
    f32 sceneTime = 0.0F; ///< At the step's end.
    f32 effectAge = 0.0F;
    bool effectIsRunning = true;
    /// Local fix (B1): a particle `self.kill` ends evolves once more in the
    /// same frame, so its OnDeath fires.
    bool evolveOnDeath = false;

    Mat4x3 sceneL2W = Mat4x3::identity();
    std::span<const SceneCamera> cameras{};
    const ISceneQuery* sceneQuery = nullptr;
    const EffectMotion* motion = nullptr;

    f32 simLod = 0.0F;
    f32 simLodDistanceMin = 5.0F;
    f32 simLodDistanceMax = 200.0F;

    std::span<ProximityHash* const> spatialRead{};
    std::span<ProximityHash* const> spatialWrite{};
    std::span<const LayerAttribute> attributes{};

    SpawnEventQueue* spawnQueue = nullptr; ///< Null: what scripts kick is lost.
};

}

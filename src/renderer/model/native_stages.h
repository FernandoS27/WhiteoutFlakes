#pragma once
// What a host hands a format's own simulation through its actor: which stages
// to pause, and the cloth's air. Policy stays with the host; the renderer is
// never told why (the editor's Physics workspace runs its own simulation).

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::model {

/// The kinds of a format's own simulation a host can pause
/// (`Actor::pausedNativeStages`), a bit each.
enum class NativeStage : u8 {
    Rigid = 1u << 0,
    Cloth = 1u << 1,
};

/// A host's air and kicks for a model's own cloth (`Actor::hostClothWorld`),
/// in the model's space.
struct HostClothWorld {
    /// Off: the cloth runs as the model alone says.
    bool set = false;
    /// The air's velocity, model units a second, which a cloth's wind scale weighs.
    Vector3f wind{0.0f, 0.0f, 0.0f};
    struct Blast {
        Vector3f centre{0.0f, 0.0f, 0.0f};
        f32 radius = 0.0f;
        f32 strength = 0.0f; ///< Model units a second, which an explosion scale weighs.
    };
    /// Applied at the cloth's next step, then dropped.
    std::vector<Blast> blasts;
};

} // namespace whiteout::flakes::renderer::model

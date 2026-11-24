#pragma once

// ============================================================================
// What a StarCraft II or Heroes model's fired events do, as the game's
// dispatcher does them (sc2.i64 4.8, 0x100542F30): `Evt_Sound` plays a CSound
// of the game's data, `Evt_Splat` puts `Assets/Splats/<option>` down where the
// key is and `Evt_Spawn` its model path, and `Evt_MoviePause`, `Evt_MoviePlay`
// and `Evt_MovieRestart` work the model's videos. One per scene, as SpnSpawner.
//
// A spawned model lives as the game's EventSpawn and EventSplat actors do
// (core ActorData's ModelAnimationStyleOneShot): Birth, Stand once, Death,
// whichever it has, then it is gone.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <random>
#include <string>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::renderer {
class ISoundEmitter;
class RenderService;
} // namespace whiteout::flakes::renderer
namespace whiteout::flakes::renderer::model {
struct EventObjectConfig;
}

namespace whiteout::flakes::renderer::effects {

class Sc2EventPlayer {
public:
    explicit Sc2EventPlayer(RenderService& rs) : rs_(rs) {}

    /// A key of @p cfg was crossed on @p actor's clock: do its event, with its
    /// model space at @p world.
    void Fire(u32 actor, const model::EventObjectConfig& cfg, const Matrix44f& world, i32 nowMs,
              ISoundEmitter* sounds);

    /// Move each spawned model on through its animations, and take away the
    /// ones that have played them all.
    void Tick(i32 nowMs);

    void RemoveSpawnsOf(u32 parentActor);
    void Clear();

private:
    void PlaySound(const std::string& id, const Matrix44f& world, ISoundEmitter& sounds);
    void Spawn(u32 parent, const std::string& path, const Matrix44f& world, i32 nowMs);
    void ReportOnce(const std::string& what);

    // A spawned model's animations, each on the scene clock from `startMs`.
    struct Part {
        i32 sequence = 0;
        i32 startMs = 0;
        i32 lengthMs = 0;
    };
    struct Spawned {
        u32 parent = 0;
        u32 handle = 0;
        std::vector<Part> parts;
        usize at = 0;
    };

    RenderService& rs_;
    std::vector<Spawned> spawned_;
    std::unordered_set<std::string> reported_;
    std::mt19937 rng_{0x5C2u};
};

} // namespace whiteout::flakes::renderer::effects

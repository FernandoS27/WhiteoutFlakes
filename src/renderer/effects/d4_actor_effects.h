#pragma once

// ============================================================================
// D4ActorEffects — a Diablo IV actor's effects in the scene (plan P7.2-P7.3).
//
// At its first frame the actor plays what its creation starts (message 1000)
// and its look's material groups; each clip plays its permutation's group as
// it starts, a looping clip once a lap, ending it with `eOnAnimationEnd` when
// the actor leaves the clip (with the viewer's event playback on, as D3's
// attachments). D4EffectPlayer times them; this makes what they start.
//
// Particle systems are made from the entries the model adapter read at load,
// so a play never reads a file. Each hangs on its hardpoint as
// `ApplyD4ParticleFrames` places it every frame; an unknown link falls back to
// `default`, then to the model root. Lights ride their hardpoint the same way,
// placed by Place for the shading to gather, and a trail's and a rope's links
// the same way. An actor payload is a child actor the scene makes, rides and
// deletes as the requests here ask (TakeActorRequests).
// ============================================================================

#include "renderer/effects/d4_effect_light.h"
#include "renderer/effects/d4_effect_player.h"
#include "renderer/particle/base/emitter_desc.h"

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class D4ModelAdapter;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}
namespace whiteout::flakes::renderer::particle {
class ParticleService;
namespace d4 {
class Emitter;
}
} // namespace whiteout::flakes::renderer::particle

namespace whiteout::flakes::renderer::effects {

/// @brief Particle system @p particle of @p adapter (ParticleEntry) as an
///        emitter, its material bound: a `.prt` opened alone, or an effect's.
std::unique_ptr<particle::d4::Emitter> MakeD4Emitter(const io::D4ModelAdapter& adapter, usize particle, u32 seed);

class D4ActorEffects {
public:
    /// @brief Play @p adapter's effects; @p allocHandle mints the handles a
    ///        mesh system's models take.
    void Bind(std::shared_ptr<io::D4ModelAdapter> adapter, u32 seed, std::function<u32()> allocHandle);
    bool Empty() const {
        return adapter_ == nullptr;
    }

    /// @brief One frame at scene time @p sceneMs: the actor plays @p activeSeq
    ///        at @p localTimeMs; @p clips plays its clips' groups.
    void Tick(model::Actor& actor, i32 activeSeq, i32 localTimeMs, i32 sceneMs, bool clips,
              particle::ParticleService& particles);

    const D4EffectPlayer& Player() const {
        return player_;
    }
    /// @brief Play what message @p key starts, at the next Tick (Look ▸ Effects).
    void PlayMessage(i32 key) {
        messages_.push_back(key);
    }

    /// @brief Put the lights in the world: each on its node of
    ///        @p boneWorld under the actor's scaled @p world.
    void Place(const std::vector<Matrix44f>& boneWorld, const Matrix44f& world);
    /// @brief The lights as Place put them, in the order they started.
    const std::vector<D4WorldLight>& Lights() const {
        return placed_;
    }

    /// @brief What an effect asks of an actor payload, which only the scene
    ///        can make: spawn it, stop it following, or delete it.
    struct ActorRequest {
        enum class Kind : u8 { Spawn, Detach, Destroy };
        Kind kind = Kind::Spawn;
        u32 object = 0;
        u32 handle = 0; ///< Detach and Destroy: the child
        i32 snoId = -1;
        u32 lookHash = 0;
        std::optional<u32> shaderMapState;        ///< D4ModelAdapter::PayloadState
        i32 node = -1;                            ///< the owner's node it rides
        Matrix44f offset = Matrix44f::identity(); ///< inside the node's world, its scale in it
        bool detached = false;                    ///< placed there once
    };
    std::vector<ActorRequest> TakeActorRequests() {
        return std::exchange(actorRequests_, {});
    }
    /// @brief The scene made @p object's actor @p handle (0: it could not),
    ///        which winds down over @p outroSeconds.
    void NoteActorSpawned(u32 object, u32 handle, f32 outroSeconds);

private:
    class Host;
    struct Object {
        i32 emitterId = -1;
        particle::ParticleOutput output = particle::ParticleOutput::Billboard;
        i32 def = -1; ///< a trail's or rope's definition, for its cap
    };
    struct LightObject {
        D4EffectLight light;
        i32 node = -1;
        Matrix44f offset = Matrix44f::identity(); ///< inside the node's world
        f32 scale = 1.0f;
        bool detached = false;
        bool placed = false;
        Matrix44f frame = Matrix44f::identity(); ///< where it was last put
    };
    struct ActorObject {
        u32 handle = 0; ///< 0 until the scene makes it
        bool failed = false;
        f32 age = 0.0f;
        f32 life = 0.0f;        ///< a SpawnObject's; 0 it stays
        f32 outroLength = 0.0f; ///< the materials' longest outro
        f32 outroAge = -1.0f;   ///< -1 before its outro
    };

    std::shared_ptr<io::D4ModelAdapter> adapter_;
    std::function<u32()> allocHandle_;
    D4EffectPlayer player_;
    std::unordered_map<u32, Object> objects_;
    /// By object, kept in start order so the shading's pick is stable.
    std::vector<std::pair<u32, LightObject>> lights_;
    std::vector<D4WorldLight> placed_;
    std::vector<std::pair<u32, ActorObject>> actors_;
    std::vector<ActorRequest> actorRequests_;
    /// Asks the scene to delete it, or drops its spawn when not made yet.
    std::vector<std::pair<u32, ActorObject>>::iterator RemoveActor(std::vector<std::pair<u32, ActorObject>>::iterator it);
    std::vector<i32> messages_;
    u32 nextObject_ = 1;
    /// Past any id a `.prt` opened alone takes.
    i32 nextEmitterId_ = 1 << 20;
    bool started_ = false;
    bool creating_ = false; ///< in the first frame's plays, which warm a rope up
    i32 prevSceneMs_ = 0;
    i32 prevSeq_ = -1;
    i32 prevLocalMs_ = 0;
    u32 clipInstance_ = 0;
};

} // namespace whiteout::flakes::renderer::effects

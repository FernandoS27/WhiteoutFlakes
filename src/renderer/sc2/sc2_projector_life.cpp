#include "renderer/sc2/sc2_projector_life.h"

#include <algorithm>

namespace whiteout::flakes::renderer::sc2 {

namespace {

// A splat a projector toggled faster than its decay leaves behind; past this
// many the oldest goes.
constexpr std::size_t kMaxSplats = 16;

// [0, 1) from a projector's seed and its spawn count.
f32 Unit(u32 seed, u32 spawn, u32 salt) {
    u32 h = seed * 0x9E3779B1u ^ (spawn + 0x7F4A7C15u) * 0x85EBCA77u ^ salt * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<f32>(h >> 8) * (1.0f / 16777216.0f);
}

f32 Lerp(f32 a, f32 b, f32 t) {
    return a + (b - a) * std::clamp(t, 0.0f, 1.0f);
}

} // namespace

void StepSc2ProjectorLife(Sc2ProjectorLife& life, const model::FrameState::ProjectorState* state, f32 dt,
                          const Matrix44f& world, u32 seed, std::vector<model::FrameState::ProjectorState>& out) {
    if (!state) {
        life = {};
        return;
    }
    const auto& p = *state;
    // A terrain bake is laid into the terrain; nothing spawns or fades it.
    if (p.terrainBake) {
        life = {};
        out.push_back(p);
        return;
    }
    const auto spawn = [&](Sc2Splat::Phase phase) {
        Sc2Splat s;
        s.phase = phase;
        s.attack = p.attack + Unit(seed, life.spawns, 1) * p.attackRandom;
        s.decay = p.decay + Unit(seed, life.spawns, 2) * p.decayRandom;
        if (p.isStatic)
            s.frozen = p.transform * Matrix44f::inverse(world);
        if (life.splats.size() >= kMaxSplats)
            life.splats.erase(life.splats.begin());
        life.splats.push_back(s);
        ++life.spawns;
    };

    for (auto it = life.splats.begin(); it != life.splats.end();) {
        Sc2Splat& s = *it;
        s.t += dt;
        if (s.phase == Sc2Splat::Phase::Attack && s.t >= s.attack) {
            s.phase = Sc2Splat::Phase::Held;
            s.t = 0.0f;
        }
        if (s.phase == Sc2Splat::Phase::Decay && s.t >= s.decay)
            it = life.splats.erase(it);
        else
            ++it;
    }

    if (!life.seen) {
        // Already on as the model opens: shown whole, not faded in.
        if (p.on)
            spawn(Sc2Splat::Phase::Held);
    } else if (p.on && !life.on) {
        spawn(Sc2Splat::Phase::Attack);
    } else if (!p.on && life.on) {
        std::erase_if(life.splats, [](const Sc2Splat& s) {
            return s.phase != Sc2Splat::Phase::Decay && s.decay < 0.01f;
        });
        for (Sc2Splat& s : life.splats) {
            if (s.phase != Sc2Splat::Phase::Decay) {
                s.phase = Sc2Splat::Phase::Decay;
                s.t = 0.0f;
            }
        }
    }
    life.seen = true;
    life.on = p.on;

    for (const Sc2Splat& s : life.splats) {
        model::FrameState::ProjectorState drawn = p;
        // The game's decay starts from alphaMid whenever it is cut short.
        if (s.phase == Sc2Splat::Phase::Attack)
            drawn.alpha = s.attack > 0.0f ? Lerp(p.alphaInit, p.alpha, s.t / s.attack) : p.alpha;
        else if (s.phase == Sc2Splat::Phase::Decay)
            drawn.alpha = Lerp(p.alpha, p.alphaEnd, s.t / s.decay);
        drawn.alpha = std::clamp(drawn.alpha, 0.0f, 1.0f);
        if (p.isStatic)
            drawn.transform = s.frozen * world;
        out.push_back(drawn);
    }
}

} // namespace whiteout::flakes::renderer::sc2

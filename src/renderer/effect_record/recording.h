#pragma once

// ============================================================================
// What an effect drew, frame by frame (WC3_CORN_TO_SC2_PLAN.md P0.3): per layer,
// every live particle's drawn fields in world space, its id and its parent's,
// its life ratio, and the births and deaths of the frame. The cornflakes
// recorder and the StarCraft II recorder write the same shape, so the crossing
// is checked by comparing two of them (gate G3).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <string>
#include <vector>

namespace whiteout::flakes::effect_record {

/// The drawn fields a recording keeps, by what the renderer reads them as.
enum class Stream : u8 { Position, Size, Size2, Color, Rotation, TextureID, Axis0, Axis1, Orientation, TextureU, Count };
inline constexpr std::size_t kStreamCount = static_cast<std::size_t>(Stream::Count);
const char* StreamName(Stream s);

using Lanes = std::array<f32, 4>;

struct Particle {
    u64 id = 0;
    u64 parent = 0;
    f32 lifeRatio = 0.0f;
    /// Seconds, from the inverse life the particle carries; infinite when
    /// immortal.
    f32 life = 0.0f;
    std::array<Lanes, kStreamCount> v{};
    /// Which streams are set (bit per Stream).
    u32 has = 0;
    bool enabled = true;

    const Lanes& operator[](Stream s) const {
        return v[static_cast<std::size_t>(s)];
    }
    bool Has(Stream s) const {
        return (has & (1u << static_cast<u32>(s))) != 0;
    }
};

struct LayerFrame {
    std::vector<Particle> particles;
    u32 births = 0;
    std::vector<u64> deaths;
};

struct Frame {
    f32 time = 0.0f;
    /// The emitter, local → world: rows of rotation, translation in [3].
    std::array<std::array<f32, 4>, 3> emitter{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    std::vector<LayerFrame> layers;
};

struct LayerInfo {
    std::string name;
    bool drawn = false;     ///< Has a renderer that draws.
    u32 renderers = 0;
    u32 fields = 0;         ///< Its `Fields[]` count, for matching a reader's layer.
    std::string diffuse;    ///< The first renderer's texture.
    u32 blend = 0;
    u32 billboard = 0;
};

struct Recording {
    std::string source;
    u64 seed = 0;
    f32 dt = 1.0f / 30.0f;
    std::vector<LayerInfo> layers;
    std::vector<Frame> frames;
    /// The runtime's simulation level of detail, as last seen (D§3.3).
    f32 simLod = 0.0f;
    /// What the runtime reported (the first 16).
    std::vector<std::string> issues;

    /// Births of @p layer in each frame.
    std::vector<u32> BirthsPerFrame(std::size_t layer) const;
    u64 Births(std::size_t layer) const;
    /// Most particles alive at once.
    std::size_t PeakAlive(std::size_t layer) const;
    /// A byte image of everything recorded, for determinism checks.
    std::vector<u8> Bytes() const;
};

/// Every particle of @p layer as the frame it first appears in holds it: what
/// it was born with, give or take its first step.
std::vector<Particle> FirstSeen(const Recording& r, std::size_t layer);

/// Every particle of @p layer in every frame, with the life ratio it had.
std::vector<const Particle*> AllSeen(const Recording& r, std::size_t layer);

} // namespace whiteout::flakes::effect_record

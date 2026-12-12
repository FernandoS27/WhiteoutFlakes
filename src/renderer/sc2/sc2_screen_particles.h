#pragma once

// StarCraft II's screen-space particles (PAR_ bits 29 and 30), as the game
// draws them with post-processing at Ultra (the `ssparticles` option). An
// emitter with bit 29 draws into display list 14, one with bit 30 into list
// 15, never into the colour pass (`CParticleSystem::Draw`, 0x102931E24). Each
// list is cut into runs; a run's particles are drawn into a cleared off-screen
// target against the scene's depth, and composited over the scene by
// PostProcessQuad's screen-space particle mode (`sub_102976500`). This file is
// the CPU half: the runs and their constants.

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::sc2 {

/// The off-screen pass an emitter draws into: list 14 (bit 29, checked first)
/// keeps all four channels; list 15 (bit 30) writes alpha alone and fills the
/// cut-out with its material's first texture laid over the screen.
enum class Sc2ScreenLayer : u8 { None = 0, Threshold = 14, Texture = 15 };

/// What one emitter hands its list this frame (`CParticleSystem` +0x384..+0x3A0,
/// sampled by `UpdateAnimatedParams`).
struct Sc2ScreenItem {
    f32 alphaThreshold = 0.0f; ///< Out of 255; 0 means the game's floor
    bool lit = false;          ///< `LitParts`: the composite adds the ambient
    u64 texture = 0;           ///< The material's first texture, compared by identity
    Vector2f uvOffset{0, 0};
    Vector3f uvAngle{0, 0, 0}; ///< Radians
    Vector2f uvTiling{0, 0};
};

/// One run: consecutive items drawn into one off-screen target and composited
/// once, with the constants the composite reads.
struct Sc2ScreenRun {
    u32 first = 0;
    u32 count = 0;
    f32 threshold = 0.0f; ///< `p_fParticleThreshold`
    bool lit = false;     ///< `p_vParticleAmbientLight` is the ambient, else zero
    /// List 15 only: the item whose texture the composite samples, whether it
    /// wraps (sampler 9) or clamps (sampler 2), and `p_mParticleTextureTransform`.
    u32 textureItem = 0;
    bool wrap = false;
    f32 transform[2][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}};
};

/// The threshold the composite steps alpha at: the item's over 255, or 0.001
/// when it has none (`sub_102972C00`).
f32 Sc2ScreenThreshold(f32 alphaThreshold);

/// `p_mParticleTextureTransform` from an item's UV offset, angles and tiling
/// (`sub_1028ABF50` without its two flags): about the texture's centre, the
/// offset first, then the three turns, then the tiling. Rows are the 4x4's
/// first two columns, applied as `mul(m, float4(u, v, 0, 1))`.
void Sc2ScreenTextureTransform(const Vector2f& offset, const Vector3f& angle, const Vector2f& tiling,
                               f32 out[2][4]);

/// Whether @p next joins @p prev's run in list 15 (`sub_102976C80`). The same
/// texture is required; past that the game's test lets an item in when any of
/// the offset, angles or tiling are all below or all above the run's, or when
/// the threshold and the lit flag match.
bool Sc2ScreenJoinsTextureRun(const Sc2ScreenItem& prev, const Sc2ScreenItem& next);

/// List 14's runs: consecutive items with the same threshold and lit flag.
std::vector<Sc2ScreenRun> Sc2ThresholdRuns(std::span<const Sc2ScreenItem> items);

/// List 15's runs (`sub_102972E80`). A run takes its texture transform from its
/// first item. Every run but the list's last clamps its texture, takes its first
/// item's threshold and composites unlit; the last wraps, and takes the
/// threshold, texture and lit flag of the list's last item.
std::vector<Sc2ScreenRun> Sc2TextureRuns(std::span<const Sc2ScreenItem> items);

} // namespace whiteout::flakes::renderer::sc2

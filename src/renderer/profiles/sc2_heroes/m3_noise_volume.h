#pragma once

// The volumes StarCraft II generates for a layer whose `pocTexture` is set: the
// model texture loader (4.8 0x1028FB030) asks the cache (0x1028C0660) for one in
// place of a file. Only a VON_'s noise maps can read one (psvolume.fx declares
// them 3D; every MAT_ layer is 2D). Type 1 is the "Noise volume", 32^3 random
// RGBA (0x1028C0490); type 2 the "3d perlin noise", 64 x 64 x 32 grey from the
// layer's noiseAmplitude and noiseFrequency (0x1028C08D0); any other is none.

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

struct M3NoiseVolume {
    u32 width = 0;
    u32 height = 0;
    u32 depth = 0;
    /// x fastest, then y, then z; four bytes a voxel.
    std::vector<u8> rgba;
};

/// @brief pocTexture 1. The game draws its bytes from the global random
///        stream; these come from a fixed one.
M3NoiseVolume M3RandomNoiseVolume();

/// @brief pocTexture 2: octaves of Ken Perlin's noise, the first weighted by
///        @p amplitude and each next by @p persistence times the last. The
///        game seeds the table from the clock; this seeds it with 0, as the
///        game's global table is.
M3NoiseVolume M3PerlinNoiseVolume(f32 amplitude, f32 persistence);

/// @brief @p volume's slices laid side by side, @p columns to a row, in a 2D
///        RGBA8 image (width x columns by height x rows): the renderer has no
///        3D textures, so the shader filters this by hand.
u32 M3NoiseAtlasColumns(u32 depth);
std::vector<u8> M3NoiseAtlas(const M3NoiseVolume& volume, u32 columns);

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

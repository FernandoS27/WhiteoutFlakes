#pragma once

// D2rHairTable — a Diablo II Resurrected hair material's lighting table, with
// the mips the game builds for it.
//
// A hair material's `ReflectanceTexture` names a baked 64^3 A16B16G16R16F
// volume under `data/hd/global/textures/hair/`: one scattering event by the
// azimuth between light and eye (x) and the eye's (y) and the light's (z)
// longitudinal angles; rgb the lobes the fibre colours, a the white one. The
// game copies it into mip 0 of a six-mip volume and fills mips 1-5 with
// `cs_generate_hair_mips_c`: each one the mip above scattered once more
// through mip 0, eased back toward mip 0 by exp(-SelfShadowing / 2). The hair
// program then reads deeper mips for strands nearer the root.

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

struct D2rHairTable {
    static constexpr u32 kSize = 64;
    static constexpr u32 kMips = 6;
    /// Mip m: (kSize >> m)^3 RGBA texels, x fastest, then y, then z.
    std::array<std::vector<f32>, kMips> mips;

    static constexpr u32 SizeOf(u32 mip) {
        return kSize >> mip;
    }
};

/// @brief Decode @p dds, a 64^3 A16B16G16R16F volume, and build its mips as
///        the game does for a material's @p selfShadowing. Null, with
///        @p error, for any other file.
std::shared_ptr<const D2rHairTable> BuildD2rHairTable(std::span<const u8> dds, f32 selfShadowing,
                                                      std::string* error = nullptr);

/// @brief @p table as a 64-layer 2D array of half floats, layer-major with
///        each layer's mips in order: layer z's mip m is the volume's mip m
///        slice z (zero past that mip's depth). The viewer has no volume
///        textures; the hair program blends layers itself.
std::vector<u16> D2rHairTableLayers(const D2rHairTable& table);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// A texture an agent brings in (MCP_SERVER_PLAN.md M5.3): a picture read from
// disk, or a flat or gradient one made here, checked for the sizes the games
// take and encoded as the container the profile reads.
// ============================================================================

#include "texture_codec.h"

#include "whiteout/flakes/types.h"

#include <whiteout/textures/texture.h>

#include <string>
#include <string_view>

namespace whiteout::flakes {

/// Empty when @p width x @p height is a size the games take: powers of two,
/// 4096 at most. Otherwise why not, naming the nearest sizes that are.
std::string TextureSizeProblem(u32 width, u32 height);

/// A @p width x @p height RGBA8 texture of @p from, or with @p gradient one from
/// @p from to @p to, top to bottom when @p vertical, else left to right.
/// Colours are 0 to 1.
::whiteout::textures::Texture MakeFlatTexture(u32 width, u32 height, const Vector4f& from, const Vector4f& to,
                                              bool gradient, bool vertical);

/// @p source as the container @p extension names: ".blp" is classic Warcraft
/// III's BLP1, ".dds" the BC1/BC3 Reforged reads. Its size is checked first.
EncodedTexture EncodeImportedTexture(const ::whiteout::textures::Texture& source, std::string_view extension);

} // namespace whiteout::flakes

#pragma once

// An Overwatch texture is a header file (type 004), which may hold the small
// mips, and up to three payload files (04D) with the large ones, whose GUIDs
// follow from the texture's own. As with Diablo IV's (d4/d4_texture.h) the pump
// reads them all where the provider can be asked and hands the decoder one
// buffer.

#include "whiteout/flakes/types.h"

#include <whiteout/textures/texture.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

/// @brief Whether @p path names an Overwatch texture's header file.
bool OwIsTexturePath(std::string_view path);

/// @brief A texture's files as one buffer, read through @p provider from the
///        header's path; nullopt when the header is missing. A payload the
///        install cannot give is left out, and the texture is then a smaller
///        one. @p header is the header file when the caller has read it already.
///        Synchronous: call it where the provider may be read (its pump).
std::optional<std::vector<u8>> OwReadTexture(IContentProvider& provider, std::string_view path,
                                             std::span<const u8> header = {});

/// @brief Whether @p bytes are what OwReadTexture made.
bool OwIsTextureBundle(std::span<const u8> bytes);

/// @brief A bundle decoded, its whole mip chain; nullopt for any other buffer
///        or when the parse fails.
std::optional<textures::Texture> OwDecodeTexture(std::span<const u8> bundle);

} // namespace whiteout::flakes::io

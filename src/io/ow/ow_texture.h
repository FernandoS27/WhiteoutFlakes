#pragma once

// An Overwatch texture is a header file (type 004), which may hold the small
// mips, and up to three payload files (04D) with the large ones, whose GUIDs
// follow from the texture's own. As with Diablo IV's (d4/d4_texture.h) the pump
// reads them all where the provider can be asked and hands the decoder one
// buffer.
//
// A stack is several textures in one, a layer each, which no file is: the small
// patterns of a surface, which the game copies into one array as it loads them. Its
// path names them all. A texture of many layers makes one by itself; or a pile, its
// layers under one another, for a shader that has no register left for an array. And
// numbers are a texture whose texels are whole ones, as the game's own programs read them.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>
#include <whiteout/textures/texture.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

/// @brief Whether @p path names an Overwatch texture's header file, or what is made of some.
bool OwIsTexturePath(std::string_view path);

/// @brief The path of the stack of @p layers.
std::string OwStackPath(std::span<const models::ow::Guid> layers);
std::string OwPilePath(models::ow::Guid texture);
std::string OwNumbersPath(models::ow::Guid texture);
bool OwIsStackPath(std::string_view path);
/// @brief Whether @p path is one of the three. There is no file to read: OwReadTexture
///        takes it whole.
bool OwIsMadePath(std::string_view path);

/// @brief A texture's files as one buffer, read through @p provider from the
///        header's path; nullopt when the header is missing. A payload the
///        install cannot give is left out, and the texture is then a smaller
///        one. Of a stack every layer must be there. @p header is the header file when
///        the caller has read it already.
///        Synchronous: call it where the provider may be read (its pump).
std::optional<std::vector<u8>> OwReadTexture(IContentProvider& provider, std::string_view path,
                                             std::span<const u8> header = {});

/// @brief Whether @p bytes are what OwReadTexture made.
bool OwIsTextureBundle(std::span<const u8> bytes);
/// @brief Whether they are a stack's.
bool OwIsStackBundle(std::span<const u8> bytes);
/// @brief Whether they are of whole numbers, which decode as RGBA8.
bool OwIsNumbersBundle(std::span<const u8> bytes);

/// @brief A bundle decoded, its whole mip chain; nullopt for any other buffer
///        or when the parse fails. A stack is an array of at least two layers, all of
///        the size of the smallest.
std::optional<textures::Texture> OwDecodeTexture(std::span<const u8> bundle);

} // namespace whiteout::flakes::io

#pragma once

// A Diablo IV texture is three files: the meta `.tex` (the description), and
// its mips in the `payload` tier (the large ones) and the `paylow` tier (the
// small ones); either payload may be absent. The texture pump reads all three
// where the provider can be asked, and hands the decoder one buffer, so the
// decode itself does no IO and runs on any thread.

#include "whiteout/flakes/types.h"

#include <whiteout/textures/texture.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

/// @brief A Diablo IV meta `.tex`, by its header (what tex::Parser calls
///        Diablo4MetaTex).
bool D4IsMetaTexture(std::span<const u8> bytes);

struct D4TextureParts {
    std::span<const u8> meta, payload, paylow;
};

/// @brief The three files as one buffer, for D4UnbundleTexture.
std::vector<u8> D4BundleTexture(std::span<const u8> meta, std::span<const u8> payload,
                                std::span<const u8> paylow);
/// @brief The three files of a bundle; nullopt for any other buffer.
std::optional<D4TextureParts> D4UnbundleTexture(std::span<const u8> bytes);
/// @brief A bundle decoded, its whole mip chain; nullopt for any other buffer
///        or when the parse fails.
std::optional<textures::Texture> D4DecodeTexture(std::span<const u8> bundle);

/// @brief A texture's bundle, read through @p provider from the meta file's
///        path; nullopt when the meta is missing or not a Diablo IV `.tex`.
///        @p meta is the meta file when the caller has read it already.
///        Synchronous: call it where the provider may be read (its pump).
std::optional<std::vector<u8>> D4ReadTexture(IContentProvider& provider, std::string_view metaPath,
                                             std::span<const u8> meta = {});

} // namespace whiteout::flakes::io

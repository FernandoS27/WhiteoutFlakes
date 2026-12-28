#pragma once

// Overwatch's storage names.
//
// A file has a 64-bit GUID and no name: `contentmanifestfiles\windows-rdev\
// 0d000000000002b1.model`, where the folder is the region's manifest and a
// localized file has `<locale>\text\` before the GUID. The GUID says what kind
// of file it is. The extension is this program's own, for what picks a reader by
// it: a read of the storage leaves it out (OwLookupPath).

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>

#include <string>
#include <string_view>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

/// The region whose files are read. The others hold the same game again, with
/// a few hundred files of their own.
inline constexpr std::string_view kOwRegion = ow::kGlobalRegion;

/// @brief Whether @p path is a file of an Overwatch manifest, with either
///        separator and in any case. No other game's storage has the folder.
bool OwIsCascPath(std::string_view path);

/// @brief Whether it is one of @p region's, among the game's regions.
bool OwIsOfRegion(std::string_view path, std::string_view region);

/// @brief The GUID of a path OwIsCascPath takes, 0 for any other.
ow::Guid OwGuidOfPath(std::string_view path);

/// @brief A path OwIsCascPath takes as the storage is asked for it: with no
///        extension, since it refuses any but the game's own.
std::string_view OwLookupPath(std::string_view path);

/// @brief The storage path of @p guid, with an extension for the kind of file.
std::string OwAssetPath(ow::Guid guid);

/// @brief The extension OwAssetPath gives @p guid's kind of file, with its dot.
const char* OwExtensionOf(ow::Guid guid);

/// @brief The storage path of text @p guid, or of a texture with words in it, in
///        @p locale (`enus`).
std::string OwTextPath(ow::Guid guid, std::string_view locale);

/// @brief The locale of a localized text's path, empty for any other path.
std::string OwLocaleOfPath(std::string_view path);

/// @brief Where a browser shows a model, a skin or a texture: a folder by kind, then
///        one by the GUID's index, so that none holds thousands. Empty for a
///        kind that is not browsed by GUID.
std::string OwDisplayPath(ow::Guid guid);

} // namespace whiteout::flakes::io

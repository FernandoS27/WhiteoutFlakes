#pragma once

// Diablo IV's storage names.
//
// Every file sits under the `base:` root, by tier, group folder and name:
// `base:meta\Actor\fallen_shaman.acr`, with bulk data at the same place under
// `base:payload\` (`paymed\`, `paylow\` for lower tiers). The lookup ignores
// case and slash direction, and listings come lower case with `/`.

#include <whiteout/sno/sno_types.h>

#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// The root every name in Diablo IV's storage starts with.
inline constexpr std::string_view kD4CascRoot = "base:";

/// @brief Whether @p path starts with the storage's root, in any case. No
///        other game's storage names a file under it.
bool D4IsCascPath(std::string_view path);

/// @brief The group a storage path's folder names (`base:meta\Actor\x.acr` is
///        Actor), checked against its extension; None for anything else.
sno::SnoGroup D4GroupOfPath(std::string_view path);

/// @brief The file's name without folder or extension (`fallen_shaman`).
std::string D4NameOfPath(std::string_view path);

/// @brief The same file in another tier (`payload`, `paymed`, `paylow`):
///        `base:meta\Texture\x.tex` becomes `base:payload\Texture\x.tex`.
///        Empty when @p path has no tier after the root.
std::string D4TierPath(std::string_view path, std::string_view tier);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// Diablo IV's names in words: a hardpoint's, which the files hold as a hash,
// and what a clip does, by the name of the power it plays under. Both tables
// come from a census of the installed game (`[.d4-names]`, pbr_export_test).
// ============================================================================

#include "io/wem/wem_export.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// @brief `HP_head` for its hash, `default` for the model's origin; empty for
///        one whose name is not known. The hash ignores case.
std::string_view D4HardpointName(u32 hash);

/// @brief A hardpoint's name in the words Warcraft III's attachment points are
///        named in: `HP_leftHand` -> `Hand Left Ref`, `default` -> `Origin Ref`.
///        Empty for a name that is no hardpoint's.
std::string D4HardpointWords(std::string_view name);

/// @brief What a clip named @p name does (`AnimKey_Walk`, `fallen_shaman_attk`).
///        One played from another anim set (`AnimKey_Walk (Bow)`) does nothing
///        a game should pick on its own.
DiabloClipIntent D4ClipIntentOf(std::string_view name);

/// @brief Whether @p name is one of the game's own movement keys (`AnimKey_*`):
///        what plays without a power asking for it.
bool IsD4AnimKey(std::string_view name);

} // namespace whiteout::flakes::io

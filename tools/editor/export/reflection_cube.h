#pragma once

// ============================================================================
// What a surface reflects in the game it comes from, as a cube for a game whose
// materials name their own (StarCraft II). Both sources light by a cube whose
// chain is its roughness blur, in high dynamic range: it is brought to 8 bits
// here, as bright as the probe the Warcraft III conversion writes.
// ============================================================================

#include "baked_texture.h"
#include "source_game.h"

#include "whiteout/flakes/types.h"

#include <optional>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// @brief What @p game's materials reflect, a face's +Z up, every blur level
///        kept: Diablo IV's sky in its default weather at noon, the cube of the
///        map the viewer lights an Overwatch hero by. Nothing when @p provider
///        has none.
std::optional<BakedTexture> ReflectionCube(SourceGame game, io::IContentProvider* provider);

} // namespace whiteout::flakes

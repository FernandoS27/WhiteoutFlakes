#pragma once

// Skin, hair and eyes for the export's composed maps: what their programs make
// of the game's maps, the colours the outfit chose (d4_persona.h) and the
// material's own, which no single map of the game's holds.

#include "io/d4/d4_model_adapter.h"
#include "whiteout/flakes/types.h"

#include <whiteout/textures/texture.h>

#include <optional>

namespace whiteout::flakes::io::d4_export {

class MapCache;

/// A body material's maps, all in the mesh's own UV.
struct ComposedBody {
    std::optional<::whiteout::textures::Texture> albedo; ///< sRGB
    /// Linear: occlusion, roughness, metal. None where no map moves them: the
    /// two factors hold everywhere.
    std::optional<::whiteout::textures::Texture> orm;
    f32 roughness = 1.0f;
    f32 metal = 0.0f;
    bool cut = false;   ///< The albedo's alpha is the hair's coverage, cut at a half
    bool glows = false; ///< It has a glow, which these maps leave out
};

/// @brief Whether @p entry is hair or fur: the view dithers its coverage
///        against noise, which a cut at a half stands for.
bool IsHair(const D4ModelAdapter::MaterialEntry& entry);

/// @brief @p entry of @p adapter composed; none when no body program draws it.
std::optional<ComposedBody> ComposeBody(const D4ModelAdapter& adapter, const D4ModelAdapter::MaterialEntry& entry,
                                        MapCache& maps);

} // namespace whiteout::flakes::io::d4_export

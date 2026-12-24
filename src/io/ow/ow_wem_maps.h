#pragma once

// ============================================================================
// Overwatch's maps as the PBR slots of a WEM document mean them.
//
// A document of an Overwatch model names the game's own files. Its normal maps
// are stereographic, its packed map is reflectance and glossiness where the slot
// says occlusion, roughness and metal, and a base colour's alpha is occlusion. A
// section says so by its marks, and what draws or writes the document has the
// maps restated first: ow_standard.slang's reading of them, as pixels.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/textures/texture.h>

#include <functional>
#include <optional>
#include <string>

namespace whiteout::models::wem {
class Diagnostics;
}

namespace whiteout::flakes::io {

class IContentProvider;

/// The names of a section's marks (wem::NativeBag).
namespace ow_marks {
inline constexpr const char* kKind = "owKind"; ///< OwSurfaceDesc::Kind; every section has it.
/// Occlusion: the UV set it is laid out on, the first being 1. The text is its
/// map, none for the base colour's alpha.
inline constexpr const char* kOcclusion = "owOcclusion";
/// Opacity: as occlusion's, where the text's map has it in its red. 0 is the
/// first set too.
inline constexpr const char* kOpacity = "owOpacity";
inline constexpr const char* kGlowMask = "owGlowMask"; ///< The emissive map scales the base colour.
inline constexpr const char* kAddedColor = "owAddedColor"; ///< The text is a map to add to the base colour.
inline constexpr const char* kDye = "owDye"; ///< The text is OwDyeText's.
inline constexpr const char* kDyeMask = "owDyeMask"; ///< The text is the map of how much each dye takes.
} // namespace ow_marks

/// @brief A map to put in a document.
struct OwMadeMap {
    enum class Holds : u8 {
        Color, ///< sRGB, and the opacity in alpha.
        Normal,
        Orm,
        Glow, ///< sRGB.
    };
    Holds holds = Holds::Color;
    std::string stem;   ///< A name for it.
    std::string recipe; ///< All it is made of: equal recipes are equal pixels.
    /// Makes the pixels, RGBA8; nothing when a file it is made of does not read.
    std::function<std::optional<textures::Texture>()> pixels;
};
/// @brief Puts a map in the document and returns its texture there, or
///        kInvalidIndex. It is asked once a recipe.
using OwPlaceMap = std::function<u32(const OwMadeMap&)>;

/// @brief Whether any section of @p document has marks.
bool OwHasMarks(const models::wem::Document& document);

/// @brief Restates the maps of @p profile's materials that marked sections draw
///        with, read through @p provider. @p forWc3 makes them Warcraft III's:
///        its normal maps have green running down the image, and a colour
///        without a map has to be one. Returns how many it placed.
u32 RestateOwMaps(models::wem::Document& document, models::wem::ProfileId profile, bool forWc3,
                  IContentProvider* provider, const OwPlaceMap& place, models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes::io

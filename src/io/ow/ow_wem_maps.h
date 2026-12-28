#pragma once

// ============================================================================
// Overwatch's maps as the PBR slots of a WEM document mean them.
//
// A document of an Overwatch model names the game's own files. Its normal maps
// are stereographic, its packed map is reflectance and glossiness where the slot
// says occlusion, roughness and metal, and a base colour's alpha is occlusion. A
// section says so by its marks, and what draws or writes the document has the
// maps restated first: ow_material.slang's reading of them, as pixels.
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
/// The emissive map scales the base colour: 1 with a gamma of 2.2, 2 linear.
inline constexpr const char* kGlowMask = "owGlowMask";
inline constexpr const char* kPacking = "owPacking"; ///< OwSurfaceDesc::Packing; none for the usual.
inline constexpr const char* kAddedColor = "owAddedColor"; ///< The text is a map to add to the base colour.
inline constexpr const char* kDye = "owDye"; ///< The text is OwDyeText's.
inline constexpr const char* kDyeMask = "owDyeMask"; ///< The text is the map of how much each dye takes.
inline constexpr const char* kRim = "owRim"; ///< The text is OwRimText's.
inline constexpr const char* kRimMask = "owRimMask"; ///< The text is the map of where each rim is.
inline constexpr const char* kWork = "owWork"; ///< The text is OwColorWorkText's.
/// Where the emissive map is a mask, the glow is of this colour and not of the base colour's:
/// OwRimText's, of the first tint.
inline constexpr const char* kGlowColor = "owGlowColor";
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

/// What a dielectric reflects head-on where an ORM's alpha is full
/// (OwRestating::reflectance).
inline constexpr f32 kOwReflectanceRange = 0.08f;

/// What the maps are restated for.
struct OwRestating {
    /// Warcraft III's shader: a colour without a map has to be one, and an
    /// opaque map's alpha is not looked at.
    bool forWc3 = false;
    /// The ORM's alpha holds what the dielectric part of the surface reflects
    /// head-on, over kOwReflectanceRange, its channel a Specular; else nothing.
    bool reflectance = false;
    /// An occlusion laid out on another UV set gets a map of its own, red, in the
    /// occlusion slot, which names the set; else it is left out.
    bool occlusionApart = false;
    /// What becomes of the rims, where the surface turns away and its colour goes
    /// over to another.
    enum class Rims : u8 {
        LeftOut,
        InColor,  ///< The base colour has as much of them as is seen on the whole.
        WithEdge, ///< It has what every side shows, and a fresnel of the material the rest.
    };
    Rims rims = Rims::LeftOut;
    u32 maxSize = 0; ///< The longest side a map is made at; 0 for the game's own.
};

/// @brief Restates the maps of @p profile's materials that marked sections draw
///        with, read through @p provider. Normal maps keep the game's green, up
///        the image, which is every target's. Returns how many it placed.
u32 RestateOwMaps(models::wem::Document& document, models::wem::ProfileId profile, const OwRestating& restating,
                  IContentProvider* provider, const OwPlaceMap& place, models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes::io

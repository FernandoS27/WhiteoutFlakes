#pragma once

// What an Overwatch material asks for, from the texture slots and constants it
// sets. The game's own answer is a compiled shader per material; this is the
// reading of it that OwSurfaceTable draws (specs/OVERWATCH_PLAN.md §3.5).

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>
#include <whiteout/models/ow/material.h>

#include <array>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// Light reflected off strands and through them, and what a dye makes of it.
struct OwHairDesc {
    /// The first and the second highlight's width, then how far each is along
    /// the strand.
    Vector4f highlights{0.12f, 0.35f, 0.1f, -0.1f};
    std::array<Vector3f, 2> highlightColor{Vector3f{0.1f, 0.1f, 0.1f}, Vector3f{0.1f, 0.1f, 0.1f}};
    f32 surroundings = 0.0f;        ///< How much of them the strands reflect, and
    f32 surroundingsFalloff = 1.2f; ///< how sharply that narrows across a strand.
    f32 noise = 0.7f;               ///< How far the strand noise shifts the highlights.
    Vector4f scatter{0.5f, 0.4f, 0.3f, 0.5f}; ///< Its colour, and how far light wraps.

    /// How a dye turns the grey of the base colour, its green, into a colour:
    /// `saturate(grey * slope.w + offset.w) * slope.xyz + offset.xyz`, linear.
    struct Ramp {
        Vector4f offset{0.0f, 0.0f, 0.0f, 0.0f};
        Vector4f slope{0.0f, 0.0f, 0.0f, 0.0f};
    };
    struct Dye {
        f32 kink = 0.0f;
        std::array<Ramp, 2> ramps; ///< Up to the kink, and over it.
        std::array<Vector3f, 2> highlightColor{};
        Vector4f scatter{0.0f, 0.0f, 0.0f, 0.0f};
        /// How much of its own first highlight, second, scatter colour and wrap
        /// it brings.
        Vector4f weights{0.0f, 0.0f, 0.0f, 0.0f};
    };
    enum class Dyeing : u8 {
        None,
        Whole, ///< With the first dye.
        Mask,  ///< With all three, each by its channel of the dye mask.
    };
    Dyeing dyeing = Dyeing::None;
    std::array<Dye, 3> dyes;
};

/// @brief @p color, linear, as @p hair is dyed where the dye mask is @p mask.
Vector3f OwDyedColor(const OwHairDesc& hair, const Vector3f& color, const Vector3f& mask);
/// @brief What OwDyedColor reads of @p hair as text, for a document's mark;
///        empty without a dye.
std::string OwDyeText(const OwHairDesc& hair);
/// @brief The reverse; no dye for any other text.
OwHairDesc OwDyeOfText(std::string_view text);

struct OwSurfaceDesc {
    using Guid = models::ow::Guid;

    enum class Kind : u8 {
        Standard,
        Hair,  ///< Strands on cards, seen from both sides. Fur too.
        Eye,   ///< A whole eyeball: its colour under a smooth cornea.
        Glass, ///< Blended: a tint over what is behind, and a reflection.
        Shell, ///< The wet layer over an eye: a highlight and nothing else.
        Skin,  ///< Light spreads in it, and reddens where it ends.
        /// Made of maps only its own shader understands, and not drawn.
        Effect,
    };
    enum class Alpha : u8 {
        Opaque,
        Cutout, ///< By the opacity.
        Blend,  ///< By the opacity, without writing depth.
        /// Both: solid where the opacity is full, then blended where it is less.
        Strands,
    };
    /// Where the opacity is.
    enum class Opacity : u8 {
        None,
        Map,       ///< The red of @ref opacity.
        BaseAlpha, ///< The base colour's alpha.
    };

    /// The opacity a cutout is cut at. Under half, so that thin strands and
    /// leaves keep their width in the mips.
    static constexpr f32 kCutOff = 0.4f;
    /// From here on a strand is solid. The game asks for all of it; filtering
    /// takes a little off.
    static constexpr f32 kSolid = 0.98f;

    Kind kind = Kind::Standard;
    Alpha alpha = Alpha::Opaque;
    Opacity opacityFrom = Opacity::None;
    bool twoSided = false;
    /// The base colour's alpha is occlusion, as a `basecolor` texture's is.
    bool baseAlphaIsOcclusion = false;
    /// The emission map scales the base colour; else it is the colour emitted.
    bool emissionIsMask = false;
    /// The mesh's UV sets the three maps are laid out on, 0 being the first. The
    /// others all use the first, which alone is scaled.
    u8 occlusionUvSet = 0;
    u8 emissionUvSet = 0;
    u8 opacityUvSet = 0;

    Guid baseColor = 0; ///< 0 for none, as below.
    Guid normal = 0;
    Guid packed = 0; ///< Reflectance and glossiness; models::ow::slots says how.
    Guid occlusion = 0;
    Guid emission = 0;
    Guid opacity = 0;
    /// What only its kind has:
    ///   Standard  where the two rim tints are, the red and the green
    ///   Hair      which way the strands run; their noise; the dye mask
    ///   Skin      a second colour, added to the first; how sharply the skin
    ///             bends; what light does in it, by its angle and that bend
    std::array<Guid, 3> extra{};

    /// Where the surface turns away its colour goes over to this one.
    struct RimTint {
        Vector3f color{0.0f, 0.0f, 0.0f};
        f32 exponent = 0.0f; ///< 0 for no tint.
    };
    std::array<RimTint, 2> rim;
    /// The bend is three times the second colour's red, not the map.
    bool curvatureFromColor = false;
    OwHairDesc hair;

    f32 emissionScale = 0.0f;
    f32 glassReflectance = 0.04f;
    Vector2f uvScale{1.0f, 1.0f};
};

/// @brief @p rim as text, for a document's mark; empty without a tint.
std::string OwRimText(const std::array<OwSurfaceDesc::RimTint, 2>& rim);
/// @brief The reverse; no tint for anything else.
std::array<OwSurfaceDesc::RimTint, 2> OwRimOfText(std::string_view text);

/// @brief A rim's weight, 1 - facing^power, over all that is seen of a sphere:
///        its mean, and the @ref flat + @ref edge * (1 - facing)^2 nearest to it
///        (least squares), the second part being how Warcraft III and StarCraft
///        II draw a rim.
struct OwRimParts {
    f32 mean = 0.0f;
    f32 flat = 0.0f;
    f32 edge = 0.0f;
};
/// @p power is the tint's exponent times the gloss.
OwRimParts OwRimPartsOf(f32 power);

/// @p hairOpacityUvSet is OwMaterial's.
OwSurfaceDesc OwDescribeMaterial(const models::ow::Material& material,
                                 const models::ow::MaterialData& data, u8 hairOpacityUvSet = 0);

} // namespace whiteout::flakes::io

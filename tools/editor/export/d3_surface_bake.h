#pragma once

// ============================================================================
// The Diablo III surface terms a target cannot sample its way to, baked
// (D3_EXPORT_MATERIAL_PLAN.md §2).
//
// The retail actor programs put the glow INSIDE the light, so what shows is
// `albedo * glow`, and weight their sphere-mapped reflection by the gloss map
// rather than drawing a highlight. A StarCraft II or Warcraft III emissive
// adds after the lighting, and Reforged reflects through roughness and
// metalness, so both terms cross as pixels.
// ============================================================================

#include "baked_texture.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <array>
#include <map>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// Bake each Diablo III actor material's glow as `albedo * glow` into its
/// emissive slot, on the Diablo III set before the derive, so every target
/// reads the same map. Glows outside the actor family add raw and are left.
void BakeD3Glow(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                std::map<u32, BakedTexture>& baked,
                ::whiteout::models::wem::Diagnostics& diagnostics);

/// Give each piece that wears another look than the model's (a dressed
/// character's armour, `lookOverride`) a slot of its own that shows it: a
/// target has one look, the model's.
void SettleD3Looks(::whiteout::models::wem::Document& document);

/// Bake each dyed piece's recolour into its diffuse, as the `herotint`
/// programs run it: `lerp(albedo, ramp(mask.x, row), mask.z)`, the mask the
/// material's type-54 map and the row the section's `dye` (2..22). The dyed
/// pieces of a slot draw with a material of their own, so an undyed piece or
/// one in another dye that shares it keeps what it had.
void BakeD3Dyes(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                std::map<u32, BakedTexture>& baked, ::whiteout::models::wem::Diagnostics& diagnostics);

/// For an actor only ever drawn with its X turned to the camera (a mode-0
/// particle's): bake each one-colour additive glow's silhouette fade,
/// `saturate(n.v)^2` (`TAG_VS_EDGEALPHA` 1 and 4), into a ramp its corners
/// address by `n.x`, in place of the import's rim, which fades too late.
void BakeD3FacingRim(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                     std::map<u32, BakedTexture>& baked, ::whiteout::models::wem::Diagnostics& diagnostics);

/// For a target with no masked environment (a classic `.mdx` stack): fold the
/// gloss-weighted reflection into the emissive as `gloss * mean(env) * weight`,
/// the camera-facing mean of the sphere map, and zero the environment's weight.
/// Run after @ref BakeD3Glow, whose bake it adds to.
void BakeD3StaticSheen(::whiteout::models::wem::Document& document,
                       io::IContentProvider* provider, std::map<u32, BakedTexture>& baked,
                       ::whiteout::models::wem::Diagnostics& diagnostics);

/// Derive the Reforged set of a Diablo III document and give every HD
/// material it holds an ORM: rough and bare where Diablo III draws no sheen,
/// smoother and partly metal where its gloss map lets the reflection through.
/// The team-colour mask is zero; Diablo III has none. A document with no
/// Diablo III set is left alone.
void BakeD3AsReforgedPbr(::whiteout::models::wem::Document& document,
                         io::IContentProvider* provider, std::map<u32, BakedTexture>& baked,
                         ::whiteout::models::wem::Diagnostics& diagnostics);

/// A Diablo III chain's modulate gains, {colour, alpha} for each stage of its
/// `Combiners` body, as the pass's combine codes state them: WEM has no x4 and
/// writes one as `Mod2x`. Empty for a material that is no Diablo III chain or
/// whose stages do not line up with its pass.
std::vector<std::array<f32, 2>> D3StageGains(const ::whiteout::models::wem::Material& material);

} // namespace whiteout::flakes

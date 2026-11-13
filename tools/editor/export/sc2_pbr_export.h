#pragma once

// ============================================================================
// StarCraft II -> Warcraft III Reforged, the material half.
//
// The two games light a surface from different quantities. StarCraft II states
// a **specular colour** and a **gloss**; Reforged wants a **roughness** and a
// **metalness**, packed with an occlusion term and a team-colour mask into one
// map it calls the ORM. `DeriveProfile` cannot make that crossing on its own —
// it moves slot references around and never opens a texture, and there is no
// slot in an `.m3` whose *pixels* are a Reforged ORM. So the crossing is a
// bake, and a bake needs a content provider, which is why it lives in the host
// beside "Export to MDX" rather than in WhiteoutLib beside the converters.
//
// What crosses, and how:
//
//   * **emissive -> emissive** is already a rename; `DeriveProfile` does it.
//   * **normal -> normal**, but restated. StarCraft II packs DXT5nm — x in
//     alpha, y in green — and Reforged ships BC5, which is x in red. A
//     channel move and nothing else: the axes agree between the engines; see
//     `kNormalRestatement`.
//   * **specular + gloss + the exponent + AO + the team mask -> ORM**, baked by
//     `textures::pbr::BakeOrm`. The roughness comes from the material's
//     `specularExponent` and not from the map — the map's job is the metalness,
//     which in Reforged is the specular knob and not a classification.
//   * **the envio layer -> the F0**, per texel through its mask, in the ratio
//     of the source cube's brightness to Reforged's stock panorama's
//     (`kReforgedProbeLuminance`). Under `SimulateRoughness` — StarCraft II's
//     own PBR styling, 1,801 materials there and 4,972 in Heroes — the spec
//     map IS that mask and the gloss in its alpha is a perceptual roughness,
//     so the ORM reads `1 - gloss` straight off it. A Mod-op reflection (the
//     league skins' chrome) crosses in the albedo's colour.
//   * **diffuse -> base colour, rewritten**, by `textures::pbr::BakeBaseColor`.
//     Reforged reads `F0 = metalness * albedo`, so the metalness above is paid
//     for out of the albedo and the albedo has to be raised by the same amount
//     or the model comes back darker than it went in. The team mask lightens it
//     in the same pass.
//   * **the base colour's alpha is REPLACED**, because in StarCraft II it is
//     not opacity: it is the team-colour mask, and it has just been written
//     into the ORM's alpha where Reforged reads one. What goes in its place is
//     the coverage the source actually blends and alpha-tests by — the two
//     alpha-mask layers, composed (`cFinal.a = mask1.a * mask2.a`) — which no
//     unbaked export could carry, Reforged having no slot for a mask texture.
//     With no masks the alpha is opaque.
//
// `pbr_bake.h` carries the algebra and the measurements behind every number in
// it; this file's job is to read StarCraft II's fields correctly and hand them
// over.
//
// The team-colour SWATCH the mask selects is not here: `mdx_core::exportPbr`
// puts replaceable 1 in every Reforged material's slot 4, the way all 12,893
// shipped HD layers do, because the stock ORM's own alpha is 0 and a material
// with no mask is therefore tinted nowhere. Nothing StarCraft II-specific was
// ever needed for it.
//
// Nothing is written to disk here. The bake hands back decoded textures keyed
// by *document* texture index and `ExportTextures` writes them through the same
// encoder every other texture goes through — one writer, one naming rule, and
// a baked map that lands beside its model looking like every other file there.
// ============================================================================

#include "baked_texture.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/pbr_bake.h>

#include <map>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

struct Sc2PbrBakeResult {
    /// Keyed by index into `Document::textures`. `toMdx` writes one MDX texture
    /// per document texture in order, so the same index addresses both.
    std::map<u32, BakedTexture> baked;
};

/// @brief Give @p document a Warcraft III Reforged material set with its PBR
///        slots filled from StarCraft II's specular/gloss ones.
///
/// Derives the Reforged set if the document does not already carry it — the
/// same derive `StageWemDocument` would have run, done early so the slots this
/// fills are there to fill. A document carrying no StarCraft II set is left
/// alone and the result comes back empty, which is not an error. A material
/// whose sources will not decode keeps the slots the derive wrote.
///
/// @param provider  where a texture reference resolves. Null does nothing.
/// @param normal    the two conventions the normal-map packing does not settle.
/// @param teamColor the linear colour a team mask lerps the albedo toward. White
///                  for Reforged, whose runtime multiplies its own swatch in; a
///                  target with no team slot (glTF) passes the colour it wants.
Sc2PbrBakeResult BakeSc2AsReforgedPbr(::whiteout::models::wem::Document& document,
                                      io::IContentProvider* provider,
                                      const ::whiteout::textures::pbr::NormalRestatement& normal,
                                      ::whiteout::models::wem::Diagnostics& out,
                                      const Vector3f& teamColor = Vector3f{1.0f, 1.0f, 1.0f});

/// @brief Carry the fades of StarCraft II's layer multipliers, which no MDX
///        layer track holds, as the geoset colour (and, under alpha blending,
///        alpha) of the slot. Run before the Warcraft III set is derived: the
///        derive copies the tracks across. Or after, with @p into the derived
///        set's profile, which the tracks are then made for.
void CrossSc2LayerFades(::whiteout::models::wem::Document& document,
                        ::whiteout::models::wem::Diagnostics& out,
                        ::whiteout::models::wem::ProfileId into = ::whiteout::models::wem::ProfileId::Count);

/// @brief Leave out of a Warcraft III file every section a StarCraft II
///        displacement material draws: it warps what is behind it, and drawn
///        as anything else its normal map shows as an opaque colour. Out of
///        @p only's set alone when given, else out of every Warcraft III set
///        and the source's, which a later derive copies.
void LeaveOutSc2Displacement(::whiteout::models::wem::Document& document,
                             ::whiteout::models::wem::Diagnostics& out,
                             ::whiteout::models::wem::ProfileId only = ::whiteout::models::wem::ProfileId::Count);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The texture bakes more than one export runs, and the helpers they share:
// reading a document texture as RGBA8, naming a bake, and adding its pixels to
// the document as a texture of its own.
// ============================================================================

#include "baked_texture.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
struct OwRestating;
}

/// The document texture @p ref, read and decoded as RGBA8 for a bake's pixel
/// loop. Nothing when it has no name or will not decode.
std::optional<::whiteout::textures::Texture> DecodeRgba8(io::IContentProvider& provider,
                                                          const ::whiteout::models::wem::TextureRef& ref);

/// The mean of @p ref's stored RGBA, 0..1 — what a sampler averages to over
/// the whole map. Nothing when it will not decode.
std::optional<Vector4f> MeanRgba(io::IContentProvider& provider,
                                 const ::whiteout::models::wem::TextureRef& ref);

/// @p image (RGBA8) at @p uv, bilinear, 0..1 a channel; each axis wraps or
/// holds its edge texel.
std::array<f32, 4> SampleBilinear(const ::whiteout::textures::Texture& image, Vector2f uv,
                                  bool wrapU, bool wrapV);

/// A sphere map's directional mean, times @p gain: its central half-disk,
/// which is what a lookup facing the viewer lands in (texture_bakes.cpp).
/// @p byAlpha weights each texel by its alpha.
std::array<f32, 3> CentreDiskMean(const ::whiteout::textures::Texture& env, f32 gain,
                                  bool byAlpha = false);

/// The part of a draw's colour and alpha tracks a bake takes into its texels.
/// The games multiply the textures by the tracks and clamp the result, where a
/// texel is clamped before the tracks reach it: a product of textures that
/// passes white under a dim track would lose light and change its hue.
struct TintFold {
    std::array<f32, 4> tint{1, 1, 1, 1}; ///< What the texels are multiplied by.
    /// The channels it is taken from, by id, and what their keys gain for it.
    std::vector<std::pair<u32, std::array<f32, 3>>> gains;
};

/// The fold for what @p drives picks of model @p model's colour and alpha
/// channels, over texels that reach at most @p reach: each track's highest key,
/// and no more of it than brings the texels back under white.
TintFold FoldTint(const ::whiteout::models::wem::Document& document, u32 model,
                  const std::function<bool(const ::whiteout::models::wem::TrackTarget&)>& drives,
                  const std::array<f32, 4>& reach);

/// Give @p fold's channels their gains, once the texels hold its tint.
void ApplyFold(::whiteout::models::wem::Document& document, u32 model, const TintFold& fold);

/// The file stem a bake of document texture @p index is named after.
std::string BakeStem(const ::whiteout::models::wem::Document& document, u32 index);

/// Append a texture the export made to @p document as @p path, with its pixels
/// in @p baked as BC3. Returns its document index.
u32 AddBakedTexture(::whiteout::models::wem::Document& document, std::map<u32, BakedTexture>& baked,
                    std::string path, ::whiteout::textures::Texture pixels,
                    const BakedChannels& channels);

/// The same for a bake that says how its chain is built (one it made itself).
u32 AddBakedTexture(::whiteout::models::wem::Document& document, std::map<u32, BakedTexture>& baked,
                    std::string path, BakedTexture bake);

/// An ORM map as a bake, its channels declared so the mip chain filters each
/// its own way.
BakedTexture OrmBake(::whiteout::textures::Texture orm);

/// The ORM of a surface that reflects nothing: rough, bare, no team colour.
/// The game's own neutral one mirrors the sky.
BakedTexture MatteOrm();

/// Each of @p baked written under @p folder at its document texture's path,
/// made `.dds` first: a bake is written as a DDS whatever the texture it
/// stands for was called (the tileset probe stands for a `.blp` replaceable).
/// How many were written.
int WriteBakedBeside(::whiteout::models::wem::Document& document, const std::map<u32, BakedTexture>& baked,
                     const std::filesystem::path& folder, ::whiteout::models::wem::Diagnostics& diagnostics);

/// The pictures a source composed (`io::WemExportResult::media`, by document
/// texture) as bakes, so what an export makes of them reads them as it does a
/// map of its own.
void TakeComposed(std::map<u32, ::whiteout::textures::Texture> media, std::map<u32, BakedTexture>& baked);

/// Bake WoW's `_Alpha` masked-env fold (`c·t0·lerp(t1·N, 1, t0.a)`) into the
/// base map, for a target with no pass that reads the seed's alpha. The masked
/// stage becomes `Pass` and the seed samples the new texture.
void BakeMaskedFolds(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                     std::map<u32, BakedTexture>& baked,
                     ::whiteout::models::wem::Diagnostics& diagnostics);

/// Bake an environment-mapped stage that ADDS (`c·t0 + t1·t1.a` with t1 a
/// sphere map) into the base map as its directional mean, for a target with no
/// environment mapping. The stage becomes `Pass` and the seed samples the new
/// texture.
void BakeEnvAdds(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                 std::map<u32, BakedTexture>& baked,
                 ::whiteout::models::wem::Diagnostics& diagnostics);

/// Bake the glow a section's `glowPpm` records (Diablo II Resurrected's
/// `albedo * (1 - orm.a) * strength`) into the emissive slot of the PBR
/// material it draws with: the picture, and the strength as its factor. An
/// albedo that is a bake itself is read from @p baked.
void BakeOrmGlow(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                 std::map<u32, BakedTexture>& baked, ::whiteout::models::wem::Diagnostics& diagnostics);

/// Bake the maps an Overwatch model's sections are marked for (ow_wem_maps.h)
/// into what the slots of their material say, as @p restating asks. A document
/// of any other game has no such mark.
void BakeOverwatchMaps(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                       std::map<u32, BakedTexture>& baked, const io::OwRestating& restating,
                       ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes

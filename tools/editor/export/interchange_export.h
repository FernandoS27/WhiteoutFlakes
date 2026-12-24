#pragma once

// ============================================================================
// What the interchange exports (glTF, FBX, OBJ) share: the staging each runs
// before its converter, and the texture half the library never sees — resolve
// a reference, decode it, restate a normal map, reduce it to one channel when
// a format wants one, and PNG-encode it (FBX_OBJ_DESIGN §6).
//
// Free of ImGui and of ViewerApp, like the drivers that call it.
// ============================================================================

#include "export_common.h"
#include "export_options.h"
#include "sc2_pbr_export.h"
#include "texture_codec.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/interchange.h>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::textures {
struct Texture;
}

namespace whiteout::flakes {

/// How a normal map's pixels are laid out on the way in, for the restatement
/// an interchange normal slot needs: tangent-space x, y and z in red, green, blue.
enum class NormalPacking : u8 {
    None,     ///< Not bound as a normal map; the pixels cross as they are.
    Auto,     ///< Whatever the texels say — see `RestateNormal`.
    XInAlpha, ///< StarCraft II's DXT5nm: x in alpha, y in green, no z.
};

/// Restate @p texture as an interchange format reads a normal map. StarCraft
/// II's maps are DXT5nm (`m3_standard.slang` decodes `.ag`), and a two-channel
/// map (BC5, as Reforged ships) decodes with blue at zero — every DCC reads both
/// as normals pointing into the surface. Diablo II Resurrected's are DXT5nm
/// with red filled, which `Auto` tells by the texels.
void RestateNormal(::whiteout::textures::Texture& texture, NormalPacking packing);

/// PNG-encode one decoded texture, restated for its binding.
EncodedTexture EncodePng(::whiteout::textures::Texture texture, NormalPacking packing);

/// Resolve + decode + PNG-encode one document texture.
EncodedTexture EncodeAsPng(io::IContentProvider& provider,
                           const ::whiteout::models::wem::TextureRef& ref, NormalPacking packing);

struct InterchangeStaging {
    /// Textures are written: the StarCraft II surface bake runs only then.
    bool textures = true;
    bool bakePhysics = false;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;
    ::whiteout::models::wem::ClothDetail clothDetail = ::whiteout::models::wem::ClothDetail::Medium;
    /// The clips left out and renamed (`MdxExportOptions::clips`).
    std::vector<ClipPick> clips;
    /// The team colour a StarCraft II or Heroes surface is baked in, packed like
    /// `Actor::teamColor` (r | g<<8 | b<<16).
    u32 teamColor = 0x000000FFu;
    /// The unit the file's numbers are written in: the geometry goes from the
    /// scale it was authored at to `Generic`'s — one unit a centimetre — and on
    /// into this (FBX_OBJ_DESIGN §3, §16).
    ::whiteout::models::wem::LengthUnit units = ::whiteout::models::wem::LengthUnit::Centimetre;
    /// Only what the actor draws crosses (`WemExportOptions::drawnSectionsOnly`).
    bool drawnSectionsOnly = false;
    /// The profile drawn on screen, taken where the document has materials for
    /// it; unset, Reforged first (GLTF_DESIGN §2).
    std::optional<::whiteout::models::wem::ProfileId> profile;
};

struct StagedInterchange {
    std::optional<::whiteout::models::wem::Document> document;
    /// What the StarCraft II surface bake wrote, keyed by document texture.
    Sc2PbrBakeResult baked;
    bool authoredSc2 = false;
    /// The profile whose materials cross: Reforged wherever a `.mdx` carries it
    /// or the bake derived it, else the profile the model was authored in.
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count;
};

/// @p subject's model as a document ready for an interchange converter: the hop
/// through WEM, the StarCraft II surface bake, one skin profile and geoset
/// array, physics and stages baked, clips resampled for a reader that slerps.
/// On failure the document is empty and @p report says why.
StagedInterchange StageInterchangeExport(const ExportSubject& subject,
                                         const InterchangeStaging& options,
                                         ConversionReport& report);

/// One requested image as PNG: the bake's own pixels when it wrote that texture
/// (already in the interchange layout), the provider's file otherwise, restated
/// as a normal map and reduced to one channel as the image asks.
EncodedTexture EncodeInterchangeImage(const StagedInterchange& staged,
                                      io::IContentProvider* provider,
                                      const ::whiteout::models::wem::InterchangeImage& image);

/// Writes every image of @p images into @p folder under its name. A failure
/// warns and counts; the model file still names the image.
void WriteInterchangeImages(const StagedInterchange& staged, io::IContentProvider* provider,
                            std::span<const ::whiteout::models::wem::InterchangeImage> images,
                            const std::filesystem::path& folder, TextureExportCounters& counters,
                            ::whiteout::models::wem::Diagnostics& diagnostics,
                            const io::ExportProgress* progress = nullptr);

/// The pictures @p document's source composed (@p media, by document texture)
/// as PNG in `<stem>_textures/` beside @p file, and its references to them by
/// that path, which a `.wem` reads from where it lies. No folder without any.
/// False, with @p error, when one is not written.
bool WriteComposedBeside(::whiteout::models::wem::Document& document,
                         const std::map<u32, ::whiteout::textures::Texture>& media, const std::filesystem::path& file,
                         std::string& error);

} // namespace whiteout::flakes

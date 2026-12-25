#pragma once

// ============================================================================
// Save As for a model that stays in its own format: a Warcraft III model
// re-serialised as MDX or MDL (optionally with its textures written beside it),
// and a PopcornFX effect copied byte for byte.
//
// "Its own format" has two sources, not one. A `.mdx` opened from disk is a
// parsed `mdx::Model` and is written back verbatim. A model the viewer BUILT
// from a `wem::Document` — the Edit Mode buffer, and any `.wem` or `.gltf` tab
// — is not: `BuildWemSource` builds it for the view, with a skin the file may
// not state (`skinAs`) and `#<id>` texture names no file can hold. Those write
// through @ref SaveDocumentAsMdx, which converts the document again, at
// `MdxVersionForWemProfile` (1800 for Reforged). See mdx_export.h for the other direction —
// a foreign model converted INTO Warcraft III, with its own texture rules.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <optional>
#include <string>

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes::renderer {
class RenderService;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

/// The formats Save As can convert a model's textures to — every WhiteoutLib
/// image writer except GIF. `ext` includes the dot and is what the model's
/// texture paths are rewritten to; the empty entry keeps each source format.
/// `label` is not localized; the empty entry's label is drawn from the catalog.
struct SaveAsTextureFormat {
    const char* ext;
    const char* label;
};
inline constexpr SaveAsTextureFormat kSaveAsTextureFormats[] = {
    {"", ""},        {".blp", "BLP"}, {".png", "PNG"},  {".tga", "TGA"},
    {".dds", "DDS"}, {".bmp", "BMP"}, {".jpg", "JPEG"}, {".tif", "TIFF"},
};

/// Re-serialise the model @p focus shows (or, without one, the template cached
/// for @p modelPath) to @p outPath (UTF-8). The writer picks MDX binary or MDL
/// text from the extension; @p dialect matters for MDL only. With
/// @p exportTextures the file-backed textures are written beside it first,
/// converted to @p textureFormat unless that is empty. A classic model (version
/// 800) names its textures `.blp` or `.tga` whatever the format asked for
/// (`SpellClassicPaths`). False, and logged, when the source is not MDX or the
/// write throws.
bool SaveModelAsMdx(renderer::RenderService& service, renderer::model::Actor* focus,
                    const std::filesystem::path& modelPath, const std::string& outPath,
                    ::whiteout::mdx::MdlFormat dialect, bool exportTextures, const std::string& textureFormat);

/// Convert @p document to @p profile's Warcraft III model and write it to
/// @p outPath (UTF-8), textures and all, exactly as @ref SaveModelAsMdx writes
/// a parsed one. This is the write for a model the viewer holds as a document
/// rather than as a file it parsed: the Edit Mode buffer
/// (`EditSession::Document()`), and the interchange document a `.wem` /
/// `.gltf` tab was opened from.
///
/// @p profile is the one the document is being SHOWN as, so the file says what
/// the screen says. False, and logged, when it is not a Warcraft III profile,
/// when the conversion fails or when the write throws.
///
/// @p service is where a texture is read from; a null one writes the model
/// alone, which is what a device-free caller has.
///
/// @p skinProfile is the World of Warcraft skin profile written; a document
/// with one set ignores it (`io::KeepOneSet`). @p generateLods turns the
/// model's generated levels of detail on or off over its own setting
/// (`--save-mdx-lods`); unset, the model's own.
bool SaveDocumentAsMdx(renderer::RenderService* service,
                       const ::whiteout::models::wem::Document& document,
                       ::whiteout::models::wem::ProfileId profile, const std::string& outPath,
                       ::whiteout::mdx::MdlFormat dialect, bool exportTextures,
                       const std::string& textureFormat, u32 skinProfile = 0,
                       std::optional<bool> generateLods = std::nullopt,
                       std::optional<f32> reduceKeysPercent = std::nullopt);

/// Write the effect at @p modelPath to @p outPath verbatim: a file copy when it
/// is on disk, otherwise its bytes read back through the active scene's provider
/// (a Storage Explorer document's path is archive-relative).
bool SaveEffectCopy(renderer::RenderService& service, const std::filesystem::path& modelPath,
                    const std::string& outPath);

} // namespace whiteout::flakes

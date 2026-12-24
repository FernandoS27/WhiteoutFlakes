#pragma once

// ============================================================================
// Opening the DCC formats (FBX_OBJ_DESIGN §2, §6) — `.obj` and `.fbx` — as the
// `Generic` documents the `.wem` machinery already opens, and what glTF keeps
// outside its JSON. All three open in centimetres (§16).
//
// The library converters never touch the filesystem. What a model names beside
// itself (an OBJ's material library) arrives through a `SiblingReader`, so one
// parse serves a file on disk and a file inside an archive alike, and texture
// paths come back relative to the model's own folder, where the content
// provider looks first.
// ============================================================================

#include "io/wem/wem_import.h"

#include <whiteout/models/wem/interchange.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

/// Reads a file by its path relative to the model's folder; nothing when it is
/// not there.
using SiblingReader =
    std::function<std::optional<std::vector<::whiteout::u8>>(const std::string& relative)>;

/// A `SiblingReader` over @p folder on disk.
SiblingReader FolderReader(const std::filesystem::path& folder);

/// A `SiblingReader` through @p provider, beside the model @p ref names.
SiblingReader ProviderReader(IContentProvider& provider, const ContentRef& ref);

/// Whether whoever asked for a parse has given up on it. Asked from several
/// threads; a parse that hears yes returns null.
using ParseCancelled = std::function<bool()>;

// ---- OBJ ---------------------------------------------------------------------

/// @brief `.obj`, case-insensitively. OBJ has no magic, so this is the test.
bool LooksLikeObjPath(const std::filesystem::path& path);

/// @brief Parse OBJ text — and every material library it names, through
///        @p readSibling — into a `Generic` document. Null when the text is
///        not an OBJ at all (stderr says why).
std::shared_ptr<WemDocument> ParseObjDocument(std::span<const ::whiteout::u8> data,
                                              std::string name,
                                              const SiblingReader& readSibling);

/// @brief The same, reading the file and its libraries from disk.
std::shared_ptr<WemDocument> ParseObjFile(const std::filesystem::path& path);

// ---- FBX ---------------------------------------------------------------------

/// Whether a file of the model's folder exists, by its path relative to that
/// folder (or absolute) — the texture search's probe.
using SiblingProbe = std::function<bool(const std::string& relative)>;

/// A `SiblingProbe` over @p folder on disk.
SiblingProbe FolderProbe(const std::filesystem::path& folder);

/// @brief A binary FBX's `Kaydara FBX Binary` magic.
bool LooksLikeFbx(std::span<const ::whiteout::u8> data);

/// @brief `.fbx`, case-insensitively: an ASCII FBX has no magic.
bool LooksLikeFbxPath(const std::filesystem::path& path);

/// @brief Parse a binary or ASCII FBX into a `Generic` document. Each texture
///        is looked for, through @p probe when there is one, as the file
///        spells it (`RelativeFilename`, then `FileName`), then by its bare
///        name, then in the SDK's `<stem>.fbm` media folder; an image the file
///        embeds is written to a cache folder of its own under the temp
///        directory, never beside the user's file, and referenced there.
///        Null when the bytes are not an FBX this reads (stderr says why).
std::shared_ptr<WemDocument> ParseFbxDocument(std::span<const ::whiteout::u8> data, std::string name,
                                              const SiblingProbe& probe,
                                              const ParseCancelled& cancelled = {});

/// @brief The same, reading the file and probing beside it on disk.
std::shared_ptr<WemDocument> ParseFbxFile(const std::filesystem::path& path,
                                          const ParseCancelled& cancelled = {});

// ---- glTF --------------------------------------------------------------------

/// @brief `ParseGltfDocument` with what a glTF keeps outside its JSON: the
///        buffers a `.gltf` names, read through @p readSibling, and the images
///        a file embeds (GLB buffer views, `data:` URIs), written to the same
///        cache as an FBX's.
std::shared_ptr<WemDocument> ParseGltfDocument(std::span<const ::whiteout::u8> data, std::string name,
                                               const SiblingReader& readSibling);

// ---- after the derive --------------------------------------------------------

/// @brief Every metal/rough material of @p profile's set that names no packed
///        occlusion/roughness/metalness map gets one, built from its unpacked
///        maps (read through @p provider) and its factors and written to the
///        embedded-image cache (FBX_OBJ_DESIGN §6). A renderer that reads only
///        the packed map — Reforged's — then shows the roughness and metalness
///        an interchange file stated. Returns how many it made.
::whiteout::u32 SynthesizeOrm(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                              wem::Diagnostics& diagnostics);

/// @brief Unbinds every normal slot of @p profile's metal/rough materials
///        whose image is grey — a height map an exporter bound as a bump,
///        which no tangent-space normal map is — since Reforged has no height
///        slot to move it to. Returns how many it unbound.
::whiteout::u32 DropHeightNormals(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                                  wem::Diagnostics& diagnostics);

/// @brief Every packed map of @p profile's set whose alpha is no team-colour
///        mask, copied to the embedded-image cache with it cleared: Reforged
///        reads that channel as where team colour lands. One that is opaque all
///        over has none to say, as glTF's never does, and Diablo II
///        Resurrected's is a glow mask. Returns how many it copied.
::whiteout::u32 RestateOrms(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                               wem::Diagnostics& diagnostics);

/// @brief The maps of @p profile's set that Overwatch's storage holds, restated
///        as Reforged reads them (ow_wem_maps.h) and kept in the embedded-image
///        cache, where the next open finds them. Returns how many: none in a
///        build without the game.
::whiteout::u32 RestateOverwatchMaps(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                                     wem::Diagnostics& diagnostics);

// ---- units -------------------------------------------------------------------

/// OBJ declares no unit; its numbers are read as this unless asked otherwise.
inline constexpr wem::LengthUnit kObjAssumedUnit = wem::LengthUnit::Metre;

/// @brief Re-reads @p document's numbers as @p centimetres per file unit,
///        rescaling every length it holds. Every parse here has read them as
///        `FileUnits::stated` already. False, and the document unchanged, for a
///        `.wem` (no file unit to re-read) or a factor the rescale refuses.
bool ReadUnitsAs(WemDocument& document, f64 centimetres);

// ---- any of them -------------------------------------------------------------

/// @brief Whether @p path names a format this file opens.
bool LooksLikeInterchangePath(const std::filesystem::path& path);

/// @brief `ParseObjFile` / `ParseFbxFile` by @p path's extension.
std::shared_ptr<WemDocument> ParseInterchangeFile(const std::filesystem::path& path,
                                                  const ParseCancelled& cancelled = {});

} // namespace whiteout::flakes::io

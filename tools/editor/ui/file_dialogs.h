#pragma once

// ============================================================================
// The native file dialogs the viewer pops. Filters come from the model-format
// table, so every model picker offers the same list.
// ============================================================================

#include <filesystem>
#include <optional>
#include <vector>

namespace whiteout::flakes {

/// File > Open. Nullopt when the user cancels.
std::optional<std::filesystem::path> PickModelToOpen();

/// An image for a texture entry, opening in @p folder (the model's own).
std::optional<std::filesystem::path> PickTextureFile(const std::filesystem::path& folder);

/// A picture for a reference plane: any image the viewer reads, opening in
/// @p folder.
std::optional<std::filesystem::path> PickReferenceImage(const std::filesystem::path& folder);

/// The same dialog taking several images at once, a numbered run of frames
/// say. Empty when the user cancels.
std::vector<std::filesystem::path> PickTextureFiles(const std::filesystem::path& folder);

/// A PopcornFX effect (`.pkb`) for a PopcornFX emitter, opening in @p folder.
std::optional<std::filesystem::path> PickEffectFile(const std::filesystem::path& folder);

/// A Warcraft III model (`.mdx`, `.mdl`) for a particle emitter to emit, opening in @p folder.
std::optional<std::filesystem::path> PickModelFile(const std::filesystem::path& folder);

/// A face: a FaceFX actor (`.facefx`, or the published `.facefx_ingame`) or
/// a WFD document, opened in @p folder.
std::optional<std::filesystem::path> PickFaceFxFile(const std::filesystem::path& folder);

/// A face document (`.wfd`, `.wfd.json`), opened in @p folder.
std::optional<std::filesystem::path> PickWfdFile(const std::filesystem::path& folder);

/// A file of face lines: a game's animation set or actor, or a WFD document.
std::optional<std::filesystem::path> PickFaceSetFile(const std::filesystem::path& folder);

} // namespace whiteout::flakes

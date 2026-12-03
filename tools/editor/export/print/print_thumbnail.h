#pragma once

// ============================================================================
// The 3MF's thumbnail (PRINT_EXPORT_DESIGN.md §13): what a slicer's file list
// and the file browser show of the package. The solid itself, drawn on the
// CPU, so the CLI has one too and every run draws the same picture.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/textures/texture.h>

#include <optional>

namespace whiteout::models::wem {
class Mesh;
}

namespace whiteout::flakes::print {

/// @p mesh, on WEM's axes, from its front, a little to its right and above,
/// lit from the eye, on a clear background: RGBA8, @p size square. @p atlas
/// colours it through `uv0` when given, else the mesh's `color0` corners when
/// it has them; it is grey otherwise. Nothing when the
/// mesh has no connectivity or nothing to see.
std::optional<::whiteout::textures::Texture> RenderPrintThumbnail(const ::whiteout::models::wem::Mesh& mesh,
                                                                  const ::whiteout::textures::Texture* atlas,
                                                                  u32 size);

} // namespace whiteout::flakes::print

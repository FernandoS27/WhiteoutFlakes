#pragma once

// ============================================================================
// Metallic-roughness materials as another game's own: Diablo IV's, Overwatch's,
// and any plain one the target cannot take as it is. Each surface is read once
// (pbr_surface.h) and written for the way the target lights:
//
//   Reforged       F0 = metalness * albedo, so the metalness and the albedo are
//                  solved for the source's diffuse and reflectance together.
//   StarCraft II   a diffuse, a specular of the reflectance with the gloss in
//                  its alpha, a reflection cube under a mask of the same
//                  reflectance, occlusion, emission.
//   Classic        one lit layer of colour times occlusion, and an additive
//                  unshaded one of what it gives off.
//
// The document gets the target's material set, its maps in the bakes; the set
// it had stays as it was.
// ============================================================================

#include "baked_texture.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <filesystem>
#include <map>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

struct PbrEncodeOptions {
    /// The longest side of a map made here.
    u32 maxTextureSize = 2048;
    /// Give StarCraft II's materials a cube of the source game's own to reflect.
    bool reflections = true;
};

/// @brief Whether an export to @p target encodes: the document carries no set
///        for it, and has materials the target cannot take as they are.
bool EncodesPbrSurfaces(const ::whiteout::models::wem::Document& document,
                        ::whiteout::models::wem::ProfileId target);

/// @brief Gives @p document the materials @p target lights with, into that set
///        as it was derived or into one derived here. The bakes a map is made
///        of are dropped once nothing reads them. Returns how many materials it
///        wrote.
u32 EncodePbrSurfaces(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                      ::whiteout::models::wem::ProfileId target, const PbrEncodeOptions& options,
                      std::map<u32, BakedTexture>& baked, ::whiteout::models::wem::Diagnostics& diagnostics);

/// @brief EncodePbrSurfaces over the set @p document's @p profile was just given
///        from its PBR one, the maps written into @p folder: what a set added in
///        Edit Mode is made of. False when there is nothing to encode.
bool CrossPbrMaterials(::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId profile,
                       io::IContentProvider* provider, const std::filesystem::path& folder,
                       ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// Diablo II Resurrected to WEM: what the viewer draws of a unit or a lone
// `.model`, as one Generic document (no WEM profile names the game, and the
// value is on disk).
//
// Built from the adapter's own flattened state rather than from the files,
// because the adapter already holds exactly what is drawn: the shown variants,
// the grafted items, the nodes with their bind locals and the sampled poses.
// What the user is looking at is what export means.
//
// - Space: the renderer's, which is WEM's canonical one (Z up, +X forward),
//   restated from feet into Warcraft III's units by the profile's own factor,
//   so a re-opened document stands as tall as the unit did.
// - Geometry: one mesh per shown geoset, at bind in model space (an item's
//   vertices placed by its graft), up to four normalised influences.
// - Tangents: WEM's `w` is the opposite side of D2R's, whose bitangent is
//   w * cross(T, N); both bitangents then point up the texture, so the normal
//   map's green is +Y, glTF's convention.
// - Materials: Generic PBR, the albedo, normal and ORM maps by storage path.
//   The normal map stays as shipped (x in alpha); an interchange export
//   restates it (interchange_export.cpp, RestateNormal). The ORM's alpha is
//   D2R's glow mask, which a reader of Reforged's packing takes for team
//   colour: the viewer's staging (RestateOrms) and the glTF writer clear
//   it, and the glow, the albedo under that mask, has no PBR slot to go to.
//   A coloured item's albedo is no map of the game's: it is composed from the
//   albedo and the item's mask, as the shading draws it, and handed over as
//   pixels.
// - Animation: every sequence the adapter lists, its rest state first,
//   sampled through PoseLocals at kD2rExportFps into the unit's own nodes;
//   grafts keep their bind locals.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/textures/texture.h>

#include <map>

namespace whiteout::models::wem {
class Diagnostics;
}

namespace whiteout::flakes::io {

class D2rModelAdapter;
class IContentProvider;

/// The rate each sequence is sampled at. D2R's curves are B-splines of degree
/// 0 to 2, so keys this close play as the viewer does.
inline constexpr u32 kD2rExportFps = 30;

/// @brief @p adapter as it is drawn now, into @p out. False, with the reason
///        in @p diagnostics, when it shows nothing. @p provider reads the maps a
///        coloured item's albedo is made of, into @p media by document texture;
///        without one the item keeps the colour of its map.
bool ExportD2rToWem(D2rModelAdapter& adapter, IContentProvider* provider, ::whiteout::models::wem::Document& out,
                    ::whiteout::models::wem::Diagnostics& diagnostics,
                    std::map<u32, ::whiteout::textures::Texture>* media);

} // namespace whiteout::flakes::io

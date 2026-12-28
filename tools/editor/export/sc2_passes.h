#pragma once

// ============================================================================
// StarCraft II -> Warcraft III, what each section is drawn with.
//
// A StarCraft II section names one MATM entry, and that entry may be a `CMP_`
// composite: a stack of whole materials drawn over the section one after
// another, each by its own animated weight. The cinematic and story-mode
// models are built on them -- a skin, then its glow. A Reforged material holds
// one surface, so a composite crosses as passes: the same section written once
// per material it draws (`io::MdxExportOptions::slotPasses`).
//
// What Reforged has no pass for at all (a displacement, a volume, a lens
// flare) leaves the file, and what fades over a whole pass becomes the
// geoset's colour or alpha.
//
// `sc2_pbr_export.h` crosses the surface each pass is drawn with.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <array>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// A section's slot to the slots it is drawn with, first to last.
using Sc2SlotPasses = std::map<u32, std::vector<u32>>;

/// The standard material behind @p material, whether the file held one or a
/// `MADD` the loader restores one from; null for every other kind.
const ::whiteout::models::wem::native::M3Standard* Sc2StandardOf(
    const ::whiteout::models::wem::Material& material);

/// @brief Take the tracks that drive what @p leaves names, and their channels,
///        out of model @p mi.
void DropSc2Tracks(::whiteout::models::wem::Document& document, u32 mi,
                   const std::function<bool(const ::whiteout::models::wem::TrackTarget&)>& leaves);

/// @brief State each flipbook layer as the texture animation that shows it.
///
/// A StarCraft II layer over a grid shows one cell, its frame's, in place of
/// its offset, angle and tiling. Warcraft III has no grid: written as they
/// stand, the frames are numbers of the file's textures, and the map is the
/// whole sheet. Run before anything that asks whether a layer moves.
void PlaceSc2Flipbooks(::whiteout::models::wem::Document& document,
                       ::whiteout::models::wem::Diagnostics& out);

/// @brief The passes that draw each StarCraft II composite of the first model
///        in a file of @p target's.
///
/// A composite section never drawn (weight zero, nothing keying it), one an
/// opaque section covers and one Warcraft III cannot draw are no pass. A pass
/// whose weight fades, or is not one, gets a slot of its own wearing the same
/// material, for `CrossSc2LayerFades`, which runs after, to fade it alone. A
/// composite with nothing left to draw takes its sections out of the file.
///
/// Left as they are: a composite Classic holds as one stack of layers, and one
/// whose @p target material somebody has replaced.
Sc2SlotPasses PlanSc2CompositePasses(::whiteout::models::wem::Document& document,
                                     ::whiteout::models::wem::ProfileId target,
                                     ::whiteout::models::wem::Diagnostics& out);

/// @brief Give the glow and the decal of an opaque surface a pass of their own
///        where they do not lie as its diffuse does: another UV set, or a glow
///        that moves over a still skin.
///
/// A Reforged layer has one set of coordinates, and one motion, for all six of
/// its maps. Run before the Warcraft III set is derived, which then holds the
/// materials this makes; a document that already carries one is left alone.
void SplitSc2Layers(::whiteout::models::wem::Document& document, Sc2SlotPasses& passes,
                    ::whiteout::models::wem::Diagnostics& out);

/// @brief Cut each blended surface by how much its masks show of it, where one
///        lies on another UV set than the map it masks, or that map moves.
///
/// A Reforged layer reads its coverage from its base colour, over the one set
/// of coordinates they share, so such a mask can only cross as its mean. One
/// that varies along the mesh and little within a face crosses as the fade of
/// a geoset for each quarter it shows, and nothing where it shows none. Run
/// before the Warcraft III set is derived.
void BandSc2Masks(::whiteout::models::wem::Document& document, Sc2SlotPasses& passes,
                  io::IContentProvider* provider, ::whiteout::models::wem::Diagnostics& out);

/// @brief Draw each composite with its body alone, for a format whose readers
///        do not layer one surface over another.
void KeepSc2CompositeBodies(::whiteout::models::wem::Document& document,
                            ::whiteout::models::wem::Diagnostics& out);

/// @brief Dress each composite slot of @p profile's set, which a derive leaves
///        blank, in its body's material.
void DressSc2Composites(::whiteout::models::wem::Document& document,
                        ::whiteout::models::wem::ProfileId profile);

/// How bright each of two emissives is in the one map they were summed into,
/// at the levels their fades are written against, by the model and the
/// material's index.
using Sc2GlowShares = std::map<std::pair<u32, u32>, std::array<f32, 2>>;

/// @brief The standard material @p material of @p set with each multiplier a
///        clip drives raised from its rest to the level `CrossSc2LayerFades`
///        writes its fade against, which is what a bake has to hold it at.
///
/// A multiplier rests where the artist's timeline stood. An effect that opens
/// from nothing rests at next to nothing, and a map baked there is all rounding
/// under a fade of forty-seven.
::whiteout::models::wem::native::M3Standard AtSc2FadeLevels(
    const ::whiteout::models::wem::Document& document, u32 mi,
    const ::whiteout::models::wem::ProfileMaterialSet& set, u32 material);

/// @brief How strong each emissive of material @p material is for most of the
///        model's clips, of what it is at those levels: what a map two of them
///        share holds them at, for one gain cannot fade them apart.
std::array<f32, 2> UsualSc2Glows(const ::whiteout::models::wem::Document& document, u32 mi,
                                 const ::whiteout::models::wem::ProfileMaterialSet& set,
                                 u32 material);

/// @brief Carry the fades no MDX layer track holds, StarCraft II's layer
///        multipliers and a composite's section weights, as the geoset colour
///        of the slot, its alpha under alpha blending, and the emissive gain of
///        a Reforged layer, which is what fades a glow over a surface that
///        stays.
///
/// Run before the Warcraft III set is derived, the derive copies the tracks
/// across, all on the geoset. Run after it, and after the bake, with @p into
/// the derived set's profile, which the tracks are then made for, and @p glows
/// the bake's.
void CrossSc2LayerFades(
    ::whiteout::models::wem::Document& document, ::whiteout::models::wem::Diagnostics& out,
    ::whiteout::models::wem::ProfileId into = ::whiteout::models::wem::ProfileId::Count,
    const Sc2GlowShares& glows = {});

/// @brief Leave out of a Warcraft III file every section drawn with a
///        StarCraft II material that is no surface: a displacement, a volume,
///        a reflection plane or a lens flare. Drawn as anything else, each
///        shows as an opaque card or shell wearing one of its maps. Out of
///        @p only's set alone when given, else out of every Warcraft III set
///        and the source's, which a later derive copies.
void LeaveOutSc2Effects(
    ::whiteout::models::wem::Document& document, ::whiteout::models::wem::Diagnostics& out,
    ::whiteout::models::wem::ProfileId only = ::whiteout::models::wem::ProfileId::Count);

} // namespace whiteout::flakes

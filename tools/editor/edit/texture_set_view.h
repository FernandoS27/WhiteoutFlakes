#pragma once

// ============================================================================
// A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md §7.6): the textures one
// of its maps steps through, as the Materials workspace shows and edits them.
//
// A set is no record of its own. It is the map's flipbook track read back —
// MDX `KMTF`, a texture-index channel on the layer whose key values are
// document textures — and which kind it is is where that track's keys live:
//
//  * a LOOP keys a global loop: a strip of frames, each shown for its own
//    milliseconds, running on its own clock under every animation;
//  * a KEYED set keys the animations: the map's own texture is the default,
//    which every animation shows until it keys another. The track holds from
//    key to key, so it takes None and Don't Interpolate alone.
//
// So a file that ships either reads as one with nothing converted, and what a
// set writes is exactly what `toMdx` exports. Device-free and UI-free, as
// material_edits.h is.
//
// WHICH MAP is `map` throughout: 0 the colour map, which every layer has, and
// 1 to 5 an HD or Crystal layer's other slots by position — normal, ORM,
// emissive, team colour, environment — each with a track of its own
// (`wem::LayerTextureChannel`). A map the layer has not has no set.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/texture_set_staging.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

enum class TextureSetKind : u8 { Single, Loop, Keyed };

/// One frame of a loop: a document texture, and how long it shows.
struct LoopFrame {
    u32 texture = wem::kInvalidIndex;
    u32 ms = 0;
    bool operator==(const LoopFrame&) const = default;
};

/// One texture of a keyed set, and what keys it.
struct SetMember {
    u32 texture = wem::kInvalidIndex;
    u32 keys = 0;  ///< Keys naming it, each inside its animation's own window.
    u32 clips = 0; ///< Animations holding one.
};

/// One map's set, read off the document.
struct TextureSetView {
    /// False for a layer the profile's material does not have, or a map the
    /// layer does not.
    bool valid = false;
    TextureSetKind kind = TextureSetKind::Single;
    /// The map's own texture: a keyed set's default, a loop's still.
    u32 texture = wem::kInvalidIndex;
    u32 channel = kNoChannel; ///< The flipbook channel, once the table has one.

    // ---- A loop ----
    u32 loop = wem::kInvalidIndex; ///< The global loop its frames run on.
    /// What else runs on that loop: other tracks, and events. A loop with
    /// company keeps its length, so a set retimed there leaves for its own.
    u32 loopCompany = 0;
    std::vector<LoopFrame> frames;

    // ---- A keyed set ----
    /// The default first, then every keyed texture in the order the
    /// animations first key it.
    std::vector<SetMember> members;
    u32 keys = 0;  ///< Every key of the track, as `members` count them.
    u32 clips = 0; ///< Animations keying it.
};

/// The flipbook track of map @p map of layer @p layer of what @p profile binds
/// at @p slot.
wem::TrackTarget TextureTrack(wem::ProfileId profile, u32 slot, u32 layer, u32 map);

/// Whether @p target is a layer's flipbook track, of any of its maps: a key of
/// it names a document texture. A node's `TextureIndex` is a ribbon's cell,
/// and a StarCraft II layer's the cell of its flipbook it draws: no texture.
bool IsTextureTrack(const wem::TrackTarget& target, wem::geom::AttrType type);

TextureSetView TextureSetOf(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                            u32 map);

/// The length of a loop of @p frames, in milliseconds.
u32 LoopMs(std::span<const LoopFrame> frames);

/// @p count paths counting up from the last number in @p first's file name,
/// its padding kept: `Water0001.blp`, `Water0002.blp`, ... — and, where the
/// number is not at the name's end, `Water_0001_Normal.tif`,
/// `Water_0002_Normal.tif`, ... Empty when the name holds no number.
std::vector<std::string> NumberedPaths(const std::string& first, u32 count);

/// Whether path @p a comes before @p b as a numbered run reads: a run of
/// digits compares by its value, so `Water9` is before `Water10`, and letters
/// without their case. The order several files picked at once are added in.
bool NumberedPathLess(const std::string& a, const std::string& b);

/// What a key of a keyed set chooses from: @p view's members, then each of
/// @p offered that is not one of them.
std::vector<u32> SetTextures(const TextureSetView& view, std::span<const u32> offered);

} // namespace whiteout::flakes::edit

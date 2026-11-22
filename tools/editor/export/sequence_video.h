#pragma once

// A Warcraft III texture sequence -- a layer's texture-index track (`KMTF`)
// running on a global loop -- as the video a StarCraft II layer plays (`.ogv`,
// LAYR flag 0x200), which is how Blizzard's War3 (Mod) carries the water
// elemental's Lords loop. A video wraps and takes the layer's UV scroll as any
// texture does, where an atlas flipbook does neither. One frame per step of
// the loop; the track goes, and the layer names the video.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <map>
#include <string>
#include <vector>

namespace whiteout::m3 {
struct Model;
}

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// A video the export wrote for a texture sequence.
struct SequenceVideo {
    std::vector<u8> bytes; ///< The `.ogv`.
    f32 fps = 0;
    u32 frames = 0;
    /// The document texture of its first frame: what a slot that cannot play
    /// a video (a mask, a normal map) keeps.
    u32 still = ::whiteout::models::wem::kInvalidIndex;
};

/// Each layer map a texture-index track drives shows, when nothing plays the
/// track, the texture its loop starts on, not the texture the file keeps under
/// it (the Berserk Elemental's water keeps its body's): before a bake reads it.
/// A track keyed by the animations keeps the file's, which is its default.
void SettleSequenceStills(::whiteout::models::wem::Document& document);

/// Each colour map a global loop's texture-index track drives, given a video
/// of the textures it steps through and named by it; the track goes. Every
/// other texture-index track goes too: StarCraft II has no texture switch, and
/// a video has no alpha for a normal map's x. The document index of each video
/// made, and its video. Given @p only, the tracks of that set alone: the
/// others' stay, as a StarCraft set *Add* made leaves the Warcraft III ones.
std::map<u32, SequenceVideo> CrossTextureSequences(
    ::whiteout::models::wem::Document& document, io::IContentProvider* provider,
    ::whiteout::models::wem::Diagnostics& diagnostics,
    ::whiteout::models::wem::ProfileId only = ::whiteout::models::wem::ProfileId::Count);

/// Into @p videos, each `.ogv` @p document holds that it did not just make --
/// what a StarCraft set *Add* made -- read through @p provider: its rate from
/// its header, its still the texture whose name it took.
void AdoptDocumentVideos(const ::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                         std::map<u32, SequenceVideo>& videos);

/// On the written @p model, each layer naming one of @p videos (by the path
/// the document gives it, @p document's) plays it: flag, rate and play state,
/// as Blizzard's state them. A slot that cannot play one names its still.
void StateVideoLayers(::whiteout::m3::Model& model, const ::whiteout::models::wem::Document& document,
                      const std::map<u32, SequenceVideo>& videos);

/// The same, on the `.m3` blocks of @p document's @p profile set, which an
/// export writes as they are.
void StateVideoBlocks(::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId profile,
                      const std::map<u32, SequenceVideo>& videos);

// A map that cannot play a video -- a normal map, whose x rides an alpha a
// video lacks, and the colour and emissive of a see-through Reforged material,
// whose alpha StarCraft II blends by (a video there drew the Naga Spawning
// Grounds' pool black, then still) -- steps through its sequence as a
// flipbook: one column of cells, frame i in cell i. The layer's frame
// replaces its UVs' transform and does not wrap inside a cell, but a single
// column keeps u's tiling, and the tile past v = 1 reads the next cell, the
// water a step on: no seam a Berserk Elemental's tiled water shows.

/// What a global loop's texture-index track steps through, at the middle of
/// each of a power of two of equal frames, at most @p maxFrames.
struct LoopStrip {
    std::vector<u32> textures;
    u32 loopMs = 0;
};

/// @p channel's strip; empty when the animations key it, or it shows one
/// texture throughout.
LoopStrip StripOf(const ::whiteout::models::wem::Document& document, u32 model,
                  const ::whiteout::models::wem::AnimChannel& channel, u32 maxFrames);

/// Channel @p channelId becomes the frame track of a @p count-cell flipbook
/// on layer @p ordinal: `TextureIndex`, cell i held from i/count of its loop.
void KeyFlipbookFrames(::whiteout::models::wem::Document& document, u32 model, u32 channelId, u32 ordinal,
                       u32 count);

/// A new channel keyed as @p channelId is, in every clip and track set: a
/// layer that steps through a flipbook beside another (a colour's alpha) needs
/// a frame track of its own. Its id, or `kInvalidIndex` for no such channel.
u32 CopyChannel(::whiteout::models::wem::Document& document, u32 model, u32 channelId);

/// The name a @p rows-cell flipbook of @p stem goes by, and the cells a name
/// says it has: 0 for any texture no flipbook made.
std::string FlipbookPath(const std::string& stem, u32 rows);
u32 FlipbookRows(const std::string& path);

/// On the written @p model, each layer naming a flipbook takes its grid.
void StateFlipbookLayers(::whiteout::m3::Model& model);

/// The same, on the `.m3` blocks of @p document's @p profile set.
void StateFlipbookBlocks(::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId profile);

} // namespace whiteout::flakes

#pragma once

// Theora video in an Ogg stream (`.ogv`), what a StarCraft II video layer
// plays (LAYR flag 0x200): written for a Warcraft III texture sequence, read
// for the viewer's playback. A frame is RGBA8 rows, top row first. Video has
// no alpha: it is dropped going in and opaque coming out.

#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// The frames of a video, all one size.
struct VideoFrames {
    u32 width = 0;
    u32 height = 0;
    f32 fps = 0;
    std::vector<std::vector<u8>> rgba; ///< `width * height * 4` bytes each.
};

/// Whether this build carries the codec (`WDX_ENABLE_THEORA`).
bool HasVideoCodec();

/// @p video as an `.ogv` at Theora quality @p quality (0..63); empty, with
/// @p problem said, when it cannot be.
std::vector<u8> EncodeOgv(const VideoFrames& video, int quality, std::string& problem);

/// The frames of an `.ogv`, each halved until no side passes @p maxSide, and
/// no more than @p byteBudget of them in all: past that every n-th is kept and
/// the rate divided by n, so the loop keeps its length.
std::optional<VideoFrames> DecodeOgv(std::span<const u8> bytes, u32 maxSide, usize byteBudget,
                                     std::string& problem);

/// The frame rate an `.ogv`'s Theora header states; 0 when it holds none.
f32 OgvFrameRate(std::span<const u8> bytes);

/// Hands the renderer this decoder (`renderer::assets::SetVideoDecoder`), so
/// a video layer plays; a no-op without the codec.
void RegisterVideoDecoder();

} // namespace whiteout::flakes

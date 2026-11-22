#pragma once

// The decoder for a video texture (a StarCraft II layer's `.ogv`). The codec
// is a dependency of the viewer's converters, not of this library, so the host
// that has one hands it in; without one a video layer draws nothing.

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::assets {

/// Every frame of a video: RGBA8, top row first, all one size.
struct DecodedVideo {
    i32 width = 0;
    i32 height = 0;
    f32 fps = 0;
    std::vector<std::vector<u8>> frames;
};

using VideoDecodeFn = bool (*)(std::span<const u8> bytes, DecodedVideo& out);

void SetVideoDecoder(VideoDecodeFn decode);
VideoDecodeFn GetVideoDecoder();

} // namespace whiteout::flakes::renderer::assets

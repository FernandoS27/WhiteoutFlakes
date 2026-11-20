#pragma once

// The texture a PopcornFX layer's life flipbook writes (P4.6, D§10.2, I14):
// each cell its renderer's texture, or the atlas cell it names, shrunk to the
// flipbook's cell and tinted by the cell's multiply. A cell's mips are its
// own, so none bleeds into the next at a distance, and every side is whole
// blocks, so none bleeds under block compression.

#include "corn_fit.h"
#include "texture_codec.h"

#include <array>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// The textures PopcornFX renderers name, each decoded once, and the life
/// flipbooks that tint them.
class CornFlipbookTextures {
public:
    explicit CornFlipbookTextures(io::IContentProvider& provider) : provider_(provider) {}

    /// The width and height of the texture a renderer names; none when it
    /// does not decode.
    std::optional<std::array<u32, 2>> Size(const std::string& path);

    /// @p flipbook's texture, encoded, and how far block compression moves a
    /// cell's colour: the most any cell's mean moves in a lane, as a share of
    /// the brightest cell's (Rule A's peak).
    EncodedTexture Write(const corn_fit::LifeFlipbook& flipbook, f64& drift);

private:
    const ::whiteout::textures::Texture* Source(const std::string& path);

    io::IContentProvider& provider_;
    std::mutex mutex_;
    std::map<std::string, std::optional<::whiteout::textures::Texture>> decoded_;
};

} // namespace whiteout::flakes

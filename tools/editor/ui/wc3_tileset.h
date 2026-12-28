#pragma once

// Warcraft III's tileset as the interface names it, and the menus that decide
// which files a doodad's replaceable textures are: the tileset, the one
// destructable among several that share a model, and blighted ground.

#include "whiteout/flakes/util/replaceable_paths.h" // Tileset

#include <string>
#include <string_view>

namespace whiteout::flakes {
struct UiContext;
}

namespace whiteout::flakes::ui {

/// @p tileset's name in the interface's language.
const char* TilesetLabel(io::Tileset tileset);
/// The names of the tilesets @p letters are, as the game's tables list them.
std::string TilesetLabels(std::string_view letters);

/// The Tileset menu, and for a model whose textures there is a choice of, the
/// Texture menu and the Blighted box under it. Nothing here goes in the model.
class Wc3TilesetMenus {
public:
    explicit Wc3TilesetMenus(UiContext& ctx) : ctx_(ctx) {}
    void Build();

private:
    void BuildTilesets();
    void BuildTextures();
    void BuildBlight();

    UiContext& ctx_;
    /// The blighted file last looked for, and whether the game has it: asked
    /// once, as looking reads it.
    std::string blightFile_;
    bool blightThere_ = false;
};

} // namespace whiteout::flakes::ui

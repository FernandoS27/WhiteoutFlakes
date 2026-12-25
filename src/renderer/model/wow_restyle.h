#pragma once

// A World of Warcraft character in its next look, read but not shown: what
// ModelLoader::PrepareWowRestyle makes and ApplyWowRestyle puts on the actor on
// screen, which stays the actor it is.

#include "renderer/profiles/wow/wow_character_appearance.h"

#include <memory>
#include <vector>

namespace whiteout::flakes::renderer::assets {
class AssetPreload;
}

namespace whiteout::flakes::renderer::model {

/// A model on a character: what it is, and the actor that shows it.
struct WowWornModel {
    io::wow::WornModel model;
    u32 actor = 0;
};

/// A worn model read and dressed, or null, and what glows on it by its number
/// in WornModel::glows.
struct WowWornRead {
    std::shared_ptr<io::M2ModelAdapter> model;
    std::vector<std::shared_ptr<io::M2ModelAdapter>> glows;
};

struct WowRestyle {
    profiles::wow::CharacterLook look;
    /// By @ref look's models; null for one the actor has on already and for one
    /// that cannot be read.
    std::vector<WowWornRead> read;
    /// The textures the new ones bind, and the cape's, held so that they are
    /// there before anything is taken off.
    std::shared_ptr<const assets::AssetPreload> textures;
};

} // namespace whiteout::flakes::renderer::model

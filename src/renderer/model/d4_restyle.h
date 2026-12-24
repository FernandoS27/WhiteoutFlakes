#pragma once

// A Diablo IV actor in its next outfit, read but not shown: what
// ModelLoader::PrepareD4Restyle makes and ApplyD4Restyle puts on screen: other
// colours on the one there, or, for any other change, a new one in its place
// under its handle.

#include <memory>

namespace whiteout::flakes::io {
class D4ModelAdapter;
struct D4PlayerDesc;
}
namespace whiteout::flakes::renderer::assets {
class AssetPreload;
}

namespace whiteout::flakes::renderer::model {

struct ModelData;

struct D4Restyle {
    /// Set for a change of colours alone, and then all but @ref textures is null.
    std::shared_ptr<const io::D4PlayerDesc> colours;
    std::shared_ptr<io::D4ModelAdapter> adapter;
    /// Its one Build(), staged when it is applied.
    std::shared_ptr<const ModelData> data;
    /// The textures it and its weapons bind, held so that the ones the old
    /// outfit does not share are there before it is taken off.
    std::shared_ptr<const assets::AssetPreload> textures;
};

} // namespace whiteout::flakes::renderer::model

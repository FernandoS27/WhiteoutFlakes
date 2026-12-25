#pragma once

// A Diablo II Resurrected player in its next outfit, read but not shown: what
// ModelLoader::PrepareD2rRestyle makes and ApplyD2rRestyle puts on screen.
// Other items are another assembly; the parts, colours and stance are told to
// the one that is there.

#include <memory>

namespace whiteout::flakes::io {
class D2rModelAdapter;
struct D2rOutfit;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer::assets {
class AssetPreload;
}

namespace whiteout::flakes::renderer::model {

struct ModelData;

struct D2rRestyle {
    std::shared_ptr<const io::D2rOutfit> outfit;
    /// Null, with what follows, when the items are the ones worn.
    std::shared_ptr<io::D2rModelAdapter> adapter;
    std::shared_ptr<const ModelData> data;
    /// Its textures, there before the old outfit is taken off.
    std::shared_ptr<const assets::AssetPreload> textures;
};

} // namespace whiteout::flakes::renderer::model

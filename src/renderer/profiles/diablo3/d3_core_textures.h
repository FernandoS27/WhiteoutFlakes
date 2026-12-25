#pragma once

// The core assets Diablo III binds where a material supplies nothing
// (io::D3CoreTexture): `black`, `flat_NM`, `irradiance`, the dye ramp and the
// rest, each acquired once by its CoreTOC name through the asset manager.
//
// Outside the per-model texture id space on purpose: a look change re-stages a
// model's own textures, and these belong to no model.

#include "renderer/assets/asset_claim.h"
#include "gfx/gfx.h"
#include "io/d3/d3_types.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes {
struct ContentRef;
}
namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::diablo3 {

/// @brief Where @p kind lives: by file id where @p provider's storage answers
///        one (the CoreTOC name in the Textures group), by path for a plain
///        tree. The asset manager dedupes by this ref, so whoever acquires it
///        first warms it for everyone.
ContentRef D3CoreTextureRef(io::IContentProvider* provider, io::D3CoreTexture kind);

/// @brief The asset sub-kind @p kind is acquired as (a cube for the irradiance).
u32 D3CoreTextureSubKind(io::D3CoreTexture kind);

class D3CoreTextures {
public:
    explicit D3CoreTextures(RenderService& rs);

    /// @brief @p kind's texture, or a placeholder until it lands: black, and a
    ///        black cube for the irradiance.
    gfx::TextureHandle Get(io::D3CoreTexture kind);

private:
    RenderService& rs_;
    std::array<assets::AssetClaim, static_cast<usize>(io::D3CoreTexture::Count)> textures_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo3

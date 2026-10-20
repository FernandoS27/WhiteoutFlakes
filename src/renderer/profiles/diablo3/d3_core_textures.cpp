#include "renderer/profiles/diablo3/d3_core_textures.h"

#include "renderer/assets/asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/content_ref.h"

#include <string>

namespace whiteout::flakes::renderer::profiles::diablo3 {

ContentRef D3CoreTextureRef(io::IContentProvider* provider, io::D3CoreTexture kind) {
    const std::string name = io::D3CoreTextureName(kind);
    if (provider) {
        if (const u32 id = provider->FileIdForPath("Base/Textures/" + name + ".tex"))
            return ContentRef::FromFileId(id);
    }
    return ContentRef::FromPath("Textures/" + name + ".tex");
}

u32 D3CoreTextureSubKind(io::D3CoreTexture kind) {
    return io::D3CoreTextureIsCube(kind) ? assets::kTextureCubeSubKind : assets::kSoleSubKind;
}

D3CoreTextures::D3CoreTextures(RenderService& rs) : rs_(rs) {
    slots_.fill(assets::AssetManager::kInvalidSlot);
}

gfx::TextureHandle D3CoreTextures::Get(io::D3CoreTexture kind) {
    const auto& defaults = rs_.Textures().GetDefaults();
    const bool cube = io::D3CoreTextureIsCube(kind);
    const gfx::TextureHandle placeholder = cube ? defaults.BlackCube : defaults.Black;
    const usize i = static_cast<usize>(kind);
    if (kind == io::D3CoreTexture::None || i >= slots_.size())
        return placeholder;
    if (slots_[i] == assets::AssetManager::kInvalidSlot) {
        slots_[i] = rs_.Assets().Acquire(assets::AssetKind::Texture, D3CoreTextureSubKind(kind),
                                         D3CoreTextureRef(rs_.Scene().ActiveContentProvider(), kind));
    }
    const gfx::TextureHandle tex = rs_.Assets().TextureOf(slots_[i]);
    return tex != gfx::TextureHandle::Invalid ? tex : placeholder;
}

} // namespace whiteout::flakes::renderer::profiles::diablo3

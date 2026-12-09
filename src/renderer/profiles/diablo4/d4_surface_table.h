#pragma once

// D4SurfaceTable — what each Diablo IV geoset draws with (P5.3).
//
// One surface per geoset (a LOD-0 sub-object): the block of the material its
// look draws (d4_material_block.h), which the adapter builds, with the block's
// bindings as texture indices.

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class D4ModelAdapter;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4Surface {
    D4Family family = D4Family::NotDrawn;
    D4MaterialData data{};
    /// Each binding's texture as an index into the adapter's GetTextures(); -1 for none.
    std::array<i32, kD4Bindings> textures{};
    core::BlendClass blend = core::BlendClass::Opaque;
    /// The VFX family's own blend and depth write (pass 0's).
    D4Blend passBlend;
    bool depthWrite = true;
    bool twoSided = false;
    std::string shader;
    /// A player piece's slot dye (P8.5); none draws with the actor's.
    std::optional<D4ActorAppearance> dye;
};

class D4SurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::D4;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }
    const D4Surface* Surface(u32 i) const {
        return i < surfaces_.size() ? &surfaces_[i] : nullptr;
    }
    std::vector<D4Surface>& Surfaces() {
        return surfaces_;
    }
    /// The actor's dyes, which every surface without its own draws with.
    const D4ActorAppearance& Appearance() const {
        return appearance_;
    }
    /// What surface @p s draws with: its slot's dye, else the actor's.
    const D4ActorAppearance& AppearanceOf(const D4Surface& s) const {
        return s.dye ? *s.dye : appearance_;
    }
    void SetAppearance(const D4ActorAppearance& a) {
        appearance_ = a;
    }
    /// Whether the weather's hero direct lights reach the actor.
    bool HeroLights() const {
        return heroLights_;
    }
    void SetHeroLights(bool on) {
        heroLights_ = on;
    }

private:
    std::vector<D4Surface> surfaces_;
    D4ActorAppearance appearance_ = D4ActorAppearance::Off();
    bool heroLights_ = false;
};

/// @brief One surface per geoset of @p adapter, in geoset order.
std::unique_ptr<D4SurfaceTable> BuildD4SurfaceTable(const io::D4ModelAdapter& adapter);

} // namespace whiteout::flakes::renderer::profiles::diablo4

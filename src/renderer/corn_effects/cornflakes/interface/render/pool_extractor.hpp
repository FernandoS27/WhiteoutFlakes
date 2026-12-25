#pragma once

#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/sim/particle_pool.hpp>

#include <array>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::cornflakes {

struct RenderInputMap {
    std::array<std::string_view, kRenderSlotCount> names{};
};

/// Where a renderer reads one of its inputs.
struct RenderSource {
    static constexpr u16 kConstant = 0xFFFFU;

    u8 components = 0; ///< 0: the effect binds nothing to the input.
    u16 slot = kConstant;
    std::array<f32, 4> constant{}; ///< Every particle's value, when it is no field's.
};

struct RenderSources {
    std::array<RenderSource, kRenderSlotCount> slots{};
    /// Every input of the renderer its material names, four lanes a particle; an
    /// input the layer binds no field to has no values.
    std::vector<std::pair<std::string_view, RenderSource>> named;
};

/// @p fieldCount: the fields a particle of the layer has.
RenderSources resolveRenderSources(const LayerProgram& layer, const LayerRenderer& renderer,
                                   const RenderInputMap& mapping, std::size_t fieldCount);

/// The living particles of a layer as @p renderer draws them, in slot order.
/// @p named: with the inputs its material names.
RenderPacket extractFromPool(const ParticlePool& pool, const LayerRenderer& renderer,
                             const RenderSources& sources, bool named, IArena& arena);

RenderInputMap buildRenderInputMapFromAsset(const LayerRenderer& renderer, const LayerProgram& layer);

inline bool hasAssetInputBindings(const LayerRenderer& renderer) noexcept {
    return !renderer.particleInputs.empty();
}

}

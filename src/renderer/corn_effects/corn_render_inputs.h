#pragma once

// Which fields each renderer of a PopcornFX layer draws, as the viewer binds
// them: the asset's input pins, else each renderer's `n<id>__` node prefix,
// else the layer-wide inference by field name. Shared by the viewer's emitter
// and the effect recorder (WC3_CORN_TO_SC2_PLAN.md §4), so a recording holds
// exactly what is drawn.

#include <cornflakes/interface/render/pool_extractor.hpp>

#include <cstddef>
#include <vector>

namespace whiteout::cornflakes {
struct LayerProgram;
class EffectRuntime;
} // namespace whiteout::cornflakes

namespace whiteout::flakes::renderer::corn_effects {

/// Per renderer of @p lp, in order, the map the runtime draws it with.
std::vector<::whiteout::cornflakes::RenderInputMap> RendererInputMaps(const ::whiteout::cornflakes::LayerProgram& lp);

/// Sets every layer's input maps on @p rt as the viewer draws them, then every
/// layer's starting pool size.
void ApplyRenderInputMaps(::whiteout::cornflakes::EffectRuntime& rt, std::size_t poolSize);

} // namespace whiteout::flakes::renderer::corn_effects

#pragma once

// OwMaterialConstants — an Overwatch surface's description as its shader reads
// it (ow_material.slang's OwMaterialData). Free of the device, so what measures
// the shader against the game's fills the same block.

#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::io {
struct OwGraphDesc;
struct OwSurfaceDesc;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

/// The maps ow_material.slang has registers for, from t0.
inline constexpr u32 kOwMapSlots = 14;

struct alignas(16) OwMaterialConstants {
    Vector4f head{0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f options{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<Vector4f, kOwMapSlots> uv{};
    std::array<Vector4f, 4> uvSets{};
    std::array<Vector4f, 33> values{};
    std::array<Vector4f, 24> patterns{};
    Vector4f patternRange{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<Vector4f, 56> dyes{};
};
static_assert(sizeof(OwMaterialConstants) == 134 * 16);

/// @p unitsPerMetre is of the space the surface is lit in, whose axes are the renderer's.
OwMaterialConstants BuildOwMaterialConstants(const io::OwSurfaceDesc& desc, f32 unitsPerMetre);
/// The same block as a graph's shader reads it (ow_graph.slang).
OwMaterialConstants BuildOwGraphConstants(const io::OwGraphDesc& graph, f32 unitsPerMetre);

} // namespace whiteout::flakes::renderer::profiles::overwatch

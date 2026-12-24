#pragma once

// OwSurfaceTable — what each Overwatch geoset draws with: its material as
// OwDescribeMaterial read it and its maps as indices into the adapter's
// textures. One surface per geoset, in geoset order, and after them all a
// second one for each geoset of strands, whose soft edges go over the solid.

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "io/ow/ow_material.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <vector>

namespace whiteout::flakes::io {
class OwModelAdapter;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

struct OwSurface {
    io::OwSurfaceDesc desc;
    /// Indices into the adapter's GetTextures(); -1 for none.
    i32 baseColor = -1;
    i32 normal = -1;
    i32 packed = -1;
    i32 occlusion = -1;
    i32 emission = -1;
    i32 opacity = -1;
    std::array<i32, 3> extra{-1, -1, -1}; ///< OwSurfaceDesc::extra.
    core::BlendClass blend = core::BlendClass::Opaque;
    bool soft = false; ///< The second surface of strands.
    u32 softOver = 0;  ///< The index of a geoset's second surface; 0 for none.
};

class OwSurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::Overwatch;

    explicit OwSurfaceTable(std::vector<OwSurface> surfaces) : surfaces_(std::move(surfaces)) {}

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }
    const OwSurface* Surface(u32 i) const {
        return i < surfaces_.size() ? &surfaces_[i] : nullptr;
    }

private:
    std::vector<OwSurface> surfaces_;
};

std::unique_ptr<OwSurfaceTable> BuildOwSurfaceTable(const io::OwModelAdapter& adapter);

} // namespace whiteout::flakes::renderer::profiles::overwatch

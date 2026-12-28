#pragma once

// OwSurfaceTable — what each Overwatch geoset draws with: its material as
// OwDescribeMaterial read it and its maps as indices into the adapter's
// textures. One surface per geoset, in geoset order, and after them all a
// second one for each geoset of strands, whose soft edges go over the solid.

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "io/ow/ow_material.h"
#include "renderer/profiles/overwatch/ow_material_constants.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class OwModelAdapter;
struct OwGameMaterial;
struct OwGraph;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

struct OwSurface {
    io::OwSurfaceDesc desc;
    /// OwSurfaceDesc::maps as indices into the adapter's GetTextures(); -1 for none.
    std::array<i32, io::OwSurfaceDesc::kMaps> maps{};
    i32 cube = -1; ///< The same of OwOwnLightDesc::cube.
    i32 skin = -1; ///< Of skin, what light does in it; a graph has other maps in @ref maps.
    /// What the shader reads of @ref desc.
    OwMaterialConstants constants;
    core::BlendClass blend = core::BlendClass::Opaque;
    /// The shader of its own that draws it, of which @ref desc says no more than how that
    /// lies in the frame; null for none.
    const io::OwGraph* graph = nullptr;
    /// Of one with a graph: what is drawn where the backend has no shader for that.
    std::shared_ptr<const OwSurface> standIn;
    bool soft = false; ///< The second surface of strands.
    u32 softOver = 0;  ///< The index of a geoset's second surface; 0 for none.
    /// What the game draws it with, where the cache reads that; null otherwise.
    std::shared_ptr<const io::OwGameMaterial> game;
    /// By register, as @ref maps.
    std::vector<std::pair<u32, i32>> gameMaps;
    i32 node = -1; ///< The one all its vertices follow; -1 where they follow several.
    /// Of a decal: the geoset it lies on, where that may be lit as it is drawn.
    i32 ground = kDeferredGround;
    static constexpr i32 kDeferredGround = -1; ///< It is in the G-buffer for certain.
    static constexpr i32 kNoGround = -2;       ///< The model has none: a map has it lie on others.

    /// Whether a G-buffer can hold it: a solid one of the plain kinds that brings no
    /// colour and no light of its own.
    bool deferrable() const;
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
    /// Whether any asks how far behind it the scene is.
    bool ReadsDepth() const;

private:
    std::vector<OwSurface> surfaces_;
};

std::unique_ptr<OwSurfaceTable> BuildOwSurfaceTable(const io::OwModelAdapter& adapter);

} // namespace whiteout::flakes::renderer::profiles::overwatch

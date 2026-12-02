#pragma once

// D2rSurfaceTable — what each Diablo II Resurrected geoset draws with.
//
// One surface per geoset (a triangle group of one mesh), built from the
// geoset's material: the three maps the plain PBR reads, and the material's
// own alpha test, sidedness and emission. The technique decides the blend; a
// technique this shading has no program for draws as the standard one, which
// is milestone 1's whole claim (D2R_MODELS_PLAN.md §6, Q1).

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class D2rModelAdapter;
}

namespace whiteout::flakes::renderer::profiles::diablo2r {

struct D2rSurface {
    /// Indices into the adapter's GetTextures(); -1 where the material names
    /// none, which the shading reads as "use the vertex's own".
    i32 albedo = -1;
    i32 normal = -1;
    i32 orm = -1;
    core::BlendClass blend = core::BlendClass::Opaque;
    /// `PrimaryAlphaThreshold`, where `PrimaryAlphaThresholdEnabled` is set
    /// (or the technique always cuts out); 0 for no test.
    f32 alphaThreshold = 0.0f;
    /// `AlphaIntensity`, the decal techniques' opacity.
    f32 alphaScale = 1.0f;
    /// `EmissiveIntensity`: the ORM's alpha is its inverted mask.
    f32 emissive = 0.0f;
    bool twoSided = false;
    std::string technique;
    /// A copy of the model an object effect draws with its own material (D2R's
    /// ModelInstanceTracking): the effect's emitter; -1 for the model's own.
    i32 fxEffect = -1;
};

class D2rSurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::D2r;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }
    const D2rSurface* Surface(u32 i) const {
        return i < surfaces_.size() ? &surfaces_[i] : nullptr;
    }

    std::vector<D2rSurface>& Surfaces() {
        return surfaces_;
    }

private:
    std::vector<D2rSurface> surfaces_;
};

/// @brief One surface per geoset of @p adapter, in geoset order.
std::unique_ptr<D2rSurfaceTable> BuildD2rSurfaceTable(const io::D2rModelAdapter& adapter);

} // namespace whiteout::flakes::renderer::profiles::diablo2r

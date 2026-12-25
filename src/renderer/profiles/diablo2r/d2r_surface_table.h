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

#include <whiteout/models/d2r/item_colour.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class D2rModelAdapter;
struct D2rHairTable;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer::profiles::diablo2r {

/// A StandardHair material, which the hair program lights through its table
/// (`ps_hair_p`). Without a table it draws as the standard surface.
struct D2rHairSurface {
    i32 hrt = -1;  ///< Height, root and (alpha) the lit share.
    i32 flow = -1; ///< The strands' direction, in tangent space.
    std::shared_ptr<const io::D2rHairTable> table;
    // The material's values, with the game's defaults.
    f32 rootInfluence = 0.125f;
    f32 heightInfluence = 0.125f;
    f32 thickness = 2.0f;
    f32 diffuse = 1.0f;
    f32 specular = 1.0f;
};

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
    D2rHairSurface hair;
    /// A player's item: the colour it has, and the map that says where.
    i32 mask = -1;
    std::optional<::whiteout::models::d2r::ColorTransform> tint;
    /// A hair surface's blended twin, appended after the geosets' own: the
    /// strands the cut drops, drawn as the game's ALPHA_BLEND hair program
    /// draws them. -1 for none; `hairFringe` marks the twin itself.
    i32 fringe = -1;
    bool hairFringe = false;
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

/// @brief One surface per geoset of @p adapter, in geoset order, then each
///        hair surface's blended twin.
std::unique_ptr<D2rSurfaceTable> BuildD2rSurfaceTable(const io::D2rModelAdapter& adapter);

/// @brief Give @p table's surfaces the colours @p adapter's items have now.
void RefreshD2rTints(D2rSurfaceTable& table, const io::D2rModelAdapter& adapter);

} // namespace whiteout::flakes::renderer::profiles::diablo2r

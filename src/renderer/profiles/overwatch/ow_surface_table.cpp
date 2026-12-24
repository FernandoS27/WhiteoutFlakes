#include "renderer/profiles/overwatch/ow_surface_table.h"

#include "io/ow/ow_model_adapter.h"

namespace whiteout::flakes::renderer::profiles::overwatch {

std::unique_ptr<OwSurfaceTable> BuildOwSurfaceTable(const io::OwModelAdapter& adapter) {
    std::vector<OwSurface> surfaces;
    surfaces.reserve(adapter.Geosets().size());
    for (usize g = 0; g < adapter.Geosets().size(); ++g) {
        const auto maps = adapter.MapsOf(g);
        OwSurface surface;
        surface.desc = adapter.SurfaceOf(g).desc;
        surface.baseColor = maps.baseColor;
        surface.normal = maps.normal;
        surface.packed = maps.packed;
        surface.occlusion = maps.occlusion;
        surface.emission = maps.emission;
        surface.opacity = maps.opacity;
        surface.extra = maps.extra;
        switch (surface.desc.alpha) {
        case io::OwSurfaceDesc::Alpha::Opaque:
            surface.blend = core::BlendClass::Opaque;
            break;
        case io::OwSurfaceDesc::Alpha::Cutout:
        case io::OwSurfaceDesc::Alpha::Strands:
            surface.blend = core::BlendClass::AlphaKey;
            break;
        case io::OwSurfaceDesc::Alpha::Blend:
            surface.blend = core::BlendClass::Transparent;
            break;
        }
        surfaces.push_back(surface);
    }
    const usize geosets = surfaces.size();
    for (usize g = 0; g < geosets; ++g) {
        if (surfaces[g].desc.alpha != io::OwSurfaceDesc::Alpha::Strands)
            continue;
        OwSurface soft = surfaces[g];
        soft.blend = core::BlendClass::Transparent;
        soft.soft = true;
        surfaces[g].softOver = static_cast<u32>(surfaces.size());
        surfaces.push_back(soft);
    }
    return std::make_unique<OwSurfaceTable>(std::move(surfaces));
}

} // namespace whiteout::flakes::renderer::profiles::overwatch

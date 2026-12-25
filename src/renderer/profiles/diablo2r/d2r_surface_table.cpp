#include "renderer/profiles/diablo2r/d2r_surface_table.h"

#include "io/d2r/d2r_model_adapter.h"

#include <whiteout/models/d2r/model.h>

namespace whiteout::flakes::renderer::profiles::diablo2r {

namespace d2r = ::whiteout::models::d2r;

namespace {

bool Enabled(const d2r::Material& m, std::string_view name) {
    const auto v = m.scalar(name);
    return v && *v != 0.0f;
}

} // namespace

std::unique_ptr<D2rSurfaceTable> BuildD2rSurfaceTable(const io::D2rModelAdapter& adapter) {
    auto table = std::make_unique<D2rSurfaceTable>();
    const usize count = adapter.Geosets().size();
    table->Surfaces().reserve(count);
    for (usize g = 0; g < count; ++g) {
        D2rSurface s;
        const auto maps = adapter.MapsOf(g);
        s.fxEffect = adapter.Geosets()[g].fxEffect;
        if (s.fxEffect >= 0) {
            // Drawn by its effect's material alone.
            s.blend = core::BlendClass::Transparent;
            s.twoSided = true;
            table->Surfaces().push_back(std::move(s));
            continue;
        }
        s.albedo = maps.albedo;
        s.normal = maps.normal;
        s.orm = maps.orm;
        s.mask = maps.mask;
        if (const d2r::Material* m = adapter.MaterialOf(g)) {
            s.technique = m->techniqueName;
            s.twoSided = Enabled(*m, "IsDoubleSided");
            s.emissive = m->scalar("EmissiveIntensity").value_or(0.0f);
            const f32 threshold = m->scalar("PrimaryAlphaThreshold").value_or(0.5f);
            if (Enabled(*m, "PrimaryAlphaThresholdEnabled"))
                s.alphaThreshold = threshold;
            switch (m->technique) {
            case d2r::Technique::AlphaThreshold:
            case d2r::Technique::Foliage:
                // Cut out by what they are, whatever the flag says.
                s.alphaThreshold = threshold > 0.0f ? threshold : 0.5f;
                break;
            case d2r::Technique::StandardHair:
                // Cards of strands, cut at a half. The game blends what the
                // cut drops through its OIT pass, which the viewer lacks.
                s.alphaThreshold = 0.5f;
                s.twoSided = true;
                s.hair.hrt = maps.hrt;
                s.hair.flow = maps.flow;
                s.hair.table = maps.hairTable;
                s.hair.rootInfluence = m->scalar("RootInfluence").value_or(0.125f);
                s.hair.heightInfluence = m->scalar("HeightInfluence").value_or(0.125f);
                s.hair.thickness = m->scalar("Thickness").value_or(2.0f);
                s.hair.diffuse = m->scalar("Diffuse").value_or(1.0f);
                s.hair.specular = m->scalar("Specular").value_or(1.0f);
                break;
            case d2r::Technique::Grunge:
            case d2r::Technique::Glass:
                // Decals (blood, dirt) and glass lie over other geometry.
                s.blend = core::BlendClass::Transparent;
                s.alphaScale = m->scalar("AlphaIntensity").value_or(1.0f);
                break;
            default:
                break;
            }
            if (s.blend == core::BlendClass::Opaque && s.alphaThreshold > 0.0f)
                s.blend = core::BlendClass::AlphaKey;
        }
        table->Surfaces().push_back(std::move(s));
    }
    // Strands under the cut, which the game blends through its OIT pass; a
    // sorted blend stands in for it.
    for (usize g = 0; g < count; ++g) {
        if (!table->Surfaces()[g].hair.table)
            continue;
        D2rSurface twin = table->Surfaces()[g];
        twin.blend = core::BlendClass::Transparent;
        twin.hairFringe = true;
        table->Surfaces()[g].fringe = static_cast<i32>(table->Surfaces().size());
        table->Surfaces().push_back(std::move(twin));
    }
    RefreshD2rTints(*table, adapter);
    return table;
}

void RefreshD2rTints(D2rSurfaceTable& table, const io::D2rModelAdapter& adapter) {
    auto& surfaces = table.Surfaces();
    for (usize g = 0; g < adapter.Geosets().size() && g < surfaces.size(); ++g) {
        D2rSurface& s = surfaces[g];
        const d2r::ColorTransform* tint = s.mask >= 0 ? adapter.TintOf(g) : nullptr;
        s.tint = tint ? std::optional(*tint) : std::nullopt;
        if (s.fringe >= 0)
            surfaces[static_cast<usize>(s.fringe)].tint = s.tint;
    }
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

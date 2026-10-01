#include "wmo_surface_table.h"

#include "io/wow/wmo_model_adapter.h"

#include <whiteout/models/wow/wmo/runtime.h>

namespace whiteout::flakes::renderer::profiles::wow {

namespace wmo = ::whiteout::models::wow::wmo;

namespace {

Vector3f Rgb(const wmo::Color& c) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
}

} // namespace

std::unique_ptr<WmoSurfaceTable> BuildWmoSurfaceTable(
    const wmo::Model& model, std::span<const io::WmoBatchRef> batches,
    std::span<const std::array<i32, 9>> materialTextures, u32 rootFileId,
    std::span<const u16> activeDoodadSets, std::span<const io::WmoLiquidRef> liquids,
    std::span<const io::WmoDetailRef> details) {
    auto table = std::make_unique<WmoSurfaceTable>();
    const wmo::Root& root = model.root;
    const std::vector<u8> exteriorAmbient = wmo::exteriorAmbientGroups(model);
    const bool unlitList = WmoUnlitListed(rootFileId);

    auto& out = table->Surfaces();
    out.reserve(batches.size());
    for (const io::WmoBatchRef& ref : batches) {
        WmoSurface s;
        s.group = ref.group;
        s.batch = ref.batch;
        s.material = ref.material;
        if (ref.liquid) {
            if (ref.batch < liquids.size()) {
                const io::WmoLiquidRef& l = liquids[ref.batch];
                s.liquid = true;
                s.liquidType = l.type;
                s.liquidMaterial = l.material;
                s.liquidExterior = l.exterior;
                s.liquidTransparent = l.transparent;
                s.liquidTextures = l.textures;
            }
            out.push_back(s);
            continue;
        }
        if (ref.detail) {
            if (ref.batch < details.size()) {
                const io::WmoDetailRef& d = details[ref.batch];
                s.detail = true;
                s.detailDoodad = d.doodad;
                s.detailMode = d.mode;
                s.detailUpright = d.upright;
                s.detailExterior = ref.group < model.groups.size() && model.groups[ref.group] &&
                                   (model.groups[ref.group]->header.flags & 0x8u) != 0;
                s.detailRadius = d.radius;
                s.detailScale = d.detailScale;
                s.detailTextures = d.textures;
                s.detailRamp = d.ramp;
                s.detailRampScaleBias = {d.rampScale, d.rampBias};
                if (ref.group < root.groups.size())
                    s.detailBounds = root.groups[ref.group].bounds;
            }
            out.push_back(s);
            continue;
        }
        s.lod = ref.lod;
        const auto& groups = ref.lod == 0 ? model.groups : model.lodGroups[ref.lod - 1];
        if (ref.group >= groups.size() || !groups[ref.group] ||
            ref.material >= root.materials.size()) {
            out.push_back(s);
            continue;
        }
        if (ref.caster) {
            s.caster = true;
            s.alphaTest = ref.alphaTest;
            if (ref.material < materialTextures.size())
                s.textureId[0] = materialTextures[ref.material][0];
            out.push_back(s);
            continue;
        }
        const wmo::Group& group = *groups[ref.group];
        const wmo::Material& m = root.materials[ref.material];
        const u32 shader = wmo::effectiveShader(root, m);
        const WmoBatchStates states =
            WmoBatchStateFor(m.flags, m.blendMode, shader, ref.batch < group.header.transBatchCount,
                             group.header.flags, group.colorSet0() != nullptr, unlitList);
        s.state = states.slot1;
        s.stateInteriorFog = states.slot0;
        s.materialFlags = m.flags;
        if (ref.material < materialTextures.size()) {
            for (u32 t = 0; t < kWmoTextureSlots; ++t)
                s.textureId[t] = materialTextures[ref.material][t];
        }
        s.sidn = (m.flags & 0x10u) != 0;
        if (s.sidn)
            s.sidnColor = Rgb(m.sidnColor);
        if (ref.material < root.materialExtensions.size()) {
            const wmo::Color c = root.materialExtensions[ref.material].color;
            s.extensionColor = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
        }
        s.exteriorAmbient = ref.group < exteriorAmbient.size() && exteriorAmbient[ref.group] != 0;
        s.interiorGroup = ref.group < root.groups.size() && !(root.groups[ref.group].flags & 0x48u);
        if (ref.material < root.uvAnimations.size()) {
            s.uvAnimation = root.uvAnimations[ref.material];
            const auto& a = s.uvAnimation;
            s.uvAnimated = a.speed0.x != 0.0f || a.speed0.y != 0.0f || a.speed1.x != 0.0f ||
                           a.speed1.y != 0.0f;
        }
        out.push_back(s);
    }

    const auto ambient = wmo::ambientColors(root, activeDoodadSets);
    table->SetAmbient({Rgb(ambient[0]), Rgb(ambient[1]), Rgb(ambient[2])});
    table->SetDoodadSets({activeDoodadSets.begin(), activeDoodadSets.end()});
    table->Lod().context = wmo::lodContext(root);
    table->Lod().current.assign(root.groups.size(), 0);
    std::vector<wmo::GatheredLight> lights;
    for (u32 g = 0; g < model.groups.size(); ++g) {
        const auto group = wmo::gatherLights(model, g, activeDoodadSets);
        lights.insert(lights.end(), group.begin(), group.end());
    }
    table->SetLights(std::move(lights));
    return table;
}

bool WmoSurfaceTable::LodVisible(const WmoSurface& s) const {
    const wmo::LodContext& c = lod_.context;
    // The far proxy (`CWorldViewCull_CullMapObjDefExterior`), from outside.
    if (!lod_.cameraInside) {
        for (const u32 special : {c.special200, c.special20}) {
            if (special != 0xFFu && lod_.wmoLod == special)
                return !s.liquid && !s.detail && s.group == c.firstExterior && s.lod == special;
        }
    }
    const u32 current = s.group < lod_.current.size() ? lod_.current[s.group] : 0;
    return s.lod == current;
}

} // namespace whiteout::flakes::renderer::profiles::wow

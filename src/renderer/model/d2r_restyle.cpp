// A dressed Diablo II Resurrected player in another outfit, in place: the
// Diablo IV sibling's way (d4_restyle.cpp).

#include "renderer/model/d2r_restyle.h"

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_outfit.h"
#include "io/d2r/d2r_unit_assembly.h"
#include "io/d2r/d2r_unit_layout.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/profiles/diablo2r/d2r_surface_table.h"
#include "renderer/profiles/diablo2r/d2r_unit_appearance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::model {

std::unique_ptr<D2rRestyle> ModelLoader::PrepareD2rRestyle(u32 handle, const io::D2rOutfit& outfit,
                                                           std::unique_ptr<D2rRestyle> pending) {
    const auto worn = D2rAdapterOf(handle);
    const io::D2rUnitLayout* layout = worn ? worn->UnitLayout() : nullptr;
    if (!layout || !layout->playerClass)
        return nullptr;
    auto next = std::make_unique<D2rRestyle>();
    next->outfit = std::make_shared<const io::D2rOutfit>(outfit);
    if (outfit.items == (worn->Outfit() ? worn->Outfit()->items : layout->playerItems))
        return next;
    // The model already on its way takes any other change too.
    if (pending && pending->adapter && pending->outfit->items == outfit.items) {
        pending->outfit = std::move(next->outfit);
        return pending;
    }
    auto& cache = D2rCache();
    cache.SetContentProvider(rs_.Scene().ActiveContentProvider());
    const auto bytes = cache.ReadBytes(layout->unitKey);
    if (!bytes || bytes->empty())
        return nullptr;
    next->adapter = io::AssembleD2rUnit(layout->unitKey, *bytes, cache, outfit.items);
    if (!next->adapter)
        return nullptr;
    next->data = std::make_shared<const ModelData>(next->adapter->Build());
    std::vector<ContentRef> refs;
    for (const TextureData& tex : next->adapter->GetTextures())
        if (!tex.sharedKey.empty())
            refs.push_back(ContentRef::FromPath(tex.sharedKey));
    next->textures = std::make_shared<const assets::AssetPreload>(
        rs_.Assets().Preload(assets::AssetKind::Texture, assets::kSoleSubKind, refs));
    return next;
}

bool ModelLoader::D2rRestyleReady(const D2rRestyle& next) const {
    return !next.textures || PreloadLanded(*next.textures);
}

Actor* ModelLoader::ApplyD2rRestyle(u32 handle, D2rRestyle& next) {
    Actor* actor = rs_.Scene().Actors().Find(handle);
    const auto worn = D2rAdapterOf(handle);
    if (!worn)
        return nullptr;
    if (!next.adapter) {
        worn->SetOutfit(next.outfit);
        if (auto* table = core::SurfaceTableCast<profiles::diablo2r::D2rSurfaceTable>(actor->render.surfaceTable.get()))
            profiles::diablo2r::RefreshD2rTints(*table, *worn);
        return RestyleD2rUnit(handle) ? actor : nullptr;
    }
    next.adapter->SetOutfit(next.outfit);
    if (worn->Animation() && next.adapter->Animation())
        next.adapter->Animation()->TakeChoices(*worn->Animation());
    D2rUnits().Apply(*next.adapter);
    actor = ReplaceActor(handle, next.adapter, *next.data);
    if (actor)
        actor->bounds = next.adapter->GetBounds();
    return actor;
}

} // namespace whiteout::flakes::renderer::model

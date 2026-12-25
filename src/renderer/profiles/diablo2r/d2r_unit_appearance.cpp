#include "renderer/profiles/diablo2r/d2r_unit_appearance.h"

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_outfit.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_layout.h"

#include <whiteout/models/d2r/model.h>
#include <whiteout/models/d2r/unit.h>

namespace whiteout::flakes::renderer::profiles::diablo2r {

namespace d2r = ::whiteout::models::d2r;
using Layout = io::D2rUnitLayout;

namespace {

// The by-name choices over each slot's default, in the order they were made.
std::vector<i32> Resolve(const Layout& layout,
                         const std::vector<std::pair<std::string, std::string>>& byName) {
    std::vector<i32> variants;
    variants.reserve(layout.slots.size());
    for (const Layout::Slot& slot : layout.slots)
        variants.push_back(slot.defaultVariant);
    for (const auto& [slotName, variantName] : byName) {
        for (usize s = 0; s < layout.slots.size(); ++s) {
            const Layout::Slot& slot = layout.slots[s];
            if (slotName != "*" && slot.name != slotName)
                continue;
            if (variantName == "none" && slot.canBeEmpty) {
                variants[s] = D2rUnitAppearance::kNone;
                continue;
            }
            for (usize v = 0; v < slot.variants.size(); ++v)
                if (slot.variants[v].name == variantName)
                    variants[s] = static_cast<i32>(v);
        }
    }
    return variants;
}

} // namespace

bool D2rUnitAppearance::IsUnit(const io::D2rModelAdapter& adapter) const {
    return adapter.UnitLayout() != nullptr;
}

D2rUnitAppearance::Choices D2rUnitAppearance::ChoicesFor(const io::D2rModelAdapter& adapter) const {
    Choices choices;
    const Layout* layout = adapter.UnitLayout();
    if (!layout)
        return choices;
    if (const io::D2rOutfit* outfit = adapter.Outfit()) {
        choices.variants = Resolve(*layout, {outfit->parts.begin(), outfit->parts.end()});
        return choices;
    }
    const auto it = byUnit_.find(layout->unitKey);
    if (it != byUnit_.end() && it->second.variants.size() == layout->slots.size())
        choices.variants = it->second.variants;
    else
        choices.variants = Resolve(
            *layout, it != byUnit_.end() ? it->second.byName
                                         : std::vector<std::pair<std::string, std::string>>{});
    return choices;
}

std::vector<u8> D2rUnitAppearance::Visibility(const io::D2rModelAdapter& adapter,
                                              const Choices& choices) const {
    const Layout* layout = adapter.UnitLayout();
    const auto geosets = adapter.Geosets();
    std::vector<u8> hidden(geosets.size(), 0);
    if (!layout || layout->parts.size() != adapter.Parts().size())
        return hidden;

    std::vector<u8> on(layout->parts.size(), 0);
    std::vector<d2r::LayerChange> changes;
    for (usize p = 0; p < layout->parts.size(); ++p) {
        const Layout::Part& part = layout->parts[p];
        const bool chosen =
            part.slot < 0 || (static_cast<usize>(part.slot) < choices.variants.size() &&
                              choices.variants[static_cast<usize>(part.slot)] == part.variant);
        on[p] = chosen ? 1 : 0;
        if (chosen && part.layerChange)
            changes.push_back(*part.layerChange);
    }
    // An attached item rewrites the character's masks, never another item's.
    std::vector<u32> masks(layout->parts.size());
    for (usize p = 0; p < layout->parts.size(); ++p) {
        u32 mask = layout->parts[p].visibleLayers;
        if (layout->parts[p].kind != Layout::PartKind::Item)
            for (const d2r::LayerChange& change : changes)
                mask = d2r::applyLayerChange(mask, change);
        masks[p] = mask;
    }
    const auto parts = adapter.Parts();
    for (usize g = 0; g < geosets.size(); ++g) {
        const auto& geoset = geosets[g];
        const d2r::Mesh& mesh = parts[geoset.part].model->meshes[geoset.mesh];
        // An object effect's copy follows its part's variant, not the layers:
        // Tyrael's wings are on a layer nothing shows, and only the effect draws them.
        if (geoset.fxEffect >= 0) {
            hidden[g] = on[geoset.part] ? 0 : 1;
            continue;
        }
        hidden[g] =
            (!on[geoset.part] || !d2r::layerVisible(mesh.renderLayer, masks[geoset.part])) ? 1 : 0;
    }
    return hidden;
}

std::vector<u8> D2rUnitAppearance::EffectVisibility(const io::D2rModelAdapter& adapter,
                                                    const Choices& choices) const {
    std::vector<u8> hidden(adapter.Effects().size(), 0);
    const Layout* layout = adapter.UnitLayout();
    if (!layout)
        return hidden;
    for (usize s = 0; s < layout->slots.size(); ++s) {
        const i32 chosen = s < choices.variants.size() ? choices.variants[s] : kNone;
        const auto& variants = layout->slots[s].variants;
        for (usize v = 0; v < variants.size(); ++v)
            if (static_cast<i32>(v) != chosen)
                for (const u32 fx : variants[v].effects)
                    if (fx < hidden.size())
                        hidden[fx] = 1;
    }
    return hidden;
}

bool D2rUnitAppearance::Apply(io::D2rModelAdapter& adapter) const {
    if (!IsUnit(adapter))
        return false;
    const Choices choices = ChoicesFor(adapter);
    adapter.SetGeosetHidden(Visibility(adapter, choices));
    adapter.SetEffectHidden(EffectVisibility(adapter, choices));
    if (io::D2rAnimation* animation = adapter.Animation()) {
        const std::string& unit = adapter.UnitLayout()->unitKey;
        const io::D2rOutfit* outfit = adapter.Outfit();
        animation->SetGroupLabels(otherLabel_, layerLabel_);
        // A class this unit offers nothing for (a monster asked for `1hs`)
        // leaves it in its own.
        const std::string chosen = outfit ? outfit->weaponClass : WeaponClassFor(unit);
        if (chosen.empty() || !animation->SetWeaponClass(chosen))
            animation->SetWeaponClass(animation->DefaultWeaponClass());
        animation->SetHoldInPlace(!(outfit ? outfit->travels : TravelsFor(unit)));
    }
    return true;
}

std::string D2rUnitAppearance::WeaponClassFor(std::string_view unitPath) const {
    const auto it = byUnit_.find(io::D2rGamePathKey(unitPath));
    return it != byUnit_.end() ? it->second.weaponClass : std::string{};
}

void D2rUnitAppearance::SetWeaponClass(std::string_view unitPath, std::string_view weaponClass) {
    byUnit_[io::D2rGamePathKey(unitPath)].weaponClass = std::string(weaponClass);
}

bool D2rUnitAppearance::TravelsFor(std::string_view unitPath) const {
    const auto it = byUnit_.find(io::D2rGamePathKey(unitPath));
    return it != byUnit_.end() && it->second.travels;
}

void D2rUnitAppearance::SetTravels(std::string_view unitPath, bool travels) {
    byUnit_[io::D2rGamePathKey(unitPath)].travels = travels;
}

void D2rUnitAppearance::SetGroupLabels(std::string otherClips, std::string layers) {
    otherLabel_ = std::move(otherClips);
    layerLabel_ = std::move(layers);
}

void D2rUnitAppearance::SetVariant(const io::D2rModelAdapter& adapter, u32 slot, i32 variant) {
    const Layout* layout = adapter.UnitLayout();
    if (!layout || slot >= layout->slots.size())
        return;
    const Layout::Slot& s = layout->slots[slot];
    if (variant != kNone && (variant < 0 || static_cast<usize>(variant) >= s.variants.size()))
        return;
    if (variant == kNone && !s.canBeEmpty)
        return;
    std::vector<i32> variants = ChoicesFor(adapter).variants;
    variants[slot] = variant;
    byUnit_[layout->unitKey].variants = std::move(variants);
}

void D2rUnitAppearance::SetVariantByName(std::string_view unitPath, std::string slot,
                                         std::string variant) {
    Entry& entry = byUnit_[io::D2rGamePathKey(unitPath)];
    // A choice by name starts again from the defaults, then applies in order.
    entry.variants.clear();
    entry.byName.emplace_back(std::move(slot), std::move(variant));
}

std::map<i32, std::string> D2rUnitAppearance::ItemsFor(std::string_view unitPath) const {
    const auto it = byUnit_.find(io::D2rGamePathKey(unitPath));
    return it != byUnit_.end() ? it->second.items : std::map<i32, std::string>{};
}

void D2rUnitAppearance::SetItem(std::string_view unitPath, i32 location,
                                std::string_view itemPath) {
    Entry& entry = byUnit_[io::D2rGamePathKey(unitPath)];
    if (itemPath.empty())
        entry.items.erase(location);
    else
        entry.items[location] = io::D2rGamePathKey(itemPath);
}

bool D2rUnitAppearance::ItemsCurrent(const io::D2rModelAdapter& adapter) const {
    const Layout* layout = adapter.UnitLayout();
    // An outfit's are what it was assembled with (SetOutfit).
    return !layout || adapter.Outfit() || layout->playerItems == ItemsFor(layout->unitKey);
}

} // namespace whiteout::flakes::renderer::profiles::diablo2r

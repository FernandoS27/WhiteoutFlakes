#include "io/ow/ow_skins.h"

#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

/// Two graphs say the same of the skins. The first of them is not encrypted.
constexpr std::string_view kGraphs[] = {"winprism_spwin_rdev_eext.trg", "win_spwin_rdev_eext.trg"};

} // namespace

OwSkins::OwSkins(std::vector<Skin> skins) : skins_(std::move(skins)) {
    std::sort(skins_.begin(), skins_.end(),
              [](const Skin& a, const Skin& b) { return a.guid < b.guid; });
    for (Skin& skin : skins_)
        std::stable_sort(skin.swaps.begin(), skin.swaps.end(),
                         [](const Swap& a, const Swap& b) { return a.source < b.source; });
}

std::unique_ptr<OwSkins> OwSkins::Read(IContentProvider& provider) {
    std::vector<Skin> out;
    for (const std::string_view name : kGraphs) {
        auto graph = provider.ReadFile("tactmanifest/" + std::string(name));
        if (!graph)
            continue;
        auto skins = storages::casc::parseOwSkins(*graph, name);
        if (!skins || skins->empty())
            continue;
        for (storages::casc::OwSkin& skin : *skins)
            out.push_back({skin.theme, std::move(skin.swaps)});
        break;
    }
    if (out.empty())
        std::fprintf(stderr, "[ow] the install does not say what its skins change\n");
    return std::make_unique<OwSkins>(std::move(out));
}

const OwSkins::Skin* OwSkins::Find(Guid skin) const {
    const auto it = std::lower_bound(skins_.begin(), skins_.end(), skin,
                                     [](const Skin& s, Guid guid) { return s.guid < guid; });
    return it != skins_.end() && it->guid == skin ? &*it : nullptr;
}

std::optional<OwSkins::Place> OwSkins::PlaceOf(Guid file) const {
    for (const Skin& skin : skins_)
        for (const Swap& swap : skin.swaps)
            if (swap.target == file && swap.source != file)
                return Place{&skin, swap.source};
    return std::nullopt;
}

OwWorn::OwWorn(const OwSkins::Skin* skin) : skin_(skin) {
    if (skin && std::any_of(skin->swaps.begin(), skin->swaps.end(), [](const OwSkins::Swap& swap) {
            const ow::AssetType type = ow::assetType(swap.source);
            return type == ow::AssetType::Material || type == ow::AssetType::MaterialData ||
                   type == ow::AssetType::Texture;
        }))
        materials_ = skin->guid;
}

OwWorn::Guid OwWorn::operator()(Guid reference) const {
    if (!skin_)
        return reference;
    const auto it = std::lower_bound(
        skin_->swaps.begin(), skin_->swaps.end(), reference,
        [](const OwSkins::Swap& swap, Guid guid) { return swap.source < guid; });
    return it != skin_->swaps.end() && it->source == reference ? it->target : reference;
}

} // namespace whiteout::flakes::io

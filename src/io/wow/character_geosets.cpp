#include "io/wow/character_geosets.h"

#include <whiteout/models/m2/m2.h>

#include <algorithm>

namespace whiteout::flakes::io::wow {

bool IsCharacterModel(const ::whiteout::m2::Model& model) {
    for (const auto& tex : model.textures) {
        if (std::find(kCharacterTextureTypes.begin(), kCharacterTextureTypes.end(), tex.type) !=
            kCharacterTextureTypes.end())
            return true;
    }
    return false;
}

std::vector<u16> DeclaredGeosets(const ::whiteout::m2::Model& model, usize profileIndex) {
    std::vector<u16> out;
    if (profileIndex >= model.skinProfiles.size())
        return out;
    const auto& skin = model.skinProfiles[profileIndex];
    out.reserve(skin.submeshes.size());
    for (const auto& sec : skin.submeshes)
        out.push_back(sec.skinSectionId);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

DrawnGeosets BareGeosets() {
    DrawnGeosets drawn;
    for (usize g = 0; g < drawn.size(); ++g)
        drawn[g] = g >= 1 && g <= 3 ? kGroupHidden : kGeosetRest[g].plain;
    return drawn;
}

std::vector<u16> VisibleGeosets(const DrawnGeosets& drawn, std::span<const u16> declared) {
    std::vector<u16> out{0};
    for (const u16 id : declared) {
        const usize group = GeosetGroupOf(id);
        if (id > kGeosetBlankLimit || (group < drawn.size() && drawn[group] == GeosetValueOf(id)))
            out.push_back(id);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace whiteout::flakes::io::wow

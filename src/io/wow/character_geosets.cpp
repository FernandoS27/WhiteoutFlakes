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
    out.reserve(skin.submeshes.size() + model.particleGeosets.size());
    for (const auto& sec : skin.submeshes)
        out.push_back(sec.skinSectionId);
    // The client compares an emitter's id alone (`sub_1418BED50`), so one no
    // submesh has is switched all the same.
    for (const auto& emitter : model.particleGeosets)
        if (emitter.geoset != 0)
            out.push_back(emitter.geoset);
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

std::vector<u16> CreatureGeosets(std::span<const u16> declared, std::span<const u16> picked) {
    std::vector<u16> out;
    for (const u16 id : declared)
        if (id == 0 || id > kCreatureGeosetLimit ||
            std::find(picked.begin(), picked.end(), id) != picked.end())
            out.push_back(id);
    return out;
}

} // namespace whiteout::flakes::io::wow

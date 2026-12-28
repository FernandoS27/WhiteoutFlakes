#include "renderer/profiles/wow/wow_assao.h"

#include "renderer/profiles/wow/wow_shadow.h"

namespace whiteout::flakes::renderer::profiles::wow {

assao::AssaoSettings WowAssaoSettingsFor(u32 ssao, const WowZoneLight& light) {
    assao::AssaoSettings s;
    s.quality = WowAssaoQuality(ssao);
    s.radius = 1.85f;
    s.shadowMultiplier = 1.1f;
    s.shadowPower = 1.34f;
    s.shadowClamp = 0.98f;
    s.horizonAngleThreshold = 0.4f;
    s.fadeOutFrom = 50.0f;
    s.fadeOutTo = 300.0f;
    s.adaptiveQualityLimit = 0.45f;
    s.sharpness = 0.98f;
    s.temporalAngleOffset = 0.0f;
    s.temporalRadiusOffset = 1.0f;
    s.detailShadowStrength = 0.0f;
    if (light.hasSsao) {
        s.radius = light.ssaoRadius;
        s.shadowMultiplier = light.ssaoShadowMult;
        s.shadowPower = light.ssaoShadowPower;
        s.shadowClamp = light.ssaoShadowClamp;
    }
    return s;
}

} // namespace whiteout::flakes::renderer::profiles::wow

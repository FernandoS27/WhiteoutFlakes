#include "sc2_light_rig.h"

#include "io/sc2/sc2_light_data.h"
#include "sc2_model_catalog.h"

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

namespace {

// SC2 core lightdata.xml, resolved by hand: CLight DefaultLight (the
// LightGroup:Tilesets fallback a melee map lights with) and GlueBackground
// (the menu / portrait rig), over <SLightInfo>'s defaults. Neither sets
// OperatorHDR, so both tonemap with the entry's default, 1 (exponential).
const Sc2LightRig kDefaultLight = [] {
    Sc2LightRig r;
    r.ambient = {0.454902f, 0.509804f, 0.454902f};
    r.keyDir = {0.412953f, -0.598833f, -0.686199f};
    r.keyColor = {1.0f, 0.992157f, 0.901961f};
    r.keyMul = 1.02f;
    r.keySpecColor = {1.0f, 1.0f, 1.0f};
    r.keySpecMul = 1.25f;
    r.fillDir = {0.939778f, -0.328921f, -0.092892f};
    r.fillColor = {0.403922f, 0.458824f, 0.792157f};
    r.fillMul = 0.73f;
    r.backDir = {0.910194f, 0.309146f, 0.275637f};
    r.backColor = {0.137255f, 0.392157f, 0.694118f};
    r.backMul = 1.06f;
    r.exposure = 1.6f;
    r.whitePoint = 1.85f;
    r.bloomThreshold = 1.5f;
    return r;
}();

const Sc2LightRig kGlueBackground = [] {
    Sc2LightRig r;
    r.ambient = {0.082353f, 0.145098f, 0.141176f};
    r.keyDir = {0.169115f, -0.974000f, -0.150743f};
    r.keyColor = {0.737255f, 0.886275f, 1.0f};
    r.keyMul = 1.799f;
    r.keySpecColor = {0.654902f, 0.847059f, 1.0f};
    r.keySpecMul = 1.928f;
    r.fillDir = {-0.226722f, 0.930757f, -0.286859f};
    r.fillColor = {1.0f, 0.321569f, 0.301961f};
    r.fillMul = 0.275f;
    r.backDir = {0.753593f, -0.619669f, -0.219336f};
    r.backColor = {0.349020f, 0.486275f, 1.0f};
    r.backMul = 1.884f;
    r.hdrSpecMul = 2.63f;
    r.hdrEmisMul = 0.56f;
    r.exposure = 1.45f;
    r.whitePoint = 2.0f;
    r.bloomThreshold = 0.345f;
    return r;
}();

} // namespace

Sc2LightRig RigFromLightInfo(const io::Sc2LightInfo& info) {
    Sc2LightRig r;
    r.ambient = info.ambientColor;
    r.keyDir = info.key.direction;
    r.keyColor = info.key.color;
    r.keyMul = info.key.colorMultiplier;
    r.keySpecColor = info.key.specularColor;
    r.keySpecMul = info.key.specColorMultiplier;
    r.fillDir = info.fill.direction;
    r.fillColor = info.fill.color;
    r.fillMul = info.fill.colorMultiplier;
    r.backDir = info.back.direction;
    r.backColor = info.back.color;
    r.backMul = info.back.colorMultiplier;
    // The fallbacks are <SLightInfo>'s, which every shipped catalog carries.
    r.hdrAmbientMul = info.Param("HDRAmbientMultiplier", 1.0f);
    r.hdrDiffuseMul = info.Param("HDRDiffuseMultiplier", 1.0f);
    r.hdrSpecMul = info.Param("HDRSpecMultiplier", 1.0f);
    r.hdrEmisMul = info.Param("HDREmisMultiplier", 1.0f);
    r.tonemapOperator = info.operatorHdr;
    r.exposure = info.Param("HDRExposure", 2.35f);
    r.whitePoint = info.Param("HDRWhitePoint", 2.0f);
    r.bloomThreshold = info.Param("HDRBloomThreshold", 1.0f);
    r.correctGamma = info.correctGamma;
    r.keyShadows = info.directionalLightShadows;
    r.shadowPenumbraSize = info.Param("ShadowPenumbraSize", 0.05f);
    r.aoRadius = info.Param("AOOcclusionRadius", 0.1f);
    r.aoNoOcclusion = info.Param("AONoOcclusion", 0.02f);
    r.aoPower = info.Param("AOOcclusionPower", 1.97f);
    r.ambientEnvMul = info.ambientEnvironmentMultiplier;
    r.ambientEnvMap = info.ambientEnvironmentMap;
    return r;
}

const Sc2LightRig& FallbackRig(bool glue) {
    return glue ? kGlueBackground : kDefaultLight;
}

void Sc2LightRigs::SetContentProvider(io::IContentProvider* provider, bool heroes) {
    // The provider as well as the key: one that cannot name its install is
    // read once, and never shared through the cache.
    const std::string install = Sc2InstallKey(provider);
    const std::string key = install + (heroes ? "|heroes" : "|sc2");
    if (provider == provider_ && key == key_)
        return;
    provider_ = provider;
    key_ = key;
    current_.reset();
    if (!provider)
        return;
    const bool cacheable = !install.empty();
    for (const auto& [k, set] : cache_) {
        if (cacheable && k == key_) {
            current_ = set;
            return;
        }
    }
    // The other game's mods answer for an install that has only that game.
    std::optional<io::Sc2LightInfo> inGame, glue;
    for (const bool game : {heroes, !heroes}) {
        const io::Sc2LightCatalog catalog = io::ReadSc2LightCatalog(*provider, game);
        inGame = catalog.Resolve("DefaultLight");
        glue = catalog.Resolve("GlueBackground");
        if (inGame || glue)
            break;
    }
    if (!inGame && !glue)
        return;
    auto set = std::make_shared<Set>();
    set->inGame = inGame ? RigFromLightInfo(*inGame) : FallbackRig(false);
    set->glue = glue ? RigFromLightInfo(*glue) : FallbackRig(true);
    current_ = set;
    if (!cacheable)
        return;
    // Bounded as the catalog's is: a session reaches two installs.
    constexpr std::size_t kMaxCached = 4;
    if (cache_.size() >= kMaxCached)
        cache_.pop_back();
    cache_.insert(cache_.begin(), {key_, current_});
}

const Sc2LightRig& Sc2LightRigs::Rig(bool glue) const {
    if (!current_)
        return FallbackRig(glue);
    return glue ? current_->glue : current_->inGame;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

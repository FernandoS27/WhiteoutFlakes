#include "sc2_light_rig.h"

#include "io/sc2/sc2_light_data.h"
#include "renderer/render_settings.h"
#include "sc2_event_data.h"
#include "sc2_model_catalog.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

namespace {

// A direction as the game's data gives it, on the renderer's axes: CoordSpace::Sc2
// to the default, as its models are turned. By hand, for the rigs below are built
// before CoordinateSystem's tables need be.
constexpr Vector3f OnRendererAxes(const Vector3f& d) {
    return {-d.y, d.x, d.z};
}

// SC2 core lightdata.xml, resolved by hand: CLight DefaultLight (the
// LightGroup:Tilesets fallback a melee map lights with) and GlueBackground
// (the menu / portrait rig), over <SLightInfo>'s defaults. Neither sets
// OperatorHDR, so both tonemap with the entry's default, 1 (exponential).
const Sc2LightRig kDefaultLight = [] {
    Sc2LightRig r;
    r.ambient = {0.454902f, 0.509804f, 0.454902f};
    r.keyDir = OnRendererAxes({0.412953f, -0.598833f, -0.686199f});
    r.keyColor = {1.0f, 0.992157f, 0.901961f};
    r.keyMul = 1.02f;
    r.keySpecColor = {1.0f, 1.0f, 1.0f};
    r.keySpecMul = 1.25f;
    r.fillDir = OnRendererAxes({0.939778f, -0.328921f, -0.092892f});
    r.fillColor = {0.403922f, 0.458824f, 0.792157f};
    r.fillMul = 0.73f;
    r.backDir = OnRendererAxes({0.910194f, 0.309146f, 0.275637f});
    r.backColor = {0.137255f, 0.392157f, 0.694118f};
    r.backMul = 1.06f;
    r.exposure = 1.6f;
    r.whitePoint = 1.85f;
    r.bloomThreshold = 1.5f;
    r.grade.colorize = true;
    r.grade.contrast = 1.06f;
    r.grade.hue = 0.08f;
    r.grade.saturation = 0.22f;
    r.grade.blend = 0.3f;
    return r;
}();

const Sc2LightRig kGlueBackground = [] {
    Sc2LightRig r;
    r.ambient = {0.082353f, 0.145098f, 0.141176f};
    r.keyDir = OnRendererAxes({0.169115f, -0.974000f, -0.150743f});
    r.keyColor = {0.737255f, 0.886275f, 1.0f};
    r.keyMul = 1.799f;
    r.keySpecColor = {0.654902f, 0.847059f, 1.0f};
    r.keySpecMul = 1.928f;
    r.fillDir = OnRendererAxes({-0.226722f, 0.930757f, -0.286859f});
    r.fillColor = {1.0f, 0.321569f, 0.301961f};
    r.fillMul = 0.275f;
    r.backDir = OnRendererAxes({0.753593f, -0.619669f, -0.219336f});
    r.backColor = {0.349020f, 0.486275f, 1.0f};
    r.backMul = 1.884f;
    r.hdrSpecMul = 2.63f;
    r.hdrEmisMul = 0.56f;
    r.exposure = 1.45f;
    r.whitePoint = 2.0f;
    r.bloomThreshold = 0.345f;
    r.grade.colorize = true;
    r.grade.contrast = 1.044f;
    r.grade.blend = 0.0f;
    return r;
}();

// Heroes' heroesdata StormKingsCrestALL over its core <SLightInfo>, which
// gives the key its 0.8 and its colour's X and Y.
const Sc2LightRig kKingsCrest = [] {
    Sc2LightRig r;
    r.ambient = {0.501961f, 0.352941f, 0.666667f};
    r.keyDir = OnRendererAxes({0.647974f, -0.127480f, -0.750919f});
    r.keyColor = {1.0f, 1.0f, 0.721569f};
    r.keyMul = 0.8f;
    r.keySpecColor = {0.956863f, 0.956863f, 1.0f};
    r.keySpecMul = 1.25f;
    r.fillDir = OnRendererAxes({-0.836095f, 0.266028f, -0.479764f});
    r.fillColor = {0.423529f, 0.525490f, 0.266667f};
    r.fillMul = 0.257f;
    r.backDir = OnRendererAxes({0.634811f, -0.211543f, -0.743145f});
    r.backColor = {1.0f, 1.0f, 0.721569f};
    r.backMul = 0.2f;
    r.tonemapOperator = 4;
    r.exposure = 1.6f;
    r.whitePoint = 1.85f;
    r.bloomThreshold = 0.9f;
    r.grade.colorize = true;
    r.grade.inputHigh = 0.975f;
    r.grade.blend = 0.0f;
    return r;
}();

} // namespace

Sc2LightRig RigFromLightInfo(const io::Sc2LightInfo& info) {
    Sc2LightRig r;
    r.ambient = info.ambientColor;
    r.keyDir = OnRendererAxes(info.key.direction);
    r.keyColor = info.key.color;
    r.keyMul = info.key.colorMultiplier;
    r.keySpecColor = info.key.specularColor;
    r.keySpecMul = info.key.specColorMultiplier;
    r.fillDir = OnRendererAxes(info.fill.direction);
    r.fillColor = info.fill.color;
    r.fillMul = info.fill.colorMultiplier;
    r.backDir = OnRendererAxes(info.back.direction);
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
    r.grade.colorize = info.colorize;
    r.grade.inputLow = info.Param("ColorizationInputLow", 0.0f);
    r.grade.inputHigh = info.Param("ColorizationInputHigh", 1.0f);
    r.grade.inputGamma = info.Param("ColorizationInputGamma", 1.0f);
    r.grade.outputLow = info.Param("ColorizationOutputLow", 0.0f);
    r.grade.outputHigh = info.Param("ColorizationOutputHigh", 1.0f);
    r.grade.brightness = info.Param("ColorizationBrightness", 1.0f);
    r.grade.contrast = info.Param("ColorizationContrast", 1.0f);
    r.grade.hue = info.Param("ColorizationHue", 0.0f);
    r.grade.saturation = info.Param("ColorizationSaturation", 0.0f);
    r.grade.lightness = info.Param("ColorizationLightness", 0.0f);
    r.grade.blend = info.Param("ColorizationBlend", 0.5f);
    r.correctGamma = info.correctGamma;
    r.keyShadows = info.directionalLightShadows;
    r.shadowPenumbraSize = info.Param("ShadowPenumbraSize", 0.05f);
    r.ao.radius = info.Param("AOOcclusionRadius", r.ao.radius);
    r.ao.fullOcclusion = info.Param("AOFullOcclusion", r.ao.fullOcclusion);
    r.ao.noOcclusion = info.Param("AONoOcclusion", r.ao.noOcclusion);
    r.ao.power = info.Param("AOOcclusionPower", r.ao.power);
    r.ao.separateDetail = info.separateDetailSsao;
    r.ao.detailRadius = info.Param("AODetailOcclusionRadius", r.ao.detailRadius);
    r.ao.detailFullOcclusion = info.Param("AODetailFullOcclusion", r.ao.detailFullOcclusion);
    r.ao.detailNoOcclusion = info.Param("AODetailNoOcclusion", r.ao.detailNoOcclusion);
    r.ao.detailPower = info.Param("AODetailOcclusionPower", r.ao.detailPower);
    r.ambientEnvMul = info.ambientEnvironmentMultiplier;
    r.ambientEnvMap = info.ambientEnvironmentMap;
    return r;
}

Sc2LightRig BlendSc2LightRigs(const Sc2LightRig& a, const Sc2LightRig& b, f32 t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const auto mix = [t](f32 x, f32 y) { return x + (y - x) * t; };
    const auto mix3 = [&](const Vector3f& x, const Vector3f& y) {
        return Vector3f{mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)};
    };
    const auto turn = [&](const Vector3f& x, const Vector3f& y) {
        const Vector3f d = mix3(x, y);
        const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        return len > 1e-6f ? Vector3f{d.x / len, d.y / len, d.z / len} : (t < 0.5f ? x : y);
    };
    Sc2LightRig r = t < 0.5f ? a : b;
    r.ambient = mix3(a.ambient, b.ambient);
    r.keyDir = turn(a.keyDir, b.keyDir);
    r.keyColor = mix3(a.keyColor, b.keyColor);
    r.keyMul = mix(a.keyMul, b.keyMul);
    r.keySpecColor = mix3(a.keySpecColor, b.keySpecColor);
    r.keySpecMul = mix(a.keySpecMul, b.keySpecMul);
    r.fillDir = turn(a.fillDir, b.fillDir);
    r.fillColor = mix3(a.fillColor, b.fillColor);
    r.fillMul = mix(a.fillMul, b.fillMul);
    r.backDir = turn(a.backDir, b.backDir);
    r.backColor = mix3(a.backColor, b.backColor);
    r.backMul = mix(a.backMul, b.backMul);
    r.hdrAmbientMul = mix(a.hdrAmbientMul, b.hdrAmbientMul);
    r.hdrDiffuseMul = mix(a.hdrDiffuseMul, b.hdrDiffuseMul);
    r.hdrSpecMul = mix(a.hdrSpecMul, b.hdrSpecMul);
    r.hdrEmisMul = mix(a.hdrEmisMul, b.hdrEmisMul);
    r.exposure = mix(a.exposure, b.exposure);
    r.whitePoint = mix(a.whitePoint, b.whitePoint);
    r.bloomThreshold = mix(a.bloomThreshold, b.bloomThreshold);
    r.shadowPenumbraSize = mix(a.shadowPenumbraSize, b.shadowPenumbraSize);
    using Ao = renderer::sc2::Sc2SsaoLight;
    for (const auto field : {&Ao::radius, &Ao::fullOcclusion, &Ao::noOcclusion, &Ao::power, &Ao::detailRadius,
                             &Ao::detailFullOcclusion, &Ao::detailNoOcclusion, &Ao::detailPower})
        r.ao.*field = mix(a.ao.*field, b.ao.*field);
    r.ambientEnvMul = mix(a.ambientEnvMul, b.ambientEnvMul);
    for (const auto field :
         {&core::Sc2Grade::inputLow, &core::Sc2Grade::inputHigh, &core::Sc2Grade::inputGamma, &core::Sc2Grade::outputLow,
          &core::Sc2Grade::outputHigh, &core::Sc2Grade::brightness, &core::Sc2Grade::contrast, &core::Sc2Grade::hue,
          &core::Sc2Grade::saturation, &core::Sc2Grade::lightness, &core::Sc2Grade::blend})
        r.grade.*field = mix(a.grade.*field, b.grade.*field);
    return r;
}

std::optional<Sc2LightRig> Sc2RigAt(const io::Sc2LightCatalog& catalog, std::string_view id, u32 minutes) {
    const std::vector<i32> times = catalog.Times(id);
    if (times.size() < 2) {
        const auto only = catalog.Resolve(id);
        return only ? std::optional(RigFromLightInfo(*only)) : std::nullopt;
    }
    constexpr i32 kDay = 86400;
    const i32 now = static_cast<i32>(minutes % 1440u) * 60;
    // The nearest entry each way round the clock; of two at one time, the first.
    usize from = 0, to = 0;
    i32 since = kDay, until = kDay + 1;
    for (usize i = 0; i < times.size(); ++i) {
        const i32 back = (now - times[i] + kDay) % kDay;
        const i32 ahead = back == 0 ? kDay : kDay - back;
        if (back < since) {
            since = back;
            from = i;
        }
        if (ahead < until) {
            until = ahead;
            to = i;
        }
    }
    const auto a = catalog.Resolve(id, static_cast<u32>(from));
    const auto b = catalog.Resolve(id, static_cast<u32>(to));
    if (!a || !b)
        return std::nullopt;
    return BlendSc2LightRigs(RigFromLightInfo(*a), RigFromLightInfo(*b),
                             static_cast<f32>(since) / static_cast<f32>(since + until));
}

std::string_view DefaultTileset(bool heroes) {
    return heroes ? "StormKingsCrestALL" : "DefaultLight";
}

const Sc2LightRig& FallbackRig(bool glue, bool heroes) {
    if (glue)
        return kGlueBackground;
    return heroes ? kKingsCrest : kDefaultLight;
}

std::shared_ptr<const Sc2LightRigs::Set> Sc2LightRigs::ReadSet(io::IContentProvider& provider, bool heroes) {
    const io::Sc2LightCatalog catalog = io::ReadSc2LightCatalog(provider, heroes);
    if (catalog.Empty())
        return nullptr;
    auto set = std::make_shared<Set>();
    auto inGame = catalog.Resolve(DefaultTileset(heroes));
    if (!inGame)
        inGame = catalog.Resolve("DefaultLight");
    const auto glue = catalog.Resolve("GlueBackground");
    set->inGame = inGame ? RigFromLightInfo(*inGame) : FallbackRig(false, heroes);
    set->glue = glue ? RigFromLightInfo(*glue) : FallbackRig(true, heroes);
    for (std::string& id : catalog.Tilesets()) {
        if (const auto info = catalog.Resolve(id)) {
            set->tilesets.push_back(RigFromLightInfo(*info));
            set->ids.push_back(std::move(id));
        }
    }
    set->daily = catalog.Daily();
    set->terrains = io::ReadSc2TerrainCatalog(provider, heroes).All();
    return set;
}

void Sc2LightRigs::SetContentProvider(io::IContentProvider* provider, bool heroes) {
    heroes_ = heroes;
    const io::InstallRef from(provider);
    const bool same = from.Same(from_);
    from_ = from;
    if (same)
        return;
    install_.reset();
    for (const auto& [key, install] : cache_) {
        if (key == from_.key) {
            install_ = install;
            return;
        }
    }
    if (provider)
        Adopt(Read(*provider));
}

Sc2LightRigs::Prepared Sc2LightRigs::Read(io::IContentProvider& provider) {
    // Both games, whichever the model is: the host lists either's tilesets.
    auto install = std::make_shared<Install>();
    install->games[0] = ReadSet(provider, false);
    install->games[1] = ReadSet(provider, true);
    if (!install->games[0] && !install->games[1])
        install.reset();
    return {io::InstallRef(&provider), std::move(install)};
}

void Sc2LightRigs::Adopt(Prepared&& prepared) {
    if (!prepared.install)
        return;
    if (!install_ && prepared.from.Same(from_))
        install_ = prepared.install;
    if (prepared.from.key.empty())
        return;
    // Bounded as the catalog's is: a session reaches two installs.
    constexpr std::size_t kMaxCached = 4;
    std::erase_if(cache_, [&](const auto& kept) { return kept.first == prepared.from.key; });
    if (cache_.size() >= kMaxCached)
        cache_.pop_back();
    cache_.insert(cache_.begin(), {std::move(prepared.from.key), std::move(prepared.install)});
}

// The other game's rigs answer for an install that has only that game.
const Sc2LightRigs::Set* Sc2LightRigs::Served() const {
    if (!install_)
        return nullptr;
    const Set* own = install_->games[heroes_ ? 1 : 0].get();
    return own ? own : install_->games[heroes_ ? 0 : 1].get();
}

const Sc2LightRig& Sc2LightRigs::Rig(bool glue, std::string_view tileset) const {
    const Set* set = Served();
    if (!set)
        return FallbackRig(glue, heroes_);
    if (glue)
        return set->glue;
    const auto& ids = set->ids;
    const auto it = tileset.empty() ? ids.end() : std::find(ids.begin(), ids.end(), tileset);
    return it != ids.end() ? set->tilesets[static_cast<usize>(it - ids.begin())] : set->inGame;
}

const Sc2LightRig& Sc2LightRigs::Rig(const RenderSettings& settings) const {
    return Rig(settings.GetLightingMode() == LightingMode::Glue, settings.Sc2TilesetLight(Heroes()));
}

const Sc2LightRig* Sc2LightRigs::EventRig(std::string_view id, const Sc2EventData* data, u32 minutes) const {
    if (!data || id.empty())
        return nullptr;
    if (eventData_ != data || eventMinutes_ != minutes) {
        eventRigs_.clear();
        eventData_ = data;
        eventMinutes_ = minutes;
    }
    auto [it, fresh] = eventRigs_.try_emplace(std::string(id));
    if (fresh) {
        const usize game = Heroes() ? 1 : 0;
        it->second = Sc2RigAt(data->lights[game], id, minutes);
        if (!it->second)
            it->second = Sc2RigAt(data->lights[1 - game], id, minutes);
    }
    return it->second ? &*it->second : nullptr;
}

bool Sc2LightRigs::Heroes() const noexcept {
    if (!install_ || install_->games[heroes_ ? 1 : 0])
        return heroes_;
    return !heroes_;
}

const std::vector<std::string>& Sc2LightRigs::Tilesets(bool heroes) const {
    static const std::vector<std::string> kNone;
    const Set* set = install_ ? install_->games[heroes ? 1 : 0].get() : nullptr;
    return set ? set->ids : kNone;
}

const io::Sc2Terrain* Sc2LightRigs::Terrain(std::string_view lighting) const {
    const Set* set = Served();
    if (!set)
        return nullptr;
    const auto lit = [&](std::string_view by) -> const io::Sc2Terrain* {
        for (const io::Sc2Terrain& terrain : set->terrains)
            if (terrain.lighting == by)
                return &terrain;
        return nullptr;
    };
    const io::Sc2Terrain* found = lighting.empty() ? nullptr : lit(lighting);
    // No map takes StarCraft II's DefaultLight; Agria is the first tileset.
    return found ? found : lit(Heroes() ? DefaultTileset(true) : std::string_view("Agria"));
}

bool Sc2LightRigs::Daily(std::string_view id) const {
    const Set* set = Served();
    return set && std::find(set->daily.begin(), set->daily.end(), id) != set->daily.end();
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

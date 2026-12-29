#include "settings/setting_descriptors.h"

#include <algorithm>
#include <string>

namespace whiteout::flakes::settings {

namespace {

std::string KeyOf(std::string_view key) {
    std::string out(kDisplaySection);
    out += '.';
    out += key;
    return out;
}

} // namespace

void Load(RenderSettings& settings, const ini::IniMap& ini, const BoolSetting& setting) {
    if (setting.iniKey.empty())
        return;
    const std::string* stored = ini.Get(KeyOf(setting.iniKey));
    if (!stored)
        return;
    if (setting.strictOne) {
        (settings.*setting.set)(*stored == "1");
        return;
    }
    bool value = false;
    if (ini::ParseBool(*stored, value))
        (settings.*setting.set)(value);
}

void Load(RenderSettings& settings, const ini::IniMap& ini, const FloatSetting& setting) {
    const std::string* stored = ini.Get(KeyOf(setting.iniKey));
    f32 value = 0.0f;
    if (!stored || !ini::ParseFloat(*stored, value))
        return;
    (settings.*setting.set)(setting.clampOnLoad ? std::clamp(value, setting.min, setting.max) : value);
}

void Save(const RenderSettings& settings, ini::IniMap& ini, const BoolSetting& setting) {
    if (!setting.iniKey.empty())
        ini.Set(KeyOf(setting.iniKey), (settings.*setting.get)() ? "1" : "0");
}

void Save(const RenderSettings& settings, ini::IniMap& ini, const FloatSetting& setting) {
    ini.Set(KeyOf(setting.iniKey), ini::FloatToString((settings.*setting.get)()));
}

void Load(RenderSettings& settings, const ini::IniMap& ini, std::span<const BoolSetting* const> group) {
    for (const BoolSetting* setting : group)
        Load(settings, ini, *setting);
}

void Load(RenderSettings& settings, const ini::IniMap& ini, std::span<const FloatSetting* const> group) {
    for (const FloatSetting* setting : group)
        Load(settings, ini, *setting);
}

void Save(const RenderSettings& settings, ini::IniMap& ini, std::span<const BoolSetting* const> group) {
    for (const BoolSetting* setting : group)
        Save(settings, ini, *setting);
}

void Save(const RenderSettings& settings, ini::IniMap& ini, std::span<const FloatSetting* const> group) {
    for (const FloatSetting* setting : group)
        Save(settings, ini, *setting);
}

void Reset(RenderSettings& settings, const FloatSetting& setting) {
    (settings.*setting.set)(setting.resetValue);
}

void LoadWc3Bloom(RenderSettings& settings, const ini::IniMap& ini) {
    for (usize i = 0; i < kWc3BloomLevels.size(); ++i) {
        const FloatSetting& own = *kWc3BloomLevels[i];
        const FloatSetting& shared = *kBloomLevels[i];
        f32 value = 0.0f;
        if (ini.Get(KeyOf(own.iniKey)))
            Load(settings, ini, own);
        else if (const std::string* stored = ini.Get(KeyOf(shared.iniKey));
                 stored && ini::ParseFloat(*stored, value) && value != shared.resetValue)
            (settings.*own.set)(value);
    }
}

void LoadWowShadows(RenderSettings& settings, const ini::IniMap& ini) {
    RenderSettings::WowShadows s = settings.GetWowShadows();
    const auto readU32 = [&](std::string_view key, u32& out) {
        i32 v = 0;
        if (const std::string* stored = ini.Get(KeyOf(key)); stored && ini::ParseInt(*stored, v) && v >= 0)
            out = static_cast<u32>(v);
    };
    const auto readBool = [&](std::string_view key, bool& out) {
        if (const std::string* stored = ini.Get(KeyOf(key)))
            ini::ParseBool(*stored, out);
    };
    readU32("WowShadowMode", s.mode);
    readU32("WowShadowTextureSize", s.textureSize);
    readBool("WowShadowSoft", s.soft);
    readBool("WowShadowBlendCascades", s.blendCascades);
    readU32("WowShadowNumCascades", s.numCascades);
    readBool("WowUseShadowMapping", s.useShadowMapping);
    settings.SetWowShadows(s);
    // SSAO rides here: 12.1 runs it only with the shadows.
    u32 ssao = settings.WowSsao();
    readU32("WowSsao", ssao);
    settings.SetWowSsao(ssao);
}

void SaveWowShadows(const RenderSettings& settings, ini::IniMap& ini) {
    const RenderSettings::WowShadows& s = settings.GetWowShadows();
    ini.Set(KeyOf("WowShadowMode"), std::to_string(s.mode));
    ini.Set(KeyOf("WowShadowTextureSize"), std::to_string(s.textureSize));
    ini.Set(KeyOf("WowShadowSoft"), s.soft ? "1" : "0");
    ini.Set(KeyOf("WowShadowBlendCascades"), s.blendCascades ? "1" : "0");
    ini.Set(KeyOf("WowShadowNumCascades"), std::to_string(s.numCascades));
    ini.Set(KeyOf("WowUseShadowMapping"), s.useShadowMapping ? "1" : "0");
    ini.Set(KeyOf("WowSsao"), std::to_string(settings.WowSsao()));
}

void LoadWowZonePlace(RenderSettings& settings, const ini::IniMap& ini) {
    RenderSettings::WowZonePlace p = settings.GetWowZonePlace();
    if (const std::string* stored = ini.Get(KeyOf("WowZoneMap"))) {
        i32 v = 0;
        if (ini::ParseInt(*stored, v))
            p.mapId = v;
    }
    const auto readF32 = [&](std::string_view key, f32& out) {
        f32 v = 0.0f;
        if (const std::string* stored = ini.Get(KeyOf(key)); stored && ini::ParseFloat(*stored, v))
            out = v;
    };
    readF32("WowZoneX", p.x);
    readF32("WowZoneY", p.y);
    readF32("WowZoneZ", p.z);
    if (const std::string* stored = ini.Get(KeyOf("WowZonePlace"))) {
        i32 v = 0;
        if (ini::ParseInt(*stored, v) && v >= 0)
            p.placeId = static_cast<u32>(v);
    }
    settings.SetWowZonePlace(p);
}

void SaveWowZonePlace(const RenderSettings& settings, ini::IniMap& ini) {
    const RenderSettings::WowZonePlace& p = settings.GetWowZonePlace();
    ini.Set(KeyOf("WowZoneMap"), std::to_string(p.mapId));
    ini.Set(KeyOf("WowZoneX"), ini::FloatToString(p.x));
    ini.Set(KeyOf("WowZoneY"), ini::FloatToString(p.y));
    ini.Set(KeyOf("WowZoneZ"), ini::FloatToString(p.z));
    ini.Set(KeyOf("WowZonePlace"), std::to_string(p.placeId));
}

void LoadWowPlayerState(RenderSettings& settings, const ini::IniMap& ini) {
    RenderSettings::WowPlayerState s = settings.GetWowPlayerState();
    const auto readInt = [&](std::string_view key, i32 lo, i32 hi, auto set) {
        i32 v = 0;
        if (const std::string* stored = ini.Get(KeyOf(key)); stored && ini::ParseInt(*stored, v) && v >= lo && v <= hi)
            set(v);
    };
    const auto readF32 = [&](std::string_view key, f32& out) {
        f32 v = 0.0f;
        if (const std::string* stored = ini.Get(KeyOf(key)); stored && ini::ParseFloat(*stored, v))
            out = v;
    };
    readInt("WowGhost", 0, 1, [&](i32 v) { s.ghost = v != 0; });
    readInt("WowWeather", 0, 5, [&](i32 v) { s.weather = static_cast<u8>(v); });
    readF32("WowWeatherIntensity", s.weatherIntensity);
    readInt("WowUnderwater", 0, 1, [&](i32 v) { s.underwater = v != 0; });
    readInt("WowLiquidType", 0, 0x7FFFFFFF, [&](i32 v) { s.liquidType = static_cast<u32>(v); });
    readF32("WowLiquidDepth", s.liquidDepth);
    readInt("WowArea", 0, 0x7FFFFFFF, [&](i32 v) { s.areaId = static_cast<u32>(v); });
    settings.SetWowPlayerState(s);
}

void SaveWowPlayerState(const RenderSettings& settings, ini::IniMap& ini) {
    const RenderSettings::WowPlayerState& s = settings.GetWowPlayerState();
    ini.Set(KeyOf("WowGhost"), s.ghost ? "1" : "0");
    ini.Set(KeyOf("WowWeather"), std::to_string(s.weather));
    ini.Set(KeyOf("WowWeatherIntensity"), ini::FloatToString(s.weatherIntensity));
    ini.Set(KeyOf("WowUnderwater"), s.underwater ? "1" : "0");
    ini.Set(KeyOf("WowLiquidType"), std::to_string(s.liquidType));
    ini.Set(KeyOf("WowLiquidDepth"), ini::FloatToString(s.liquidDepth));
    ini.Set(KeyOf("WowArea"), std::to_string(s.areaId));
}

} // namespace whiteout::flakes::settings

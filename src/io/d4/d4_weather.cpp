#include "io/d4/d4_weather.h"

#include "core/d4_display.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_particle_adapter.h"
#include "io/d4/d4_texture.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"

#include <whiteout/common_types.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/weather.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>

namespace whiteout::flakes::io {

namespace d4 = sno::d4;
namespace pd4 = renderer::particle::d4;
using renderer::profiles::diablo4::D4Grading;
using renderer::profiles::diablo4::D4SkyCube;
using renderer::profiles::diablo4::D4WeatherLight;

namespace {

// Fields the build names only by their hash.
constexpr std::string_view kSunGiScale = "unk_b9380cd"; // what the sun's bounce is multiplied by

// A path runs over the day from midnight.
pd4::EvalCtx DayContext(u32 minutes) {
    pd4::EvalCtx c;
    c.time = static_cast<f32>(minutes % 1440u) / 1440.0f;
    return c;
}

// Where a path has a range the game draws from it once: the middle, here.
constexpr f32 kDraw = 0.5f;

class Evaluator {
public:
    Evaluator(const d4::Weather& weather, u32 minutes) : weather_(weather), at_(DayContext(minutes)) {}

    f32 Path(std::string_view field, f32 fallback) const {
        const d4::InterpPath* p = weather_.paths.get(field);
        return p && !p->nodes.empty() ? pd4::EvalFloat(ToD4Path(*p), kDraw, at_) : fallback;
    }
    // `path<name>`, then `t<name>` over it.
    f32 Scalar(std::string_view name, f32 fallback) const {
        const f32 v = Path("path" + std::string(name), fallback);
        const auto m = weather_.modifiers.find("t" + std::string(name));
        if (m == weather_.modifiers.end() || m->second.path.nodes.empty())
            return v;
        const f32 by = pd4::EvalFloat(ToD4Path(m->second.path), kDraw, at_);
        return m->second.multiply ? v * by : v + by;
    }
    // 0..1 as stored, white where the weather sets none.
    Vector3f Color(std::string_view field) const {
        const d4::InterpPath* p = weather_.paths.get(field);
        if (!p || p->nodes.empty())
            return {1.0f, 1.0f, 1.0f};
        const std::array<u8, 4> c = pd4::EvalColor(ToD4Path(*p), kDraw, at_);
        return {static_cast<f32>(c[0]) / 255.0f, static_cast<f32>(c[1]) / 255.0f, static_cast<f32>(c[2]) / 255.0f};
    }

private:
    const d4::Weather& weather_;
    pd4::EvalCtx at_;
};

template <class Fn>
Vector3f Each(const Vector3f& c, Fn&& fn) {
    return {fn(c.x), fn(c.y), fn(c.z)};
}
Vector3f Times(const Vector3f& c, f32 k) {
    return {c.x * k, c.y * k, c.z * k};
}
// The sun's colours go through a plain 2.2, the player light's through sRGB.
f32 Gamma22(f32 v) {
    return std::pow(v, 2.2f);
}
f32 FromSrgb(f32 v) {
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

std::shared_ptr<const D4SkyCube> ReadSky(const d4::Game& game, i32 sno) {
    const sno::TocEntry* e = game.find(sno);
    const auto bytes = e ? game.read(*e) : std::nullopt;
    if (!bytes)
        return nullptr;
    const auto decoded = D4DecodeTexture(D4BundleTexture(bytes->meta, bytes->payload, bytes->paylow));
    if (!decoded || decoded->layerCount() < 6 || decoded->width() != decoded->height())
        return nullptr;
    const textures::Texture flat = decoded->copyAsFormat(textures::PixelFormat::RGBA32F);
    const usize texels = static_cast<usize>(flat.width()) * flat.width();
    std::vector<Vector3f> faces;
    faces.reserve(6 * texels);
    for (u32 face = 0; face < 6; ++face) {
        const std::span<const u8> data = flat.mipData(0, face);
        if (data.size() < texels * 16)
            return nullptr;
        for (usize i = 0; i < texels; ++i) {
            f32 c[3];
            std::memcpy(c, data.data() + i * 16, sizeof(c));
            faces.push_back({c[0], c[1], c[2]});
        }
    }
    return renderer::profiles::diablo4::D4MakeSkyCube(faces, static_cast<i32>(flat.width()));
}

// A 64³ grading table, null for none and for the identity's.
std::shared_ptr<const D4Grading> ReadTable(const d4::Game& game, std::optional<i32> sno) {
    constexpr usize kTexels = static_cast<usize>(renderer::core::kD4ClutSize) * renderer::core::kD4ClutSize *
                              renderer::core::kD4ClutSize * 4;
    const sno::TocEntry* e = sno && *sno >= 0 ? game.find(*sno) : nullptr;
    if (!e || e->name == "postfx_identity_lut")
        return {};
    const auto bytes = game.read(*e);
    if (!bytes)
        return {};
    const std::vector<u8>& level = bytes->payload.empty() ? bytes->paylow : bytes->payload;
    if (level.size() < kTexels * sizeof(u16))
        return {};
    auto out = std::make_shared<D4Grading>();
    out->table.resize(kTexels);
    std::memcpy(out->table.data(), level.data(), kTexels * sizeof(u16));
    out->clut = renderer::core::D4BuildClut(out->table);
    return out;
}

} // namespace

D4WeatherLight D4EvaluateWeather(const d4::Weather& weather, u32 minutes) {
    const Evaluator eval(weather, minutes);
    D4WeatherLight out;
    out.timeOfDay = DayContext(minutes).time;
    out.sunAltitude = weather.sun.altitude.value_or(45.0f);
    out.sunAzimuth = weather.sun.azimuth.value_or(50.0f);
    out.sunTint = Each(eval.Color("pathSunColor"), Gamma22);
    out.sunIntensity = weather.sunEnabled.value_or(false) ? eval.Scalar("SunIntensity", 10.0f) : 0.0f;

    const auto direct = [&](const d4::Weather::Direction& d, f32 azimuth, std::string_view color,
                            std::string_view intensity) {
        return D4WeatherLight::Direct{d.altitude.value_or(45.0f), d.azimuth.value_or(azimuth),
                                      Times(eval.Color(color), eval.Scalar(intensity, 0.0f))};
    };
    out.hero = {direct(weather.hero[0], 50.0f, "pathHeroDirectColor", "HeroDirectIntensity"),
                direct(weather.hero[1], 218.0f, "pathHeroDirectColor2", "HeroDirectIntensity2")};
    out.monster = {direct(weather.monster[0], 50.0f, "pathMonsterDirectColor", "MonsterDirectIntensity"),
                   direct(weather.monster[1], 50.0f, "pathMonsterDirectColor2", "MonsterDirectIntensity2")};

    constexpr f32 kOver4Pi = 0.079577468f;
    out.pointColor =
        Times(Each(eval.Color("pathHeroPointColor"), FromSrgb), eval.Scalar("HeroPointIntensity", 0.0f) * kOver4Pi);
    out.pointRadius = eval.Scalar("HeroPointRadius", 0.1f);
    out.pointFalloffBias = eval.Scalar("PlayerLightFalloffBias", 3.1623f);

    // What the sky gives: a named picture as it is, the scattered one as
    // bright as the sun that lights it.
    const f32 grid = eval.Scalar("LightGridIntensity", 1.0f);
    if (weather.skylightTexture.value_or(-1) >= 0) {
        out.skyScale = {grid, grid, grid};
    } else {
        const Vector3f bounced = weather.sunGiColorOverride.value_or(false)
                                     ? Each(eval.Color("pathSunGIColorOverride"), Gamma22)
                                     : out.sunTint;
        out.skyScale = Times(bounced, out.sunIntensity * eval.Path(kSunGiScale, 1.0f) * grid);
    }

    out.exposure = std::exp2(eval.Scalar("ManualExposureEV", 3.0f)) / 8.0f;
    out.whiteLevel = eval.Scalar("TonemapWhiteLevel", 1.0f);
    return out;
}

struct D4Weathers::State {
    std::shared_ptr<const d4::Game> game;
    std::vector<std::string> names;

    // The weather read last, by the name asked for; empty when the install has none.
    std::string name;
    bool read = false;
    std::optional<d4::Weather> weather;
    std::shared_ptr<const D4SkyCube> picture;
    // Its grading by night and by day, null for the game's identity table.
    std::array<std::shared_ptr<const D4Grading>, 2> gradings;

    // Its light at `minutes`.
    std::optional<u32> minutes;
    D4WeatherLight light;
    f32 skyAltitude = 0.0f, skyAzimuth = 0.0f;
    std::shared_ptr<const D4SkyCube> scattered;

    void Read(std::string_view asked);
    void Evaluate(u32 at);
};

void D4Weathers::State::Read(std::string_view asked) {
    name = asked;
    read = true;
    weather.reset();
    picture.reset();
    gradings = {};
    minutes.reset();
    light = {};
    const sno::TocEntry* e = game->find(sno::SnoGroup::Weather, asked.empty() ? kDefault : asked);
    std::vector<std::string> issues;
    if (e)
        weather = d4::resolveWeather(*game, e->snoId, &issues);
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] weather %s: %s\n", name.c_str(), issue.c_str());
    if (!weather) {
        std::fprintf(stderr, "[d4] no weather '%s': the built-in default lights the scene\n", name.c_str());
        return;
    }
    if (const i32 sky = weather->skylightTexture.value_or(-1); sky >= 0) {
        picture = ReadSky(*game, sky);
        // The light then falls to the scattered sky, whose scale is another.
        if (!picture)
            weather->skylightTexture.reset();
    }
    gradings[0] = ReadTable(*game, weather->gradingNight);
    gradings[1] = weather->gradingDay == weather->gradingNight ? gradings[0] : ReadTable(*game, weather->gradingDay);
}

void D4Weathers::State::Evaluate(u32 at) {
    minutes = at;
    light = D4EvaluateWeather(*weather, at);
    if (picture) {
        light.sky = picture;
    } else {
        if (!scattered || skyAltitude != light.sunAltitude || skyAzimuth != light.sunAzimuth) {
            skyAltitude = light.sunAltitude;
            skyAzimuth = light.sunAzimuth;
            scattered = renderer::profiles::diablo4::D4ScatteredSky(renderer::profiles::diablo4::D4LightDirection(
                {1.0f, 0.0f, 0.0f}, skyAzimuth + 180.0f, skyAltitude));
        }
        light.sky = scattered;
    }
    light.grading = gradings[renderer::profiles::diablo4::D4Daytime(light.timeOfDay)];
}

D4Weathers::D4Weathers() : state_(std::make_unique<State>()) {}
D4Weathers::~D4Weathers() = default;

bool D4Weathers::Follow(D4AssetCache& cache) {
    if (!cache.Asked())
        return false;
    const std::shared_ptr<const d4::Game>& game = cache.SharedGame();
    if (game != state_->game) {
        *state_ = {};
        state_->game = game;
    }
    return game != nullptr;
}

const D4WeatherLight& D4Weathers::Light(D4AssetCache& cache, std::string_view name, u32 minutes) {
    if (!Follow(cache))
        return renderer::profiles::diablo4::D4DefaultWeatherLight();
    State& s = *state_;
    if (!s.read || s.name != name)
        s.Read(name);
    if (!s.weather)
        return renderer::profiles::diablo4::D4DefaultWeatherLight();
    if (s.minutes != minutes)
        s.Evaluate(minutes);
    return s.light;
}

const std::vector<std::string>& D4Weathers::Names(D4AssetCache& cache) {
    static const std::vector<std::string> none;
    if (!Follow(cache))
        return none;
    std::vector<std::string>& names = state_->names;
    if (names.empty()) {
        for (const sno::TocEntry& e : state_->game->toc().entriesForGroup(sno::SnoGroup::Weather))
            names.push_back(e.name);
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
        std::sort(names.begin(), names.end(), [&](const std::string& a, const std::string& b) {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                                [&](char x, char y) { return lower(x) < lower(y); });
        });
    }
    return names;
}

} // namespace whiteout::flakes::io

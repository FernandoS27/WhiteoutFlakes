#include "renderer/profiles/diablo3/d3_light_rig.h"

#include "renderer/render_settings.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo3 {

namespace {

constexpr u32 kTagDirectional = 0xA000Au;
constexpr u32 kTagPoint = 0xA0008u;
constexpr u32 kTagSpot = 0xA0009u;
constexpr u32 kTagCylindrical = 0xA000Cu;
constexpr u32 kTagPointLinear = 0xA000Du;

Vector4f Mul(const Vector4f& a, const Vector4f& b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w};
}

Vector3f TransformPoint(const Vector3f& p, const Matrix44f& m) {
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

Vector3f TransformDir(const Vector3f& d, const Matrix44f& m) {
    return {d.x * m.data[0][0] + d.y * m.data[1][0] + d.z * m.data[2][0],
            d.x * m.data[0][1] + d.y * m.data[1][1] + d.z * m.data[2][1],
            d.x * m.data[0][2] + d.y * m.data[1][2] + d.z * m.data[2][2]};
}

f32 InvRange(f32 start, f32 end) {
    return 1.0f / (std::max)(end - start, 0.001f);
}

// A path's value at time 0: its first node's start.
f32 PathStart(const d3n::FloatPath& p) {
    return p.arNodes.empty() ? 0.0f : p.arNodes[0].flStart;
}
f32 PathStart(const d3n::AnglePath& p) {
    return p.arNodes.empty() ? 0.0f : p.arNodes[0].flStart;
}
// ColorPath bytes are R, G, B, A in memory order (`sub_71000A8B30`).
Vector4f ColorTimes(const d3n::ColorPath& c, const d3n::FloatPath& intensity) {
    const u32 v = c.arNodes.empty() ? 0u : c.arNodes[0].dwStartColor;
    const f32 k = PathStart(intensity) / 255.0f;
    return {static_cast<f32>(v & 0xFFu) * k, static_cast<f32>((v >> 8) & 0xFFu) * k,
            static_cast<f32>((v >> 16) & 0xFFu) * k, static_cast<f32>(v >> 24) * k};
}

// The way a light travels, `Light_CreateFromWeatherSlot`'s (cos az sin el,
// sin az sin el, -cos el), @p turn added to the azimuth.
Vector3f SunTravel(f32 zenith, f32 azimuth, f32 turn) {
    constexpr f32 kDeg = 0.017453292519943295f;
    const f32 el = zenith * kDeg, az = azimuth * kDeg + turn;
    return {std::cos(az) * std::sin(el), std::sin(az) * std::sin(el), -std::cos(el)};
}

} // namespace

D3LightCaps D3LightCapsOf(const d3n::RenderPass& pass) {
    D3LightCaps caps;
    for (const auto& t : pass.arShaderParams) {
        const u32 v = (std::min)(t.dwValue, 16u);
        switch (t.dwTagId) {
        case kTagDirectional: caps.directional = v; break;
        case kTagPoint: caps.point = v; break;
        case kTagSpot: caps.spot = v; break;
        case kTagCylindrical: caps.cylindrical = v; break;
        case kTagPointLinear: caps.pointLinear = v; break;
        default: break;
        }
    }
    return caps;
}

void D3UploadLights(D3CBLights& out, std::span<const D3RigLight> lights,
                    const d3n::MaterialColors& colors, const D3LightCaps& caps,
                    const Matrix44f& view) {
    std::memset(&out, 0, sizeof(out));
    const Vector4f ambientScale = io::D3AmbientScale(colors);
    const Vector4f diffuseScale = io::D3DiffuseScale(colors);
    const Vector4f specularScale = io::D3SpecularScale(colors);

    u32 nDir = 0, nPoint = 0, nSpot = 0, nCyl = 0, nLinear = 0;
    Vector4f directionalAmbient = {0.0f, 0.0f, 0.0f, 0.0f};
    for (const D3RigLight& L : lights) {
        switch (L.type) {
        case d3n::LightType::Directional: {
            const Vector3f wv = TransformDir(L.direction, view);
            if (nDir < caps.directional) {
                auto& d = out.lightDirectionals[nDir++];
                d.wv = wv;
                d.colDiffuse = Mul(L.diffuse, diffuseScale);
                d.colSpecular = Mul(L.specular, specularScale);
                directionalAmbient = {directionalAmbient.x + L.ambient.x,
                                      directionalAmbient.y + L.ambient.y,
                                      directionalAmbient.z + L.ambient.z,
                                      directionalAmbient.w + L.ambient.w};
            } else if (nPoint < caps.point) {
                // Demoted: a point at infinity toward the light, its ambient RAW.
                auto& p = out.lightPoints[nPoint++];
                p.wp = {-wv.x, -wv.y, -wv.z, 0.0f};
                p.atten = {1.0f, 0.0f, 0.0f, 1.0f};
                p.colAmbient = L.ambient;
                p.colDiffuse = Mul(L.diffuse, diffuseScale);
                p.colSpecular = Mul(L.specular, specularScale);
            }
            break;
        }
        case d3n::LightType::Point:
            if (nPoint < caps.point) {
                auto& p = out.lightPoints[nPoint++];
                const Vector3f wp = TransformPoint(L.position, view);
                p.wp = {wp.x, wp.y, wp.z, 1.0f};
                p.atten = {L.k0, L.k1, L.k2, 1.0f};
                p.colAmbient = Mul(L.ambient, ambientScale);
                p.colDiffuse = Mul(L.diffuse, diffuseScale);
                p.colSpecular = Mul(L.specular, specularScale);
            }
            break;
        case d3n::LightType::Spot:
            if (nSpot < caps.spot) {
                auto& s = out.lightSpots[nSpot++];
                s.wp = TransformPoint(L.position, view);
                s.wv = TransformDir(L.direction, view);
                s.radii = {InvRange(L.start, L.end), L.end, std::cos(L.cone1), std::cos(L.cone0)};
                s.colAmbient = Mul(L.ambient, ambientScale);
                s.colDiffuse = Mul(L.diffuse, diffuseScale);
                s.colSpecular = Mul(L.specular, specularScale);
            }
            break;
        case d3n::LightType::Cylindrical:
            if (nCyl < caps.cylindrical) {
                auto& c = out.lightCylindricals[nCyl++];
                c.wp = TransformPoint(L.position, view);
                // The axis is world +Z (S:off_71010E55D8), whatever the light's
                // own orientation.
                c.wv = TransformDir({0.0f, 0.0f, 1.0f}, view);
                c.radii = {InvRange(L.start, L.end), L.end, 0.0f, 0.0f};
                c.colAmbient = Mul(L.ambient, ambientScale);
                c.colDiffuse = Mul(L.diffuse, diffuseScale);
                c.colSpecular = Mul(L.specular, specularScale);
            }
            break;
        case d3n::LightType::PointLinear:
            if (nLinear < caps.pointLinear) {
                auto& p = out.lightPointLinears[nLinear++];
                p.wp = TransformPoint(L.position, view);
                const Vector4f a = Mul(L.ambient, ambientScale);
                const Vector4f d = Mul(L.diffuse, diffuseScale);
                p.colAmbient_radiiA = {a.x, a.y, a.z, InvRange(L.start, L.end)};
                p.colDiffuse_radiiB = {d.x, d.y, d.z, L.end};
                p.colSpecular = Mul(L.specular, specularScale);
            }
            break;
        default:
            break;
        }
    }
    // The point template (S:0x7100E405F0); the other types' templates are zero.
    for (u32 i = nPoint; i < 16; ++i) {
        out.lightPoints[i].wp = {0.0f, 0.0f, 0.0f, 1.0f};
        out.lightPoints[i].atten = {1.0f, 0.0f, 0.0f, 1.0f};
    }
    const Vector4f base = io::D3AmbientBase(colors);
    out.colAmbient = {base.x + directionalAmbient.x, base.y + directionalAmbient.y,
                      base.z + directionalAmbient.z, base.w + directionalAmbient.w};
    out.numLights[0] = nLinear;
    out.numLights[1] = nDir;
    out.numLightsFloat[0] = static_cast<f32>(nLinear);
    out.numLightsFloat[1] = static_cast<f32>(nDir);
}

d3n::MaterialColors D3ParticleLightScale() {
    d3n::MaterialColors c;
    c.vDiffuse = {1.0f, 1.0f, 1.0f, 1.0f};
    c.vSpecular = {1.0f, 1.0f, 1.0f, 1.0f};
    c.vEmissive = {0.0f, 0.0f, 0.0f, 1.0f};
    c.vAmbient = {0.0f, 0.0f, 0.0f, 1.0f};
    c.flShininess = 0.0f;
    c.dwMaterialFlags = 0;
    return c;
}

D3RigLight D3RigLightOf(const d3n::Light& light) {
    const d3n::LightStateParams& s = light.tState0;
    D3RigLight L;
    L.type = static_cast<d3n::LightType>(light.eLightType);
    L.start = PathStart(s.tStart);
    L.end = PathStart(s.tEnd);
    L.k0 = PathStart(s.tAttenuation0);
    L.k1 = PathStart(s.tAttenuation1);
    L.k2 = PathStart(s.tAttenuation2);
    L.cone0 = PathStart(s.tConeAngle0);
    L.cone1 = PathStart(s.tConeAngle1);
    L.ambient = ColorTimes(s.tAmbientColor, s.tAmbientIntensity);
    L.diffuse = ColorTimes(s.tDiffuseColor, s.tDiffuseIntensity);
    L.specular = ColorTimes(s.tSpecularColor, s.tSpecularIntensity);
    return L;
}

D3UnitMatrices D3ToGameUnits(const Matrix44f& scaledWorld, const Matrix44f& view,
                             const Matrix44f& projection, f32 worldScale) {
    const f32 s = worldScale > 0.0f ? worldScale : 1.0f;
    const Matrix44f up = Matrix44f::scaling({s, s, s});
    const Matrix44f down = Matrix44f::scaling({1.0f / s, 1.0f / s, 1.0f / s});
    return {scaledWorld * down, up * view * down, up * projection};
}

io::D3CoreTexture D3LightRigs::IrradianceFor(const D3Lighting& lighting) {
    return lighting.mode == LightingMode::Glue ? io::D3CoreTexture::CharacterSelectIrradiance
                                               : io::D3CoreTexture::Irradiance;
}

f32 D3LightRigs::LightTurn(const D3Lighting& lighting) {
    if (lighting.mode == LightingMode::Glue)
        return 0.0f;
    return lighting.weather ? kD3WeatherLightTurn : kD3ViewerLightTurn;
}

Matrix44f D3LightRigs::IrradianceTurn(const D3Lighting& lighting) {
    // A rotation by minus the turn: n * m = (x c + y s, -x s + y c, z).
    const f32 t = LightTurn(lighting);
    const f32 c = std::cos(t), s = std::sin(t);
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = c;
    m.data[0][1] = -s;
    m.data[1][0] = s;
    m.data[1][1] = c;
    return m;
}

const d3n::Light* D3LightRigs::Load(const char* name, io::IContentProvider* provider) {
    for (const auto& e : lights_)
        if (e.name == name)
            return e.light.get();
    Entry e;
    e.name = name;
    if (provider) {
        if (const auto bytes = provider->ReadFile(std::string("Base/Light/") + name + ".lit")) {
            if (auto parsed = d3n::parseLight(*bytes))
                e.light = std::make_shared<d3n::Light>(std::move(*parsed));
        }
    }
    // A miss is remembered only once the storage has answered something.
    if (!e.light && !provider)
        return nullptr;
    lights_.push_back(std::move(e));
    return lights_.back().light.get();
}

D3WeatherLights D3WeatherLightsOf(const d3n::Weather& weather,
                                  const std::function<std::optional<d3n::Light>(i32)>& light) {
    const d3n::WeatherStateParams& s = weather.tState0;
    D3WeatherLights out;
    out.zenith = std::clamp(s.flSunZenith, 0.0f, 75.0f);
    out.azimuth = s.flSunAzimuth;
    using Place = D3WeatherLights::Place;
    const auto add = [&](i32 sno, Place place) {
        if (sno <= 0)
            return;
        if (const std::optional<d3n::Light> read = light(sno))
            out.lights.push_back({D3RigLightOf(*read), place, static_cast<u32>(read->dwUnknown10)});
    };
    add(s.snoSunLightScene.id, Place::Sun);
    add(s.snoSunLightActor.id, Place::Sun);
    add(s.snoPlayerLightScene.id, Place::Hero);
    add(s.snoPlayerLightActor.id, Place::Hero);
    add(s.snoHeadLight.id, Place::Head);
    return out;
}

D3Lighting D3LightRigs::Picked(const RenderSettings& settings, io::IContentProvider* provider) {
    D3Lighting out{settings.GetLightingMode(), nullptr};
    const std::string& name = settings.D3Weather();
    if (out.mode == LightingMode::Glue || name.empty() || !provider)
        return out;
    if (name != weatherName_ || provider != weatherFrom_) {
        weatherName_ = name;
        weatherFrom_ = provider;
        weather_.reset();
        const auto bytes = provider->ReadFile("Base/Weather/" + name + ".wth");
        if (auto weather = bytes ? d3n::parseWeather(*bytes) : std::nullopt) {
            // `WeatherStateParams_SetDefaults`' hero light is in no file, so
            // its state's -1 is read by name.
            const bool noHero = weather->tState0.snoPlayerLightActor.id <= 0;
            D3WeatherLights read = D3WeatherLightsOf(*weather, [&](i32 sno) -> std::optional<d3n::Light> {
                const auto file = provider->ReadFile(provider->PathForFileId(static_cast<u32>(sno)));
                return file ? d3n::parseLight(*file) : std::nullopt;
            });
            if (noHero)
                if (const d3n::Light* hero = Load("D3PlayerLight_Actor", provider))
                    read.lights.push_back({D3RigLightOf(*hero), D3WeatherLights::Place::Hero,
                                           static_cast<u32>(hero->dwUnknown10)});
            weather_ = std::make_shared<const D3WeatherLights>(std::move(read));
        }
    }
    out.weather = weather_;
    return out;
}

std::vector<D3RigLight> D3LightRigs::Rig(const D3Lighting& lighting, const D3LightPlaces& places,
                                         io::IContentProvider* provider, bool scene) {
    std::vector<D3RigLight> rig;
    if (lighting.weather) {
        const D3WeatherLights& w = *lighting.weather;
        const u32 drawn = scene ? 0x5u : 0x10u;
        for (const D3WeatherLights::Slot& slot : w.lights) {
            if (slot.reach != 0 && (slot.reach & drawn) == 0)
                continue;
            D3RigLight L = slot.light;
            L.position = slot.place == D3WeatherLights::Place::Head ? places.head : places.hero;
            L.direction = SunTravel(w.zenith, w.azimuth, LightTurn(lighting));
            rig.push_back(L);
        }
        return rig;
    }
    if (lighting.mode == LightingMode::Glue) {
        // The friend panel places its light at the origin, oriented by its own
        // rotation (S:off_71010E5580).
        if (const auto* light = Load("Battlenet_FriendInfoPanel_Light", provider)) {
            D3RigLight L = D3RigLightOf(*light);
            L.position = {0.0f, 0.0f, 0.0f};
            L.direction = {0.0f, 0.0f, 1.0f};
            rig.push_back(L);
        }
        return rig;
    }
    // `ManualSunLightScene` / `ManualSunLightActor` (CoreAssets 167 / 166) are
    // what a level's sun is copied onto; their templates stand in for one. The
    // axis is at `WeatherStateParams_SetDefaults`' zenith 45 and azimuth 50
    // (S:0x71001C47E0), turned for a viewer. First, so it is the primary light.
    if (const auto* light = Load(scene ? "ManualSunLightScene" : "ManualSunLightActor", provider)) {
        D3RigLight L = D3RigLightOf(*light);
        L.direction = SunTravel(45.0f, 50.0f, LightTurn(lighting));
        rig.push_back(L);
    }
    // The hero light rides the hero. Its falloff reads the distance from its
    // vertical axis, but its diffuse the full vector to it, so its height counts.
    if (const auto* light = Load(scene ? "D3PlayerLight_Scene" : "D3PlayerLight_Actor", provider)) {
        D3RigLight L = D3RigLightOf(*light);
        L.position = places.hero;
        rig.push_back(L);
    }
    return rig;
}

} // namespace whiteout::flakes::renderer::profiles::diablo3

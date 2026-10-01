#include "wmo_lights.h"

#include "io/wow/wmo_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "wmo_surface_table.h"

#include <algorithm>
#include <cmath>
#include <typeinfo>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

namespace wmo = ::whiteout::models::wow::wmo;

namespace {

// Only a `.wmo` source's actor is given this table (ModelLoader), so its type
// alone says which actors are placements; this runs over every actor a frame.
WmoSurfaceTable* WmoTableOf(model::Actor& a) {
    auto* t = a.render.surfaceTable.get();
    return t && typeid(*t) == typeid(WmoSurfaceTable) ? static_cast<WmoSurfaceTable*>(t) : nullptr;
}

u64 LightKey(const wmo::GatheredLight& l) {
    return static_cast<u64>(l.id) | (l.spot ? 1ull << 32 : 0ull);
}

// The flicker's seed: FNV-1a over the id's bytes, over 2³².
f32 FlickerPhase(u32 id) {
    u32 h = 0x811C9DC5u;
    for (u32 i = 0; i < 4; ++i)
        h = (h ^ ((id >> (8 * i)) & 0xFFu)) * 0x01000193u;
    return static_cast<f32>(static_cast<f64>(h) * (1.0 / 4294967296.0));
}

Vector3f Rgb(const wmo::Color& c) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
}

} // namespace

bool WmoLightInReach(f32 distance, f32 attenuationEnd) {
    constexpr f32 kFarClip = 2048.0f; // farclip's default (dword_1443B4338)
    constexpr f32 k = 0.19f;          // world+1304 · 0.01
    constexpr f32 d0 = 30.0f;         // world+1308
    if (distance - attenuationEnd > kFarClip)
        return false;
    const f32 r = k * std::max(distance - d0, 0.0f);
    return r * r <= 9.0f * attenuationEnd * attenuationEnd;
}

WowPointLight WmoPointLight(const wmo::GatheredLight& light, const Matrix44f& world,
                            f32 unitsPerYard, f32 fade, u32 timeMs) {
    // The colour: flickered at 0..1, then by the intensity and the fade.
    WowLightFlicker flicker;
    flicker.mode = static_cast<u16>(light.flickerMode);
    flicker.amount = light.flickerAmount * 0.01f;
    flicker.speed = light.flickerSpeed * 0.1f;
    const f32 phase = FlickerPhase(light.id);
    const f32 scale = light.intensity * fade;
    const auto color = [&](const wmo::Color& c) {
        Vector3f v = Rgb(c);
        if (flicker.mode != 0)
            v = WowFlickerLight(v, flicker, timeMs, phase);
        return Vector3f{v.x * scale, v.y * scale, v.z * scale};
    };

    WowPointLight p;
    p.position = whiteout::transform_point(light.position, world);
    p.color = color(light.colorA);
    p.attenuationStart = light.attenuationStart * unitsPerYard;
    p.attenuationEnd = light.attenuationEnd * unitsPerYard;
    p.blend = (light.flags & 1u) != 0;
    p.outerColor = p.blend ? color(light.colorB) : p.color;
    p.blendNear = light.blendNear * unitsPerYard;
    p.blendFar = light.blendFar * unitsPerYard;
    if (light.spot) {
        p.spot = true;
        const Vector3f a = whiteout::transform_normal(wmo::lightDirection(light.rotation), world);
        const f32 len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        p.axis =
            len > 0.0f ? Vector3f{a.x / len, a.y / len, a.z / len} : Vector3f{0.0f, 0.0f, 1.0f};
        p.cosInner = std::cos(light.innerAngle * 0.5f);
        p.cosOuter = std::cos(light.outerAngle * 0.5f);
        p.falloff = light.falloff;
    }
    return p;
}

void StepWmoLights(model::ActorManager::Map& actors, const Vector3f& eye, f32 unitsPerYard, f32 dt,
                   u32 timeMs) {
    for (auto& [handle, actor] : actors) {
        WmoSurfaceTable* table = actor ? WmoTableOf(*actor) : nullptr;
        if (!table)
            continue;
        auto& live = table->LiveLights();
        std::unordered_map<u64, usize> index;
        index.reserve(live.size());
        for (usize i = 0; i < live.size(); ++i) {
            live[i].gathered = false;
            index.emplace(LightKey(live[i].light), i);
        }
        const Matrix44f& world = actor->ScaledWorldTransform();
        if (actor->parentVisibility > 0.0f) {
            for (const wmo::GatheredLight& l : table->Lights()) {
                const Vector3f p = whiteout::transform_point(l.position, world);
                const Vector3f d{eye.x - p.x, eye.y - p.y, eye.z - p.z};
                const f32 yards = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / unitsPerYard;
                if (!WmoLightInReach(yards, l.attenuationEnd))
                    continue;
                // A new key makes a light at full strength: the eye is also
                // what it is faded in against. A known one takes the place.
                const auto [it, fresh] = index.try_emplace(LightKey(l), live.size());
                if (fresh) {
                    live.push_back({l, 1.0f, true, false});
                    continue;
                }
                WmoSurfaceTable::LiveLight& w = live[it->second];
                w.light.position = l.position;
                w.light.rotation = l.rotation;
                if (!w.alive)
                    w.fade = 1.0f;
                w.gathered = true;
            }
        }
        // In over a second while gathered, out over one after.
        for (auto& w : live) {
            w.alive = w.gathered;
            w.fade = w.gathered ? std::min(w.fade + dt, 1.0f) : w.fade - dt;
        }
        std::erase_if(live, [](const WmoSurfaceTable::LiveLight& w) { return w.fade <= 0.0f; });

        std::vector<WowPointLight> frame;
        frame.reserve(live.size());
        for (const auto& w : live)
            frame.push_back(WmoPointLight(w.light, world, unitsPerYard, w.fade, timeMs));
        table->SetFrameLights(std::move(frame));
    }
}

} // namespace whiteout::flakes::renderer::profiles::wow

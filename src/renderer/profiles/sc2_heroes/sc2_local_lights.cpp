#include "sc2_local_lights.h"

#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "sc2_team_colors.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

std::vector<Sc2LocalLight> CollectSc2LocalLights(RenderService& rs) {
    std::vector<Sc2LocalLight> out;
    if (!rs.Settings().DeferredLightsEnabled())
        return out;
    const auto& actors = rs.Scene().Actors().All();
    std::vector<u32> handles;
    handles.reserve(actors.size());
    for (const auto& [handle, actor] : actors)
        handles.push_back(handle);
    std::sort(handles.begin(), handles.end());
    for (const u32 handle : handles) {
        const auto it = actors.find(handle);
        // A hidden model's lights are out with it (Gather_IsEmitterEligible).
        if (it == actors.end() || !it->second || it->second->parentVisibility <= 0.02f)
            continue;
        const Vector3f team = ResolveSc2TeamColor(it->second->teamColor).diffuse;
        for (const auto& state : it->second->render.activeLights) {
            if (!state.enabled || state.kind != model::FrameState::LightKind::Omni || state.attenEnd <= 0.0f)
                continue;
            Sc2LocalLight l;
            l.position = state.worldPos;
            l.diffuse = state.diffuse;
            if (state.teamColored)
                l.diffuse = {l.diffuse.x * team.x, l.diffuse.y * team.y, l.diffuse.z * team.z};
            l.specular = state.specular;
            const f32 length = state.worldDir.length();
            if (length > 0.0f)
                l.direction = state.worldDir * (1.0f / length);
            l.start = state.attenStart;
            l.end = state.attenEnd;
            l.coneCosHot = state.coneCosHot;
            l.coneCosFall = state.coneCosFall;
            l.opaque = state.lightsOpaque;
            l.transparent = state.lightsTransparent;
            l.highlight = state.useSpecular;
            l.occluded = state.takesAo;
            l.casts = state.castsShadow && l.Spot();
            out.push_back(l);
        }
    }
    if (rs.Settings().DebugPointLightEnabled()) {
        // It has no `LITE` record to read a highlight off: its own colour.
        Sc2LocalLight l;
        l.position = rs.Settings().DebugPointLightPos();
        l.diffuse = l.specular = rs.Settings().DebugPointLightColor();
        l.end = rs.Settings().DebugPointLightRange();
        out.push_back(l);
    }
    return out;
}

std::vector<Sc2LocalLight> Sc2ForwardLights(std::vector<Sc2LocalLight> lights) {
    u32 omnis = 0, spots = 0;
    std::erase_if(lights, [&](const Sc2LocalLight& l) {
        if (!l.transparent)
            return true;
        return l.Spot() ? spots++ >= kSc2ForwardSpots : omnis++ >= kSc2ForwardOmnis;
    });
    return lights;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

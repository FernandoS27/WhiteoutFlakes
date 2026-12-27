#include "corn_lanes.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

std::string CornLaneAttribute(CornLane lane) {
    switch (lane) {
    case CornLane::Lifespan:
        return "Game.LifespanMultiplier";
    case CornLane::EmissionRate:
        return "Game.EmissionRateMultiplier";
    case CornLane::Speed:
        return "Game.SpeedMultiplier";
    case CornLane::ColorX:
    case CornLane::ColorY:
    case CornLane::ColorZ:
    case CornLane::Alpha:
        return "Game.ColorMultiplier";
    case CornLane::Count:
        break;
    }
    return {};
}

std::string CornLaneRead(CornLane lane) {
    switch (lane) {
    case CornLane::Lifespan:
        return "Wc3.Attributes.LifespanMultiplier";
    case CornLane::EmissionRate:
        return "Wc3.Attributes.EmissionRateMultiplier";
    case CornLane::Speed:
        return "Wc3.Attributes.SpeedMultiplier";
    case CornLane::ColorX:
        return "Wc3.Attributes.ColorMultiplier.x";
    case CornLane::ColorY:
        return "Wc3.Attributes.ColorMultiplier.y";
    case CornLane::ColorZ:
        return "Wc3.Attributes.ColorMultiplier.z";
    case CornLane::Alpha:
        return "Wc3.Attributes.ColorMultiplier.w";
    case CornLane::Count:
        break;
    }
    return "0.0";
}

void PlayCornEffect(wem::Wc3CornEmitterPayload& corn, const CornEffectUse& use) {
    corn.effect.path = use.path;
    switch (use.lane) {
    case CornLane::Lifespan:
        corn.lifespan = use.row;
        break;
    case CornLane::EmissionRate:
        corn.emissionRate = use.row;
        break;
    case CornLane::Speed:
        corn.speed = use.row;
        break;
    case CornLane::ColorX:
        corn.color.x = use.row;
        break;
    default:
        break;
    }
}

wem::TrackTarget CornLaneTarget(u32 node, CornLane lane) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    switch (lane) {
    case CornLane::Lifespan:
        target.channel = wem::Channel::EmitterProperty;
        target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::Lifespan));
        break;
    case CornLane::EmissionRate:
        target.channel = wem::Channel::EmitterProperty;
        target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate));
        break;
    case CornLane::Speed:
        target.channel = wem::Channel::EmitterProperty;
        target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::Speed));
        break;
    case CornLane::Alpha:
        target.channel = wem::Channel::Alpha;
        break;
    default:
        target.channel = wem::Channel::Color;
        break;
    }
    return target;
}

wem::SubTrack CornSubTrack(u32 channel, wem::Interpolation interp, const std::vector<f32>& times,
                           const std::vector<std::vector<f32>>& values) {
    wem::SubTrack sub;
    sub.channel = channel;
    sub.interp = interp;
    sub.times = times;
    for (const std::vector<f32>& v : values) {
        const auto* bytes = reinterpret_cast<const u8*>(v.data());
        sub.values.insert(sub.values.end(), bytes, bytes + v.size() * sizeof(f32));
    }
    return sub;
}

void RemoveCornChannel(wem::Document& doc, u32 model, u32 id) {
    for (wem::Clip& clip : doc.clips) {
        if (clip.model != model) {
            continue;
        }
        for (wem::SubTrackContainer& container : clip.containers) {
            std::erase_if(container.subTracks, [id](const wem::SubTrack& s) { return s.channel == id; });
        }
    }
    std::erase_if(doc.models[model].animChannels.channels,
                  [id](const wem::AnimChannel& c) { return c.id == id; });
}

} // namespace whiteout::flakes

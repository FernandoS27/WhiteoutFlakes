#include "corn_lanes.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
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

void HoldCornColour(wem::Document& doc, u32 model, u32 node, CornLane row) {
    wem::Model& m = doc.models[model];
    const auto& corn = std::get<wem::Wc3CornEmitterPayload>(m.nodes.nodes[node].payload);
    const std::vector<f32> still = {corn.color.x, corn.color.y, corn.color.z};
    const wem::TrackTarget target = CornLaneTarget(node, CornLane::ColorX);
    const auto& channels = m.animChannels.channels;
    const auto keyed = std::find_if(channels.begin(), channels.end(), [&](const wem::AnimChannel& c) {
        return c.target.kind == target.kind && c.target.node == node && c.target.channel == target.channel;
    });
    if (keyed == channels.end()) {
        // White says nothing, but as a row, which a tinted unit would turn into another.
        if (!CornLaneIsColour(row) && still == std::vector<f32>{1.0f, 1.0f, 1.0f}) {
            return;
        }
        wem::AnimChannel channel;
        channel.id = m.animChannels.nextFreeId();
        channel.target = target;
        channel.valueType = wem::geom::AttrType::F32x3;
        for (wem::Clip& clip : doc.clips) {
            if (clip.model != model || wem::IsGlobalLoop(clip)) {
                continue;
            }
            if (clip.containers.empty()) {
                clip.containers.emplace_back();
            }
            clip.containers[0].subTracks.push_back(
                CornSubTrack(channel.id, wem::Interpolation::Linear, {0.0f, clip.duration}, {still, still}));
        }
        m.animChannels.add(channel);
        return;
    }
    const u32 id = keyed->id;
    for (wem::Clip& clip : doc.clips) {
        if (clip.model != model) {
            continue;
        }
        for (wem::SubTrackContainer& container : clip.containers) {
            for (wem::SubTrack& sub : container.subTracks) {
                if (sub.channel != id || sub.times.size() != 1) {
                    continue;
                }
                // The same key at whichever end it is not on.
                const bool late = sub.times[0] > 0.0f;
                sub.times.insert(late ? sub.times.begin() : sub.times.end(), late ? 0.0f : clip.duration);
                const auto value = sub.values;
                sub.values.insert(sub.values.end(), value.begin(), value.end());
            }
        }
    }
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

#include "edit/anim_mirror.h"

#include "edit/node_edits.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <cstring>
#include <map>
#include <set>
#include <tuple>

namespace whiteout::flakes::edit {

void MirrorChannels(const wem::Model& model, wem::skinning::MirrorAxis axis, std::vector<u32>& to,
                    std::vector<u8>& reflect, std::vector<std::optional<wem::Transform>>* frames) {
    const std::vector<wem::AnimChannel>& channels = model.animChannels.channels;
    const std::vector<wem::skinning::BoneMirror> pairs = wem::skinning::BuildBoneMirror(model.nodes, axis);
    std::map<std::tuple<u32, u32, wem::Channel>, u32> byTarget;
    for (u32 c = 0; c < channels.size(); ++c)
        if (channels[c].target.kind == wem::TrackTarget::Kind::Node)
            byTarget.emplace(std::tuple{channels[c].target.node, channels[c].target.sub, channels[c].target.channel}, c);
    to.resize(channels.size());
    reflect.assign(channels.size(), kKeep);
    if (frames)
        frames->assign(channels.size(), std::nullopt);
    for (u32 c = 0; c < channels.size(); ++c) {
        to[c] = c;
        const wem::TrackTarget& target = channels[c].target;
        if (target.kind != wem::TrackTarget::Kind::Node || target.node >= pairs.size() ||
            pairs[target.node].source == wem::skinning::MirrorSource::None)
            continue;
        const auto found = byTarget.find(std::tuple{pairs[target.node].node, target.sub, target.channel});
        if (found == byTarget.end() || channels[found->second].valueType != channels[c].valueType)
            continue;
        to[c] = found->second;
        if (target.channel == wem::Channel::Translation && channels[c].valueType == wem::geom::AttrType::F32x3)
            reflect[c] = kTranslation;
        else if (target.channel == wem::Channel::Rotation && channels[c].valueType == wem::geom::AttrType::Quat)
            reflect[c] = kRotation;
        if (frames && reflect[c] != kKeep)
            (*frames)[c] = MirrorKeyFrame(model.nodes, target.node, pairs[target.node].node, axis);
    }
}

std::vector<u8> ReflectedValue(u8 reflect, wem::skinning::MirrorAxis axis, const std::vector<u8>& value,
                               const std::optional<wem::Transform>& frame, bool affine) {
    wem::Transform transform;
    if (reflect == kTranslation && value.size() == sizeof(Vector3f)) {
        std::memcpy(&transform.translation, value.data(), sizeof(Vector3f));
        transform = MirroredTransform(transform, axis);
        Vector3f moved = transform.translation;
        if (frame) {
            const Vector3f scaled{moved.x * frame->scale.x, moved.y * frame->scale.y, moved.z * frame->scale.z};
            moved = frame->rotation.rotate_vector(scaled);
            if (affine)
                moved = moved + frame->translation;
        }
        std::vector<u8> out(sizeof(Vector3f));
        std::memcpy(out.data(), &moved, sizeof(Vector3f));
        return out;
    }
    if (reflect == kRotation && value.size() == sizeof(Quaternion)) {
        std::memcpy(&transform.rotation, value.data(), sizeof(Quaternion));
        transform = MirroredTransform(transform, axis);
        const Quaternion turned = frame ? frame->rotation * transform.rotation : transform.rotation;
        std::vector<u8> out(sizeof(Quaternion));
        std::memcpy(out.data(), &turned, sizeof(Quaternion));
        return out;
    }
    return value;
}

u32 DeclareMirrorPairs(wem::Model& model, wem::skinning::MirrorAxis axis) {
    const std::vector<wem::skinning::BoneMirror> pairs = wem::skinning::BuildBoneMirror(model.nodes, axis);
    std::set<std::tuple<u32, u32, wem::Channel>> declared;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node)
            declared.insert(std::tuple{channel.target.node, channel.target.sub, channel.target.channel});
    u32 added = 0;
    const std::vector<wem::AnimChannel> channels = model.animChannels.channels;
    for (const wem::AnimChannel& channel : channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind != wem::TrackTarget::Kind::Node || target.node >= pairs.size())
            continue;
        if (target.channel != wem::Channel::Translation && target.channel != wem::Channel::Rotation &&
            target.channel != wem::Channel::Scale)
            continue;
        const wem::skinning::BoneMirror& pair = pairs[target.node];
        if (pair.source == wem::skinning::MirrorSource::None || pair.node == target.node ||
            pair.node >= model.nodes.size())
            continue;
        if (!declared.insert(std::tuple{pair.node, target.sub, target.channel}).second)
            continue;
        wem::AnimChannel twin = channel;
        twin.id = model.animChannels.nextFreeId();
        twin.target.node = pair.node;
        twin.initValue.clear();
        model.animChannels.add(twin);
        ++added;
    }
    return added;
}

AnimEdit MirrorClip(wem::Document& document, u32 model, u32 clip, wem::skinning::MirrorAxis axis) {
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model)
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    if (!wem::IsGlobalLoop(document.clips[clip]))
        Detach(document, model, clip);
    const wem::Model& owner = document.models[model];
    std::vector<u32> to;
    std::vector<u8> reflect;
    std::vector<std::optional<wem::Transform>> frames;
    MirrorChannels(owner, axis, to, reflect, &frames);
    const std::vector<wem::AnimChannel>& channels = owner.animChannels.channels;
    for (wem::SubTrackContainer& container : document.clips[clip].containers) {
        for (wem::SubTrack& track : container.subTracks) {
            const u32 c = owner.animChannels.indexOf(track.channel);
            if (c >= channels.size())
                continue;
            track.channel = channels[to[c]].id;
            if (reflect[c] == kKeep)
                continue;
            // Every slot of every key: a tangent reflects as its value does,
            // and turns with an explicit rig's frame without moving with it.
            const usize element = wem::geom::AttrTypeSize(channels[c].valueType);
            const usize per = wem::ValuesPerKey(track.interp);
            for (usize at = 0; element > 0 && at + element <= track.values.size(); at += element) {
                const std::vector<u8> value(track.values.begin() + static_cast<std::ptrdiff_t>(at),
                                            track.values.begin() + static_cast<std::ptrdiff_t>(at + element));
                const bool affine = (at / element) % per == 0 || track.interp != wem::Interpolation::Hermite;
                const std::vector<u8> reflected = ReflectedValue(reflect[c], axis, value, frames[c], affine);
                std::memcpy(track.values.data() + at, reflected.data(), element);
            }
        }
    }
    return DiffClips(document, model, capture);
}

AnimEdit MirrorClips(wem::Document& document, u32 model, std::span<const u32> clips,
                     wem::skinning::MirrorAxis axis) {
    if (model >= document.models.size())
        return {};
    std::vector<u32> mine;
    for (const u32 clip : clips)
        if (clip < document.clips.size() && document.clips[clip].model == model)
            mine.push_back(clip);
    if (mine.empty())
        return {};
    const AnimCapture capture = CaptureClips(document, model, mine);
    DeclareMirrorPairs(document.models[model], axis);
    for (const u32 clip : mine)
        MirrorClip(document, model, clip, axis);
    return DiffClips(document, model, capture);
}

} // namespace whiteout::flakes::edit

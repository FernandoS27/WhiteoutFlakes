#include "edit/camera_animate.h"

#include "edit/portrait.h"

#include <cstring>
#include <vector>

namespace whiteout::flakes::edit {

namespace {

wem::TrackTarget NodeChannel(u32 node, wem::Channel channel) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.sub = 0;
    target.channel = channel;
    return target;
}

/// The track's value at @p when, the offset its rest is where nothing keys it.
template <class T>
T Sampled(const wem::Document& document, u32 model, u32 node, wem::Channel channel, const PoseTime& when) {
    T value{};
    const wem::AnimChannel* found = FindChannel(document.models[model], NodeChannel(node, channel));
    if (!found)
        return value;
    const std::vector<u8> bytes = SampleChannel(document, model, *found, when);
    if (bytes.size() >= sizeof(T))
        std::memcpy(&value, bytes.data(), sizeof(T));
    return value;
}

std::vector<u8> Bytes(const Vector3f& value) {
    std::vector<u8> bytes(sizeof(value));
    std::memcpy(bytes.data(), &value, sizeof(value));
    return bytes;
}

bool Same(const Vector3f& a, const Vector3f& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

} // namespace

CameraPose CameraPoseAt(const wem::Document& document, u32 model, u32 node, const PoseTime& when) {
    CameraPose pose;
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return pose;
    const CameraAim rest = AimOf(document.models[model].nodes.nodes[node]);
    pose.eye = rest.eye + Sampled<Vector3f>(document, model, node, wem::Channel::Translation, when);
    pose.target = rest.target + Sampled<Vector3f>(document, model, node, wem::Channel::Target, when);
    pose.roll = Sampled<f32>(document, model, node, wem::Channel::Roll, when);
    return pose;
}

KeyGate CanKeyCameraPose(const wem::Document& document, u32 model, u32 clip, u32 node, wem::Channel* refused) {
    wem::Channel channel = wem::Channel::Translation;
    KeyGate gate = CanKey(document, model, clip, node, kTrsTranslation);
    if (gate.ok()) {
        channel = wem::Channel::Target;
        gate = CanKeyCameraTarget(document, model, clip, node);
    }
    if (!gate.ok() && refused)
        *refused = channel;
    return gate;
}

KeyGate CanKeyCameraTarget(const wem::Document& document, u32 model, u32 clip, u32 node) {
    return CanKeyTrack(document, model, clip, NodeChannel(node, wem::Channel::Target));
}

void WriteCameraTargetKey(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms, const Vector3f& target,
                          const Vector3f& from, u32 container) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return;
    // An offset on the rest target, as KTTR is.
    const Vector3f rest = AimOf(document.models[model].nodes.nodes[node]).target;
    WriteTrackKey(document, model, clip, NodeChannel(node, wem::Channel::Target), wem::geom::AttrType::F32x3, ms,
                  Bytes(target - rest), Bytes(from - rest), false, container);
}

CameraGesture BeginCameraGesture(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms,
                                 const PoseTime& when, u32 container) {
    CameraGesture gesture;
    if (!CanKeyCameraPose(document, model, clip, node).ok())
        return gesture;
    gesture.from = CameraPoseAt(document, model, node, when);
    gesture.drag = BeginKeyDrag(document, model, clip);
    gesture.node = node;
    gesture.ms = ms;
    gesture.container = container;
    return gesture;
}

void TrackCameraGesture(wem::Document& document, u32 model, const CameraGesture& gesture, const CameraPose& to) {
    if (!gesture.open() || model >= document.models.size() || gesture.node >= document.models[model].nodes.size())
        return;
    ResetKeyDrag(document, model, gesture.drag);
    // The keys are offsets on the rest, as the export writes them.
    const CameraAim rest = AimOf(document.models[model].nodes.nodes[gesture.node]);
    if (!Same(to.eye, gesture.from.eye))
        WriteKey(document, model, gesture.drag.clip, gesture.node, kTrsTranslation, gesture.ms, Bytes(to.eye - rest.eye),
                 Bytes(gesture.from.eye - rest.eye), false, gesture.container);
    if (!Same(to.target, gesture.from.target))
        WriteCameraTargetKey(document, model, gesture.drag.clip, gesture.node, gesture.ms, to.target,
                             gesture.from.target, gesture.container);
}

AnimEdit EndCameraGesture(const wem::Document& document, u32 model, const CameraGesture& gesture) {
    if (!gesture.open())
        return {};
    return DiffClips(document, model, gesture.drag.before);
}

void CancelCameraGesture(wem::Document& document, u32 model, const CameraGesture& gesture) {
    if (gesture.open())
        CancelKeyDrag(document, model, gesture.drag);
}

} // namespace whiteout::flakes::edit

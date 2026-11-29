#include "edit/camera_animate.h"

#include "edit/anim_keys.h"
#include "edit/edit_scope.h"
#include "edit/portrait.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <variant>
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

bool AimsAtTarget(const wem::Document& document) {
    return CameraConventionOf(DrawnProfile(document.defaultProfile)).aimsAtTarget;
}

/// The level axes `renderer::Camera` squares a view down @p forward to: right
/// across it, up square to both, before any roll.
void LevelAxes(const Vector3f& forward, Vector3f& right, Vector3f& up) {
    right = ::whiteout::cross(forward, Vector3f{0, 0, 1});
    if (right.length_squared() < 1e-6f)
        right = ::whiteout::cross(forward, Vector3f{1, 0, 0});
    right = right.normalized();
    up = ::whiteout::cross(right, forward).normalized();
}

/// The middle of the model's meshes, what a camera aimed by its node is taken
/// to look at; the origin for a model with none.
Vector3f MiddleOf(const wem::Model& model) {
    Vector3f low{0, 0, 0}, high{0, 0, 0};
    bool any = false;
    for (const wem::Mesh& mesh : model.meshes) {
        if (!mesh.bounds.valid())
            continue;
        const wem::Extent& b = mesh.bounds;
        low = any ? Vector3f{std::min(low.x, b.minimum.x), std::min(low.y, b.minimum.y), std::min(low.z, b.minimum.z)}
                  : b.minimum;
        high = any ? Vector3f{std::max(high.x, b.maximum.x), std::max(high.y, b.maximum.y),
                              std::max(high.z, b.maximum.z)}
                   : b.maximum;
        any = true;
    }
    return any ? (low + high) * 0.5f : Vector3f{0, 0, 0};
}

/// The turn from the axes @p from looks and stands along to @p to's, in the
/// document's row vectors.
Matrix44f TurnBetween(const CameraPose& from, const CameraPose& to) {
    const auto basis = [](const CameraPose& pose) {
        const Vector3f right = ::whiteout::cross(pose.forward, pose.up).normalized();
        const Vector3f rows[3] = {pose.forward, pose.up, right};
        Matrix44f m = Matrix44f::identity();
        for (i32 r = 0; r < 3; ++r)
            for (i32 c = 0; c < 3; ++c)
                m.data[r][c] = rows[r].data[c];
        return m;
    };
    return basis(from).transpose() * basis(to);
}

bool Unturned(const Matrix44f& turn) {
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            if (std::abs(turn.data[r][c] - (r == c ? 1.0f : 0.0f)) > 1e-6f)
                return false;
    return true;
}

} // namespace

CameraPose CameraPoseAt(const wem::Document& document, u32 model, u32 node, const PoseTime& when,
                        const NodePose* posed) {
    CameraPose pose;
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return pose;
    const wem::Model& source = document.models[model];
    const wem::Node& camera = source.nodes.nodes[node];
    if (const auto* payload = std::get_if<wem::CameraPayload>(&camera.payload))
        pose.fov = payload->fov;
    const CameraConvention convention = CameraConventionOf(DrawnProfile(document.defaultProfile));
    if (convention.aimsAtTarget) {
        const CameraAim rest = AimOf(camera);
        pose.eye = rest.eye + Sampled<Vector3f>(document, model, node, wem::Channel::Translation, when);
        pose.target = rest.target + Sampled<Vector3f>(document, model, node, wem::Channel::Target, when);
        pose.roll = Sampled<f32>(document, model, node, wem::Channel::Roll, when);
        if ((pose.target - pose.eye).length_squared() > 1e-12f)
            pose.forward = (pose.target - pose.eye).normalized();
        return pose;
    }
    // The game's view is the bone's: where its posed frame stands and looks.
    NodePose own;
    if (!posed || node >= posed->frame.size()) {
        own = PoseNodes(document, model, when);
        posed = &own;
    }
    if (node >= posed->frame.size())
        return pose;
    const Matrix44f& frame = posed->frame[node];
    pose.eye = Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
    const Vector3f forward = ::whiteout::transform_normal(convention.forward, frame);
    if (forward.length_squared() > 1e-12f)
        pose.forward = forward.normalized();
    Vector3f right, level;
    LevelAxes(pose.forward, right, level);
    const Vector3f up = ::whiteout::transform_normal(convention.up, frame);
    pose.roll = std::atan2(-up.dot(right), up.dot(level));
    pose.up = level * std::cos(pose.roll) - right * std::sin(pose.roll);
    const Vector3f middle = MiddleOf(source);
    const f32 along = (middle - pose.eye).dot(pose.forward);
    pose.target =
        pose.eye + pose.forward * (along > 1e-3f ? along : std::max((middle - pose.eye).length(), 1.0f));
    if (const wem::AnimChannel* keyed = FindChannel(source, NodeChannel(node, wem::Channel::FieldOfView))) {
        const std::vector<u8> bytes = SampleChannel(document, model, *keyed, when);
        if (bytes.size() >= sizeof(f32))
            std::memcpy(&pose.fov, bytes.data(), sizeof(f32));
    }
    return pose;
}

CameraPose Relooked(CameraPose pose, const Vector3f& eye, const Vector3f& target) {
    pose.eye = eye;
    pose.target = target;
    const Vector3f toward = target - eye;
    if (toward.length_squared() < 1e-12f)
        return pose;
    pose.forward = toward.normalized();
    Vector3f right, level;
    LevelAxes(pose.forward, right, level);
    pose.up = level * std::cos(pose.roll) - right * std::sin(pose.roll);
    return pose;
}

KeyGate CanKeyCameraPose(const wem::Document& document, u32 model, u32 clip, u32 node, wem::Channel* refused) {
    wem::Channel channel = wem::Channel::Translation;
    KeyGate gate = CanKey(document, model, clip, node, kTrsTranslation);
    if (gate.ok()) {
        const bool aims = AimsAtTarget(document);
        channel = aims ? wem::Channel::Target : wem::Channel::Rotation;
        gate = aims ? CanKeyCameraTarget(document, model, clip, node)
                    : CanKey(document, model, clip, node, kTrsRotation);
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
    if (AimsAtTarget(document)) {
        gesture.from = CameraPoseAt(document, model, node, when);
    } else {
        const NodePose posed = PoseNodes(document, model, when);
        gesture.from = CameraPoseAt(document, model, node, when, &posed);
        gesture.at = SolveFrameOf(document.models[model].nodes, posed, node);
    }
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
    // A camera aimed by its node moves as a gizmo moves a bone: the step its
    // eye took and the turn from the axes it had, each solved in its tracks'.
    if (!AimsAtTarget(document)) {
        const NodeSolveFrame& at = gesture.at;
        if (!Same(to.eye, gesture.from.eye)) {
            Matrix44f step = Matrix44f::identity();
            for (i32 c = 0; c < 3; ++c)
                step.data[3][c] = to.eye.data[c] - gesture.from.eye.data[c];
            WriteKey(document, model, gesture.drag.clip, gesture.node, kTrsTranslation, gesture.ms,
                     SolveKey(at, KeyTool::Move, step, Vector3f{1, 1, 1}), Bytes(at.t), false, gesture.container);
        }
        if (const Matrix44f turn = TurnBetween(gesture.from, to); !Unturned(turn)) {
            std::vector<u8> before(sizeof(Quaternion));
            std::memcpy(before.data(), &at.r, sizeof(Quaternion));
            WriteKey(document, model, gesture.drag.clip, gesture.node, kTrsRotation, gesture.ms,
                     SolveKey(at, KeyTool::Rotate, turn, Vector3f{1, 1, 1}), before, false, gesture.container);
        }
        return;
    }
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

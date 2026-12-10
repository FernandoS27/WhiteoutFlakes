#include "edit/anim_curves.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace whiteout::flakes::edit {

namespace {

/// An integer is held from key to key, whatever it says (CURVE §6.1, §8): no
/// span of it moves, and it has no tangents.
template <class T>
constexpr bool kHeld = std::is_same_v<T, u32>;

// ---- Component-wise arithmetic on any of the four value types ----------------

template <class T>
constexpr usize kComponents = sizeof(T) / sizeof(f32);

template <class T, class Fn>
T Combine(const T& a, const T& b, Fn fn) {
    f32 x[kComponents<T>], y[kComponents<T>], out[kComponents<T>];
    std::memcpy(x, &a, sizeof(T));
    std::memcpy(y, &b, sizeof(T));
    for (usize i = 0; i < kComponents<T>; ++i)
        out[i] = fn(x[i], y[i]);
    T result{};
    std::memcpy(&result, out, sizeof(T));
    return result;
}

/// A Hermite key's derivatives as Bezier handles, `value ∓ tangent / 3`, and
/// back: the same curve, since MDX runs both over one span's 0..1 (§3.6).
template <class T>
void HermiteToBezier(CurveKey<T>& key) {
    key.in = Combine(key.value, key.in, [](f32 v, f32 t) { return v - t / 3.0f; });
    key.out = Combine(key.value, key.out, [](f32 v, f32 t) { return v + t / 3.0f; });
}
template <class T>
void BezierToHermite(CurveKey<T>& key) {
    key.in = Combine(key.value, key.in, [](f32 v, f32 c) { return 3.0f * (v - c); });
    key.out = Combine(key.value, key.out, [](f32 v, f32 c) { return 3.0f * (c - v); });
}

} // namespace

Controller ControllerOfTrack(const wem::SubTrack& track) {
    switch (track.interp) {
    case wem::Interpolation::Step:
        return Controller::Step;
    case wem::Interpolation::Hermite:
        return track.tcb.empty() ? Controller::Hermite : Controller::Tcb;
    case wem::Interpolation::Bezier:
        return Controller::Bezier;
    default:
        return Controller::Linear;
    }
}

Controller ControllerOf(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    bool any = false;
    Controller common = Controller::None;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers) {
            const wem::SubTrack* track = container.find(channel.id);
            if (!track)
                continue;
            const Controller controller = ControllerOfTrack(*track);
            if (any && controller != common)
                return Controller::Mixed;
            any = true;
            common = controller;
        }
    }
    return common;
}

bool ControllerPerAnimation(const wem::Document& document) {
    return wem::GameOf(document.defaultProfile) == wem::Game::StarCraft;
}

Controller ShownController(const wem::Document& document, u32 model, const wem::AnimChannel& channel, u32 clip) {
    if (!ControllerPerAnimation(document) || clip >= document.clips.size() || document.clips[clip].model != model)
        return ControllerOf(document, model, channel);
    const wem::SubTrack* track = wem::FindSubTrack(document.clips[clip], channel.id);
    return track ? ControllerOfTrack(*track) : Controller::None;
}

bool ControllerAllowed(Controller controller, const wem::TrackTarget& target, wem::geom::AttrType type) {
    const bool curved = type == wem::geom::AttrType::F32 || type == wem::geom::AttrType::F32x3 ||
                        type == wem::geom::AttrType::F32x4 || type == wem::geom::AttrType::Quat;
    if ((controller == Controller::Hermite || controller == Controller::Tcb || controller == Controller::Bezier) &&
        (!curved || wem::IsSoftChannel(target.channel)))
        return false;
    const bool transform = target.kind == wem::TrackTarget::Kind::Node &&
                           (target.channel == wem::Channel::Translation || target.channel == wem::Channel::Rotation ||
                            target.channel == wem::Channel::Scale);
    // An integer is held from key to key whatever it says: the engine writes
    // only a stepped one's value (CURVE §6.1).
    if (type == wem::geom::AttrType::U32)
        return controller == Controller::None || controller == Controller::Step;
    switch (controller) {
    case Controller::None:
        return !transform;
    case Controller::Bezier:
        return type != wem::geom::AttrType::Quat;
    case Controller::Mixed:
        return false;
    default:
        return true;
    }
}

bool ControllerAllowed(Controller controller, const wem::AnimChannel& channel) {
    return ControllerAllowed(controller, channel.target, channel.valueType);
}

wem::Interpolation InterpOf(Controller controller, wem::geom::AttrType valueType) {
    switch (controller) {
    case Controller::Step:
        return wem::Interpolation::Step;
    case Controller::Hermite:
    case Controller::Tcb:
        return wem::Interpolation::Hermite;
    case Controller::Bezier:
        return wem::Interpolation::Bezier;
    default:
        return valueType == wem::geom::AttrType::Quat ? wem::Interpolation::Slerp
                                                       : wem::Interpolation::Linear;
    }
}

Vector3f EulerOf(const Quaternion& q) {
    return q.normalized().to_euler_angles();
}

Quaternion QuatOfEuler(const Vector3f& radians) {
    const auto about = [](int axis, f32 angle) {
        Quaternion out{0, 0, 0, std::cos(angle * 0.5f)};
        (axis == 0 ? out.x : axis == 1 ? out.y : out.z) = std::sin(angle * 0.5f);
        return out;
    };
    return (about(1, radians.y) * about(0, radians.x) * about(2, radians.z)).normalized();
}

Vector3f UnwrapEuler(const Vector3f& previousDegrees, const Quaternion& q) {
    constexpr f32 kRadToDeg = 180.0f / 3.14159265358979323846f;
    const Vector3f first = EulerOf(q) * kRadToDeg;
    const Vector3f second{180.0f - first.x, first.y + 180.0f, first.z + 180.0f};
    // Each angle of each triple taken the nearest whole turn to the previous.
    const auto nearest = [&](const Vector3f& e) {
        Vector3f out = e;
        for (int c = 0; c < 3; ++c) {
            f32& v = out.data[c];
            v += 360.0f * std::round((previousDegrees.data[c] - v) / 360.0f);
        }
        return out;
    };
    const Vector3f a = nearest(first);
    const Vector3f b = nearest(second);
    const auto distance = [&](const Vector3f& e) {
        const Vector3f d = e - previousDegrees;
        return d.dot(d);
    };
    return distance(b) < distance(a) ? b : a;
}

f32 HandleValue(wem::Interpolation interp, HandleSide side, f32 value, f32 tangent) {
    if (interp == wem::Interpolation::Bezier)
        return tangent;
    return side == HandleSide::Out ? value + tangent / 3.0f : value - tangent / 3.0f;
}

f32 TangentFromHandle(wem::Interpolation interp, HandleSide side, f32 value, f32 handle) {
    if (interp == wem::Interpolation::Bezier)
        return handle;
    return side == HandleSide::Out ? 3.0f * (handle - value) : 3.0f * (value - handle);
}

f32 HandleSlope(wem::Interpolation interp, HandleSide side, f32 value, f32 tangent, f32 spanSeconds) {
    if (spanSeconds <= 0.0f)
        return 0.0f;
    // The derivative over the span's own parameter, per second of it. A Bezier
    // control a third of the way along is exactly where a Hermite tangent's
    // handle sits (§3.6): `outCtl = p + out / 3`.
    const f32 perParameter = interp == wem::Interpolation::Bezier
                                 ? (side == HandleSide::Out ? 3.0f * (tangent - value) : 3.0f * (value - tangent))
                                 : tangent;
    return perParameter / spanSeconds;
}

f32 MirroredTangent(wem::Interpolation interp, HandleSide moved, f32 value, f32 tangent, f32 movedSpan,
                    f32 otherSpan) {
    const f32 slope = HandleSlope(interp, moved, value, tangent, movedSpan);
    const HandleSide other = moved == HandleSide::Out ? HandleSide::In : HandleSide::Out;
    const f32 handle = other == HandleSide::Out ? value + slope * otherSpan / 3.0f : value - slope * otherSpan / 3.0f;
    return TangentFromHandle(interp, other, value, handle);
}

namespace {

template <class T>
void ConvertTyped(wem::SubTrack& track, wem::geom::AttrType type, Controller to) {
    constexpr bool kQuat = std::is_same_v<T, Quaternion>;
    const Controller from = ControllerOfTrack(track);
    // An integer takes Don't Interpolate alone (CURVE §6.1): whatever is asked,
    // it lands on Step, and an imported Linear one is made honest.
    if constexpr (kHeld<T>) {
        if (to == Controller::None || to == Controller::Mixed)
            return;
        to = Controller::Step;
    }
    if (from == to || to == Controller::None || to == Controller::Mixed || (kQuat && to == Controller::Bezier))
        return;
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    if (keys.size() != track.times.size())
        return;
    const wem::Interpolation interp = InterpOf(to, type);
    const bool smoothFrom = from == Controller::Hermite || from == Controller::Tcb || from == Controller::Bezier;
    switch (to) {
    case Controller::Step:
    case Controller::Linear:
        for (CurveKey<T>& key : keys)
            key.in = key.out = key.value;
        break;
    case Controller::Hermite:
        // Out of TCB the derived tangents stay, and so does the curve; out of
        // Bezier they convert exactly; a rotation's control points are the
        // same squad under either name.
        if constexpr (!kQuat) {
            if (from == Controller::Bezier)
                for (CurveKey<T>& key : keys)
                    BezierToHermite(key);
        }
        break;
    case Controller::Bezier:
        if constexpr (!kQuat) {
            if (from == Controller::Hermite || from == Controller::Tcb)
                for (CurveKey<T>& key : keys)
                    HermiteToBezier(key);
        }
        break;
    default:
        break;
    }
    for (CurveKey<T>& key : keys)
        key.tcb = Vector3f{};
    track.interp = interp;
    if (to == Controller::Tcb) {
        // Parameters at (0, 0, 0); `EncodeKeys` derives the tangents.
        track.tcb.assign(3 * keys.size(), 0.0f);
    } else {
        track.tcb.clear();
        if ((to == Controller::Hermite || to == Controller::Bezier) && !smoothFrom) {
            for (usize i = 0; i < keys.size(); ++i) {
                if constexpr (kQuat)
                    DeriveSquadPoints(keys, i);
                else
                    SmoothTangents(interp, keys, i);
            }
        }
    }
    EncodeKeys(track, keys);
}

} // namespace

void ConvertTrack(wem::SubTrack& track, wem::geom::AttrType type, Controller to) {
    switch (type) {
    case wem::geom::AttrType::F32:
        ConvertTyped<f32>(track, type, to);
        break;
    case wem::geom::AttrType::F32x3:
        ConvertTyped<Vector3f>(track, type, to);
        break;
    case wem::geom::AttrType::F32x4:
        ConvertTyped<Vector4f>(track, type, to);
        break;
    case wem::geom::AttrType::Quat:
        ConvertTyped<Quaternion>(track, type, to);
        break;
    case wem::geom::AttrType::U32:
        ConvertTyped<u32>(track, type, to);
        break;
    default:
        break;
    }
}

} // namespace whiteout::flakes::edit

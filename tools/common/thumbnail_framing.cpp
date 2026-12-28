#include "thumbnail_framing.h"
#include "string_util.h"

#include "io/mdx_model_adapter.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_template.h"
#include "renderer/render_service.h"

#include <whiteout/models/mdx/mdx.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace whiteout::flakes::tools {

using renderer::Camera;

namespace {

// Every fresh frame's view: 45° left of the default yaw, ~34° up.
constexpr f32 kFrameYawOffset = 0.785398f;
constexpr f32 kFramePitch = 0.6f;
// The share of the view's height (or width) the framed box may fill.
constexpr f32 kFrameFill = 0.9f;
// The orbit's reach, in framing distances, and its closest approach, in framed
// radii: close enough that a zoom reaches a face, short of the target itself.
constexpr f32 kReachShare = 10.0f;
constexpr f32 kClosestShare = 1e-3f;
// The far plane, in (distance + framed radius), and the near plane's share of
// it. Warcraft III models frame well inside the defaults, which they keep.
constexpr f32 kFarShare = 4.0f;
constexpr f32 kNearShare = Camera::kDefaultNearZ / Camera::kDefaultFarZ;
// The yaws a turntable fit is checked at.
constexpr int kTurntableYaws = 16;

std::string Lower(std::string_view s) {
    return ToLowerAscii(s);
}

Vector3f TransformPoint(const Vector3f& p, const Matrix44f& m) {
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

Vector3f Corner(const Vector3f& lo, const Vector3f& hi, int i) {
    return {(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
}

} // namespace

// Through the transform the actor is drawn with, all eight corners
// re-min/maxed, since a basis change can swap which corner is the minimum.
ModelBounds WorldFramingBox(renderer::model::Actor* hero, i32 sequence) {
    ModelBounds b;
    if (!hero)
        return b;
    if (auto* source = dynamic_cast<renderer::model::IModelSource*>(hero->animation.Source().get()))
        b = source->GetFramingBounds(sequence);
    if (!b.valid)
        b = hero->bounds;
    if (!b.valid && hero->sourceTemplate)
        b = hero->sourceTemplate->bounds;
    if (!b.valid)
        return b;
    const Matrix44f& world = hero->ScaledWorldTransform();
    ModelBounds out;
    for (int i = 0; i < 8; ++i) {
        const Vector3f p = TransformPoint(Corner(b.min, b.max, i), world);
        out.min = out.valid ? Vector3f{(std::min)(out.min.x, p.x), (std::min)(out.min.y, p.y),
                                       (std::min)(out.min.z, p.z)}
                            : p;
        out.max = out.valid ? Vector3f{(std::max)(out.max.x, p.x), (std::max)(out.max.y, p.y),
                                       (std::max)(out.max.z, p.z)}
                            : p;
        out.valid = true;
    }
    return out;
}

f32 FitDistance(const Vector3f& lo, const Vector3f& hi, const Vector3f& forward, const Vector3f& right,
                const Vector3f& up, f32 tanH, f32 tanV) {
    const Vector3f centre = (lo + hi) * 0.5f;
    f32 d = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Vector3f rel = Corner(lo, hi, i) - centre;
        // A corner past the centre is further from the eye and needs less.
        const f32 depth = rel.dot(forward);
        d = (std::max)({d, std::abs(rel.dot(right)) / tanH - depth, std::abs(rel.dot(up)) / tanV - depth});
    }
    return d;
}

namespace {

// The same for an orbit at @p yaw / @p pitch.
f32 FitDistance(const Vector3f& lo, const Vector3f& hi, f32 yaw, f32 pitch, f32 tanH, f32 tanV) {
    const f32 cosP = std::cos(pitch), sinP = std::sin(pitch);
    const f32 cosY = std::cos(yaw), sinY = std::sin(yaw);
    // Camera's own basis: the eye sits at target + (cosP·cosY, cosP·sinY, sinP)·d.
    const Vector3f forward{-cosP * cosY, -cosP * sinY, -sinP};
    const Vector3f right{-sinY, cosY, 0.0f};
    const Vector3f up{-sinP * cosY, -sinP * sinY, cosP};
    return tools::FitDistance(lo, hi, forward, right, up, tanH, tanV);
}

} // namespace

int PickStandSequenceIndex(renderer::model::Actor* hero) {
    if (!hero)
        return -1;
    const auto seqs = hero->animation.Sequences();
    if (seqs.empty())
        return -1;
    if (const auto& source = hero->animation.Source())
        if (const i32 rest = source->RestSequence(); rest >= 0 && rest < static_cast<i32>(seqs.size()))
            return rest;
    for (int i = 0; i < static_cast<int>(seqs.size()); ++i)
        if (Lower(seqs[i].name).find("stand") != std::string::npos)
            return i;
    return 0; // no stand → first animation
}

bool IsHdModel(renderer::model::Actor* hero) {
    if (!hero || !hero->sourceTemplate || !hero->sourceTemplate->adapter)
        return false;
    // Genuinely an MDX question — it reads Reforged layer shader types, which
    // no other format has. The downcast says so instead of the type system
    // pretending every template is MDX. A non-MDX model is not HD.
    const auto* mdxAdapter =
        dynamic_cast<const io::MdxModelAdapter*>(hero->sourceTemplate->adapter.get());
    return mdxAdapter && IsHdModel(mdxAdapter->SourceModel());
}

bool IsHdModel(const whiteout::mdx::Model& model) {
    if (!model.cornEmitters.empty())
        return true;
    for (const auto& mat : model.materials)
        for (const auto& layer : mat.layers)
            if (layer.shader != whiteout::mdx::Layer::ShaderType::SD)
                return true; // any non-SD layer ⇒ Reforged HD model
    return false;
}

std::vector<CameraPreset> ModelCameraPresets(const renderer::model::Actor* hero) {
    if (!hero)
        return {};
    std::vector<CameraPreset> presets;
    if (hero->sourceTemplate)
        presets = hero->sourceTemplate->cameraPresets;
    else if (auto* source = dynamic_cast<renderer::model::IModelSource*>(hero->animation.Source().get()))
        presets = source->GetCameraPresets();
    const f32 s = hero->worldScale > 0.0f ? hero->worldScale : 1.0f;
    const CoordSpace space = hero->sourceSpace;
    if (s == 1.0f && space == kDefaultCoordSpace)
        return presets;
    const auto place = [s, space](const Vector3f& p) { return CoordinateSystem::ToDefault(space, p) * s; };
    for (CameraPreset& p : presets) {
        p.position = place(p.position);
        p.target = place(p.target);
        p.zNear *= s;
        p.zFar *= s;
        const Vector3f back = p.position - p.target;
        p.distance = back.length();
        if (p.distance > 1e-4f) {
            p.pitch = std::asin(std::clamp(back.z / p.distance, -1.0f, 1.0f));
            p.yaw = std::atan2(back.y, back.x);
        }
        if (p.animator)
            p.animator = [inner = std::move(p.animator), place](Vector3f& pos, Vector3f& tgt, f32& roll,
                                                                const CameraPresetClock& clock) {
                inner(pos, tgt, roll, clock);
                pos = place(pos);
                tgt = place(tgt);
            };
    }
    return presets;
}

void ApplyPosedLens(Camera& cam, const FrameState::CameraPose& pose) {
    if (pose.fov > 0.0f) {
        if (pose.fovIsVertical)
            cam.SetFovVertical(pose.fov);
        else
            cam.SetFovHorizontal(pose.fov);
    }
    cam.SetClip(pose.zNear, pose.zFar);
    cam.SetFocus(pose.focus);
}

bool ApplyModelCamera(Camera& cam, renderer::model::Actor* hero) {
    const std::vector<CameraPreset> presets = ModelCameraPresets(hero);
    if (presets.empty())
        return false;
    const CameraPreset& preset = presets.front();
    cam.SetDirectPose(preset.position, preset.target, preset.staticRoll);
    const f32 fov = (preset.fovDiagonal > 1e-3f) ? preset.fovDiagonal : Camera::kDefaultFovDiagonal;
    cam.SetFovDiagonal(fov);
    if (preset.fovVertical > 0.0f)
        cam.SetFovVertical(preset.fovVertical);
    cam.SetClip(preset.zNear, preset.zFar);
    // Posed already, the frame's own.
    if (const auto& posed = hero->render.cameraPoses; posed.size() == presets.size()) {
        const FrameState::CameraPose& pose = posed.front();
        cam.SetDirectPose(pose.eye, pose.eye + pose.forward * preset.distance, pose.roll);
        ApplyPosedLens(cam, pose);
    }
    return true;
}

void FrameCameraToModel(Camera& cam, renderer::model::Actor* hero, f32 aspect, const FrameOptions& options) {
    cam.SetOrbitalMode();
    if (!options.keepView) {
        cam.SetYaw(Camera::kDefaultYaw - kFrameYawOffset);
        cam.SetPitch(kFramePitch);
    }

    // A model with no box at all (an effect-only one) gets a Warcraft III
    // unit's: 260 across, centred 50 up.
    Vector3f lo{-130.0f, -130.0f, -80.0f};
    Vector3f hi{130.0f, 130.0f, 180.0f};
    const i32 sequence = options.sequence ? *options.sequence : hero ? hero->animation.ActiveSequenceIndex() : -1;
    if (const ModelBounds box = WorldFramingBox(hero, sequence); box.valid) {
        lo = box.min;
        hi = box.max;
    }
    const Vector3f centre = (lo + hi) * 0.5f;
    const f32 radius = (std::max)(0.5f * (hi - lo).length(), 1e-3f);

    const f32 viewAspect = aspect > 1e-3f ? aspect : 1.0f;
    const f32 tanV = std::tan(0.5f * cam.VerticalFovAt(viewAspect)) * kFrameFill;
    const f32 tanH = tanV * viewAspect;
    f32 distance = FitDistance(lo, hi, cam.GetYaw(), cam.GetPitch(), tanH, tanV);
    if (options.fit == FrameFit::Turntable)
        for (int i = 1; i < kTurntableYaws; ++i)
            distance = (std::max)(distance, FitDistance(lo, hi, cam.GetYaw() + 6.2831853f * i / kTurntableYaws,
                                                        cam.GetPitch(), tanH, tanV));
    // Never inside the box's sphere, whatever a flat box seen edge-on asks.
    distance = (std::max)(distance, radius);

    cam.SetTarget(centre);
    cam.SetSubjectRadius(radius);
    cam.SetMaxDistance(distance * kReachShare);
    cam.SetMinDistance(radius * kClosestShare);
    cam.SetDistance(distance);
    FitOrbitClip(cam);
}

void FitOrbitClip(Camera& cam) {
    const f32 farZ = (std::max)(Camera::kDefaultFarZ, kFarShare * (cam.GetDistance() + cam.GetSubjectRadius()));
    cam.SetClip(farZ * kNearShare, farZ);
}

bool FrameCameraToEffect(renderer::RenderService& svc, Camera& cam, u32 actorId) {
    // The renderer owns the particle data + corn↔game scale; it computes the
    // live world-space AABB (of the ACTIVE scene's corn service). Caller makes
    // the effect's scene active first.
    Vector3f lo{}, hi{};
    if (!svc.ComputeEffectWorldBounds(actorId, /*emitterId*/ 0, lo, hi))
        return false; // no live particles yet — retry next frame

    const Vector3f center{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    f32 maxAxis = (std::max)({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    maxAxis = (std::max)(maxAxis, 30.0f); // floor for tiny / point effects

    cam.SetTarget(center);
    cam.SetSubjectRadius(0.5f * (hi - lo).length());
    cam.SetMinDistance(cam.GetSubjectRadius() * kClosestShare);
    cam.SetDistance(maxAxis * 1.3f); // a little margin around the cloud
    return true;
}

} // namespace whiteout::flakes::tools

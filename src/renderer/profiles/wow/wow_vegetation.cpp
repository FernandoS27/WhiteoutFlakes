#include "wow_vegetation.h"

#include <whiteout/models/m2/m2.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

namespace w2 = ::whiteout::m2;

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kEps = 2.384185791015625e-7f; // 2^-22, the client's
constexpr f32 kMaxCameraDistSq = 17689.0f;  // 133 yd
constexpr f32 kMaxDt = 1.0f / 30.0f;

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vector3f Row(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

// The vector in the bone's frame: its dot with each of the bone's rows.
Vector3f ToBone(const Matrix44f& b, const Vector3f& v) {
    return {Dot(Row(b, 0), v), Dot(Row(b, 1), v), Dot(Row(b, 2), v)};
}

Vector3f Normalize2D(const Vector3f& v) {
    const f32 l = std::sqrt(v.x * v.x + v.y * v.y);
    return l > 0.0f ? Vector3f{v.x / l, v.y / l, 0.0f} : Vector3f{0.0f, 0.0f, 0.0f};
}

Vector3f Normalize(const Vector3f& v) {
    const f32 l = std::sqrt(Dot(v, v));
    return l > 0.0f ? Vector3f{v.x / l, v.y / l, v.z / l} : v;
}

Vector3f Sub(const Vector3f& a, const Vector3f& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

} // namespace

void StepVegetationBone(VegetationBone& bone, const VegetationTuning& t,
                        const VegetationPush& push, const Matrix44f& boneWorld,
                        const Vector3f& origin, f32 dt) {
    const Vector3f pivot = Row(boneWorld, 3);
    const Vector3f& p = push.meanPosition;

    if (Dot(bone.dir, bone.dir) < kEps) { // idle
        if (push.count > 0 && Dot(push.velocity, push.velocity) >= kEps) {
            bone.dir = Normalize2D(ToBone(boneWorld, Sub(pivot, p)));
            bone.amount = 0.0f;
            bone.state = 1;
        }
        return;
    }
    if (bone.state == 2) { // relax: ~0.98 s at 8 rad/s, overshooting to -2/3
        const f32 rp = bone.relaxPhase;
        const f32 k = bone.amount * std::sin(rp) * (std::max)(0.0f, 3.0f * kPi - (rp - kPi / 2.0f)) /
                      (3.0f * kPi);
        bone.offset = {bone.dir.x * k, bone.dir.y * k, 0.0f};
        bone.relaxPhase += dt * t.posRelaxSpeed;
        if (bone.relaxPhase >= 3.0f * kPi) {
            bone.relaxPhase = 0.0f;
            bone.amount = 0.0f;
            bone.state = 0;
            bone.dir = {0.0f, 0.0f, 0.0f};
            bone.offset = {0.0f, 0.0f, 0.0f};
        }
        return;
    }

    // Push.
    const f32 dx = origin.x - p.x, dy = origin.y - p.y;
    const f32 dist2 = dx * dx + dy * dy;
    const Vector3f nm = Normalize2D(ToBone(boneWorld, Sub(origin, p)));
    const Vector3f nb = Normalize2D(ToBone(boneWorld, Sub(pivot, p)));
    const bool moving = Dot(push.velocity, push.velocity) >= kEps && dist2 < t.minPushDist;
    const Vector3f velDir = moving ? Normalize(ToBone(boneWorld, push.velocity))
                                   : Vector3f{0.0f, 1.0f, 0.0f};
    f32 ahead = Dot(nb, bone.dir);
    f32 hold = bone.amount;
    bool swayOnly = false;
    if (dist2 < t.minPushDist && ahead > 0.5f && Dot(nm, bone.dir) > 0.0f) {
        const f32 target = (t.minPushDist - dist2) / t.minPushDist * t.posMaxPush;
        if (bone.amount < target) // not scaled by dt: a fraction per frame
            hold = bone.amount = (std::min)(bone.amount + target * t.posPushAmt, target);
        else if (bone.amount > 1.1f * target)
            ahead = -1.0f;
    } else if (dist2 > t.minPushDist && bone.amount > 0.0f) {
        bone.amount = (std::min)(t.posMaxPush, bone.amount);
        bone.offset = {bone.dir.x * bone.amount, bone.dir.y * bone.amount, 0.0f};
        bone.relaxPhase = kPi / 2.0f;
        bone.state = 2;
        swayOnly = true;
    }
    if (!swayOnly) {
        bone.amount = (std::min)(t.posMaxPush, hold);
        bone.offset = {bone.dir.x * bone.amount, bone.dir.y * bone.amount, 0.0f};
        if (ahead <= 0.0f || push.count == 0) {
            bone.relaxPhase = kPi / 2.0f;
            bone.state = 2;
        }
    }

    // The sway along a moving pusher's velocity, one damped period.
    if (moving && bone.swayPhase == 0.0f)
        bone.swayDir = velDir;
    if (moving || bone.swayPhase != 0.0f) {
        const f32 sp = bone.swayPhase;
        const f32 k = -std::sin(sp) * t.velMaxPush * (std::max)(0.0f, 2.0f * kPi - sp) / (2.0f * kPi);
        bone.offset = {bone.offset.x + k * bone.swayDir.x, bone.offset.y + k * bone.swayDir.y,
                       bone.offset.z + k * bone.swayDir.z};
        bone.swayPhase += dt * t.velSpeed;
        if (bone.swayPhase >= 2.0f * kPi)
            bone.swayPhase = 0.0f;
    }
}

WowVegetationStage::WowVegetationStage(const w2::Model& model, const VegetationTuning& tuning)
    : tuning_(tuning) {
    halfExtents_ = {(model.bounding.maximum.x - model.bounding.minimum.x) * 0.5f,
                    (model.bounding.maximum.y - model.bounding.minimum.y) * 0.5f,
                    (model.bounding.maximum.z - model.bounding.minimum.z) * 0.5f};
    pivots_.reserve(model.bones.size());
    for (const auto& b : model.bones)
        pivots_.push_back(b.pivot);
    bones_.resize(model.bones.size());
}

void WowVegetationStage::Run(model::FrameState& fs, const animation::PoseStageContext& ctx) {
    // In yards: the renderer's unit scale divided back out of the world.
    const f32 unit = ctx.worldScale > 0.0f ? ctx.worldScale : 1.0f;
    Matrix44f world = ctx.world;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c)
            world.data[r][c] /= unit;
    const Vector3f origin = Row(world, 3);
    const Vector3f camera{ctx.cameraPos.x / unit, ctx.cameraPos.y / unit, ctx.cameraPos.z / unit};
    const Vector3f toCamera = Sub(camera, origin);
    if (Dot(toCamera, toCamera) > kMaxCameraDistSq)
        return; // too far: every bone keeps its offset

    // The phantom's contacts: pushers inside the model's box, centred on its origin.
    const Matrix44f toModel = Matrix44f::inverse(world);
    VegetationPush push;
    for (const animation::VegetationPusher& pusher : ctx.pushers) {
        const Vector3f at{pusher.position.x / unit, pusher.position.y / unit,
                          pusher.position.z / unit};
        const Vector3f local = whiteout::transform_point(at, toModel);
        if (std::fabs(local.x) > halfExtents_.x || std::fabs(local.y) > halfExtents_.y ||
            std::fabs(local.z) > halfExtents_.z)
            continue;
        push.meanPosition = {push.meanPosition.x + at.x, push.meanPosition.y + at.y,
                             push.meanPosition.z + at.z};
        ++push.count;
        const Vector3f v{pusher.velocity.x / unit, pusher.velocity.y / unit,
                         pusher.velocity.z / unit};
        if (Dot(push.velocity, push.velocity) < kEps && Dot(v, v) >= kEps)
            push.velocity = v;
    }
    if (push.count > 0) {
        const f32 inv = 1.0f / static_cast<f32>(push.count);
        push.meanPosition = {push.meanPosition.x * inv, push.meanPosition.y * inv,
                             push.meanPosition.z * inv};
    }

    const f32 dt = (std::min)(static_cast<f32>(ctx.frameDtMs) * 0.001f, kMaxDt);
    for (usize i = 1; i < bones_.size() && i < fs.boneWorldMatrices.size(); ++i) {
        Matrix44f b = fs.boneWorldMatrices[i] * world;
        const Vector3f pivot = whiteout::transform_point(pivots_[i], b);
        b.data[3][0] = pivot.x;
        b.data[3][1] = pivot.y;
        b.data[3][2] = pivot.z;
        StepVegetationBone(bones_[i], tuning_, push, b, origin, dt);
    }
}

std::vector<animation::BoneClaim> WowVegetationStage::Claims() const {
    std::vector<animation::BoneClaim> out;
    out.reserve(bones_.size());
    for (usize i = 1; i < bones_.size(); ++i) {
        animation::BoneClaim c;
        c.node = static_cast<i32>(i);
        c.transform.data[3][0] = bones_[i].offset.x;
        c.transform.data[3][1] = bones_[i].offset.y;
        c.transform.data[3][2] = bones_[i].offset.z;
        c.offset = true;
        out.push_back(c);
    }
    return out;
}

std::unique_ptr<animation::IPoseStage> CreateWowVegetationStage(const w2::Model& model) {
    if (!model.physics.has_value() ||
        !hasFlag(model.globalFlags.value, w2::GlobalFlag::CreatePhysics))
        return nullptr;
    const w2::PhysicsData& phys = *model.physics;
    if (phys.version > 6 || phys.tuning.empty() ||
        phys.phyt.value_or(0) != static_cast<u32>(w2::PhysicsObjectKind::VegetationPhantom))
        return nullptr;
    if (model.physicsFileId.has_value() &&
        hasFlag(model.globalFlags.value, w2::GlobalFlag::SuppressPhysicsFile))
        return nullptr;
    const w2::PhysicsTuning& v = phys.tuning.front();
    const VegetationTuning t{v.posMaxPush, v.posPushAmt, v.posRelaxSpeed,
                             v.velMaxPush, v.velSpeed,   v.minPushDist};
    return std::make_unique<WowVegetationStage>(model, t);
}

} // namespace whiteout::flakes::renderer::profiles::wow
